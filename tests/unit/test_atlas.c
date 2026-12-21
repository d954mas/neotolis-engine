/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* clang-format off */
#include "atlas/nt_atlas.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "nt_atlas_format.h"
#include "nt_pack_format.h"
#include "resource/nt_resource.h"
#include "unity.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_test_pack.h"
/* clang-format on */

/* Atlases activate from real packs through the resource core, with their pages as ATLAS_PAGE
 * entries of the same pack and the fake gfx creating the page textures. */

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

static uint32_t build_mock_atlas_blob(uint8_t *out, uint32_t cap, const mock_atlas_spec_t *spec) {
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

/* ---- Shared state: packs, pages, warnings ---- */

#define FIXTURE_ATLAS_ID 0xA71A5ULL
#define FIXTURE_R0_HASH 0x100ULL
#define FIXTURE_R1_HASH 0x200ULL
#define FIXTURE_R2_HASH 0x300ULL
#define FIXTURE_PAGE0_ID 0xAAAULL
#define FIXTURE_PAGE1_ID 0xBBBULL
#define MAX_TEST_PACKS 4

static const uint64_t k_mock_page_ids[2] = {FIXTURE_PAGE0_ID, FIXTURE_PAGE1_ID};
/* Distinct sizes so each page texture is identifiable. */
static const nt_test_page_t k_pages[2] = {{.id = FIXTURE_PAGE0_ID, .w = 2, .h = 2}, {.id = FIXTURE_PAGE1_ID, .w = 4, .h = 1}};

static uint8_t *s_packs[MAX_TEST_PACKS];
static uint32_t s_pack_count;
static uint32_t s_warning_count;
static uint32_t live_textures(void) { return nt_gfx_fake_texture_create_count() - nt_gfx_fake_texture_destroy_count(); }
static char s_last_warning[NT_LOG_BUF_SIZE];

static void capture_warnings(nt_log_level_t level, const char *domain, const char *msg, void *user) {
    (void)domain;
    (void)user;
    if (level == NT_LOG_LEVEL_WARN) {
        (void)snprintf(s_last_warning, sizeof s_last_warning, "%s", msg);
        s_warning_count++;
    }
}

void setUp(void) {
    nt_test_assert_install();
    nt_gfx_fake_reset();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = 4, .max_buffers = 16, .max_textures = 16, .max_meshes = 4, .max_vertex_inputs = 4, .max_render_targets = 4));
    nt_resource_init(NULL);
    nt_atlas_init(MAX_TEST_PACKS);
    s_pack_count = 0;
    s_warning_count = 0;
    s_last_warning[0] = '\0';
}

void tearDown(void) {
    nt_log_remove_sink(capture_warnings, NULL);
    nt_resource_shutdown();
    nt_atlas_shutdown();
    nt_gfx_shutdown();
    for (uint32_t i = 0; i < s_pack_count; i++) {
        free(s_packs[i]);
        s_packs[i] = NULL;
    }
}

/* Mounts the atlas bytes and the given pages as one pack, named by its mount order. */
static void mount_atlas_pack(int16_t priority, const uint8_t *blob, uint32_t size, const nt_test_page_t *pages, uint32_t page_count) {
    TEST_ASSERT_TRUE_MESSAGE(s_pack_count < MAX_TEST_PACKS, "test pack overflow");
    uint32_t pack_size = 0;
    uint8_t *pack = nt_test_build_atlas_pack(FIXTURE_ATLAS_ID, blob, size, pages, page_count, &pack_size);
    TEST_ASSERT_NOT_NULL(pack);
    s_packs[s_pack_count] = pack;
    const nt_hash32_t pack_id = {0xBA0U + s_pack_count++};
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(pack_id, priority));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(pack_id, pack, pack_size));
}

static nt_resource_t atlas_resource(void) { return nt_resource_request((nt_hash64_t){FIXTURE_ATLAS_ID}, NT_ASSET_ATLAS); }

static nt_atlas_t published(void) { return (nt_atlas_t){nt_resource_get(atlas_resource())}; }

/* One pack with the two fixture pages; returns the published object. */
static nt_atlas_t activate_blob(const uint8_t *blob, uint32_t size) {
    mount_atlas_pack(0, blob, size, k_pages, 2);
    const nt_resource_t res = atlas_resource();
    nt_resource_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(res));
    return published();
}

