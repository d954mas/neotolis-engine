#ifndef NT_FONT_INTERNAL_H
#define NT_FONT_INTERNAL_H

#include "font/nt_font.h"
#include "graphics/nt_gfx.h"
#include "pool/nt_pool.h"

/* Sentinel for ascii_glyph_idx[] — codepoint absent from the font. */
#define NT_FONT_ASCII_IDX_NONE ((uint16_t)0xFFFFU)

typedef struct {
    nt_glyph_cache_entry_t entry;
    uint32_t font_id; /* cache key together with entry.codepoint and entry.key_offset */
    uint32_t lru_frame;
} nt_font_cache_slot_t;
_Static_assert(sizeof(nt_font_cache_slot_t) == 32, "a glyph hit must stay within one 64-byte cache line");

typedef struct {
    uint64_t text_hash;
    uint32_t font_id; /* 0 = empty */
    uint32_t size_bits;
    nt_text_size_t value;
} nt_font_measure_entry_t;

/* Opaque forward-decl in nt_font_hot.h; the typedef is duplicated there.
 * C17 permits identical typedefs across TUs. */
typedef struct nt_font_slot_s nt_font_slot_t;

struct nt_font_slot_s {
    uint32_t id; /* the font's handle */
    nt_font_metrics_t metrics;
    nt_glyph_cache_entry_t tofu; /* made by the first fill */

    uint8_t *data; /* one owned payload; each fill merges into its sorted glyph table */
    uint32_t data_size;

    /* For codepoint < 128, ascii_glyph_idx[cp] is the glyph position in data. NONE = absent. */
    uint16_t ascii_glyph_idx[128];
};

typedef struct {
    nt_pool_t pool;
    nt_font_slot_t *slots; /* [capacity+1], index 0 reserved */

    /* One glyph cache for all fonts. */
    nt_font_cache_slot_t *cache; /* [max_glyphs] */
    uint16_t *hash_table;        /* key → cache slot+1 (0 = empty), POT */
    uint16_t hash_table_size;
    uint16_t max_glyphs;
    uint16_t glyph_texels;
    uint16_t fill;              /* slots [0, fill) were taken since the last clear; later ones are unused */
    nt_texture_t curve_texture; /* RGBA16F, glyph_texels x max_glyphs: row i = cache slot i */

    nt_font_measure_entry_t *measure_cache; /* [measure_cache_size], direct-mapped; NULL when the size is 0 */
    uint16_t measure_cache_size;

    bool initialized;
#ifdef NT_TEST_ACCESS
    uint32_t test_measure_cache_hits;
    uint32_t test_measure_cache_misses;
#endif
} nt_font_state_t;

#endif /* NT_FONT_INTERNAL_H */
