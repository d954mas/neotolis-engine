#include "app/nt_app.h"
#include "atlas/nt_atlas.h"
#include "clay.h"
#include "color/nt_color.h"
#include "core/nt_assert.h"
#include "core/nt_core.h"
#include "core/nt_platform.h"
#include "font/nt_font.h"
#include "gamepad_inspector.h"
#include "gamepad_showcase.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "http/nt_http.h"
#include "input/nt_input.h"
#include "log/nt_log.h"
#include "material/nt_material.h"
#include "material/nt_program_ref.h"
#include "math/nt_math.h"
#include "memory/nt_mem_scratch.h"
#include "nt_pack_format.h"
#include "render/nt_render_defs.h"
#include "renderers/nt_shape_renderer.h"
#include "renderers/nt_sprite_renderer.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_button.h"
#include "ui/nt_ui_image.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_scale.h"
#include "version/nt_version.h"
#include "window/nt_window.h"

#ifndef NT_PLATFORM_WEB
#include "fs/nt_fs.h"
#else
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

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Frame storage sized for a dense monospace inspector (~1600 glyphs + quads + vector shapes). */
#define GP_VERTEX_BYTES (512U * 1024U)
#define GP_INDEX_BYTES (128U * 1024U)

#define UI_ARENA_SIZE ((size_t)2U * 1024U * 1024U)
#define SCRATCH_ARENA_SIZE ((size_t)256U * 1024U)
#define REF_W 1280.0F
#define REF_H 720.0F
#define HIST_VISIBLE_ROWS 12U

#define LAYER_UI_BG 0
#define LAYER_UI_ICON 1
#define LAYER_UI_TEXT 2

static _Alignas(max_align_t) uint8_t s_scratch_mem[SCRATCH_ARENA_SIZE];
static NT_UI_DECLARE_ARENA(s_ui_arena, UI_ARENA_SIZE);

static nt_ui_context_t *s_ui_ctx;
static nt_hash32_t s_pack_id;
static nt_resource_t s_atlas_handle;
static nt_material_t s_sprite_material;
static nt_material_t s_text_material;
static nt_program_ref_t s_sprite_program;
static nt_program_ref_t s_text_program;
static nt_font_t s_font;
static nt_atlas_region_ref_t s_btn_glyphs[2][NT_GAMEPAD_BUTTON_COUNT];
static nt_atlas_region_ref_t s_axis_glyphs[2][NT_GAMEPAD_AXIS_COUNT];
static bool s_atlas_bound;
static bool s_font_bound;

static gp_inspector_t s_inspector;
static gp_style_mode_t s_style_mode;
static nt_ui_scale_t s_scale;

// #region palette
static const Clay_Color k_bg_root = {13.0F, 17.0F, 23.0F, 255.0F};
static const Clay_Color k_bg_card = {22.0F, 27.0F, 34.0F, 255.0F};
static const Clay_Color k_bg_banner = {30.0F, 38.0F, 52.0F, 255.0F};
static const Clay_Color k_bg_chip_idle = {33.0F, 38.0F, 45.0F, 255.0F};
static const Clay_Color k_bg_chip_down = {35.0F, 114.0F, 68.0F, 255.0F};
static const Clay_Color k_bg_chip_edge = {54.0F, 68.0F, 92.0F, 255.0F};
static const Clay_Color k_bg_track = {36.0F, 43.0F, 54.0F, 255.0F};
static const Clay_Color k_bg_fill_idle = {72.0F, 86.0F, 106.0F, 255.0F};
static const Clay_Color k_bg_fill_lit = {63.0F, 185.0F, 80.0F, 255.0F};
static const Clay_Color k_border_card = {48.0F, 54.0F, 61.0F, 255.0F};
static const Clay_Color k_border_down = {63.0F, 185.0F, 80.0F, 255.0F};
static const Clay_Color k_border_edge = {240.0F, 180.0F, 41.0F, 255.0F};

