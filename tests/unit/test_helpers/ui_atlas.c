#include "test_helpers/ui_atlas.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atlas/nt_atlas.h"
#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "nt_atlas_format.h"
#include "nt_pack_format.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_test_pack.h"

/* Synthetic atlas blob layout (matches engine/atlas/nt_atlas_format.h):
 *
 *   NtAtlasHeader     (32 bytes)
 *   page resource id  (8 bytes)
 *   NtAtlasRegion[3]  (region 0 = 4-vert white quad, region 1 = 6-vert hull,
 *                      region 2 = 4-vert PACKED sub-region with non-[0,1] UV)
 *   float[14][2] positions + NtAtlasUv[14]
 *   uint16[24]        (6 white + 12 hull + 6 packed)
 *
 * Parsed as a real pack with a 1x1 white ATLAS_PAGE entry, so the atlas
 * activator builds the object and its page texture as in a game. */

#define UI_ATLAS_REGION_COUNT 3u
#define UI_ATLAS_PAGE_COUNT 1u
#define UI_ATLAS_VERTEX_COUNT 14u
#define UI_ATLAS_INDEX_COUNT 24u

/* Packed sub-region UV bounds (raw u16): u in [0.25,0.5], v in [0.5,0.75].
 * Tests read these back from the walker-baked a_uvrect. */
#define UI_ATLAS_PACKED_U0 0x4000u
#define UI_ATLAS_PACKED_V0 0x8000u
#define UI_ATLAS_PACKED_U1 0x8000u
#define UI_ATLAS_PACKED_V1 0xC000u

#define UI_ATLAS_HEADER_SIZE ((uint32_t)sizeof(NtAtlasHeader))
#define UI_ATLAS_PAGE_IDS_SIZE (UI_ATLAS_PAGE_COUNT * 8u)
#define UI_ATLAS_REGIONS_SIZE (UI_ATLAS_REGION_COUNT * 48u)
#define UI_ATLAS_POSITIONS_SIZE (UI_ATLAS_VERTEX_COUNT * (uint32_t)sizeof(float[2]))
#define UI_ATLAS_UVS_SIZE (UI_ATLAS_VERTEX_COUNT * (uint32_t)sizeof(NtAtlasUv))
#define UI_ATLAS_INDICES_SIZE (UI_ATLAS_INDEX_COUNT * 2u)

#define UI_ATLAS_VERTEX_OFFSET (UI_ATLAS_HEADER_SIZE + UI_ATLAS_PAGE_IDS_SIZE + UI_ATLAS_REGIONS_SIZE)
#define UI_ATLAS_UV_OFFSET (UI_ATLAS_VERTEX_OFFSET + UI_ATLAS_POSITIONS_SIZE)
#define UI_ATLAS_INDEX_OFFSET (UI_ATLAS_UV_OFFSET + UI_ATLAS_UVS_SIZE)
#define UI_ATLAS_BLOB_SIZE (UI_ATLAS_INDEX_OFFSET + UI_ATLAS_INDICES_SIZE)

/* Unique pack, atlas and page names per instance, so coexisting instances never share
 * a resource id. Monotonic across the whole test binary. */
static uint32_t s_helper_counter;

