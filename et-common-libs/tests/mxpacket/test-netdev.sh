#!/bin/sh
# SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
# Standalone OFFLINE suite; no Makefile/README or production-source rewriting.
set -eu
ulimit -c 0
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=${OUT:-/var/lib/shelley/work/mx-packet/native-netdev/shared-tests}
CC=${CC:-cc}
mkdir -p "$OUT/include/linux"
for h in err mutex if_arp if_ether interrupt kthread ktime netdevice sched skbuff wait; do
    printf '/* Test APIs provided by netdev_kernel_shim.h. */\n' > "$OUT/include/linux/$h.h"
done
# libc errno.h can itself include linux/errno.h: preserve actual errno values.
printf '#include <asm-generic/errno.h>\n' > "$OUT/include/linux/errno.h"
FLAGS="-std=c11 -Wall -Wextra -Werror -Wno-unused-function -g"
# shellcheck disable=SC2086
"$CC" $FLAGS -O2 -I"$OUT/include" -I"$HERE/../../include" "$HERE/netdev_test.c" -o "$OUT/netdev-native"
if ! "$OUT/netdev-native" > "$OUT/native.log" 2>&1; then cat "$OUT/native.log"; exit 1; fi
cat "$OUT/native.log"
# Non-PIE avoids intermittent ASan shadow-map placement failures on some VMs.
# shellcheck disable=SC2086
"$CC" $FLAGS -O1 -fno-omit-frame-pointer -fno-pie -no-pie -fsanitize=address,undefined -I"$OUT/include" -I"$HERE/../../include" "$HERE/netdev_test.c" -o "$OUT/netdev-sanitize"
if ! ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 "$OUT/netdev-sanitize" > "$OUT/sanitize.log" 2>&1; then cat "$OUT/sanitize.log"; exit 1; fi
cat "$OUT/sanitize.log"
# Exercise the actual CONFIG_NET=n fallback too, with strictly no core I/O.
cat > "$OUT/netdev-no-net.c" <<'END'
#include "netdev_kernel_shim.h"
#include "transports/mxpacket/netdev.h"
int main(void) {
    struct mxp_net *n = mxp_net_create(NULL, "off%d", NULL, NULL, NULL, NULL, 250);
    CHECK(IS_ERR(n) && PTR_ERR(n) == -EOPNOTSUPP);
    mxp_net_stop(NULL); mxp_net_destroy(NULL);
    puts("PASS: CONFIG_NET=n unsupported creation + NULL-safe teardown"); return 0;
}
END
# Fallback signature intentionally has unused arguments and full mock globals.
# shellcheck disable=SC2086
"$CC" $FLAGS -Wno-unused-parameter -Wno-unused-variable -DCONFIG_NET=0 -I"$HERE" -I"$OUT/include" -I"$HERE/../../include" "$OUT/netdev-no-net.c" -o "$OUT/netdev-no-net"
"$OUT/netdev-no-net" > "$OUT/no-net.log" 2>&1
cat "$OUT/no-net.log"
printf 'Artifacts: %s\n' "$OUT"
