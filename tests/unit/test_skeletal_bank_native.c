/* Real-GL proof for nt_skeletal_bank (RGBA32F and RGBA16F) rendered through skin.glsl. */

#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "nt_pack_format.h"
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
#define BANK_RIG_ID UINT64_C(0x13572468ACE0BDF1)

typedef nt_skin_native_vertex_t test_vertex_t;

/* Non-planar 3D quad (non-zero Z and tangent.z) so every row/column of every palette entry affects output pixels. */
static const test_vertex_t k_bar[VERTEX_COUNT] = {
    {{-0.50F, -0.16F, 0.12F}, {0.36F, 0.48F, 0.8F}, {-0.48F, -0.64F, 0.6F, 1.0F}, {0, 1, 0, 0}, {255, 0, 0, 0}},
    {{0.50F, -0.16F, -0.10F}, {0.36F, 0.48F, 0.8F}, {-0.48F, -0.64F, 0.6F, 1.0F}, {0, 1, 0, 0}, {64, 191, 0, 0}},
    {{0.50F, 0.16F, 0.08F}, {0.36F, 0.48F, 0.8F}, {-0.48F, -0.64F, 0.6F, 1.0F}, {0, 1, 0, 0}, {64, 191, 0, 0}},
    {{-0.50F, 0.16F, -0.06F}, {0.36F, 0.48F, 0.8F}, {-0.48F, -0.64F, 0.6F, 1.0F}, {0, 1, 0, 0}, {255, 0, 0, 0}},
};

/* 3-joint rig (helper root 0 + skinned joints 1, 2) with swapped remap {2, 1} and non-identity 3D inverse binds. */
static const uint16_t k_parent[3] = {NT_SKELETAL_NO_PARENT, 0U, 1U};
static const uint16_t k_subtree_end[3] = {3U, 3U, 3U};
static const uint32_t k_joint_id[3] = {0x100U, 0x111U, 0x222U};
static const nt_skeletal_trs_t k_rest[3] = {
    {.t = {0.02F, -0.02F, 0.04F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.05F, 0.0F, -0.03F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.18F, 0.03F, 0.05F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
};
static const uint16_t k_remap[2] = {2U, 1U};
static const nt_skeletal_mat34_t k_ib[2] = {
    {.r = {{1.0F, 0.0F, 0.0F, -0.25F}, {0.0F, 1.0F, 0.0F, -0.01F}, {0.0F, 0.0F, 1.0F, -0.06F}}},
    {.r = {{1.0F, 0.0F, 0.0F, -0.07F}, {0.0F, 1.0F, 0.0F, 0.02F}, {0.0F, 0.0F, 1.0F, -0.01F}}},
};

/* 4 samples over 1.0 s -> at width=12 (fpr=2), frame 1 ends row 0 and frame 2 starts row 1; both joints rotate off-Z. */
static const uint16_t k_clip_t_joint[1] = {1U};
static const uint16_t k_clip_q_joint[2] = {1U, 2U};
static const float k_clip_blocks[4 * 11] = {
    -0.06F, -0.04F, 0.03F,  0.0F,         0.0F,         0.0F,         1.0F,        0.0F,         0.0F,         0.0F,        1.0F,
    -0.01F, 0.04F,  -0.05F, 0.08715574F,  -0.13052619F, 0.04361939F,  0.98664283F, 0.17364818F,  0.08715574F,  0.13052619F, 0.97222170F,
    0.05F,  0.07F,  0.06F,  -0.13052619F, 0.08715574F,  -0.17364818F, 0.97222170F, -0.13052619F, 0.21643961F,  0.25881904F, 0.93227114F,
    0.09F,  -0.02F, -0.04F, 0.17364818F,  0.13052619F,  0.08715574F,  0.97222170F, 0.25881904F,  -0.17364818F, 0.34202014F, 0.88649956F,
};

static const nt_skeletal_trs_t k_static_base[3] = {
    {.t = {0.02F, -0.02F, 0.04F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.04F, -0.05F, 0.06F}, .q = {0.08715574F, 0.0F, -0.17364818F, 0.98094352F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.18F, 0.03F, -0.04F}, .q = {0.0F, 0.17364818F, 0.25881904F, 0.95018894F}, .s = {1.0F, 1.0F, 1.0F}},
};

static nt_render_target_t s_target;
static nt_shader_t s_skin_vs;
static nt_shader_t s_ref_vs;
static nt_shader_t s_fs;
static nt_shader_t s_surf_fs;
static nt_shader_t s_surf_ref_fs;
static nt_program_t s_skin_program;
static nt_program_t s_ref_program;
static nt_program_t s_surf_skin_program;
static nt_program_t s_surf_ref_program;
static nt_texture_t s_surf_tex;
static nt_instance_layout_t s_skin_layout;
static nt_skeletal_bank_t s_bank;
static nt_skeletal_bank_t s_bank_b;
static nt_skeletal_gpu_t s_gpu;
static uint8_t s_actual[FRAME_BYTES];
static uint8_t s_expected[FRAME_BYTES];
static bool s_initialized;

typedef struct {
    float x;
    float y;
    float scale;
    nt_deformation_binding_t binding;
} skinned_draw_entry_t;

static void fill_skinned_instance(nt_skinned_mesh_instance_t *dst, float x, float y, float scale, const nt_deformation_binding_t *b) {
    const float world[16] = {
        scale, 0.0F, 0.0F, 0.0F, 0.0F, scale, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, x, y, 0.0F, 1.0F,
    };
    nt_mesh_instance_world_rows(dst->world_rows, world);
    dst->skin_origins[0] = b->x0;
    dst->skin_origins[1] = b->y0;
    dst->skin_origins[2] = b->x1;
    dst->skin_origins[3] = b->y1;
    dst->skin_alpha = b->alpha;
    dst->color = 0xFFFFFFFFU;
}

static void render_skinned_entries_in_current_frame(nt_mesh_t mesh, nt_material_t material, const skinned_draw_entry_t *entries, uint32_t count, uint8_t out[FRAME_BYTES], uint32_t *out_draws) {
    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    uint32_t i = 0U;
    while (i < count) {
        const nt_texture_t tex = entries[i].binding.texture;
        uint32_t run = 1U;
        while (i + run < count && entries[i + run].binding.texture.id == tex.id) {
            run++;
        }
        uint32_t offset = 0U;
        nt_skinned_mesh_instance_t *inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, run * (uint32_t)sizeof(nt_skinned_mesh_instance_t), 4U, &offset);
        for (uint32_t k = 0U; k < run; ++k) {
            fill_skinned_instance(&inst[k], entries[i + k].x, entries[i + k].y, entries[i + k].scale, &entries[i + k].binding);
        }
        nt_mesh_renderer_draw_skinned(mesh, material, tex, s_skin_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), offset, run);
        i += run;
    }
    nt_gfx_end_pass();
    if (out_draws != NULL) {
        *out_draws = nt_gfx_draw_calls(&g_nt_gfx.counters) - draws_before;
    }
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
}

