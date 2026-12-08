#ifndef NT_BUILDER_H
#define NT_BUILDER_H

#include "nt_basisu_codec.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "hash/nt_hash.h"
#include "nt_atlas_format.h" /* NT_ATLAS_XFORM_* stored transform values */
#include "nt_build_assert.h"
#include "nt_font_format.h"       /* NtFontAssetHeader, NtFontGlyphEntry, etc. */
#include "nt_mesh_format.h"       /* nt_stream_type_t */
#include "nt_texture_format.h"    /* nt_texture_pixel_format_t */
#include "nt_vertex_locations.h"  /* NT_LOC_* for NtStreamLayout.location */
#include "skeletal/nt_skeletal.h" /* nt_skeletal_skeleton_t, nt_skin_binding_t */

/* A logged content diagnostic followed by the fatal assert; msg is the assert text tests match on. */
#define NT_BUILD_FAIL(msg, ...)                                                                                                                                                                        \
    do {                                                                                                                                                                                               \
        NT_LOG_ERROR(__VA_ARGS__);                                                                                                                                                                     \
        NT_BUILD_ASSERT(0 && msg);                                                                                                                                                                     \
    } while (0)

/* Build limits (game can override before including this header) */
#ifndef NT_BUILD_MAX_ASSETS
#define NT_BUILD_MAX_ASSETS 1024
#endif
/* Committed atlases per context — sized for the stats array. Tracks the asset
 * ceiling so raising NT_BUILD_MAX_ASSETS can never make stats the lower limit. */
#ifndef NT_BUILD_MAX_ATLASES
#define NT_BUILD_MAX_ATLASES NT_BUILD_MAX_ASSETS
#endif
#ifndef NT_BUILD_MAX_VERTICES
#define NT_BUILD_MAX_VERTICES 65536
#endif
#ifndef NT_BUILD_MAX_INDICES
#define NT_BUILD_MAX_INDICES (65536 * 3)
#endif
#ifndef NT_BUILD_MAX_TEXTURE_SIZE
#define NT_BUILD_MAX_TEXTURE_SIZE 4096
#endif

/* Return codes */
typedef enum {
    NT_BUILD_OK = 0,
    NT_BUILD_ERR_IO = 1,
    NT_BUILD_ERR_VALIDATION = 2,
    NT_BUILD_ERR_FORMAT = 3,
    NT_BUILD_ERR_LIMIT = 4,
    NT_BUILD_ERR_DUPLICATE = 5,
} nt_build_result_t;

/* Content-error channel. NT_BUILD_MAX_ERRORS is a fixed library-build-time
 * constant sizing the internal opaque-context accumulator (no public struct
 * embeds it). A consumer header-level #define has no effect on the compiled
 * static library — change it here and rebuild the builder. */
#define NT_BUILD_MAX_ERRORS 256
/* ABI-locked: nt_build_error_t below embeds this and the record crosses the
 * library boundary by value, so it must match the compiled library exactly.
 * Never override it — a mismatch corrupts nt_builder_get_errors() indexing. */
#define NT_BUILD_ERR_NAME_MAX 128

/* Closed set of content-dependent failure kinds. Compiler-checked switch,
   stable contract — never a hash (that idiom is for open sets like resource ids). */
typedef enum {
    NT_BUILD_ERR_KIND_NONE = 0,
    NT_BUILD_ERR_KIND_CORRUPT_IMAGE = 1,
    NT_BUILD_ERR_KIND_ZERO_DIM = 2,
    NT_BUILD_ERR_KIND_IMAGE_TOO_LARGE = 3,
    NT_BUILD_ERR_KIND_ATLAS_TRANSPARENT_AFTER_TRIM = 4,
    NT_BUILD_ERR_KIND_ATLAS_SLICE9_TOO_BIG = 5,
    NT_BUILD_ERR_KIND_ATLAS_CONTOUR_VERTEX_OVERFLOW = 7,
    NT_BUILD_ERR_KIND_ATLAS_DUPLICATE_REGION_NAME = 8,
    NT_BUILD_ERR_KIND_ATLAS_TOO_MANY_REGIONS = 9,
    NT_BUILD_ERR_KIND_ATLAS_SPRITE_TOO_LARGE = 10,
    NT_BUILD_ERR_KIND_ATLAS_TRIM_OFFSET_OVERFLOW = 11,
    NT_BUILD_ERR_KIND_ATLAS_PAGES_EXHAUSTED = 12,
    NT_BUILD_ERR_KIND_ATLAS_UNFITTABLE = 13,
    NT_BUILD_ERR_KIND_HDR_IMAGE = 14, /* an HDR (.hdr) image where only LDR is accepted */
} nt_build_error_kind;

/* Pure-data error detail. Names are COPIED into fixed buffers, never
   pointers — sprite names are freed in pipeline_cleanup, a pointer would dangle.
   Long names retain both ends plus a stable hash so diagnostics stay identifiable. */
typedef struct {
    nt_build_error_kind kind;
    char atlas[NT_BUILD_ERR_NAME_MAX];
    char sprite[NT_BUILD_ERR_NAME_MAX];
    uint32_t w, h;
    uint32_t padding, margin, max_size;
    uint32_t detail_a, detail_b; /* per-kind extras */
} nt_build_error_t;

/* Explicit stream layout -- game declares which glTF attributes to extract */
typedef struct {
    const char *gltf_name;     /* glTF attribute, e.g. "POSITION", "TEXCOORD_0" */
    nt_stream_type_t type;     /* target type in output (may differ from glTF) */
    uint8_t count;             /* components per vertex in the pack (1-4) */
    bool normalized;           /* true = normalize to [0,1] or [-1,1] in runtime */
    uint8_t source_components; /* 0 = source must have exactly `count` components (default).
                                * 1-4 = source must have exactly this many; the leading `count`
                                * are packed, the rest dropped (e.g. VEC4 COLOR_0 -> RGB).
                                * Narrowing is declared explicitly so a genuine source/layout
                                * mismatch still fails the build. `count` may not exceed it.
                                * Computed (MikkTSpace) tangents have 4 source components. Narrowing
                                * affects only the pack: builder computations always read full
                                * source-width data. */
    uint8_t location;          /* vertex attribute location the stream feeds, < NT_LOC_VERTEX_END; use NT_LOC_* */
} NtStreamLayout;