static void build_fixture_blob(uint8_t *buf, uint32_t cap, uint32_t *out_size) {
    /* 3 regions: 4 + 3 + 5 = 12 vertices, 6 + 3 + 9 = 18 indices.
     * Region 0: verts [0..4),  indices [0..6),  page 0, hash 0x100
     * Region 1: verts [4..7),  indices [6..9),  page 1, hash 0x200
     * Region 2: verts [7..12), indices [9..18), page 0, hash 0x300 */
    test_atlas_vertex_t verts[12];
    uint16_t indices[18];
    for (uint16_t i = 0; i < 12; i++) {
        verts[i].local_x = (int16_t)(i * 10);
        verts[i].local_y = (int16_t)(i * 20);
        verts[i].atlas_u = (uint16_t)(i * 1000);
        verts[i].atlas_v = (uint16_t)(i * 2000);
    }
    for (uint16_t i = 0; i < 18; i++) {
        indices[i] = (uint16_t)(i % 3); /* local-per-region */
    }
    const NtAtlasRegion regions[3] = {
        {.name_hash = FIXTURE_R0_HASH, .source_w = 64, .source_h = 64, .origin_x = 0.5F, .origin_y = 0.5F, .vertex_start = 0, .index_start = 0, .vertex_count = 4, .index_count = 6, .page_index = 0},
        {.name_hash = FIXTURE_R1_HASH,
         .source_w = 32,
         .source_h = 48,
         .origin_x = 0.25F,
         .origin_y = 0.75F,
         .vertex_start = 4,
         .index_start = 6,
         .vertex_count = 3,
         .index_count = 3,
         .page_index = 1,
         .transform = 1},
        {.name_hash = FIXTURE_R2_HASH,
         .source_w = 128,
         .source_h = 96,
         .origin_x = 0.0F,
         .origin_y = 1.0F,
         .vertex_start = 7,
         .index_start = 9,
         .vertex_count = 5,
         .index_count = 9,
         .page_index = 0,
         .transform = 4},
    };
    const mock_atlas_spec_t spec = {
        .regions = regions, .region_count = 3, .vertices = verts, .total_vertex_count = 12, .indices = indices, .total_index_count = 18, .page_ids = k_mock_page_ids, .page_count = 2};
    *out_size = build_mock_atlas_blob(buf, cap, &spec);
}

