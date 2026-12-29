# API Contract Style

This chapter defines how Neotolis public C APIs spell storage ownership,
pointer lifetime, nullability, callback/user-data scope, and output parameters.
It is a style contract, not a new ownership system, and it does not change the
engine/game boundary from [Principles](principles.md).

Related: [Principles](principles.md), [Memory Policy](../runtime/memory.md),
[Resource Registry](../assets/resource.md),
[Logging, Errors, Debugging](../debug/logging-errors-debugging.md)

## Scope

- Apply this vocabulary to new public headers and to touched API comments.
- Do not rename public symbols, fields, or typedefs only to match this chapter.
- On a deliberate breaking-change branch, rename or reshape an actively
  misleading API instead of explaining the mismatch with a comment.
- Do not change behavior to make a lifetime easier to describe. If the current
  behavior is bad, fix it through a focused spec and code change.
- Keep exact per-API lifetimes next to the API declaration or in the module
  chapter; this chapter defines the shared vocabulary.
- Do not introduce refcounting, smart-pointer layers, heap copies, or extra
  indirection in hot paths for style compliance.

## Required Contract

Public APIs in this chapter's scope that expose a pointer, callback, handle,
pointer-carrying struct, or output parameter must make the applicable questions
clear from the signature, name, or nearby comment:

- which storage backs pointer data: caller, module, frame scratch, pack blob,
  external runtime object, or caller-provided output
- who may mutate that storage
- who frees it, and with which function
- for containers, arrays, or pointer-carrying structs: whether ownership is
  outer storage only, elements/subpointers only, both, or neither; name the
  free path for each owned layer
- whether the callee may store the pointer, and until which unregister, clear,
  destroy, replacement, or shutdown event
- the exact invalidation event: next call, named mutation,
  the scratch reset (`nt_arena_reset(&g_nt_mem_scratch)`), close, destroy, shutdown, etc.
- whether `NULL` is a valid result/input or a programmer bug
- for output parameters, including `out_*`, size, count, progress, and data
  pointers: whether the pointer itself may be `NULL`, what value is written on
  success/failure, and whether the value written through it may be `NULL`; if
  not stated, the output pointer is required
- for pointer-plus-count views, whether `data` is guaranteed non-NULL when
  `count > 0`
- which failures are recoverable return values and which are `NT_ASSERT`
  contract violations

Avoid vague words such as "temporary" or "owned" without the invalidation event
or free path. A good contract says "valid until X" and "freed by Y".

Input pointers are borrowed only for the duration of the call unless the API
says it copies, stores, consumes, or pins them.

What a struct argument means decides how it is passed:

- A value (a handle, a hash, a color, `nt_texture_rect_t`) of at most 16 bytes on
  every target is passed by value: `NULL` cannot be represented and the call takes
  no `&`. The limit bounds the copy: on wasm a struct of several fields travels as
  a pointer to a copy the caller makes.
- A description (a descriptor, style or options struct) is passed by `const`
  pointer whatever its size, so a new field never changes the signature.
- A larger value, an optional argument (`NULL` means absent) and an array are
  passed by `const` pointer too.

Not in this form yet: `nt_ui_menu_item_ex`, `nt_ui_menu_submenu_begin_ex`,
`nt_input_feed` and `nt_input_inject` take a
larger struct by value.

If the primary invalidation event cannot be named precisely, or the invalidating
mutation set is open-ended, prefer a handle, caller-filled output, or explicit
copy over returning a raw pointer. Multiple explicit events are OK when written
as "until X or Y, whichever happens first."

## Naming Rules

| Word | Rule |
|---|---|
| `init` / `shutdown` | Initializes or tears down module state or caller-provided storage. Does not imply heap ownership by itself. |
| `create` / `destroy` | Creates a logical object, handle, or registry entry; the API must state who owns it and which teardown verb applies. Avoid in hot paths. |
| `make` / `destroy` | Module-local synonym where already established, e.g. gfx resource creation. Do not rename only to normalize. |
| `find` | Pure lookup. Must not allocate or create. Missing value is a normal result. |
| `get` | Returns a current value or borrowed view with a named owner event. Caller must not free. |
| `peek` | Returns a mutation-sensitive borrowed pointer. Caller must not store it. |
| `view` / `nt_*_view_t` | Non-owning pointer plus length/count, passed by value. No implicit NUL terminator. Backing lifetime must be stated. |
| `copy` | Makes an owned deep copy. Input may die after the call returns. |
| `take` | Transfers ownership from callee to caller. Caller frees through the documented function. |
| `consume` | Transfers ownership from caller to callee. Success and failure ownership rules must be documented. |
| `pin` / `unpin` | Extends lifetime of engine-owned backing storage without transferring free responsibility. Reserve for real pin semantics. |
| `retain` / `release` | Reserve for real refcounted APIs only. Do not use as vague synonyms for `pin` or `destroy`. |
| `out` / `out_*` | Caller-provided output storage. Pair pointer outputs with count/capacity where applicable. |

Use `peek` instead of `get` when the returned pointer is mutation-sensitive
slot/module auxiliary state that must not be stored, such as a pointer
invalidated by the resource step. Established `get_*` pointer APIs may
keep their names when renaming would only normalize style, but their lifetime
and invalidation events must be explicit.

Use `take` and `consume` only for real ownership transfer. If no ownership
moves, do not use either word. Never write bare "takes ownership"; say from
whom to whom, and name the free function or destroy event.

## Scratch-Backed Results

