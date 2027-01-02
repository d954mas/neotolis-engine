#include "font/nt_font.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "math/nt_math.h"
#include "nt_font_format.h"
#include "nt_half.h"
#include "pool/nt_pool.h"
#include "utf8/nt_utf8.h"

/* ---- Module state ---- */

/* Sentinel for ascii_glyph_idx[] — codepoint absent from the font. */
#define NT_FONT_ASCII_IDX_NONE ((uint16_t)0xFFFFU)

typedef struct {
    uint32_t font_id; /* the key: font_id, codepoint, key_offset */
    uint32_t codepoint;
    uint32_t lru_frame;
    int16_t key_offset;
    nt_glyph_cache_entry_t entry;
} nt_font_cache_slot_t;
_Static_assert(sizeof(nt_font_cache_slot_t) == 32, "two cache slots per 64-byte cache line");

typedef struct {
    uint64_t text_hash;
    uint32_t font_id; /* 0 = empty */
    uint32_t size_bits;
    nt_text_size_t value;
} nt_font_measure_entry_t;

typedef struct {
    nt_font_metrics_t metrics;
    nt_glyph_cache_entry_t tofu; /* made by the first fill */

    uint8_t *data; /* one owned payload; each fill merges into its sorted glyph table */
    uint32_t data_size;

    /* For codepoint < 128, ascii_glyph_idx[cp] is the glyph position in data. NONE = absent. */
    uint16_t ascii_glyph_idx[128];
} nt_font_slot_t;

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

static nt_font_state_t s_font;
/* Outside s_font so init/shutdown never repeat an epoch a UI context already saw. */
static uint32_t s_font_epoch;

/* ---- Internal helpers ---- */

static nt_font_slot_t *get_slot(nt_font_t font) {
    uint32_t idx = nt_pool_slot_index(font.id);
    return &s_font.slots[idx];
}

/* Curves of a glyph that fit a row at one band: 1 header texel, then at most 4 per curve. */
static uint16_t max_curves(void) { return (uint16_t)((s_font.glyph_texels - 1U) / 4U); }

/* ---- Glyph hash table (open addressing) ---- */

/* Round up to next power of two */
static uint16_t next_pot16(uint16_t v) {
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    return (uint16_t)(v + 1);
}

/* Where a key's probe chain starts. Each part has its own multiplier, or the same letters of several fonts share cells. */
static uint16_t key_home(uint32_t font_id, uint32_t codepoint, int16_t key_offset) {
    const uint32_t h = (codepoint * 0x9E3779B1U) + (font_id * 0x85EBCA6BU) + ((uint32_t)key_offset * 0xC2B2AE35U);
    return (uint16_t)((h ^ (h >> 16)) & (s_font.hash_table_size - 1U));
}

static uint16_t slot_home(const nt_font_cache_slot_t *cs) { return key_home(cs->font_id, cs->codepoint, cs->key_offset); }

static uint16_t next_cell(uint16_t pos) { return (uint16_t)((pos + 1U) & (s_font.hash_table_size - 1U)); }

/* NULL on a miss. */
static nt_font_cache_slot_t *hash_lookup(uint32_t font_id, uint32_t codepoint, int16_t key_offset) {
    for (uint16_t pos = key_home(font_id, codepoint, key_offset);; pos = next_cell(pos)) {
        const uint16_t val = s_font.hash_table[pos];
        if (val == 0) {
            return NULL;
        }
        nt_font_cache_slot_t *cs = &s_font.cache[val - 1];
        if (cs->codepoint == codepoint && cs->font_id == font_id && cs->key_offset == key_offset) {
            return cs;
        }
    }
}

/* The cache slot already holds its key. */
static void hash_insert(uint16_t cache_idx) {
    uint16_t pos = slot_home(&s_font.cache[cache_idx]);
    while (s_font.hash_table[pos] != 0) {
        pos = next_cell(pos);
    }
    s_font.hash_table[pos] = (uint16_t)(cache_idx + 1);
}

/* Called before the cache slot is overwritten. Backshift keeps probe chains intact: O(cluster) instead of an O(N) rebuild. */
static void hash_remove(uint16_t cache_idx) {
    uint16_t pos = slot_home(&s_font.cache[cache_idx]);
    while (s_font.hash_table[pos] != cache_idx + 1) {
        NT_ASSERT(s_font.hash_table[pos] != 0 && "a taken cache slot is always in the hash table");
        pos = next_cell(pos);
    }

    uint16_t empty = pos;
    for (;;) {
        pos = next_cell(pos);
        if (s_font.hash_table[pos] == 0) {
            break; /* end of cluster */
        }
        const uint16_t home = slot_home(&s_font.cache[s_font.hash_table[pos] - 1]);
        /* Check if this entry's home is at or before the empty slot (wrapping) */
        bool should_move = (empty <= pos) ? (home <= empty || home > pos) : (home <= empty && home > pos);
        if (should_move) {
            s_font.hash_table[empty] = s_font.hash_table[pos];
            empty = pos;
        }
    }
    s_font.hash_table[empty] = 0;
}

/* ---- Glyph bsearch comparator ---- */

static int compare_glyph_codepoint(const void *key, const void *elem) {
    uint32_t cp = *(const uint32_t *)key;
    const NtFontGlyphEntry *entry = (const NtFontGlyphEntry *)elem;
    if (cp < entry->codepoint) {
        return -1;
    }
    if (cp > entry->codepoint) {
        return 1;
    }
    return 0;
}

/* Find glyph entry in a single pack blob by codepoint via bsearch */
static const NtFontGlyphEntry *find_glyph_in_pack(const uint8_t *blob, uint32_t codepoint) {
    const NtFontAssetHeader *hdr = (const NtFontAssetHeader *)blob;
    const NtFontGlyphEntry *glyphs = (const NtFontGlyphEntry *)(blob + sizeof(NtFontAssetHeader));
    return (const NtFontGlyphEntry *)bsearch(&codepoint, glyphs, hdr->glyph_count, sizeof(NtFontGlyphEntry), compare_glyph_codepoint);
}

/* ASCII codepoints take the precomputed ascii_glyph_idx table; others bsearch the one table. NULL = tofu. */
static const NtFontGlyphEntry *lookup_glyph_entry_in_slot(const nt_font_slot_t *slot, uint32_t codepoint) {
    if (codepoint < 128U) {
        const uint16_t gi = slot->ascii_glyph_idx[codepoint];
        if (gi == NT_FONT_ASCII_IDX_NONE) {
            return NULL;
        }
        return (const NtFontGlyphEntry *)(slot->data + sizeof(NtFontAssetHeader)) + gi;
    }
    return slot->data != NULL ? find_glyph_in_pack(slot->data, codepoint) : NULL;
}

/* ---- Kerning matrix ---- */

/* The matrix follows the glyph table. */
static const int16_t *kern_matrix(const NtFontAssetHeader *hdr) { return (const int16_t *)((const uint8_t *)(hdr + 1) + ((size_t)hdr->glyph_count * sizeof(NtFontGlyphEntry))); }

static uint64_t outlines_offset(const NtFontAssetHeader *hdr) {
    return sizeof(*hdr) + ((uint64_t)hdr->glyph_count * sizeof(NtFontGlyphEntry)) + ((uint64_t)hdr->kern_rows * hdr->kern_columns * sizeof(int16_t));
}

int16_t nt_font_get_kern(nt_font_t font, uint16_t row, uint16_t column) {
    if (row == 0 || column == 0) {
        return 0;
    }
    const NtFontAssetHeader *hdr = (const NtFontAssetHeader *)get_slot(font)->data;
    return kern_matrix(hdr)[((size_t)(row - 1U) * hdr->kern_columns) + (column - 1U)];
}

/* ---- Slot allocation ---- */

/* LRU clock: the gfx frame, the window in which recorded draws still sample glyph rows. */
static uint32_t frame_now(void) { return (uint32_t)g_nt_gfx.counters.frame_sequence; }

/* A never-used slot, else the least recently used one not looked up this gfx frame: this frame's recorded
 * draws still sample those rows. UINT16_MAX when all are in use. */
static uint16_t take_slot(void) {
    if (s_font.fill < s_font.max_glyphs) {
        return s_font.fill++; /* a taken slot is always filled: upload cannot fail */
    }
    uint16_t victim = UINT16_MAX;
    uint32_t max_age = 0;
    for (uint16_t i = 0; i < s_font.max_glyphs; i++) {
        uint32_t age = frame_now() - s_font.cache[i].lru_frame; /* unsigned wrap-safe */
        if (age > max_age) {
            max_age = age;
            victim = i;
        }
    }
    if (victim != UINT16_MAX) {
        hash_remove(victim);
    }
    return victim;
}

/* One glyph's curve row for upload (no CPU mirror). RGBA16F: 4 uint16 per texel. */
static uint16_t s_curve_upload[(size_t)NT_FONT_GLYPH_TEXELS * 4];

/* ---- Decode contours and upload glyph to GPU ---- */

/* Temporary curve storage for band decomposition */
typedef struct {
    float p0x, p0y, p1x, p1y, p2x, p2y;
} nt_curve_t;

static nt_curve_t s_decode_curves[NT_FONT_MAX_CURVES_PER_GLYPH];

/* Temporary point buffers for contour decoding (static to avoid stack overflow) */
static int32_t s_decode_pts_x[NT_FONT_MAX_POINTS_PER_CONTOUR];
static int32_t s_decode_pts_y[NT_FONT_MAX_POINTS_PER_CONTOUR];
static uint8_t s_decode_pts_on[NT_FONT_MAX_POINTS_PER_CONTOUR];

/* Read variable-length delta: int8 or sentinel + int16 */
static inline int16_t read_varlen_delta(const uint8_t **rp) {
    uint8_t b = **rp;
    (*rp)++;
    if (b != NT_FONT_DELTA_SENTINEL) {
        return (int16_t)(int8_t)b;
    }
    int16_t val;
    memcpy(&val, *rp, 2);
    (*rp) += 2;
    return val;
}

/* Saturating float->int16 for the widened emboldened bbox: an absurd (unclamped) weight can push the
 * extent past INT16, and a bare cast would be C UB. Mirrors nt_font_quantize_weight's clamp. */
static inline int16_t clamp_i16(float v) {
    if (v > 32767.0F) {
        return 32767;
    }
    if (v < -32768.0F) {
        return -32768;
    }
    return (int16_t)v;
}