static void render_skinned_entries(nt_mesh_t mesh, nt_material_t material, const skinned_draw_entry_t *entries, uint32_t count, uint8_t out[FRAME_BYTES], uint32_t *out_draws) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    render_skinned_entries_in_current_frame(mesh, material, entries, count, out, out_draws);
}

static float dot3(const float a[3], const float b[3]) { return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]); }

static void normalize3(float v[3]) {
    const float inv = 1.0F / sqrtf(dot3(v, v));
    for (int i = 0; i < 3; ++i) {
        v[i] *= inv;
    }
}

static void cpu_palette_at(const nt_skeletal_skeleton_t *skel, const nt_skin_binding_t *bind, const nt_skeletal_clip_t *clip, double time, nt_skeletal_mat34_t out[2]) {
    nt_skeletal_trs_t local[3];
    nt_skeletal_mat34_t model[3];
    nt_skeletal_sample(clip, time, local);
    nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);
    nt_skin_palette_build(bind, model, skel->joint_count, out, bind->palette_count);
}

static void cpu_deform_pair(const nt_skeletal_mat34_t b0[2], const nt_skeletal_mat34_t b1[2], float alpha, test_vertex_t out[VERTEX_COUNT]) {
    memcpy(out, k_bar, sizeof(k_bar));
    for (uint32_t v = 0U; v < VERTEX_COUNT; ++v) {
        float m[3][4] = {{0}};
        for (uint8_t lane = 0U; lane < 4U; ++lane) {
            const float w = (float)k_bar[v].weights[lane] / 255.0F;
            const uint8_t j = k_bar[v].joints[lane];
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    const float entry = (b0[j].r[r][c] * (1.0F - alpha)) + (b1[j].r[r][c] * alpha);
                    m[r][c] += w * entry;
                }
            }
        }
        const float *p = k_bar[v].position;
        for (int r = 0; r < 3; ++r) {
            out[v].position[r] = (m[r][0] * p[0]) + (m[r][1] * p[1]) + (m[r][2] * p[2]) + m[r][3];
            out[v].normal[r] = (m[r][0] * k_bar[v].normal[0]) + (m[r][1] * k_bar[v].normal[1]) + (m[r][2] * k_bar[v].normal[2]);
            out[v].tangent[r] = (m[r][0] * k_bar[v].tangent[0]) + (m[r][1] * k_bar[v].tangent[1]) + (m[r][2] * k_bar[v].tangent[2]);
        }
        normalize3(out[v].normal);
        const float proj = dot3(out[v].normal, out[v].tangent);
        for (int axis = 0; axis < 3; ++axis) {
            out[v].tangent[axis] -= out[v].normal[axis] * proj;
        }
        normalize3(out[v].tangent);
    }
}