static void ui_atlas_build_inner_blob(uint8_t *out_blob, uint32_t suffix) {
    memset(out_blob, 0, UI_ATLAS_BLOB_SIZE);

    /* ---- Header ---- */
    NtAtlasHeader hdr = {
        .magic = NT_ATLAS_MAGIC,
        .version = NT_ATLAS_VERSION,
        .region_count = (uint16_t)UI_ATLAS_REGION_COUNT,
        .page_count = (uint16_t)UI_ATLAS_PAGE_COUNT,
        ._pad = 0,
        .vertex_offset = UI_ATLAS_VERTEX_OFFSET,
        .total_vertex_count = UI_ATLAS_VERTEX_COUNT,
        .index_offset = UI_ATLAS_INDEX_OFFSET,
        .total_index_count = UI_ATLAS_INDEX_COUNT,
        .inverse_pixels_per_unit = 1.0F,
    };
    memcpy(out_blob + 0, &hdr, sizeof hdr);

    /* ---- Page id (must match the ATLAS_PAGE entry of the pack) ---- */
    char page_name[64];
    (void)snprintf(page_name, sizeof page_name, "ui_atlas_page_%u", suffix);
    uint64_t page_rid = nt_hash64_str(page_name).value;
    memcpy(out_blob + UI_ATLAS_HEADER_SIZE, &page_rid, sizeof page_rid);

    /* ---- Region 0: 1x1 white quad ---- */
    NtAtlasRegion region0 = {
        .name_hash = MINIMAL_UI_ATLAS_WHITE_HASH,
        .source_w = 1,
        .source_h = 1,
        .trim_offset_x = 0,
        .trim_offset_y = 0,
        .origin_x = 0.0F,
        .origin_y = 0.0F,
        .vertex_start = 0,
        .index_start = 0,
        .vertex_count = 4,
        .page_index = 0,
        .transform = 0,
        .index_count = 6,
        .flags = NT_ATLAS_REGION_FLAG_QUAD_012023,
        .slice9_lrtb = {0, 0, 0, 0},
        ._reserved2 = {0},
    };
    memcpy(out_blob + (size_t)UI_ATLAS_HEADER_SIZE + (size_t)UI_ATLAS_PAGE_IDS_SIZE, &region0, sizeof region0);

    /* ---- Region 1: 6-vertex polygon hull (12 indices = 4 fan triangles) ---- */
    NtAtlasRegion region1 = {
        .name_hash = MINIMAL_UI_ATLAS_POLYGON_HASH,
        .source_w = 16,
        .source_h = 16,
        .trim_offset_x = 0,
        .trim_offset_y = 0,
        .origin_x = 0.5F,
        .origin_y = 0.5F,
        .vertex_start = 4,
        .index_start = 6,
        .vertex_count = 6,
        .page_index = 0,
        .transform = 0,
        .index_count = 12,
        .flags = 0,
        .slice9_lrtb = {0, 0, 0, 0},
        ._reserved2 = {0},
    };
    memcpy(out_blob + (size_t)UI_ATLAS_HEADER_SIZE + (size_t)UI_ATLAS_PAGE_IDS_SIZE + 48U, &region1, sizeof region1);

    /* ---- Region 2: 4-vert PACKED quad — atlas UV does NOT span [0,1] ---- */
    NtAtlasRegion region2 = {
        .name_hash = MINIMAL_UI_ATLAS_PACKED_HASH,
        .source_w = 8,
        .source_h = 8,
        .trim_offset_x = 0,
        .trim_offset_y = 0,
        .origin_x = 0.5F,
        .origin_y = 0.5F,
        .vertex_start = 10,
        .index_start = 18,
        .vertex_count = 4,
        .page_index = 0,
        .transform = 0,
        .index_count = 6,
        .flags = NT_ATLAS_REGION_FLAG_QUAD_012023,
        .slice9_lrtb = {0, 0, 0, 0},
        ._reserved2 = {0},
    };
    memcpy(out_blob + (size_t)UI_ATLAS_HEADER_SIZE + (size_t)UI_ATLAS_PAGE_IDS_SIZE + 96U, &region2, sizeof region2);

    /* ---- Vertices: 4 white + 6 polygon-hull + 4 packed ---- */
    const struct {
        int16_t local_x;
        int16_t local_y;
        uint16_t atlas_u;
        uint16_t atlas_v;
    } verts[UI_ATLAS_VERTEX_COUNT] = {
        /* white quad (trim-local 0..1, atlas UV 0..0xFFFF) */
        {0, 0, 0, 0xFFFF},
        {1, 0, 0xFFFF, 0xFFFF},
        {1, 1, 0xFFFF, 0},
        {0, 1, 0, 0},
        /* polygon hull (hexagon-ish, 6 unique verts) */
        {0, 8, 0, 0x8000},
        {8, 0, 0x8000, 0xFFFF},
        {16, 8, 0xFFFF, 0x8000},
        {16, 16, 0xFFFF, 0},
        {8, 16, 0x8000, 0},
        {0, 8, 0, 0x8000},
        /* packed sub-region quad: atlas UV in [0.25,0.5]x[0.5,0.75] (non-[0,1]).
         * local_y is Y-up and V is PNG Y-down, so they pair inverted — same as
         * the builder emits (nt_builder_atlas.c pipeline_serialize). */
        {0, 0, UI_ATLAS_PACKED_U0, UI_ATLAS_PACKED_V1},
        {8, 0, UI_ATLAS_PACKED_U1, UI_ATLAS_PACKED_V1},
        {8, 8, UI_ATLAS_PACKED_U1, UI_ATLAS_PACKED_V0},
        {0, 8, UI_ATLAS_PACKED_U0, UI_ATLAS_PACKED_V0},
    };
    float (*positions)[2] = (float (*)[2])(out_blob + UI_ATLAS_VERTEX_OFFSET);
    NtAtlasUv *uvs = (NtAtlasUv *)(out_blob + UI_ATLAS_UV_OFFSET);
    for (uint32_t i = 0; i < UI_ATLAS_VERTEX_COUNT; i++) {
        positions[i][0] = (float)verts[i].local_x;
        positions[i][1] = (float)verts[i].local_y;
        uvs[i] = (NtAtlasUv){verts[i].atlas_u, verts[i].atlas_v};
    }

    /* ---- Indices ---- */
    uint16_t indices[UI_ATLAS_INDEX_COUNT] = {
        /* white: 0,1,2 + 0,2,3 */
        0,
        1,
        2,
        0,
        2,
        3,
        /* polygon-hull fan: 0,1,2 / 0,2,3 / 0,3,4 / 0,4,5 */
        0,
        1,
        2,
        0,
        2,
        3,
        0,
        3,
        4,
        0,
        4,
        5,
        /* packed quad: 0,1,2 + 0,2,3 */
        0,
        1,
        2,
        0,
        2,
        3,
    };
    memcpy(out_blob + UI_ATLAS_INDEX_OFFSET, indices, sizeof indices);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static minimal_ui_atlas_t ui_atlas_mount(uint32_t suffix, nt_hash64_t atlas_rid, int16_t priority, bool swap_white_packed) {
    minimal_ui_atlas_t out = {.polygon_region_idx = 1, .packed_region_idx = 2, ._atlas_rid = atlas_rid};

    uint8_t inner[UI_ATLAS_BLOB_SIZE];
    ui_atlas_build_inner_blob(inner, suffix);
    if (swap_white_packed) {
        NtAtlasRegion *regions = (NtAtlasRegion *)(inner + (size_t)UI_ATLAS_HEADER_SIZE + (size_t)UI_ATLAS_PAGE_IDS_SIZE);
        const NtAtlasRegion white = regions[0];
        regions[0] = regions[2];
        regions[2] = white;
        out.white_region_idx = 2;
        out.packed_region_idx = 0;
    }
    char page_name[64];
    (void)snprintf(page_name, sizeof page_name, "ui_atlas_page_%u", suffix);
    const nt_test_page_t page = {.id = nt_hash64_str(page_name).value, .w = 1, .h = 1};

    char atlas_pack[64];
    (void)snprintf(atlas_pack, sizeof atlas_pack, "ui_atlas_pack_%u", suffix);
    out._atlas_pack_id = nt_hash32_str(atlas_pack);

    nt_result_t rc = nt_resource_mount(out._atlas_pack_id, priority);
    NT_ASSERT(rc == NT_OK);
    out._pack_blob = nt_test_build_atlas_pack(atlas_rid.value, inner, UI_ATLAS_BLOB_SIZE, &page, 1, &out._pack_total);
    NT_ASSERT(out._pack_blob != NULL);
    rc = nt_resource_parse_pack(out._atlas_pack_id, out._pack_blob, out._pack_total);
    NT_ASSERT(rc == NT_OK);

    out.handle = nt_resource_request(atlas_rid, NT_ASSET_ATLAS);
    NT_ASSERT(out.handle.id != 0);
    nt_resource_step();
    NT_ASSERT(nt_resource_is_ready(out.handle));
    return out;
}

minimal_ui_atlas_t minimal_ui_atlas_create(void) {
    const uint32_t suffix = ++s_helper_counter;
    char atlas_name[64];
    (void)snprintf(atlas_name, sizeof atlas_name, "ui_atlas_%u", suffix);
    return ui_atlas_mount(suffix, nt_hash64_str(atlas_name), 0, false);
}

minimal_ui_atlas_t minimal_ui_atlas_replace(const minimal_ui_atlas_t *atlas) { return ui_atlas_mount(++s_helper_counter, atlas->_atlas_rid, 10, true); }

nt_atlas_t minimal_ui_atlas_object(const minimal_ui_atlas_t *atlas) { return (nt_atlas_t){nt_resource_get(atlas->handle)}; }

void minimal_ui_atlas_destroy(minimal_ui_atlas_t *atlas) {
    if (atlas == NULL) {
        return;
    }
    if (atlas->_atlas_pack_id.value != 0) {
        nt_resource_unmount(atlas->_atlas_pack_id);
    }
    free(atlas->_pack_blob);
    *atlas = (minimal_ui_atlas_t){0};
}