/* Emit one quadratic curve to the output buffer */
/* Set when emit_curve drops a curve: only an emboldened outline can outgrow the row. */
static bool s_decode_truncated;

static inline void emit_curve(nt_curve_t *curves, uint16_t *total, uint16_t max_c, float p0x, float p0y, float p1x, float p1y, float p2x, float p2y) {
    if (*total < max_c) {
        curves[*total] = (nt_curve_t){p0x, p0y, p1x, p1y, p2x, p2y};
        (*total)++;
    } else {
        s_decode_truncated = true;
    }
}

#if NT_FONT_EMBOLDEN_ENABLED
/* CPU embolden + offset self-intersection resolution; scratch is static preallocated
 * (no heap on the decode miss path). Overflow degrades to the raw offset ring, never crashes. */
#define NT_FONT_OFFSET_MAX_JOINS 64 /* reflex retraction joins/contour; beyond -> plain miter (>= today) */
#define NT_FONT_OFFSET_MAX_XINGS 64 /* proper self-crossings/ring; overflow -> keep raw ring (= today) */
#define NT_FONT_OFFSET_RING_MAX (NT_FONT_MAX_POINTS_PER_CONTOUR + (2 * NT_FONT_OFFSET_MAX_JOINS))
#define NT_FONT_OFFSET_NODE_MAX (NT_FONT_OFFSET_RING_MAX + (2 * NT_FONT_OFFSET_MAX_XINGS))
/* A counter (hole) keeps >= this fraction of its OWN inradius under any offset, so it never
 * closes on any font. Fraction-of-inradius (not em) => scale/font-invariant openness. */
#define NT_FONT_COUNTER_KEEP 0.35F

/* Offset+joins destination ring: offset_with_joins reads the base s_decode_pts_*, writes here,
 * so vertex adjacency reads pristine source coords (no in-place snapshot needed). */
static int32_t s_offset_x[NT_FONT_OFFSET_RING_MAX];
static int32_t s_offset_y[NT_FONT_OFFSET_RING_MAX];
static uint8_t s_offset_on[NT_FONT_OFFSET_RING_MAX];

/* Offset a point ring by W (embolden) into a SEPARATE dst ring. sign=-1 grows the outer /
 * shrinks counters for the builder's stbtt winding; miter d capped at 2.0. No W clamp —
 * set_weight applies W exactly (explicit-over-implicit); 1e-6 length guard + lrintf stay finite.
 * At a cap-binding reflex GROWER corner, a retraction join (wall, vertex, wall) makes the
 * converging walls cross at the true trim point; resolve_and_emit excises the pocket. a0 =
 * source signed area (winding ref); thin (W<0) swaps grower/shrinker (NOT raster-validated). */
static uint16_t offset_with_joins(const int32_t *sx, const int32_t *sy, const uint8_t *son, uint16_t n, int32_t *dx, int32_t *dy, uint8_t *don, float W, double a0) {
    if (W == 0.0F || n < 2) {
        for (uint16_t i = 0; i < n; i++) {
            dx[i] = sx[i];
            dy[i] = sy[i];
            don[i] = son[i];
        }
        return n;
    }
    bool grower = (W > 0.0F) ? (a0 < 0.0) : (a0 > 0.0);
    uint16_t joins = 0;
    uint16_t m = 0;
    for (uint16_t i = 0; i < n; i++) {
        uint16_t p = (i == 0) ? (uint16_t)(n - 1) : (uint16_t)(i - 1);
        uint16_t q = (uint16_t)((i + 1) % n);
        float inx = (float)(sx[i] - sx[p]);
        float iny = (float)(sy[i] - sy[p]);
        float oux = (float)(sx[q] - sx[i]);
        float ouy = (float)(sy[q] - sy[i]);
        float li = sqrtf((inx * inx) + (iny * iny)) + 1e-6F;
        float lo = sqrtf((oux * oux) + (ouy * ouy)) + 1e-6F;
        /* normals: rotate tangent -90 => n=(ty,-tx), normalized */
        float nix = iny / li;
        float niy = -inx / li;
        float nox = ouy / lo;
        float noy = -oux / lo;
        float dot = (nix * nox) + (niy * noy);
        float turn = (inx * ouy) - (iny * oux);
        bool reflex = (turn != 0.0F) && ((turn > 0.0F) != (a0 > 0.0));
        if (grower && son[i] && reflex && dot <= -0.5F && joins < NT_FONT_OFFSET_MAX_JOINS && (uint32_t)m + 3 <= NT_FONT_OFFSET_RING_MAX) {
            /* wall endpoints at exact R = W/2 along each edge normal (sign -1 folded in) */
            dx[m] = sx[i] + (int32_t)lrintf(-nix * W * 0.5F);
            dy[m] = sy[i] + (int32_t)lrintf(-niy * W * 0.5F);
            don[m] = 1;
            m++;
            dx[m] = sx[i]; /* original vertex = retraction anchor */
            dy[m] = sy[i];
            don[m] = 1;
            m++;
            dx[m] = sx[i] + (int32_t)lrintf(-nox * W * 0.5F);
            dy[m] = sy[i] + (int32_t)lrintf(-noy * W * 0.5F);
            don[m] = 1;
            m++;
            joins++;
            continue;
        }
        float ssx = nix + nox;
        float ssy = niy + noy;
        float d = 1.0F / fmaxf(1.0F + dot, 0.25F); /* miter, clamped */
        d = fminf(d, 2.0F);                        /* hard cap: no convex spikes */
        dx[m] = sx[i] + (int32_t)lrintf(-ssx * d * W * 0.5F);
        dy[m] = sy[i] + (int32_t)lrintf(-ssy * d * W * 0.5F);
        don[m] = son[i];
        m++;
    }
    return m;
}

/* Signed area of the closed point ring (shoelace); int64 accum avoids overflow. */
static double contour_signed_area(const int32_t *x, const int32_t *y, uint16_t n) {
    int64_t acc = 0;
    for (uint16_t p = 0; p < n; p++) {
        uint16_t q = (uint16_t)((p + 1) % n);
        acc += ((int64_t)x[p] * y[q]) - ((int64_t)x[q] * y[p]);
    }
    return 0.5 * (double)acc;
}

/* orient sign of (a,b,c): >0 CCW, <0 CW, 0 collinear. int64 avoids int32 overflow. */
static int contour_orient(int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t cx, int32_t cy) {
    int64_t cross = ((int64_t)(bx - ax) * (cy - ay)) - ((int64_t)(by - ay) * (cx - ax));
    return (cross > 0) - (cross < 0);
}

/* PROPER crossing between segments (a,b) and (c,d): all four orients non-zero and
 * opposite on each edge. Shared vertices (collinear/touching) are NOT crossings. */
static bool seg_proper_cross(int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t cx, int32_t cy, int32_t dx, int32_t dy) {
    int o1 = contour_orient(ax, ay, bx, by, cx, cy);
    int o2 = contour_orient(ax, ay, bx, by, dx, dy);
    int o3 = contour_orient(cx, cy, dx, dy, ax, ay);
    int o4 = contour_orient(cx, cy, dx, dy, bx, by);
    return o1 != 0 && o2 != 0 && o3 != 0 && o4 != 0 && o1 != o2 && o3 != o4;
}

/* Does the closed ring have any proper self-crossing? Used by the seal-radius search (and the
 * test hook). O(n²), decode miss path only; returns on the first crossing. */
static bool ring_self_intersects(const int32_t *x, const int32_t *y, uint16_t n) {
    if (n < 4) {
        return false;
    }
    for (uint16_t i = 0; i < n; i++) {
        uint16_t i2 = (uint16_t)((i + 1) % n);
        for (uint16_t j = (uint16_t)(i + 1); j < n; j++) {
            uint16_t j2 = (uint16_t)((j + 1) % n);
            if (j == i2 || j2 == i) {
                continue;
            }
            if (seg_proper_cross(x[i], y[i], x[i2], y[i2], x[j], y[j], x[j2], y[j2])) {
                return true;
            }
        }
    }
    return false;
}

// #region Offset self-intersection resolution — uncross + signed-loop filter + survival
/* One recorded self-crossing: the two crossing edges (i,i+1)x(j,j+1) and the rounded
 * intersection point (grid-snapped like the int point ring). */
typedef struct {
    uint16_t ei, ej;
    int32_t px, py;
    double ti, tj;
} nt_offset_xing_t;
static nt_offset_xing_t s_offset_xings[NT_FONT_OFFSET_MAX_XINGS];

/* Record all proper self-crossings of the ring (O(n²), decode miss path only). Returns
 * count, or -1 on overflow (caller keeps the raw ring = today's rendering, never crashes). */
static int find_offset_crossings(const int32_t *x, const int32_t *y, uint16_t n) {
    int cnt = 0;
    if (n < 4) {
        return 0;
    }
    for (uint16_t i = 0; i < n; i++) {
        uint16_t i2 = (uint16_t)((i + 1) % n);
        for (uint16_t j = (uint16_t)(i + 1); j < n; j++) {
            uint16_t j2 = (uint16_t)((j + 1) % n);
            if (j == i2 || j2 == i) {
                continue; /* adjacent edges share an endpoint */
            }
            if (!seg_proper_cross(x[i], y[i], x[i2], y[i2], x[j], y[j], x[j2], y[j2])) {
                continue;
            }
            if (cnt >= NT_FONT_OFFSET_MAX_XINGS) {
                return -1;
            }
            double rx = (double)(x[i2] - x[i]);
            double ry = (double)(y[i2] - y[i]);
            double sxx = (double)(x[j2] - x[j]);
            double syy = (double)(y[j2] - y[j]);
            double den = (rx * syy) - (ry * sxx); /* != 0 for a proper crossing */
            double qx = (double)(x[j] - x[i]);
            double qy = (double)(y[j] - y[i]);
            double t = ((qx * syy) - (qy * sxx)) / den;
            double u = ((qx * ry) - (qy * rx)) / den;
            s_offset_xings[cnt].ei = i;
            s_offset_xings[cnt].ej = j;
            s_offset_xings[cnt].ti = t;
            s_offset_xings[cnt].tj = u;
            s_offset_xings[cnt].px = (int32_t)lrint((double)x[i] + (t * rx));
            s_offset_xings[cnt].py = (int32_t)lrint((double)y[i] + (t * ry));
            cnt++;
        }
    }
    return cnt;
}

