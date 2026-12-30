/* Container widget tests: child composition (TEXT vs IMAGE counts), stack
 * balance for transform/opacity on every branch (including disabled). */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "core/nt_assert.h"
#include "input/nt_input.h"
#include "material/nt_material.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_sprite_test_emit.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_fx_frame.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_button.h"
#include "ui/nt_ui_image.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_state.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

/* Non-degenerate per-state visuals; transition_speed 0 = instant (deterministic
 * for a 1-frame test). idle/hover opaque; pressed shrinks; disabled dims. */
static nt_ui_button_style_t s_btn_style = {
    .idle = {.bg = {.color = 0xFFFFFFFF}, .scale = 1.0F, .opacity = 1.0F},
    .hover = {.bg = {.color = 0xFFFFFFFF}, .scale = 1.05F, .opacity = 1.0F},
    .pressed = {.bg = {.color = 0xFFFFFFFF}, .scale = 0.95F, .opacity = 1.0F},
    .disabled = {.bg = {.color = 0xFFFFFFFF}, .scale = 1.0F, .opacity = 0.5F},
    .transition_speed = 0.0F,
    .slice9_scale = 1.0F,
};

static const nt_ui_label_style_t s_label_style = {
    .font_id = 0,
    .font_size = 14,
    .color = NT_RGBA8(255, 255, 255, 255),
};

static const nt_ui_image_style_t s_img_style = {
    .color_packed = 0xFFFFFFFF,
    .flip_bits = 0,
    .slice9_lrtb = {0, 0, 0, 0},
    .slice9_scale = 1.0F,
};

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
    s_btn_style.idle.bg.art = s_btn_style.hover.bg.art = s_btn_style.pressed.bg.art = s_btn_style.disabled.bg.art = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

/* Helpers mirror test_nt_ui_panel.c -- count the button's child render cmds. */
static const Clay_RenderCommand *find_first_image_cmd(const nt_ui_context_t *ctx) {
    for (int32_t i = 0; i < ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE) {
            return c;
        }
    }
    return NULL;
}

static const Clay_RenderCommand *find_first_text_cmd(const nt_ui_context_t *ctx) {
    for (int32_t i = 0; i < ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
            return c;
        }
    }
    return NULL;
}

static uint32_t count_cmd_of_type(const nt_ui_context_t *ctx, Clay_RenderCommandType type) {
    uint32_t n = 0;
    for (int32_t i = 0; i < ctx->frozen_cmds.length; ++i) {
        if (ctx->frozen_cmds.internalArray[i].commandType == type) {
            ++n;
        }
    }
    return n;
}

/* ---- Test 1: text-only button emits TEXT + background IMAGE ---- */
static void test_button_text_only_children(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, NULL, true);
        nt_ui_label(s_fx.ctx, NULL, "OK", &s_label_style);
        bool clicked = nt_ui_button_end(s_fx.ctx);
        TEST_ASSERT_FALSE(clicked); /* no input -> no click */
    }
    nt_ui_end(s_fx.ctx);

    TEST_ASSERT_NOT_NULL(find_first_image_cmd(s_fx.ctx)); /* button bg */
    TEST_ASSERT_NOT_NULL(find_first_text_cmd(s_fx.ctx));  /* label child */
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_IMAGE));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_TEXT));
}

/* ---- Test 1b: text-only button (no art, no color) emits NO background IMAGE ----
 *      An idle terminal with atlas.id == 0 = no art; skip the IMAGE emit
 *      (no assert fire). The label child still produces exactly one TEXT command. */
static void test_button_text_only_no_bg_image(void) {
    nt_ui_button_style_t no_art = s_btn_style;
    no_art.idle.bg = (nt_ui_bg_t){0}; /* no art, no color => text-only */

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("txtbtn"), &no_art, NULL, true);
        nt_ui_label(s_fx.ctx, NULL, "OK", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx); /* must NOT assert (old idle.atlas != 0 invariant removed) */

    /* No background art -> zero IMAGE commands; the label child still emits TEXT. */
    TEST_ASSERT_NULL(find_first_image_cmd(s_fx.ctx));
    TEST_ASSERT_EQUAL_UINT32(0U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_IMAGE));
    TEST_ASSERT_NOT_NULL(find_first_text_cmd(s_fx.ctx));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_TEXT));
}

