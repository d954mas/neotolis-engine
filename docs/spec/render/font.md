# Fonts (`nt_font`)

A font owns the glyph outlines the game gave it; all fonts share one GPU cache of drawn glyphs. Covers the
font object and its fills, the glyph cache, its size, the curve bands the text shader reads, emboldened
glyphs, and the antialiasing padding.

Related: [Runtime Formats, Font payload](../assets/runtime-formats.md#font-payload-font), [Rich Text](../ui/rich-text.md), [nt_ui, Font measurements](../ui/nt-ui.md#font-measurements), [Shader System](shader.md), [Context Loss](context-loss.md)

## Font object and fills

`nt_font_init(desc)` makes the font pool, the glyph cache and the measurement cache. It makes no GPU object and does not
use the resource registry. Each `nt_font_t` owns one payload: the merge of all its fills, at most 65535 glyphs. Bad
arguments, a second init, an exhausted pool and OOM assert.

A FONT entry of a pack is [input](../assets/resource.md#activators), not an asset under a name: the game
reads it with `nt_resource_entry_bytes`, fills the font and then closes the pack.

`nt_font_fill(font, bytes, size)` copies a payload before it returns, so the caller may free the bytes. The first
fill takes the metrics of its payload, the decoration metrics included. A later fill merges its glyphs into the owned
copy:

- cached glyphs stay valid;
- its units per em, ascent, descent and line gap must equal the font's, and no codepoint may repeat: both
  assert, so the builder selects the ranges;
- its decoration metrics are ignored;
- glyphs of different fills have no kerning between them.

Every fill asserts the header, that the glyph table and the kerning matrix lie inside the payload, that each outline starts
after them and not past the end, and that each glyph's row and column lie inside the matrix. It also asserts that the glyph
with the most curves fits a cache row ([Cache size](#cache-size)) and logs the width it needs. Contour bytes, coordinates
and metric values are trusted builder output. Glyphs cannot be replaced or removed; destroy and shutdown free the copy.

A first fill or a fill that adds glyphs advances the global `nt_font_content_epoch` and clears the
measurement cache of all fonts; a later empty fill changes nothing.

## Glyph cache

The runtime does not parse TTF. On a cache miss it decodes the glyph's points into quadratic curves (a line becomes a
degenerate one), sorts them into bands and uploads them as one row of the curve texture.

The cache has `max_glyphs` slots and one RGBA16F curve texture with a row per slot. The key of a slot is the font handle,
the codepoint and the weight. One texture serves every font, so text of different fonts with one material merges into one draw.

- A miss takes a never-used slot, else the least recently used slot not looked
  up in the current gfx frame (since `nt_gfx_begin_frame`): that frame's
  recorded draws may still sample those rows.
- If every slot is in use this frame, the lookup returns tofu and the log names `max_glyphs` once per run. The
  glyph set depends on content the game does not control (player text, localisation), so this is recoverable.
- Only `nt_font_step` makes the curve texture, the first time and after a context loss, and clears the cache then. Until
  that step text draws nothing. Call it once per frame after `nt_gfx_begin_frame`, outside a pass and before any text. No
  pack is read: the payload survives a context loss.
- `nt_font_destroy` leaves the font's glyphs in the cache: they never match again and are evicted by age. It touches no
  GPU object, so it is legal at any point of a frame.

Tofu, a solid box half an em wide from descent to ascent, stands in for a glyph the font does not have. It takes no slot
and no row: its `band_count` is 0, which the shader fills. Its edges are not antialiased, and the padding of a
glyph makes it about half a pixel larger on each side.

## Cache size

GPU memory is `max_glyphs` × `glyph_texels` × 8 bytes; the game sets both in `nt_font_init`.

- `max_glyphs` (1..2048) must hold the glyphs of one frame, all fonts and weights together: an outlined text takes two slots
  per letter. If one frame needs more, the log names `max_glyphs`. More slots keep more glyphs between frames.
- `glyph_texels` (5..2048) must hold the densest glyph: `1 + 4 × curves`. The builder's FONT log prints this minimum for
  each font. Choose a wider row: the minimum leaves the densest glyph one [band](#bands), and an outlined glyph has more
  curves than the minimum counts. About twice the minimum holds outlined glyphs, three times (at most 2048) also keeps all
  their bands. 1024 is enough for letters, outlined ones too.
- `measure_cache_size` (a power of two up to 32768, 0 = no cache) takes 24 bytes of CPU memory per entry. Give it about
  eight times the different combinations of text, font and size that one frame measures: two that share an entry replace
  each other every frame. With twice the combinations about 40% share one, with eight times 12%.

2048 is the texture size WebGL 2 guarantees.

## Bands

A row starts with one header texel per band, `(y_start, y_count, x_start, x_count)`. The curves of the horizontal
bands follow, then those of the vertical ones, two texels per curve: `(p0, p1)` and `(p2, 0)`.

More bands mean fewer curves per pixel and cost only texels of the already reserved row. A glyph starts at
`NT_FONT_MAX_BANDS` (16) and halves its bands until header and curves fit `glyph_texels`; its cache entry
carries its own `band_count`. The log says once per run that a glyph dropped bands. At one band a
glyph needs one header texel plus at most four texels per curve, so a glyph that the fill accepted always fits.

Within a band the curves are sorted by descending maximum coordinate along the band's ray (x for horizontal
bands, y for vertical ones). The fragment shader relies on this order: it stops at the first curve that lies more
than half a pixel behind the sample. The keys are the float32 curves; FP16
rounding is monotone, so the order also holds for the uploaded values.

Curve coordinates are FP16, rounded to nearest even. A band also takes the curves within a margin of its edges: 1% of the
band, or the FP16 rounding bound (largest absolute coordinate / 2048) when that is more.

## Emboldened glyphs

With `NT_FONT_EMBOLDEN_ENABLED` (OFF by default) a glyph drawn with a weight or an outline is a variant with its own cache
slot: [Rich Text](../ui/rich-text.md), Text decoration. The weight is the total
growth: each edge moves by half of it, less where a counter (the hole of an "e") would close. The advance stays, the box grows.

Emboldening adds curves (reflex-corner joins, resolved self-intersections). An outline with more curves than
`glyph_texels` holds would be cut and leak fill, so that variant is drawn at regular weight; the log names the first such
codepoint of a run.

## Antialiasing padding

A text vertex carries the unpadded corner of the glyph's box and the world offsets of 1024 font units along the
glyph's axes. `SlugVertex()` moves each corner out by the FP16 rounding bound plus half a screen pixel, the reach of the
coverage falloff (`0.5 * fwidth` of the em coordinate). It computes the half pixel from the view-projection matrix and the
[viewport size](shader.md) in physical pixels, so it is half a pixel for any local unit, scale, rotation and view. Sample
coordinates expand with the quad, while the unpadded box still defines the shader's bands. Layout metrics stay unchanged.

Limits:

- The half-pixel part is at most 1024 font units, which keeps a side-on glyph
  finite; the FP16 margin adds to it. A font of 16384 units per em loses the outer half of the falloff at the box edges
  below about 8 pixels per em; up to 8192 units per em nothing readable is affected.
- The axes are FP16. Each component of the model's X and Y columns, after the oblique lean, times the size must
  stay below 65504 / 1024 × `units_per_em` (about 63.97 ×), which `nt_text_renderer_draw_n` asserts. A component below
  about 6e-8 × `units_per_em` (0.12 mm at 2048 units per em in metres) becomes zero; a glyph whose axis is all zero is
  drawn unpadded: same shape, without the falloff outside its box.
- Under MSAA the samples outside the quad drop out, so edge pixels of text drawn
  into a multisampled target come out slightly lighter.
