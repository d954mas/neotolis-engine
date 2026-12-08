#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_gfx_test_notes.h"

#include <string.h>

/* clang-format off */
#include "color/nt_color.h"
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h"
#include "nt_vertex_locations.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "log/nt_log.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "transform_comp/nt_transform_comp.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "test_helpers/nt_assert_trap.h"
#include "unity.h"
/* clang-format on */

static nt_instance_layout_t skinned_layout(void) { return nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout); }

static nt_mesh_t make_mesh_at(uint8_t location) {
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 36];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *header = (NtMeshAssetHeader *)blob;
    header->magic = NT_MESH_MAGIC;
    header->version = NT_MESH_VERSION;
    header->stream_count = 1;
    header->vertex_count = 3;
    header->vertex_data_size = 36;

    NtStreamDesc *stream = (NtStreamDesc *)(blob + sizeof(*header));
    stream->type = NT_STREAM_FLOAT32;
    stream->count = 3;
    stream->location = location;

    float *vertices = (float *)(blob + sizeof(*header) + sizeof(*stream));
    vertices[3] = 1.0F;
    vertices[7] = 1.0F;
    return (nt_mesh_t){.id = nt_gfx_activate_mesh(blob, sizeof(blob))};
}

static nt_mesh_t make_mesh(void) { return make_mesh_at(NT_LOC_POSITION); }

static nt_mesh_t make_indexed_mesh(void) {
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 36 + 6];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *header = (NtMeshAssetHeader *)blob;
    header->magic = NT_MESH_MAGIC;
    header->version = NT_MESH_VERSION;
    header->stream_count = 1;
    header->index_type = 1;
    header->vertex_count = 3;
    header->index_count = 3;
    header->vertex_data_size = 36;
    header->index_data_size = 6;

    NtStreamDesc *stream = (NtStreamDesc *)(blob + sizeof(*header));
    stream->type = NT_STREAM_FLOAT32;
    stream->count = 3;
    stream->location = NT_LOC_POSITION;

    uint16_t *indices = (uint16_t *)(blob + sizeof(*header) + sizeof(*stream) + 36);
    indices[0] = 0;
    indices[1] = 1;
    indices[2] = 2;
    return (nt_mesh_t){.id = nt_gfx_activate_mesh(blob, sizeof(blob))};
}

static nt_texture_t make_deformation_texture(void) {
    static const float identity[12] = {
        1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F,
    };
    return nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 3,
        .height = 1,
        .data = identity,
        .format = NT_TEXTURE_FORMAT_RGBA32F,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .label = "skin_test_deformation",
    });
}

static bool s_surface_pack_created;

static nt_resource_t make_surface_resource(void) {
    const nt_hash32_t pack_id = nt_hash32_str("skinned_renderer_test_pack");
    const nt_hash64_t resource_id = nt_hash64_str("skinned_renderer_surface");
    if (!s_surface_pack_created) {
        nt_resource_create_pack(pack_id, 2);
        s_surface_pack_created = true;
    }
    static const uint8_t white[4] = {255, 255, 255, 255};
    nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 1,
        .height = 1,
        .data = white,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .label = "skin_test_surface",
    });
    nt_resource_register(pack_id, resource_id, NT_ASSET_TEXTURE, texture.id);
    nt_resource_t resource = nt_resource_request(resource_id, NT_ASSET_TEXTURE);
    nt_resource_step();
    return resource;
}

/* u_skin_matrices is a draw texture: materials declare only their own textures. */
static nt_material_t make_material_ex(nt_program_t program, nt_resource_t surface) {
    nt_material_create_desc_t desc = {
        .program = program,
        .depth_test = true,
        .depth_write = true,
        .cull_mode = NT_CULL_BACK,
        .label = "skin_test_material",
    };
    if (surface.id != 0) {
        desc.textures[0] = (nt_material_texture_desc_t){.name = "u_surface", .resource = surface};
        desc.texture_count = 1;
    }
    return nt_material_create(&desc);
}

static nt_material_t make_material(nt_program_t program) { return make_material_ex(program, NT_RESOURCE_INVALID); }

static uint32_t s_draw_mark; /* fake draw trace length when the last draw began */

/* Counts come from the backend trace, so a run the renderer skips is not counted. */
static uint32_t drawn_calls(void) {
    TEST_ASSERT_FALSE(nt_gfx_fake_draw_trace_overflowed());
    return nt_gfx_fake_draw_trace_count() - s_draw_mark;
}

