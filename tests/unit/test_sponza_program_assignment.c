#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_test_pack.h"
#include "test_helpers/nt_test_pack_io.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "material/nt_material.h"

/* Keep the production loader in the same translation unit. */
#define main nt_sponza_example_main
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the real static loader.
#include "../../examples/sponza/main.c"
#undef main

#include "graphics/nt_gfx_internal.h"
#include "nt_blob_format.h"
#include "nt_shader_format.h"
#include "unity.h"

#define TEST_NODE_COUNT 4U

static uint32_t s_test_pack_count;
static const uint8_t s_expected_types[TEST_NODE_COUNT] = {SPONZA_SHADER_FULL, SPONZA_SHADER_DIFFUSE, SPONZA_SHADER_ALPHA, SPONZA_SHADER_DIFFUSE};

static const nt_hash64_t s_vertex_ids[3] = {
    ASSET_SHADER_ASSETS_SHADERS_SPONZA_FULL_VERT,
    ASSET_SHADER_ASSETS_SHADERS_SPONZA_DIFFUSE_VERT,
    ASSET_SHADER_ASSETS_SHADERS_SPONZA_ALPHA_VERT,
};
static const nt_hash64_t s_fragment_ids[3] = {
    ASSET_SHADER_ASSETS_SHADERS_SPONZA_FULL_FRAG,
    ASSET_SHADER_ASSETS_SHADERS_SPONZA_DIFFUSE_FRAG,
    ASSET_SHADER_ASSETS_SHADERS_SPONZA_ALPHA_FRAG,
};

static void load_asset(nt_hash64_t rid, uint8_t type, const void *data, uint32_t size) {
    const uint32_t header_size = (uint32_t)(sizeof(NtPackHeader) + sizeof(NtAssetEntry));
    const uint32_t total_size = header_size + size;
    uint8_t *blob = (uint8_t *)calloc(1, total_size);
    TEST_ASSERT_NOT_NULL(blob);
    NtPackHeader *header = (NtPackHeader *)blob;
    *header = (NtPackHeader){
        .magic = NT_PACK_MAGIC,
        .version = NT_PACK_VERSION,
        .asset_count = 1,
    };
    NtAssetEntry *entry = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    *entry = (NtAssetEntry){.resource_id = rid.value, .offset = header_size, .size = size, .owner_entry = 0, .asset_type = type};
    memcpy(blob + header_size, data, size);
    header->checksum = nt_test_pack_checksum(blob, total_size);

    char path[16];
    (void)snprintf(path, sizeof path, "asset_%u", s_test_pack_count++);
    nt_resource_assign_all(nt_test_open_pack(path, blob, total_size));
}

static void load_manifest(void) {
    uint8_t bytes[sizeof(NtBlobAssetHeader) + sizeof(SponzaManifestHeader) + (TEST_NODE_COUNT * sizeof(SponzaManifestNode))] = {0};
    const NtBlobAssetHeader blob_header = {.magic = NT_BLOB_MAGIC, .version = NT_BLOB_VERSION};
    const SponzaManifestHeader manifest_header = {.node_count = TEST_NODE_COUNT};
    memcpy(bytes, &blob_header, sizeof(blob_header));
    memcpy(bytes + sizeof(blob_header), &manifest_header, sizeof(manifest_header));
    for (uint32_t i = 0; i < TEST_NODE_COUNT; i++) {
        SponzaManifestNode node = {.mesh_rid = 100U + i, .base_color = {1.0F, 1.0F, 1.0F, 1.0F}, .shader_type = (i == 3U) ? UINT8_MAX : (uint8_t)i};
        node.transform[0] = 1.0F;
        node.transform[5] = 1.0F;
        node.transform[10] = 1.0F;
        node.transform[15] = 1.0F;
        memcpy(bytes + sizeof(blob_header) + sizeof(manifest_header) + (i * sizeof(node)), &node, sizeof(node));
    }
    load_asset(ASSET_BLOB_SPONZA_MANIFEST, NT_ASSET_BLOB, bytes, sizeof(bytes));
    nt_resource_step();
    nt_material_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(s_manifest_handle));
    load_scene_from_manifest();
    TEST_ASSERT_TRUE(s_scene_loaded);
    TEST_ASSERT_EQUAL_UINT32(TEST_NODE_COUNT, s_entity_count);
}