/* Shader stage hint for add_shader */
typedef enum {
    NT_BUILD_SHADER_VERTEX = 0,
    NT_BUILD_SHADER_FRAGMENT = 1,
} nt_build_shader_stage_t;

/* Tangent provenance for scene mesh extraction. The LAYOUT expresses tangent
 * presence (a TANGENT stream or not); the mode only says where its data comes
 * from. Scene API only -- add_mesh reads TANGENT from the glTF and asserts on
 * any other mode. */
typedef enum {
    NT_TANGENT_AUTO = 0,    /* extract from glTF if present, compute MikkTSpace if not */
    NT_TANGENT_COMPUTE = 1, /* always compute via MikkTSpace (ignore glTF tangents) */
    NT_TANGENT_REQUIRE = 2, /* error if glTF doesn't have tangents */
} nt_tangent_mode_t;

/* Mesh options for add_mesh and scene mesh extraction */
typedef struct {
    const NtStreamLayout *layout;
    uint32_t stream_count;
    nt_tangent_mode_t tangent_mode;
    const char *mesh_name;     /* select mesh by name in multi-mesh glb (NULL = not used) */
    uint32_t mesh_index;       /* select mesh by index (only when use_mesh_index is true) */
    bool use_mesh_index;       /* true = select by mesh_index */
    const char *resource_name; /* optional rid suffix override (NULL = auto) */
} nt_mesh_opts_t;

/* Font options for add_font */
typedef struct {
    const char *charset;          /* UTF-8 string of characters to include (required, NULL = assert) */
    const char *resource_name;    /* optional resource_id override (NULL = derive from path) */
    uint16_t target_units_per_em; /* rescale metrics to this UPM (0 = natural); set = max member UPM for merged fallback */
} nt_font_opts_t;

/* Printable ASCII charset (U+0020-U+007E, 95 characters) */
#define NT_CHARSET_ASCII " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~"

/* --- glTF scene types (parse/inspect/extract) --- */

typedef struct {
    uint32_t diffuse_index;  /* index into scene.textures[], UINT32_MAX if none */
    uint32_t normal_index;   /* index into scene.textures[], UINT32_MAX if none */
    uint32_t specular_index; /* index into scene.textures[], UINT32_MAX if none */
    float base_color[4];     /* base color factor from glTF material */
    float alpha_cutoff;      /* alpha cutoff for alpha test materials */
    bool double_sided;
    const char *name; /* material name from glTF (NULL if unnamed) */
} nt_glb_material_t;

typedef struct {
    const uint8_t *data;   /* raw image data pointer (from glb buffer) */
    uint32_t size;         /* image data size in bytes */
    const char *name;      /* image name or URI from glTF */
    const char *mime_type; /* e.g. "image/png", "image/jpeg" */
} nt_glb_texture_t;

typedef struct {
    uint32_t primitive_count;
    uint32_t material_index; /* glTF material index, UINT32_MAX if none */
    const char *name;
} nt_glb_mesh_t;

typedef struct {
    float transform[16]; /* world transform mat4 */
    uint32_t parent;     /* index into scene.nodes[], UINT32_MAX if root */
    uint32_t mesh_index; /* index into scene.meshes[], UINT32_MAX if no mesh */
    uint32_t skin_index; /* index into the glTF skins, UINT32_MAX if no skin */
    const char *name;    /* node name from glTF (NULL if unnamed) */
} nt_glb_node_t;

typedef struct {
    nt_glb_mesh_t *meshes;
    uint32_t mesh_count;
    nt_glb_material_t *materials;
    uint32_t material_count;
    nt_glb_texture_t *textures;
    uint32_t texture_count;
    nt_glb_node_t *nodes;
    uint32_t node_count;
    void *_internal; /* opaque cgltf_data pointer */
} nt_glb_scene_t;

/* Opaque builder context */
typedef struct NtBuilderContext NtBuilderContext;
typedef struct NtAtlasBuild NtAtlasBuild;

/* --- Content-error channel (see nt_build_error_t above) ---
 * get_errors exposes errors from failed atlas commits. Commit order is stable;
 * add order is stable within each transaction. format renders one line on demand.
 *
 * The returned pointer is a BORROWED, READ-ONLY view into the context: the
 * caller must NOT free it, and it is valid only until nt_builder_free_pack()
 * (dangles afterward). ctx must be non-NULL; the returned data is valid when
 * *out_count > 0; out_count may be NULL. */
const nt_build_error_t *nt_builder_get_errors(const NtBuilderContext *ctx, uint32_t *out_count);
/* True if the accumulator hit NT_BUILD_MAX_ERRORS and dropped further errors —
 * the returned list is then a capped prefix, not the complete set. ctx non-NULL. */
bool nt_builder_errors_truncated(const NtBuilderContext *ctx);
/* err and buf must be non-NULL; len == 0 writes nothing. */
void nt_build_error_format(const nt_build_error_t *err, char *buf, size_t len);

/* --- Per-atlas dedup statistics ---
 * A counter exists because the exact/D4 stage split and the saved area cannot be
 * recovered from the packed atlas; only the placement count can. */
typedef struct {
    uint32_t sprites;              /* sprites in the transaction */
    uint32_t placements;           /* distinct packed rectangles */
    uint32_t folds_exact;          /* aliases folded at relative transform identity */
    uint32_t folds_d4;             /* aliases folded through a non-identity D4 transform */
    uint64_t area_saved_px;        /* summed post-trim area of every alias */
    uint32_t vertex_blocks_shared; /* vertex+index blocks folded by byte equality */
    bool cache_hit;                /* placements came from the atlas cache, not the packer */
} nt_atlas_stats_t;

/* One entry per successfully committed atlas, in commit order (a failed commit
 * publishes none). The returned pointer is a BORROWED, READ-ONLY view into the
 * context — the caller must NOT free it, and it is valid only until
 * nt_builder_free_pack() (dangles afterward); never read it off the NtAtlasBuild
 * handle, which commit frees. ctx must be non-NULL; the returned data is valid
 * when *out_count > 0; out_count may be NULL. Commits past NT_BUILD_MAX_ATLASES
 * fail the always-on NT_BUILD_ASSERT; only a consumer that overrides the assert
 * macro away gets the record silently dropped instead. */
