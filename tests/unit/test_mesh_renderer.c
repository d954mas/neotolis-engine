#define NT_LOG_DOMAIN "mesh_renderer_test"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_gfx_test_notes.h"
#include "test_helpers/nt_test_shaders.h"
/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <stdio.h>
#include <string.h>

/* clang-format off */
/* NT_TEST_ACCESS defined via CMake target_compile_definitions */
#include "renderers/nt_mesh_renderer.h"
#include "renderers/nt_renderer_shared.h"
#include "graphics/nt_gfx.h"
#include "entity/nt_entity.h"
#include "transform_comp/nt_transform_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "material_comp/nt_material_comp.h"
#include "color/nt_color.h"
#include "drawable_comp/nt_drawable_comp.h"
#include "material/nt_material.h"
#include "nt_vertex_locations.h"
#include "resource/nt_resource.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "render/nt_render_items.h"
#include "render/nt_render_defs.h"
#include "graphics/nt_gfx_internal.h"
#include "test_helpers/nt_assert_trap.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "unity.h"
/* clang-format on */

#define TEST_MAX_VERTEX_INPUTS 160

/* ---- Helper: build a minimal mesh blob and activate it via nt_gfx ---- */

/* The engine layout: registering an equal descriptor returns the renderer's handle. */
static nt_instance_layout_t mesh_layout(void) { return nt_gfx_make_instance_layout(&nt_mesh_instance_layout); }

static nt_mesh_t create_test_mesh(void) {
    /* header + 1 stream desc + 3 vertices (3 floats each = 36B) + 3 uint16 indices (6B) */
    uint32_t streams_size = (uint32_t)sizeof(NtStreamDesc);
    uint32_t vdata_size = 3 * 3 * (uint32_t)sizeof(float); /* 3 vertices, 3 floats */
    uint32_t idata_size = 3 * (uint32_t)sizeof(uint16_t);  /* 3 indices */
    uint32_t blob_size = (uint32_t)sizeof(NtMeshAssetHeader) + streams_size + vdata_size + idata_size;
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 36 + 6];
    memset(blob, 0, sizeof(blob));

    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 1;
    hdr->index_type = 1; /* uint16 */
    hdr->vertex_count = 3;
    hdr->index_count = 3;
    hdr->vertex_data_size = vdata_size;
    hdr->index_data_size = idata_size;

    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd->type = NT_STREAM_FLOAT32;
    sd->count = 3;
    sd->location = NT_LOC_POSITION;

    /* Vertex data: 3 positions */
    float *verts = (float *)(blob + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc));
    verts[0] = 0.0F;
    verts[1] = 0.0F;
    verts[2] = 0.0F;
    verts[3] = 1.0F;
    verts[4] = 0.0F;
    verts[5] = 0.0F;
    verts[6] = 0.0F;
    verts[7] = 1.0F;
    verts[8] = 0.0F;

    /* Index data: triangle (0,1,2) */
    uint16_t *indices = (uint16_t *)(blob + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + vdata_size);
    indices[0] = 0;
    indices[1] = 1;
    indices[2] = 2;

    uint32_t handle = nt_gfx_activate_mesh(blob, blob_size);
    return (nt_mesh_t){.id = handle};
}

/* ---- Helper: make a shader pair, then create a material on it ---- */

static nt_test_shaders_t create_test_program(void) { return nt_test_fake_shaders(NULL, 0); }

static nt_test_shaders_t create_test_tex_program(void) { return nt_test_fake_shaders((const char *const[]){"u_tex"}, 1); }

static void publish(void) {
    nt_resource_step();
    nt_material_step();
}

/* The materials on `names` take the program of `from`. */
static void use_shaders(nt_test_shaders_t names, nt_test_shaders_t from) {
    nt_resource_bind(names.vs, nt_resource_get(from.vs));
    nt_resource_bind(names.fs, nt_resource_get(from.fs));
    publish();
}

/* Leaves the materials on `p` without a program; returns the shader to bind again. */
static nt_shader_t clear_fs(nt_test_shaders_t p) {
    const nt_shader_t fs = {nt_resource_get(p.fs)};
    nt_resource_clear(p.fs);
    publish();
    return fs;
}

static nt_material_t create_test_material_on(nt_test_shaders_t program, nt_blend_state_t blend) {

    nt_material_create_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.vertex_shader = program.vs;
    desc.fragment_shader = program.fs;
    desc.depth_test = true;
    desc.depth_write = true;
    desc.blend = blend;
    desc.cull_mode = NT_CULL_BACK;
    desc.label = "test_material";

    nt_material_t mat = nt_material_create(&desc);
    return mat;
}

static nt_material_t create_test_material(void) { return create_test_material_on(create_test_program(), nt_blend_opaque()); }

static nt_material_t create_test_material_with_blend(nt_blend_state_t blend) { return create_test_material_on(create_test_program(), blend); }

/* Two textures shared by the textured test materials: materials on the same one
 * measure binding deltas, materials on different ones measure slot changes. */
#define TEST_TEXTURE_COUNT 2
static nt_resource_t s_test_tex_res[TEST_TEXTURE_COUNT];

static nt_resource_t test_texture(uint32_t index) {
    TEST_ASSERT_LESS_THAN_UINT32(TEST_TEXTURE_COUNT, index);
    if (s_test_tex_res[index].id == 0) {
        static const uint8_t white[4] = {255, 255, 255, 255};
        char name[32];
        (void)snprintf(name, sizeof(name), "mesh_renderer_tex%u", index);
        nt_hash64_t rid = nt_hash64_str(name);
        nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .data = white, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "mesh_tex"});
        s_test_tex_res[index] = nt_resource_declare(rid, NT_ASSET_TEXTURE);
        nt_resource_bind(s_test_tex_res[index], tex.id);
        publish();
    }
    return s_test_tex_res[index];
}

/* Textured + one vec4 of params: the existing test materials declare neither, so
 * params-bind and texture-slot counts would be vacuous without this. */
static const float s_tint_one[4] = {1.0F, 0.0F, 0.0F, 0.0F};

static nt_material_t create_test_material_on_texture(nt_test_shaders_t program, nt_blend_state_t blend, nt_sampler_t override_sampler, uint32_t tex_index) {
    nt_material_create_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.vertex_shader = program.vs;
    desc.fragment_shader = program.fs;
    desc.textures[0].name = "u_tex";
    desc.textures[0].resource = test_texture(tex_index);
    desc.textures[0].sampler = override_sampler;
    desc.texture_count = 1;
    desc.params = s_tint_one;
    desc.params_size = sizeof(s_tint_one);
    desc.depth_test = true;
    desc.depth_write = true;
    desc.blend = blend;
    desc.cull_mode = NT_CULL_BACK;
    desc.label = "test_material_textured";
    nt_material_t mat = nt_material_create(&desc);
    return mat;
}

static nt_material_t create_test_material_textured(nt_test_shaders_t program, nt_blend_state_t blend, nt_sampler_t override_sampler) {
    return create_test_material_on_texture(program, blend, override_sampler, 0);
}

/* ---- Helper: create a fully-equipped test entity ---- */

static nt_entity_t create_test_entity(nt_mesh_t mesh, nt_material_t mat) {
    nt_entity_t e = nt_entity_create();
    nt_transform_comp_add(e);
    nt_mesh_comp_add(e);
    nt_material_comp_add(e);
    nt_drawable_comp_add(e);

    /* Set mesh handle */
    *nt_mesh_comp_handle(e) = mesh;

    /* Set material handle */
    *nt_material_comp_handle(e) = mat;

    /* Set identity transform */
    float *pos = nt_transform_comp_position(e);
    pos[0] = 0.0F;
    pos[1] = 0.0F;
    pos[2] = 0.0F;
    nt_transform_comp_update();

    /* Set white color */
    nt_drawable_comp_set_color(e, 0xFFFFFFFFU);

    return e;
}

/* Leaves the pass the tests draw in closed and opens the next frame with empty frame storage. */
static void begin_storage_frame(void) {
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

static uint32_t s_draw_mark; /* fake draw trace length when the last draw_list began */

static void mark_draws(void) { s_draw_mark = nt_gfx_fake_draw_trace_count(); }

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

/* Records a single list in a fresh frame's pass; the frame stays open. */
static void record_list(const nt_render_item_t *items, uint32_t count) {
    nt_test_frame_next();
    mark_draws();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, count);
}

/* One gfx frame drawing a single list in one pass, executed before it returns. */
static void draw_list(const nt_render_item_t *items, uint32_t count) {
    record_list(items, count);
    nt_test_frame_next();
}

/* ---- Unity setUp / tearDown ---- */

void setUp(void) {
    nt_gfx_fake_reset();
    memset(s_test_tex_res, 0, sizeof(s_test_tex_res));
    nt_gfx_init(&NT_GFX_TEST_DESC(.capture_capacity = 4096U, .capture_string_capacity = 16384U, .max_shaders = 32, .max_programs = 64, .max_pipelines = 64, .max_buffers = 256, .max_textures = 32,
                                  .max_meshes = 32, .max_vertex_inputs = TEST_MAX_VERTEX_INPUTS, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
    nt_resource_init();
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 64});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 64});
    nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = 64});
    nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = 64});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 64});
    nt_material_init(&(nt_material_desc_t){.max_materials = 64});

    nt_mesh_renderer_init();

    nt_gfx_fake_draw_trace_reset(true);
    s_draw_mark = 0;
    /* Enter frame/pass so draw calls don't assert */
    nt_test_frame_begin_pass();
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

/* ---- Test 1: init/shutdown lifecycle ---- */

void test_init_shutdown(void) {
    /* Module is initialized in setUp */
    nt_mesh_renderer_shutdown();
    /* Re-init for tearDown to work cleanly */
    nt_mesh_renderer_init();
}

/* ---- Test 2: an empty list reserves nothing and draws nothing ---- */

void test_draw_list_empty(void) {
    draw_list(NULL, 0);
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_update_buffer_count());
}

void test_draw_list_null_items_asserts_when_nonempty(void) { NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, NULL, 1)); }

