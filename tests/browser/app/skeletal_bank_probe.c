#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_skin_glsl_embed.h"
#include "nt_vertex_locations.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_gpu.h"
#include "transform_comp/nt_transform_comp.h"
#include "window/nt_window.h"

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
uint32_t nt_test_skeletal_v1_multipass_probe(void);
uint32_t nt_test_skeletal_v1_restore_probe(int step);
void nt_test_skeletal_probe_on_restore(void);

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

static const char *const k_depth_fs_src = "precision highp float;\n"
                                          "void main() {}\n";

static const char *const k_depth_blit_vs_src = "out vec2 v_uv;\n"
                                               "void main() {\n"
                                               "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                                               "    v_uv = p;\n"
                                               "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
                                               "}\n";

static const char *const k_depth_blit_fs_src = "precision highp float;\n"
                                               "uniform sampler2D u_depth_tex;\n"
                                               "in vec2 v_uv;\n"
                                               "out vec4 frag_color;\n"
                                               "void main() {\n"
                                               "    float d = texture(u_depth_tex, v_uv).r;\n"
                                               "    frag_color = vec4(d, d, d, 1.0);\n"
                                               "}\n";

/* Linking is asynchronous: pipelines persist across calls and the spec polls until ready. */
static nt_shader_t s_skin_vs;
static nt_shader_t s_ref_vs;
static nt_shader_t s_fs;
static nt_shader_t s_depth_fs;
static nt_shader_t s_blit_vs;
static nt_shader_t s_blit_fs;
/* The materials take the stages by name. */
static nt_resource_t s_skin_vs_name;
static nt_resource_t s_ref_vs_name;
static nt_resource_t s_fs_name;
static nt_resource_t s_depth_fs_name;
static nt_pipeline_t s_skin_pipeline;
static nt_pipeline_t s_ref_pipeline;
static nt_pipeline_t s_skin_depth_pipeline;
static nt_pipeline_t s_ref_depth_pipeline;
static nt_pipeline_t s_depth_blit_pipeline;

static uint8_t s_actual[BANK_FRAME_BYTES];
static uint8_t s_expected[BANK_FRAME_BYTES];
static uint8_t s_actual_depth[BANK_FRAME_BYTES];
static uint8_t s_expected_depth[BANK_FRAME_BYTES];

static nt_resource_t show_shader(const char *name, nt_shader_t shader) {
    const nt_resource_t res = nt_resource_declare(nt_hash64_str(name), NT_ASSET_SHADER_CODE);
    nt_resource_bind(res, shader.id);
    return res;
}

void nt_test_skeletal_probe_on_restore(void) {
    if (s_fs_name.id != 0U) {
        nt_resource_clear(s_skin_vs_name);
        nt_resource_clear(s_ref_vs_name);
        nt_resource_clear(s_fs_name);
        nt_resource_clear(s_depth_fs_name);
    }
    nt_gfx_destroy_shader(s_blit_fs);
    nt_gfx_destroy_shader(s_blit_vs);
    nt_gfx_destroy_shader(s_depth_fs);
    nt_gfx_destroy_shader(s_fs);
    nt_gfx_destroy_shader(s_ref_vs);
    nt_gfx_destroy_shader(s_skin_vs);
    s_depth_blit_pipeline = (nt_pipeline_t){0};
    s_ref_depth_pipeline = (nt_pipeline_t){0};
    s_skin_depth_pipeline = (nt_pipeline_t){0};
    s_ref_pipeline = (nt_pipeline_t){0};
    s_skin_pipeline = (nt_pipeline_t){0};
    s_blit_fs = (nt_shader_t){0};
    s_blit_vs = (nt_shader_t){0};
    s_depth_fs = (nt_shader_t){0};
    s_fs = (nt_shader_t){0};
    s_ref_vs = (nt_shader_t){0};
    s_skin_vs = (nt_shader_t){0};
}

