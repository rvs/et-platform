#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Offline mock kernel frontend test with the real shared core (no hardware).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(realpath "$HERE/../../../..")
OUT=${1:-/var/lib/shelley/work/mx-packet/guest/frontend-test}
mkdir -p "$OUT/include/linux" "$OUT/include/asm"
for name in capability delay fs io kref miscdevice module mutex of platform_device poll random slab uaccess workqueue compat; do
    printf '#include "kernel-shim.h"\n' > "$OUT/include/linux/$name.h"
done
printf '#include "kernel-shim.h"\n' > "$OUT/include/asm/timex.h"
# Deliberately stub only the native helper API; real shared core remains linked.
# Parent-owned tests exercise the actual netdev thread/queue/kernel integration.
printf '#include "netdev-shim.h"\n' > "$OUT/include/netdev.h"
${CC:-cc} -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -pthread \
    -I"$OUT/include" -I"$HERE/tests" -I"$HERE/packet-driver" \
    -I"$REPO/et-common-libs/include/transports/mxpacket" \
    "$HERE/tests/frontend-test.c" -o "$OUT/frontend-test"
ASAN_OPTIONS=detect_leaks=1 "$OUT/frontend-test"
