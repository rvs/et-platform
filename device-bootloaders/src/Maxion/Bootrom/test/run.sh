#!/usr/bin/env bash
# Copyright (c) 2025 Ainekko, Co.
# SPDX-License-Identifier: Apache-2.0
#
# Tests for the C Maxion boot stub.
#
# usage: test/run.sh [BOOTROM_BUILD_DIR]
#
# Always builds and runs the host unit tests (c/stub.c against a fake
# machine). With the build directory of src/Maxion/Bootrom (after building the
# maxion_boot_rom target), also runs both stub images in Unicorn and requires
# identical device traces. Set PYTHON to an interpreter with unicorn.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
src=$(dirname "$here")
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT

${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -I"$here/host" -I"$src/c" "$here/host_test.c" "$src/c/stub.c" -o "$out/host_test"
"$out/host_test"

if [ $# -ge 1 ]; then
    "${PYTHON:-python3}" "$here/emulate.py" "$1/asm/gs_maxion_bootrom.bin" \
        "$1/c/gs_maxion_bootrom.bin"
fi