static bool bank_pipelines_ready(void) {
    if (g_nt_gfx.context_lost) {
        return false;
    }
    if (s_fs.id == 0U) {
        static char skin_vs_buf[8192];
        const int written = snprintf(skin_vs_buf, sizeof(skin_vs_buf), "%s%s%s", NT_LOCATIONS_GLSL, k_nt_skin_glsl, k_skin_vs_tail);
        if (written <= 0 || (size_t)written >= sizeof(skin_vs_buf)) {
            return false;
        }
        s_skin_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = skin_vs_buf, .label = "bank_probe_skin_vs"});
        s_ref_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = k_ref_vs_src, .label = "bank_probe_ref_vs"});
        s_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_fs_src, .label = "bank_probe_fs"});
        s_depth_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_depth_fs_src, .label = "bank_probe_depth_fs"});
        s_blit_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = k_depth_blit_vs_src, .label = "bank_probe_blit_vs"});
        s_blit_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = k_depth_blit_fs_src, .label = "bank_probe_blit_fs"});
        if (g_nt_gfx.context_lost || s_skin_vs.id == 0U || s_ref_vs.id == 0U || s_fs.id == 0U || s_depth_fs.id == 0U || s_blit_vs.id == 0U || s_blit_fs.id == 0U) {
            nt_test_skeletal_probe_on_restore();
            return false;
        }
        s_skin_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.vertex_shader = s_skin_vs, .fragment_shader = s_fs, .label = "browser/skeletal-bank-skin"});
        s_ref_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.vertex_shader = s_ref_vs, .fragment_shader = s_fs, .label = "browser/skeletal-bank-ref"});
        s_skin_depth_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.vertex_shader = s_skin_vs, .fragment_shader = s_depth_fs, .label = "browser/skeletal-depth-skin"});
        s_ref_depth_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.vertex_shader = s_ref_vs, .fragment_shader = s_depth_fs, .label = "browser/skeletal-depth-ref"});
        s_depth_blit_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.vertex_shader = s_blit_vs, .fragment_shader = s_blit_fs, .label = "browser/skeletal-depth-blit"});
        if (g_nt_gfx.context_lost || s_skin_pipeline.id == 0U || s_ref_pipeline.id == 0U || s_skin_depth_pipeline.id == 0U || s_ref_depth_pipeline.id == 0U || s_depth_blit_pipeline.id == 0U) {
            nt_test_skeletal_probe_on_restore();
            return false;
        }
        /* Linking takes at least a frame, so the app's resource step shows the names before a material needs them. */
        s_skin_vs_name = show_shader("browser/bank_skin.vert", s_skin_vs);
        s_ref_vs_name = show_shader("browser/bank_ref.vert", s_ref_vs);
        s_fs_name = show_shader("browser/bank.frag", s_fs);
        s_depth_fs_name = show_shader("browser/bank_depth.frag", s_depth_fs);
    }
    return nt_gfx_pipeline_ready(s_skin_pipeline) && nt_gfx_pipeline_ready(s_ref_pipeline) && nt_gfx_pipeline_ready(s_skin_depth_pipeline) && nt_gfx_pipeline_ready(s_ref_depth_pipeline) &&
           nt_gfx_pipeline_ready(s_depth_blit_pipeline);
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

static nt_instance_layout_t s_skin_layout;

static nt_render_item_t make_item_at(nt_mesh_t mesh, nt_material_t material, float x, float y) {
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
    return (nt_render_item_t){.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
}

static void fill_skin_instance(nt_skinned_mesh_instance_t *dst, float x, float y, const nt_deformation_binding_t *b) {
    const float world[16] = {0.42F, 0.0F, 0.0F, 0.0F, 0.0F, 0.42F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, x, y, 0.0F, 1.0F};
    nt_mesh_instance_world_rows(dst->world_rows, world);
    dst->skin_origins[0] = b->x0;
    dst->skin_origins[1] = b->y0;
    dst->skin_origins[2] = b->x1;
    dst->skin_origins[3] = b->y1;
    dst->skin_alpha = b->alpha;
    dst->color = 0xFFFFFFFFU;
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
    nt_mesh_renderer_init();
    s_skin_layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);
}

static void stop_modules(void) {
    s_skin_layout = (nt_instance_layout_t){0};
    nt_mesh_renderer_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
}

