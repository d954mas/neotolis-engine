/* clang-format off */
#include "nt_builder_internal.h"
#include "nt_font_format.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "stb_truetype.h"
/* clang-format on */

#include <string.h>

/* --- Font processing: TTF -> NT_ASSET_FONT binary --- */

/* Format limit: uint16 glyph_count = 65535 max codepoints */
#define NT_FONT_MAX_CODEPOINTS UINT16_MAX

/* --- UTF-8 decoder (builder-only, clarity over speed) --- */

/* Check continuation byte: must be 10xxxxxx */
#define UTF8_CONT(b) (((b) & 0xC0) == 0x80)

/* cp came from utf8_decode, so it is a valid scalar value; out holds up to 4 bytes + NUL. */
static void utf8_encode(uint32_t cp, char out[5]) {
    if (cp < 0x80U) {
        out[0] = (char)cp;
        out[1] = '\0';
    } else if (cp < 0x800U) {
        out[0] = (char)(0xC0U | (cp >> 6U));
        out[1] = (char)(0x80U | (cp & 0x3FU));
        out[2] = '\0';
    } else if (cp < 0x10000U) {
        out[0] = (char)(0xE0U | (cp >> 12U));
        out[1] = (char)(0x80U | ((cp >> 6U) & 0x3FU));
        out[2] = (char)(0x80U | (cp & 0x3FU));
        out[3] = '\0';
    } else {
        out[0] = (char)(0xF0U | (cp >> 18U));
        out[1] = (char)(0x80U | ((cp >> 12U) & 0x3FU));
        out[2] = (char)(0x80U | ((cp >> 6U) & 0x3FU));
        out[3] = (char)(0x80U | (cp & 0x3FU));
        out[4] = '\0';
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static uint32_t utf8_decode(const uint8_t **p) {
    uint32_t c = **p;
    if (c < 0x80) {
        (*p)++;
        return c;
    }
    if ((c & 0xE0) == 0xC0) {
        NT_BUILD_ASSERT((*p)[1] != 0 && UTF8_CONT((*p)[1]) && "malformed/truncated UTF-8 (2-byte)");
        uint32_t cp = (c & 0x1FU) << 6U;
        cp |= (uint32_t)(*++(*p)) & 0x3FU;
        (*p)++;
        return cp;
    }
    if ((c & 0xF0) == 0xE0) {
        /* Check each byte sequentially — each assert proves the next access is safe */
        NT_BUILD_ASSERT((*p)[1] != 0 && "truncated UTF-8 (3-byte): missing byte 2");
        NT_BUILD_ASSERT((*p)[2] != 0 && "truncated UTF-8 (3-byte): missing byte 3");
        NT_BUILD_ASSERT(UTF8_CONT((*p)[1]) && UTF8_CONT((*p)[2]) && "malformed UTF-8 (3-byte)");
        uint32_t cp = (c & 0x0FU) << 12U;
        cp |= ((uint32_t)(*++(*p)) & 0x3FU) << 6U;
        cp |= (uint32_t)(*++(*p)) & 0x3FU;
        (*p)++;
        return cp;
    }
    if ((c & 0xF8) == 0xF0) {
        NT_BUILD_ASSERT((*p)[1] != 0 && "truncated UTF-8 (4-byte): missing byte 2");
        NT_BUILD_ASSERT((*p)[2] != 0 && "truncated UTF-8 (4-byte): missing byte 3");
        NT_BUILD_ASSERT((*p)[3] != 0 && "truncated UTF-8 (4-byte): missing byte 4");
        NT_BUILD_ASSERT(UTF8_CONT((*p)[1]) && UTF8_CONT((*p)[2]) && UTF8_CONT((*p)[3]) && "malformed UTF-8 (4-byte)");
        uint32_t cp = (c & 0x07U) << 18U;
        cp |= ((uint32_t)(*++(*p)) & 0x3FU) << 12U;
        cp |= ((uint32_t)(*++(*p)) & 0x3FU) << 6U;
        cp |= (uint32_t)(*++(*p)) & 0x3FU;
        (*p)++;
        return cp;
    }
    (*p)++;
    return 0xFFFD; /* replacement character */
}

/* --- Charset parser: UTF-8 string -> sorted unique codepoints --- */

static int codepoint_compare(const void *a, const void *b) {
    uint32_t ca = *(const uint32_t *)a;
    uint32_t cb = *(const uint32_t *)b;
    if (ca < cb) {
        return -1;
    }
    if (ca > cb) {
        return 1;
    }
    return 0;
}

static uint32_t parse_charset(const char *charset_utf8, uint32_t *out_codepoints, uint32_t max_codepoints) {
    const uint8_t *p = (const uint8_t *)charset_utf8;
    uint32_t count = 0;

    while (*p != '\0') {
        uint32_t cp = utf8_decode(&p);
        if (cp == 0) {
            continue; /* skip null codepoint */
        }
        NT_BUILD_ASSERT(count < max_codepoints && "charset exceeds max codepoints");
        out_codepoints[count++] = cp;
    }

    /* Sort */
    if (count > 1) {
        qsort(out_codepoints, count, sizeof(uint32_t), codepoint_compare);
    }

    /* Remove duplicates in-place */
    if (count > 1) {
        uint32_t unique = 1;
        for (uint32_t i = 1; i < count; i++) {
            if (out_codepoints[i] != out_codepoints[i - 1]) {
                out_codepoints[unique++] = out_codepoints[i];
            }
        }
        count = unique;
    }

    return count;
}

/* --- Big-endian readers of font tables --- */

static uint16_t rd_u16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static int16_t rd_s16(const uint8_t *p) { return (int16_t)rd_u16(p); }
static uint32_t rd_u32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

/* --- Kerning: GPOS, or the kern table --- */

/* Get glyph class from ClassDef table (same logic as stbtt__GetGlyphClass) */
static int gpos_get_class(const uint8_t *class_def, uint16_t glyph_id) {
    uint16_t fmt = rd_u16(class_def);
    if (fmt == 1) {
        uint16_t start = rd_u16(class_def + 2);
        uint16_t count = rd_u16(class_def + 4);
        if (glyph_id >= start && glyph_id < start + count) {
            return rd_u16(class_def + 6 + ((size_t)(glyph_id - start) * 2));
        }
        return 0;
    }
    if (fmt == 2) {
        uint16_t range_count = rd_u16(class_def + 2);
        const uint8_t *ranges = class_def + 4;
        /* Binary search over class ranges */
        int lo = 0;
        int hi = range_count - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            const uint8_t *r = ranges + ((size_t)mid * 6);
            uint16_t range_start = rd_u16(r);
            uint16_t range_end = rd_u16(r + 2);
            if (glyph_id < range_start) {
                hi = mid - 1;
            } else if (glyph_id > range_end) {
                lo = mid + 1;
            } else {
                return rd_u16(r + 4);
            }
        }
        return 0;
    }
    return 0;
}

/* Check if glyph_id is in Coverage table. Returns coverage index or -1. */
static int gpos_coverage_index(const uint8_t *cov, uint16_t glyph_id) {
    uint16_t fmt = rd_u16(cov);
    if (fmt == 1) {
        uint16_t count = rd_u16(cov + 2);
        /* Binary search */
        int lo = 0;
        int hi = count - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            uint16_t g = rd_u16(cov + 4 + ((size_t)mid * 2));
            if (glyph_id < g) {
                hi = mid - 1;
            } else if (glyph_id > g) {
                lo = mid + 1;
            } else {
                return mid;
            }
        }
        return -1;
    }
    if (fmt == 2) {
        uint16_t range_count = rd_u16(cov + 2);
        int lo = 0;
        int hi = range_count - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            const uint8_t *r = cov + 4 + ((size_t)mid * 6);
            uint16_t range_start = rd_u16(r);
            uint16_t range_end = rd_u16(r + 2);
            if (glyph_id < range_start) {
                hi = mid - 1;
            } else if (glyph_id > range_end) {
                lo = mid + 1;
            } else {
                return rd_u16(r + 4) + (glyph_id - range_start);
            }
        }
        return -1;
    }
    return -1;
}

