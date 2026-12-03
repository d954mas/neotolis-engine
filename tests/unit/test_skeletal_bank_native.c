/* Real-GL proof for nt_skeletal_bank (RGBA32F and RGBA16F) rendered through skin.glsl. */

#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal_bank/nt_skeletal_bank.h"
#include "skin_comp/nt_skin_comp.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "transform_comp/nt_transform_comp.h"
#include "window/nt_window.h"

#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_vertex_locations.h"
#include "unity.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

enum { RT_W = 96, RT_H = 96, VERTEX_COUNT = 4, FRAME_BYTES = RT_W * RT_H * 4 };
#define BANK_RIG_ID UINT64_C(0x13572468ACE0BDF1)

typedef struct {
    float position[3];
    float normal[3];
    float tangent[4];
    uint8_t joints[4];
    uint8_t weights[4];
} test_vertex_t;

_Static_assert(sizeof(test_vertex_t) == 48, "native bank test vertex must stay tightly packed");

static const uint16_t k_indices[6] = {0, 1, 2, 0, 2, 3};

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
static nt_program_t s_skin_program;
static nt_program_t s_ref_program;
static nt_skeletal_bank_t s_bank;
static nt_skeletal_bank_clip_t s_bank_clips[2];
static uint8_t s_actual[FRAME_BYTES];
static uint8_t s_expected[FRAME_BYTES];
static bool s_initialized;

static bool read_text(const char *path, char **out_text) {
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) {
            (void)fclose(file);
        }
        return false;
    }
    const long end = ftell(file);
    if (end < 0 || fseek(file, 0, SEEK_SET) != 0) {
        (void)fclose(file);
        return false;
    }
    const size_t size = (size_t)end;
    char *text = (char *)malloc(size + 1U);
    if (text == NULL) {
        (void)fclose(file);
        return false;
    }
    const bool ok = fread(text, 1, size, file) == size;
    (void)fclose(file);
    if (!ok) {
        free(text);
        return false;
    }
    text[size] = '\0';
    *out_text = text;
    return true;
}

static char *expand_locations(char *source) {
    static const char include[] = "#include \"" NT_LOCATIONS_GLSL_INCLUDE "\"";
    for (char *at = strstr(source, include); at != NULL; at = strstr(at, include)) {
        memset(at, ' ', sizeof(include) - 1U);
    }
    const size_t head = sizeof(NT_LOCATIONS_GLSL) - 1U;
    const size_t body = strlen(source);
    char *expanded = (char *)malloc(head + body + 1U);
    if (expanded != NULL) {
        memcpy(expanded, NT_LOCATIONS_GLSL, head);
        memcpy(expanded + head, source, body + 1U);
    }
    free(source);
    return expanded;
}

static bool compose_skin_vertex_source(char **out_source) {
    static const char marker[] = "#include \"../../assets/shaders/common/skin.glsl\"";
    static const char pragma[] = "#pragma once";
    char *fixture = NULL;
    char *skin = NULL;
    if (!read_text("tests/fixtures/skinned_mesh_renderer_native.vert", &fixture) || !read_text("assets/shaders/common/skin.glsl", &skin)) {
        free(fixture);
        free(skin);
        return false;
    }
    const char *insert = strstr(fixture, marker);
    const char *line_end = strchr(skin, '\n');
    const bool valid = insert != NULL && strstr(insert + sizeof(marker) - 1U, marker) == NULL && strncmp(skin, pragma, sizeof(pragma) - 1U) == 0 && line_end != NULL;
    if (!valid) {
        free(fixture);
        free(skin);
        return false;
    }
    const char *body = line_end + 1;
    const size_t prefix_size = (size_t)(insert - fixture);
    const size_t suffix_size = strlen(insert + sizeof(marker) - 1U);
    const size_t body_size = strlen(body);
    char *combined = (char *)malloc(prefix_size + body_size + suffix_size + 1U);
    if (combined == NULL) {
        free(fixture);
        free(skin);
        return false;
    }
    memcpy(combined, fixture, prefix_size);
    // NOLINTNEXTLINE(bugprone-not-null-terminated-result)
    memcpy(combined + prefix_size, body, body_size);
    memcpy(combined + prefix_size + body_size, insert + sizeof(marker) - 1U, suffix_size + 1U);
    free(fixture);
    free(skin);
    *out_source = expand_locations(combined);
    return *out_source != NULL;
}

