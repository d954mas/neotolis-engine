/* Browser smoke-test app -- the MINIMAL standalone web target the Playwright specs drive.
 * Renders exactly two always-visible surfaces (a Cyrillic input field + a rich-text block with one
 * clickable <link>) and exposes the window.__nt hooks. Extracted from examples/ui_showcase. */

// #region includes
#include "../../../examples/shared/nt_example_pack.h"
#include "atlas/nt_atlas.h"
#include "color/nt_color.h"
#include "core/nt_assert.h"
#include "core/nt_core.h"
#include "core/nt_platform.h"
#include "font/nt_font.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h" /* loss_seen reads the backend loss latch */
#include "hash/nt_hash.h"
#include "http/nt_http.h"
#include "input/nt_input.h"
#if defined(__EMSCRIPTEN__) && NT_INPUT_MAX_GAMEPADS
#include "input/nt_input_feed.h"
#endif
#include "log/nt_log.h"
#include "material/nt_material.h"
#include "material/nt_program_ref.h"
#include "math/nt_math.h"
#include "memory/nt_mem_scratch.h"
#include "nt_mesh_format.h" /* in-code mesh blob for the instanced VAO probe */
#include "nt_pack_format.h" /* NT_ASSET_* resource-type enum */
#include "nt_vertex_locations.h"
#include "postfx/nt_postfx_present.h"
#include "render/nt_render_defs.h"
#include "renderers/nt_shape_renderer.h"
#include "renderers/nt_sprite_renderer.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "time/nt_time.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_input.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_rich_text.h"
#include "window/nt_window.h"

#include "app/nt_app.h"

#include "ui_showcase.h" /* reuse the showcase pack's generated asset ids */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef NT_PLATFORM_WEB
#include "platform/web/nt_platform_web.h"
#endif

#ifdef __EMSCRIPTEN__
#include "crash/nt_crash.h"
#include <emscripten.h>      /* EM_JS / EMSCRIPTEN_KEEPALIVE for the window.__nt hooks */
#include <emscripten/heap.h> /* crash probe grows the heap */
uint32_t nt_test_shape_stroke_probe(void);
uint32_t nt_test_mesh_color_probe(void);
uint32_t nt_test_contents_probe(void);
uint32_t nt_test_contents_lost_probe(void);
uint32_t nt_test_contents_budget_probe(void);
uint32_t nt_test_contents_array_probe(void);
double nt_test_contents_value(int index);
uint32_t nt_test_skeletal_bank_probe(void);
uint32_t nt_test_skeletal_v1_multipass_probe(void);
uint32_t nt_test_present_probe(void);
uint32_t nt_test_skeletal_v1_restore_probe(int step);
void nt_test_skeletal_probe_on_restore(void);
#endif

#include "clay.h"
// #endregion

// #region layers + reference resolution
#define LAYER_IMG 3
#define LAYER_TEXT 4
#define UI_REF_W 1280.0F
#define UI_REF_H 800.0F
#define SCRATCH_ARENA_SIZE (1U << 20)
_Alignas(max_align_t) static uint8_t s_scratch_mem[SCRATCH_ARENA_SIZE];
#define UI_MAX_ELEMENTS 512U
// #endregion

// #region state
/* The Cyrillic field edits this game-owned buffer in place (input.spec.ts reads it). Prefilled so the
 * spec's select-all-then-type replaces a known value. */
static struct {
    char cyrillic[64];
    float time;           /* rich-text effect clock (game-owned, accumulated from dt) */
    uint32_t link_clicks; /* bumped on a quest-link click */
} s_state = {.cyrillic = "Привет, мир"};

static nt_ui_context_t *s_ctx;
static uint8_t s_ui_arena[1U << 20];

static nt_pack_t s_pack_id;
static nt_pack_t s_basis_pack_id;
static nt_resource_t s_atlas_handle;
#if defined(__EMSCRIPTEN__)
/* Read only by the web probes. basis_fixture.ntpack textures, ETC1S when admitted and UASTC otherwise; both activate through the
 * Basis transcode path. RGBA carries alpha, RGB is opaque (ETC2 picks RGB8 for it). */
static nt_resource_t s_basis_tex_handle;
static nt_resource_t s_basis_rgb_handle;
/* The same pair stored as sRGB, and an uncompressed sRGB texel of 128s. */
static nt_resource_t s_basis_srgb_handle;
static nt_resource_t s_basis_srgb_rgb_handle;
static nt_resource_t s_srgb_texel_handle;
/* Uncompressed RGB9E5 with values above 1, sampled scaled by 1/16. */
static nt_resource_t s_hdr_handle;
#endif

static nt_material_t s_sprite_material, s_text_material;
static nt_program_ref_t s_sprite_program, s_text_program;

/* Links each pair once both its stages are ready. The programs are ours:
 * materials only borrow the handles, and context loss forces a relink. */
static void link_programs(void) {
    if (nt_program_ref_update(&s_sprite_program)) {
        nt_material_set_program(s_sprite_material, s_sprite_program.program);
    }
    if (nt_program_ref_update(&s_text_program)) {
        nt_material_set_program(s_text_material, s_text_program.program);
    }
}
static nt_font_t s_font;
static nt_font_t s_rich_font[4]; /* R/B/I/BI faces for the rich block */

static nt_atlas_region_ref_t s_atlas_white; /* the composition object's solid fill */
static uint32_t s_rich_composition_mode;
static bool s_input_wrap;
static char s_input_wrap_disabled[32];
static char s_input_wrap_source[32];

#define RICH_COMPOSITION_ENABLED 1U
#define RICH_COMPOSITION_CLIP 2U
#define RICH_COMPOSITION_NO_EFFECT 4U

static uint32_t s_id_input_cyrillic; /* nt_ui_id, resolved once */

static const nt_ui_label_style_t s_caption = {.font_id = 0, .font_size = 16, .color = NT_RGBA8(165, 170, 182, 255)};
static const nt_ui_label_style_t s_body = {.font_id = 0, .font_size = 22, .color = NT_RGBA8(225, 228, 235, 255)};
static nt_ui_input_style_t s_input_style; /* filled at init (defaults + visible bg/border) */
// #endregion

// #region mesh probe (instanced VAO path)
/* Browser probe: two quads use a baked VBO/IBO and instance re-pointing at a
 * nonzero offset, matching the mesh renderer's WebGL2 VAO path. */
static nt_shader_t s_mesh_vs, s_mesh_fs;
static nt_program_t s_mesh_program;
static nt_pipeline_t s_mesh_pipeline;
static nt_vertex_input_t s_mesh_vi;
static nt_vertex_input_t s_mesh_vi_high; /* the same mesh over vertex stream 1 */
static nt_instance_layout_t s_mesh_instance_layout;
static nt_instance_layout_t s_mesh_switch_layout; /* drawn off screen through s_mesh_vi before its own layout */
static uint32_t s_mesh_handle;
static uint32_t s_mesh_index_count, s_mesh_vertex_count;

static const char *s_mesh_vs_src = "precision highp float;\n"
                                   "layout(location = 0) in vec3 a_position;\n"
                                   "layout(location = 4) in vec2 i_offset;\n"
                                   "void main() { gl_Position = vec4(a_position.xy * 0.1 + i_offset, 0.0, 1.0); }\n";
static const char *s_mesh_fs_src = "precision mediump float;\n"
                                   "out vec4 frag_color;\n"
                                   "layout(std140) uniform Draw { vec4 u_probe_color; };\n"
                                   "void main() { frag_color = u_probe_color; }\n";

/* The GL probes draw with programs linked at startup and after a restore: a link finishes
 * in a later frame, so a probe cannot link and draw inside one call. */
enum { PROBE_FLOAT, PROBE_BASIS, PROBE_DEPTH, PROBE_OBSERVE, PROBE_EDGE, PROBE_DEPTH_VIEW, PROBE_COUNT };
typedef struct {
    const char *vs_source;
    const char *fs_source;
    nt_shader_t vs;
    nt_shader_t fs;
    nt_program_t program;
} probe_program_t;
static probe_program_t s_probe_programs[PROBE_COUNT] = {
    [PROBE_FLOAT] = {.vs_source = "void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }",
                     .fs_source = "precision highp float; uniform sampler2D u_probe; out vec4 color; void main() { color = texture(u_probe, vec2(0.5)); }"},
    /* Explicit LOD, not screen-space derivatives: the level under test must not depend on how the
     * driver rounds lambda for a 1x1 viewport. */
    [PROBE_BASIS] = {.vs_source = "void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }",
                     .fs_source = "precision highp float; uniform highp sampler2D u_basis; layout(std140) uniform Draw { vec4 u_basis_uv; }; out vec4 color;\n"
                                  "void main() { color = textureLod(u_basis, u_basis_uv.xy, u_basis_uv.z) * u_basis_uv.w; }"},
    [PROBE_DEPTH] =
        {.vs_source =
             "layout(std140) uniform Draw { vec4 u_depth; }; void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); gl_Position = vec4(p * 2.0 - 1.0, u_depth.x, 1.0); }",
         .fs_source = "precision highp float; out vec4 color; void main() { color = vec4(0.0, 1.0, 0.0, 1.0); }"},
    [PROBE_OBSERVE] = {.vs_source = "void main(){vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));gl_Position=vec4(p*2.0-1.0,0.0,1.0);}",
                       .fs_source = "precision mediump float;uniform sampler2D tex;layout(std140) uniform Draw{vec4 tint;};out vec4 color;void main(){color=texture(tex,vec2(0.5))*tint;}"},
    /* A lower-left triangle with a slanted edge across the target, yellow: the R8 mask keeps its red. */
    [PROBE_EDGE] = {.vs_source = "void main(){vec2 p[3]=vec2[3](vec2(-1.0,-1.0),vec2(1.0,-1.0),vec2(-1.0,0.7));gl_Position=vec4(p[gl_VertexID],0.0,1.0);}",
                    .fs_source = "precision mediump float;out vec4 color;void main(){color=vec4(1.0,1.0,0.0,1.0);}"},
    /* read_pixels takes RGBA8 only, so a draw copies depth or an R8 mask into it. */
    [PROBE_DEPTH_VIEW] = {.vs_source = "void main(){vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));gl_Position=vec4(p*2.0-1.0,0.0,1.0);}",
                          .fs_source = "precision highp float;uniform highp sampler2D u_depth;out vec4 color;void main(){color=vec4(texelFetch(u_depth,ivec2(gl_FragCoord.xy),0).r);}"},
};

/* False when a loss interrupted creation: the restore step runs again. */
static bool probe_programs_create(void) {
    static const char *const program_labels[] = {"browser/float", "browser/basis", "browser/depth", "browser/observe", "browser/edge", "browser/depth_view"};
    bool ok = true;
    for (int i = 0; i < PROBE_COUNT; i++) {
        probe_program_t *p = &s_probe_programs[i];
        p->vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = p->vs_source});
        p->fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = p->fs_source});
        p->program = nt_gfx_make_program(p->vs, p->fs, program_labels[i]);
        ok = ok && p->program.id != 0;
    }
    return ok;
}

static void probe_programs_destroy(void) {
    for (int i = 0; i < PROBE_COUNT; i++) {
        probe_program_t *p = &s_probe_programs[i];
        nt_gfx_destroy_program(p->program);
        nt_gfx_destroy_shader(p->fs);
        nt_gfx_destroy_shader(p->vs);
        p->program = NT_PROGRAM_INVALID;
        p->fs = (nt_shader_t){0};
        p->vs = (nt_shader_t){0};
    }
}

/* False when the context is (still) lost mid-restore: the caller retries on a
 * later frame; partial handles are {0}-safe for mesh_probe_destroy. */
