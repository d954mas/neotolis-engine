/* Real-GL integration gate for skeletal v1:
 *   - Sequential DEPTH24-only pass -> Color pass reading the exact same prepared
 *     bindings of one frame (both CPU skeletal_gpu with 1 palette upload and
 *     Baked skeletal_bank with 0 palette uploads), via direct draw_skinned.
 *   - Verifies both the offscreen DEPTH24 output (sampled to readable RGBA8)
 *     and the Color pass output match CPU-deformed reference pixels. */

#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "nt_vertex_locations.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal.h"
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
#define GATE_RIG_ID UINT64_C(0x5A17E123456789AB)

static const nt_skin_native_vertex_t k_bar[VERTEX_COUNT] = {
    {{-0.50F, -0.18F, 0.20F}, {0.0F, 0.0F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F}, {0, 1, 0, 0}, {255, 0, 0, 0}},
    {{0.50F, -0.18F, -0.15F}, {0.0F, 0.0F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F}, {0, 1, 0, 0}, {64, 191, 0, 0}},
    {{0.50F, 0.18F, 0.10F}, {0.0F, 0.0F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F}, {0, 1, 0, 0}, {64, 191, 0, 0}},
    {{-0.50F, 0.18F, -0.10F}, {0.0F, 0.0F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F}, {0, 1, 0, 0}, {255, 0, 0, 0}},
};

