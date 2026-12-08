#ifndef PROTOCOL_HPP
#define PROTOCOL_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace proto {

constexpr std::uint8_t FRAME_HEAD_0 = 0xAA;
constexpr std::uint8_t FRAME_HEAD_1 = 0x55;
constexpr std::size_t MAX_PAYLOAD_LEN = 256;
constexpr std::size_t HEADER_LEN = 5;  // head(2) + cmd(1) + len(2)
constexpr std::size_t CRC_LEN = 2;
constexpr std::size_t MAX_RX_BUF_LEN = 4096;

enum class Cmd : std::uint8_t {
    SET_THRESHOLD = 0x01,
    GET_STATUS    = 0x02,
    RESET_STATS   = 0x03,
    UDP_TELEMETRY = 0x10,
    ACK           = 0x80,
    STATUS_RESP   = 0x81,
    NACK          = 0x82
};

inline void put_u16_le(std::vector<std::uint8_t>& dst, std::uint16_t v) {
    dst.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    dst.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFU));
}

inline void put_u32_le(std::vector<std::uint8_t>& dst, std::uint32_t v) {
    dst.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    dst.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFU));
    dst.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFU));
    dst.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFU));
}

inline std::uint16_t get_u16_le(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0]) |
           (static_cast<std::uint16_t>(p[1]) << 8);
}

inline std::uint32_t get_u32_le(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

inline std::uint16_t crc16_modbus(const std::uint8_t* data, std::size_t len) {
    std::uint16_t crc = 0xFFFFU;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 0x0001U) {
                crc = static_cast<std::uint16_t>((crc >> 1) ^ 0xA001U);
            } else {
                crc = static_cast<std::uint16_t>(crc >> 1);
            }
        }
    }
    return crc;
}

inline std::vector<std::uint8_t> build_frame(
    Cmd cmd, const std::vector<std::uint8_t>& payload = {}) {
    std::vector<std::uint8_t> frame;
    const std::uint16_t len = static_cast<std::uint16_t>(
        std::min<std::size_t>(payload.size(), MAX_PAYLOAD_LEN));
    frame.reserve(HEADER_LEN + len + CRC_LEN);
    frame.push_back(FRAME_HEAD_0);
    frame.push_back(FRAME_HEAD_1);
    frame.push_back(static_cast<std::uint8_t>(cmd));
    put_u16_le(frame, len);
    frame.insert(frame.end(), payload.begin(), payload.begin() + len);
    const std::uint16_t crc = crc16_modbus(frame.data() + 2, 3U + len);
    put_u16_le(frame, crc);
    return frame;
}

struct ParsedFrame {
    Cmd cmd = Cmd::NACK;
    std::vector<std::uint8_t> payload;
};

/**
 * Incremental TCP stream parser that handles sticky and fragmented packets.
 * Layout: [0xAA][0x55][cmd:1B][len:2B LE][payload:len B][crc16:2B LE]
 */
class FrameParser {
public:
    void feed(const std::uint8_t* data, std::size_t n) {
        if (n == 0) {
            return;
        }
        if (buf_.size() + n > MAX_RX_BUF_LEN) {
            buf_.clear();
        }
        buf_.insert(buf_.end(), data, data + n);
    }

    bool next_frame(ParsedFrame& out) {
        while (buf_.size() >= HEADER_LEN + CRC_LEN) {
            // 1. Synchronize on 0xAA 0x55 header
            std::size_t sync_pos = 0;
            bool found = false;
            for (; sync_pos + 1 < buf_.size(); ++sync_pos) {
                if (buf_[sync_pos] == FRAME_HEAD_0 &&
                    buf_[sync_pos + 1] == FRAME_HEAD_1) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                const bool keep_last = (buf_.back() == FRAME_HEAD_0);
                buf_.erase(buf_.begin(), buf_.end() - (keep_last ? 1 : 0));
                return false;
            }
            if (sync_pos > 0) {
                buf_.erase(buf_.begin(), buf_.begin() + sync_pos);
            }
            if (buf_.size() < HEADER_LEN + CRC_LEN) {
                return false;
            }

            // 2. Validate payload length
            const std::uint16_t len = get_u16_le(&buf_[3]);
            if (len > MAX_PAYLOAD_LEN) {
                buf_.erase(buf_.begin(), buf_.begin() + 2);
                continue;
            }
            const std::size_t total_len = HEADER_LEN + len + CRC_LEN;
            if (buf_.size() < total_len) {
                return false;  // Wait for remaining bytes
            }

            // 3. Validate CRC16-Modbus over [cmd, len, payload]
            const std::uint16_t expected_crc =
                get_u16_le(&buf_[HEADER_LEN + len]);
            const std::uint16_t actual_crc =
                crc16_modbus(&buf_[2], 3U + len);
            if (expected_crc != actual_crc) {
                buf_.erase(buf_.begin(), buf_.begin() + 2);
                continue;
            }

            out.cmd = static_cast<Cmd>(buf_[2]);
            out.payload.assign(buf_.begin() + HEADER_LEN,
                               buf_.begin() + HEADER_LEN + len);
            buf_.erase(buf_.begin(), buf_.begin() + total_len);
            return true;
        }
        return false;
    }

private:
    std::vector<std::uint8_t> buf_;
};

}  // namespace proto

#endif  // PROTOCOL_HPP