static bool mesh_probe_create(void) {
    /* Unit quad, one float3 position stream, uint16 indices. */
    static const float verts[12] = {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F};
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

    s_mesh_handle = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob));
    if (s_mesh_handle == 0) {
        return false; /* lost context during activation */
    }
    const nt_gfx_mesh_info_t *info = nt_gfx_get_mesh_info((nt_mesh_t){s_mesh_handle});
    s_mesh_index_count = info->index_count;
    s_mesh_vertex_count = info->vertex_count;

    s_mesh_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = s_mesh_vs_src, .label = "mesh_probe_vs"});
    s_mesh_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = s_mesh_fs_src, .label = "mesh_probe_fs"});
    s_mesh_program = nt_gfx_make_program(s_mesh_vs, s_mesh_fs, "browser/mesh");
    s_mesh_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_mesh_program});
    const nt_vertex_input_desc_t vi_desc = {
        .layout = {.attr_count = 1, .stride = 12, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3}}},
        .vertex_buffer = info->vbo,
        .index_buffer = info->ibo,
        .label = "mesh_probe_vi",
    };
    s_mesh_instance_layout = nt_gfx_make_instance_layout(&(nt_vertex_layout_t){.attr_count = 1, .stride = 8, .attrs = {{.location = 4, .type = NT_VERTEX_FLOAT, .count = 2}}});
    s_mesh_switch_layout = nt_gfx_make_instance_layout(
        &(nt_vertex_layout_t){.attr_count = 2, .stride = 24, .attrs = {{.location = 4, .type = NT_VERTEX_FLOAT, .count = 2}, {.location = 5, .type = NT_VERTEX_FLOAT, .count = 4, .offset = 8}}});
    s_mesh_vi = nt_gfx_make_vertex_input(&vi_desc);
    s_mesh_vi_high = nt_gfx_make_vertex_input(&vi_desc);
    return s_mesh_pipeline.id != 0 && s_mesh_vi.id != 0 && s_mesh_vi_high.id != 0;
}

static void mesh_probe_destroy(void) {
    nt_gfx_destroy_vertex_input(s_mesh_vi); /* also stale-safe after a context loss */
    nt_gfx_destroy_vertex_input(s_mesh_vi_high);
    s_mesh_vi = NT_VERTEX_INPUT_INVALID;
    s_mesh_vi_high = NT_VERTEX_INPUT_INVALID;
    if (s_mesh_handle != 0) {
        nt_gfx_deactivate_mesh(s_mesh_handle);
        s_mesh_handle = 0;
    }
    s_mesh_pipeline = (nt_pipeline_t){0};
    nt_gfx_destroy_program(s_mesh_program);
    s_mesh_program = NT_PROGRAM_INVALID;
    nt_gfx_destroy_shader(s_mesh_fs);
    nt_gfx_destroy_shader(s_mesh_vs);
    s_mesh_fs = (nt_shader_t){0};
    s_mesh_vs = (nt_shader_t){0};
}

static void mesh_probe_draw(void) {
    if (s_mesh_vi.id == 0 || s_mesh_vi_high.id == 0 || !nt_gfx_program_ready(s_mesh_program)) {
        return;
    }
    /* Instance data 8 bytes into a frame storage allocation, two instances per draw, one draw
     * per vertex stream through the vertex input over that stream's buffer. Each stream places
     * only one of the two stacked quads on screen, so each quad proves its own stream's VAO,
     * the nonzero offset and the second instance. */
    const float low[6] = {0.0F, 0.0F, 0.85F, -0.95F, 5.0F, 5.0F};
    const float high[6] = {0.0F, 0.0F, 5.0F, 5.0F, 0.85F, -0.82F};
    uint32_t low_offset = 0;
    uint32_t high_offset = 0;
    memcpy(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, sizeof(low), 4, &low_offset), low, sizeof(low));
    memcpy(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX + 1, sizeof(high), 4, &high_offset), high, sizeof(high));
    nt_gfx_bind_pipeline(s_mesh_pipeline);
    const float color[4] = {0.25F, 0.5F, 0.75F, 1.0F};
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, color, sizeof(color));
    /* The same vertex input switches layouts every frame: re-points and detaches through WebGL2. */
    const float away[6] = {5.0F, 5.0F, 0.0F, 0.0F, 0.0F, 0.0F};
    uint32_t away_offset = 0;
    memcpy(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, sizeof(away), 4, &away_offset), away, sizeof(away));
    nt_gfx_bind_vertex_input_instanced(s_mesh_vi, s_mesh_switch_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), away_offset);
    nt_gfx_draw_indexed_instanced(0, s_mesh_index_count, s_mesh_vertex_count, 1);
    nt_gfx_bind_vertex_input_instanced(s_mesh_vi, s_mesh_instance_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), low_offset + 8U);
    nt_gfx_draw_indexed_instanced(0, s_mesh_index_count, s_mesh_vertex_count, 2);
    nt_gfx_bind_vertex_input_instanced(s_mesh_vi_high, s_mesh_instance_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX + 1), high_offset + 8U);
    nt_gfx_draw_indexed_instanced(0, s_mesh_index_count, s_mesh_vertex_count, 2);
}
// #endregion

// #region resource binding
/* Runs once: close makes the pack state NONE. The fonts are filled first, from the pack bytes. */
static void take_pack(void) {
    if (nt_resource_pack_state(s_pack_id) != NT_PACK_STATE_READY) {
        return;
    }
    uint32_t size = 0;
    const uint8_t *bytes = nt_resource_entry_bytes(s_pack_id, ASSET_FONT_UI_SHOWCASE_FONT, &size);
    nt_font_fill(s_font, bytes, size);
    nt_ui_set_font(s_ctx, 0U, s_font);
    const nt_hash64_t rich[4] = {ASSET_FONT_UI_SHOWCASE_FONT_RICH_R, ASSET_FONT_UI_SHOWCASE_FONT_RICH_B, ASSET_FONT_UI_SHOWCASE_FONT_RICH_I, ASSET_FONT_UI_SHOWCASE_FONT_RICH_BI};
    for (uint32_t i = 0; i < 4U; i++) {
        bytes = nt_resource_entry_bytes(s_pack_id, rich[i], &size);
        nt_font_fill(s_rich_font[i], bytes, size);
    }
    nt_resource_assign_all(s_pack_id);
    nt_resource_close(s_pack_id);
}
// #endregion

// #region web test hooks (window.__nt) -- web build only; the native build compiles without them.
#if defined(__EMSCRIPTEN__)
static int s_nt_ready;                 /* set after the first rendered frame */
static unsigned int s_nt_drawn_frames; /* frames that reached the draw path */
static float s_nt_field_css_x;         /* Cyrillic field center, CSS px (canvas-relative) */
static float s_nt_field_css_y;
static float s_nt_field_css_w;
static float s_nt_field_css_h;
static int s_nt_field_visible; /* the field was laid out this frame */
static int s_nt_hidden_probe;
static uint64_t s_nt_restore_sequence; /* frame whose begin_frame restored the context */
static unsigned int s_nt_restore_frames;
static nt_ui_input_style_t s_nt_hidden_input_style;
static nt_ui_label_style_t s_nt_hidden_caption;

/* The quest <link>'s block-local rect (from res.first_link_rect), stashed at the rich_text call and
 * mapped to CSS px against the block bbox each frame so rich.spec.ts clicks its exact center. */
static float s_nt_rich_link_local[4]; /* {x, y, w, h} block-local px */
static int s_nt_rich_link_present;
static float s_nt_rich_link_css_x;
static float s_nt_rich_link_css_y;
static float s_nt_rich_link_css_w;
static float s_nt_rich_link_css_h;

EMSCRIPTEN_KEEPALIVE int nt_test_ready(void) { return s_nt_ready; }
/* A fresh draw is required in addition to the test's pixel comparison. */
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_drawn_frames(void) { return s_nt_drawn_frames; }
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_restore_frames(void) { return s_nt_restore_frames; }
static bool probe_programs_ready(void) {
    for (int i = 0; i < PROBE_COUNT; i++) {
        if (!nt_gfx_program_ready(s_probe_programs[i].program)) {
            return false;
        }
    }
    return true;
}

/* The game programs and the probe programs linked -- false from the loss until a begin_frame
 * finishes every relink. */
EMSCRIPTEN_KEEPALIVE int nt_test_programs_ready(void) {
    return (nt_gfx_program_ready(s_sprite_program.program) && nt_gfx_program_ready(s_text_program.program) && nt_gfx_program_ready(s_mesh_program) && probe_programs_ready()) ? 1 : 0;
}
EMSCRIPTEN_KEEPALIVE int nt_test_float_texture_linear(void) { return nt_gfx_gpu_caps()->has_float_texture_linear ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int nt_test_diagnostics_config(int field) {
    const int values[] = {NT_LOG_MIN_LEVEL, NT_UI_TIMING_ENABLED, NT_GFX_GPU_TIMING_ENABLED, NT_METRICS_ENABLED};
    NT_ASSERT(field >= 0 && field < 4);
    return values[field];
}
EMSCRIPTEN_KEEPALIVE const char *nt_test_diagnostics_preset(void) { return NT_TEST_PRESET_NAME; }
EMSCRIPTEN_KEEPALIVE int nt_test_gpu_supported(void) { return nt_gfx_is_gpu_timing_supported() ? 1 : 0; }
/* JS calls probes between rAF frames, after the app frame's end_frame: a probe that draws runs as
 * its own frame and returns with it ended. */
EMSCRIPTEN_KEEPALIVE int nt_test_float_probe(int use_texture) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_gfx_gpu_caps_t *caps = nt_gfx_gpu_caps();
    if ((use_texture != 0 && !caps->has_float_texture_linear) || (use_texture == 0 && !caps->has_float_render_target)) {
        nt_gfx_end_frame();
        return -1;
    }
    nt_render_target_t target = {0};
    nt_texture_t texture = {0};
    if (use_texture != 0) {
        const float pixels[] = {1, 0, 0, 1, 0, 1, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1};
        texture =
            nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .data = pixels, .format = NT_TEXTURE_FORMAT_RGBA32F, .min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR});
    } else {
        texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA16F, .min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR});
        if (texture.id == 0) {
            nt_gfx_end_frame();
            return -2;
        }
        target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = texture});
        if (target.id == 0) {
            nt_gfx_destroy_texture(texture);
            nt_gfx_end_frame();
            return -2;
        }
    }
    NT_ASSERT(texture.id != 0);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_probe_programs[PROBE_FLOAT].program});
    nt_vertex_input_t input = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    if (target.id != 0) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0.25F, 0.5F, 0.75F, 1.0F}});
        nt_gfx_end_pass();
    }
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0, 0, 0, 1}});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_probe"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT};
    nt_gfx_apply_texture_bindings(&binding, 1);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    uint8_t pixel[4] = {0};
    bool read = nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, 1, 1, pixel, sizeof(pixel));
    nt_gfx_destroy_vertex_input(input);
    nt_gfx_destroy_texture(texture);
    return read ? (int)((uint32_t)pixel[0] | ((uint32_t)pixel[1] << 8U) | ((uint32_t)pixel[2] << 16U)) : -3;
}
/* context_loss.spec.ts calls steps 1-3 right after a synchronous loseContext(): the browser already
 * reports the loss while its lost event is still queued. Step 0 compiles the stages beforehand. */
static nt_shader_t s_nt_window_stages[2];
EMSCRIPTEN_KEEPALIVE uint32_t nt_test_loss_window(int step) {
    const char *vs_source = "void main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }";
    const char *fs_source = "precision mediump float; out vec4 color; void main() { color = vec4(1.0); }";
    switch (step) {
    case 0:
        s_nt_window_stages[0] = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = vs_source});
        s_nt_window_stages[1] = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = fs_source});
        return (s_nt_window_stages[0].id != 0 && s_nt_window_stages[1].id != 0) ? 1U : 0U;
    case 1: {
        nt_program_t program = nt_gfx_make_program(s_nt_window_stages[0], s_nt_window_stages[1], "browser/loss-window");
        nt_gfx_destroy_shader(s_nt_window_stages[0]);
        nt_gfx_destroy_shader(s_nt_window_stages[1]);
        return program.id;
    }
    case 2:
        return nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = vs_source}).id;
    default: {
        const uint8_t pixels[16] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
        return nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = pixels}).id;
    }
    }
}
/* 0 proves a loss-window step cannot take the known-loss path. */
EMSCRIPTEN_KEEPALIVE int nt_test_loss_seen(void) { return g_nt_gfx.context_lost ? 1 : 0; }
/* Basis fixture: basis_fixture.ntpack's 128x128 RGBA texture with a full 8-level chain, left half
 * (200,40,40,255), right half (40,40,200,128). Levels are reached through sampler overrides. */
#define BASIS_FIXTURE_SIZE 128.0F

static nt_texture_t basis_fixture_texture(void) { return (nt_texture_t){nt_resource_get(s_basis_tex_handle)}; }
static bool basis_handle_ready(nt_resource_t handle) {
    const nt_texture_t tex = {nt_resource_get(handle)};
    return nt_resource_is_ready(handle) && tex.id != 0 && nt_gfx_texture_ready(tex);
}

