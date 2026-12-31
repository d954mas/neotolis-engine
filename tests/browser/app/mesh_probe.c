#include "color/nt_color.h"
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_vertex_locations.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "transform_comp/nt_transform_comp.h"
#include "window/nt_window.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define NT_TEST_KEEPALIVE EMSCRIPTEN_KEEPALIVE
#else
#define NT_TEST_KEEPALIVE
#endif

/* WebGL2 proof of the mesh renderer's instance layouts: per-instance RGBA8 color at the
 * struct offsets, stride stepping inside one run, and a shader that does not read color. */

enum { RT_W = 64, RT_H = 64 };

uint32_t nt_test_mesh_color_probe(void);

#define MESH_PROBE_NOT_READY 0x80000000U /* programs still linking: the spec polls again */

/* Both renderers share the instance head, so the skinned probe reads the same locations. */
#define MESH_PROBE_VS_HEAD                                                                                                                                                                             \
    NT_LOCATIONS_GLSL                                                                                                                                                                                  \
    "precision highp float;\n"                                                                                                                                                                         \
    "layout(location = NT_LOC_POSITION) in vec3 a_position;\n"                                                                                                                                         \
    "layout(location = NT_INST_LOC_WORLD_ROW0) in vec4 a_world_row0;\n"                                                                                                                                \
    "layout(location = NT_INST_LOC_WORLD_ROW1) in vec4 a_world_row1;\n"                                                                                                                                \
    "layout(location = NT_INST_LOC_WORLD_ROW2) in vec4 a_world_row2;\n"                                                                                                                                \
    "out mediump vec4 v_color;\n"                                                                                                                                                                      \
    "vec4 world_position() { vec4 p = vec4(a_position, 1.0); return vec4(dot(a_world_row0, p), dot(a_world_row1, p), dot(a_world_row2, p), 1.0); }\n"

static const char *s_mesh_vs_src = MESH_PROBE_VS_HEAD "layout(location = NT_INST_LOC_COLOR) in vec4 a_color;\n"
                                                      "void main() { gl_Position = world_position(); v_color = a_color; }\n";
static const char *s_colorless_vs_src = MESH_PROBE_VS_HEAD "void main() { gl_Position = world_position(); v_color = vec4(0.0, 1.0, 0.0, 1.0); }\n";
static const char *s_skinned_vs_src = MESH_PROBE_VS_HEAD "layout(location = NT_INST_LOC_COLOR) in vec4 a_color;\n"
                                                         "void main() { gl_Position = world_position(); v_color = a_color; }\n";
static const char *s_fs_src = "precision mediump float;\n"
                              "in vec4 v_color;\n"
                              "out vec4 frag_color;\n"
                              "void main() { frag_color = v_color; }\n";

enum { PROBE_MESH, PROBE_COLORLESS, PROBE_SKINNED, PROBE_PIPELINE_COUNT };
static const char *const *const s_vs_src[PROBE_PIPELINE_COUNT] = {&s_mesh_vs_src, &s_colorless_vs_src, &s_skinned_vs_src};

/* Linking is asynchronous: pipelines persist across calls and the spec polls until they are ready. */
static nt_shader_t s_vs[PROBE_PIPELINE_COUNT];
static nt_shader_t s_fs;
static nt_pipeline_t s_pipeline[PROBE_PIPELINE_COUNT]; /* the state of the materials below */
/* The materials take the stages by name. */
static nt_resource_t s_vs_name[PROBE_PIPELINE_COUNT];
static nt_resource_t s_fs_name;

static nt_resource_t show_shader(const char *name, nt_shader_t shader) {
    const nt_resource_t res = nt_resource_declare(nt_hash64_str(name), NT_ASSET_SHADER_CODE);
    nt_resource_bind(res, shader.id);
    return res;
}

