# rtt_showcase

Render-to-texture reference: the scene renders into targets the game owns, the window presents it,
and post effects read it. It carries the engine's anti-aliasing recipe (Off / FXAA / MSAA N with a
render scale, region `anti-aliasing` in `main.c`; see
[docs/spec/render/anti-aliasing.md](../../docs/spec/render/anti-aliasing.md)) and a `nt_postfx_blur`
inset. The controls use `nt_ui` and a small local pack for the white atlas region, the sprite/text
shaders and the font.

## Build and Run

```sh
# native-debug
cmake --build build/_cmake/native-debug --target rtt_showcase
build/examples/rtt_showcase/native-debug/rtt_showcase.exe

# wasm-debug
cmake --preset wasm-debug
cmake --build build/_cmake/wasm-debug --target rtt_showcase
# serve build/examples/rtt_showcase/wasm-debug/ and open index.html
```

## Controls

| Input | Action |
|---|---|
| Off / FXAA / MSAA N buttons | Pick the anti-aliasing mode; MSAA lists the counts this GPU offers. |
| Render scale slider | Render the scene at 50–100 % of the window in 5 % steps; the label shows the scene size. |
| Blur radius slider | Gaussian blur radius of the inset, 2 to 16 px. |
| Esc | Quit on native builds. |

## Visual QA

`tools/devapi/scenarios/aa_showcase.py` picks every mode, measures the static sphere's edge, halves
the render scale and, on WebGL2, loses and restores the context. It needs a DevAPI build with the
CORE, TIME, CAPTURE, INPUT and UI groups (`NT_UI_DEBUG_TOOLS=ON`); its docstring has the commands.

By eye:

1. Off shows hard stair steps on the sphere, the cylinder and the floor lines; FXAA and MSAA
   smooth them, MSAA more with each count.
2. Below 100 % the scene softens while the UI stays sharp.
3. The bottom-right inset shows the same scene blurred; dragging `Blur radius` changes it at once.
