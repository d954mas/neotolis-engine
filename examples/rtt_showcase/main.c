#include "app/nt_app.h"
#include "atlas/nt_atlas.h"
#include "clay.h"
#include "color/nt_color.h"
#include "core/nt_assert.h"
#include "core/nt_core.h"
#include "core/nt_platform.h"
#include "font/nt_font.h"
#include "version/nt_version.h"
#ifndef NT_PLATFORM_WEB
#include "fs/nt_fs.h"
#endif
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "http/nt_http.h"
#include "input/nt_input.h"
#include "log/nt_log.h"
#include "material/nt_program_ref.h"
#include "math/nt_math.h"
#include "memory/nt_mem_scratch.h"
#include "nt_pack_format.h"
#include "postfx/nt_postfx_blur.h"
#include "postfx/nt_postfx_fxaa.h"
#include "render/nt_render_defs.h"
#include "renderers/nt_shape_renderer.h"
#include "renderers/nt_sprite_renderer.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "time/nt_time.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_button.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_slider.h"
#include "window/nt_window.h"

#include "rtt_showcase.h"

#include <stdio.h>
#include <string.h>

#ifdef NT_PLATFORM_WEB
#include "platform/web/nt_platform_web.h"
#endif

#ifdef NT_DEVAPI_ENABLED
#include "devapi/nt_devapi.h"
#include "devapi/nt_devapi_groups.h"
#ifdef NT_PLATFORM_WEB
#include "devapi/nt_devapi_web.h"
#else
#include "devapi/nt_devapi_net.h"
#endif
#endif

/* Frame storage budget of the sprite, text and shape geometry (the shapes take under 1 KB). */
#define RTT_SHOWCASE_VERTEX_BYTES (64U * 1024U)
#define RTT_SHOWCASE_INDEX_BYTES (32U * 1024U)

typedef struct {
    float position[2];
    float uv[2];
} rtt_quad_vertex_t;

_Static_assert(sizeof(rtt_quad_vertex_t) == 16, "rtt quad vertex size");

static const char *s_quad_vs_src = "precision highp float;\n"
                                   "layout(location = 0) in vec2 a_position;\n"
                                   "layout(location = 3) in vec2 a_uv;\n"
                                   "out vec2 v_uv;\n"
                                   "void main() {\n"
                                   "    v_uv = a_uv;\n"
                                   "    gl_Position = vec4(a_position, 0.0, 1.0);\n"
                                   "}\n";

static const char *s_quad_fs_src = "precision highp float;\n"
                                   "uniform mediump sampler2D u_texture;\n"
                                   "layout(std140) uniform Draw { vec4 u_tint; };\n"
                                   "in vec2 v_uv;\n"
                                   "out vec4 frag_color;\n"
                                   "void main() { frag_color = texture(u_texture, v_uv) * u_tint; }\n";

static const uint8_t s_white_pixel[4] = {255, 255, 255, 255};

#define UI_ARENA_SIZE ((size_t)2U * 1024U * 1024U)
#define SCRATCH_ARENA_SIZE ((size_t)128U * 1024U)
_Alignas(max_align_t) static uint8_t s_scratch_mem[SCRATCH_ARENA_SIZE];

#define LAYER_UI_BG 0
#define LAYER_UI_TEXT 1

static NT_UI_DECLARE_ARENA(s_ui_arena, UI_ARENA_SIZE);

static nt_ui_context_t *s_ui_ctx;
static nt_hash32_t s_pack_id;
static nt_resource_t s_atlas_handle;
static nt_material_t s_sprite_material;
static nt_material_t s_text_material;
static nt_program_ref_t s_sprite_program;
static nt_program_ref_t s_text_program;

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
static nt_atlas_region_ref_t s_white_ref;
static bool s_atlas_bound;
static bool s_font_bound;

static const nt_ui_label_style_t s_title_style = {
    .font_id = 0,
    .font_size = 16.0F,
    .color = NT_RGBA8(232, 238, 248, 255),
};

static const nt_ui_label_style_t s_value_style = {
    .font_id = 0,
    .font_size = 13.0F,
    .color = NT_RGBA8(166, 177, 194, 255),
};

static struct {
    nt_texture_t white;
    nt_shader_t quad_vs;
    nt_shader_t quad_fs;
    nt_program_t quad_program;
    nt_pipeline_t quad_pipeline;
    nt_buffer_t quad_vbo;
    nt_vertex_input_t quad_vi;
    /* The blur inset reads the scene at render size, so its targets follow the scene's size. */
    nt_texture_t temp_color;
    nt_texture_t blur_color;
    nt_render_target_t temp;
    nt_render_target_t blur;
    float render_scale; /* the slider, 0.5..1 */
    float blur_radius;
} s_demo;

/* Frame quads in clip space (x0, y0, x1, y1), one immutable VBO made with the other quad resources:
 * the presented scene over the whole window, and the blur inset with its frame. */