static const nt_ui_label_style_t k_lbl_title = {.font_id = 0, .font_size = 15.0F, .color = NT_RGBA8(236, 242, 248, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_lbl_body = {.font_id = 0, .font_size = 12.0F, .color = NT_RGBA8(216, 224, 234, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_lbl_dim = {.font_id = 0, .font_size = 12.0F, .color = NT_RGBA8(139, 148, 158, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_lbl_sub = {.font_id = 0, .font_size = 11.0F, .color = NT_RGBA8(139, 148, 158, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_lbl_bright = {.font_id = 0, .font_size = 12.0F, .color = NT_RGBA8(255, 255, 255, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_lbl_accent = {.font_id = 0, .font_size = 12.0F, .color = NT_RGBA8(116, 184, 255, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_lbl_warn = {.font_id = 0, .font_size = 12.0F, .color = NT_RGBA8(245, 196, 81, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_lbl_wrap = {.font_id = 0, .font_size = 12.0F, .color = NT_RGBA8(216, 224, 234, 255), .wrap_mode = CLAY_TEXT_WRAP_WORDS};

static nt_ui_button_style_t s_btn_style;
static nt_ui_button_style_t s_btn_selected_style;
static nt_ui_button_style_t s_btn_active_style;
// #endregion

// #region resources
static nt_ui_button_style_t make_btn_style(uint32_t idle, uint32_t hover, uint32_t pressed) {
    nt_ui_button_style_t s = {.slice9_scale = 1.0F};
    s.idle = (nt_ui_btn_state_t){.scale = 1.0F, .opacity = 1.0F, .bg_tint = idle};
    s.hover = (nt_ui_btn_state_t){.scale = 1.0F, .opacity = 1.0F, .bg_tint = hover};
    s.pressed = (nt_ui_btn_state_t){.scale = 1.0F, .opacity = 1.0F, .bg_tint = pressed};
    s.disabled = s.idle;
    return s;
}

static void init_glyph_refs(void) {
    static const uint64_t k_btn_hashes[2][NT_GAMEPAD_BUTTON_COUNT] = {
        [GP_FAMILY_XBOX] =
            {
                [NT_GAMEPAD_BTN_SOUTH] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_SOUTH.value,
                [NT_GAMEPAD_BTN_EAST] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_EAST.value,
                [NT_GAMEPAD_BTN_WEST] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_WEST.value,
                [NT_GAMEPAD_BTN_NORTH] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_NORTH.value,
                [NT_GAMEPAD_BTN_LEFT_SHOULDER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_LEFT_SHOULDER.value,
                [NT_GAMEPAD_BTN_RIGHT_SHOULDER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_RIGHT_SHOULDER.value,
                [NT_GAMEPAD_BTN_BACK] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_BACK.value,
                [NT_GAMEPAD_BTN_START] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_START.value,
                [NT_GAMEPAD_BTN_LEFT_STICK] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_LEFT_STICK.value,
                [NT_GAMEPAD_BTN_RIGHT_STICK] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_RIGHT_STICK.value,
                [NT_GAMEPAD_BTN_DPAD_UP] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_DPAD_UP.value,
                [NT_GAMEPAD_BTN_DPAD_DOWN] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_DPAD_DOWN.value,
                [NT_GAMEPAD_BTN_DPAD_LEFT] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_DPAD_LEFT.value,
                [NT_GAMEPAD_BTN_DPAD_RIGHT] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_DPAD_RIGHT.value,
            },
        [GP_FAMILY_PLAYSTATION] =
            {
                [NT_GAMEPAD_BTN_SOUTH] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_SOUTH.value,
                [NT_GAMEPAD_BTN_EAST] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_EAST.value,
                [NT_GAMEPAD_BTN_WEST] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_WEST.value,
                [NT_GAMEPAD_BTN_NORTH] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_NORTH.value,
                [NT_GAMEPAD_BTN_LEFT_SHOULDER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_LEFT_SHOULDER.value,
                [NT_GAMEPAD_BTN_RIGHT_SHOULDER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_RIGHT_SHOULDER.value,
                [NT_GAMEPAD_BTN_BACK] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_BACK.value,
                [NT_GAMEPAD_BTN_START] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_START.value,
                [NT_GAMEPAD_BTN_LEFT_STICK] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_LEFT_STICK.value,
                [NT_GAMEPAD_BTN_RIGHT_STICK] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_RIGHT_STICK.value,
                [NT_GAMEPAD_BTN_DPAD_UP] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_DPAD_UP.value,
                [NT_GAMEPAD_BTN_DPAD_DOWN] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_DPAD_DOWN.value,
                [NT_GAMEPAD_BTN_DPAD_LEFT] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_DPAD_LEFT.value,
                [NT_GAMEPAD_BTN_DPAD_RIGHT] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_DPAD_RIGHT.value,
            },
    };
    static const uint64_t k_axis_hashes[2][NT_GAMEPAD_AXIS_COUNT] = {
        [GP_FAMILY_XBOX] =
            {
                [NT_GAMEPAD_LEFT_X] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_STICK_L.value,
                [NT_GAMEPAD_LEFT_Y] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_STICK_L.value,
                [NT_GAMEPAD_RIGHT_X] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_STICK_R.value,
                [NT_GAMEPAD_RIGHT_Y] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_STICK_R.value,
                [NT_GAMEPAD_LEFT_TRIGGER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_LEFT_TRIGGER.value,
                [NT_GAMEPAD_RIGHT_TRIGGER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_XBOX_RIGHT_TRIGGER.value,
            },
        [GP_FAMILY_PLAYSTATION] =
            {
                [NT_GAMEPAD_LEFT_X] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_STICK_L.value,
                [NT_GAMEPAD_LEFT_Y] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_STICK_L.value,
                [NT_GAMEPAD_RIGHT_X] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_STICK_R.value,
                [NT_GAMEPAD_RIGHT_Y] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_STICK_R.value,
                [NT_GAMEPAD_LEFT_TRIGGER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_LEFT_TRIGGER.value,
                [NT_GAMEPAD_RIGHT_TRIGGER] = ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS_PS_RIGHT_TRIGGER.value,
            },
    };
    for (uint32_t f = 0; f < 2U; ++f) {
        for (uint32_t i = 0; i < (uint32_t)NT_GAMEPAD_BUTTON_COUNT; ++i) {
            s_btn_glyphs[f][i] = nt_atlas_ref(s_atlas_handle, k_btn_hashes[f][i]);
        }
        for (uint32_t i = 0; i < (uint32_t)NT_GAMEPAD_AXIS_COUNT; ++i) {
            s_axis_glyphs[f][i] = nt_atlas_ref(s_atlas_handle, k_axis_hashes[f][i]);
        }
    }
}

static void link_programs(void) {
    if (nt_program_ref_update(&s_sprite_program)) {
        nt_material_set_program(s_sprite_material, s_sprite_program.program);
    }
    if (nt_program_ref_update(&s_text_program)) {
        nt_material_set_program(s_text_material, s_text_program.program);
    }
}

static void try_bind_ui_resources(void) {
    if (!s_atlas_bound && nt_resource_is_ready(s_atlas_handle)) {
        const uint32_t white_region = nt_atlas_find_region(s_atlas_handle, ASSET_ATLAS_REGION_GAMEPAD_SHOWCASE_ATLAS__WHITE.value);
        NT_ASSERT(white_region != NT_ATLAS_INVALID_REGION);
        nt_ui_set_atlas_white_region(s_ui_ctx, s_atlas_handle, white_region);
        s_atlas_bound = true;
    }
    if (!s_font_bound && nt_resource_pack_state(s_pack_id) == NT_PACK_STATE_READY) {
        uint32_t size = 0;
        const uint8_t *bytes = nt_resource_entry_bytes(s_pack_id, ASSET_FONT_GAMEPAD_SHOWCASE_MONO, &size);
        nt_font_fill(s_font, bytes, size);
        nt_ui_set_font(s_ui_ctx, 0U, s_font);
        s_font_bound = true;
    }
}

static bool ui_ready(void) { return s_atlas_bound && s_font_bound && nt_gfx_program_ready(s_sprite_program.program) && nt_gfx_program_ready(s_text_program.program); }
// #endregion

// #region custom_shapes
typedef struct {
    float ax;
    float ay;
    bool clicked;
    bool connected;
} stick_plot_payload_t;

/* Rotate XZ unit circle template into XY plane (nt_shape_renderer uses cull_mode=0). */
static const float k_rot_xz_to_xy[4] = {0.70710678F, 0.0F, 0.0F, 0.70710678F};

static float stroke_px(float logical_px) { return fmaxf(1.0F, logical_px * s_scale.scale_x); }

static void transform_layout_pt(const float m[16], float lx, float ly, float out[3]) {
    out[0] = (m[0] * lx) + (m[4] * ly) + m[12];
    out[1] = (m[1] * lx) + (m[5] * ly) + m[13];
    out[2] = 0.0F;
}

static void draw_circle_polyline(const float m[16], float cx, float cy, float radius, bool fine, float width_px, uint32_t color) {
    static float s_u48[48][2];
    static float s_u32[32][2];
    static bool s_lut_ready;
    if (!s_lut_ready) {
        for (uint32_t i = 0; i < 48U; ++i) {
            const float a = (2.0F * NT_PI * (float)i) / 48.0F;
            s_u48[i][0] = cosf(a);
            s_u48[i][1] = sinf(a);
        }
        for (uint32_t i = 0; i < 32U; ++i) {
            const float a = (2.0F * NT_PI * (float)i) / 32.0F;
            s_u32[i][0] = cosf(a);
            s_u32[i][1] = sinf(a);
        }
        s_lut_ready = true;
    }
    const uint32_t segments = fine ? 48U : 32U;
    const float (*unit)[2] = fine ? s_u48 : s_u32;
    float pts[48][3];
    for (uint32_t i = 0; i < segments; ++i) {
        transform_layout_pt(m, cx + (unit[i][0] * radius), cy + (unit[i][1] * radius), pts[i]);
    }
    nt_shape_renderer_polyline(pts, segments, true, width_px, color);
}

static nt_ui_custom_data_t *alloc_custom_cmd(nt_ui_custom_handler_t emit, void *payload) {
    nt_ui_custom_data_t *cmd = NT_ARENA_ALLOC(&g_nt_mem_scratch, nt_ui_custom_data_t);
    cmd->type = NT_UI_CUSTOM_TYPE_CALLBACK;
    cmd->data = payload;
    cmd->emit = emit;
    return cmd;
}

/* Controller silhouette drawn behind the 14 physical button nodes (opaque shapes only). */
static void emit_controller_bg(const nt_ui_custom_frame_t *frame, void *userdata) {
    (void)userdata;
    const Clay_RenderCommand *cmd = (const Clay_RenderCommand *)frame->clay_cmd;
    const Clay_BoundingBox bb = cmd->boundingBox;

    float bg_center[3];
    transform_layout_pt(frame->world_mat4, bb.x + (bb.width * 0.5F), bb.y + (bb.height * 0.5F), bg_center);
    nt_shape_renderer_rect(bg_center, (float[2]){bb.width, bb.height}, NULL, NT_RGBA8(22, 27, 34, 255));

    const float x0 = bb.x + 14.0F;
    const float x1 = bb.x + bb.width - 14.0F;
    const float y0 = bb.y + 12.0F;
    const float y1 = bb.y + bb.height - 12.0F;
    const float w = x1 - x0;
    const float h = y1 - y0;
    const float shell_pts_layout[12][2] = {
        {x0 + (w * 0.08F), y0 + (h * 0.06F)}, {x0 + (w * 0.34F), y0 + (h * 0.02F)}, {x0 + (w * 0.66F), y0 + (h * 0.02F)}, {x0 + (w * 0.92F), y0 + (h * 0.06F)},
        {x0 + (w * 0.99F), y0 + (h * 0.42F)}, {x0 + (w * 0.94F), y0 + (h * 0.96F)}, {x0 + (w * 0.78F), y0 + (h * 0.96F)}, {x0 + (w * 0.68F), y0 + (h * 0.74F)},
        {x0 + (w * 0.32F), y0 + (h * 0.74F)}, {x0 + (w * 0.22F), y0 + (h * 0.96F)}, {x0 + (w * 0.06F), y0 + (h * 0.96F)}, {x0 + (w * 0.01F), y0 + (h * 0.42F)},
    };
    float shell_pts[12][3];
    for (uint32_t i = 0; i < 12U; ++i) {
        transform_layout_pt(frame->world_mat4, shell_pts_layout[i][0], shell_pts_layout[i][1], shell_pts[i]);
    }
    nt_shape_renderer_polyline(shell_pts, 12U, true, stroke_px(2.0F), NT_RGBA8(56, 68, 86, 255));
    nt_shape_renderer_flush();
}

/* Square [-1, +1]^2 plot with inscribed unit ring and raw stick vector (+X right, +Y down). */
static void emit_stick_plot(const nt_ui_custom_frame_t *frame, void *userdata) {
    const stick_plot_payload_t *p = (const stick_plot_payload_t *)userdata;
    const Clay_RenderCommand *cmd = (const Clay_RenderCommand *)frame->clay_cmd;
    const Clay_BoundingBox bb = cmd->boundingBox;

    const float cx = bb.x + (bb.width * 0.5F);
    const float cy = bb.y + (bb.height * 0.5F);
    const float dot_r = p->clicked ? 7.0F : 5.5F;
    const float half = fmaxf(12.0F, (fminf(bb.width, bb.height) * 0.5F) - 10.0F);

    float center_gl[3];
    transform_layout_pt(frame->world_mat4, cx, cy, center_gl);
    nt_shape_renderer_rect(center_gl, (float[2]){bb.width, bb.height}, NULL, NT_RGBA8(15, 20, 27, 255));

    /* Outer [-1, +1]^2 square keeps square-gated diagonal (+1, +1) strictly inside bounds. */
    nt_shape_renderer_rect_wire(center_gl, (float[2]){half * 2.0F, half * 2.0F}, NULL, stroke_px(1.5F), NT_RGBA8(52, 63, 78, 255));

    float h0[3];
    float h1[3];
    float v0[3];
    float v1[3];
    transform_layout_pt(frame->world_mat4, cx - half, cy, h0);
    transform_layout_pt(frame->world_mat4, cx + half, cy, h1);
    transform_layout_pt(frame->world_mat4, cx, cy - half, v0);
    transform_layout_pt(frame->world_mat4, cx, cy + half, v1);
    nt_shape_renderer_line(h0, h1, stroke_px(1.0F), NT_RGBA8(39, 49, 62, 255));
    nt_shape_renderer_line(v0, v1, stroke_px(1.0F), NT_RGBA8(39, 49, 62, 255));

    /* Smooth polylines for r=1.0 unit ring + r=0.10 drift reference (built-in circle is 16-gon). */
    draw_circle_polyline(frame->world_mat4, cx, cy, half, true, stroke_px(1.5F), NT_RGBA8(64, 80, 102, 255));
    draw_circle_polyline(frame->world_mat4, cx, cy, half * 0.10F, false, stroke_px(1.0F), NT_RGBA8(44, 55, 70, 255));

    /* Raw stick vector in Clay layout space (+X right, +Y down); world_mat4 flips Y once to GL Y-up. */
    float dot_gl[3];
    transform_layout_pt(frame->world_mat4, cx + (p->ax * half), cy + (p->ay * half), dot_gl);

    uint32_t vec_color = NT_RGBA8(90, 100, 114, 255);
    uint32_t dot_color = NT_RGBA8(120, 132, 148, 255);
    if (p->connected) {
        vec_color = p->clicked ? NT_RGBA8(63, 185, 80, 255) : NT_RGBA8(56, 136, 255, 255);
        dot_color = p->clicked ? NT_RGBA8(110, 231, 128, 255) : NT_RGBA8(240, 192, 64, 255);
    }
    if (fabsf(p->ax) > 0.0005F || fabsf(p->ay) > 0.0005F) {
        nt_shape_renderer_line(center_gl, dot_gl, stroke_px(2.5F), vec_color);
    }
    /* Flush fills + strokes before the stick dot: shape_renderer draws all queued fills before strokes. */
    nt_shape_renderer_flush();
    nt_shape_renderer_circle(dot_gl, dot_r, k_rot_xz_to_xy, dot_color);
    nt_shape_renderer_flush();
}
// #endregion

// #region ui_helpers
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void ui_labelf(const nt_ui_label_style_t *st, const char *fmt, ...) {
    char buf[96];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    NT_ASSERT(n >= 0 && (size_t)n < sizeof(buf));
    nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), buf, st);
}

static void declare_glyph(nt_atlas_region_ref_t *ref, float size_px, bool lit) {
    nt_ui_image_style_t st = nt_ui_image_style_defaults();
    st.color_packed = lit ? 0xFFFFFFFFU : NT_RGBA8(194, 204, 216, 255);
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(size_px), CLAY_SIZING_FIXED(size_px)}}};
    nt_ui_image(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_ICON), ref, &st, &decl);
}

static void declare_diagram_button(nt_gamepad_button_id_t btn_id, const nt_gamepad_t *pad, gp_family_t family, float width_px, float height_px) {
    const gp_control_desc_t *desc = &k_gp_buttons[btn_id];
    const uint16_t bit = NT_GAMEPAD_BIT(btn_id);
    const bool is_down = (pad->down & bit) != 0U;
    const bool has_edge = ((pad->pressed | pad->released) & bit) != 0U;
    Clay_Color bg = k_bg_chip_idle;
    Clay_Color border = k_border_card;
    if (is_down) {
        bg = k_bg_chip_down;
        border = k_border_down;
    } else if (has_edge) {
        bg = k_bg_chip_edge;
    }
    if (has_edge) {
        border = k_border_edge;
    }

    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(width_px), CLAY_SIZING_FIXED(height_px)},
                     .padding = {4, 4, 3, 3},
                     .childGap = 4,
                     .layoutDirection = CLAY_LEFT_TO_RIGHT,
                     .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = bg,
          .border = {.color = border, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        declare_glyph(&s_btn_glyphs[family][btn_id], 20.0F, is_down);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 1}}) {
            nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), desc->label[family], is_down ? &k_lbl_bright : &k_lbl_body);
            nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), desc->engine_name, &k_lbl_sub);
        }
    }
}

static void declare_trigger_bar(nt_gamepad_axis_t axis, const nt_gamepad_t *pad, gp_family_t family, Clay_String val_id) {
    const gp_control_desc_t *desc = &k_gp_axes[axis];
    const float value = pad->axes[axis];
    const float ratio = fminf(1.0F, fmaxf(0.0F, value));
    const Clay_Color fill_col = value > 0.01F ? k_bg_fill_lit : k_bg_fill_idle;
    const nt_ui_label_style_t *val_st = value > 0.01F ? &k_lbl_bright : &k_lbl_dim;

    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                     .padding = {8, 8, 6, 6},
                     .childGap = 8,
                     .layoutDirection = CLAY_LEFT_TO_RIGHT,
                     .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = k_bg_card,
          .border = {.color = k_border_card, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        declare_glyph(&s_axis_glyphs[family][axis], 24.0F, value > 0.05F);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}}) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}}) {
                ui_labelf(&k_lbl_body, "%s (%s)", desc->label[family], desc->engine_name);
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
                CLAY({.id = CLAY_SID(val_id), .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}}}) { ui_labelf(val_st, "%.3f", (double)value); }
            }
            /* Fluid Clay bar adapts to any container width with zero smoothing (raw analog 0..1). */
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(12)}}, .backgroundColor = k_bg_track, .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(ratio), CLAY_SIZING_GROW(0)}}, .backgroundColor = fill_col, .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {}
            }
        }
    }
}