const nt_atlas_stats_t *nt_builder_get_atlas_stats(const NtBuilderContext *ctx, uint32_t *out_count);

/* --- Texture options (game controls format and resize per-texture) --- */

/* Where a texture's mip chain comes from. NONE and RUNTIME store level 0 only;
 * RUNTIME also sets NT_TEXTURE_FLAG_GEN_MIPMAPS and needs a format the GPU can
 * render to (uncompressed, not SRGB8 or RGB9E5). BAKED stores the full chain. A mipmap
 * filter_min with NONE asserts; a material override to a mipmap filter on
 * a NONE texture samples level 0. */
typedef enum {
    NT_TEX_MIPS_NONE = 0,
    NT_TEX_MIPS_RUNTIME = 1,
    NT_TEX_MIPS_BAKED = 2,
} nt_tex_mips_t;

/* What RGB holds. COLOR picks the ETC1S perceptual metric, DATA its linear one;
 * UASTC LDR and uncompressed textures give the same bytes for both. NORMAL is a
 * tangent-space unit vector (c * 2 - 1): linear metric, renormalized on a resized
 * level 0 and on every mip, and RG8 rebuilds Z from XY. sRGB formats require COLOR. */
typedef enum {
    NT_TEX_RGB_COLOR = 0,
    NT_TEX_RGB_DATA = 1,
    NT_TEX_RGB_NORMAL = 2,
} nt_tex_rgb_t;

/* What A means. STRAIGHT and PREMULTIPLIED filter RGB alpha-weighted; STRAIGHT
 * also fills the RGB of near-transparent texels with nearby visible colour, so
 * bilinear and GPU mips never pull in black. PREMULTIPLIED premultiplies each
 * stored level (RGBA8 only) and fills only with alpha_cutoff, whose coverage
 * scaling would bring near-transparent colour into view. DATA filters alpha as an independent channel and
 * keeps RGB under A=0. Formats without alpha store opaque texels, so `alpha`
 * has no effect on them. */
typedef enum {
    NT_TEX_ALPHA_STRAIGHT = 0,
    NT_TEX_ALPHA_PREMULTIPLIED = 1,
    NT_TEX_ALPHA_DATA = 2,
} nt_tex_alpha_t;

/* BOX is an area average with no ringing, valid for every format. MITCHELL is a
 * quality downscale at any ratio with a little ringing. KAISER is the sharpest and
 * is for opaque colour only: it requires rgb COLOR and a format without alpha.
 * RGB9E5 takes BOX only. */
typedef enum {
    NT_TEX_FILTER_BOX = 0,
    NT_TEX_FILTER_MITCHELL = 1,
    NT_TEX_FILTER_KAISER = 2,
} nt_tex_filter_t;

/* How the builder resizes, mips and encodes a texture's pixels. Zero (BOX
 * everywhere) is valid for every format; the presets set the recommended values. */
typedef struct {
    nt_tex_rgb_t rgb;
    nt_tex_alpha_t alpha;
    nt_tex_filter_t resize_filter; /* level 0 to max_size: any downscale, and a short side under 4 grows to 4 */
    nt_tex_filter_t mip_filter;    /* levels 1..N, 2:1; anything but BOX requires mips BAKED */
    float alpha_cutoff;            /* 0 = off. The shader's alpha-test threshold in [0, 1]: every mip gets the
                                    * attainable coverage closest to level 0's at it. Requires a format with
                                    * alpha and mips BAKED. */
} nt_tex_process_t;

static inline nt_tex_process_t nt_tex_process_color(void) {
    return (nt_tex_process_t){.rgb = NT_TEX_RGB_COLOR, .alpha = NT_TEX_ALPHA_STRAIGHT, .resize_filter = NT_TEX_FILTER_MITCHELL, .mip_filter = NT_TEX_FILTER_BOX};
}
static inline nt_tex_process_t nt_tex_process_data(void) {
    return (nt_tex_process_t){.rgb = NT_TEX_RGB_DATA, .alpha = NT_TEX_ALPHA_DATA, .resize_filter = NT_TEX_FILTER_BOX, .mip_filter = NT_TEX_FILTER_BOX};
}
static inline nt_tex_process_t nt_tex_process_normal(void) {
    return (nt_tex_process_t){.rgb = NT_TEX_RGB_NORMAL, .alpha = NT_TEX_ALPHA_DATA, .resize_filter = NT_TEX_FILTER_MITCHELL, .mip_filter = NT_TEX_FILTER_BOX};
}

typedef struct {
    nt_texture_pixel_format_t format; /* output pixel format; 0 resolves to NT_TEXTURE_FORMAT_RGBA8. RGB9E5 = HDR, needs an HDR source */
    uint32_t max_size;                /* 0 = no resize, otherwise a multiple of 4: level 0 fits max(w,h) to it with
                                       * process.resize_filter, the shorter side rounded down to a multiple of 4,
                                       * at least 4 */
    nt_basisu_encode_opts_t compress; /* NONE = raw/uncompressed */
    nt_tex_process_t process;         /* default nt_tex_process_color() */
    /* Baked sampler defaults; materials may override them per binding. */
    nt_texture_default_filter_t filter_min; /* default: LINEAR_MIPMAP_LINEAR */
    nt_texture_default_filter_t filter_mag; /* default: LINEAR (NEAREST or LINEAR only) */
    nt_texture_default_wrap_t wrap_u;       /* default: REPEAT */
    nt_texture_default_wrap_t wrap_v;       /* default: REPEAT */
    nt_tex_mips_t mips;                     /* default RUNTIME; zero-init NONE. Basis, SRGB8 and RGB9E5 need BAKED or NONE. */
} nt_tex_opts_t;

static inline nt_tex_opts_t nt_tex_opts_defaults(void) {
    return (nt_tex_opts_t){
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .max_size = 0,
        .compress = {0},
        .process = nt_tex_process_color(),
        .filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR_MIPMAP_LINEAR,
        .filter_mag = NT_TEXTURE_DEFAULT_FILTER_LINEAR,
        .wrap_u = NT_TEXTURE_DEFAULT_WRAP_REPEAT,
        .wrap_v = NT_TEXTURE_DEFAULT_WRAP_REPEAT,
        .mips = NT_TEX_MIPS_RUNTIME,
    };
}

