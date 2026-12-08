#!/usr/bin/env python3
"""Host-side verification & benchmark tool for ARM64 CAN-IP Edge Gateway."""

import argparse
import socket
import struct
import sys
import time

FRAME_HEAD = b"\xaa\x55"
CMD_SET_THRESHOLD = 0x01
CMD_GET_STATUS = 0x02
CMD_RESET_STATS = 0x03
CMD_UDP_TELEMETRY = 0x10
CMD_ACK = 0x80
CMD_STATUS_RESP = 0x81


def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc


def build_frame(cmd: int, payload: bytes = b"") -> bytes:
    body = struct.pack("<BH", cmd, len(payload)) + payload
    return FRAME_HEAD + body + struct.pack("<H", crc16_modbus(body))


def parse_frames(buf: bytearray):
    frames = []
    while len(buf) >= 7:
        idx = buf.find(FRAME_HEAD)
        if idx < 0:
            keep = buf[-1:] if buf.endswith(b"\xaa") else b""
            buf[:] = keep
            break
        if idx > 0:
            del buf[:idx]
        if len(buf) < 7:
            break
        cmd, plen = struct.unpack_from("<BH", buf, 2)
        total = 5 + plen + 2
        if plen > 256:
            del buf[:2]
            continue
        if len(buf) < total:
            break
        expected_crc = struct.unpack_from("<H", buf, 5 + plen)[0]
        if crc16_modbus(bytes(buf[2 : 5 + plen])) != expected_crc:
            del buf[:2]
            continue
        payload = bytes(buf[5 : 5 + plen])
        del buf[:total]
        frames.append((cmd, payload))
    return frames


def recv_frames_tcp(sock: socket.socket, buf: bytearray, expected_count: int, timeout: float = 3.0):
    sock.settimeout(timeout)
    out = []
    deadline = time.monotonic() + timeout
    while len(out) < expected_count and time.monotonic() < deadline:
        chunk = sock.recv(1024)
        if not chunk:
            break
        buf.extend(chunk)
        out.extend(parse_frames(buf))
    return out


def tcp_get_status(host: str, port: int):
    with socket.create_connection((host, port), timeout=3.0) as s:
        buf = bytearray()
        s.sendall(build_frame(CMD_GET_STATUS))
        frames = recv_frames_tcp(s, buf, 1)
        if not frames or frames[0][0] != CMD_STATUS_RESP or len(frames[0][1]) != 24:
            raise RuntimeError(f"Unexpected GET_STATUS response: {frames}")
        return struct.unpack("<6I", frames[0][1])


def tcp_reset_stats(host: str, port: int):
    with socket.create_connection((host, port), timeout=3.0) as s:
        buf = bytearray()
        s.sendall(build_frame(CMD_RESET_STATS))
        frames = recv_frames_tcp(s, buf, 1)
        if not frames or frames[0][0] != CMD_ACK:
            raise RuntimeError(f"Unexpected RESET_STATS response: {frames}")


def run_verify(host: str, tcp_port: int) -> int:
    print(f"[VERIFY] Connecting TCP {host}:{tcp_port} ...")
    with socket.create_connection((host, tcp_port), timeout=3.0) as s:
        buf = bytearray()

        # 1. Reset stats
        s.sendall(build_frame(CMD_RESET_STATS))
        resp = recv_frames_tcp(s, buf, 1)
        assert len(resp) == 1 and resp[0][0] == CMD_ACK, f"RESET_STATS failed: {resp}"
        print("[PASS] 1/3 RESET_STATS -> ACK")

        # 2. Set threshold = 3000
        s.sendall(build_frame(CMD_SET_THRESHOLD, struct.pack("<I", 3000)))
        resp = recv_frames_tcp(s, buf, 1)
        assert len(resp) == 1 and resp[0][0] == CMD_ACK, f"SET_THRESHOLD failed: {resp}"
        echoed = struct.unpack("<I", resp[0][1])[0]
        assert echoed == 3000, f"Threshold mismatch: {echoed}"
        print("[PASS] 2/3 SET_THRESHOLD(3000) -> ACK")

        # 3. Sticky + fragmented packet test: 2 glued + 1 split across 2 sends
        f1 = build_frame(CMD_GET_STATUS)
        f2 = build_frame(CMD_GET_STATUS)
        f3 = build_frame(CMD_GET_STATUS)
        s.sendall(f1 + f2)
        s.sendall(f3[:4])
        time.sleep(0.03)
        s.sendall(f3[4:])

        resp = recv_frames_tcp(s, buf, 3)
        assert len(resp) == 3, f"Expected 3 frames, got {len(resp)}"
        for cmd, payload in resp:
            assert cmd == CMD_STATUS_RESP and len(payload) == 24
        st = struct.unpack("<6I", resp[-1][1])
        print(
            "[PASS] 3/3 TCP sticky + fragmented frames decoded! "
            f"status=(th={st[0]}, alarms={st[1]}, last_id=0x{st[2]:x}, "
            f"rx_can={st[3]}, tx_udp={st[4]}, q_drop={st[5]})"
        )
    return 0