/* One 4-vertex quad region named `name` on page 0, with the given origin. */
static uint32_t build_one_region_blob(uint8_t *buf, uint32_t cap, uint64_t name, float origin_x) {
    const test_atlas_vertex_t verts[4] = {{0, 0, 0, 0}, {8, 0, 65535, 0}, {8, 8, 65535, 65535}, {0, 8, 0, 65535}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    const NtAtlasRegion region = {.name_hash = name, .source_w = 8, .source_h = 8, .origin_x = origin_x, .vertex_count = 4, .index_count = 6};
    const mock_atlas_spec_t spec = {
        .regions = &region, .region_count = 1, .vertices = verts, .total_vertex_count = 4, .indices = indices, .total_index_count = 6, .page_ids = k_mock_page_ids, .page_count = 2};
    return build_mock_atlas_blob(buf, cap, &spec);
}

static void assert_float_close(float expected, float actual, float tol, const char *msg) {
    float diff = fabsf(expected - actual);
    if (!(diff <= tol)) {
        char buf[256];
        (void)snprintf(buf, sizeof(buf), "%s (expected=%g actual=%g diff=%g tol=%g)", msg, (double)expected, (double)actual, (double)diff, (double)tol);
        TEST_FAIL_MESSAGE(buf);
    }
}

static uint32_t build_corner_uv_blob(uint8_t *out, uint32_t cap, uint8_t transform) {
    test_atlas_vertex_t verts[4];
    /* Corner UVs in (u, v): (0,0), (1,0), (0,1), (1,1) — top-left CCW. */
    verts[0] = (test_atlas_vertex_t){.local_x = 0, .local_y = 0, .atlas_u = 0, .atlas_v = 0};
    verts[1] = (test_atlas_vertex_t){.local_x = 10, .local_y = 0, .atlas_u = 65535, .atlas_v = 0};
    verts[2] = (test_atlas_vertex_t){.local_x = 0, .local_y = 10, .atlas_u = 0, .atlas_v = 65535};
    verts[3] = (test_atlas_vertex_t){.local_x = 10, .local_y = 10, .atlas_u = 65535, .atlas_v = 65535};

    uint16_t indices[6] = {0, 1, 2, 1, 3, 2};

    NtAtlasRegion region;
    memset(&region, 0, sizeof(region));
    region.name_hash = 0xDEADBEEFULL;
    region.source_w = 10;
    region.source_h = 10;
    region.origin_x = 0.0F; /* origin at (0,0) so positions == raw local (with ipu=1) */
    region.origin_y = 0.0F;
    region.vertex_start = 0;
    region.index_start = 0;
    region.vertex_count = 4;
    region.index_count = 6;
    region.page_index = 0;
    region.transform = transform;

    mock_atlas_spec_t spec = {
        .regions = &region,
        .region_count = 1,
        .vertices = verts,
        .total_vertex_count = 4,
        .indices = indices,
        .total_index_count = 6,
        .page_ids = k_mock_page_ids,
        .page_count = 2,
    };
    return build_mock_atlas_blob(out, cap, &spec);
}

// #region regions, geometry, pages

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_activates_regions_geometry_and_pages(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    const nt_atlas_t atlas = activate_blob(buf, size);

    TEST_ASSERT_EQUAL_UINT32(3, nt_atlas_region_count(atlas));
    const NtAtlasHeader *header = (const NtAtlasHeader *)buf;
    nt_atlas_region_view_t view;
    nt_atlas_region_view(atlas, 2, &view);
    TEST_ASSERT_EQUAL_UINT64(FIXTURE_R2_HASH, view.region->name_hash);
    TEST_ASSERT_EQUAL_MEMORY(buf + header->vertex_offset + (7U * sizeof(float[2])), view.positions, 5U * sizeof(float[2]));
    TEST_ASSERT_EQUAL_MEMORY(buf + header->vertex_offset + (12U * sizeof(float[2])) + (7U * sizeof(NtAtlasUv)), view.uvs, 5U * sizeof(NtAtlasUv));
    TEST_ASSERT_EQUAL_MEMORY(buf + header->index_offset + (9U * sizeof(uint16_t)), view.indices, 9U * sizeof(uint16_t));

    /* Each page is an ordinary texture of its entry's size, owned by the atlas. */
    TEST_ASSERT_EQUAL_UINT8(2, nt_atlas_page_count(atlas));
    for (uint8_t p = 0; p < 2; p++) {
        const nt_texture_t page = nt_atlas_page_texture(atlas, p);
        TEST_ASSERT_TRUE(nt_gfx_texture_ready(page));
        uint16_t w = 0;
        uint16_t h = 0;
        TEST_ASSERT_TRUE(nt_gfx_texture_size(page, &w, &h));
        TEST_ASSERT_EQUAL_UINT16(k_pages[p].w, w);
        TEST_ASSERT_EQUAL_UINT16(k_pages[p].h, h);
    }
    TEST_ASSERT_EQUAL_UINT32(nt_atlas_page_texture(atlas, 0).id, view.page.id); /* region 2 is on page 0 */
    nt_atlas_region_view(atlas, 1, &view);
    TEST_ASSERT_EQUAL_UINT32(nt_atlas_page_texture(atlas, 1).id, view.page.id);
}

void test_atlas_find_region_by_hash(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    const nt_atlas_t atlas = activate_blob(buf, size);

    TEST_ASSERT_EQUAL_UINT32(0, nt_atlas_find_region(atlas, FIXTURE_R0_HASH));
    TEST_ASSERT_EQUAL_UINT32(1, nt_atlas_find_region(atlas, FIXTURE_R1_HASH));
    TEST_ASSERT_EQUAL_UINT32(2, nt_atlas_find_region(atlas, FIXTURE_R2_HASH));
    TEST_ASSERT_EQUAL_UINT32(NT_ATLAS_INVALID_REGION, nt_atlas_find_region(atlas, 0xDEADBEEFULL));
}

void test_atlas_region_index_out_of_range_asserts(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    const nt_atlas_t atlas = activate_blob(buf, size);
    TEST_ASSERT_EQUAL_UINT64(FIXTURE_R2_HASH, nt_atlas_region(atlas, 2)->name_hash);
    NT_TEST_EXPECT_ASSERT((void)nt_atlas_region(atlas, 3));
    NT_TEST_EXPECT_ASSERT((void)nt_atlas_page_texture(atlas, 2));
}

/* Every NtAtlasRegion field round-trips into nt_texture_region_t. */
void test_atlas_region_field_passthrough(void) {
    const test_atlas_vertex_t verts[4] = {{10, 20, 1000, 2000}, {30, 40, 3000, 4000}, {50, 60, 5000, 6000}, {70, 80, 7000, 8000}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    const NtAtlasRegion region = {.name_hash = 0xABCD1234ULL,
                                  .source_w = 123,
                                  .source_h = 456,
                                  .trim_offset_x = -7,
                                  .trim_offset_y = 11,
                                  .origin_x = 0.25F,
                                  .origin_y = 0.75F,
                                  .vertex_count = 4,
                                  .index_count = 6,
                                  .page_index = 1,
                                  .transform = 0x05, /* bit0=flipH, bit2=diagonal */
                                  .flags = NT_ATLAS_REGION_FLAG_QUAD_012023,
                                  .slice9_lrtb = {4, 5, 6, 7}};
    const mock_atlas_spec_t spec = {
        .regions = &region, .region_count = 1, .vertices = verts, .total_vertex_count = 4, .indices = indices, .total_index_count = 6, .page_ids = k_mock_page_ids, .page_count = 2};
    uint8_t buf[256];
    const uint32_t size = build_mock_atlas_blob(buf, sizeof(buf), &spec);
    const nt_texture_region_t *r = nt_atlas_region(activate_blob(buf, size), 0);

    TEST_ASSERT_EQUAL_UINT64(0xABCD1234ULL, r->name_hash);
    TEST_ASSERT_EQUAL_UINT16(123, r->source_w);
    TEST_ASSERT_EQUAL_UINT16(456, r->source_h);
    TEST_ASSERT_EQUAL_INT16(-7, r->trim_offset_x);
    TEST_ASSERT_EQUAL_INT16(11, r->trim_offset_y);
    /* Unity excludes floats: compare the bits, which is the passthrough claim anyway. */
    TEST_ASSERT_EQUAL_MEMORY(&region.origin_x, &r->origin_x, sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&region.origin_y, &r->origin_y, sizeof(float));
    TEST_ASSERT_EQUAL_UINT8(4, r->vertex_count);
    TEST_ASSERT_EQUAL_UINT8(6, r->index_count);
    TEST_ASSERT_EQUAL_UINT8(1, r->page_index);
    TEST_ASSERT_EQUAL_UINT8(0x05, r->transform);
    TEST_ASSERT_EQUAL_UINT8(NT_ATLAS_REGION_FLAG_QUAD_012023, r->flags);
    TEST_ASSERT_EQUAL_UINT16_ARRAY(region.slice9_lrtb, r->slice9_lrtb, 4);
}

/* Hashes equal in their low bits share a home slot: the probe must still tell them apart. */
void test_atlas_hash_collisions_probe_correctly(void) {
    const uint64_t hashes[3] = {0x0000000000000010ULL, 0x8000000000000010ULL, 0x00000000DEADBEEFULL};
    test_atlas_vertex_t verts[9];
    uint16_t indices[9];
    NtAtlasRegion regions[3];
    memset(regions, 0, sizeof(regions));
    for (uint16_t i = 0; i < 9; i++) {
        verts[i] = (test_atlas_vertex_t){(int16_t)(i * 10), (int16_t)(i * 20), (uint16_t)(i * 1000), (uint16_t)(i * 2000)};
        indices[i] = (uint16_t)(i % 3);
    }
    for (uint16_t r = 0; r < 3; r++) {
        regions[r] = (NtAtlasRegion){.name_hash = hashes[r], .source_w = (uint16_t)(10 * (r + 1)), .source_h = 10, .vertex_start = 3U * r, .index_start = 3U * r, .vertex_count = 3, .index_count = 3};
    }
    const mock_atlas_spec_t spec = {
        .regions = regions, .region_count = 3, .vertices = verts, .total_vertex_count = 9, .indices = indices, .total_index_count = 9, .page_ids = k_mock_page_ids, .page_count = 2};
    uint8_t buf[512];
    const nt_atlas_t atlas = activate_blob(buf, build_mock_atlas_blob(buf, sizeof(buf), &spec));
    for (uint32_t r = 0; r < 3; r++) {
        TEST_ASSERT_EQUAL_UINT32(r, nt_atlas_find_region(atlas, hashes[r]));
        TEST_ASSERT_EQUAL_UINT16(10U * (r + 1U), nt_atlas_region(atlas, r)->source_w);
    }
}

/* A thousand names, with plenty of clustering, all resolve to their own index. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_finds_each_of_1000_regions(void) {
    enum { N = 1000 };
    static NtAtlasRegion regions[N];
    static test_atlas_vertex_t verts[3];
    static const uint16_t indices[3] = {0, 1, 2};
    static uint8_t buf[sizeof(NtAtlasHeader) + (2U * sizeof(uint64_t)) + (N * sizeof(NtAtlasRegion)) + 256U];
    memset(regions, 0, sizeof(regions));
    for (uint32_t i = 0; i < 3; i++) {
        verts[i] = (test_atlas_vertex_t){(int16_t)i, (int16_t)i, 0, 0};
    }
    for (uint32_t i = 0; i < N; i++) {
        /* Stride 16 in the low bits clusters home slots. */
        regions[i] = (NtAtlasRegion){.name_hash = 0x1000ULL + ((uint64_t)i * 16U), .source_w = 1, .source_h = 1, .vertex_count = 3, .index_count = 3};
    }
    const mock_atlas_spec_t spec = {
        .regions = regions, .region_count = N, .vertices = verts, .total_vertex_count = 3, .indices = indices, .total_index_count = 3, .page_ids = k_mock_page_ids, .page_count = 2};
    const nt_atlas_t atlas = activate_blob(buf, build_mock_atlas_blob(buf, sizeof(buf), &spec));
    TEST_ASSERT_EQUAL_UINT32(N, nt_atlas_region_count(atlas));
    for (uint32_t i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_UINT32(i, nt_atlas_find_region(atlas, 0x1000ULL + ((uint64_t)i * 16U)));
    }
    TEST_ASSERT_EQUAL_UINT32(NT_ATLAS_INVALID_REGION, nt_atlas_find_region(atlas, 0x1008ULL));
}