/* Bits 0..3: row-crossing (y0=0,y1=1,a=0.5), static 1-frame (y0=2), forward wrap (0.9+0.3->0.2), reverse wrap+clamp (0.1-0.25->0.85/0).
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
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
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

    const double fwd_t = nt_skeletal_advance_span(0.90, c_dyn.duration, 0.30, true).cur;
    const double rev_t = nt_skeletal_advance_span(0.10, c_dyn.duration, -0.25, true).cur;
    const double rev_clamp_t = nt_skeletal_advance_span(0.10, c_dyn.duration, -0.25, false).cur;

    const nt_deformation_binding_t b_row = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    const nt_deformation_binding_t b_st = nt_skeletal_bank_lookup(&bank, 1U, 0.0);
    const nt_deformation_binding_t b_fwd = nt_skeletal_bank_lookup(&bank, 0U, fwd_t);
    const nt_deformation_binding_t b_rev = nt_skeletal_bank_lookup(&bank, 0U, rev_t);
    const nt_deformation_binding_t b_clamp = nt_skeletal_bank_lookup(&bank, 0U, rev_clamp_t);

    const bool meta_row = b_row.y0 == 0U && b_row.y1 == 1U && fabsf(b_row.alpha - 0.5F) < 1e-4F;
    const bool meta_st = b_st.y0 == 2U && b_st.y1 == 2U && b_st.alpha == 0.0F;
    const bool meta_fwd = fwd_t >= 0.0 && fwd_t < c_dyn.duration && fabs(fwd_t - 0.20) < 1e-5;
    const bool meta_rev = rev_t >= 0.0 && rev_t < c_dyn.duration && fabs(rev_t - 0.85) < 1e-5 && rev_clamp_t == 0.0 && b_clamp.y0 == 0U && b_clamp.alpha == 0.0F;

    const nt_mesh_t skinned_mesh = make_probe_mesh(k_bar);
    const nt_material_t skin_mat =
        nt_material_create(&(nt_material_create_desc_t){.vertex_shader = s_skin_vs_name, .fragment_shader = s_fs_name, .state = {.cull_mode = NT_CULL_NONE}, .label = "bank_probe_skin"});
    const nt_material_t ref_mat =
        nt_material_create(&(nt_material_create_desc_t){.vertex_shader = s_ref_vs_name, .fragment_shader = s_fs_name, .state = {.cull_mode = NT_CULL_NONE}, .label = "bank_probe_ref"});

    static const float k_pos[4][2] = {{-0.48F, -0.48F}, {0.48F, -0.48F}, {-0.48F, 0.48F}, {0.48F, 0.48F}};
    const nt_deformation_binding_t binds[4] = {b_row, b_st, b_fwd, b_rev};
    uint32_t skin_off = 0U;
    nt_skinned_mesh_instance_t *skin_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, 4U * (uint32_t)sizeof(*skin_inst), 4U, &skin_off);
    for (uint32_t i = 0U; i < 4U; ++i) {
        fill_skin_instance(&skin_inst[i], k_pos[i][0], k_pos[i][1], &binds[i]);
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
    cpu_deform_pair(p0, p1, (float)(fwd_t * 3.0), rv[2]);
    cpu_deform_pair(p2, p3, (float)((rev_t * 3.0) - 2.0), rv[3]);

    nt_mesh_t ref_meshes[4];
    nt_render_item_t ref_items[4];
    for (uint32_t i = 0U; i < 4U; ++i) {
        ref_meshes[i] = make_probe_mesh(rv[i]);
        ref_items[i] = make_item_at(ref_meshes[i], ref_mat, k_pos[i][0], k_pos[i][1]);
    }
    nt_transform_comp_update();

    /* Pass 1: 4 skinned instances from 1 RGBA16F bank in 1 draw call. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    const uint64_t inst_before = g_nt_gfx.counters.instances;
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_mat, bank.texture, s_skin_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1), skin_off, 4U);
    const bool batched = nt_gfx_draw_calls(&g_nt_gfx.counters) == draws_before + 1U && g_nt_gfx.counters.instances == inst_before + 4U;
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read_actual = nt_gfx_read_pixels(target, 0, 0, BANK_RT_W, BANK_RT_H, s_actual, sizeof(s_actual));

    /* Pass 2: 4 independent CPU-deformed reference meshes. */
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, ref_items, 4U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read_expected = nt_gfx_read_pixels(target, 0, 0, BANK_RT_W, BANK_RT_H, s_expected, sizeof(s_expected));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);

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
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!bank_pipelines_ready()) {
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
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_end_frame();
    return mask;
}