static void declare_stick_card(bool is_right, const nt_gamepad_t *pad, gp_family_t family) {
    static const struct {
        const char *title;
        const char *x_tag;
        const char *y_tag;
        Clay_String val_id;
        nt_gamepad_axis_t ax;
        nt_gamepad_axis_t ay;
        nt_gamepad_button_id_t click_btn;
    } k_sticks[2] = {
        {"Left Stick", "LX", "LY", CLAY_STRING_CONST("gp_stick_left_val"), NT_GAMEPAD_LEFT_X, NT_GAMEPAD_LEFT_Y, NT_GAMEPAD_BTN_LEFT_STICK},
        {"Right Stick", "RX", "RY", CLAY_STRING_CONST("gp_stick_right_val"), NT_GAMEPAD_RIGHT_X, NT_GAMEPAD_RIGHT_Y, NT_GAMEPAD_BTN_RIGHT_STICK},
    };
    const uint32_t s = is_right ? 1U : 0U;
    const float ax = pad->axes[k_sticks[s].ax];
    const float ay = pad->axes[k_sticks[s].ay];
    const float mag = sqrtf((ax * ax) + (ay * ay));
    const bool clicked = (pad->down & NT_GAMEPAD_BIT(k_sticks[s].click_btn)) != 0U;
    const bool lit = clicked || mag > 0.05F;
    const Clay_Color border = clicked ? k_border_down : k_border_card;
    const nt_ui_label_style_t *val_st = mag > 0.01F ? &k_lbl_bright : &k_lbl_dim;

    stick_plot_payload_t *payload = NT_ARENA_ALLOC(&g_nt_mem_scratch, stick_plot_payload_t);
    *payload = (stick_plot_payload_t){.ax = ax, .ay = ay, .clicked = clicked, .connected = pad->connected};

    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .padding = {8, 8, 6, 6},
                     .childGap = 6,
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_TOP}},
          .backgroundColor = k_bg_card,
          .border = {.color = border, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}}) {
            declare_glyph(&s_axis_glyphs[family][k_sticks[s].ax], 20.0F, lit);
            ui_labelf(&k_lbl_body, "%s (%s) +X R / +Y D", k_sticks[s].title, k_gp_buttons[k_sticks[s].click_btn].label[family]);
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(172), CLAY_SIZING_FIXED(172)}}, .custom = {.customData = alloc_custom_cmd(emit_stick_plot, payload)}}) {}
        CLAY({.id = CLAY_SID(k_sticks[s].val_id), .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}}}) {
            ui_labelf(val_st, "%s:%+.3f %s:%+.3f |r|:%.3f", k_sticks[s].x_tag, (double)ax, k_sticks[s].y_tag, (double)ay, (double)mag);
        }
    }
}
// #endregion