enum { QUAD_SCENE, QUAD_INSET_FRAME, QUAD_INSET, QUAD_COUNT };
static const float s_quad_rects[QUAD_COUNT][4] = {
    {-1.0F, -1.0F, 1.0F, 1.0F},
    {0.49F, -0.96F, 0.96F, -0.49F},
    {0.50F, -0.95F, 0.95F, -0.50F},
};

static void destroy_quad_resources(void) {
    nt_gfx_destroy_vertex_input(s_demo.quad_vi);
    if (s_demo.quad_vbo.id != 0) {
        nt_gfx_destroy_buffer(s_demo.quad_vbo);
    }
    if (s_demo.quad_program.id != 0) {
        nt_gfx_destroy_program(s_demo.quad_program);
    }
    if (s_demo.quad_fs.id != 0) {
        nt_gfx_destroy_shader(s_demo.quad_fs);
    }
    if (s_demo.quad_vs.id != 0) {
        nt_gfx_destroy_shader(s_demo.quad_vs);
    }
    if (s_demo.white.id != 0) {
        nt_gfx_destroy_texture(s_demo.white);
    }
    s_demo.quad_vi = NT_VERTEX_INPUT_INVALID;
    s_demo.quad_vbo = (nt_buffer_t){0};
    s_demo.quad_pipeline = (nt_pipeline_t){0};
    s_demo.quad_program = NT_PROGRAM_INVALID;
    s_demo.quad_fs = (nt_shader_t){0};
    s_demo.quad_vs = (nt_shader_t){0};
    s_demo.white = (nt_texture_t){0};
}

/* Straight line: a loss met on the way latches in gfx, and the next restore makes everything again. */
static void make_quad_resources(void) {
    s_demo.quad_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = s_quad_vs_src, .label = "rtt_quad_vs"});
    s_demo.quad_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = s_quad_fs_src, .label = "rtt_quad_fs"});
    s_demo.quad_program = nt_gfx_make_program(s_demo.quad_vs, s_demo.quad_fs, "rtt_showcase/quad");

    s_demo.quad_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){
        .program = s_demo.quad_program,
        .depth_test = false,
        .depth_write = false,
        .depth_func = NT_DEPTH_ALWAYS,
        .cull_mode = 0,
    });
    rtt_quad_vertex_t verts[QUAD_COUNT * 6];
    for (uint32_t q = 0; q < QUAD_COUNT; q++) {
        const float *r = s_quad_rects[q];
        const rtt_quad_vertex_t quad[6] = {
            {{r[0], r[1]}, {0.0F, 0.0F}}, {{r[2], r[1]}, {1.0F, 0.0F}}, {{r[2], r[3]}, {1.0F, 1.0F}}, {{r[0], r[1]}, {0.0F, 0.0F}}, {{r[2], r[3]}, {1.0F, 1.0F}}, {{r[0], r[3]}, {0.0F, 1.0F}},
        };
        memcpy(&verts[(size_t)q * 6U], quad, sizeof quad);
    }
    s_demo.quad_vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){
        .type = NT_BUFFER_VERTEX,
        .usage = NT_USAGE_IMMUTABLE,
        .size = (uint32_t)sizeof verts,
        .data = verts,
        .label = "rtt_quad_vbo",
    });
    s_demo.quad_vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){
        .layout =
            {
                .stride = sizeof(rtt_quad_vertex_t),
                .attr_count = 2,
                .attrs =
                    {
                        {.location = NT_LOC_POSITION, .type = NT_VERTEX_FLOAT, .count = 2, .offset = 0},
                        {.location = NT_LOC_UV0, .type = NT_VERTEX_FLOAT, .count = 2, .offset = 8},
                    },
            },
        .vertex_buffer = s_demo.quad_vbo,
        .label = "rtt_quad_vi",
    });
    s_demo.white = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 1,
        .height = 1,
        .data = s_white_pixel,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .wrap_u = NT_WRAP_CLAMP_TO_EDGE,
        .wrap_v = NT_WRAP_CLAMP_TO_EDGE,
        .label = "rtt_white",
    });
}

/* Destroying the textures destroys the targets that borrow them. */
static void destroy_blur_targets(void) {
    nt_gfx_destroy_texture(s_demo.temp_color);
    nt_gfx_destroy_texture(s_demo.blur_color);
    s_demo.temp_color = (nt_texture_t){0};
    s_demo.blur_color = (nt_texture_t){0};
    s_demo.temp = NT_RENDER_TARGET_INVALID;
    s_demo.blur = NT_RENDER_TARGET_INVALID;
}

static void make_blur_targets(uint16_t width, uint16_t height) {
    nt_texture_desc_t color = {.width = width, .height = height, .format = NT_TEXTURE_FORMAT_RGBA8, .min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR};
    color.label = "rtt_blur_temp_color";
    s_demo.temp_color = nt_gfx_make_texture(&color);
    color.label = "rtt_blur_color";
    s_demo.blur_color = nt_gfx_make_texture(&color);
    s_demo.temp = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = s_demo.temp_color, .label = "rtt_blur_temp"});
    s_demo.blur = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = s_demo.blur_color, .label = "rtt_blur_dest"});
}