/* One 40x20 button without content under `bg`, walked. */
static void bg_button_frame(nt_ui_bg_t bg, float radius) {
    nt_ui_button_style_t style = s_btn_style;
    style.idle.bg = bg;
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(20)}}, .cornerRadius = CLAY_CORNER_RADIUS(radius)};
    nt_pointer_t mouse = {.x = 700.0F, .y = 500.0F};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("bg_btn"), &style, &decl, true);
    (void)nt_ui_button_end(s_fx.ctx);
    nt_ui_end(s_fx.ctx);
    nt_ui_walk(s_fx.ctx);
}

/* ---- Without art the color fills the box: white is white, alpha 0 is nothing. ---- */
static void test_button_flat_background(void) {
    bg_button_frame((nt_ui_bg_t){.color = 0xFFFFFFFFU}, 0.0F);
    TEST_ASSERT_EQUAL_INT32(1, s_fx.ctx->frozen_cmds.length);
    const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[0];
    TEST_ASSERT_EQUAL_INT(CLAY_RENDER_COMMAND_TYPE_RECTANGLE, c->commandType);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFU, nt_ui_pack_clay(c->renderData.rectangle.backgroundColor));

    bg_button_frame((nt_ui_bg_t){.color = 0x00FFFFFFU}, 0.0F);
    TEST_ASSERT_EQUAL_INT32(0, s_fx.ctx->frozen_cmds.length);
}

/* ---- With art the color multiplies it; an unresolved art draws nothing, never a fill. ---- */
static void test_button_art_background(void) {
    const nt_atlas_region_ref_t art = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    bg_button_frame((nt_ui_bg_t){art, 0xFF2060A0U}, 8.0F); /* the radius shapes only a flat fill */
    TEST_ASSERT_EQUAL_INT32(1, s_fx.ctx->frozen_cmds.length);
    static const uint8_t want[4] = {0xA0, 0x60, 0x20, 0xFF};
    uint8_t got[4];
    nt_sprite_renderer_test_last_emit_color(0U, got);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, 4);

    nt_gfx_end_pass(); /* in the same pass a second draw would merge into the first and not count */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    bg_button_frame((nt_ui_bg_t){art, 0x00000000U}, 0.0F);
    TEST_ASSERT_EQUAL_UINT32(0U, nt_ui_get_last_walk_draw_calls(s_fx.ctx));

    bg_button_frame((nt_ui_bg_t){nt_atlas_ref(s_fx.atlas.handle, 0xDEADBEEFCAFEBABEULL), 0xFF2060A0U}, 0.0F);
    TEST_ASSERT_EQUAL_INT32(0, s_fx.ctx->frozen_cmds.length);
}

/* ---- Test 2: icon-only button emits IMAGE child (>=2 IMAGE, 0 TEXT) ---- */
static void test_button_icon_only_children(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, NULL, true);
        nt_ui_image(s_fx.ctx, NULL, (nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_WHITE_HASH}, &s_img_style, NULL);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);

    /* bg IMAGE + icon IMAGE = at least 2; no label -> 0 TEXT. */
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_IMAGE));
    TEST_ASSERT_EQUAL_UINT32(0U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_TEXT));
}

/* ---- Test 3: icon+text button emits both child command types ---- */
static void test_button_icon_and_text_children(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, NULL, true);
        nt_ui_image(s_fx.ctx, NULL, (nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_WHITE_HASH}, &s_img_style, NULL);
        nt_ui_label(s_fx.ctx, NULL, "Save", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);

    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_IMAGE));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1U, count_cmd_of_type(s_fx.ctx, CLAY_RENDER_COMMAND_TYPE_TEXT));
}

/* ---- Test 4: begin/end transform+opacity stack balanced (enabled path) ---- */
static void test_button_stack_balanced(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, NULL, true);
        nt_ui_label(s_fx.ctx, NULL, "Balance", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx); /* walk must complete with no transform/opacity underflow */

    TEST_ASSERT_NOT_NULL(find_first_image_cmd(s_fx.ctx));
}