static bool half_agrees_with_bg(const uint8_t actual[BANK_FRAME_BYTES], const uint8_t expected[BANK_FRAME_BYTES], bool right_half, uint8_t bg_r, uint8_t bg_a) {
    const uint32_t x0 = right_half ? BANK_HALF : 0U;
    const uint32_t x1 = right_half ? BANK_RT_W : BANK_HALF;
    uint32_t covered = 0U;
    uint32_t mismatched = 0U;
    for (uint32_t y = 0U; y < BANK_RT_H; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            const size_t off = (((size_t)y * BANK_RT_W) + x) * 4U;
            const bool a_bg = actual[off + 0U] == bg_r && actual[off + 3U] == bg_a;
            const bool e_bg = expected[off + 0U] == bg_r && expected[off + 3U] == bg_a;
            if (a_bg && e_bg) {
                continue;
            }
            covered++;
            if (channel_delta(actual[off + 0U], expected[off + 0U]) > 3U || channel_delta(actual[off + 1U], expected[off + 1U]) > 3U || channel_delta(actual[off + 2U], expected[off + 2U]) > 3U ||
                channel_delta(actual[off + 3U], expected[off + 3U]) > 3U) {
                mismatched++;
            }
        }
    }
    return covered >= 40U && mismatched <= (covered / 50U) + 2U;
}

static void make_v1_rig_views(nt_skeletal_skeleton_t *out_skel, nt_skin_binding_t *out_bind, nt_skeletal_clip_t *out_clip) {
    *out_skel = (nt_skeletal_skeleton_t){
        .rig_compat_id = (nt_hash64_t){.value = BANK_PROBE_RIG_ID},
        .parent = k_parent,
        .subtree_end = k_subtree_end,
        .joint_id = k_joint_id,
        .rest = k_rest,
        .joint_count = 3U,
    };
    *out_bind = (nt_skin_binding_t){
        .rig_compat_id = (nt_hash64_t){.value = BANK_PROBE_RIG_ID},
        .remap = k_remap,
        .inverse_bind = k_ib,
        .palette_count = 2U,
    };
    *out_clip = (nt_skeletal_clip_t){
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
}

static bool blit_depth_to_rt(nt_render_target_t color_rt, nt_texture_t depth_tex, uint8_t out_rgba[BANK_FRAME_BYTES]) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!nt_gfx_pipeline_ready(s_depth_blit_pipeline)) {
        nt_gfx_end_frame();
        return false;
    }
    const nt_vertex_input_t empty_vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    if (empty_vi.id == 0U) {
        nt_gfx_destroy_vertex_input(empty_vi);
        nt_gfx_end_frame();
        return false;
    }
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = color_rt, .clear_color = {0.0F, 0.0F, 0.0F, 1.0F}});
    nt_gfx_bind_pipeline(s_depth_blit_pipeline);
    nt_gfx_bind_vertex_input(empty_vi);
    const nt_gfx_texture_binding_t tb = {.name = nt_hash32_str("u_depth_tex"), .texture = depth_tex, .sampler = NT_SAMPLER_DEFAULT};
    nt_gfx_apply_texture_bindings(&tb, 1U);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool ok = nt_gfx_read_pixels(color_rt, 0, 0, BANK_RT_W, BANK_RT_H, out_rgba, BANK_FRAME_BYTES);
    nt_gfx_destroy_vertex_input(empty_vi);
    return ok;
}

