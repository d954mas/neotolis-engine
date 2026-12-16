# Platform Architecture

Web/WASM + WebGL 2 is the sole initial target; platform is a subsystem, not a
component. The platform layer owns startup/shutdown hooks, canvas/window
integration, timing, input event forwarding, JS interop bridges, and
DPR/resize/viewport handling. Other platform backends can be added later behind
the same abstractions.

Related: [Frame Lifecycle](frame-lifecycle.md), [Module Layout](../core/module-layout.md), [Input](../io/input.md)

## Initial platform target

```
WEB / WASM + WebGL 2
```

Meaning:

- application runs in browser
- engine compiled to WASM
- rendering through WebGL 2 backend
- debugging via browser console and overlays

WebGL 2 is the sole baseline. WebGL 1 is not supported. Rationale: WebGL 2 coverage is 95%+ of devices; the remaining 5% cannot run the target content (large 3D worlds) regardless; WebGL 2 gives native instancing, UBO, NPOT textures, gl_VertexID without extension management overhead; cleaner migration path to future WebGPU.

Windows / desktop platform is not required in v0.1 but architecture must allow adding `platform_win32` or other platform backends later. All platform-specific code (window creation, input, audio, etc.) works through engine abstractions.

Platform backends use the module-composition model (interface / impl / stub); see [Module Layout](../core/module-layout.md).

## Platform layer

Platform is a **subsystem/module**, not an ECS component.

```text
platform/
    platform.h
    platform_web.c
    platform_web.h
```

Future optional additions:

```text
platform_win32.c
platform_linux.c
```

## Platform responsibilities

Platform module handles:

- application startup/shutdown hooks
- canvas/window integration
- the native GL context: `nt_window_init` creates the window with a GL 3.3 core context, makes it current and loads the GL entry points; gfx renders into it (web: gfx creates the WebGL context on the canvas)
- timing and frame delta
- input event forwarding (native: `nt_window_poll` pumps it; web: the DOM listeners `nt_window_init` registers once per page feed it as events fire)
- browser-specific bridges (JS interop)
- file/network helpers (async fetch)
- frame scheduling hook
- canvas resize / device pixel ratio handling
- orientation change handling

Platform does **not** handle:

- gameplay
- scene logic
- render passes
- material logic
- resource manifests

## File dialog

`nt_file_dialog_open(title, pattern, out, cap)` (`engine/file_dialog`, native only) shows the
system's open-file dialog over the vendored tinyfiledialogs and blocks until it closes. It
writes the chosen paths back to back, each NUL-terminated, and returns how many fit; 0 on
cancel. Paths come in the encoding `fopen` takes (the ANSI code page on Windows), so
`nt_fs` opens them; a name containing `|` comes back split. Windows uses the system dialog;
Linux needs zenity, kdialog or a similar helper and returns 0 at once without one, rather
than tinyfiledialogs' blocking console prompt. The browser has no filesystem: there is no web implementation, and
including the header in a wasm build is an error. Tools call it between frames, since the
dialog blocks the loop.

## Process probes

`core/nt_platform.h` declares process probes; `engine/platform` implements them
(`native/nt_platform_native.c`, `web/nt_platform_mem_web.c`). Modules and games
read process figures only through these calls, never through the OS directly.

- `nt_platform_memory_usage()` returns `nt_platform_mem_t`. Native: `used` is the
  resident set and `reserved` mirrors it. Web: `used` is allocator in-use bytes
  (not RSS) and `reserved` is the heap size.
- `nt_platform_cpu_usage()` returns `nt_platform_cpu_t`: user and system CPU time
  in nanoseconds, cumulative since process start and summed over all threads.
  Web builds do not declare it, because the browser exposes no process CPU time.
  Guard callers with `!defined(NT_PLATFORM_WEB)`; `NT_PLATFORM_NATIVE` excludes
  Windows.
- `nt_platform_cpu_percent(prev, cur, wall_ns)` turns two readings into load over
  the interval with a one-core base: 100 is one core fully busy, and several busy
  threads read above 100. It keeps no state; the caller stores the previous
  reading and picks the window, measured with `nt_time_nanos()`. Windows counters
  tick every ~15.6 ms, so use a window of at least ~0.5 s. Only the user+system
  total must grow: older Linux kernels can move time between the two fields. A
  zero `wall_ns` or a total going backwards asserts.

