#ifndef NT_FONT_FORMAT_H
#define NT_FONT_FORMAT_H

#include <stdint.h>

/* Magic: ASCII "FONT" as uint32_t little-endian = 0x544E4F46 */
#define NT_FONT_MAGIC 0x544E4F46
#define NT_FONT_VERSION 5

/*
 * Font asset binary layout. All fields are little-endian.
 *
 *   Offset 0: NtFontAssetHeader (24 bytes)
 *   Offset 24: NtFontGlyphEntry[glyph_count] (24 bytes each)
 *
 *   Per-glyph data blocks follow the glyph entries; nothing after the glyph table is
 *   aligned. Glyphs may share a block, and padding may follow the last one. data_offset
 *   is relative to the start of NtFontAssetHeader. Data block order:
 *
 *     kerns_ptr    = base + data_offset
 *     contours_ptr = kerns_ptr + kern_count * sizeof(NtFontKernEntry)
 *
 *   A kern entry names the right glyph by its position in the glyph table.
 *
 *   Contour data (points, as in TrueType); none at all when curve_count is 0:
 *
 *     uint16_t contour_count
 *
 *     Per contour (contour_count times):
 *       uint16_t point_count
 *       uint8_t  on_curve_flags[ALIGN2(ceil(point_count/8))]
 *           bit=1: on-curve point, bit=0: off-curve (control) point
 *           LSB first; the size is rounded up to an even number of bytes
 *
 *       First point: int16_t x, int16_t y  (absolute coordinates)
 *       Subsequent points (point_count - 1):
 *         varlen dx, varlen dy  (delta from previous point)
 *
 *     Variable-length coordinate encoding:
 *       - If value in [-127, +127]: 1 byte (int8)
 *       - Otherwise: 0x80 sentinel byte + int16 LE (3 bytes total)
 *
 *     Implicit midpoint rule (TrueType convention):
 *       Two consecutive off-curve points imply an on-curve midpoint
 *       between them. The decoder inserts these automatically.
 *
 *     Decoding rules (point sequence → quadratic curves):
 *       - on → on:  LINE segment (promote to degenerate quad: p1 = midpoint)
 *       - on → off → on:  QUAD segment (off-curve = control point)
 *       - on → off → off:  QUAD from on to midpoint(off1, off2), control = off1
 *                           Then continue from midpoint as new on-curve start
 *       - Contour closing: last point connects back to first point
 *
 *     Coordinates are in font design units, y up. Outer contours run clockwise
 *     (negative area), holes counter-clockwise: emboldening relies on it.
 */

/* Sentinel byte for variable-length delta encoding.
 * int8 value -128 (0x80) is reserved; real deltas of -128 use the 3-byte path. */
#define NT_FONT_DELTA_SENTINEL ((uint8_t)0x80)

/* NtFontAssetHeader — 24 bytes. Font-level metadata.
 * Decoration metrics are in font units, baked from the post/OS-2 tables. */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;              /* 0:  NT_FONT_MAGIC ("FONT") */
    uint16_t version;            /* 4:  NT_FONT_VERSION */
    uint16_t glyph_count;        /* 6:  number of NtFontGlyphEntry records */
    uint16_t units_per_em;       /* 8:  font design units per em */
    int16_t ascent;              /* 10: hhea ascent in font units */
    int16_t descent;             /* 12: hhea descent in font units (negative) */
    int16_t line_gap;            /* 14: hhea line gap in font units */
    int16_t underline_position;  /* 16: post.underlinePosition (top of underline, below baseline) */
    int16_t underline_thickness; /* 18: post.underlineThickness */
    int16_t strikeout_position;  /* 20: OS/2.yStrikeoutPosition (top edge, above baseline) */
    int16_t strikeout_size;      /* 22: OS/2.yStrikeoutSize (thickness) */
} NtFontAssetHeader;             /* 24 bytes total */
#pragma pack(pop)
_Static_assert(sizeof(NtFontAssetHeader) == 24, "NtFontAssetHeader must be 24 bytes");

/* NtFontGlyphEntry — 24 bytes. Per-glyph metadata, sorted by codepoint without repeats for bsearch. */
#pragma pack(push, 1)
typedef struct {
    uint32_t codepoint;   /* 0:  Unicode codepoint (bsearch key) */
    uint32_t data_offset; /* 4:  byte offset from NtFontAssetHeader start to per-glyph data */
    int16_t advance;      /* 8:  horizontal advance in font units */
    int16_t bbox_x0;      /* 10: bounding box left in font units */
    int16_t bbox_y0;      /* 12: bounding box bottom in font units */
    int16_t bbox_x1;      /* 14: bounding box right in font units */
    int16_t bbox_y1;      /* 16: bounding box top in font units (bearing_y = bbox_y1) */
    uint16_t curve_count; /* 18: total segments (lines+quads) across all contours */
    uint16_t kern_count;  /* 20: number of kern pairs for this glyph */
    uint8_t _reserved[2]; /* 22: reserved (pad to 24 bytes) */
} NtFontGlyphEntry;       /* 24 bytes total */
#pragma pack(pop)
_Static_assert(sizeof(NtFontGlyphEntry) == 24, "NtFontGlyphEntry must be 24 bytes");

/* NtFontKernEntry — 4 bytes. Kern pair, sorted by right_glyph_index for bsearch. */
#pragma pack(push, 1)
typedef struct {
    uint16_t right_glyph_index; /* 0: index into glyph table (bsearch key, sorted ascending) */
    int16_t value;              /* 2: kern adjustment in font units */
} NtFontKernEntry;              /* 4 bytes total */
#pragma pack(pop)
_Static_assert(sizeof(NtFontKernEntry) == 4, "NtFontKernEntry must be 4 bytes");

/* Curve texels one runtime glyph-cache slot owns (one RGBA16F row). Shared by builder and runtime, so
 * not overridable; 2048 is the WebGL2 guaranteed MAX_TEXTURE_SIZE. */
#define NT_FONT_GLYPH_TEXELS 2048

/* At one band a glyph needs 1 header texel plus at most 4 per curve (one Y- and one X-band copy), so this
 * many curves always fit a slot. The builder rejects more; the runtime sizes its decode buffers by it. */
#define NT_FONT_MAX_CURVES_PER_GLYPH ((NT_FONT_GLYPH_TEXELS - 1) / 4)

/* A contour of N curves has at most 2N+1 points before its closing point folds, so the curve cap bounds
 * the per-contour point buffers of builder and runtime. */
#define NT_FONT_MAX_POINTS_PER_CONTOUR ((2 * NT_FONT_MAX_CURVES_PER_GLYPH) + 1)

/* Bytes of on_curve_flags for n points: ceil(n/8), rounded up to even */
#define NT_FONT_BITMASK_BYTES(n) ((((uint32_t)(n) + 15U) / 8U) & ~1U)

#endif /* NT_FONT_FORMAT_H */
