# Render Items, Sorting, Batching

The CPU-side draw pipeline: game-defined render tags, the 16-byte thin render
item (sort_key + entity + batch_key), pass-controlled sorting policy, and
renderer-specific batching/instancing (sprite CPU batching, mesh instancing).
sort_key controls draw order; batch_key controls instancing compatibility —
independent concerns.

Related: [Rendering Architecture](architecture.md), [Render Components](render-components.md), [Material System](material.md)

## Render Tags

### RenderTag philosophy

Render tags are **game-defined**, not engine-enum-defined. Tags are `nt_hash32_t` values created via `nt_hash32_str()`.

```c
nt_hash32_t TAG_WORLD = nt_hash32_str("world");
nt_hash32_t TAG_UI = nt_hash32_str("ui");
nt_hash32_t TAG_DEBUG = nt_hash32_str("debug");
```

### What tags mean

RenderTag means: pass category, render grouping chosen by game, filter for pass building.

RenderTag does **not** mean: component type, mesh vs sprite vs text, material type.

The renderer backend and low-level render API do not know about tags. Tags are used by game code for filtering, grouping by pass, choosing sort/batch policy.

## Render Items, Sort Keys, Batch Keys

### RenderItem concept

A RenderItem is a **CPU-side prepared draw record**, not a GPU object.

```text
Entity / components
    → RenderItem build
    → sort
    → renderer consumes
    → GPU draw calls
```

### RenderItem model

Minimal render item — sorted draw record, not a fat data carrier. Renderers read per-entity data (world matrix, color) from components when consuming items, in their `draw_list`.

```c
typedef struct nt_render_item_t {
    uint64_t sort_key;  // 8 bytes — encodes material+mesh for opaque, depth for transparent
    uint32_t entity;    // 4 bytes — raw entity id
    uint32_t batch_key; // 4 bytes — renderer-defined compatibility token
} nt_render_item_t;     // 16 bytes, naturally aligned
```

**batch_key vs sort_key:** `sort_key` controls draw order and is pass-defined.
`batch_key` identifies compatibility as defined by the renderer consuming the
item. The two policies are independent: a depth/layer key may control order
while the renderer's token identifies reusable state.

**Why no inline world_matrix:** Instance packing reads world_matrix + color from component arrays via entity lookup (scattered access). Inlining them in the render item (96B) would make packing sequential, and a wider element costs proportionally more per sort pass. `nt_sort_by_key` is already the typed radix sort (`engine/render/nt_render_items.h`), so the remaining lever at 10K+ is an indirect sort over indices.


### Sort key meaning

Sort key determines item order in the final draw sequence for a pass. It is pass-dependent. There is not one universal sort key layout for all passes.

**Material-sorted pass:** sort by material/state/pipeline/texture.

**Depth-sorted pass:** sort by depth first, then other fields as tie-break.

### Batch key / run detection

The game fills `batch_key` through the helper owned by the concrete renderer.
Renderers compare consecutive tokens to detect runs:

```c
while (run_end < count && items[run_end].batch_key == items[run_start].batch_key) run_end++;
```