/* Distance from (px,py) to the closed ring's boundary (min over edges). */
static double ring_point_dist(double px, double py, const int32_t *x, const int32_t *y, uint16_t n) {
    double best = 1e30;
    for (uint16_t j = 0; j < n; j++) {
        uint16_t j2 = (uint16_t)((j + 1) % n);
        double ax = (double)x[j];
        double ay = (double)y[j];
        double vx = (double)x[j2] - ax;
        double vy = (double)y[j2] - ay;
        double wx = px - ax;
        double wy = py - ay;
        double vv = (vx * vx) + (vy * vy);
        double tt = (vv > 1e-12) ? ((wx * vx) + (wy * vy)) / vv : 0.0;
        if (tt < 0.0) {
            tt = 0.0;
        } else if (tt > 1.0) {
            tt = 1.0;
        }
        double ddx = wx - (tt * vx);
        double ddy = wy - (tt * vy);
        double d2 = (ddx * ddx) + (ddy * ddy);
        if (d2 < best) {
            best = d2;
        }
    }
    return sqrt(best);
}

/* Even-odd containment of (px,py) in the closed ring. */
static bool ring_point_inside(double px, double py, const int32_t *x, const int32_t *y, uint16_t n) {
    bool inside = false;
    for (uint16_t j = 0; j < n; j++) {
        uint16_t j2 = (uint16_t)((j + 1) % n);
        double ay = (double)y[j];
        double cy = (double)y[j2];
        if ((ay > py) == (cy > py)) {
            continue;
        }
        double tt = (py - ay) / (cy - ay);
        double xi = (double)x[j] + (tt * ((double)x[j2] - (double)x[j]));
        if (xi > px) {
            inside = !inside;
        }
    }
    return inside;
}

/* Inradius = radius of the largest inscribed disk (pole of inaccessibility), via Polylabel-style
 * bounded quadtree refinement to PREC. A counter's Minkowski erosion by R is non-empty IFF
 * inradius > R — the exact fill/trim boundary, no fudge constant. */
typedef struct {
    double cx, cy, h;
} nt_pa_cell_t;
#define NT_FONT_INRADIUS_STACK 512
#define NT_FONT_INRADIUS_PREC 0.25 /* sub-unit convergence; well below the weight-quantization step */
static nt_pa_cell_t s_pa_stack[NT_FONT_INRADIUS_STACK];
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static double poly_inradius_pole(const int32_t *x, const int32_t *y, uint16_t n, double *out_cx, double *out_cy) {
    if (n < 3) {
        return 0.0;
    }
    double minx = 1e30;
    double miny = 1e30;
    double maxx = -1e30;
    double maxy = -1e30;
    for (uint16_t i = 0; i < n; i++) {
        double px = (double)x[i];
        double py = (double)y[i];
        minx = px < minx ? px : minx;
        maxx = px > maxx ? px : maxx;
        miny = py < miny ? py : miny;
        maxy = py > maxy ? py : maxy;
    }
    double w = maxx - minx;
    double ht = maxy - miny;
    double cell = w < ht ? w : ht;
    if (cell <= 0.0) {
        return 0.0;
    }
    double half = cell * 0.5;
    int nxc = (int)(w / cell) + 1; /* seed a cell grid over the bbox (integer induction) */
    int nyc = (int)(ht / cell) + 1;
    int sp = 0;
    for (int iy = 0; iy < nyc && sp < NT_FONT_INRADIUS_STACK; iy++) {
        for (int ix = 0; ix < nxc && sp < NT_FONT_INRADIUS_STACK; ix++) {
            s_pa_stack[sp++] = (nt_pa_cell_t){minx + half + ((double)ix * cell), miny + half + ((double)iy * cell), half};
        }
    }
    double bcx = minx + (w * 0.5);
    double bcy = miny + (ht * 0.5);
    double best = ring_point_inside(bcx, bcy, x, y, n) ? ring_point_dist(bcx, bcy, x, y, n) : -1.0;
    double best_cx = bcx;
    double best_cy = bcy;
    int guard = 0;
    while (sp > 0 && guard++ < 200000) {
        nt_pa_cell_t c = s_pa_stack[--sp];
        double d = ring_point_inside(c.cx, c.cy, x, y, n) ? ring_point_dist(c.cx, c.cy, x, y, n) : -ring_point_dist(c.cx, c.cy, x, y, n);
        if (d > best) {
            best = d;
            best_cx = c.cx;
            best_cy = c.cy;
        }
        if (c.h < NT_FONT_INRADIUS_PREC) {
            continue;
        }
        if (d + (c.h * 1.4142135623730951) <= best) {
            continue; /* prune: this cell cannot contain a deeper interior point */
        }
        double hh = c.h * 0.5;
        if (sp + 4 <= NT_FONT_INRADIUS_STACK) {
            s_pa_stack[sp++] = (nt_pa_cell_t){c.cx - hh, c.cy - hh, hh};
            s_pa_stack[sp++] = (nt_pa_cell_t){c.cx + hh, c.cy - hh, hh};
            s_pa_stack[sp++] = (nt_pa_cell_t){c.cx - hh, c.cy + hh, hh};
            s_pa_stack[sp++] = (nt_pa_cell_t){c.cx + hh, c.cy + hh, hh};
        }
    }
    if (out_cx != NULL) {
        *out_cx = best_cx;
    }
    if (out_cy != NULL) {
        *out_cy = best_cy;
    }
    return best > 0.0 ? best : 0.0;
}

/* Whole-glyph ORIGINAL outline (weight-0 curves) + its flat winding/distance tests: the reference
 * for the grower dilation-membership filter in resolve_and_emit. Built once per offset decode. */
static nt_curve_t s_orig_curves[NT_FONT_MAX_CURVES_PER_GLYPH];
static uint16_t s_orig_count;
#define NT_FONT_ORIG_FLAT_K 6 /* sub-segments per quad for the coarse inside/dist membership probe */

/* Nonzero-winding containment of (px,py) in the whole original glyph (all contours, flattened). */
static bool orig_glyph_inside(double px, double py, const nt_curve_t *cv, uint16_t nc) {
    int wind = 0;
    for (uint16_t i = 0; i < nc; i++) {
        double ax = (double)cv[i].p0x;
        double ay = (double)cv[i].p0y;
        for (int k = 1; k <= NT_FONT_ORIG_FLAT_K; k++) {
            double t = (double)k / (double)NT_FONT_ORIG_FLAT_K;
            double u = 1.0 - t;
            double bx = (u * u * (double)cv[i].p0x) + (2.0 * u * t * (double)cv[i].p1x) + (t * t * (double)cv[i].p2x);
            double by = (u * u * (double)cv[i].p0y) + (2.0 * u * t * (double)cv[i].p1y) + (t * t * (double)cv[i].p2y);
            if ((ay > py) != (by > py)) {
                double xint = ax + (((py - ay) / (by - ay)) * (bx - ax));
                if (xint > px) {
                    wind += (by > ay) ? 1 : -1;
                }
            }
            ax = bx;
            ay = by;
        }
    }
    return wind != 0;
}

/* Min distance from (px,py) to the whole original glyph boundary (all contours, flattened). */
static double orig_glyph_dist(double px, double py, const nt_curve_t *cv, uint16_t nc) {
    double best = 1e30;
    for (uint16_t i = 0; i < nc; i++) {
        double ax = (double)cv[i].p0x;
        double ay = (double)cv[i].p0y;
        for (int k = 1; k <= NT_FONT_ORIG_FLAT_K; k++) {
            double t = (double)k / (double)NT_FONT_ORIG_FLAT_K;
            double u = 1.0 - t;
            double bx = (u * u * (double)cv[i].p0x) + (2.0 * u * t * (double)cv[i].p1x) + (t * t * (double)cv[i].p2x);
            double by = (u * u * (double)cv[i].p0y) + (2.0 * u * t * (double)cv[i].p1y) + (t * t * (double)cv[i].p2y);
            double vx = bx - ax;
            double vy = by - ay;
            double wx = px - ax;
            double wy = py - ay;
            double vv = (vx * vx) + (vy * vy);
            double tt = (vv > 1e-12) ? (((wx * vx) + (wy * vy)) / vv) : 0.0;
            if (tt < 0.0) {
                tt = 0.0;
            } else if (tt > 1.0) {
                tt = 1.0;
            }
            double ddx = wx - (tt * vx);
            double ddy = wy - (tt * vy);
            double d2 = (ddx * ddx) + (ddy * ddy);
            if (d2 < best) {
                best = d2;
            }
            ax = bx;
            ay = by;
        }
    }
    return sqrt(best);
}

/* Scratch ring for the seal-radius search (trial offsets; separate from the emit ring). */
static int32_t s_seal_x[NT_FONT_OFFSET_RING_MAX];
static int32_t s_seal_y[NT_FONT_OFFSET_RING_MAX];
static uint8_t s_seal_on[NT_FONT_OFFSET_RING_MAX];

/* Seal radius: the largest inward offset R at which the counter ring does NOT self-intersect
 * (a sealing neck/channel surfaces as a self-intersection). Binary search in (0, inradius];
 * convex counters never self-intersect -> inradius bounds it. Decode miss path only. */
