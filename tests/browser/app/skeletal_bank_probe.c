#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "nt_mesh_format.h"
#include "nt_skin_glsl_embed.h"
#include "nt_vertex_locations.h"
#include "renderers/nt_mesh_renderer.h"
#include "renderers/nt_skinned_mesh_renderer.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_bank.h"
#include "skin_comp/nt_skin_comp.h"
#include "transform_comp/nt_transform_comp.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define NT_TEST_KEEPALIVE EMSCRIPTEN_KEEPALIVE
#else
#define NT_TEST_KEEPALIVE
#endif

/* WebGL2 proof of nt_skeletal_bank (RGBA16F) through assets/shaders/common/skin.glsl:
 * row-crossing lookup, single-frame clip, forward loop wrap, and reverse playback/wrap. */

enum {
    BANK_RT_W = 128,
    BANK_RT_H = 128,
    BANK_HALF = 64,
    BANK_FRAME_BYTES = BANK_RT_W * BANK_RT_H * 4,
    BANK_VERTEX_COUNT = 4,
};

#define BANK_PROBE_NOT_READY 0x80000000U
#define BANK_PROBE_RIG_ID UINT64_C(0x13572468ACE0BDF1)

uint32_t nt_test_skeletal_bank_probe(void);

typedef struct {
    float position[3];
    uint8_t joints[4];
    uint8_t weights[4];
} bank_probe_vertex_t;

_Static_assert(sizeof(bank_probe_vertex_t) == 20, "bank probe vertex must stay tightly packed");

/* Non-planar 3D quad so every row and column of every palette entry affects output pixels. */
static const bank_probe_vertex_t k_bar[BANK_VERTEX_COUNT] = {
    {{-0.50F, -0.16F, 0.12F}, {0, 1, 0, 0}, {255, 0, 0, 0}},
    {{0.50F, -0.16F, -0.10F}, {0, 1, 0, 0}, {64, 191, 0, 0}},
    {{0.50F, 0.16F, 0.08F}, {0, 1, 0, 0}, {64, 191, 0, 0}},
    {{-0.50F, 0.16F, -0.06F}, {0, 1, 0, 0}, {255, 0, 0, 0}},
};

static const uint16_t k_quad_indices[6] = {0, 1, 2, 0, 2, 3};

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

/* 4 samples over 1.0 s -> at width=12 (fpr=2), frame 1 ends row 0 and frame 2 starts row 1. */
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

static const char *const k_skin_vs_tail = "layout(location = NT_LOC_POSITION) in vec3 a_position;\n"
                                          "out vec3 v_pos_probe;\n"
                                          "void main() {\n"
                                          "    mat4x3 skin = nt_skin_blended_matrix();\n"
                                          "    vec3 sp = nt_skin_transform_position(skin, a_position);\n"
                                          "    vec4 p = vec4(sp, 1.0);\n"
                                          "    vec3 wp = vec3(dot(a_world_row0, p), dot(a_world_row1, p), dot(a_world_row2, p));\n"
                                          "    v_pos_probe = wp * 0.25 + 0.5;\n"
                                          "    gl_Position = vec4(wp, 1.0);\n"
                                          "}\n";

static const char *const k_ref_vs_src = NT_LOCATIONS_GLSL "precision highp float;\n"
                                                          "layout(location = NT_LOC_POSITION) in vec3 a_position;\n"
                                                          "layout(location = NT_INST_LOC_WORLD_ROW0) in vec4 a_world_row0;\n"
                                                          "layout(location = NT_INST_LOC_WORLD_ROW1) in vec4 a_world_row1;\n"
                                                          "layout(location = NT_INST_LOC_WORLD_ROW2) in vec4 a_world_row2;\n"
                                                          "out vec3 v_pos_probe;\n"
                                                          "void main() {\n"
                                                          "    vec4 p = vec4(a_position, 1.0);\n"
                                                          "    vec3 wp = vec3(dot(a_world_row0, p), dot(a_world_row1, p), dot(a_world_row2, p));\n"
                                                          "    v_pos_probe = wp * 0.25 + 0.5;\n"
                                                          "    gl_Position = vec4(wp, 1.0);\n"
                                                          "}\n";

