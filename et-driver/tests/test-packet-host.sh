#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Compile ACTUAL host frontend with mock Linux/MMIO and real portable core.
# Native helper API is a lifecycle contract stub, not kernel networking.
set -euo pipefail
HERE=$(dirname "$(realpath "$0")")
ROOT=$(realpath "$HERE/../..")
OUT=${1:-/var/lib/shelley/work/mx-packet/host/frontend-test}
mkdir -p "$OUT"
# Fresh per-version trees prevent stale headers from masking a missing include.
# Poison the wrong path so host system headers cannot accidentally satisfy it.
for version in 5.15.0 6.8.0 6.11.0 6.12.0 7.0.0; do
    BUILD=$(mktemp -d "$OUT/linux-$version.XXXXXX")
    mkdir -p "$BUILD/include/linux" "$BUILD/include/asm" "$BUILD/include/transports/mxpacket"
    for name in capability compat crc32 err fs io kref module moduleparam poll random slab string uaccess workqueue; do
        printf '#include "packet_kernel_shim.h"\n' > "$BUILD/include/linux/$name.h"
    done
    IFS=. read -r major minor patch <<< "$version"
    code=$(( (major << 16) + (minor << 8) + patch ))
    printf '#define KERNEL_VERSION(a,b,c) (((a) << 16) + ((b) << 8) + (c))\n#define LINUX_VERSION_CODE %s\n' "$code" > "$BUILD/include/linux/version.h"
    if (( code >= (6 << 16) + (12 << 8) )); then
        good=linux; bad=asm
    else
        good=asm; bad=linux
    fi
    printf '#include "packet_unaligned_shim.h"\n' > "$BUILD/include/$good/unaligned.h"
    printf '#error Wrong unaligned header for mock Linux %s\n' "$version" > "$BUILD/include/$bad/unaligned.h"
    printf '#include "packet_netdev_shim.h"\n' > "$BUILD/include/transports/mxpacket/netdev.h"
    echo "=== mock Linux $version ($good/unaligned.h only) ==="
    ${CC:-cc} -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
        -Wall -Wextra -Werror -Wno-unused-parameter -Wno-misleading-indentation -pthread \
        -I"$BUILD/include" -I"$HERE" -I"$ROOT/et-common-libs/include" \
        "$HERE/packet_frontend_test.c" -o "$BUILD/frontend-test"
    ASAN_OPTIONS=detect_leaks=1 "$BUILD/frontend-test"
done
