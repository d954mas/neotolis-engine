# Resource System

Two-level resource registry: `NtAssetMeta` per pack asset, `NtResourceSlot` per
requested resource_id, stable `nt_resource_t` indices, and priority-stacked
packs where the best ready entry is published. Covers resolve callbacks, owned
asset data, virtual packs, asset types with the NT_ASSET_FONT and
NT_ASSET_ATLAS binary formats, placeholder policy, and `nt_hash` identity hashing.

Related: [Async Loading](async-loading.md), [Pack Format](ntpack.md), [Builder Architecture](../builder/builder.md)

## Optional measurements and resident bytes

`NT_RESOURCE_TIMING_ENABLED` is independent of metrics, DevAPI and UI. CMake
uses OFF by default, Debug presets and `native-release-test` use ON, and
production Release presets use OFF. For performance comparisons use Release
with this flag explicitly ON. The `nt_resource` target publishes the numeric
0/1 definition. The public header and API are independent of it; only the
implementation requires the flag to be defined.

| Getter | Last completed work, in milliseconds |
| --- | --- |
| `nt_resource_get_last_parse_ms()` | One `nt_resource_parse_pack()` call, including the checksum, registration and owner translation |
| `nt_resource_get_last_activate_ms()` | The activation phase of the last initialized step, including scans and canonical-owner CPU activator calls |
| `nt_resource_get_last_step_ms()` | The last initialized `nt_resource_step()` through resolve completion |

Direct parse calls and recoverable failures replace the parse result. Multiple
parses in one step retain the last result, not a sum. A step without parsing,
including a blob re-download that reuses registered assets, preserves it.
Step/activation results update even on passes without activations. An inactive
step remains a no-op. Results start at zero and reset at shutdown/init.
Activation and any parses performed by a step are
nested in step. Do not add nested durations. Step excludes network waiting and
separately executing Web callbacks; activation does not measure GPU completion.

OFF removes the three diagnostic result fields and additional clock reads,
including the activation duration used by the INFO log; timing getters return
zero. Budget and retry clocks retain their operational purpose.
There is no measurement history, per-asset timer or diagnostic allocation.
The host may forward values to its existing metrics collector; the last parse
must not be reported as the cost of every frame. JS memory peaks and JS-to-WASM
copy time belong to an external benchmark, not this producer.

`nt_resource_get_resident_blob_bytes()` sums resident pack blobs on demand, once
per pack and caller-owned included; it works with timing OFF. Evicted and virtual
packs contribute zero. It is not registry storage, I/O buffers, runtime CPU/GPU
assets or process memory.

Owned FONT and BLOB data have separate construction and steady-state costs. With
source pack size P and owned payloads totaling C (each font's merged copy of
its fills, one per canonical BLOB), those bytes occupy P + C while the pack is
resident and C after byte eviction. BLOB aliases share their canonical copy;
separate font objects own separate payloads. Glyph caches, GPU textures, registry
storage and allocator overhead are additional. A font fill temporarily holds
the caller's new bytes, the font's old copy and the merged copy.

## Core concepts

- `publication_epoch`: monotonic counter that changes when the published view of any slot changes

- `resource_id`: 64-bit xxHash of asset path (`nt_hash64_t`) — stable resource identity
- `NtAssetMeta`: per-asset metadata entry (one per asset per pack)
- `NtResourceSlot`: per unique resource requested by game code — holds the published handle
- `nt_resource_t`: stable 32-bit slot index — what game code holds and passes around

Two-level system:
- **Assets** (MAX_ASSETS): metadata from all packs. Same resource_id can appear in multiple packs.
- **Slots** (MAX_SLOTS): unique resources requested by game. One slot per resource_id, holds the published handle.

A slot publishes the highest-priority READY asset for its resource_id; among equal priorities the
latest mount wins.

## ResourceId

`resource_id` is a `uint64_t` xxHash (XXH64) of the asset path, wrapped in `nt_hash64_t` for type safety. Game code obtains it via `nt_hash64_str("path")`. The `nt_hash` module provides centralized hashing for both builder and runtime. The registry uses resource_id to match assets across packs and resolve priority.

## Stable resource handles

`nt_resource_t.id` is a `uint32_t` slot index; zero is invalid. The first request
of a nonzero resource_id allocates a slot, and repeated request/find calls return
that same index through unmount, provider changes, reload and remount. Find never
allocates. A slot keeps the type it was first requested with; the resolve pass
asserts when a mounted entry of that id has another type. Requested slots are never recycled until resource shutdown: there is
no generation or free queue. After shutdown all handles are invalid; the game
requests fresh handles after reinit. Equal numbers across registry lifetimes do
not imply the same resource. Asset records and GPU/material/entity pools retain
their independent reuse rules and generations where applicable.

`NT_RESOURCE_MAX_SLOTS` (default 2048) counts all unique names requested during
the registry lifetime, including dependent requests from post-resolve callbacks.
It is a preallocated capacity; exhausting it asserts. Slot-map indices, counts
and allocated-prefix scans use uint32_t. The compile-time range is
`1..UINT32_MAX / 2` because the map has two buckets per slot; actual arrays must
also fit the target address space. Unmount frees asset records, not requested slots.