static void load_stage(uint32_t type, nt_shader_stage_t stage) {
    static const char source[] = "void main(){}";
    uint8_t bytes[sizeof(NtShaderCodeHeader) + sizeof(source)];
    const NtShaderCodeHeader header = {.magic = NT_SHADER_CODE_MAGIC, .version = NT_SHADER_CODE_VERSION, .stage = (uint8_t)stage, .code_size = sizeof(source)};
    memcpy(bytes, &header, sizeof(header));
    memcpy(bytes + sizeof(header), source, sizeof(source));
    load_asset(stage == NT_SHADER_STAGE_VERTEX ? s_vertex_ids[type] : s_fragment_ids[type], NT_ASSET_SHADER_CODE, bytes, sizeof(bytes));
}

static void step_resources(void) {
    nt_resource_step();
    nt_material_step();
}

static void load_all_stages(void) {
    for (uint32_t type = 0; type < 3U; type++) {
        load_stage(type, NT_SHADER_STAGE_VERTEX);
        load_stage(type, NT_SHADER_STAGE_FRAGMENT);
    }
    step_resources();
}

static nt_program_t material_program(uint32_t node) { return nt_material_get_info(s_materials[node])->program; }

/* A link finishes at a later begin_frame. The first three nodes have one shader type each. */
static void wait_scene_links(void) {
    for (uint32_t type = 0; type < 3U; type++) {
        nt_test_gfx_link_wait(material_program(type), 0, 0);
    }
}

static void assert_scene_programs(void) {
    for (uint32_t i = 0; i < TEST_NODE_COUNT; i++) {
        const uint8_t type = s_expected_types[i];
        const nt_shader_t vs = {nt_resource_get(s_shaders[type].vs)};
        const nt_shader_t fs = {nt_resource_get(s_shaders[type].fs)};
        TEST_ASSERT_TRUE(nt_gfx_program_ready(material_program(i)));
        TEST_ASSERT_EQUAL_UINT32(nt_gfx_make_program(vs, fs, NULL).id, material_program(i).id);
        TEST_ASSERT_EQUAL_UINT32(s_materials[i].id, nt_material_comp_handle(s_entities[i])->id);
    }
    TEST_ASSERT_EQUAL_UINT32(material_program(SPONZA_SHADER_DIFFUSE).id, material_program(3).id);
    TEST_ASSERT_NOT_EQUAL_UINT32(material_program(0).id, material_program(1).id);
    TEST_ASSERT_NOT_EQUAL_UINT32(material_program(0).id, material_program(2).id);
    TEST_ASSERT_NOT_EQUAL_UINT32(material_program(1).id, material_program(2).id);
}

void setUp(void) {
    s_test_pack_count = 0;
    s_entity_count = 0;
    s_scene_loaded = false;
    memset(s_materials, 0, sizeof(s_materials));
    memset(s_entities, 0, sizeof(s_entities));
    memset(s_tex_handles, 0, sizeof(s_tex_handles));

    nt_gfx_desc_t gfx = nt_gfx_desc_defaults();
    gfx.max_programs = 8;
    nt_gfx_init(&gfx);
    nt_gfx_begin_frame(0, 0);
    nt_http_init();
    nt_blob_init(2);
    nt_resource_init();
    nt_resource_register_type(NT_ASSET_BLOB, nt_blob_activate, nt_blob_deactivate);
    nt_resource_register_type(NT_ASSET_SHADER_CODE, nt_gfx_activate_shader, nt_gfx_deactivate_shader);
    nt_material_init(&(nt_material_desc_t){.max_materials = TEST_NODE_COUNT});
    nt_entity_init(&(nt_entity_desc_t){.max_entities = TEST_NODE_COUNT});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = TEST_NODE_COUNT});
    nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = TEST_NODE_COUNT});
    nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = TEST_NODE_COUNT});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = TEST_NODE_COUNT});

    for (uint32_t type = 0; type < 3U; type++) {
        s_shaders[type].vs = nt_resource_declare(s_vertex_ids[type], NT_ASSET_SHADER_CODE);
        s_shaders[type].fs = nt_resource_declare(s_fragment_ids[type], NT_ASSET_SHADER_CODE);
    }
    s_manifest_handle = nt_resource_declare(ASSET_BLOB_SPONZA_MANIFEST, NT_ASSET_BLOB);
}

void tearDown(void) {
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_material_shutdown();
    nt_resource_shutdown();
    nt_blob_shutdown();
    nt_http_shutdown();
    nt_gfx_shutdown();
    nt_hash_shutdown();
}

