#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="$ROOT_DIR/build/Image"
ROOTFS="$ROOT_DIR/build/rootfs.cpio.gz"
CUSTOM_DTB="$ROOT_DIR/build/virt-custom.dtb"

if [ ! -f "$IMAGE" ]; then
    echo "[ERROR] 未找到内核镜像: $IMAGE"
    echo "请先编译 ARM64 Linux 内核并复制到 build/Image。"
    exit 1
fi

if [ ! -f "$ROOTFS" ]; then
    echo "[ERROR] 未找到根文件系统: $ROOTFS"
    echo "请先运行 bash scripts/build_rootfs.sh。"
    exit 1
fi

# TCP 18080(宿主机) -> 8080(QEMU)；UDP 遥测由 QEMU 主动发往 10.0.2.2:19090(宿主机)
QEMU_ARGS=(
    -M virt
    -cpu cortex-a53
    -smp 2
    -m 512M
    -nographic
    -kernel "$IMAGE"
    -initrd "$ROOTFS"
    -append "console=ttyAMA0 rdinit=/sbin/init"
    -netdev user,id=net0,hostfwd=tcp::18080-:8080
    -device virtio-net-device,netdev=net0
)

if [ -f "$CUSTOM_DTB" ]; then
    echo "[INFO] 检测到自定义设备树，加载: $CUSTOM_DTB"
    QEMU_ARGS+=(-dtb "$CUSTOM_DTB")
fi

echo "[INFO] 启动 QEMU ARM64 (退出请按 Ctrl+A 后松手再按 X)..."
exec qemu-system-aarch64 "${QEMU_ARGS[@]}"
