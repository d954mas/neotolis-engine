#ifndef NT_PACK_FORMAT_H
#define NT_PACK_FORMAT_H

#include <stdint.h>

/*
 * ntpack binary pack format -- shared between builder (native) and runtime (WASM).
 * All multi-byte fields are little-endian.
 * See docs/spec/assets/ntpack.md for the canonical layout.
 */

/* Magic: ASCII "NPAK" read as uint32_t little-endian = 0x4B41504E */
#define NT_PACK_MAGIC 0x4B41504E
#define NT_PACK_VERSION 4
/* Align payloads for direct runtime reads: individual assets to 4 bytes,
 * the data region after the manifest to 8 bytes. Alignment must be a power of two. */
#define NT_PACK_ASSET_ALIGN 4
#define NT_PACK_DATA_ALIGN 8

#define NT_PACK_ALIGN_UP(size, align) (((size) + ((align) - 1)) & ~((align) - 1))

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
} nt_asset_type_t;

/* Highest defined asset type; the pack parser rejects anything above it. */
#define NT_ASSET_LAST NT_ASSET_CLIP

/* PackHeader: 20 bytes. The manifest follows at byte 20, so entries are read through the packed type. */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;       /* 0:  NT_PACK_MAGIC ("NPAK") */
    uint16_t version;     /* 4:  NT_PACK_VERSION */
    uint16_t asset_count; /* 6:  number of assets */
    uint32_t header_size; /* 8:  offset where data region starts */
    uint32_t total_size;  /* 12: total file size in bytes */
    uint32_t checksum;    /* 16: CRC32 of data after header */
} NtPackHeader;
#pragma pack(pop)

/*
 * AssetEntry: 20 bytes total (packed).
 * resource_id(8) + offset(4) + size(4) + owner_entry(2) +
 * asset_type(1) + _pad(1) = 20
 */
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

_Static_assert(sizeof(NtPackHeader) == 20, "PackHeader must be 20 bytes");
_Static_assert(sizeof(NtAssetEntry) == 20, "AssetEntry must be 20 bytes");

#endif /* NT_PACK_FORMAT_H */