static const char *const k_fs_src = "precision highp float;\n"
                                    "in vec3 v_pos_probe;\n"
                                    "out vec4 frag_color;\n"
                                    "void main() { frag_color = vec4(v_pos_probe, 1.0); }\n";

/* Linking is asynchronous: programs persist across calls and the spec polls until ready. */
static nt_shader_t s_skin_vs;
static nt_shader_t s_ref_vs;
static nt_shader_t s_fs;
static nt_program_t s_skin_program;
static nt_program_t s_ref_program;

static uint8_t s_actual[BANK_FRAME_BYTES];
static uint8_t s_expected[BANK_FRAME_BYTES];

static bool bank_programs_ready(void) {
    if (s_fs.id == 0U) {
        static char skin_vs_buf[8192];
        const int written = snprintf(skin_vs_buf, sizeof(skin_vs_buf), "%s%s%s", NT_LOCATIONS_GLSL, k_nt_skin_glsl, k_skin_vs_tail);
        if (written <= 0 || (size_t)written >= sizeof(skin_vs_buf)) {
            return false;
        }
        s_skin_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = skin_vs_buf, .label = "bank_probe_skin_vs"});
        s_ref_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = k_ref_vs_src, .label = "bank_probe_ref_vs"});
        s_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_fs_src, .label = "bank_probe_fs"});
        s_skin_program = nt_gfx_make_program(s_skin_vs, s_fs, "browser/skeletal-bank-skin");
        s_ref_program = nt_gfx_make_program(s_ref_vs, s_fs, "browser/skeletal-bank-ref");
    }
    return nt_gfx_program_ready(s_skin_program) && nt_gfx_program_ready(s_ref_program);
}

static nt_mesh_t make_probe_mesh(const bank_probe_vertex_t vertices[BANK_VERTEX_COUNT]) {
    enum { STREAM_COUNT = 3, VERTEX_BYTES = BANK_VERTEX_COUNT * (int)sizeof(bank_probe_vertex_t), INDEX_BYTES = (int)sizeof(k_quad_indices) };
    uint8_t blob[sizeof(NtMeshAssetHeader) + (STREAM_COUNT * sizeof(NtStreamDesc)) + VERTEX_BYTES + INDEX_BYTES];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)(void *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = STREAM_COUNT;
    hdr->index_type = NT_INDEX_UINT16;
    hdr->vertex_count = BANK_VERTEX_COUNT;
    hdr->index_count = 6;
    hdr->vertex_data_size = VERTEX_BYTES;
    hdr->index_data_size = INDEX_BYTES;
    NtStreamDesc *sd = (NtStreamDesc *)(void *)(blob + sizeof(*hdr));
    sd[0] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_POSITION};
    sd[1] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .location = NT_LOC_JOINTS};
    sd[2] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .normalized = 1, .location = NT_LOC_WEIGHTS};
    uint8_t *vbytes = blob + sizeof(*hdr) + (STREAM_COUNT * sizeof(*sd));
    memcpy(vbytes, vertices, VERTEX_BYTES);
    memcpy(vbytes + VERTEX_BYTES, k_quad_indices, INDEX_BYTES);
    return (nt_mesh_t){.id = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob))};
}

static void cpu_palette_at(const nt_skeletal_skeleton_t *skel, const nt_skin_binding_t *bind, const nt_skeletal_clip_t *clip, double time, nt_skeletal_mat34_t out[2]) {
    nt_skeletal_trs_t local[3];
    nt_skeletal_mat34_t model[3];
    nt_skeletal_sample(clip, time, local);
    nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);
    nt_skin_palette_build(bind, model, skel->joint_count, out, bind->palette_count);
}

