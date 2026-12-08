/* Real-GL proof for the skinned renderer and the shipped skin.glsl contract. */

#include "color/nt_color.h"
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal_gpu.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_skin_native_fixture.h"
#include "transform_comp/nt_transform_comp.h"
#include "window/nt_window.h"

#include "unity.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

enum { RT_W = 96, RT_H = 96, VERTEX_COUNT = NT_SKIN_NATIVE_VERTEX_COUNT, FRAME_BYTES = RT_W * RT_H * 4 };

typedef nt_skin_native_vertex_t test_vertex_t;

/* Distinct joint pairs and distinct weights across all four lanes catch any jx/w copy-paste bug in skin.glsl. */
static const test_vertex_t k_bar[VERTEX_COUNT] = {
    {{-0.72F, -0.16F, 0.0F}, {0.36F, 0.48F, 0.8F}, {0.8F, -0.6F, 0.0F, 1.0F}, {0, 0, 1, 1}, {40, 55, 70, 90}},
    {{0.72F, -0.16F, 0.0F}, {0.36F, 0.48F, 0.8F}, {0.8F, -0.6F, 0.0F, 1.0F}, {0, 1, 0, 1}, {40, 55, 70, 90}},
    {{0.72F, 0.16F, 0.0F}, {0.36F, 0.48F, 0.8F}, {0.8F, -0.6F, 0.0F, 1.0F}, {0, 1, 0, 1}, {40, 55, 70, 90}},
    {{-0.72F, 0.16F, 0.0F}, {0.36F, 0.48F, 0.8F}, {0.8F, -0.6F, 0.0F, 1.0F}, {0, 0, 1, 1}, {40, 55, 70, 90}},
};

static const test_vertex_t k_guard_bar[VERTEX_COUNT] = {
    {{-0.72F, -0.16F, 0.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 1.0F}, {0, 0, 0, 0}, {255, 0, 0, 0}},
    {{0.72F, -0.16F, 0.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 1.0F}, {0, 0, 0, 0}, {255, 0, 0, 0}},
    {{0.72F, 0.16F, 0.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 1.0F}, {0, 0, 0, 0}, {255, 0, 0, 0}},
    {{-0.72F, 0.16F, 0.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 1.0F}, {0, 0, 0, 0}, {255, 0, 0, 0}},
};

/* Two frames, two joints, three RGBA rows per joint. */
static const float k_palette_texels[96] = {
    /* row 0: frame A at x=0 */
    1.0F,
    0.0F,
    0.0F,
    -0.10F,
    0.0F,
    1.0F,
    0.0F,
    -0.04F,
    0.0F,
    0.0F,
    1.0F,
    0.0F,
    /* frame A, joint 1 */
    0.93969262F,
    -0.34202015F,
    0.0F,
    0.10F,
    0.34202015F,
    0.93969262F,
    0.0F,
    0.12F,
    0.0F,
    0.0F,
    1.0F,
    0.0F,
    /* row 0 padding */
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    /* row 1: padding, then frame B at x=3 */
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    /* frame B, joint 0 */
    0.96592581F,
    0.25881904F,
    0.0F,
    0.06F,
    -0.25881904F,
    0.96592581F,
    0.0F,
    0.04F,
    0.0F,
    0.0F,
    1.0F,
    0.0F,
    /* frame B, joint 1 */
    0.77942288F,
    -0.45F,
    0.0F,
    -0.08F,
    0.45F,
    0.77942288F,
    0.0F,
    -0.10F,
    0.0F,
    0.0F,
    0.9F,
    0.0F,
    /* row 1 padding */
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
    0.0F,
};

static nt_render_target_t s_target;
static nt_texture_t s_palette;
static nt_shader_t s_skin_vs;
static nt_shader_t s_reference_vs;
static nt_shader_t s_fragment_shader;
static nt_program_t s_skin_program;
static nt_program_t s_reference_program;
static nt_instance_layout_t s_skin_layout;
static uint8_t s_actual[FRAME_BYTES];
static uint8_t s_expected[FRAME_BYTES];
static uint8_t s_second_mask[FRAME_BYTES];
static bool s_initialized;

static nt_mesh_t make_mesh(const test_vertex_t vertices[VERTEX_COUNT]) { return nt_skin_native_make_mesh(vertices); }