static void render_static_single(nt_entity_t entity, nt_material_t material, nt_mesh_t mesh, uint8_t out[FRAME_BYTES]) {
    const nt_render_item_t item = {.entity = entity.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
}

static uint8_t channel_delta(uint8_t a, uint8_t b) { return a > b ? (uint8_t)(a - b) : (uint8_t)(b - a); }

static void assert_frames_agree(const uint8_t actual[FRAME_BYTES], const uint8_t expected[FRAME_BYTES]) {
    uint32_t covered = 0U;
    uint32_t mismatched = 0U;
    for (uint32_t px = 0U; px < RT_W * RT_H; ++px) {
        const size_t off = (size_t)px * 4U;
        if (actual[off + 3U] == 0U && expected[off + 3U] == 0U) {
            continue;
        }
        covered++;
        if (channel_delta(actual[off + 0U], expected[off + 0U]) > 2U || channel_delta(actual[off + 1U], expected[off + 1U]) > 2U || channel_delta(actual[off + 2U], expected[off + 2U]) > 2U ||
            channel_delta(actual[off + 3U], expected[off + 3U]) > 2U) {
            mismatched++;
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT32_MESSAGE(0U, covered, "bank render produced no covered pixels");
    TEST_ASSERT_LESS_OR_EQUAL_UINT32_MESSAGE(covered / 200U, mismatched, "GPU bank skinning differs from CPU reference");
}

static nt_entity_t make_entity(nt_mesh_t mesh, nt_material_t material) {
    const nt_entity_t e = nt_entity_create();
    TEST_ASSERT_TRUE(nt_transform_comp_add(e));
    TEST_ASSERT_TRUE(nt_mesh_comp_add(e));
    TEST_ASSERT_TRUE(nt_material_comp_add(e));
    TEST_ASSERT_TRUE(nt_drawable_comp_add(e));
    *nt_mesh_comp_handle(e) = mesh;
    *nt_material_comp_handle(e) = material;
    nt_drawable_comp_set_color(e, 0xFFFFFFFFU);
    nt_transform_comp_update();
    return e;
}

void setUp(void) {
    char *skin_source = NULL;
    char *ref_source = NULL;
    char *frag_source = NULL;
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 8, .max_pipelines = 8, .max_buffers = 32, .max_textures = 16, .max_meshes = 16, .max_vertex_inputs = 64, .max_render_targets = 4));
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

    TEST_ASSERT_TRUE_MESSAGE(nt_skin_native_load_sources(&skin_source, &ref_source, &frag_source), "failed to load native skeletal bank shader fixtures");

    s_skin_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = skin_source, .label = "bank_skin_vs"});
    s_ref_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = ref_source, .label = "bank_ref_vs"});
    s_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = frag_source, .label = "bank_fs"});
    s_skin_program = nt_gfx_make_program(s_skin_vs, s_fs, NULL);
    s_ref_program = nt_gfx_make_program(s_ref_vs, s_fs, NULL);
    free(skin_source);
    free(ref_source);
    free(frag_source);
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, s_skin_program.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, s_ref_program.id);

    s_target = nt_gfx_make_render_target(&(nt_render_target_desc_t){
        .color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_RGBA8}),
        .depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24}),
        .label = "bank_native_target",
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, s_target.id);
}

void tearDown(void) {
    if (!s_initialized) {
        return;
    }
    nt_skeletal_bank_shutdown(&s_bank_b);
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
    s_skin_layout = (nt_instance_layout_t){0};
    if (s_surf_tex.id != 0U) {
        nt_gfx_destroy_texture(s_surf_tex);
    }
    if (s_target.id != 0U) {
        nt_gfx_destroy_render_target(s_target);
    }
    if (s_surf_ref_program.id != 0U) {
        nt_gfx_destroy_program(s_surf_ref_program);
    }
    if (s_surf_skin_program.id != 0U) {
        nt_gfx_destroy_program(s_surf_skin_program);
    }
    nt_gfx_destroy_program(s_ref_program);
    nt_gfx_destroy_program(s_skin_program);
    if (s_surf_ref_fs.id != 0U) {
        nt_gfx_destroy_shader(s_surf_ref_fs);
    }
    if (s_surf_fs.id != 0U) {
        nt_gfx_destroy_shader(s_surf_fs);
    }
    nt_gfx_destroy_shader(s_fs);
    nt_gfx_destroy_shader(s_ref_vs);
    nt_gfx_destroy_shader(s_skin_vs);
    s_surf_tex = (nt_texture_t){0};
    s_target = (nt_render_target_t){0};
    s_surf_ref_program = (nt_program_t){0};
    s_surf_skin_program = (nt_program_t){0};
    s_ref_program = (nt_program_t){0};
    s_skin_program = (nt_program_t){0};
    s_surf_ref_fs = (nt_shader_t){0};
    s_surf_fs = (nt_shader_t){0};
    s_fs = (nt_shader_t){0};
    s_ref_vs = (nt_shader_t){0};
    s_skin_vs = (nt_shader_t){0};
    nt_gfx_shutdown();
    nt_hash_shutdown();
    s_initialized = false;
}

static void compare_all_probes(nt_deformation_binding_t binding, nt_mesh_t skinned_mesh, nt_entity_t e_ref, nt_mesh_t ref_mesh, const nt_material_t skin_mats[3], const nt_material_t ref_mats[3]) {
    const skinned_draw_entry_t entry = {.x = 0.0F, .y = 0.0F, .scale = 1.0F, .binding = binding};
    /* Probe modes 0 (position), 1 (normal), 2 (tangent) verify all 3 matrix rows and linear basis. */
    for (uint32_t mode = 0U; mode < 3U; ++mode) {
        *nt_material_comp_handle(e_ref) = ref_mats[mode];
        render_skinned_entries(skinned_mesh, skin_mats[mode], &entry, 1U, s_actual, NULL);
        render_static_single(e_ref, ref_mats[mode], ref_mesh, s_expected);
        assert_frames_agree(s_actual, s_expected);
    }
}