/* Bits 0..1: color pass matches CPU-deformed reference for CPU palette (left) and RGBA16F bank (right).
 * Bits 2..3: sequential DEPTH24-only pass matches CPU-deformed depth for CPU (left) and Bank (right).
 * Bit 4: exactly 1 glTexSubImage2D upload across prepare + Depth pass + Color pass (0 extra uploads). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static uint32_t run_v1_multipass_probe(nt_render_target_t depth_rt, nt_texture_t depth_tex, nt_render_target_t color_rt) {
    nt_skeletal_skeleton_t skel;
    nt_skin_binding_t bind;
    nt_skeletal_clip_t clip;
    make_v1_rig_views(&skel, &bind, &clip);
    const nt_skeletal_clip_t *clips[1] = {&clip};

    nt_skeletal_gpu_t gpu = {0};
    nt_skeletal_gpu_init(&gpu, &(nt_skeletal_gpu_desc_t){.width = 16, .height = 2});
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 1U,
                                     .format = NT_TEXTURE_FORMAT_RGBA16F,
                                     .width = 12U,
                                     .fp16_tolerance = 0.002F,
                                     .label = "browser_mp_bank",
                                 });
    if (!nt_gfx_texture_ready(gpu.texture) || !nt_gfx_texture_ready(bank.texture)) {
        nt_skeletal_bank_shutdown(&bank);
        nt_skeletal_gpu_shutdown(&gpu);
        return 0U;
    }

    /* Prepare CPU (t=0.35) + Baked (t=0.5) bindings once for both passes. */
    nt_skeletal_mat34_t cpu_pal[2];
    cpu_palette_at(&skel, &bind, &clip, 0.35, cpu_pal);
    const uint32_t uploads_before = g_nt_gfx.counters.gl[NT_GFX_GL_glTexSubImage2D];
    nt_skeletal_gpu_begin_frame(&gpu);
    nt_deformation_binding_t b_cpu;
    nt_skeletal_mat34_t *slot = nt_skeletal_gpu_reserve(&gpu, bind.palette_count, &b_cpu);
    memcpy(slot, cpu_pal, sizeof(cpu_pal));
    nt_skeletal_gpu_flush(&gpu);
    const uint32_t uploads_after_flush = g_nt_gfx.counters.gl[NT_GFX_GL_glTexSubImage2D];
    const nt_deformation_binding_t b_baked = nt_skeletal_bank_lookup(&bank, 0U, 0.5);

    const nt_mesh_t skinned_mesh = make_probe_mesh(k_bar);
    const nt_material_t skin_depth_mat = nt_material_create(
        &(nt_material_create_desc_t){.vertex_shader = s_skin_vs_name, .fragment_shader = s_depth_fs_name, .state = {.depth_test = true, .depth_write = true, .cull_mode = NT_CULL_NONE}});
    const nt_material_t skin_color_mat =
        nt_material_create(&(nt_material_create_desc_t){.vertex_shader = s_skin_vs_name, .fragment_shader = s_fs_name, .state = {.depth_test = true, .depth_write = true, .cull_mode = NT_CULL_NONE}});
    const nt_material_t ref_depth_mat = nt_material_create(
        &(nt_material_create_desc_t){.vertex_shader = s_ref_vs_name, .fragment_shader = s_depth_fs_name, .state = {.depth_test = true, .depth_write = true, .cull_mode = NT_CULL_NONE}});
    const nt_material_t ref_color_mat =
        nt_material_create(&(nt_material_create_desc_t){.vertex_shader = s_ref_vs_name, .fragment_shader = s_fs_name, .state = {.depth_test = true, .depth_write = true, .cull_mode = NT_CULL_NONE}});

    /* Pack once into frame vertex stream and reuse across both DEPTH24 and Color passes. */
    uint32_t cpu_off = 0U;
    uint32_t baked_off = 0U;
    nt_skinned_mesh_instance_t *cpu_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, (uint32_t)sizeof(*cpu_inst), 4U, &cpu_off);
    nt_skinned_mesh_instance_t *baked_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, (uint32_t)sizeof(*baked_inst), 4U, &baked_off);
    fill_skin_instance(cpu_inst, -0.48F, 0.0F, &b_cpu);
    fill_skin_instance(baked_inst, 0.48F, 0.0F, &b_baked);
    const nt_buffer_t skin_vb = nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1);

    /* Reference meshes: CPU-deformed at t=0.35 (left) and bank pair p1/p2 alpha=0.5 (right). */
    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    cpu_palette_at(&skel, &bind, &clip, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &clip, 2.0 / 3.0, p2);
    bank_probe_vertex_t rv[2][BANK_VERTEX_COUNT];
    cpu_deform_pair(cpu_pal, cpu_pal, 0.0F, rv[0]);
    cpu_deform_pair(p1, p2, 0.5F, rv[1]);
    const nt_mesh_t ref_mesh_cpu = make_probe_mesh(rv[0]);
    const nt_mesh_t ref_mesh_baked = make_probe_mesh(rv[1]);
    const nt_render_item_t ref_d_items[2] = {
        make_item_at(ref_mesh_cpu, ref_depth_mat, -0.48F, 0.0F),
        make_item_at(ref_mesh_baked, ref_depth_mat, 0.48F, 0.0F),
    };
    const nt_entity_t er_cpu = {.id = ref_d_items[0].entity};
    const nt_entity_t er_baked = {.id = ref_d_items[1].entity};
    nt_transform_comp_update();

    /* Sequential Pass 1 (DEPTH24-only) -> Pass 2 (Color) reusing exact same prepared bindings. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = depth_rt, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_depth_mat, b_cpu.texture, s_skin_layout, skin_vb, cpu_off, 1U);
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_depth_mat, b_baked.texture, s_skin_layout, skin_vb, baked_off, 1U);
    nt_gfx_end_pass();

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = color_rt, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_color_mat, b_cpu.texture, s_skin_layout, skin_vb, cpu_off, 1U);
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_color_mat, b_baked.texture, s_skin_layout, skin_vb, baked_off, 1U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const uint32_t uploads_after_passes = g_nt_gfx.counters.gl[NT_GFX_GL_glTexSubImage2D];
    const bool read_ac = nt_gfx_read_pixels(color_rt, 0, 0, BANK_RT_W, BANK_RT_H, s_actual, sizeof(s_actual));
    const bool read_ad = blit_depth_to_rt(color_rt, depth_tex, s_actual_depth);

    /* Reference Depth -> Color passes. */
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = depth_rt, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, ref_d_items, 2U);
    nt_gfx_end_pass();

    *nt_material_comp_handle(er_cpu) = ref_color_mat;
    *nt_material_comp_handle(er_baked) = ref_color_mat;
    const nt_render_item_t ref_c_items[2] = {
        {.entity = er_cpu.id, .batch_key = nt_mesh_renderer_batch_key(ref_color_mat, ref_mesh_cpu)},
        {.entity = er_baked.id, .batch_key = nt_mesh_renderer_batch_key(ref_color_mat, ref_mesh_baked)},
    };
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = color_rt, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, ref_c_items, 2U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read_ec = nt_gfx_read_pixels(color_rt, 0, 0, BANK_RT_W, BANK_RT_H, s_expected, sizeof(s_expected));
    const bool read_ed = blit_depth_to_rt(color_rt, depth_tex, s_expected_depth);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);

    uint32_t mask = 0U;
    if (read_ac && read_ec) {
        if (half_agrees_with_bg(s_actual, s_expected, false, 0U, 0U)) {
            mask |= 1U << 0U;
        }
        if (half_agrees_with_bg(s_actual, s_expected, true, 0U, 0U)) {
            mask |= 1U << 1U;
        }
    }
    if (read_ad && read_ed) {
        /* Cleared depth=1.0 blits to (255,255,255,255). */
        if (half_agrees_with_bg(s_actual_depth, s_expected_depth, false, 255U, 255U)) {
            mask |= 1U << 2U;
        }
        if (half_agrees_with_bg(s_actual_depth, s_expected_depth, true, 255U, 255U)) {
            mask |= 1U << 3U;
        }
    }
    if (uploads_after_flush == uploads_before + 1U && uploads_after_passes == uploads_after_flush) {
        mask |= 1U << 4U;
    }

    nt_gfx_deactivate_mesh(ref_mesh_baked.id);
    nt_gfx_deactivate_mesh(ref_mesh_cpu.id);
    nt_gfx_deactivate_mesh(skinned_mesh.id);
    nt_material_destroy(ref_color_mat);
    nt_material_destroy(ref_depth_mat);
    nt_material_destroy(skin_color_mat);
    nt_material_destroy(skin_depth_mat);
    nt_skeletal_bank_shutdown(&bank);
    nt_skeletal_gpu_shutdown(&gpu);
    return mask;
}