Accessors reject zero and unallocated indices with their documented empty results.
`nt_resource_get()` returns the current published runtime handle.
`nt_resource_is_ready()` means the published winner is usable under its asset
type's contract, not merely that a runtime handle exists somewhere in the stack.
For textures, READY does not verify GPU storage allocation or upload success;
texture creation does not poll GPU errors.

Typed wrappers (MeshHandle, TextureHandle) live outside nt_resource — game code or future phases.

`nt_resource_publication_epoch()` exposes a monotonic change counter for systems that want to skip work when published slot data has not changed.

## AssetMeta stability

**Unmount** removes asset entries (resource_id = 0) — slots are recycled for new packs. **Unload** clears runtime handle/state but preserves metadata — enables fast reload without re-parsing.

`nt_resource_evict` releases only bytes loaded through resource-managed FS/HTTP I/O.
Direct `nt_resource_parse_pack` borrows the caller's bytes without copying; the
registry retains that pointer until unmount/shutdown regardless of an eviction request. The caller keeps those bytes valid and unchanged for that lifetime. They start at a 4-byte aligned address: activation reads assets in place.

Eviction clears only the pack blob bytes. Already-activated assets keep `state == READY` and their
`runtime_handle`, and a published slot stays usable: every activator copies, decodes or uploads what
it keeps.

Eviction runs at the end of `nt_resource_step`, after activation and all resolve/
post-resolve passes. The activation cursor keeps bytes resident through budget
carryover. One eviction-intent bit also releases future rereads at that boundary.
READY/FAILED owners do not retain bytes. Every file type except FONT and ATLAS_PAGE requires a
registered activator; those entries are raw inputs skipped by activation.
Explicit unmount removes a pack even while activation is pending.

## Registry state split

Layouts live in `engine/resource/nt_resource_internal.h` (not public API — do not
mirror them here). The contract is the SPLIT, not the fields:

- **`NtAssetMeta`** — one record per asset per mounted pack: identity
  (`resource_id`), where the bytes are (`pack_index`, `offset`, `size`), and a
  direct `owner_asset` index. Owners reference themselves;
  aliases reference a canonical record in the same pack. Only the owner has
  authoritative activation state and runtime handle; aliases read through it.
  Payload headers retain their own format versions.
- **`NtResourceSlot`** — one persistent record per unique resource_id the game
  asked for. Holds what the game currently sees (`runtime_handle`, `state`) and the published
  winner's identity (`resolve_asset_idx`). Change detection compares these published fields before
  replacing them with the next winner.
- **`NtResolveTemp`** — per-slot scratch valid only inside one resolve pass, in
  a preallocated module array separate from the published slot state. The array
  is cleared before each pass; resolve runs only when `needs_resolve` is set.
  It carries the winning candidate and the post-resolve callback flag the pass consumes.

`nt_resource_get_state()` and `nt_resource_is_ready()` report the published state.

### Resource callback contract

Activate/deactivate and post-resolve callbacks must not change
resource lifecycle or registrations: init/shutdown/step, mount/unmount/load/parse,
register/unregister, restore_gpu, or type registration. A change
to activation eligibility could rewind a cursor that the active traversal then
overwrites with its own progress.

For resource access, callbacks may use their arguments and APIs explicitly marked
callback-safe, such as `nt_resource_find`. Only post-resolve may additionally
request slots and use get-style accessors after publication. Calls into other
engine modules follow those modules' own contracts.

### Startup type registration

`nt_resource_register_type(type, desc)` copies one complete `nt_resource_type_desc_t`
into the registry's type table. The descriptor pointer is borrowed only for the
call. Its fields are `activate`, `deactivate` and `on_post_resolve`.

Register each type once after resource init and before the first successful
file or virtual mount. That first mount closes type registration until resource
shutdown/init, even if every pack is later unmounted. Repeated registration
asserts, including an identical description. No replace, freeze or finalize API
exists; parsing and publication do not change type descriptions.

Atlas init (`nt_atlas_init`) and skeletal assets init (`nt_skeletal_assets_init`) register their own descriptions. The game registers the gfx and BLOB
activators it uses before mounting packs. Font init is independent of the registry.
Simple virtual providers use the empty default without explicit registration.
Packs are trusted output of the engine builder. Before an activator runs, the
resource core asserts the payload's common `{u32 magic; u16 version}` prefix and
its header size against the asset type's format; a mismatch means a stale pack
that needs a rebuild. An activator asserts only the structure its views address
(sizes, counts, indices, layout). It returns 0, and the asset becomes FAILED with
a lower-priority pack still published, only for device or build limits such as a
texture above the GPU's maximum size or a lost context.

Every file asset type except FONT and ATLAS_PAGE requires a configured activator, including
BLOB. Missing one asserts during parse.
FONT has no resource object: its common header is checked by `nt_font_fill`. ATLAS_PAGE has none
either: its atlas's activator reads it through `nt_resource_sibling_bytes`.
An unknown manifest type asserts: the manifest is builder output.

Registration requires an initialized registry, a valid type-table index, a non-NULL
descriptor and a type with activation (FONT and ATLAS_PAGE assert). Validation precedes
registration, so an invalid description leaves the type available for a valid first registration.
Callbacks stay for the registry lifetime.