static void verify_bank_format_on_gpu(nt_texture_format_t format) {
    const nt_skeletal_skeleton_t skel = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .parent = k_parent,
        .subtree_end = k_subtree_end,
        .joint_id = k_joint_id,
        .rest = k_rest,
        .joint_count = 3U,
    };
    const nt_skin_binding_t bind = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .remap = k_remap,
        .inverse_bind = k_ib,
        .palette_count = 2U,
    };
    const nt_skeletal_clip_t c0 = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .duration = 1.0,
        .base = k_rest,
        .blocks = k_clip_blocks,
        .t_joint = k_clip_t_joint,
        .q_joint = k_clip_q_joint,
        .sample_count = 4U,
        .joint_count = 3U,
        .n_t = 1U,
        .n_q = 2U,
    };
    const nt_skeletal_clip_t c1 = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .duration = 0.0,
        .base = k_static_base,
        .sample_count = 1U,
        .joint_count = 3U,
    };
    const nt_skeletal_clip_t *clips[2] = {&c0, &c1};
    const nt_skeletal_bank_desc_t desc = {
        .skeleton = &skel,
        .binding = &bind,
        .clips = clips,
        .clip_count = 2U,
        .format = format,
        .width = 12U, /* fpr = 2 -> frames 1 and 2 cross row 0 -> row 1 */
        .fp16_tolerance = 0.002F,
    };

    nt_skeletal_bank_bake(&s_bank, &desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(s_bank.texture));

    const nt_mesh_t skinned_mesh = nt_skin_native_make_mesh(k_bar);
    nt_material_t skin_mats[3];
    nt_material_t ref_mats[3];
    for (uint32_t mode = 0U; mode < 3U; ++mode) {
        const float params[4] = {(float)mode, 0.0F, 0.0F, 0.0F};
        skin_mats[mode] = nt_material_create(&(nt_material_create_desc_t){.program = s_skin_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});
        ref_mats[mode] = nt_material_create(&(nt_material_create_desc_t){.program = s_ref_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});
    }

    /* 1. Row-crossing midpoint (t = 0.5 s -> frame 1 at row 0, frame 2 at row 1, alpha = 0.5) across position, normal, tangent. */
    const nt_deformation_binding_t b_mid = nt_skeletal_bank_lookup(&s_bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT16(0U, b_mid.y0);
    TEST_ASSERT_EQUAL_UINT16(1U, b_mid.y1);

    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    cpu_palette_at(&skel, &bind, &c0, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &c0, 2.0 / 3.0, p2);
    test_vertex_t ref_verts[VERTEX_COUNT];
    cpu_deform_pair(p1, p2, 0.5F, ref_verts);
    const nt_mesh_t ref_mesh_mid = nt_skin_native_make_mesh(ref_verts);
    const nt_entity_t e_ref_mid = make_entity(ref_mesh_mid, ref_mats[0]);
    compare_all_probes(b_mid, skinned_mesh, e_ref_mid, ref_mesh_mid, skin_mats, ref_mats);

    /* 2. Static clip (sample_count == 1) on row 2 across all 3 probes. */
    const nt_deformation_binding_t b_st = nt_skeletal_bank_lookup(&s_bank, 1U, 0.0);
    TEST_ASSERT_EQUAL_UINT16(2U, b_st.y0);

    nt_skeletal_mat34_t p_st[2];
    cpu_palette_at(&skel, &bind, &c1, 0.0, p_st);
    cpu_deform_pair(p_st, p_st, 0.0F, ref_verts);
    const nt_mesh_t ref_mesh_st = nt_skin_native_make_mesh(ref_verts);
    const nt_entity_t e_ref_st = make_entity(ref_mesh_st, ref_mats[0]);
    compare_all_probes(b_st, skinned_mesh, e_ref_st, ref_mesh_st, skin_mats, ref_mats);

    /* 3. Rebake with swapped clip order {c1, c0} replaces texture and shifts c0 to first_frame = 1; verify against explicit CPU refs. */
    const nt_texture_t before_tex = s_bank.texture;
    const nt_skeletal_clip_t *swapped[2] = {&c1, &c0};
    nt_skeletal_bank_desc_t desc_swapped = desc;
    desc_swapped.clips = swapped;
    nt_skeletal_bank_bake(&s_bank, &desc_swapped);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(s_bank.texture));
    TEST_ASSERT_NOT_EQUAL_UINT32(before_tex.id, s_bank.texture.id);
    compare_all_probes(nt_skeletal_bank_lookup(&s_bank, 0U, 0.0), skinned_mesh, e_ref_st, ref_mesh_st, skin_mats, ref_mats);
    compare_all_probes(nt_skeletal_bank_lookup(&s_bank, 1U, 0.5), skinned_mesh, e_ref_mid, ref_mesh_mid, skin_mats, ref_mats);

    nt_skeletal_bank_shutdown(&s_bank);
}

static void test_bank_rgba32f_row_crossing_and_static_and_rebake_match_cpu(void) { verify_bank_format_on_gpu(NT_TEXTURE_FORMAT_RGBA32F); }

