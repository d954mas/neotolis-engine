# Neotolis Engine — Technical Specification

**Version:** v0.3-consolidated (split from a single file, 2026-07)
**Status:** Architectural baseline + implementation-oriented spec
**Language target:** C17 (vendored C++ allowed behind extern "C" boundary)
**Primary runtime target:** Web / WASM + WebGL 2
**Secondary future target:** WebGPU

This spec consolidates all architectural decisions from the v0.1 overview, the v0.2
technical spec, and subsequent design sessions into one authoritative reference,
organized as one chapter per subsystem.

Language baseline is C17 for broader compiler and Emscripten toolchain support. Vendored C++ dependencies (e.g. Basis Universal transcoder/encoder) are permitted when no C alternative exists, provided they are isolated behind `extern "C"` wrappers and `enable_language(CXX)` is scoped to their subdirectory CMakeLists — not the root.

## Overview

Neotolis is a minimalist, code-first game engine. The game controls the main loop:
it defines gameplay system order, render passes, and tags, and calls engine
subsystems explicitly — the engine gives building blocks, not a pipeline.

The engine runs the frame lifecycle, stores entities/components/resources, updates
transforms, loads runtime assets from NTPACK packs asynchronously, and provides the
WebGL 2 render backend and input/platform services (audio is planned). Data flows
through a small set of composable modules: entities own hierarchy, per-kind
components hold render state, thin render items are sorted and batched by
game-chosen policy, and stable resource names show the pack assets or runtime
objects that the game puts under them.

The builder is a separate native binary that does the heavy work offline: it imports
source assets, validates compatibility, converts them to custom runtime formats, and
writes NTPACK packs with embedded manifests — the runtime loads prebuilt data with
no source-format parsers. The full picture is in
[meta/architecture-snapshot.md](meta/architecture-snapshot.md).

## Chapters

Build setup, presets, flags and check commands live in [Building and checks](../build.md).
The chapters below define engine behavior.

| File | Contents |
|---|---|
| [core/principles.md](core/principles.md) | Design philosophy and the strict engine/game ownership boundary |
| [core/scope.md](core/scope.md) | Baseline scope and explicit non-goals |
| [core/module-layout.md](core/module-layout.md) | Module directory layout and interface/impl/stub composition |
| [core/api-contracts.md](core/api-contracts.md) | Public API ownership, lifetime, and naming contract vocabulary |
| [runtime/platform.md](runtime/platform.md) | Platform layer: Web/WASM target, responsibilities, cursor, canvas/DPR handling |
| [runtime/frame-lifecycle.md](runtime/frame-lifecycle.md) | Frame order, game callbacks, fixed update loop |
| [runtime/memory.md](runtime/memory.md) | Memory categories, arenas and scoped rewind, frame scratch arena, capacity policy |
| [data/entity.md](data/entity.md) | Entity handles, generations, entity table, hierarchy |
| [data/component-storage.md](data/component-storage.md) | Sparse/dense component storage and typed component APIs |
| [data/transform.md](data/transform.md) | Transform component, hierarchy inheritance, dirty propagation |
| [render/render-components.md](render/render-components.md) | Drawable, mesh, material, sprite, text, and shadow components |
| [render/architecture.md](render/architecture.md) | Engine/game render split, backend API shape, frame observation (counters, capture, notes and markers, capture text), shape strokes, renderer classes |
| [render/items-sorting-batching.md](render/items-sorting-batching.md) | Render tags, 16-byte render items, sorting policy, batching/instancing |
| [render/shader.md](render/shader.md) | ShaderAsset interface and the four levels of shader data |
| [render/material.md](render/material.md) | Material model, vec4 params, render state ownership, draw-time texture resolve |
| [render/font.md](render/font.md) | `nt_font`: fills, glyph cache and its size, curve bands, emboldened glyphs, antialiasing padding |
| [render/context-loss.md](render/context-loss.md) | What the game and each module do when the browser takes the GPU context away |
| [render/anti-aliasing.md](render/anti-aliasing.md) | Off / FXAA / MSAA choice, `nt_postfx_present` (copy, FXAA) contract, scene-target and render-scale frame recipe |
| [assets/resource.md](assets/resource.md) | Packs, names, replacement, activators, owned asset data, asset types |
| [assets/async-loading.md](assets/async-loading.md) | Pack/asset state machines, async loading flow, retries |
| [assets/ntpack.md](assets/ntpack.md) | NTPACK flat binary pack format and parsing |
| [assets/runtime-formats.md](assets/runtime-formats.md) | Texture, mesh, font and atlas payloads: meaning and invariants; the atlas object |
| [builder/builder.md](builder/builder.md) | Builder architecture, API, codegen, caches, atlas builder |
| [io/input.md](io/input.md) | Polling input model, pointer state, keys and typed characters |
| [io/audio.md](io/audio.md) | Platform-agnostic audio module, clips, voices, JS bridge |
| [io/http.md](io/http.md) | `nt_http`: requests, timeouts, results, web/native divergences |
| [debug/logging-errors-debugging.md](debug/logging-errors-debugging.md) | Logging, asserts, errors, debug overlay, and the dev-only devapi |
| [debug/recorder.md](debug/recorder.md) | Dev-only video recorder: call placement, frame selection, audio sync, backends, devapi `record.*` |
| [skeletal/skeletal-animation.md](skeletal/skeletal-animation.md) | Skeletal animation: NSKL/NANM/NSKN assets, pose ABI, tracks, FK, GPU staging, runtime banks, skinned mesh renderer, bounds, `mix`/`override` composition; additive after v1 |
| [ui/nt-ui.md](ui/nt-ui.md) | `nt_ui`: Clay dependency contract, transforms, interaction, widgets, scroll, popups, menus |
| [ui/radial-widgets.md](ui/radial-widgets.md) | Radial widgets and the custom-attr image path rationale |
| [ui/rich-text.md](ui/rich-text.md) | Rich text: run-list, solver, decoration, effects, z-layers |
| [meta/open-questions.md](meta/open-questions.md) | Open, non-blocking future questions |
| [meta/architecture-snapshot.md](meta/architecture-snapshot.md) | Final architecture snapshot: game / engine / builder |

