#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Compile ACTUAL host frontend with mock Linux/MMIO and real portable core.
# Native helper API is a lifecycle contract stub, not kernel networking.
set -euo pipefail
HERE=$(dirname "$(realpath "$0")")
ROOT=$(realpath "$HERE/../..")
OUT=${1:-/var/lib/shelley/work/mx-packet/host/frontend-test}
mkdir -p "$OUT/include/linux" "$OUT/include/asm" "$OUT/include/transports/mxpacket"
for name in capability compat crc32 err fs io kref module moduleparam poll random slab uaccess workqueue; do
    printf '#include "packet_kernel_shim.h"\n' > "$OUT/include/linux/$name.h"
done
printf '#include "packet_kernel_shim.h"\n' > "$OUT/include/asm/unaligned.h"
printf '#include "packet_netdev_shim.h"\n' > "$OUT/include/transports/mxpacket/netdev.h"
${CC:-cc} -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-misleading-indentation -pthread \
    -I"$OUT/include" -I"$HERE" -I"$ROOT/et-common-libs/include" \
    "$HERE/packet_frontend_test.c" -o "$OUT/frontend-test"
ASAN_OPTIONS=detect_leaks=1 "$OUT/frontend-test"