/* Kerning after one left glyph: value[i] belongs to the codepoint i of the charset. Codepoints may share a glyph. */
typedef struct {
    const int *glyph_ids;
    uint32_t count;
    int32_t *value;
    int32_t *script_value;
    bool *decided;
} KernRow;

/* Finds `right` in records sorted by their first field, the right glyph. Returns what follows it, or NULL. */
static const uint8_t *find_pair_value(const uint8_t *records, uint32_t count, uint32_t stride, uint16_t right) {
    uint32_t lo = 0;
    uint32_t hi = count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        const uint8_t *record = records + ((size_t)mid * stride);
        uint16_t glyph = rd_u16(record);
        if (glyph == right) {
            return record + 2;
        }
        if (glyph < right) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

/* A value record holds one 16-bit field per format bit. */
static uint32_t gpos_value_size(uint32_t format) {
    uint32_t size = 0;
    for (; format != 0; format >>= 1U) {
        size += (format & 1U) * 2U;
    }
    return size;
}

/* Adds one PairPos subtable to script_value. The first subtable of a lookup that has the pair decides it, also with 0. */
static void kern_add_subtable(const uint8_t *table, uint16_t left, KernRow *row) {
    int coverage = gpos_coverage_index(table + rd_u16(table + 2), left);
    if (coverage < 0) {
        return;
    }
    const uint16_t format1 = rd_u16(table + 4);
    const uint32_t stride = gpos_value_size(format1) + gpos_value_size(rd_u16(table + 6));
    const uint32_t advance_offset = gpos_value_size(format1 & 0x3U); /* X and Y placement come first */
    const bool has_advance = (format1 & 0x4U) != 0;
    const bool by_class = rd_u16(table) == 2;

    const uint8_t *pair_set = NULL;
    const uint8_t *class_def2 = NULL;
    const uint8_t *class_values = NULL;
    int class2_count = 0;
    if (by_class) {
        const int class1 = gpos_get_class(table + rd_u16(table + 8), left);
        if (class1 >= rd_u16(table + 12)) {
            return;
        }
        class_def2 = table + rd_u16(table + 10);
        class2_count = rd_u16(table + 14);
        class_values = table + 16 + ((size_t)class1 * (size_t)class2_count * stride);
    } else {
        pair_set = table + rd_u16(table + 10 + ((size_t)coverage * 2));
    }

    for (uint32_t i = 0; i < row->count; i++) {
        if (row->decided[i]) {
            continue;
        }
        const uint16_t right = (uint16_t)row->glyph_ids[i];
        const uint8_t *value = NULL;
        if (by_class) {
            const int class2 = gpos_get_class(class_def2, right);
            value = class2 < class2_count ? class_values + ((size_t)class2 * stride) : NULL;
        } else {
            value = find_pair_value(pair_set + 2, rd_u16(pair_set), 2 + stride, right);
        }
        if (value) {
            row->decided[i] = true;
            row->script_value[i] += has_advance ? rd_s16(value + advance_offset) : 0;
        }
    }
}

static void kern_add_lookup(const uint8_t *lookup, uint16_t left, KernRow *row) {
    memset(row->decided, 0, row->count * sizeof(bool));
    const uint16_t subtable_count = rd_u16(lookup + 4);
    for (uint16_t i = 0; i < subtable_count; i++) {
        uint16_t type = rd_u16(lookup);
        const uint8_t *table = lookup + rd_u16(lookup + 6 + ((size_t)i * 2));
        if (type == 9) { /* Extension: the real type and a 32-bit offset */
            type = rd_u16(table + 2);
            table += rd_u32(table + 4);
        }
        if (type == 2) {
            kern_add_subtable(table, left, row);
        }
    }
}

/* Whether a 'kern' feature of the language names the lookup. */
static bool language_kerns_with(const uint8_t *feature_list, const uint8_t *language, uint16_t lookup) {
    for (uint16_t f = 0; f < rd_u16(language + 4); f++) {
        const uint8_t *record = feature_list + 2 + ((size_t)rd_u16(language + 6 + ((size_t)f * 2)) * 6);
        if (memcmp(record, "kern", 4) != 0) {
            continue;
        }
        const uint8_t *feature = feature_list + rd_u16(record + 4);
        for (uint16_t i = 0; i < rd_u16(feature + 2); i++) {
            if (rd_u16(feature + 4 + ((size_t)i * 2)) == lookup) {
                return true;
            }
        }
    }
    return false;
}

/* Fills the row from the 'kern' feature of each script's default language. Returns false if there is none.
 * Lookups of a script add up. Scripts do not: fonts repeat the punctuation pairs in each, so the first
 * script with a value gives the pair. */
static bool kern_row_from_gpos(const uint8_t *gpos, uint16_t left, KernRow *row) {
    const uint8_t *script_list = gpos + rd_u16(gpos + 4);
    const uint8_t *feature_list = gpos + rd_u16(gpos + 6);
    const uint8_t *lookup_list = gpos + rd_u16(gpos + 8);
    bool found = false;
    for (uint16_t s = 0; s < rd_u16(script_list); s++) {
        const uint8_t *script = script_list + rd_u16(script_list + 2 + ((size_t)s * 6) + 4);
        if (rd_u16(script) == 0) {
            continue; /* no default language */
        }
        const uint8_t *language = script + rd_u16(script);
        memset(row->script_value, 0, row->count * sizeof(int32_t));
        for (uint16_t l = 0; l < rd_u16(lookup_list); l++) {
            if (language_kerns_with(feature_list, language, l)) {
                found = true;
                kern_add_lookup(lookup_list + rd_u16(lookup_list + 2 + ((size_t)l * 2)), left, row);
            }
        }
        for (uint32_t i = 0; i < row->count; i++) {
            if (row->value[i] == 0) {
                row->value[i] = row->script_value[i];
            }
        }
    }
    return found;
}

/* Adds a format 0 subtable of a 'kern' table: pairs sorted by the left glyph, then by the right one. */
static void kern_add_pair_list(const uint8_t *list, uint16_t left, KernRow *row) {
    const uint8_t *pairs = list + 8; /* left, right, value */
    const uint32_t pair_count = rd_u16(list);
    uint32_t first = 0;
    while (first < pair_count && rd_u16(pairs + ((size_t)first * 6)) != left) {
        first++;
    }
    uint32_t end = first;
    while (end < pair_count && rd_u16(pairs + ((size_t)end * 6)) == left) {
        end++;
    }
    for (uint32_t i = 0; i < row->count && first < end; i++) {
        const uint8_t *value = find_pair_value(pairs + ((size_t)first * 6) + 2, end - first, 6, (uint16_t)row->glyph_ids[i]);
        row->value[i] += value ? rd_s16(value) : 0;
    }
}

/* Fills the row from a 'kern' table with the OpenType or the Apple 1.0 header. Its subtables add up. */
static void kern_row_from_kern_table(const uint8_t *kern, uint16_t left, KernRow *row) {
    const bool apple = rd_u16(kern) == 1;
    const uint32_t subtable_count = apple ? rd_u32(kern + 4) : rd_u16(kern + 2);
    size_t offset = apple ? 8 : 4;
    for (uint32_t s = 0; s < subtable_count; s++) {
        const uint8_t *subtable = kern + offset;
        /* Horizontal format 0 and no other flag: bit 0 says horizontal in OpenType, all bits clear in Apple. */
        if (rd_u16(subtable + 4) == (apple ? 0 : 1)) {
            kern_add_pair_list(subtable + (apple ? 8 : 6), left, row);
        }
        offset += apple ? rd_u32(subtable) : rd_u16(subtable + 2);
    }
}

/* --- Point-based contour encoding (implicit midpoints, like TrueType) --- */

/* Variable-length delta size: 1 byte if fits in [-127,127], else 3 bytes (sentinel + int16) */
static inline uint32_t varlen_size(int delta) { return (delta >= -127 && delta <= 127) ? 1 : 3; }

static inline void write_varlen_delta(uint8_t **wp, int delta) {
    NT_BUILD_ASSERT(abs(delta) <= INT16_MAX && "delta overflow");
    if (delta >= -127 && delta <= 127) {
        **wp = (uint8_t)(int8_t)delta;
        (*wp)++;
    } else {
        **wp = NT_FONT_DELTA_SENTINEL;
        (*wp)++;
        int16_t val = (int16_t)delta;
        memcpy(*wp, &val, 2);
        (*wp) += 2;
    }
}

// #region UPM normalize
/* Rescale a font-unit value by num/den (round half away from zero).
 * int32 result; caller range-checks into int16 — never wrap silently. */
static int32_t upm_rescale(int v, uint32_t num, uint32_t den) {
    int64_t scaled = (int64_t)v * (int64_t)num;
    int64_t half = (int64_t)(den / 2U);
    return (int32_t)((scaled >= 0) ? (scaled + half) / (int64_t)den : -(((-scaled) + half) / (int64_t)den));
}
// #endregion

// #region sfnt table read (decoration metrics)
/* stbtt__find_table is static/unlinkable in this TU, so read the sfnt directory locally.
 * All reads are bounds-checked against the blob size (untrusted font). */
/* Return the blob-absolute offset of table `tag`, or 0 if absent/truncated. */
static uint32_t find_table(const uint8_t *data, uint32_t fontstart, uint32_t size, const char tag[4]) {
    if ((uint64_t)fontstart + 12U > size) {
        return 0;
    }
    uint16_t num = rd_u16(data + fontstart + 4);
    uint32_t dir = fontstart + 12U;
    for (uint16_t i = 0; i < num; i++) {
        uint32_t rec = dir + (16U * (uint32_t)i);
        if ((uint64_t)rec + 16U > size) {
            return 0; /* directory truncated */
        }
        const uint8_t *r = data + rec;
        if (memcmp(r, tag, 4) == 0) {
            return rd_u32(r + 8);
        }
    }
    return 0;
}

/* Read post/OS-2 underline/strike (font units). Missing/truncated table -> metric heuristic.
 * Values stay raw; caller UPM-rescales them alongside ascent/descent. */
static void read_decoration_metrics(const stbtt_fontinfo *font, uint32_t blob_size, int ascent, int descent, uint16_t upm, int32_t *ul_pos, int32_t *ul_thk, int32_t *so_pos, int32_t *so_sz) {
    static bool warned_post = false;
    static bool warned_os2 = false;
    const uint8_t *data = (const uint8_t *)font->data;
    uint32_t fontstart = (uint32_t)font->fontstart;

    /* post: underlinePosition @8, underlineThickness @10 (need >= 12 bytes). */
    uint32_t post = find_table(data, fontstart, blob_size, "post");
    if (post != 0 && (uint64_t)post + 12U <= blob_size) {
        *ul_pos = rd_s16(data + post + 8);
        *ul_thk = rd_s16(data + post + 10);
    } else {
        *ul_pos = descent / 2;   /* just below baseline */
        *ul_thk = (int)upm / 20; /* ~0.05 em */
        if (!warned_post) {
            NT_LOG_WARN("font has no usable 'post' table -- using heuristic underline metrics");
            warned_post = true;
        }
    }

    /* OS/2: yStrikeoutSize @26, yStrikeoutPosition @28 (need >= 30 bytes). */
    uint32_t os2 = find_table(data, fontstart, blob_size, "OS/2");
    if (os2 != 0 && (uint64_t)os2 + 30U <= blob_size) {
        *so_sz = rd_s16(data + os2 + 26);
        *so_pos = rd_s16(data + os2 + 28);
    } else {
        *so_pos = ascent * 3 / 10; /* ~mid x-height (0.3 em ascent proxy) */
        *so_sz = (*ul_thk != 0) ? *ul_thk : (int)upm / 20;
        if (!warned_os2) {
            NT_LOG_WARN("font has no usable 'OS/2' table -- using heuristic strikeout metrics");
            warned_os2 = true;
        }
    }
}
// #endregion

/* Temporary point buffer for one contour (used during encoding) */
typedef struct {
    int16_t x, y;
    bool on_curve;
} FontPoint;

static FontPoint s_points[NT_FONT_MAX_POINTS_PER_CONTOUR];

/* Convert stbtt vertices for one contour into compact point representation.
 * Detects implicit midpoints inserted by stbtt and removes them.
 * Returns number of points written to s_points. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static uint16_t vertices_to_points(const stbtt_vertex *verts, int start, int end) {
    uint16_t np = 0;

    /* First vertex is always vmove → on-curve start point */
    NT_BUILD_ASSERT(verts[start].type == STBTT_vmove);
    s_points[np++] = (FontPoint){verts[start].x, verts[start].y, true};

    for (int vi = start + 1; vi < end; vi++) {
        if (verts[vi].type == STBTT_vline) {
            /* Line: add on-curve endpoint */
            NT_BUILD_ASSERT(np < NT_FONT_MAX_POINTS_PER_CONTOUR);
            s_points[np++] = (FontPoint){verts[vi].x, verts[vi].y, true};
        } else if (verts[vi].type == STBTT_vcurve) {
            /* Quad curve: add off-curve control point */
            NT_BUILD_ASSERT(np < NT_FONT_MAX_POINTS_PER_CONTOUR);
            s_points[np++] = (FontPoint){verts[vi].cx, verts[vi].cy, false};

            /* Check if endpoint is an implicit midpoint (will be skipped).
             * If next vertex is also vcurve, and current endpoint == midpoint
             * of current control and next control, it's implicit. */
            bool implicit = false;
            if (vi + 1 < end && verts[vi + 1].type == STBTT_vcurve) {
                int mid_x = (verts[vi].cx + verts[vi + 1].cx) >> 1;
                int mid_y = (verts[vi].cy + verts[vi + 1].cy) >> 1;
                if (verts[vi].x == mid_x && verts[vi].y == mid_y) {
                    implicit = true;
                }
            }
            if (!implicit) {
                /* Explicit on-curve endpoint — keep it */
                NT_BUILD_ASSERT(np < NT_FONT_MAX_POINTS_PER_CONTOUR);
                s_points[np++] = (FontPoint){verts[vi].x, verts[vi].y, true};
            }
        }
    }

    /* Remove trailing on-curve point if it equals the start (contour is closed implicitly) */
    if (np > 1 && s_points[np - 1].on_curve && s_points[np - 1].x == s_points[0].x && s_points[np - 1].y == s_points[0].y) {
        np--;
    }

    return np;
}

