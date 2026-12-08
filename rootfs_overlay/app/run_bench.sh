#!/bin/sh
# Usage: /app/run_bench.sh [rate_hz] [count] [rpm]

RATE="${1:-500}"
COUNT="${2:-1000}"
RPM="${3:-3500}"

if [ ! -x /app/vcan_gen ]; then
    echo "[ERR] /app/vcan_gen not found"
    exit 1
fi

echo "[BENCH] Running vcan_gen: rate=${RATE}Hz count=${COUNT} rpm=${RPM}"
/app/vcan_gen --rate "$RATE" --count "$COUNT" --rpm "$RPM"
echo "[BENCH] Completed. Recent kernel driver logs:"
dmesg | tail -n 5