static double counter_seal_radius(const int32_t *bx, const int32_t *by, const uint8_t *bon, uint16_t bn, double a0, float wsign, double inradius) {
    if (inradius <= 0.0) {
        return 0.0;
    }
    double hi = inradius * 0.98;
    uint16_t m = offset_with_joins(bx, by, bon, bn, s_seal_x, s_seal_y, s_seal_on, copysignf((float)(2.0 * hi), wsign), a0);
    if (!ring_self_intersects(s_seal_x, s_seal_y, m)) {
        return inradius; /* convex counter: no seal, inradius bounds the offset */
    }
    double lo = 0.0;
    for (int it = 0; it < 20; it++) {
        double mid = 0.5 * (lo + hi);
        m = offset_with_joins(bx, by, bon, bn, s_seal_x, s_seal_y, s_seal_on, copysignf((float)(2.0 * mid), wsign), a0);
        if (ring_self_intersects(s_seal_x, s_seal_y, m)) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    return lo; /* largest R with no self-intersection ~ just below the seal onset */
}

/* Doubly-implicit node ring for uncrossing: next[] stays a permutation, so loops are
 * clean cycles. Sized for the offset ring + two split nodes per crossing. */
typedef struct {
    int32_t x, y;
    int next;
    uint8_t on;
    uint8_t used;
} nt_offset_node_t;
static nt_offset_node_t s_offset_nodes[NT_FONT_OFFSET_NODE_MAX];
static int32_t s_offset_lx[NT_FONT_OFFSET_NODE_MAX];
static int32_t s_offset_ly[NT_FONT_OFFSET_NODE_MAX];
static uint8_t s_offset_lon[NT_FONT_OFFSET_NODE_MAX];
// #endregion

/* Walk a closed point ring into quadratic curves (TrueType rules; on-curve = degenerate
 * line quad, off→off = implicit midpoint). Shared by the plain and resolved paths. */
#endif
static void convert_point_ring(const int32_t *px, const int32_t *py, const uint8_t *pon, uint16_t n, nt_curve_t *curves, uint16_t *total_curves, uint16_t max_curves) {
    if (n == 0) {
        return;
    }
    uint16_t i = 0;
    uint16_t start = 0;
    while (start < n && !pon[start]) {
        start++;
    }
    if (start == n) {
        start = 0; /* all off-curve: start from implicit midpoint of first two */
    }
    float cur_x;
    float cur_y;
    if (pon[start]) {
        cur_x = (float)px[start];
        cur_y = (float)py[start];
        i = (uint16_t)((start + 1) % n);
    } else {
        cur_x = (float)(px[0] + px[1]) * 0.5F;
        cur_y = (float)(py[0] + py[1]) * 0.5F;
        i = 0;
    }
    uint16_t steps = 0;
    while (steps < n) {
        uint16_t idx = i % n;
        if (pon[idx]) {
            float ex = (float)px[idx];
            float ey = (float)py[idx];
            emit_curve(curves, total_curves, max_curves, cur_x, cur_y, (cur_x + ex) * 0.5F, (cur_y + ey) * 0.5F, ex, ey);
            cur_x = ex;
            cur_y = ey;
            i = (idx + 1) % n;
            steps++;
        } else {
            float cx = (float)px[idx];
            float cy = (float)py[idx];
            uint16_t next = (idx + 1) % n;
            if (pon[next]) {
                float ex = (float)px[next];
                float ey = (float)py[next];
                emit_curve(curves, total_curves, max_curves, cur_x, cur_y, cx, cy, ex, ey);
                cur_x = ex;
                cur_y = ey;
                i = (next + 1) % n;
                steps += 2;
            } else {
                float mx = (cx + (float)px[next]) * 0.5F;
                float my = (cy + (float)py[next]) * 0.5F;
                emit_curve(curves, total_curves, max_curves, cur_x, cur_y, cx, cy, mx, my);
                cur_x = mx;
                cur_y = my;
                i = next; /* don't skip next — it becomes the control for the next segment */
                steps++;
            }
        }
    }
}

#if NT_FONT_EMBOLDEN_ENABLED
/* Resolve an offset ring's self-intersections and emit the surviving loops as curves.
 * SAFETY gate: a shrinker whose erosion by r_off empties (inradius <= r_off) fills solid;
 * counter-preservation caps r_off < inradius so this never fires for a real counter — it is
 * the fallback for a degenerate/uncapped path. Loops opposing the original winding are dropped. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void resolve_and_emit(const int32_t *ox, const int32_t *oy, const uint8_t *oon, uint16_t on_n, const int32_t *bx, const int32_t *by, uint16_t bn, double a0, bool is_shrinker,
                             double base_inradius, double r_off, nt_curve_t *curves, uint16_t *total_curves, uint16_t max_curves) {
    (void)bx;
    (void)by;
    (void)bn;
    if (is_shrinker && r_off > 0.0 && base_inradius <= r_off) {
        return; /* erosion empty -> fills solid (safety; counter-preserve caps below inradius) */
    }
    int nx = find_offset_crossings(ox, oy, on_n);
    if (nx <= 0) {
        convert_point_ring(ox, oy, oon, on_n, curves, total_curves, max_curves); /* simple ring or overflow: raw */
        return;
    }

    // #region Build node ring with per-edge crossing splits
    for (uint16_t i = 0; i < on_n; i++) {
        s_offset_nodes[i] = (nt_offset_node_t){ox[i], oy[i], (i + 1) % on_n, oon[i], 0};
    }
    int nn = on_n;
    for (int k = 0; k < nx; k++) { /* crossing k owns two coincident nodes, one per strand */
        s_offset_nodes[nn] = (nt_offset_node_t){s_offset_xings[k].px, s_offset_xings[k].py, -1, 1, 0};
        s_offset_nodes[nn + 1] = (nt_offset_node_t){s_offset_xings[k].px, s_offset_xings[k].py, -1, 1, 0};
        nn += 2;
    }
    for (uint16_t e = 0; e < on_n; e++) { /* splice each edge's crossings in ascending-t order */
        int list[8];
        double lt[8];
        int lc = 0;
        for (int k = 0; k < nx; k++) {
            if (s_offset_xings[k].ei == e || s_offset_xings[k].ej == e) {
                if (lc >= 8) {
                    convert_point_ring(ox, oy, oon, on_n, curves, total_curves, max_curves); /* >8 crossings on one edge: bail to raw */
                    return;
                }
                list[lc] = (int)on_n + (2 * k) + (s_offset_xings[k].ej == e ? 1 : 0);
                lt[lc] = (s_offset_xings[k].ej == e) ? s_offset_xings[k].tj : s_offset_xings[k].ti;
                lc++;
            }
        }
        if (lc == 0) {
            continue;
        }
        for (int a = 1; a < lc; a++) { /* insertion sort by t */
            int li = list[a];
            double ta = lt[a];
            int b = a - 1;
            while (b >= 0 && lt[b] > ta) {
                list[b + 1] = list[b];
                lt[b + 1] = lt[b];
                b--;
            }
            list[b + 1] = li;
            lt[b + 1] = ta;
        }
        int tail = s_offset_nodes[e].next;
        int prev = (int)e;
        for (int a = 0; a < lc; a++) {
            s_offset_nodes[prev].next = list[a];
            prev = list[a];
        }
        s_offset_nodes[prev].next = tail;
    }
    for (int k = 0; k < nx; k++) { /* uncross: orientation-preserving smoothing (swap outgoing) */
        int na = (int)on_n + (2 * k);
        int nb = na + 1;
        int tmp = s_offset_nodes[na].next;
        s_offset_nodes[na].next = s_offset_nodes[nb].next;
        s_offset_nodes[nb].next = tmp;
    }
    // #endregion

    // #region Extract loops, filter by orientation sign + erosion survival
    bool orig_pos = a0 > 0.0;
    for (int s = 0; s < nn; s++) {
        if (s_offset_nodes[s].used) {
            continue;
        }
        int cnt = 0;
        int cur = s;
        do {
            s_offset_nodes[cur].used = 1;
            if (cnt == 0 || s_offset_lx[cnt - 1] != s_offset_nodes[cur].x || s_offset_ly[cnt - 1] != s_offset_nodes[cur].y) {
                s_offset_lx[cnt] = s_offset_nodes[cur].x; /* dedupe consecutive coincident points */
                s_offset_ly[cnt] = s_offset_nodes[cur].y;
                s_offset_lon[cnt] = s_offset_nodes[cur].on;
                cnt++;
            }
            cur = s_offset_nodes[cur].next;
        } while (cur != s && cnt <= nn);
        NT_ASSERT(cnt <= nn); /* next[] is a permutation — a longer walk means a corrupt chain */
        while (cnt > 1 && s_offset_lx[cnt - 1] == s_offset_lx[0] && s_offset_ly[cnt - 1] == s_offset_ly[0]) {
            cnt--; /* drop closing duplicate */
        }
        if (cnt < 3) {
            continue;
        }
        double la = contour_signed_area(s_offset_lx, s_offset_ly, (uint16_t)cnt);
        if (fabs(la) < 1.0) {
            continue; /* sliver */
        }
        if ((la > 0.0) != orig_pos) {
            /* Opposite-wound loop → would carve a hole. A SHRINKER drops it (D1 winding-
             * cancellation notch). A GROWER keeps it ONLY if its deepest interior point lies
             * OUTSIDE the whole original glyph's dilation — not inside the original fill AND
             * farther than r_off from any original edge (real re-entrant counter, not a notch). */
            if (is_shrinker) {
                continue;
            }
            double cx = 0.0;
            double cy = 0.0;
            double pole = poly_inradius_pole(s_offset_lx, s_offset_ly, (uint16_t)cnt, &cx, &cy);
            /* No interior pole (degenerate thin loop): cx/cy would fall OUTSIDE the loop, so the
             * membership probe is meaningless — drop it (a sub-pixel sliver either way). */
            if (pole <= 0.0) {
                continue;
            }
            bool in_dilation = orig_glyph_inside(cx, cy, s_orig_curves, s_orig_count) || (orig_glyph_dist(cx, cy, s_orig_curves, s_orig_count) <= r_off);
            if (in_dilation) {
                continue;
            }
        }
        convert_point_ring(s_offset_lx, s_offset_ly, s_offset_lon, (uint16_t)cnt, curves, total_curves, max_curves);
    }
    // #endregion
}

/* Parse one contour's absolute points, advancing *rp; fills pts_x/y/on, returns point_count.
 * Shared by the plain (pass 0) and the two offset passes so re-walking the blob stays consistent. */
#endif
static uint16_t parse_contour_points(const uint8_t **rp, int32_t *pts_x, int32_t *pts_y, uint8_t *pts_on) {
    uint16_t point_count;
    memcpy(&point_count, *rp, 2);
    *rp += 2;
    uint32_t flags_bytes = NT_FONT_BITMASK_BYTES(point_count);
    const uint8_t *flags = *rp;
    *rp += flags_bytes;
    int16_t first_x;
    int16_t first_y;
    memcpy(&first_x, *rp, 2);
    *rp += 2;
    memcpy(&first_y, *rp, 2);
    *rp += 2;
    NT_ASSERT(point_count <= NT_FONT_MAX_POINTS_PER_CONTOUR);
    pts_x[0] = first_x;
    pts_y[0] = first_y;
    pts_on[0] = (flags[0] & 1U) != 0;
    int32_t px = first_x;
    int32_t py = first_y;
    for (uint16_t p = 1; p < point_count; p++) {
        int16_t dx = read_varlen_delta(rp);
        int16_t dy = read_varlen_delta(rp);
        px += dx;
        py += dy;
        pts_x[p] = px;
        pts_y[p] = py;
        pts_on[p] = (flags[p / 8] & (1U << (p % 8))) != 0;
    }
    return point_count;
}

