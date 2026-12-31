# Resource System

A pack is a file with a list of assets. A name is what the game draws with. The
game decides which asset stands under a name, and an asset lives while at least
one name points at it. Covers packs, names, replacement, activators, owned asset
data, what the registry does after a context loss, asset types, and `nt_hash`
identity hashing.

Related: [Async Loading](async-loading.md), [Pack Format](ntpack.md), [Runtime Formats](runtime-formats.md), [Context Loss](../render/context-loss.md), [Builder Architecture](../builder/builder.md)

## Model

- **A pack is a file.** Its path is its identity, and it holds a list of assets. It knows nothing
  about the game's names and owns no assets. Opening one changes no name.
- **A name owns what stands under it.** The game declares a name once, keeps its handle and
  draws with it. It puts an asset of any pack under the name, and may change it at any time.
- **An asset is loaded while a name points at it.** When the last name leaves, the next step
  destroys the object. Nothing counts how often a handle is read or who holds it.
- **The last assignment wins.** There are no priorities, no automatic fallback and no
  assignments that wait for a pack.
- **A bound object belongs to the game.** The engine shows it, and never destroys or recreates it.

An object is *published* while a name shows it.

```c
/* once, after nt_http_init */
nt_resource_init();
nt_resource_register_type(NT_ASSET_TEXTURE, nt_gfx_activate_texture, nt_gfx_deactivate_texture);
/* ...the other types the game assigns */
const nt_pack_t game_pack = nt_resource_open_url("game.ntpack", &(nt_resource_url_options_t){
    .max_attempts = 6, .retry_delay_ms = 500, .max_retry_delay_ms = 8000, .idle_timeout_ms = 30000,
}); /* or nt_resource_open_file("game.ntpack") on native */

/* each frame, before the first pass */
nt_http_update();
if (nt_resource_pack_state(game_pack) == NT_PACK_STATE_READY) {
    nt_resource_assign_all(game_pack);
    nt_resource_close(game_pack); /* a closed pack is never READY, so this runs once */
}
nt_resource_step();
nt_material_step(); /* when the game has materials */
```

| Situation | Calls |
| --- | --- |
| First load | `open(A)`, by URL or as a file. Once READY: fill fonts, `assign_all(A)`, `close(A)` |
| Change quality | `open(HD)`. Once READY: `assign_all(HD)`, `close(HD)`. Each name shows SD until its HD asset is ready |
| Switch back and forth | keep both packs open and `assign_all` the wanted one: no read, but both files stay in memory |
| Leave a level | `unload(A)`, then load B as above |
| Replace a level without empty names | `open(B)`. Once READY: `assign_all(B)`, `close(B)`. Once `get_state` of B's names is READY: `unload(A)` drops what only A had |
| Context loss | `nt_resource_restore_gpu()` once, before the step; the rest is in [Context Loss](../render/context-loss.md) |
| Take a changed file | `unload(A)`, `open(A)` in one frame, then as First load, but fill only the fonts that are still empty. `assign_all(A)` also takes back names given to other packs since |
| Retry a FAILED pack | `retry(A)`. After a failed first load go on as First load once READY; after a failed reread the names fill by themselves. If the log says that the file differs from the one first read, use the row above |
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

`nt_resource_get()` returns the runtime handle under the name, 0 while it is empty;
`nt_resource_is_ready()` means it is not 0. For textures, ready does not verify GPU storage allocation or
upload success; texture creation does not poll GPU errors. `NT_RESOURCE_INVALID` reads as an
empty name; a handle that was never declared asserts.

`nt_resource_get_state()` tells how the last assignment went, whatever the name shows meanwhile:
REGISTERED until the name shows the assigned asset, then READY, or FAILED when it could not be
created. A bound object is READY. With nothing assigned the state is NONE: after `assign_all` that means the
pack has no entry of this name, so look for a misspelled one. Before drawing ask
`is_ready`; to learn that a replacement is over ask `get_state`.