static void draw_textured_quad(nt_texture_t texture, uint32_t quad, const float tint[4]) {
    nt_gfx_bind_pipeline(s_demo.quad_pipeline);
    nt_gfx_bind_vertex_input(s_demo.quad_vi);
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_texture"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT};
    nt_gfx_apply_texture_bindings(&binding, 1);
    /* s_quad_fs_src's Draw block. */
    struct {
        float tint[4];
    } block;
    memcpy(block.tint, tint, sizeof(block.tint));
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, &block, sizeof(block));
    nt_gfx_draw(quad * 6U, 6);
}

// #region anti-aliasing
/* The recipe a game copies: the player picks one mode, the scene renders at a render scale into
 * targets the game owns, and the window presents one single-sampled texture. The chapter
 * docs/spec/render/anti-aliasing.md explains each step. */
typedef enum { AA_OFF, AA_FXAA, AA_MSAA } aa_mode_t;

static struct {
    aa_mode_t mode;
    uint8_t samples;    /* AA_MSAA: a bit of gpu_caps.sample_counts */
    uint32_t scale_pct; /* render scale, 50..100 */
    /* What the targets below were made for; width 0 means there are none. */
    aa_mode_t made_mode;
    uint8_t made_samples;
    uint32_t made_scale_pct;
    uint16_t width, height;
    nt_texture_t color, depth; /* the scene; multisampled under MSAA */
    nt_render_target_t scene;
    nt_texture_t post_color; /* MSAA: the resolve; FXAA below 100 %: the FXAA result */
    nt_render_target_t post;
} s_aa = {.mode = AA_OFF, .scale_pct = 100};

/* Destroying the textures destroys the targets that borrow them. */
static void aa_destroy_targets(void) {
    nt_gfx_destroy_texture(s_aa.color);
    nt_gfx_destroy_texture(s_aa.depth);
    nt_gfx_destroy_texture(s_aa.post_color);
    s_aa.color = (nt_texture_t){0};
    s_aa.depth = (nt_texture_t){0};
    s_aa.post_color = (nt_texture_t){0};
    s_aa.scene = NT_RENDER_TARGET_INVALID;
    s_aa.post = NT_RENDER_TARGET_INVALID;
    s_aa.width = 0;
    s_aa.height = 0;
}

/* Multisampled storage is never sampled, so it keeps the default filters; a single-sampled color is read
 * LINEAR (FXAA taps between texels, the upscale). */
static nt_texture_t aa_texture(uint16_t width, uint16_t height, nt_texture_format_t format, uint8_t samples, const char *label) {
    const nt_texture_filter_t filter = (samples == 1 && format == NT_TEXTURE_FORMAT_RGBA8) ? NT_FILTER_LINEAR : NT_FILTER_NEAREST;
    return nt_gfx_make_texture(&(nt_texture_desc_t){.width = width, .height = height, .format = format, .min_filter = filter, .mag_filter = filter, .samples = samples, .label = label});
}

static void aa_make_targets(uint16_t width, uint16_t height) {
    const uint8_t samples = s_aa.mode == AA_MSAA ? s_aa.samples : 1;
    s_aa.color = aa_texture(width, height, NT_TEXTURE_FORMAT_RGBA8, samples, "aa_scene_color");
    s_aa.depth = aa_texture(width, height, NT_TEXTURE_FORMAT_DEPTH24, samples, "aa_scene_depth");
    s_aa.scene = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = s_aa.color, .depth = s_aa.depth, .label = "aa_scene"});
    /* FXAA at 100 % draws into the window pass itself, so only a smaller scene needs a target for it. */
    if (samples > 1 || (s_aa.mode == AA_FXAA && s_aa.scale_pct < 100)) {
        s_aa.post_color = aa_texture(width, height, NT_TEXTURE_FORMAT_RGBA8, 1, "aa_post_color");
        s_aa.post = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = s_aa.post_color, .label = "aa_post"});
    }
    s_aa.made_mode = s_aa.mode;
    s_aa.made_samples = s_aa.samples;
    s_aa.made_scale_pct = s_aa.scale_pct;
    s_aa.width = width;
    s_aa.height = height;
}

/* Before the frame's first pass, with a nonzero window: makes the targets again when the mode, the count,
 * the scale or the window size changed. True when it did. */
static bool aa_apply(void) {
    /* Rounded to the nearest pixel, so a 1-pixel window at 50 % still gets one. */
    const uint16_t width = (uint16_t)(((g_nt_window.fb_width * s_aa.scale_pct) + 50U) / 100U);
    const uint16_t height = (uint16_t)(((g_nt_window.fb_height * s_aa.scale_pct) + 50U) / 100U);
    if (width == s_aa.width && height == s_aa.height && s_aa.mode == s_aa.made_mode && s_aa.samples == s_aa.made_samples && s_aa.scale_pct == s_aa.made_scale_pct) {
        return false;
    }
    aa_destroy_targets();
    aa_make_targets(width, height);
    return true;
}

