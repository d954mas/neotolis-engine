#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/lib/toolchain.sh"

build_gamepad() {
    local preset="$1"
    shift
    cmake --preset "$preset" -B "build/_cmake/$preset-gamepad" -DNT_INPUT_MAX_GAMEPADS=4 "$@"
    cmake --build "build/_cmake/$preset-gamepad" --target gamepad_showcase
}

case "${1:-}" in
    wasm-release)
        shift
        build_gamepad wasm-release-paired "$@"
        build_gamepad wasm-release-simd "$@"
        bash scripts/package_wasm_simd.sh gamepad_showcase wasm-release-paired-gamepad wasm-release-simd-gamepad
        ;;
    wasm-analysis) build_gamepad wasm-analysis ;;
    *) echo "Usage: $0 wasm-release [cmake flags...] | wasm-analysis" >&2; exit 1 ;;
esac