// #region ui_sections
static void declare_slot_buttons(uint32_t sel_slot, gp_sel_mode_t sel_mode) {
    static const char *const k_slot_ids[GP_SHOWCASE_SLOTS] = {"gp_slot_0", "gp_slot_1", "gp_slot_2", "gp_slot_3"};
    for (uint32_t i = 0; i < GP_SHOWCASE_SLOTS; ++i) {
        const nt_gamepad_t *p = &g_nt_input.gamepads[i];
        const bool selected = (sel_slot == i);
        const bool active = gp_pad_active(p);
        nt_ui_button_style_t *st = &s_btn_style;
        if (selected) {
            st = &s_btn_selected_style;
        } else if (active) {
            st = &s_btn_active_style;
        }
        const Clay_ElementDeclaration decl = {
            .layout = {.sizing = {CLAY_SIZING_FIXED(148), CLAY_SIZING_FIXED(34)}, .padding = {8, 8, 2, 2}, .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}},
        };
        const char *tag = "---";
        if (p->connected) {
            tag = active ? "ACT" : "ON ";
        }
        const char *mark = "";
        if (selected) {
            mark = sel_mode == GP_SEL_PINNED ? "[PIN]" : "[AUT]";
        }

        nt_ui_button_begin(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_BG), nt_ui_id(k_slot_ids[i]), st, &decl, true);
        ui_labelf(selected || p->connected ? &k_lbl_bright : &k_lbl_dim, "S%u %s %s", (unsigned)i, tag, mark);
        if (nt_ui_button_end(s_ui_ctx)) {
            s_inspector.selected_slot = i;
            s_inspector.sel_mode = GP_SEL_PINNED;
        }
    }
}