/* In the frame that restores the context. The loss freed the targets and left their textures as husks
 * that only the owner destroys; the next aa_apply makes new ones. The new context may run on another
 * adapter, so the count is checked against its mask again. */
static void aa_restore(void) {
    aa_destroy_targets();
    if (s_aa.mode == AA_MSAA && (nt_gfx_gpu_caps()->sample_counts & s_aa.samples) == 0) {
        s_aa.mode = AA_OFF;
    }
}

/* MSAA resolves at end_pass and then discards its multisampled image: ANGLE's Vulkan backend can then
 * resolve inside the render pass, so the image never leaves tile memory. Depth is not read later. */
static void aa_begin_scene_pass(const float clear_color[4]) {
    const bool msaa = s_aa.mode == AA_MSAA;
    nt_gfx_begin_pass(&(nt_pass_desc_t){
        .target = s_aa.scene,
        .clear_color = {clear_color[0], clear_color[1], clear_color[2], clear_color[3]},
        .clear_depth = 1.0F,
        .discard_color = msaa,
        .discard_depth = true,
        .resolve_target = msaa ? s_aa.post : NT_RENDER_TARGET_INVALID,
    });
}

/* The single-sampled scene: its own color, or under MSAA the resolve. */
static nt_texture_t aa_scene_color(void) { return s_aa.mode == AA_MSAA ? s_aa.post_color : s_aa.color; }

/* After the scene pass. Below 100 % FXAA runs at render resolution into the post target, so it treats each
 * scene texel once and the upscale stays a plain bilinear draw. Returns the texture the window presents. */
static nt_texture_t aa_finish_scene(void) {
    if (s_aa.mode != AA_FXAA || s_aa.post.id == 0) {
        return aa_scene_color();
    }
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s_aa.post});
    const bool drawn = nt_postfx_fxaa_draw(s_aa.color);
    nt_gfx_end_pass();
    /* Until the FXAA program links (startup, restore) the plain scene is presented. */
    return drawn ? s_aa.post_color : s_aa.color;
}

/* Inside the window pass: draws the frame over the whole window. FXAA at 100 % runs in this draw, so it
 * costs no target and no copy. */
static void aa_present(nt_texture_t frame_color) {
    static const float white[4] = {1.0F, 1.0F, 1.0F, 1.0F};
    if (s_aa.mode == AA_FXAA && s_aa.post.id == 0 && nt_postfx_fxaa_draw(frame_color)) {
        return;
    }
    draw_textured_quad(frame_color, QUAD_SCENE, white);
}
// #endregion

static void try_bind_ui_resources(void) {
    if (!s_atlas_bound && nt_resource_is_ready(s_atlas_handle)) {
        uint32_t white_region = nt_atlas_find_region(s_atlas_handle, ASSET_ATLAS_REGION_RTT_SHOWCASE_UI_ATLAS__WHITE.value);
        NT_ASSERT(white_region != NT_ATLAS_INVALID_REGION);
        if (white_region == NT_ATLAS_INVALID_REGION) {
            return;
        }
        nt_ui_set_atlas_white_region(s_ui_ctx, s_atlas_handle, white_region);
        s_atlas_bound = true;
        nt_log_info("rtt_showcase: UI atlas white region bound");
    }

    if (!s_font_bound && nt_resource_pack_state(s_pack_id) == NT_PACK_STATE_READY) {
        uint32_t size = 0;
        const uint8_t *bytes = nt_resource_entry_bytes(s_pack_id, ASSET_FONT_RTT_SHOWCASE_FONT, &size);
        nt_font_fill(s_font, bytes, size);
        nt_ui_set_font(s_ui_ctx, 0U, s_font);
        s_font_bound = true;
        nt_log_info("rtt_showcase: UI font bound at slot 0");
    }
}

static nt_ui_slider_style_t make_slider_style(uint32_t fill_tint) {
    nt_ui_slider_style_t style = nt_ui_slider_style_defaults();
    style.track_w = 300.0F;
    style.track_h = 8.0F;
    style.thumb_w = 18.0F;
    style.thumb_h = 24.0F;
    style.value_speed = 0.0F;
    style.states[NT_UI_SLIDER_IDLE].track = s_white_ref;
    style.states[NT_UI_SLIDER_IDLE].fill = s_white_ref;
    style.states[NT_UI_SLIDER_IDLE].thumb = s_white_ref;
    style.states[NT_UI_SLIDER_IDLE].track_tint = 0xFF2A3240U;
    style.states[NT_UI_SLIDER_IDLE].fill_tint = fill_tint;
    style.states[NT_UI_SLIDER_IDLE].thumb_tint = 0xFFEAF1FFU;
    style.states[NT_UI_SLIDER_HOVER].thumb_tint = 0xFFFFFFFFU;
    style.states[NT_UI_SLIDER_PRESSED].thumb_tint = 0xFFFFFFFFU;
    return style;
}