void test_unready_program_skips_until_a_ready_program_is_assigned(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_program();
    const nt_shader_t fs = clear_fs(program);
    nt_material_t mat = create_test_material_on(program, nt_blend_opaque());
    nt_entity_t entity = create_test_entity(mesh, mat);
    nt_render_item_t item = {.entity = entity.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    draw_list(&item, 1);
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());

    nt_resource_bind(program.fs, fs.id);
    publish();
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());

    /* No step: the material keeps naming the dead program. */
    nt_resource_clear(program.fs);
    nt_test_frame_close();
    nt_gfx_destroy_shader(fs);
    nt_test_frame_open();
    draw_list(&item, 1);
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
}

void test_batch_key_packs_material_and_mesh_slots(void) {
    nt_material_t material = {.id = 0x00010001U};
    nt_mesh_t mesh = {.id = 0x00020001U};

    TEST_ASSERT_EQUAL_HEX32(0x00010001U, nt_mesh_renderer_batch_key(material, mesh));
}

void test_batch_key_ignores_generation_bits(void) {
    nt_material_t material_a = {.id = 0x00010001U};
    nt_material_t material_b = {.id = 0xABCD0001U};
    nt_mesh_t mesh_a = {.id = 0x00020002U};
    nt_mesh_t mesh_b = {.id = 0xDCBA0002U};

    TEST_ASSERT_EQUAL_HEX32(nt_mesh_renderer_batch_key(material_a, mesh_a), nt_mesh_renderer_batch_key(material_b, mesh_b));
}

void test_batch_key_distinguishes_old_hash_collision(void) {
    nt_material_t material_a = {.id = 0x00010001U};
    nt_mesh_t mesh_a = {.id = 0x00020001U};
    nt_material_t material_b = {.id = 0x002D00CDU};
    nt_mesh_t mesh_b = {.id = 0x0003009DU};

    TEST_ASSERT_EQUAL_HEX32(0x00010001U, nt_mesh_renderer_batch_key(material_a, mesh_a));
    TEST_ASSERT_EQUAL_HEX32(0x00CD009DU, nt_mesh_renderer_batch_key(material_b, mesh_b));
    TEST_ASSERT_NOT_EQUAL(nt_mesh_renderer_batch_key(material_a, mesh_a), nt_mesh_renderer_batch_key(material_b, mesh_b));
}

void test_batch_key_supports_max_slots(void) {
    nt_material_t material = {.id = 0x1234FFFFU};
    nt_mesh_t mesh = {.id = 0x5678FFFFU};

    TEST_ASSERT_EQUAL_HEX32(UINT32_MAX, nt_mesh_renderer_batch_key(material, mesh));
}

/* ---- Test 3: single item produces 1 draw call ---- */

void test_draw_list_single_item(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_entity_t e = create_test_entity(mesh, mat);

    nt_render_item_t items[1];
    items[0].sort_key = 0;
    items[0].entity = e.id;
    items[0].batch_key = nt_mesh_renderer_batch_key(mat, mesh);

    draw_list(items, 1);

    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, drawn_instances());
}

void test_mesh_renderer_forwards_material_blend_state(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.constant_color[0] = 0.25F;
    blend.src_rgb = NT_BLEND_CONSTANT_COLOR;
    blend.dst_rgb = NT_BLEND_ONE_MINUS_DST_COLOR;
    blend.src_alpha = NT_BLEND_SRC_ALPHA_SATURATE;
    blend.dst_alpha = NT_BLEND_ONE_MINUS_DST_ALPHA;
    blend.op_rgb = NT_BLEND_OP_SUBTRACT;
    blend.op_alpha = NT_BLEND_OP_MAX;
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material_with_blend(blend);
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t item = {.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    draw_list(&item, 1);

    nt_blend_state_t actual = nt_gfx_fake_last_pipeline_blend();
    TEST_ASSERT_EQUAL_MEMORY(&blend, &actual, sizeof(blend));
}

/* ---- Test 4: 3 items with same material+mesh -> 1 draw call, 3 instances ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_draw_list_same_material_mesh_batching(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();

    nt_entity_t e0 = create_test_entity(mesh, mat);
    nt_entity_t e1 = create_test_entity(mesh, mat);
    nt_entity_t e2 = create_test_entity(mesh, mat);

    uint32_t bk = nt_mesh_renderer_batch_key(mat, mesh);
    nt_render_item_t items[3];
    items[0].sort_key = 0;
    items[0].entity = e0.id;
    items[0].batch_key = bk;
    items[1].sort_key = 0;
    items[1].entity = e1.id;
    items[1].batch_key = bk;
    items[2].sort_key = 0;
    items[2].entity = e2.id;
    items[2].batch_key = bk;

    draw_list(items, 3);

    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(3, drawn_instances());
}

/* An unready run is neither packed nor drawn: the next ready run starts the list. */
void test_draw_list_skips_a_not_ready_run_without_packing_it(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t unready = create_test_program();
    nt_material_t not_ready = create_test_material_on(unready, nt_blend_opaque());
    nt_material_t ready = create_test_material();
    (void)clear_fs(unready);

    nt_entity_t e0 = create_test_entity(mesh, not_ready);
    nt_entity_t e1 = create_test_entity(mesh, ready);

    nt_render_item_t items[2];
    items[0].sort_key = 0;
    items[0].entity = e0.id;
    items[0].batch_key = nt_mesh_renderer_batch_key(not_ready, mesh);
    items[1].sort_key = 1;
    items[1].entity = e1.id;
    items[1].batch_key = nt_mesh_renderer_batch_key(ready, mesh);

    draw_list(items, 2);

    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_fake_last_update_buffer_offset(), nt_gfx_fake_last_instance_offset());
    TEST_ASSERT_EQUAL_UINT32(sizeof(nt_mesh_instance_t), nt_gfx_fake_last_update_buffer_size());
}

/* The restore window: the game destroyed its program and the material still
 * names it. The gate asks liveness, not assignment, so the run is skipped --
 * asking assignment here would reach make_pipeline's readiness assert. */
void test_draw_list_skips_a_run_whose_program_was_destroyed(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_program();
    nt_material_t mat = create_test_material_on(program, nt_blend_opaque());
    nt_entity_t e = create_test_entity(mesh, mat);

    /* No step: the material keeps naming the dead program. */
    const nt_shader_t fs = {nt_resource_get(program.fs)};
    nt_resource_clear(program.fs);
    nt_test_frame_close();
    nt_gfx_destroy_shader(fs);
    nt_test_frame_open();

    nt_render_item_t items[1];
    items[0].sort_key = 0;
    items[0].entity = e.id;
    items[0].batch_key = nt_mesh_renderer_batch_key(mat, mesh);

    draw_list(items, 1);

    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
}

/* A linking program is skipped like an invalid one: no pipeline, no bind, until a begin_frame finishes it. */
void test_draw_list_skips_a_linking_program_until_its_link_finishes(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_program();
    nt_material_t mat = create_test_material_on(program, nt_blend_opaque());
    nt_entity_t entity = create_test_entity(mesh, mat);
    nt_render_item_t item = {.entity = entity.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    nt_gfx_fake_hold_program_links(true);
    use_shaders(program, create_test_program());
    mark_draws();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1); /* the frame that made the program */
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
    draw_list(&item, 1); /* later frames, link still held */
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_pipeline_create_count());

    nt_gfx_fake_hold_program_links(false);
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
}

/* ---- Test 5: 2 items with different materials -> 2 draw calls ---- */

void test_draw_list_different_materials(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat_a = create_test_material();
    nt_material_t mat_b = create_test_material();

    nt_entity_t e0 = create_test_entity(mesh, mat_a);
    nt_entity_t e1 = create_test_entity(mesh, mat_b);

    nt_render_item_t items[2];
    items[0].sort_key = 0;
    items[0].entity = e0.id;
    items[0].batch_key = nt_mesh_renderer_batch_key(mat_a, mesh);
    items[1].sort_key = 1;
    items[1].entity = e1.id;
    items[1].batch_key = nt_mesh_renderer_batch_key(mat_b, mesh);

    nt_gfx_fake_draw_trace_reset(true);
    draw_list(items, 2);

    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    /* Creating B's pipeline mid-list must not disturb the state A already bound. */
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_NOT_EQUAL_UINT32(nt_gfx_fake_draw_trace_at(0).pipeline.id, nt_gfx_fake_draw_trace_at(1).pipeline.id);
    nt_gfx_fake_draw_trace_reset(false);
}

/* ---- Test 6: alternating materials -> 3 draw calls (no re-batching) ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_draw_list_alternating_materials(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat_a = create_test_material();
    nt_material_t mat_b = create_test_material();

    nt_entity_t e0 = create_test_entity(mesh, mat_a);
    nt_entity_t e1 = create_test_entity(mesh, mat_b);
    nt_entity_t e2 = create_test_entity(mesh, mat_a);

    uint32_t bk_a = nt_mesh_renderer_batch_key(mat_a, mesh);
    uint32_t bk_b = nt_mesh_renderer_batch_key(mat_b, mesh);
    nt_render_item_t items[3];
    items[0].sort_key = 0;
    items[0].entity = e0.id;
    items[0].batch_key = bk_a;
    items[1].sort_key = 1;
    items[1].entity = e1.id;
    items[1].batch_key = bk_b;
    items[2].sort_key = 2;
    items[2].entity = e2.id;
    items[2].batch_key = bk_a;

    draw_list(items, 3);

    TEST_ASSERT_EQUAL_UINT32(3, drawn_calls());
}

/* ---- Test 7: pipeline cache reuse across draw_list calls ---- */

void test_pipeline_cache_reuse(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_entity_t e = create_test_entity(mesh, mat);

    nt_render_item_t items[1];
    items[0].sort_key = 0;
    items[0].entity = e.id;
    items[0].batch_key = nt_mesh_renderer_batch_key(mat, mesh);

    /* First draw_list call */
    draw_list(items, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());

    /* Second draw_list call with same material+mesh */
    draw_list(items, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
}

/* gfx owns pipelines: a renderer restart over a live program finds the same one. */
void test_pipeline_outlives_a_renderer_restart(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());

    nt_mesh_renderer_shutdown();
    nt_mesh_renderer_init();
    mark_draws();
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
}

/* ---- Test 8: different shader programs -> different cached pipelines ---- */