static void declare_style_buttons(gp_style_mode_t style_mode) {
    static const char *const k_style_ids[3] = {"gp_style_auto", "gp_style_xbox", "gp_style_ps"};
    static const char *const k_style_labels[3] = {"Auto", "Xbox", "PlayStation"};
    for (uint32_t m = 0; m < 3U; ++m) {
        const bool selected = ((uint32_t)style_mode == m);
        const float w = m == 2U ? 104.0F : 66.0F;
        const Clay_ElementDeclaration decl = {
            .layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIXED(34)}, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
        };
        nt_ui_button_begin(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_BG), nt_ui_id(k_style_ids[m]), selected ? &s_btn_selected_style : &s_btn_style, &decl, true);
        nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), k_style_labels[m], selected ? &k_lbl_bright : &k_lbl_body);
        if (nt_ui_button_end(s_ui_ctx)) {
            s_style_mode = (gp_style_mode_t)m;
        }
    }
}

static void declare_top_bar(uint32_t sel_slot, gp_sel_mode_t sel_mode, gp_style_mode_t style_mode) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                     .padding = {10, 10, 6, 6},
                     .childGap = 8,
                     .layoutDirection = CLAY_LEFT_TO_RIGHT,
                     .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = k_bg_card,
          .border = {.color = k_border_card, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), "Gamepad Showcase", &k_lbl_title);
        declare_slot_buttons(sel_slot, sel_mode);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
        declare_style_buttons(style_mode);

        const Clay_ElementDeclaration clear_decl = {
            .layout = {.sizing = {CLAY_SIZING_FIXED(64), CLAY_SIZING_FIXED(34)}, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
        };
        nt_ui_button_begin(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_BG), nt_ui_id("gp_clear_hist"), &s_btn_style, &clear_decl, true);
        nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), "Clear", &k_lbl_body);
        if (nt_ui_button_end(s_ui_ctx)) {
            s_inspector.history_head = 0U;
            s_inspector.history_count = 0U;
        }
    }
}

static void declare_empty_banner(void) {
#ifdef NT_PLATFORM_WEB
    static const char *const k_msg = "No controller exposed yet. Connect a controller and press a button or move a stick so the browser exposes it. Style preview works below.";
#else
    static const char *const k_msg = "No controller connected. Plug in an Xbox or mapped PlayStation controller (USB or Bluetooth). Keys 1-4 pin slots; Auto / Xbox / PlayStation preview works below.";
#endif
    CLAY({.id = CLAY_ID("gp_empty_banner"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {10, 10, 6, 6}},
          .backgroundColor = k_bg_banner,
          .border = {.color = k_border_edge, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), k_msg, &k_lbl_wrap);
    }
}

static void declare_diamond_cluster(const nt_gamepad_button_id_t ids[4], const nt_gamepad_t *pad, gp_family_t family) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(216), CLAY_SIZING_FIT(0)}, .childGap = 4, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        declare_diagram_button(ids[0], pad, family, 114.0F, 36.0F);
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = 4, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
            declare_diagram_button(ids[1], pad, family, 106.0F, 36.0F);
            declare_diagram_button(ids[2], pad, family, 106.0F, 36.0F);
        }
        declare_diagram_button(ids[3], pad, family, 114.0F, 36.0F);
    }
}

static void declare_center_cluster(const nt_gamepad_t *pad, gp_family_t family) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 14, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
            declare_diagram_button(NT_GAMEPAD_BTN_BACK, pad, family, 108.0F, 36.0F);
            declare_diagram_button(NT_GAMEPAD_BTN_START, pad, family, 108.0F, 36.0F);
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
            declare_diagram_button(NT_GAMEPAD_BTN_LEFT_STICK, pad, family, 108.0F, 36.0F);
            declare_diagram_button(NT_GAMEPAD_BTN_RIGHT_STICK, pad, family, 108.0F, 36.0F);
        }
    }
}