NT_TEST_KEEPALIVE uint32_t nt_test_skeletal_v1_multipass_probe(void) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!bank_pipelines_ready()) {
        nt_gfx_end_frame();
        return BANK_PROBE_NOT_READY;
    }
    const nt_texture_t depth_only_tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = BANK_RT_W,
        .height = BANK_RT_H,
        .format = NT_TEXTURE_FORMAT_DEPTH24,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
    });
    const nt_render_target_t depth_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = depth_only_tex, .label = "skeletal_mp_depth"});
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = BANK_RT_W, .height = BANK_RT_H, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_texture_t color_depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = BANK_RT_W, .height = BANK_RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24});
    const nt_render_target_t color_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .depth = color_depth, .label = "skeletal_mp_color"});
    uint32_t mask = 0U;
    if (nt_gfx_render_target_valid(depth_rt) && nt_gfx_render_target_valid(color_rt)) {
        start_modules();
        mask = run_v1_multipass_probe(depth_rt, depth_only_tex, color_rt);
        stop_modules();
    }
    nt_gfx_destroy_render_target(color_rt);
    nt_gfx_destroy_texture(color_depth);
    nt_gfx_destroy_texture(color);
    nt_gfx_destroy_render_target(depth_rt);
    nt_gfx_destroy_texture(depth_only_tex);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_end_frame();
    return mask;
}