/* --- Compression presets (5 levels: lowest → highest) --- */

/* ETC1S: variable-rate, smaller files, good for diffuse/color.
 * Basis defaults: quality=128, endpoint_rdo=1.5, selector_rdo=1.25
 * quality: 1-255 (encode effort). RDO: block merging for smaller files (0 = off). */
static inline nt_basisu_encode_opts_t nt_tex_compress_etc1s_lowest(void) {
    return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_ETC1S, .etc1s = {.quality = 1, .endpoint_rdo_threshold = 1.5F, .selector_rdo_threshold = 1.25F}};
}
static inline nt_basisu_encode_opts_t nt_tex_compress_etc1s_low(void) {
    return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_ETC1S, .etc1s = {.quality = 64, .endpoint_rdo_threshold = 1.5F, .selector_rdo_threshold = 1.25F}};
}
static inline nt_basisu_encode_opts_t nt_tex_compress_etc1s_default(void) {
    return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_ETC1S, .etc1s = {.quality = 128, .endpoint_rdo_threshold = 1.5F, .selector_rdo_threshold = 1.25F}};
}
static inline nt_basisu_encode_opts_t nt_tex_compress_etc1s_high(void) {
    return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_ETC1S, .etc1s = {.quality = 200, .endpoint_rdo_threshold = 1.5F, .selector_rdo_threshold = 1.25F}};
}
static inline nt_basisu_encode_opts_t nt_tex_compress_etc1s_highest(void) {
    return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_ETC1S, .etc1s = {.quality = 255, .endpoint_rdo_threshold = 0.0F, .selector_rdo_threshold = 0.0F}};
}

/* UASTC: fixed-rate GPU blocks, higher quality. RDO makes blocks similar for better gzip/zstd.
 * Basis defaults: pack_level=2, rdo_lambda=1.0, dict_size=32768 (set in encoder).
 * pack_level: 0-4 (mode search depth). rdo_lambda: 0 = off. */
static inline nt_basisu_encode_opts_t nt_tex_compress_uastc_lowest(void) { return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_UASTC_LDR, .uastc = {.pack_level = 0, .rdo_lambda = 2.0F}}; }
static inline nt_basisu_encode_opts_t nt_tex_compress_uastc_low(void) { return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_UASTC_LDR, .uastc = {.pack_level = 1, .rdo_lambda = 1.5F}}; }
static inline nt_basisu_encode_opts_t nt_tex_compress_uastc_default(void) { return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_UASTC_LDR, .uastc = {.pack_level = 2, .rdo_lambda = 1.0F}}; }
static inline nt_basisu_encode_opts_t nt_tex_compress_uastc_high(void) { return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_UASTC_LDR, .uastc = {.pack_level = 3, .rdo_lambda = 0.5F}}; }
static inline nt_basisu_encode_opts_t nt_tex_compress_uastc_highest(void) { return (nt_basisu_encode_opts_t){.codec = NT_BASISU_CODEC_UASTC_LDR, .uastc = {.pack_level = 4, .rdo_lambda = 0.0F}}; }

/* --- Atlas options (nt_atlas_begin configuration) --- */

/* Per-sprite silhouette mode for the atlas packer.
 *
 * Ordered by packing density and geometry-stage cost (both grow with the value):
 *
 *   RECT             fastest, worst pack density
 *   CONVEX_HULL      medium — convex hull builder only
 *   CONCAVE_CONTOUR  densest, slowest — contour trace + RDP + multi-strategy
 *
 * AABB edge extrude (opts.extrude > 0) is only valid for RECT. Non-RECT modes
 * must use padding instead, since the pack polygon reserves space for the
 * silhouette envelope, not for the full trim rect extrude band. */
typedef enum {
    NT_ATLAS_SHAPE_RECT = 0,
    NT_ATLAS_SHAPE_CONVEX_HULL = 1,
    NT_ATLAS_SHAPE_CONCAVE_CONTOUR = 2,
} nt_atlas_shape_t;

/* D4 transform mask bits — bit i permits stored transform value NT_ATLAS_XFORM_i.
 * Identity is the implicit floor (always permitted regardless of the mask). */
#define NT_ATLAS_TRANSFORM_IDENTITY (1U << NT_ATLAS_XFORM_IDENTITY)
#define NT_ATLAS_TRANSFORM_FLIP_H (1U << NT_ATLAS_XFORM_FLIP_H)
#define NT_ATLAS_TRANSFORM_FLIP_V (1U << NT_ATLAS_XFORM_FLIP_V)
#define NT_ATLAS_TRANSFORM_ROT180 (1U << NT_ATLAS_XFORM_ROT180)
#define NT_ATLAS_TRANSFORM_TRANSPOSE (1U << NT_ATLAS_XFORM_TRANSPOSE)
#define NT_ATLAS_TRANSFORM_ROT90 (1U << NT_ATLAS_XFORM_ROT90)
#define NT_ATLAS_TRANSFORM_ROT270 (1U << NT_ATLAS_XFORM_ROT270)
#define NT_ATLAS_TRANSFORM_ANTITRANSPOSE (1U << NT_ATLAS_XFORM_ANTITRANSPOSE)

/* Mask presets. IDENTITY_ROT90 matches formats with one rotated-region flag. */
#define NT_ATLAS_TRANSFORMS_ALL 0xFFU
#define NT_ATLAS_TRANSFORMS_IDENTITY NT_ATLAS_TRANSFORM_IDENTITY
#define NT_ATLAS_TRANSFORMS_IDENTITY_ROT90 (NT_ATLAS_TRANSFORM_IDENTITY | NT_ATLAS_TRANSFORM_ROT90)
#define NT_ATLAS_TRANSFORMS_ROTATIONS (NT_ATLAS_TRANSFORM_IDENTITY | NT_ATLAS_TRANSFORM_ROT90 | NT_ATLAS_TRANSFORM_ROT180 | NT_ATLAS_TRANSFORM_ROT270)
#define NT_ATLAS_TRANSFORMS_FLIPS (NT_ATLAS_TRANSFORM_IDENTITY | NT_ATLAS_TRANSFORM_FLIP_H | NT_ATLAS_TRANSFORM_FLIP_V | NT_ATLAS_TRANSFORM_ROT180)