static void declare_controller_diagram(const nt_gamepad_t *pad, gp_family_t family) {
    static const nt_gamepad_button_id_t k_dpad_ids[4] = {NT_GAMEPAD_BTN_DPAD_UP, NT_GAMEPAD_BTN_DPAD_LEFT, NT_GAMEPAD_BTN_DPAD_RIGHT, NT_GAMEPAD_BTN_DPAD_DOWN};
    static const nt_gamepad_button_id_t k_face_ids[4] = {NT_GAMEPAD_BTN_NORTH, NT_GAMEPAD_BTN_WEST, NT_GAMEPAD_BTN_EAST, NT_GAMEPAD_BTN_SOUTH};
    /* CUSTOM background opens before children so the silhouette always draws behind the 14 buttons. */
    CLAY({.id = CLAY_ID("gp_diagram"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(268)}, .padding = {12, 12, 18, 18}, .childGap = 10, .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .custom = {.customData = alloc_custom_cmd(emit_controller_bg, NULL)}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
            declare_diagram_button(NT_GAMEPAD_BTN_LEFT_SHOULDER, pad, family, 168.0F, 36.0F);
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
            declare_diagram_button(NT_GAMEPAD_BTN_RIGHT_SHOULDER, pad, family, 168.0F, 36.0F);
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .childGap = 8, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
            declare_diamond_cluster(k_dpad_ids, pad, family);
            declare_center_cluster(pad, family);
            declare_diamond_cluster(k_face_ids, pad, family);
        }
    }
}

static void declare_slot_summary(uint32_t slot, gp_sel_mode_t sel_mode, const nt_gamepad_t *pad, gp_prompt_t prompt) {
    CLAY({.id = CLAY_ID("gp_slot_summary"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {10, 10, 8, 8}, .childGap = 3, .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .backgroundColor = k_bg_card,
          .border = {.color = k_border_card, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        ui_labelf(pad->connected ? &k_lbl_bright : &k_lbl_warn, "Slot %u [%s]  Conn:%s  Frame:%u", (unsigned)slot, sel_mode == GP_SEL_PINNED ? "PIN" : "AUTO", pad->connected ? "YES" : "NO",
                  (unsigned)g_nt_app.frame);
        ui_labelf(&k_lbl_body, "VID:PID %04X:%04X  %s", (unsigned)pad->vid, (unsigned)pad->pid, prompt.device_label);
        ui_labelf(&k_lbl_accent, "Style: %s", prompt.mode_summary);
        ui_labelf(&k_lbl_dim, "Masks  down:0x%04X  P:0x%04X  R:0x%04X", (unsigned)pad->down, (unsigned)pad->pressed, (unsigned)pad->released);
    }
}

static void declare_digital_cell(nt_gamepad_button_id_t bi, const nt_gamepad_t *pad, gp_family_t family) {
    const gp_control_desc_t *bd = &k_gp_buttons[bi];
    const uint16_t bit = NT_GAMEPAD_BIT(bi);
    const bool p = (pad->pressed & bit) != 0U;
    const bool r = (pad->released & bit) != 0U;
    const bool d = (pad->down & bit) != 0U;
    const nt_ui_label_style_t *st = &k_lbl_dim;
    if (p || r) {
        st = &k_lbl_warn;
    } else if (d) {
        st = &k_lbl_bright;
    }
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}}) {
        declare_glyph(&s_btn_glyphs[family][bi], 16.0F, p || r || d);
        ui_labelf(st, "%-14s -> %-8s %c%c%c", bd->engine_name, bd->label[family], p ? 'P' : '-', r ? 'R' : '-', d ? 'D' : '-');
    }
}

static void declare_axis_cell(nt_gamepad_axis_t ai, const nt_gamepad_t *pad, gp_family_t family) {
    const gp_control_desc_t *ad = &k_gp_axes[ai];
    const float val = pad->axes[ai];
    const bool nonzero = fabsf(val) > 0.005F;
    const nt_ui_label_style_t *st = nonzero ? &k_lbl_body : &k_lbl_dim;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}}) {
        declare_glyph(&s_axis_glyphs[family][ai], 16.0F, nonzero);
        if (ai >= NT_GAMEPAD_LEFT_TRIGGER) {
            ui_labelf(st, "%-13s -> %-4s  %.3f", ad->engine_name, ad->label[family], (double)val);
        } else {
            ui_labelf(st, "%-13s -> %-4s %+.3f", ad->engine_name, ad->label[family], (double)val);
        }
    }
}

static void declare_controls_table(const nt_gamepad_t *pad, gp_family_t family) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {8, 8, 6, 6}, .childGap = 4, .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .backgroundColor = k_bg_card,
          .border = {.color = k_border_card, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), "Digital (14) - engine -> physical  [P R D]", &k_lbl_dim);
        for (uint32_t row = 0; row < 7U; ++row) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
                declare_digital_cell((nt_gamepad_button_id_t)row, pad, family);
                declare_digital_cell((nt_gamepad_button_id_t)(row + 7U), pad, family);
            }
        }
        nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), "Axes (6) - raw published values (sticks -1..1, triggers 0..1)", &k_lbl_dim);
        for (uint32_t row = 0; row < 3U; ++row) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
                declare_axis_cell((nt_gamepad_axis_t)row, pad, family);
                declare_axis_cell((nt_gamepad_axis_t)(row + 3U), pad, family);
            }
        }
    }
}

static void declare_history_row(const gp_hist_entry_t *e, gp_style_mode_t style_mode, gp_family_t family) {
    if (e->kind == GP_HIST_CONNECT) {
        ui_labelf(&k_lbl_accent, "F#%-5u S%u CONNECT    %04X:%04X", (unsigned)e->frame, (unsigned)e->slot, (unsigned)e->vid, (unsigned)e->pid);
        return;
    }
    if (e->kind == GP_HIST_DISCONNECT) {
        ui_labelf(&k_lbl_warn, "F#%-5u S%u DISCONNECT %04X:%04X", (unsigned)e->frame, (unsigned)e->slot, (unsigned)e->vid, (unsigned)e->pid);
        return;
    }
    const bool p = (e->flags & GP_FLAG_PRESSED) != 0U;
    const bool r = (e->flags & GP_FLAG_RELEASED) != 0U;
    const bool d = (e->flags & GP_FLAG_DOWN) != 0U;
    const gp_family_t row_fam = style_mode == GP_STYLE_AUTO ? gp_resolve_prompt(GP_STYLE_AUTO, &g_nt_input.gamepads[e->slot]).family : family;
    const gp_control_desc_t *bd = &k_gp_buttons[e->control];
    ui_labelf(p && r ? &k_lbl_warn : &k_lbl_body, "F#%-5u S%u %-14s (%-8s) %c%c%c", (unsigned)e->frame, (unsigned)e->slot, bd->engine_name, bd->label[row_fam], p ? 'P' : '-', r ? 'R' : '-',
              d ? 'D' : '-');
}