/* Decode point-based contour data into absolute float curves (implicit midpoints between
 * consecutive off-curve points). weight == 0 is byte-identical to a plain decode; weight != 0
 * emboldens each ring and resolves offset self-intersections on a SEPARATE ring (pass A + B). */
static uint16_t decode_contours(const uint8_t *contour_data, nt_curve_t *curves, uint16_t max_curves, float weight) {
    uint16_t contour_count;
    memcpy(&contour_count, contour_data, 2);
    const uint8_t *body = contour_data + 2;
    uint16_t total_curves = 0;
    s_decode_truncated = false;

#if !NT_FONT_EMBOLDEN_ENABLED
    NT_ASSERT(weight == 0.0F);
#endif
    if (weight == 0.0F) {
        const uint8_t *rp = body;
        for (uint16_t ci = 0; ci < contour_count; ci++) {
            uint16_t point_count = parse_contour_points(&rp, s_decode_pts_x, s_decode_pts_y, s_decode_pts_on);
            convert_point_ring(s_decode_pts_x, s_decode_pts_y, s_decode_pts_on, point_count, curves, &total_curves, max_curves);
        }
        return total_curves;
    }

#if NT_FONT_EMBOLDEN_ENABLED
    /* Pass A: whole-glyph ORIGINAL outline (weight-0 curves) for the grower dilation-membership
     * filter — needs ALL contours (a keyhole counter is bounded by a different contour's hole).
     * Read only when a grower's offset ring self-intersects into an opposite-wound loop. */
    s_orig_count = 0;
    const uint8_t *rp_a = body;
    for (uint16_t ci = 0; ci < contour_count; ci++) {
        uint16_t point_count = parse_contour_points(&rp_a, s_decode_pts_x, s_decode_pts_y, s_decode_pts_on);
        convert_point_ring(s_decode_pts_x, s_decode_pts_y, s_decode_pts_on, point_count, s_orig_curves, &s_orig_count, NT_FONT_MAX_CURVES_PER_GLYPH);
    }

    /* Pass B: embolden + counter-preserving resolve per contour. */
    const uint8_t *rp = body;
    for (uint16_t ci = 0; ci < contour_count; ci++) {
        int32_t *pts_x = s_decode_pts_x;
        int32_t *pts_y = s_decode_pts_y;
        uint8_t *pts_on = s_decode_pts_on;
        uint16_t point_count = parse_contour_points(&rp, pts_x, pts_y, pts_on);

        double a0 = contour_signed_area(pts_x, pts_y, point_count);
        /* TT winding (builder/stbtt): outer negative area, hole positive. Bold (W>0) shrinks holes;
         * thin (W<0) shrinks outers (symmetry, not raster-validated). */
        bool is_shrinker = (weight > 0.0F) ? (a0 > 0.0) : (a0 < 0.0);
        float w_eff = weight;
        double base_inrad = 0.0;
        if (is_shrinker) {
            base_inrad = poly_inradius_pole(pts_x, pts_y, point_count, NULL, NULL);
            double rseal = counter_seal_radius(pts_x, pts_y, pts_on, point_count, a0, weight, base_inrad);
            float cap = 2.0F * (1.0F - NT_FONT_COUNTER_KEEP) * (float)rseal; /* keep >= KEEP of the narrowest opening; never seal */
            if (fabsf(weight) > cap) {
                w_eff = copysignf(cap, weight);
            }
        }
        uint16_t offn = offset_with_joins(pts_x, pts_y, pts_on, point_count, s_offset_x, s_offset_y, s_offset_on, w_eff, a0);
        double r_off = 0.5 * (double)fabsf(w_eff);
        resolve_and_emit(s_offset_x, s_offset_y, s_offset_on, offn, pts_x, pts_y, point_count, a0, is_shrinker, base_inrad, r_off, curves, &total_curves, max_curves);
    }
    return total_curves;
#else
    return total_curves;
#endif
}

/* Upload a glyph into row cache_idx of the curve texture and fill the entry. The row starts with one header
 * texel per band, (y_start, y_count, x_start, x_count) in texels/curves, then the band-sorted curves. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void upload_glyph(uint32_t font_id, uint16_t cache_idx, const NtFontGlyphEntry *glyph, const nt_curve_t *curves, uint16_t curve_count, int16_t key_offset) {
    float bbox_y0 = (float)glyph->bbox_y0;
    float bbox_y1 = (float)glyph->bbox_y1;
    float bbox_x0 = (float)glyph->bbox_x0;
    float bbox_x1 = (float)glyph->bbox_x1;

    // #region Precompute per-curve Y and X bounds
    static float curve_y_min[NT_FONT_MAX_CURVES_PER_GLYPH];
    static float curve_y_max[NT_FONT_MAX_CURVES_PER_GLYPH];
    static float curve_x_min[NT_FONT_MAX_CURVES_PER_GLYPH];
    static float curve_x_max[NT_FONT_MAX_CURVES_PER_GLYPH];
    float ext_x_min = bbox_x0;
    float ext_x_max = bbox_x1;
    float ext_y_min = bbox_y0;
    float ext_y_max = bbox_y1;
    for (uint16_t ci = 0; ci < curve_count; ci++) {
        float ay = curves[ci].p0y;
        float by = curves[ci].p1y;
        float cy = curves[ci].p2y;
        float loy = ay < by ? ay : by;
        float hiy = ay > by ? ay : by;
        curve_y_min[ci] = loy < cy ? loy : cy;
        curve_y_max[ci] = hiy > cy ? hiy : cy;

        float ax = curves[ci].p0x;
        float bx = curves[ci].p1x;
        float cx = curves[ci].p2x;
        float lox = ax < bx ? ax : bx;
        float hix = ax > bx ? ax : bx;
        curve_x_min[ci] = lox < cx ? lox : cx;
        curve_x_max[ci] = hix > cx ? hix : cx;

        ext_y_min = fminf(ext_y_min, curve_y_min[ci]);
        ext_y_max = fmaxf(ext_y_max, curve_y_max[ci]);
        ext_x_min = fminf(ext_x_min, curve_x_min[ci]);
        ext_x_max = fmaxf(ext_x_max, curve_x_max[ci]);
    }
    // #endregion

    // Offset variants grow past the packed bbox; widen bbox+bands so the emboldened edge isn't clipped (key_offset!=0 only keeps regular byte-identical).
    if (key_offset != 0) {
        bbox_x0 = floorf(ext_x_min);
        bbox_y0 = floorf(ext_y_min);
        bbox_x1 = ceilf(ext_x_max);
        bbox_y1 = ceilf(ext_y_max);
    }
    // #region Count Y-band and X-band curve pairs, dropping bands until the glyph fits its row
    /* More bands mean fewer curves per pixel and cost only texels of the already reserved row, so a glyph
     * starts at the maximum. max_curves() fit at one band, so the loop always ends. */
    uint8_t bands = NT_FONT_MAX_BANDS;
    float band_height;
    float band_width;
    float y_margin;
    float x_margin;
    uint16_t yband_counts[NT_FONT_MAX_BANDS];
    uint16_t xband_counts[NT_FONT_MAX_BANDS];
    uint32_t y_total;
    uint32_t x_total;
    uint32_t needed_texels;
    for (;;) {
        band_height = (bbox_y1 - bbox_y0) / (float)bands;
        band_width = (bbox_x1 > bbox_x0) ? (bbox_x1 - bbox_x0) / (float)bands : 0.0F;
        /* Include FP16 control rounding as well as shader band-boundary error. */
        y_margin = fmaxf(band_height * 0.01F, fmaxf(fabsf(ext_y_min), fabsf(ext_y_max)) / 2048.0F);
        x_margin = fmaxf(band_width * 0.01F, fmaxf(fabsf(ext_x_min), fabsf(ext_x_max)) / 2048.0F);
        memset(yband_counts, 0, sizeof yband_counts);
        memset(xband_counts, 0, sizeof xband_counts);
        for (uint16_t ci = 0; ci < curve_count; ci++) {
            for (uint8_t b = 0; b < bands; b++) {
                float ybot = bbox_y0 + ((float)b * band_height) - y_margin;
                float ytop = ybot + band_height + (y_margin * 2.0F);
                if (curve_y_max[ci] >= ybot && curve_y_min[ci] <= ytop) {
                    yband_counts[b]++;
                }
                if (band_width > 0.0F) {
                    float xleft = bbox_x0 + ((float)b * band_width) - x_margin;
                    float xright = xleft + band_width + (x_margin * 2.0F);
                    if (curve_x_max[ci] >= xleft && curve_x_min[ci] <= xright) {
                        xband_counts[b]++;
                    }
                }
            }
        }
        y_total = 0;
        x_total = 0;
        for (uint8_t b = 0; b < bands; b++) {
            y_total += yband_counts[b];
            x_total += xband_counts[b];
        }
        needed_texels = bands + ((y_total + x_total) * 2);
        if (needed_texels <= s_font.glyph_texels) {
            break;
        }
        NT_ASSERT(bands > 1 && "one band always fits max_curves()");
        bands = (uint8_t)(bands / 2);
    }
    if (bands != NT_FONT_MAX_BANDS) {
        NT_LOG_WARN_ONCE("font: U+%04X overflows glyph_texels %u at %u bands -- drawn with %u (slower shader)", glyph->codepoint, s_font.glyph_texels, NT_FONT_MAX_BANDS, bands);
    }
    // #endregion

    // #region Write Y-band curves to temp buffer (after the header, X data follows)
    uint16_t yband_offsets[NT_FONT_MAX_BANDS] = {0};

    uint32_t local_pos = bands; /* texel index in the row */
    /* Per-band curves sorted DESC by max-x (Y-bands) / max-y (X-bands): the shader stops at the first curve
     * more than half a pixel left of / below the sample. FP16 rounding is monotone, so the f32 order also holds for the uploaded values. */
    static uint16_t band_sorted[NT_FONT_MAX_CURVES_PER_GLYPH];
    for (uint8_t b = 0; b < bands; b++) {
        yband_offsets[b] = (uint16_t)local_pos;
        float ybot = bbox_y0 + ((float)b * band_height) - y_margin;
        float ytop = ybot + band_height + (y_margin * 2.0F);
        uint16_t band_n = 0;
        for (uint16_t ci = 0; ci < curve_count; ci++) {
            if (!(curve_y_max[ci] >= ybot && curve_y_min[ci] <= ytop)) {
                continue; /* the count's exact test (NaN included), so writes never pass needed_texels */
            }
            band_sorted[band_n++] = ci;
        }
        for (uint16_t i = 1; i < band_n; i++) {
            uint16_t key = band_sorted[i];
            float key_max = curve_x_max[key];
            int32_t j = (int32_t)i - 1;
            while (j >= 0 && curve_x_max[band_sorted[j]] < key_max) {
                band_sorted[j + 1] = band_sorted[j];
                j--;
            }
            band_sorted[j + 1] = key;
        }
        for (uint16_t i = 0; i < band_n; i++) {
            uint16_t ci = band_sorted[i];
            uint32_t t0 = local_pos * 4;
            uint32_t t1 = t0 + 4;
            s_curve_upload[t0 + 0] = nt_f32_to_f16(curves[ci].p0x);
            s_curve_upload[t0 + 1] = nt_f32_to_f16(curves[ci].p0y);
            s_curve_upload[t0 + 2] = nt_f32_to_f16(curves[ci].p1x);
            s_curve_upload[t0 + 3] = nt_f32_to_f16(curves[ci].p1y);
            s_curve_upload[t1 + 0] = nt_f32_to_f16(curves[ci].p2x);
            s_curve_upload[t1 + 1] = nt_f32_to_f16(curves[ci].p2y);
            s_curve_upload[t1 + 2] = 0;
            s_curve_upload[t1 + 3] = 0;
            local_pos += 2;
        }
    }
    // #endregion

    // #region Write X-band curves to temp buffer (after Y-band data)
    uint16_t xband_offsets[NT_FONT_MAX_BANDS] = {0};

    for (uint8_t b = 0; b < bands; b++) {
        xband_offsets[b] = (uint16_t)local_pos;
        if (band_width > 0.0F) {
            float xleft = bbox_x0 + ((float)b * band_width) - x_margin;
            float xright = xleft + band_width + (x_margin * 2.0F);
            uint16_t band_n = 0;
            for (uint16_t ci = 0; ci < curve_count; ci++) {
                if (!(curve_x_max[ci] >= xleft && curve_x_min[ci] <= xright)) {
                    continue;
                }
                band_sorted[band_n++] = ci;
            }
            for (uint16_t i = 1; i < band_n; i++) {
                uint16_t key = band_sorted[i];
                float key_max = curve_y_max[key];
                int32_t j = (int32_t)i - 1;
                while (j >= 0 && curve_y_max[band_sorted[j]] < key_max) {
                    band_sorted[j + 1] = band_sorted[j];
                    j--;
                }
                band_sorted[j + 1] = key;
            }
            for (uint16_t i = 0; i < band_n; i++) {
                uint16_t ci = band_sorted[i];
                uint32_t t0 = local_pos * 4;
                uint32_t t1 = t0 + 4;
                s_curve_upload[t0 + 0] = nt_f32_to_f16(curves[ci].p0x);
                s_curve_upload[t0 + 1] = nt_f32_to_f16(curves[ci].p0y);
                s_curve_upload[t0 + 2] = nt_f32_to_f16(curves[ci].p1x);
                s_curve_upload[t0 + 3] = nt_f32_to_f16(curves[ci].p1y);
                s_curve_upload[t1 + 0] = nt_f32_to_f16(curves[ci].p2x);
                s_curve_upload[t1 + 1] = nt_f32_to_f16(curves[ci].p2y);
                s_curve_upload[t1 + 2] = 0;
                s_curve_upload[t1 + 3] = 0;
                local_pos += 2;
            }
        }
    }
    // #endregion

    for (uint8_t b = 0; b < bands; b++) { /* fp16 holds these integers (<= 2048) exactly */
        s_curve_upload[(b * 4U) + 0] = nt_f32_to_f16((float)yband_offsets[b]);
        s_curve_upload[(b * 4U) + 1] = nt_f32_to_f16((float)yband_counts[b]);
        s_curve_upload[(b * 4U) + 2] = nt_f32_to_f16((float)xband_offsets[b]);
        s_curve_upload[(b * 4U) + 3] = nt_f32_to_f16((float)xband_counts[b]);
    }
    nt_gfx_update_texture(s_font.curve_texture, (nt_texture_rect_t){.y = cache_idx, .w = (uint16_t)needed_texels, .h = 1}, s_curve_upload);

    // #region Fill cache entry
    s_font.cache[cache_idx] = (nt_font_cache_slot_t){
        .font_id = font_id,
        .codepoint = glyph->codepoint,
        .lru_frame = frame_now(),
        .key_offset = key_offset,
        .entry = {.band_row = cache_idx,
                  .band_count = bands,
                  .advance = glyph->advance,
                  .bbox_x0 = clamp_i16(bbox_x0),
                  .bbox_y0 = clamp_i16(bbox_y0),
                  .bbox_x1 = clamp_i16(bbox_x1),
                  .bbox_y1 = clamp_i16(bbox_y1),
                  .kern_row = glyph->kern_row,
                  .kern_column = glyph->kern_column},
    };
    // #endregion
}