static void test_bank_rgba16f_row_crossing_and_static_and_rebake_match_cpu(void) { verify_bank_format_on_gpu(NT_TEXTURE_FORMAT_RGBA16F); }

static nt_skeletal_skeleton_t make_test_skel(void) {
    return (nt_skeletal_skeleton_t){
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .parent = k_parent,
        .subtree_end = k_subtree_end,
        .joint_id = k_joint_id,
        .rest = k_rest,
        .joint_count = 3U,
    };
}

static nt_skin_binding_t make_test_bind(void) {
    return (nt_skin_binding_t){
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .remap = k_remap,
        .inverse_bind = k_ib,
        .palette_count = 2U,
    };
}

static nt_skeletal_clip_t make_test_clip_dyn(void) {
    return (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .duration = 1.0,
        .base = k_rest,
        .blocks = k_clip_blocks,
        .t_joint = k_clip_t_joint,
        .q_joint = k_clip_q_joint,
        .sample_count = 4U,
        .joint_count = 3U,
        .n_t = 1U,
        .n_q = 2U,
    };
}

static nt_skeletal_clip_t make_test_clip_static(void) {
    return (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = BANK_RIG_ID},
        .duration = 0.0,
        .base = k_static_base,
        .sample_count = 1U,
        .joint_count = 3U,
    };
}

static nt_entity_t make_entity_at(nt_mesh_t mesh, nt_material_t material, float x, float y, float scale) {
    const nt_entity_t e = make_entity(mesh, material);
    nt_transform_comp_set_position(e, x, y, 0.0F);
    nt_transform_comp_set_scale(e, scale, scale, 1.0F);
    nt_transform_comp_update();
    return e;
}

static void render_static_list(const nt_render_item_t *items, uint32_t count, uint8_t out[FRAME_BYTES]) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, count);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(read);
}

/* Proves A/B/A deformation-texture calls on one material reapply both u_skin_matrices and material u_surface. */
static void test_bank_native_aba_split_and_sampler_reapply(void) {
    static const char k_surf_frag[] = "precision highp float;\n"
                                      "in vec3 v_position_probe;\n"
                                      "uniform sampler2D u_surface;\n"
                                      "out vec4 frag_color;\n"
                                      "void main() {\n"
                                      "    vec3 surf = texelFetch(u_surface, ivec2(0, 0), 0).rgb;\n"
                                      "    frag_color = vec4(v_position_probe * surf, 1.0);\n"
                                      "}\n";
    /* Independent constant surface color so a broken u_surface bind on the skinned path cannot hide behind a matching broken ref. */
    static const char k_surf_ref_frag[] = "precision highp float;\n"
                                          "in vec3 v_position_probe;\n"
                                          "out vec4 frag_color;\n"
                                          "void main() {\n"
                                          "    const vec3 surf = vec3(180.0 / 255.0, 120.0 / 255.0, 220.0 / 255.0);\n"
                                          "    frag_color = vec4(v_position_probe * surf, 1.0);\n"
                                          "}\n";
    s_surf_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_surf_frag, .label = "bank_surf_fs"});
    s_surf_ref_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_surf_ref_frag, .label = "bank_surf_ref_fs"});
    s_surf_skin_program = nt_gfx_make_program(s_skin_vs, s_surf_fs, NULL);
    s_surf_ref_program = nt_gfx_make_program(s_ref_vs, s_surf_ref_fs, NULL);
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, s_surf_skin_program.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, s_surf_ref_program.id);

    static const uint8_t k_surf_rgba[4] = {180U, 120U, 220U, 255U};
    s_surf_tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 1U,
        .height = 1U,
        .data = k_surf_rgba,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .label = "bank_native_surface",
    });
    const nt_hash32_t pack_id = nt_hash32_str("bank_native_surf_pack");
    const nt_hash64_t surf_id = nt_hash64_str("bank_native_surf_res");
    nt_resource_create_pack(pack_id, 2);
    nt_resource_register(pack_id, surf_id, NT_ASSET_TEXTURE, s_surf_tex.id);
    const nt_resource_t surf_res = nt_resource_request(surf_id, NT_ASSET_TEXTURE);
    nt_resource_step();

    const nt_skeletal_skeleton_t skel = make_test_skel();
    const nt_skin_binding_t bind = make_test_bind();
    const nt_skeletal_clip_t c_dyn = make_test_clip_dyn();
    const nt_skeletal_clip_t c_st = make_test_clip_static();
    const nt_skeletal_clip_t *clips_a[1] = {&c_dyn};
    const nt_skeletal_clip_t *clips_b[1] = {&c_st};
    nt_skeletal_bank_bake(
        &s_bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips_a, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.002F});
    nt_skeletal_bank_bake(
        &s_bank_b, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips_b, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.002F});

    const nt_mesh_t skinned_mesh = nt_skin_native_make_mesh(k_bar);
    const nt_material_t skin_mat = nt_material_create(&(nt_material_create_desc_t){
        .program = s_surf_skin_program,
        .textures = {{.name = "u_surface", .resource = surf_res}},
        .texture_count = 1U,
        .cull_mode = NT_CULL_NONE,
    });
    const nt_material_t ref_mat = nt_material_create(&(nt_material_create_desc_t){
        .program = s_surf_ref_program,
        .cull_mode = NT_CULL_NONE,
    });

    const skinned_draw_entry_t entries[3] = {
        {.x = 0.0F, .y = -0.58F, .scale = 0.45F, .binding = nt_skeletal_bank_lookup(&s_bank, 0U, 0.5)},
        {.x = 0.0F, .y = 0.0F, .scale = 0.45F, .binding = nt_skeletal_bank_lookup(&s_bank_b, 0U, 0.0)},
        {.x = 0.0F, .y = 0.58F, .scale = 0.45F, .binding = nt_skeletal_bank_lookup(&s_bank, 0U, 1.0)},
    };

    uint32_t draws = 0U;
    render_skinned_entries(skinned_mesh, skin_mat, entries, 3U, s_actual, &draws);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(3U, draws, "A/B/A deformation textures must split into 3 draws");

    /* CPU references for each of the 3 distinct poses (constant surface color, no u_surface). */
    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    nt_skeletal_mat34_t p_st[2];
    nt_skeletal_mat34_t p3[2];
    cpu_palette_at(&skel, &bind, &c_dyn, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &c_dyn, 2.0 / 3.0, p2);
    cpu_palette_at(&skel, &bind, &c_st, 0.0, p_st);
    cpu_palette_at(&skel, &bind, &c_dyn, 1.0, p3);
    test_vertex_t v0[VERTEX_COUNT];
    test_vertex_t v1[VERTEX_COUNT];
    test_vertex_t v2[VERTEX_COUNT];
    cpu_deform_pair(p1, p2, 0.5F, v0);
    cpu_deform_pair(p_st, p_st, 0.0F, v1);
    cpu_deform_pair(p3, p3, 0.0F, v2);
    const nt_mesh_t m0 = nt_skin_native_make_mesh(v0);
    const nt_mesh_t m1 = nt_skin_native_make_mesh(v1);
    const nt_mesh_t m2 = nt_skin_native_make_mesh(v2);
    const nt_entity_t r0 = make_entity_at(m0, ref_mat, 0.0F, -0.58F, 0.45F);
    const nt_entity_t r1 = make_entity_at(m1, ref_mat, 0.0F, 0.0F, 0.45F);
    const nt_entity_t r2 = make_entity_at(m2, ref_mat, 0.0F, 0.58F, 0.45F);
    const nt_render_item_t ref_items[3] = {
        {.entity = r0.id, .batch_key = nt_mesh_renderer_batch_key(ref_mat, m0)},
        {.entity = r1.id, .batch_key = nt_mesh_renderer_batch_key(ref_mat, m1)},
        {.entity = r2.id, .batch_key = nt_mesh_renderer_batch_key(ref_mat, m2)},
    };
    render_static_list(ref_items, 3U, s_expected);
    assert_frames_agree(s_actual, s_expected);
}

