#include "can_client.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

SocketCanClient::~SocketCanClient() {
    close_fd();
}

void SocketCanClient::close_fd() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool SocketCanClient::open(const std::string& ifname,
                           std::uint32_t filter_id,
                           std::uint32_t filter_mask) {
    close_fd();

    fd_ = ::socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd_ < 0) {
        std::cerr << "[CAN] socket(PF_CAN) failed: "
                  << std::strerror(errno) << "\n";
        return false;
    }

    int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags < 0 || ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK) < 0) {
        std::cerr << "[CAN] fcntl(O_NONBLOCK) failed: "
                  << std::strerror(errno) << "\n";
        close_fd();
        return false;
    }

    if (filter_mask != 0) {
        struct can_filter rfilter {};
        rfilter.can_id = filter_id;
        rfilter.can_mask = filter_mask;
        if (::setsockopt(fd_, SOL_CAN_RAW, CAN_RAW_FILTER,
                         &rfilter, sizeof(rfilter)) < 0) {
            std::cerr << "[CAN] setsockopt(CAN_RAW_FILTER) failed: "
                      << std::strerror(errno) << "\n";
            close_fd();
            return false;
        }
    }

    struct ifreq ifr {};
    std::strncpy(ifr.ifr_name, ifname.c_str(), IFNAMSIZ - 1);
    if (::ioctl(fd_, SIOCGIFINDEX, &ifr) < 0) {
        std::cerr << "[CAN] ioctl(SIOCGIFINDEX, " << ifname << ") failed: "
                  << std::strerror(errno) << "\n";
        close_fd();
        return false;
    }

    struct sockaddr_can addr {};
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (::bind(fd_, reinterpret_cast<struct sockaddr*>(&addr),
               sizeof(addr)) < 0) {
        std::cerr << "[CAN] bind(" << ifname << ") failed: "
                  << std::strerror(errno) << "\n";
        close_fd();
        return false;
    }

    return true;
}

int SocketCanClient::read_frame(struct can_frame& out) {
    ssize_t n = ::read(fd_, &out, sizeof(out));
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        return -1;
    }
    if (n != static_cast<ssize_t>(sizeof(out))) {
        return 0;
    }
    return 1;
}
