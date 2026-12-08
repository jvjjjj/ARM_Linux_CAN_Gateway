#!/usr/bin/env bash
set -euo pipefail

echo "=========================================="
echo " ARM64 Linux 边缘网关 - 宿主机环境检查"
echo "=========================================="

REQUIRED_CMDS=(
    "aarch64-linux-gnu-gcc"
    "aarch64-linux-gnu-g++"
    "qemu-system-aarch64"
    "cmake"
    "make"
    "dtc"
    "bc"
    "flex"
    "bison"
    "cpio"
    "gzip"
    "python3"
)

MISSING_PKGS=()

check_cmd() {
    local cmd="$1"
    if command -v "$cmd" >/dev/null 2>&1; then
        printf "  [OK]   %-25s -> %s\n" "$cmd" "$(command -v "$cmd")"
        return 0
    else
        printf "  [MISS] %-25s\n" "$cmd"
        return 1
    fi
}

for c in "${REQUIRED_CMDS[@]}"; do
    if ! check_cmd "$c"; then
        case "$c" in
            aarch64-linux-gnu-gcc) MISSING_PKGS+=("gcc-aarch64-linux-gnu") ;;
            aarch64-linux-gnu-g++) MISSING_PKGS+=("g++-aarch64-linux-gnu") ;;
            qemu-system-aarch64)   MISSING_PKGS+=("qemu-system-arm") ;;
            dtc)                   MISSING_PKGS+=("device-tree-compiler") ;;
            *)                     MISSING_PKGS+=("$c") ;;
        esac
    fi
done

echo ""
if [ ${#MISSING_PKGS[@]} -eq 0 ]; then
    echo "所有基础工具已就绪！可以开始 Day 1 内核与 BusyBox 构建。"
else
    # 去重
    UNIQUE_PKGS=$(printf "%s\n" "${MISSING_PKGS[@]}" | sort -u | tr '\n' ' ')
    echo "检测到缺失依赖，请在 Ubuntu/Debian 服务器执行以下安装命令："
    echo ""
    echo "  sudo apt update && sudo apt install -y ${UNIQUE_PKGS}libncurses-dev libssl-dev libelf-dev"
    echo ""
    exit 1
fi
