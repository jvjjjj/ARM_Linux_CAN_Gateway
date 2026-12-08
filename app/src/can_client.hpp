#ifndef CAN_CLIENT_HPP
#define CAN_CLIENT_HPP

#include <cstdint>
#include <linux/can.h>
#include <string>

/**
 * RAII wrapper around a non-blocking Linux SocketCAN raw socket.
 */
class SocketCanClient {
public:
    SocketCanClient() = default;
    ~SocketCanClient();

    SocketCanClient(const SocketCanClient&) = delete;
    SocketCanClient& operator=(const SocketCanClient&) = delete;

    bool open(const std::string& ifname,
              std::uint32_t filter_id = 0x100,
              std::uint32_t filter_mask = 0x700);

    int fd() const { return fd_; }

    /**
     * Reads one CAN frame.
     * Returns: 1 = frame read, 0 = EAGAIN/EWOULDBLOCK, -1 = error.
     */
    int read_frame(struct can_frame& out);

    void close_fd();

private:
    int fd_ = -1;
};

#endif  // CAN_CLIENT_HPP