static nt_material_t make_skinned_material(float probe_mode) {
    return nt_material_create(&(nt_material_create_desc_t){
        .program = s_skin_program,
        .params = (const float[4]){probe_mode, 0.0F, 0.0F, 0.0F}, /* Material { vec4 u_probe_mode; } */
        .params_size = 4 * sizeof(float),
        .cull_mode = NT_CULL_NONE,
        .label = "native_skinned_probe",
    });
}

static nt_material_t make_reference_material(float probe_mode) {
    return nt_material_create(&(nt_material_create_desc_t){
        .program = s_reference_program,
        .params = (const float[4]){probe_mode, 0.0F, 0.0F, 0.0F},
        .params_size = 4 * sizeof(float),
        .cull_mode = NT_CULL_NONE,
        .label = "native_skin_cpu_reference",
    });
}

static nt_entity_t make_entity(nt_mesh_t mesh, nt_material_t material) {
    nt_entity_t entity = nt_entity_create();
    TEST_ASSERT_TRUE(nt_transform_comp_add(entity));
    TEST_ASSERT_TRUE(nt_mesh_comp_add(entity));
    TEST_ASSERT_TRUE(nt_material_comp_add(entity));
    TEST_ASSERT_TRUE(nt_drawable_comp_add(entity));
    *nt_mesh_comp_handle(entity) = mesh;
    *nt_material_comp_handle(entity) = material;
    nt_drawable_comp_set_color(entity, 0xFFFFFFFFU);
    nt_transform_comp_update();
    return entity;
}

static void begin_target_pass(void) { nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F}); }

static void render_static_entity(nt_entity_t entity, nt_material_t material, nt_mesh_t mesh, uint8_t out[FRAME_BYTES]) {
    const nt_render_item_t item = {.entity = entity.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    begin_target_pass();
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
}

static void render_static_list(const nt_render_item_t *items, uint32_t count, uint8_t out[FRAME_BYTES]) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    begin_target_pass();
    const uint32_t draws = nt_gfx_draw_calls(&g_nt_gfx.counters);
    const uint64_t instances = g_nt_gfx.counters.instances;
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, count);
    TEST_ASSERT_EQUAL_UINT32(draws + 1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    TEST_ASSERT_EQUAL_UINT64(instances + count, g_nt_gfx.counters.instances);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
}

static void fill_skin_inst_mat(nt_skinned_mesh_instance_t *dst, const float world[16], nt_deformation_binding_t binding, uint32_t color) {
    nt_mesh_instance_world_rows(dst->world_rows, world);
    dst->skin_origins[0] = binding.x0;
    dst->skin_origins[1] = binding.y0;
    dst->skin_origins[2] = binding.x1;
    dst->skin_origins[3] = binding.y1;
    dst->skin_alpha = binding.alpha;
    dst->color = color;
}

static void render_skinned_instances(nt_mesh_t mesh, nt_material_t material, nt_texture_t deformation, const nt_skinned_mesh_instance_t *instances, uint32_t count, uint8_t out[FRAME_BYTES]) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    begin_target_pass();
    const uint32_t draws = nt_gfx_draw_calls(&g_nt_gfx.counters);
    const uint64_t inst_count = g_nt_gfx.counters.instances;
    uint32_t offset = 0;
    void *dst = nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, count * (uint32_t)sizeof(*instances), 4, &offset);
    memcpy(dst, instances, count * sizeof(*instances));
    nt_mesh_renderer_draw_skinned(mesh, material, deformation, s_skin_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, count);
    TEST_ASSERT_EQUAL_UINT32(draws + 1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    TEST_ASSERT_EQUAL_UINT64(inst_count + count, g_nt_gfx.counters.instances);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
}

static const float *palette_row(uint16_t origin_x, uint16_t origin_y, uint8_t joint, uint8_t row) {
    const size_t texel = ((size_t)origin_y * 12U) + origin_x + ((size_t)joint * 3U) + row;
    return &k_palette_texels[texel * 4U];
}

static float dot3(const float a[3], const float b[3]) { return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]); }

static void normalize3(float v[3]) {
    const float inverse_length = 1.0F / sqrtf(dot3(v, v));
    for (uint8_t i = 0; i < 3; i++) {
        v[i] *= inverse_length;
    }
}

static void world_vector(const float in[3], float out[3]) {
    out[0] = -0.75F * in[1];
    out[1] = 0.75F * in[0];
    out[2] = 0.75F * in[2];
}