void test_pipeline_cache_different_layouts(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat_a = create_test_material();
    nt_material_t mat_b = create_test_material();

    nt_entity_t e0 = create_test_entity(mesh, mat_a);
    nt_entity_t e1 = create_test_entity(mesh, mat_b);

    nt_render_item_t items[2];
    items[0].sort_key = 0;
    items[0].entity = e0.id;
    items[0].batch_key = nt_mesh_renderer_batch_key(mat_a, mesh);
    items[1].sort_key = 1;
    items[1].entity = e1.id;
    items[1].batch_key = nt_mesh_renderer_batch_key(mat_b, mesh);

    draw_list(items, 2);

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_pipeline_create_count());
}

/* Programs come out of the pool in creation order, so two shader pairs get
 * neighbouring ids; one cull step on the neighbour must not land on the same key. */
void test_neighbouring_programs_one_cull_step_apart_get_their_own_pipelines(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t p0 = create_test_program();
    const nt_test_shaders_t p1 = create_test_program();
    TEST_ASSERT_EQUAL_UINT32(p0.program.id + 1, p1.program.id);

    nt_material_create_desc_t desc;
    memset(&desc, 0, sizeof(desc));

    desc.label = "test_material";
    desc.depth_test = true;
    desc.depth_write = true;
    desc.blend = nt_blend_opaque();
    desc.vertex_shader = p0.vs;
    desc.fragment_shader = p0.fs;
    desc.cull_mode = NT_CULL_BACK;
    nt_material_t mat_a = nt_material_create(&desc);
    desc.vertex_shader = p1.vs;
    desc.fragment_shader = p1.fs;
    desc.cull_mode = NT_CULL_NONE;
    nt_material_t mat_b = nt_material_create(&desc);

    nt_entity_t e0 = create_test_entity(mesh, mat_a);
    nt_entity_t e1 = create_test_entity(mesh, mat_b);
    nt_render_item_t items[2] = {
        {.sort_key = 0, .entity = e0.id, .batch_key = nt_mesh_renderer_batch_key(mat_a, mesh)},
        {.sort_key = 1, .entity = e1.id, .batch_key = nt_mesh_renderer_batch_key(mat_b, mesh)},
    };

    nt_gfx_fake_draw_trace_reset(true);
    draw_list(items, 2);

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_pipeline_create_count());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(p0.program.id, nt_gfx_fake_draw_trace_at(0).program.id);
    TEST_ASSERT_EQUAL_UINT32(p1.program.id, nt_gfx_fake_draw_trace_at(1).program.id);
}

/* An unresolved slot would leave the previous material's texture on the unit, so the
 * placeholder contract is asserted instead. */
void test_declared_sampler_without_a_resolved_texture_asserts(void) {
    nt_mesh_t mesh = create_test_mesh();

    nt_material_create_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    const nt_test_shaders_t program = create_test_tex_program();
    desc.vertex_shader = program.vs;
    desc.fragment_shader = program.fs;
    desc.textures[0].name = "u_tex";
    desc.textures[0].resource = nt_resource_declare(nt_hash64_str("never_registered"), NT_ASSET_TEXTURE);
    desc.texture_count = 1;
    desc.label = "unresolved_tex_material";
    nt_material_t mat = nt_material_create(&desc);

    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(desc.textures[0].resource));

    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1] = {{.sort_key = 0, .entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)}};

    NT_TEST_EXPECT_ASSERT(draw_list(items, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "texture_pool"));
}

/* Textures resolve at the material transition, so a slot published after the material
 * was created binds on its first draw, and a rebound id replaces it on the next. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_texture_published_after_material_create_binds_at_next_draw(void) {
    nt_mesh_t mesh = create_test_mesh();

    const nt_hash64_t rid = nt_hash64_str("mesh_renderer_late_tex");

    /* Declared before anything binds it: the name reads 0. */
    nt_resource_t res = nt_resource_declare(rid, NT_ASSET_TEXTURE);
    publish();
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(res));

    nt_material_create_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    const nt_test_shaders_t program = create_test_tex_program();
    desc.vertex_shader = program.vs;
    desc.fragment_shader = program.fs;
    desc.textures[0].name = "u_tex";
    desc.textures[0].resource = res;
    desc.texture_count = 1;
    desc.depth_test = true;
    desc.depth_write = true;
    desc.blend = nt_blend_opaque();
    desc.cull_mode = NT_CULL_BACK;
    desc.label = "late_tex_material";
    nt_material_t mat = nt_material_create(&desc);

    static const uint8_t white[4] = {255, 255, 255, 255};
    nt_texture_t tex1 = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .data = white, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "late_tex1"});
    nt_resource_bind(res, tex1.id);
    publish();

    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1] = {{.sort_key = 0, .entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)}};

    nt_gfx_fake_reset();
    draw_list(items, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(tex1), nt_gfx_fake_bound_texture_at(0));

    /* Rebinding republishes; the next transition follows it. */
    nt_texture_t tex2 = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .data = white, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "late_tex2"});
    TEST_ASSERT_NOT_EQUAL_UINT32(tex1.id, tex2.id);
    nt_resource_bind(res, tex2.id);
    publish();
    TEST_ASSERT_EQUAL_UINT32(tex2.id, nt_resource_get(res));

    nt_gfx_fake_reset();
    draw_list(items, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(tex2), nt_gfx_fake_bound_texture_at(0));
}

static nt_texture_t make_white_texture(const char *label) {
    static const uint8_t white[4] = {255, 255, 255, 255};
    return nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .data = white, .format = NT_TEXTURE_FORMAT_RGBA8, .label = label});
}

static void expect_bound_texture(const nt_render_item_t *item, nt_texture_t texture) {
    nt_gfx_fake_reset();
    draw_list(item, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture), nt_gfx_fake_bound_texture_at(0));
}

void test_placeholder_stands_in_while_the_texture_name_is_empty(void) {
    const nt_resource_t late = nt_resource_declare(nt_hash64_str("placeholder_late"), NT_ASSET_TEXTURE);
    const nt_resource_t stand_in = nt_resource_declare(nt_hash64_str("placeholder_stand_in"), NT_ASSET_TEXTURE);
    const nt_texture_t own = make_white_texture("own");
    const nt_texture_t gray = make_white_texture("stand_in");
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_create_desc_t desc = {NT_TEST_SHADERS(program), .textures = {{.name = "u_tex", .resource = late}}, .texture_count = 1};
    const nt_mesh_t mesh = create_test_mesh();
    const nt_material_t mat = nt_material_create(&desc);
    const nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    nt_material_set_placeholder_texture(stand_in);
    nt_resource_bind(stand_in, gray.id);
    expect_bound_texture(&item, gray);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(late)); /* only the material substitutes */
    nt_resource_bind(late, own.id);
    expect_bound_texture(&item, own);
    nt_resource_clear(late);
    expect_bound_texture(&item, gray);

    nt_material_set_placeholder_texture(NT_RESOURCE_INVALID);
    NT_TEST_EXPECT_ASSERT(draw_list(&item, 1));
}

/* A forgotten .resource must not hide behind the placeholder. */
void test_placeholder_does_not_cover_a_texture_without_a_name(void) {
    const nt_resource_t stand_in = nt_resource_declare(nt_hash64_str("placeholder_stand_in"), NT_ASSET_TEXTURE);
    nt_resource_bind(stand_in, make_white_texture("stand_in").id);
    nt_material_set_placeholder_texture(stand_in);
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_create_desc_t desc = {NT_TEST_SHADERS(program), .textures = {{.name = "u_tex"}}, .texture_count = 1};
    const nt_mesh_t mesh = create_test_mesh();
    const nt_material_t mat = nt_material_create(&desc);
    const nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    NT_TEST_EXPECT_ASSERT(draw_list(&item, 1));
}

/* The declared name is what selects the unit, so a material whose program has no such
 * sampler simply skips the slot -- and the program's empty interface stays covered. */
void test_declared_sampler_unknown_to_the_program_is_ignored(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material_textured(create_test_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1] = {{.sort_key = 0, .entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)}};

    nt_gfx_fake_reset();
    draw_list(items, 1);

    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_count());
}

/* A material that leaves one of its program's samplers undeclared would sample
 * whatever the previous material left on that unit. */
void test_material_missing_a_program_sampler_asserts(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t two = nt_test_fake_shaders((const char *const[]){"u_tex", "u_second"}, 2);
    nt_material_t mat = create_test_material_textured(two, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1] = {{.sort_key = 0, .entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)}};

    NT_TEST_EXPECT_ASSERT(draw_list(items, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "coverage is incomplete"));
}

/* The texture goes to the unit the link assigned, not to the material slot index. */
void test_texture_lands_on_the_program_sampler_unit(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t second_unit = nt_test_fake_shaders((const char *const[]){"u_other", "u_tex"}, 2);
    nt_material_create_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.vertex_shader = second_unit.vs;
    desc.fragment_shader = second_unit.fs;
    desc.textures[0].name = "u_tex";
    desc.textures[0].resource = test_texture(0);
    desc.textures[1].name = "u_other";
    desc.textures[1].resource = test_texture(1);
    desc.texture_count = 2;
    desc.label = "swapped_slot_material";
    nt_material_t mat = nt_material_create(&desc);

    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1] = {{.sort_key = 0, .entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)}};

    nt_gfx_fake_reset();
    draw_list(items, 1);

    /* Backend application is canonical unit order: u_other/0, then u_tex/1. */
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id((nt_texture_t){.id = nt_resource_get(test_texture(1))}), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_slot_at(0));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id((nt_texture_t){.id = nt_resource_get(test_texture(0))}), nt_gfx_fake_bound_texture_at(1));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_slot_at(1));
}

// #region state transitions
/* The mesh renderer splits pipeline / vertex-input / material transitions, so a
 * run that changes only the mesh must issue no material work at all. */

static void fill_items(nt_render_item_t *items, const nt_entity_t *entities, const nt_material_t *mats, const nt_mesh_t *meshes, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        items[i].sort_key = (uint16_t)i;
        items[i].entity = entities[i].id;
        items[i].batch_key = nt_mesh_renderer_batch_key(mats[i], meshes[i]);
    }
}