typedef struct {
    nt_basisu_encode_opts_t compress; /* NONE = raw/uncompressed */
    nt_texture_pixel_format_t format; /* output pixel format; 0 resolves to NT_TEXTURE_FORMAT_RGBA8 */
    uint32_t max_size;                /* max atlas page dimension, a multiple of 4 (default: 2048) */
    uint32_t padding;                 /* extra spacing between sprites after extrude (default: 2) */
    uint32_t margin;                  /* atlas edge margin (default: 0) */
    uint32_t extrude;                 /* AABB edge duplication count, <= max_size. Must be 0 unless shape is RECT. */
    uint8_t alpha_threshold;          /* alpha >= this = opaque for trimming (default: 1; 0 retains every pixel — no trim, transparent RGB composed) */
    uint8_t max_vertices; /* max polygon vertices per region — range 4..16 (default 8; 3 asserts — a triangle cannot cover a full-perimeter mask; 16 hard cap: downstream stack arrays limit to 32) */
    float max_added_area_percent; /* max simplification-added area relative to retained-pixel area (default: 10%) */
    nt_atlas_shape_t shape;       /* silhouette mode (default: NT_ATLAS_SHAPE_CONCAVE_CONTOUR) */
    uint8_t allowed_transforms;   /* D4 transform mask (NT_ATLAS_TRANSFORM_* bits); identity is the implicit floor.
                                   * 0xFF = all 8 orientations (default), 0x01 = identity only.
                                   * A 0x00 zero-init behaves as identity-only. Bit i permits stored value i. */
    bool power_of_two;            /* round atlas dims to POT; max_size must then be a power of two (default: true) */
    bool debug_png;               /* write debug atlas page PNGs (default: false) */
    nt_tex_process_t process;     /* page processing; default {.alpha = PREMULTIPLIED}, which keeps bilinear
                                   * filtering correct at sprite gaps. Pages are never resized. */
    float pixels_per_unit;        /* Atlas-level scale: source pixels per world unit.
                                   * 1.0F = 1 source pixel per unit (default). The builder bakes its inverse
                                   * into source-space positions and stores it in the atlas header.
                                   * Proportional source dimensions and PPU preserve the rendered size.
                                   * PPU and its inverse must be positive and finite; scaled positions and
                                   * source dimensions must fit finite float. Metadata cannot override it. */
    /* Default sampler state baked into the atlas page texture's V3 header
     * (NtTextureAssetHeader.default_*). The activator creates a sampler from
     * these and binds it alongside the texture; materials may override per
     * texture binding. Use NEAREST/no-mips for crisp pixel art atlases,
     * LINEAR_MIPMAP_LINEAR for downscaled illustration atlases. */
    nt_texture_default_filter_t filter_min; /* default: LINEAR_MIPMAP_LINEAR */
    nt_texture_default_filter_t filter_mag; /* default: LINEAR (NEAREST or LINEAR only) */
    nt_texture_default_wrap_t wrap_u;       /* default: REPEAT */
    nt_texture_default_wrap_t wrap_v;       /* default: REPEAT */
    nt_tex_mips_t mips;                     /* default RUNTIME; Basis and SRGB8 pages need BAKED or NONE. See nt_tex_mips_t. */
    bool dedup;                             /* fold sprites with identical content onto one placement (default: true).
                                             * A 0x00 zero-init therefore means dedup OFF — same trade-off as allowed_transforms. */
} nt_atlas_opts_t;

/* Default atlas options */
static inline nt_atlas_opts_t nt_atlas_opts_defaults(void) {
    return (nt_atlas_opts_t){
        .compress = {0},
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .max_size = 2048,
        .padding = 2,
        .margin = 0,
        .extrude = 0,
        .alpha_threshold = 1,
        .max_added_area_percent = 10.0F,
        .max_vertices = 8,
        .shape = NT_ATLAS_SHAPE_CONCAVE_CONTOUR,
        .allowed_transforms = NT_ATLAS_TRANSFORMS_ALL,
        .power_of_two = true,
        .debug_png = false,
        .pixels_per_unit = 1.0F, /* 1 source pixel == 1 world unit by default */
        .filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR_MIPMAP_LINEAR,
        .filter_mag = NT_TEXTURE_DEFAULT_FILTER_LINEAR,
        .wrap_u = NT_TEXTURE_DEFAULT_WRAP_REPEAT,
        .wrap_v = NT_TEXTURE_DEFAULT_WRAP_REPEAT,
        .mips = NT_TEX_MIPS_RUNTIME,
        .dedup = true,
        .process = {.alpha = NT_TEX_ALPHA_PREMULTIPLIED},
    };
}

/* --- Atlas sprite options (per-sprite, passed to nt_atlas_add*) --- */

/* Per-sprite shape overrides (0 = use atlas default). NOTE: 1-based — a different
 * enum domain than the 0-based atlas-level nt_atlas_shape_t; never compare across. */
#define NT_ATLAS_SPRITE_SHAPE_RECT 1
#define NT_ATLAS_SPRITE_SHAPE_CONVEX 2
#define NT_ATLAS_SPRITE_SHAPE_CONCAVE 3

/* Per-sprite dedup override (0 = use atlas dedup). */
#define NT_ATLAS_SPRITE_DEDUP_ON 1
#define NT_ATLAS_SPRITE_DEDUP_OFF 2

/* Per-sprite opts struct for nt_atlas_add / nt_atlas_add_raw / nt_atlas_add_glob.
 *
 * Common pattern: construct via nt_atlas_sprite_opts_defaults() and override
 * the fields you care about. Designated-initialiser compound literals
 * ({ .origin_y = 1.0F }) ZERO-init unset fields — this gives origin_x=0, not
 * the default 0.5. Always start from the defaults function for partial
 * overrides, or set every field explicitly in the literal.
 *
 * Slice9: non-zero borders auto-force shape=RECT and an identity-only transform
 * mask at geometry/pack time. allowed_transforms must be 0 or IDENTITY on a
 * slice9 sprite — any other mask asserts (caller bug).
 *
 * Dedup: the tri-state dedup override decides this sprite's placement sharing
 * on its own; OFF guarantees a private placement even when the atlas dedups. */