static void deform_vertices(nt_deformation_binding_t binding, bool apply_world, test_vertex_t out[VERTEX_COUNT]) {
    memcpy(out, k_bar, sizeof(k_bar));
    for (uint32_t vertex = 0; vertex < VERTEX_COUNT; vertex++) {
        float matrix[3][4] = {{0}};
        for (uint8_t lane = 0; lane < 4; lane++) {
            const float weight = (float)k_bar[vertex].weights[lane] / 255.0F;
            const uint8_t joint = k_bar[vertex].joints[lane];
            for (uint8_t row = 0; row < 3; row++) {
                const float *a = palette_row(binding.x0, binding.y0, joint, row);
                const float *b = palette_row(binding.x1, binding.y1, joint, row);
                for (uint8_t column = 0; column < 4; column++) {
                    matrix[row][column] += weight * ((a[column] * (1.0F - binding.alpha)) + (b[column] * binding.alpha));
                }
            }
        }
        const float *position = k_bar[vertex].position;
        float skinned_position[3];
        for (uint8_t row = 0; row < 3; row++) {
            skinned_position[row] = (matrix[row][0] * position[0]) + (matrix[row][1] * position[1]) + (matrix[row][2] * position[2]) + matrix[row][3];
        }
        if (apply_world) {
            world_vector(skinned_position, out[vertex].position);
            out[vertex].position[0] += 0.08F;
            out[vertex].position[1] -= 0.06F;
        } else {
            memcpy(out[vertex].position, skinned_position, sizeof(skinned_position));
        }

        float skin_normal[3];
        float skin_tangent[3];
        for (uint8_t row = 0; row < 3; row++) {
            skin_normal[row] = (matrix[row][0] * k_bar[vertex].normal[0]) + (matrix[row][1] * k_bar[vertex].normal[1]) + (matrix[row][2] * k_bar[vertex].normal[2]);
            skin_tangent[row] = (matrix[row][0] * k_bar[vertex].tangent[0]) + (matrix[row][1] * k_bar[vertex].tangent[1]) + (matrix[row][2] * k_bar[vertex].tangent[2]);
        }
        if (apply_world) {
            world_vector(skin_normal, out[vertex].normal);
            world_vector(skin_tangent, out[vertex].tangent);
        } else {
            memcpy(out[vertex].normal, skin_normal, sizeof(skin_normal));
            memcpy(out[vertex].tangent, skin_tangent, sizeof(skin_tangent));
        }
        normalize3(out[vertex].normal);
        const float projection = dot3(out[vertex].normal, out[vertex].tangent);
        for (uint8_t axis = 0; axis < 3; axis++) {
            out[vertex].tangent[axis] -= out[vertex].normal[axis] * projection;
        }
        normalize3(out[vertex].tangent);
    }
}

static uint8_t channel_delta(uint8_t a, uint8_t b) { return a > b ? (uint8_t)(a - b) : (uint8_t)(b - a); }

