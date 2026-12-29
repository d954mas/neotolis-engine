#ifndef NT_TEXTURE_FORMAT_H
#define NT_TEXTURE_FORMAT_H

#include <stdbool.h>
#include <stdint.h>

/* Magic: ASCII "TTEX" as uint32_t little-endian = 0x58455454 */
#define NT_TEXTURE_MAGIC 0x58455454
#define NT_TEXTURE_VERSION 3

/* GPU texture/storage formats. Values 1..4 and 19..21 are also valid packed-asset pixel formats.
 * An sRGB format stores encoded RGB; sampling returns linear RGB, alpha stays linear. */
typedef enum {
    NT_TEXTURE_FORMAT_INVALID = 0,
    NT_TEXTURE_FORMAT_RGBA8 = 1, /* 4 bytes per pixel, 8 bits per channel */
    NT_TEXTURE_FORMAT_RGB8 = 2,  /* 3 bytes per pixel, no alpha */
    NT_TEXTURE_FORMAT_RG8 = 3,   /* 2 bytes per pixel, two channels */
    NT_TEXTURE_FORMAT_R8 = 4,    /* 1 byte per pixel, single channel */
    NT_TEXTURE_FORMAT_RGBA16F = 5,
    NT_TEXTURE_FORMAT_RG16UI = 6,
    NT_TEXTURE_FORMAT_RGBA32F = 7,
    NT_TEXTURE_FORMAT_DEPTH16 = 8,
    NT_TEXTURE_FORMAT_DEPTH24 = 9,
    NT_TEXTURE_FORMAT_DEPTH32F = 10,
    NT_TEXTURE_FORMAT_ETC2_RGB8 = 11,     /* GL_COMPRESSED_RGB8_ETC2, 8 bytes per 4x4 block */
    NT_TEXTURE_FORMAT_ETC2_RGBA8 = 12,    /* GL_COMPRESSED_RGBA8_ETC2_EAC, 16 bytes per 4x4 block */
    NT_TEXTURE_FORMAT_BC7_RGBA = 13,      /* GL_COMPRESSED_RGBA_BPTC_UNORM, 16 bytes per 4x4 block */
    NT_TEXTURE_FORMAT_ASTC_4x4_RGBA = 14, /* GL_COMPRESSED_RGBA_ASTC_4x4_KHR, 16 bytes per 4x4 block */
    /* Compressed sRGB twins follow ASTC so the compressed range stays contiguous. */
    NT_TEXTURE_FORMAT_ETC2_SRGB8 = 15,            /* GL_COMPRESSED_SRGB8_ETC2 */
    NT_TEXTURE_FORMAT_ETC2_SRGB8_ALPHA8 = 16,     /* GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC */
    NT_TEXTURE_FORMAT_BC7_SRGB_ALPHA = 17,        /* GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM */
    NT_TEXTURE_FORMAT_ASTC_4x4_SRGB8_ALPHA8 = 18, /* GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR */
    NT_TEXTURE_FORMAT_SRGB8_ALPHA8 = 19,          /* 4 bytes per pixel */
    NT_TEXTURE_FORMAT_SRGB8 = 20,                 /* 3 bytes per pixel; not color-renderable, so no runtime mips */
    NT_TEXTURE_FORMAT_RGB9E5 = 21,                /* GL_RGB9_E5, 4 bytes per pixel: linear unsigned HDR, shared exponent; not color-renderable */
} nt_texture_format_t;

#define NT_TEXTURE_FORMAT_COUNT (NT_TEXTURE_FORMAT_RGB9E5 + 1) /* for arrays indexed by format */

static inline bool nt_texture_format_valid(nt_texture_format_t fmt) { return fmt >= NT_TEXTURE_FORMAT_RGBA8 && fmt < NT_TEXTURE_FORMAT_COUNT; }

