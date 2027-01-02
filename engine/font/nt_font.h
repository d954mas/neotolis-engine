#ifndef NT_FONT_H
#define NT_FONT_H

#include <stddef.h>

#include "core/nt_types.h"
#include "graphics/nt_gfx.h"
#define NT_FONT_MAX_BANDS 16

typedef struct {
    uint32_t id;
} nt_font_t;

#define NT_FONT_INVALID ((nt_font_t){0})

typedef struct {
    uint16_t max_fonts;
    uint16_t max_glyphs;         /* cached glyphs of all fonts together, one curve-texture row each; 1..2048 */
    uint16_t glyph_texels;       /* width of a row, 8 bytes per texel; 5..2048. The builder's FONT log prints the least a font needs */
    uint16_t measure_cache_size; /* measured strings of all fonts together; POT if non-zero; 0 = disabled; max 32768 */
} nt_font_desc_t;

typedef struct {
    int16_t ascent;
    int16_t descent;
    int16_t line_gap;
    uint16_t units_per_em;
    int16_t line_height;         /* ascent - descent + line_gap */
    int16_t underline_position;  /* top edge of the underline (font units), negative below the baseline */
    int16_t underline_thickness; /* font units */
    int16_t strikeout_position;  /* top edge of the strikeout, above the baseline (font units) */
    int16_t strikeout_size;      /* strikeout thickness (font units) */
} nt_font_metrics_t;

typedef struct {
    uint16_t band_row;
    uint8_t band_count; /* NT_FONT_MAX_BANDS, halved until the glyph fits glyph_texels; 0 = tofu, a solid quad without a row */
    int16_t advance;    /* font units */
    int16_t bbox_x0;
    int16_t bbox_y0;
    int16_t bbox_x1;
    int16_t bbox_y1;
    uint16_t kern_row;    /* as in NtFontGlyphEntry */
    uint16_t kern_column; /* as in NtFontGlyphEntry */
} nt_glyph_cache_entry_t;

typedef struct {
    int16_t advance;
    int16_t bbox_x0;
    int16_t bbox_y0;
    int16_t bbox_x1;
    int16_t bbox_y1;
    bool found; /* false = tofu fallback metrics */
} nt_glyph_metrics_t;

/* CPU-only metric lookup — no GPU, no cache touch. Missing → tofu metrics. */
nt_glyph_metrics_t nt_font_lookup_metrics(nt_font_t font, uint32_t codepoint);

typedef struct {
    float width;
    float height;
} nt_text_size_t;

/* Length-aware (Clay_StringSlice contract). NULL/len=0 → {0,0}; UTF-8 cut at
 * `len` boundary → trailing partial codepoint dropped; embedded NUL is a
 * normal codepoint (the NUL-terminated wrapper below stops at it via strlen).
 * Single-line measurement (no \n handling -- Clay tokenizes per line).
 *
 * letter_tracking: EXTRA px added between glyphs (additive, NOT absolute).
 *   0 = font's natural glyph advance. Positive = loose, negative = tight.
 *   Adds (N-1) * tracking px for N visible codepoints.
 *
 * Non-zero tracking bypasses the measure cache. */
nt_text_size_t nt_font_measure_n(nt_font_t font, const char *utf8, size_t len, float size, float letter_tracking);
nt_text_size_t nt_font_measure(nt_font_t font, const char *utf8, float size, float letter_tracking);

/* Independent of the resource registry. NULL desc, zero capacity, double init and OOM assert. */
void nt_font_init(const nt_font_desc_t *desc);
void nt_font_shutdown(void);
/* Call once per frame after gfx begin_frame, outside a pass and before any text: makes the curve texture, the
 * first time and after a context loss, and clears the glyph cache that this frame's draws will sample. */
void nt_font_step(void);

/* Pool exhaustion asserts. */
nt_font_t nt_font_create(void);
/* No GPU work, so legal inside a pass: draws already recorded keep their glyph rows. */
void nt_font_destroy(nt_font_t font);
bool nt_font_valid(nt_font_t font);