/* ---- Test 5: DISABLED path is balanced (begin still pushes, end still pops) ---- */
static void test_button_disabled_path_balanced(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, NULL, false);
        nt_ui_label(s_fx.ctx, NULL, "Off", &s_label_style);
        bool clicked = nt_ui_button_end(s_fx.ctx);
        TEST_ASSERT_FALSE(clicked); /* disabled never clicks */
    }
    nt_ui_end(s_fx.ctx); /* completes -> stacks balanced even on disabled branch */

    TEST_ASSERT_NOT_NULL(find_first_image_cmd(s_fx.ctx));
}

/* Unity float macros are excluded in this build (UNITY_EXCLUDE_FLOAT). */
static bool float_eq_eps(float a, float b, float eps) { return fabsf(a - b) <= eps; }

/* Primary pointer at (x,y) with the LEFT button edges set. */
/* ---- Pressed visual un-presses when the held pointer drags OFF the widget, and re-presses
 *      when it returns. Click/capture semantics are untouched (no click off-widget). The bg
 *      IMAGE width tracks the active scale: idle/hover 1.0, pressed 0.95. ---- */
#define PB_X 120.0F
#define PB_Y 90.0F
#define PB_W 160.0F
#define PB_H 48.0F
#define PB_CX (PB_X + (PB_W * 0.5F))
#define PB_CY (PB_Y + (PB_H * 0.5F))

/* One button frame at a fixed floating position; returns the clicked edge. The eased bg scale
 * (style->idle.scale 1.0 vs pressed 0.95, transition_speed 0 = instant) is read out of the bg
 * IMAGE command's engine element_data for the visual-state assertions. */
static float s_pb_last_scale;
static bool press_btn_frame(const nt_pointer_t *p) {
    static const Clay_ElementDeclaration btn_decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(PB_W), CLAY_SIZING_FIXED(PB_H)}}};
    bool clicked = false;
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = p, .pointer_count = 1));
    CLAY({.id = CLAY_ID("pbroot"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = PB_X, .y = PB_Y}}}) {
        (void)nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("pbtn"), &s_btn_style, &btn_decl, true);
        clicked = nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
    s_pb_last_scale = 0.0F;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE && c->id == nt_ui_id("pbtn")) {
            const nt_ui_element_data_t *d = (const nt_ui_element_data_t *)c->userData;
            s_pb_last_scale = (d != NULL) ? d->transform.scale_x : 0.0F;
            break;
        }
    }
    return clicked;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_button_pressed_visual_unpresses_off_widget(void) {
    const float far_x = PB_X + PB_W + 200.0F;
    const float far_y = PB_Y + PB_H + 200.0F;

    /* Frame 1: warm (declare + step so bbox is baked AND it registers for arbitration). */
    nt_pointer_t f1 = ui_fx_pointer(PB_CX, PB_CY, false, false, false);
    (void)press_btn_frame(&f1);

    /* Frame 2: press inside -> pressed visual (scale 0.95). */
    nt_pointer_t f2 = ui_fx_pointer(PB_CX, PB_CY, true, true, false);
    (void)press_btn_frame(&f2);
    TEST_ASSERT_TRUE(float_eq_eps(s_pb_last_scale, 0.95F, 0.001F)); /* pressed cell active */

    /* Frame 3: drag OFF, still held. Capture holds but the VISUAL un-presses (idle scale 1.0). */
    nt_pointer_t f3 = ui_fx_pointer(far_x, far_y, true, false, false);
    const bool clicked_off = press_btn_frame(&f3);
    TEST_ASSERT_FALSE(clicked_off);
    TEST_ASSERT_TRUE(float_eq_eps(s_pb_last_scale, 1.0F, 0.001F)); /* un-pressed -> idle scale */

    /* Frame 4: drag BACK over the widget, still held -> re-presses (scale 0.95 again). */
    nt_pointer_t f4 = ui_fx_pointer(PB_CX, PB_CY, true, false, false);
    (void)press_btn_frame(&f4);
    TEST_ASSERT_TRUE(float_eq_eps(s_pb_last_scale, 0.95F, 0.001F));

    /* Frame 5: release OUTSIDE -> no click (capture cancels). */
    nt_pointer_t f5 = ui_fx_pointer(far_x, far_y, false, false, true);
    const bool clicked_out = press_btn_frame(&f5);
    TEST_ASSERT_FALSE(clicked_out);
}