static nt_mesh_t make_mesh(const test_vertex_t vertices[VERTEX_COUNT]) {
    enum { STREAM_COUNT = 5, VERTEX_BYTES = VERTEX_COUNT * (int)sizeof(test_vertex_t), INDEX_BYTES = (int)sizeof(k_indices) };
    uint8_t blob[sizeof(NtMeshAssetHeader) + (STREAM_COUNT * sizeof(NtStreamDesc)) + VERTEX_BYTES + INDEX_BYTES];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *header = (NtMeshAssetHeader *)(void *)blob;
    header->magic = NT_MESH_MAGIC;
    header->version = NT_MESH_VERSION;
    header->stream_count = STREAM_COUNT;
    header->index_type = 1;
    header->vertex_count = VERTEX_COUNT;
    header->index_count = 6;
    header->vertex_data_size = VERTEX_BYTES;
    header->index_data_size = INDEX_BYTES;

    NtStreamDesc *streams = (NtStreamDesc *)(void *)(blob + sizeof(*header));
    streams[0] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_POSITION};
    streams[1] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_NORMAL};
    streams[2] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 4, .location = NT_LOC_TANGENT};
    streams[3] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .location = NT_LOC_JOINTS};
    streams[4] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .normalized = 1, .location = NT_LOC_WEIGHTS};
    uint8_t *vertex_bytes = blob + sizeof(*header) + (STREAM_COUNT * sizeof(*streams));
    memcpy(vertex_bytes, vertices, VERTEX_BYTES);
    memcpy(vertex_bytes + VERTEX_BYTES, k_indices, INDEX_BYTES);
    return (nt_mesh_t){.id = nt_gfx_activate_mesh(blob, sizeof(blob))};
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

static void render_single(nt_entity_t entity, nt_material_t material, nt_mesh_t mesh, bool skinned, uint8_t out[FRAME_BYTES]) {
    const nt_render_item_t item = {.entity = entity.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_target, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    if (skinned) {
        nt_mesh_renderer_draw_list_skinned(NT_GFX_FRAME_VERTEX, &item, 1U);
    } else {
        nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &item, 1U);
    }
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(s_target, 0, 0, RT_W, RT_H, out, FRAME_BYTES);
    nt_gfx_begin_frame();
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

static nt_entity_t make_entity(nt_mesh_t mesh, nt_material_t material, const nt_deformation_binding_t *binding) {
    const nt_entity_t e = nt_entity_create();
    TEST_ASSERT_TRUE(nt_transform_comp_add(e));
    TEST_ASSERT_TRUE(nt_mesh_comp_add(e));
    TEST_ASSERT_TRUE(nt_material_comp_add(e));
    TEST_ASSERT_TRUE(nt_drawable_comp_add(e));
    *nt_mesh_comp_handle(e) = mesh;
    *nt_material_comp_handle(e) = material;
    nt_drawable_comp_set_color(e, 0xFFFFFFFFU);
    if (binding != NULL) {
        TEST_ASSERT_TRUE(nt_skin_comp_add(e));
        *nt_skin_comp_handle(e) = *binding;
    }
    nt_transform_comp_update();
    return e;
}

void setUp(void) {
    char *skin_source = NULL;
    char *ref_source = NULL;
    char *frag_source = NULL;
    nt_hash_init(&(nt_hash_desc_t){0});
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 8, .max_buffers = 32, .max_textures = 16, .max_meshes = 16, .max_vertex_inputs = 64, .max_render_targets = 4));
    nt_gfx_begin_frame();
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 32});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 32});
    nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = 32});
    nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = 32});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 32});
    nt_skin_comp_init(&(nt_skin_comp_desc_t){.capacity = 32});
    nt_material_init(&(nt_material_desc_t){.max_materials = 16});
    s_initialized = true;
    nt_mesh_renderer_init();

    bool ok = compose_skin_vertex_source(&skin_source) && read_text("tests/fixtures/skinned_mesh_renderer_reference_native.vert", &ref_source) &&
              read_text("tests/fixtures/skinned_mesh_renderer_native.frag", &frag_source);
    if (ok) {
        ref_source = expand_locations(ref_source);
        ok = ref_source != NULL;
    }
    if (!ok) {
        free(skin_source);
        free(ref_source);
        free(frag_source);
    }
    TEST_ASSERT_TRUE_MESSAGE(ok, "failed to load native skeletal bank shader fixtures");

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
    nt_skeletal_bank_shutdown(&s_bank);
    nt_mesh_renderer_shutdown();
    nt_material_shutdown();
    nt_skin_comp_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_resource_shutdown();
    if (s_target.id != 0U) {
        nt_gfx_destroy_render_target(s_target);
    }
    nt_gfx_destroy_program(s_ref_program);
    nt_gfx_destroy_program(s_skin_program);
    nt_gfx_destroy_shader(s_fs);
    nt_gfx_destroy_shader(s_ref_vs);
    nt_gfx_destroy_shader(s_skin_vs);
    s_target = (nt_render_target_t){0};
    s_ref_program = (nt_program_t){0};
    s_skin_program = (nt_program_t){0};
    s_fs = (nt_shader_t){0};
    s_ref_vs = (nt_shader_t){0};
    s_skin_vs = (nt_shader_t){0};
    nt_gfx_shutdown();
    nt_hash_shutdown();
    s_initialized = false;
}