static uint32_t compute_curve_data_size(const stbtt_vertex *verts, int nv, uint32_t *out_total_segments, uint16_t *out_contour_count) {
    if (nv == 0) {
        *out_total_segments = 0;
        *out_contour_count = 0;
        return 0;
    }

    uint32_t size = 2;       /* contour_count uint16 */
    uint32_t total_segs = 0; /* 32-bit: a wrapped sum would slip past the curve cap */
    uint16_t cc = 0;

    /* Find contour boundaries (vmove to vmove) */
    for (int v = 0; v < nv; v++) {
        if (verts[v].type != STBTT_vmove) {
            continue;
        }
        int contour_end = v + 1;
        while (contour_end < nv && verts[contour_end].type != STBTT_vmove) {
            contour_end++;
        }
        /* Count segments in this contour */
        uint32_t seg_count = 0;
        for (int j = v + 1; j < contour_end; j++) {
            if (verts[j].type == STBTT_vline || verts[j].type == STBTT_vcurve) {
                seg_count++;
            }
        }
        if (seg_count == 0) {
            continue;
        }
        total_segs += seg_count;
        cc++;
        if (total_segs > NT_FONT_MAX_CURVES_PER_GLYPH) {
            continue; /* the caller rejects the glyph; its contours may not fit s_points */
        }

        /* Convert to points to get accurate size */
        uint16_t np = vertices_to_points(verts, v, contour_end);
        uint32_t flags_bytes = NT_FONT_BITMASK_BYTES(np);

        /* Size: point_count(2) + flags + first point(4) + deltas for rest */
        uint32_t contour_size = 2 + flags_bytes + 4; /* header + first point absolute */
        int prev_x = s_points[0].x;
        int prev_y = s_points[0].y;
        for (uint16_t p = 1; p < np; p++) {
            contour_size += varlen_size(s_points[p].x - prev_x) + varlen_size(s_points[p].y - prev_y);
            prev_x = s_points[p].x;
            prev_y = s_points[p].y;
        }
        size += contour_size;
    }

    *out_total_segments = total_segs;
    *out_contour_count = cc;
    return (total_segs > 0) ? size : 0;
}