static void cpu_deform_pair(const nt_skeletal_mat34_t b0[2], const nt_skeletal_mat34_t b1[2], float alpha, bank_probe_vertex_t out[BANK_VERTEX_COUNT]) {
    memcpy(out, k_bar, sizeof(k_bar));
    for (uint32_t v = 0U; v < BANK_VERTEX_COUNT; ++v) {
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
        }
    }
}

static nt_render_item_t make_item_at(nt_mesh_t mesh, nt_material_t material, float x, float y, const nt_deformation_binding_t *binding) {
    const nt_entity_t e = nt_entity_create();
    nt_transform_comp_add(e);
    nt_mesh_comp_add(e);
    nt_material_comp_add(e);
    nt_drawable_comp_add(e);
    *nt_mesh_comp_handle(e) = mesh;
    *nt_material_comp_handle(e) = material;
    nt_drawable_comp_set_color(e, 0xFFFFFFFFU);
    nt_transform_comp_set_position(e, x, y, 0.0F);
    nt_transform_comp_set_scale(e, 0.42F, 0.42F, 1.0F);
    if (binding != NULL) {
        nt_skin_comp_add(e);
        *nt_skin_comp_handle(e) = *binding;
    }
    return (nt_render_item_t){.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
}

static uint8_t channel_delta(uint8_t a, uint8_t b) { return a > b ? (uint8_t)(a - b) : (uint8_t)(b - a); }

/* nt_gfx_read_pixels rows start at the top: NDC y < 0 is rows [BANK_HALF, BANK_RT_H), y > 0 is [0, BANK_HALF). */
static bool quadrant_agrees(const uint8_t actual[BANK_FRAME_BYTES], const uint8_t expected[BANK_FRAME_BYTES], bool right_half, bool top_half) {
    const uint32_t x0 = right_half ? BANK_HALF : 0U;
    const uint32_t x1 = right_half ? BANK_RT_W : BANK_HALF;
    const uint32_t y0 = top_half ? 0U : BANK_HALF;
    const uint32_t y1 = top_half ? BANK_HALF : BANK_RT_H;
    uint32_t covered = 0U;
    uint32_t mismatched = 0U;
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            const size_t off = (((size_t)y * BANK_RT_W) + x) * 4U;
            if (actual[off + 3U] == 0U && expected[off + 3U] == 0U) {
                continue;
            }
            covered++;
            if (channel_delta(actual[off + 0U], expected[off + 0U]) > 2U || channel_delta(actual[off + 1U], expected[off + 1U]) > 2U || channel_delta(actual[off + 2U], expected[off + 2U]) > 2U ||
                channel_delta(actual[off + 3U], expected[off + 3U]) > 2U) {
                mismatched++;
            }
        }
    }
    /* Allow <= 2% (+1) edge-pixel rasterization jitter from RGBA16F matrix quantization. */
    return covered >= 40U && mismatched <= (covered / 50U) + 1U;
}

static void start_modules(void) {
    (void)nt_entity_init(&(nt_entity_desc_t){.max_entities = 16});
    (void)nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 16});
    (void)nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = 16});
    (void)nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = 16});
    (void)nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 16});
    (void)nt_skin_comp_init(&(nt_skin_comp_desc_t){.capacity = 16});
    nt_mesh_renderer_init();
    nt_skinned_mesh_renderer_init();
}

static void stop_modules(void) {
    nt_skinned_mesh_renderer_shutdown();
    nt_mesh_renderer_shutdown();
    nt_skin_comp_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
}

