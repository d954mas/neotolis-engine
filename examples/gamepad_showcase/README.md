# gamepad_showcase

Standalone gamepad showcase and live input inspector for Neotolis Engine. Reads only the published
`g_nt_input.gamepads[]` frame just as a game would; the diagram, prompt names, Kenney CC0 glyphs,
VID/PID family detection, slot pinning and bounded history live entirely inside this example.

Built **only** when configured with `-DNT_INPUT_MAX_GAMEPADS=4` (or any count `>= 4`, up to 32; the showcase inspects slots `0..3`).
Default `NT_INPUT_MAX_GAMEPADS=0` builds and asset packs stay unchanged.

## Build and Run

### Native standalone (DevAPI OFF)

```bash
source scripts/lib/toolchain.sh
cmake --preset native-debug -B build/_cmake/gamepad-native -DNT_INPUT_MAX_GAMEPADS=4
cmake --build build/_cmake/gamepad-native --target gamepad_showcase
(cd build/examples/gamepad_showcase/gamepad-native && ./gamepad_showcase)  # ./gamepad_showcase.exe on Windows
```

For a Release build, substitute `--preset native-release -B build/_cmake/gamepad-native-release` (output in `build/examples/gamepad_showcase/gamepad-native-release/`).
Run directly on Windows with Steam exited to test standalone XInput / DirectInput controllers.

### Web standalone (DevAPI OFF)

Build the native pack first (WASM copies `build/examples/gamepad_showcase/gamepad_showcase.ntpack`):

```bash
source scripts/lib/toolchain.sh
cmake --preset native-debug -B build/_cmake/gamepad-native -DNT_INPUT_MAX_GAMEPADS=4
cmake --build build/_cmake/gamepad-native --target gamepad_showcase_pack_build

cmake --preset wasm-debug -B build/_cmake/gamepad-wasm -DNT_INPUT_MAX_GAMEPADS=4
cmake --build build/_cmake/gamepad-wasm --target gamepad_showcase
# Serve build/examples/gamepad_showcase/gamepad-wasm/ and open index.html
```

> **Note:** Live browser Gamepad API polling is tracked in #956. Until #956 lands, the web build
> renders the showcase UI, empty-state instructions, and Auto / Xbox / PlayStation style preview.

### Optional DevAPI-enabled build (native and web)

```bash
# Native with DevAPI
cmake --preset native-debug -B build/_cmake/gamepad-devapi \
  -DNT_INPUT_MAX_GAMEPADS=4 -DNT_DEVAPI_ENABLED=ON \
  -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_TIME=ON \
  -DNT_DEVAPI_GROUP_INPUT=ON -DNT_DEVAPI_GROUP_UI=ON \
  -DNT_DEVAPI_GROUP_CAPTURE=ON
cmake --build build/_cmake/gamepad-devapi --target gamepad_showcase

# Web with DevAPI (requires native pack built above)
cmake --preset wasm-debug -B build/_cmake/gamepad-wasm-devapi \
  -DNT_INPUT_MAX_GAMEPADS=4 -DNT_DEVAPI_ENABLED=ON \
  -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_TIME=ON \
  -DNT_DEVAPI_GROUP_INPUT=ON -DNT_DEVAPI_GROUP_UI=ON \
  -DNT_DEVAPI_GROUP_CAPTURE=ON
cmake --build build/_cmake/gamepad-wasm-devapi --target gamepad_showcase
```

> **DevAPI smoke:** Run the repeatable gated multi-slot sequence against either `devapi_host` or
> `gamepad_showcase` (native or web):
>
> ```bash
> python -m tools.devapi.scenarios.gamepad_demo --host-bin "$PWD/build/examples/gamepad_showcase/gamepad-devapi/gamepad_showcase"  # .exe on Windows
> python -m tools.devapi.scenarios.gamepad_demo --target web --web-dir "$PWD/build/examples/gamepad_showcase/gamepad-wasm-devapi"
> ```

## Controls & Inspector Rules

| Control | Action |
|---|---|
| `S0`–`S3` buttons or keys `1`–`4` | Pin the inspected slot. Input or drift on other slots never moves selection. |
| `Auto` / `Xbox` / `PlayStation` | Switch prompt glyph & label family. `Auto` follows the **inspected slot's** VID/PID (`054C` → PlayStation, `045E` → Xbox, unknown `(0000:0000)` → documented Xbox fallback). Manual styles change presentation only. |
| `Clear` | Clear the bounded 16-entry recent history ring. |
| `Esc` | Quit on native builds. |

- **Axes polarity:** Sticks plot inside a `[-1, +1]²` square with an inscribed unit circle (`+X` right, `+Y` down, matching `g_nt_input.gamepads[]`). Triggers show raw analog `[0..1]` pressure with zero smoothing. Raw stick drift stays visible.
- **History flags:** Per-frame button edges record one entry per `(poll, slot, button)` with exact `P`/`R`/`D` bits (`P--`, `-R-`, `PR-`, `-RD`, `PRD`), tagged with `g_nt_app.frame` — no invented intra-frame event order.

## Unit Tests

```bash
cmake --build build/_cmake/gamepad-native --target test_gamepad_showcase test_input_gamepad test_window_gamepad_native
ctest --test-dir build/_cmake/gamepad-native --output-on-failure -R '^test_(gamepad_showcase|input_gamepad|window_gamepad_native)$'
```

## Credits & Licenses

See [CREDITS.md](CREDITS.md) and `licenses/`.
