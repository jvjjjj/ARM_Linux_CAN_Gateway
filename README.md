# ARM64 Linux 虚拟车载/工控 CAN-IP 边缘网关（QEMU 零硬件仿真版）

![Platform](https://img.shields.io/badge/Platform-ARM64%20(QEMU%20virt)-blue)
![Kernel](https://img.shields.io/badge/Linux%20Kernel-6.6%20LTS-green)
![Language](https://img.shields.io/badge/Stack-C%20%7C%20C%2B%2B17%20%7C%20Shell%20%7C%20Python-orange)

> 在**纯软件无实体开发板**环境下（远程 Linux 宿主机 + QEMU ARM64 `virt`），从零打通 **ARM64 内核裁剪 $\to$ 静态 BusyBox Rootfs $\to$ Linux 字符设备驱动 $\to$ C++17 多线程/`epoll`/SocketCAN/TCP·UDP 网关 $\to$ Shell 自动化与宿主机压测闭环**。

---

## 1. 系统架构与数据流

```mermaid
flowchart LR
    GEN["/app/vcan_gen<br/>(模拟 CAN 报文发生器)"] -->|"SocketCAN vcan0"| EP["IO 线程: epoll_wait<br/>(非阻塞监听 vcan0 + TCP)"]
    TCPC["宿主机 TCP 客户端<br/>(127.0.0.1:18080 -> 8080)"] <-->|"0xAA 0x55 二进制帧<br/>(FrameParser 防粘包/拆包)"| EP

    EP -->|"push_drop_oldest"| Q["ThreadSafeQueue<br/>(mutex + condition_variable)"]
    Q -->|"pop_wait"| WK["Worker 解析线程<br/>(转速/温度/电压解析)"]

    WK -->|"rpm > threshold"| DRV["内核字符驱动 /dev/edge_hw<br/>(ioctl + mutex + llseek)"]
    WK -->|"UDP 遥测推流"| HOST["宿主机 Python 接收端<br/>(10.0.2.2 -> 19090)"]
```

---

## 2. 核心特性（v1.0 已落地实现）

- **ARM64 系统构建与内核裁剪**：基于 `aarch64-linux-gnu-` 工具链编译 Linux 6.6 LTS 内核，通过 `menuconfig` 启用 `CONFIG_CAN` / `CONFIG_CAN_RAW` / `CONFIG_CAN_VCAN` 与 `CONFIG_DEVTMPFS`，剔除 GPU/声卡/无线/多媒体等冗余驱动；配合静态交叉编译的 BusyBox 与 `/etc/init.d/rcS` 实现冷启动自动拉起网关。
- **Linux 字符设备驱动（`driver/edge_hw_drv.c`）**：标准 Out-of-tree Kbuild 模块，使用 `alloc_chrdev_region` + `cdev` + `class_create` / `device_create` 自动生成 `/dev/edge_hw`；通过 `struct mutex` 保护设备状态，实现 `read`、`llseek`（支持长连接反复 `lseek(0) + read()` 刷新状态）与 `unlocked_ioctl`（阈值设置、故障告警计数、统计复位）。
- **C++17 多线程与高并发网关（`app/src/`）**：
  - `SocketCanClient`：RAII 封装非阻塞 `PF_CAN` / `CAN_RAW` 套接字，支持 `CAN_RAW_FILTER` 掩码过滤（默认 `0x100~0x1FF`）。
  - `epoll` 事件循环：单 IO 线程非阻塞托管 `vcan0`、TCP `8080` 监听端口及所有已连接客户端；忽略 `SIGPIPE` 防止对端断开导致进程退出。
  - `FrameParser`：增量状态机解析 `[0xAA][0x55][cmd][len][payload][CRC16-Modbus]` 二进制帧，天然处理 TCP 粘包与半包。
  - `ThreadSafeQueue`：有界线程安全队列（带虚假唤醒谓词保护与满队列丢弃最旧帧策略），解耦采集与解析/UDP 推流线程。
- **自动化测试与压测工具链**：内置免 `can-utils` 的 `/app/vcan_gen` 发包器、`/app/run_bench.sh` 与宿主机 `tools/host_benchmark.py`（支持 TCP 粘包/拆包自动化断言及 CAN-to-UDP 吞吐/丢包率压测）。

---

## 3. 通信协议与 CAN 载荷定义

### 3.1 CAN 模拟载荷（8 字节小端序，`can_id = 0x101`）
| 字节偏移 | 类型 | 字段 | 说明 |
| :---: | :---: | :--- | :--- |
| `0..1` | `uint16_t` | `rpm` | 模拟转速（默认阈值 `3000`，超限触发驱动告警） |
| `2..3` | `int16_t` | `temp_x10` | 温度 $\times 10$（如 `425` 代表 `42.5 °C`） |
| `4..5` | `uint16_t` | `volt_mv` | 电压（单位 `mV`，如 `12400`） |
| `6..7` | `uint16_t` | `seq` | 发包序号 |

### 3.2 TCP/UDP 二进制帧格式
`[0xAA][0x55][cmd:1B][len:2B LE][payload:len B][CRC16-Modbus:2B LE]`

| `cmd` | 方向 | 名称 | Payload 说明 |
| :---: | :---: | :--- | :--- |
| `0x01` | TCP $\to$ 网关 | `SET_THRESHOLD` | `uint32_t` 新阈值（同步下发驱动 `ioctl`） |
| `0x02` | TCP $\to$ 网关 | `GET_STATUS` | 空，返回 `STATUS_RESP` |
| `0x03` | TCP $\to$ 网关 | `RESET_STATS` | 空，清零网关与驱动统计 |
| `0x10` | 网关 $\to$ UDP | `UDP_TELEMETRY` | `16B`（`can_id`, `rpm`, `temp_x10`, `volt_mv`, `alarm`, `seq`） |
| `0x80` / `0x81` / `0x82` | 网关 $\to$ TCP | `ACK` / `STATUS_RESP` / `NACK` | `STATUS_RESP` 为 `24B`（6 个 `uint32_t` 运行统计） |

---

## 4. 目录结构

```text
ARM_Linux_CAN_Gateway/
├── README.md
├── .gitignore
├── .gitattributes
├── docs/
│   └── 00_系统演进路线与v1极速搭建指南.md   # 内核裁剪、BusyBox 构建及分阶段手册
├── scripts/
│   ├── env_check.sh                        # 宿主机交叉工具链与 QEMU 依赖检查
│   ├── build_rootfs.sh                     # BusyBox + 驱动 + C++ 应用打包 initramfs
│   ├── build_all.sh                        # 一键编驱动 + C++ 交叉编译 + 打 Rootfs
│   └── run_qemu.sh                         # 启动 QEMU ARM64 virt (TCP 18080->8080)
├── rootfs_overlay/
│   ├── etc/init.d/rcS                      # 开机挂载、eth0/vcan0、insmod 与网关自启
│   └── app/run_bench.sh                    # QEMU 内一键发包压测辅助脚本
├── driver/
│   ├── edge_hw_ioctl.h                     # 内核态与用户态共享 ioctl 协议头
│   ├── edge_hw_drv.c                       # 字符设备驱动 (/dev/edge_hw)
│   └── Makefile                            # Out-of-tree Kbuild 交叉编译脚本
├── app/
│   ├── cmake/aarch64-toolchain.cmake       # CMake ARM64 交叉编译工具链
│   ├── CMakeLists.txt                      # C++17 构建配置 (默认静态链接适配 BusyBox)
│   └── src/
│       ├── main.cpp                        # epoll + 多线程网关主控
│       ├── can_client.hpp / .cpp           # SocketCAN RAII 封装
│       ├── protocol.hpp                    # 二进制帧封包与 TCP 粘包/拆包解析器
│       ├── thread_safe_queue.hpp           # 有界线程安全队列
│       └── vcan_gen.cpp                    # 轻量 vcan0 报文发生器
└── tools/
    └── host_benchmark.py                   # 宿主机粘包验证与 UDP 吞吐压测脚本
```

---

## 5. 快速上手与验证

详细内核下载、裁剪与 BusyBox 编译步骤见 [00_系统演进路线与v1极速搭建指南.md](docs/00_%E7%B3%BB%E7%BB%9F%E6%BC%94%E8%BF%9B%E8%B7%AF%E7%BA%BF%E4%B8%8Ev1%E6%9E%81%E9%80%9F%E6%90%AD%E5%BB%BA%E6%8C%87%E5%8D%97.md)。完成内核 `build/Image` 与 BusyBox 后：

```bash
# 1. 检查宿主机环境
bash scripts/env_check.sh

# 2. 一键编译驱动 (.ko)、C++17 网关与发包器，并打包 rootfs.cpio.gz
bash scripts/build_all.sh

# 3. 启动 QEMU ARM64 虚拟机（开机自动 insmod 并后台启动网关）
bash scripts/run_qemu.sh
```

**端到端自动化验证（宿主机新开终端）**：
```bash
# 验证 TCP 控制指令与粘包/拆包解析
python3 tools/host_benchmark.py --mode verify

# 启动 15s UDP 吞吐与丢包率压测（随后在 QEMU 内执行: /app/run_bench.sh 500 1000 3500）
python3 tools/host_benchmark.py --mode bench --duration 15
```

---

## 6. 演进路线（Roadmap）

- **v1.0（已完成）**：ARM64 内核裁剪 + BusyBox 自启 + 字符设备驱动 `/dev/edge_hw` + C++17 `epoll`/SocketCAN/TCP·UDP 单进程网关 + 宿主机压测脚本。
- **v2.0（规划中）**：导出定制 QEMU 设备树 `.dtb`，将驱动升级为 `platform_driver` + `timer_list`/`workqueue` + `wait_queue`/`poll` + `sysfs`；将网关拆分为 `can_edge_daemon` + `net_gateway` 双进程（Unix Domain Socket + POSIX 共享内存 IPC）。
- **v3.0（规划中）**：增加 `watchdog.sh` 进程崩溃自愈、日志轮转与模拟 TCP OTA 分片校验通道。
