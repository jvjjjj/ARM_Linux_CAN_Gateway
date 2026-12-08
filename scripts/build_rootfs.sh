#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUSYBOX_INSTALL_DIR="${BUSYBOX_INSTALL_DIR:-$ROOT_DIR/third_party/busybox/_install}"
STAGING_DIR="$ROOT_DIR/build/rootfs_staging"
OUTPUT_IMG="$ROOT_DIR/build/rootfs.cpio.gz"

if [ ! -d "$BUSYBOX_INSTALL_DIR/bin" ]; then
    echo "[ERROR] 未找到 BusyBox _install 目录: $BUSYBOX_INSTALL_DIR"
    echo "请先按照 docs/00_系统演进路线与v1极速搭建指南.md 静态交叉编译 BusyBox，"
    echo "或通过环境变量指定路径：BUSYBOX_INSTALL_DIR=/path/to/_install bash scripts/build_rootfs.sh"
    exit 1
fi

echo "[1/5] 准备 Rootfs 暂存目录..."
rm -rf "$STAGING_DIR"
mkdir -p "$STAGING_DIR"
mkdir -p "$ROOT_DIR/build"

echo "[2/5] 拷贝 BusyBox 基础文件..."
cp -a "$BUSYBOX_INSTALL_DIR"/* "$STAGING_DIR/"

echo "[3/5] 创建标准 Linux 挂载目录..."
mkdir -p "$STAGING_DIR"/{dev,proc,sys,tmp,var/log,etc/init.d,lib/modules,app}

echo "[4/5] 叠加 rootfs_overlay、驱动模块与 C++ 应用..."
if [ -d "$ROOT_DIR/rootfs_overlay" ]; then
    cp -a "$ROOT_DIR/rootfs_overlay"/* "$STAGING_DIR/"
fi
chmod +x "$STAGING_DIR/etc/init.d/rcS" 2>/dev/null || true
chmod +x "$STAGING_DIR/app/"*.sh 2>/dev/null || true

if [ -f "$ROOT_DIR/driver/edge_hw_drv.ko" ]; then
    cp -f "$ROOT_DIR/driver/edge_hw_drv.ko" "$STAGING_DIR/lib/modules/"
    echo "  -> 已打包驱动: /lib/modules/edge_hw_drv.ko"
fi

if [ -f "$ROOT_DIR/app/build/can_edge_gateway" ]; then
    cp -f "$ROOT_DIR/app/build/can_edge_gateway" "$STAGING_DIR/app/"
    chmod +x "$STAGING_DIR/app/can_edge_gateway"
    echo "  -> 已打包应用: /app/can_edge_gateway"
fi

if [ -f "$ROOT_DIR/app/build/vcan_gen" ]; then
    cp -f "$ROOT_DIR/app/build/vcan_gen" "$STAGING_DIR/app/"
    chmod +x "$STAGING_DIR/app/vcan_gen"
    echo "  -> 已打包工具: /app/vcan_gen"
fi

echo "[5/5] 打包 initramfs -> $OUTPUT_IMG"
(
    cd "$STAGING_DIR"
    find . | cpio -H newc -o --quiet | gzip -9 > "$OUTPUT_IMG"
)

echo "[OK] Rootfs 打包完成: $(ls -lh "$OUTPUT_IMG" | awk '{print $5, $9}')"
