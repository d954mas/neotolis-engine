#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "atlas/nt_atlas.h"
#include "graphics/nt_gfx.h"
#include "nt_atlas_format.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_test_pack.h"
#include "unity.h"

/* The activator asserts malformed structure: each blob goes through a real pack and resource step. */

#define BLOB_ATLAS_ID 0xA71A5ULL
#define MAX_TEST_PACKS 4

static uint8_t *s_packs[MAX_TEST_PACKS];
static uint32_t s_pack_count;

void setUp(void) {
    nt_test_assert_install();
    nt_gfx_fake_reset();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = 4, .max_buffers = 16, .max_textures = 16, .max_meshes = 4, .max_vertex_inputs = 4, .max_render_targets = 4));
    nt_resource_init(NULL);
    nt_atlas_init(MAX_TEST_PACKS);
    s_pack_count = 0;
}

void tearDown(void) {
    nt_resource_shutdown();
    nt_atlas_shutdown();
    nt_gfx_shutdown();
    for (uint32_t i = 0; i < s_pack_count; i++) {
        free(s_packs[i]);
        s_packs[i] = NULL;
    }
}

static uint32_t build_blob_pages(uint8_t *out, uint32_t cap, uint16_t page_count) {
    const uint32_t page_bytes = (uint32_t)page_count * (uint32_t)sizeof(uint64_t);
    const uint32_t vertex_offset = (uint32_t)sizeof(NtAtlasHeader) + page_bytes + (uint32_t)sizeof(NtAtlasRegion);
    const uint32_t index_offset = vertex_offset + (4U * ((uint32_t)sizeof(float[2]) + (uint32_t)sizeof(NtAtlasUv)));
    const uint32_t total = index_offset + (6U * (uint32_t)sizeof(uint16_t));
    TEST_ASSERT_TRUE_MESSAGE(total <= cap, "mock blob buffer too small");
    memset(out, 0, total);

    NtAtlasHeader *hdr = (NtAtlasHeader *)out;
    hdr->magic = NT_ATLAS_MAGIC;
    hdr->version = NT_ATLAS_VERSION;
    hdr->region_count = 1;
    hdr->page_count = page_count;
    hdr->vertex_offset = vertex_offset;
    hdr->total_vertex_count = 4;
    hdr->index_offset = index_offset;
    hdr->total_index_count = 6;
    hdr->inverse_pixels_per_unit = 1.0F;

    for (uint16_t pg = 0; pg < page_count; pg++) {
        const uint64_t tid = 0xA000ULL + pg;
        memcpy(out + sizeof(NtAtlasHeader) + ((size_t)pg * sizeof(uint64_t)), &tid, sizeof(uint64_t));
    }

    NtAtlasRegion *region = (NtAtlasRegion *)(out + sizeof(NtAtlasHeader) + page_bytes);
    region->name_hash = 0x0FFULL;
    region->source_w = 8;
    region->source_h = 8;
    region->vertex_start = 0;
    region->vertex_count = 4;
    region->index_start = 0;
    region->index_count = 6;
    region->page_index = 0;

    static const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    memcpy(out + index_offset, indices, sizeof(indices));
    return total;
}

static uint32_t build_blob(uint8_t *out, uint32_t cap) { return build_blob_pages(out, cap, 1); }

/* Mounts the atlas bytes with `page_count` 1x1 pages named as build_blob_pages names them. */
static nt_hash32_t mount_blob(const uint8_t *buf, uint32_t size, uint16_t page_count) {
    TEST_ASSERT_TRUE_MESSAGE(s_pack_count < MAX_TEST_PACKS, "test pack overflow");
    nt_test_page_t pages[NT_ATLAS_MAX_PAGES];
    for (uint16_t pg = 0; pg < page_count; pg++) {
        pages[pg] = (nt_test_page_t){.id = 0xA000ULL + pg, .w = 1, .h = 1};
    }
    uint32_t pack_size = 0;
    uint8_t *pack = nt_test_build_atlas_pack(BLOB_ATLAS_ID, buf, size, pages, page_count, &pack_size);
    TEST_ASSERT_NOT_NULL(pack);
    s_packs[s_pack_count] = pack;
    const nt_hash32_t pack_id = {0xBA0U + s_pack_count++};
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(pack_id, 0));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(pack_id, pack, pack_size));
    (void)nt_resource_request((nt_hash64_t){BLOB_ATLAS_ID}, NT_ASSET_ATLAS);
    return pack_id;
}

/* Activation asserts `want` before it builds any state; the pack then goes so the next blob runs alone. */
static void assert_blob_asserts_with_pages(const uint8_t *buf, uint32_t size, uint16_t page_count, const char *want) {
    const nt_hash32_t pack_id = mount_blob(buf, size, page_count);
    NT_TEST_EXPECT_ASSERT(nt_resource_step());
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(nt_test_assert_last_expr, want), nt_test_assert_last_expr);
    nt_resource_unmount(pack_id);
}

static void assert_blob_asserts(const uint8_t *buf, uint32_t size, const char *want) { assert_blob_asserts_with_pages(buf, size, 1, want); }

#define NOT_PACKED "do not fill the blob"
#define UNDECLARED_PAGE "undeclared page"
#define SPAN_OOB "total_vertex_count - region->vertex_start" /* the expression outgrows the captured 256 chars */