A cleared name is empty at once: a material that samples it asserts unless a
[placeholder](../render/material.md#placeholder-texture) is set.
Sprites already synced to a cleared atlas may draw until the next step.

## Packs

`nt_resource_open_url` and `nt_resource_open_file` return the pack's handle, `nt_pack_t`: the game keeps it and passes it
on. The same path always gives the same handle, another path is another pack, and a zero handle is a pack never opened. Its `id` is the
`nt_hash32` of the path. The registry remembers a pack from open until it is closed and no name points at its assets,
because it may have to read the file again. `NT_RESOURCE_MAX_PACKS` (default 16) counts remembered packs: a pack closed
in this frame counts until the next step. The first read allocates the pack's list, one record per entry, and forgetting
the pack frees it.

Opening a closed pack again while names use it keeps its assets and assignments. Assets not created
yet wait for the new read and appear under the names they are assigned to, so do not repeat what the first
load did: `assign_all` would overwrite later choices, and a font filled twice asserts.

The registry copies the path. What each open call does, progress, retries and rereads are in
[Async Loading](async-loading.md).

`nt_resource_close(pack)` releases the bytes and nothing else: assets under names stay. Nothing can be assigned from
a closed pack, so `nt_resource_pack_state` never calls it READY, but it does show its reread as LOADING or FAILED, and NONE
otherwise: one check per frame covers the first load and a reread. A load that was under way or had failed at the close
shows until the next step.
The bytes go once the pack's assigned assets are created, so a pack may be closed right after
`assign_all`. Whatever reads the bytes itself (`nt_resource_entry_bytes`, font fills) must run
before the close.

`nt_resource_unload(pack)` closes the pack and takes its assets off the names. A name that shows something
else keeps it, but loses an assignment that still waits for this pack. Group assets into packs by when they are
needed, not by who shares them: assets are released one by one.

For tools, `nt_resource_next_pack` walks the remembered packs with the bytes each holds in memory, and
`nt_resource_name_info` tells for each of the `nt_resource_name_count` declared names the asset it shows and
the one it waits for. DevAPI prints both in `resource.list`: [Logging, Errors, Debugging](../debug/logging-errors-debugging.md), Observability.

## Resource step

`nt_resource_step()` runs once per frame, after the frame's assignments and before the first
pass, because it destroys GPU objects (the
[frame rule](../render/architecture.md#draw-phase-command-stream)). It does the work below
if a name, an asset or a pack changed, and then takes the pack bytes that arrived: the next step uses them.
A working step:

1. finds which assets the names point at, shown or assigned;
2. destroys the objects no name needs and, after `nt_resource_restore_gpu`, every GPU object;
3. forgets closed packs no name needs, and the old list of one loaded again; after a loss starts rereads;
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
destroyed it.

## Shared bytes

The builder writes canonical ownership into the manifest: compatible entries with identical
encoded bytes share one runtime object within one pack. Names assigned to any of them share
that object, and it lives until the last of those names leaves. Sharing never crosses packs.

## Activators

An activator turns the bytes of an entry into a runtime object; a deactivator destroys it.

**Registration.** `nt_resource_register_type(type, activate, deactivate)` sets both callbacks of a
type; both are required. Register a type once, after resource init and before the first
assignment of an entry of that type: an assignment without an activator asserts, and so does a
second registration, an identical one included. Opening a pack with unregistered types is
legal: nothing is created until it is assigned. Bound objects need no registration.

`nt_atlas_init` and `nt_skeletal_assets_init` register their own types. The game registers the
gfx and BLOB activators it uses.

**What the callbacks may do.** They must not step the registry, change packs, names or type
registrations, or restore: the step borrows registry state while it calls them. They may use
their arguments; an activator may also call `nt_resource_sibling_bytes`. Calls into other engine
modules follow those modules' own contracts.

**What is checked.** Packs are trusted output of the engine builder. Before an activator runs, the
resource core asserts the payload's common `{u32 magic; u16 version}` prefix and that the payload
holds at least its type's header; a mismatch means a stale pack that needs a rebuild. An activator
asserts only the structure its views address: exact sizes, counts, indices, layout. It checks no
value except a clip's `duration`, which shapes the sample grid: the builder asserts values, and the pack
checksum keeps them.

**When it refuses.** An activator returns 0, and the asset becomes FAILED, only for a device or build
limit, such as a texture above the GPU's maximum size or a lost context. A refused asset is
tried again when it is assigned again or, for a GPU type, after `nt_resource_restore_gpu`.

**Input entries.** FONT and ATLAS_PAGE entries have no activator and never stand under a name: other
objects read their bytes. The game reads a font through `nt_resource_entry_bytes`, an atlas's
activator its pages through `nt_resource_sibling_bytes`. Both assert the payload's header the same way.

## Owned asset data

A runtime object is self-contained: after its activator returns, nothing reads the pack bytes. The
[table of types](#asset-types) lists what each object owns.

The registry calls `deactivate` once for each object: in the step when no name needs it or, for a GPU
type, in the step after `nt_resource_restore_gpu`, and at shutdown. It never destroys a bound object.

`nt_blob` owns a fixed-capacity generational pool independent of the registry.
The game calls `nt_blob_init(max_blobs)` and registers `nt_blob_activate` /
`nt_blob_deactivate` for BLOB entries. `nt_blob_create` copies caller bytes,
`nt_blob_read` returns an immutable view until destroy or module shutdown,
and `nt_blob_destroy` frees it. An empty BLOB has a valid handle and a {NULL, 0}
view. Stale reads and destroys, an exhausted pool and OOM assert; destroying zero is a no-op.
The resource registry shuts down before the BLOB pool so deactivation can finish.

## Memory

Owned FONT and BLOB data have separate construction and steady-state costs. With
source pack size P and owned payloads totaling C (each font's merged copy of
its fills, one per canonical BLOB), those bytes occupy P + C while the pack is
resident and C after close. BLOB aliases share their canonical copy;
separate font objects own separate payloads. Glyph caches, GPU textures, registry
storage and allocator overhead are additional. A fill that merges temporarily holds
the caller's new bytes, the font's old copy and the merged copy.

## Context loss

Only what the registry does; the whole recovery is in [Context Loss](../render/context-loss.md).

`nt_resource_restore_gpu` empties at once the names that show an asset of a GPU type (MESH, TEXTURE, SHADER_CODE,
ATLAS). The next step destroys the dead objects and resets every asset of these types, FAILED ones included. Assignments
stay, so that step and the following ones create the assets again under the same names, with new handles and within the
activation budget. Assets that no name points at do not come back.

- An open pack has its bytes. A closed one is [read again](async-loading.md#rereading-a-closed-pack) if a name waits for
  one of its assets. A pack that was loading goes on loading.
- If the loss catches a name between two assets, whichever is created first is shown, and the assigned one replaces it
  when ready.
- Bound objects are left alone: they are the game's. Do not bind a temporary stand-in under the name of a pack asset,
  because binding drops the assignment. Textures have the [placeholder](../render/material.md#placeholder-texture); for
  other types keep the stand-in in a variable of the game until the name is ready.

## Asset types

`nt_asset_type_t` in `shared/include/nt_pack_format.h` lists the types; `NT_ASSET_LAST` is the highest one.
Declaring a name or registering a callback for a type outside the list asserts, as the
[pack parser](ntpack.md#runtime-parsing) does.

| Type | Object under a name | Kind | Format |
| --- | --- | --- | --- |
| MESH | gfx mesh: its GPU buffers | GPU | [Mesh wire layout](runtime-formats.md#mesh-wire-layout) |
| TEXTURE | gfx texture | GPU | [Texture activation](runtime-formats.md#texture-activation-ttex) |
| SHADER_CODE | gfx shader, one stage | GPU | `nt_shader_format.h` |
| BLOB | `nt_blob_t`: a copy of the game's bytes | CPU | `nt_blob_format.h` |
| FONT | none | input | [Font payload](runtime-formats.md#font-payload-font) |
| ATLAS | `nt_atlas_t`: regions, geometry and its page textures | GPU | [Atlas](runtime-formats.md#atlas-atls) |
| SKELETON, SKIN_BINDING, CLIP | skeletal view: one CPU allocation; a clip owns its decoded rows | CPU | [Skeletal wire formats](../skeletal/skeletal-animation.md#builder-codec-wire-formats) |
| ATLAS_PAGE | none | input | texture payload, see [Atlas](runtime-formats.md#atlas-atls) |

The kind is fixed in the engine: a context loss kills GPU objects, CPU objects survive it, and input
entries are bytes that another object reads.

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