static void declare_history_panel(gp_style_mode_t style_mode, gp_family_t family) {
    CLAY({.id = CLAY_ID("gp_history"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = {8, 8, 6, 6}, .childGap = 2, .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .backgroundColor = k_bg_card,
          .border = {.color = k_border_card, .width = {1, 1, 1, 1, 0}},
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        ui_labelf(&k_lbl_dim, "Recent history (%u/%u) - F# S# control [PRD]", (unsigned)s_inspector.history_count, GP_HISTORY_CAP);
        if (s_inspector.history_count == 0U) {
            nt_ui_label(s_ui_ctx, NT_UI_DATA_LAYER(LAYER_UI_TEXT), "(no edges or connect/disconnect events yet)", &k_lbl_dim);
        } else {
            const uint32_t show = s_inspector.history_count < HIST_VISIBLE_ROWS ? s_inspector.history_count : HIST_VISIBLE_ROWS;
            for (uint32_t i = 0; i < show; ++i) {
                declare_history_row(gp_inspector_history_newest(&s_inspector, i), style_mode, family);
            }
        }
    }
}

static void declare_ui(void) {
    if (!ui_ready()) {
        return;
    }
    const nt_ui_viewport_t vp = nt_ui_viewport_from_scale(&s_scale, g_nt_window.dpr);
    nt_ui_begin(s_ui_ctx, &(nt_ui_frame_desc_t){.layout_w = s_scale.logical_w,
                                                .layout_h = s_scale.logical_h,
                                                .dt = g_nt_app.dt,
                                                .pointers = g_nt_input.pointers,
                                                .pointer_count = NT_INPUT_MAX_POINTERS,
                                                .primary = g_nt_input.primary,
                                                .viewport = vp});

    /* Snapshot selection/style once so top-bar button clicks never tear a single frame. */
    const uint32_t sel_slot = s_inspector.selected_slot;
    const gp_sel_mode_t sel_mode = s_inspector.sel_mode;
    const gp_style_mode_t style_mode = s_style_mode;
    const nt_gamepad_t *pad = &g_nt_input.gamepads[sel_slot];
    const gp_prompt_t prompt = gp_resolve_prompt(style_mode, pad);
    bool any_conn = false;
    for (uint32_t i = 0; i < (uint32_t)NT_INPUT_MAX_GAMEPADS; ++i) {
        any_conn = any_conn || g_nt_input.gamepads[i].connected;
    }

    CLAY({.id = CLAY_ID("gp_root"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = {10, 10, 8, 8}, .childGap = 8, .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .backgroundColor = k_bg_root,
          .userData = NT_UI_CLAY_DATA(LAYER_UI_BG)}) {
        declare_top_bar(sel_slot, sel_mode, style_mode);
        if (!any_conn) {
            declare_empty_banner();
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .childGap = 8, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(0.56F), CLAY_SIZING_GROW(0)}, .childGap = 8, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 8, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
                    declare_trigger_bar(NT_GAMEPAD_LEFT_TRIGGER, pad, prompt.family, CLAY_STRING("gp_trig_left_val"));
                    declare_trigger_bar(NT_GAMEPAD_RIGHT_TRIGGER, pad, prompt.family, CLAY_STRING("gp_trig_right_val"));
                }
                declare_controller_diagram(pad, prompt.family);
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .childGap = 8, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
                    declare_stick_card(false, pad, prompt.family);
                    declare_stick_card(true, pad, prompt.family);
                }
            }
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .childGap = 8, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
                declare_slot_summary(sel_slot, sel_mode, pad, prompt);
                declare_controls_table(pad, prompt.family);
                declare_history_panel(style_mode, prompt.family);
            }
        }
    }

    nt_ui_end(s_ui_ctx);
}

static void draw_ui(void) {
    if (!ui_ready()) {
        return;
    }
    float ui_vp[16];
    nt_ui_make_screen_view_proj(s_scale.logical_w, s_scale.logical_h, ui_vp);
    nt_shape_renderer_set_vp(ui_vp);
    nt_shape_renderer_set_width_units_pixels(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_shape_renderer_set_depth(false);

    nt_frame_uniforms_t uniforms = {0};
    memcpy(uniforms.view_proj, ui_vp, 64);
    memcpy(uniforms.view, NT_MATH_MAT4_IDENTITY, 64);
    memcpy(uniforms.proj, ui_vp, 64);
    uniforms.resolution[0] = s_scale.logical_w;
    uniforms.resolution[1] = s_scale.logical_h;
    uniforms.resolution[2] = 1.0F / s_scale.logical_w;
    uniforms.resolution[3] = 1.0F / s_scale.logical_h;
    uniforms.near_far[0] = -1.0F;
    uniforms.near_far[1] = 1.0F;
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_GLOBALS, &uniforms, sizeof(uniforms));

    const nt_ui_target_t target = nt_ui_scale_make_target(&s_scale);
    nt_ui_walk(s_ui_ctx, &target);
}
// #endregion

// #region lifecycle
static void handle_hotkeys(void) {
#ifndef NT_PLATFORM_WEB
    if (nt_input_key_is_pressed(NT_KEY_ESCAPE)) {
        nt_app_quit();
    }
#endif
    static const nt_key_t k_slot_keys[GP_SHOWCASE_SLOTS] = {NT_KEY_1, NT_KEY_2, NT_KEY_3, NT_KEY_4};
    for (uint32_t i = 0; i < GP_SHOWCASE_SLOTS; ++i) {
        if (nt_input_key_is_pressed(k_slot_keys[i])) {
            s_inspector.selected_slot = i;
            s_inspector.sel_mode = GP_SEL_PINNED;
        }
    }
}

static void frame(void) {
    nt_window_poll();
#ifdef NT_DEVAPI_ENABLED
    nt_devapi_update();
#endif
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (g_nt_gfx.context_restored) {
        nt_shape_renderer_restore_gpu();
        nt_resource_invalidate(NT_ASSET_TEXTURE);
        nt_program_ref_drop(&s_sprite_program);
        nt_program_ref_drop(&s_text_program);
        nt_resource_invalidate(NT_ASSET_SHADER_CODE);
    }
    nt_input_poll();
    /* Observe every input publication unconditionally, independent of rendering or minimization. */
    gp_inspector_observe(&s_inspector, g_nt_input.gamepads, g_nt_app.frame);
    nt_arena_reset(&g_nt_mem_scratch);

    handle_hotkeys();
    nt_resource_step();
    link_programs();
    try_bind_ui_resources();
    nt_font_step();

    if (g_nt_window.fb_width > 0 && g_nt_window.fb_height > 0) {
        s_scale = nt_ui_compute_scale(&(nt_ui_scale_desc_t){.ref_w = REF_W, .ref_h = REF_H, .mode = NT_UI_SCALE_EXPAND}, (float)g_nt_window.fb_width, (float)g_nt_window.fb_height);
        declare_ui();
    }
    const bool render = nt_app_render_enabled() && g_nt_window.fb_width > 0 && g_nt_window.fb_height > 0 && !g_nt_gfx.context_lost;
    if (render) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0.051F, 0.067F, 0.090F, 1.0F}, .discard_depth = true});
        draw_ui();
        nt_gfx_end_pass();
    }
    nt_gfx_end_frame();
    if (render) {
#ifdef NT_DEVAPI_ENABLED
        nt_devapi_frame_rendered();
#endif
        nt_window_swap_buffers();
    }
}