/* Persistent skeletal_gpu + skeletal_bank state across browser WEBGL_lose_context -> restoreContext. */
static nt_skeletal_gpu_t s_restore_gpu;
static nt_skeletal_bank_t s_restore_bank;
static bool s_restore_active;

static uint32_t verify_restore_render(nt_render_target_t target) {
    nt_skeletal_skeleton_t skel;
    nt_skin_binding_t bind;
    nt_skeletal_clip_t clip;
    make_v1_rig_views(&skel, &bind, &clip);

    nt_skeletal_mat34_t cpu_pal[2];
    cpu_palette_at(&skel, &bind, &clip, 0.35, cpu_pal);
    nt_skeletal_gpu_begin_frame(&s_restore_gpu);
    nt_deformation_binding_t b_cpu;
    nt_skeletal_mat34_t *slot = nt_skeletal_gpu_reserve(&s_restore_gpu, bind.palette_count, &b_cpu);
    memcpy(slot, cpu_pal, sizeof(cpu_pal));
    nt_skeletal_gpu_flush(&s_restore_gpu);
    const nt_deformation_binding_t b_baked = nt_skeletal_bank_lookup(&s_restore_bank, 0U, 0.5);

    const nt_mesh_t skinned_mesh = make_probe_mesh(k_bar);
    const nt_material_t skin_mat = nt_material_create(&(nt_material_create_desc_t){.vertex_shader = s_skin_vs_name, .fragment_shader = s_fs_name, .state = {.cull_mode = NT_CULL_NONE}});
    const nt_material_t ref_mat = nt_material_create(&(nt_material_create_desc_t){.vertex_shader = s_ref_vs_name, .fragment_shader = s_fs_name, .state = {.cull_mode = NT_CULL_NONE}});
    uint32_t cpu_off = 0U;
    uint32_t baked_off = 0U;
    nt_skinned_mesh_instance_t *cpu_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, (uint32_t)sizeof(*cpu_inst), 4U, &cpu_off);
    nt_skinned_mesh_instance_t *baked_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, (uint32_t)sizeof(*baked_inst), 4U, &baked_off);
    fill_skin_instance(cpu_inst, -0.48F, 0.0F, &b_cpu);
    fill_skin_instance(baked_inst, 0.48F, 0.0F, &b_baked);
    const nt_buffer_t skin_vb = nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1);

    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    cpu_palette_at(&skel, &bind, &clip, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &clip, 2.0 / 3.0, p2);
    bank_probe_vertex_t rv[2][BANK_VERTEX_COUNT];
    cpu_deform_pair(cpu_pal, cpu_pal, 0.0F, rv[0]);
    cpu_deform_pair(p1, p2, 0.5F, rv[1]);
    const nt_mesh_t rm0 = make_probe_mesh(rv[0]);
    const nt_mesh_t rm1 = make_probe_mesh(rv[1]);
    const nt_render_item_t ref_items[2] = {
        make_item_at(rm0, ref_mat, -0.48F, 0.0F),
        make_item_at(rm1, ref_mat, 0.48F, 0.0F),
    };
    nt_transform_comp_update();

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_mat, b_cpu.texture, s_skin_layout, skin_vb, cpu_off, 1U);
    nt_mesh_renderer_draw_skinned(skinned_mesh, skin_mat, b_baked.texture, s_skin_layout, skin_vb, baked_off, 1U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read_a = nt_gfx_read_pixels(target, 0, 0, BANK_RT_W, BANK_RT_H, s_actual, sizeof(s_actual));

    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, ref_items, 2U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read_e = nt_gfx_read_pixels(target, 0, 0, BANK_RT_W, BANK_RT_H, s_expected, sizeof(s_expected));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);

    uint32_t mask = 0U;
    if (read_a && read_e) {
        if (half_agrees_with_bg(s_actual, s_expected, false, 0U, 0U)) {
            mask |= 1U << 0U;
        }
        if (half_agrees_with_bg(s_actual, s_expected, true, 0U, 0U)) {
            mask |= 1U << 1U;
        }
    }
    nt_gfx_deactivate_mesh(rm1.id);
    nt_gfx_deactivate_mesh(rm0.id);
    nt_gfx_deactivate_mesh(skinned_mesh.id);
    nt_material_destroy(ref_mat);
    nt_material_destroy(skin_mat);
    return mask;
}