EMSCRIPTEN_KEEPALIVE int nt_test_basis_ready(void) {
    return (basis_handle_ready(s_basis_tex_handle) && basis_handle_ready(s_basis_rgb_handle) && basis_handle_ready(s_basis_srgb_handle) && basis_handle_ready(s_basis_srgb_rgb_handle) &&
            basis_handle_ready(s_srgb_texel_handle) && basis_handle_ready(s_hdr_handle))
               ? 1
               : 0;
}
EMSCRIPTEN_KEEPALIVE int nt_test_basis_format(void) { return (int)nt_gfx_texture_format(basis_fixture_texture()); }
EMSCRIPTEN_KEEPALIVE int nt_test_basis_rgb_format(void) { return (int)nt_gfx_texture_format((nt_texture_t){nt_resource_get(s_basis_rgb_handle)}); }
EMSCRIPTEN_KEEPALIVE int nt_test_basis_srgb_format(void) { return (int)nt_gfx_texture_format((nt_texture_t){nt_resource_get(s_basis_srgb_handle)}); }
EMSCRIPTEN_KEEPALIVE int nt_test_basis_srgb_rgb_format(void) { return (int)nt_gfx_texture_format((nt_texture_t){nt_resource_get(s_basis_srgb_rgb_handle)}); }
/* Bitmasks context_loss.spec.ts combines into the expected target: what the GPU reports and what
 * the NT_BASISU_HAS_* targets admit. */
EMSCRIPTEN_KEEPALIVE int nt_test_basis_caps(void) {
    const nt_gfx_gpu_caps_t *caps = nt_gfx_gpu_caps();
    return (caps->has_bc7 ? 1 : 0) | (caps->has_astc ? 2 : 0) | (caps->has_etc2 ? 4 : 0);
}
EMSCRIPTEN_KEEPALIVE int nt_test_basis_build_targets(void) { return (NT_BASISU_HAS_BC7 ? 1 : 0) | (NT_BASISU_HAS_ASTC ? 2 : 0) | (NT_BASISU_HAS_ETC2 ? 4 : 0); }
EMSCRIPTEN_KEEPALIVE int nt_test_basis_build_codecs(void) { return (NT_BASISU_HAS_ETC1S ? 1 : 0) | (NT_BASISU_HAS_UASTC ? 2 : 0); }
/* Packed RGBA (r | g<<8 | b<<16 | a<<24) of texel (0,0) of one fixture level (0, 3 or 7), drawn
 * through a 1x1 render target with an explicit-LOD sampler override. 0xFFFFFFFF = fixture not ready
 * or readback failed. */
static unsigned int probe_texel(nt_texture_t tex, int level, float size, float scale) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (tex.id == 0 || !nt_gfx_texture_ready(tex)) {
        nt_gfx_end_frame();
        return 0xFFFFFFFFU;
    }
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "basis_probe_color"});
    if (color.id == 0) {
        nt_gfx_end_frame();
        return 0xFFFFFFFFU;
    }
    nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .label = "basis_probe_rt"});
    if (target.id == 0) {
        nt_gfx_destroy_texture(color);
        nt_gfx_end_frame();
        return 0xFFFFFFFFU;
    }
    nt_sampler_t sampler =
        nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = (level == 0) ? NT_FILTER_NEAREST : NT_FILTER_NEAREST_MIPMAP_NEAREST, .mag_filter = NT_FILTER_NEAREST, .label = "basis_probe_sampler"});
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_probe_programs[PROBE_BASIS].program});
    nt_vertex_input_t input = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    /* Centre of texel (0,0) at the requested level (the single texel at the last level). */
    const float texel = 0.5F / (size / (float)(1 << level));
    const float uv[4] = {texel, texel, (float)level, scale};
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {1.0F, 0.0F, 1.0F, 1.0F}});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_basis"), .texture = tex, .sampler = sampler};
    nt_gfx_apply_texture_bindings(&binding, 1);
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, uv, sizeof(uv));
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    uint8_t pixel[4] = {0};
    bool read = nt_gfx_read_pixels(target, 0, 0, 1, 1, pixel, sizeof(pixel));
    nt_gfx_destroy_vertex_input(input);
    nt_gfx_destroy_texture(color);
    return read ? ((uint32_t)pixel[0] | ((uint32_t)pixel[1] << 8U) | ((uint32_t)pixel[2] << 16U) | ((uint32_t)pixel[3] << 24U)) : 0xFFFFFFFFU;
}
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_basis_sample(int level) {
    NT_ASSERT(level == 0 || level == 3 || level == 7);
    return probe_texel(basis_fixture_texture(), level, BASIS_FIXTURE_SIZE, 1.0F);
}
/* sRGB storage samples linear values, so these read back decoded. */
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_basis_srgb_sample(int level) {
    NT_ASSERT(level == 0 || level == 7);
    return probe_texel((nt_texture_t){nt_resource_get(s_basis_srgb_handle)}, level, BASIS_FIXTURE_SIZE, 1.0F);
}
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_srgb_texel_sample(void) { return probe_texel((nt_texture_t){nt_resource_get(s_srgb_texel_handle)}, 0, 1.0F, 1.0F); }
EMSCRIPTEN_KEEPALIVE int nt_test_hdr_format(void) { return (int)nt_gfx_texture_format((nt_texture_t){nt_resource_get(s_hdr_handle)}); }
/* Level 0 texel (0,0) or the 1x1 level 2, scaled by 1/16 so values above 1 fit RGBA8. */
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_hdr_sample(int level) {
    NT_ASSERT(level == 0 || level == 2);
    return probe_texel((nt_texture_t){nt_resource_get(s_hdr_handle)}, level, 4.0F, 1.0F / 16.0F);
}
/* In capture mode every probe frame is captured, so capture covers every pass of the probe. */
static void probe_begin_frame(int capture) {
#if NT_GFX_CAPTURE_ENABLED
    if (capture != 0) {
        nt_gfx_capture_request();
    }
#else
    (void)capture;
#endif
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
}

EMSCRIPTEN_KEEPALIVE uint32_t nt_test_pass_actions_probe(int capture) {
    probe_begin_frame(capture);
    const uint8_t original[8] = {17, 43, 89, 255, 211, 127, 31, 255};
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8, .data = original});
    nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 1, .format = NT_TEXTURE_FORMAT_DEPTH24});
    nt_render_target_t prepass = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = depth});
    nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .depth = depth});
    nt_program_t program = s_probe_programs[PROBE_DEPTH].program;
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program, .depth_test = true, .depth_write = true, .depth_func = NT_DEPTH_LESS});
    nt_pipeline_t overwrite = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program, .depth_test = true, .depth_func = NT_DEPTH_ALWAYS});
    nt_vertex_input_t input = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    float z[4] = {-0.5F, 0.0F, 0.0F, 0.0F};
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = prepass, .clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, z, sizeof(z));
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();

    uint32_t result = 0;
    uint8_t pixels[8] = {0};
    z[0] = 0.5F;
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_depth = 1.0F, .load_color = true, .load_depth = true});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, z, sizeof(z));
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    if (nt_gfx_read_pixels(target, 0, 0, 2, 1, pixels, sizeof(pixels)) && memcmp(pixels, original, sizeof(pixels)) == 0) {
        result |= 1U;
    }
    probe_begin_frame(capture);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_depth = 1.0F, .load_color = true});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, z, sizeof(z));
    nt_gfx_draw(0, 3);
    nt_gfx_set_scissor(1, 0, 1, 1);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const uint8_t green[8] = {0, 255, 0, 255, 0, 255, 0, 255};
    if (nt_gfx_read_pixels(target, 0, 0, 2, 1, pixels, sizeof(pixels)) && memcmp(pixels, green, sizeof(pixels)) == 0) {
        result |= 2U;
    }
    probe_begin_frame(capture);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {1.0F, 0.0F, 0.0F, 1.0F}, .load_depth = true});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const uint8_t red[8] = {255, 0, 0, 255, 255, 0, 0, 255};
    if (nt_gfx_read_pixels(target, 0, 0, 2, 1, pixels, sizeof(pixels)) && memcmp(pixels, red, sizeof(pixels)) == 0) {
        result |= 4U;
    }
    probe_begin_frame(capture);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .load_color = true, .load_depth = true});
    nt_gfx_set_scissor(0, 0, 1, 1);
    nt_gfx_clear(&(nt_clear_desc_t){.color = true, .clear_color = {0, 0, 1, 1}});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const uint8_t blue_red[8] = {0, 0, 255, 255, 255, 0, 0, 255};
    if (nt_gfx_read_pixels(target, 0, 0, 2, 1, pixels, sizeof(pixels)) && memcmp(pixels, blue_red, sizeof(pixels)) == 0) {
        result |= 64U;
    }
    probe_begin_frame(capture);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .load_color = true, .load_depth = true});
    nt_gfx_bind_pipeline(overwrite);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, z, sizeof(z));
    nt_gfx_set_scissor(0, 0, 1, 1);
    nt_gfx_clear(&(nt_clear_desc_t){.depth = true, .clear_depth = 0.2F});
    nt_gfx_clear(&(nt_clear_desc_t){0});
    nt_gfx_set_scissor(0, 0, 2, 1);
    /* This draw must keep the pipeline's disabled depth writes after the clear. */
    nt_gfx_draw(0, 3);
    nt_gfx_clear(&(nt_clear_desc_t){.color = true, .clear_color = {1, 0, 0, 1}});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_apply_texture_bindings(NULL, 0);
    z[0] = 0.0F;
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, z, sizeof(z));
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const uint8_t red_green[8] = {255, 0, 0, 255, 0, 255, 0, 255};
    if (nt_gfx_read_pixels(target, 0, 0, 2, 1, pixels, sizeof(pixels)) && memcmp(pixels, red_green, sizeof(pixels)) == 0) {
        result |= 128U;
    }
    probe_begin_frame(capture);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .load_color = true, .load_depth = true, .discard_depth = true});
    nt_gfx_bind_pipeline(overwrite);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, z, sizeof(z));
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    if (nt_gfx_read_pixels(target, 0, 0, 2, 1, pixels, sizeof(pixels)) && memcmp(pixels, green, sizeof(pixels)) == 0) {
        result |= 16U;
    }
    probe_begin_frame(capture);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .load_color = true, .load_depth = true});
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.load_color = true, .load_depth = true, .discard_depth = true});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    if (nt_gfx_read_pixels(target, 0, 0, 2, 1, pixels, sizeof(pixels)) && memcmp(pixels, green, sizeof(pixels)) == 0) {
        result |= 32U;
    }
    nt_gfx_destroy_vertex_input(input);
    nt_gfx_destroy_render_target(target);
    nt_gfx_destroy_render_target(prepass);
    nt_gfx_destroy_texture(color);
    nt_gfx_destroy_texture(depth);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_end_frame();
    return result;
}

/* The same passes with samples 4 (resolve) and 1 (copy).
 * Bits: 1 the device reports the count for RGBA8, R8 and DEPTH24, 2 an RGBA8 + DEPTH24 target resolves its clear color whole,
 * 4 a depth-only pass resolves its depth into a texture the next pass samples: the triangle's 0.5 inside, the cleared
 * 1.0 outside, 8 a color pass on another target then loads the same depth: yellow inside, blue behind, and partial
 * coverage on the slanted edge only with 4 samples, 16 an R8 mask on that depth holds the same coverage in red. */