/* --- Write point-based contour data --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void write_contour_data(const stbtt_vertex *verts, int nv, uint16_t contour_count, uint8_t *wp) {
    memcpy(wp, &contour_count, 2);
    wp += 2;

    for (int v = 0; v < nv; v++) {
        if (verts[v].type != STBTT_vmove) {
            continue;
        }
        int contour_end = v + 1;
        while (contour_end < nv && verts[contour_end].type != STBTT_vmove) {
            contour_end++;
        }
        /* Skip empty contours */
        uint32_t seg_count = 0;
        for (int j = v + 1; j < contour_end; j++) {
            if (verts[j].type == STBTT_vline || verts[j].type == STBTT_vcurve) {
                seg_count++;
            }
        }
        if (seg_count == 0) {
            continue;
        }

        /* Convert to compact points */
        uint16_t np = vertices_to_points(verts, v, contour_end);

        // #region Contour header: point_count + flags
        memcpy(wp, &np, 2);
        wp += 2;

        uint32_t flags_bytes = NT_FONT_BITMASK_BYTES(np);
        uint8_t *flags = wp;
        memset(flags, 0, flags_bytes);
        for (uint16_t p = 0; p < np; p++) {
            if (s_points[p].on_curve) {
                flags[p / 8] |= (uint8_t)(1U << (p % 8));
            }
        }
        wp += flags_bytes;
        // #endregion

        // #region Coordinates: first absolute, rest varlen delta
        int16_t fx = s_points[0].x;
        int16_t fy = s_points[0].y;
        memcpy(wp, &fx, 2);
        wp += 2;
        memcpy(wp, &fy, 2);
        wp += 2;

        int prev_x = fx;
        int prev_y = fy;
        for (uint16_t p = 1; p < np; p++) {
            write_varlen_delta(&wp, s_points[p].x - prev_x);
            write_varlen_delta(&wp, s_points[p].y - prev_y);
            prev_x = s_points[p].x;
            prev_y = s_points[p].y;
        }
        // #endregion
    }
}