/* The runtime reads serialized atlas_u/v as-is: the builder already applied any D4 transform. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_uv_passthrough_d4_transform(void) {
    static const uint16_t expected[4][2] = {{0, 0}, {65535, 0}, {0, 65535}, {65535, 65535}};
    for (uint8_t t = 0; t < 8U; t++) {
        uint8_t buf[512];
        const uint32_t size = build_corner_uv_blob(buf, sizeof(buf), t);
        /* Each transform is a separate atlas in its own pack, published over the last. */
        if (t > 0) {
            tearDown();
            setUp();
        }
        nt_atlas_region_view_t view;
        nt_atlas_region_view(activate_blob(buf, size), 0, &view);
        TEST_ASSERT_EQUAL_UINT8(t, view.region->transform);
        for (uint32_t i = 0; i < 4U; i++) {
            TEST_ASSERT_EQUAL_UINT16(expected[i][0], view.uvs[i].atlas_u);
            TEST_ASSERT_EQUAL_UINT16(expected[i][1], view.uvs[i].atlas_v);
        }
    }
}

/* Positions are source-space (local + trim) * ipu; the authored origin is not baked in. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_positions_hold_trim_and_scale_not_origin(void) {
    const test_atlas_vertex_t vertices[4] = {{0, 0, 10, 20}, {10, 0, 30, 20}, {0, 6, 10, 40}, {10, 6, 30, 40}};
    const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
    const NtAtlasRegion region = {
        .name_hash = 0xBEEFULL, .source_w = 20, .source_h = 14, .trim_offset_x = 3, .trim_offset_y = 5, .origin_x = 0.25F, .origin_y = 0.75F, .vertex_count = 4, .index_count = 6};
    const mock_atlas_spec_t spec = {.regions = &region,
                                    .region_count = 1,
                                    .vertices = vertices,
                                    .total_vertex_count = 4,
                                    .indices = indices,
                                    .total_index_count = 6,
                                    .page_ids = k_mock_page_ids,
                                    .page_count = 2,
                                    .inverse_pixels_per_unit = 0.5F};
    const float expected[4][2] = {{1.5F, 2.5F}, {6.5F, 2.5F}, {1.5F, 5.5F}, {6.5F, 5.5F}};
    uint8_t buf[512];
    const nt_atlas_t atlas = activate_blob(buf, build_mock_atlas_blob(buf, sizeof(buf), &spec));
    /* The object owns its geometry: the pack bytes may go. */
    memset(s_packs[0], 0, sizeof(NtPackHeader));
    memset(buf, 0, sizeof(buf));
    assert_float_close(0.5F, nt_atlas_inverse_pixels_per_unit(atlas), 1e-6F, "intrinsic scale");
    nt_atlas_region_view_t view;
    nt_atlas_region_view(atlas, 0, &view);
    assert_float_close(0.5F, view.ipu, 1e-6F, "view scale");
    for (uint32_t i = 0; i < 4; i++) {
        assert_float_close(expected[i][0], view.positions[i][0], 1e-6F, "position x");
        assert_float_close(expected[i][1], view.positions[i][1], 1e-6F, "position y");
        TEST_ASSERT_EQUAL_UINT16(vertices[i].atlas_u, view.uvs[i].atlas_u);
        TEST_ASSERT_EQUAL_UINT16(vertices[i].atlas_v, view.uvs[i].atlas_v);
    }
}
// #endregion