EMSCRIPTEN_KEEPALIVE uint32_t nt_test_msaa_probe(uint32_t samples) {
    const nt_gfx_gpu_caps_t *caps = nt_gfx_gpu_caps();
    if ((caps->sample_counts[NT_TEXTURE_FORMAT_RGBA8] & caps->sample_counts[NT_TEXTURE_FORMAT_R8] & caps->sample_counts[NT_TEXTURE_FORMAT_DEPTH24] & samples) == 0) {
        return 0;
    }
    uint32_t result = 1U;
    enum { SIZE = 8 };
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_texture_t first = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "msaa_probe_first"});
    const nt_texture_t second = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "msaa_probe_second"});
    const nt_texture_t view = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "msaa_probe_view"});
    const nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_DEPTH24, .label = "msaa_probe_depth"});
    const nt_texture_t msaa = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_RGBA8, .samples = (uint8_t)samples, .label = "msaa_probe_color_nx"});
    const nt_texture_t msaa_depth =
        nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_DEPTH24, .samples = (uint8_t)samples, .label = "msaa_probe_depth_nx"});
    const nt_texture_t mask = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_R8, .label = "msaa_probe_mask"});
    const nt_texture_t mask_view = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "msaa_probe_mask_view"});
    const nt_texture_t msaa_mask = nt_gfx_make_texture(&(nt_texture_desc_t){.width = SIZE, .height = SIZE, .format = NT_TEXTURE_FORMAT_R8, .samples = (uint8_t)samples, .label = "msaa_probe_mask_nx"});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = msaa, .depth = msaa_depth, .label = "msaa_probe_rt"});
    const nt_render_target_t mask_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = msaa_mask, .depth = msaa_depth});
    const nt_render_target_t resolve_mask = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = mask});
    const nt_render_target_t mask_view_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = mask_view});
    const nt_render_target_t prepass = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = msaa_depth});
    const nt_render_target_t resolve_first = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = first, .depth = depth});
    const nt_render_target_t resolve_depth = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = depth});
    const nt_render_target_t resolve_second = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = second});
    const nt_render_target_t view_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = view});
    const nt_program_t edge = s_probe_programs[PROBE_EDGE].program;
    const nt_pipeline_t write = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = edge, .depth_test = true, .depth_write = true, .depth_func = NT_DEPTH_LESS});
    const nt_pipeline_t equal = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = edge, .depth_test = true, .depth_func = NT_DEPTH_EQUAL});
    const nt_pipeline_t copy = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_probe_programs[PROBE_DEPTH_VIEW].program});
    const nt_vertex_input_t input = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {1, 0, 0, 1}, .discard_color = true, .discard_depth = true, .resolve_target = resolve_first});
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = prepass, .clear_depth = 1.0F, .resolve_target = resolve_depth});
    nt_gfx_bind_pipeline(write);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = view_rt});
    nt_gfx_bind_pipeline(copy);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(&(nt_gfx_texture_binding_t){.name = nt_hash32_str("u_depth"), .texture = depth}, 1);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = mask_rt, .load_depth = true, .discard_color = true, .resolve_target = resolve_mask});
    nt_gfx_bind_pipeline(equal);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = mask_view_rt});
    nt_gfx_bind_pipeline(copy);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(&(nt_gfx_texture_binding_t){.name = nt_hash32_str("u_depth"), .texture = mask}, 1);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_color = {0, 0, 1, 1}, .load_depth = true, .discard_color = true, .discard_depth = true, .resolve_target = resolve_second});
    nt_gfx_bind_pipeline(equal);
    nt_gfx_bind_vertex_input(input);
    nt_gfx_apply_texture_bindings(NULL, 0);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    /* read_pixels rows run top-down: the bottom-left corner is inside, the top-right outside. */
    const uint32_t inside = (SIZE - 1) * SIZE * 4;
    const uint32_t outside = (SIZE - 1) * 4;
    uint8_t pixels[SIZE * SIZE * 4] = {0};
    if (nt_gfx_read_pixels(resolve_first, 0, 0, SIZE, SIZE, pixels, sizeof(pixels))) {
        bool red = true;
        for (uint32_t i = 0; i < SIZE * SIZE; i++) {
            red = red && pixels[i * 4U] == 255 && pixels[(i * 4U) + 1U] == 0 && pixels[(i * 4U) + 2U] == 0;
        }
        result |= red ? 2U : 0U;
    }
    if (nt_gfx_read_pixels(view_rt, 0, 0, SIZE, SIZE, pixels, sizeof(pixels))) {
        result |= pixels[inside] >= 127U && pixels[inside] <= 128U && pixels[outside] == 255U ? 4U : 0U;
    }
    if (nt_gfx_read_pixels(resolve_second, 0, 0, SIZE, SIZE, pixels, sizeof(pixels))) {
        uint32_t partial = 0;
        for (uint32_t i = 0; i < SIZE * SIZE; i++) {
            partial += pixels[(i * 4U) + 1U] > 8U && pixels[(i * 4U) + 1U] < 247U;
        }
        result |= (partial > 0) == (samples > 1) && pixels[inside + 1U] == 255U && pixels[outside + 2U] == 255U ? 8U : 0U;
    }
    if (nt_gfx_read_pixels(mask_view_rt, 0, 0, SIZE, SIZE, pixels, sizeof(pixels))) {
        uint32_t partial = 0;
        for (uint32_t i = 0; i < SIZE * SIZE; i++) {
            partial += pixels[i * 4U] > 8U && pixels[i * 4U] < 247U;
        }
        result |= (partial > 0) == (samples > 1) && pixels[inside] == 255U && pixels[outside] == 0U ? 16U : 0U;
    }
    nt_gfx_destroy_vertex_input(input);
    nt_gfx_destroy_texture(msaa);
    nt_gfx_destroy_texture(msaa_depth);
    nt_gfx_destroy_texture(msaa_mask);
    nt_gfx_destroy_texture(mask);
    nt_gfx_destroy_texture(mask_view);
    nt_gfx_destroy_texture(first);
    nt_gfx_destroy_texture(second);
    nt_gfx_destroy_texture(view);
    nt_gfx_destroy_texture(depth);
    return result;
}

static double s_observe_values[40];
/* Requests every other frame: a request consumed at begin_frame replaces the capture it
 * just finished, so the unrequested frame between keeps that capture readable. */
#if NT_GFX_CAPTURE_ENABLED
static bool s_observe_repeat;
static bool s_observe_request_now;
#endif
EMSCRIPTEN_KEEPALIVE void nt_test_observe_record(int enabled) {
#if NT_GFX_CAPTURE_ENABLED
    s_observe_repeat = enabled != 0;
#else
    (void)enabled;
#endif
}
EMSCRIPTEN_KEEPALIVE double nt_test_observe_value(int index) {
    /* JS-supplied index: an out-of-range probe reads as -1 instead of trapping. */
    if (index < 0 || index >= (int)(sizeof(s_observe_values) / sizeof(s_observe_values[0]))) {
        return -1.0;
    }
    return s_observe_values[index];
}
EMSCRIPTEN_KEEPALIVE uint32_t nt_test_observe_probe(int mode) {
    memset(s_observe_values, 0, sizeof(s_observe_values));
#if NT_GFX_CAPTURE_ENABLED
    if (mode != 0) {
        nt_gfx_capture_request();
    }
#endif
    /* Close the frame JS called into, so the probe's work is one frame of its own. */
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const uint8_t pixels[16] = {64, 128, 192, 255, 64, 128, 192, 255, 64, 128, 192, 255, 64, 128, 192, 255};
    nt_buffer_t buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16});
    nt_gfx_update_buffer(buffer, 0, pixels, 16);
    nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = pixels});
    nt_texture_t spare = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_gfx_update_texture(spare, (nt_texture_rect_t){.w = 2, .h = 2}, pixels);
    nt_gfx_counters_t preparation = g_nt_gfx.counters;
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8});
    if (color.id == 0) {
        nt_gfx_destroy_texture(texture);
        nt_gfx_destroy_texture(spare);
        nt_gfx_destroy_buffer(buffer);
        nt_gfx_end_frame();
        return 0;
    }
    nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_probe_programs[PROBE_OBSERVE].program});
    nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(vi);
    const float tint[4] = {1, 1, 1, 1};
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("tex"), .texture = texture};
    for (uint32_t i = 0; i < 2; i++) {
        nt_gfx_apply_texture_bindings(&binding, 1);
        nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, tint, sizeof(tint));
    }
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    uint8_t pixel[4] = {0};
    bool read = nt_gfx_read_pixels(target, 0, 0, 1, 1, pixel, sizeof(pixel));
    nt_gfx_destroy_vertex_input(vi);
    nt_gfx_destroy_texture(color);
    nt_gfx_destroy_texture(texture);
    nt_gfx_destroy_texture(spare);
    nt_gfx_destroy_buffer(buffer);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_end_frame();
    const nt_gfx_counters_t counters = g_nt_gfx.last_frame;
    s_observe_values[1] = NT_GFX_CAPTURE_ENABLED;
    s_observe_values[3] = nt_gfx_draw_calls(&counters);
    s_observe_values[4] = (double)preparation.buffer_upload_bytes;
    s_observe_values[5] = (double)preparation.texture_upload_bytes;
    s_observe_values[6] = counters.gl[NT_GFX_GL_glUseProgram];
    s_observe_values[7] = counters.gl[NT_GFX_GL_glBindVertexArray];
    s_observe_values[8] = counters.gl[NT_GFX_GL_glBindTexture];
    s_observe_values[9] = counters.gl[NT_GFX_GL_glBindSampler];
    s_observe_values[10] = counters.gl[NT_GFX_GL_glBindBufferRange] + counters.gl[NT_GFX_GL_glUniform1i];
    s_observe_values[14] = (double)counters.buffer_upload_bytes;
    s_observe_values[15] = (double)counters.texture_upload_bytes;
    s_observe_values[16] = (double)counters.buffer_upload_calls;
    s_observe_values[17] = (double)counters.texture_upload_calls;
    const nt_gfx_gl_call_t uploads[] = {NT_GFX_GL_glBufferData, NT_GFX_GL_glBufferSubData, NT_GFX_GL_glTexImage2D, NT_GFX_GL_glTexSubImage2D, NT_GFX_GL_glCompressedTexImage2D};
    for (uint32_t j = 0; j < 5; j++) {
        s_observe_values[26 + j] = counters.gl[uploads[j]];
    }
#if NT_GFX_CAPTURE_ENABLED
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    s_observe_values[12] = capture.count;
    s_observe_values[18] = (double)capture.counters.frame_sequence;
    s_observe_values[19] = (double)counters.frame_sequence;
    const nt_gfx_gl_call_t calls[] = {NT_GFX_GL_glUseProgram, NT_GFX_GL_glBindVertexArray, NT_GFX_GL_glBindTexture, NT_GFX_GL_glBindSampler, NT_GFX_GL_glBindBufferRange, NT_GFX_GL_glUniform1i};
    for (uint32_t i = 0; i < capture.count; i++) {
        if (capture.events[i].kind != NT_GFX_EVENT_BACKEND) {
            continue;
        }
        for (uint32_t j = 0; j < 6; j++) {
            if (capture.events[i].detail == (uint32_t)calls[j]) {
                s_observe_values[20 + j]++;
            }
        }
    }
#endif
    return read ? ((uint32_t)pixel[0] | ((uint32_t)pixel[1] << 8) | ((uint32_t)pixel[2] << 16) | ((uint32_t)pixel[3] << 24)) : 0;
}

EMSCRIPTEN_KEEPALIVE double nt_test_gpu_command(int operation, int segment) {
    const char *names[] = {"diagnostics-a", "diagnostics-b", "diagnostics-c"};
    NT_ASSERT(segment >= 0 && segment < 3);
    switch (operation) {
    /* Segment commands are recorded; a frame of their own executes their GL work before the hook returns. */
    case 0:
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
        nt_gfx_begin_segment(names[segment]);
        nt_gfx_end_frame();
        break;
    case 1:
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
        nt_gfx_end_segment();
        nt_gfx_end_frame();
        break;
    case 2:
        nt_gfx_set_gpu_timing_enabled(false);
        break;
    case 3:
        nt_gfx_set_gpu_timing_enabled(true);
        break;
    case 4:
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
        nt_gfx_end_frame();
        break;
    case 5: {
        uint64_t ns = 0;
        return nt_gfx_poll_segment_time_ns(names[segment], &ns) ? (double)ns : -1.0;
    }
    default:
        NT_ASSERT(false);
        break;
    }
    return 0.0;
}
EMSCRIPTEN_KEEPALIVE const char *nt_test_input_buffer(void) { return s_state.cyrillic; }
EMSCRIPTEN_KEEPALIVE int nt_test_mouse(void) { return (g_nt_input.pointers[0].active ? 1 : 0) | (g_nt_input.pointers[0].buttons[NT_BUTTON_LEFT].is_down ? 2 : 0); }

EMSCRIPTEN_KEEPALIVE void nt_test_mouse_lock(int lock) { nt_window_set_mouse_lock(lock != 0); }
EMSCRIPTEN_KEEPALIVE void nt_test_cursor(uint32_t cursor) { nt_window_set_cursor(cursor); }
EMSCRIPTEN_KEEPALIVE void nt_test_cursor_image(uint32_t cursor, int seed) {
    uint8_t rgba[6 * 4 * 4];
    for (int i = 0; i < (int)sizeof rgba; i++) {
        rgba[i] = (uint8_t)((i * 37) + seed); /* low alpha too: cursor.spec.ts compares every byte */
    }
    nt_window_set_cursor_image(cursor, &(nt_cursor_image_desc_t){.rgba = rgba, .width = 6, .height = 4, .hot_x = 5, .hot_y = 3, .size = 4});
}
EMSCRIPTEN_KEEPALIVE double nt_test_display_scale(void) { return (double)g_nt_window.display_scale; }