void test_state_same_material_three_meshes(void) {
    nt_mesh_t meshes[3] = {create_test_mesh(), create_test_mesh(), create_test_mesh()};
    nt_material_t mat = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_material_t mats[3] = {mat, mat, mat};
    nt_entity_t entities[3] = {create_test_entity(meshes[0], mat), create_test_entity(meshes[1], mat), create_test_entity(meshes[2], mat)};

    nt_render_item_t items[3];
    fill_items(items, entities, mats, meshes, 3);

    nt_gfx_fake_reset();
    draw_list(items, 3);

    TEST_ASSERT_EQUAL_UINT32(3, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bind_pipeline_count());
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_bind_vertex_input_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]); /* mesh-only changes skip material work */
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bind_sampler_count());
}

/* A list packs into the stream it names and binds that stream's instances. */
void test_draw_list_packs_into_its_stream(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_material_t mats[2] = {mat, mat};
    nt_mesh_t meshes[2] = {mesh, mesh};
    nt_entity_t entities[2] = {create_test_entity(mesh, mat), create_test_entity(mesh, mat)};
    nt_render_item_t items[2];
    fill_items(items, entities, mats, meshes, 2);

    nt_test_frame_next();
    const uint32_t general = g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used;
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + 1, items, 2);
    TEST_ASSERT_EQUAL_UINT32(general, g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used);
    TEST_ASSERT_EQUAL_UINT32(2U * sizeof(nt_mesh_instance_t), g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX + 1].used);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1)), nt_gfx_fake_last_instance_buffer());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_last_instance_offset());
}

/* The mesh owns one vertex input per frame stream: drawn from two streams it gets two, made once
 * each, and every bind reads its own stream's buffer. */
void test_mesh_vertex_input_per_stream(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    nt_gfx_fake_reset();
    for (uint32_t pass = 0; pass < 2; pass++) {
        for (uint32_t k = 0; k < 2; k++) {
            nt_test_frame_next();
            nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + k, &item, 1);
            nt_test_frame_next();
            TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + k)), nt_gfx_fake_last_instance_buffer());
        }
    }
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_vertex_input_create_count());
    const nt_vertex_input_t vi0 = nt_gfx_mesh_vertex_input(mesh, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX));
    const nt_vertex_input_t vi1 = nt_gfx_mesh_vertex_input(mesh, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1));
    TEST_ASSERT_NOT_EQUAL_UINT32(vi0.id, vi1.id);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_vertex_input_create_count());
}

/* Materials do not shape vertex inputs: two materials on different programs draw the mesh
 * through the same vertex input of each stream. */
void test_materials_share_the_mesh_vertex_input(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat_a = create_test_material_on(create_test_program(), nt_blend_opaque());
    nt_material_t mat_b = create_test_material_on(create_test_program(), nt_blend_opaque());
    nt_gfx_fake_reset();
    const nt_material_t mats[2] = {mat_a, mat_b};
    for (uint32_t m = 0; m < 2; m++) {
        nt_render_item_t item = {.entity = create_test_entity(mesh, mats[m]).id, .batch_key = nt_mesh_renderer_batch_key(mats[m], mesh)};
        for (uint32_t k = 0; k < 2; k++) {
            nt_test_frame_next();
            nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + k, &item, 1);
            nt_test_frame_next();
            TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + k)), nt_gfx_fake_last_instance_buffer());
        }
    }
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_vertex_input_create_count());
}

/* Consecutive mesh slots crossed with two streams own four vertex inputs; another material on
 * one of them adds none, and every bind reads its own stream's buffer. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_consecutive_meshes_and_streams_do_not_alias(void) {
    nt_mesh_t meshes[2] = {create_test_mesh(), create_test_mesh()};
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(meshes[0].id) + 1U, nt_pool_slot_index(meshes[1].id));
    const nt_test_shaders_t program = create_test_program();
    nt_material_t mat = create_test_material_on(program, nt_blend_opaque());
    nt_material_t moved = create_test_material_on(program, nt_blend_alpha());
    nt_gfx_fake_reset();
    for (uint32_t round = 0; round < 2; round++) {
        for (uint32_t m = 0; m < 2; m++) {
            nt_render_item_t item = {.entity = create_test_entity(meshes[m], mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, meshes[m])};
            for (uint32_t k = 0; k < 2; k++) {
                nt_test_frame_next();
                nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + (round == 0 ? k : 1U - k), &item, 1);
                nt_test_frame_next();
                TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + (round == 0 ? k : 1U - k))), nt_gfx_fake_last_instance_buffer());
            }
        }
    }
    TEST_ASSERT_EQUAL_UINT32(4, nt_gfx_fake_vertex_input_create_count());
    nt_render_item_t item = {.entity = create_test_entity(meshes[1], moved).id, .batch_key = nt_mesh_renderer_batch_key(moved, meshes[1])};
    nt_test_frame_next();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + 1, &item, 1);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(4, nt_gfx_fake_vertex_input_create_count());
}

/* ---- Caller-owned instance data ---- */

static nt_buffer_t make_owned_instances(uint32_t count) {
    return nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = count * (uint32_t)sizeof(nt_mesh_instance_t)});
}

/* The core draw takes a game-owned buffer: the mesh's base vertex input draws it at the given
 * offset through the material's pipeline, and the same layout as a stream's vertex input. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_core_draw_from_a_game_buffer(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_buffer_t instances = make_owned_instances(4);
    nt_gfx_fake_reset();
    nt_test_frame_next();
    mark_draws();
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), instances, (uint32_t)sizeof(nt_mesh_instance_t), 3);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(3, drawn_instances());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(instances), nt_gfx_fake_last_instance_buffer());
    TEST_ASSERT_EQUAL_UINT32(sizeof(nt_mesh_instance_t), nt_gfx_fake_last_instance_offset());
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(nt_gfx_mesh_vertex_input(mesh, instances).id), nt_gfx_fake_last_instance_vertex_input());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_vertex_input_create_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
    const nt_vertex_layout_t owned = nt_gfx_fake_last_vertex_input_layout();
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_vertex_input_create_count());
    const nt_vertex_layout_t streamed = nt_gfx_fake_last_vertex_input_layout();
    TEST_ASSERT_EQUAL_UINT8(streamed.attr_count, owned.attr_count);
    TEST_ASSERT_EQUAL_UINT16(streamed.stride, owned.stride);
    for (uint8_t a = 0; a < owned.attr_count; a++) {
        TEST_ASSERT_EQUAL_UINT8(streamed.attrs[a].location, owned.attrs[a].location);
        TEST_ASSERT_EQUAL_UINT8(streamed.attrs[a].count, owned.attrs[a].count);
        TEST_ASSERT_EQUAL_INT(streamed.attrs[a].type, owned.attrs[a].type);
        TEST_ASSERT_EQUAL_UINT16(streamed.attrs[a].offset, owned.attrs[a].offset);
    }
}

/* The instance range is the buffer size: one instance past it asserts. */
void test_core_draw_asserts_past_its_game_buffer(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_buffer_t instances = make_owned_instances(4);
    nt_test_frame_next();
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), instances, (uint32_t)sizeof(nt_mesh_instance_t), 3);
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw(mesh, mat, mesh_layout(), instances, (uint32_t)sizeof(nt_mesh_instance_t), 4));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "instances lie outside"));
    nt_test_frame_next();
}

/* Every game buffer shares the mesh's base vertex input: a second buffer makes none, destroying a
 * buffer leaves it alive, and mesh deactivation takes it along. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_game_buffers_share_the_base_vertex_input(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_buffer_t first = make_owned_instances(2);
    nt_buffer_t second = make_owned_instances(2);
    nt_gfx_fake_reset();
    nt_test_frame_next();
    mark_draws();
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), first, 0, 2);
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), second, 0, 2);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_vertex_input_create_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(second), nt_gfx_fake_last_instance_buffer());
    const nt_vertex_input_t base = nt_gfx_mesh_vertex_input(mesh, second);
    nt_test_frame_close();
    nt_gfx_destroy_buffer(first);
    TEST_ASSERT_TRUE(nt_gfx_vertex_input_valid(base));
    nt_gfx_deactivate_mesh(mesh.id);
    TEST_ASSERT_FALSE(nt_gfx_vertex_input_valid(base));
    nt_test_frame_open();
}

/* A loss the browser reports before gfx latches it: the program still reads ready, so the run
 * reaches the vertex input create, which latches the loss and returns invalid; nothing is recorded. */
void test_core_draw_skips_a_vertex_input_create_that_meets_a_loss(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_buffer_t instances = make_owned_instances(2);
    nt_test_frame_next();
    const uint32_t creates = nt_gfx_fake_vertex_input_create_count();
    nt_gfx_fake_set_context_lost(true);
    mark_draws();
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), instances, 0, 1);
    TEST_ASSERT_EQUAL_UINT32(creates + 1U, nt_gfx_fake_vertex_input_create_count());
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
}

/* An unready program records nothing; the draw after the link finishes draws. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_core_draw_waits_for_the_program_link(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_program();
    nt_material_t mat = create_test_material_on(program, nt_blend_opaque());
    nt_buffer_t instances = make_owned_instances(2);
    nt_gfx_fake_hold_program_links(true);
    use_shaders(program, create_test_program());
    nt_test_frame_next();
    mark_draws();
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), instances, 0, 1);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
    nt_gfx_fake_hold_program_links(false);
    nt_test_frame_next(); /* the link finishes */
    mark_draws();
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), instances, 0, 1);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
}

/* Mesh streams feed their pack locations, so a material mapping streams by name is a mistake. */
void test_mesh_material_with_an_attr_map_asserts(void) {
    const nt_test_shaders_t program = create_test_program();
    nt_material_create_desc_t desc = {NT_TEST_SHADERS(program), .attr_map = {{.stream_name = "uv0", .location = 1}}, .attr_map_count = 1, .label = "mapped"};
    nt_material_t mat = nt_material_create(&desc);
    nt_mesh_t mesh = create_test_mesh();
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    nt_test_frame_next();
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "attr_map is sprite-only"));
    nt_test_frame_next();
}

/* An unsized stream has no buffer to draw from: the list names the missing instance buffer. */
void test_draw_from_an_unsized_stream_asserts(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    nt_test_frame_next();
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + 2, &item, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "invalid or stale instance buffer"));
    nt_test_frame_next();
}

