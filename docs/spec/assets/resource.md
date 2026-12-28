# Resource System

A pack is a file with a list of assets. A name is what the game draws with. The
game decides which asset stands under a name, and an asset lives while at least
one name points at it. Covers packs, names, replacement, callbacks, owned asset
data, context loss, asset types with the NT_ASSET_FONT and NT_ASSET_ATLAS binary
formats, placeholder policy, and `nt_hash` identity hashing.

Related: [Async Loading](async-loading.md), [Pack Format](ntpack.md), [Builder Architecture](../builder/builder.md)

## Model

- **A pack is a file.** Its path is its identity, also for bytes the game brings itself, and it
  holds a list of assets. It knows nothing about the game's names and owns no assets. Opening one changes
  no name.
- **A name owns what stands under it.** The game declares a name once, keeps its handle and
  draws with it. It puts an asset of any pack under the name, and may change it at any time.
- **An asset is loaded while a name points at it.** When the last name leaves, the next step
  destroys the object. Nothing counts how often a handle is read or who holds it.
- **The last assignment wins.** There are no priorities, no automatic fallback and no
  assignments that wait for a pack.
- **A bound object belongs to the game.** The engine shows it, and never destroys or recreates it.

An object is *published* while a name shows it.

```c
/* once, after nt_http_init and, on native, nt_fs_init */
nt_resource_init();
nt_resource_register_type(NT_ASSET_TEXTURE, nt_gfx_activate_texture, nt_gfx_deactivate_texture);
/* ...the other types the game assigns */
const nt_pack_t game_pack = nt_resource_open("game.ntpack");

/* each frame, before nt_resource_step and the first pass */
if (nt_resource_pack_state(game_pack) == NT_PACK_STATE_READY) {
    nt_resource_assign_all(game_pack);
    nt_resource_close(game_pack); /* the state is NONE from here on, so this runs once */
}
nt_resource_step();
```

| Situation | Calls |
| --- | --- |
| First load | `open(A)`. Once READY: fill fonts, `assign_all(A)`, `close(A)` |
| Change quality | `open(HD)`. Once READY: `assign_all(HD)`, `close(HD)`. Each name shows SD until its HD asset is ready |
| Switch back and forth | keep both packs open and `assign_all` the wanted one: no read, but both files stay in memory |
| Leave a level | `unload(A)`, then load B as above |
| Replace a level without empty names | `open(B)`. Once READY: `assign_all(B)`, `close(B)`. Once `get_state` of B's names is READY: `unload(A)` drops what only A had |
| Context loss | `nt_resource_restore_gpu()` once; a closed memory pack also needs `open_memory` with the same bytes, then `close` |
| Take a changed file, or retry a FAILED pack | `unload(A)`, `open(A)` in one frame, then as First load, but fill only the fonts that are still empty. `assign_all(A)` also takes back names given to other packs since |
| Retry a failed reread, keeping the assignments | `close(A)` if it is still open, `open(A)`, `close(A)`: the names fill by themselves. The file must be the one first read. A pack whose first read failed is forgotten by this: use the row above |
| Bytes already in memory | `open_memory(path, buffer, size)`, then the same as a READY file |
| Object made by the game | `bind(name, handle)`. Before destroying the object, `clear` the name or bind another object, which may be drawn with at once |

One pack may hold every quality variant of an asset under different entry names: the game
assigns the variant it wants. Packs that hold variants under the same entry names replace
each other with `nt_resource_assign_all`. When two packs share only some names, the order of
the `assign_all` calls decides what those names show.

## Names

`resource_id` is the 64-bit xxHash of a name (`nt_hash64_t`, usually `nt_hash64_str("path")`).
`nt_resource_declare(name, type)` returns the name's `nt_resource_t`, a slot index that is
valid until resource shutdown. Declaring a name again returns the same handle; another type
asserts. Declaring loads nothing.

`NT_RESOURCE_MAX_SLOTS` (default 2048) counts every name declared during the registry
lifetime, `assign_all` included: names are never recycled. The storage is preallocated and
exhausting it asserts. The compile-time range is `1..UINT32_MAX / 2` because the name map
has two buckets per slot. Equal handle numbers across registry lifetimes do not imply the
same name.

