#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <linux/can.h>
#include <mutex>
#include <net/if.h>
#include <netinet/in.h>
#include <string>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#include "can_client.hpp"
#include "edge_hw_ioctl.h"
#include "protocol.hpp"
#include "thread_safe_queue.hpp"

namespace {

volatile std::sig_atomic_t g_running = 1;

void signal_handler(int) {
    g_running = 0;
}

bool set_nonblocking(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool send_all(int fd, const std::uint8_t* data, std::size_t len) {
    std::size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, data + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return true;
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

int run_self_test(const std::string& dev_path) {
    std::cout << "=== ARM64 CAN-IP Edge Gateway (Self-Test) ===\n";
    std::mutex mtx;
    int counter = 0;
    std::thread t([&]() {
        std::lock_guard<std::mutex> lk(mtx);
        counter += 42;
    });
    t.join();
    std::cout << "[TEST] C++17 thread OK (counter=" << counter
              << ", pid=" << ::getpid() << ")\n";
    std::cout << "[TEST] vcan0 ifindex=" << ::if_nametoindex("vcan0") << "\n";

    int fd = ::open(dev_path.c_str(), O_RDWR);
    if (fd < 0) {
        std::cout << "[TEST] " << dev_path << " not available: "
                  << std::strerror(errno) << "\n";
        return 0;
    }

    std::uint32_t th = 2500;
    std::uint32_t can_id = 0x123;
    ::ioctl(fd, EDGE_HW_IOC_SET_THRESHOLD, &th);
    ::ioctl(fd, EDGE_HW_IOC_TRIGGER_ALARM, &can_id);

    edge_hw_status st{};
    if (::read(fd, &st, sizeof(st)) == static_cast<ssize_t>(sizeof(st))) {
        std::cout << "[TEST] /dev/edge_hw OK -> threshold=" << st.threshold
                  << ", alarm_count=" << st.alarm_count
                  << ", last_fault_can_id=0x" << std::hex
                  << st.last_fault_can_id << std::dec << "\n";
    }
    ::close(fd);
    return 0;
}

int create_tcp_listener(std::uint16_t port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int opt = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (!set_nonblocking(fd)) {
        ::close(fd);
        return -1;
    }

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr),
               sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    if (::listen(fd, 16) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

}  // namespace

int main(int argc, char* argv[]) {
    std::string can_if = "vcan0";
    std::uint16_t tcp_port = 8080;
    std::string udp_host = "10.0.2.2";
    std::uint16_t udp_port = 19090;
    std::string dev_path = "/dev/edge_hw";
    bool self_test = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--self-test") {
            self_test = true;
        } else if (i + 1 < argc) {
            std::string val = argv[++i];
            if (arg == "--can") can_if = val;
            else if (arg == "--tcp-port") tcp_port = static_cast<std::uint16_t>(std::stoi(val));
            else if (arg == "--udp-host") udp_host = val;
            else if (arg == "--udp-port") udp_port = static_cast<std::uint16_t>(std::stoi(val));
            else if (arg == "--dev") dev_path = val;
        }
    }

    if (self_test) {
        return run_self_test(dev_path);
    }

    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    // 1. Open kernel character driver (/dev/edge_hw)
    std::mutex dev_mtx;
    int dev_fd = ::open(dev_path.c_str(), O_RDWR);
    std::atomic<std::uint32_t> current_threshold{3000};
    if (dev_fd >= 0) {
        edge_hw_status st{};
        if (::read(dev_fd, &st, sizeof(st)) == static_cast<ssize_t>(sizeof(st))) {
            current_threshold.store(st.threshold);
        }
        std::cout << "[GW] Opened " << dev_path
                  << " (threshold=" << current_threshold.load() << ")\n";
    } else {
        std::cout << "[GW] Warning: " << dev_path << " unavailable ("
                  << std::strerror(errno) << "), running without driver\n";
    }

    // 2. Open non-blocking SocketCAN (vcan0, filter 0x100..0x1FF)
    SocketCanClient can;
    if (!can.open(can_if, 0x100, 0x700)) {
        std::cerr << "[GW] Fatal: cannot open SocketCAN " << can_if << "\n";
        if (dev_fd >= 0) ::close(dev_fd);
        return 1;
    }

    // 3. Open UDP telemetry socket -> host (10.0.2.2:19090)
    int udp_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in udp_dst {};
    udp_dst.sin_family = AF_INET;
    udp_dst.sin_port = htons(udp_port);
    ::inet_pton(AF_INET, udp_host.c_str(), &udp_dst.sin_addr);

    // 4. Open non-blocking TCP control listener (0.0.0.0:8080)
    int tcp_listen_fd = create_tcp_listener(tcp_port);
    if (tcp_listen_fd < 0) {
        std::cerr << "[GW] Fatal: cannot listen TCP port " << tcp_port
                  << ": " << std::strerror(errno) << "\n";
        if (udp_fd >= 0) ::close(udp_fd);
        if (dev_fd >= 0) ::close(dev_fd);
        return 1;
    }

    // 5. Setup epoll for vcan0 + TCP listener + TCP clients
    int ep_fd = ::epoll_create1(0);
    if (ep_fd < 0) {
        std::cerr << "[GW] epoll_create1 failed\n";
        ::close(tcp_listen_fd);
        if (udp_fd >= 0) ::close(udp_fd);
        if (dev_fd >= 0) ::close(dev_fd);
        return 1;
    }

    auto add_epoll = [ep_fd](int fd) {
        struct epoll_event ev {};
        ev.events = EPOLLIN;
        ev.data.fd = fd;
        return ::epoll_ctl(ep_fd, EPOLL_CTL_ADD, fd, &ev) == 0;
    };
    add_epoll(can.fd());
    add_epoll(tcp_listen_fd);

    // 6. Start worker thread (Queue -> Parse -> Driver Alarm -> UDP Telemetry)
    ThreadSafeQueue<struct can_frame> can_queue(1024);
    std::atomic<std::uint32_t> rx_can_frames{0};
    std::atomic<std::uint32_t> tx_udp_frames{0};

    std::thread worker([&]() {
        struct can_frame cf {};
        std::uint32_t seq = 0;
        while (can_queue.pop_wait(cf)) {
            if (cf.can_dlc < 6) continue;

            const std::uint16_t rpm = proto::get_u16_le(&cf.data[0]);
            const std::int16_t temp_x10 =
                static_cast<std::int16_t>(proto::get_u16_le(&cf.data[2]));
            const std::uint16_t volt_mv = proto::get_u16_le(&cf.data[4]);
            const std::uint32_t th = current_threshold.load();
            const std::uint8_t alarm_flag = (rpm > th) ? 1 : 0;

            if (alarm_flag && dev_fd >= 0) {
                std::lock_guard<std::mutex> lk(dev_mtx);
                std::uint32_t fault_id = cf.can_id & CAN_EFF_MASK;
                ::ioctl(dev_fd, EDGE_HW_IOC_TRIGGER_ALARM, &fault_id);
            }

            if (udp_fd >= 0) {
                std::vector<std::uint8_t> payload;
                payload.reserve(16);
                proto::put_u32_le(payload, cf.can_id & CAN_EFF_MASK);
                proto::put_u16_le(payload, rpm);
                proto::put_u16_le(payload, static_cast<std::uint16_t>(temp_x10));
                proto::put_u16_le(payload, volt_mv);
                payload.push_back(alarm_flag);
                payload.push_back(0);
                proto::put_u32_le(payload, ++seq);

                auto pkt = proto::build_frame(proto::Cmd::UDP_TELEMETRY, payload);
                if (::sendto(udp_fd, pkt.data(), pkt.size(), 0,
                             reinterpret_cast<struct sockaddr*>(&udp_dst),
                             sizeof(udp_dst)) > 0) {
                    tx_udp_frames.fetch_add(1);
                }
            }
        }
    });

    std::cout << "[GW] Running! CAN=" << can_if << " TCP=:" << tcp_port
              << " UDP->" << udp_host << ":" << udp_port << "\n";

    std::unordered_map<int, proto::FrameParser> tcp_clients;
    constexpr int MAX_EVENTS = 32;
    struct epoll_event events[MAX_EVENTS];

    auto handle_tcp_frame = [&](int cfd, const proto::ParsedFrame& req) {
        if (req.cmd == proto::Cmd::SET_THRESHOLD && req.payload.size() == 4) {
            std::uint32_t new_th = proto::get_u32_le(req.payload.data());
            current_threshold.store(new_th);
            if (dev_fd >= 0) {
                std::lock_guard<std::mutex> lk(dev_mtx);
                ::ioctl(dev_fd, EDGE_HW_IOC_SET_THRESHOLD, &new_th);
            }
            std::vector<std::uint8_t> ack_p;
            proto::put_u32_le(ack_p, new_th);
            auto resp = proto::build_frame(proto::Cmd::ACK, ack_p);
            send_all(cfd, resp.data(), resp.size());
        } else if (req.cmd == proto::Cmd::GET_STATUS) {
            edge_hw_status st{};
            st.threshold = current_threshold.load();
            if (dev_fd >= 0) {
                std::lock_guard<std::mutex> lk(dev_mtx);
                ::lseek(dev_fd, 0, SEEK_SET);
                ::read(dev_fd, &st, sizeof(st));
            }
            std::vector<std::uint8_t> p;
            p.reserve(24);
            proto::put_u32_le(p, st.threshold);
            proto::put_u32_le(p, st.alarm_count);
            proto::put_u32_le(p, st.last_fault_can_id);
            proto::put_u32_le(p, rx_can_frames.load());
            proto::put_u32_le(p, tx_udp_frames.load());
            proto::put_u32_le(p, static_cast<std::uint32_t>(can_queue.dropped_count()));
            auto resp = proto::build_frame(proto::Cmd::STATUS_RESP, p);
            send_all(cfd, resp.data(), resp.size());
        } else if (req.cmd == proto::Cmd::RESET_STATS) {
            if (dev_fd >= 0) {
                std::lock_guard<std::mutex> lk(dev_mtx);
                ::ioctl(dev_fd, EDGE_HW_IOC_RESET_STATS);
            }
            rx_can_frames.store(0);
            tx_udp_frames.store(0);
            auto resp = proto::build_frame(proto::Cmd::ACK);
            send_all(cfd, resp.data(), resp.size());
        } else {
            auto resp = proto::build_frame(proto::Cmd::NACK);
            send_all(cfd, resp.data(), resp.size());
        }
    };

    while (g_running) {
        int nfds = ::epoll_wait(ep_fd, events, MAX_EVENTS, 200);
        if (nfds < 0) {
            if (errno == EINTR) continue;
            break;
        }

        for (int i = 0; i < nfds; ++i) {
            const int fd = events[i].data.fd;
            if (fd == can.fd()) {
                struct can_frame cf {};
                while (can.read_frame(cf) > 0) {
                    rx_can_frames.fetch_add(1);
                    can_queue.push_drop_oldest(cf);
                }
            } else if (fd == tcp_listen_fd) {
                while (true) {
                    int cfd = ::accept(tcp_listen_fd, nullptr, nullptr);
                    if (cfd < 0) break;
                    set_nonblocking(cfd);
                    add_epoll(cfd);
                    tcp_clients.emplace(cfd, proto::FrameParser{});
                }
            } else {
                std::uint8_t buf[512];
                bool close_client = false;
                while (true) {
                    ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
                    if (n > 0) {
                        auto it = tcp_clients.find(fd);
                        if (it != tcp_clients.end()) {
                            it->second.feed(buf, static_cast<std::size_t>(n));
                            proto::ParsedFrame req;
                            while (it->second.next_frame(req)) {
                                handle_tcp_frame(fd, req);
                            }
                        }
                    } else if (n == 0) {
                        close_client = true;
                        break;
                    } else {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        close_client = true;
                        break;
                    }
                }
                if (close_client) {
                    ::epoll_ctl(ep_fd, EPOLL_CTL_DEL, fd, nullptr);
                    ::close(fd);
                    tcp_clients.erase(fd);
                }
            }
        }
    }

    std::cout << "[GW] Shutting down...\n";
    can_queue.stop();
    if (worker.joinable()) worker.join();
    for (const auto& kv : tcp_clients) {
        ::close(kv.first);
    }
    ::close(ep_fd);
    ::close(tcp_listen_fd);
    if (udp_fd >= 0) ::close(udp_fd);
    if (dev_fd >= 0) ::close(dev_fd);
    return 0;
}