static void assert_cpu_gpu_frames_agree(void) {
    uint32_t covered = 0;
    uint32_t mismatched = 0;
    for (uint32_t pixel = 0; pixel < RT_W * RT_H; pixel++) {
        const size_t byte_offset = (size_t)pixel * 4U;
        const uint8_t *actual = &s_actual[byte_offset];
        const uint8_t *expected = &s_expected[byte_offset];
        if (actual[3] == 0 && expected[3] == 0) {
            continue;
        }
        covered++;
        if (channel_delta(actual[0], expected[0]) > 2 || channel_delta(actual[1], expected[1]) > 2 || channel_delta(actual[2], expected[2]) > 2 || channel_delta(actual[3], expected[3]) > 2) {
            mismatched++;
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT32_MESSAGE(0, covered, "empty render cannot prove skinning");
    TEST_ASSERT_LESS_OR_EQUAL_UINT32_MESSAGE(covered / 200U, mismatched, "GPU skinning differs from the independent CPU reference");
}

static void assert_probe_matches_mask(const uint8_t frame[FRAME_BYTES], uint8_t r, uint8_t g, uint8_t b) {
    uint32_t covered = 0;
    for (uint32_t pixel = 0; pixel < RT_W * RT_H; pixel++) {
        const size_t byte_offset = (size_t)pixel * 4U;
        const uint8_t *mask = &s_expected[byte_offset];
        const uint8_t *actual = &frame[byte_offset];
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(mask[3] == 0 ? 0 : 255, actual[3], "normal/tangent guard changed bar coverage");
        if (mask[3] == 0) {
            continue;
        }
        covered++;
        TEST_ASSERT_UINT8_WITHIN(2, r, actual[0]);
        TEST_ASSERT_UINT8_WITHIN(2, g, actual[1]);
        TEST_ASSERT_UINT8_WITHIN(2, b, actual[2]);
    }
    TEST_ASSERT_GREATER_THAN_UINT32_MESSAGE(0, covered, "guard probe rendered no covered pixels");
}

void setUp(void) {
    char *skin_source = NULL;
    char *reference_source = NULL;
    char *fragment_source = NULL;
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 8, .max_buffers = 32, .max_textures = 8, .max_meshes = 16, .max_vertex_inputs = 64, .max_render_targets = 4));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 32});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 32});
    nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = 32});
    nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = 32});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 32});
    nt_material_init(&(nt_material_desc_t){.max_materials = 16});
    s_initialized = true;
    nt_mesh_renderer_init();
    s_skin_layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);

    TEST_ASSERT_TRUE_MESSAGE(nt_skin_native_load_sources(&skin_source, &reference_source, &fragment_source), "failed to load native skinned-renderer shader fixtures");

    s_skin_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = skin_source, .label = "native_skin_vs"});
    s_reference_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = reference_source, .label = "native_skin_reference_vs"});
    s_fragment_shader = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = fragment_source, .label = "native_skin_fs"});
    s_skin_program = nt_gfx_make_program(s_skin_vs, s_fragment_shader, NULL);
    s_reference_program = nt_gfx_make_program(s_reference_vs, s_fragment_shader, NULL);
    free(skin_source);
    free(reference_source);
    free(fragment_source);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, s_skin_program.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, s_reference_program.id);

    /* nt_gfx_shutdown releases the attachment textures. */
    s_target = nt_gfx_make_render_target(&(nt_render_target_desc_t){
        .color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_RGBA8}),
        .depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24}),
        .label = "native_skin_target",
    });
    s_palette = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 12,
        .height = 2,
        .data = k_palette_texels,
        .format = NT_TEXTURE_FORMAT_RGBA32F,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .wrap_u = NT_WRAP_CLAMP_TO_EDGE,
        .wrap_v = NT_WRAP_CLAMP_TO_EDGE,
        .label = "native_skin_palette",
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, s_target.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, s_palette.id);
}

void tearDown(void) {
    if (!s_initialized) {
        return;
    }
    nt_mesh_renderer_shutdown();
    nt_material_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_resource_shutdown();
    s_skin_layout = (nt_instance_layout_t){0};
    if (s_palette.id != 0) {
        nt_gfx_destroy_texture(s_palette);
    }
    if (s_target.id != 0) {
        nt_gfx_destroy_render_target(s_target);
    }
    nt_gfx_destroy_program(s_reference_program);
    nt_gfx_destroy_program(s_skin_program);
    nt_gfx_destroy_shader(s_fragment_shader);
    nt_gfx_destroy_shader(s_reference_vs);
    nt_gfx_destroy_shader(s_skin_vs);
    s_palette = (nt_texture_t){0};
    s_target = (nt_render_target_t){0};
    s_reference_program = (nt_program_t){0};
    s_skin_program = (nt_program_t){0};
    s_fragment_shader = (nt_shader_t){0};
    s_reference_vs = (nt_shader_t){0};
    s_skin_vs = (nt_shader_t){0};
    nt_gfx_shutdown();
    nt_hash_shutdown();
    s_initialized = false;
}

