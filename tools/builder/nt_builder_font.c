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

/* The last record whose key is not above `key`, or NULL. Records ascend by the 2- or 4-byte key they start with. */
static const uint8_t *find_record(const uint8_t *records, uint32_t count, uint32_t stride, uint32_t key_size, uint32_t key) {
    uint32_t lo = 0;
    uint32_t hi = count;
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        const uint8_t *record = records + ((size_t)mid * stride);
        if ((key_size == 4 ? rd_u32(record) : rd_u16(record)) <= key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo > 0 ? records + ((size_t)(lo - 1) * stride) : NULL;
}

/* --- Kerning: GPOS, or the kern table --- */

/* Class of a glyph in a ClassDef table, 0 when it has none. */
static uint16_t glyph_class(const uint8_t *class_def, uint16_t glyph) {
    if (rd_u16(class_def) == 1) {
        const uint16_t start = rd_u16(class_def + 2);
        return glyph >= start && glyph - start < rd_u16(class_def + 4) ? rd_u16(class_def + 6 + ((size_t)(glyph - start) * 2)) : 0;
    }
    const uint8_t *range = find_record(class_def + 4, rd_u16(class_def + 2), 6, 2, glyph);
    return range && glyph <= rd_u16(range + 2) ? rd_u16(range + 4) : 0;
}

/* Index of a glyph in a Coverage table, or -1. */
static int coverage_index(const uint8_t *coverage, uint16_t glyph) {
    const uint8_t *records = coverage + 4;
    if (rd_u16(coverage) == 1) {
        const uint8_t *record = find_record(records, rd_u16(coverage + 2), 2, 2, glyph);
        return record && rd_u16(record) == glyph ? (int)((record - records) / 2) : -1;
    }
    const uint8_t *range = find_record(records, rd_u16(coverage + 2), 6, 2, glyph);
    return range && glyph <= rd_u16(range + 2) ? rd_u16(range + 4) + (glyph - rd_u16(range)) : -1;
}

/* A value record holds one 16-bit field per format bit. */
static uint32_t gpos_value_size(uint32_t format) {
    uint32_t size = 0;
    for (; format != 0; format >>= 1U) {
        size += (format & 1U) * 2U;
    }
    return size;
}

/* A table with kerning pairs: a PairPos subtable of GPOS, or a format 0 list of the kern table. */
typedef struct {
    const uint8_t *data;
    uint16_t script;
    uint16_t lookup; /* tables of one lookup are adjacent: the first that has the pair decides it, also with 0 */
} PairTable;

#define NT_FONT_MAX_PAIR_TABLES 4096

typedef struct {
    PairTable items[NT_FONT_MAX_PAIR_TABLES];
    uint32_t count;
    bool from_gpos;
} PairTables;

static void add_pair_table(PairTables *tables, PairTable table) {
    NT_BUILD_ASSERT(tables->count < NT_FONT_MAX_PAIR_TABLES && "font has too many kerning tables");
    tables->items[tables->count++] = table;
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

static void add_gpos_lookup(PairTables *tables, const uint8_t *lookup_list, uint16_t script, uint16_t lookup) {
    const uint8_t *lookup_table = lookup_list + rd_u16(lookup_list + 2 + ((size_t)lookup * 2));
    for (uint16_t i = 0; i < rd_u16(lookup_table + 4); i++) {
        uint16_t type = rd_u16(lookup_table);
        const uint8_t *table = lookup_table + rd_u16(lookup_table + 6 + ((size_t)i * 2));
        if (type == 9) { /* Extension: the real type and a 32-bit offset */
            type = rd_u16(table + 2);
            table += rd_u32(table + 4);
        }
        if (type == 2) {
            add_pair_table(tables, (PairTable){.data = table, .script = script, .lookup = lookup});
        }
    }
}

/* Lists the lookups of the 'kern' feature in each script's default language, in the order they apply. */
static void add_gpos_tables(PairTables *tables, const uint8_t *gpos) {
    const uint8_t *script_list = gpos + rd_u16(gpos + 4);
    const uint8_t *feature_list = gpos + rd_u16(gpos + 6);
    const uint8_t *lookup_list = gpos + rd_u16(gpos + 8);
    for (uint16_t s = 0; s < rd_u16(script_list); s++) {
        const uint8_t *script = script_list + rd_u16(script_list + 2 + ((size_t)s * 6) + 4);
        if (rd_u16(script) == 0) {
            continue; /* no default language */
        }
        for (uint16_t l = 0; l < rd_u16(lookup_list); l++) {
            if (language_kerns_with(feature_list, script + rd_u16(script), l)) {
                add_gpos_lookup(tables, lookup_list, s, l);
            }
        }
    }
}

/* Lists the format 0 subtables of a 'kern' table with the OpenType or the Apple 1.0 header. They add up. */
static void add_kern_lists(PairTables *tables, const uint8_t *kern) {
    const bool apple = rd_u16(kern) == 1;
    const uint32_t subtable_count = apple ? rd_u32(kern + 4) : rd_u16(kern + 2);
    size_t offset = apple ? 8 : 4;
    for (uint32_t s = 0; s < subtable_count; s++) {
        const uint8_t *subtable = kern + offset;
        /* Horizontal format 0 and no other flag: bit 0 says horizontal in OpenType, all bits clear in Apple. */
        if (rd_u16(subtable + 4) == (apple ? 0 : 1)) {
            add_pair_table(tables, (PairTable){.data = subtable + (apple ? 8 : 6), .lookup = (uint16_t)s});
        }
        offset += apple ? rd_u32(subtable) : rd_u16(subtable + 2);
    }
}

/* The record of a pair in a format 0 list: left, right, value. Right 0xFFFF finds the last pair of `left`. */
static const uint8_t *find_kern_record(const uint8_t *list, uint16_t left, uint16_t right) { return find_record(list + 8, rd_u16(list), 6, 4, ((uint32_t)left << 16) | right); }

/* Copies the tables that may hold a pair with this left glyph; most glyphs of a large charset have none. */
static void select_pair_tables(const PairTables *all, uint16_t left, PairTables *out) {
    out->from_gpos = all->from_gpos;
    out->count = 0;
    for (uint32_t i = 0; i < all->count; i++) {
        const uint8_t *data = all->items[i].data;
        bool covers = false;
        if (all->from_gpos) {
            covers = coverage_index(data + rd_u16(data + 2), left) >= 0;
        } else {
            const uint8_t *record = find_kern_record(data, left, UINT16_MAX);
            covers = record && rd_u16(record) == left;
        }
        if (covers) {
            out->items[out->count++] = all->items[i];
        }
    }
}

/* Finds the pair in a PairPos subtable that covers `left`. True also when its value is 0. */
static bool find_gpos_pair(const uint8_t *table, uint16_t left, uint16_t right, int *value) {
    const uint32_t format1 = rd_u16(table + 4);
    const uint32_t stride = gpos_value_size(format1) + gpos_value_size(rd_u16(table + 6));
    const uint8_t *record = NULL;
    if (rd_u16(table) == 1) {
        const size_t index = (size_t)coverage_index(table + rd_u16(table + 2), left);
        const uint8_t *pair_set = table + rd_u16(table + 10 + (index * 2));
        const uint8_t *pair = find_record(pair_set + 2, rd_u16(pair_set), 2 + stride, 2, right);
        record = pair && rd_u16(pair) == right ? pair + 2 : NULL;
    } else {
        const size_t class1 = glyph_class(table + rd_u16(table + 8), left);
        const size_t class2 = glyph_class(table + rd_u16(table + 10), right);
        const size_t class2_count = rd_u16(table + 14);
        if (class1 < rd_u16(table + 12) && class2 < class2_count) {
            record = table + 16 + (((class1 * class2_count) + class2) * stride);
        }
    }
    if (record == NULL) {
        return false;
    }
    /* X and Y placement come before the advance */
    *value = (format1 & 0x4U) ? rd_s16(record + gpos_value_size(format1 & 0x3U)) : 0;
    return true;
}

static bool find_list_pair(const uint8_t *list, uint16_t left, uint16_t right, int *value) {
    const uint8_t *record = find_kern_record(list, left, right);
    if (record == NULL || rd_u16(record) != left || rd_u16(record + 2) != right) {
        return false;
    }
    *value = rd_s16(record + 4);
    return true;
}

/* Kerning of a pair from the tables selected for `left`. Lookups of a script add up. Scripts do not: fonts repeat the
 * punctuation pairs in each, so the first script with a value gives the pair. */
static int pair_kerning(const PairTables *tables, uint16_t left, uint16_t right) {
    int sum = 0;
    const PairTable *decided = NULL;
    for (uint32_t i = 0; i < tables->count; i++) {
        const PairTable *table = &tables->items[i];
        if (sum != 0 && table->script != table[-1].script) {
            break;
        }
        if (decided && decided->lookup == table->lookup && decided->script == table->script) {
            continue;
        }
        int value = 0;
        if (tables->from_gpos ? find_gpos_pair(table->data, left, right, &value) : find_list_pair(table->data, left, right, &value)) {
            sum += value;
            decided = table;
        }
    }
    return sum;
}

/* --- Output --- */

typedef struct {
    uint8_t *data;
    uint32_t size;
    uint32_t capacity;
} ByteBuffer;

static void put(ByteBuffer *out, const void *bytes, uint32_t size) {
    if (size > out->capacity - out->size) {
        out->capacity = (out->capacity + size) * 2;
        uint8_t *grown = (uint8_t *)realloc(out->data, out->capacity);
        NT_BUILD_ASSERT(grown && "font: output alloc failed");
        out->data = grown;
    }
    memcpy(out->data + out->size, bytes, size);
    out->size += size;
}

/* 1 byte if it fits in [-127,127], else 3 bytes (sentinel + int16) */
static void put_delta(ByteBuffer *out, int delta) {
    NT_BUILD_ASSERT(abs(delta) <= INT16_MAX && "delta overflow");
    if (delta >= -127 && delta <= 127) {
        put(out, &(int8_t){(int8_t)delta}, 1);
    } else {
        put(out, &(uint8_t){NT_FONT_DELTA_SENTINEL}, 1);
        put(out, &(int16_t){(int16_t)delta}, 2);
    }
}

/* Units per em of the pack over those of the font. */
typedef struct {
    uint16_t pack;
    uint16_t font;
} UnitScale;

/* Font units to pack units, rounded half away from zero. */
static int16_t to_pack_units(int value, UnitScale scale) {
    const int64_t scaled = (int64_t)value * scale.pack;
    const int64_t half = scale.font / 2;
    const int64_t result = (scaled >= 0 ? scaled + half : scaled - half) / scale.font;
    NT_BUILD_ASSERT(result >= INT16_MIN && result <= INT16_MAX && "font value overflows int16 in pack units");
    return (int16_t)result;
}

/* --- Kerning matrix --- */

static bool same_column(const int16_t *rows, uint32_t row_count, size_t width, uint32_t a, uint32_t b) {
    for (uint32_t r = 0; r < row_count; r++) {
        if (rows[(r * width) + a] != rows[(r * width) + b]) {
            return false;
        }
    }
    return true;
}

/* Writes the kerning matrix and gives each glyph its row and column. Glyphs that kern alike share them. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void put_kerning(ByteBuffer *out, const stbtt_fontinfo *font, const int *glyph_ids, UnitScale units, NtFontAssetHeader *header, NtFontGlyphEntry *entries) {
    static PairTables all_tables;
    static PairTables tables; /* those for the left glyph */
    all_tables = (PairTables){0};
    if (font->gpos != 0) {
        add_gpos_tables(&all_tables, font->data + font->gpos);
    }
    all_tables.from_gpos = all_tables.count > 0;
    if (!all_tables.from_gpos && font->kern != 0) {
        add_kern_lists(&all_tables, font->data + font->kern);
    }

    // #region Distinct rows
    /* Row 0 and element 0 of each row stay zero, for glyphs without kerning. Element 1 + i is for the glyph i. */
    const size_t width = (size_t)header->glyph_count + 1;
    uint32_t row_count = 1;
    uint32_t row_capacity = 64;
    int16_t *rows = (int16_t *)malloc(row_capacity * width * sizeof(int16_t));
    NT_BUILD_ASSERT(rows && "font: kerning rows alloc failed");
    memset(rows, 0, width * sizeof(int16_t));
    for (uint32_t gi = 0; gi < header->glyph_count; gi++) {
        select_pair_tables(&all_tables, (uint16_t)glyph_ids[gi], &tables);
        if (tables.count == 0) {
            continue;
        }
        if (row_count == row_capacity) {
            row_capacity *= 2;
            int16_t *grown = (int16_t *)realloc(rows, row_capacity * width * sizeof(int16_t));
            NT_BUILD_ASSERT(grown && "font: kerning rows alloc failed");
            rows = grown;
        }
        int16_t *row = rows + (row_count * width);
        row[0] = 0;
        for (uint32_t i = 0; i < header->glyph_count; i++) {
            row[1 + i] = to_pack_units(pair_kerning(&tables, (uint16_t)glyph_ids[gi], (uint16_t)glyph_ids[i]), units);
        }
        uint32_t same = 0; /* stops at the new row itself */
        while (memcmp(rows + (same * width), row, width * sizeof(int16_t)) != 0) {
            same++;
        }
        entries[gi].kern_row = (uint16_t)same;
        row_count += same == row_count;
    }
    // #endregion

    // #region Distinct columns
    uint32_t *columns = (uint32_t *)malloc(width * sizeof(uint32_t)); /* for each distinct column, an element of a row that has it */
    NT_BUILD_ASSERT(columns && "font: kerning columns alloc failed");
    columns[0] = 0;
    uint32_t column_count = 1;
    for (uint32_t i = 0; i < header->glyph_count; i++) {
        columns[column_count] = 1 + i;
        uint32_t same = 0; /* stops at the new column itself */
        while (!same_column(rows, row_count, width, columns[same], 1 + i)) {
            same++;
        }
        entries[i].kern_column = (uint16_t)same;
        column_count += same == column_count;
    }
    // #endregion

    header->kern_rows = (uint16_t)(row_count - 1);
    header->kern_columns = (uint16_t)(column_count - 1);
    for (uint32_t r = 1; r < row_count; r++) {
        for (uint32_t c = 1; c < column_count; c++) {
            put(out, &rows[(r * width) + columns[c]], sizeof(int16_t));
        }
    }
    free(columns);
    free(rows);
}

// #region sfnt table read (decoration metrics)
/* stbtt__find_table is static/unlinkable in this TU, so read the sfnt directory locally.
 * All reads are bounds-checked against the blob size. */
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

/* --- Outlines as points (implicit midpoints, like TrueType) --- */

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

/* Writes the outline as points, unless its segment count is 0 or over the cap. Returns that count. */
static uint32_t put_outline(ByteBuffer *out, const stbtt_vertex *verts, int count) {
    uint32_t segments = 0;
    for (int i = 0; i < count; i++) {
        segments += verts[i].type != STBTT_vmove;
    }
    if (segments == 0 || segments > NT_FONT_MAX_CURVES_PER_GLYPH) {
        return segments; /* the caller rejects a glyph over the cap; its contours may not fit s_points */
    }
    const uint32_t contour_count_at = out->size;
    uint16_t contour_count = 0;
    put(out, &contour_count, 2);
    for (int start = 0, end = 0; start < count; start = end) {
        end = start + 1;
        while (end < count && verts[end].type != STBTT_vmove) {
            end++;
        }
        if (end == start + 1) {
            continue;
        }
        const uint16_t np = vertices_to_points(verts, start, end);
        uint8_t on_curve[NT_FONT_BITMASK_BYTES(NT_FONT_MAX_POINTS_PER_CONTOUR)] = {0};
        for (uint16_t p = 0; p < np; p++) {
            on_curve[p / 8] |= (uint8_t)(s_points[p].on_curve << (p % 8));
        }
        put(out, &np, 2);
        put(out, on_curve, NT_FONT_BITMASK_BYTES(np));
        put(out, &s_points[0].x, 2);
        put(out, &s_points[0].y, 2);
        for (uint16_t p = 1; p < np; p++) {
            put_delta(out, s_points[p].x - s_points[p - 1].x);
            put_delta(out, s_points[p].y - s_points[p - 1].y);
        }
        contour_count++;
    }
    memcpy(out->data + contour_count_at, &contour_count, 2);
    return segments;
}

/* --- Left side bearing --- */

/* How far the outline moves in x: the xMin of its glyf header goes to the bearing of hmtx.
 * A composite moves as its last USE_MY_METRICS component does; its advance stays its own, as in browsers. */
static int bearing_shift(const stbtt_fontinfo *font, int glyph) { // NOLINT(misc-no-recursion)
    int x0 = 0;
    if (!stbtt_GetGlyphBox(font, glyph, &x0, NULL, NULL, NULL)) {
        return 0; /* no outline */
    }
    const uint8_t *loca = font->data + font->loca;
    const uint8_t *glyf = font->data + font->glyf + (font->indexToLocFormat != 0 ? rd_u32(loca + ((size_t)glyph * 4)) : rd_u16(loca + ((size_t)glyph * 2)) * 2U);
    if (rd_s16(glyf) < 0) { /* composite */
        const uint8_t *component = glyf + 10;
        uint16_t flags = 0;
        int metrics_glyph = -1;
        do {
            flags = rd_u16(component);
            if (flags & 0x0200U) { /* USE_MY_METRICS */
                metrics_glyph = rd_u16(component + 2);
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
        if (metrics_glyph >= 0) {
            return bearing_shift(font, metrics_glyph);
        }
    }
    int bearing = 0;
    stbtt_GetGlyphHMetrics(font, glyph, NULL, &bearing);
    return bearing - x0;
}

static int16_t min_i16(int16_t a, int16_t b) { return a < b ? a : b; }
static int16_t max_i16(int16_t a, int16_t b) { return a > b ? a : b; }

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
    const int font_offset = stbtt_GetFontOffsetForIndex((const unsigned char *)file_data, 0);
    if (font_offset < 0 || !stbtt_InitFont(&font, (const unsigned char *)file_data, font_offset)) {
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

    /* A caller may ask for other units per em, so that fonts of different ones merge. */
    const uint16_t out_upm = target_units_per_em != 0 ? target_units_per_em : src_upm;
    const UnitScale units = {.pack = out_upm, .font = src_upm};

    // #region Resolve all glyph indices upfront
    int *charset_glyph_ids = (int *)malloc((size_t)glyph_count * sizeof(int));
    NT_BUILD_ASSERT(charset_glyph_ids && "decode_font: charset_glyph_ids alloc failed");

    uint32_t missing = 0;
    for (uint32_t i = 0; i < glyph_count; i++) {
        charset_glyph_ids[i] = stbtt_FindGlyphIndex(&font, (int)codepoints[i]);
        if (charset_glyph_ids[i] == 0) { /* name every gap before failing: one run lists them all */
            char utf8[5];
            utf8_encode(codepoints[i], utf8);
            NT_LOG_ERROR("font builder: U+%04X '%s' is not in %s", codepoints[i], utf8, path);
            missing++;
        }
    }
    if (missing > 0) {
        NT_BUILD_FAIL("decode_font: charset has codepoints the font does not have", "font builder: %u charset codepoint(s) are not in %s", missing, path);
    }
    // #endregion

    // #region Header
    NtFontAssetHeader header = {
        .magic = NT_FONT_MAGIC,
        .version = NT_FONT_VERSION,
        .glyph_count = (uint16_t)glyph_count,
        .units_per_em = out_upm,
        .ascent = to_pack_units(ascent, units),
        .descent = to_pack_units(descent, units),
        .line_gap = to_pack_units(line_gap, units),
        .underline_position = to_pack_units(ul_pos, units),
        .underline_thickness = to_pack_units(ul_thk, units),
        .strikeout_position = to_pack_units(so_pos, units),
        .strikeout_size = to_pack_units(so_sz, units),
    };
    // #endregion

    // #region Glyphs
    NtFontGlyphEntry *entries = (NtFontGlyphEntry *)calloc(glyph_count, sizeof(NtFontGlyphEntry));
    NT_BUILD_ASSERT(entries && "decode_font: glyph table alloc failed");
    const uint32_t table_size = glyph_count * (uint32_t)sizeof(NtFontGlyphEntry);
    ByteBuffer out = {0};
    put(&out, &header, sizeof(header)); /* this and the table are written again below, complete */
    put(&out, entries, table_size);

    NT_BUILD_ASSERT((uint32_t)font.gpos < file_size && "GPOS table offset exceeds font file bounds");
    NT_BUILD_ASSERT((uint32_t)font.kern < file_size && "kern table offset exceeds font file bounds");
    put_kerning(&out, &font, charset_glyph_ids, units, &header, entries);
    const uint32_t outlines_offset = out.size;

    uint32_t max_curves = 0;
    for (uint32_t gi = 0; gi < glyph_count; gi++) {
        const int glyph = charset_glyph_ids[gi];
        NtFontGlyphEntry *entry = &entries[gi];
        entry->codepoint = codepoints[gi];
        entry->data_offset = out.size;

        int advance = 0;
        stbtt_GetGlyphHMetrics(&font, glyph, &advance, NULL);
        entry->advance = to_pack_units(advance, units);

        const int shift = bearing_shift(&font, glyph);
        stbtt_vertex *shape = NULL;
        const int vertex_count = stbtt_GetGlyphShape(&font, glyph, &shape);
        for (int k = 0; k < vertex_count; k++) { /* absolute coordinates: scaled deltas would add up their rounding */
            stbtt_vertex *v = &shape[k];
            const bool curve = v->type == STBTT_vcurve;
            v->x = to_pack_units(v->x + shift, units);
            v->y = to_pack_units(v->y, units);
            v->cx = curve ? to_pack_units(v->cx + shift, units) : v->x;
            v->cy = curve ? to_pack_units(v->cy, units) : v->y;
            /* The box of the glyf header is not used: in some fonts it cuts the outline. */
            if (k == 0) {
                entry->bbox_x0 = entry->bbox_x1 = v->x;
                entry->bbox_y0 = entry->bbox_y1 = v->y;
            }
            entry->bbox_x0 = min_i16(entry->bbox_x0, min_i16(v->x, v->cx));
            entry->bbox_y0 = min_i16(entry->bbox_y0, min_i16(v->y, v->cy));
            entry->bbox_x1 = max_i16(entry->bbox_x1, max_i16(v->x, v->cx));
            entry->bbox_y1 = max_i16(entry->bbox_y1, max_i16(v->y, v->cy));
        }
        const uint32_t curves = put_outline(&out, shape, vertex_count);
        if (curves > NT_FONT_MAX_CURVES_PER_GLYPH) {
            NT_BUILD_FAIL("decode_font: glyph has more curves than the widest glyph row holds", "font %s: U+%04X has %u curves, the widest glyph row holds %u -- remove it from the charset", path,
                          codepoints[gi], curves, NT_FONT_MAX_CURVES_PER_GLYPH);
        }
        entry->curve_count = (uint16_t)curves;
        max_curves = curves > max_curves ? curves : max_curves;
        stbtt_FreeShape(&font, shape);
    }
    memcpy(out.data, &header, sizeof(header));
    memcpy(out.data + sizeof(header), entries, table_size);
    // #endregion

    // #region Build log
    {
        char packed_str[16];
        char ttf_str[16];
        char kern_str[16];
        nt_format_size(out.size, packed_str, sizeof(packed_str));
        nt_format_size(file_size, ttf_str, sizeof(ttf_str));
        nt_format_size(outlines_offset - (uint32_t)sizeof(header) - table_size, kern_str, sizeof(kern_str));
        NT_LOG_INFO("  FONT %s: %u glyphs, %s packed (TTF %s) | kerning: %ux%u (%s) | glyph_texels >= %u", path, glyph_count, packed_str, ttf_str, header.kern_rows, header.kern_columns, kern_str,
                    (max_curves * 4U) + 1U);
    }
    // #endregion

    free(entries);
    free(charset_glyph_ids);
    free(codepoints);
    free(file_data);
    *out_data = out.data;
    *out_size = out.size;
    return NT_BUILD_OK;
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