static uint32_t drawn_instances(void) {
    uint32_t total = 0;
    for (uint32_t i = s_draw_mark; i < nt_gfx_fake_draw_trace_count(); i++) {
        total += nt_gfx_fake_draw_trace_at(i).instance_count;
    }
    return total;
}

/* Leaves the pass the tests draw in closed and opens the next frame with empty frame storage. */
static void begin_storage_frame(void) {
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

static void record_skinned_draw(uint32_t stream, nt_mesh_t mesh, nt_material_t material, nt_texture_t deformation, uint32_t count) {
    uint32_t offset = 0;
    nt_skinned_mesh_instance_t *inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(stream, count * (uint32_t)sizeof(*inst), 4, &offset);
    for (uint32_t i = 0; i < count; i++) {
        inst[i] = (nt_skinned_mesh_instance_t){.skin_origins = {(uint16_t)i, 0, (uint16_t)i, 0}, .color = NT_RGBA8(255, 255, 255, 255)};
    }
    nt_mesh_renderer_draw_skinned(mesh, material, deformation, skinned_layout(), nt_gfx_frame_buffer(stream), offset, count);
}

/* Records one skinned instance through the core in its own frame and executes it. */
static void core_draw_frame(nt_mesh_t mesh, nt_material_t material, nt_texture_t deformation) {
    nt_test_frame_next();
    s_draw_mark = nt_gfx_fake_draw_trace_count();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, deformation, 1);
    nt_test_frame_next();
}

void setUp(void) {
    nt_gfx_fake_reset();
    s_surface_pack_created = false;
    nt_gfx_init(&NT_GFX_TEST_DESC(.capture_capacity = 4096U, .capture_string_capacity = 16384U, .max_shaders = 8, .max_programs = 8, .max_pipelines = 16, .max_buffers = 32, .max_textures = 16,
                                  .max_meshes = 8,
                                  /* 48 non-mesh inputs + the per-(mesh, stream) vertex inputs of 8 meshes. */
                                  .max_vertex_inputs = 96, .max_render_targets = 4));
    nt_gfx_begin_frame(0, 0);
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 16});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 16});
    nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = 16});
    nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = 16});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 16});
    nt_material_init(&(nt_material_desc_t){.max_materials = 16});
    nt_mesh_renderer_init();
    nt_test_frame_begin_pass();
    nt_gfx_fake_draw_trace_reset(true);
    s_draw_mark = 0;
}

void tearDown(void) {
    nt_test_frame_teardown();
    nt_mesh_renderer_shutdown();
    nt_material_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_resource_shutdown();
    nt_gfx_shutdown();
    nt_hash_shutdown();
}

void test_one_skinned_draw_binds_its_deformation_texture(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture = make_deformation_texture();
    nt_program_t program = nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1);
    nt_material_t material = make_material(program);

    core_draw_frame(mesh, material, texture);

    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_draw_trace_at(0).instance_count);
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, drawn_instances());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture), nt_gfx_fake_bound_texture_at(0));
}

void test_a_b_a_textures_reapply_complete_set(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture_a = make_deformation_texture();
    nt_texture_t texture_b = make_deformation_texture();
    nt_resource_t surface = make_surface_resource();
    const char *samplers[] = {"u_surface", "u_skin_matrices"};
    nt_material_t material = make_material_ex(nt_gfx_fake_make_program(samplers, 2), surface);

    nt_gfx_fake_reset();
    nt_test_frame_next();
    s_draw_mark = nt_gfx_fake_draw_trace_count();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_a, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_b, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_a, 1);
    nt_test_frame_next();

    const uint32_t surface_backend = nt_gfx_test_texture_backend_id((nt_texture_t){.id = nt_resource_get(surface)});
    const uint32_t a_backend = nt_gfx_test_texture_backend_id(texture_a);
    const uint32_t b_backend = nt_gfx_test_texture_backend_id(texture_b);
    /* Every draw applies the complete set; gfx records only the units that changed in the pass. */
    TEST_ASSERT_EQUAL_UINT32(3, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]);
    const uint32_t expected[4] = {surface_backend, a_backend, b_backend, a_backend};
    TEST_ASSERT_EQUAL_UINT32(4, nt_gfx_fake_bound_texture_count());
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_UINT32(expected[i], nt_gfx_fake_bound_texture_at(i));
    }
    const uint32_t default_backend = nt_gfx_test_sampler_backend_id(nt_gfx_get_texture_default_sampler(texture_a));
    TEST_ASSERT_EQUAL_UINT32(default_backend, nt_gfx_fake_last_sampler(1));
}