/* A real loss frees every vertex input and replaces the frame buffers: the cache rebuilds over the
 * new stream buffer without restore_gpu, and the game's recreated buffer and vertex input draw. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_real_restore_rebinds_new_stream_and_owned_buffers(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_program();
    nt_material_t mat = create_test_material_on(program, nt_blend_opaque());
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t item = {.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    nt_buffer_t owned = make_owned_instances(2);
    nt_test_frame_next();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + 1, &item, 1);
    nt_test_frame_next();
    const nt_buffer_t old_stream = nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1);
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(old_stream), nt_gfx_fake_last_instance_buffer());

    nt_test_frame_close();
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_begin_frame(0, 0); /* restores: every vertex input is freed, frame buffers are new */
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    /* The game reloads what it owns: mesh, program and its instance buffer. */
    nt_gfx_deactivate_mesh(mesh.id);
    nt_gfx_destroy_buffer(owned);
    mesh = create_test_mesh();
    *nt_mesh_comp_handle(e) = mesh;
    item.batch_key = nt_mesh_renderer_batch_key(mat, mesh);
    use_shaders(program, create_test_program());
    owned = make_owned_instances(2);
    nt_gfx_end_frame();
    nt_test_frame_open();

    const uint32_t binds = nt_gfx_fake_bind_vertex_input_count();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + 1, &item, 1);
    nt_test_frame_next();
    const nt_buffer_t new_stream = nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1);
    /* The new buffer may reuse the old slot, so the bound slot alone proves nothing: a bind happened
     * after the restore, and the handle generation tells the buffers apart. */
    TEST_ASSERT_GREATER_THAN_UINT32(binds, nt_gfx_fake_bind_vertex_input_count());
    TEST_ASSERT_NOT_EQUAL_UINT32(old_stream.id, new_stream.id);
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(new_stream), nt_gfx_fake_last_instance_buffer());
    mark_draws();
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), owned, 0, 2);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_buffer_backend_id(owned), nt_gfx_fake_last_instance_buffer());
}

/* The core draw reads instances the game allocated in the named stream this frame. */
void test_core_draw_asserts_on_instances_outside_the_stream(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_test_frame_next();
    uint32_t offset = 0;
    memset(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, sizeof(nt_mesh_instance_t), 4, &offset), 0, sizeof(nt_mesh_instance_t));
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw(mesh, mat, mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1), offset, 2));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "instances lie outside"));
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw(mesh, mat, mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_INDEX), 0, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "not vertex type"));
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw_list(NT_GFX_FRAME_UNIFORM, NULL, 0));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "not a frame vertex stream"));
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1), offset, 1);
    nt_test_frame_next();
}

void test_state_three_materials_same_mesh(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_t mats[3] = {
        create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT),
        create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT),
        create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT),
    };
    nt_mesh_t meshes[3] = {mesh, mesh, mesh};
    nt_entity_t entities[3] = {create_test_entity(mesh, mats[0]), create_test_entity(mesh, mats[1]), create_test_entity(mesh, mats[2])};

    nt_render_item_t items[3];
    fill_items(items, entities, mats, meshes, 3);

    nt_gfx_fake_reset();
    draw_list(items, 3);

    /* Same program + same render state => one pipeline; one mesh and stream => one VI, bound
     * once per run because each run has its own instance offset. */
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bind_pipeline_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_vertex_input_create_count());
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_bind_vertex_input_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_ubo_bind_count()); /* the materials' equal params bind once */
    /* Every material transition applies its set; an unchanged set ends CACHE and binds nothing. */
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bind_sampler_count());
}

void test_state_render_state_split(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_t mat_a = create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_material_t mat_b = create_test_material_textured(program, nt_blend_alpha(), NT_SAMPLER_DEFAULT);
    nt_material_t mats[3] = {mat_a, mat_b, mat_a};
    nt_mesh_t meshes[3] = {mesh, mesh, mesh};
    nt_entity_t entities[3] = {create_test_entity(mesh, mat_a), create_test_entity(mesh, mat_b), create_test_entity(mesh, mat_a)};

    nt_render_item_t items[3];
    fill_items(items, entities, mats, meshes, 3);

    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    draw_list(items, 3);

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_pipeline_create_count());
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_bind_pipeline_count());
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_draw_trace_count());
    const uint32_t pip_a = nt_gfx_fake_draw_trace_at(0).pipeline.id;
    const uint32_t pip_b = nt_gfx_fake_draw_trace_at(1).pipeline.id;
    TEST_ASSERT_NOT_EQUAL_UINT32(pip_a, pip_b);
    TEST_ASSERT_EQUAL_UINT32(pip_a, nt_gfx_fake_draw_trace_at(2).pipeline.id);
    nt_gfx_fake_draw_trace_reset(false);
}

void test_state_set_params_between_calls_reaches_the_next_call(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1];
    fill_items(items, &e, &mat, &mesh, 1);

    nt_gfx_fake_reset();
    draw_list(items, 1);

    const float tint2[4] = {2.0F, 3.0F, 4.0F, 5.0F};
    nt_material_set_params(mat, tint2, sizeof(tint2));
    record_list(items, 1);
    const uint8_t *staging = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].staging;
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_MEMORY(tint2, staging + nt_gfx_fake_ubo_bind_at(1).offset, sizeof(tint2));
}

void test_state_program_replaced_between_calls(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_t mat = create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1];
    fill_items(items, &e, &mat, &mesh, 1);

    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    draw_list(items, 1);

    const nt_test_shaders_t p2 = create_test_tex_program();
    use_shaders(program, p2);
    draw_list(items, 1);

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_draw_trace_count());
    const nt_gfx_fake_draw_t first = nt_gfx_fake_draw_trace_at(0);
    const nt_gfx_fake_draw_t second = nt_gfx_fake_draw_trace_at(1);
    TEST_ASSERT_EQUAL_UINT32(p2.program.id, second.program.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(first.pipeline.id, second.pipeline.id);
    /* Bound state is call-scoped, so the new program's unit is filled again. */
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    nt_gfx_fake_draw_trace_reset(false);
}

/* A material without a sampler override must restore the texture's asset default
 * even when the previous material left an override on the unit. */
void test_state_texture_sampler_transitions(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_tex_program();
    nt_sampler_t override = nt_gfx_make_sampler(&(nt_sampler_desc_t){
        .min_filter = NT_FILTER_LINEAR,
        .mag_filter = NT_FILTER_LINEAR,
        .wrap_u = NT_WRAP_REPEAT,
        .wrap_v = NT_WRAP_REPEAT,
    });
    TEST_ASSERT_TRUE(override.id != 0);

    nt_material_t mat_a = create_test_material_textured(program, nt_blend_opaque(), override);
    nt_material_t mat_b = create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_material_t mats[3] = {mat_a, mat_b, mat_a};
    nt_mesh_t meshes[3] = {mesh, mesh, mesh};
    nt_entity_t entities[3] = {create_test_entity(mesh, mat_a), create_test_entity(mesh, mat_b), create_test_entity(mesh, mat_a)};

    nt_render_item_t items[3];
    fill_items(items, entities, mats, meshes, 3);

    nt_gfx_fake_reset();
    draw_list(items, 3);

    /* Texture and sampler travel together, so each of A / B / A is one bind of
     * each: override, default, override. The texture repeats, and only the GL
     * cache absorbs that -- the fake counts every call. */
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_bind_sampler_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_sampler_backend_id(override), nt_gfx_fake_last_sampler(0));
}

/* An override costs one sampler bind per texture change, never a default bind
 * followed by the override, and repeats on the slot cost nothing. */
void test_state_override_binds_one_sampler_per_texture_change(void) {
    nt_mesh_t meshes[3] = {create_test_mesh(), create_test_mesh(), create_test_mesh()};
    nt_sampler_t override = nt_gfx_make_sampler(&(nt_sampler_desc_t){
        .min_filter = NT_FILTER_LINEAR,
        .mag_filter = NT_FILTER_LINEAR,
        .wrap_u = NT_WRAP_REPEAT,
        .wrap_v = NT_WRAP_REPEAT,
    });
    TEST_ASSERT_TRUE(override.id != 0);

    nt_material_t mat = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), override);
    nt_material_t mats[3] = {mat, mat, mat};
    nt_entity_t entities[3] = {create_test_entity(meshes[0], mat), create_test_entity(meshes[1], mat), create_test_entity(meshes[2], mat)};

    nt_render_item_t items[3];
    fill_items(items, entities, mats, meshes, 3);

    nt_gfx_fake_reset();
    draw_list(items, 3);

    TEST_ASSERT_EQUAL_UINT32(3, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bind_sampler_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_sampler_backend_id(override), nt_gfx_fake_last_sampler(0));
}

/* Distinct textures on one program: the slot rebinds every time the material
 * changes, and the sampler unit is rewritten with it. */
void test_state_distinct_textures_a_b_a(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_t mat_a = create_test_material_on_texture(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT, 0);
    nt_material_t mat_b = create_test_material_on_texture(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT, 1);
    const uint32_t tex_x = nt_gfx_test_texture_backend_id((nt_texture_t){.id = nt_resource_get(test_texture(0))});
    const uint32_t tex_y = nt_gfx_test_texture_backend_id((nt_texture_t){.id = nt_resource_get(test_texture(1))});
    TEST_ASSERT_NOT_EQUAL_UINT32(tex_x, tex_y);

    nt_material_t mats[3] = {mat_a, mat_b, mat_a};
    nt_mesh_t meshes[3] = {mesh, mesh, mesh};
    nt_entity_t entities[3] = {create_test_entity(mesh, mat_a), create_test_entity(mesh, mat_b), create_test_entity(mesh, mat_a)};

    nt_render_item_t items[3];
    fill_items(items, entities, mats, meshes, 3);

    nt_gfx_fake_reset();
    draw_list(items, 3);

    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(tex_x, nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(tex_y, nt_gfx_fake_bound_texture_at(1));
    TEST_ASSERT_EQUAL_UINT32(tex_x, nt_gfx_fake_bound_texture_at(2));
}

/* An unready run issues no GL call, so it neither breaks the next run nor
 * invalidates what is bound: the following run on the same material draws
 * through the same pipeline without replaying its uniforms. */
void test_state_skip_mid_list_resolves_next_run(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat_a = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    const nt_test_shaders_t unready = create_test_tex_program();
    nt_material_t not_ready = create_test_material_textured(unready, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    (void)clear_fs(unready);

    nt_material_t mats[3] = {mat_a, not_ready, mat_a};
    nt_mesh_t meshes[3] = {mesh, mesh, mesh};
    nt_entity_t entities[3] = {create_test_entity(mesh, mat_a), create_test_entity(mesh, not_ready), create_test_entity(mesh, mat_a)};

    nt_render_item_t items[3];
    fill_items(items, entities, mats, meshes, 3);

    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    draw_list(items, 3);

    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_fake_draw_trace_at(0).pipeline.id, nt_gfx_fake_draw_trace_at(1).pipeline.id);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_ubo_bind_count());
    nt_gfx_fake_draw_trace_reset(false);
}