static void test_palette_frames_and_interpolation_match_cpu_reference(void) {
    const nt_deformation_binding_t cases[4] = {
        {.texture = {0}, .x0 = 0, .y0 = 0, .x1 = 0, .y1 = 0, .alpha = 0.0F},
        {.texture = {0}, .x0 = 3, .y0 = 1, .x1 = 3, .y1 = 1, .alpha = 0.0F},
        {.texture = {0}, .x0 = 0, .y0 = 0, .x1 = 3, .y1 = 1, .alpha = 0.0F}, /* alpha==0 must ignore distinct frame1 */
        {.texture = {0}, .x0 = 0, .y0 = 0, .x1 = 3, .y1 = 1, .alpha = 0.25F},
    };
    nt_mesh_t skinned_mesh = make_mesh(k_bar);
    nt_material_t skinned_material[3];
    nt_material_t reference_material[3];
    for (uint8_t mode = 0; mode < 3; mode++) {
        skinned_material[mode] = make_skinned_material((float)mode);
        reference_material[mode] = make_reference_material((float)mode);
    }
    /* Column-major T(0.08, -0.06, 0) * Rz(90 deg) * S(0.75) matching world_vector(). */
    static const float k_world[16] = {
        0.0F, 0.75F, 0.0F, 0.0F, -0.75F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.75F, 0.0F, 0.08F, -0.06F, 0.0F, 1.0F,
    };

    for (uint8_t i = 0; i < 4; i++) {
        nt_deformation_binding_t binding = cases[i];
        binding.texture = s_palette;
        nt_skinned_mesh_instance_t inst;
        fill_skin_inst_mat(&inst, k_world, binding, 0xFFFFFFFFU);
        test_vertex_t reference_vertices[VERTEX_COUNT];
        deform_vertices(binding, true, reference_vertices);
        nt_mesh_t reference_mesh = make_mesh(reference_vertices);
        nt_entity_t reference_entity = make_entity(reference_mesh, reference_material[0]);
        for (uint8_t mode = 0; mode < 3; mode++) {
            *nt_material_comp_handle(reference_entity) = reference_material[mode];
            render_skinned_instances(skinned_mesh, skinned_material[mode], s_palette, &inst, 1, s_actual);
            render_static_entity(reference_entity, reference_material[mode], reference_mesh, s_expected);
            assert_cpu_gpu_frames_agree();
        }
    }
}

static void test_degenerate_normal_and_tangent_guards_are_finite_and_deterministic(void) {
    static const float k_id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const nt_deformation_binding_t binding = {.texture = s_palette, .x0 = 0, .y0 = 0, .x1 = 0, .y1 = 0, .alpha = 0.0F};
    nt_mesh_t mesh = make_mesh(k_guard_bar);
    nt_material_t position_material = make_skinned_material(0.0F);
    nt_material_t normal_material = make_skinned_material(1.0F);
    nt_material_t tangent_material = make_skinned_material(2.0F);
    nt_skinned_mesh_instance_t inst;
    fill_skin_inst_mat(&inst, k_id, binding, 0xFFFFFFFFU);

    render_skinned_instances(mesh, position_material, s_palette, &inst, 1, s_expected);
    render_skinned_instances(mesh, normal_material, s_palette, &inst, 1, s_actual);
    assert_probe_matches_mask(s_actual, 128, 191, 128); /* fixed Y-up normal */

    render_skinned_instances(mesh, tangent_material, s_palette, &inst, 1, s_actual);
    assert_probe_matches_mask(s_actual, 128, 128, 191); /* deterministic +Z tangent */
}

/* Each covered pixel drawn by exactly one instance shows that instance's color. */
static void assert_instance_colors(const uint8_t tinted_mask[FRAME_BYTES], const uint8_t white_mask[FRAME_BYTES], const uint8_t frame[FRAME_BYTES]) {
    uint32_t tinted = 0;
    uint32_t white = 0;
    for (uint32_t pixel = 0; pixel < RT_W * RT_H; pixel++) {
        const size_t byte_offset = (size_t)pixel * 4U;
        const bool in_tinted = tinted_mask[byte_offset + 3] != 0;
        const bool in_white = white_mask[byte_offset + 3] != 0;
        const uint8_t *actual = &frame[byte_offset];
        if (!in_tinted && !in_white) {
            TEST_ASSERT_EQUAL_UINT8(0, actual[3]); /* nothing drawn outside the single-instance coverage */
            continue;
        }
        if (in_tinted && in_white) {
            continue;
        }
        const uint8_t expected[3] = {in_tinted ? 26 : 255, in_tinted ? 51 : 255, in_tinted ? 77 : 255};
        TEST_ASSERT_UINT8_WITHIN(1, expected[0], actual[0]);
        TEST_ASSERT_UINT8_WITHIN(1, expected[1], actual[1]);
        TEST_ASSERT_UINT8_WITHIN(1, expected[2], actual[2]);
        TEST_ASSERT_EQUAL_UINT8(in_tinted ? 128 : 255, actual[3]); /* blending off: alpha reaches the target */
        tinted += in_tinted ? 1U : 0U;
        white += in_tinted ? 0U : 1U;
    }
    TEST_ASSERT_GREATER_THAN_UINT32_MESSAGE(0, tinted, "tinted instance covers no pixel of its own");
    TEST_ASSERT_GREATER_THAN_UINT32_MESSAGE(0, white, "white instance covers no pixel of its own");
}