Scratch-backed public results are backed by `g_nt_mem_scratch`, are valid exactly
until the next `nt_arena_reset(&g_nt_mem_scratch)` or a rewind to a mark taken before
them, and must not be freed or stored beyond that point. Do not describe them as valid "until end of frame"; reset placement
is the contract. Full scratch ownership rules live in
[Memory Policy](../runtime/memory.md).

## Callbacks And User Data

Treat `(fn, user_data)` as one registration unit. The API must state:

- whether `user_data` is stored or only passed through during the call
- invocation scope: during this call, until unregister, until replaced, until
  destroy, or until shutdown
- cardinality: zero, one, or many callback invocations
- how long stored `user_data` must remain valid
- whether each stored `user_data` value has a destroy callback, and whether
  that callback runs exactly once for that value
- replacement behavior and failed-registration ownership
- if there is no destroy callback, that the engine never frees `user_data`
- whether the callback may re-enter the module that invokes it, and which
  mutating or accessor APIs are legal from that callback context

Callback scope should use operational wording: "only during this call", "until
unregister", "until replaced", "until context destroy", "until shutdown", or
"until the destroy callback fires".

## Handles

The contracts below describe the real implementation. `nt_gfx_stub` is the
explicit no-graphics composition: creation/activation returns invalid handles,
queries return empty results, and commands are inert. It has no GPU resources
or shader interface to validate. Headless applications omit renderer calls;
see [stub semantics](module-layout.md#stub-semantics-and-capability-queries).

Generational handles are values, not owned pointers. Passing a handle does not
transfer ownership of the backing resource. An API that destroys, unregisters,
invalidates, or releases backing state must say so explicitly.

`nt_resource_bind` shows an object under a name without taking it over: the game
still destroys it, after clearing or rebinding the name.

Every gfx pool sized by `nt_gfx_desc_t` (`max_shaders`, `max_programs`,
`max_pipelines`, `max_vertex_inputs`, `max_buffers`, `max_textures`,
`max_render_targets`, `max_meshes`) asserts when a create finds it exhausted:
the budget is configuration, not a runtime outcome.

Frame-scoped values are plain values with no generation: a frame storage offset
(`nt_gfx_frame_alloc`) and a dynamic deformation binding (`nt_skeletal_gpu_reserve`)
stay valid until the owning pool's next `begin_frame` (`nt_gfx_begin_frame` for
offsets; `nt_skeletal_gpu_begin_frame(&gpu)` for dynamic bindings); a context
loss/restore invalidates a binding. These values carry no stamp; each owner
asserts only its frame order (one `begin_frame` per gfx frame).

A bank deformation binding (`nt_skeletal_bank_lookup`) is not frame-scoped: it
carries the bank's generational `nt_texture_t` handle plus plain texel origins
and `alpha` with no stamp, survives `begin_frame`, and stays valid until the
next `nt_skeletal_bank_bake`, `nt_skeletal_bank_shutdown`, or context loss.

### Program handles