void test_state_same_tex_same_sampler_diff_params(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_t mat_a = create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_material_t mat_b = create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_material_t mats[2] = {mat_a, mat_b};
    nt_mesh_t meshes[2] = {mesh, mesh};
    nt_entity_t entities[2] = {create_test_entity(mesh, mat_a), create_test_entity(mesh, mat_b)};

    nt_render_item_t items[2];
    fill_items(items, entities, mats, meshes, 2);
    const float tint2[4] = {2.0F, 3.0F, 4.0F, 5.0F};
    nt_material_set_params(mat_b, tint2, sizeof(tint2));

    nt_gfx_fake_reset();
    draw_list(items, 2);

    /* Both materials apply their set; same texture and sampler: the second set ends CACHE. */
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bind_sampler_count());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_ubo_bind_count());
}

// #endregion

/* Manual dedup is the whole point of an explicit program: two materials on one
 * program, same layout and state, must collapse to a single pipeline. */
void test_pipeline_cache_shared_program_collapses(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t shared = create_test_program();
    nt_material_t mat_a = create_test_material_on(shared, nt_blend_opaque());
    nt_material_t mat_b = create_test_material_on(shared, nt_blend_opaque());
    nt_entity_t e0 = create_test_entity(mesh, mat_a);
    nt_entity_t e1 = create_test_entity(mesh, mat_b);
    nt_render_item_t items[2] = {
        {.sort_key = 0, .entity = e0.id, .batch_key = nt_mesh_renderer_batch_key(mat_a, mesh)},
        {.sort_key = 1, .entity = e1.id, .batch_key = nt_mesh_renderer_batch_key(mat_b, mesh)},
    };

    draw_list(items, 2);

    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
}

/* Two runs in one list, with the transform and drawable dense indices apart (a transform-only
 * entity comes first): each instance takes its own world and color, and the second run starts
 * right after the first run's instances. */
void test_runs_of_one_list_pack_each_entity_world_and_color(void) {
    nt_entity_t filler = nt_entity_create();
    nt_transform_comp_add(filler);
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mats[2] = {create_test_material(), create_test_material()};
    nt_render_item_t items[4];
    for (uint32_t i = 0; i < 4; i++) {
        nt_entity_t e = create_test_entity(mesh, mats[i / 2]);
        nt_transform_comp_set_position(e, (float)(i + 1), 0.0F, 0.0F);
        nt_drawable_comp_set_color(e, 0x10203000U + i);
        items[i] = (nt_render_item_t){.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mats[i / 2], mesh)};
    }
    nt_transform_comp_update();

    record_list(items, 4);
    nt_test_frame_close(); /* frame storage keeps the frame's bytes until the next begin_frame */
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(4U * sizeof(nt_mesh_instance_t), g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used);
    TEST_ASSERT_EQUAL_UINT32(2U * sizeof(nt_mesh_instance_t), nt_gfx_fake_last_instance_offset());
    for (uint32_t i = 0; i < 4; i++) {
        const nt_mesh_instance_t *instance = (const nt_mesh_instance_t *)g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].staging + i;
        TEST_ASSERT_EQUAL_HEX32(0x10203000U + i, instance->color);
        TEST_ASSERT_TRUE(instance->world_rows[0][3] == (float)(i + 1)); /* NOLINT -- exact small integer */
    }
    nt_test_frame_open();
}

/* Every render item needs a drawable: its color is instance data. */
void test_draw_list_asserts_on_an_item_without_drawable(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_entity_t e = nt_entity_create();
    nt_transform_comp_add(e);
    nt_mesh_comp_add(e);
    nt_material_comp_add(e);
    *nt_mesh_comp_handle(e) = mesh;
    *nt_material_comp_handle(e) = mat;
    nt_render_item_t item = {.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    begin_storage_frame();
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "no drawable component"));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
}

/* The world matrix comes from the transform view: an item without a transform asserts. */
void test_draw_list_asserts_on_an_item_without_transform(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_entity_t e = nt_entity_create();
    nt_mesh_comp_add(e);
    nt_material_comp_add(e);
    nt_drawable_comp_add(e);
    *nt_mesh_comp_handle(e) = mesh;
    *nt_material_comp_handle(e) = mat;
    nt_render_item_t item = {.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    begin_storage_frame();
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "no transform component"));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
}

/* ---- Mesh vertex inputs: reuse, identity ---- */

void test_vertex_input_reused_across_draw_list_calls(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1] = {{.sort_key = 0, .entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)}};

    nt_gfx_fake_reset();
    draw_list(items, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_vertex_input_create_count());
    draw_list(items, 1);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_vertex_input_create_count());
}

void test_vertex_input_distinct_per_mesh(void) {
    nt_mesh_t mesh_a = create_test_mesh();
    nt_mesh_t mesh_b = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_entity_t e0 = create_test_entity(mesh_a, mat);
    nt_entity_t e1 = create_test_entity(mesh_b, mat);
    nt_render_item_t items[2] = {
        {.sort_key = 0, .entity = e0.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh_a)},
        {.sort_key = 1, .entity = e1.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh_b)},
    };

    nt_gfx_fake_reset();
    draw_list(items, 2);

    /* One material state: one pipeline; two meshes: two vertex inputs. */
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_vertex_input_create_count());
}

/* Mesh slot reuse must not alias the stale vertex input: deactivation takes the mesh's vertex
 * inputs along, and a new mesh in the same slot gets a fresh one. */
void test_vertex_input_survives_mesh_slot_reuse(void) {
    nt_mesh_t mesh_a = create_test_mesh();
    nt_material_t mat = create_test_material();
    nt_entity_t e = create_test_entity(mesh_a, mat);
    nt_render_item_t items[1] = {{.sort_key = 0, .entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh_a)}};

    nt_gfx_fake_reset();
    draw_list(items, 1);
    const nt_vertex_input_t old = nt_gfx_mesh_vertex_input(mesh_a, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX));
    TEST_ASSERT_TRUE(nt_gfx_vertex_input_valid(old));

    nt_test_frame_close();
    nt_gfx_deactivate_mesh(mesh_a.id);
    TEST_ASSERT_FALSE(nt_gfx_vertex_input_valid(old));
    nt_test_frame_open();

    nt_mesh_t mesh_b = create_test_mesh(); /* reuses the freed pool slot */
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(mesh_a.id), nt_pool_slot_index(mesh_b.id));
    *nt_mesh_comp_handle(e) = mesh_b;
    items[0].batch_key = nt_mesh_renderer_batch_key(mat, mesh_b);

    draw_list(items, 1);
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_vertex_input_create_count()); /* fresh vi, not the stale one */
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_vertex_type_sizes(void) {
    TEST_ASSERT_EQUAL_UINT16(4, nt_vertex_type_size(NT_VERTEX_FLOAT));
    TEST_ASSERT_EQUAL_UINT16(2, nt_vertex_type_size(NT_VERTEX_HALF));
    TEST_ASSERT_EQUAL_UINT16(1, nt_vertex_type_size(NT_VERTEX_UINT8));
    TEST_ASSERT_EQUAL_UINT16(1, nt_vertex_type_size(NT_VERTEX_INT8));
    TEST_ASSERT_EQUAL_UINT16(2, nt_vertex_type_size(NT_VERTEX_UINT16));
    TEST_ASSERT_EQUAL_UINT16(2, nt_vertex_type_size(NT_VERTEX_INT16));
}

/* ---- Core draw and draw_list recording ---- */

/* The core draws caller-packed instances with no entity component, and one allocation serves
 * any number of passes (shadow cascades): the frame storage uploads once, before the first draw. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_core_draw_reuses_one_allocation_across_passes(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 7, 8, 9, 1};

    begin_storage_frame();
    mark_draws();
    const uint32_t updates = nt_gfx_fake_update_buffer_count();
    (void)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, 16, 4, &(uint32_t){0}); /* another renderer's range: ours does not start at 0 */
    uint32_t offset = 0;
    nt_mesh_instance_t *instances = (nt_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, 2U * sizeof(nt_mesh_instance_t), 4, &offset);
    for (uint32_t i = 0; i < 2; i++) {
        nt_mesh_instance_world_rows(instances[i].world_rows, world);
        instances[i].color = NT_RGBA8(255, 0, 0, 255);
    }
    TEST_ASSERT_EQUAL_UINT32(16, offset);
    for (int pass = 0; pass < 2; pass++) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
        nt_mesh_renderer_draw(mesh, mat, mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, 2);
        nt_gfx_end_pass();
    }
    TEST_ASSERT_EQUAL_UINT32(updates, nt_gfx_fake_update_buffer_count()); /* recording writes no buffer */
    nt_test_frame_end();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(4, drawn_instances());
    TEST_ASSERT_EQUAL_UINT32(offset, nt_gfx_fake_last_instance_offset());
    TEST_ASSERT_EQUAL_UINT32(updates + 1, nt_gfx_fake_update_buffer_count()); /* one upload for both passes */
    nt_test_frame_open();
}

