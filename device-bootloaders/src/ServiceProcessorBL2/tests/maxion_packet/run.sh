#!/usr/bin/env bash
# Copyright (c) 2026 Ainekko, Co.
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
tests=$(dirname "$(realpath "$0")")
repo=$(realpath "$tests/../../../../..")
out=${1:-$(mktemp -d "/tmp/maxion-packet-tests.XXXXXX")}
out=$(python3 - "$out" <<'PY'
import pathlib, sys
print(pathlib.Path(sys.argv[1]).resolve())
PY
)
case "$out/" in "$repo/"*) echo "Output must be OUTSIDE repository: $out" >&2; exit 2;; esac
mkdir -p "$out/include/esperanto"
ln -sfn "$repo/device-api/include" "$out/include/esperanto/device-apis"
cc=${CC:-gcc}
flags=(-std=c11 -O1 -g -fno-omit-frame-pointer)
if [[ ${SANITIZE:-1} != 0 ]]; then flags+=(-fsanitize=address,undefined); fi
includes=(-I"$tests/mocks" -I"$out/include" -I"$tests"
    -I"$repo/device-bootloaders/src/ServiceProcessorBL2/include"
    -I"$repo/device-api/include" -I"$repo/et-common-libs/include"
    -I"$repo/etsoc-hal/include")
python3 "$tests/generate-lifecycle.py" "$out"
python3 "$tests/generate-stop.py" "$out"
for model in mmio lifecycle arm stop; do
    source="$tests/$model-model.c"
    [[ $model != lifecycle && $model != stop ]] || source="$out/$model-model.c"
    "$cc" "${flags[@]}" "${includes[@]}" "$source" \
        "$repo/device-bootloaders/src/ServiceProcessorBL2/utils/crc32.c" -o "$out/$model-model"
    "$out/$model-model" | tee "$out/$model-model.log"
done
"$cc" "${flags[@]}" "${includes[@]}" "$tests/sizeof-dir.c" -o "$out/sizeof-dir"
"$out/sizeof-dir" | tee "$out/sizeof-dir.log"
printf 'PASS: outputs outside repository: %s\n' "$out"