/* Proves varying clips, frames, row-crossing, and alpha values on one bank batch into 1 draw call. */
static void test_bank_native_single_bank_batching(void) {
    const nt_skeletal_skeleton_t skel = make_test_skel();
    const nt_skin_binding_t bind = make_test_bind();
    const nt_skeletal_clip_t c_dyn = make_test_clip_dyn();
    const nt_skeletal_clip_t c_st = make_test_clip_static();
    const nt_skeletal_clip_t *clips[2] = {&c_dyn, &c_st};
    nt_skeletal_bank_bake(
        &s_bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.002F});

    const nt_mesh_t skinned_mesh = nt_skin_native_make_mesh(k_bar);
    const float params[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    const nt_material_t skin_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_skin_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});
    const nt_material_t ref_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_ref_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});

    /* Reverse clock advancing backwards from 0.1 s wraps into [0, duration) cleanly. */
    const double rev_time = nt_skeletal_advance_span(0.1, c_dyn.duration, -0.25, true).cur;
    TEST_ASSERT_TRUE(rev_time >= 0.0 && rev_time < c_dyn.duration);

    const nt_deformation_binding_t binds[4] = {
        nt_skeletal_bank_lookup(&s_bank, 0U, 0.0),
        nt_skeletal_bank_lookup(&s_bank, 0U, 0.5), /* row-crossing alpha=0.5 */
        nt_skeletal_bank_lookup(&s_bank, 1U, 0.0), /* sample_count == 1 */
        nt_skeletal_bank_lookup(&s_bank, 0U, rev_time),
    };
    static const float k_pos[4][2] = {{-0.45F, -0.45F}, {0.45F, -0.45F}, {-0.45F, 0.45F}, {0.45F, 0.45F}};
    skinned_draw_entry_t entries[4];
    for (uint32_t i = 0; i < 4U; ++i) {
        entries[i] = (skinned_draw_entry_t){.x = k_pos[i][0], .y = k_pos[i][1], .scale = 0.42F, .binding = binds[i]};
    }

    uint32_t draws = 0U;
    render_skinned_entries(skinned_mesh, skin_mat, entries, 4U, s_actual, &draws);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1U, draws, "different frames/alphas/clips on one bank must stay 1 draw");

    nt_skeletal_mat34_t p0[2];
    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    nt_skeletal_mat34_t p3[2];
    nt_skeletal_mat34_t pst[2];
    cpu_palette_at(&skel, &bind, &c_dyn, 0.0, p0);
    cpu_palette_at(&skel, &bind, &c_dyn, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &c_dyn, 2.0 / 3.0, p2);
    cpu_palette_at(&skel, &bind, &c_dyn, 1.0, p3);
    cpu_palette_at(&skel, &bind, &c_st, 0.0, pst);
    /* rev_time == 0.85 -> frame 2 (2/3) to frame 3 (1.0), alpha = (0.85 * 3 - 2) = 0.55 */
    const float rev_alpha = (float)((rev_time * 3.0) - 2.0);
    test_vertex_t rv[4][VERTEX_COUNT];
    cpu_deform_pair(p0, p0, 0.0F, rv[0]);
    cpu_deform_pair(p1, p2, 0.5F, rv[1]);
    cpu_deform_pair(pst, pst, 0.0F, rv[2]);
    cpu_deform_pair(p2, p3, rev_alpha, rv[3]);
    nt_render_item_t ref_items[4];
    for (uint32_t i = 0; i < 4U; ++i) {
        const nt_mesh_t m = nt_skin_native_make_mesh(rv[i]);
        const nt_entity_t r = make_entity_at(m, ref_mat, k_pos[i][0], k_pos[i][1], 0.42F);
        ref_items[i] = (nt_render_item_t){.entity = r.id, .batch_key = nt_mesh_renderer_batch_key(ref_mat, m)};
    }
    render_static_list(ref_items, 4U, s_expected);
    assert_frames_agree(s_actual, s_expected);
}