/* Copies a trusted FONT payload, or merges it into the font's one owned copy, before returning: the caller may then
 * free the bytes. Fill before nt_ui_begin of a frame that lays out its text. What must match and what asserts:
 * docs/spec/render/font.md, Font object and fills. */
void nt_font_fill(nt_font_t font, const uint8_t *data, uint32_t size);
/* Advances on every fill of any font that adds glyphs or is its first fill, never on glyph-cache eviction or GPU recovery.
 * Valid without nt_font_init; UI compares it to reset text measurements. */
uint32_t nt_font_content_epoch(void);

nt_font_metrics_t nt_font_get_metrics(nt_font_t font);

/* Tofu stands in for a missing glyph and for a miss while every slot is in use this gfx frame (raise max_glyphs).
 * key_offset is a quantized weight, 0 = regular; it must be 0 when embolden is disabled.
 * Check once per draw that the font is filled and the curve texture is ready: before that an entry has no pixels.
 * Borrowed entry, valid until eviction/clear or font destruction; copy immediately, never free. */
const nt_glyph_cache_entry_t *nt_font_lookup_glyph(nt_font_t font, uint32_t codepoint, int16_t key_offset);

#ifndef NT_FONT_WEIGHT_QUANT_STEP
#define NT_FONT_WEIGHT_QUANT_STEP 8
#endif
/* 0 divides by zero, a negative step makes bad buckets. */
_Static_assert(NT_FONT_WEIGHT_QUANT_STEP > 0 && NT_FONT_WEIGHT_QUANT_STEP <= 32767, "NT_FONT_WEIGHT_QUANT_STEP must be in [1, 32767]");
/* The key_offset of a weight in font units: rounded to NT_FONT_WEIGHT_QUANT_STEP (nearby weights share a slot), saturated. */
int16_t nt_font_quantize_weight(float weight_units);

/* Kerning in font units: the kern_row of the left glyph, the kern_column of the right one. Either may be 0, for no kerning. */
int16_t nt_font_get_kern(nt_font_t font, uint16_t row, uint16_t column);

/* The one curve texture of all fonts; not ready before the first nt_font_step and during a context loss. */
nt_texture_t nt_font_get_curve_texture(void);

// #region test_access
#ifdef NT_TEST_ACCESS
uint32_t nt_font_test_measure_cache_hits(void);
uint32_t nt_font_test_measure_cache_misses(void);
void nt_font_test_reset_measure_counters(void);

uint16_t nt_font_test_decode_contours(const uint8_t *contour_data, float weight, float *out_curves, uint16_t max_curves);
#if NT_FONT_EMBOLDEN_ENABLED
/* Embolden + offset-resolution test hooks. offset_ring writes the offset
 * point ring (with reflex joins) to a SEPARATE dst ring, returns dst point count; decode
 * fills out_curves flat as [p0x,p0y,p1x,p1y,p2x,p2y] per curve (full resolve), returns count. */
uint16_t nt_font_test_offset_ring(const int32_t *sx, const int32_t *sy, const uint8_t *son, uint16_t n, float weight, int32_t *dx, int32_t *dy, uint8_t *don);
bool nt_font_test_contour_self_intersects(const int32_t *x, const int32_t *y, uint16_t n);
/* The grower opposite-loop dilation-membership decision: true if the loop
 * (int point ring) is KEPT as a real counter — its pole lies OUTSIDE the true dilation of the ORIGINAL
 * glyph (flat [p0x..p2y] curves) by r_off. false = dropped (fills solid). */
bool nt_font_test_grower_loop_kept(const float *orig_curves, uint16_t orig_n, const int32_t *loop_x, const int32_t *loop_y, uint16_t loop_n, double r_off);
#endif
#endif
// #endregion

#endif /* NT_FONT_H */
