# Material System

Material = two shaders + render state + values. Numeric params are the bytes of the
program's `Material` uniform block, copied to the frame at each apply;
one material lives in one pool slot and is shared by handle — per-entity
variation goes through components, not material mutation. Sort order is
game-controlled, not a material property. Pack-loadable material assets are
planned but not yet implemented.

Related: [Shader System](shader.md), [Render Components](render-components.md), [Items, Sorting, Batching](items-sorting-batching.md)

## MaterialAsset purpose

`nt_material_init(desc)` initializes the material pool and returns `void`.
The descriptor must be non-NULL with positive `max_materials`. Invalid arguments,
double initialization and allocation failure assert; there is no recoverable
initialization result. A create on a full pool asserts too.

## Shaders and pipeline

`nt_material_create_desc_t.vertex_shader` and `fragment_shader` are declared
`NT_ASSET_SHADER_CODE` names, both required (asserted at create). The names may be empty: the
material is created before its shaders load. A material holds the pipeline of its two shaders and its
[render state](#render-state-and-material). gfx keeps one pipeline per pair and state, so materials equal in both
share it, and materials that differ only in state share the link
([shader](shader.md#runtime-objects-shadercode-program)).

`nt_material_step()` gives every material the pipeline of the shaders its names show now, and none when a
name is empty. The game calls it every frame right after `nt_resource_step()`, before the first pass.
It works only when `nt_resource_publication_epoch` moved, so a frame without changes costs one compare.
If the epoch did not move in the frame of a context restore, it asserts: `nt_resource_restore_gpu` was not called
before `nt_resource_step`.
`nt_material_get_info`, `nt_material_ready` and `nt_material_apply` assert that the step was not forgotten.
`nt_material_create` takes the pipeline
by the same rules.

A shader made at run time gets a name too: `nt_resource_declare`, then `nt_resource_bind` of the shader.
Clear the name (`nt_resource_clear`) before destroying the shader, and after a context restore make
the shader again and bind it. Pack shaders come back by themselves.

**Replacing shaders.** Assign or bind another shader under the name; every material that names
it takes the new pair at the step that finds both names `NT_ASSET_STATE_READY`. Unless that pair is
already linked, it then draws nothing until the link finishes, one frame at least. For a change without
a gap, name the new pair in a second material and switch once `nt_material_ready` is true.

To replace both shaders, assign both names in one frame. One may be created a few steps before the
other (activation budget, another pack still loading), and the material never links a new shader with
an old one: it keeps its pipeline until both have arrived. A replaced pack shader is destroyed one step
after the new one shows and takes that pipeline along, so the gap starts then. If the new pack is `FAILED`, the
material waits for `nt_resource_retry` or another assignment; after a context loss it has no old pipeline to
draw with meanwhile.

Unloading the new pack halfway empties the name that already shows its shader: the material draws nothing
until that name is assigned again. If the new shaders come from two packs, unloading only one of them can
mix the pair: its name keeps the old shader, now `READY`, next to the new one. Assign both names first.

**Budget.** A material takes its pipeline as soon as both shaders are there, drawn or not, so
`nt_gfx_desc_t.max_pipelines` holds every distinct pair and state that materials asked for since the shaders were made, destroyed
materials included, plus the pipelines
the game and the engine modules make themselves (the shape renderer takes 8). Old and new pipelines exist together until
the old shaders die: leave room for both. Old shaders the game keeps alive, under another name or as its own
objects, keep their pipelines.

`nt_material_ready(mat)`: the pipeline is ready, and every texture the material declares, or the
[placeholder](#placeholder-texture) in its place, can be bound. It is stricter than drawing: a renderer draws as soon as
the pipeline is ready, and a texture that has not arrived asserts there only if the program samples it. It says nothing about
what a renderer supplies (the atlas page, the font, the skin).
`nt_gfx_pipeline_ready(nt_material_get_info(mat)->pipeline)` asks about the pipeline alone.

## Params

A material's numeric params are the bytes of the program's `Material` uniform
block ([layout rules](../core/api-contracts.md#pipeline-handles)). The game mirrors
the block with a C struct and passes it as
`nt_material_create_desc_t.params` / `params_size`: NULL with size 0, or a
multiple of 16 up to `NT_MATERIAL_MAX_PARAM_BYTES` (256), asserted at create.
There are no param names: the block layout is the contract between the shader
and the struct.

`nt_material_create_desc_t.label` is an optional debug name in static storage;
renderers name the material in capture notes by it, `""` when it has none, and it names the
pipeline if the material is the first to ask for it.

A material keeps its params as CPU bytes and owns no GPU state.
`nt_material_set_params(mat, data, size)` replaces them (`size` must equal the
create-time `params_size`). `nt_material_apply` copies them into the uniform
frame stream, so a draw reads the bytes of its apply and a write reaches the
draws applied after it. Values that differ per object still belong in instance
data or a `Draw` block: one material per object costs a block per apply.

The stream copy follows `nt_gfx_bind_uniform_block`: bytes equal to the last
`Material` block of the frame copy nothing, other bytes cost `params_size` plus
up to 256 bytes of alignment. Budget `frame_capacity[NT_GFX_FRAME_UNIFORM]` for
the applies of params materials in all passes of a frame; materials sorted by
material copy once per run, interleaved ones once per apply. A context loss
leaves nothing to restore.

## Textures and draw textures

A material declares the samplers it owns by name: `textures[i] = {name, resource,
sampler}`, at most `NT_MATERIAL_MAX_TEXTURES` (4). The name is the sampler uniform;
`nt_material_create` asserts a non-NULL name and keeps its `nt_hash32_str` hash.
The slot index is not the texture unit: gfx resolves the name through immutable
program reflection, and two materials may list the same samplers in any order. Two
slots naming one sampler assert at create. A declared name the program does not
sample is ignored before its handle is inspected, so one material can over-declare
for a family of shaders. Normally each active slot must resolve to a texture, so
set a [placeholder](#placeholder-texture) for slots that load asynchronously.

A texture whose value is the draw's, not the material's, is a draw texture: the
caller passes it to `nt_material_apply` next to the material's declarations, and
the material never declares it. Each renderer owns one fixed name and always uses
the texture's default sampler (filter is a property of the texture): the sprite
renderer's atlas page is `u_texture`, the text renderer's curve texture of all fonts is
`u_curve_texture`, and the skinned mesh draws bind the deformation texture as
`u_skin_matrices` ([Mesh draws](architecture.md#mesh-draws)). A game drawing its own
pass with a material passes its per-draw textures (a render target, for instance)
the same way. A texture shared by a frame (a shadow map) stays a material slot on a
published resource.

### Placeholder texture

`nt_material_set_placeholder_texture(res)` names one texture for all materials: `nt_material_apply`
binds it for a material texture whose name is empty (not loaded yet, failed or cleared). The name itself stays
not ready. The placeholder is an ordinary texture name, assigned from a pack or bound; while it is empty there is
no substitution, so a game with an activation budget declares it first. `NT_RESOURCE_INVALID`, the default, means
no placeholder. It does not stand in for a draw texture: a missing one asserts when the program samples it. Code that reads
`nt_resource_get` itself gets 0 for an empty name and picks its own stand-in.

## Apply

`nt_material_apply(mat, draw_textures, count)` binds a material for the next draws,
in a pass. It binds the material's pipeline, which must be ready
(`nt_material_ready`, or `nt_gfx_pipeline_ready` as the renderers ask), binds the params at
`NT_GFX_SLOT_MATERIAL` (a material without params unbinds that slot, so a program
that reads `Material` asserts at its next draw instead of reading another
material's values) and applies the complete texture set: the material's textures,
resolved with `nt_resource_get` at the call, followed by the draw textures
(borrowed for the call; NULL iff `count` is 0; the total fits the program's sampler
units). gfx validates the set and drops what did not change, so applying an equal
material again ends `CACHE`. Every renderer applies through this one call, and so does a game that
records its own draws: apply, bind a vertex input, draw. To draw one pair of shaders with
another render state, make a second material; it shares the link.

## MaterialAsset binary layout

> **Status:** materials today are created at runtime from
> `nt_material_create_desc_t` (see `engine/material/nt_material.h`). There is
> no `NT_ASSET_MATERIAL` activator and no pack-loadable material format yet.
> The layout below describes the planned on-disk shape once material assets
> become pack-loadable. `ShaderAssetRef` and `TextureAssetRef` are also
> planned types.

```c
// In-memory header (NOT a C struct with FAM) — PLANNED, not yet implemented
typedef struct MaterialAssetHeader {
    ShaderAssetRef vertex_shader;
    ShaderAssetRef fragment_shader;

    nt_render_state_t state;

    uint16_t params_size; /* bytes of the `Material` block, a multiple of 16 */
    uint16_t texture_count;
} MaterialAssetHeader;
```

    Binary layout in pack :

```text
┌─────────────────────────┐
│ MaterialAssetHeader      │
├─────────────────────────┤
│ uint8_t params[params_size] │
├─────────────────────────┤
│ TextureAssetRef          │
│   textures[texture_count]│
└─────────────────────────┘
```

At runtime, params and textures are accessed via computed offset from header pointer
(the params are the std140 bytes of the `Material` block, bound as they are):

```c
const uint8_t *material_get_params(const MaterialAssetHeader *h) { return (const uint8_t *)h + sizeof(MaterialAssetHeader); }

const TextureAssetRef *material_get_textures(const MaterialAssetHeader *h) { return (const TextureAssetRef *)(material_get_params(h) + h->params_size); }
```

**Note:** C does not allow two flexible array members in one struct. The layout above uses computed offsets instead.

## One material, one copy

No duplicated material data. Material is created once (either from code via descriptor or loaded from pack asset in the future) and lives in a single pool slot. Multiple entities reference the same material handle.

Per-entity variation (e.g. per-character color, dissolve progress) goes through instance data (a game instance layout, see [render architecture, Mesh draws](architecture.md#mesh-draws)) or a `Draw` block, not material mutation — the material stays shared.

Material-wide params (e.g. a global alpha cutoff or a fog color) can be replaced at runtime with `nt_material_set_params`. This changes the values for every entity sharing the material, for the draws applied after the write ([Params](#params)).

## Attr map

`attr_map` names custom per-vertex attributes of the sprite path (UI widgets,
sprite custom-attr blocks). A mesh feeds every stream at the location its pack
carries ([shader, Attribute locations](shader.md#attribute-locations)), so a
mesh or skinned mesh material declares no `attr_map`; the mesh renderer asserts
that the material has no `attr_map` when a run changes material.

## Attr defaults

`has_attr_defaults` opts a material into per-attr defaults:
`attr_map[i].default_value` is the vec4 a sprite emit without its own custom
block bakes for attr *i* ([Sprite custom-attr block](items-sorting-batching.md#sprite-custom-attr-block)).
Zero-init means no defaults. What the values mean is the shader's contract. Defaults are values: they
never enter pipeline or vertex-input keys. Only the sprite renderer reads them;
the mesh renderer ignores them.

## Texture resolve

A material stores the declared `nt_resource_t` for each texture slot and never a
resolved handle; `nt_material_apply` resolves them with `nt_resource_get` at each
call. A sprite's atlas page is the renderer's draw texture, not a material slot, and a
ready atlas always has its pages. An unresolved material slot the program samples
asserts unless the placeholder covers it.

Between `nt_resource_init` and `nt_resource_shutdown`, an assigned asset appears under a
name only inside `nt_resource_step`; `nt_resource_bind`, `nt_resource_clear`, `nt_resource_unload` and
`nt_resource_restore_gpu` change the name at once. `nt_resource_shutdown` ends every
name: a material that outlives the resource module asserts on its next resolve. A frame
that changes names and steps resources before it emits or draws sees one set of
handles across every renderer, and a material created mid-frame binds its
textures on its first draw. Changing a name between submissions within one
frame is unsupported: commands already open keep the handles they resolved.

`nt_resource_step` destroys GPU objects of pack assets, so
it runs before the frame's first pass (the frame rule). Bound objects stay with the
game. After a restore a material resolves 0 until a
later step has created the asset again. A placeholder covers the gap once it is back itself: a bound texture
when the game has made and bound it again, a pack texture when a step has created it.

## Render state and material

A material stores an `nt_render_state_t` (blend, depth test/write/comparison, cull mode, polygon offset), the same struct a pipeline desc takes, because it is a property of the surface, not the pass. The pipeline is made from the two shaders and this state when both shaders are there, not at draw time; the mesh vertex layout is baked into a separately bound vertex-input object (see render/architecture.md).

`depth_func` applies while `depth_test` is on. The zero value is `NT_DEPTH_LEQUAL`: a surface drawn later at
exactly the same depth passes.

`nt_blend_state_t` is the public, backend-neutral fixed-function blend state. It
contains separate source and destination factors and operations for RGB and
alpha, plus the constant blend color. Constant color components must be finite
and in `[0, 1]`. A zero-filled state disables blending. The complete WebGL 2
core factor and operation sets are public. An invalid state asserts when
the pipeline is made: at create, or in the `nt_material_step` that finds both
shaders. That covers the blend factor and operation ranges (enabled or not),
`cull_mode`, `depth_func` and the blend combinations WebGL rejects.
`nt_material_create` itself asserts every `attr_map` location below
`NT_GFX_MAX_VERTEX_ATTRS`: the sprite renderer packs them into its vertex-input key.

The fragment shader output is the source (`src`); the color already stored in
the pass target is the destination (`dst`). For each channel, the enabled blend
state computes:

```text
result = operation(src * src_factor, dst * dst_factor)
```

RGB and alpha use their own factors and operations. `MIN` and `MAX` follow the
graphics API rule and ignore factors. The pass does not reinterpret the state
based on its target.

Common states are returned by functions, so callers can use a preset directly
or edit the returned struct before material creation:

| Function | RGB result | Alpha result |
| --- | --- | --- |
| `nt_blend_opaque()` | blending disabled | source replaces destination |
| `nt_blend_alpha()` | `src.rgb * src.a + dst.rgb * (1 - src.a)` | source-over |
| `nt_blend_alpha_premultiplied()` | `src.rgb + dst.rgb * (1 - src.a)` | source-over |
| `nt_blend_additive()` | `src.rgb * src.a + dst.rgb` | destination preserved |
| `nt_blend_additive_premultiplied()` | `src.rgb + dst.rgb` | destination preserved |
| `nt_blend_subtractive()` | `dst.rgb - src.rgb * src.a` | destination preserved |
| `nt_blend_subtractive_premultiplied()` | `dst.rgb - src.rgb` | destination preserved |
| `nt_blend_multiply()` | `dst.rgb * src.rgb` | destination preserved |

Straight and premultiplied presets are separate because the blend unit cannot
infer how the shader encoded `src.rgb`. A premultiplied shader must output RGB
already multiplied by source alpha; a straight shader must not. Multiply uses
RGB as a multiplier instead: white is a no-op and black fully darkens. To shape
it by coverage, the fragment shader outputs
`mix(vec3(1.0), tint, coverage)` as RGB.

Blend state is immutable after `nt_material_create`. A game that switches blend
state creates separate materials sharing the same shader and texture resource
handles, and so one link, then selects the required material. Params remain mutable through
`nt_material_set_params`.

Sort order is **not** a material property. Sorting is game-controlled: game code gets entities by tag, sorts them (by material for opaques, by depth for transparents, or any custom order), and submits draw items to the renderer in that order. The renderer draws in submission order and batches consecutive compatible items. See [Sorting Policy](items-sorting-batching.md).