A failing OS call inside a probe asserts. Native builds support Windows, Linux
and macOS; any other OS fails to compile. Machine-wide counters, core count and
per-thread CPU time are out of scope.

## WASM bridge allocation

Allocate in C: JS reports a size, C allocates and passes the buffer for JS to
fill, as `engine/http/web/nt_http_web.c` does. If EM_JS must allocate, only
`wasmExports['malloc']` works (`Module['_malloc']` does not work with the
engine's emmalloc configuration, and bare `_malloc` fails Closure compilation);
list `malloc` in `EM_JS_DEPS`.

`nt_window_set_cursor_mode` controls the native window or the web canvas. `nt_window_poll`
publishes the lock state in `g_nt_window.mouse_lock`; motion arrives in the
[input frame](../io/input.md#cursor-modes).

## Cursor

The OS draws the cursor, so it follows the mouse at any frame rate. The game chooses it; `nt_ui`
never touches it. A cursor is a number: `NT_CURSOR_SYSTEM_*` is a shape of the OS theme,
`NT_CURSOR_GAME + i` one of `NT_CURSOR_MAX_GAME` (16) image slots.

- `nt_window_set_cursor_image` fills or replaces a slot at load: straight-alpha sRGB RGBA8, at most
  256×256, a hotspot pixel and `size`, the shown width at 100% display scale. The shown sides are at
  most 128, the browser limit. The call copies the pixels. There is no removal: slots live until
  `nt_window_shutdown`.
- `nt_window_set_cursor` chooses a cursor. The game computes one number per frame and passes it;
  a repeated number costs nothing. An empty slot asserts. The [hidden and locked
  modes](../io/input.md#cursor-modes) keep the choice.

**Size.** A cursor takes `size * display_scale` pixels on every display, as the system arrow does.
Native resamples the image by area in premultiplied alpha when the display scale changes; the browser
scales it through `image-set`. A 128-pixel image at `size` 32 stays sharp up to 400%. For pixel-exact
art, draw one image per scale and fill the slot for the current `g_nt_window.display_scale`.

`display_scale` is the factor the OS enlarges content by: 1.5 at 150%, on web `devicePixelRatio` with
the page zoom. `dpr` is the ratio of framebuffer to window pixels, capped by `max_dpr`. Windows window
units are physical pixels, so there `dpr` is 1 at any display scale.

Cursor art travels in a pack as a BLOB that the game's packer decodes to RGBA8; the runtime has no
image decoder.

**Web.** The image is a BMP blob behind `-webkit-image-set`: a canvas PNG would lose colour at low
alpha. The page CSP must allow `img-src blob:`. Limits:

- A browser without `image-set` in `cursor` (Firefox before 90) shows the arrow.
- Near the viewport edge, where the image would not fit, Chromium and Safari show the arrow, Firefox
  does for images above 32 CSS pixels.
- Replacing the shown image can flash the arrow until the browser decodes the new one.
- Chromium draws a fully transparent image opaque: use the hidden mode.

**Native.** An unavailable shape or image shows the arrow and logs a warning. macOS and Wayland take
cursor pixels as points, so the size is right and the sharpness is that of 100%; X11 reads the display
scale once at startup. The enlarged pointer of Windows accessibility settings does not enlarge game
images. Cursors never appear in captures and recordings.

## Canvas, DPR, and Viewport

Platform layer must handle:

- **Device pixel ratio (DPR):** mobile devices may have DPR 2-3x. Rendering at native resolution on high-DPR is often prohibitive. Platform should expose current DPR and allow render resolution scaling.
- **Canvas resize:** window/orientation changes must update framebuffer size. Platform detects resize events and notifies engine.
- **Input coordinate mapping:** pointer positions arrive in CSS pixels, must be mapped to canvas/framebuffer coordinates.

```c
typedef struct PlatformDisplayInfo {
    uint32_t canvas_width;      // CSS pixels
    uint32_t canvas_height;     // CSS pixels
    uint32_t framebuffer_width; // actual render pixels
    uint32_t framebuffer_height;
    float dpr;          // device pixel ratio
    float render_scale; // game-controlled quality scaling
} PlatformDisplayInfo;
```