void test_separate_frames_replay_supplied_texture_set(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));

    core_draw_frame(mesh, material, texture);
    nt_gfx_fake_reset();
    core_draw_frame(mesh, material, texture);

    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture), nt_gfx_fake_bound_texture_at(0));
}

void test_material_transition_reapplies_complete_surface_and_skin_set(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture = make_deformation_texture();
    nt_resource_t surface = make_surface_resource();
    const char *samplers[] = {"u_surface", "u_skin_matrices"};
    nt_program_t program = nt_gfx_fake_make_program(samplers, 2);
    nt_material_t material_a = make_material_ex(program, surface);
    nt_material_t material_b = make_material_ex(program, surface);

    nt_gfx_fake_reset();
    nt_test_frame_next();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material_a, texture, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material_b, texture, 1);
    nt_test_frame_next();

    /* The transition applies the complete set again; its units equal the pass state, so it ends CACHE. */
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_slot_at(0));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_slot_at(1));
}

void test_indexed_and_nonindexed_meshes_use_matching_draw_paths(void) {
    nt_mesh_t indexed = make_indexed_mesh();
    nt_mesh_t nonindexed = make_mesh();
    nt_texture_t texture = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));

    nt_test_frame_next();
    s_draw_mark = nt_gfx_fake_draw_trace_count();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, indexed, material, texture, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, nonindexed, material, texture, 1);
    nt_test_frame_next();

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_draw_trace_at(0).num_indices);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_at(1).num_indices);
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
void test_zero_and_destroyed_deformation_texture_assert(void) {
    nt_mesh_t mesh = make_mesh();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));
    nt_texture_t destroyed = make_deformation_texture();
    begin_storage_frame();
    nt_gfx_destroy_texture(destroyed);
    nt_gfx_begin_pass(&(nt_pass_desc_t){0});

    NT_TEST_EXPECT_ASSERT(core_draw_frame(mesh, material, (nt_texture_t){0}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "ready deformation texture"));

    NT_TEST_EXPECT_ASSERT(core_draw_frame(mesh, material, destroyed));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "ready deformation texture"));
}

/* A hand-built mesh may place a stream anywhere below 16; one on the instance color slot asserts at the bind. */
void test_skinned_mesh_stream_cannot_overlap_the_color_location(void) {
    nt_texture_t texture = make_deformation_texture();
    nt_program_t program = nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1);
    nt_mesh_t mesh = make_mesh_at(NT_INST_LOC_COLOR);
    nt_material_t material = make_material(program);

    begin_storage_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "share a location"));
}
#endif

/* The core draws caller-packed skinned instances with no entity component and binds the
 * deformation as its draw texture; one allocation serves two passes and uploads once. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_core_draw_binds_the_deformation_draw_texture_across_passes(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    begin_storage_frame();
    nt_gfx_fake_reset();
    s_draw_mark = nt_gfx_fake_draw_trace_count();
    uint32_t offset = 0;
    nt_skinned_mesh_instance_t *instance = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, sizeof(nt_skinned_mesh_instance_t), 4, &offset);
    *instance = (nt_skinned_mesh_instance_t){.skin_origins = {3, 0, 3, 0}, .color = NT_RGBA8(255, 255, 255, 255)};
    nt_mesh_instance_world_rows(instance->world_rows, world);
    for (int pass = 0; pass < 2; pass++) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
        nt_mesh_renderer_draw_skinned(mesh, material, texture, skinned_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, 1);
        nt_gfx_end_pass();
    }
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_update_buffer_count()); /* recording writes no buffer */
    nt_test_frame_end();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_update_buffer_count()); /* one upload for both passes */
    TEST_ASSERT_EQUAL_UINT32(offset, nt_gfx_fake_last_instance_offset());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture), nt_gfx_fake_bound_texture_at(0));
    nt_test_frame_open();
}