### Post-resolve callback

```c
typedef void (*nt_post_resolve_fn)(const uint8_t *data, uint32_t size, nt_resource_t handle, uint32_t runtime_handle);
```

`on_post_resolve` fires once per new publication of a slot: when its published asset identity or
`runtime_handle` changes (a new winner, re-activation after unmount/remount or
`nt_resource_restore_gpu`). It runs after the resolve iteration finishes and may call `request` /
`find` / `get` style accessors under the callback contract above. `data` borrows the winner's pack
bytes, NULL for a virtual winner or an evicted blob; it is valid only during the call and is never
freed or mutated. Placeholder substitution does not fire it: placeholders are visual fallbacks, not
real winners.

`resource_step()` may run more than one resolve pass in the same frame when `on_post_resolve` work
creates new slots that need resolution. The pass count is bounded.

### Owned asset data

An activator turns the payload into a self-contained runtime object and never reads the pack blob
again. MESH
owns GPU buffers; the skeletal types (`NSKL`, `NSKN`, `NANM`,
`nt_skeletal_assets` in `engine/skeletal`) own one CPU allocation per canonical asset (NANM: the
decoded clip, not the payload).
BLOB owns its payload bytes. ATLAS owns one allocation for its regions and geometry plus its page
textures.
Aliases share their canonical owner's object.

`nt_resource_evict` requests byte release at the end of step, after activation
and all resolve/post-resolve passes complete. Requested resources do not retain their source blob. Caller-owned
bytes passed to `nt_resource_parse_pack` remain borrowed until unmount or
shutdown and are never evicted by the registry.

Explicit file-pack unmount (`nt_resource_unmount`) and GPU restore
(`nt_resource_restore_gpu`) deactivate affected canonical runtime objects once,
whereas virtual `nt_resource_unregister` and virtual unmount never deactivate
caller-owned runtime objects. In all three cases, any resource slot whose
published winner was released or retired immediately clears
`runtime_handle` and `resolve_asset_idx` (resetting its state to `REGISTERED`
and bumping `publication_epoch` so `nt_resource_is_ready()` immediately returns
false before the next `nt_resource_step()`), and any non-ready texture slots
holding a revoked placeholder texture's substituted `runtime_handle` are also
cleared to `0`. Unmount releases its asset records and pack data.

`nt_blob` owns a fixed-capacity generational pool independent of the registry.
The game calls `nt_blob_init(max_blobs)` and registers `nt_blob_activate` /
`nt_blob_deactivate` for BLOB packs. `nt_blob_create` copies caller bytes,
`nt_blob_read` returns an immutable view until destroy or module shutdown,
and `nt_blob_destroy` frees it. An empty BLOB has a valid handle and {NULL, 0}
view. Stale reads/destroys and pool/OOM failures assert; destroying zero is a no-op.
The resource registry shuts down before the BLOB pool so deactivation can finish.

## GPU context loss recovery