/* ---- Test 6: begin + centered label + end (was leaf sugar -- now inline) ---- */
static void test_button_begin_label_end_inline(void) {
    nt_pointer_t mouse = {0};
    bool clicked = true;
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, NULL, true);
        nt_ui_label(s_fx.ctx, NULL, "Go", &s_label_style);
        clicked = nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);

    TEST_ASSERT_FALSE(clicked); /* no press this frame */
    TEST_ASSERT_NOT_NULL(find_first_image_cmd(s_fx.ctx));
    TEST_ASSERT_NOT_NULL(find_first_text_cmd(s_fx.ctx));
}

static void test_button_label_walks_in_3d_ctx(void) {
    s_fx.ctx->use_raycast_input = true;
    nt_ui_set_font(s_fx.ctx, 0U, ui_walker_fixture_make_real_font(&s_fx));

    static const float identity_vp[16] = {
        1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F,
    };
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1, .view_proj = identity_vp));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn_3d"), &s_btn_style, NULL, true);
        nt_ui_label(s_fx.ctx, NT_UI_DATA_LAYER(2U), "Go", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);

    nt_gfx_fake_draw_trace_reset(true);
    nt_ui_walk(s_fx.ctx);
    ui_walker_fixture_end_frame(&s_fx);

    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1U, ui_walker_fx_draw_count(nt_material_get_info(s_fx.text_material)->program));
}

/* ---- Test: slice9_scale propagates from style to the IMAGE payload. ---- */
static void test_button_slice9_scale_propagates_to_payload(void) {
    nt_ui_button_style_t styled = s_btn_style;
    styled.slice9_scale = 2.5F;

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn_s9"), &styled, NULL, true);
        nt_ui_label(s_fx.ctx, NULL, "x", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);

    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)c->renderData.image.imageData;
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_TRUE(p->slice9_scale == 2.5F); /* NOLINT(cert-flp30-c) exact literal */
}

/* ---- Death tests (NT_ASSERT_FULL only) ---- */
#if NT_ASSERT_MODE == NT_ASSERT_FULL

/* ---- Test: button_begin asserts on non-positive / non-finite slice9_scale. ---- */
static void test_button_slice9_scale_asserts_negative(void) {
    nt_ui_button_style_t bad = s_btn_style;
    nt_pointer_t mouse = {0};

    bad.slice9_scale = -1.0F;
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &bad, NULL, true)); }
    nt_ui_end(s_fx.ctx);

    bad.slice9_scale = 0.0F;
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &bad, NULL, true)); }
    nt_ui_end(s_fx.ctx);

    bad.slice9_scale = NAN;
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &bad, NULL, true)); }
    nt_ui_end(s_fx.ctx);
}

/* Per-state visual fields must be finite + in range. */
static void try_bad_state(nt_ui_button_style_t *bad) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), bad, NULL, true)); }
    nt_ui_end(s_fx.ctx);
}

static void test_button_asserts_bad_state_values(void) {
    nt_ui_button_style_t bad = s_btn_style;
    bad.idle.scale = 0.0F;
    try_bad_state(&bad);
    bad = s_btn_style;
    bad.hover.scale = -1.0F;
    try_bad_state(&bad);
    bad = s_btn_style;
    bad.pressed.opacity = 1.5F;
    try_bad_state(&bad);
    bad = s_btn_style;
    bad.disabled.opacity = NAN;
    try_bad_state(&bad);
    bad = s_btn_style;
    bad.idle.offset_x = NAN;
    try_bad_state(&bad);
    bad = s_btn_style;
    bad.transition_speed = -1.0F;
    try_bad_state(&bad);
    bad = s_btn_style;
    bad.transition_speed = NAN;
    try_bad_state(&bad);
}

/* ---- Test 7: button_begin with id 0 (no-widget sentinel) asserts ---- */
static void test_button_id_zero_asserts(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, 0U, &s_btn_style, NULL, true)); }
    nt_ui_end(s_fx.ctx);
}

/* ---- Test: decl override contract -- each of the 4 caller-clean fields asserts ----
 *      Sub-cases: non-zero id, non-NULL imageData, non-zero bg alpha, non-NULL userData.
 *      Each fails the override contract assertion. */