int main(void) {
    nt_engine_config_t config = {0};
    config.app_name = "gamepad_showcase";
    if (nt_engine_init(&config) != NT_OK) {
        return 1;
    }
    nt_log_info("engine %s (gamepad slots=%d)", nt_version_engine(), NT_INPUT_MAX_GAMEPADS);

    g_nt_window.width = (uint32_t)REF_W;
    g_nt_window.height = (uint32_t)REF_H;
    g_nt_window.title = "Neotolis Gamepad Showcase";
    nt_window_init();
    nt_input_init();

    nt_gfx_desc_t gfx_desc = nt_gfx_desc_defaults();
    gfx_desc.frame_capacity[NT_GFX_FRAME_VERTEX] = GP_VERTEX_BYTES;
    gfx_desc.frame_capacity[NT_GFX_FRAME_INDEX] = GP_INDEX_BYTES;
    nt_gfx_init(&gfx_desc);
    nt_http_init();
#ifndef NT_PLATFORM_WEB
    nt_fs_init();
#endif
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof(s_scratch_mem));
    nt_resource_register_type(NT_ASSET_TEXTURE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_texture, .deactivate = nt_gfx_deactivate_texture});
    nt_resource_register_type(NT_ASSET_SHADER_CODE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_shader, .deactivate = nt_gfx_deactivate_shader});
    nt_atlas_init();
    nt_material_init(&(nt_material_desc_t){.max_materials = 4});
    nt_font_init(&(nt_font_desc_t){.max_fonts = 1});
    nt_ui_module_init();
    const nt_ui_create_desc_t ui_desc = nt_ui_create_desc_defaults();
    s_ui_ctx = nt_ui_create_context(s_ui_arena, sizeof(s_ui_arena), &ui_desc);
    NT_ASSERT(s_ui_ctx != NULL && "gamepad_showcase: failed to create UI context");

    s_pack_id = nt_hash32_str("gamepad_showcase");
    nt_resource_mount(s_pack_id, 100);
    nt_resource_load_auto(s_pack_id, "assets/gamepad_showcase.ntpack");

    s_sprite_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_VERT, NT_ASSET_SHADER_CODE);
    s_sprite_program.fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_FRAG, NT_ASSET_SHADER_CODE);
    s_sprite_program.label = "gamepad_showcase/sprite";
    s_text_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_VERT, NT_ASSET_SHADER_CODE);
    s_text_program.fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_FRAG, NT_ASSET_SHADER_CODE);
    s_text_program.label = "gamepad_showcase/text";
    s_atlas_handle = nt_resource_request(ASSET_ATLAS_GAMEPAD_SHOWCASE_ATLAS, NT_ASSET_ATLAS);
    init_glyph_refs();

    nt_material_create_desc_t ui_material = {.blend = nt_blend_alpha_premultiplied(), .cull_mode = NT_CULL_NONE, .label = "gamepad_showcase_ui_sprite"};
    s_sprite_material = nt_material_create(&ui_material);
    ui_material.label = "gamepad_showcase_ui_text";
    s_text_material = nt_material_create(&ui_material);
    nt_ui_set_sprite_material(s_ui_ctx, s_sprite_material);
    nt_ui_set_text_material(s_ui_ctx, s_text_material);

    nt_font_create_desc_t font_desc = nt_font_create_desc_defaults();
    s_font = nt_font_create(&font_desc);
    nt_resource_set_activate_time_budget(0);
    s_btn_style = make_btn_style(NT_RGBA8(36, 43, 54, 255), NT_RGBA8(48, 58, 72, 255), NT_RGBA8(62, 74, 92, 255));
    s_btn_selected_style = make_btn_style(NT_RGBA8(31, 119, 204, 255), NT_RGBA8(46, 136, 224, 255), NT_RGBA8(20, 102, 184, 255));
    s_btn_active_style = make_btn_style(NT_RGBA8(40, 110, 62, 255), NT_RGBA8(50, 130, 75, 255), NT_RGBA8(34, 94, 54, 255));
    nt_shape_renderer_init();

    int rc = 0;
#ifdef NT_DEVAPI_ENABLED
    const bool devapi_ready = (nt_devapi_init() == NT_OK);
    if (!devapi_ready) {
        nt_log_error("gamepad_showcase: devapi init failed");
        rc = 1;
    } else {
        nt_devapi_register_default();
#ifdef NT_DEVAPI_GROUP_UI
        static nt_devapi_ui_context s_ui_ctxs[1];
        s_ui_ctxs[0] = (nt_devapi_ui_context){.name = "gamepad", .ctx = s_ui_ctx};
        nt_devapi_ui_set_contexts(s_ui_ctxs, NT_COUNTOF(s_ui_ctxs));
#endif
#ifndef NT_PLATFORM_WEB
        uint16_t devapi_port = 0;
        if (!nt_devapi_net_port_from_env(NT_DEVAPI_DEFAULT_PORT, &devapi_port) || !nt_devapi_net_start(devapi_port)) {
            nt_log_error("gamepad_showcase: devapi server did not start");
            rc = 1;
        }
#else
        nt_devapi_web_install_shim();
#endif
    }
#endif

    if (rc == 0) {
#ifdef NT_PLATFORM_WEB
        nt_platform_web_loading_complete();
#endif
        nt_app_run(frame);
    }

#ifndef NT_PLATFORM_WEB
#ifdef NT_DEVAPI_ENABLED
    if (devapi_ready) {
        if (rc == 0) {
            nt_devapi_net_stop();
        }
        nt_devapi_shutdown();
    }
#endif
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
    nt_shape_renderer_shutdown();
    nt_gfx_shutdown();
    nt_input_shutdown();
    nt_window_shutdown();
    nt_engine_shutdown();
#endif
    return rc;
}
// #endregion