static void declare_slider_control(const char *title, const char *value_text, uint32_t id, float *value, float min_value, float max_value, uint32_t fill_tint) {
    nt_ui_slider_style_t slider = make_slider_style(fill_tint);
    static const Clay_ElementDeclaration slider_decl = {
        .layout = {.sizing = {CLAY_SIZING_FIXED(324), CLAY_SIZING_FIXED(34)}},
    };

    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(340), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 6}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
            nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), title, &s_title_style);
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
            nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), value_text, &s_value_style);
        }
        (void)nt_ui_slider_float(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_BG), LAYER_UI_TEXT, id, NULL, value, min_value, max_value, 0.0F, &slider, &slider_decl, true);
    }
}

static nt_ui_button_style_t s_button_style;
static nt_ui_button_style_t s_button_selected_style;

static void init_button_styles(void) {
    memset(&s_button_style, 0, sizeof s_button_style);
    s_button_style.idle.scale = 1.0F;
    s_button_style.idle.opacity = 1.0F;
    s_button_style.idle.bg_tint = 0xFF2A3240U;
    s_button_style.hover = s_button_style.idle;
    s_button_style.hover.bg_tint = 0xFF3A4658U;
    s_button_style.pressed = s_button_style.idle;
    s_button_style.pressed.bg_tint = 0xFF4A5870U;
    s_button_style.disabled = s_button_style.idle;
    s_button_style.slice9_scale = 1.0F;
    s_button_selected_style = s_button_style;
    s_button_selected_style.idle.bg_tint = 0xFF3888FFU;
    s_button_selected_style.hover.bg_tint = 0xFF3888FFU;
    s_button_selected_style.pressed.bg_tint = 0xFF3888FFU;
}

/* One button of the anti-aliasing choice; picking it sets the mode and, for MSAA, the count. */
static void declare_aa_button(const char *id, const char *text, aa_mode_t mode, uint8_t samples) {
    static const Clay_ElementDeclaration decl = {
        .layout = {.sizing = {CLAY_SIZING_FIXED(78), CLAY_SIZING_FIXED(34)}, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
    };
    const bool selected = s_aa.mode == mode && (mode != AA_MSAA || s_aa.samples == samples);
    nt_ui_button_begin(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_BG), nt_ui_id(id), selected ? &s_button_selected_style : &s_button_style, &decl, true);
    nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), text, &s_title_style);
    if (nt_ui_button_end(s_ui_ctx)) {
        s_aa.mode = mode;
        s_aa.samples = samples;
    }
}

/* The modes this GPU offers: Off, FXAA and MSAA at each count in the RGBA8 and depth mask. A game lists only
 * the modes it ships. */
static void declare_aa_choice(void) {
    static const char *const msaa_ids[] = {"aa_msaa_2", "aa_msaa_4", "aa_msaa_8"};
    static const char *const msaa_texts[] = {"MSAA 2x", "MSAA 4x", "MSAA 8x"};
    static const uint8_t msaa_counts[] = {2, 4, 8};
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 6, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        declare_aa_button("aa_off", "Off", AA_OFF, 0);
        declare_aa_button("aa_fxaa", "FXAA", AA_FXAA, 0);
        for (size_t i = 0; i < NT_COUNTOF(msaa_counts); i++) {
            if ((nt_gfx_gpu_caps()->sample_counts & msaa_counts[i]) != 0) {
                declare_aa_button(msaa_ids[i], msaa_texts[i], AA_MSAA, msaa_counts[i]);
            }
        }
    }
}

static bool ui_ready(void) {
    const nt_material_info_t *sprite_info = nt_material_get_info(s_sprite_material);
    const nt_material_info_t *text_info = nt_material_get_info(s_text_material);
    return s_atlas_bound && s_font_bound && sprite_info != NULL && nt_gfx_program_ready(sprite_info->program) && text_info != NULL && nt_gfx_program_ready(text_info->program);
}