/* step=0: init gpu + bank and verify baseline (returns 0x03).
 * step=1: after browser WEBGL_lose_context + restoreContext, verify old handles are unready,
 *         call restore_gpu + rebake, verify new IDs + rendered pixels (returns 0x0f).
 * step=2: shutdown persistent gpu + bank (returns 1). */
NT_TEST_KEEPALIVE uint32_t nt_test_skeletal_v1_restore_probe(int step) {
    if (step == 2) {
        if (s_restore_active) {
            nt_skeletal_bank_shutdown(&s_restore_bank);
            nt_skeletal_gpu_shutdown(&s_restore_gpu);
            s_restore_active = false;
        }
        return 1U;
    }
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!bank_pipelines_ready()) {
        nt_gfx_end_frame();
        return BANK_PROBE_NOT_READY;
    }
    nt_skeletal_skeleton_t skel;
    nt_skin_binding_t bind;
    nt_skeletal_clip_t clip;
    make_v1_rig_views(&skel, &bind, &clip);
    const nt_skeletal_clip_t *clips[1] = {&clip};

    bool restore_replaced = true;
    if (step == 0) {
        if (s_restore_active) {
            nt_skeletal_bank_shutdown(&s_restore_bank);
            nt_skeletal_gpu_shutdown(&s_restore_gpu);
        }
        nt_skeletal_gpu_init(&s_restore_gpu, &(nt_skeletal_gpu_desc_t){.width = 16, .height = 2});
        nt_skeletal_bank_bake(&s_restore_bank, &(nt_skeletal_bank_desc_t){
                                                   .skeleton = &skel,
                                                   .binding = &bind,
                                                   .clips = clips,
                                                   .clip_count = 1U,
                                                   .format = NT_TEXTURE_FORMAT_RGBA16F,
                                                   .width = 12U,
                                                   .fp16_tolerance = 0.002F,
                                                   .label = "browser_restore_bank",
                                               });
        s_restore_active = true;
    } else if (step == 1 && s_restore_active) {
        const nt_texture_t prev_gpu = s_restore_gpu.texture;
        const nt_texture_t prev_bank = s_restore_bank.texture;
        const bool were_lost = !nt_gfx_texture_ready(prev_gpu) && !nt_gfx_texture_ready(prev_bank);
        nt_skeletal_gpu_restore_gpu(&s_restore_gpu);
        nt_skeletal_bank_bake(&s_restore_bank, &(nt_skeletal_bank_desc_t){
                                                   .skeleton = &skel,
                                                   .binding = &bind,
                                                   .clips = clips,
                                                   .clip_count = 1U,
                                                   .format = NT_TEXTURE_FORMAT_RGBA16F,
                                                   .width = 12U,
                                                   .fp16_tolerance = 0.002F,
                                                   .label = "browser_restore_bank",
                                               });
        restore_replaced = were_lost && s_restore_gpu.texture.id != prev_gpu.id && s_restore_bank.texture.id != prev_bank.id;
    }

    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = BANK_RT_W, .height = BANK_RT_H, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = BANK_RT_W, .height = BANK_RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .depth = depth, .label = "skeletal_restore_probe"});
    uint32_t mask = 0U;
    if (nt_gfx_render_target_valid(target) && s_restore_active && restore_replaced) {
        const bool gpu_ok = nt_gfx_texture_ready(s_restore_gpu.texture);
        const bool bank_ok = nt_gfx_texture_ready(s_restore_bank.texture);
        if (gpu_ok && bank_ok) {
            start_modules();
            const uint32_t render_mask = verify_restore_render(target);
            stop_modules();
            mask = (step == 0) ? render_mask : (1U | (1U << 1U) | (render_mask << 2U));
        }
    }
    nt_gfx_destroy_render_target(target);
    nt_gfx_destroy_texture(depth);
    nt_gfx_destroy_texture(color);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_end_frame();
    return mask;
}