Equality is authoritative for the state encoded by the token: it allows the
renderer to reuse that state from the run leader. Equal tokens for incompatible
encoded state violate the caller contract and may draw with the wrong state.
Store renderer-helper tokens unchanged. Below the renderers, gfx joins
contiguous non-instanced draws that have no state change between them
and no execution of the stream in between
([draw merge](architecture.md#binding-dedup-and-draw-merge)); under that
section's index and shader contract this leaves the picture and the order unchanged. To force a renderer boundary (separate runs or
commands) between otherwise compatible items, split them across separate lists
(`draw_list()` calls); gfx may still join the resulting draws.

`nt_mesh_renderer_batch_key(material, mesh)` packs the two 16-bit pool slot
indices as `material_slot << 16 | mesh_slot`. This is exact for simultaneously
live handles without widening the render item. Generation bits are omitted
because the list has a bounded lifetime: each key is built from the current
material and mesh bindings of that same `item.entity`; until
`nt_mesh_renderer_draw_list()` returns, the entity and required components stay
alive, neither binding changes, and neither referenced live resource is
destroyed or has its slot reused. The material, its textures and the mesh stay
live until the frame executes (see [Mesh draws](architecture.md#mesh-draws)).

Skinned meshes draw directly through `nt_mesh_renderer_draw_skinned`: the caller
groups compatible `(mesh, material, deformation texture)` instances into one
buffer run; frame origins and alpha stay per-instance so equal batches do not
require matching poses or frames. See
[Skeletal animation — Renderer](../skeletal/skeletal-animation.md#renderer).

`nt_sprite_renderer_batch_key(material, page_resource)` packs the material's
16-bit pool slot and the current GPU texture's 16-bit pool slot. The page resource
is a stable uint32 index from the sprite component's resolved-region cache;
the helper resolves its current texture with one O(1) `nt_resource_get`, without
searching the atlas. Different resource names publishing the same texture,
including a shared placeholder, yield equal keys for the same material.
The game excludes unresolved sprites and
resolved tombstones before calling the helper; tombstones have no page resource.
The same bounded-lifetime rule applies through
`nt_sprite_renderer_draw_list()`: the material binding and published GPU texture
stay live and unchanged from item construction until the call returns. Recompute
keys for the next list after provider changes; context restore discards old lists.
A not-yet-loaded page without a placeholder has texture slot zero: its run is
skipped, whatever the material samples.
A run draws with its first item's page: equal keys share the page by contract,
so the renderer checks no page per item. Transform and drawable color may change
after item construction because neither renderer's key encodes them.

## Sorting Policy

### Sort policy is pass-controlled

The game decides sort mode for each pass. Typical modes: sort by material/state, sort by depth, no sort, custom order + tie-break.

`NT_SORT_DEFINE` checks buffer preconditions through `NT_ASSERT` using the mode
exported by `nt_core`, independent of header include order.

`nt_sort_by_key(items, count, scratch)` sorts ascending and stably by
`sort_key` only. It deliberately ignores `batch_key`, so equal primary keys
preserve the game's input order.

`nt_sort_by_key_then_batch(items, count, scratch)` is the opt-in stable
lexicographic policy: `sort_key` is primary and `batch_key` is secondary. It is
useful when the primary key deliberately creates coarse ties and reordering
inside a tie is permitted. Do not use it for transparent, UI, or other passes
whose equal-key input order is semantically significant. Both functions use
caller-provided separate scratch storage and allocate no heap memory.

### Depth sorting

Depth is computed on CPU only when needed. Transparent/depth-sensitive passes compute depth. Opaque/material passes may skip depth entirely.

**Do not compute depth for all items by default.**

## Batching and Instancing

### Renderer-specific batching

#### SpriteRenderer

CPU batch: SpriteRenderer consumes consecutive `batch_key` runs, writes their
vertices and absolute `uint32_t` indices into frame storage, and records one
indexed draw per run. Rect and polygon sprites share the same generic indexed
path — see [Sprite batching strategy](#sprite-batching-strategy). Atlas regions still carry `NT_ATLAS_REGION_FLAG_QUAD_*`
metadata for a future GPU-instanced rect renderer (planned, #176); the current
SpriteRenderer ignores those flags.

#### MeshRenderer

MeshRenderer draws consecutive equal-key runs with GPU instancing. Each run
shares one mesh and material; different meshes are not merged. A run is never
split: `draw_list` packs each run into one allocation of the frame vertex stream it is given.

### Mesh instancing

Each instance supplies its world transform and drawable color
(`nt_mesh_instance_t`, see [color](architecture.md#color)). Like the sprite emit,
the instance pack reads the transform and drawable views directly and does not
check item liveness: an item whose entity was destroyed, its index reused, packs
the new entity's data. Only the first item of each run goes through the asserting
material and mesh component accessors. `draw_list` packs these attributes into
vertex frame storage, uploaded when the stream executes, and records one
`nt_gfx_draw_indexed_instanced` per run for indexed
meshes or `nt_gfx_draw_instanced` for non-indexed meshes. Material parameters
remain shared by the run.

WebGL 2 provides native `drawArraysInstanced` / `drawElementsInstanced` — no extension management needed.

### Sprite batching strategy

Sprite renderer: gather sorted sprite render items, resolve component SoA views
once, and per run of equal `batch_key` record its state once, write each item's
vertices and indices into frame storage, and record one draw. `batch_key` is the
renderer-defined material-and-page compatibility token. Immediate emits
(`emit_region`, `emit_slice9`, `emit_geometry`) record their state and draw at
each call; the gfx front-end drops the equal binds and merges contiguous draws,
so adjacent compatible emits from separate calls draw once. Every emit and run
records at the call, so it needs an open pass, and call order is draw order.

Rect and polygon sprites use the same generic indexed path. The renderer
does not keep a separate static-quad fast path unless measurements show a clear
win on the target workload; this keeps the sprite batching code small and makes
draw splitting depend only on state changes.

### Sprite custom-attr block

A material with an `attr_map` extends the sprite vertex by one FLOAT4 per attr.
Each non-ECS emit takes an optional block (`custom`, `custom_bytes`) baked into
all its vertices, like color. The source per emit is: the emit's block, else the
material's attr defaults ([Attr defaults](material.md#attr-defaults)), else an
assert. So plain and custom-attr emits can share one custom-attr material and
one draw. A stride change is a material change, so it starts a new draw; plain
and custom-attr materials mix freely. ECS emits pass no block, so a custom-attr
material there needs attr defaults.

A shader that derives a quad corner from `gl_VertexID & 3` needs each quad to
start at a multiple of four vertices. Every immediate emit starts there: its
vertex allocation aligns to four vertices, leaving up to 3 unreferenced vertices,
and indices are absolute, so the padding never splits a merge. A `draw_list` run
starts there too, but its items follow contiguously.

## UI draw ordering (nt_ui walker)

The UI walker has **three independent ordering axes** — do not conflate them:

1. **Tree root** — the stacking axis. Clay sorts its tree roots (the document
   and every floating element) by accumulated zIndex, then declaration; a later
   root paints whole over an earlier one, in the same order the pointer is
   arbitrated ([Front-most arbitration](../ui/nt-ui.md#front-most-arbitration)).
   A 3D ctx with depth-writing panels is the exception: there the depth test
   decides what is drawn on top ([Render-time pipeline](../ui/nt-ui.md#render-time-pipeline), #875).
2. **Scissor / custom commands** — hard barriers. A segment is a run of
   segmentable commands of one tree root; a root change, SCISSOR and CUSTOM
   cut it. Sprites and text record at the call, so neither crosses it.
3. **layer** — batch order *within* a segment (256 layers, `uint8_t`; 240-255
   are engine-reserved for debug overlays; bitmask multipass). Layer comes from
   the **widget call** (`data->layer`, `label_layer`), never from a style — so
   a game can batch e.g. all sprites before all text.

Rich text's [per-atom z-layers](../ui/rich-text.md#per-atom-z-layers-explicit-draw-order)
are a *different*, block-internal mechanism (bands inside one CUSTOM
command) — they do not interact with the walker's layer axis.

Floating subtrees that must stay inside a scroll clip declare
`clipTo = ATTACHED_PARENT`; a raw floating leaks past the scroll's scissor.