#if NT_INPUT_MAX_GAMEPADS
static char s_nt_first_frame_pads[(NT_INPUT_MAX_GAMEPADS * 192) + 16];
static bool s_nt_first_frame_captured;

static size_t format_gamepads_json(char *dst, size_t cap) {
    size_t len = (size_t)snprintf(dst, cap, "[");
    for (int i = 0; i < NT_INPUT_MAX_GAMEPADS; i++) {
        const nt_gamepad_t *g = &g_nt_input.gamepads[i];
        len += (size_t)snprintf(dst + len, cap - len, "%s{\"connected\":%d,\"vid\":%u,\"pid\":%u,\"down\":%u,\"pressed\":%u,\"released\":%u,\"axes\":[%g,%g,%g,%g,%g,%g]}", i ? "," : "",
                                g->connected ? 1 : 0, (unsigned)g->vid, (unsigned)g->pid, (unsigned)g->down, (unsigned)g->pressed, (unsigned)g->released, (double)g->axes[0], (double)g->axes[1],
                                (double)g->axes[2], (double)g->axes[3], (double)g->axes[4], (double)g->axes[5]);
    }
    len += (size_t)snprintf(dst + len, cap - len, "]");
    return len;
}

EMSCRIPTEN_KEEPALIVE const char *nt_test_gamepad_first_frame(void) { return s_nt_first_frame_captured ? s_nt_first_frame_pads : "[]"; }
EMSCRIPTEN_KEEPALIVE void nt_test_player_enabled(int enabled) { nt_input_set_player_enabled(enabled != 0); }
#endif

/* Pump and poll, then read before another browser task or the UI can consume this frame's edges and chars. */
EMSCRIPTEN_KEEPALIVE const char *nt_test_input_poll(void) {
    static char snapshot[8192 + (NT_INPUT_MAX_GAMEPADS * 192)];
    /* Worst case per entry: key "[1,1,1]," 8, pointer object 160, codepoint 11, gamepad object 192; the snprintf sums never wrap. */
    _Static_assert((NT_KEY_COUNT * 8) + (NT_INPUT_MAX_POINTERS * 160) + (NT_INPUT_CHAR_MAX * 11) + (NT_INPUT_MAX_GAMEPADS * 192) + 192 <= sizeof(snapshot), "input_poll snapshot");
    nt_window_poll();
    nt_input_poll();
    size_t len =
        (size_t)snprintf(snapshot, sizeof(snapshot), "{\"dpr\":%g,\"lock\":%d,\"dx\":%g,\"dy\":%g,\"relativeX\":%g,\"relativeY\":%g,\"keys\":[", (double)g_nt_window.dpr, (int)g_nt_window.mouse_lock,
                         (double)g_nt_input.pointers[0].dx, (double)g_nt_input.pointers[0].dy, (double)g_nt_input.mouse_relative_dx, (double)g_nt_input.mouse_relative_dy);
    for (int i = 0; i < NT_KEY_COUNT; i++) {
        const nt_key_t key = (nt_key_t)i;
        len += (size_t)snprintf(snapshot + len, sizeof(snapshot) - len, "%s[%d,%d,%d]", i ? "," : "", nt_input_key_is_down(key), nt_input_key_is_pressed(key), nt_input_key_is_released(key));
    }
    len += (size_t)snprintf(snapshot + len, sizeof(snapshot) - len, "],\"pointers\":[");
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        const nt_pointer_t *p = &g_nt_input.pointers[i];
        const nt_button_state_t *b = &p->buttons[NT_BUTTON_LEFT];
        len += (size_t)snprintf(snapshot + len, sizeof(snapshot) - len, "%s{\"id\":%u,\"active\":%d,\"down\":%d,\"pressed\":%d,\"released\":%d,\"x\":%g,\"y\":%g,\"wheel\":%g}", i ? "," : "", p->id,
                                p->active, b->is_down, b->is_pressed, b->is_released, (double)p->x, (double)p->y, (double)p->wheel_dy);
    }
    len += (size_t)snprintf(snapshot + len, sizeof(snapshot) - len, "],\"chars\":[");
    uint32_t cp = 0;
    bool first = true;
    while (nt_input_pop_char(&cp)) {
        len += (size_t)snprintf(snapshot + len, sizeof(snapshot) - len, "%s%u", first ? "" : ",", cp);
        first = false;
    }
#if NT_INPUT_MAX_GAMEPADS
    len += (size_t)snprintf(snapshot + len, sizeof(snapshot) - len, "],\"gamepads\":");
    len += format_gamepads_json(snapshot + len, sizeof(snapshot) - len);
    (void)snprintf(snapshot + len, sizeof(snapshot) - len, "}");
#else
    (void)snprintf(snapshot + len, sizeof(snapshot) - len, "]}");
#endif
    return snapshot;
}
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_walk_text_cmd_count(void) { return nt_ui_get_last_walk_text_command_count(s_ctx); }
EMSCRIPTEN_KEEPALIVE float nt_test_field_css_x(void) { return s_nt_field_css_x; }
EMSCRIPTEN_KEEPALIVE float nt_test_field_css_y(void) { return s_nt_field_css_y; }
EMSCRIPTEN_KEEPALIVE float nt_test_field_css_w(void) { return s_nt_field_css_w; }
EMSCRIPTEN_KEEPALIVE float nt_test_field_css_h(void) { return s_nt_field_css_h; }
EMSCRIPTEN_KEEPALIVE int nt_test_field_visible(void) { return s_nt_field_visible; }
EMSCRIPTEN_KEEPALIVE void nt_test_hide_probe(int mode) {
    NT_ASSERT(mode >= 0 && mode <= 2);
    s_nt_hidden_probe = mode;
}
/* http acceptance state (http.spec.ts): one request at a time, byte-exact echo check in C */
static uint8_t s_nt_http_body[300];
static uint32_t s_nt_http_body_size;
static nt_http_request_t s_nt_http_req;
static nt_pack_t s_nt_http_pack_id;

/* The server answers the first two requests with this status. */
EMSCRIPTEN_KEEPALIVE void nt_test_pack_open(int status) {
    char url[16];
    (void)snprintf(url, sizeof url, "/pack-%d", status);
    nt_resource_unload(s_nt_http_pack_id);
    s_nt_http_pack_id = nt_resource_open_url(url, &(nt_resource_url_options_t){.max_attempts = 3, .retry_delay_ms = 50, .max_retry_delay_ms = 50});
}
EMSCRIPTEN_KEEPALIVE int nt_test_pack_state(void) { return (int)nt_resource_pack_state(s_nt_http_pack_id); }
EMSCRIPTEN_KEEPALIVE int nt_test_pack_progress(int want_total) {
    uint32_t received = 0;
    uint32_t total = 0;
    nt_resource_pack_progress(s_nt_http_pack_id, &received, &total);
    return (int)(want_total != 0 ? total : received);
}

EMSCRIPTEN_KEEPALIVE void nt_test_http_post_echo(void) {
    s_nt_http_body_size = (uint32_t)sizeof(s_nt_http_body);
    for (uint32_t i = 0; i < s_nt_http_body_size; i++) {
        s_nt_http_body[i] = (uint8_t)(i * 7U); /* includes 0x00 bytes — catches string-truncating paths */
    }
    const char *hdrs[] = {"X-NT-Test", "neotolis"};
    nt_http_options_t opts = {
        .method = "POST",
        .body = s_nt_http_body,
        .body_size = s_nt_http_body_size,
        .content_type = "application/json",
        .headers = hdrs,
        .header_count = 1,
        .timeout_ms = 10000,
    };
    s_nt_http_req = nt_http_request_ex("/echo", &opts);
}
EMSCRIPTEN_KEEPALIVE void nt_test_http_get_404(void) { s_nt_http_req = nt_http_request("/status404"); }
EMSCRIPTEN_KEEPALIVE void nt_test_http_get_slow_timeout(int idle) {
    nt_http_options_t opts = {.timeout_ms = idle ? 0 : 300, .idle_timeout_ms = idle ? 300 : 0};
    s_nt_http_req = nt_http_request_ex("/slow", &opts);
}
EMSCRIPTEN_KEEPALIVE void nt_test_http_get_slow(void) { s_nt_http_req = nt_http_request("/slow"); }
EMSCRIPTEN_KEEPALIVE void nt_test_http_get_drip(void) {
    nt_http_options_t opts = {.idle_timeout_ms = 500};
    s_nt_http_req = nt_http_request_ex("/drip", &opts);
}
EMSCRIPTEN_KEEPALIVE int nt_test_http_state(void) { return (int)nt_http_state(s_nt_http_req); }
EMSCRIPTEN_KEEPALIVE int nt_test_http_status(void) { return (int)nt_http_status(s_nt_http_req); }
EMSCRIPTEN_KEEPALIVE int nt_test_http_total(void) {
    uint32_t total = 0;
    nt_http_progress(s_nt_http_req, NULL, &total);
    return (int)total;
}
EMSCRIPTEN_KEEPALIVE const char *nt_test_http_headers(void) {
    const char *h = nt_http_response_headers(s_nt_http_req);
    return h != NULL ? h : "";
}
/* 1 = echoed body byte-exact, 0 = mismatch, -1 = not DONE. Takes the data and frees the slot. */
EMSCRIPTEN_KEEPALIVE int nt_test_http_verify_echo(void) {
    uint32_t size = 0;
    uint8_t *data = nt_http_take_data(s_nt_http_req, &size);
    if (data == NULL) {
        return -1;
    }
    int ok = (size == s_nt_http_body_size && memcmp(data, s_nt_http_body, size) == 0) ? 1 : 0;
    free(data);
    nt_http_free(s_nt_http_req);
    return ok;
}
EMSCRIPTEN_KEEPALIVE void nt_test_http_free(void) { nt_http_free(s_nt_http_req); }

EMSCRIPTEN_KEEPALIVE int nt_test_rich_link_present(void) { return s_nt_rich_link_present; }
EMSCRIPTEN_KEEPALIVE float nt_test_rich_link_css_x(void) { return s_nt_rich_link_css_x; }
EMSCRIPTEN_KEEPALIVE float nt_test_rich_link_css_y(void) { return s_nt_rich_link_css_y; }
EMSCRIPTEN_KEEPALIVE float nt_test_rich_link_css_w(void) { return s_nt_rich_link_css_w; }
EMSCRIPTEN_KEEPALIVE float nt_test_rich_link_css_h(void) { return s_nt_rich_link_css_h; }
EMSCRIPTEN_KEEPALIVE unsigned int nt_test_rich_link_clicks(void) { return s_state.link_clicks; }

/* ?crash=trap|abort|reject|jserror crashes a running frame after filling the log ring; ?crash=read
 * only inits. reject traps inside a Promise callback (unhandledrejection); jserror throws a plain
 * JS Error through wasm frames (the stack-text branch of the capture filter). */
enum { CRASH_OFF, CRASH_TRAP, CRASH_ABORT, CRASH_READ, CRASH_REJECT, CRASH_JS_ERROR };
#if NT_LOG_MIN_LEVEL <= 2
static const char *const k_crash_modes[] = {"", "trap", "abort", "read", "reject", "jserror"};
#endif
EMSCRIPTEN_KEEPALIVE void nt_test_crash_trap(void) { __builtin_trap(); }
/* clang-format off */
EM_JS(void, nt_test_crash_reject, (void), {
    Promise.resolve().then(function() { _nt_test_crash_trap(); });
})
EM_JS(void, nt_test_crash_js_error, (void), {
    throw new Error("crash probe js error");
})
/* clang-format on */
static uint32_t s_nt_crash_mode;
static uint32_t s_nt_crash_frames;
static char s_nt_crash_record[32768];
EMSCRIPTEN_KEEPALIVE const char *nt_test_crash_load(void) {
    (void)nt_crash_load_previous(s_nt_crash_record, (uint32_t)sizeof(s_nt_crash_record));
    return s_nt_crash_record;
}
EMSCRIPTEN_KEEPALIVE void nt_test_crash_clear(void) { nt_crash_clear_previous(); }

