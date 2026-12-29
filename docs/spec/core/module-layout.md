# Module Layout

Directory layout of engine modules and the interface/impl/stub composition model
for swappable modules (log, http, gfx, basisu, meshwire, window, app, fs, clipboard).
Consumers link header-only interface targets; each executable picks exactly one
impl at link time — omission is a loud link error, enforced by CI scripts.
Includes stub semantics and runtime capability queries.

Related: [Core Principles](principles.md), [Platform Architecture](../runtime/platform.md), [Logging, Errors, Debugging](../debug/logging-errors-debugging.md)

> The tree below is the conceptual module grouping. Some leaf names differ from
> the actual source dirs (e.g. `engine/resource/`, and the builder lives at
> `tools/builder/`); the authoritative source-dir → chapter mapping is the module
> map in [index.md](../index.md).

A fixed module is a single directory with its header + TU(s).

A **swappable** module is a directory with a public interface header plus
per-platform impl subdirs (`native/`, `web/`, `stub/`); the executable picks one.
A module may omit a platform whose capability does not exist there, in which case nothing on that
platform can select it.

```text
engine/
    core/
    memory/
    log/                    # swappable
        nt_log.h
        default/            # real impl (note: "default", not "native")
        stub/
        CMakeLists.txt
    input/                  # platform-free core; window's platform pump feeds it
        nt_input.h
        nt_input_feed.h     # the feed: window pump and devapi
        nt_input.c
        CMakeLists.txt
    clipboard/              # swappable
        nt_clipboard.h
        native/  web/  stub/
        CMakeLists.txt
    fs/                     # fixed, native only
    http/                   # swappable: nt_http.h + native/ web/ stub/
    window/                 # swappable: nt_window.h + native/ web/ stub/
    app/                    # swappable: nt_app.h + native/ web/ stub/
    graphics/               # swappable: nt_gfx.h + gl/ + stub/ (real impl dir is "gl")
    basisu/                 # swappable: nt_basisu_transcoder.h + stub/ (real impl is a top-level C++ TU)
    meshwire/               # swappable: nt_meshwire.h + stub/ (+ builder-only nt_meshwire_encoder)
    renderers/              # fixed optional renderers over nt_gfx_interface
    postfx/                 # optional fixed helpers over nt_gfx_interface
    ui/
    font/
    debug_overlay/          # dev HUD — consumes nt_metrics (frame time / draw calls / user counters)
    metrics/                # L1 perf source of truth (host pushes per-frame data; overlay + perf.* read)
    platform/               # OS process/memory probes; native/ web/ (configure-time split; header is core/nt_platform.h)
    resources/
    packs/
    formats/
    audio/
    devapi/    (dev-only, NT_DEVAPI_ENABLED — see debug/logging-errors-debugging.md)
    recorder/  (dev-only, opt-in by linking; web/ and Windows native/ backends — see debug/recorder.md)

deps/
    cjson/     (vendored standalone lib, EXCLUDE_FROM_ALL; linked only by consumers)

builder/   (separate program)

game/      (game-side code)
```

## Module composition (interface / impl / stub)

Every swappable module exposes a header-only `nt_X_interface` target, declared
via `nt_declare_interface()` in `cmake/nt_module.cmake`. It carries ONLY the
public header + the engine include root — no TU, no symbols.

