#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

/**
 * Lightweight SocketCAN traffic generator for BusyBox QEMU environments
 * (removes dependency on cross-compiling can-utils).
 *
 * Payload format (8 bytes, little-endian):
 *   [0..1] uint16_t rpm
 *   [2..3] int16_t  temp_x10
 *   [4..5] uint16_t volt_mv
 *   [6..7] uint16_t seq
 */
int main(int argc, char* argv[]) {
    std::string ifname = "vcan0";
    std::uint32_t can_id = 0x101;
    int rate_hz = 10;
    int count = 50;
    std::uint16_t rpm = 3500;
    std::int16_t temp_x10 = 425;
    std::uint16_t volt_mv = 12400;

    for (int i = 1; i + 1 < argc; i += 2) {
        std::string key = argv[i];
        std::string val = argv[i + 1];
        if (key == "--can") ifname = val;
        else if (key == "--id") can_id = static_cast<std::uint32_t>(std::stoul(val, nullptr, 0));
        else if (key == "--rate") rate_hz = std::stoi(val);
        else if (key == "--count") count = std::stoi(val);
        else if (key == "--rpm") rpm = static_cast<std::uint16_t>(std::stoul(val));
        else if (key == "--temp") temp_x10 = static_cast<std::int16_t>(std::stoi(val));
        else if (key == "--volt") volt_mv = static_cast<std::uint16_t>(std::stoul(val));
    }

    int fd = ::socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd < 0) {
        std::cerr << "[GEN] socket failed: " << std::strerror(errno) << "\n";
        return 1;
    }

    struct ifreq ifr {};
    std::strncpy(ifr.ifr_name, ifname.c_str(), IFNAMSIZ - 1);
    if (::ioctl(fd, SIOCGIFINDEX, &ifr) < 0) {
        std::cerr << "[GEN] ioctl(" << ifname << ") failed: "
                  << std::strerror(errno) << "\n";
        ::close(fd);
        return 1;
    }

    struct sockaddr_can addr {};
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr),
               sizeof(addr)) < 0) {
        std::cerr << "[GEN] bind failed: " << std::strerror(errno) << "\n";
        ::close(fd);
        return 1;
    }

    const int interval_us = (rate_hz > 0) ? (1000000 / rate_hz) : 100000;
    std::cout << "[GEN] Sending " << count << " frames to " << ifname
              << " (id=0x" << std::hex << can_id << std::dec
              << ", rpm=" << rpm << ", rate=" << rate_hz << " Hz)...\n";

    for (int seq = 1; seq <= count; ++seq) {
        struct can_frame frame {};
        frame.can_id = can_id;
        frame.can_dlc = 8;
        frame.data[0] = static_cast<std::uint8_t>(rpm & 0xFFU);
        frame.data[1] = static_cast<std::uint8_t>((rpm >> 8) & 0xFFU);
        const auto u_temp = static_cast<std::uint16_t>(temp_x10);
        frame.data[2] = static_cast<std::uint8_t>(u_temp & 0xFFU);
        frame.data[3] = static_cast<std::uint8_t>((u_temp >> 8) & 0xFFU);
        frame.data[4] = static_cast<std::uint8_t>(volt_mv & 0xFFU);
        frame.data[5] = static_cast<std::uint8_t>((volt_mv >> 8) & 0xFFU);
        const auto u_seq = static_cast<std::uint16_t>(seq);
        frame.data[6] = static_cast<std::uint8_t>(u_seq & 0xFFU);
        frame.data[7] = static_cast<std::uint8_t>((u_seq >> 8) & 0xFFU);

        if (::write(fd, &frame, sizeof(frame)) != static_cast<ssize_t>(sizeof(frame))) {
            std::cerr << "[GEN] write failed at seq=" << seq << "\n";
            break;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(interval_us));
    }

    ::close(fd);
    std::cout << "[GEN] Done.\n";
    return 0;
}