static const uint16_t k_parent[3] = {NT_SKELETAL_NO_PARENT, 0U, 1U};
static const uint16_t k_subtree_end[3] = {3U, 3U, 3U};
static const uint32_t k_joint_id[3] = {0x10U, 0x20U, 0x30U};
static const nt_skeletal_trs_t k_rest[3] = {
    {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.05F, 0.0F, -0.02F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.16F, 0.04F, 0.03F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
};
static const uint16_t k_remap[2] = {2U, 1U};
static const nt_skeletal_mat34_t k_ib[2] = {
    {.r = {{1.0F, 0.0F, 0.0F, -0.21F}, {0.0F, 1.0F, 0.0F, -0.04F}, {0.0F, 0.0F, 1.0F, -0.01F}}},
    {.r = {{1.0F, 0.0F, 0.0F, -0.05F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.02F}}},
};
static const uint16_t k_clip_q_joint[2] = {1U, 2U};
static const float k_clip_blocks[3 * 8] = {
    0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.10F, -0.12F, 0.18F, 0.97118484F, -0.14F, 0.16F, 0.22F, 0.95205042F, -0.12F, 0.14F, -0.16F, 0.96974223F, 0.18F, -0.10F, 0.24F, 0.94868330F,
};

static const char *const k_depth_fs_src = "precision mediump float;\n"
                                          "out vec4 frag_color;\n"
                                          "void main() { frag_color = vec4(1.0); }\n";

static const char *const k_raw_depth_vs_src = "precision highp float;\n"
                                              "layout(location = 0) in vec2 a_position;\n"
                                              "layout(location = 3) in vec2 a_uv;\n"
                                              "out vec2 v_uv;\n"
                                              "void main() { v_uv = a_uv; gl_Position = vec4(a_position, 0.0, 1.0); }\n";

static const char *const k_raw_depth_fs_src = "precision highp float;\n"
                                              "uniform highp sampler2D u_depth;\n"
                                              "in vec2 v_uv;\n"
                                              "out vec4 frag_color;\n"
                                              "void main() { float d = texture(u_depth, v_uv).r; frag_color = vec4(d, d, d, 1.0); }\n";

static nt_texture_t s_color_tex;
static nt_texture_t s_color_depth_tex;
static nt_render_target_t s_color_rt;
static nt_texture_t s_depth_only_tex;
static nt_render_target_t s_depth_only_rt;
static nt_shader_t s_skin_vs;
static nt_shader_t s_ref_vs;
static nt_shader_t s_fs;
static nt_shader_t s_depth_fs;
static nt_shader_t s_raw_vs;
static nt_shader_t s_raw_fs;
static nt_program_t s_skin_prog;
static nt_program_t s_ref_prog;
static nt_program_t s_skin_depth_prog;
static nt_program_t s_ref_depth_prog;
static nt_program_t s_raw_prog;
static nt_pipeline_t s_raw_pip;
static nt_buffer_t s_quad_vbo;
static nt_vertex_input_t s_quad_vi;
static nt_instance_layout_t s_skin_layout;
static nt_skeletal_gpu_t s_gpu;
static nt_skeletal_bank_t s_bank;
static uint8_t s_actual_color[FRAME_BYTES];
static uint8_t s_expect_color[FRAME_BYTES];
static uint8_t s_actual_depth[FRAME_BYTES];
static uint8_t s_expect_depth[FRAME_BYTES];
static bool s_initialized;

static void cpu_deform(const nt_skeletal_mat34_t b0[2], const nt_skeletal_mat34_t b1[2], float alpha, nt_skin_native_vertex_t out[VERTEX_COUNT]) {
    memcpy(out, k_bar, sizeof k_bar);
    for (uint32_t v = 0U; v < VERTEX_COUNT; ++v) {
        float m[3][4] = {{0}};
        for (uint8_t lane = 0U; lane < 4U; ++lane) {
            const float w = (float)k_bar[v].weights[lane] / 255.0F;
            const uint8_t j = k_bar[v].joints[lane];
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    const float e = (b0[j].r[r][c] * (1.0F - alpha)) + (b1[j].r[r][c] * alpha);
                    m[r][c] += w * e;
                }
            }
        }
        const float *p = k_bar[v].position;
        for (int r = 0; r < 3; ++r) {
            out[v].position[r] = (m[r][0] * p[0]) + (m[r][1] * p[1]) + (m[r][2] * p[2]) + m[r][3];
        }
        float n[3] = {0.0F, 0.0F, 0.0F};
        float t[3] = {0.0F, 0.0F, 0.0F};
        for (int r = 0; r < 3; ++r) {
            n[r] = (m[r][0] * k_bar[v].normal[0]) + (m[r][1] * k_bar[v].normal[1]) + (m[r][2] * k_bar[v].normal[2]);
            t[r] = (m[r][0] * k_bar[v].tangent[0]) + (m[r][1] * k_bar[v].tangent[1]) + (m[r][2] * k_bar[v].tangent[2]);
        }
        const float nl = sqrtf((n[0] * n[0]) + (n[1] * n[1]) + (n[2] * n[2]));
        for (int r = 0; r < 3; ++r) {
            out[v].normal[r] = n[r] / nl;
        }
        const float ndott = (out[v].normal[0] * t[0]) + (out[v].normal[1] * t[1]) + (out[v].normal[2] * t[2]);
        for (int r = 0; r < 3; ++r) {
            t[r] -= out[v].normal[r] * ndott;
        }
        const float tl = sqrtf((t[0] * t[0]) + (t[1] * t[1]) + (t[2] * t[2]));
        for (int r = 0; r < 3; ++r) {
            out[v].tangent[r] = t[r] / tl;
        }
        out[v].tangent[3] = k_bar[v].tangent[3];
    }
}

static uint8_t u8_diff(uint8_t a, uint8_t b) { return a > b ? (uint8_t)(a - b) : (uint8_t)(b - a); }

