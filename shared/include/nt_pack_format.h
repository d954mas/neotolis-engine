#ifndef NT_PACK_FORMAT_H
#define NT_PACK_FORMAT_H

#include <stddef.h>
#include <stdint.h>

/*
 * ntpack binary pack format -- shared between builder (native) and runtime (WASM).
 * All multi-byte fields are little-endian.
 * See docs/spec/assets/ntpack.md for the canonical layout.
 */

/* Magic: ASCII "NPAK" read as uint32_t little-endian = 0x4B41504E */
#define NT_PACK_MAGIC 0x4B41504E
#define NT_PACK_VERSION 5
/* Assets start on 4-byte boundaries for direct runtime reads. Alignment must be a power of two. */
#define NT_PACK_ASSET_ALIGN 4
/* The checksum covers the file from this byte to its end: everything after the checksum field. */
#define NT_PACK_CHECKSUM_START 8

/* Asset type enum (uint8_t compatible) */
typedef enum {
    NT_ASSET_MESH = 1,
    NT_ASSET_TEXTURE = 2,
    NT_ASSET_SHADER_CODE = 3,  /* individual VS or FS source */
    NT_ASSET_BLOB = 4,         /* generic binary data (game-defined) */
    NT_ASSET_FONT = 5,         /* font glyph data (contour-based vector outlines) */
    NT_ASSET_ATLAS = 6,        /* atlas region metadata (polygon vertices + UVs + origin) */
    NT_ASSET_SKELETON = 7,     /* skeleton rig: parents, subtree ends, joint ids, rest pose (NSKL) */
    NT_ASSET_SKIN_BINDING = 8, /* skin binding: palette remap + inverse bind matrices (NSKN) */
    NT_ASSET_CLIP = 9,         /* animation clip: base pose + sampled rows on one grid (NANM) */
    NT_ASSET_ATLAS_PAGE = 10,  /* one page of an atlas in the same pack: texture payload, read by the atlas only */
} nt_asset_type_t;

/* Highest defined asset type; the pack parser asserts on anything above it. */
#define NT_ASSET_LAST NT_ASSET_ATLAS_PAGE

/* PackHeader: 12 bytes. The manifest follows at byte 12, so entries are read through the packed type.
 * Payloads follow the manifest with no padding. */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;       /* 0:  NT_PACK_MAGIC ("NPAK") */
    uint32_t checksum;    /* 4:  low 32 bits of XXH64 (seed 0) over bytes [NT_PACK_CHECKSUM_START, file end) */
    uint16_t version;     /* 8:  NT_PACK_VERSION */
    uint16_t asset_count; /* 10: number of assets */
} NtPackHeader;
#pragma pack(pop)

/* AssetEntry: 20 bytes. */
#pragma pack(push, 1)
typedef struct {
    uint64_t resource_id; /* 0:  nt_hash64 of asset path */
    uint32_t offset;      /* 8:  byte offset from file start */
    uint32_t size;        /* 12: asset data size in bytes */
    uint16_t owner_entry; /* 16: canonical entry ordinal: self or earlier owner */
    uint8_t asset_type;   /* 18: nt_asset_type_t */
    uint8_t _pad;         /* 19: explicit padding */
} NtAssetEntry;
#pragma pack(pop)

_Static_assert(sizeof(NtPackHeader) == 12, "PackHeader must be 12 bytes");
_Static_assert(sizeof(NtAssetEntry) == 20, "AssetEntry must be 20 bytes");
_Static_assert(sizeof(NtPackHeader) % NT_PACK_ASSET_ALIGN == 0 && sizeof(NtAssetEntry) % NT_PACK_ASSET_ALIGN == 0, "unpadded payloads must start on an asset boundary");
_Static_assert(offsetof(NtPackHeader, version) == NT_PACK_CHECKSUM_START, "the checksum must cover every field after itself");

#endif /* NT_PACK_FORMAT_H */