typedef struct {
    /* Optional region name.
     *   nt_atlas_add:      NULL = derive from file path (basename with extension)
     *   nt_atlas_add_raw:  required (NT_BUILD_ASSERT — no path to derive from)
     *   nt_atlas_add_glob: MUST be NULL — each matched file derives its own name
     *                   (asserts otherwise to prevent name collisions across the glob) */
    const char *name;

    /* Pivot point normalized over source image dimensions (pre-trim).
     * (0.5, 0.5) = image centre (default), (0.5, 1.0) = bottom-centre (character feet),
     * (0.0, 0.0) = top-left corner. Values outside [0, 1] are allowed — pivots may lie
     * outside the frame for weapons, effects, or motion-stabilised sprites. Must be
     * finite (no NaN/inf, asserted). Runtime: pivot_px = origin * source_wh.
     *
     * Source-space (not trim-space) is used so animated sprites with varying
     * per-frame trim bounds have a stable pivot across frames. */
    float origin_x;
    float origin_y;

    /* Slice9 borders in pixels (0 = no slice9). */
    uint16_t slice9_left;
    uint16_t slice9_right;
    uint16_t slice9_top;
    uint16_t slice9_bottom;

    /* Per-sprite overrides (0 = use atlas default). */
    uint8_t shape;              /* 0 = atlas default, NT_ATLAS_SPRITE_SHAPE_RECT/CONVEX/CONCAVE */
    uint8_t allowed_transforms; /* 0 = inherit atlas mask; non-zero replaces it (identity floor still applies) */
    uint8_t max_vertices;       /* 0 = atlas default, else 4..16 */
    uint8_t margin;             /* 0 = atlas default; raise-only — a value below the atlas margin is clamped up */
    /* 0 = inherit atlas default. A non-zero value sets THIS sprite's edge bleed
     * (RECT only) and may be smaller OR larger than the atlas extrude. A zero
     * bleed cannot be expressed per-sprite (0 means inherit). Effective extrude,
     * whether inherited or overridden, requires the effective shape to be RECT.
     * The packing footprint reserves room for max(this, atlas extrude). */
    uint8_t extrude;
    float max_added_area_percent;    /* finite and non-negative; used only when presence is true */
    uint8_t alpha_threshold;         /* used only when presence is true; 0 retains every pixel */
    bool has_max_added_area_percent; /* false = inherit atlas value; true preserves an explicit 0% */
    bool has_alpha_threshold;        /* false = inherit atlas value; true preserves an explicit 0 */
    /* 0 = inherit atlas dedup, NT_ATLAS_SPRITE_DEDUP_ON = share a placement with
     * matching content, NT_ATLAS_SPRITE_DEDUP_OFF = guaranteed private placement
     * (never aliases onto another sprite and never becomes an alias target). */
    uint8_t dedup;
} nt_atlas_sprite_opts_t;

/* Default per-sprite opts — centre pivot, name derived from path. */
static inline nt_atlas_sprite_opts_t nt_atlas_sprite_opts_defaults(void) {
    return (nt_atlas_sprite_opts_t){
        .name = NULL,
        .origin_x = 0.5F,
        .origin_y = 0.5F,
    };
}

/* --- Core API ---
 * Lifecycle: start_pack → add_* → finish_pack → free_pack.
 * Caller must always call free_pack when done, whether finish succeeded or not.
 */
NtBuilderContext *nt_builder_start_pack(const char *output_path);
nt_build_result_t nt_builder_finish_pack(NtBuilderContext *ctx);
void nt_builder_free_pack(NtBuilderContext *ctx);

/* --- Asset addition (single file, opts can be NULL = defaults) --- */
void nt_builder_add_mesh(NtBuilderContext *ctx, const char *path, const nt_mesh_opts_t *opts);
void nt_builder_add_texture(NtBuilderContext *ctx, const char *path, const nt_tex_opts_t *opts);
void nt_builder_add_texture_from_memory(NtBuilderContext *ctx, const uint8_t *data, uint32_t size, const char *resource_id, const nt_tex_opts_t *opts);
/* RGBA8 pixels for every LDR format. */
void nt_builder_add_texture_raw(NtBuilderContext *ctx, const uint8_t *rgba_pixels, uint32_t width, uint32_t height, const char *resource_id, const nt_tex_opts_t *opts);
/* Linear RGB float32 pixels (12 bytes each) for format RGB9E5, finite and in [0, 65216]. */
void nt_builder_add_texture_raw_f32(NtBuilderContext *ctx, const float *rgb_pixels, uint32_t width, uint32_t height, const char *resource_id, const nt_tex_opts_t *opts);
void nt_builder_add_shader(NtBuilderContext *ctx, const char *path, nt_build_shader_stage_t stage);
void nt_builder_add_font(NtBuilderContext *ctx, const char *path, const nt_font_opts_t *opts);

/* --- Asset roots (search paths for #include and file lookup) --- */
#ifndef NT_BUILD_MAX_ASSET_ROOTS
#define NT_BUILD_MAX_ASSET_ROOTS 8
#endif
nt_build_result_t nt_builder_add_asset_root(NtBuilderContext *ctx, const char *path);

/* --- Batch addition (glob patterns) --- */
void nt_builder_add_meshes(NtBuilderContext *ctx, const char *pattern, const nt_mesh_opts_t *opts);
void nt_builder_add_textures(NtBuilderContext *ctx, const char *pattern, const nt_tex_opts_t *opts);
void nt_builder_add_shaders(NtBuilderContext *ctx, const char *pattern, nt_build_shader_stage_t stage);
void nt_builder_add_fonts(NtBuilderContext *ctx, const char *pattern, const nt_font_opts_t *opts);

/* --- Rename (change resource_id key, keep source file) --- */
void nt_builder_rename(NtBuilderContext *ctx, const char *old_path, const char *new_path);

/* --- Scene API (parse/inspect/extract multi-mesh glTF) --- */
nt_build_result_t nt_builder_parse_glb_scene(nt_glb_scene_t *scene, const char *path);
void nt_builder_add_scene_mesh(NtBuilderContext *ctx, const nt_glb_scene_t *scene, uint32_t mesh_index, uint32_t primitive_index, const char *resource_id, const nt_mesh_opts_t *opts);
void nt_builder_free_glb_scene(nt_glb_scene_t *scene);

/* --- Blob API (generic binary data asset) --- */
void nt_builder_add_blob(NtBuilderContext *ctx, const void *data, uint32_t size, const char *resource_id);