/* Skinned draws read only the named stream's allocations and assert out-of-range counts. */
void test_skinned_draws_route_to_their_stream(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));

    nt_test_frame_next();
    const uint32_t general = g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used;
    record_skinned_draw(NT_GFX_FRAME_VERTEX + 1, mesh, material, texture, 1);
    TEST_ASSERT_EQUAL_UINT32(general, g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used);
    TEST_ASSERT_EQUAL_UINT32(sizeof(nt_skinned_mesh_instance_t), g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX + 1].used);
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw_skinned(mesh, material, texture, skinned_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1), 0, 2));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "instances lie outside"));
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1)), nt_gfx_fake_last_instance_buffer());
}

/* Skinned draws use the mesh's vertex input per stream too: two streams make two, each reading
 * its own buffer, and returning to a stream reuses its vertex input. */
void test_skinned_vertex_input_versions_per_stream(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));
    nt_gfx_fake_reset();
    for (uint32_t pass = 0; pass < 2; pass++) {
        for (uint32_t k = 0; k < 2; k++) {
            nt_test_frame_next();
            record_skinned_draw(NT_GFX_FRAME_VERTEX + k, mesh, material, texture, 1);
            nt_test_frame_next();
            TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + k)), nt_gfx_fake_last_instance_buffer());
        }
    }
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_vertex_input_create_count());
}

/* One material and one deformation texture over two meshes: the mesh change skips material work. */
void test_mesh_only_change_skips_the_texture_set(void) {
    nt_texture_t texture = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));
    nt_mesh_t mesh_a = make_mesh();
    nt_mesh_t mesh_b = make_mesh();

    nt_gfx_fake_reset();
    nt_test_frame_next();
    s_draw_mark = nt_gfx_fake_draw_trace_count();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh_a, material, texture, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh_b, material, texture, 1);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]);
}

/* A/B/A deformation textures with one material: each draw re-applies the texture set, but the
 * material's params bind once. */
void test_deformation_change_reapplies_textures_not_params(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture_a = make_deformation_texture();
    nt_texture_t texture_b = make_deformation_texture();
    nt_material_t material = nt_material_create(&(nt_material_create_desc_t){
        .program = nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1),
        .params = (const float[4]){1.0F, 1.0F, 1.0F, 1.0F},
        .params_size = 4 * sizeof(float),
        .label = "skin_test_material_with_param",
    });

    nt_gfx_fake_reset();
    nt_test_frame_next();
    s_draw_mark = nt_gfx_fake_draw_trace_count();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_a, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_b, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_a, 1);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(3, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(3, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_ubo_bind_count());
}

/* A loss during restore can leave the deformation texture and meshes 0; draw_skinned returns before reading them. */
static void test_draw_skinned_on_a_lost_context_skips_handle_checks(void) {
    nt_gfx_fake_set_context_lost(true);
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}); /* the failed create latches the loss */
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_mesh_renderer_draw_skinned((nt_mesh_t){0}, (nt_material_t){0}, (nt_texture_t){0}, (nt_instance_layout_t){0}, (nt_buffer_t){0}, 0, 1);
    nt_gfx_fake_set_context_lost(false);
}

/* One pipeline cache: a skinned draw and a plain list of one material build one pipeline. */
void test_skinned_and_plain_draws_share_one_pipeline(void) {
    nt_texture_t texture = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program(NULL, 0));
    nt_mesh_t skinned_mesh = make_mesh();
    nt_mesh_t plain_mesh = make_mesh();
    nt_entity_t plain_entity = nt_entity_create();
    TEST_ASSERT_TRUE(nt_transform_comp_add(plain_entity));
    TEST_ASSERT_TRUE(nt_mesh_comp_add(plain_entity));
    TEST_ASSERT_TRUE(nt_material_comp_add(plain_entity));
    TEST_ASSERT_TRUE(nt_drawable_comp_add(plain_entity));
    *nt_mesh_comp_handle(plain_entity) = plain_mesh;
    *nt_material_comp_handle(plain_entity) = material;
    nt_drawable_comp_set_color(plain_entity, 0xFFFFFFFFU);
    nt_transform_comp_update();
    nt_render_item_t plain = {.entity = plain_entity.id, .batch_key = nt_mesh_renderer_batch_key(material, plain_mesh)};

    nt_test_frame_next();
    s_draw_mark = nt_gfx_fake_draw_trace_count();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, skinned_mesh, material, texture, 1);
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &plain, 1);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
}

