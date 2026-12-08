#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KDIR="${KDIR:-$ROOT_DIR/third_party/linux}"

echo "=========================================="
echo " 一键构建: 驱动 + C++17 网关 + Rootfs"
echo "=========================================="

# 1. 构建内核驱动（若内核源码已准备）
if [ -d "$KDIR" ] && [ -f "$KDIR/.config" ]; then
    echo "[Step 1/3] 交叉编译 Linux 内核模块 (edge_hw_drv.ko)..."
    make -C "$ROOT_DIR/driver" KDIR="$KDIR"
else
    echo "[Step 1/3] 跳过驱动编译（未检测到已配置的内核目录: $KDIR）"
fi

# 2. CMake 交叉编译 C++17 应用
echo "[Step 2/3] CMake 交叉编译 C++17 网关..."
cmake -S "$ROOT_DIR/app" -B "$ROOT_DIR/app/build" \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT_DIR/app/cmake/aarch64-toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT_DIR/app/build" -j"$(nproc)"

# 3. 打包 Rootfs
echo "[Step 3/3] 打包 BusyBox Rootfs..."
bash "$ROOT_DIR/scripts/build_rootfs.sh"

echo ""
echo "[DONE] 全部构建完成！运行 bash scripts/run_qemu.sh 启动仿真。"