static inline bool nt_texture_format_is_depth(nt_texture_format_t fmt) { return fmt >= NT_TEXTURE_FORMAT_DEPTH16 && fmt <= NT_TEXTURE_FORMAT_DEPTH32F; }

static inline bool nt_texture_format_is_compressed(nt_texture_format_t fmt) { return fmt >= NT_TEXTURE_FORMAT_ETC2_RGB8 && fmt <= NT_TEXTURE_FORMAT_ASTC_4x4_SRGB8_ALPHA8; }

static inline bool nt_texture_format_is_srgb(nt_texture_format_t fmt) { return fmt >= NT_TEXTURE_FORMAT_ETC2_SRGB8 && fmt <= NT_TEXTURE_FORMAT_SRGB8; }

static inline bool nt_texture_format_is_integer(nt_texture_format_t fmt) { return fmt == NT_TEXTURE_FORMAT_RG16UI; }

/* What a sampler2D reads: colour storage, normalized or float. */
static inline bool nt_texture_format_is_sampled_color(nt_texture_format_t fmt) { return nt_texture_format_valid(fmt) && !nt_texture_format_is_depth(fmt) && !nt_texture_format_is_integer(fmt); }

/* Packed-asset pixel formats: RGBA8..R8, SRGB8_ALPHA8, SRGB8 and RGB9E5. */
typedef nt_texture_format_t nt_texture_pixel_format_t;

static inline bool nt_texture_pixel_format_valid(nt_texture_pixel_format_t fmt) {
    return (fmt >= NT_TEXTURE_FORMAT_RGBA8 && fmt <= NT_TEXTURE_FORMAT_R8) || (fmt >= NT_TEXTURE_FORMAT_SRGB8_ALPHA8 && fmt <= NT_TEXTURE_FORMAT_RGB9E5);
}

/* Pixel formats that store alpha; the others hold opaque texels. */
static inline bool nt_texture_pixel_format_has_alpha(nt_texture_pixel_format_t fmt) { return fmt == NT_TEXTURE_FORMAT_RGBA8 || fmt == NT_TEXTURE_FORMAT_SRGB8_ALPHA8; }

/* Bytes per pixel for each format */
static inline uint32_t nt_texture_bpp(nt_texture_pixel_format_t fmt) {
    switch (fmt) {
    case NT_TEXTURE_FORMAT_RGBA8:
    case NT_TEXTURE_FORMAT_SRGB8_ALPHA8:
    case NT_TEXTURE_FORMAT_RGB9E5:
        return 4;
    case NT_TEXTURE_FORMAT_RGB8:
    case NT_TEXTURE_FORMAT_SRGB8:
        return 3;
    case NT_TEXTURE_FORMAT_RG8:
        return 2;
    case NT_TEXTURE_FORMAT_R8:
        return 1;
    default:
        return 0;
    }
}

/* Levels of the full mip chain down to 1x1: floor(log2(max(w, h))) + 1. */
static inline uint8_t nt_texture_full_chain_levels(uint32_t w, uint32_t h) {
    uint32_t max_dim = w > h ? w : h;
    uint8_t levels = 1;
    while (max_dim > 1) {
        max_dim >>= 1U;
        levels++;
    }
    return levels;
}

/* One dimension at `level`, never below 1 (the GL mip rule). */
static inline uint32_t nt_texture_level_extent(uint32_t d, uint32_t level) {
    uint32_t extent = d >> level;
    return extent > 0 ? extent : 1;
}

/* Bytes of one mip level of the given size. Returns 0 for INVALID and depth
 * formats; callers exclude those before calling. uint64 because 32768x32768
 * RGBA8 is exactly 2^32. */