| Call | Effect | Visible |
| --- | --- | --- |
| `assign(res, pack, entry)` | The entry of a READY pack will stand under the name; the types must match, the names need not | when the asset is ready, in a step |
| `assign_all(pack)` | Declares and assigns every entry under its own name, except FONT and ATLAS_PAGE | the same |
| `bind(res, handle)` | Shows an object the game owns | at once |
| `clear(res)` | Empties the name | at once |
| `unload(pack)` | Closes the pack if it is open and drops every reference to its assets, shown or assigned; other references stay | at once |

Waiting for a pack is the game's duty: assigning from a pack that is not READY asserts.

A name keeps what it shows until the newly assigned asset is ready, then switches inside a
step, under the same handle. If the new asset fails, the name keeps the old one. Assigning
the shown asset again cancels the replacement. Assigning a FAILED asset tries it again;
repeating an assignment otherwise changes nothing.

`nt_resource_get()` returns the runtime handle under the name, 0 while it is empty; an empty
texture name returns the [placeholder](#placeholder-policy). `nt_resource_is_ready()` means the
name shows its own object. For textures, ready does not verify GPU storage allocation or
upload success; texture creation does not poll GPU errors. `NT_RESOURCE_INVALID` reads as an
empty name; a handle that was never declared asserts.

`nt_resource_get_state()` tells how the last assignment went, whatever the name shows meanwhile:
REGISTERED until the name shows the assigned asset, then READY, or FAILED when it could not be
created. A bound object is READY. With nothing assigned the state is NONE: after `assign_all` that means the
pack has no entry of this name, so look for a misspelled one. Before drawing ask
`is_ready`; to learn that a replacement is over ask `get_state`.

A cleared name is empty at once: a material that samples it asserts unless a placeholder is set.
Sprites already synced to a cleared atlas may draw until the next step.

## Packs

`nt_resource_open(path)` returns the pack's handle, `nt_pack_t`. Only the two open calls make one: the game keeps it
and passes it on. The same path always gives the same handle, another path is another pack, and a zero handle is a
pack never opened. Logs and DevAPI print its `id`, the `nt_hash32` of the path. The registry remembers a pack from open until it is
closed and no name points at its assets, because it may have to read the file again.
`NT_RESOURCE_MAX_PACKS` (default 16) counts remembered packs: a pack closed in this frame counts
until the next step. The first read allocates the pack's list, one record
per entry, and forgetting the pack frees it.

Opening a closed pack again while names use it keeps its assets and assignments. Assets not created
yet wait for the new read and appear under the names they are assigned to, so do not repeat what the first
load did: `assign_all` would overwrite later choices, and a font filled twice asserts.

`nt_resource_open` loads over HTTP on web and from the file system on native; the registry copies the
path. Progress, retries and rereads are in [Async Loading](async-loading.md).
`nt_resource_open_memory(path, blob, size)` opens complete `.ntpack` bytes the game already
holds. The path only identifies the pack and must not be that of a file pack that names still use. The pack is READY, or FAILED for rejected bytes, before the call returns. The registry takes
over `blob`, a malloc'd buffer such as `nt_http_take_data` returns, and frees it in both cases.

`nt_resource_close(pack)` releases the bytes and nothing else: assets under names stay. A closed pack reads as NONE,
so a game that asks again whether a pack arrived keeps its own flag. When its reread fails, its names report FAILED.
The bytes go once the pack's assigned assets are created, so a pack may be closed right after
`assign_all`. Whatever reads the bytes itself (`nt_resource_entry_bytes`, font fills) must run
before the close.

`nt_resource_unload(pack)` closes the pack and takes its assets off the names. A name that shows something
else keeps it, but loses an assignment that still waits for this pack. Group assets into packs by when they are
needed, not by who shares them: assets are released one by one.

`nt_resource_next_asset` lists the entries of a READY pack for a game that assigns by hand.

## Resource step

`nt_resource_step()` runs once per frame, after the frame's assignments and before the first
pass, because it destroys GPU objects (the
[frame rule](../render/architecture.md#draw-phase-command-stream)). It pumps `nt_http`, does the work below
if a name, an asset or a pack changed, and then takes the pack bytes that arrived: the next step uses them.
A working step:

1. finds which assets the names point at, shown or assigned;
2. destroys the objects no name needs and, after `nt_resource_restore_gpu`, every GPU object;
3. forgets closed packs no name needs, and the old list of one opened again; after a loss starts rereads;
   frees the bytes of closed packs with no asset left to create, or cancels their reads;
4. creates the needed assets within the time budget, in declaration order of their names, and
   switches each name whose new asset is ready.

Release comes before creation. A level change in one frame (`unload(A)`, `assign_all(B)`) therefore needs room for one level.

A replaced object lives until the next step, because a name switches only after its new asset
exists. Pools (textures, meshes, atlases, BLOBs, skeletal assets) and GPU memory need room
for the assets under names plus the ones being replaced at the same time. Switch a large
scene in parts if that peak is too high.

A step that created or switched anything is followed by one more working step. After that the
step walks only the pack records until something changes again.

`publication_epoch` advances in every working step. Equal
epochs mean that handles read since then still name live objects, so a consumer skips its
sync. `assign`, `bind`, `clear`, `unload` and `nt_resource_restore_gpu` are reported by the next step: until
then a cached view of a cleared name's object stays valid, unless the object was a bound one and the game
destroyed it. A new placeholder is not reported.

## Shared bytes

The builder writes canonical ownership into the manifest: compatible entries with identical
encoded bytes share one runtime object within one pack. Names assigned to any of them share
that object, and it lives until the last of those names leaves. Sharing never crosses packs.

### Resource callback contract

Activate and deactivate callbacks must not step the registry, change packs, names or type
registrations, or restore: the step borrows registry state while it calls them. They may use
their arguments; an activator may also call `nt_resource_sibling_bytes`. Calls into other engine modules follow
those modules' own contracts.

### Startup type registration

`nt_resource_register_type(type, activate, deactivate)` sets the callbacks of a type; both are
required. Register each type once after resource init and before the first
assignment of an entry of that type, which asserts without an activator. A repeated
registration asserts, including an identical one. Opening a pack with unregistered types is
legal: nothing is created until it is assigned. Bound objects need no registration.

Atlas init (`nt_atlas_init`) and skeletal assets init (`nt_skeletal_assets_init`) register their
own types. The game registers the gfx and BLOB activators it uses. Font init is independent of
the registry.

Packs are trusted output of the engine builder. Before an activator runs, the
resource core asserts the payload's common `{u32 magic; u16 version}` prefix and
its header size against the asset type's format; a mismatch means a stale pack
that needs a rebuild. An activator asserts only the structure its views address
(sizes, counts, indices, layout). It returns 0, and the asset becomes FAILED, only for
device or build limits such as a texture above the GPU's maximum size or a lost context. A
refused asset is tried again when it is assigned again or, for a GPU type, after `nt_resource_restore_gpu`.
An asset that waits for a FAILED pack reports FAILED too, until the pack is opened again or the next
restore rereads it.

FONT and ATLAS_PAGE entries are input bytes: they have no activator and never stand under a
name. The game reads a font through `nt_resource_entry_bytes`, an atlas's activator its pages through
`nt_resource_sibling_bytes`; both assert the header first.

### Owned asset data

An activator turns the payload into a self-contained runtime object and never reads the pack
bytes again. MESH owns GPU buffers; the skeletal types (`NSKL`, `NSKN`, `NANM`,
`nt_skeletal_assets` in `engine/skeletal`) own one CPU allocation per canonical asset (NANM: the
decoded clip, not the payload). BLOB owns its payload bytes. ATLAS owns one allocation for its
regions and geometry plus its page textures.

The registry calls `deactivate` once for each object: in the step when no name needs it or, for a GPU
type, in the step after `nt_resource_restore_gpu`, and at shutdown. It never destroys a bound object.

`nt_blob` owns a fixed-capacity generational pool independent of the registry.
The game calls `nt_blob_init(max_blobs)` and registers `nt_blob_activate` /
`nt_blob_deactivate` for BLOB entries. `nt_blob_create` copies caller bytes,
`nt_blob_read` returns an immutable view until destroy or module shutdown,
and `nt_blob_destroy` frees it. An empty BLOB has a valid handle and {NULL, 0}
view. Stale reads/destroys and pool/OOM failures assert; destroying zero is a no-op.
The resource registry shuts down before the BLOB pool so deactivation can finish.

## Optional measurements and resident bytes

`NT_RESOURCE_TIMING_ENABLED` is independent of metrics, DevAPI and UI. CMake
uses OFF by default, Debug presets and `native-release-test` use ON, and
production Release presets use OFF. For performance comparisons use Release
with this flag explicitly ON. The `nt_resource` target publishes the numeric
0/1 definition. The public header and API are independent of it; only the
implementation requires the flag to be defined.

| Getter | Last completed work, in milliseconds |
| --- | --- |
| `nt_resource_get_last_parse_ms()` | The last read of a pack: checksum and, the first time, its list |
| `nt_resource_get_last_activate_ms()` | The creation phase of the last step, including scans and CPU activator calls |
| `nt_resource_get_last_step_ms()` | The last `nt_resource_step()` |

Every read of a pack replaces the parse result, rereads and rejected bytes included. Multiple
reads in one step retain the last result, not a sum. A step that takes no bytes preserves it. Step and activation results
update on idle steps too. Results start at zero and reset at shutdown/init.
Activation and any parses performed by a step are
nested in step. Do not add nested durations. Step excludes network waiting and
separately executing Web callbacks; activation does not measure GPU completion.

OFF removes the three diagnostic result fields and additional clock reads; timing
getters return zero. Budget and retry clocks retain their operational purpose.
There is no measurement history, per-asset timer or diagnostic allocation.
The host may forward values to its existing metrics collector; the last parse
must not be reported as the cost of every frame. JS memory peaks and JS-to-WASM
copy time belong to an external benchmark, not this producer.

`nt_resource_get_resident_blob_bytes()` sums resident pack blobs on demand, once
per pack; it works with timing OFF. A closed pack whose
bytes are gone contributes zero. It is not registry storage, I/O buffers, runtime CPU/GPU
assets or process memory.

Owned FONT and BLOB data have separate construction and steady-state costs. With
source pack size P and owned payloads totaling C (each font's merged copy of
its fills, one per canonical BLOB), those bytes occupy P + C while the pack is
resident and C after close. BLOB aliases share their canonical copy;
separate font objects own separate payloads. Glyph caches, GPU textures, registry
storage and allocator overhead are additional. A font fill temporarily holds
the caller's new bytes, the font's old copy and the merged copy.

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

Apart from shader slots, no step needs pool headroom over the steady state: every rebuild destroys before
it recreates, whether it is a renderer relinking inside its own restore entry
point or `nt_program_ref_drop` freeing a dead handle before `nt_program_ref_update` links again. Stages
compiled only to link a program do need free slots, because the dead pack stages keep theirs until the resource
step: `nt_postfx_present_restore_gpu` needs three, as many as its init.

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

`nt_resource_restore_gpu` empties at once the names that show an asset of a GPU type. The
engine fixes the GPU types per asset type: MESH, TEXTURE, SHADER_CODE and ATLAS. The next step
deactivates their objects (destroying a dead gfx handle skips the backend) and resets every asset of
these types, FAILED ones included. Assignments stay, so that step and the following ones create the assets
again under the same names, within the activation budget. Only assets under names come back. ATLAS is a GPU type because it
owns its page textures: a restore destroys the object and builds a new one, with a new handle. A
font retains its own compact payload and has no resource object; BLOB and skeletal objects are
CPU-only. None of them is retired or rebuilt. `nt_font_step` rebuilds glyph
textures locally; call it after `nt_gfx_begin_frame` and before any render pass.
No refill or source reread is needed.

A closed pack is reread, and a FAILED one tried again, only if a name waits for one of its assets. The bytes go
again once those assets are created. A reread that finds no free I/O slot is a failed attempt under the retry policy,
so one restore may reread more packs than there are slots; with a finite policy the packs beyond them can
end FAILED. A closed memory pack has nothing to
reread: the game calls `nt_resource_open_memory` with the same bytes and `nt_resource_close`, and the
names, still assigned, fill in the next steps. A pack that is loading when the context is lost
goes on loading. If a loss catches a name between two assets, whichever is created first is
shown, and the assigned one replaces it when ready.

Programs from file-backed stages come back as the resource step re-activates
their stages from `NT_ASSET_SHADER_CODE` within its activation budget, starting
with the restored iteration's own step. The game links a new program once both
stages are ready and assigns it with `nt_material_set_program`. Assigning the same handle
is a no-op, so each material may be gated on its own program every frame without
an assignment latch. An open pack's assets return on the next steps within the activation
budget; a closed pack must download first. Rebuild resource-dependent render state when the
names are ready.

The mesh, sprite and text renderers skip a material whose program is not ready
(still linking, or lost). The skip is normal runtime state, not a
caller error: `nt_sprite_renderer_set_material` asserts only that a program was
assigned, and its emits draw nothing until the program is ready.
`nt_text_renderer_set_material` also asserts only assignment, not liveness; the
game stops feeding it once its program gate goes false. During the UI walk, `nt_ui` calls
those setters for declared widgets, so gate widget declarations on program
availability.

`nt_resource_restore_gpu()` leaves bound objects alone. The game destroys its own dead object,
creates a new one from its source data and binds it again. Binding drops the name's assignment, so
do not bind a temporary stand-in under the name of a pack asset: textures have the
[placeholder](#placeholder-policy), and for other types the game keeps the stand-in in its own
variable and draws with it until the name is ready.

Render targets and their attachment textures are game-owned: a loss frees the
targets and leaves the textures as husks, and after restore the game destroys
the husks, makes new textures and targets, and redraws their contents; see
[API contracts: Render-target handles](../core/api-contracts.md#render-target-handles).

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

`NT_ASSET_LAST` is the highest defined type; the pack parser and `nt_resource_declare` assert on 0 and on
a type above it. The three skeletal formats are specified in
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

FONT pack entries are input bytes, with no activator and no name.
`nt_resource_entry_bytes(pack, entry, &size)` reads an entry of an open pack without I/O or
activation; it returns NULL and size 0 when the pack is not ready or has no such entry, and asserts the
entry's magic, version and minimum size. The view is borrowed until close or shutdown: the game fills
its font before closing the pack.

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
  Contour data (first point int16, then int8 deltas with an int16 escape; one bit per point marks it as on the curve)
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

Builder produces atlas assets from a set of sprite PNGs (or raw RGBA buffers). One atlas yields **two kinds of pack entries** in the same pack: a single `NT_ASSET_ATLAS` blob with region metadata, plus N `NT_ASSET_ATLAS_PAGE` entries (named `<atlas>/tex0`, `<atlas>/tex1`, …) in the texture payload format. Pages are inputs of their atlas: they have no activator, no name in the registry and no generated asset constant, and the common header check covers them like a texture.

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

NtAtlasRegion[region_count] (48 bytes each; also the runtime nt_texture_region_t)
  name_hash:      u64   (xxh64 of region name)
  vertex_start:   u32   (index into positions and UV arrays; regions may share a span)
  index_start:    u32   (index into the index array)
  origin_x:       f32   (pivot X, normalized over source_w — 0.5 = centre, 1.0 = right edge.
                         Values outside [0, 1] are allowed for off-frame pivots. Source-space
                         NOT trim-space — stable across animation frames with varying trim bounds.)
  origin_y:       f32   (pivot Y, normalized over source_h, in y-up source space.
                         0.0 = bottom edge, 1.0 = top edge. Builder converts at write
                         time: origin_y = 1 - origin_y_png.)
  source_w:       u16   (original image width in pixels, pre-trim)
  source_h:       u16   (original image height in pixels, pre-trim)
  trim_offset_x:  i16   (pixels stripped from the left edge during alpha trim)
  trim_offset_y:  i16   (pixels stripped from the BOTTOM edge in y-up source space.
                         Builder converts at write time:
                         trim_offset_y = source_h - trim_y_png - trim_h.)
  vertex_count:   u8    (vertices for this region; ≤ max_vertices)
  index_count:    u8    (triangle indices for this region; ≤ 255)
  page_index:     u8    (which texture page)
  transform:      u8    (D4 element VALUE 0..7, encoded flipH=bit0, flipV=bit1,
                         diagonal=bit2 — not a mask; the mask domain is
                         allowed_transforms, where mask bit i permits stored VALUE i.
                         Exporter metadata only — UVs are already baked. Stores
                         compose(placement, relative), so two regions sharing one
                         placement may carry different values.)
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

The atlas activator builds one immutable `nt_atlas_t` object from a fixed pool whose capacity the game passes to `nt_atlas_init(max_atlases)`; the capacity counts every atlas under a name plus the ones being replaced, SD and HD together during a switch. Activation runs in this order; a failed assert never continues, so no step undoes the state made before one:

1. Carve the blob and assert its layout (the core has already checked the header): the page cap, tightly packed sections inside the blob, per-region vertex/index spans, a declared page for every region and geometry in every region.
2. Read every page's bytes from its own pack through `nt_resource_sibling_bytes`; a page absent from the pack asserts.
3. Take a pool id and create each page texture with `nt_gfx_activate_texture`. A page the device rejects (above the maximum texture size, a lost context) destroys the pages already made and returns 0: the atlas becomes FAILED and the name keeps the atlas it shows.
4. Copy regions, the open-addressing name table, positions, UVs and indices into one allocation. The builder rejects a repeated region name.

UVs are pre-normalized and triangles are pre-built by the builder using validated Clipper2 CDT. Activation runs once per created object, never per frame; it is a construction boundary, so its allocation is not a hot-path one.

The builder asserts that PPU, its reciprocal, baked positions, and source dimensions in game units are finite and representable. Runtime trusts the prebuilt coordinates without a per-vertex float scan. The intrinsic atlas scale is immutable. The renderer still applies origin, flip, and the game's transform. Slice9 converts border pixels to game units using `inverse_pixels_per_unit * slice9_scale`. If opposite borders exceed the target dimension, their destination widths shrink proportionally.

All geometry, scale and pages are ready before a name shows the atlas: an atlas without its pages does not exist. Accessors (`nt_atlas_region`, `nt_atlas_region_view`, `nt_atlas_page_texture`, …) take the object handle and assert it is live; their views borrow the object until it is destroyed. `nt_atlas_page_texture(atlas, page)` returns a page as an ordinary texture owned by the atlas, for drawing or inspection; the game never destroys it.

The step after a context restore, or after the last name leaves the object, destroys it. The next object gets a new handle and its own region indices. There is no merge, no tombstone and no stable index across objects: geometry and pages switch together, so new UVs never meet old pages. Region indices and views are valid for one object only; persistent state holds region references.

A region reference `nt_atlas_region_ref_t {name_hash, atlas}` (16 bytes) names a region by atlas resource and name hash. It is a plain value: copy it, keep it in const styles, set it before the atlas loads. `nt_atlas_ref_resolve(ref)` returns `nt_atlas_sprite_t {atlas, region}`, the object the region lives in and its index there, or atlas 0 when the resource is not ready or the name is absent: read nothing and draw nothing then. Each call finds the name in the current object (one hash probe); the reference caches nothing, so it can never go stale. State that needs the region every frame for many items (`nt_sprite_comp`) keeps its own resolved copy and refreshes it when the object changes. A name absent from the current object warns once per message through `nt_log_warn_unique` in every assert mode and leaves the reference unresolved; it may resolve again against a later object. Resolving a resource of another type asserts.

## Placeholder policy

`nt_resource_set_placeholder_texture(res)` names a texture that stands in for every empty texture
name: `nt_resource_get()` returns its handle while the asked name has none. The placeholder is an
ordinary name, assigned from a pack or bound; while it is empty there is no substitution, so a game with
an activation budget declares it first. A
substituted name does not become ready. Other types have no placeholder and return 0.
`NT_RESOURCE_INVALID` turns the placeholder off.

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