/* Proves explicit hard switch CPU <-> Baked on one mesh/material: grid-time cross-path parity + fractional per-path parity. */
static void test_bank_native_hard_switch_cpu_baked(void) {
    const nt_skeletal_skeleton_t skel = make_test_skel();
    const nt_skin_binding_t bind = make_test_bind();
    const nt_skeletal_clip_t c_dyn = make_test_clip_dyn();
    const nt_skeletal_clip_t *clips[1] = {&c_dyn};
    nt_skeletal_gpu_init(&s_gpu, &(nt_skeletal_gpu_desc_t){.width = 16U, .height = 4U});
    nt_skeletal_bank_bake(&s_bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});

    const nt_mesh_t skinned_mesh = nt_skin_native_make_mesh(k_bar);
    const float params[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    const nt_material_t mat = nt_material_create(&(nt_material_create_desc_t){.program = s_skin_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});
    const nt_material_t ref_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_ref_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});

    /* 1. Grid time (t = 2/3 s, alpha == 0): CPU and Baked render identical pixels on the same mesh/material. */
    const double t_grid = 2.0 / 3.0;
    uint8_t cpu_grid[FRAME_BYTES];
    uint8_t baked_grid[FRAME_BYTES];
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_skeletal_gpu_begin_frame(&s_gpu);
    nt_deformation_binding_t cpu_b;
    nt_skeletal_mat34_t *pal = nt_skeletal_gpu_reserve(&s_gpu, bind.palette_count, &cpu_b);
    cpu_palette_at(&skel, &bind, &c_dyn, t_grid, pal);
    nt_skeletal_gpu_flush(&s_gpu);
    skinned_draw_entry_t entry = {.x = 0.0F, .y = 0.0F, .scale = 1.0F, .binding = cpu_b};
    render_skinned_entries_in_current_frame(skinned_mesh, mat, &entry, 1U, cpu_grid, NULL);

    /* Hard switch CPU -> Baked without touching material or transform. */
    entry.binding = nt_skeletal_bank_lookup(&s_bank, 0U, t_grid);
    render_skinned_entries(skinned_mesh, mat, &entry, 1U, baked_grid, NULL);
    assert_frames_agree(baked_grid, cpu_grid);

    /* 2. Fractional time (t = 0.5 s): Baked matches matrix-lerp ref, then hard switch back to CPU matches CPU TRS ref. */
    const double t_frac = 0.5;
    entry.binding = nt_skeletal_bank_lookup(&s_bank, 0U, t_frac);
    render_skinned_entries(skinned_mesh, mat, &entry, 1U, s_actual, NULL);
    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    cpu_palette_at(&skel, &bind, &c_dyn, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &c_dyn, 2.0 / 3.0, p2);
    test_vertex_t v_lerp[VERTEX_COUNT];
    cpu_deform_pair(p1, p2, 0.5F, v_lerp);
    const nt_mesh_t m_lerp = nt_skin_native_make_mesh(v_lerp);
    const nt_entity_t r_lerp = make_entity(m_lerp, ref_mat);
    render_static_single(r_lerp, ref_mat, m_lerp, s_expected);
    assert_frames_agree(s_actual, s_expected);

    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_skeletal_gpu_begin_frame(&s_gpu);
    pal = nt_skeletal_gpu_reserve(&s_gpu, bind.palette_count, &cpu_b);
    cpu_palette_at(&skel, &bind, &c_dyn, t_frac, pal);
    nt_skeletal_gpu_flush(&s_gpu);
    entry.binding = cpu_b;
    render_skinned_entries_in_current_frame(skinned_mesh, mat, &entry, 1U, s_actual, NULL);
    nt_skeletal_mat34_t p_cpu[2];
    cpu_palette_at(&skel, &bind, &c_dyn, t_frac, p_cpu);
    test_vertex_t v_cpu[VERTEX_COUNT];
    cpu_deform_pair(p_cpu, p_cpu, 0.0F, v_cpu);
    const nt_mesh_t m_cpu = nt_skin_native_make_mesh(v_cpu);
    const nt_entity_t r_cpu = make_entity(m_cpu, ref_mat);
    render_static_single(r_cpu, ref_mat, m_cpu, s_expected);
    assert_frames_agree(s_actual, s_expected);
}