/* ---- Lifecycle ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_font_init(const nt_font_desc_t *desc) {
    NT_ASSERT(!s_font.initialized);
    NT_ASSERT(desc);
    NT_ASSERT(desc->max_fonts > 0);
    /* 2048 rows is the WebGL2 guaranteed MAX_TEXTURE_SIZE. */
    NT_ASSERT(desc->max_glyphs > 0 && desc->max_glyphs <= 2048 && "max_glyphs: 1..2048 texture rows");
    NT_ASSERT(desc->glyph_texels >= 5 && desc->glyph_texels <= NT_FONT_GLYPH_TEXELS && "glyph_texels: 5 (one curve)..2048");
    NT_ASSERT((desc->measure_cache_size & (desc->measure_cache_size - 1U)) == 0U && "measure_cache_size must be power-of-two");

    nt_pool_init(&s_font.pool, desc->max_fonts);
    s_font.slots = (nt_font_slot_t *)calloc((size_t)desc->max_fonts + 1, sizeof(nt_font_slot_t));
    NT_ASSERT(s_font.slots);

    s_font.max_glyphs = desc->max_glyphs;
    s_font.glyph_texels = desc->glyph_texels;
    s_font.cache = (nt_font_cache_slot_t *)calloc(desc->max_glyphs, sizeof(nt_font_cache_slot_t));
    NT_ASSERT(s_font.cache);
    s_font.hash_table_size = next_pot16((uint16_t)(desc->max_glyphs * 2)); /* load factor ≤ 0.5 */
    s_font.hash_table = (uint16_t *)calloc(s_font.hash_table_size, sizeof(uint16_t));
    NT_ASSERT(s_font.hash_table);

    if (desc->measure_cache_size != 0) {
        s_font.measure_cache_size = desc->measure_cache_size;
        s_font.measure_cache = (nt_font_measure_entry_t *)calloc(desc->measure_cache_size, sizeof(nt_font_measure_entry_t));
        NT_ASSERT(s_font.measure_cache);
    }

    s_font.initialized = true;
}

void nt_font_shutdown(void) {
    if (!s_font.initialized) {
        return;
    }
    for (uint32_t i = 1; i <= s_font.pool.capacity; i++) {
        free(s_font.slots[i].data); /* NULL for a free slot */
    }
    free(s_font.slots);
    free(s_font.cache);
    free(s_font.hash_table);
    free(s_font.measure_cache);
    nt_gfx_destroy_texture(s_font.curve_texture);
    nt_pool_shutdown(&s_font.pool);
    memset(&s_font, 0, sizeof(s_font));
}

void nt_font_step(void) {
    NT_ASSERT(s_font.initialized);
    /* Derived from the texture, not latched on context_restored, so a rebuild
     * that fails is retried by every later step until it succeeds. */
    if (g_nt_gfx.context_lost || nt_gfx_texture_ready(s_font.curve_texture)) {
        return;
    }
    nt_gfx_destroy_texture(s_font.curve_texture);
    s_font.curve_texture = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = s_font.glyph_texels,
        .height = s_font.max_glyphs,
        .format = NT_TEXTURE_FORMAT_RGBA16F,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .wrap_u = NT_WRAP_CLAMP_TO_EDGE,
        .wrap_v = NT_WRAP_CLAMP_TO_EDGE,
        .label = "font_curve",
    });
    /* The new texture is empty. No text of this frame is recorded yet, so no draw references a wiped slot. */
    memset(s_font.hash_table, 0, (size_t)s_font.hash_table_size * sizeof(uint16_t));
    s_font.fill = 0;
}

/* ---- Create / Destroy / Valid ---- */

nt_font_t nt_font_create(void) {
    NT_ASSERT(s_font.initialized);

    uint32_t id = nt_pool_alloc(&s_font.pool);
    NT_ASSERT(id != 0 && "font pool full -- increase max_fonts");

    nt_font_slot_t *slot = &s_font.slots[nt_pool_slot_index(id)];
    memset(slot, 0, sizeof(*slot));
    /* 0 is a legitimate glyph index, so absence needs its own value. */
    for (size_t i = 0; i < (sizeof(slot->ascii_glyph_idx) / sizeof(slot->ascii_glyph_idx[0])); i++) {
        slot->ascii_glyph_idx[i] = NT_FONT_ASCII_IDX_NONE;
    }
    return (nt_font_t){id};
}

/* Cached glyphs stay: their key holds the handle's generation, so they never match again and age out. */
void nt_font_destroy(nt_font_t font) {
    NT_ASSERT(s_font.initialized);
    if (!nt_pool_valid(&s_font.pool, font.id)) {
        return;
    }

    nt_font_slot_t *slot = get_slot(font);
    free(slot->data);
    memset(slot, 0, sizeof(*slot));
    nt_pool_free(&s_font.pool, font.id);
}

bool nt_font_valid(nt_font_t font) {
    if (!s_font.initialized) {
        return false;
    }
    return nt_pool_valid(&s_font.pool, font.id);
}