static void crash_probe_step(void) {
    if (s_nt_crash_mode == CRASH_OFF || s_nt_crash_mode == CRASH_READ || ++s_nt_crash_frames < 3U) {
        return;
    }
    uint32_t mode = s_nt_crash_mode;
    s_nt_crash_mode = CRASH_OFF; /* reject leaves the frame loop running */
    char context[] = "level=forest\nphase=loading\rcheckpoint=7";
    nt_crash_set_context(context);
    volatile char *source = context;
    for (size_t i = 0; i < sizeof(context) - 1U; i++) {
        source[i] = '?';
    }
    /* Grow the heap first: the capture must read the ring through the replaced memory views. */
    volatile char *grow = (volatile char *)malloc(emscripten_get_heap_size() + (16U << 20));
    NT_ASSERT(grow);
    grow[0] = 1;
    for (uint32_t i = 0; i < 300U; i++) {
        nt_log_warn("crash probe line %u: проверка кольца", i);
    }
    nt_log_error("crash probe token-%s", k_crash_modes[mode]);
    if (mode == CRASH_TRAP) {
        __builtin_trap();
    }
    if (mode == CRASH_REJECT) {
        nt_test_crash_reject();
        return;
    }
    if (mode == CRASH_JS_ERROR) {
        nt_test_crash_js_error();
    }
    abort();
}

/* clang-format off */
/* Force-include UTF8ToString for input_buffer(). The C getters are KEEPALIVE (live as bare _name in the
 * glue scope); bare access + EM_JS_DEPS is Closure-safe, no exported-methods list. */
EM_JS_DEPS(nt_browser_app_test_hooks, "$UTF8ToString")

EM_JS(unsigned int, nt_test_rich_composition_mode, (void), {
    const query = new URLSearchParams(window.location.search);
    const mode = query.get('rich_composition');
    if (mode !== 'clip' && mode !== 'open') return 0;
    return 1 | (mode === 'clip' ? 2 : 0) | (query.get('rich_effect') === 'off' ? 4 : 0);
})

EM_JS(unsigned int, nt_test_input_wrap, (void), {
    return new URLSearchParams(window.location.search).has('input_wrap') ? 1 : 0;
})

EM_JS(uint32_t, nt_test_crash_mode, (void), {
    return Math.max(0, ["", "trap", "abort", "read", "reject", "jserror"].indexOf(new URLSearchParams(window.location.search).get("crash") || ""));
})

/* Quoted keys keep the Playwright-facing API stable under Closure. */
EM_JS(void, nt_test_install_hooks, (void), {
    window['__nt'] = {
        get 'ready'() { return _nt_test_ready() !== 0; },
        'input_buffer': function() { return UTF8ToString(_nt_test_input_buffer()); },
        'mouse_lock': function(lock) { _nt_test_mouse_lock(lock ? 1 : 0); },
        'cursor': function(cursor) { _nt_test_cursor(cursor); },
        'cursor_image': function(cursor, seed) { _nt_test_cursor_image(cursor, seed); },
        'display_scale': function() { return _nt_test_display_scale(); },
        'input_poll': function() { return JSON.parse(UTF8ToString(_nt_test_input_poll())); },
        'mouse': function() { var m = _nt_test_mouse(); return { 'active': (m & 1) !== 0, 'down': (m & 2) !== 0 }; },
        'walk_text_cmd_count': function() { return _nt_test_walk_text_cmd_count() >>> 0; },
        'drawn_frames': function() { return _nt_test_drawn_frames() >>> 0; },
        'restore_frames': function() { return _nt_test_restore_frames() >>> 0; },
        'programs_ready': function() { return _nt_test_programs_ready() !== 0; },
        'float_texture_linear': function() { return _nt_test_float_texture_linear() !== 0; },
        'diagnostics_config': function() {
            return { 'preset': UTF8ToString(_nt_test_diagnostics_preset()), 'log': _nt_test_diagnostics_config(0),
                'ui': _nt_test_diagnostics_config(1), 'gpu': _nt_test_diagnostics_config(2), 'metrics': _nt_test_diagnostics_config(3) };
        },
        'pass_actions_probe': function(mode) { return _nt_test_pass_actions_probe(mode); },
        'present_probe': function() { return _nt_test_present_probe(); },
        'observe_probe': function(mode) { return _nt_test_observe_probe(mode); },
        'observe_value': function(index) { return _nt_test_observe_value(index); },
        'observe_record': function(enabled) { _nt_test_observe_record(enabled); },
        'gpu_supported': function() { return _nt_test_gpu_supported() !== 0; },
        'float_probe': function(useTexture) { return _nt_test_float_probe(useTexture); },
        'loss_window': function(step) { return _nt_test_loss_window(step) >>> 0; },
        'loss_seen': function() { return _nt_test_loss_seen() !== 0; },
        'basis_ready': function() { return _nt_test_basis_ready() !== 0; },
        'basis_format': function() { return _nt_test_basis_format(); },
        'basis_rgb_format': function() { return _nt_test_basis_rgb_format(); },
        'srgb': function() { return [_nt_test_basis_srgb_format(), _nt_test_basis_srgb_rgb_format(), _nt_test_basis_srgb_sample(0) >>> 0, _nt_test_basis_srgb_sample(7) >>> 0, _nt_test_srgb_texel_sample() >>> 0]; },
        'hdr': function() { return [_nt_test_hdr_format(), _nt_test_hdr_sample(0) >>> 0, _nt_test_hdr_sample(2) >>> 0]; },
        'basis_caps': function() { return _nt_test_basis_caps(); },
        'basis_build_targets': function() { return _nt_test_basis_build_targets(); },
        'basis_build_codecs': function() { return _nt_test_basis_build_codecs(); },
        'basis_sample': function(level) { return _nt_test_basis_sample(level) >>> 0; },
        'shape_stroke_probe': function() { return _nt_test_shape_stroke_probe() >>> 0; },
        'mesh_color_probe': function() { return _nt_test_mesh_color_probe() >>> 0; },
        'contents_probe': function() { return _nt_test_contents_probe() >>> 0; },
        'contents_value': function(index) { return _nt_test_contents_value(index); },
        'contents_lost_probe': function() { return _nt_test_contents_lost_probe() >>> 0; },
        'contents_budget_probe': function() { return _nt_test_contents_budget_probe() >>> 0; },
        'contents_array_probe': function() { return _nt_test_contents_array_probe() >>> 0; },
        'gpu_command': function(operation, segment) { return _nt_test_gpu_command(operation, segment || 0); },
        'hide_probe': function(mode) { _nt_test_hide_probe(mode); },
        'field_visible': function() { return _nt_test_field_visible() !== 0; },
        'field_css': function() {
            return { 'x': _nt_test_field_css_x(), 'y': _nt_test_field_css_y(), 'w': _nt_test_field_css_w(), 'h': _nt_test_field_css_h() };
        },
        'rich_link_css': function() {
            return { 'present': _nt_test_rich_link_present() !== 0, 'x': _nt_test_rich_link_css_x(), 'y': _nt_test_rich_link_css_y(), 'w': _nt_test_rich_link_css_w(), 'h': _nt_test_rich_link_css_h() };
        },
        'rich_link_clicks': function() { return _nt_test_rich_link_clicks() >>> 0; }
    };
})

/* A second block because one EM_JS body must stay under the 4095-character C string limit. */
EM_JS(void, nt_test_install_io_hooks, (void), {
    Object.assign(window['__nt'], {
        'msaa_probe': function(samples) { return _nt_test_msaa_probe(samples); },
        'http_post_echo': function() { _nt_test_http_post_echo(); },
        'http_get_404': function() { _nt_test_http_get_404(); },
        'http_get_slow_timeout': function(idle) { _nt_test_http_get_slow_timeout(idle ? 1 : 0); },
        'http_get_slow': function() { _nt_test_http_get_slow(); },
        'http_get_drip': function() { _nt_test_http_get_drip(); },
        'pack_open': function(status) { _nt_test_pack_open(status); },
        'pack_state': function() { return _nt_test_pack_state(); },
        'pack_progress': function(wantTotal) { return _nt_test_pack_progress(wantTotal); },
        'http_state': function() { return _nt_test_http_state(); },
        'http_status': function() { return _nt_test_http_status(); },
        'http_total': function() { return _nt_test_http_total(); },
        'http_headers': function() { return UTF8ToString(_nt_test_http_headers()); },
        'http_verify_echo': function() { return _nt_test_http_verify_echo(); },
        'http_free': function() { _nt_test_http_free(); },
        'crash_load': function() { return UTF8ToString(_nt_test_crash_load()); },
        'crash_clear': function() { _nt_test_crash_clear(); },
        'skeletal_bank_probe': function() { return _nt_test_skeletal_bank_probe() >>> 0; },
        'skeletal_v1_multipass_probe': function() { return _nt_test_skeletal_v1_multipass_probe() >>> 0; },
        'skeletal_v1_restore_probe': function(step) { return _nt_test_skeletal_v1_restore_probe(step) >>> 0; }
    });
})
#if NT_INPUT_MAX_GAMEPADS
EM_JS(void, nt_test_install_gamepad_hooks, (void), {
    Object.assign(window['__nt'], {
        'gamepad_enabled': true,
        'gamepad_first_frame': function() { return JSON.parse(UTF8ToString(_nt_test_gamepad_first_frame())); },
        'player_enabled': function(on) { _nt_test_player_enabled(on ? 1 : 0); }
    });
})
#endif
/* clang-format on */
#endif /* __EMSCRIPTEN__ */
// #endregion

// #region rich block (one clickable link)
static inline uint32_t quest_link_id(void) {
    return nt_hash32_str("quest").value;
}

static nt_ui_rich_style_t rich_base_style(void) {
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    for (uint32_t i = 0; i < 4U; i++) {
        base.font_id[i] = s_rich_font[i];
    }
    base.color_abgr = 0xFFEBE4E1U; /* near-white body (0xAABBGGRR) */
    base.default_atlas = s_atlas_handle;
    return base;
}

/* Minimal code-first block: some text + one clickable quest <link>. res carries first_link_rect so the
 * hooks recover the link's block-local rect. */
static void render_rich(nt_ui_context_t *ctx) {
    nt_ui_rich_style_t base = rich_base_style();
    nt_ui_rich_begin(ctx, &base);
    nt_ui_rich_push_bold(ctx);
    nt_ui_rich_text_n(ctx, "DRAKE", 5U);
    nt_ui_rich_pop(ctx);
    nt_ui_rich_text_n(ctx, " quest -- accept it: ", 21U);
    nt_ui_rich_push_color(ctx, 0xFFE0A040U); /* link blue */
    nt_ui_rich_link(ctx, quest_link_id());
    nt_ui_rich_text_n(ctx, "[Accept quest]", 14U);
    nt_ui_rich_link(ctx, 0U); /* end link -- set/clear, NOT a push */
    nt_ui_rich_pop(ctx);      /* color */
    nt_ui_rich_end(ctx);

    nt_ui_rich_result_t res = {0};
    nt_ui_rich_text(ctx, nt_ui_id("app/rich"), NT_UI_DATA_LAYER(LAYER_TEXT), &base, 560.0F, NT_RICH_ALIGN_LEFT, s_state.time, &res);

#if defined(__EMSCRIPTEN__)
    /* Stash the quest link's block-local rect for the per-frame CSS map (rich.spec.ts clicks it). */
    s_nt_rich_link_present = (res.first_link != 0U) ? 1 : 0;
    s_nt_rich_link_local[0] = res.first_link_rect[0];
    s_nt_rich_link_local[1] = res.first_link_rect[1];
    s_nt_rich_link_local[2] = res.first_link_rect[2];
    s_nt_rich_link_local[3] = res.first_link_rect[3];
#endif
    if (res.clicked_link != 0U) {
        s_state.link_clicks++;
    }
}
// #endregion

// #region fixed-time rich composition pixel witness
static float s_rich_composition_speed = 32.0F;

static nt_ui_rich_fx_result_t composition_effect(uint32_t atom_idx, nt_rich_atom_kind_t kind, const float base_xy[2], const float base_wh[2], uint32_t base_color, float time, bool hovered,
                                                 void *user_data) {
    (void)atom_idx;
    (void)kind;
    (void)base_xy;
    (void)base_wh;
    (void)hovered;
    const float *speed = (const float *)user_data;
    nt_ui_rich_fx_result_t result = nt_ui_rich_fx_identity(base_color);
    result.offset_x = time * *speed;
    return result;
}