/* Before the first pass: the choice and the sliders apply to this frame's scene and blur. */
static void declare_ui_overlay(void) {
    if (!ui_ready()) {
        return;
    }
    const float fb_w = (float)(g_nt_window.fb_width > 0 ? g_nt_window.fb_width : 960);
    const float fb_h = (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 540);

    char scale_text[32];
    char blur_text[32];
    (void)snprintf(scale_text, sizeof scale_text, "%u %%  %ux%u", (unsigned)s_aa.scale_pct, (unsigned)s_aa.width, (unsigned)s_aa.height);
    (void)snprintf(blur_text, sizeof blur_text, "%.1f px", (double)s_demo.blur_radius);

    nt_ui_begin(s_ui_ctx,
                &(nt_ui_frame_desc_t){.layout_w = fb_w, .layout_h = fb_h, .dt = g_nt_app.dt, .pointers = g_nt_input.pointers, .pointer_count = NT_INPUT_MAX_POINTERS, .primary = g_nt_input.primary});
    CLAY({.id = CLAY_ID("rtt_ui_root"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = {.left = 18, .right = 18, .top = 14, .bottom = 0}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        CLAY({.id = CLAY_ID("rtt_controls"),
              .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                         .padding = {.left = 18, .right = 18, .top = 12, .bottom = 12},
                         .layoutDirection = CLAY_LEFT_TO_RIGHT,
                         .childGap = 28,
                         .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
              .backgroundColor = {9.0F, 13.0F, 20.0F, 224.0F}}) {
            declare_aa_choice();
            declare_slider_control("Render scale", scale_text, nt_ui_id("rtt_render_scale"), &s_demo.render_scale, 0.5F, 1.0F, 0xFFFF8E38U);
            declare_slider_control("Blur radius", blur_text, nt_ui_id("rtt_blur_radius"), &s_demo.blur_radius, 2.0F, 16.0F, 0xFF2EE4A6U);
        }
    }
    nt_ui_end(s_ui_ctx);
    /* Whole 5 % steps: a drag between them makes no new targets. */
    s_aa.scale_pct = (uint32_t)((s_demo.render_scale * 20.0F) + 0.5F) * 5U;
}

static void draw_ui_overlay(void) {
    if (!ui_ready()) {
        return;
    }

    const float fb_w = (float)(g_nt_window.fb_width > 0 ? g_nt_window.fb_width : 960);
    const float fb_h = (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 540);

    mat4 view_m;
    mat4 proj_m;
    mat4 vp;
    glm_mat4_identity(view_m);
    glm_ortho(0.0F, fb_w, 0.0F, fb_h, -1.0F, 1.0F, proj_m);
    glm_mat4_mul(proj_m, view_m, vp);

    nt_frame_uniforms_t uniforms = {0};
    memcpy(uniforms.view_proj, vp, 64);
    memcpy(uniforms.view, view_m, 64);
    memcpy(uniforms.proj, proj_m, 64);
    uniforms.resolution[0] = fb_w;
    uniforms.resolution[1] = fb_h;
    uniforms.resolution[2] = (fb_w > 0.0F) ? (1.0F / fb_w) : 0.0F;
    uniforms.resolution[3] = (fb_h > 0.0F) ? (1.0F / fb_h) : 0.0F;
    uniforms.near_far[0] = -1.0F;
    uniforms.near_far[1] = 1.0F;
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_GLOBALS, &uniforms, sizeof(uniforms));

    nt_ui_target_t target = {.viewport = {0.0F, 0.0F, fb_w, fb_h}};
    nt_ui_walk(s_ui_ctx, &target);
}

static void draw_scene_contents(void) {
    float aspect = (float)s_aa.width / (float)s_aa.height;
    mat4 view;
    mat4 proj;
    mat4 vp;
    glm_lookat((vec3){0.0F, 2.2F, 5.2F}, (vec3){0.0F, 0.65F, 0.0F}, (vec3){0.0F, 1.0F, 0.0F}, view);
    glm_perspective(glm_rad(55.0F), aspect, 0.1F, 20.0F, proj);
    glm_mat4_mul(proj, view, vp);

    nt_shape_renderer_set_vp((float *)vp);
    nt_shape_renderer_set_depth(true);

    float t = (float)nt_time_now();
    versor cube_rot;
    glm_quatv(cube_rot, t * 0.7F, (vec3){0.3F, 1.0F, 0.1F});
    float cube_pos[3] = {-1.15F, 0.85F, 0.0F};
    float cube_size[3] = {0.85F, 1.55F, 0.65F};
    uint32_t red = NT_RGBA8(242, 38, 26, 255);
    nt_shape_renderer_cube(cube_pos, cube_size, cube_rot, red);

    float sphere_pos[3] = {1.05F, 0.65F, -0.55F};
    uint32_t teal = NT_RGBA8(13, 217, 242, 255);
    nt_shape_renderer_sphere(sphere_pos, 0.55F, NULL, teal);

    float cyl_pos[3] = {0.25F, 1.55F, 0.75F};
    uint32_t yellow = NT_RGBA8(255, 209, 38, 255);
    nt_shape_renderer_cylinder(cyl_pos, 0.26F, 1.25F, NULL, yellow);

    float floor_pos[3] = {0.0F, -0.02F, 0.0F};
    float floor_size[2] = {5.8F, 3.2F};
    float floor_rot[4] = {0.7071068F, 0.0F, 0.0F, 0.7071068F};
    uint32_t floor_color = NT_RGBA8(31, 36, 46, 255);
    nt_shape_renderer_rect(floor_pos, floor_size, floor_rot, floor_color);

    uint32_t line_color = NT_RGBA8(255, 255, 255, 255);
    nt_shape_renderer_line((float[3]){-2.7F, 0.04F, -1.4F}, (float[3]){2.4F, 0.04F, 1.25F}, 0.02F, line_color);
    nt_shape_renderer_line((float[3]){-2.4F, 0.04F, 1.15F}, (float[3]){2.8F, 0.04F, -1.25F}, 0.02F, line_color);
    nt_shape_renderer_flush();
}

static void render_frame(void) {
    static const float scene_clear[4] = {0.02F, 0.025F, 0.035F, 1.0F};
    aa_begin_scene_pass(scene_clear);
    draw_scene_contents();
    nt_gfx_end_pass();
    const nt_texture_t presented = aa_finish_scene();

    const bool blurred = nt_postfx_blur_gaussian(&(nt_postfx_blur_pass_t){
        .source = aa_scene_color(),
        .temp = s_demo.temp,
        .dest = s_demo.blur,
        .radius = s_demo.blur_radius,
        .sigma = 0.0F,
    });

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0.015F, 0.018F, 0.025F, 1.0F}, .clear_depth = 1.0F});
    /* The quad program links over the next frames, at startup and after a restore. */
    if (nt_gfx_program_ready(s_demo.quad_program)) {
        static const float white[4] = {1.0F, 1.0F, 1.0F, 1.0F};
        static const float frame_color[4] = {0.08F, 0.10F, 0.13F, 1.0F};
        aa_present(presented);
        if (blurred) {
            draw_textured_quad(s_demo.white, QUAD_INSET_FRAME, frame_color);
            draw_textured_quad(s_demo.blur_color, QUAD_INSET, white);
        }
    }
    draw_ui_overlay();
    nt_gfx_end_pass();
}