static void assert_images_match(const uint8_t actual[FRAME_BYTES], const uint8_t expect[FRAME_BYTES], uint8_t bg_r, uint8_t bg_a) {
    uint32_t covered = 0U;
    uint32_t bad = 0U;
    for (uint32_t i = 0U; i < (uint32_t)(RT_W * RT_H); ++i) {
        const size_t off = (size_t)i * 4U;
        const bool cov_a = actual[off] != bg_r || actual[off + 3U] != bg_a;
        const bool cov_e = expect[off] != bg_r || expect[off + 3U] != bg_a;
        if (!cov_a && !cov_e) {
            continue;
        }
        ++covered;
        if (u8_diff(actual[off], expect[off]) > 3U || u8_diff(actual[off + 1U], expect[off + 1U]) > 3U || u8_diff(actual[off + 2U], expect[off + 2U]) > 3U ||
            u8_diff(actual[off + 3U], expect[off + 3U]) > 3U) {
            ++bad;
        }
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(150U, covered);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32((covered / 50U) + 2U, bad);
}

static void blit_depth_to_color(nt_texture_t depth_tex, uint8_t out_rgba[FRAME_BYTES]) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_color_rt, .clear_color = {0.0F, 0.0F, 0.0F, 1.0F}, .clear_depth = 1.0F});
    nt_gfx_bind_pipeline(s_raw_pip);
    nt_gfx_bind_vertex_input(s_quad_vi);
    const nt_gfx_texture_binding_t bind = {.name = nt_hash32_str("u_depth"), .texture = depth_tex, .sampler = NT_SAMPLER_DEFAULT};
    nt_gfx_apply_texture_bindings(&bind, 1U);
    nt_gfx_draw(0U, 6U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_TRUE(nt_gfx_read_pixels(s_color_rt, 0, 0, RT_W, RT_H, out_rgba, FRAME_BYTES));
}

void setUp(void) {
    char *skin_src = NULL;
    char *ref_src = NULL;
    char *fs_src = NULL;
    nt_gfx_init(
        &NT_GFX_TEST_DESC(.max_shaders = 16, .max_programs = 12, .max_pipelines = 16, .max_buffers = 32, .max_textures = 16, .max_meshes = 16, .max_vertex_inputs = 64, .max_render_targets = 4));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 16});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 16});
    nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = 16});
    nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = 16});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 16});
    nt_material_init(&(nt_material_desc_t){.max_materials = 16});
    nt_mesh_renderer_init();
    s_skin_layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);
    s_initialized = true;

    TEST_ASSERT_TRUE(nt_skin_native_load_sources(&skin_src, &ref_src, &fs_src));
    s_skin_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = skin_src, .label = "gate_skin_vs"});
    s_ref_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = ref_src, .label = "gate_ref_vs"});
    s_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = fs_src, .label = "gate_fs"});
    s_depth_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_depth_fs_src, .label = "gate_depth_fs"});
    s_raw_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = k_raw_depth_vs_src, .label = "gate_raw_vs"});
    s_raw_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_raw_depth_fs_src, .label = "gate_raw_fs"});
    free(skin_src);
    free(ref_src);
    free(fs_src);

    s_skin_prog = nt_gfx_make_program(s_skin_vs, s_fs, "gate/skin");
    s_ref_prog = nt_gfx_make_program(s_ref_vs, s_fs, "gate/ref");
    s_skin_depth_prog = nt_gfx_make_program(s_skin_vs, s_depth_fs, "gate/skin_depth");
    s_ref_depth_prog = nt_gfx_make_program(s_ref_vs, s_depth_fs, "gate/ref_depth");
    s_raw_prog = nt_gfx_make_program(s_raw_vs, s_raw_fs, "gate/raw_depth");
    s_raw_pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_raw_prog, .depth_test = false, .depth_write = false, .depth_func = NT_DEPTH_ALWAYS});

    static const float qv[6 * 4] = {-1, -1, 0, 0, 1, -1, 1, 0, 1, 1, 1, 1, -1, -1, 0, 0, 1, 1, 1, 1, -1, 1, 0, 1};
    s_quad_vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .size = (uint32_t)sizeof qv, .data = qv});
    s_quad_vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){
        .layout = {.stride = sizeof(float) * 4U,
                   .attr_count = 2U,
                   .attrs = {{.location = NT_LOC_POSITION, .type = NT_VERTEX_FLOAT, .count = 2U, .offset = 0U}, {.location = NT_LOC_UV0, .type = NT_VERTEX_FLOAT, .count = 2U, .offset = 8U}}},
        .vertex_buffer = s_quad_vbo,
    });

    s_color_tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_RGBA8});
    s_color_depth_tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24});
    s_color_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = s_color_tex, .depth = s_color_depth_tex, .label = "gate_color_rt"});
    s_depth_only_tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24});
    s_depth_only_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = s_depth_only_tex, .label = "gate_depth_rt"});
    TEST_ASSERT_TRUE(nt_gfx_render_target_valid(s_color_rt));
    TEST_ASSERT_TRUE(nt_gfx_render_target_valid(s_depth_only_rt));
    nt_gfx_end_frame();
}

