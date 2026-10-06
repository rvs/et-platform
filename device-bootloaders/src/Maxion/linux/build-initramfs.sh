#!/bin/bash
# Minimal busybox initramfs for Linux on the ET-SoC-1 Maxion cores.
#
#   build-initramfs.sh <busybox-static-riscv64> <out.cpio> [linux-build-dir]
#
# busybox: a static rv64gc binary, e.g. usr/bin/busybox out of Debian's
# busybox-static_*_riscv64.deb (ar x; tar xf data.tar.xz) -- the Maxion is
# rv64imafdc, no vector unit.  Uses the kernel's usr/gen_init_cpio (device nodes
# and root ownership without being root); the archive is uncompressed (the kernel
# finds the cpio magic directly, nothing to decompress).
set -euo pipefail
[ "$#" -ge 2 ] && [ "$#" -le 3 ] || { sed -n 2,12p "$0"; exit 1; }
BB=$(realpath "$1"); OUT=$(realpath -m "$2"); KB=${3:-/tmp/mx/linux-build}
HERE=$(cd "$(dirname "$0")" && pwd)
[ -f "$BB" ] && [ -n "$OUT" ] || { sed -n 2,12p "$0"; exit 1; }
GEN=$KB/usr/gen_init_cpio
[ -x "$GEN" ] || { echo "no $GEN: build the kernel first (build-linux.sh)"; exit 1; }
# gen_init_cpio manifests do not quote whitespace in host paths.
[[ "$BB$HERE" != *[[:space:]]* ]] || { echo "input paths must not contain whitespace"; exit 1; }
mkdir -p "$(dirname "$OUT")"
T=$(mktemp -d)
trap 'rm -f "$T/spec"; rmdir "$T"' EXIT
cat > "$T/spec" <<SPEC
dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
nod /dev/null 0666 0 0 c 1 3
nod /dev/ttyS0 0600 0 0 c 4 64
nod /dev/hvc0 0600 0 0 c 229 0
dir /bin 0755 0 0
dir /sbin 0755 0 0
dir /proc 0755 0 0
dir /sys 0755 0 0
dir /tmp 1777 0 0
dir /etc 0755 0 0
dir /root 0700 0 0
file /bin/busybox $BB 0755 0 0
slink /bin/sh busybox 0777 0 0
file /init $HERE/init 0755 0 0
SPEC
"$GEN" "$T/spec" > "$OUT"
ls -la "$OUT"