static void test_button_decl_asserts_caller_clean(void) {
    nt_pointer_t mouse = {0};

    /* Sub 1: decl->id.id != 0 */
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        Clay_ElementDeclaration bad_id = {.id = (Clay_ElementId){.id = 0x1234U}};
        NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, &bad_id, true));
    }
    nt_ui_end(s_fx.ctx);

    /* Sub 2: decl->image.imageData != NULL */
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        int dummy = 0;
        Clay_ElementDeclaration bad_img = {.image = {.imageData = &dummy}};
        NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, &bad_img, true));
    }
    nt_ui_end(s_fx.ctx);

    /* Sub 3: decl->backgroundColor.a != 0 */
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        Clay_ElementDeclaration bad_bg = {.backgroundColor = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 255.0F}};
        NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, &bad_bg, true));
    }
    nt_ui_end(s_fx.ctx);

    /* Sub 4: decl->userData != NULL */
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        int dummy = 0;
        Clay_ElementDeclaration bad_user = {.userData = &dummy};
        NT_TEST_EXPECT_ASSERT(nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, &bad_user, true));
    }
    nt_ui_end(s_fx.ctx);
}

#endif /* NT_ASSERT_MODE == NT_ASSERT_FULL */

/* decl.layout.sizing FIXED(320,180) drives the hit-test bbox; frame 1 declares
 * so Clay caches it, frame 2 verifies hover via pure query_interaction. */
static void test_button_decl_fixed_size_hit_test(void) {
    static const Clay_ElementDeclaration fixed_decl = {
        .layout =
            {
                .sizing = {CLAY_SIZING_FIXED(320), CLAY_SIZING_FIXED(180)},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            },
    };

    /* Frame 1: declare so Clay caches the bbox for frame 2's hit-test. */
    nt_pointer_t f1 = {.x = 0.0F, .y = 0.0F, .active = true};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &f1, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("fxbtn"), &s_btn_style, &fixed_decl, true);
        nt_ui_label(s_fx.ctx, NULL, "Hit", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);

    /* Frame 2: pointer INSIDE the 320x180 bbox -- hovered. */
    nt_pointer_t f2 = {.x = 200.0F, .y = 100.0F, .active = true};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &f2, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("fxbtn"), &s_btn_style, &fixed_decl, true);
        nt_ui_label(s_fx.ctx, NULL, "Hit", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_interaction_t inside = nt_ui_query_interaction(s_fx.ctx, nt_ui_id("fxbtn"));
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(inside.hovered, "decl.layout.sizing FIXED(320,180) -- point (200,100) inside bbox must hover");

    /* Frame 3: pointer OUTSIDE the bbox -- not hovered. */
    nt_pointer_t f3 = {.x = 400.0F, .y = 100.0F, .active = true};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &f3, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("fxbtn"), &s_btn_style, &fixed_decl, true);
        nt_ui_label(s_fx.ctx, NULL, "Hit", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_interaction_t outside = nt_ui_query_interaction(s_fx.ctx, nt_ui_id("fxbtn"));
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_FALSE_MESSAGE(outside.hovered, "decl.layout.sizing FIXED(320,180) -- point (400,100) outside bbox must NOT hover");
}

/* nt_ui_begin clears pending_button.active so a dev session that asserted
 * mid-button (field left true) recovers on the next frame. */
static void test_button_recovers_after_simulated_mid_button_state(void) {
    /* Wedge the field manually to mimic post-assert leftover state. */
    s_fx.ctx->pending_button.active = true;

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    /* The reset must run unconditionally in nt_ui_begin. */
    TEST_ASSERT_FALSE_MESSAGE(s_fx.ctx->pending_button.active, "nt_ui_begin must clear pending_button.active so a previously-wedged dev session recovers");

    /* And a normal begin/end must not assert. */
    CLAY({.id = CLAY_ID("root")}) {
        nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("btn"), &s_btn_style, NULL, true);
        nt_ui_label(s_fx.ctx, NULL, "OK", &s_label_style);
        (void)nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
}

static bool float_near(float a, float b) { return fabsf(a - b) <= 0.001F; }

/* ---- nt_ui_button_begin returns its one step; end still returns clicked. ---- */
#define CFG_X 120.0F
#define CFG_Y 90.0F
#define CFG_W 160.0F
#define CFG_H 48.0F
#define CFG_CX (CFG_X + (CFG_W * 0.5F))
#define CFG_CY (CFG_Y + (CFG_H * 0.5F))

