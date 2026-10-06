#!/bin/bash
# Build OpenSBI (generic platform) + the hello payload for the ET-SoC-1 Maxion.
#
#   ./build-opensbi.sh [opensbi-src-dir] [out-dir]
#
# Needs: a RISC-V cross compiler whose linker can create PIEs -- OpenSBI
# insists on it.  The /opt/et bare-metal toolchain (riscv64-unknown-elf, built
# by the et-platform instructions) does NOT ("-pie not supported"); Ubuntu's
# gcc-riscv64-linux-gnu package works fine (CROSS_COMPILE=riscv64-linux-gnu-,
# the default here).  Also: dtc, python3 + pyelftools (for et-mkimage).
#
# Memory map used (see etsoc1-maxion.dts, doc/MaxionBringup.md):
#   FW_TEXT_START   0x80_0420_0000  OpenSBI (2 MiB aligned, inside the 4 MiB SP DM
#                                   scratch region 0x80_0400_1000.., host BAR0 +0x1FF000)
#   +0x80000        payload (hello S-mode test, or a kernel)
#   +0x100000       FDT copied here by fw_payload
# To use another location only FW_TEXT_START and the memory@ node need to change.
set -e
OPENSBI=${1:-${OPENSBI_SRC:-/tmp/opensbi}}
OUT=${2:-$(pwd)/out}
HERE=$(cd "$(dirname "$0")" && pwd)
CROSS=${CROSS_COMPILE:-riscv64-linux-gnu-}
FW_TEXT_START=${FW_TEXT_START:-0x8004200000}
mkdir -p "$OUT"

# 0. required OpenSBI patch (shared PU PLIC: keep the source priorities), applied once
if ! grep -q PLIC_FLAG_KEEP_PRIORITY "$OPENSBI/include/sbi_utils/irqchip/plic.h"; then
    echo "applying opensbi-etsoc1-plic-keep-priorities.patch to $OPENSBI"
    sed '1,4d' "$HERE/opensbi-etsoc1-plic-keep-priorities.patch" | git -C "$OPENSBI" apply || exit 1
fi

# 1. device tree
dtc -I dts -O dtb -o "$OUT/etsoc1-maxion.dtb" "$HERE/etsoc1-maxion.dts"

# 2. hello payload (S-mode, position independent)
${CROSS}gcc -march=rv64imac_zicsr_zifencei -mabi=lp64 -nostdlib -nostartfiles -static -fno-pie -no-pie \
    -Wl,-Ttext=0 -Wl,--no-relax -Wl,--build-id=none -o "$OUT/payload_hello.elf" "$HERE/payload_hello.S"
${CROSS}objdump -d "$OUT/payload_hello.elf" | grep -q "GLOBAL_OFFSET" && { echo "payload uses the GOT -> would read link-time addresses at run time"; exit 1; }
${CROSS}objcopy -O binary "$OUT/payload_hello.elf" "$OUT/payload_hello.bin"

# 3. OpenSBI fw_payload with embedded FDT and payload
make -C "$OPENSBI" O="$OUT/opensbi" PLATFORM=generic CROSS_COMPILE="$CROSS" \
    PLATFORM_RISCV_XLEN=64 PLATFORM_RISCV_ISA=rv64imac_zicsr_zifencei PLATFORM_RISCV_ABI=lp64 \
    FW_TEXT_START=$FW_TEXT_START \
    FW_DYNAMIC=n FW_JUMP=n FW_PAYLOAD=y \
    FW_PAYLOAD_OFFSET=0x80000 FW_PAYLOAD_PATH="$OUT/payload_hello.bin" \
    FW_FDT_PATH="$OUT/etsoc1-maxion.dtb" FW_PAYLOAD_FDT_OFFSET=0x100000 \
    -j"$(nproc)"

cp "$OUT/opensbi/platform/generic/firmware/fw_payload.bin" "$OUT/"
cp "$OUT/opensbi/platform/generic/firmware/fw_payload.elf" "$OUT/"
ls -la "$OUT/fw_payload.bin" "$OUT/fw_payload.elf"
echo "fw_payload.bin: load at $FW_TEXT_START, entry $FW_TEXT_START"
echo "EEFH (MAXION_BL1 flash region) image: et-dev/bin/et-mkimage maxion $OUT/fw_payload.elf $OUT/maxion_bl1.img"