/* --- Left side bearing --- */

/* How far the outline moves in x: its box starts at the bearing of hmtx, wherever the glyf coordinates start.
 * A composite with a USE_MY_METRICS component moves as that component does. */
static int bearing_shift(const stbtt_fontinfo *font, int glyph) { // NOLINT(misc-no-recursion)
    const uint8_t *loca = font->data + font->loca;
    const bool wide = font->indexToLocFormat != 0;
    const uint32_t start = wide ? rd_u32(loca + ((size_t)glyph * 4)) : rd_u16(loca + ((size_t)glyph * 2)) * 2U;
    const uint32_t end = wide ? rd_u32(loca + ((size_t)glyph * 4) + 4) : rd_u16(loca + ((size_t)glyph * 2) + 2) * 2U;
    if (start == end) {
        return 0; /* no outline */
    }
    const uint8_t *glyf = font->data + font->glyf + start;
    if (rd_s16(glyf) < 0) { /* composite */
        const uint8_t *component = glyf + 10;
        uint16_t flags = 0;
        do {
            flags = rd_u16(component);
            if (flags & 0x0200U) { /* USE_MY_METRICS */
                return bearing_shift(font, rd_u16(component + 2));
            }
            component += 4 + ((flags & 0x0001U) ? 4 : 2); /* offsets: words or bytes */
            if (flags & 0x0008U) {                        /* one scale */
                component += 2;
            } else if (flags & 0x0040U) { /* x and y scale */
                component += 4;
            } else if (flags & 0x0080U) { /* 2x2 matrix */
                component += 8;
            }
        } while (flags & 0x0020U); /* MORE_COMPONENTS */
    }
    int bearing = 0;
    stbtt_GetGlyphHMetrics(font, glyph, NULL, &bearing);
    return bearing - rd_s16(glyf + 2);
}

/* --- Per-glyph info (single-pass analysis) --- */

typedef struct {
    int glyph_idx;
    int x_shift; /* source font units */
    uint32_t total_segments;
    uint16_t contour_count;
    uint16_t kern_count;
    uint32_t curve_data_size;
} GlyphInfo;