static nt_ui_interaction_t hold_btn_frame(const nt_pointer_t *p, float dt, bool enabled, bool *clicked) {
    static const Clay_ElementDeclaration btn_decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(CFG_W), CLAY_SIZING_FIXED(CFG_H)}}};
    nt_ui_interaction_t e = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .dt = dt, .pointers = p, .pointer_count = 1));
    CLAY({.id = CLAY_ID("cfgroot"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = CFG_X, .y = CFG_Y}}}) {
        e = nt_ui_button_begin(s_fx.ctx, NULL, nt_ui_id("cfgbtn"), &s_btn_style, &btn_decl, enabled);
        *clicked = nt_ui_button_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
    return e;
}

static void test_button_begin_returns_interaction(void) {
    bool clicked = false;
    nt_pointer_t idle = ui_fx_pointer(CFG_CX, CFG_CY, false, false, false);
    (void)hold_btn_frame(&idle, 0.0F, true, &clicked);
    nt_pointer_t press = ui_fx_pointer(CFG_CX, CFG_CY, true, true, false);
    TEST_ASSERT_TRUE(hold_btn_frame(&press, 0.0F, true, &clicked).pressed_now);

    nt_pointer_t hold = ui_fx_pointer(CFG_CX, CFG_CY, true, false, false);
    TEST_ASSERT_TRUE(float_near(hold_btn_frame(&hold, 0.25F, true, &clicked).hold_secs, 0.25F));

    nt_pointer_t rel = ui_fx_pointer(CFG_CX, CFG_CY, false, false, true);
    const nt_ui_interaction_t e = hold_btn_frame(&rel, 0.0F, true, &clicked);
    TEST_ASSERT_TRUE(e.clicked);
    TEST_ASSERT_TRUE(clicked);
}

/* ---- a disabled frame returns zero and drops the hold; only a new press restarts it ---- */
static void test_button_disabled_frame_ends_hold(void) {
    bool clicked = false;
    nt_pointer_t idle = ui_fx_pointer(CFG_CX, CFG_CY, false, false, false);
    (void)hold_btn_frame(&idle, 0.0F, true, &clicked);
    nt_pointer_t press = ui_fx_pointer(CFG_CX, CFG_CY, true, true, false);
    (void)hold_btn_frame(&press, 0.0F, true, &clicked);
    nt_pointer_t hold = ui_fx_pointer(CFG_CX, CFG_CY, true, false, false);
    TEST_ASSERT_TRUE(hold_btn_frame(&hold, 0.25F, true, &clicked).pressed);

    const nt_ui_interaction_t off = hold_btn_frame(&hold, 0.25F, false, &clicked);
    TEST_ASSERT_FALSE(off.pressed);
    TEST_ASSERT_TRUE(float_near(off.hold_secs, 0.0F));

    const nt_ui_interaction_t on = hold_btn_frame(&hold, 0.25F, true, &clicked);
    TEST_ASSERT_FALSE(on.pressed);
    TEST_ASSERT_TRUE(float_near(on.hold_secs, 0.0F));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_button_text_only_children);
    RUN_TEST(test_button_text_only_no_bg_image);
    RUN_TEST(test_button_icon_only_children);
    RUN_TEST(test_button_icon_and_text_children);
    RUN_TEST(test_button_stack_balanced);
    RUN_TEST(test_button_disabled_path_balanced);
    RUN_TEST(test_button_begin_label_end_inline);
    RUN_TEST(test_button_label_walks_in_3d_ctx);
    RUN_TEST(test_button_slice9_scale_propagates_to_payload);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_button_id_zero_asserts);
    RUN_TEST(test_button_decl_asserts_caller_clean);
    RUN_TEST(test_button_slice9_scale_asserts_negative);
    RUN_TEST(test_button_asserts_bad_state_values);
#endif
    RUN_TEST(test_button_decl_fixed_size_hit_test);
    RUN_TEST(test_button_recovers_after_simulated_mid_button_state);
    RUN_TEST(test_button_pressed_visual_unpresses_off_widget);
    RUN_TEST(test_button_begin_returns_interaction);
    RUN_TEST(test_button_disabled_frame_ends_hold);
    RUN_TEST(test_button_flat_background);
    RUN_TEST(test_button_art_background);
    return UNITY_END();
}