static void test_stages_before_manifest_gives_programs_at_material_creation(void) {
    load_all_stages();
    load_manifest();
    wait_scene_links();
    assert_scene_programs();
}

static void test_manifest_before_stages_gives_all_programs_in_one_step(void) {
    load_manifest();
    for (uint32_t i = 0; i < TEST_NODE_COUNT; i++) {
        TEST_ASSERT_EQUAL_UINT32(0, material_program(i).id);
    }
    load_all_stages();
    wait_scene_links();
    assert_scene_programs();
}

static void test_shader_pairs_arrive_in_separate_steps(void) {
    load_manifest();
    load_stage(SPONZA_SHADER_FULL, NT_SHADER_STAGE_VERTEX);
    step_resources();
    TEST_ASSERT_EQUAL_UINT32(0, material_program(0).id);

    load_stage(SPONZA_SHADER_FULL, NT_SHADER_STAGE_FRAGMENT);
    load_stage(SPONZA_SHADER_DIFFUSE, NT_SHADER_STAGE_VERTEX);
    step_resources();
    TEST_ASSERT_FALSE(nt_gfx_program_ready(material_program(0)));
    nt_test_gfx_link_wait(material_program(0), 0, 0);
    TEST_ASSERT_EQUAL_UINT32(0, material_program(1).id);
    TEST_ASSERT_EQUAL_UINT32(0, material_program(2).id);

    load_stage(SPONZA_SHADER_DIFFUSE, NT_SHADER_STAGE_FRAGMENT);
    load_stage(SPONZA_SHADER_ALPHA, NT_SHADER_STAGE_VERTEX);
    load_stage(SPONZA_SHADER_ALPHA, NT_SHADER_STAGE_FRAGMENT);
    step_resources();
    wait_scene_links();
    assert_scene_programs();
}

static void test_context_restore_gives_new_programs_to_existing_materials(void) {
    load_manifest();
    load_all_stages();
    wait_scene_links();
    assert_scene_programs();
    nt_material_t materials[TEST_NODE_COUNT];
    nt_program_t programs[TEST_NODE_COUNT];
    memcpy(materials, s_materials, sizeof(materials));
    for (uint32_t i = 0; i < TEST_NODE_COUNT; i++) {
        programs[i] = material_program(i);
    }

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_resource_restore_gpu();
    for (uint32_t i = 0; i < TEST_NODE_COUNT; i++) {
        TEST_ASSERT_EQUAL_UINT32(materials[i].id, s_materials[i].id);
        TEST_ASSERT_FALSE(nt_gfx_program_ready(material_program(i)));
    }

    step_resources();
    for (uint32_t i = 0; i < TEST_NODE_COUNT; i++) {
        TEST_ASSERT_NOT_EQUAL_UINT32(programs[i].id, material_program(i).id);
    }
    wait_scene_links();
    assert_scene_programs();
}

static void test_full_manifest_replaces_core(void) {
    load_manifest();
    const nt_blob_t core = {nt_resource_get(s_manifest_handle)};
    const nt_blob_view_t retained = nt_blob_read(core);
    const struct {
        NtBlobAssetHeader blob;
        SponzaManifestHeader manifest;
    } full = {.blob = {.magic = NT_BLOB_MAGIC, .version = NT_BLOB_VERSION}, .manifest = {.node_count = 0}};
    load_asset(ASSET_BLOB_SPONZA_MANIFEST, NT_ASSET_BLOB, &full, sizeof full);
    nt_resource_step();
    TEST_ASSERT_NOT_EQUAL_UINT32(core.id, nt_resource_get(s_manifest_handle));
    TEST_ASSERT_EQUAL_PTR(retained.data, nt_blob_read(core).data);
    TEST_ASSERT_EQUAL_UINT32(sizeof(SponzaManifestHeader), nt_blob_read((nt_blob_t){nt_resource_get(s_manifest_handle)}).size);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_full_manifest_replaces_core);
    RUN_TEST(test_stages_before_manifest_gives_programs_at_material_creation);
    RUN_TEST(test_manifest_before_stages_gives_all_programs_in_one_step);
    RUN_TEST(test_shader_pairs_arrive_in_separate_steps);
    RUN_TEST(test_context_restore_gives_new_programs_to_existing_materials);
    return UNITY_END();
}