/* The core draws with the caller's layout: the engine head plus one vec4 at location 12. */
void test_core_draw_binds_the_callers_layout(void) {
    nt_vertex_layout_t desc = nt_mesh_instance_layout;
    desc.attrs[desc.attr_count++] = (nt_vertex_attr_t){.location = 12, .type = NT_VERTEX_FLOAT, .count = 4, .offset = sizeof(nt_mesh_instance_t)};
    desc.stride = sizeof(nt_mesh_instance_t) + 16;
    const nt_instance_layout_t layout = nt_gfx_make_instance_layout(&desc);
    TEST_ASSERT_NOT_EQUAL_UINT32(mesh_layout().id, layout.id);
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    begin_storage_frame();
    uint32_t offset = 0;
    const uint32_t bytes = 2U * desc.stride;
    memset(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, bytes, 4, &offset), 0, bytes);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_mesh_renderer_draw(mesh, mat, layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, 2);
    nt_gfx_end_pass();
    nt_test_frame_end();
    TEST_ASSERT_EQUAL_UINT32(layout.id, nt_gfx_fake_last_instance_layout());
    nt_test_frame_open();
}

void test_core_draw_asserts_on_zero_count(void) {
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw(create_test_mesh(), create_test_material(), mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), 0, 0));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "count > 0"));
}

/* A core draw records in a pass: outside one, gfx asserts on the first bind. */
void test_core_draw_asserts_outside_a_pass(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material();
    begin_storage_frame();
    uint32_t offset = 0;
    memset(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, sizeof(nt_mesh_instance_t), 4, &offset), 0, sizeof(nt_mesh_instance_t));
    NT_TEST_EXPECT_ASSERT(nt_mesh_renderer_draw(mesh, mat, mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "must be called inside a pass"));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
}

/* The core keeps no state between calls: each call applies its material, so a params write between
 * two draws reaches the second one. */
void test_core_draw_applies_the_material_every_call(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 16); /* the program reads the Material block */
    nt_material_t mat = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 0);
    begin_storage_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_fake_reset();
    uint32_t offset = 0;
    memset(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, sizeof(nt_mesh_instance_t), 4, &offset), 0, sizeof(nt_mesh_instance_t));
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, 1);
    const float tint2[4] = {2.0F, 3.0F, 4.0F, 5.0F};
    nt_material_set_params(mat, tint2, sizeof(tint2));
    nt_mesh_renderer_draw(mesh, mat, mesh_layout(), nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, 1);
    const uint8_t *staging = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].staging;
    nt_test_frame_next();

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_MEMORY(tint2, staging + nt_gfx_fake_ubo_bind_at(1).offset, sizeof(tint2));
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]); /* the second, equal set ends CACHE */
}

/* The instance rows are the transpose of the affine part of a column-major mat4. */
void test_instance_world_rows_transpose_the_affine_part(void) {
    float world[16];
    for (int i = 0; i < 16; i++) {
        world[i] = (float)i;
    }
    float rows[3][4];
    nt_mesh_instance_world_rows(rows, world);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 4; c++) {
            TEST_ASSERT_TRUE(rows[r][c] == world[(c * 4) + r]); /* NOLINT -- exact copy */
        }
    }
}

/* A mesh new to its cache slot forces no mid-frame execution: both lists execute and upload
 * once, at end_frame. */
void test_draw_list_of_a_new_mesh_after_a_draw_executes_nothing(void) {
    nt_material_t mat = create_test_material();
    nt_mesh_t mesh_a = create_test_mesh();
    nt_mesh_t mesh_b = create_test_mesh();
    nt_render_item_t a[1] = {{.entity = create_test_entity(mesh_a, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh_a)}};
    nt_render_item_t b[1] = {{.entity = create_test_entity(mesh_b, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh_b)}};

    record_list(a, 1);
    const uint32_t updates = nt_gfx_fake_update_buffer_count();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, b, 1);
    TEST_ASSERT_EQUAL_UINT32(updates, nt_gfx_fake_update_buffer_count());
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(updates + 1, nt_gfx_fake_update_buffer_count());
}

/* A mesh in the slot of a deactivated one starts with no vertex inputs: making one destroys
 * nothing and executes no recorded draw mid-frame. */
void test_draw_list_of_a_mesh_in_a_reused_slot_destroys_nothing(void) {
    nt_material_t mat = create_test_material();
    nt_mesh_t mesh_a = create_test_mesh();
    nt_mesh_t mesh_c = create_test_mesh();
    nt_entity_t e = create_test_entity(mesh_a, mat);
    nt_render_item_t a[1] = {{.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh_a)}};
    nt_render_item_t c[1] = {{.entity = create_test_entity(mesh_c, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh_c)}};

    draw_list(a, 1);
    begin_storage_frame();
    nt_gfx_deactivate_mesh(mesh_a.id);
    nt_mesh_t mesh_b = create_test_mesh();
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(mesh_a.id), nt_pool_slot_index(mesh_b.id));
    *nt_mesh_comp_handle(e) = mesh_b;
    a[0].batch_key = nt_mesh_renderer_batch_key(mat, mesh_b);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, c, 1);
    const uint32_t updates = nt_gfx_fake_update_buffer_count();
    const uint32_t destroys = g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY];
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, a, 1);
    TEST_ASSERT_EQUAL_UINT32(updates, nt_gfx_fake_update_buffer_count());
    TEST_ASSERT_EQUAL_UINT32(destroys, g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY]);
}

/* draw_list reads the bindings at the call: multipass rebinds the entity's material between
 * two lists of one frame, and each list draws with its own state. */
void test_lists_read_bindings_at_the_call(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t plain = create_test_material();
    nt_material_t relocated = create_test_material_on(create_test_program(), nt_blend_opaque());
    nt_entity_t e = create_test_entity(mesh, plain);
    nt_render_item_t item = {.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(plain, mesh)};

    record_list(&item, 1);
    *nt_material_comp_handle(e) = relocated;
    item.batch_key = nt_mesh_renderer_batch_key(relocated, mesh);
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(nt_material_get_info(plain)->program.id, nt_gfx_fake_draw_trace_at(s_draw_mark).program.id);
    TEST_ASSERT_EQUAL_UINT32(nt_material_get_info(relocated)->program.id, nt_gfx_fake_draw_trace_at(s_draw_mark + 1).program.id);
    TEST_ASSERT_EQUAL_UINT32(sizeof(nt_mesh_instance_t), nt_gfx_fake_last_instance_offset()); /* instance blocks align to 4 */
}

/* Two lists with a program change in between: the second binds the new program's pipeline.
 * Each call replays its material; the unit bind is dropped because GL units survive a program change. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_list_after_a_program_change_reapplies_the_texture_set(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_tex_program();
    nt_material_t mat = create_test_material_textured(program, nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    const nt_test_shaders_t p2 = create_test_tex_program();
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1];
    fill_items(items, &e, &mat, &mesh, 1);

    begin_storage_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_fake_reset();
    mark_draws();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, 1);
    use_shaders(program, p2);
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, 1);
    nt_test_frame_next();

    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
    TEST_ASSERT_EQUAL_UINT32(p2.program.id, nt_gfx_fake_draw_trace_at(s_draw_mark + 1).program.id);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bind_pipeline_count());
    /* The new program needs its set applied again; its units equal the pass state, so it ends CACHE. */
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_TEXTURE_SET]);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_ubo_bind_count()); /* the params stay bound across the program change */
}

/* A params write between two lists of one pass reaches the second list. */
void test_list_drawn_twice_in_one_pass_reads_the_written_params(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat = create_test_material_textured(create_test_tex_program(), nt_blend_opaque(), NT_SAMPLER_DEFAULT);
    nt_entity_t e = create_test_entity(mesh, mat);
    nt_render_item_t items[1];
    fill_items(items, &e, &mat, &mesh, 1);

    begin_storage_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_fake_reset();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, 1);
    const float tint2[4] = {2.0F, 3.0F, 4.0F, 5.0F};
    nt_material_set_params(mat, tint2, sizeof(tint2));
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, 1);
    const uint8_t *staging = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].staging;
    nt_test_frame_next();

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_MEMORY(tint2, staging + nt_gfx_fake_ubo_bind_at(1).offset, sizeof(tint2));
}

/* A run whose program is not ready is skipped before its allocation: frame storage holds only
 * the drawn runs. */
void test_skipped_run_allocates_nothing(void) {
    nt_mesh_t mesh = create_test_mesh();
    nt_material_t mat_a = create_test_material();
    nt_material_t mat_b = create_test_material();
    const nt_test_shaders_t unready = create_test_program();
    nt_material_t not_ready = create_test_material_on(unready, nt_blend_opaque());
    (void)clear_fs(unready);
    nt_render_item_t items[3] = {
        {.entity = create_test_entity(mesh, not_ready).id, .batch_key = nt_mesh_renderer_batch_key(not_ready, mesh)},
        {.entity = create_test_entity(mesh, mat_a).id, .batch_key = nt_mesh_renderer_batch_key(mat_a, mesh)},
        {.entity = create_test_entity(mesh, mat_b).id, .batch_key = nt_mesh_renderer_batch_key(mat_b, mesh)},
    };

    record_list(items, 3);
    TEST_ASSERT_EQUAL_UINT32(2U * sizeof(nt_mesh_instance_t), g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used);
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(2, drawn_calls());
}

/* ---- main ---- */

/* A loss during restore can leave meshes and materials 0; draws on a lost context return before checking them. */
static void test_draws_on_a_lost_context_skip_their_handle_checks(void) {
    nt_gfx_fake_set_context_lost(true);
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}); /* the failed create latches the loss */
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    const nt_render_item_t item = {.entity = 0xFFFFU};
    nt_mesh_renderer_draw((nt_mesh_t){0}, (nt_material_t){0}, (nt_instance_layout_t){0}, (nt_buffer_t){0}, 0, 1);
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1);
    nt_gfx_fake_set_context_lost(false);
}

/* A mesh with joint and weight streams draws plainly: they sit below the instance head. */
void test_mesh_with_skin_streams_draws(void) {
    enum { VERTEX_BYTES = 3 * 20 };
    uint8_t blob[sizeof(NtMeshAssetHeader) + (3 * sizeof(NtStreamDesc)) + VERTEX_BYTES];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *header = (NtMeshAssetHeader *)blob;
    header->magic = NT_MESH_MAGIC;
    header->version = NT_MESH_VERSION;
    header->stream_count = 3;
    header->vertex_count = 3;
    header->vertex_data_size = VERTEX_BYTES;
    NtStreamDesc *streams = (NtStreamDesc *)(blob + sizeof(*header));
    streams[0] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_POSITION};
    streams[1] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .location = NT_LOC_JOINTS};
    streams[2] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .normalized = 1, .location = NT_LOC_WEIGHTS};
    nt_mesh_t mesh = {.id = nt_gfx_activate_mesh(blob, sizeof(blob))};
    nt_material_t mat = create_test_material();
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
}