static void frame(void) {
    nt_window_poll();
#ifdef NT_DEVAPI_ENABLED
    nt_devapi_update();
#endif
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (g_nt_gfx.context_restored) {
        /* Materials keep their handles and draw again once their programs relink. */
        nt_shape_renderer_restore_gpu();
        nt_postfx_blur_restore_gpu();
        nt_postfx_fxaa_restore_gpu();
        destroy_quad_resources();
        make_quad_resources();
        nt_resource_invalidate(NT_ASSET_TEXTURE);
        nt_program_ref_drop(&s_sprite_program);
        nt_program_ref_drop(&s_text_program);
        nt_resource_invalidate(NT_ASSET_SHADER_CODE);
        s_atlas_bound = false;
        /* The font keeps its CPU data across a restore -- only its GPU textures
         * died, and nt_font_step rebuilds those itself. Clearing this would make
         * the gate call nt_font_fill twice, which asserts on the duplicate. */

        /* Loss freed the targets; their textures are husks that only we can destroy. */
        aa_restore();
        destroy_blur_targets();
    }
    nt_input_poll();
    nt_arena_reset(&g_nt_mem_scratch);

#ifndef NT_PLATFORM_WEB
    if (nt_input_key_is_pressed(NT_KEY_ESCAPE)) {
        nt_app_quit();
    }
#endif
    nt_resource_step();
    link_programs();
    try_bind_ui_resources();

    nt_font_step();
    declare_ui_overlay();
    /* A minimized window has no frame to draw. */
    const bool render = g_nt_window.fb_width > 0 && g_nt_window.fb_height > 0;
    if (render && aa_apply()) {
        destroy_blur_targets();
        make_blur_targets(s_aa.width, s_aa.height);
    }
    /* A loss during this frame's makes left no targets to draw into; the restore makes them again. */
    if (render && !g_nt_gfx.context_lost) {
        render_frame();
    }
    nt_gfx_end_frame();
#ifdef NT_DEVAPI_ENABLED
    nt_devapi_frame_rendered();
#endif
    nt_window_swap_buffers();
}

int main(void) {
    nt_engine_config_t config = {0};
    config.app_name = "rtt_showcase";

    if (nt_engine_init(&config) != NT_OK) {
        return 1;
    }
    nt_log_info("engine %s", nt_version_engine());

    g_nt_window.width = 960;
    g_nt_window.height = 540;
    g_nt_window.title = "Neotolis RTT Showcase";
    nt_window_init();
    nt_input_init();

    nt_gfx_desc_t gfx_desc = nt_gfx_desc_defaults();
    /* The view block, the shape Draw block, a Draw block per blur pass and per presented quad (3):
     * 256 B or less each, plus any offset alignment up to 256. */
    gfx_desc.max_render_targets = 8;
    gfx_desc.max_textures = 32;
    gfx_desc.max_pipelines = 32;
    gfx_desc.frame_capacity[NT_GFX_FRAME_VERTEX] = RTT_SHOWCASE_VERTEX_BYTES;
    gfx_desc.frame_capacity[NT_GFX_FRAME_INDEX] = RTT_SHOWCASE_INDEX_BYTES;
    nt_gfx_init(&gfx_desc);
    nt_http_init();
#ifndef NT_PLATFORM_WEB
    nt_fs_init();
#endif
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof s_scratch_mem);
    nt_resource_register_type(NT_ASSET_TEXTURE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_texture, .deactivate = nt_gfx_deactivate_texture});
    nt_resource_register_type(NT_ASSET_SHADER_CODE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_shader, .deactivate = nt_gfx_deactivate_shader});
    nt_atlas_init();
    nt_material_init(&(nt_material_desc_t){.max_materials = 4});
    nt_font_init(&(nt_font_desc_t){.max_fonts = 1});
    nt_ui_module_init();
    const nt_ui_create_desc_t ui_desc = nt_ui_create_desc_defaults();
    s_ui_ctx = nt_ui_create_context(s_ui_arena, sizeof s_ui_arena, &ui_desc);
    NT_ASSERT(s_ui_ctx != NULL && "rtt_showcase: failed to create UI context");

    s_pack_id = nt_hash32_str("rtt_showcase");
    nt_resource_mount(s_pack_id, 100);