static void test_mesh_instances_draw_their_own_colors(void) {
    nt_mesh_t mesh = make_mesh(k_bar);
    nt_material_t material = make_reference_material(3.0F);
    nt_entity_t tinted = make_entity(mesh, material);
    nt_entity_t white = make_entity(mesh, material);
    nt_drawable_comp_set_color(tinted, nt_color_pack((const float[4]){0.1F, 0.2F, 0.3F, 0.5F}));
    nt_transform_comp_set_position(tinted, 0.0F, 0.45F, 0.0F);
    nt_transform_comp_set_position(white, 0.0F, -0.45F, 0.0F);
    nt_transform_comp_update();
    const uint32_t key = nt_mesh_renderer_batch_key(material, mesh);
    const nt_render_item_t items[2] = {{.entity = tinted.id, .batch_key = key}, {.entity = white.id, .batch_key = key}};

    render_static_list(&items[0], 1, s_expected);
    render_static_list(&items[1], 1, s_second_mask);
    render_static_list(items, 2, s_actual);
    assert_instance_colors(s_expected, s_second_mask, s_actual);
}

/* Draws caller-owned instances in one frame; returns that frame's glVertexAttribPointer count. */
static uint32_t render_owned(nt_mesh_t mesh, nt_material_t material, nt_buffer_t buffer, uint32_t first, uint32_t count, uint8_t out[FRAME_BYTES]) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    begin_target_pass();
    nt_mesh_renderer_draw(mesh, material, nt_gfx_make_instance_layout(&nt_mesh_instance_layout), buffer, first * (uint32_t)sizeof(nt_mesh_instance_t), count);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const uint32_t pointers = g_nt_gfx.counters.gl[NT_GFX_GL_glVertexAttribPointer];
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
    return pointers;
}

static nt_mesh_instance_t owned_instance(float x, float y, const float color[4]) {
    const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, 0, 1};
    nt_mesh_instance_t instance = {.color = nt_color_pack(color)};
    nt_mesh_instance_world_rows(instance.world_rows, world);
    return instance;
}

/* Instances in a caller-owned IMMUTABLE buffer: [off-screen, tinted, white, off-screen]. The core draw
 * from instance 1 shows the tinted and the white bar exactly as the ECS path does; the next
 * frame at the same offset issues no glVertexAttribPointer; a draw from instance 2 shows only the
 * white bar (an offset error would show an off-screen or the tinted instance). */
static void test_owned_instances_draw_from_their_offset(void) {
    nt_mesh_t mesh = make_mesh(k_bar);
    nt_material_t material = make_reference_material(3.0F);
    nt_entity_t tinted = make_entity(mesh, material);
    nt_entity_t white = make_entity(mesh, material);
    const float tint[4] = {0.1F, 0.2F, 0.3F, 0.5F};
    const float one[4] = {1.0F, 1.0F, 1.0F, 1.0F};
    nt_drawable_comp_set_color(tinted, nt_color_pack(tint));
    nt_transform_comp_set_position(tinted, 0.0F, 0.45F, 0.0F);
    nt_transform_comp_set_position(white, 0.0F, -0.45F, 0.0F);
    nt_transform_comp_update();
    const uint32_t key = nt_mesh_renderer_batch_key(material, mesh);
    const nt_render_item_t items[2] = {{.entity = tinted.id, .batch_key = key}, {.entity = white.id, .batch_key = key}};
    render_static_list(&items[0], 1, s_expected);
    render_static_list(&items[1], 1, s_second_mask);

    const nt_mesh_instance_t instances[4] = {owned_instance(9.0F, 0.0F, one), owned_instance(0.0F, 0.45F, tint), owned_instance(0.0F, -0.45F, one), owned_instance(0.0F, 9.0F, tint)};
    nt_buffer_t buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = instances, .size = sizeof(instances)});
    render_owned(mesh, material, buffer, 1, 2, s_actual);
    assert_instance_colors(s_expected, s_second_mask, s_actual);
    TEST_ASSERT_EQUAL_UINT32(0, render_owned(mesh, material, buffer, 1, 2, s_actual));
    assert_instance_colors(s_expected, s_second_mask, s_actual);

    TEST_ASSERT_GREATER_THAN_UINT32(0, render_owned(mesh, material, buffer, 2, 1, s_actual));
    for (uint32_t byte = 0; byte < FRAME_BYTES; byte++) {
        TEST_ASSERT_UINT8_WITHIN(1, s_second_mask[byte], s_actual[byte]); /* the white bar alone */
    }
    nt_gfx_destroy_buffer(buffer);
}