/* --- Skeletal API (NSKL skeleton, NSKN skin binding, NANM clip) ---
 *
 * The glTF importers below are the producers of skin bindings and clips; a
 * skeleton may also come from procedural code through nt_builder_add_skeleton,
 * which encodes and registers in one step, like add_blob. The hand-built
 * binding and clip entry points are builder-internal (nt_builder_internal.h).
 *
 * Every rule of the wire format is an invariant of the importer that produced
 * the data, so a violation aborts through NT_BUILD_ASSERT after a logged
 * diagnostic instead of returning a code (skeletal spec, Builder, codec, wire
 * formats). */

/* One imported rig out of one glTF skin. The joints are every node on the
 * paths from the scene root of the joints' hierarchy to each skin joint,
 * identity wrappers included, in preorder; a matrix node's rest pose is its
 * decomposed local matrix, and a matrix that is not T*R*S is a content error.
 * Every array lives in storage until nt_builder_free_rig. The rig keeps the
 * scene it was built from for the mesh and binding exports; a clip may come
 * from another scene whose animated nodes carry the same names and parents.
 * The scene outlives the rig. */
typedef struct {
    const nt_glb_scene_t *scene;
    nt_skeletal_skeleton_t skeleton; /* rig_compat_id filled by the import */
    const uint16_t *palette_joint;   /* skin joint p -> rig joint (the binding's remap) */
    uint32_t skin_index;
    uint16_t palette_count;
    void *storage; /* one allocation behind every array above */
} nt_builder_rig_t;

void nt_builder_import_rig(const nt_glb_scene_t *scene, uint32_t skin_index, nt_builder_rig_t *out);
void nt_builder_free_rig(nt_builder_rig_t *rig);

/* Weight mass one vertex may lose to the top-four reduction, in [0, 1].
 * Raising it is the supported way to accept a heavy asset; the dropped mass is
 * logged either way. */
#define NT_BUILDER_SKIN_DROP_TOLERANCE 0.02F

/* Exports one primitive of a skinned mesh: the ordinary streams plus the two
 * the skin adds. The layout addresses them by the gltf_name "JOINTS" and
 * "WEIGHTS" -- not "JOINTS_0" -- because the builder reads every
 * JOINTS_n/WEIGHTS_n set of the primitive and reduces them to the four heaviest
 * influences per vertex, and their NtStreamLayout is the only authority on how
 * those lanes are stored. Some node must instantiate this mesh with the rig's
 * skin; joint lanes address the rig's palette, not the skeleton. */
void nt_builder_add_scene_skinned_mesh(NtBuilderContext *ctx, const nt_builder_rig_t *rig, uint32_t mesh_index, uint32_t primitive_index, float skin_drop_tolerance, const char *resource_id,
                                       const nt_mesh_opts_t *opts);

/* Exports the binding every mesh of this rig's skin shares: the skin's inverse
 * bind matrices (identity where the glTF has none), the palette remap of the
 * rig, and the two bounds of the spec: reach in joint space, any_pose_radius
 * in skeleton space. reach is measured over every vertex of every primitive
 * the skin deforms and every source influence, before the top-four reduction,
 * so it bounds every mesh the game can export from the skin up to the slack a
 * lossy POSITION or WEIGHTS layout adds (skeletal spec, SkinBinding), which the consumer
 * pads for. any_pose_radius follows from it and the rig's rest hierarchy. */
void nt_builder_add_scene_skin_binding(NtBuilderContext *ctx, const nt_builder_rig_t *rig, const char *resource_id);

/* What the clip export measured, so the build script decides whether the
 * sample rate was enough: the builder never fails a build on interpolation
 * error. Both errors compare the runtime (nt_skeletal_sample on the encoded
 * clip, then FK; multiplied on the left by Translate(root_origin_t) * R(t) when
 * root motion is extracted) against the exact glTF curves (evaluated in double,
 * then the same FK) over the dense set of the clip export. cpu_error_lin is the
 * largest Frobenius distance between the 3x3 parts of any joint's model matrix,
 * a unitless number the developer scales by their own reach; cpu_error_t is the
 * largest translation distance in scene units. Each maximum carries the time
 * and joint it was found at; (0, 0) when the error is zero everywhere. */
typedef struct {
    uint32_t sample_count; /* frames + 1, or 1 when neither pose rows nor a root curve exist */
    float duration;        /* frames / sample_fps */
    float cpu_error_lin;
    double worst_time_lin;
    uint16_t worst_joint_lin;
    float cpu_error_t;
    double worst_time_t;
    uint16_t worst_joint_t;
    float root_origin_t[3]; /* extracted translation at t = 0 (re-origined out of pose); {0,0,0} when retained */
} nt_builder_clip_report_t;

/* Root-motion extraction flags for nt_builder_clip_opts_t.root_extract.
 * Build-time policy only (runtime reads only whether a root curve exists).
 * YAW and ROT are mutually exclusive. */
enum {
    NT_BUILDER_ROOT_NONE = 0U,
    NT_BUILDER_ROOT_TX = 1U << 0,
    NT_BUILDER_ROOT_TY = 1U << 1,
    NT_BUILDER_ROOT_TZ = 1U << 2,
    NT_BUILDER_ROOT_YAW = 1U << 3,
    NT_BUILDER_ROOT_ROT = 1U << 4,
    NT_BUILDER_ROOT_XZ = NT_BUILDER_ROOT_TX | NT_BUILDER_ROOT_TZ,
    NT_BUILDER_ROOT_XYZ = NT_BUILDER_ROOT_TX | NT_BUILDER_ROOT_TY | NT_BUILDER_ROOT_TZ,
};

/* One authored event attached to a clip at build time. */
typedef struct {
    float time;       /* seconds in [0, shipped duration]; finite */
    const char *name; /* non-NULL, non-empty; hashed via nt_hash32_str */
} nt_builder_clip_event_t;

/* Per-clip import options (NULL = nt_builder_clip_opts_defaults(): 30 fps,
 * 12-bit rotation quantization, root motion retained in pose, 0 events).
 * Construct via nt_builder_clip_opts_defaults() or set sample_fps and q_bits
 * explicitly; zero-init fails loudly on sample_fps == 0. */
