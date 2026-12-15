# Single source of truth for WASM-capable examples.
# WASM_EXAMPLES: default builds (NT_INPUT_MAX_GAMEPADS=0), sourced by build_wasm_paired.sh and package_all_simd.*.
WASM_EXAMPLES=(hello bench_shapes spinning_cube textured_quad sponza asteroids text atlas bunnymark rtt_showcase aa_showcase slice9_demo ui_3d_demo ui_showcase skeletal_showcase)
# WASM_SITE_EXAMPLES: every example published to the site and tracked in CI size history/reports.
WASM_SITE_EXAMPLES=("${WASM_EXAMPLES[@]}" gamepad_showcase)