static void test_skinned_instances_draw_their_own_colors(void) {
    const nt_deformation_binding_t binding = {.texture = s_palette, .x0 = 0, .y0 = 0, .x1 = 3, .y1 = 1, .alpha = 0.25F};
    nt_mesh_t mesh = make_mesh(k_bar);
    nt_material_t material = make_skinned_material(3.0F);
    const float w_top[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.0F, 0.45F, 0.0F, 1};
    const float w_bot[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.0F, -0.45F, 0.0F, 1};
    nt_skinned_mesh_instance_t inst[2];
    fill_skin_inst_mat(&inst[0], w_top, binding, nt_color_pack((const float[4]){0.1F, 0.2F, 0.3F, 0.5F}));
    fill_skin_inst_mat(&inst[1], w_bot, binding, 0xFFFFFFFFU);

    render_skinned_instances(mesh, material, s_palette, &inst[0], 1, s_expected);
    render_skinned_instances(mesh, material, s_palette, &inst[1], 1, s_second_mask);
    render_skinned_instances(mesh, material, s_palette, inst, 2, s_actual);
    assert_instance_colors(s_expected, s_second_mask, s_actual);
}

/* Each covered pixel drawn by exactly one instance shows that instance's colour. */
static void assert_two_instance_colors(const uint8_t first_mask[FRAME_BYTES], const uint8_t second_mask[FRAME_BYTES], const uint8_t frame[FRAME_BYTES], const uint8_t first[3],
                                       const uint8_t second[3]) {
    uint32_t covered[2] = {0, 0};
    for (uint32_t pixel = 0; pixel < RT_W * RT_H; pixel++) {
        const size_t byte_offset = (size_t)pixel * 4U;
        const bool in_first = first_mask[byte_offset + 3] != 0;
        if (in_first == (second_mask[byte_offset + 3] != 0)) {
            continue;
        }
        const uint8_t *expected = in_first ? first : second;
        for (size_t c = 0; c < 3; c++) {
            TEST_ASSERT_UINT8_WITHIN(1, expected[c], frame[byte_offset + c]);
        }
        covered[in_first ? 0 : 1]++;
    }
    TEST_ASSERT_GREATER_THAN_UINT32(0, covered[0]);
    TEST_ASSERT_GREATER_THAN_UINT32(0, covered[1]);
}

typedef struct {
    nt_skinned_mesh_instance_t head;
    float param[4];
} param_instance_t;

/* A game layout (engine head + one vec4 at location 14) carries a per-instance value: two skinned
 * instances of one mesh in ONE draw blend to different colours by their own value. */
static void test_game_layout_values_reach_the_shader_per_instance(void) {
    const nt_deformation_binding_t binding = {.texture = s_palette, .x0 = 0, .y0 = 0, .x1 = 3, .y1 = 1, .alpha = 0.25F};
    nt_mesh_t mesh = make_mesh(k_bar);
    nt_material_t material = make_skinned_material(4.0F);
    nt_material_t coverage = make_skinned_material(3.0F); /* the masks: instance colour, no game value */
    const float w_top[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.0F, 0.45F, 0.0F, 1};
    const float w_bot[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.0F, -0.45F, 0.0F, 1};
    nt_skinned_mesh_instance_t mask_inst[2];
    fill_skin_inst_mat(&mask_inst[0], w_top, binding, 0xFFFFFFFFU);
    fill_skin_inst_mat(&mask_inst[1], w_bot, binding, 0xFFFFFFFFU);
    render_skinned_instances(mesh, coverage, s_palette, &mask_inst[0], 1, s_expected);
    render_skinned_instances(mesh, coverage, s_palette, &mask_inst[1], 1, s_second_mask);

    nt_vertex_layout_t desc = nt_skinned_mesh_instance_layout;
    desc.attrs[desc.attr_count++] = (nt_vertex_attr_t){.location = 14, .type = NT_VERTEX_FLOAT, .count = 4, .offset = offsetof(param_instance_t, param)};
    desc.stride = sizeof(param_instance_t);
    const nt_instance_layout_t layout = nt_gfx_make_instance_layout(&desc);
    param_instance_t instances[2] = {0};
    for (int i = 0; i < 2; i++) {
        const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, i == 0 ? 0.45F : -0.45F, 0, 1};
        fill_skin_inst_mat(&instances[i].head, world, binding, 0xFFFFFFFFU);
        instances[i].param[0] = (float)i;
    }
    nt_buffer_t buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = instances, .size = sizeof(instances)});
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    begin_target_pass();
    nt_mesh_renderer_draw_skinned(mesh, material, s_palette, layout, buffer, 0, 2);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, s_actual, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
    assert_two_instance_colors(s_expected, s_second_mask, s_actual, (const uint8_t[3]){255, 0, 0}, (const uint8_t[3]){0, 0, 255});
    nt_gfx_destroy_buffer(buffer);
}