void tearDown(void) {
    if (!s_initialized) {
        return;
    }
    nt_skeletal_bank_shutdown(&s_bank);
    nt_skeletal_gpu_shutdown(&s_gpu);
    nt_mesh_renderer_shutdown();
    nt_material_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_resource_shutdown();
    nt_gfx_destroy_render_target(s_depth_only_rt);
    nt_gfx_destroy_texture(s_depth_only_tex);
    nt_gfx_destroy_render_target(s_color_rt);
    nt_gfx_destroy_texture(s_color_depth_tex);
    nt_gfx_destroy_texture(s_color_tex);
    nt_gfx_destroy_vertex_input(s_quad_vi);
    nt_gfx_destroy_buffer(s_quad_vbo);
    nt_gfx_destroy_program(s_raw_prog);
    nt_gfx_destroy_program(s_ref_depth_prog);
    nt_gfx_destroy_program(s_skin_depth_prog);
    nt_gfx_destroy_program(s_ref_prog);
    nt_gfx_destroy_program(s_skin_prog);
    nt_gfx_destroy_shader(s_raw_fs);
    nt_gfx_destroy_shader(s_raw_vs);
    nt_gfx_destroy_shader(s_depth_fs);
    nt_gfx_destroy_shader(s_fs);
    nt_gfx_destroy_shader(s_ref_vs);
    nt_gfx_destroy_shader(s_skin_vs);
    s_skin_layout = (nt_instance_layout_t){0};
    s_depth_only_rt = (nt_render_target_t){0};
    s_depth_only_tex = (nt_texture_t){0};
    s_color_rt = (nt_render_target_t){0};
    s_color_depth_tex = (nt_texture_t){0};
    s_color_tex = (nt_texture_t){0};
    s_quad_vi = (nt_vertex_input_t){0};
    s_quad_vbo = (nt_buffer_t){0};
    s_raw_pip = (nt_pipeline_t){0};
    s_raw_prog = (nt_program_t){0};
    s_ref_depth_prog = (nt_program_t){0};
    s_skin_depth_prog = (nt_program_t){0};
    s_ref_prog = (nt_program_t){0};
    s_skin_prog = (nt_program_t){0};
    s_raw_fs = (nt_shader_t){0};
    s_raw_vs = (nt_shader_t){0};
    s_depth_fs = (nt_shader_t){0};
    s_fs = (nt_shader_t){0};
    s_ref_vs = (nt_shader_t){0};
    s_skin_vs = (nt_shader_t){0};
    nt_gfx_shutdown();
    nt_hash_shutdown();
    s_initialized = false;
}

