#!/bin/bash
# Build Linux for the ET-SoC-1 Maxion cores.
#
#   build-linux.sh [linux-src] [out-dir]        (defaults: /tmp/mx/linux, /tmp/mx/linux-build)
#
# Needs a 6.12.y tree (https://cdn.kernel.org/pub/linux/kernel/v6.x/) and the Ubuntu
# gcc-riscv64-linux-gnu cross compiler plus bison/flex/libssl-dev/libelf-dev/bc.
# Applies linux-etsoc1-*.patch (once), merges etsoc1-maxion.config over
# the riscv defconfig and builds arch/riscv/boot/Image (raw, uncompressed: OpenSBI fw_jump
# jumps straight into it).  The DTB is not built here: etsoc1-maxion-linux.dts takes the
# initramfs size, see et-dev/bin/et-mxlinux.
set -euo pipefail
SRC=${1:-${LINUX_SRC:-/tmp/mx/linux}}
OUT=${2:-/tmp/mx/linux-build}
HERE=$(cd "$(dirname "$0")" && pwd)
CROSS=${CROSS_COMPILE:-riscv64-linux-gnu-}
SRC=$(realpath "$SRC")
OUT=$(realpath -m "$OUT")
if [[ "$SRC" == /tmp/mx/repro || "$SRC" == /tmp/mx/repro/* ||
      "$OUT" == /tmp/mx/repro || "$OUT" == /tmp/mx/repro/* ]]; then
    echo "Refusing to modify the saved /tmp/mx/repro baseline." >&2
    exit 1
fi
mkdir -p "$OUT"
# Stable image metadata; callers may override to match another recorded build.
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-mxpacket}
export KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-offline}
export KBUILD_BUILD_TIMESTAMP=${KBUILD_BUILD_TIMESTAMP:-"2026-10-09 00:00:00 UTC"}
export KBUILD_BUILD_VERSION=${KBUILD_BUILD_VERSION:-1}
python3 "$HERE/install-packet-overlay.py" "$SRC" "$OUT"

for name in plic-keep-priorities errata; do
    patchfile="$HERE/linux-etsoc1-$name.patch"
    if patch --batch --forward --dry-run -d "$SRC" -p1 < "$patchfile" >/dev/null 2>&1; then
        patch --batch --forward -d "$SRC" -p1 < "$patchfile"
    elif ! patch --batch --reverse --dry-run -d "$SRC" -p1 < "$patchfile" >/dev/null 2>&1; then
        echo "Cannot apply or confirm $patchfile; use the documented Linux version." >&2
        exit 1
    fi
done

make -C "$SRC" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" defconfig > /dev/null
KCONFIG_CONFIG="$OUT/.config" "$SRC/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" "$HERE/etsoc1-maxion.config" "$HERE/etsoc1-maxion-packet.config" > "$OUT/merge.log"
make -C "$SRC" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" olddefconfig > /dev/null
# Fail if Kconfig changed a requested setting. Disabled symbols may disappear
# entirely when their parent menu is disabled.
python3 - "$OUT/.config" "$HERE/etsoc1-maxion.config" "$HERE/etsoc1-maxion-packet.config" <<'PY'
import re
import sys
def config(path):
    result = {}
    for line in open(path):
        match = re.fullmatch(r'(CONFIG_\w+)=(.*)\n?', line)
        disabled = re.fullmatch(r'# (CONFIG_\w+) is not set\n?', line)
        if match:
            result[match[1]] = match[2]
        elif disabled:
            result[disabled[1]] = "n"
    return result
actual = config(sys.argv[1])
requested = {}
for fragment in sys.argv[2:]:
    requested.update(config(fragment))
errors = [f"{key}: wanted {value}, got {actual.get(key, 'unset')}"
          for key, value in requested.items()
          if actual.get(key, "n") != value]
if errors:
    sys.exit("\n".join(errors))
PY

make -C "$SRC" O="$OUT" ARCH=riscv CROSS_COMPILE="$CROSS" -j"$(nproc)" Image
ls -la "$OUT/arch/riscv/boot/Image"
echo "Image: raw kernel, load 2 MiB aligned inside the memory node of etsoc1-maxion-linux.dts, entry = load address"