On each platform where the module exists, two or more concrete targets implement
that interface with identical signatures:
the real `nt_X` and the `nt_X_stub` (the web/native variant of the real impl is
selected inside `nt_X`'s own `CMakeLists.txt`).

Consumer modules link ONLY `nt_X_interface` — never a concrete impl. The
**executable** selects exactly one impl per interface in its
`target_link_libraries`, for every interface that has impls on its platform.

Omitting an impl is a LOUD unresolved-symbol link error, not a silent no-op.
Two gates enforce this:

- `scripts/check_no_real_impl_links.sh` — scans every `engine/**/CMakeLists.txt`
  and fails if any engine module links a real swappable impl (it must link the
  `_interface` instead). Re-poisoning the link graph would make stubs unreachable.
- `scripts/check_link_failure_loud.sh` — compiles a throwaway TU that calls
  `nt_log_write` but links NO `nt_log` impl, and asserts the linker reports an
  undefined reference. Proves omission fails loudly (exit 0 only when the
  expected unresolved-symbol error is observed).

`nt_input` is not swappable: it has one platform-free implementation, which the window module's
platform pump feeds and which games, tests and the devapi link directly.

Current swappable pairs: `nt_log`, `nt_http`, `nt_gfx`,
`nt_basisu_transcoder`, `nt_meshwire`, `nt_window`, `nt_app`, `nt_clipboard`.

`nt_fs` is one blocking function that reads a whole file, native only: the target is not declared under
`EMSCRIPTEN`. The browser has no filesystem, so an always-failing web backend
would only disguise a platform mistake as a load failure; a wasm link that asks
for it fails with an unknown-library error (CMake passes the
name through as `-lnt_fs`), and `fs/nt_fs.h` refuses to be included there at all.
`nt_resource` requests packs through `nt_http` on both platforms, so the executable picks `nt_http` or its stub,
and links `nt_fs` itself on native.

`nt_basisu_transcoder` is the size-motivated pair: the real impl is the C++
Basis Universal transcoder (plus the C++ stdlib on wasm), the stub keeps a
texture-less executable C-only. Its C API is a codec and nothing more —
`nt_basisu_transcoder_global_init`, `nt_basisu_info` and
`nt_basisu_transcode_chain` — speaking `nt_texture_format_t` and
`nt_basisu_codec_t`, with no GPU enum or GL constant of its own. The transcoder
session lives entirely inside `nt_basisu_transcode_chain`; the texture activator
in `nt_gfx` owns the policy (target format, staging) and hands the GL backend
finished bytes, so the backend neither links nor calls Basis. Which codecs and
compressed targets the real impl accepts is a configure-time set (the
`NT_BASISU_HAS_*` options, delivered as 0/1 definitions on `nt_shared`); the
stub is the only "no Basis at all" composition. The builder's encoder needs the
upstream LDR superset of the same translation unit, so builder-side executables
(`tools/builder`, `test_basisu_roundtrip`) link the native-only
`nt_basisu_transcoder_full` variant instead of the runtime impl — they are
executables picking an impl, not engine modules, so the no-real-impl gate does
not apply; an executable never links both variants.

`nt_meshwire` follows the same size-motivated shape: the real impl is a C port
of the meshopt index codec (stream format v1) plus the SoA re-interleave loop;
the stub keeps an executable without builder-packed meshes free of the decoder.
The encoder lives in a separate TU/target (`nt_meshwire_encoder`) linked by the
builder and the codec tests; runtime binaries never link it, so they carry no
encode code structurally. The
vendored upstream C++ codec (`deps/meshoptimizer`) is a TEST-ONLY byte-parity
reference compiled solely into `test_meshwire_diff`.

Fixed helper modules may sit above a swappable interface without selecting its
implementation. `engine/postfx` is optional and holds two helpers,
`nt_postfx_blur` and `nt_postfx_present` (copy and FXAA, [Anti-aliasing](../render/anti-aliasing.md)), one
target each. Each links `nt_gfx_interface`; each executable or test still
selects the concrete gfx implementation (`nt_gfx` or `nt_gfx_stub`) at the link
layer.

`nt_crash` is opt-in and links `nt_gfx_interface` for automatic GPU identity.
The executable chooses `nt_gfx` or `nt_gfx_stub`; headless crash capture needs
no window or gfx initialization. Gfx does not depend on crash or install its
handlers. The crash consumer borrows a stable view; it owns no GPU copy.

`nt_recorder` follows the same opt-in shape: no interface, no stub, one target
whose platform backend CMake picks; a platform without a backend defines no target. The Windows
backend reads the window through `nt_gfx`, so its executable links `nt_gfx`, not the stub.

`nt_file_dialog` has the same shape: native only, no interface or stub, built only when an
executable links it (the frame inspector does); the browser has no filesystem, so wasm defines no
target.

`engine/renderers/nt_mesh_renderer` builds `nt_mesh_renderer` once, with its
direct skinned draw (`nt_mesh_renderer_draw_skinned` and
`nt_skinned_mesh_instance_layout`) in a separate translation unit so
non-skinned builds omit it at archive link time. Skinned drawing packs
instances into gfx frame storage (or a caller-owned vertex buffer) and links
no extra ECS skin component or adapter target.
WASM `--gc-sections` discards unused CPU kernel functions. No-LTO
composition checks (`tests/submodule/skeletal`,
`scripts/check_skeletal_composition.py`, run in `check.sh --push`, CI
`native-debug`, and CI `wasm-release`) verify the five link variants and all
four archive boundaries (`nt_skeletal`, `nt_skeletal_assets`,
`nt_skeletal_gpu`, and `nt_mesh_renderer`), including per-TU isolation between
`nt_skeletal_gpu.c` and `nt_skeletal_bank.c` inside `libnt_skeletal_gpu.a`.

`nt_postfx_blur` is a gaussian blur helper, not a post-processing graph. It
borrows a ready source texture and valid temp and destination targets for each
call; their dimensions must match. The helper owns its shader stages, program
(gfx frees the program's pipeline with it), and fullscreen primitive, but it does
not allocate, destroy, or retain caller handles.
The source uses any `sampler2D` color format — the uncompressed set (`R8`,
`RG8`, `RGB8`, `RGBA8`, `RGBA16F`, `RGBA32F`), the block-compressed set
(`ETC2_RGB8`, `ETC2_RGBA8`, `BC7_RGBA`, `ASTC_4x4_RGBA`) and the sRGB formats
(`SRGB8_ALPHA8`, `SRGB8` and the compressed twins), which it reads as linear
values; integer and depth formats are invalid. `temp` and
`dest` are distinct valid targets of any color format matching the source size; channels their format
lacks are dropped, so an `R8` mask blurs through `R8` targets. The helper
samples the source `NEAREST` with clamped edges, whatever its default sampler;
taps land on texel centres. Its own passes start with the whole-target scissor, so the
caller's scissor does not affect it. The helper does not restore prior graphics
bindings. Each pass binds its direction, radius and kernel as one `Draw` uniform
block, so a host budgets 512 bytes of `frame_capacity[NT_GFX_FRAME_UNIFORM]` per
blur pass.
Blur arguments, readiness of the source and validity of the targets are preconditions
and assert when violated, as does a link failure in the helper's program. Until
that link finishes (after init and after a restore) a call validates its pass,
records nothing and returns false, leaving `dest` unwritten; true means both
passes were recorded into the frame.
Initialization and restore create in a straight line and return nothing. A loss met
on the way latches in gfx, and the next context restore calls
`nt_postfx_blur_restore_gpu` again; a backend failure on a live context asserts,
during init or restore (a failed stage, buffer or sampler) or in a begin_frame (a failed link).
While the context is lost, `nt_postfx_blur_gaussian` returns false at once.

**Why link-time, not compile-time.** Selection happens at LINK time. This
replaced the older `NT_MODULE_X` `#define` + provider-fn-ptr + weak-symbol
approach. Link-time selection keeps each consumer compiled exactly once (one
artifact reused across executables), and makes the choice explicit and
gate-enforced instead of buried in per-TU macros.

## Adding a swappable module

1. Create the interface header `nt_X.h` (public API only).
2. Declare the interface target: `nt_declare_interface(nt_X)` in the module's
   `CMakeLists.txt`.
3. Write `native/`, `web/`, `stub/` impls with identical signatures — omitting a
   platform subdir is allowed when the capability does not exist there.
4. Each executable picks exactly one impl in its `target_link_libraries`
   (the real `nt_X` or `nt_X_stub`).

## Stub semantics and capability queries

A stub is a Null Object: the API is always present, the impl is inert.

`nt_gfx_stub` implements the public `nt_gfx.h` interface directly. It does not
link the shared graphics implementation or a GPU backend, allocate resource
pools, parse shaders, or record draw state. Creation and activation return
invalid handles, validity/readiness queries return false, and draw/state calls
do nothing. Capabilities, capacities and statistics remain zero. Data views are
empty; texture-size and timer outputs are zeroed. Readback returns false without
writing pixels, and a readback buffer map returns NULL. Applying a texture set is a no-op; no program is ever ready, so
no draw is ever issued.

A headless executable owns the decision to omit graphics initialization and
renderer calls while running its gameplay systems. Linking the stub does not
make a renderer's GPU-resource preconditions valid. The stub also works without
initialization; its init/shutdown calls clear the public gfx state without
creating resources.

Tests that need live logical graphics resources select `nt_gfx_fake`, defined
only under `tests/`, instead. It combines the shared gfx implementation with
controlled backend responses, observations and failure injection. Those test
facilities are not part of the production stub. The test backend receives
sampler names explicitly from its fixture and does not parse GLSL. Shader
compilation, reflection and pixel correctness are checked against the real GL
backend.

Tests that load packs from bytes in memory link `nt_test_pack_io` in place of `nt_http`.
It is the shared part of `nt_http` over a backend
that serves those bytes, so `nt_resource` runs its real loading path.

A no-op / empty stub is safe ONLY when the caller already treats "nothing
happened" as a legitimate runtime state, not an error:

- `nt_log` — a dropped log is functionally invisible.
- `nt_clipboard` get/paste — an empty clipboard is a real state the text field
  already tolerates (paste of "" is a no-op).

A no-op stub is NOT sufficient when either:

1. the capability is user-facing, so a silent no-op looks like a bug; or
2. an operation pairs a destructive LOCAL half with the backend — e.g. cut
   deletes the selection locally AND stores it remotely; a no-op store turns cut
   into silent DATA LOSS.

For those cases there are two remedies; pick by who can act on the absence:

**Runtime capability query** — `bool nt_X_available(void)` (real → `true`,
stub → `false`), letting the caller branch: skip the destructive half, or gray
out the affordance. `nt_clipboard_available()` is the engine's example — the
text field makes Ctrl+X a no-op when it returns `false`. Use this when the
caller is code with an affordance to disable and "not available" is a
legitimate composition the game ships with.

**Loud-fail stub** — every entry point asserts (`NT_ASSERT(0 && ...)`) and
never returns in either supported mode. Use this when
hitting the stub is a build-composition BUG, not a state anyone can branch on:
the caller is a data-driven loop with no affordance to gray out, and the data
that reaches the stub should never have been shipped with it.
`nt_basisu_transcoder_stub` is the engine's example — a BASIS-compressed
texture in a pack while the stub is linked means the build packed basis content
but did not link the transcoder; the game dev must fix the composition, so the
stub traps at the first activation. No `nt_basisu_available()` query exists,
deliberately: offering one would invite masking that bug with a fallback.

Availability is a link-time/runtime fact, so it MUST be a linked symbol
(function), NEVER a `#define`. A macro is compile-time and per-TU; it cannot
differ per-executable for a consumer that is compiled once.

This matches established practice: SDL `SDL_HasClipboardText`, GLFW
`glfwVulkanSupported`, Godot `DisplayServer::has_feature(FEATURE_CLIPBOARD)`.

### Optional UI companions

`nt_ui` supplies layout, widgets and CUSTOM callback dispatch. Applications add
`nt_ui_rich` for rich text and add `nt_ui_rich_fx` only for the ready-made effect
functions they use. The rich target depends on `nt_ui_interface`; applications
explicitly select the `nt_ui` implementation too. There is no rich stub and no
central catalogue retaining unselected effects. A call to rich API without its
library fails at link time. Identity and custom effect types are available from
the rich header without linking the ready-made effects.

For static linkers that resolve archives left to right, put the rich consumer
before its UI provider: `target_link_libraries(game PRIVATE nt_ui_rich nt_ui)`.
This preserves the application's explicit implementation choice on GNU ld too.

`scripts/check_ui_composition.py <submodule-build-dir>` verifies plain, custom,
wave and full-effect compositions, plus the expected missing-rich link failure.
WASM Release verification uses final symbol maps without enabling LTO or keeping
the name section. These small executables verify linking and effect functions;
the UI and browser suites verify rendering.