/* ---- Payload construction ---- */

/* Merges two sorted glyph tables into one owned payload. Outlines are copied unchanged. The kerning matrices
 * stay apart on the diagonal of the new one, so glyphs of different fills have no kerning. The rows and columns of `a`
 * keep their numbers: cached glyphs hold them. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static uint8_t *merge_payloads(const uint8_t *a, uint32_t a_size, const uint8_t *b, uint32_t b_size, uint32_t *out_size) {
    const NtFontAssetHeader *ha = (const NtFontAssetHeader *)a;
    const NtFontAssetHeader *hb = (const NtFontAssetHeader *)b;
    const NtFontGlyphEntry *ga = (const NtFontGlyphEntry *)(ha + 1);
    const NtFontGlyphEntry *gb = (const NtFontGlyphEntry *)(hb + 1);
    const uint32_t na = ha->glyph_count;
    const uint32_t nb = hb->glyph_count;
    NT_ASSERT(nb != 0 && na + nb <= UINT16_MAX && "glyph count is 16-bit");
    /* Overlap asserts before any allocation or publication. */
    uint32_t i = 0;
    uint32_t j = 0;
    while (i < na && j < nb) {
        NT_ASSERT(ga[i].codepoint != gb[j].codepoint && "font fill overlaps an existing codepoint");
        if (ga[i].codepoint < gb[j].codepoint) {
            i++;
        } else {
            j++;
        }
    }

    NtFontAssetHeader header = *ha;
    header.glyph_count = (uint16_t)(na + nb);
    header.kern_rows = (uint16_t)(ha->kern_rows + hb->kern_rows);
    header.kern_columns = (uint16_t)(ha->kern_columns + hb->kern_columns);
    const uint32_t a_outlines = (uint32_t)outlines_offset(ha);
    const uint32_t b_outlines = (uint32_t)outlines_offset(hb);
    const uint32_t a_target = (uint32_t)outlines_offset(&header);
    const uint32_t b_target = a_target + (a_size - a_outlines);
    *out_size = b_target + (b_size - b_outlines);
    uint8_t *out = calloc(1, *out_size);
    NT_ASSERT(out != NULL);
    memcpy(out, &header, sizeof(header));
    memcpy(out + a_target, a + a_outlines, a_size - a_outlines);
    memcpy(out + b_target, b + b_outlines, b_size - b_outlines);

    NtFontGlyphEntry *g = (NtFontGlyphEntry *)(out + sizeof(header));
    i = 0;
    j = 0;
    for (uint32_t k = 0; k < na + nb; k++) {
        if (j == nb || (i < na && ga[i].codepoint < gb[j].codepoint)) {
            g[k] = ga[i++];
            g[k].data_offset += a_target - a_outlines;
        } else {
            g[k] = gb[j++];
            g[k].data_offset += b_target - b_outlines;
            g[k].kern_row = (uint16_t)(g[k].kern_row != 0 ? g[k].kern_row + ha->kern_rows : 0);
            g[k].kern_column = (uint16_t)(g[k].kern_column != 0 ? g[k].kern_column + ha->kern_columns : 0);
        }
    }

    int16_t *row = (int16_t *)(g + na + nb);
    for (uint32_t r = 0; r < ha->kern_rows; r++, row += header.kern_columns) {
        memcpy(row, kern_matrix(ha) + ((size_t)r * ha->kern_columns), ha->kern_columns * sizeof(int16_t));
    }
    for (uint32_t r = 0; r < hb->kern_rows; r++, row += header.kern_columns) {
        memcpy(row + ha->kern_columns, kern_matrix(hb) + ((size_t)r * hb->kern_columns), hb->kern_columns * sizeof(int16_t));
    }
    return out;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_font_fill(nt_font_t font, const uint8_t *data, uint32_t size) {
    NT_ASSERT(s_font.initialized && nt_pool_valid(&s_font.pool, font.id));
    NT_ASSERT(data != NULL && size >= sizeof(NtFontAssetHeader));
    const NtFontAssetHeader *hdr = (const NtFontAssetHeader *)data;
    NT_ASSERT(hdr->magic == NT_FONT_MAGIC && hdr->version == NT_FONT_VERSION);
    const uint64_t outlines = outlines_offset(hdr);
    NT_ASSERT(outlines <= size && "glyph table or kerning outside the payload");
    nt_font_slot_t *slot = get_slot(font);
    NT_ASSERT(slot->data == NULL ||
              (slot->metrics.units_per_em == hdr->units_per_em && slot->metrics.ascent == hdr->ascent && slot->metrics.descent == hdr->descent && slot->metrics.line_gap == hdr->line_gap));
    const NtFontGlyphEntry *glyphs = (const NtFontGlyphEntry *)(data + sizeof(*hdr));
    uint32_t densest = 0;
    for (uint32_t gi = 0; gi < hdr->glyph_count; gi++) {
        densest = glyphs[gi].curve_count > glyphs[densest].curve_count ? gi : densest;
        NT_ASSERT(glyphs[gi].data_offset >= outlines && glyphs[gi].data_offset <= size && "outline outside the payload");
        NT_ASSERT(glyphs[gi].kern_row <= hdr->kern_rows && glyphs[gi].kern_column <= hdr->kern_columns && "glyph kerning outside the matrix");
    }
    if (hdr->glyph_count > 0 && glyphs[densest].curve_count > max_curves()) {
        NT_LOG_ERROR("font: U+%04X has %u curves and needs glyph_texels >= %u, nt_font_init got %u", glyphs[densest].codepoint, glyphs[densest].curve_count, (glyphs[densest].curve_count * 4U) + 1U,
                     s_font.glyph_texels);
        NT_ASSERT(false && "font glyph does not fit glyph_texels");
    }

    const bool first = slot->data == NULL;
    if (!first && hdr->glyph_count == 0) {
        return; /* adds no glyphs: content, measurements and epoch stay */
    }
    uint8_t *owned = NULL;
    uint32_t owned_size = size;
    if (first) {
        owned = malloc(size);
        NT_ASSERT(owned);
        memcpy(owned, data, size);
    } else {
        owned = merge_payloads(slot->data, slot->data_size, data, size, &owned_size);
        free(slot->data);
    }
    slot->data = owned;
    slot->data_size = owned_size;
    s_font_epoch++;
    if (first) {
        slot->metrics = (nt_font_metrics_t){.ascent = hdr->ascent,
                                            .descent = hdr->descent,
                                            .line_gap = hdr->line_gap,
                                            .units_per_em = hdr->units_per_em,
                                            .line_height = (int16_t)(hdr->ascent - hdr->descent + hdr->line_gap),
                                            .underline_position = hdr->underline_position,
                                            .underline_thickness = hdr->underline_thickness,
                                            .strikeout_position = hdr->strikeout_position,
                                            .strikeout_size = hdr->strikeout_size};
        /* band_count 0: the text shader fills the quad. */
        const int16_t width = (int16_t)(hdr->units_per_em / 2);
        slot->tofu = (nt_glyph_cache_entry_t){.advance = width, .bbox_y0 = hdr->descent, .bbox_x1 = width, .bbox_y1 = hdr->ascent};
    }
    /* The table is sorted, so ASCII glyphs are its prefix. */
    const NtFontGlyphEntry *merged = (const NtFontGlyphEntry *)(slot->data + sizeof(NtFontAssetHeader));
    const uint32_t merged_count = ((const NtFontAssetHeader *)slot->data)->glyph_count;
    for (uint32_t gi = 0; gi < merged_count && merged[gi].codepoint < 128U; gi++) {
        slot->ascii_glyph_idx[merged[gi].codepoint] = (uint16_t)gi;
    }
    if (s_font.measure_cache != NULL) {
        memset(s_font.measure_cache, 0, (size_t)s_font.measure_cache_size * sizeof(nt_font_measure_entry_t));
    }
}

uint32_t nt_font_content_epoch(void) { return s_font_epoch; }

/* ---- Query ---- */

nt_font_metrics_t nt_font_get_metrics(nt_font_t font) {
    NT_ASSERT(s_font.initialized);
    NT_ASSERT(nt_pool_valid(&s_font.pool, font.id));
    nt_font_slot_t *slot = get_slot(font);
    return slot->metrics;
}

/* ---- Glyph lookup ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
const nt_glyph_cache_entry_t *nt_font_lookup_glyph(nt_font_t font, uint32_t codepoint, int16_t key_offset) {
#if !NT_FONT_EMBOLDEN_ENABLED
    NT_ASSERT(key_offset == 0);
#endif

    // #region Cache hit check (hash table)
    nt_font_cache_slot_t *hit = hash_lookup(font.id, codepoint, key_offset);
    if (hit) {
        hit->lru_frame = frame_now();
        return &hit->entry;
    }
    // #endregion

    // #region Cache miss -- find glyph in the payload
    NT_ASSERT(nt_pool_valid(&s_font.pool, font.id));
    const nt_font_slot_t *slot = get_slot(font);
    const NtFontGlyphEntry *glyph_entry = lookup_glyph_entry_in_slot(slot, codepoint);
    if (glyph_entry == NULL) {
        return &slot->tofu;
    }
    // #endregion

    // #region Decode contour data
    uint16_t cache_idx = take_slot();
    if (cache_idx == UINT16_MAX) {
        NT_LOG_WARN_ONCE("font: all %u glyph slots are in use this frame, new glyphs render as tofu -- raise max_glyphs", s_font.max_glyphs);
        return &slot->tofu;
    }

    const uint8_t *contour_data = slot->data + glyph_entry->data_offset;

    uint16_t curve_count = 0;
    if (glyph_entry->curve_count > 0) {
        /* Decode weight = the SAME (already quantized+saturated) key_offset the slot is keyed
         * by, so the cached geometry and the cache key can never disagree. */
        curve_count = decode_contours(contour_data, s_decode_curves, max_curves(), (float)key_offset);
        if (s_decode_truncated && key_offset != 0) {
            /* A cut outline leaks fill; the regular outline fits, nt_font_fill checked it. */
            NT_LOG_WARN_ONCE("font: U+%04X at weight %d outgrows the %u curves of glyph_texels %u -- drawn at regular weight", codepoint, key_offset, max_curves(), s_font.glyph_texels);
            curve_count = decode_contours(contour_data, s_decode_curves, max_curves(), 0.0F);
        }
        NT_ASSERT(!s_decode_truncated && "outline has more curves than its glyph entry");
    }
    // #endregion

    upload_glyph(font.id, cache_idx, glyph_entry, s_decode_curves, curve_count, key_offset);
    hash_insert(cache_idx);
    return &s_font.cache[cache_idx].entry;
}