/* Proves mixed nearest-LOD (alpha==0), interpolated (alpha>0), and baked clip-to-clip crossfade share 1 draw call. */
static void test_bank_native_nearest_lod_and_baked_crossfade(void) {
    const nt_skeletal_skeleton_t skel = make_test_skel();
    const nt_skin_binding_t bind = make_test_bind();
    const nt_skeletal_clip_t c_dyn = make_test_clip_dyn();
    const nt_skeletal_clip_t c_st = make_test_clip_static();
    const nt_skeletal_clip_t *clips[2] = {&c_dyn, &c_st};
    nt_skeletal_bank_bake(
        &s_bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.002F});

    const nt_mesh_t skinned_mesh = nt_skin_native_make_mesh(k_bar);
    const float params[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    const nt_material_t skin_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_skin_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});
    const nt_material_t ref_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_ref_program, .params = params, .params_size = sizeof(params), .cull_mode = NT_CULL_NONE});

    /* Instance 0: nearest-LOD snapped from t=0.55 (frame 1->2, alpha=0.65 >= 0.5 -> snaps to frame 2, alpha=0). */
    nt_deformation_binding_t b_near = nt_skeletal_bank_lookup(&s_bank, 0U, 0.55);
    TEST_ASSERT_TRUE(b_near.alpha >= 0.5F);
    b_near.x0 = b_near.x1;
    b_near.y0 = b_near.y1;
    b_near.alpha = 0.0F;
    /* Instance 1: interpolated row-crossing t=0.5 (frame 1->2, alpha=0.5). */
    const nt_deformation_binding_t b_interp = nt_skeletal_bank_lookup(&s_bank, 0U, 0.5);
    /* Instance 2: baked clip-to-clip crossfade pairing c_dyn frame 2 (x0,y0) with c_st frame 0 (x1,y1) at blend=0.4. */
    const nt_deformation_binding_t b_st = nt_skeletal_bank_lookup(&s_bank, 1U, 0.0);
    const nt_deformation_binding_t b_xfade = {.texture = s_bank.texture, .x0 = b_near.x0, .y0 = b_near.y0, .x1 = b_st.x0, .y1 = b_st.y0, .alpha = 0.4F};

    const skinned_draw_entry_t entries[3] = {
        {.x = 0.0F, .y = -0.58F, .scale = 0.45F, .binding = b_near},
        {.x = 0.0F, .y = 0.0F, .scale = 0.45F, .binding = b_interp},
        {.x = 0.0F, .y = 0.58F, .scale = 0.45F, .binding = b_xfade},
    };

    uint32_t draws = 0U;
    render_skinned_entries(skinned_mesh, skin_mat, entries, 3U, s_actual, &draws);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1U, draws, "nearest-LOD + interpolated + baked crossfade on one bank must share 1 draw");

    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    nt_skeletal_mat34_t pst[2];
    cpu_palette_at(&skel, &bind, &c_dyn, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &c_dyn, 2.0 / 3.0, p2);
    cpu_palette_at(&skel, &bind, &c_st, 0.0, pst);
    test_vertex_t rv[3][VERTEX_COUNT];
    cpu_deform_pair(p2, p2, 0.0F, rv[0]);
    cpu_deform_pair(p1, p2, 0.5F, rv[1]);
    cpu_deform_pair(p2, pst, 0.4F, rv[2]);
    static const float k_y[3] = {-0.58F, 0.0F, 0.58F};
    nt_render_item_t ref_items[3];
    for (uint32_t i = 0; i < 3U; ++i) {
        const nt_mesh_t m = nt_skin_native_make_mesh(rv[i]);
        const nt_entity_t r = make_entity_at(m, ref_mat, 0.0F, k_y[i], 0.45F);
        ref_items[i] = (nt_render_item_t){.entity = r.id, .batch_key = nt_mesh_renderer_batch_key(ref_mat, m)};
    }
    render_static_list(ref_items, 3U, s_expected);
    assert_frames_agree(s_actual, s_expected);
}

int main(void) {
    if (!glfwInit()) {
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window = (nt_window_t){.max_dpr = 1.0F, .resizable = false, .width = RT_W, .height = RT_H};
    nt_window_init();
    UNITY_BEGIN();
    RUN_TEST(test_bank_rgba32f_row_crossing_and_static_and_rebake_match_cpu);
    RUN_TEST(test_bank_rgba16f_row_crossing_and_static_and_rebake_match_cpu);
    RUN_TEST(test_bank_native_aba_split_and_sampler_reapply);
    RUN_TEST(test_bank_native_single_bank_batching);
    RUN_TEST(test_bank_native_hard_switch_cpu_baked);
    RUN_TEST(test_bank_native_nearest_lod_and_baked_crossfade);
    const int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