/* --- nt_builder_decode_font: TTF -> final NT_ASSET_FONT binary --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_build_result_t nt_builder_decode_font(const char *path, const char *charset, uint16_t target_units_per_em, uint8_t **out_data, uint32_t *out_size) {
    if (!path || !charset || !out_data || !out_size) {
        return NT_BUILD_ERR_VALIDATION;
    }

    // #region Parse charset
    uint32_t *codepoints = (uint32_t *)malloc(NT_FONT_MAX_CODEPOINTS * sizeof(uint32_t));
    NT_BUILD_ASSERT(codepoints && "decode_font: codepoint buffer alloc failed");
    uint32_t glyph_count = parse_charset(charset, codepoints, NT_FONT_MAX_CODEPOINTS);
    NT_BUILD_ASSERT(glyph_count > 0 && "charset is empty");
    // #endregion

    // #region Init stb_truetype
    nt_builder_record_input(path);
    uint32_t file_size = 0;
    char *file_data = nt_builder_read_file(path, &file_size);
    NT_BUILD_ASSERT(file_data && "decode_font: failed to read TTF file");

    stbtt_fontinfo font;
    int ok = stbtt_InitFont(&font, (const unsigned char *)file_data, stbtt_GetFontOffsetForIndex((const unsigned char *)file_data, 0));
    if (!ok) {
        NT_BUILD_FAIL("decode_font: stbtt_InitFont failed", "font builder: %s is not a font the builder can read", path);
    }
    if (font.cff.size != 0) {
        NT_BUILD_FAIL("decode_font: CFF outlines are not supported", "font builder: %s has CFF (cubic) outlines -- use a TrueType version of the font", path);
    }
    // #endregion

    // #region Extract font-level metrics
    int ascent = 0;
    int descent = 0;
    int line_gap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &line_gap);

    /* units_per_em: use ScaleForMappingEmToPixels, NOT ScaleForPixelHeight.
     * PixelHeight maps to (ascent-descent), EmToPixels maps to actual EM size. */
    float scale = stbtt_ScaleForMappingEmToPixels(&font, 1.0F);
    NT_BUILD_ASSERT(scale > 0.0F && "decode_font: invalid em scale");
    uint16_t src_upm = (uint16_t)((1.0F / scale) + 0.5F);

    /* Decoration metrics (raw font units) — rescaled with the vmetrics below. */
    int32_t ul_pos = 0;
    int32_t ul_thk = 0;
    int32_t so_pos = 0;
    int32_t so_sz = 0;
    read_decoration_metrics(&font, file_size, ascent, descent, src_upm, &ul_pos, &ul_thk, &so_pos, &so_sz);
    // #endregion

    // #region UPM normalize setup
    /* Rescale all metrics/contours to a caller target UPM so different-UPM fonts merge.
     * target=0 (or == natural) → no rescale, byte-identical. Scale toward max UPM. */
    uint16_t out_upm = src_upm;
    bool rescale = false;
    uint32_t upm_num = 1;
    uint32_t upm_den = 1;
    if (target_units_per_em != 0 && target_units_per_em != src_upm) {
        rescale = true;
        out_upm = target_units_per_em;
        upm_num = target_units_per_em;
        upm_den = src_upm;
    }
    // #endregion

    // #region Resolve all glyph indices upfront
    GlyphInfo *ginfo = (GlyphInfo *)calloc(glyph_count, sizeof(GlyphInfo));
    NT_BUILD_ASSERT(ginfo && "decode_font: glyph info alloc failed");

    int *charset_glyph_ids = (int *)malloc((size_t)glyph_count * sizeof(int));
    NT_BUILD_ASSERT(charset_glyph_ids && "decode_font: charset_glyph_ids alloc failed");

    uint32_t missing = 0;
    for (uint32_t i = 0; i < glyph_count; i++) {
        ginfo[i].glyph_idx = stbtt_FindGlyphIndex(&font, (int)codepoints[i]);
        if (ginfo[i].glyph_idx == 0) { /* name every gap before failing: one run lists them all */
            char utf8[5];
            utf8_encode(codepoints[i], utf8);
            NT_LOG_ERROR("font builder: U+%04X '%s' is not in %s", codepoints[i], utf8, path);
            missing++;
        }
        charset_glyph_ids[i] = ginfo[i].glyph_idx;
    }
    if (missing > 0) {
        NT_BUILD_FAIL("decode_font: charset has codepoints the font does not have", "font builder: %u charset codepoint(s) are not in %s", missing, path);
    }
    // #endregion

    // #region Single analysis pass -- shapes + sizes (no kern here)
    /* Vertex cache: store shapes from analysis to avoid double stbtt_GetGlyphShape.
     * Allocated as void* array to satisfy strict pointer conversion rules. */
    void **vert_cache_raw = (void **)calloc(glyph_count, sizeof(void *));
    int *vert_counts = (int *)calloc(glyph_count, sizeof(int));
    NT_BUILD_ASSERT(vert_cache_raw && vert_counts && "decode_font: vertex cache alloc failed");

    uint32_t total_curve_data = 0;

    for (uint32_t i = 0; i < glyph_count; i++) {
        /* Analyze shape and cache vertices */
        vert_counts[i] = stbtt_GetGlyphShape(&font, ginfo[i].glyph_idx, (stbtt_vertex **)&vert_cache_raw[i]);

        ginfo[i].x_shift = bearing_shift(&font, ginfo[i].glyph_idx);
        stbtt_vertex *shape = (stbtt_vertex *)vert_cache_raw[i];
        for (int k = 0; k < vert_counts[i]; k++) {
            shape[k].x = (stbtt_vertex_type)(shape[k].x + ginfo[i].x_shift);
            shape[k].cx = (stbtt_vertex_type)(shape[k].cx + ginfo[i].x_shift);
        }

        // #region UPM normalize contour points
        /* Rescale ABSOLUTE vertex coords BEFORE size/delta-encode — never scale deltas (accumulates rounding). */
        if (rescale) {
            stbtt_vertex *vs = (stbtt_vertex *)vert_cache_raw[i];
            for (int k = 0; k < vert_counts[i]; k++) {
                int32_t nx = upm_rescale(vs[k].x, upm_num, upm_den);
                int32_t ny = upm_rescale(vs[k].y, upm_num, upm_den);
                int32_t ncx = upm_rescale(vs[k].cx, upm_num, upm_den);
                int32_t ncy = upm_rescale(vs[k].cy, upm_num, upm_den);
                NT_BUILD_ASSERT(nx >= INT16_MIN && nx <= INT16_MAX && ny >= INT16_MIN && ny <= INT16_MAX && "UPM rescale: contour point overflows int16");
                NT_BUILD_ASSERT(ncx >= INT16_MIN && ncx <= INT16_MAX && ncy >= INT16_MIN && ncy <= INT16_MAX && "UPM rescale: contour control point overflows int16");
                vs[k].x = (stbtt_vertex_type)nx;
                vs[k].y = (stbtt_vertex_type)ny;
                vs[k].cx = (stbtt_vertex_type)ncx;
                vs[k].cy = (stbtt_vertex_type)ncy;
            }
        }
        // #endregion

        ginfo[i].curve_data_size = compute_curve_data_size((stbtt_vertex *)vert_cache_raw[i], vert_counts[i], &ginfo[i].total_segments, &ginfo[i].contour_count);
        if (ginfo[i].total_segments > NT_FONT_MAX_CURVES_PER_GLYPH) {
            NT_BUILD_FAIL("decode_font: glyph has more curves than a runtime glyph slot holds", "font %s: U+%04X has %u curves, a runtime glyph slot holds %u -- remove it from the charset", path,
                          codepoints[i], ginfo[i].total_segments, NT_FONT_MAX_CURVES_PER_GLYPH);
        }
        total_curve_data += ginfo[i].curve_data_size;
    }
    // #endregion

    // #region Kerning
    NT_BUILD_ASSERT((uint32_t)font.gpos < file_size && "GPOS table offset exceeds font file bounds");
    NT_BUILD_ASSERT((uint32_t)font.kern < file_size && "kern table offset exceeds font file bounds");
    KernRow row = {
        .glyph_ids = charset_glyph_ids,
        .count = glyph_count,
        .value = (int32_t *)malloc((size_t)glyph_count * sizeof(int32_t)),
        .script_value = (int32_t *)malloc((size_t)glyph_count * sizeof(int32_t)),
        .decided = (bool *)malloc((size_t)glyph_count * sizeof(bool)),
    };
    NT_BUILD_ASSERT(row.value && row.script_value && row.decided && "decode_font: kern row alloc failed");

    NtFontKernEntry *kern_pairs = NULL; /* of all glyphs, in glyph order */
    uint32_t kern_capacity = 0;
    uint32_t total_kerns = 0;
    for (uint32_t gi = 0; gi < glyph_count; gi++) {
        const uint16_t left = (uint16_t)charset_glyph_ids[gi];
        memset(row.value, 0, (size_t)glyph_count * sizeof(int32_t));
        const bool from_gpos = font.gpos != 0 && kern_row_from_gpos(font.data + font.gpos, left, &row);
        if (!from_gpos && font.kern != 0) {
            kern_row_from_kern_table(font.data + font.kern, left, &row);
        }
        for (uint32_t i = 0; i < glyph_count; i++) {
            /* Kern is in font units like advance/bbox — must scale with UPM or it desyncs. */
            const int32_t value = upm_rescale(row.value[i], upm_num, upm_den);
            if (value == 0) {
                continue;
            }
            NT_BUILD_ASSERT(value >= INT16_MIN && value <= INT16_MAX && "kern value overflows int16");
            if (total_kerns == kern_capacity) {
                kern_capacity = kern_capacity > 0 ? kern_capacity * 2 : 1024;
                NtFontKernEntry *grown = (NtFontKernEntry *)realloc(kern_pairs, (size_t)kern_capacity * sizeof(NtFontKernEntry));
                NT_BUILD_ASSERT(grown && "decode_font: kern pairs realloc failed");
                kern_pairs = grown;
            }
            kern_pairs[total_kerns++] = (NtFontKernEntry){.right_glyph_index = (uint16_t)i, .value = (int16_t)value};
            ginfo[gi].kern_count++;
        }
    }
    free(row.value);
    free(row.script_value);
    free(row.decided);
    free(charset_glyph_ids);
    // #endregion

    // #region Compute output size and allocate
    uint32_t header_size = (uint32_t)sizeof(NtFontAssetHeader);
    uint32_t glyph_table_size = glyph_count * (uint32_t)sizeof(NtFontGlyphEntry);
    uint32_t data_blocks_size = (total_kerns * (uint32_t)sizeof(NtFontKernEntry)) + total_curve_data;
    uint32_t total_size = header_size + glyph_table_size + data_blocks_size;

    uint8_t *buffer = (uint8_t *)calloc(total_size, 1);
    NT_BUILD_ASSERT(buffer && "decode_font: output buffer alloc failed");
    // #endregion

    // #region Build header
    /* Header vmetrics rescale to the target UPM (int16 range-checked). */
    if (rescale) {
        int32_t s_ascent = upm_rescale(ascent, upm_num, upm_den);
        int32_t s_descent = upm_rescale(descent, upm_num, upm_den);
        int32_t s_line_gap = upm_rescale(line_gap, upm_num, upm_den);
        NT_BUILD_ASSERT(s_ascent >= INT16_MIN && s_ascent <= INT16_MAX && "UPM rescale: ascent overflows int16");
        NT_BUILD_ASSERT(s_descent >= INT16_MIN && s_descent <= INT16_MAX && "UPM rescale: descent overflows int16");
        NT_BUILD_ASSERT(s_line_gap >= INT16_MIN && s_line_gap <= INT16_MAX && "UPM rescale: line_gap overflows int16");
        ascent = s_ascent;
        descent = s_descent;
        line_gap = s_line_gap;

        int32_t s_ul_pos = upm_rescale(ul_pos, upm_num, upm_den);
        int32_t s_ul_thk = upm_rescale(ul_thk, upm_num, upm_den);
        int32_t s_so_pos = upm_rescale(so_pos, upm_num, upm_den);
        int32_t s_so_sz = upm_rescale(so_sz, upm_num, upm_den);
        NT_BUILD_ASSERT(s_ul_pos >= INT16_MIN && s_ul_pos <= INT16_MAX && s_ul_thk >= INT16_MIN && s_ul_thk <= INT16_MAX && "UPM rescale: underline metric overflows int16");
        NT_BUILD_ASSERT(s_so_pos >= INT16_MIN && s_so_pos <= INT16_MAX && s_so_sz >= INT16_MIN && s_so_sz <= INT16_MAX && "UPM rescale: strikeout metric overflows int16");
        ul_pos = s_ul_pos;
        ul_thk = s_ul_thk;
        so_pos = s_so_pos;
        so_sz = s_so_sz;
    }

    NtFontAssetHeader *hdr = (NtFontAssetHeader *)buffer;
    hdr->magic = NT_FONT_MAGIC;
    hdr->version = NT_FONT_VERSION;
    hdr->glyph_count = (uint16_t)glyph_count;
    hdr->units_per_em = out_upm;
    hdr->ascent = (int16_t)ascent;
    hdr->descent = (int16_t)descent;
    hdr->line_gap = (int16_t)line_gap;
    hdr->underline_position = (int16_t)ul_pos;
    hdr->underline_thickness = (int16_t)ul_thk;
    hdr->strikeout_position = (int16_t)so_pos;
    hdr->strikeout_size = (int16_t)so_sz;
    // #endregion

    // #region Build glyph entries and data blocks (no re-parsing)
    NtFontGlyphEntry *entries = (NtFontGlyphEntry *)(buffer + header_size);
    uint32_t data_offset = header_size + glyph_table_size;
    const NtFontKernEntry *kern_src = kern_pairs;

    for (uint32_t i = 0; i < glyph_count; i++) {
        NtFontGlyphEntry *ge = &entries[i];
        memset(ge, 0, sizeof(*ge));
        ge->codepoint = codepoints[i];
        ge->data_offset = data_offset;
        ge->curve_count = (uint16_t)ginfo[i].total_segments; /* <= NT_FONT_MAX_CURVES_PER_GLYPH, checked above */
        ge->kern_count = ginfo[i].kern_count;

        /* Metrics */
        int advance = 0;
        int lsb = 0;
        stbtt_GetGlyphHMetrics(&font, ginfo[i].glyph_idx, &advance, &lsb);
        if (rescale) {
            int32_t s_adv = upm_rescale(advance, upm_num, upm_den);
            NT_BUILD_ASSERT(s_adv >= INT16_MIN && s_adv <= INT16_MAX && "UPM rescale: advance overflows int16");
            advance = s_adv;
        }
        ge->advance = (int16_t)advance;

        int bx0 = 0;
        int by0 = 0;
        int bx1 = 0;
        int by1 = 0;
        if (stbtt_GetGlyphBox(&font, ginfo[i].glyph_idx, &bx0, &by0, &bx1, &by1)) {
            bx0 += ginfo[i].x_shift;
            bx1 += ginfo[i].x_shift;
            if (rescale) {
                int32_t s_bx0 = upm_rescale(bx0, upm_num, upm_den);
                int32_t s_by0 = upm_rescale(by0, upm_num, upm_den);
                int32_t s_bx1 = upm_rescale(bx1, upm_num, upm_den);
                int32_t s_by1 = upm_rescale(by1, upm_num, upm_den);
                NT_BUILD_ASSERT(s_bx0 >= INT16_MIN && s_bx0 <= INT16_MAX && s_bx1 >= INT16_MIN && s_bx1 <= INT16_MAX && "UPM rescale: bbox x overflows int16");
                NT_BUILD_ASSERT(s_by0 >= INT16_MIN && s_by0 <= INT16_MAX && s_by1 >= INT16_MIN && s_by1 <= INT16_MAX && "UPM rescale: bbox y overflows int16");
                bx0 = s_bx0;
                by0 = s_by0;
                bx1 = s_bx1;
                by1 = s_by1;
            }
            ge->bbox_x0 = (int16_t)bx0;
            ge->bbox_y0 = (int16_t)by0;
            ge->bbox_x1 = (int16_t)bx1;
            ge->bbox_y1 = (int16_t)by1;
        }

        const size_t kern_size = (size_t)ginfo[i].kern_count * sizeof(NtFontKernEntry);
        if (kern_size > 0) {
            memcpy(buffer + data_offset, kern_src, kern_size);
            kern_src += ginfo[i].kern_count;
        }
        data_offset += (uint32_t)kern_size;

        /* Write contour data from cached vertices */
        if (ginfo[i].total_segments > 0) {
            write_contour_data((stbtt_vertex *)vert_cache_raw[i], vert_counts[i], ginfo[i].contour_count, buffer + data_offset);
            data_offset += ginfo[i].curve_data_size;
        }
    }
    NT_BUILD_ASSERT(data_offset == total_size && "buffer size mismatch after writing all glyphs");
    // #endregion

    // #region Build log
    {
        char packed_str[16];
        char ttf_str[16];
        nt_format_size(total_size, packed_str, sizeof(packed_str));
        nt_format_size(file_size, ttf_str, sizeof(ttf_str));
        char kern_str[16];
        char curve_str[16];
        nt_format_size(total_kerns * (uint32_t)sizeof(NtFontKernEntry), kern_str, sizeof(kern_str));
        nt_format_size(total_curve_data, curve_str, sizeof(curve_str));
        NT_LOG_INFO("  FONT %s: %u glyphs, %s packed (TTF %s) | kerns: %u (%s) curves: %s", path, glyph_count, packed_str, ttf_str, total_kerns, kern_str, curve_str);
    }
    // #endregion

    // #region Cleanup and return
    for (uint32_t i = 0; i < glyph_count; i++) {
        stbtt_FreeShape(&font, (stbtt_vertex *)vert_cache_raw[i]);
    }
    free(vert_cache_raw); /* NOLINT(bugprone-multi-level-implicit-pointer-conversion) */
    free(vert_counts);
    free(kern_pairs);
    free(codepoints);
    free(ginfo);
    free(file_data);
    *out_data = buffer;
    *out_size = total_size;
    return NT_BUILD_OK;
    // #endregion
}