// #region lifetime: replacement, unload, restore, failure

/* A higher-priority pack publishes a new object; a ref follows its name there and back. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_replacement_is_a_new_object_and_refs_follow_by_name(void) {
    uint8_t base[512];
    uint32_t base_size = 0;
    build_fixture_blob(base, sizeof(base), &base_size);
    const nt_atlas_t first = activate_blob(base, base_size);
    nt_atlas_region_ref_t ref = nt_atlas_ref(atlas_resource(), FIXTURE_R2_HASH);
    TEST_ASSERT_EQUAL_UINT32(first.id, nt_atlas_ref_resolve(&ref).id);
    TEST_ASSERT_EQUAL_UINT32(2, ref.region);

    uint8_t hd[256];
    mount_atlas_pack(10, hd, build_one_region_blob(hd, sizeof(hd), FIXTURE_R2_HASH, 0.5F), k_pages, 2);
    nt_resource_step();
    const nt_atlas_t second = published();
    TEST_ASSERT_NOT_EQUAL_UINT32(0, second.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(first.id, second.id);
    TEST_ASSERT_EQUAL_UINT32(second.id, nt_atlas_ref_resolve(&ref).id);
    TEST_ASSERT_EQUAL_UINT32(0, ref.region); /* the same name at its index in the new object */
    TEST_ASSERT_EQUAL_UINT32(1, nt_atlas_region_count(second));

    /* A name the replacement lacks resolves to nothing, and back once the base returns. */
    nt_atlas_region_ref_t r1 = nt_atlas_ref(atlas_resource(), FIXTURE_R1_HASH);
    TEST_ASSERT_EQUAL_UINT32(0, nt_atlas_ref_resolve(&r1).id);
    nt_resource_unmount((nt_hash32_t){0xBA1U});
    nt_resource_step();
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_atlas_ref_resolve(&r1).id);
    TEST_ASSERT_EQUAL_UINT32(1, r1.region);
    TEST_ASSERT_EQUAL_UINT32(2, (nt_atlas_ref_resolve(&ref), ref.region));
}