#ifdef NT_CDN_URL
    nt_resource_load_auto(s_pack_id, NT_CDN_URL "/rtt_showcase/rtt_showcase.ntpack");
#else
    nt_resource_load_auto(s_pack_id, "assets/rtt_showcase.ntpack");
#endif

    s_sprite_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_VERT, NT_ASSET_SHADER_CODE);
    s_sprite_program.label = "rtt_showcase/sprite";
    s_sprite_program.fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_FRAG, NT_ASSET_SHADER_CODE);
    s_text_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_VERT, NT_ASSET_SHADER_CODE);
    s_text_program.label = "rtt_showcase/text";
    s_text_program.fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_FRAG, NT_ASSET_SHADER_CODE);
    s_atlas_handle = nt_resource_request(ASSET_ATLAS_RTT_SHOWCASE_UI_ATLAS, NT_ASSET_ATLAS);

    s_white_ref = nt_atlas_ref(s_atlas_handle, ASSET_ATLAS_REGION_RTT_SHOWCASE_UI_ATLAS__WHITE.value);

    s_sprite_material = nt_material_create(&(nt_material_create_desc_t){
        .blend = nt_blend_alpha_premultiplied(),
        .depth_test = false,
        .depth_write = false,
        .cull_mode = NT_CULL_NONE,
        .label = "rtt_showcase_ui_sprite",
    });
    s_text_material = nt_material_create(&(nt_material_create_desc_t){
        .blend = nt_blend_alpha_premultiplied(),
        .depth_test = false,
        .depth_write = false,
        .cull_mode = NT_CULL_NONE,
        .label = "rtt_showcase_ui_text",
    });
    nt_ui_set_sprite_material(s_ui_ctx, s_sprite_material);
    nt_ui_set_text_material(s_ui_ctx, s_text_material);
    s_font = nt_font_create(&(nt_font_create_desc_t){
        .max_glyphs = 256,
        .measure_cache_size = 256,
    });
    nt_resource_set_activate_time_budget(0);

    init_button_styles();

#ifdef NT_DEVAPI_ENABLED
    if (nt_devapi_init() != NT_OK) {
        nt_log_error("rtt_showcase: devapi init failed");
        return 1;
    }
    nt_devapi_register_default();
#ifdef NT_DEVAPI_GROUP_UI
    static nt_devapi_ui_context s_ui_ctxs[1];
    s_ui_ctxs[0] = (nt_devapi_ui_context){.name = "rtt", .ctx = s_ui_ctx};
    nt_devapi_ui_set_contexts(s_ui_ctxs, NT_COUNTOF(s_ui_ctxs));
#endif
#ifndef NT_PLATFORM_WEB
    uint16_t devapi_port = 0;
    if (!nt_devapi_net_port_from_env(NT_DEVAPI_DEFAULT_PORT, &devapi_port) || !nt_devapi_net_start(devapi_port)) {
        nt_log_error("rtt_showcase: devapi server did not start");
        nt_devapi_shutdown();
        return 1;
    }
#else
    nt_devapi_web_install_shim();
#endif
#endif

    memset(&s_demo, 0, sizeof(s_demo));
    s_demo.render_scale = 1.0F;
    s_demo.blur_radius = 8.0F;
    nt_shape_renderer_init();
    nt_postfx_blur_init();
    nt_postfx_fxaa_init();
    make_quad_resources();

#ifdef NT_PLATFORM_WEB
    nt_platform_web_loading_complete();
#endif

    nt_app_run(frame);

#ifndef NT_PLATFORM_WEB
#ifdef NT_DEVAPI_ENABLED
    nt_devapi_net_stop();
    nt_devapi_shutdown();
#endif
    aa_destroy_targets();
    destroy_blur_targets();
    destroy_quad_resources();
    nt_ui_destroy_context(s_ui_ctx);
    nt_ui_module_shutdown();
    nt_text_renderer_shutdown();
    nt_sprite_renderer_shutdown();
    nt_font_destroy(s_font);
    nt_font_shutdown();
    nt_material_destroy(s_sprite_material);
    nt_material_destroy(s_text_material);
    nt_program_ref_drop(&s_sprite_program);
    nt_program_ref_drop(&s_text_program);
    nt_material_shutdown();
    nt_resource_shutdown();
    nt_fs_shutdown();
    nt_http_shutdown();
    nt_hash_shutdown();
    nt_postfx_fxaa_shutdown();
    nt_postfx_blur_shutdown();
    nt_shape_renderer_shutdown();
    nt_gfx_shutdown();
    nt_input_shutdown();
    nt_window_shutdown();
    nt_engine_shutdown();
#endif
    return 0;
}
