#ifndef NT_TEST_ATLAS_BLOB_H
#define NT_TEST_ATLAS_BLOB_H

#include <stdint.h>
#include <string.h>

#include "nt_atlas_format.h"
#include "unity.h"

/* An NT_ASSET_ATLAS payload in the layout the builder writes: positions are (local + trim) * ipu. */
typedef struct {
    int16_t local_x;
    int16_t local_y;
    uint16_t atlas_u;
    uint16_t atlas_v;
} test_atlas_vertex_t;

typedef struct {
    const NtAtlasRegion *regions;
    uint16_t region_count;
    const test_atlas_vertex_t *vertices;
    uint32_t total_vertex_count;
    const uint16_t *indices;
    uint32_t total_index_count;
    const uint64_t *page_ids;
    uint16_t page_count;
    float inverse_pixels_per_unit;
} mock_atlas_spec_t;

static inline uint32_t build_mock_atlas_blob(uint8_t *out, uint32_t cap, const mock_atlas_spec_t *spec) {
    const uint32_t page_bytes = (uint32_t)spec->page_count * (uint32_t)sizeof(uint64_t);
    const uint32_t region_bytes = (uint32_t)spec->region_count * (uint32_t)sizeof(NtAtlasRegion);
    const uint32_t position_bytes = spec->total_vertex_count * (uint32_t)sizeof(float[2]);
    const uint32_t uv_bytes = spec->total_vertex_count * (uint32_t)sizeof(NtAtlasUv);
    const uint32_t index_bytes = spec->total_index_count * (uint32_t)sizeof(uint16_t);

    const uint32_t vertex_offset = (uint32_t)sizeof(NtAtlasHeader) + page_bytes + region_bytes;
    const uint32_t uv_offset = vertex_offset + position_bytes;
    const uint32_t index_offset = uv_offset + uv_bytes;
    const uint32_t total = index_offset + index_bytes;

    TEST_ASSERT_MESSAGE(total <= cap, "mock blob buffer too small");

    memset(out, 0, total);

    NtAtlasHeader *hdr = (NtAtlasHeader *)out;
    hdr->magic = NT_ATLAS_MAGIC;
    hdr->version = NT_ATLAS_VERSION;
    hdr->region_count = spec->region_count;
    hdr->page_count = spec->page_count;
    hdr->_pad = 0;
    hdr->vertex_offset = vertex_offset;
    hdr->total_vertex_count = spec->total_vertex_count;
    hdr->index_offset = index_offset;
    hdr->total_index_count = spec->total_index_count;
    hdr->inverse_pixels_per_unit = spec->inverse_pixels_per_unit > 0.0F ? spec->inverse_pixels_per_unit : 1.0F;

    if (page_bytes > 0) {
        memcpy(out + sizeof(NtAtlasHeader), spec->page_ids, page_bytes);
    }
    if (region_bytes > 0) {
        memcpy(out + sizeof(NtAtlasHeader) + page_bytes, spec->regions, region_bytes);
    }
    float (*positions)[2] = (float (*)[2])(out + vertex_offset);
    NtAtlasUv *uvs = (NtAtlasUv *)(out + uv_offset);
    for (uint32_t i = 0; i < spec->total_vertex_count; i++) {
        positions[i][0] = (float)spec->vertices[i].local_x * hdr->inverse_pixels_per_unit;
        positions[i][1] = (float)spec->vertices[i].local_y * hdr->inverse_pixels_per_unit;
        uvs[i] = (NtAtlasUv){spec->vertices[i].atlas_u, spec->vertices[i].atlas_v};
    }
    for (uint32_t i = 0; i < spec->region_count; i++) {
        const NtAtlasRegion *r = &spec->regions[i];
        for (uint32_t v = 0; v < r->vertex_count; v++) {
            const uint32_t at = r->vertex_start + v;
            positions[at][0] = ((float)spec->vertices[at].local_x + (float)r->trim_offset_x) * hdr->inverse_pixels_per_unit;
            positions[at][1] = ((float)spec->vertices[at].local_y + (float)r->trim_offset_y) * hdr->inverse_pixels_per_unit;
        }
    }
    if (index_bytes > 0) {
        memcpy(out + index_offset, spec->indices, index_bytes);
    }

    return total;
}

#endif /* NT_TEST_ATLAS_BLOB_H */