/* Bit 0: row-crossing (y0=0, y1=1, alpha=0.5) matches CPU lerp ref;
 * Bit 1: single-frame static clip (sample_count==1, y0=2, alpha=0) matches CPU ref;
 * Bit 2: forward loop wrap (0.90 + 0.30 -> 0.20 s) matches CPU lerp ref;
 * Bit 3: reverse playback + reverse wrap (0.10 - 0.25 -> 0.85 s) & non-looping reverse clamp to 0;
 * Bit 4: all 4 instances batched into 1 instanced draw call. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static uint32_t run_bank_probe(nt_render_target_t target) {
    const nt_skeletal_skeleton_t skel = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_PROBE_RIG_ID},
        .parent = k_parent,
        .subtree_end = k_subtree_end,
        .joint_id = k_joint_id,
        .rest = k_rest,
        .joint_count = 3U,
    };
    const nt_skin_binding_t bind = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_PROBE_RIG_ID},
        .remap = k_remap,
        .inverse_bind = k_ib,
        .palette_count = 2U,
    };
    const nt_skeletal_clip_t c_dyn = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_PROBE_RIG_ID},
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
    const nt_skeletal_clip_t c_st = {
        .rig_compat_id = (nt_hash64_t){.value = BANK_PROBE_RIG_ID},
        .duration = 0.0,
        .base = k_static_base,
        .sample_count = 1U,
        .joint_count = 3U,
    };
    const nt_skeletal_clip_t *clips[2] = {&c_dyn, &c_st};
    nt_skeletal_bank_clip_t bank_clips[2];
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_storage = bank_clips,
                                     .clip_count = 2U,
                                     .format = NT_TEXTURE_FORMAT_RGBA16F,
                                     .width = 12U,
                                     .fp16_tolerance = 0.002F,
                                     .label = "browser_bank_probe",
                                 });
    if (!nt_gfx_texture_ready(bank.texture)) {
        nt_skeletal_bank_shutdown(&bank);
        return 0U;
    }

    nt_skeletal_track_t fwd = {.time = 0.90, .duration = c_dyn.duration, .speed = 1.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING};
    nt_skeletal_track_t rev = {.time = 0.10, .duration = c_dyn.duration, .speed = -1.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING};
    nt_skeletal_track_t rev_clamp = {.time = 0.10, .duration = c_dyn.duration, .speed = -1.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED};
    nt_skeletal_tracks_advance(&fwd, 1U, 0.30);
    nt_skeletal_tracks_advance(&rev, 1U, 0.25);
    nt_skeletal_tracks_advance(&rev_clamp, 1U, 0.25);

    const nt_deformation_binding_t b_row = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    const nt_deformation_binding_t b_st = nt_skeletal_bank_lookup(&bank, 1U, 0.0);
    const nt_deformation_binding_t b_fwd = nt_skeletal_bank_lookup(&bank, 0U, fwd.time);
    const nt_deformation_binding_t b_rev = nt_skeletal_bank_lookup(&bank, 0U, rev.time);
    const nt_deformation_binding_t b_clamp = nt_skeletal_bank_lookup(&bank, 0U, rev_clamp.time);

    const bool meta_row = b_row.y0 == 0U && b_row.y1 == 1U && fabsf(b_row.alpha - 0.5F) < 1e-4F;
    const bool meta_st = b_st.y0 == 2U && b_st.y1 == 2U && b_st.alpha == 0.0F;
    const bool meta_fwd = fwd.time >= 0.0 && fwd.time < c_dyn.duration && fabs(fwd.time - 0.20) < 1e-5;
    const bool meta_rev = rev.time >= 0.0 && rev.time < c_dyn.duration && fabs(rev.time - 0.85) < 1e-5 && rev_clamp.time == 0.0 && b_clamp.y0 == 0U && b_clamp.alpha == 0.0F;

    const nt_mesh_t skinned_mesh = make_probe_mesh(k_bar);
    const nt_material_t skin_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_skin_program, .cull_mode = NT_CULL_NONE, .label = "bank_probe_skin"});
    const nt_material_t ref_mat = nt_material_create(&(nt_material_create_desc_t){.program = s_ref_program, .cull_mode = NT_CULL_NONE, .label = "bank_probe_ref"});

    static const float k_pos[4][2] = {{-0.48F, -0.48F}, {0.48F, -0.48F}, {-0.48F, 0.48F}, {0.48F, 0.48F}};
    const nt_deformation_binding_t binds[4] = {b_row, b_st, b_fwd, b_rev};
    nt_render_item_t skin_items[4];
    for (uint32_t i = 0U; i < 4U; ++i) {
        skin_items[i] = make_item_at(skinned_mesh, skin_mat, k_pos[i][0], k_pos[i][1], &binds[i]);
    }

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

    bank_probe_vertex_t rv[4][BANK_VERTEX_COUNT];
    cpu_deform_pair(p1, p2, 0.5F, rv[0]);
    cpu_deform_pair(pst, pst, 0.0F, rv[1]);
    cpu_deform_pair(p0, p1, (float)(fwd.time * 3.0), rv[2]);
    cpu_deform_pair(p2, p3, (float)((rev.time * 3.0) - 2.0), rv[3]);

    nt_mesh_t ref_meshes[4];
    nt_render_item_t ref_items[4];
    for (uint32_t i = 0U; i < 4U; ++i) {
        ref_meshes[i] = make_probe_mesh(rv[i]);
        ref_items[i] = make_item_at(ref_meshes[i], ref_mat, k_pos[i][0], k_pos[i][1], NULL);
    }
    nt_transform_comp_update();

    /* Pass 1: 4 skinned instances from 1 RGBA16F bank in 1 draw call. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    const uint64_t inst_before = g_nt_gfx.counters.instances;
    nt_skinned_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX + 1, skin_items, 4U);
    const bool batched = nt_gfx_draw_calls(&g_nt_gfx.counters) == draws_before + 1U && g_nt_gfx.counters.instances == inst_before + 4U;
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read_actual = nt_gfx_read_pixels(target, 0, 0, BANK_RT_W, BANK_RT_H, s_actual, sizeof(s_actual));

    /* Pass 2: 4 independent CPU-deformed reference meshes. */
    nt_gfx_begin_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, ref_items, 4U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read_expected = nt_gfx_read_pixels(target, 0, 0, BANK_RT_W, BANK_RT_H, s_expected, sizeof(s_expected));
    nt_gfx_begin_frame();

    uint32_t mask = batched ? (1U << 4U) : 0U;
    if (read_actual && read_expected) {
        if (meta_row && quadrant_agrees(s_actual, s_expected, false, false)) {
            mask |= 1U << 0U;
        }
        if (meta_st && quadrant_agrees(s_actual, s_expected, true, false)) {
            mask |= 1U << 1U;
        }
        if (meta_fwd && quadrant_agrees(s_actual, s_expected, false, true)) {
            mask |= 1U << 2U;
        }
        if (meta_rev && quadrant_agrees(s_actual, s_expected, true, true)) {
            mask |= 1U << 3U;
        }
    }

    for (uint32_t i = 0U; i < 4U; ++i) {
        nt_gfx_deactivate_mesh(ref_meshes[i].id);
    }
    nt_gfx_deactivate_mesh(skinned_mesh.id);
    nt_material_destroy(ref_mat);
    nt_material_destroy(skin_mat);
    nt_skeletal_bank_shutdown(&bank);
    return mask;
}

NT_TEST_KEEPALIVE uint32_t nt_test_skeletal_bank_probe(void) {
    nt_gfx_begin_frame();
    if (!bank_programs_ready()) {
        nt_gfx_end_frame();
        return BANK_PROBE_NOT_READY;
    }
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = BANK_RT_W, .height = BANK_RT_H, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = BANK_RT_W, .height = BANK_RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .depth = depth, .label = "skeletal_bank_probe"});
    uint32_t mask = 0U;
    if (nt_gfx_render_target_valid(target)) {
        start_modules();
        mask = run_bank_probe(target);
        stop_modules();
    }
    nt_gfx_destroy_render_target(target);
    nt_gfx_destroy_texture(depth);
    nt_gfx_destroy_texture(color);
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
    nt_gfx_end_frame();
    return mask;
}