static const nt_ui_rich_object_size_t composition_object_size = {.width = 320.0F, .height = 32.0F, .ascent = 32.0F};

static void composition_object_draw(void *user_data, float x, float y, float w, float h, uint32_t color, const float world_mat4[16]) {
    (void)user_data;
    const nt_atlas_sprite_t white = nt_atlas_ref_resolve(s_atlas_white);
    if (white.atlas.id == 0) {
        return;
    }
    const float positions[4][2] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    nt_sprite_renderer_set_material(s_sprite_material);
    nt_sprite_renderer_emit_geometry(white, positions, 4U, indices, 6U, world_mat4, color, NULL, 0U);
}

static void render_rich_composition(nt_ui_context_t *ctx) {
    const bool clip = (s_rich_composition_mode & RICH_COMPOSITION_CLIP) != 0U;
    const bool effect = (s_rich_composition_mode & RICH_COMPOSITION_NO_EFFECT) == 0U;
    static const char *const row_ids[] = {"composition/text-row", "composition/image-row", "composition/object-row"};
    static const char *const block_ids[] = {"composition/text", "composition/image", "composition/object"};
    static const uint32_t colors[] = {0xFFFFC040U, 0xFF4040FFU, 0xFF40FF40U};

    /* A fixed parent keeps clip/open layout identical; only the scissor changes. */
    CLAY({.id = CLAY_ID("composition/clip"),
          .layout = {.sizing = {CLAY_SIZING_FIXED(192), CLAY_SIZING_FIXED(192)}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {80.0F, 320.0F}},
          .clip = {.horizontal = clip, .vertical = clip},
          .userData = (void *)NT_UI_DATA_LAYER(LAYER_TEXT)}) {
        for (uint32_t row = 0; row < 3U; row++) {
            CLAY({.id = {.id = nt_ui_id(row_ids[row])}, .layout = {.sizing = {CLAY_SIZING_FIXED(512), CLAY_SIZING_FIXED(56)}}}) {
                nt_ui_rich_style_t base = rich_base_style();
                base.font_size = 32.0F;
                base.color_abgr = colors[row];
                nt_ui_rich_begin(ctx, &base);
                if (effect) {
                    nt_ui_rich_push_effect_fn(ctx, composition_effect, &s_rich_composition_speed);
                }
                if (row == 0U) {
                    nt_ui_rich_text_n(ctx, "MMMMMMMMMMMMMM", 14U);
                } else if (row == 1U) {
                    for (uint32_t image = 0; image < 10U; image++) {
                        nt_atlas_region_ref_t white = nt_atlas_ref(s_atlas_handle, ASSET_ATLAS_REGION_UI_SHOWCASE_ATLAS__WHITE.value);
                        nt_ui_rich_image(ctx, white, NT_RICH_VALIGN_BASELINE, 0.0F, 32.0F);
                    }
                } else {
                    nt_ui_rich_object(ctx, composition_object_size, composition_object_draw, NULL);
                }
                if (effect) {
                    nt_ui_rich_pop(ctx);
                }
                nt_ui_rich_end(ctx);
                nt_ui_rich_text(ctx, nt_ui_id(block_ids[row]), NT_UI_DATA_LAYER(LAYER_TEXT), &base, 512.0F, NT_RICH_ALIGN_LEFT, 0.5F, NULL);
            }
        }
    }
}
// #endregion

// #region frame
/* A second loss during recovery skips rendering and retries next frame.
 * Destroy calls are stale-/{0}-safe, so the step may repeat. */
static bool s_gpu_restore_pending;

static bool gpu_restore_step(void) {
    bool ok = true;
    nt_shape_renderer_restore_gpu();
    nt_postfx_present_restore_gpu();
    /* The probe's mesh and vertex input died with the context. */
    mesh_probe_destroy();
    ok = mesh_probe_create() && ok;
    probe_programs_destroy();
    ok = probe_programs_create() && ok;
#if defined(__EMSCRIPTEN__)
    nt_test_skeletal_probe_on_restore();
#endif
    return ok;
}

static void frame(void) {
    nt_window_poll();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
#if defined(__EMSCRIPTEN__)
    if (g_nt_gfx.last_frame.frame_sequence == s_nt_restore_sequence) {
        s_nt_restore_frames++;
    }
#endif
    if (g_nt_gfx.context_restored) {
#if defined(__EMSCRIPTEN__)
        s_nt_restore_sequence = g_nt_gfx.counters.frame_sequence;
#endif
        /* One-shot per restored event; the GPU recreation below may retry. */
        nt_resource_restore_gpu();
        /* Materials keep their handles and draw again once their programs relink. */
        nt_program_ref_drop(&s_sprite_program);
        nt_program_ref_drop(&s_text_program);
        /* Font sources survive restore; nt_font_step rebuilds their textures. */
        s_gpu_restore_pending = true;
    }
    if (s_gpu_restore_pending) {
        s_gpu_restore_pending = !gpu_restore_step();
    }
    nt_input_poll();
#if defined(__EMSCRIPTEN__) && NT_INPUT_MAX_GAMEPADS
    if (!s_nt_first_frame_captured) {
        s_nt_first_frame_captured = true;
        (void)format_gamepads_json(s_nt_first_frame_pads, sizeof(s_nt_first_frame_pads));
    }
#endif
    nt_arena_reset(&g_nt_mem_scratch);

    nt_http_update();
    take_pack();
    static bool s_basis_assigned; /* this pack stays open: a restore finds its bytes resident */
    if (!s_basis_assigned && nt_resource_pack_state(s_basis_pack_id) == NT_PACK_STATE_READY) {
        nt_resource_assign_all(s_basis_pack_id);
        s_basis_assigned = true;
    }
    nt_resource_step();
    link_programs();

    s_state.time += g_nt_app.dt;

    /* An empty framebuffer (minimized window) skips the UI frame. */
    const bool has_fb = g_nt_window.fb_width > 0 && g_nt_window.fb_height > 0;
    nt_ui_mapping_t ui_mapping = {0};
    nt_frame_uniforms_t uniforms = {0};
    if (has_fb) {
        ui_mapping = nt_ui_compute_scale(UI_REF_W, UI_REF_H, NT_UI_SCALE_EXPAND, (int32_t)g_nt_window.fb_width, (int32_t)g_nt_window.fb_height);
        mat4 view_m;
        mat4 vp;
        glm_mat4_identity(view_m);
        nt_ui_make_screen_view_proj(&ui_mapping, (float *)vp);
        memcpy(uniforms.view_proj, vp, 64);
        memcpy(uniforms.view, view_m, 64);
        memcpy(uniforms.proj, vp, 64);
        uniforms.resolution[0] = (float)ui_mapping.viewport.w;
        uniforms.resolution[1] = (float)ui_mapping.viewport.h;
        uniforms.resolution[2] = 1.0F / (float)ui_mapping.viewport.w;
        uniforms.resolution[3] = 1.0F / (float)ui_mapping.viewport.h;
        uniforms.near_far[0] = -1.0F;
        uniforms.near_far[1] = 1.0F;
    }

    nt_font_step();

    const nt_material_info_t *sprite_info = nt_material_get_info(s_sprite_material);
    const nt_material_info_t *text_info = nt_material_get_info(s_text_material);
    /* A pending restore means renderer buffers may be missing; submitting
     * sprites then asserts by contract, so rendering waits it out. */
    const bool can_render = has_fb && !s_gpu_restore_pending && sprite_info && nt_gfx_program_ready(sprite_info->program) && text_info && nt_gfx_program_ready(text_info->program);

    if (can_render) {
        nt_ui_begin(s_ctx, &(nt_ui_frame_desc_t){.mapping = ui_mapping, .dt = g_nt_app.dt, .pointers = &g_nt_input.pointers[g_nt_input.primary], .pointer_count = 1, .px_per_dp = g_nt_window.dpr});

        const nt_ui_label_style_t *caption = &s_caption;
        const nt_ui_input_style_t *input_style = &s_input_style;
#if defined(__EMSCRIPTEN__)
        if (s_nt_hidden_probe == 1) {
            input_style = &s_nt_hidden_input_style;
        } else if (s_nt_hidden_probe == 2) {
            caption = &s_nt_hidden_caption;
        }
#endif

        CLAY({.id = CLAY_ID("root"),
              .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                         .padding = CLAY_PADDING_ALL(24),
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 16,
                         .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_TOP}},
              .backgroundColor = {18.0F, 20.0F, 26.0F, 255.0F}}) {
            /* Surface 1: Cyrillic input field. */
            nt_ui_label(s_ctx, NT_UI_DATA_LAYER(LAYER_TEXT), "Cyrillic (multi-byte UTF-8)", caption);
            if (s_input_wrap) {
                (void)nt_ui_input_text(s_ctx, NT_UI_DATA_LAYER(LAYER_IMG), LAYER_TEXT, nt_ui_id("app/input_wrap_disabled"), s_input_wrap_disabled, sizeof s_input_wrap_disabled,
                                       &(nt_ui_input_props_t){.keyboard = NT_UI_KB_URL}, input_style, &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(320), CLAY_SIZING_FIXED(40)}}},
                                       false, NULL);
            }
            (void)nt_ui_input_text(s_ctx, NT_UI_DATA_LAYER(LAYER_IMG), LAYER_TEXT, s_id_input_cyrillic, s_state.cyrillic, sizeof s_state.cyrillic,
                                   &(nt_ui_input_props_t){.keyboard = s_input_wrap ? NT_UI_KB_EMAIL : NT_UI_KB_TEXT}, input_style,
                                   &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(320), CLAY_SIZING_FIXED(40)}}}, true, NULL);
            if (s_input_wrap) {
                (void)nt_ui_input_text(s_ctx, NT_UI_DATA_LAYER(LAYER_IMG), LAYER_TEXT, nt_ui_id("app/input_wrap_source"), s_input_wrap_source, sizeof s_input_wrap_source,
                                       &(nt_ui_input_props_t){.password = true}, input_style, &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(320), CLAY_SIZING_FIXED(40)}}}, true,
                                       NULL);
            }

            /* Surface 2: rich-text block with one clickable link. */
            nt_ui_label(s_ctx, NT_UI_DATA_LAYER(LAYER_TEXT), "Rich text (one clickable <link>):", &s_body);
            render_rich(s_ctx);
        }

        if ((s_rich_composition_mode & RICH_COMPOSITION_ENABLED) != 0U) {
            render_rich_composition(s_ctx);
        }

        nt_ui_end(s_ctx);
    }

    nt_gfx_begin_pass(&(nt_pass_desc_t){
        .clear_color = {0.07F, 0.08F, 0.10F, 1.0F},
        .clear_depth = 1.0F,
    });

    if (can_render) {
        nt_gfx_bind_uniform_block(NT_GFX_SLOT_GLOBALS, &uniforms, sizeof(uniforms));

        nt_ui_walk(s_ctx);

#if defined(__EMSCRIPTEN__)
        /* Map the Cyrillic field's layout bbox -> canvas CSS px so Playwright clicks the real widget:
         * layout -> framebuffer px (nt_ui_layout_rect_to_screen) -> CSS px (/dpr). Both are Y-down. */
        {
            const nt_ui_bbox_t fb = nt_ui_get_bbox(s_ctx, s_id_input_cyrillic);
            s_nt_field_visible = fb.found ? 1 : 0;
            if (fb.found) {
                const float dpr = (g_nt_window.dpr > 0.0F) ? g_nt_window.dpr : 1.0F;
                const nt_ui_viewport_t px = nt_ui_layout_rect_to_screen(s_ctx, fb.x, fb.y, fb.x + fb.width, fb.y + fb.height);
                s_nt_field_css_x = ((float)px.x + ((float)px.w * 0.5F)) / dpr;
                s_nt_field_css_y = ((float)px.y + ((float)px.h * 0.5F)) / dpr;
                s_nt_field_css_w = (float)px.w / dpr;
                s_nt_field_css_h = (float)px.h / dpr;
            }
            s_nt_ready = 1;
        }
        /* Map the quest link's block-local rect -> canvas CSS px (same map, via the block bbox). */
        {
            const nt_ui_bbox_t rb = nt_ui_get_bbox(s_ctx, nt_ui_id("app/rich"));
            if (rb.found && s_nt_rich_link_present) {
                const float dpr = (g_nt_window.dpr > 0.0F) ? g_nt_window.dpr : 1.0F;
                const float lx = rb.x + s_nt_rich_link_local[0];
                const float ly = rb.y + s_nt_rich_link_local[1];
                const nt_ui_viewport_t px = nt_ui_layout_rect_to_screen(s_ctx, lx, ly, lx + s_nt_rich_link_local[2], ly + s_nt_rich_link_local[3]);
                s_nt_rich_link_css_x = ((float)px.x + ((float)px.w * 0.5F)) / dpr;
                s_nt_rich_link_css_y = ((float)px.y + ((float)px.h * 0.5F)) / dpr;
                s_nt_rich_link_css_w = (float)px.w / dpr;
                s_nt_rich_link_css_h = (float)px.h / dpr;
            }
        }
#endif /* __EMSCRIPTEN__ */

        mesh_probe_draw(); /* on top of the UI so the spec can pixel-probe it */
#ifdef __EMSCRIPTEN__
        /* Count frames that actually submitted geometry: reaching the draw path
         * proves nothing if every renderer skipped. */
        if (nt_gfx_draw_calls(&g_nt_gfx.counters) > 0U) {
            s_nt_drawn_frames++;
        }
#endif
    }

    nt_gfx_end_pass();
    nt_gfx_end_frame();