/* --- nt_builder_add_font: public API --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_builder_add_font(NtBuilderContext *ctx, const char *path, const nt_font_opts_t *opts) {
    NT_BUILD_ASSERT(ctx && path && "invalid add_font args");
    NT_BUILD_ASSERT(opts && opts->charset && "charset is required");

    /* Build logical path for resource_id */
    char logical_path[1024];
    if (opts->resource_name) {
        (void)snprintf(logical_path, sizeof(logical_path), "%s", opts->resource_name);
    } else {
        (void)snprintf(logical_path, sizeof(logical_path), "%s", path);
    }

    /* Resolve actual file path via asset roots */
    char *resolved_path = nt_builder_find_file(path, NULL, ctx);
    const char *decode_path = resolved_path ? resolved_path : path;

    /* Decode TTF -> final NT_ASSET_FONT binary (before alloc — if decode asserts,
     * nothing is leaked; EXPECT_BUILD_ASSERT in tests relies on this order) */
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_font(decode_path, opts->charset, opts->target_units_per_em, &data, &size);
    free(resolved_path);
    NT_BUILD_ASSERT(r == NT_BUILD_OK && "add_font: decode failed");

    /* Allocate font-specific data (after successful decode — no leak on assert) */
    NtBuildFontData *fd = (NtBuildFontData *)calloc(1, sizeof(NtBuildFontData));
    NT_BUILD_ASSERT(fd && "add_font: font data alloc failed");
    fd->charset = strdup(opts->charset);
    NT_BUILD_ASSERT(fd->charset && "add_font: strdup failed");

    /* Hash decoded data and register deferred entry */
    uint64_t hash = nt_hash64(data, size).value;
    nt_builder_add_entry(ctx, logical_path, NT_BUILD_ASSET_FONT, fd, data, size, hash);
}