/* A hand-built mesh may place a stream anywhere below 16; one on the instance color slot asserts at the bind. */
void test_mesh_stream_cannot_overlap_the_color_location(void) {
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 36];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *header = (NtMeshAssetHeader *)blob;
    header->magic = NT_MESH_MAGIC;
    header->version = NT_MESH_VERSION;
    header->stream_count = 1;
    header->vertex_count = 3;
    header->vertex_data_size = 36;
    *(NtStreamDesc *)(blob + sizeof(*header)) = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_INST_LOC_COLOR};
    nt_mesh_t mesh = {.id = nt_gfx_activate_mesh(blob, sizeof(blob))};
    nt_material_t mat = create_test_material();
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};

    NT_TEST_EXPECT_ASSERT(record_list(&item, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "share a location"));
}

#if NT_GFX_CAPTURE_ENABLED
void test_restored_context_notes_unreconstructed_mesh(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t program = create_test_program();
    nt_material_t mat = create_test_material_on(program, nt_blend_opaque());
    nt_render_item_t item = {.entity = create_test_entity(mesh, mat).id, .batch_key = nt_mesh_renderer_batch_key(mat, mesh)};
    draw_list(&item, 1);
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());

    nt_test_frame_close();
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    use_shaders(program, create_test_program());
    nt_gfx_end_frame();
    nt_test_frame_open();
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);

    nt_gfx_capture_request();
    record_list(&item, 1);
    const uint32_t first = nt_test_note(0, "mesh");
    const uint32_t skipped = nt_test_note(first + 1U, "mesh");
    TEST_ASSERT_EQUAL_STRING("mesh not ready", nt_test_note_str(skipped, "drop"));
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(0, drawn_calls());
}

/* Each run notes its material and mesh before its work; a run whose program is not ready notes the skip. */
void test_draw_list_notes_each_run_and_its_skip(void) {
    nt_mesh_t mesh = create_test_mesh();
    const nt_test_shaders_t unready = create_test_program();
    nt_material_t not_ready = nt_material_create(&(nt_material_create_desc_t){.label = "not_ready", NT_TEST_SHADERS(unready), .blend = nt_blend_opaque(), .cull_mode = NT_CULL_BACK});
    nt_material_t ready = create_test_material();
    (void)clear_fs(unready);
    nt_entity_t e0 = create_test_entity(mesh, not_ready);
    nt_entity_t e1 = create_test_entity(mesh, ready);
    nt_render_item_t items[2] = {
        {.sort_key = 0, .entity = e0.id, .batch_key = nt_mesh_renderer_batch_key(not_ready, mesh)},
        {.sort_key = 1, .entity = e1.id, .batch_key = nt_mesh_renderer_batch_key(ready, mesh)},
    };

    nt_gfx_capture_request();
    record_list(items, 2);

    const uint32_t first = nt_test_note(0, "mesh");
    const uint32_t second = nt_test_note(first + 1U, "mesh");
    TEST_ASSERT_LESS_THAN_UINT32(nt_test_capture_open().count, second);
    TEST_ASSERT_EQUAL_STRING("not_ready", nt_test_note_str(first, "material"));
    TEST_ASSERT_EQUAL_UINT32(mesh.id, nt_test_note_u32(first, "mesh"));
    TEST_ASSERT_EQUAL_STRING("program not ready", nt_test_note_str(first, "drop"));
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_NONE, nt_test_next_draw_result(first));
    TEST_ASSERT_EQUAL_STRING("", nt_test_note_str(second, "drop"));
    TEST_ASSERT_EQUAL_STRING("test_material", nt_test_note_str(second, "material"));
    TEST_ASSERT_EQUAL_UINT32(mesh.id, nt_test_note_u32(second, "mesh"));
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_ACCEPTED, nt_test_next_draw_result(second));
    TEST_ASSERT_EQUAL_UINT32(nt_test_capture_open().count, nt_test_note(second + 1U, "mesh"));
    nt_test_frame_next();
    TEST_ASSERT_EQUAL_UINT32(1, drawn_calls());
}
#endif

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_init_shutdown);
    RUN_TEST(test_draw_list_empty);
    RUN_TEST(test_mesh_with_skin_streams_draws);
    RUN_TEST(test_mesh_stream_cannot_overlap_the_color_location);
    RUN_TEST(test_draw_list_null_items_asserts_when_nonempty);
    RUN_TEST(test_unready_program_skips_until_a_ready_program_is_assigned);
    RUN_TEST(test_batch_key_packs_material_and_mesh_slots);
    RUN_TEST(test_batch_key_ignores_generation_bits);
    RUN_TEST(test_batch_key_distinguishes_old_hash_collision);
    RUN_TEST(test_batch_key_supports_max_slots);
    RUN_TEST(test_draw_list_single_item);
    RUN_TEST(test_mesh_renderer_forwards_material_blend_state);
    RUN_TEST(test_draw_list_same_material_mesh_batching);
    RUN_TEST(test_draw_list_skips_a_not_ready_run_without_packing_it);
#if NT_GFX_CAPTURE_ENABLED
    RUN_TEST(test_restored_context_notes_unreconstructed_mesh);
    RUN_TEST(test_draw_list_notes_each_run_and_its_skip);
#endif
    RUN_TEST(test_draw_list_skips_a_run_whose_program_was_destroyed);
    RUN_TEST(test_draw_list_skips_a_linking_program_until_its_link_finishes);
    RUN_TEST(test_draw_list_different_materials);
    RUN_TEST(test_draw_list_alternating_materials);
    RUN_TEST(test_pipeline_cache_reuse);
    RUN_TEST(test_pipeline_outlives_a_renderer_restart);
    RUN_TEST(test_pipeline_cache_different_layouts);
    RUN_TEST(test_neighbouring_programs_one_cull_step_apart_get_their_own_pipelines);
    RUN_TEST(test_runs_of_one_list_pack_each_entity_world_and_color);
    RUN_TEST(test_draw_list_asserts_on_an_item_without_drawable);
    RUN_TEST(test_draw_list_asserts_on_an_item_without_transform);
    RUN_TEST(test_declared_sampler_without_a_resolved_texture_asserts);
    RUN_TEST(test_texture_published_after_material_create_binds_at_next_draw);
    RUN_TEST(test_placeholder_stands_in_while_the_texture_name_is_empty);
    RUN_TEST(test_placeholder_does_not_cover_a_texture_without_a_name);
    RUN_TEST(test_declared_sampler_unknown_to_the_program_is_ignored);
    RUN_TEST(test_material_missing_a_program_sampler_asserts);
    RUN_TEST(test_texture_lands_on_the_program_sampler_unit);
    RUN_TEST(test_state_same_material_three_meshes);
    RUN_TEST(test_state_three_materials_same_mesh);
    RUN_TEST(test_state_render_state_split);
    RUN_TEST(test_state_set_params_between_calls_reaches_the_next_call);
    RUN_TEST(test_state_program_replaced_between_calls);
    RUN_TEST(test_state_texture_sampler_transitions);
    RUN_TEST(test_state_override_binds_one_sampler_per_texture_change);
    RUN_TEST(test_state_distinct_textures_a_b_a);
    RUN_TEST(test_state_skip_mid_list_resolves_next_run);
    RUN_TEST(test_state_same_tex_same_sampler_diff_params);
    RUN_TEST(test_pipeline_cache_shared_program_collapses);
    RUN_TEST(test_vertex_input_reused_across_draw_list_calls);
    RUN_TEST(test_vertex_input_distinct_per_mesh);
    RUN_TEST(test_vertex_input_survives_mesh_slot_reuse);
    /* Stream format mapping */
    RUN_TEST(test_vertex_type_sizes);

    RUN_TEST(test_core_draw_reuses_one_allocation_across_passes);
    RUN_TEST(test_core_draw_binds_the_callers_layout);
    RUN_TEST(test_core_draw_asserts_on_zero_count);
    RUN_TEST(test_instance_world_rows_transpose_the_affine_part);
    RUN_TEST(test_draw_list_of_a_new_mesh_after_a_draw_executes_nothing);
    RUN_TEST(test_draw_list_of_a_mesh_in_a_reused_slot_destroys_nothing);
    RUN_TEST(test_lists_read_bindings_at_the_call);
    RUN_TEST(test_list_after_a_program_change_reapplies_the_texture_set);
    RUN_TEST(test_list_drawn_twice_in_one_pass_reads_the_written_params);
    RUN_TEST(test_skipped_run_allocates_nothing);
    RUN_TEST(test_core_draw_asserts_outside_a_pass);
    RUN_TEST(test_core_draw_applies_the_material_every_call);
    RUN_TEST(test_draws_on_a_lost_context_skip_their_handle_checks);
    RUN_TEST(test_draw_list_packs_into_its_stream);
    RUN_TEST(test_mesh_vertex_input_per_stream);
    RUN_TEST(test_materials_share_the_mesh_vertex_input);
    RUN_TEST(test_consecutive_meshes_and_streams_do_not_alias);
    RUN_TEST(test_core_draw_from_a_game_buffer);
    RUN_TEST(test_core_draw_asserts_past_its_game_buffer);
    RUN_TEST(test_game_buffers_share_the_base_vertex_input);
    RUN_TEST(test_core_draw_waits_for_the_program_link);
    RUN_TEST(test_core_draw_skips_a_vertex_input_create_that_meets_a_loss);
    RUN_TEST(test_draw_from_an_unsized_stream_asserts);
    RUN_TEST(test_mesh_material_with_an_attr_map_asserts);
    RUN_TEST(test_real_restore_rebinds_new_stream_and_owned_buffers);
    RUN_TEST(test_core_draw_asserts_on_instances_outside_the_stream);
    return UNITY_END();
}