static void assert_blob_activates(const uint8_t *buf, uint32_t size, uint16_t page_count) {
    const nt_hash32_t pack_id = mount_blob(buf, size, page_count);
    nt_resource_step();
    const nt_atlas_t atlas = {nt_resource_get(nt_resource_request((nt_hash64_t){BLOB_ATLAS_ID}, NT_ASSET_ATLAS))};
    TEST_ASSERT_NOT_EQUAL_UINT32_MESSAGE(0, atlas.id, "a valid blob must activate");
    TEST_ASSERT_EQUAL_UINT32(1, nt_atlas_region_count(atlas));
    TEST_ASSERT_EQUAL_UINT8(page_count, nt_atlas_page_count(atlas));
    nt_resource_unmount(pack_id);
    nt_resource_step();
}

void test_valid_blob_activates(void) {
    uint8_t buf[512];
    assert_blob_activates(buf, build_blob(buf, sizeof(buf)), 1);
}

void test_pageless_regioned_blob_asserts(void) {
    uint8_t buf[512];
    assert_blob_asserts_with_pages(buf, build_blob_pages(buf, sizeof(buf), 0), 0, UNDECLARED_PAGE); /* a region with no backing page */
}

void test_page_count_over_cap_asserts(void) {
    uint8_t buf[512];
    /* Layout is consistent for MAX+1 pages: the cap guard rejects before any page lookup. */
    assert_blob_asserts_with_pages(buf, build_blob_pages(buf, sizeof(buf), NT_ATLAS_MAX_PAGES + 1), 0, "over the cap");
    /* Control: the same layout at exactly the cap activates. */
    assert_blob_activates(buf, build_blob_pages(buf, sizeof(buf), NT_ATLAS_MAX_PAGES), NT_ATLAS_MAX_PAGES);
}

void test_page_absent_from_the_pack_asserts(void) {
    uint8_t buf[512];
    assert_blob_asserts_with_pages(buf, build_blob(buf, sizeof(buf)), 0, "missing from the pack"); /* the page id names no entry */
}

void test_truncated_blob_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    assert_blob_asserts(buf, size - 1U, NOT_PACKED); /* a truncated blob */
}

/* Regions sit after the page-id table in every blob this TU builds. */
static NtAtlasRegion *blob_region0(uint8_t *buf) { return (NtAtlasRegion *)(buf + sizeof(NtAtlasHeader) + (((size_t)((NtAtlasHeader *)buf)->page_count) * sizeof(uint64_t))); }

void test_page_index_unbacked_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    NtAtlasRegion *region = blob_region0(buf);
    /* Boundary: page_index == page_count is the first slot without a page. */
    region->page_index = 1;
    assert_blob_asserts(buf, size, UNDECLARED_PAGE); /* a region on an unbacked page */
    region->page_index = NT_ATLAS_MAX_PAGES;
    assert_blob_asserts(buf, size, UNDECLARED_PAGE); /* page_index past the slot array */
}

void test_region_without_geometry_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    blob_region0(buf)->vertex_count = 0;
    assert_blob_asserts(buf, size, "without geometry");
}

void test_vertex_span_oob_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    NtAtlasRegion *region = blob_region0(buf);
    region->vertex_start = 3;
    region->vertex_count = 4;
    assert_blob_asserts(buf, size, SPAN_OOB); /* a vertex span past total_vertex_count */
}

void test_index_span_oob_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    NtAtlasRegion *region = blob_region0(buf);
    region->index_start = 5;
    region->index_count = 6;
    assert_blob_asserts(buf, size, SPAN_OOB); /* an index span past total_index_count */
}

void test_vertex_offset_gap_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    ((NtAtlasHeader *)buf)->vertex_offset += 4;
    assert_blob_asserts(buf, size, NOT_PACKED); /* a non-canonical vertex_offset */
}

void test_index_offset_gap_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    ((NtAtlasHeader *)buf)->index_offset += 4;
    assert_blob_asserts(buf, size, NOT_PACKED); /* a non-canonical index_offset */
}

void test_truncated_index_section_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    /* Blob ends mid-index-section: the span math must reject, not read past. */
    assert_blob_asserts(buf, size - 2U, NOT_PACKED);
}

void test_truncated_position_or_uv_section_asserts(void) {
    uint8_t buf[512];
    const uint32_t size = build_blob(buf, sizeof(buf));
    const NtAtlasHeader *hdr = (const NtAtlasHeader *)buf;
    assert_blob_asserts(buf, hdr->vertex_offset + (4U * (uint32_t)sizeof(float[2])) - 1U, NOT_PACKED); /* truncated positions */
    assert_blob_asserts(buf, hdr->index_offset - 1U, NOT_PACKED);                                      /* truncated UVs */
    assert_blob_activates(buf, size, 1);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_valid_blob_activates);
    RUN_TEST(test_truncated_position_or_uv_section_asserts);
    RUN_TEST(test_pageless_regioned_blob_asserts);
    RUN_TEST(test_page_count_over_cap_asserts);
    RUN_TEST(test_page_absent_from_the_pack_asserts);
    RUN_TEST(test_truncated_blob_asserts);
    RUN_TEST(test_page_index_unbacked_asserts);
    RUN_TEST(test_region_without_geometry_asserts);
    RUN_TEST(test_vertex_span_oob_asserts);
    RUN_TEST(test_index_span_oob_asserts);
    RUN_TEST(test_vertex_offset_gap_asserts);
    RUN_TEST(test_index_offset_gap_asserts);
    RUN_TEST(test_truncated_index_section_asserts);
    return UNITY_END();
}