static void test_skinned_instances_mix_zero_and_nonzero_alpha_in_one_draw(void) {
    nt_mesh_t mesh = make_mesh(k_bar);
    const nt_deformation_binding_t b_zero = {.texture = s_palette, .x0 = 0, .y0 = 0, .x1 = 3, .y1 = 1, .alpha = 0.0F};
    const nt_deformation_binding_t b_lerp = {.texture = s_palette, .x0 = 0, .y0 = 0, .x1 = 3, .y1 = 1, .alpha = 0.25F};
    test_vertex_t ref_zero_verts[VERTEX_COUNT];
    test_vertex_t ref_lerp_verts[VERTEX_COUNT];
    deform_vertices(b_zero, false, ref_zero_verts);
    deform_vertices(b_lerp, false, ref_lerp_verts);
    nt_mesh_t ref_zero_mesh = make_mesh(ref_zero_verts);
    nt_mesh_t ref_lerp_mesh = make_mesh(ref_lerp_verts);
    const float w_top[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.0F, 0.45F, 0.0F, 1};
    const float w_bot[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.0F, -0.45F, 0.0F, 1};
    nt_skinned_mesh_instance_t skin_inst[2];
    fill_skin_inst_mat(&skin_inst[0], w_top, b_zero, 0xFFFFFFFFU);
    fill_skin_inst_mat(&skin_inst[1], w_bot, b_lerp, 0xFFFFFFFFU);

    for (int mode = 0; mode < 3; ++mode) {
        nt_material_t skin_mat = make_skinned_material((float)mode);
        nt_material_t ref_mat = make_reference_material((float)mode);
        nt_entity_t ref_first = make_entity(ref_zero_mesh, ref_mat);
        nt_entity_t ref_second = make_entity(ref_lerp_mesh, ref_mat);
        nt_transform_comp_set_position(ref_first, 0.0F, 0.45F, 0.0F);
        nt_transform_comp_set_position(ref_second, 0.0F, -0.45F, 0.0F);
        nt_transform_comp_update();

        render_skinned_instances(mesh, skin_mat, s_palette, skin_inst, 2, s_actual);

        const nt_render_item_t ref_items[2] = {
            {.entity = ref_first.id, .batch_key = nt_mesh_renderer_batch_key(ref_mat, ref_zero_mesh)},
            {.entity = ref_second.id, .batch_key = nt_mesh_renderer_batch_key(ref_mat, ref_lerp_mesh)},
        };
        nt_gfx_end_frame();
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
        begin_target_pass();
        nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, ref_items, 2);
        nt_gfx_end_pass();
        nt_gfx_end_frame();
        const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, s_expected, FRAME_BYTES);
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
        TEST_ASSERT_TRUE(read);
        assert_cpu_gpu_frames_agree();
    }
}

int main(void) {
    /* One hidden window and GL context serve every test; setUp/tearDown reset only engine state. */
    if (!glfwInit()) {
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window = (nt_window_t){.max_dpr = 1.0F, .resizable = false, .width = RT_W, .height = RT_H};
    nt_window_init();
    UNITY_BEGIN();
    RUN_TEST(test_palette_frames_and_interpolation_match_cpu_reference);
    RUN_TEST(test_degenerate_normal_and_tangent_guards_are_finite_and_deterministic);
    RUN_TEST(test_mesh_instances_draw_their_own_colors);
    RUN_TEST(test_skinned_instances_draw_their_own_colors);
    RUN_TEST(test_skinned_instances_mix_zero_and_nonzero_alpha_in_one_draw);
    RUN_TEST(test_owned_instances_draw_from_their_offset);
    RUN_TEST(test_game_layout_values_reach_the_shader_per_instance);
    int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