/* The deformation texture joins the material's set as u_skin_matrices; a material that still
 * declares u_skin_matrices asserts. */
void test_core_draw_appends_the_deformation_to_the_material_set(void) {
    nt_mesh_t mesh = make_mesh();
    nt_resource_t surface = make_surface_resource();
    nt_texture_t texture = make_deformation_texture();
    const char *samplers[] = {"u_surface", "u_skin_matrices"};
    nt_material_t material = make_material_ex(nt_gfx_fake_make_program(samplers, 2), surface);
    nt_material_t stale = nt_material_create(&(nt_material_create_desc_t){
        .program = nt_gfx_fake_make_program(samplers, 2),
        .textures = {{.name = "u_surface", .resource = surface}, {.name = "u_skin_matrices", .resource = surface}},
        .texture_count = 2,
        .label = "skin_test_stale_material",
    });

    nt_gfx_fake_reset();
    core_draw_frame(mesh, material, texture);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id((nt_texture_t){.id = nt_resource_get(surface)}), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture), nt_gfx_fake_bound_texture_at(1));

#if NT_ASSERT_MODE == NT_ASSERT_FULL
    NT_TEST_EXPECT_ASSERT(core_draw_frame(mesh, stale, texture));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "appears more than once"));
#else
    (void)stale;
#endif
}

#if NT_GFX_CAPTURE_ENABLED
/* A deformation-only split notes the same material and mesh for both draws. */
void test_deformation_split_notes_the_same_material_and_mesh(void) {
    nt_mesh_t mesh = make_mesh();
    nt_texture_t texture_a = make_deformation_texture();
    nt_texture_t texture_b = make_deformation_texture();
    nt_material_t material = make_material(nt_gfx_fake_make_program((const char *const[]){"u_skin_matrices"}, 1));

    nt_gfx_capture_request();
    nt_test_frame_next();
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_a, 1);
    record_skinned_draw(NT_GFX_FRAME_VERTEX, mesh, material, texture_b, 1);

    const uint32_t notes[2] = {nt_test_note(0, "mesh"), nt_test_note(nt_test_note(0, "mesh") + 1U, "mesh")};
    const uint32_t count = nt_test_capture_open().count;
    TEST_ASSERT_LESS_THAN_UINT32(count, notes[1]);
    TEST_ASSERT_EQUAL_UINT32(count, nt_test_note(notes[1] + 1U, "mesh"));
    for (uint32_t i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_STRING(nt_material_get_info(material)->label, nt_test_note_str(notes[i], "material"));
        TEST_ASSERT_EQUAL_UINT32(mesh.id, nt_test_note_u32(notes[i], "mesh"));
        TEST_ASSERT_EQUAL(NT_GFX_RESULT_ACCEPTED, nt_test_next_draw_result(notes[i]));
    }
    nt_test_frame_next();
}
#endif

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_one_skinned_draw_binds_its_deformation_texture);
#if NT_GFX_CAPTURE_ENABLED
    RUN_TEST(test_deformation_split_notes_the_same_material_and_mesh);
#endif
    RUN_TEST(test_a_b_a_textures_reapply_complete_set);
    RUN_TEST(test_separate_frames_replay_supplied_texture_set);
    RUN_TEST(test_material_transition_reapplies_complete_surface_and_skin_set);
    RUN_TEST(test_indexed_and_nonindexed_meshes_use_matching_draw_paths);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_zero_and_destroyed_deformation_texture_assert);
    RUN_TEST(test_skinned_mesh_stream_cannot_overlap_the_color_location);
#endif
    RUN_TEST(test_core_draw_binds_the_deformation_draw_texture_across_passes);
    RUN_TEST(test_skinned_draws_route_to_their_stream);
    RUN_TEST(test_skinned_vertex_input_versions_per_stream);
    RUN_TEST(test_deformation_change_reapplies_textures_not_params);
    RUN_TEST(test_mesh_only_change_skips_the_texture_set);
    RUN_TEST(test_draw_skinned_on_a_lost_context_skips_handle_checks);
    RUN_TEST(test_skinned_and_plain_draws_share_one_pipeline);
    RUN_TEST(test_core_draw_appends_the_deformation_to_the_material_set);
    return UNITY_END();
}
