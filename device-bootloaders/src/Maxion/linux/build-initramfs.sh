#!/bin/bash
# Minimal busybox initramfs for Linux on the ET-SoC-1 Maxion cores.
#
#   build-initramfs.sh <busybox-static-riscv64> <out.cpio> [linux-build-dir] [packet-tools-dir]
#   PACKET_TOOLS_DIR=... is an alternative explicit opt-in to the fourth argument.
#
# busybox: a static rv64gc binary, e.g. usr/bin/busybox out of Debian's
# busybox-static_*_riscv64.deb (ar x; tar xf data.tar.xz) -- the Maxion is
# rv64imafdc, no vector unit.  Uses the kernel's usr/gen_init_cpio (device nodes
# and root ownership without being root); the archive is uncompressed (the kernel
# finds the cpio magic directly, nothing to decompress).
set -euo pipefail
[ "$#" -ge 2 ] && [ "$#" -le 4 ] || { sed -n 2,13p "$0"; exit 1; }
BB=$(realpath "$1"); OUT=$(realpath -m "$2"); KB=${3:-/tmp/mx/linux-build}
TOOLS=${4:-${PACKET_TOOLS_DIR:-}}
HERE=$(cd "$(dirname "$0")" && pwd)
[ -f "$BB" ] && [ -n "$OUT" ] || { sed -n 2,12p "$0"; exit 1; }
GEN=$KB/usr/gen_init_cpio
[ -x "$GEN" ] || { echo "no $GEN: build the kernel first (build-linux.sh)"; exit 1; }
# gen_init_cpio manifests do not quote whitespace in host paths.
[[ "$BB$HERE$TOOLS" != *[[:space:]]* ]] || { echo "input paths must not contain whitespace"; exit 1; }
[[ "$OUT" != /tmp/mx/repro && "$OUT" != /tmp/mx/repro/* ]] || {
    echo "Refusing to overwrite the saved /tmp/mx/repro baseline." >&2; exit 1;
}
[[ "$OUT" != "$BB" && "$OUT" != "$HERE/init" ]] || { echo "output must not overwrite an input"; exit 1; }
T=$(mktemp -d)
trap 'rm -f "$T/spec" "$T/mxpctl" "$T/mxp-tun" "$T/tools.sha256"; rmdir "$T"' EXIT
if [ -n "$TOOLS" ] && [[ "$T" == *[[:space:]]* ]]; then
    echo "temporary tool snapshot path must not contain whitespace" >&2; exit 1;
fi
if [ -n "$TOOLS" ]; then
    TOOLS=$(realpath "$TOOLS")
    [[ "$TOOLS" != *[[:space:]]* ]] || { echo "resolved tool path must not contain whitespace"; exit 1; }
    [[ "$OUT" != "$TOOLS/mxpctl" && "$OUT" != "$TOOLS/mxp-tun" ]] || {
        echo "output must not overwrite a packet tool"; exit 1;
    }
    python3 "$HERE/validate-packet-tools.py" "$TOOLS" "$T" > "$T/tools.sha256"
fi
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
if [ -n "$TOOLS" ]; then
    # Only validated snapshots of these named executables; never glob the
    # tools tree, host binaries, test shims or a private bootstrap DT/seed.
    cat >> "$T/spec" <<SPEC
dir /usr 0755 0 0
dir /usr/bin 0755 0 0
file /usr/bin/mxpctl $T/mxpctl 0755 0 0
file /usr/bin/mxp-tun $T/mxp-tun 0755 0 0
SPEC
fi
mkdir -p "$(dirname "$OUT")"
"$GEN" "$T/spec" > "$OUT"
if [ -n "$TOOLS" ]; then
    python3 - "$T" "$TOOLS" "$OUT.manifest" <<'PY'
from pathlib import Path
import sys
stage, tools, output = map(Path, sys.argv[1:])
text = (stage / "spec").read_text()
for name in ("mxpctl", "mxp-tun"):
    text = text.replace(str(stage / name), str(tools / name))
output.write_text(text)
PY
    cp "$T/tools.sha256" "$OUT.tools.sha256"
fi
ls -la "$OUT"