#if defined(__EMSCRIPTEN__)
    if (g_nt_gfx.context_restored) {
        s_observe_values[31] = g_nt_gfx.counters.gl[NT_GFX_GL_glGetString];
    }
#endif

    nt_window_swap_buffers();
#if defined(__EMSCRIPTEN__)
    crash_probe_step();
#endif
#if defined(__EMSCRIPTEN__) && NT_GFX_CAPTURE_ENABLED
    s_observe_request_now = !s_observe_request_now;
    if (s_observe_repeat && s_observe_request_now) {
        nt_gfx_capture_request();
    }
#endif
}
// #endregion

// #region main + init
int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    nt_engine_config_t config = {0};
    config.app_name = "browser_smoke";
    if (nt_engine_init(&config) != NT_OK) {
        return 1;
    }
    nt_log_info("browser_smoke: %s build (%s)", nt_engine_build_string(), nt_engine_preset_string());

#if defined(__EMSCRIPTEN__)
    s_nt_crash_mode = nt_test_crash_mode();
    if (s_nt_crash_mode != CRASH_OFF) {
        nt_crash_init("nt.test.crash", "browser_smoke-test");
    }
#endif

    g_nt_window.width = 1280;
    g_nt_window.height = 800;
    nt_window_init();
    nt_input_init();

    nt_gfx_desc_t gfx_desc = nt_gfx_desc_defaults();
    gfx_desc.max_shaders = 48;
    gfx_desc.max_programs = 24;
    gfx_desc.max_pipelines = 24;
    gfx_desc.capture_capacity = 16384;
    gfx_desc.capture_string_capacity = 512U * 1024U;
    gfx_desc.frame_capacity[NT_GFX_FRAME_VERTEX] = 512U * 1024U; /* the mesh probe's instances, the sprites, the text and the shape probe */
    _Static_assert(NT_GFX_MAX_VERTEX_STREAMS >= 2, "the mesh probe draws from a second vertex stream");
    gfx_desc.frame_capacity[NT_GFX_FRAME_VERTEX + 1] = 1024U; /* the mesh probe's skinned instances */
    gfx_desc.frame_capacity[NT_GFX_FRAME_INDEX] = 128U * 1024U;
    nt_gfx_init(&gfx_desc);

    nt_http_init();
    nt_resource_init();
    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof s_scratch_mem);

    nt_resource_register_type(NT_ASSET_TEXTURE, nt_gfx_activate_texture, nt_gfx_deactivate_texture);
    nt_resource_register_type(NT_ASSET_SHADER_CODE, nt_gfx_activate_shader, nt_gfx_deactivate_shader);
    nt_atlas_init(2); /* the ui_showcase pack: two atlases */

    nt_material_init(&(nt_material_desc_t){.max_materials = 8}); /* sprite, text, mesh/skeletal probes */
    nt_font_init(&(nt_font_desc_t){.max_fonts = 5});             /* base + 4 rich faces */

    nt_shape_renderer_init();
    nt_postfx_present_init();
    bool probe_ok = probe_programs_create();
    probe_ok = mesh_probe_create() && probe_ok;
    NT_ASSERT(probe_ok && "probe creation failed at startup"); /* cold start: the context is alive */
    (void)probe_ok;

    nt_ui_module_init();
    nt_ui_create_desc_t ui_desc = nt_ui_create_desc_defaults();
    ui_desc.max_elements = UI_MAX_ELEMENTS;
    s_ctx = nt_ui_create_context(s_ui_arena, sizeof s_ui_arena, &ui_desc);
    NT_ASSERT(s_ctx != NULL && "browser_smoke: failed to create UI context");

    g_nt_app.target_dt = 0.0F;

    /* Reuse the showcase pack (same generated asset ids); the CMake copies ui_showcase.ntpack here. */
    s_pack_id = nt_example_open_pack(NT_EXAMPLE_PACK("ui_showcase", "ui_showcase.ntpack"));

    /* Basis fixture pack, produced per admission set by build_fixture_pack.c. */
    s_basis_pack_id = nt_example_open_pack("assets/basis_fixture.ntpack");

    s_sprite_program.vs = nt_resource_declare(ASSET_SHADER_ASSETS_SHADERS_SPRITE_VERT, NT_ASSET_SHADER_CODE);
    s_sprite_program.label = "browser/sprite";
    s_sprite_program.fs = nt_resource_declare(ASSET_SHADER_ASSETS_SHADERS_SPRITE_FRAG, NT_ASSET_SHADER_CODE);
    s_text_program.vs = nt_resource_declare(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_VERT, NT_ASSET_SHADER_CODE);
    s_text_program.label = "browser/text";
    s_text_program.fs = nt_resource_declare(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_FRAG, NT_ASSET_SHADER_CODE);
    s_atlas_handle = nt_resource_declare(ASSET_ATLAS_UI_SHOWCASE_ATLAS, NT_ASSET_ATLAS);
    s_atlas_white = nt_atlas_ref(s_atlas_handle, ASSET_ATLAS_REGION_UI_SHOWCASE_ATLAS__WHITE.value);
    nt_ui_set_atlas_white_region(s_ctx, s_atlas_handle, ASSET_ATLAS_REGION_UI_SHOWCASE_ATLAS__WHITE.value);
#if defined(__EMSCRIPTEN__)
    /* Resource ids are the hashed asset names. */
#if NT_BASISU_HAS_ETC1S
    s_basis_tex_handle = nt_resource_declare(nt_hash64_str("basis_etc1s_rgba"), NT_ASSET_TEXTURE);
    s_basis_rgb_handle = nt_resource_declare(nt_hash64_str("basis_etc1s_rgb"), NT_ASSET_TEXTURE);
    s_basis_srgb_handle = nt_resource_declare(nt_hash64_str("basis_etc1s_srgb_rgba"), NT_ASSET_TEXTURE);
    s_basis_srgb_rgb_handle = nt_resource_declare(nt_hash64_str("basis_etc1s_srgb_rgb"), NT_ASSET_TEXTURE);
#else
    s_basis_tex_handle = nt_resource_declare(nt_hash64_str("basis_uastc_rgba"), NT_ASSET_TEXTURE);
    s_basis_rgb_handle = nt_resource_declare(nt_hash64_str("basis_uastc_rgb"), NT_ASSET_TEXTURE);
    s_basis_srgb_handle = nt_resource_declare(nt_hash64_str("basis_uastc_srgb_rgba"), NT_ASSET_TEXTURE);
    s_basis_srgb_rgb_handle = nt_resource_declare(nt_hash64_str("basis_uastc_srgb_rgb"), NT_ASSET_TEXTURE);
#endif
    s_srgb_texel_handle = nt_resource_declare(nt_hash64_str("srgb_texel"), NT_ASSET_TEXTURE);
    s_hdr_handle = nt_resource_declare(nt_hash64_str("hdr_rgb9e5"), NT_ASSET_TEXTURE);
#endif

    s_sprite_material = nt_material_create(&(nt_material_create_desc_t){
        .blend = nt_blend_alpha_premultiplied(),
        .depth_test = false,
        .depth_write = false,
        .cull_mode = NT_CULL_NONE,
        .label = "browser_smoke_sprite",
    });
    s_text_material = nt_material_create(&(nt_material_create_desc_t){
        .blend = nt_blend_alpha_premultiplied(),
        .depth_test = false,
        .depth_write = false,
        .cull_mode = NT_CULL_NONE,
        .label = "browser_smoke_text",
    });

    nt_ui_set_sprite_material(s_ctx, s_sprite_material);
    nt_ui_set_text_material(s_ctx, s_text_material);

    s_font = nt_font_create(&(nt_font_create_desc_t){
        .max_glyphs = 256,
        .measure_cache_size = 256,
    });
    for (uint32_t i = 0; i < 4U; i++) {
        s_rich_font[i] = nt_font_create(&(nt_font_create_desc_t){
            .max_glyphs = 256,
            .measure_cache_size = 256,
        });
    }

    /* Flat-color field with a visible idle/focused bg + border (defaults give a valid caret). */
    s_input_style = nt_ui_input_style_defaults();
    s_input_style.text.font_id = 0;
    s_input_style.text.font_size = 22.0F;
    s_input_style.text.color = NT_RGBA8(225, 228, 235, 255);
    s_input_style.placeholder.font_id = 0;
    s_input_style.placeholder.font_size = 22.0F;
    s_input_style.placeholder.color = NT_RGBA8(120, 126, 138, 255);
    s_input_style.pad_x = 10.0F;
    s_input_style.skin[NT_UI_INPUT_IDLE].bg.color = 0xFF303438U;
    s_input_style.skin[NT_UI_INPUT_IDLE].border_color = 0xFF505860U;
    s_input_style.skin[NT_UI_INPUT_HOVER] = s_input_style.skin[NT_UI_INPUT_IDLE];
    s_input_style.skin[NT_UI_INPUT_FOCUSED].bg.color = 0xFF383E44U;
    s_input_style.skin[NT_UI_INPUT_FOCUSED].border_color = 0xFFF0A040U;
    s_input_style.border_width = 1.0F;

    s_id_input_cyrillic = nt_ui_id("app/input_cyrillic");

#ifdef NT_PLATFORM_WEB
    nt_platform_web_loading_complete();
#endif

#if defined(__EMSCRIPTEN__)
    s_rich_composition_mode = nt_test_rich_composition_mode();
    s_input_wrap = nt_test_input_wrap() != 0U;
    if (s_input_wrap) {
        s_state.cyrillic[0] = '\0';
    }
    /* Transparency removes one probe's pixels without changing layout or readiness. */
    s_nt_hidden_input_style = s_input_style;
    for (uint32_t i = 0; i < NT_UI_INPUT_STATE_COUNT; i++) {
        s_nt_hidden_input_style.skin[i].bg.color &= 0x00FFFFFFU;
        s_nt_hidden_input_style.skin[i].border_color &= 0x00FFFFFFU;
    }
    s_nt_hidden_caption = s_caption;
    s_nt_hidden_caption.color &= 0x00FFFFFFU;
    nt_test_install_hooks(); /* window.__nt smoke-test surface */
    nt_test_install_io_hooks();
#if NT_INPUT_MAX_GAMEPADS
    nt_test_install_gamepad_hooks();
#endif
#endif

    nt_log_info("browser_smoke: starting");
    nt_app_run(frame);

#ifndef NT_PLATFORM_WEB
    nt_ui_destroy_context(s_ctx);
    nt_ui_module_shutdown();
    nt_text_renderer_shutdown();
    nt_sprite_renderer_shutdown();
    nt_shape_renderer_shutdown();
    nt_postfx_present_shutdown();
    nt_font_destroy(s_font);
    for (uint32_t i = 0; i < 4U; i++) {
        nt_font_destroy(s_rich_font[i]);
    }
    nt_font_shutdown();
    nt_material_destroy(s_sprite_material);
    nt_material_destroy(s_text_material);
    nt_program_ref_drop(&s_sprite_program);
    nt_program_ref_drop(&s_text_program);
    nt_material_shutdown();
    nt_resource_shutdown();
    nt_atlas_shutdown();
    nt_http_shutdown();
    nt_hash_shutdown();
    mesh_probe_destroy();
    nt_gfx_shutdown();
    nt_input_shutdown();
    nt_window_shutdown();
    nt_engine_shutdown();
#endif
    return 0;
}
// #endregion