/* Unmount destroys the object and its pages; a kept handle then asserts. */
void test_atlas_unmount_destroys_object_and_pages(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    const nt_atlas_t atlas = activate_blob(buf, size);
    const nt_texture_t pages[2] = {nt_atlas_page_texture(atlas, 0), nt_atlas_page_texture(atlas, 1)};
    nt_atlas_region_ref_t ref = nt_atlas_ref(atlas_resource(), FIXTURE_R0_HASH);
    TEST_ASSERT_EQUAL_UINT32(atlas.id, nt_atlas_ref_resolve(&ref).id);

    nt_resource_unmount((nt_hash32_t){0xBA0U});
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(0, published().id);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(pages[0]));
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(pages[1]));
    TEST_ASSERT_EQUAL_UINT32(0, nt_atlas_ref_resolve(&ref).id);
    TEST_ASSERT_EQUAL_UINT32(NT_ATLAS_INVALID_REGION, ref.region);
    NT_TEST_EXPECT_ASSERT((void)nt_atlas_region_count(atlas));
}

/* Context loss rebuilds the atlas as a new object with new pages. */
void test_atlas_restore_gpu_rebuilds_a_new_object(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    const nt_atlas_t before = activate_blob(buf, size);
    const nt_texture_t old_page = nt_atlas_page_texture(before, 0);

    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL_UINT32(0, published().id);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(old_page));
    nt_resource_step();

    const nt_atlas_t after = published();
    TEST_ASSERT_NOT_EQUAL_UINT32(0, after.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(before.id, after.id);
    TEST_ASSERT_EQUAL_UINT32(3, nt_atlas_region_count(after));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(nt_atlas_page_texture(after, 0)));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(nt_atlas_page_texture(after, 1)));
}