int16_t nt_font_quantize_weight(float weight_units) {
    if (!isfinite(weight_units)) {
        return 0;
    }
    /* Clamp to the int16 range BEFORE lrintf: on 32-bit long (wasm/Win32) lrintf of a value past
     * LONG_MAX is UB, and set_weight is unclamped, so an absurd weight could reach it pre-saturation. */
    if (weight_units > 32767.0F) {
        weight_units = 32767.0F;
    } else if (weight_units < -32768.0F) {
        weight_units = -32768.0F;
    }
    /* Round to the quant step (nearby weights share a slot), then saturate to int16
     * so an absurd weight can never wrap to a colliding bucket. */
    long steps = lrintf(weight_units / (float)NT_FONT_WEIGHT_QUANT_STEP);
    long q = steps * NT_FONT_WEIGHT_QUANT_STEP;
    if (q > 32767L) {
        return 32767;
    }
    if (q < -32768L) {
        return -32768;
    }
    return (int16_t)q;
}

/* ---- GPU texture access ---- */

nt_texture_t nt_font_get_curve_texture(void) { return s_font.curve_texture; }

// #region Metrics-only lookup (pure CPU, no GPU, no cache)
nt_glyph_metrics_t nt_font_lookup_metrics(nt_font_t font, uint32_t codepoint) {
    NT_ASSERT(s_font.initialized);
    NT_ASSERT(nt_pool_valid(&s_font.pool, font.id));

    nt_font_slot_t *slot = get_slot(font);

    const NtFontGlyphEntry *entry = lookup_glyph_entry_in_slot(slot, codepoint);

    if (entry != NULL) {
        return (nt_glyph_metrics_t){
            .advance = entry->advance,
            .bbox_x0 = entry->bbox_x0,
            .bbox_y0 = entry->bbox_y0,
            .bbox_x1 = entry->bbox_x1,
            .bbox_y1 = entry->bbox_y1,
            .found = true,
        };
    }

    return (nt_glyph_metrics_t){
        .advance = slot->tofu.advance,
        .bbox_x0 = slot->tofu.bbox_x0,
        .bbox_y0 = slot->tofu.bbox_y0,
        .bbox_x1 = slot->tofu.bbox_x1,
        .bbox_y1 = slot->tofu.bbox_y1,
        .found = false,
    };
}
// #endregion

// #region Measurement (pure CPU, no GPU calls)

/* Bit-cast a float size to uint32_t for exact cache-key comparison.
 * float→uint32 round-trip is loss-free (same 4 bytes); memcpy avoids UB
 * from a direct pointer cast (strict-aliasing rule). */
static inline uint32_t measure_size_bits(float size) {
    uint32_t bits;
    memcpy(&bits, &size, sizeof(bits));
    return bits;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_text_size_t nt_font_measure_n(nt_font_t font, const char *utf8, size_t len, float size, float letter_tracking) {
    nt_text_size_t result = {0.0F, 0.0F};

    /* Edge cases. NULL utf8 with len > 0 is treated as empty input
     * defensively — this function sits at a Clay-callback boundary (system
     * edge per AGENTS.md "validate at boundaries"), and silently returning
     * {0,0} is safer than crashing the UI declaration phase on a malformed
     * Clay_StringSlice. */
    if (len == 0U || utf8 == NULL) {
        return result;
    }
    if (!nt_pool_valid(&s_font.pool, font.id)) {
        return result;
    }

    nt_font_slot_t *slot = get_slot(font);
    if (slot->data == NULL) {
        return result; /* font not yet resolved */
    }

    /* The key does not hold the tracking, so tracked text is always measured. */
    const bool cache_enabled = s_font.measure_cache != NULL && letter_tracking == 0.0F;
    nt_font_measure_entry_t *cached = NULL;
    nt_font_measure_entry_t key = {0};
    if (cache_enabled) {
        key = (nt_font_measure_entry_t){.text_hash = nt_hash64((const void *)utf8, (uint32_t)len).value, .font_id = font.id, .size_bits = measure_size_bits(size)};
        /* Whole sizes differ only in high float bits, so those go down before the multiply and after it. */
        uint32_t h = (uint32_t)key.text_hash ^ (key.font_id * 0x85EBCA6BU) ^ ((key.size_bits ^ (key.size_bits >> 16)) * 0x9E3779B1U);
        h ^= h >> 16;
        cached = &s_font.measure_cache[h & (s_font.measure_cache_size - 1U)];
        if (cached->text_hash == key.text_hash && cached->font_id == key.font_id && cached->size_bits == key.size_bits) {
#ifdef NT_TEST_ACCESS
            s_font.test_measure_cache_hits++;
#endif
            return cached->value;
        }
#ifdef NT_TEST_ACCESS
        s_font.test_measure_cache_misses++;
#endif
    }

    /* Cache miss — run full UTF-8 measurement, length-bounded. */
    const float scale = size / (float)slot->metrics.units_per_em;
    const float tofu_advance_px = (float)slot->tofu.advance * scale;
    const float tofu_min_y_px = (float)slot->tofu.bbox_y0 * scale;
    const float tofu_max_y_px = (float)slot->tofu.bbox_y1 * scale;

    uint32_t state = NT_UTF8_ACCEPT;
    uint32_t codepoint = 0;
    uint16_t prev_row = 0;
    float pen_x = 0.0F;
    float min_y = 0.0F;
    float max_y = 0.0F;
    bool had_glyph = false;

    const uint8_t *p = (const uint8_t *)utf8;
    const uint8_t *end = p + len;

    for (; p < end; p++) {
        if (nt_utf8_decode(&state, &codepoint, *p) != NT_UTF8_ACCEPT) {
            if (state == NT_UTF8_REJECT) {
                state = NT_UTF8_ACCEPT; /* recover: skip bad byte, continue parsing */
            }
            continue;
        }

        /* As in the text renderer, \r has no width and ends the kerning, and the next glyph still gets its tracking.
         * Clay splits on \n, so a slice may carry the \r of a CRLF. */
        if (codepoint == '\r') {
            prev_row = 0;
            continue;
        }

        if (had_glyph) {
            pen_x += letter_tracking;
        }

        const NtFontGlyphEntry *g = lookup_glyph_entry_in_slot(slot, codepoint);
        if (g != NULL) {
            pen_x += (float)nt_font_get_kern(font, prev_row, g->kern_column) * scale;
            prev_row = g->kern_row;
            const float gy0 = (float)g->bbox_y0 * scale;
            const float gy1 = (float)g->bbox_y1 * scale;
            if (gy0 < min_y) {
                min_y = gy0;
            }
            if (gy1 > max_y) {
                max_y = gy1;
            }
            pen_x += (float)g->advance * scale;
        } else {
            if (tofu_min_y_px < min_y) {
                min_y = tofu_min_y_px;
            }
            if (tofu_max_y_px > max_y) {
                max_y = tofu_max_y_px;
            }
            pen_x += tofu_advance_px;
            prev_row = 0;
        }

        had_glyph = true;
    }

    result.width = pen_x;
    result.height = max_y - min_y;
    if (result.height < size) {
        result.height = size; /* Minimum height = requested size */
    }

    if (cached != NULL) {
        key.value = result;
        *cached = key;
    }

    return result;
}

/* Wrapper — NUL-terminated convenience. */
nt_text_size_t nt_font_measure(nt_font_t font, const char *utf8, float size, float letter_tracking) { return nt_font_measure_n(font, utf8, utf8 ? strlen(utf8) : 0U, size, letter_tracking); }
// #endregion

/* ---- Test access ---- */

#ifdef NT_TEST_ACCESS

uint32_t nt_font_test_measure_cache_hits(void) { return s_font.test_measure_cache_hits; }

uint32_t nt_font_test_measure_cache_misses(void) { return s_font.test_measure_cache_misses; }

void nt_font_test_reset_measure_counters(void) {
    s_font.test_measure_cache_hits = 0U;
    s_font.test_measure_cache_misses = 0U;
}

#if NT_FONT_EMBOLDEN_ENABLED
uint16_t nt_font_test_offset_ring(const int32_t *sx, const int32_t *sy, const uint8_t *son, uint16_t n, float weight, int32_t *dx, int32_t *dy, uint8_t *don) {
    double a0 = contour_signed_area(sx, sy, n);
    return offset_with_joins(sx, sy, son, n, dx, dy, don, weight, a0);
}

bool nt_font_test_contour_self_intersects(const int32_t *x, const int32_t *y, uint16_t n) { return ring_self_intersects(x, y, n); }

bool nt_font_test_grower_loop_kept(const float *orig_curves, uint16_t orig_n, const int32_t *loop_x, const int32_t *loop_y, uint16_t loop_n, double r_off) {
    double cx = 0.0;
    double cy = 0.0;
    if (poly_inradius_pole(loop_x, loop_y, loop_n, &cx, &cy) <= 0.0) {
        return false; /* no interior pole → dropped (mirrors resolve_and_emit) */
    }
    const nt_curve_t *cv = (const nt_curve_t *)orig_curves; /* [p0x..p2y] == nt_curve_t layout */
    bool in_dilation = orig_glyph_inside(cx, cy, cv, orig_n) || (orig_glyph_dist(cx, cy, cv, orig_n) <= r_off);
    return !in_dilation;
}

#endif
uint16_t nt_font_test_decode_contours(const uint8_t *contour_data, float weight, float *out_curves, uint16_t max_curves) {
    uint16_t count = decode_contours(contour_data, s_decode_curves, NT_FONT_MAX_CURVES_PER_GLYPH, weight);
    if (count > max_curves) {
        count = max_curves;
    }
    for (uint16_t i = 0; i < count; i++) {
        float *o = out_curves + ((size_t)i * 6);
        o[0] = s_decode_curves[i].p0x;
        o[1] = s_decode_curves[i].p0y;
        o[2] = s_decode_curves[i].p1x;
        o[3] = s_decode_curves[i].p1y;
        o[4] = s_decode_curves[i].p2x;
        o[5] = s_decode_curves[i].p2y;
    }
    return count;
}
#endif