`nt_program_t` is the linked (vertex, fragment) pair and has exactly one owner:
whoever called `nt_gfx_make_program`. Pipelines and materials store the handle
without owning it. Destroying the program destroys its pipelines; the owner
does not need to walk them. Shader stages have independent lifetimes: destroying
a stage handle does not affect a program linked or linking from it; a pending
link keeps the stage's GPU object for its
[failure diagnostics](../render/shader.md#runtime-objects-shadercode-program).

The optional program label is a debug name in static storage and is not identity; see
[shader diagnostics](../render/shader.md#runtime-objects-shadercode-program).

A program's linked executable and identity are immutable after
`nt_gfx_make_program`, and so are its sampler units and block bindings.
Recovery requires the owner to destroy the old program and link a new handle.

Handle validity and readiness are separate. `nt_gfx_program_valid` reports
whether the handle still refers to a live slot; `nt_gfx_program_ready` reports
whether the link finished on the current context. `nt_gfx_make_program` only
starts the link, and `nt_gfx_begin_frame` finishes it, so a new program is
ready no earlier than the next frame and never becomes ready inside a
frame (see [shader](../render/shader.md#runtime-objects-shadercode-program)).
Processing context loss clears readiness while handles stay valid, and because
no API relinks, that program never becomes ready again: a valid program that is
not ready is either still linking or lost. `nt_gfx_make_pipeline` accepts a
linking or ready program; while the loss is latched it returns invalid, and after
the restore a lost program asserts. Binding a pipeline whose program is not
ready asserts.

`nt_gfx_make_pipeline` is get-or-create: a descriptor equal to a live
pipeline's returns that
handle and records a `CACHE` result. gfx owns pipelines; there is no pipeline
destroy. A pipeline lives until its program is destroyed, a context loss, or
`nt_gfx_shutdown`, so `max_pipelines` budgets every distinct state made
on live programs. Animated values belong in uniforms, not in new pipelines.

`nt_gfx_destroy_program` accepts `NT_PROGRAM_INVALID` as a no-op and asserts on
a stale non-zero handle. Clear the owner's variable to `NT_PROGRAM_INVALID`
when destroying it.

A link failure is a developer error and asserts: on native in the `nt_gfx_begin_frame`
that finishes the link, on the web in a later one; an invalid stage handle and an exhausted program pool
assert at `nt_gfx_make_program`.

Every active uniform block binds at link to the slot of its name. The engine
reserves three names by update frequency: `Globals` (`NT_GFX_SLOT_GLOBALS`, frame
and view data the game fills), `Material` (`NT_GFX_SLOT_MATERIAL`) and `Draw`
(`NT_GFX_SLOT_DRAW`, per-draw data). `nt_gfx_desc_t.game_blocks` lists the
game's own names at `nt_gfx_init`: entry `i` binds to `NT_GFX_SLOT_GAME + i`,
up to `NT_GFX_MAX_GAME_BLOCKS` (5: every slot is frame data at a dynamic offset,
and the eight slots fit WebGPU's eight dynamic uniform bindings), and the list ends at the first NULL.
A reserved or duplicate name in the list asserts at init; an active block whose
name is neither reserved nor listed asserts at link (it would read slot 0). The
slots are logical: a WebGPU backend maps them into its bind groups. Names are
borrowed without copying: each string must remain valid and unchanged until
`nt_gfx_shutdown`. The list survives context loss: programs linked after a
restore bind it too.

Block members are `vec4`, `ivec4`, `uvec4`, `mat4` or arrays of them in a
`layout(std140)` block with column-major matrices. Shaders must declare std140;
WebGL enforces it, while native GL relies on the shader author to declare it.
Link reflection asserts the member types and queries matrix order only for
`mat4`, rejecting `row_major`. Offsets and array/matrix strides follow std140
and are not queried. The game mirrors the block with a C struct of `float`,
`int32_t` and `uint32_t` arrays; gfx does not verify that C struct's layout. A
draw asserts that every block its program uses is bound in the pass with at least
the block's data size (WebGL rejects such a draw, native GL reads past the range);
the check runs on the first draw after a program or block change, before a merge.

A slot holds the last block bound to it in the pass, whoever bound it. `Draw` is
per-draw data: a shape flush binds its own `Draw` block, so a game binds its
`Draw` block before its own draws, not once per pass.

`nt_gfx_bind_uniform_block(slot, data, size)` binds frame data: it copies `size`
bytes into the uniform frame stream at the next multiple of
`gpu_caps.uniform_buffer_offset_alignment` (re-probed at context restore) and
binds that range to `slot`. Bytes equal to the last block `slot` staged in the
frame copy nothing: in the pass that bound them the call ends `CACHE`, in a later
pass it binds the staged range again. Other bytes copy again, so A, B, A copies
three times; budget the stream at `size` plus 256 bytes per bind of all passes
of a frame. The bytes live for one frame. A slot at or above the limit, NULL `data`, or a
`size` that is zero or not a multiple of 16 asserts; an exhausted stream stops
as a frame storage overflow. On a lost context the call allocates nothing and
ends `CONTEXT_LOST`.

`nt_gfx_unbind_uniform_block(slot)` unbinds the slot without a backend call, so a
draw whose program uses the slot asserts; an unbound slot ends `CACHE`. Uniform
data has no public buffer.

`nt_gfx_make_program` returns `NT_PROGRAM_INVALID` for the two states a context
loss leaves behind, and for nothing else. The first is the loss itself: a loss
already latched (by `nt_gfx_begin_frame` or an earlier failed call, which also
covers a stage the loss left 0), or a program creation the browser reports lost, which latches it. The second
is a stage handle that is still live but whose GPU object that loss discarded —
permanently unready (END result `UNREADY`), so the owner recreates the stage and
links again. Both are
recoverable and neither asserts. On a live context a 0 or stale stage handle
remains a developer error and traps.

`nt_material_set_program` is the only setter for the borrowed handle, including assignment
from or to `NT_PROGRAM_INVALID`. Assigning the same handle is a no-op, so a
per-frame gate needs no assignment latch.

Sprite and text have no staged work: `nt_sprite_renderer_set_material` and
`nt_text_renderer_set_material` resolve the material for the current gfx frame,
are called every frame before drawing (asserted), and each emit or draw applies
its material at the call (`nt_material_apply`). A program replaced
behind the same material handle takes effect at the next `set_material`, which
compares the program as well as the handle; draws already recorded keep their
pipeline. Sprite `draw_list` resolves each run's material itself. Each apply binds the
material's own params, so no draw depends on what another material wrote. A program is destroyed only outside a drawn frame (the frame rule), so a
pipeline resolved at `set_material` stays live for the frame's draws.

A material carries no readiness field. Callers derive readiness with
`nt_gfx_program_ready(nt_material_get_info(mat)->program)`, which is false before
the first assignment, while the program links, after context loss is processed,
or after program destruction. The mesh, sprite and text renderers skip unready
programs silently: a linking program is a normal state of every cold start. The
immediate-mode `nt_sprite_renderer_set_material` / `nt_text_renderer_set_material`
entry points assert only that a program was assigned.

Every material declares a slot for every sampler its program uses that the
material owns; a texture owned by the draw (the sprite atlas page, the font curve
texture, the skin deformation texture, a game's per-draw texture) is a draw texture
passed to `nt_material_apply`, not a material slot
([material, Textures and draw textures](../render/material.md#textures-and-draw-textures)).
A declared name the program does not sample is ignored before its descriptor
handle is inspected.

Every active declared slot must resolve to a texture. Register a
placeholder with `nt_resource_set_placeholder_texture` to survive async load
races; a sampler override does not exempt a normally resolved slot, since the
override only picks filtering for a texture that still has to exist. At each
material transition the renderer applies the complete combined set; gfx resolves
backend units, validates coverage, and publishes only the full valid set. A
rejected set discards the logical binding state, so a draw cannot reuse the
previous material's textures.

A sprite material never declares the atlas page: every emit and run passes the
page as the draw texture `u_texture` with the page's default sampler, and a sprite
whose page does not resolve skips its emit or run whatever its shader samples. A
text material may declare textures of its own; each draw passes the font's curve
texture as `u_curve_texture`. gfx's coverage check confirms every sampler the
program actually links.

The engine ships no depth-writing text path: text is transparent, and the game
draws it after the geometry it may cover. `slug_text.frag` has no `discard`: a premultiplied
empty pixel changes nothing, and `discard` blocks hidden-surface removal on some
tile GPUs (PowerVR HSR). A game may still give a text material depth writes; it
then needs a variant that discards empty pixels so they do not occlude, and it
accepts that the quads of one draw (neighbor glyphs, outline, shadow, underline)
overlap in one plane, keep painter order only through blending and may z-fight
under depth writes. The renderer does not check the material's depth state or FS;
shaders are game assets. A vertex variant includes `common/slug_vertex.glsl`,
calls `SlugVertex(clip_from_world, viewport_px)` and builds `gl_Position` from the clip
position it returns, never from `a_position`: that is the glyph's unpadded corner.
`viewport_px` is the size in physical pixels of the viewport drawn into;
`slug_text.vert` passes `Globals.resolution.xy`. A fragment
variant includes `common/slug_coverage.glsl` and reads the coverage from
`SlugCoverage()` and the color from `v_color`. The two files declare the
vertex inputs and the varyings between the stages. A game consumes them from
the engine's shader directory: a copy does not follow a layout change.

Pipeline identity includes the program handle, so replacement makes a
different pipeline. Destroying the old program (before the first pass or after
`nt_gfx_end_frame`, by the frame rule) frees its pipelines immediately. An
unassigned program kept alive by its owner keeps its pipelines alive too.
Materials retain the stale program handle until reassignment; readiness reports
false without mutating the material.

`nt_pipeline_desc_t.depth_func` is the fragment depth comparison, independent of
the pass's clear value and of `nt_sampler_desc_t.compare_func`. It accepts all
eight GL/WebGPU comparisons with their literal meaning: `NT_DEPTH_LESS`
(zero/default), `LEQUAL`, `ALWAYS`, `GEQUAL`, `GREATER`, `EQUAL`, `NOTEQUAL` and
`NEVER`. The game supplies a matching projection and pass clear; gfx does not
infer or enable reversed depth from the comparison alone.

### Texture descriptors

`nt_texture_desc_t.format` is required and names the real storage format.
`RG16UI` requires `NEAREST` minification and magnification, and `level_count <= 1`
because integer storage is never sampled through a mip filter. `DEPTH16`, `DEPTH24`,
and `DEPTH32F` require the same, plus `data == NULL` and no mipmaps.

`ETC2_RGB8`, `ETC2_RGBA8`, `BC7_RGBA` and `ASTC_4x4_RGBA` are block-compressed
color storage: 4x4 blocks, 8 bytes per block for `ETC2_RGB8` and 16 for the other
three. Their sRGB twins (`ETC2_SRGB8`, `ETC2_SRGB8_ALPHA8`, `BC7_SRGB_ALPHA`,
`ASTC_4x4_SRGB8_ALPHA8`) share the block layout, rules and capability bit. They
require `data` and reject `gen_mipmaps`, because block data can only be uploaded,
never generated. Each needs its capability bit (`has_etc2`,
`has_bc7`, `has_astc`); a missing bit follows the `max_texture_size` rule: the
constructor asserts, so the game checks the bit before it creates. Compressed
storage is ordinary sampled color everywhere else: `sampler2D` reads it, and
`nt_gfx_update_texture` asserts on it, since a sub-rectangle of blocks is not a
sub-rectangle of texels.

`SRGB8_ALPHA8` and `SRGB8` are uncompressed sRGB storage. Every sRGB format
samples linear RGB and leaves alpha linear. `SRGB8` is not color-renderable in
WebGL 2, so it rejects `gen_mipmaps`.

`RGB9E5` is uncompressed linear HDR storage (`GL_RGB9_E5`, uploaded as
`GL_UNSIGNED_INT_5_9_9_9_REV` words). It is filterable everywhere and needs no
capability bit, but it is not color-renderable in WebGL 2, so it rejects
`gen_mipmaps`; a chain comes in through `level_count`. A shader that samples it
declares a `highp` sampler (`highp sampler2D`, `highp sampler2DArray`): `lowp`, the
GLSL ES default of `sampler2D`, only guarantees values up to 2.

`BC7_RGBA` and `BC7_SRGB_ALPHA` additionally require both base dimensions to be
multiples of 4, including textures smaller than one block. This is the portable WebGL BPTC
upload contract and asserts before storage creation on every backend. Other
compressed formats allow partial edge blocks.

`type` names the texture kind: `NT_TEXTURE_2D` (zero/default) or `NT_TEXTURE_2D_ARRAY`,
`layers` images of one size, format and level count, which a shader reads through
`sampler2DArray` with the layer as the third coordinate. `layers` is 1 to
`NT_GFX_MAX_ARRAY_LAYERS` (256) for an array and 0 for a 2D texture; a count that
disagrees with the type asserts. 256 is the layer count every GL 3.3 and WebGL 2 device
supports, so `gpu_caps` has no layer limit. An array takes an uncompressed, non-integer
color format: a compressed, depth or `RG16UI` array asserts. A mip level shrinks width
and height only, so every level has all `layers`. `gen_mipmaps` builds each layer's
chain from that layer alone.

`samples` makes multisampled attachment storage for a render target. `0` and `1`
both mean single-sampled, `0` being the zero-init spelling. `N > 1` is a power of
two and a bit of `gpu_caps.sample_counts[format]`. Each bit's value is a
sample count (`1|2|4|8`...), and only counts the device allocates exactly are set. The attachment
formats are `RGBA8`, `R8`, `RGBA16F` and `DEPTH*`; every other format holds 0. All attachments of a
target share one count, so a game intersects the masks of the formats it uses:
`(sample_counts[NT_TEXTURE_FORMAT_RGBA8] & sample_counts[NT_TEXTURE_FORMAT_DEPTH24] & 4) != 0` means 4x is available; it builds its
anti-aliasing choices from the mask. Another format, a count outside the mask, a
non-power of two, `data`, `level_count > 1`, `gen_mipmaps`, an array, and a filter or
wrap other than the default (`NEAREST`, `CLAMP_TO_EDGE`) assert. The
storage is a GL renderbuffer: it is never sampled, updated or read, so the texture
has no default sampler (`nt_gfx_get_texture_default_sampler` returns `NT_SAMPLER_INVALID`). Its pixels
reach a sampled texture only through a pass resolve (see Passes and draw state).
The size limit is `gpu_caps.max_texture_size`, as for every texture. Memory is
width × height × samples × bytes per texel for each attachment, and creation does
not poll allocation errors, so a game also picks the count by its memory budget.
Native GL without `GL_ARB_internalformat_query` (core in GL 4.2) cannot report exact
counts and reports 1 for every attachment format. `RGBA16F` holds 0 without `has_float_render_target`.

`level_count` is the number of mip levels the descriptor declares. `0` and `1` both
mean base level only, `0` being the zero-init spelling. `N > 1` means levels `0..N-1`;
level `L` measures `max(1, width >> L)` by `max(1, height >> L)`, and one image of it
occupies `nt_texture_level_bytes` of that size. With `data`, the levels lie in it back to
back with no padding (the DDS layout of a 2D texture). A level of an array is its
`layers` images back to back, layer 0 first, so it occupies `layers` times those bytes:
the order is level, then layer, then row. A DDS array is laid out the other way, each
layer's whole chain together, and needs reordering. Any count from 1 to the full chain
(`1 + floor(log2(max(width, height)))`) is legal. `N > 1` excludes `gen_mipmaps`,
which is the other way to fill a chain.

`data == NULL` allocates storage only, at any `level_count` the format allows;
compressed formats and `gen_mipmaps` require `data`. The contents of such storage are
undefined until written, and gfx does not track what was written. The game makes sure a
texel is written before a draw samples it: by `nt_gfx_update_texture`, which lands
before every draw of its frame, or by an earlier pass that renders into the texture. A
level may be filled in parts.

`data` is aligned to the unit the upload reads: the 16-bit component of `RGBA16F` and
`RG16UI` (2 bytes), the float of `RGBA32F` and the packed texel of `RGB9E5` (4 bytes).
The byte formats take any address. Creation and `nt_gfx_update_texture` assert on it.
The upload reads those units in place, and on web the address becomes an index of that
size: an unaligned pointer would be rounded down and upload other bytes with no error.
Texture data in a pack sits at a 4-byte offset of the pack (an asset starts on a 4-byte
boundary and the texture header is 28 bytes), and a pack's bytes are one malloc'd buffer, so that
data is aligned.

Creation is one shot: the handle is published after every declared level was issued
and the default sampler was acquired (multisampled storage has none). A context loss detected at the texture name or
the default sampler leaves no texture and no pool slot.
Driver upload and mipmap-generation errors on a live context are not polled:
a nonzero handle does not prove successful GPU storage allocation. Filter and
wrap state lives only on sampler objects:
every sampling bind carries one (the texture's default or an override), the
texture object itself keeps GL defaults, and the backend asserts on a bind
without a sampler.

`GL_TEXTURE_MAX_LEVEL` is set to `mip_count - 1`, matching the declared
or generated chain. With successful storage allocation, the texture is complete
for every minification filter. An undetected upload or mipmap-generation failure
may leave it incomplete. A mipmap filter over a single-level texture is legal
in both the descriptor and a sampler override; it samples level 0.

`nt_gfx_update_texture(tex, rect, data)` writes one rectangle of one level of one layer
of an uncompressed, non-depth texture. `nt_texture_rect_t`, passed by value, names the
place: `level`, `layer` (an array's layer; 0 for a 2D texture), then `x`, `y`, `w`, `h`
in that level's texels. A field left out is zero, so
`{.w = 4, .h = 4}` is the first 4 by 4 texels of the base level. `data` holds `w` by
`h` texels in rows with no padding, aligned as at creation. `level` is any level the
texture has, declared by `level_count` or generated by `gen_mipmaps`, and the rectangle
lies inside that level's extent. A write changes that level of that layer only; gfx
never regenerates a chain after creation. A compressed, depth or multisampled texture, a level or
layer the texture lacks, an empty rectangle, a rectangle outside the level, and NULL or
unaligned `data` assert before touching storage.

`RGBA32F` requires `gpu_caps.has_float_texture_linear` for any linear filtering,
both in the texture descriptor and in sampler overrides. Without it, both allow
`NEAREST` or `NEAREST_MIPMAP_NEAREST` minification, require `NEAREST`
magnification, and forbid generated mipmaps.
Creating mipmaps requires
both `has_float_texture_linear` and `has_float_render_target`, because WebGL
generation requires filterable, color-renderable storage. Unsupported combinations
assert before creating storage or applying bindings; filters are never substituted.
`RGBA16F` linear filtering is core and does not require the float-filtering
capability. Its mipmap generation still requires `has_float_render_target`;
requesting it without that capability asserts before creating storage.

A sampler override passed in `nt_gfx_texture_binding_t` must obey the same
format restrictions; it cannot replace the explicit texture state with an
incompatible filter. Depth comparison
is the one documented exception, and it is sampler state only: `DEPTH*` accepts
`LINEAR` from a sampler whose `compare_func` is not `NONE`, because the filtering
then applies to comparison results rather than to raw depth. The texture keeps
`NEAREST` either way, and the same descriptor field is rejected on non-depth
storage.

`nt_gfx_apply_texture_bindings` borrows its array only for the call and requires
an active pass and bound pipeline. The array describes the complete active
sampler interface by name, not by texture unit. Names absent from the linked
program are ignored before their handles are inspected; active names are mapped
to the immutable units recorded at link. Missing or duplicate active names,
invalid handles, sampler/texture type mismatches, sampling a multisampled texture,
and sampling a color or depth attachment of the active pass's target or resolve target
are developer errors and assert, and so
does a texture without live backend storage: like a buffer or render-target husk,
it is a texture its owner did not recreate after a context restore. Resolution is
atomic: context loss (also one a lazy sampler recreate meets) publishes no logical
set and issues no backend bind, and the following draws take their lost path.
Context loss means loss already latched, by `nt_gfx_begin_frame` or by a failed
backend call; material transitions do not poll the platform. A set that changes
no unit of the pass ends `CACHE` after its validation.

A sampler's texture type and class are part of the linked interface:

| Shader sampler | Required texture | Required sampler state |
| --- | --- | --- |
| `sampler2D` | 2D: color, normalized, float, or depth | Comparison disabled |
| `sampler2DShadow` | 2D depth | Comparison enabled |
| `usampler2D` | 2D unsigned integer | Comparison disabled |
| `sampler2DArray` | 2D array | Comparison disabled |

`isampler2D`, `sampler2DArrayShadow`, the integer array samplers and the cube and 3D
samplers assert when the link finishes because the public texture formats and types
cannot satisfy them.

### Texture activation

Packs are trusted builder output, so `nt_gfx_activate_texture` asserts the
header: the pixel format, sampler defaults inside the filter/wrap enums, nonzero
dimensions within `UINT16_MAX`, a `data_size` equal to the bytes after the
header, a known `compression`, a `mip_count` of 1 or the full chain, and for an
uncompressed texture a `data_size` of exactly the sum of `nt_texture_level_bytes`
over those levels. The resource core asserts magic,
version and the header size first. A texture above `gpu_caps.max_texture_size`
is a device limit: the activator logs and returns an invalid handle. The header
asserts above run before that check, so a broken pack layout asserts on every
device. Uncompressed assets then go through the public constructor unchanged, and its
asserts on format and flag combinations (such as `GEN_MIPMAPS` with a chain)
run only on a device that passed the limit.

A BASIS asset is cross-checked against the blob before anything is created. The
blob's own dimensions must equal the header's and be multiples of 4, and its
level count must equal `mip_count`; a mismatch asserts. A lost
context, a staging allocation failure and an RGBA8 fallback chain above 4 GB
stay recoverable: the activator logs and returns an invalid handle. The
header's `format` field is range-checked at the boundary like every other
header field. It decides only the transfer: an
`SRGB8_ALPHA8` or `SRGB8` header selects the sRGB twin of the target. Alpha and
codec come from the blob, because the encoder drops alpha slices for a fully
opaque source.

The target format is the first entry of the per-codec order that the GPU
supports and the build admits (`NT_BASISU_HAS_BC7/ASTC/ETC2`) — ETC1S:
`ETC2_RGBA8`/`ETC2_RGB8` → `BC7_RGBA` → `ASTC_4x4_RGBA`; UASTC:
`ASTC_4x4_RGBA` → `BC7_RGBA` → `ETC2_RGBA8`/`ETC2_RGB8` (ETC2 by the blob's
alpha) — then `RGBA8` as the always-available fallback; an sRGB header takes
each candidate's sRGB twin and `SRGB8_ALPHA8` as the fallback
([runtime formats](../assets/runtime-formats.md#texture-activation-ttex)).
`nt_gfx_texture_format` reports that choice.
The activator transcodes the whole chain into the shared staging buffer with one
codec call and then creates the texture through `nt_gfx_make_texture`, which is
the single path to storage — there is no internal create/upload pair. The codec
call opens and closes its own transcoder session. Pack bytes are trusted: a
malformed Basis blob or a failed transcode asserts. Any reported failure (staging,
texture-name allocation, context loss or sampler creation) publishes nothing: no
handle, no pool slot, no open transcoder session. Live-context upload
errors remain unchecked, as in the public constructor. Texture pool exhaustion
during activation is an asserted precondition, exactly as in
`nt_gfx_make_texture`, not a
rejection. Mesh activation asserts on an exhausted mesh pool
(`nt_gfx_desc_t.max_meshes`) the same way.

### Render-target handles

`nt_render_target_t` is a caller-owned framebuffer object that borrows its
attachment textures, as a vertex input borrows its buffers.
`nt_gfx_make_render_target` reads the descriptor only during the call; the
caller destroys the result with `nt_gfx_destroy_render_target`, which leaves the
textures alive. The caller creates each attachment texture with
`nt_gfx_make_texture`, typically with NULL data (a single-sampled texture with
pixels is accepted), and destroys it itself. Destroying a texture
destroys every render target that borrows it, so one depth texture can serve
several targets and no target outlives its storage. Destroying an invalid or
stale target handle is a no-op, as for vertex inputs.

`nt_gfx_render_target_color` returns the borrowed color texture, which is
multisampled storage for a multisampled target, or an invalid handle for a stale
target or one without color. `nt_gfx_render_target_valid`
reports a live target slot; it is `false` after destruction, the texture
cascade, or a context loss. `nt_gfx_texture_ready` reports whether a texture
handle has a backend object that engine loss synchronization has not discarded;
it does not verify upload success. Both queries return `false` for invalid
handles, so callers can also use them after a failed resource-creation call.
`nt_gfx_texture_size` writes a texture's logical dimensions to its two required
outputs. Invalid handles write zero to both outputs and return `false`.
`nt_gfx_texture_format` returns the actual storage format — including the
compressed format an activator picked for a Basis asset — or
`NT_TEXTURE_FORMAT_INVALID` for an invalid handle.

Render targets have no resize. A size change destroys the attachment textures,
which destroys their targets, and makes new textures and targets at the new
size. The engine never recreates a target and never preserves pixels: consumers
redraw offscreen contents after making a target.
Context loss latches at `nt_gfx_begin_frame`, at the start of the host
iteration, or at the first backend call inside an iteration that fails on it;
the execution of recorded commands in `nt_gfx_end_frame` creates no objects and
latches nothing, so the next `nt_gfx_begin_frame` latches that loss. The exception is a replay
frame's content reads ([render architecture, Resource contents](../render/architecture.md#resource-contents)): a read that meets the loss latches it,
and a web texture read makes and deletes its own framebuffer. Calls after the latch take their lost path, and pass calls on a lost context keep
their sequencing asserts and record nothing (see Passes and draw state). Work issued
before the latch is issued but does nothing on a lost context, and the next begin_frame that takes
the lost event wipes. While the browser reports the context lost, begin_frame does
not attempt recreation. A failed recreation is a context-creation failure: it
logs the cause and `context restore failed`, and on the web it leaves no context and no loss listener, so the
engine stays lost and no later iteration recovers it. Backend failures caused by
a loss are reported as `CONTEXT_LOST`; taking the lost event logs one error.
A GL object that cannot be named on a live context (a shader, program, buffer,
texture, renderbuffer, sampler, vertex input or framebuffer) asserts: WebGL creates null only on a lost context, and
native `glGen*` does not run out of names. The backend tables of programs,
pipelines, vertex inputs, buffers, textures and render targets are indexed by the
frontend pool slot, so there is one allocation per object; a create into an
occupied backend record asserts. A program, buffer or texture husk never reaches
the backend: its destroy frees only the pool slot, because after a restore its
old GL name may belong to a new object (a shader husk passes name 0, a no-op). Dead records stay until the restore empties every table.
A sampler cache hit whose recreate meets the loss keeps its stable id and ends
`CONTEXT_LOST`; a texture whose default sampler met it is not made.
A loss frees every render-target slot, as it frees pipelines and vertex inputs;
the attachment textures stay as husks. After restore the owner destroys the
husks and makes new textures and targets. A restore that meets a new loss is
that loss: the engine stays lost and a later begin_frame restores again.

A render-target descriptor names the color and depth textures; an invalid
handle means that attachment is absent, and at least one must be present. The
textures must be live, 2D, single-level and of one size, which becomes the target
size, and of one sample count, which makes the target multisampled when it is above
1. Color takes `RGBA8`, `R8` or `RGBA16F`, which requires
`gpu_caps.has_float_render_target`; depth takes a `DEPTH*` format. The
descriptor carries no sampler state.

An unsupported color or depth format, `RGBA16F` without float rendering, a
target with no attachment, and an
invalid, husk, array, multi-level, differently sized or differently sampled attachment texture are
developer errors and assert, as are exhausted configured target capacity and
destroying a live target while the frame is being drawn (the frame rule).
Creating a target is allowed anywhere, inside a pass too: the create is immediate,
and a pass binds its framebuffer only when the stream executes. Destroying an invalid or stale target is a
no-op even then: the handle check runs first. A returned invalid target therefore means a lost
context or, on the web, an incomplete framebuffer, which asserts in a later begin_frame unless a loss is
reported; native asserts in the call (see
[render architecture, Frame observation](../render/architecture.md#frame-observation)). `nt_gfx_make_pipeline`
follows the same split: a
NULL descriptor, an invalid program or one a context loss discarded, and an exhausted
pipeline pool assert; a linking program is accepted. The backend create only fills a
CPU record, so a returned invalid pipeline handle means a lost context, retried on a
later frame.
`nt_gfx_make_vertex_input` applies the same contract to the layout checks: an
attribute count over `NT_GFX_MAX_VERTEX_ATTRS`, a stride over the WebGL2 cap of
255, misaligned or duplicated attributes, mismatched buffers, and an exhausted
pool all assert. The returned vertex input is caller-owned and destroyed with
`nt_gfx_destroy_vertex_input`; it borrows the referenced buffers, whose
destruction may invalidate it through the documented cascade. The descriptor
is borrowed only for the call; its label is static storage, kept for the capture.

`nt_gfx_make_instance_layout` asserts the same layout rules
(1..`NT_GFX_MAX_VERTEX_ATTRS` (16) attributes, stride 1..255), a call before
`nt_gfx_init` and a full registry; it has no failure result, also on a lost
context. The instanced bind asserts that instance and vertex locations do not
overlap, and the instance buffer's type and liveness. `nt_gfx_mesh_vertex_input`
returns a vertex input gfx owns, so the caller asks again rather than keeping
it; it returns INVALID while the mesh buffers have no live GPU storage, including
after restore until the mesh is reconstructed. A stale mesh or buffer asserts. The registry and
lifetime rules of both live in
[render architecture, Vertex inputs](../render/architecture.md#vertex-inputs).
Creating a pipeline or a vertex input
preserves both current bindings (the bound pipeline and the bound vertex
input); the caller does not need to rebind after creating another object.
Context loss and restore remain runtime outcomes reported through invalid
handles, `false`, or readiness queries; on a live context an incomplete
framebuffer, a failed link and a readback error assert. Texture upload failures
are unchecked as specified above. Mandatory backend setup objects are internal
invariants: failure to create the GL service EBO
upload VAO with a live context asserts.

### Passes and draw state

`nt_gfx_begin_pass` asserts on invalid sequencing (a nested pass or a pass
outside `nt_gfx_begin_frame`..`nt_gfx_end_frame`, also on a lost context), on discarding
the default framebuffer color, and, on a live context, on an invalid or stale
target (a loss frees every target). Callers check `nt_gfx_render_target_valid` before a pass on a target
that a loss or a cascade may have freed; there is no non-asserting pass-begin
variant.

`nt_pass_desc_t.resolve_target` names a render target. At `nt_gfx_end_pass`, before the
pass's discards apply, every attachment it has receives the pass's attachment
of the same kind: a multisampled pass resolves its samples, a single-sampled one copies, so a
game that switches multisampling keeps its passes. The pass's target may have more
attachments, so a resolve of the color alone names a target that borrows only the color. On a live context it asserts unless the pass's
target has each of those attachments, and the resolve target is live,
single-sampled, of the same size and formats and shares no texture with the pass's target. A depth resolves as `DEPTH24` or
`DEPTH32F`; `DEPTH16` asserts, because Firefox stores a `DEPTH16` renderbuffer as 24 bits and
the blit, the color included, fails there. It asserts without multisampling too, so that switching the count never does.

A resolved color is usually the average of its samples. A resolved depth is one value per
pixel, between the nearest and the farthest of its samples; the device picks how.

There is no resolve into the default framebuffer: the game draws the resolve target's color
texture. Sampling a texture of the resolve target inside its pass asserts; from the next pass
on it is an ordinary texture. A pass that does not discard its contents keeps them, resolved or
not, for a later `load_color` or `load_depth` pass, also on another target that borrows the
same texture.

Draw-state calls require an open pass. `nt_gfx_set_scissor`,
`nt_gfx_set_viewport`, `nt_gfx_bind_uniform_block` and
`nt_gfx_unbind_uniform_block` assert
without an open pass, also on a lost context: every pass-scoped call checks the
pass before it returns `NT_GFX_RESULT_CONTEXT_LOST`. The scissor always clips; there is no
enable switch. `nt_gfx_begin_pass` sets the viewport and the scissor rectangle to the whole
target and clears the bound pipeline, vertex input, instance binding, texture
set and uniform-block bindings, so every pass binds every block it reads and a rect
never carries into a pass of another size. A resolve covers the whole image. Viewport, scissor and readback rects are top-left: `(x, y)`
is the rect's top-left corner, y down; see
[draw-phase command stream](../render/architecture.md#draw-phase-command-stream). A bind equal to the current state records nothing; results and
the slot limit are in
[binding dedup](../render/architecture.md#binding-dedup-and-draw-merge).
`nt_gfx_begin_segment` and `nt_gfx_end_segment` assert outside an open frame.

`nt_gfx_clear` requires an open pass (asserted on a lost context too) and, on a live
context, a non-NULL descriptor. The descriptor is borrowed only for the call, with no retained
pointer. `color` and `depth` select independent clears; unselected values are
ignored. The current scissor rectangle limits the clear; the pass clear of `nt_gfx_begin_pass` is never scissored.
Clear preserves draw state and restores the depth write
mask after a depth clear. No selections is an accepted operation without GPU
work. On a known lost context clear checks the pass, then ends `CONTEXT_LOST` and
records nothing.

## Hot Path Rule

In hot paths, prefer handles, borrowed views, scratch-backed temporaries,
caller-filled output storage, or preallocated module storage. Heap allocation,
persistent deep copy, and ownership transfer belong in init, builder, explicit
load/activation boundaries, debug/devapi, or APIs documented as non-hot.
`nt_resource_step()` runs every frame and is part of the hot path: only the activators
it calls and the pack reads it starts may allocate.

## Wording Examples

Use these as wording targets; verify the owning header states exact optionality
and invalidation events before copying a pattern.

```c
/* Returns a scratch-backed view. Valid until the next nt_arena_reset(&g_nt_mem_scratch);
 * caller must not free or store beyond that reset. */
```

```c
/* Transfers the completed buffer to the caller; caller frees with free().
 * out_size may be NULL; when non-NULL it receives size or 0 on no transfer. */
```

```c
/* Borrowed module view. Returns NULL when absent. Non-NULL data is valid until
 * the name shows another object, destroy, or shutdown. */
```