static bool pipelines_ready(void) {
    static const char *const labels[] = {"browser/mesh-color", "browser/mesh-colorless", "browser/skinned-color"};
    if (s_fs.id == 0) {
        s_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = s_fs_src, .label = "mesh_color_probe_fs"});
        /* Linking takes at least a frame, so the app's resource step shows the names before a material needs them. */
        s_fs_name = show_shader("mesh_color_probe.frag", s_fs);
        for (uint32_t i = 0; i < PROBE_PIPELINE_COUNT; i++) {
            s_vs[i] = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = *s_vs_src[i], .label = "mesh_color_probe_vs"});
            s_vs_name[i] = show_shader(labels[i], s_vs[i]);
            s_pipeline[i] = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.vertex_shader = s_vs[i], .fragment_shader = s_fs, .label = labels[i]});
        }
    }
    bool ready = true;
    for (uint32_t i = 0; i < PROBE_PIPELINE_COUNT; i++) {
        ready = ready && nt_gfx_pipeline_ready(s_pipeline[i]);
    }
    return ready;
}

/* A 0.4 x 0.4 quad around the origin, one float3 position stream. */
static nt_mesh_t make_quad(void) {
    static const float verts[12] = {-0.2F, -0.2F, 0.0F, 0.2F, -0.2F, 0.0F, 0.2F, 0.2F, 0.0F, -0.2F, 0.2F, 0.0F};
    static const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + sizeof(verts) + sizeof(indices)];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 1;
    hdr->index_type = NT_INDEX_UINT16;
    hdr->vertex_count = 4;
    hdr->index_count = 6;
    hdr->vertex_data_size = sizeof(verts);
    hdr->index_data_size = sizeof(indices);
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd->type = NT_STREAM_FLOAT32;
    sd->count = 3;
    sd->location = NT_LOC_POSITION;
    memcpy(blob + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc), verts, sizeof(verts));
    memcpy(blob + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + sizeof(verts), indices, sizeof(indices));
    return (nt_mesh_t){.id = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob))};
}

static nt_material_t make_material(uint32_t probe) {
    nt_material_create_desc_t desc = {
        .vertex_shader = s_vs_name[probe],
        .fragment_shader = s_fs_name,
        .state = {.cull_mode = NT_CULL_NONE},
        .label = "mesh_color_probe",
    };
    return nt_material_create(&desc);
}

