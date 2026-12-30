#ifndef NT_TEXT_RENDERER_H
#define NT_TEXT_RENDERER_H

#include "core/nt_types.h"
#include "font/nt_font.h"
#include "material/nt_material.h"

/* Synthetic bold weight in em; labels and rich text use the same glyph variant. */
#define NT_TEXT_SYNTH_BOLD_WEIGHT 0.04F

/* Contracts: draws record into frame storage (set nt_gfx_desc_t.frame_capacity VERTEX and INDEX)
 * inside a pass; each draw call records one indexed draw, and gfx merges consecutive draws of one
 * font and material. Each draw applies its material (nt_material_apply): the Material block, the
 * material's own textures and the font's curve texture u_curve_texture as a draw texture. */

/* Everything that shapes one draw's vertices. Zero-initialized = plain text: every decoration off.
 * Every float must be finite. Lengths are in the model's local units, whatever they are: px, metres. */
typedef struct {
    nt_font_t font;
    float size;            /* local units per em */
    uint32_t color;        /* RGBA8 */
    float letter_tracking; /* local units added to each glyph advance: 0 = natural, negative = tighter */
    float line_leading;    /* local units added to each newline advance */
    /* Synthetic weight in em: fills use an emboldened (positive) or thinned (negative) glyph variant.
     * Weight and outline need NT_FONT_EMBOLDEN_ENABLED=ON unless 0. */
    float weight_em;
    float outline_w;        /* outline pass grown by this em beyond the fill weight, behind the fill */
    uint32_t outline_color; /* alpha 0 = no outline */
    float shadow_dx;        /* hard drop shadow offset in em (d * size local units), behind everything */
    float shadow_dy;
    uint32_t shadow_color; /* alpha 0 = no shadow */
    /* Faux-italic shear in text-local space (x += oblique * y about the baseline), folded into the
     * model on the CPU, so a family with no italic face can still slant. */
    float oblique;
    bool underline;     /* one continuous solid quad per line at the font's underline metric */
    bool strikethrough; /* same at the strikeout metric */
} nt_text_style_t;

/* Destroys the vertex input and clears all state. Call it before
 * nt_gfx_shutdown or a gfx re-init: new pools reuse handle ids. */
void nt_text_renderer_shutdown(void);

/* Selects the material for this frame's draws: call it every frame after nt_material_step, before drawing (asserted).
 * Another set_material replaces it, so a caller selects its own before drawing.
 * The shader pads each glyph by half a screen pixel, so Globals.resolution must hold the physical
 * pixel size of the viewport drawn into.
 * Requires the slug_text shaders, premultiplied-compatible blend and cull NONE.
 * slug_text.frag never discards (tile-GPU HSR). A depth-writing material needs a discarding FS, and
 * the overlapping quads of one draw (outline, shadow, neighbor glyphs) may z-fight: the game's call.
 * A text material does not declare u_curve_texture: the renderer supplies it. */
void nt_text_renderer_set_material(nt_material_t mat);

/* NULL or len=0 is a no-op; trailing partial UTF-8 codepoints are dropped without reading past utf8+len.
 * Unavailable font textures skip glyphs and decorations. Passes draw shadow, outline, fill, then
 * underline/strike, each over the whole run. */
void nt_text_renderer_draw_n(const nt_text_style_t *style, const float model[16], const char *utf8, size_t len);
void nt_text_renderer_draw(const nt_text_style_t *style, const float model[16], const char *utf8);

#endif /* NT_TEXT_RENDERER_H */
