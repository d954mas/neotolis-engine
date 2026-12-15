#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/lib/toolchain.sh"

for preset in wasm-release-paired wasm-release-simd; do
    cmake --preset "$preset" -B "build/_cmake/$preset-gamepad" -DNT_INPUT_MAX_GAMEPADS=4 "$@"
    cmake --build "build/_cmake/$preset-gamepad" --target gamepad_showcase
done
bash scripts/package_wasm_simd.sh gamepad_showcase wasm-release-paired-gamepad wasm-release-simd-gamepad