static void run_sequential_depth_and_color_passes(bool use_baked) {
    const nt_skeletal_skeleton_t skel = {.rig_compat_id = {GATE_RIG_ID}, .parent = k_parent, .subtree_end = k_subtree_end, .joint_id = k_joint_id, .rest = k_rest, .joint_count = 3U};
    const nt_skin_binding_t bind = {.rig_compat_id = {GATE_RIG_ID}, .remap = k_remap, .inverse_bind = k_ib, .palette_count = 2U};
    const nt_skeletal_clip_t clip = {
        .rig_compat_id = {GATE_RIG_ID}, .duration = 1.0, .base = k_rest, .blocks = k_clip_blocks, .q_joint = k_clip_q_joint, .sample_count = 3U, .joint_count = 3U, .n_q = 2U};

    static const float k_probe_pos[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    const nt_mesh_t skinned_mesh = nt_skin_native_make_mesh(k_bar);
    const nt_material_t skin_depth_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_skin_depth_prog, .depth_test = true, .depth_write = true});
    const nt_material_t skin_color_mat =
        nt_material_create(&(nt_material_create_desc_t){.program = s_skin_prog, .params = k_probe_pos, .params_size = (uint16_t)sizeof k_probe_pos, .depth_test = true, .depth_write = true});
    const nt_material_t ref_depth_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_ref_depth_prog, .depth_test = true, .depth_write = true});
    const nt_material_t ref_color_mat =
        nt_material_create(&(nt_material_create_desc_t){.program = s_ref_prog, .params = k_probe_pos, .params_size = (uint16_t)sizeof k_probe_pos, .depth_test = true, .depth_write = true});

    nt_skeletal_mat34_t expected_p0[2];
    nt_skeletal_mat34_t expected_p1[2];
    float expected_alpha = 0.0F;
    const double t = 0.25;

    if (!use_baked) {
        nt_skeletal_gpu_init(&s_gpu, &(nt_skeletal_gpu_desc_t){.width = 64, .height = 2});
    } else {
        const nt_skeletal_clip_t *clips[1] = {&clip};
        nt_skeletal_bank_bake(&s_bank, &(nt_skeletal_bank_desc_t){
                                           .skeleton = &skel,
                                           .binding = &bind,
                                           .clips = clips,
                                           .clip_count = 1U,
                                           .format = NT_TEXTURE_FORMAT_RGBA16F,
                                           .width = 64U,
                                           .fp16_tolerance = 0.005F,
                                       });
        TEST_ASSERT_TRUE(nt_gfx_texture_ready(s_bank.texture));
    }

    /* Frame A: prepare bindings ONCE, then run sequential Pass 1 (DEPTH24-only) and Pass 2 (Color). */
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const uint32_t tex_sub_before = g_nt_gfx.counters.gl[NT_GFX_GL_glTexSubImage2D];
    nt_deformation_binding_t binding = {0};
    if (!use_baked) {
        nt_skeletal_trs_t local[3];
        nt_skeletal_mat34_t model[3];
        nt_skeletal_sample(&clip, t, local);
        nt_skeletal_fk(&skel, local, model, 0U, 3U);
        nt_skeletal_gpu_begin_frame(&s_gpu);
        nt_skeletal_mat34_t *pal = nt_skeletal_gpu_reserve(&s_gpu, 2U, &binding);
        nt_skin_palette_build(&bind, model, 3U, pal, 2U);
        memcpy(expected_p0, pal, sizeof expected_p0);
        memcpy(expected_p1, pal, sizeof expected_p1);
        expected_alpha = 0.0F;
        nt_skeletal_gpu_flush(&s_gpu);
    } else {
        nt_skeletal_trs_t l0[3];
        nt_skeletal_trs_t l1[3];
        nt_skeletal_mat34_t m0[3];
        nt_skeletal_mat34_t m1[3];
        nt_skeletal_sample(&clip, 0.0, l0);
        nt_skeletal_fk(&skel, l0, m0, 0U, 3U);
        nt_skin_palette_build(&bind, m0, 3U, expected_p0, 2U);
        nt_skeletal_sample(&clip, 0.5, l1);
        nt_skeletal_fk(&skel, l1, m1, 0U, 3U);
        nt_skin_palette_build(&bind, m1, 3U, expected_p1, 2U);
        expected_alpha = 0.5F;
        binding = nt_skeletal_bank_lookup(&s_bank, 0U, t);
    }

    uint32_t inst_off = 0U;
    nt_skinned_mesh_instance_t *inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, (uint32_t)sizeof(*inst), 4U, &inst_off);
    static const float k_id_world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    nt_mesh_instance_world_rows(inst->world_rows, k_id_world);
    inst->skin_origins[0] = binding.x0;
    inst->skin_origins[1] = binding.y0;
    inst->skin_origins[2] = binding.x1;
    inst->skin_origins[3] = binding.y1;
    inst->skin_alpha = binding.alpha;
    inst->color = 0xFFFFFFFFU;
    const nt_buffer_t frame_vb = nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX);

    /* Pass 1: DEPTH24-only offscreen target. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_depth_only_rt, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_depth_mat, binding.texture, s_skin_layout, frame_vb, inst_off, 1U);
    nt_gfx_end_pass();

    /* Pass 2: Color target reusing the EXACT SAME prepared binding and instance slice (zero extra uploads). */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_color_rt, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_color_mat, binding.texture, s_skin_layout, frame_vb, inst_off, 1U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    const uint32_t tex_sub_delta = g_nt_gfx.counters.gl[NT_GFX_GL_glTexSubImage2D] - tex_sub_before;
    TEST_ASSERT_EQUAL_UINT32(use_baked ? 0U : 1U, tex_sub_delta);

    TEST_ASSERT_TRUE(nt_gfx_read_pixels(s_color_rt, 0, 0, RT_W, RT_H, s_actual_color, FRAME_BYTES));
    blit_depth_to_color(s_depth_only_tex, s_actual_depth);

    /* Reference passes with CPU-deformed mesh into the exact same depth and color targets. */
    nt_skin_native_vertex_t ref_verts[VERTEX_COUNT];
    cpu_deform(expected_p0, expected_p1, expected_alpha, ref_verts);
    const nt_mesh_t ref_mesh = nt_skin_native_make_mesh(ref_verts);
    const nt_entity_t er = nt_entity_create();
    nt_transform_comp_add(er);
    nt_mesh_comp_add(er);
    nt_material_comp_add(er);
    nt_drawable_comp_add(er);
    nt_transform_comp_set_position(er, 0.0F, 0.0F, 0.0F);
    nt_drawable_comp_set_color(er, 0xFFFFFFFFU);
    *nt_mesh_comp_handle(er) = ref_mesh;
    nt_transform_comp_update();

    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    *nt_material_comp_handle(er) = ref_depth_mat;
    const nt_render_item_t ref_depth_item = {.entity = er.id, .batch_key = nt_mesh_renderer_batch_key(ref_depth_mat, ref_mesh)};
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_depth_only_rt, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &ref_depth_item, 1U);
    nt_gfx_end_pass();

    *nt_material_comp_handle(er) = ref_color_mat;
    const nt_render_item_t ref_color_item = {.entity = er.id, .batch_key = nt_mesh_renderer_batch_key(ref_color_mat, ref_mesh)};
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_color_rt, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &ref_color_item, 1U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    TEST_ASSERT_TRUE(nt_gfx_read_pixels(s_color_rt, 0, 0, RT_W, RT_H, s_expect_color, FRAME_BYTES));
    blit_depth_to_color(s_depth_only_tex, s_expect_depth);

    assert_images_match(s_actual_color, s_expect_color, 0U, 0U);
    assert_images_match(s_actual_depth, s_expect_depth, 255U, 255U);

    nt_gfx_destroy_mesh(ref_mesh);
    nt_gfx_destroy_mesh(skinned_mesh);
}

static void test_cpu_sequential_depth_and_color_passes_share_one_upload(void) { run_sequential_depth_and_color_passes(false); }

static void test_baked_sequential_depth_and_color_passes_share_bank_binding(void) { run_sequential_depth_and_color_passes(true); }

int main(void) {
    if (!glfwInit()) {
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window = (nt_window_t){.max_dpr = 1.0F, .resizable = false, .width = RT_W, .height = RT_H};
    nt_window_init();
    UNITY_BEGIN();
    RUN_TEST(test_cpu_sequential_depth_and_color_passes_share_one_upload);
    RUN_TEST(test_baked_sequential_depth_and_color_passes_share_bank_binding);
    const int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