`nt_gfx_begin_frame`, the first gfx call of each host iteration, restores the
context and sets `g_nt_gfx.context_restored` until the next begin_frame. Detection
follows the browser's loss events, so a loss and restore between two iterations
still takes this path
([frame observation](../render/architecture.md#frame-observation)). The game
sees the flag before its resource step and before it builds anything for the
iteration, so no render decision of the iteration describes the dead context.

At the start of the iteration, right after `nt_gfx_begin_frame` and before the
frame's first pass, `nt_resource_step()` and `nt_font_step()`, when
`context_restored` is true, the game:

- destroys its own `nt_program_t` handles and sets each handle variable to
  `NT_PROGRAM_INVALID`. Destroying a stale non-zero handle asserts
- calls the restore entry point of every active GPU-owning module, and destroys and
  recreates its own GPU objects
- calls `nt_resource_restore_gpu()` once

It then runs its resource step and renders the iteration normally. Assets that
are not ready yet are handled by the normal readiness gates, as during loading.

Program destruction and renderer restoration may occur in either order.
Destroying a program destroys its pipelines, destroying a pipeline never consults
its program, and restore entry points discard queued work without flushing:
work queued before the loss names pipelines and vertex inputs the loss freed.

No step needs pool headroom over the steady state: every rebuild destroys before
it recreates, whether it is a renderer relinking inside its own restore entry
point or `nt_program_ref_drop` freeing a dead handle before `nt_program_ref_update` links again.

Restore entry points leave never-initialized or explicitly shut-down modules
untouched, so a game may call all of them without activating unused renderers.

`nt_shape_renderer`, `nt_postfx_blur` and `nt_postfx_present` own their programs and relink embedded
sources inside their restore entry points. Until those links finish (at startup and
after a restore), shape flush drops its queued shapes, `nt_postfx_blur_gaussian`
validates its pass, records nothing and returns false, leaving `dest` unwritten, and
the `nt_postfx_present` draws record nothing; while only the FXAA program links, its FXAA draw presents
the copy. A loss during a restore latches in
gfx, and the next context restore calls the entry points again; owners keep no
retry state. `nt_mesh_renderer`, `nt_sprite_renderer`, and `nt_text_renderer` borrow game material programs:
the game relinks them. The
mesh, sprite and text renderers have no restore entry point: they
own no buffer, they ask gfx for their pipelines again (the loss freed them), the sprite and text vertex-input
caches validate on lookup and recreate what the loss freed, and meshes make
their vertex inputs again on first use
([render architecture, Vertex inputs](../render/architecture.md#vertex-inputs)).
Frame storage needs no game restore: the `nt_gfx_begin_frame` that restores the
context makes new frame buffers, and that frame's allocations reach them.
Draw entry points that check handles before gfx (`nt_mesh_renderer_draw`,
`nt_mesh_renderer_draw_skinned`, `nt_mesh_renderer_draw_list`,
`nt_postfx_blur_gaussian`, `nt_postfx_present_copy`, `nt_postfx_present_fxaa`) return at
once while `g_nt_gfx.context_lost`, so a game may keep calling them through a loss,
including after a restore that met a second loss and left handles 0.
`nt_sprite_renderer_set_material` accepts a material whose relink met that loss;
its emits draw nothing until its new program is ready.

Every restore entry point is an inactive no-op and returns void. GPU creation
inside it runs in a straight line: a loss latches in gfx and the next context
restore calls it again, and a failure on a live context asserts.

Materials survive teardown and retain their old program handles. Destroying a
program bumps its slot generation, so `nt_gfx_program_ready(info->program)`
reports false. Material handles remain unchanged; ECS components, the UI context,
and game-side structures need no re-binding.

`nt_resource_restore_gpu` retires every canonical file-pack entry of a GPU type,
FAILED included. The engine fixes the GPU types per asset type: MESH, TEXTURE,
SHADER_CODE and ATLAS, whose registrations need a `deactivate` (a restore that retires a READY
object without one asserts). For each entry: a READY object is deactivated (destroying a dead gfx handle skips
the backend), the entry returns to activation, and its published slots clear at
once. Activation is eager, so every such entry of an open pack is rebuilt, under
the normal activation budget. ATLAS is a GPU type too: it owns its page textures, so a restore
destroys the object and activation builds a new one, with a new handle. A font retains its own
compact payload and has no resource object; BLOB and skeletal objects are CPU-only. None of them is
retired or rebuilt. `nt_font_step` rebuilds glyph
textures locally; call it after `nt_gfx_begin_frame` and before any render pass.
No refill or source reread is needed.

A restore schedules a reread only for evicted packs that hold GPU entries.
A reread must match the retained size and checksum, or it asserts; the checksum
covers the manifest. A reread that finds no free I/O slot is a failed attempt
under the retry policy, so one restore may reread more packs than there are slots.
An evicted empty, FONT-only or CPU-only pack remains evicted. Ready objects of CPU
types remain intact.

Programs from file-backed stages come back as the resource step re-activates
their stages from `NT_ASSET_SHADER_CODE` within its activation budget, starting
with the restored iteration's own step. The game links a new program once both
stages resolve and assigns it with `nt_material_set_program`. Assigning the same handle
is a no-op, so each material may be gated on its own program every frame without
an assignment latch. A resident pack can
re-activate on the next step within the activation budget; an evicted pack must
re-download first. Rebuild resource-dependent render state after publication.

The mesh, sprite and text renderers skip a material whose program is not ready
(still linking, or lost). The skip is normal runtime state, not a
caller error: `nt_sprite_renderer_set_material` asserts only that a program was
assigned, and its emits draw nothing until the program is ready.
`nt_text_renderer_set_material` also asserts only assignment, not liveness; the
game stops feeding it once its program gate goes false. During the UI walk, `nt_ui` calls
those setters for declared widgets, so gate widget declarations on program
availability.

`nt_resource_restore_gpu()` skips virtual packs. A game-owned GPU object published
through a virtual pack must be destroyed, recreated from game-owned source data,
and published again with `nt_resource_register()`.

Render targets and their attachment textures are game-owned: a loss frees the
targets and leaves the textures as husks, and after restore the game destroys
the husks, makes new textures and targets, and redraws their contents; see
[API contracts: Render-target handles](../core/api-contracts.md#render-target-handles).

## Pack lifetime (mount / unmount)

Asset lifetime is **explicit pack-level mount/unmount, owned by the developer** —
there is **no refcounting by design** (declined: it hides lifetime instead of
expressing it; see api-contracts "Do not introduce refcounting"). Group assets by
lifetime: level assets go in level packs, mounted on enter and unmounted on
leave.

## Virtual packs

Game code can create virtual packs to register runtime-created resources (procedural textures, generated meshes) into the registry. Virtual pack assets participate in priority stacking identically to file pack assets. Unmount clears registry entries but does not destroy resources — game owns them.

```c
nt_resource_create_pack(pack_id, priority);
nt_resource_register(pack_id, resource_id, asset_type, runtime_handle);
nt_resource_unregister(pack_id, resource_id);
```

Register/unregister assert a nonzero resource_id. Unregister applies only to
virtual packs; file entries leave together on unmount. Re-registering an existing
virtual name updates its runtime handle without allocating; changing its asset
type asserts before mutation. Virtual records own their
registry identity, while the game retains ownership of their runtime objects.

## Shared runtime objects and free slots

The builder writes canonical ownership into the manifest. Compatible names with
identical encoded bytes may share one runtime object within one pack. Either name
works without requesting the other: activation is eager for canonical owners.
Aliases retain their own resource ID and priority selection. A failed owner makes its aliases unavailable until explicit
recovery; aliases never attempt activation independently. Ownership never crosses
packs, so a usable lower-priority pack can still supply the existing fallback.
Unmount and `nt_resource_restore_gpu` deactivate each owned object once.

Free AssetMeta indices live in a preallocated uint16 stack. Allocation and release
pop/push once; the asset high-water mark still bounds registry scans. The existing
virtual-name lookup remains a scan. Parsing reserves a suffix of the stack and
uses it to translate manifest ordinals without allocating a separate map.

Before releasing an index, invalidate a matching published-winner index in its
requested slot, and clear the slot's published
handle/state immediately (bumping `publication_epoch`) so no caller can read a
deactivated runtime handle before the next step. A released BLOB handle is stale; consumers
reacquire the runtime object after the next resource step.

## Asset types

```c
typedef enum {
        NT_ASSET_MESH = 1,
        NT_ASSET_TEXTURE = 2,
        NT_ASSET_SHADER_CODE = 3,
        NT_ASSET_BLOB = 4,  /* generic binary data (game-defined) */
        NT_ASSET_FONT = 5,  /* font glyph data (Slug format) */
        NT_ASSET_ATLAS = 6, /* atlas region metadata (vertices + UVs + origin) */
        NT_ASSET_SKELETON = 7,     /* skeleton rig (NSKL) */
        NT_ASSET_SKIN_BINDING = 8, /* skin binding: palette remap + inverse binds (NSKN) */
        NT_ASSET_CLIP = 9,         /* animation clip (NANM) */
        NT_ASSET_ATLAS_PAGE = 10,  /* atlas page: texture payload read by its atlas, no activator */
    } nt_asset_type_t;
```

`NT_ASSET_LAST` is the highest defined type; the pack parser asserts on a manifest
type above it. `NT_RESOURCE_MAX_ASSET_TYPES`
(`engine/resource/nt_resource_internal.h`) is 16 and a `_Static_assert` there
keeps it above `NT_ASSET_LAST`. Virtual packs may register game-defined types in
`NT_ASSET_LAST + 1 .. NT_RESOURCE_MAX_ASSET_TYPES - 1` (0 is no type and asserts); a new engine type takes the
lowest of them. The three skeletal formats are specified in
[Skeletal animation, Builder, codec, wire formats](../skeletal/skeletal-animation.md#builder-codec-wire-formats).

Additional types (material, audio) will be added as needed.

### NT_ASSET_FONT binary format

`nt_font_init(desc)` initializes an independent font pool. It needs no resource
registry. The descriptor requires positive `max_fonts`; invalid arguments,
double initialization and allocation failure assert. Each `nt_font_t` owns one
compact payload: the merge of all its fills, at most 65535 glyphs.
`nt_font_create` asserts on invalid configuration, pool exhaustion and allocation
failure.

`nt_font_fill(font, bytes, size)` merges one trusted FONT payload synchronously:
a linear merge of both sorted glyph tables, then the old copy is freed.
The caller may free its input after return. Fill before `nt_ui_begin` of a frame
that lays out its text. Existing glyphs and GPU cache rows stay valid. Overlapping
codepoints, incompatible units-per-em/ascent/descent/line-gap, kern data or kern
indices outside the payload, more than 65535 glyphs, invalid headers and OOM
assert before publication. The first fill owns decoration
metrics. Ranges are selected in the builder; runtime replacement is not provided
yet. Destroy and shutdown free the owned copy.

FONT pack entries are raw inputs, with no activator and no resource slot.
`nt_resource_entry_bytes(pack, entry, &size)` is a temporary bridge; #504 replaces it
with `nt_pack_entry_bytes`. It reads a resident entry without I/O
or activation; absence/nonresidency returns NULL and size 0. The view is borrowed
until byte eviction, unmount or shutdown. The game fills its font before evicting.
Requesting or registering FONT as a resource asserts.

A first fill or a fill that adds glyphs advances the global `nt_font_content_epoch`
and clears only the font measurement cache; a later empty fill changes nothing. CPU data survives GPU context loss, so texture recovery needs
no pack read. UI compares the epoch before layout; see [font measurements](../ui/nt-ui.md#font-measurements).

Builder produces font assets from TTF/OTF sources. Binary layout:

```
NtFontAssetHeader (24 bytes)
  magic:               u32   (0x544E4F46 "FONT")
  version:             u16   (5)
  glyph_count:         u16
  units_per_em:        u16
  ascent:              i16
  descent:             i16   (negative)
  line_gap:            i16
  underline_position:  i16   (post.underlinePosition, font units)
  underline_thickness: i16   (post.underlineThickness, font units)
  strikeout_position:  i16   (OS/2.yStrikeoutPosition, font units)
  strikeout_size:      i16   (OS/2.yStrikeoutSize, font units)

NtFontGlyphEntry[glyph_count] (24 bytes each, sorted by codepoint for bsearch)
  codepoint:    u32
  data_offset:  u32   (byte offset from header start)
  advance:      i16
  bbox:         i16 x4 (x0, y0, x1, y1)
  curve_count:  u16
  kern_count:   u16
  _reserved:    u8 x2

Per-glyph data (at data_offset):
  NtFontKernEntry[kern_count] (4 bytes each, sorted by right_glyph_index)
    right_glyph_index: u16
    value:             i16
  Contour data (delta-encoded int16 coordinates, line/quadratic bitmask)
```

Runtime does not parse TTF. Glyph contours are delta-encoded quadratic Bezier curves (lines promoted to degenerate quadratics). At lookup time, contours are decoded into float control points, decomposed into horizontal and vertical bands, and uploaded to a GPU texture for Slug-style vector rendering. Glyphs are cached with LRU eviction — not immutable once loaded.

**Glyph cache.** A font has `max_glyphs` cache slots (2..2048: the WebGL2
guaranteed texture size) and one RGBA16F curve texture with a row per slot
(`NT_FONT_GLYPH_TEXELS` = 2048 texels, 16 KB). A row starts with one header
texel per band, `(y_start, y_count, x_start, x_count)`, followed by the
band-sorted curves; evicting a slot frees its row, so the cache never clears
itself for space. Slot 0 holds tofu, generated by the first `nt_font_fill`
with a ready texture. After texture recovery, `nt_font_step` regenerates it
from the retained metrics.

- A miss takes a never-used slot, else the least recently used slot not looked
  up in the current gfx frame (since `nt_gfx_begin_frame`): that frame's
  recorded draws may still sample those rows.
- If every slot is in use this frame, the lookup returns tofu and warns once
  naming `max_glyphs`. The glyph set depends on content the game does
  not control (player text, localisation), so this is recoverable.
- The whole cache is cleared only inside `nt_font_step`: after texture
  re-creation. Call it once per frame
  before any text.

Bands only speed up the shader's curve search: more bands mean fewer curves per
pixel and cost only texels of the already reserved row. A glyph starts at
`NT_FONT_MAX_BANDS` (16) and halves its bands until header and curves fit its
row; its cache entry carries its own `band_count`, and the runtime warns once
when a glyph drops bands. At one band a glyph needs one header texel plus at most
four texels per curve, so `NT_FONT_MAX_CURVES_PER_GLYPH`
(`(NT_FONT_GLYPH_TEXELS - 1) / 4` = 511) curves always fit. The builder asserts
on a larger glyph and logs its codepoint, and glyph decode asserts the bound.

Within a band the curves are sorted by descending maximum coordinate along the
band's ray (x for horizontal bands, y for vertical bands). The fragment shader
relies on this order: it stops at the first curve that lies more than half a
pixel behind the sample, as reference Slug does. Keys come from the float32
curves; FP16 rounding is monotone, so the order also holds for the uploaded
values.

Emboldening adds curves (reflex-corner joins, resolved self-intersections). An emboldened outline that
outgrows `NT_FONT_MAX_CURVES_PER_GLYPH` would be cut and leak fill, so that
variant is drawn at regular weight and the runtime warns once with the codepoint.

Curve coordinates use round-to-nearest-even FP16. Band membership includes the
FP16 rounding error bound (maximum absolute control coordinate / 2048 per axis).
The text vertex carries the undilated bbox corner and the world offsets of 1024
font units along the glyph's axes. `SlugVertex()` moves each corner out by the
corresponding font-unit padding plus half a screen pixel, the reach of the
coverage falloff (`0.5 * fwidth` of the em coordinate), computed from the view
matrix and the viewport size in physical pixels. The padding is therefore half a
pixel for any local unit, scale, rotation and view. Sample coordinates expand with
the quad, while the undilated bbox still defines the shader's bands. Layout
metrics stay unchanged.

Limits of the padding:

- The half-pixel part is at most 1024 font units, which keeps a side-on glyph
  finite; the FP16 margin adds to it. A font of 16384 units per em loses edge
  antialiasing below about 8 pixels per em; up to 8192 units per em nothing
  readable is affected.
- The axes are FP16. A model column times the size, after the oblique lean,
  must stay below 65504 / 1024 × `units_per_em` (about 63.97 ×) world units per
  em, which `draw_n` asserts. Below about 6e-8 × `units_per_em` (0.12 mm at 2048
  units per em in metres) an axis flushes to zero and the glyph is drawn
  unpadded: same shape, no edge antialiasing.
- Under perspective it is the derivative at the corner, so panels seen at more
  than about 85 degrees from their normal lose a little of the falloff.
- Under MSAA the samples outside the quad drop out, so edge pixels of text drawn
  into a multisampled target come out slightly lighter.

**Decoration metrics.** The 24-byte header ends with four `int16` decoration-metric fields (`underline_position`, `underline_thickness`, `strikeout_position`, `strikeout_size`). The builder reads these raw from the source font's `post` (`underlinePosition`@8, `underlineThickness`@10) and `OS/2` (`yStrikeoutSize`@26, `yStrikeoutPosition`@28) tables (big-endian, UPM-rescaled with the other metrics); when a table is absent it bakes a metric-correct heuristic (underline just below baseline, strike near mid x-height) so the runtime never sees garbage. This keeps decoration metrics in the builder — the runtime stays a parser-free safety net.

**Fill checks.** Fill asserts the structure listed in the font section above. Contour bytes, coordinates and metric values are trusted builder output; glyph decode asserts each glyph's point and curve counts on first use. Shared glyph payloads, trailing padding and zero-curve glyphs are valid.

### NT_ASSET_ATLAS binary format

Builder produces atlas assets from a set of sprite PNGs (or raw RGBA buffers). One atlas yields **two kinds of pack entries** in the same pack: a single `NT_ASSET_ATLAS` blob with region metadata, plus N `NT_ASSET_ATLAS_PAGE` entries (named `<atlas>/tex0`, `<atlas>/tex1`, …) in the texture payload format. Pages are inputs of their atlas: they have no activator, no resource slot and no generated asset constant, and the common header check covers them like a texture.

Binary layout (`shared/include/nt_atlas_format.h`, packed, **v9**):

```
NtAtlasHeader (32 bytes)
  magic:               u32  (0x534C5441 "ATLS")
  version:             u16  (9)
  region_count:        u16  (one entry per source sprite)
  page_count:          u16  (number of texture pages)
  _pad:                u16
  vertex_offset:       u32  (byte offset from header start)
  total_vertex_count:  u32
  index_offset:        u32  (byte offset from header start)
  total_index_count:   u32
  inverse_pixels_per_unit: f32 (positive finite atlas scale)

page_ids[page_count]: u64
  Each entry is nt_hash64_str("<atlas_name>/tex<N>"), the resource_id of an
  NT_ASSET_ATLAS_PAGE entry in the same pack.

NtAtlasRegion[region_count] (48 bytes each; v9 order, the runtime nt_texture_region_t layout)
  name_hash:      u64   (xxh64 of region name)
  vertex_start:   u32   (index into positions and UV arrays; regions may share a span)
  index_start:    u32   (index into the index array — u32 in v3, was u16 in v2)
  origin_x:       f32   (pivot X, normalized over source_w — 0.5 = centre, 1.0 = right edge.
                         Values outside [0, 1] are allowed for off-frame pivots. Source-space
                         NOT trim-space — stable across animation frames with varying trim bounds.)
  origin_y:       f32   (pivot Y, normalized over source_h, in y-up source space.
                         v5 — 0.0 = bottom edge, 1.0 = top edge. Builder converts at write
                         time: origin_y = 1 - origin_y_png.)
  source_w:       u16   (original image width in pixels, pre-trim)
  source_h:       u16   (original image height in pixels, pre-trim)
  trim_offset_x:  i16   (pixels stripped from the left edge during alpha trim)
  trim_offset_y:  i16   (pixels stripped from the BOTTOM edge in y-up source space.
                         v5 — was top edge in v4. Builder converts at write time:
                         trim_offset_y = source_h - trim_y_png - trim_h.)
  vertex_count:   u8    (vertices for this region; ≤ max_vertices)
  index_count:    u8    (triangle indices for this region; ≤ 255)
  page_index:     u8    (which texture page)
  transform:      u8    (D4 element VALUE 0..7, encoded flipH=bit0, flipV=bit1,
                         diagonal=bit2 — not a mask; the mask domain is
                         allowed_transforms, where mask bit i permits stored VALUE i.
                         Exporter metadata only — UVs are already baked. v7 stores
                         compose(placement, relative), so two regions sharing one
                         placement may carry different values; v6 stored the
                         placement orientation alone.)
  flags:          u8    (builder-authored render hints, e.g. NT_ATLAS_REGION_FLAG_QUAD_*;
                         bit 3 reserved. The ring is stored rotated to its
                         lexicographically smallest vertex, so the same image yields
                         the same hint however it was produced.)
  _pad0:          u8    (alignment padding for uint16 slice9_lrtb)
  slice9_lrtb[4]: u16   (slice9 borders [left, right, top, bottom] in pixels;
                         all zero = no slice9. Non-zero values signal 9-cell
                         stretching at runtime — no separate flag bit needed.
                         Slice9 sprites are never alpha-trimmed and always use
                         RECT shape.)
  _reserved2[2]:  u8    (must be zero)

float positions[total_vertex_count][2] (8 bytes each, at vertex_offset)
  Source-space corner coordinates in game units, y-up:
    x = (local_x + trim_offset_x) * inverse_pixels_per_unit
    y = (local_y + trim_offset_y) * inverse_pixels_per_unit
  Trim and atlas scale are baked by the builder. Origin is not baked.

NtAtlasUv[total_vertex_count] (4 bytes each, immediately after positions)
  atlas_u:   u16  (normalized 0..65535 over atlas page width)
  atlas_v:   u16  (normalized 0..65535 over atlas page height, y-down;
                   atlas page texture data is uploaded top-row-first)

uint16[total_index_count] (at index_offset)
  Triangle list, indices local per region (0 .. vertex_count-1).
  Builder pre-swaps each triangle's last two indices at pack time (a,b,c)→(a,c,b)
  so the in-blob winding is world-CCW after y-up vertices are read directly. This
  lets sprite materials use cull_mode = BACK without per-game opt-outs.
  Runtime adds the region's staging-buffer base to each local index.
```

The atlas activator builds one immutable `nt_atlas_t` object from a fixed pool whose capacity the game passes to `nt_atlas_init(max_atlases)`; the capacity counts every canonical atlas entry of the open packs, both SD and HD while both are open. Activation runs in this order, so every blob and page assert fires before any state exists:

1. Carve the blob and assert its layout (the core has already checked the header): the page cap, tightly packed sections inside the blob, per-region vertex/index spans, a declared page for every region and geometry in every region.
2. Read every page's bytes from its own pack through `nt_resource_sibling_bytes`; a page absent from the pack asserts.
3. Take a pool id and create each page texture with `nt_gfx_activate_texture`. A page the device rejects (above the maximum texture size, a lost context) destroys the pages already made and returns 0: the atlas becomes FAILED and a lower-priority pack stays published.
4. Copy regions, the open-addressing name table, positions, UVs and indices into one allocation. A repeated region name (the builder rejects it) asserts here, after the pages exist.

UVs are pre-normalized and triangles are pre-built by the builder using validated Clipper2 CDT. Activation runs once per entry, never per frame; it is a construction boundary, so its allocation is not a hot-path one.

The builder asserts that PPU, its reciprocal, baked positions, and source dimensions in game units are finite and representable. Runtime trusts the prebuilt coordinates without a per-vertex float scan. The intrinsic atlas scale is immutable. The renderer still applies origin, flip, and the game's transform. Slice9 converts border pixels to game units using `inverse_pixels_per_unit * slice9_scale`. If opposite borders exceed the target dimension, their destination widths shrink proportionally.

All geometry, scale and pages are ready before publication: an atlas without its pages does not exist. Accessors (`nt_atlas_region`, `nt_atlas_region_view`, `nt_atlas_find_region`, `nt_atlas_page_texture`, …) take the object handle and assert it is live; their views borrow the object until it is destroyed. `nt_atlas_page_texture(atlas, page)` returns a page as an ordinary texture owned by the atlas, for drawing or inspection; the game never destroys it.

A replacement atlas (another pack publishing the same name), an unmount or a context restore destroys or supersedes the object, and the next one gets a new handle and its own region indices. There is no merge, no tombstone and no stable index across objects: geometry and pages switch together, so new UVs never meet old pages. Region indices and views are valid for one object only; persistent state holds region references.

A region reference `nt_atlas_region_ref_t {name_hash, atlas}` (16 bytes) names a region by atlas resource and name hash. It is a plain value: copy it, keep it in const styles, set it before the atlas loads. `nt_atlas_ref_resolve(ref)` returns `nt_atlas_sprite_t {atlas, region}`, the object the region lives in and its index there, or atlas 0 when the resource has no published object or the name is absent: read nothing and draw nothing then. Each call finds the name in the published object (one hash probe, a few nanoseconds); the reference caches nothing, so it can never go stale. State that needs the region every frame for many items (`nt_sprite_comp`, the UI white region) keeps its own resolved copy and refreshes it when the object changes. A name absent from a published object warns once per message through `nt_log_warn_unique` in every assert mode and leaves the reference unresolved; it may resolve again against a later object. Resolving a resource of another type asserts.

## Placeholder policy

Texture-only placeholder: if a texture slot has no publishable READY asset, `nt_resource_step()` may publish the placeholder resource's handle for rendering. Non-texture resources never publish placeholder handles and return handle 0 when not ready.

```c
// Placeholder is a regular resource (e.g. from a virtual pack or base pack)
nt_resource_set_placeholder_texture(nt_hash64_str("textures/placeholder.png"));
```

The function automatically requests a slot for the placeholder resource_id if one does not exist. Placeholder participates in the same resolve system — if the placeholder resource itself has no publishable READY winner, no substitution occurs. Publishing a placeholder handle does not make the slot READY: `nt_resource_is_ready()` remains false and `nt_resource_get_state()` continues to report the non-ready state.

## nt_hash -- Identity Hashing

`nt_hash` provides xxHash (XXH32/XXH64) hashing in 32-bit and 64-bit widths. Used for resource identity (64-bit) and attribute/pack naming (32-bit). Both builder and runtime link this module -- single source of truth for hash computation. xxHash chosen over FNV-1a for superior avalanche properties (critical for open-addressing hash maps) and higher throughput on WASM.

Hash values are single-field structs (`nt_hash32_t` / `nt_hash64_t`), not raw
integers, so a raw int cannot be passed where an identity is expected. The
`NT_HASH_LABELS` CMake option builds a label registry for debugging: every
`nt_hash*_str` call records an exact copy of its string under a spinlock (the first
string of a hash stays), and `nt_hash*_label` returns it, NULL for an unknown hash or
with the option OFF. Copies live until `nt_hash_shutdown`, so a transient or unbounded
string is hashed with `nt_hash32`/`nt_hash64` instead. In a labels build the first call
with a new string allocates; later calls take the lock and probe. This is debug-build
cost by design: builds without the option (the release presets) never allocate.
Signatures: `engine/hash/nt_hash.h`.

The pack checksum is the low 32 bits of the same XXH64; see [Pack Format](ntpack.md#checksum).
