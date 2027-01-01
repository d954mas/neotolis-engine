# Runtime Formats

The runtime reads only prebuilt runtime formats; the builder converts source
formats (glTF, images, fonts, shader sources) offline. Covers the meaning and the invariants of the
texture, mesh, font and atlas payloads, and the atlas object. The fields of each payload are in its header,
`shared/include/nt_*_format.h`, and only there.

Related: [Pack Format](ntpack.md), [Resource System, Activators](resource.md#activators), [Builder Architecture](../builder/builder.md), [Shader System](../render/shader.md)

## General rule

The builder validates sources and values; the runtime has no source parser and only asserts that a payload is one
it can address ([Activators](resource.md#activators)). A required source attribute such as
POSITION is a builder guarantee: the runtime sees stream locations, not attribute names, and cannot check it.

There is no material or audio payload today.

## Texture activation (TTEX)

An uncompressed (`NONE`) texture uploads the pixels that follow its header as they lie: one level,
or the full chain down to 1x1 with levels 0..`mip_count`-1 back to back and no
padding, each sized by `nt_texture_level_bytes` — the layout of the Basis
staging buffer below. `data_size` is the sum over those levels, and
`NT_TEXTURE_FLAG_GEN_MIPMAPS` (builder `mips = RUNTIME`) belongs to one-level
textures only. A BASIS blob also carries one level or the full chain. For BASIS the header
`format` decides only the transfer; codec and alpha come from the blob. The whole chain is transcoded at once, back
to back, into a staging buffer that mesh activation also decodes into: one grow-on-demand allocation, freed after 60
frames without an activation.

Which header and blob faults assert and which limits
return 0 is in [API contracts, Texture activation](../core/api-contracts.md#texture-activation).

The target selector walks a fixed per-codec order and takes the first
candidate that the GPU (`nt_gfx_gpu_caps()`) reports and the build admits
(`NT_BASISU_HAS_ETC2/BC7/ASTC`,
[build options](../../build.md#basis-universal-admission)):

- ETC1S: ETC2 → BC7 → ASTC 4x4 → RGBA8. ETC1S is a subset of ETC1, so the
  color blocks unpack into ETC2 exactly (an alpha slice still goes through a
  lookup table into EAC), and an opaque blob takes `ETC2_RGB8` at half the
  bytes of BC7/ASTC; BC7 and ASTC are lookup-table approximations of the same
  four-color blocks.
- UASTC: ASTC 4x4 → BC7 → ETC2 → RGBA8. UASTC is a subset of ASTC, so that
  target is an exact repack; BC7 is a mode-for-mode repack with requantized
  endpoints; an ETC2 target is a real-time re-encode rather than a repack.

ETC2 chooses `ETC2_RGBA8` or `ETC2_RGB8` by the blob's alpha flag. The builder accepts only
BASIS sources whose sides are multiples of 4, so size never excludes BC7 (WebGL
BPTC); WebGL accepts the smaller levels of a halved chain as they come.
RGBA8 is always the last candidate, so selection never fails. The caps are
what the context reports, not whether the decode is native: desktop GL 4.3+ reports ETC2 even
where the driver decompresses it on upload, so such a context stores an ETC1S
texture at RGBA8 cost. A blob whose codec is OFF (`NT_BASISU_HAS_ETC1S/UASTC`)
is a pack from another configure, a developer error: `nt_basisu_info` asserts
at the cross-check; there is no FAILED fallback for it.

The header `format` also carries the transfer. `RGBA8`, `RGB8`, `RG8` and `R8`
are linear storage; `SRGB8_ALPHA8` and `SRGB8` mark sRGB-encoded color. An
uncompressed sRGB texture uploads its encoded bytes to `GL_SRGB8_ALPHA8`/`GL_SRGB8` as they
lie. A BASIS sRGB texture takes the sRGB twin of the selected target
(`ETC2_SRGB8`, `ETC2_SRGB8_ALPHA8`, `BC7_SRGB_ALPHA`, `ASTC_4x4_SRGB8_ALPHA8`;
the uncompressed fallback becomes `SRGB8_ALPHA8`). The block bits are the same;
only the GL internal format changes, and the extension that exposes a linear
target exposes its twin, so the same caps gate both. Sampling sRGB storage
returns linear RGB; alpha is never converted. The Basis blob's own sRGB flag is
not read, because UASTC never sets it: the header is the only source.
`nt_gfx_texture_format` reports the real storage (for example `BC7_SRGB_ALPHA`),
and re-activation after a context loss reads the same header, so the
interpretation survives. An sRGB ASTC format expands block endpoints
differently, so a UASTC texture sampled through it differs by about one step
before the transfer curve. `SRGB8` is not color-renderable in WebGL 2 and cannot
generate runtime mips: `nt_gfx_make_texture` asserts on it with `gen_mipmaps`, and the builder
rejects `mips = RUNTIME` for an uncompressed `SRGB8` texture.

`RGB9E5` (`GL_RGB9_E5`, 4 bytes per pixel) is the pack format for linear HDR
color: unsigned RGB with 9-bit mantissas and a shared 5-bit exponent, no alpha.
The format ends at 65408; the builder accepts values up to 65216. It is uncompressed only for now. The runtime cannot generate its
mips (see [API contracts](../core/api-contracts.md)), so a mipmapped `RGB9E5`
asset carries the chain the builder baked, laid out as above.

The runtime accepts a single-level texture under any min filter, because
`GL_TEXTURE_MAX_LEVEL` is then 0 and the storage is mip-complete; the builder
asserts only `mips = NONE` with a mipmap `filter_min`, for every codec
([builder](../builder/builder.md)).

## Mesh format strategy

Runtime mesh format should be: compact, near GPU-ready, not authoring-friendly.

Attributes: POSITION is required; the others are the game's choice from the
[attribute locations](../render/shader.md#attribute-locations).

Preferred data types: position float16 or float32, normals snorm8 packed, uv unorm16, colors uint8 normalized.

Avoid runtime parsing/conversion of asset content — with explicit activation transforms: NANM quantized rows decode once to FP32, and the **wire → GPU transform** runs at mesh activation. For meshes, the pack stores a
wire form chosen for HTTP gzip/brotli compressibility; `nt_gfx_activate_mesh`
decodes it into the byte-exact GPU form before upload (precedent: basis
texture transcoding). The transform is a fixed byte permutation plus an index
codec — no parsers, no format negotiation, no heap in the hot path (decode
runs at load into transient memory).

### Mesh wire layout

`NtMeshAssetHeader` carries two wire tags
next to the GPU-form fields (`index_type` keeps its width-only meaning;
`index_data_size` is the WIRE size of the index block):

- `vertex_wire`: `RAW` (interleaved, upload as-is) or `SOA` — one plane per
  stream in `NtStreamDesc` order. Plane element size =
  `nt_stream_type_size(type) * count` (the whole attribute, never split per
  component); plane *i* starts at `vertex_count * sum(previous element sizes)`.
  A pure permutation: `vertex_data_size` equals the interleaved size. Decode =
  re-interleave (`nt_meshwire_reinterleave`).
- `index_wire`: `RAW` (plain u16/u32 array) or `MESHOPT` — a meshopt index
  codec stream (format version 1; a C port in `engine/meshwire`, byte-parity
  pinned against the test-only reference in `deps/meshoptimizer`). Decoded size is
  `index_count * element size`. Activation asserts triangles, a wire between the codec's minimum and
  the decoded size, a decoded size that fits `uint32_t`, and, while decoding, that
  every index names a vertex. The indices of a RAW wire are checked by the builder only.

The builder always writes SOA vertices and keeps the MESHOPT stream only when it is smaller than RAW
([Builder, Mesh wire encode](../builder/builder.md#builder-validation)). Whatever the wire, the draw count (indices, else
vertices) is a multiple of 3.

**Stream locations.** `NtStreamDesc.location` is the vertex attribute location the stream feeds and the
stream's only identity. The builder writes the location each stream layout entry
states; builder layouts use `0..NT_LOC_VERTEX_END-1` (values in
[shader, Attribute locations](../render/shader.md#attribute-locations)).
Activation asserts only that every location is below
`NT_GFX_MAX_VERTEX_ATTRS` and unique within the mesh. How gfx binds the streams
is in [render architecture, Vertex inputs](../render/architecture.md#vertex-inputs)
(Mesh vertex inputs).

**Canonicalization.** The meshopt codec preserves triangles up to rotation of
each triple (same winding, same rasterization). When the builder keeps the encoded stream, it
decodes it back and takes the decoded order as the pack's truth, so the runtime decode is byte-exact
against it. The only observable of a rotation is the `flat`-qualified provoking vertex. Content that relies on it
makes its mesh at run time: `nt_gfx_make_mesh` has no wire form and keeps the index order.

Decoding lives in the swappable `engine/meshwire` module
([Module Layout](../core/module-layout.md)). Its stub traps on any SOA mesh, so only an executable without
builder-packed meshes links it.

A stream is `(type, count 1-4, normalized)` — the `vertexAttribPointer` space
over float32/float16/byte/short types (no int32 or 2_10_10_2 packed types),
including 3-component byte/short streams (snorm8×3 normals, unorm8×3 colors). The builder can narrow a wider source
accessor to the leading components when the layout declares it
(`source_components`, see [Builder](../builder/builder.md)). Constraint carried
by the format: WebGL2 requires every attribute's offset and the vertex stride
to be multiples of that attribute's type size — the builder rejects a layout that
breaks this and activation asserts it. Note for a future WebGPU backend: WebGPU has no 3-component 8/16-bit
vertex formats, so a game targeting it chooses 2- or 4-component packings;
layouts are a per-game choice, not an engine constraint.

## Font payload (FONT)

Layout and decoding rules: `shared/include/nt_font_format.h`. What the font does with a payload:
[Fonts](../render/font.md).

- The payload holds outlines as points on and off the curve, not curves or bitmaps. The builder makes it from fonts with
  TrueType (quadratic) outlines. A font with CFF outlines (most `.otf` files) fails the build. An outline starts at the
  left side bearing of `hmtx`, also where its `glyf` coordinates start elsewhere. A composite moves with its last
  `USE_MY_METRICS` component. The advance always comes from `hmtx`, the flag does not change it: browsers do the same.
- **Curve cap.** `NT_FONT_MAX_CURVES_PER_GLYPH` is 511, what one row of the
  [glyph cache](../render/font.md#bands) holds in the worst case. The builder asserts on a larger glyph and logs its codepoint.
- Metrics are font units; `target_units_per_em` rescales all of them together with the outlines and the kerning.
- **Kerning** is a matrix: glyphs that kern alike share a row as the left glyph and a column as the right one, so a lookup
  reads one cell. The values come from the `kern` feature of `GPOS`, in the default language of each script. Only pair
  lookups count, contextual ones are ignored; of a pair only the advance of the left glyph is kept. In a lookup the first
  subtable with the pair decides it, also with 0; a class subtable has a pair of each left glyph with every glyph. Lookups
  of one script add up; between scripts the first non-zero value wins. A font without such a feature uses its `kern`
  table: the horizontal pair lists (format 0) with the OpenType or the Apple 1.0 header add up, class subtables (format 2)
  are not read.
- **Decoration metrics** come raw from the source tables: `post` (`underlinePosition` @8, `underlineThickness` @10) and
  `OS/2` (`yStrikeoutSize` @26, `yStrikeoutPosition` @28). Both positions are the top edge of the line. A missing or
  truncated table gets a warning and its own fallback. Without `post`: an underline at half the descent,
  `units_per_em / 20` thick. Without `OS/2`: a strikeout as thick as the underline, at 0.3 of the ascent. Values of a
  present table are not checked.

## Atlas (ATLS)

Layout: `shared/include/nt_atlas_format.h`. How an atlas is packed: [Atlas builder](../builder/builder.md#atlas-builder).

One atlas is several entries of one pack: an `NT_ASSET_ATLAS` entry with regions and geometry, and an
`NT_ASSET_ATLAS_PAGE` entry per page in the [texture payload](#texture-activation-ttex) format. The atlas names its pages
by entry ID, the hash of the normalized `<atlas>/tex<N>` with the name given to `nt_atlas_begin`; renaming the atlas
entry does not change them. Pages are [input entries](resource.md#activators) and get no generated asset constant.

### Region data

- One region per source sprite; sprites with equal pixels keep their own regions and may share geometry and a page
  rectangle. Region names are unique: the builder rejects a repeat.
- Everything but `v` is y-up. The builder flips image coordinates when it writes: `origin_y = 1 - origin_y_png`,
  `trim_offset_y = source_h - trim_y_png - trim_h`. Page pixels are uploaded top row first, so `v` is y-down.
- The origin is relative to the source size, not the trimmed one, so it stays put across animation frames.
- Positions are source-space corners in game units, with trim and pixels per unit baked in and the origin not.
  The renderer applies origin, flip and the game's transform. The scale of an atlas never changes.
- Indices are local to the region and make triangles that run counter-clockwise in y-up space, so sprite materials
  may cull back faces.
- UVs already contain the packed orientation; `transform` only records it.
- **Slice9.** Non-zero borders make the renderer draw nine cells. Such a region is a rectangle, untrimmed and unrotated,
  and opposite borders sum to less than the source size. A border override on another region needs the same. The draw asserts
  no rotation, no trim at the left or bottom, and the border sums. It does not catch a trim at the right or top, which
  cuts the borders in the wrong place, or a polygon, which is drawn as its bounding rectangle. Borders become game units through `inverse_pixels_per_unit * slice9_scale`; on each axis, borders larger together
  than the target shrink in proportion.

The builder asserts that the scale, its reciprocal, the baked positions and the source size in game units are finite.

### Atlas object

The atlas activator builds one immutable `nt_atlas_t` from a fixed pool. Its capacity, `nt_atlas_init(max_atlases)`, counts every
atlas under a name plus the ones being replaced: SD and HD together during a switch. An exhausted pool asserts. Activation:

1. Asserts the layout: the page cap, sections packed without gaps that fill the blob, region spans inside them, a declared
   page and geometry for every region.
2. Finds the bytes of every page in its own pack through `nt_resource_sibling_bytes`; a missing page asserts.
3. Creates each page with `nt_gfx_activate_texture`. If one is [refused](../core/api-contracts.md#texture-activation), the pages already made are
   destroyed and the atlas becomes FAILED; the name keeps what it shows.
4. Copies regions and geometry into one allocation and builds the name table behind them.

An atlas is therefore complete before a name shows it. A replacement or a context restore makes a new object with a new handle and its own
region indices: geometry and pages switch together, and an index or a view is valid for one object only. Accessors assert a
live handle. `nt_atlas_page_texture` returns a page as an ordinary texture to draw or inspect; the atlas owns it and
the game never destroys it.

### Region references

`nt_atlas_region_ref_t {name_hash, atlas}` names a region by atlas resource and region name. It is a plain 16-byte
value: copy it, keep it in const styles, set it before the atlas loads. It caches nothing, so it never goes stale; state that
outlives a frame holds references, not region indices.

`nt_atlas_ref_resolve(ref)` finds the name in the object the atlas name shows now (one hash probe) and returns
`nt_atlas_sprite_t {atlas, region}`. The atlas is 0 when the reference is unset, nothing is shown yet or the name is absent: draw nothing
then. An absent name is logged as a warning once per message and may resolve against a later object. A resource of
another type asserts. A module that needs many regions each frame ([sprite component](../render/render-components.md#sprite-component)) keeps its
own resolved copy and refreshes it when the object changes.