static inline uint64_t nt_texture_level_bytes(nt_texture_format_t fmt, uint32_t w, uint32_t h) {
    uint64_t bytes_per_block = 0;
    uint64_t bytes_per_pixel = 0;
    switch (fmt) {
    case NT_TEXTURE_FORMAT_RGBA8:
    case NT_TEXTURE_FORMAT_SRGB8_ALPHA8:
        bytes_per_pixel = 4;
        break;
    case NT_TEXTURE_FORMAT_RGB8:
    case NT_TEXTURE_FORMAT_SRGB8:
        bytes_per_pixel = 3;
        break;
    case NT_TEXTURE_FORMAT_RG8:
        bytes_per_pixel = 2;
        break;
    case NT_TEXTURE_FORMAT_R8:
        bytes_per_pixel = 1;
        break;
    case NT_TEXTURE_FORMAT_RGBA16F:
        bytes_per_pixel = 8;
        break;
    case NT_TEXTURE_FORMAT_RG16UI:
    case NT_TEXTURE_FORMAT_RGB9E5:
        bytes_per_pixel = 4;
        break;
    case NT_TEXTURE_FORMAT_RGBA32F:
        bytes_per_pixel = 16;
        break;
    case NT_TEXTURE_FORMAT_ETC2_RGB8:
    case NT_TEXTURE_FORMAT_ETC2_SRGB8:
        bytes_per_block = 8;
        break;
    case NT_TEXTURE_FORMAT_ETC2_RGBA8:
    case NT_TEXTURE_FORMAT_BC7_RGBA:
    case NT_TEXTURE_FORMAT_ASTC_4x4_RGBA:
    case NT_TEXTURE_FORMAT_ETC2_SRGB8_ALPHA8:
    case NT_TEXTURE_FORMAT_BC7_SRGB_ALPHA:
    case NT_TEXTURE_FORMAT_ASTC_4x4_SRGB8_ALPHA8:
        bytes_per_block = 16;
        break;
    case NT_TEXTURE_FORMAT_INVALID:
    case NT_TEXTURE_FORMAT_DEPTH16:
    case NT_TEXTURE_FORMAT_DEPTH24:
    case NT_TEXTURE_FORMAT_DEPTH32F:
        return 0;
    }
    if (bytes_per_block != 0) {
        return (((uint64_t)w + 3) / 4) * (((uint64_t)h + 3) / 4) * bytes_per_block;
    }
    return (uint64_t)w * (uint64_t)h * bytes_per_pixel;
}

/* Compression type */
typedef enum {
    NT_TEXTURE_COMPRESSION_NONE = 0,  /* uncompressed pixel data */
    NT_TEXTURE_COMPRESSION_BASIS = 1, /* Basis Universal encoded data */
} nt_texture_compression_t;

/* Texture header flags (single byte) */
#define NT_TEXTURE_FLAG_PREMULTIPLIED (1U << 0) /* RGB already multiplied by alpha */
#define NT_TEXTURE_FLAG_GEN_MIPMAPS (1U << 1)   /* runtime should glGenerateMipmap on a one-level uncompressed upload */
/* bits 2..7 reserved */

/* Values must match nt_texture_filter_t / nt_texture_wrap_t in nt_gfx.h. */
typedef enum {
    NT_TEXTURE_DEFAULT_FILTER_NEAREST = 0,
    NT_TEXTURE_DEFAULT_FILTER_LINEAR = 1,
    NT_TEXTURE_DEFAULT_FILTER_NEAREST_MIPMAP_NEAREST = 2,
    NT_TEXTURE_DEFAULT_FILTER_LINEAR_MIPMAP_NEAREST = 3,
    NT_TEXTURE_DEFAULT_FILTER_NEAREST_MIPMAP_LINEAR = 4,
    NT_TEXTURE_DEFAULT_FILTER_LINEAR_MIPMAP_LINEAR = 5,
} nt_texture_default_filter_t;

typedef enum {
    NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE = 0,
    NT_TEXTURE_DEFAULT_WRAP_REPEAT = 1,
    NT_TEXTURE_DEFAULT_WRAP_MIRRORED_REPEAT = 2,
} nt_texture_default_wrap_t;