typedef struct {
    float sample_fps;      /* uniform sample grid rate (> 0, finite) */
    uint32_t q_bits;       /* rotation precision in [4, 16] */
    uint32_t root_extract; /* NT_BUILDER_ROOT_* bitmask; YAW and ROT mutually exclusive */
    const nt_builder_clip_event_t *events;
    uint32_t event_count; /* <= UINT16_MAX */
} nt_builder_clip_opts_t;

static inline nt_builder_clip_opts_t nt_builder_clip_opts_defaults(void) {
    return (nt_builder_clip_opts_t){
        .sample_fps = 30.0F,
        .q_bits = 12U,
        .root_extract = NT_BUILDER_ROOT_NONE,
        .events = NULL,
        .event_count = 0U,
    };
}

/* Exports the glTF animation named animation_name (NULL and "" are one name,
 * the unnamed animation) as an absolute clip on the rig; exactly one animation
 * of the scene must carry the name. Channels map to joints by name hash, the
 * same path for the rig's own scene and for another scene: every animated node
 * must be a rig joint and, unless its joint is a root, hang under the node its
 * joint's parent is named after. opts (NULL = nt_builder_clip_opts_defaults())
 * sets sample_fps, q_bits (4..16, worst case per sample about 141 deg /
 * (2^(q_bits-1) - 1)), optional root-bone extraction into R(t), and author
 * events. The grid step is 1 / sample_fps (up to the float rounding of the
 * shipped duration): frames = round(source_duration * sample_fps), at least
 * one, duration = frames / sample_fps and sample_count = frames + 1 when any
 * channel or extracted root curve is sampled, else 1. A channel whose grid
 * samples are all still is written into the base pose instead of shipping a
 * row, and a channel the animation does not touch keeps the rig's rest there.
 * Sampled rows are quantized (T/S 16 bit per track range, Q smallest-three)
 * and decode once to FP32 at activation. report receives what the export
 * measured on the decoded rows. Content errors log a diagnostic and assert;
 * the builder spec (Builder validation) lists every one. */
void nt_builder_add_scene_clip(NtBuilderContext *ctx, const nt_glb_scene_t *scene, const char *animation_name, const nt_builder_rig_t *rig, const char *resource_id, const nt_builder_clip_opts_t *opts,
                               nt_builder_clip_report_t *report);

/* Encodes and registers a skeleton; skel->rig_compat_id is written as given,
 * so a procedural rig fills it first (skeletal spec, Skeleton (NSKL)). Joint
 * ids must be unique. */
void nt_builder_add_skeleton(NtBuilderContext *ctx, const nt_skeletal_skeleton_t *skel, const char *resource_id);

/* --- Atlas API ---
 *
 * nt_atlas_add / nt_atlas_add_raw / nt_atlas_add_glob accept an nt_atlas_sprite_opts_t*
 * for per-sprite settings (name override, pivot point). Pass NULL to use
 * defaults (centre pivot, name from path). See nt_atlas_sprite_opts_t above
 * for field semantics and the zero-init footgun warning.
 * nt_atlas_add_raw borrows rgba_pixels for the call and deep-copies valid RGBA8
 * input. The pointer is required only for a valid non-zero byte span; zero or
 * oversized dimensions ignore it and record a graceful content error.
 *
 * nt_atlas_commit is terminal: recoverable content errors publish nothing and
 * are appended to the pack. After validation, publication failures assert and
 * terminate the process; the interrupted context has no rollback guarantee.
 * The handle is invalid after commit. A later atlas transaction still runs;
 * nt_builder_finish_pack reports the aggregate failure of committed atlases.
 * A failed commit attempts to remove stale pack/header outputs before returning;
 * failure to remove either is reported as NT_BUILD_ERR_IO.
 * Configure cache and worker threads before begin; changing either while an
 * atlas transaction is open asserts. Non-atlas add_* calls may interleave. */
NtAtlasBuild *nt_atlas_begin(NtBuilderContext *ctx, const char *name, const nt_atlas_opts_t *opts);
void nt_atlas_add(NtAtlasBuild *atlas, const char *path, const nt_atlas_sprite_opts_t *opts);
void nt_atlas_add_raw(NtAtlasBuild *atlas, const uint8_t *rgba_pixels, uint32_t width, uint32_t height, const nt_atlas_sprite_opts_t *opts);
void nt_atlas_add_glob(NtAtlasBuild *atlas, const char *pattern, const nt_atlas_sprite_opts_t *opts);
nt_build_result_t nt_atlas_commit(NtAtlasBuild *atlas);

/* --- Glob utility (exposed for custom add loops) --- */
typedef void (*nt_builder_glob_callback_fn)(const char *full_path, void *user);
bool nt_builder_glob_iterate(const char *pattern, nt_builder_glob_callback_fn callback, void *user);

/* --- Codegen options --- */
void nt_builder_set_header_dir(NtBuilderContext *ctx, const char *dir);

/* --- Gzip estimation (off by default, enable for transport size analysis) --- */
void nt_builder_set_gzip_estimate(NtBuilderContext *ctx, bool enabled);

/* --- Builder cache (content-addressed, skips re-encoding unchanged assets) --- */
#define NT_BUILDER_VERSION 16 /* Bump when encode logic changes to invalidate cache */
void nt_builder_set_cache_dir(NtBuilderContext *ctx, const char *dir);

/* --- Parallel encoding (multi-threaded asset encode in finish_pack) --- */
/* thread_count: number of worker threads. 0 or no call = single-threaded (backward compatible).
 * When > 0, finish_pack spawns workers for encode phase. Assembly remains sequential. */
void nt_builder_set_threads(NtBuilderContext *ctx, uint32_t thread_count);

/* Auto-detect thread count: hardware_concurrency() cores.
 * Convenience wrapper -- equivalent to set_threads(hardware_concurrency()). */
void nt_builder_set_threads_auto(NtBuilderContext *ctx);

/* --- Build record: skip a current build, record this one (builder spec, "Build record") --- */
bool nt_builder_up_to_date(const char *dir);
void nt_builder_write_record(const char *dir);

/* --- Utilities --- */
nt_build_result_t nt_builder_dump_pack(const char *pack_path);
nt_hash64_t nt_builder_normalize_and_hash(const char *str);

#endif /* NT_BUILDER_H */
