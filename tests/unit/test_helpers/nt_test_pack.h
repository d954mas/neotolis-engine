#ifndef NT_TEST_PACK_H
#define NT_TEST_PACK_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "hash/nt_hash.h"
#include "nt_atlas_format.h"
#include "nt_blob_format.h"
#include "nt_font_format.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_shader_format.h"
#include "nt_skeletal_format.h"
#include "nt_texture_format.h"

/* Fake payloads of at least this many bytes fit every asset header. */
#define NT_TEST_ASSET_PAYLOAD 64U

/* The resource core activates only payloads that start with their type's {magic, version}. */
static inline void nt_test_write_asset_header(uint8_t *payload, uint8_t asset_type) {
    uint32_t magic = 0;
    uint16_t version = 0;
    switch (asset_type) {
    case NT_ASSET_MESH:
        magic = NT_MESH_MAGIC;
        version = NT_MESH_VERSION;
        break;
    case NT_ASSET_TEXTURE:
    case NT_ASSET_ATLAS_PAGE:
        magic = NT_TEXTURE_MAGIC;
        version = NT_TEXTURE_VERSION;
        break;
    case NT_ASSET_SHADER_CODE:
        magic = NT_SHADER_CODE_MAGIC;
        version = NT_SHADER_CODE_VERSION;
        break;
    case NT_ASSET_BLOB:
        magic = NT_BLOB_MAGIC;
        version = NT_BLOB_VERSION;
        break;
    case NT_ASSET_FONT:
        magic = NT_FONT_MAGIC;
        version = NT_FONT_VERSION;
        break;
    case NT_ASSET_ATLAS:
        magic = NT_ATLAS_MAGIC;
        version = NT_ATLAS_VERSION;
        break;
    case NT_ASSET_SKELETON:
        magic = NT_SKL_MAGIC;
        version = NT_SKELETAL_FORMAT_VERSION;
        break;
    case NT_ASSET_SKIN_BINDING:
        magic = NT_SKN_MAGIC;
        version = NT_SKELETAL_FORMAT_VERSION;
        break;
    case NT_ASSET_CLIP:
        magic = NT_ANM_MAGIC;
        version = NT_SKELETAL_FORMAT_VERSION;
        break;
    default:
        return;
    }
    memcpy(payload, &magic, sizeof magic);
    memcpy(payload + sizeof magic, &version, sizeof version);
}

static inline uint32_t nt_test_pack_checksum(const uint8_t *blob, uint32_t size) { return (uint32_t)nt_hash64(blob + NT_PACK_CHECKSUM_START, size - NT_PACK_CHECKSUM_START).value; }

/* Writes every in-range entry's asset header, then the pack checksum. Call after the last byte edit. */
static inline void nt_test_seal_pack(uint8_t *blob, uint32_t size) {
    NtPackHeader *h = (NtPackHeader *)blob;
    const NtAssetEntry *entries = (const NtAssetEntry *)(blob + sizeof(NtPackHeader));
    const uint32_t data_start = (uint32_t)sizeof(NtPackHeader) + ((uint32_t)h->asset_count * (uint32_t)sizeof(NtAssetEntry));
    for (uint32_t i = 0; data_start <= size && i < h->asset_count; i++) {
        if (entries[i].size >= sizeof(uint32_t) + sizeof(uint16_t) && entries[i].size <= size && entries[i].offset >= data_start && entries[i].offset <= size - entries[i].size) {
            nt_test_write_asset_header(blob + entries[i].offset, entries[i].asset_type);
        }
    }
    h->checksum = nt_test_pack_checksum(blob, size);
}

/* An uncompressed RGBA8 texture payload (TEXTURE or ATLAS_PAGE): header + w*h opaque white texels. */
static inline uint32_t nt_test_texture_payload_size(uint16_t w, uint16_t h) { return (uint32_t)sizeof(NtTextureAssetHeader) + ((uint32_t)w * h * 4U); }

static inline void nt_test_write_texture_payload(uint8_t *out, uint16_t w, uint16_t h) {
    const NtTextureAssetHeader hdr = {
        .magic = NT_TEXTURE_MAGIC,
        .version = NT_TEXTURE_VERSION,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .width = w,
        .height = h,
        .mip_count = 1,
        .data_size = (uint32_t)w * h * 4U,
    };
    memcpy(out, &hdr, sizeof hdr);
    memset(out + sizeof hdr, 0xFF, hdr.data_size);
}

typedef struct {
    uint64_t id;
    uint16_t w;
    uint16_t h;
} nt_test_page_t;

/* A sealed pack: entry 0 is the atlas bytes as NT_ASSET_ATLAS atlas_rid, then one NT_ASSET_ATLAS_PAGE
 * per page. The atlas bytes must list the page ids in their id table. Caller frees. */
static inline uint8_t *nt_test_build_atlas_pack(uint64_t atlas_rid, const uint8_t *atlas, uint32_t atlas_size, const nt_test_page_t *pages, uint32_t page_count, uint32_t *out_size) {
    const uint32_t align = NT_PACK_ASSET_ALIGN - 1U;
    uint32_t total = (uint32_t)sizeof(NtPackHeader) + ((1U + page_count) * (uint32_t)sizeof(NtAssetEntry));
    const uint32_t atlas_offset = total;
    total += (atlas_size + align) & ~align;
    for (uint32_t i = 0; i < page_count; i++) {
        total += (nt_test_texture_payload_size(pages[i].w, pages[i].h) + align) & ~align;
    }
    uint8_t *blob = (uint8_t *)calloc(1, total);
    if (blob == NULL) {
        return NULL;
    }
    NtPackHeader *h = (NtPackHeader *)blob;
    h->magic = NT_PACK_MAGIC;
    h->version = NT_PACK_VERSION;
    h->asset_count = (uint16_t)(1U + page_count);
    NtAssetEntry *entries = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    entries[0] = (NtAssetEntry){.resource_id = atlas_rid, .owner_entry = 0, .asset_type = NT_ASSET_ATLAS, .offset = atlas_offset, .size = atlas_size};
    memcpy(blob + atlas_offset, atlas, atlas_size);
    uint32_t offset = atlas_offset + ((atlas_size + align) & ~align);
    for (uint32_t i = 0; i < page_count; i++) {
        const uint32_t size = nt_test_texture_payload_size(pages[i].w, pages[i].h);
        entries[1U + i] = (NtAssetEntry){.resource_id = pages[i].id, .owner_entry = (uint16_t)(1U + i), .asset_type = NT_ASSET_ATLAS_PAGE, .offset = offset, .size = size};
        nt_test_write_texture_payload(blob + offset, pages[i].w, pages[i].h);
        offset += (size + align) & ~align;
    }
    h->checksum = nt_test_pack_checksum(blob, total);
    *out_size = total;
    return blob;
}

#endif /* NT_TEST_PACK_H */