/*
 * TextureAssetHeader -- 28 bytes (V3).
 *
 * Layout:
 *   magic(4) + version(2) + format(2) +
 *   width(4) + height(4) + mip_count(2) +
 *   compression(1) + flags(1) +
 *   default_min_filter(1) + default_mag_filter(1) +
 *   default_wrap_u(1) + default_wrap_v(1) +
 *   data_size(4)
 *
 * compression field:
 *   NONE(0): uncompressed levels 0..mip_count-1 follow back to back, no
 *           padding; mip_count is 1 or the full chain, data_size is the sum
 *           of nt_texture_level_bytes over the levels
 *   BASIS(1): Basis Universal encoded blob follows; mip_count is 1 or the
 *            full chain and equals the blob's level count
 *
 * format field serves double duty:
 *   NONE: pixel layout and transfer (RGBA8, RGB8, RG8, R8, SRGB8_ALPHA8, SRGB8,
 *        RGB9E5)
 *   BASIS: source channels and transfer (RGBA8/RGB8 linear, SRGB8_ALPHA8/SRGB8
 *          sRGB). sRGB picks the sRGB twin of the transcode target; alpha and
 *          codec come from the Basis blob. The blob's own sRGB flag is not
 *          read: UASTC never sets it.
 *
 * flags field:
 *   bit 0 = NT_TEXTURE_FLAG_PREMULTIPLIED — RGB values are already multiplied
 *           by alpha. Renderer should use blend (ONE, ONE_MINUS_SRC_ALPHA).
 *   bit 1 = NT_TEXTURE_FLAG_GEN_MIPMAPS — runtime should generate mips on
 *           upload of a one-level uncompressed texture. The builder writes it
 *           only for mips = RUNTIME, which it allows only uncompressed;
 *           BASIS uploads ignore it.
 *
 * default_min/mag_filter, default_wrap_u/v:
 *   Builder-baked defaults (nt_texture_filter_t / nt_texture_wrap_t enum
 *   values from engine/graphics/nt_gfx.h). Activator creates a sampler
 *   object from these and binds it alongside the texture so the GPU
 *   samples with the asset's intended filter unless a material overrides.
 *   Pixel-art atlases typically pick LINEAR/NEAREST + REPEAT; downscaled
 *   3D textures want LINEAR_MIPMAP_LINEAR.
 *
 * No mip_sizes[] array: uncompressed level sizes are calculable from dimensions,
 * BASIS mip boundaries are parsed internally by the transcoder.
 */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;             /* NT_TEXTURE_MAGIC */
    uint16_t version;           /* NT_TEXTURE_VERSION (= 3) */
    uint16_t format;            /* nt_texture_pixel_format_t (source channels + transfer for BASIS) */
    uint32_t width;             /* base level width in pixels */
    uint32_t height;            /* base level height in pixels */
    uint16_t mip_count;         /* number of mip levels in chain */
    uint8_t compression;        /* nt_texture_compression_t: 0=NONE, 1=BASIS */
    uint8_t flags;              /* NT_TEXTURE_FLAG_* bits */
    uint8_t default_min_filter; /* nt_texture_filter_t enum */
    uint8_t default_mag_filter; /* nt_texture_filter_t enum (NEAREST or LINEAR only) */
    uint8_t default_wrap_u;     /* nt_texture_wrap_t enum */
    uint8_t default_wrap_v;     /* nt_texture_wrap_t enum */
    uint32_t data_size;         /* total bytes of data after this header */
} NtTextureAssetHeader;
#pragma pack(pop)

/* The transcoder wrapper compiles this header as C++, where GCC has no _Static_assert. */
#ifdef __cplusplus
static_assert(sizeof(NtTextureAssetHeader) == 28, "TextureAssetHeader must be 28 bytes");
#else
_Static_assert(sizeof(NtTextureAssetHeader) == 28, "TextureAssetHeader must be 28 bytes");
#endif

#endif /* NT_TEXTURE_FORMAT_H */