/* A page the device cannot hold fails the atlas and frees the pages made before it. */
void test_atlas_page_over_device_limit_fails_and_rolls_back(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    const uint32_t live_before = live_textures();
    const nt_test_page_t pages[2] = {k_pages[0], {.id = FIXTURE_PAGE1_ID, .w = 4097, .h = 1}}; /* the fake caps at 4096 */
    mount_atlas_pack(0, buf, size, pages, 2);
    const nt_resource_t res = atlas_resource();
    nt_resource_step();
    TEST_ASSERT_FALSE(nt_resource_is_ready(res));
    TEST_ASSERT_EQUAL_UINT32(0, published().id);
    TEST_ASSERT_EQUAL_UINT32(live_before, live_textures());
}
// #endregion

// #region refs and module contracts

void test_atlas_ref_to_an_absent_name_warns(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    (void)activate_blob(buf, size);
    nt_log_add_sink(capture_warnings, NULL);
    nt_atlas_region_ref_t ref = nt_atlas_ref(atlas_resource(), 0x7E57ABULL);
    TEST_ASSERT_EQUAL_UINT32(0, nt_atlas_ref_resolve(&ref).id);
    TEST_ASSERT_EQUAL_UINT32(1, s_warning_count);
    TEST_ASSERT_NOT_NULL(strstr(s_last_warning, "nt_atlas_ref_resolve"));
    /* The cache holds the miss until the resource publishes another object. */
    TEST_ASSERT_EQUAL_UINT32(0, nt_atlas_ref_resolve(&ref).id);
    TEST_ASSERT_EQUAL_UINT32(1, s_warning_count);
}

void test_atlas_ref_to_another_type_asserts(void) {
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_create_pack((nt_hash32_t){0xF00U}, 0));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_register((nt_hash32_t){0xF00U}, (nt_hash64_t){0xF01ULL}, NT_ASSET_TEXTURE, 7U));
    const nt_resource_t texture = nt_resource_request((nt_hash64_t){0xF01ULL}, NT_ASSET_TEXTURE);
    nt_resource_step();
    nt_atlas_region_ref_t ref = nt_atlas_ref(texture, FIXTURE_R0_HASH);
    NT_TEST_EXPECT_ASSERT((void)nt_atlas_ref_resolve(&ref));
}

void test_atlas_shutdown_with_a_live_atlas_asserts(void) {
    uint8_t buf[512];
    uint32_t size = 0;
    build_fixture_blob(buf, sizeof(buf), &size);
    (void)activate_blob(buf, size);
    NT_TEST_EXPECT_ASSERT(nt_atlas_shutdown());
}

// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_atlas_activates_regions_geometry_and_pages);
    RUN_TEST(test_atlas_find_region_by_hash);
    RUN_TEST(test_atlas_region_index_out_of_range_asserts);
    RUN_TEST(test_atlas_region_field_passthrough);
    RUN_TEST(test_atlas_hash_collisions_probe_correctly);
    RUN_TEST(test_atlas_finds_each_of_1000_regions);
    RUN_TEST(test_atlas_uv_passthrough_d4_transform);
    RUN_TEST(test_atlas_positions_hold_trim_and_scale_not_origin);
    RUN_TEST(test_atlas_replacement_is_a_new_object_and_refs_follow_by_name);
    RUN_TEST(test_atlas_unmount_destroys_object_and_pages);
    RUN_TEST(test_atlas_restore_gpu_rebuilds_a_new_object);
    RUN_TEST(test_atlas_page_over_device_limit_fails_and_rolls_back);
    RUN_TEST(test_atlas_ref_to_an_absent_name_warns);
    RUN_TEST(test_atlas_ref_to_another_type_asserts);
    RUN_TEST(test_atlas_shutdown_with_a_live_atlas_asserts);
    return UNITY_END();
}