## Module → chapter map

Source directories under `engine/` (and the builder under `tools/builder/`) mapped to
the chapter that covers them:

Any public-header/API contract change also reads
[core/api-contracts.md](core/api-contracts.md) for the cross-cutting ownership,
lifetime, and naming vocabulary.

| Source dir | Chapter(s) |
|---|---|
| `engine/entity` | [data/entity.md](data/entity.md) |
| `engine/comp_storage` | [data/component-storage.md](data/component-storage.md) |
| `engine/transform_comp` | [data/transform.md](data/transform.md) |
| `engine/drawable_comp`, `engine/mesh_comp`, `engine/material_comp`, `engine/sprite_comp` | [render/render-components.md](render/render-components.md) |
| `engine/render`, `engine/renderers` | [render/architecture.md](render/architecture.md), [render/items-sorting-batching.md](render/items-sorting-batching.md); skinned draw (`nt_mesh_renderer_draw_skinned`): [skeletal/skeletal-animation.md, Renderer](skeletal/skeletal-animation.md#renderer) |
| `engine/graphics` | [render/architecture.md](render/architecture.md), [core/module-layout.md](core/module-layout.md) |
| `engine/sort` | [render/items-sorting-batching.md](render/items-sorting-batching.md) |
| `engine/material` | [render/material.md](render/material.md), [render/shader.md](render/shader.md) |
| `engine/resource` | [assets/resource.md](assets/resource.md), [assets/async-loading.md](assets/async-loading.md), [assets/ntpack.md](assets/ntpack.md) |
| `engine/blob` | [assets/resource.md](assets/resource.md) (owned byte objects) |
| `engine/atlas` | [assets/runtime-formats.md](assets/runtime-formats.md#atlas-atls), [builder/builder.md](builder/builder.md) (atlas builder) |
| `engine/font` | [render/font.md](render/font.md), [assets/runtime-formats.md](assets/runtime-formats.md#font-payload-font) (payload), [ui/rich-text.md](ui/rich-text.md) (decoration) |
| `engine/hash` | [assets/resource.md](assets/resource.md) (identity hashing) |
| `engine/ui` | [ui/nt-ui.md](ui/nt-ui.md) (`nt_ui`), [ui/radial-widgets.md](ui/radial-widgets.md), [ui/rich-text.md](ui/rich-text.md) (optional `nt_ui_rich` / `nt_ui_rich_fx`) |
| `engine/input` | [io/input.md](io/input.md); automation: [debug/logging-errors-debugging.md](debug/logging-errors-debugging.md) |
| *(audio — planned module, no dir yet)* | [io/audio.md](io/audio.md) |
| `engine/skeletal` | [skeletal/skeletal-animation.md](skeletal/skeletal-animation.md) (three separate CMake targets in one directory: `nt_skeletal`, `nt_skeletal_assets`, `nt_skeletal_gpu`), [assets/resource.md](assets/resource.md) (activator contract) |
| Frame storage (`nt_gfx_frame_alloc`, `engine/graphics`) | [render/architecture.md](render/architecture.md#frame-storage) (streams, alignment, capacity, upload, restore) |
| Capture notes and markers (`NT_GFX_NOTE`, `NT_GFX_MARKER_PUSH`) | [render/architecture.md](render/architecture.md#notes-and-markers) |
| `engine/http` | [io/http.md](io/http.md), [core/module-layout.md](core/module-layout.md) (swappable) |
| `engine/fs` | [assets/async-loading.md](assets/async-loading.md) (pack I/O), [core/module-layout.md](core/module-layout.md) (swappable) |
| `engine/time` | [runtime/frame-lifecycle.md](runtime/frame-lifecycle.md) |
| `engine/window`, `engine/platform`, `engine/file_dialog` | [runtime/platform.md](runtime/platform.md) |
| `tools/frame_inspector` | [render/architecture.md](render/architecture.md) ("Capture text"; pages, keys, frame compare and the windowless `query`/`--serve` commands in its `main.c`) |
| `engine/app` | [debug/logging-errors-debugging.md](debug/logging-errors-debugging.md) (time & render control), [runtime/frame-lifecycle.md](runtime/frame-lifecycle.md) |
| `engine/log`, `engine/version`, `engine/crash`, `engine/devapi`, `engine/debug_overlay`, `engine/metrics`, `engine/introspect` | [debug/logging-errors-debugging.md](debug/logging-errors-debugging.md) |
| `engine/recorder` | [debug/recorder.md](debug/recorder.md) |
| `engine/memory`, `engine/pool` | [runtime/memory.md](runtime/memory.md) |
| `engine/core` | [core/principles.md](core/principles.md), [core/api-contracts.md](core/api-contracts.md); assert policy: [debug/logging-errors-debugging.md](debug/logging-errors-debugging.md) |
| `engine/clipboard` | [core/module-layout.md](core/module-layout.md) (stub semantics example) |
| `engine/postfx` | [core/module-layout.md](core/module-layout.md) (composition, blur contract); `nt_postfx_present` (copy, FXAA): [render/anti-aliasing.md](render/anti-aliasing.md) |
| *(`engine/systems` — placeholder dir, no code)* | [runtime/frame-lifecycle.md](runtime/frame-lifecycle.md) (the game calls systems explicitly) |
| `engine/meshwire` | [assets/runtime-formats.md](assets/runtime-formats.md) (mesh wire decode), [core/module-layout.md](core/module-layout.md) (swappable pair) |
| `engine/basisu`, `engine/fpng` | [builder/builder.md](builder/builder.md) (texture encode), [core/module-layout.md](core/module-layout.md) (swappable codec-only transcoder), [assets/runtime-formats.md](assets/runtime-formats.md) (TTEX activation), [debug/logging-errors-debugging.md](debug/logging-errors-debugging.md) (frame capture) |
| `engine/math`, `engine/color`, `engine/utf8`, `engine/base64` | small utility modules — no dedicated chapter |
| `shared/include` | binary formats shared by builder + runtime (`nt_*_format.h`), the only home of their fields; meaning → [assets/ntpack.md](assets/ntpack.md), [assets/runtime-formats.md](assets/runtime-formats.md), [skeletal/skeletal-animation.md](skeletal/skeletal-animation.md); Basis codec and encode descriptor → [builder/builder.md](builder/builder.md) |
| `tools/builder` | [builder/builder.md](builder/builder.md) |

Dir names that do not predict their prefix: `engine/graphics` → `nt_gfx_*`,
`engine/memory` → `nt_arena_*` and `g_nt_mem_scratch`, `engine/postfx` → `nt_postfx_blur`, `nt_postfx_present`.
`engine/platform` has no public top-level header (web API in `web/nt_platform_web.h`).

## Task → entry point

Where a change starts, for flows that span modules (the chapter map answers the
reverse direction, file → chapter):

| Task | Entry points |
|---|---|
| Add/change a render item field | `engine/render/nt_render_defs.h` (16 B item, `_Static_assert`) → `nt_sort_by_key` / `nt_sort_by_key_then_batch` → renderer-owned batch-key helper → `nt_*_mesh_renderer_draw_list` / `nt_sprite_renderer_draw_list`. **The game builds items and chooses sort policy**, not the engine: reference `examples/bunnymark/main.c` |
| Change UI text wrapping | Wrapping itself lives in vendored Clay (`deps/clay`, `CLAY_TEXT_WRAP_*`); the engine owns only the measure callback (`engine/ui/nt_ui.c` → `nt_font_measure_n`) and the wrap mode it passes. Rich text has its own solver: `engine/ui/nt_ui_rich_text.c` |
| Touch the `.ntpack` format | Layout: `shared/include/nt_pack_format.h` (magic `NPAK`) → writer `nt_builder_finish_pack` (`tools/builder/nt_builder.c`) → reader `engine/resource/nt_resource.c` (header/version check) |
| Add builder validation | Programmer/IO errors assert (`NT_BUILD_ASSERT`, e.g. `tools/builder/nt_builder_texture.c`); content errors of atlas sprites go to the graceful channel `nt_builder_get_errors` (`tools/builder/nt_builder_atlas.c`) |
| Add a web platform entry | Convention `engine/<mod>/{interface,native,web,stub}`: the web bridge is `engine/<mod>/web/nt_<mod>_web.c` (EM_JS), e.g. `engine/window/web/nt_window_web.c` |
| Add a UI widget demo | New tab in `examples/ui_showcase` (never a new example dir) |