static void compare_all_probes(nt_entity_t e_skin, nt_mesh_t skinned_mesh, nt_entity_t e_ref, nt_mesh_t ref_mesh, const nt_material_t skin_mats[3], const nt_material_t ref_mats[3]) {
    /* Probe modes 0 (position), 1 (normal), 2 (tangent) verify all 3 matrix rows and linear basis. */
    for (uint32_t mode = 0U; mode < 3U; ++mode) {
        *nt_material_comp_handle(e_skin) = skin_mats[mode];
        *nt_material_comp_handle(e_ref) = ref_mats[mode];
        render_single(e_skin, skin_mats[mode], skinned_mesh, true, s_actual);
        render_single(e_ref, ref_mats[mode], ref_mesh, false, s_expected);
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
        .clip_storage = s_bank_clips,
        .clip_count = 2U,
        .format = format,
        .width = 12U, /* fpr = 2 -> frames 1 and 2 cross row 0 -> row 1 */
        .fp16_tolerance = 0.002F,
    };

    nt_skeletal_bank_bake(&s_bank, &desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(s_bank.texture));

    const nt_mesh_t skinned_mesh = make_mesh(k_bar);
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
    const nt_entity_t e_skin = make_entity(skinned_mesh, skin_mats[0], &b_mid);

    nt_skeletal_mat34_t p1[2];
    nt_skeletal_mat34_t p2[2];
    cpu_palette_at(&skel, &bind, &c0, 1.0 / 3.0, p1);
    cpu_palette_at(&skel, &bind, &c0, 2.0 / 3.0, p2);
    test_vertex_t ref_verts[VERTEX_COUNT];
    cpu_deform_pair(p1, p2, 0.5F, ref_verts);
    const nt_mesh_t ref_mesh_mid = make_mesh(ref_verts);
    const nt_entity_t e_ref_mid = make_entity(ref_mesh_mid, ref_mats[0], NULL);
    compare_all_probes(e_skin, skinned_mesh, e_ref_mid, ref_mesh_mid, skin_mats, ref_mats);

    /* 2. Static clip (sample_count == 1) on row 2 across all 3 probes. */
    const nt_deformation_binding_t b_st = nt_skeletal_bank_lookup(&s_bank, 1U, 0.0);
    TEST_ASSERT_EQUAL_UINT16(2U, b_st.y0);
    *nt_skin_comp_handle(e_skin) = b_st;

    nt_skeletal_mat34_t p_st[2];
    cpu_palette_at(&skel, &bind, &c1, 0.0, p_st);
    cpu_deform_pair(p_st, p_st, 0.0F, ref_verts);
    const nt_mesh_t ref_mesh_st = make_mesh(ref_verts);
    const nt_entity_t e_ref_st = make_entity(ref_mesh_st, ref_mats[0], NULL);
    compare_all_probes(e_skin, skinned_mesh, e_ref_st, ref_mesh_st, skin_mats, ref_mats);

    /* 3. Rebake with swapped clip order {c1, c0} replaces texture and shifts c0 to first_frame = 1; verify against explicit CPU refs. */
    const nt_texture_t before_tex = s_bank.texture;
    const nt_skeletal_clip_t *swapped[2] = {&c1, &c0};
    nt_skeletal_bank_desc_t desc_swapped = desc;
    desc_swapped.clips = swapped;
    nt_skeletal_bank_bake(&s_bank, &desc_swapped);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(s_bank.texture));
    TEST_ASSERT_NOT_EQUAL_UINT32(before_tex.id, s_bank.texture.id);
    *nt_skin_comp_handle(e_skin) = nt_skeletal_bank_lookup(&s_bank, 0U, 0.0);
    compare_all_probes(e_skin, skinned_mesh, e_ref_st, ref_mesh_st, skin_mats, ref_mats);
    *nt_skin_comp_handle(e_skin) = nt_skeletal_bank_lookup(&s_bank, 1U, 0.5);
    compare_all_probes(e_skin, skinned_mesh, e_ref_mid, ref_mesh_mid, skin_mats, ref_mats);

    nt_skeletal_bank_shutdown(&s_bank);
}

static void test_bank_rgba32f_row_crossing_and_static_and_rebake_match_cpu(void) { verify_bank_format_on_gpu(NT_TEXTURE_FORMAT_RGBA32F); }

static void test_bank_rgba16f_row_crossing_and_static_and_rebake_match_cpu(void) { verify_bank_format_on_gpu(NT_TEXTURE_FORMAT_RGBA16F); }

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
    const int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
