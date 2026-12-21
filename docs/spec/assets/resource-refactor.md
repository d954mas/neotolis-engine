# Resource, Runtime Object and Pack Refactor

**Status:** Proposed target contract; not implemented. Revised 2026-12-16.

This chapter states the remaining target of epic #501. [Resource System](resource.md),
[Async Loading](async-loading.md) and [Pack Format](ntpack.md) describe shipped behavior, including
[owned asset data](resource.md#owned-asset-data), direct fonts and BLOBs, explicit eviction and
[font measurements](../ui/nt-ui.md#font-measurements); a shipped rule is repeated here only where a
remaining one builds on it.
Names below are provisional. The task sequence and acceptance live in the epic and its issues;
each task moves its implemented contract into the current chapters and out of this one. Breaking
APIs is allowed.

**Parked:** demand-driven activation. Activation stays eager for the entries of open packs; the rules
below that activate, read or release an entry because a slot needs it apply only once it is taken up.
#504 decides how objects are released until then. Pack close and reread hardening (#508) and
recovery of programs and custom owners (#509) are parked too.

Related: [Principles](../core/principles.md), [API contracts](../core/api-contracts.md),
[Runtime formats](runtime-formats.md), [Frame lifecycle](../runtime/frame-lifecycle.md).

## 1. Decisions

1. Loaded objects keep no pointers into pack bytes.
2. There are two registries. A **pack registry** holds immutable sources and the objects built
   from their entries. A **resource registry** maps stable names to what is currently under them.
3. Priorities, winners, automatic fallback and virtual packs are removed completely. Opening a
   pack never changes a name; only an explicit call does.
4. A consumer holds a resource and never learns that its content changed. Creating a sprite and
   giving it a resource is all a game does; one call site elsewhere chooses the source.
5. Replacement keeps the current object usable until the new one is ready, under the same handle.
6. Creating a resource handle loads nothing. Bulk helpers, consumer counting, automatic dependency
   loading and creation recipes are not provided.
7. A slot may borrow an object the game created. The game keeps ownership and recreates it.
8. An atlas is one immutable object that owns its regions, geometry and page textures.
9. The engine restores pack-backed GPU objects after context loss when the host says so; the game
   recreates what it created.

Out of scope: a new pack container, HTTP range streaming, worker decoding, scene lifetimes, a mod
stack, a dependency graph and new animation or audio features.

## 2. Data model

```c
/* Sketch of the contract, not a required layout. */
typedef struct {            /* one per canonical pack entry */
    uint32_t handle;        /* the runtime object, 0 = none */
    uint8_t state;          /* NONE, ACTIVATING, READY, FAILED */
} pack_entry_object_t;

typedef struct {            /* tagged source */
    uint8_t kind;           /* NONE, PACK, RUNTIME */
    /* PACK: pack instance handle + entry name. RUNTIME: borrowed object handle. */
} source_t;

typedef struct {            /* one per resource name */
    uint64_t name;
    uint8_t type;
    source_t current;
    source_t pending;       /* NONE or PACK */
} resource_slot_t;
```

### 2.1 Pack registry

A pack instance holds an immutable location, a validated catalog, canonical links, byte residency,
I/O state and the objects of its canonical entries. Its handle carries a generation; passing a stale
handle asserts. The catalog stays resident until the pack closes, so queries need no I/O.

Parsing a catalog creates no objects and requires no activator for unused types; a type must be
registered only when it is actually loaded. Some entry types are input bytes and never activate:
FONT and ATLAS_PAGE.

Canonical `owner_entry` sharing stays within one pack. Aliases share one object and keep their own
names. Different packs do not share objects even when their bytes match.

### 2.2 Resource registry

`request(name, type)` returns the slot, creating an empty one; it sets no source and loads nothing.
`find(name)` is a pure lookup. A different type under an existing name asserts. Slots do not move
or recycle before shutdown. The handle is the existing 32-bit index; the name is the existing
64-bit hash.

A slot only refers to things: it never owns an object. Runtime handles are typed pool values, never
pointers truncated to 32 bits; zero means no object.

## 3. Lifecycle

### 3.1 Operations

| Operation | Effect |
|---|---|
| `install(res, pack, entry)` | If `current` is READY, write `pending`, overwriting any previous one. Otherwise write `current` directly and clear `pending`. May precede catalog readiness. |
| `bind(res, handle)` | `current` becomes `RUNTIME(handle)` and `pending` clears. The game keeps ownership, destroys the object itself, and calls `bind` again after recreating it. |
| `unload(res)` | `current` and `pending` become `NONE`. The slot stops exposing an object before the call returns. Reloading means installing again. |
| `entry_bytes(pack, entry, &size)` | Borrowed view of a resident entry's bytes, the input of a font fill. NULL and size 0 until resident; valid until `evict` or `close`. |
| `evict(pack)` | Frees source bytes. A later read frees them again once needed entries have activated. Memory-backed bytes stay with the caller. |
| `close(pack)` | Unloads slots whose `current` names the pack. For other slots, clears only a `pending` naming that pack, preserving `current`. Destroys the pack's objects and invalidates its handle. Like any GPU destruction, it is illegal from the first pass until the frame ends. |

Installing the source that `current` already names clears `pending` and changes nothing else.
Installing a source whose entry or pack failed retries it.

With SD from one pack in `current` and HD from another in `pending`, closing the HD
pack cancels only the replacement: SD stays READY and drawable. Closing the SD pack
unloads that slot, clearing both sources; so does `unload(res)`. If both sources name
the closed pack, the slot is unloaded. Late I/O cannot restore a cleared pending source.

### 3.2 Everything else is derived

No slot stores progress, an outcome or a failure reason, and no operation record exists.

| Fact | Derivation |
|---|---|
| Availability of `current` | `NONE`: UNLOADED. `RUNTIME`: READY. `PACK`: READY if its entry is READY, which outranks any pack state; FAILED if the entry or pack failed or the ready catalog lacks the name; otherwise LOADING |
| Pending outcome | The same derivation applied to `pending`, so READY plus a failed HD differs from a failed first load |
| Failure reason | I/O and catalog failures live in the pack, activation failures in the entry |
| Join and alias sharing | Two slots name one canonical entry |
| Supersession and cancellation | Overwriting or clearing `pending` |
| Demand | An entry is needed when any slot's `current` or `pending` names it |
| Object release | An entry no slot needs loses its object |
| Retry | Resets that entry; a failed pack restarts its read, and every slot naming it follows. Unrelated failures stay put |
| Late results | Activation is synchronous; pack generations reject results for closed records |

### 3.3 Step order

`nt_resource_step` runs at the game's lifecycle boundary, before consumer synchronization, layout
and draw preparation:

1. Poll pack I/O and parse catalogs.
2. Reconcile: release objects no slot needs, then schedule reads for needed entries.
3. Activate needed entries within the time budget. One activation is not preempted.
4. Publish: every `pending` whose entry is READY becomes `current`. A failed `pending` stays visible
   until the game replaces or clears it.
5. Reconcile again if publication ended a claim, releasing what no slot still needs.

Reconciling runs only when dirty. API mutations, I/O completion and publication set dirty, and it
persists while a needed entry is unfinished, so budget carryover continues. Idle steps do no scan and
no heap work.

Network callbacks only deliver results. A seamless replacement needs storage for both objects at
once; configure pool capacity for it and measure the overlap.

### 3.4 Publication epoch

`publication_epoch` stays a coarse gate: equality lets a module skip reconciliation. It advances
whenever an observable fact may have changed: any slot mutation, any entry's object or state change,
a pack read failure and loss recovery. Slots sharing an entry need no separate signal. It is not a
lifetime barrier.

### 3.5 Shutdown

Destroy consumers first, then the registries while type modules and gfx are alive. Each owned object
is destroyed once. A borrowed object stays with the game.

## 4. Runtime objects

Type modules own construction and destruction. An activator reads an entry's bytes only during
construction, then copies, decodes or uploads what it keeps. No permanent CPU copy is added for GPU
uploads. A module with no GPU data works headless with no registry.

### Atlas

`nt_atlas_t` is immutable. Regions, the hash table, geometry and scale share one allocation; it owns
up to `NT_ATLAS_MAX_PAGES` page textures. The pool capacity comes from the game, and the object's
pool handle is a real runtime handle.

- **Format:** page payloads stay separate pack entries, in the same pack, with the new type
  ATLAS_PAGE. It uses the texture payload format and the common header check. It has no activator and
  no resource slot, and cannot be installed as a texture. Pages stay visible in the catalog. The
  builder's texture encode, cache and dedupe stay, and it generates no per-page asset IDs.
- **Activation:** the activator reads its page entries from its own pack and creates everything in
  one call, destroying what it made if a later page fails. The cost is measured on the HD `bunnymark`
  atlas on a phone; resumable activation is added only if the hitch is visible.
- **Replacement:** a new object through the ordinary install. Geometry and pages switch together,
  so new UVs can never meet old pages. There is no merge, no tombstone and no name directory.
- **Readiness:** READY means geometry and pages are usable. An atlas without its pages does not exist.
- **Sampling a page:** a game passes `nt_atlas_page_texture(atlas, page)` as a draw texture at draw
  time. Material bindings store only resources, and a page has none.
- **Context loss:** the whole object is retired and rebuilt from the pack, so no partial state exists.
- **Direct constructor:** deferred until a caller needs one.

`nt_atlas` links gfx; a headless composition uses its stub. The atlas uses no `on_resolve`,
`on_cleanup` or `on_post_resolve`. It is the only engine user of the first two and of `AUX_BACKED`, so
that path leaves the resource core with it. `on_post_resolve` leaves too; `examples/skeletal_showcase`
compares handles instead.

## 5. Consumers

### 5.1 References

Consumers retain `nt_resource_t`; a runtime handle or pointer read from it is a cached observation.
Assigning a different resource uses the consumer's setter. Direct typed borrowers keep their type's
explicit lifetime contract and reacquire after replacement or loss.

The optional texture placeholder stays an explicit render fallback: a getter may return it for an
unready texture slot, so `get != 0` never substitutes for the readiness check.

### 5.2 Region references

A persistent region reference is `(atlas resource, region name)` plus a cached index and the atlas
handle it was resolved against. The pool handle changes with every new object, so it serves as the
revision and no separate counter exists.

`nt_resource_get(atlas) == 0` means unresolved: read nothing and draw nothing. When the handle differs
from the cached one, resolve the name again before reading any old pointer, then refresh geometry,
UVs, sizes, scale, authored origin and page texture. A missing name becomes unresolved and may recover
later. Explicit game overrides keep their setter contracts.

An index passed to a one-call API belongs to the current object only, and such an API requires a READY
atlas. Persistent engine state therefore holds references, not indices, including the UI white region
and rich text. While an atlas is rebuilt after loss, its images draw nothing and layout that measures
them collapses until it returns; this is accepted.

This costs one call and one comparison per widget lookup and grows `nt_atlas_region_ref_t` from 16 to
24 bytes; report both measured numbers per the hot-path rule.

### 5.3 Frame order

The frame order is: resource changes, consumer synchronization, UI layout and render items, drawing.
A later mutation requires synchronization again. Pointer-bearing views stay valid until the next
invalidating mutation, and their access paths enforce the sync precondition. An object released in a
step is gone before consumers run, which is legal because the step precedes the first pass.

## 6. Pack bytes and failures

- **Open:** the game gives a location; the engine reads and parses through `nt_resource_step`. Bytes
  stay resident until the game evicts them.
- **Retention:** one explicit `evict`. There are no KEEP or AUTO policies and no TTL. Nothing ready
  pins a pack.
- **Reread:** an activation that needs evicted bytes reads the same location, sharing one read per
  pack, and the bytes are freed again afterward. A missing payload loads the whole pack.
- **Identity:** a pack instance is immutable. A re-fetch is compared against the retained size and
  checksum, which covers the catalog, before retained offsets are used. Replacing content means a new
  pack instance and an explicit install. The checksum detects corruption; it is not authentication.
- **Memory-backed packs:** caller bytes stay valid until close; eviction cannot free them or invent a
  reread location.
- **Failures:** source, I/O and outer-container failures are recoverable and stay with the pack. The
  existing retry configuration remains, including zero meaning unlimited. A terminal activation
  failure does not retry every frame.
- **Trusted content:** asset header and structural violations assert, per the locked pack rule. Value
  validation stays in the builder.

## 7. Context loss

The stable identity is `nt_resource_t`, not a GPU pool handle. Loss cannot be derived from frame state:
a loss and restore between frames leaves `context_lost` false, and an activator's zero means a device
limit as well as a loss. Recovery therefore has one explicit trigger.

**Engine:** when `g_nt_gfx.context_restored` is set after `nt_gfx_begin_frame`, the game calls
`nt_resource_restore_gpu()` in its own branch, before the frame's first pass (the
app runner links neither gfx nor resource, so it cannot). Every entry of a GPU type (MESH, TEXTURE,
SHADER_CODE, fixed by the engine per asset type) then retires its object and returns to `NONE`, including FAILED entries and
those a `pending` names. Ordinary activation rebuilds them from resident or reread bytes. While
activation is eager, every GPU entry of an open pack is rebuilt; with demand-driven activation (parked),
nothing unneeded would be rebuilt and no pack read for it. Recovery commits nothing by itself: a
`pending` publishes only through its normal rule. A headless registry never calls it and keeps no
gfx dependency. CPU-only objects survive.

**Game:** in the same `context_restored` branch the game recreates what it created and calls `bind`
again. The registry retains no generator data. Between loss and that call a borrowed handle stays
bound, and its generation and readiness guard its use, as today.

Discard draw state prepared against the lost context, then step and render normally behind readiness
gates. Recovery of programs and custom owners is specified in #509.

## 8. Enumeration and diagnostics

Production iteration is a count plus an index-based info accessor, with no allocation. Slots do not
move, so mutating between calls is legal, and new slots appear on the next pass. A record gives the
handle, name, type, `current`, `pending` and derived availability and pending outcome. Pack catalogs
enumerate separately; they answer a different question.

Keep source bytes, catalog, runtime CPU and GPU memory distinct, using type-owned counters or on-demand
aggregation rather than a new ledger.

## 9. Boundaries

Type modules own construction and destruction. The registries own demand, source lookup, pack object
ownership and publication. I/O stays behind `nt_fs` and `nt_http`. No generic loader, factory, observer,
dependency graph, transaction framework or operation pool is added, and no CMake target per concept.
Allocation belongs at explicit construction boundaries; idle steps and hot getters do no heap work.
