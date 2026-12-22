# Render-Related Components

Separate components per renderable kind, not one universal component: drawable
(tag/visible/color), mesh and material handle components, the SoA sprite
component (atlas + region_hash identity, cached resolve, origin override, flip,
explicit resource sync), and the planned text and shadow components.

Related: [Items, Sorting, Batching](items-sorting-batching.md), [Material System](material.md), [Resource System](../assets/resource.md)

The architecture supports different renderable kinds via separate components, not one universal component.

## Common render state

The drawable component is SoA. Fields:

| Field   | Type          | Default      | Notes                                |
|---------|---------------|--------------|--------------------------------------|
| tag     | `nt_hash32_t` | `{0}`        | pass/group filter; set via `nt_hash32_str("world")` etc. |
| visible | `bool`        | `true`       | render visibility only               |
| color   | `uint32_t`    | `0xFFFFFFFF` | RGBA8 `0xAABBGGRR` object tint / alpha multiplier |

Accessors for `tag` and `visible` return mutable pointers. Color is stored and
set as packed RGBA8 ([color](architecture.md#color)): build it with
`NT_RGBA8` or `nt_color_pack` (`engine/color/nt_color.h`); floats clamp to
[0,1] and quantize to 1/255.
`nt_render_is_visible` hides an entity whose alpha byte is 0 (alpha below
1/510), whatever its material's blend. API lives in
`engine/drawable_comp/nt_drawable_comp.h`.

Per-entity shader params do not come from a component: the game packs them into its own instance layout and draws with the mesh core ([render architecture, Mesh draws](architecture.md#mesh-draws)).

## Mesh component

Per-entity mesh handle. The component stores a single `nt_mesh_t` per entity
(typed handle from the gfx module); accessor returns a mutable pointer:

```c
nt_mesh_t *nt_mesh_comp_handle(nt_entity_t e);
```

API in `engine/mesh_comp/nt_mesh_comp.h`. There is no `MeshComponent` struct
or `MeshAssetRef` wrapper — just one handle per entity.

## Material component

Per-entity material handle. The component stores a single `nt_material_t`
per entity (handle from the `nt_material` module); accessor returns a
mutable pointer:

```c
nt_material_t *nt_material_comp_handle(nt_entity_t e);
```

API in `engine/material_comp/nt_material_comp.h`. There is no
`MaterialComponent` struct — just one handle per entity. The `nt_material`
module behind the handle is described in [Material System](material.md).

The handle survives a GPU context restore: recovery destroys and relinks
programs, not materials, so a component never needs re-binding.

## Sprite component

The sprite component is a SoA module — there is no monolithic `SpriteComponent`
struct. Each sprite-bearing entity contributes one row across parallel dense
arrays (atlas handle, region hash, cached atlas object and resolved region data,
effective origin, flag bits). The module owns those arrays directly and
exposes them via per-entity accessors and a bulk view (see header
`engine/sprite_comp/nt_sprite_comp.h` for the full API).

### Identity

Sprite identity is the pair `(nt_resource_t atlas, uint64_t region_hash)`.
That pair survives atlas replacement, context restore and region renumbering.

The runtime additionally caches:

- **Atlas object** — the `nt_atlas_t` the region was resolved in; a different
  published object means the atlas was replaced or rebuilt.
- **Resolved region index** — `uint16_t` index into that object's region table.
- **Resolved region data** — geometry pointers and the page texture, borrowed
  from the atlas object; the batch-key helper reads the page directly.
- **Effective origin** — `float[2]`, either authored from the region or
  overridden by the game.
- **Flag byte** — `FLIP_X`, `FLIP_Y`, `ORIGIN_OV`, `RESOLVED`.

These are implementation details. Game code reads them through the public
accessors; layout (SoA, packed flags, sentinel choices) is not part of the
contract.

### Binding modes

Two ways to bind a sprite to a region, picked by what the game knows:

- **By hash (slow path, async-friendly).** Game knows `region_hash` only.
  The atlas may not be ready yet. Sync resolves the hash to a region index
  on the next `nt_sprite_comp_sync_resources()` once the atlas is published.
  Cost: one hash-table lookup per sprite per resolve.
- **By index (requires a published atlas).** Game already knows the numeric
  region index of the current atlas object — typically because it cycled an
  animation frame. `set_region` resolves at once and keeps the region's name.

Either way the binding's identity is the atlas resource and the region name. A
replacement or restored atlas is a new object with its own indices: sync finds
the name again in it, and a name the new object lacks leaves the sprite
unresolved, keeping its name so a later object can resolve it. A region index
read back from a sprite is valid for the current object only; animation logic
that cycles indices rereads them after each resource change.

### Origin override and flip

Each sprite carries an effective origin (`float[2]`). By default it tracks
the region's authored origin from the atlas. The game may override it with
`set_origin(x, y)`, which sets the `ORIGIN_OV` flag and pins the value across
subsequent atlas republishes. `reset_origin()` clears the override and restores
the authored value immediately for a resolved sprite. An unresolved sprite gets
`{0, 0}` until resource sync resolves its region and applies the authored origin.

Flip is a pair of flag bits (`FLIP_X`, `FLIP_Y`) toggled via `set_flip`.
They are pure state — no resolve, no atlas interaction. The renderer mirrors
by negating the sprite's local positions around its origin, so a nine-patch
sprite mirrors exactly like a plain one. An ECS nine-patch renders at its
source size; the transform's scale scales its corner bands too, and
`slice9_scale` is the only knob against that.

### Lifecycle

```c
nt_sprite_comp_init(&(nt_sprite_comp_desc_t){.capacity = 4096});
/* per-frame: */
nt_resource_step();
nt_sprite_comp_sync_resources(); /* explicit, after publication */
/* on shutdown: */
nt_sprite_comp_shutdown();
```

Capacity is set once at init (see [Memory Policy — capacity policy](../runtime/memory.md)). All SoA arrays are allocated up
front and never grow.

### Resolution flow

Resolution is explicit, not renderer-driven magic:

- game code requests / mounts resources
- `resource_step()` publishes winners
- game code calls `nt_sprite_comp_sync_resources()` (or equivalent system)
- sync iterates dense sprite rows when the resource publication epoch
  advanced or any sprite was bound since the last call; a per-row compare of
  the cached atlas object keeps stable frames cheap
- `nt_sprite_comp_view()`, `nt_sprite_renderer_draw_list()` and
  `reset_origin` assert that a sync ran after the last change of the resource
  publication epoch (a step that publishes, an unmount, an unregister or a
  restore): resolved views borrow the atlas object, which such a change may
  destroy. A bind only unresolves its own row, which stays unresolved
  until the next sync
- sprite render-item build skips unresolved sprites

### Bulk iteration

`nt_sprite_comp_view()` returns base pointers into the dense SoA arrays plus
the live count and an `entity_indices` array (dense → entity index) for
joining sprites with other components. Pointers are stable for the lifetime
of the module; values shift on add/remove (swap-and-pop) so views must not
be cached across mutations.

> **Status:** sprite_comp, atlas runtime data, explicit resource sync, and the
> dedicated SpriteRenderer are implemented. Sprite render-item construction is
> still game-side code: the engine consumes caller-provided render-item arrays
> and does not introduce a hidden sprite scheduler.

Sprite is a separate render kind, not a special mode of mesh.

## Text component

> **Status:** the text component module does not exist yet — only the
> `nt_font` module backing it is implemented (`engine/font/nt_font.h`).
> The shape below describes the planned component.

```text
text_comp fields (planned):
  font   nt_font_t   /* handle from nt_font_create */
  text   StringId    /* intern-table reference, design TBD */
```

`nt_font_t` is a pool-backed handle to a font instance. A font instance owns one GPU curve texture and a glyph cache with one texture row per slot (see the resource chapter, "NT_ASSET_FONT binary format"). Font data is one owned payload that merges every `nt_font_fill`, for example disjoint Latin and CJK subsets from separate packs. Overlaps assert; the builder selects ranges. Glyphs are decoded and uploaded to GPU on first lookup, not on asset load.

StringId references a string in a string pool/intern table (detail deferred to implementation phase).

## Shadow component

> **Status:** the shadow component module does not exist yet. The shape
> below describes the planned component once a shadow pass lands.

```text
shadow_comp fields (planned):
  enabled            bool
  mesh_override      nt_mesh_t       /* optional override; INVALID = use primary mesh */
  material_override  nt_material_t   /* optional override; INVALID = use primary material */
```

If missing: object does not participate in shadow pass. If present and enabled: use override mesh/material if valid, otherwise use primary mesh/material or default shadow path.