def run_bench(host: str, tcp_port: int, udp_port: int, duration: int) -> int:
    tcp_reset_stats(host, tcp_port)
    print(f"[BENCH] Stats reset via TCP. Listening UDP 0.0.0.0:{udp_port} for {duration}s...")
    print("[BENCH] Now run inside QEMU:  /app/run_bench.sh 500 1000 3500")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", udp_port))
    sock.settimeout(0.5)

    rx_udp = 0
    alarms = 0
    min_seq = None
    max_seq = None
    first_ts = None
    last_ts = None
    buf = bytearray()
    deadline = time.monotonic() + duration

    try:
        while time.monotonic() < deadline:
            try:
                data, _ = sock.recvfrom(2048)
            except socket.timeout:
                continue
            buf.extend(data)
            for cmd, payload in parse_frames(buf):
                if cmd == CMD_UDP_TELEMETRY and len(payload) == 16:
                    now = time.monotonic()
                    if first_ts is None:
                        first_ts = now
                    last_ts = now
                    _, _, _, _, alarm_flag, _, seq = struct.unpack("<IHhHBBI", payload)
                    rx_udp += 1
                    alarms += 1 if alarm_flag else 0
                    if min_seq is None or seq < min_seq:
                        min_seq = seq
                    if max_seq is None or seq > max_seq:
                        max_seq = seq
    finally:
        sock.close()

    st = tcp_get_status(host, tcp_port)
    elapsed = (last_ts - first_ts) if (first_ts and last_ts and last_ts > first_ts) else 0.0
    fps = (rx_udp / elapsed) if elapsed > 0 else 0.0
    expected_seq = (max_seq - min_seq + 1) if (min_seq is not None and max_seq is not None) else 0
    lost = max(0, expected_seq - rx_udp)
    loss_pct = (lost * 100.0 / expected_seq) if expected_seq > 0 else 0.0

    print("\n=== Resume Metrics Summary ===")
    print(f"  Host UDP Received : {rx_udp} frames (alarms={alarms}, lost={lost}, loss={loss_pct:.2f}%)")
    print(f"  Effective Rate    : {fps:.1f} frames/s (window={elapsed:.2f}s)")
    print(f"  QEMU Gateway Stats: rx_can={st[3]}, tx_udp={st[4]}, q_drop={st[5]}")
    print(f"  Kernel Driver     : threshold={st[0]}, alarm_count={st[1]}, last_fault_can_id=0x{st[2]:x}")
    return 0


def run_monitor(udp_port: int) -> int:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", udp_port))
    print(f"[MONITOR] Listening UDP 0.0.0.0:{udp_port} (Ctrl+C to stop)...")
    buf = bytearray()
    try:
        while True:
            data, _ = sock.recvfrom(2048)
            buf.extend(data)
            for cmd, payload in parse_frames(buf):
                if cmd == CMD_UDP_TELEMETRY and len(payload) == 16:
                    cid, rpm, temp_x10, volt, alarm, _, seq = struct.unpack("<IHhHBBI", payload)
                    print(
                        f"[UDP #{seq}] CAN=0x{cid:x} rpm={rpm} "
                        f"temp={temp_x10 / 10.0:.1f}C volt={volt}mV alarm={alarm}"
                    )
    except KeyboardInterrupt:
        print("\n[MONITOR] Stopped.")
    finally:
        sock.close()
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="ARM64 CAN-IP Gateway host test & benchmark")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--tcp-port", type=int, default=18080)
    ap.add_argument("--udp-port", type=int, default=19090)
    ap.add_argument("--duration", type=int, default=15)
    ap.add_argument("--mode", choices=["verify", "bench", "monitor"], default="verify")
    args = ap.parse_args()

    if args.mode == "verify":
        return run_verify(args.host, args.tcp_port)
    if args.mode == "bench":
        return run_bench(args.host, args.tcp_port, args.udp_port, args.duration)
    return run_monitor(args.udp_port)


if __name__ == "__main__":
    sys.exit(main())
