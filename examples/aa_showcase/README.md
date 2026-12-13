# aa_showcase

The reference anti-aliasing recipe a game copies (region `anti-aliasing` in `main.c`): one player choice
Off / FXAA / MSAA N, a render scale, game-owned scene targets (none for Off at 100 %) and a context-loss restore. The contract
and each frame step are in [docs/spec/render/anti-aliasing.md](../../docs/spec/render/anti-aliasing.md).
The scene is still, so the modes compare frame to frame.

## Build and Run

```sh
# native-debug
cmake --build build/_cmake/native-debug --target aa_showcase
build/examples/aa_showcase/native-debug/aa_showcase.exe

# wasm-debug
cmake --preset wasm-debug
cmake --build build/_cmake/wasm-debug --target aa_showcase
# serve build/examples/aa_showcase/wasm-debug/ and open index.html
```

## Controls

| Input | Action |
|---|---|
| Off / FXAA / MSAA N buttons | Pick the mode; MSAA lists the counts this GPU offers. |
| Render scale slider | Render the scene at 50–100 % of the window in 5 % steps; the label shows the scene size. |
| Esc | Quit on native builds. |

## Verification

`tools/devapi/scenarios/aa_showcase.py` picks every mode, measures the sphere's edge, halves the render
scale and, on WebGL2, loses and restores the context; its docstring has the build and run commands.