static nt_render_item_t make_item(nt_mesh_t mesh, nt_material_t material, float x, float y, uint32_t color) {
    nt_entity_t entity = nt_entity_create();
    nt_transform_comp_add(entity);
    nt_mesh_comp_add(entity);
    nt_material_comp_add(entity);
    nt_drawable_comp_add(entity);
    *nt_mesh_comp_handle(entity) = mesh;
    *nt_material_comp_handle(entity) = material;
    nt_drawable_comp_set_color(entity, color);
    nt_transform_comp_set_position(entity, x, y, 0.0F);
    return (nt_render_item_t){.entity = entity.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
}

/* nt_gfx_read_pixels rows start at the top: ndc (x, y) maps to pixel ((x + 1) * 32, (1 - y) * 32). */
static bool pixel_is(const uint8_t *frame, float x, float y, uint32_t rgba) {
    const size_t row = (size_t)((1.0F - y) * (0.5F * (float)RT_H));
    const size_t column = (size_t)((x + 1.0F) * (0.5F * (float)RT_W));
    const uint8_t *pixel = &frame[((row * RT_W) + column) * 4U];
    for (uint32_t c = 0; c < 4; c++) {
        const int delta = (int)pixel[c] - (int)((rgba >> (8U * c)) & 0xFFU);
        if (delta < -1 || delta > 1) {
            return false;
        }
    }
    return true;
}

static nt_instance_layout_t s_skin_layout;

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

/* Bit 0: tinted mesh instance; 1: white mesh instance of the same run; 2: mesh shader without
 * a_color; 3: tinted skinned instance (another tint, so the rows cannot stand in for each other);
 * 4: white skinned instance of the same run; 5: each draw call batched as expected. */
static uint32_t draw_and_check(nt_render_target_t target, nt_texture_t deformation) {
    const uint32_t tint = nt_color_pack((const float[4]){0.1F, 0.2F, 0.3F, 0.5F}); /* alpha 128: blending is off, so it reaches the target */
    const uint32_t skinned_tint = nt_color_pack((const float[4]){0.3F, 0.2F, 0.1F, 0.5F});
    nt_mesh_t quad = make_quad();
    nt_material_t mesh_material = make_material(PROBE_MESH);
    nt_material_t colorless_material = make_material(PROBE_COLORLESS);
    nt_material_t skinned_material = make_material(PROBE_SKINNED);
    const nt_render_item_t mesh_items[2] = {make_item(quad, mesh_material, -0.5F, 0.5F, tint), make_item(quad, mesh_material, 0.5F, 0.5F, 0xFFFFFFFFU)};
    const nt_render_item_t colorless_item = make_item(quad, colorless_material, 0.0F, 0.0F, tint);
    nt_transform_comp_update();

    uint32_t skin_off = 0U;
    nt_skinned_mesh_instance_t *skin_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, 2U * (uint32_t)sizeof(*skin_inst), 4U, &skin_off);
    static const float w0[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5F, -0.5F, 0, 1};
    static const float w1[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5F, -0.5F, 0, 1};
    skin_inst[0] = (nt_skinned_mesh_instance_t){.color = skinned_tint};
    skin_inst[1] = (nt_skinned_mesh_instance_t){.color = 0xFFFFFFFFU};
    nt_mesh_instance_world_rows(skin_inst[0].world_rows, w0);
    nt_mesh_instance_world_rows(skin_inst[1].world_rows, w1);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0, 0, 0, 1}, .clear_depth = 1.0F});
    const uint32_t draws = nt_gfx_draw_calls(&g_nt_gfx.counters);
    const uint64_t instances = g_nt_gfx.counters.instances;
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, mesh_items, 2);
    nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, &colorless_item, 1);
    nt_mesh_renderer_draw_skinned(quad, skinned_material, deformation, s_skin_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1), skin_off, 2);
    /* One instanced draw per batch: the two mesh and two skinned instances each share a draw. */
    const bool batched = nt_gfx_draw_calls(&g_nt_gfx.counters) == draws + 3 && g_nt_gfx.counters.instances == instances + 5;
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    uint8_t frame[RT_W * RT_H * 4U] = {0};
    const bool read = nt_gfx_read_pixels(target, 0, 0, RT_W, RT_H, frame, sizeof(frame));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);

    uint32_t mask = batched ? 1U << 5U : 0;
    if (read) {
        mask |= pixel_is(frame, -0.5F, 0.5F, tint) ? 1U << 0U : 0;
        mask |= pixel_is(frame, 0.5F, 0.5F, 0xFFFFFFFFU) ? 1U << 1U : 0;
        mask |= pixel_is(frame, 0.0F, 0.0F, 0xFF00FF00U) ? 1U << 2U : 0;
        mask |= pixel_is(frame, -0.5F, -0.5F, skinned_tint) ? 1U << 3U : 0;
        mask |= pixel_is(frame, 0.5F, -0.5F, 0xFFFFFFFFU) ? 1U << 4U : 0;
    }
    nt_material_destroy(skinned_material);
    nt_material_destroy(colorless_material);
    nt_material_destroy(mesh_material);
    nt_gfx_deactivate_mesh(quad.id);
    return mask;
}

NT_TEST_KEEPALIVE uint32_t nt_test_mesh_color_probe(void) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!pipelines_ready()) {
        nt_gfx_end_frame();
        return MESH_PROBE_NOT_READY;
    }
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_DEPTH24});
    nt_texture_t deformation = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .depth = depth, .label = "mesh_color_probe"});
    uint32_t mask = 0;
    if (nt_gfx_render_target_valid(target)) {
        start_modules();
        mask = draw_and_check(target, deformation);
        stop_modules();
    }
    nt_gfx_destroy_render_target(target);
    nt_gfx_destroy_texture(deformation);
    nt_gfx_destroy_texture(depth);
    nt_gfx_destroy_texture(color);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_end_frame();
    return mask;
}
