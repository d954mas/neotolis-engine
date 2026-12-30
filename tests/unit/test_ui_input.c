/* Text-field widget tests (nt_ui_input_text core).
 *
 * Covers the codepoint-aware contract: insert/backspace/arrow over Cyrillic "Аб"
 * (multi-byte UTF-8) moves by CODEPOINT not byte; buffer_size clamp never writes
 * OOB nor splits a multi-byte sequence; the allow-predicate drops filtered chars;
 * click hit-test lands on a codepoint boundary; Tab/Esc arbitrate focus across two
 * fields; the generic dblclick/longpress primitive reports edges.
 *
 * Determinism: a stub font with a glyph-free FONT payload returns tofu advance =
 * size/2 per codepoint, so caret math is exact. Typed chars and physical keys are
 * fed as input events and published by the poll. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "clipboard/nt_clipboard.h"
#include "core/nt_assert.h"
#include "input/nt_input.h"
#include "input/nt_input_feed.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_input_test_frame.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_fx_frame.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_input.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_modal.h"
#include "ui/nt_ui_popup.h"
#include "ui/nt_ui_scroll.h"
#include "ui/nt_ui_slider.h"
#include "ui/nt_ui_state.h"
#include "unity.h"
#include "utf8/nt_utf8.h"
#include "window/nt_window.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

static nt_ui_input_style_t s_style;
static nt_ui_input_props_t s_props; /* per-field behaviour; tests set allow/password/keyboard here */
static bool s_list_x_row;           /* field_in_scroll_frame declares an x-draggable row (a horizontal slider) under the field */

/* From device events to widgets: a release and a new press that arrive between two frames reach the
 * UI as two frames, the click of the first widget and then the press of the second. */
static nt_ui_interaction_t s_e2e_a;
static nt_ui_interaction_t s_e2e_b;
static void e2e_frame(void) {
    ui_fx_frame_begin_ex(s_fx.ctx, 1.0F / 60.0F, g_nt_input.pointers, NT_INPUT_MAX_POINTERS, g_nt_input.primary);
    CLAY({.id = CLAY_ID("e2e_root"), .layout = {.sizing = {CLAY_SIZING_FIXED(400), CLAY_SIZING_FIXED(100)}}}) {
        CLAY({.id = CLAY_ID("e2e_a"), .layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(100)}}}) { s_e2e_a = nt_ui_step(s_fx.ctx, CLAY_ID("e2e_a").id, NULL); }
        CLAY({.id = CLAY_ID("e2e_b"), .layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(100)}}}) { s_e2e_b = nt_ui_step(s_fx.ctx, CLAY_ID("e2e_b").id, NULL); }
    }
    nt_ui_end(s_fx.ctx);
}
static void test_release_and_press_between_frames_reach_widgets_in_order(void) {
    nt_input_init();
    nt_input_feed(nt_test_mouse(50.0F, 50.0F, 0));
    e2e_frame();
    e2e_frame();
    nt_input_feed(nt_test_mouse(50.0F, 50.0F, 1));
    e2e_frame();
    TEST_ASSERT_TRUE(s_e2e_a.pressed_now);

    nt_input_feed(nt_test_mouse(50.0F, 50.0F, 0));
    nt_input_feed(nt_test_mouse(120.0F, 50.0F, 0));
    nt_input_feed(nt_test_mouse(150.0F, 50.0F, 1));
    e2e_frame();
    TEST_ASSERT_TRUE(s_e2e_a.clicked); /* released where it happened, over A */
    TEST_ASSERT_FALSE(s_e2e_b.pressed);
    e2e_frame();
    TEST_ASSERT_TRUE(s_e2e_b.pressed_now);
    TEST_ASSERT_FALSE(s_e2e_a.pressed);
}

/* A scene press followed by a move over a button before the frame: the press lands where it happened, so the
 * gesture is the game's and the button never sees it. */
static void test_scene_press_moved_onto_a_button_stays_the_games(void) {
    nt_input_init();
    nt_input_feed(nt_test_mouse(250.0F, 50.0F, 0));
    e2e_frame();
    e2e_frame();
    nt_input_feed(nt_test_mouse(250.0F, 50.0F, 1));
    nt_input_feed(nt_test_mouse(150.0F, 50.0F, 1));
    e2e_frame();
    TEST_ASSERT_FALSE_MESSAGE(s_e2e_b.pressed_now || s_e2e_b.pressed, "the press happened on the scene");
    TEST_ASSERT_FALSE(nt_ui_wants_pointer(s_fx.ctx, 0U));
    e2e_frame();
    TEST_ASSERT_FALSE(s_e2e_b.pressed || s_e2e_b.hovered);
    TEST_ASSERT_FALSE(nt_ui_wants_pointer(s_fx.ctx, 0U));
    nt_input_feed(nt_test_mouse(150.0F, 50.0F, 0));
    e2e_frame();
    TEST_ASSERT_FALSE(s_e2e_b.clicked || s_e2e_b.released_now);
}

/* A platform cancel through nt_input ends the press: the widget reads it no longer pressed, no release and no click. */
static void test_cancel_through_nt_input_clicks_nothing(void) {
    nt_input_init();
    nt_input_feed(nt_test_mouse(50.0F, 50.0F, 0));
    e2e_frame();
    e2e_frame();
    nt_input_feed(nt_test_mouse(50.0F, 50.0F, 1));
    e2e_frame();
    TEST_ASSERT_TRUE(s_e2e_a.pressed_now);
    nt_input_feed(nt_test_mouse_cancel());
    e2e_frame();
    TEST_ASSERT_FALSE_MESSAGE(s_e2e_a.pressed || s_e2e_a.released_now, "a cancel is no release");
    TEST_ASSERT_FALSE(s_e2e_a.clicked);
    e2e_frame();
    TEST_ASSERT_FALSE(s_e2e_a.pressed || s_e2e_a.clicked);
}

/* The fake clipboard exposes a test-only availability toggle (no fake header; declared here). */
extern void nt_clipboard_fake_set_available(bool available);

/* Field pinned at a fixed absolute position; non-origin so an axis swap is visible. */
#define IN_X 100.0F
#define IN_Y 80.0F
#define IN_W 240.0F
#define IN_H 28.0F
#define FONT_SIZE 20.0F /* tofu advance = size/2 = 10px per codepoint */
#define GLYPH_W (FONT_SIZE * 0.5F)
#define PAD_X 6.0F

/* Cyrillic "Аб": U+0410 (D0 90) + U+0431 (D0 B1) = 4 bytes. */
#define CP_A 0x0410U
#define CP_B 0x0431U

static const Clay_ElementDeclaration s_field_decl = {
    .layout = {.sizing = {CLAY_SIZING_FIXED(IN_W), CLAY_SIZING_FIXED(IN_H)}},
};

static void init_style(void) {
    s_style = nt_ui_input_style_defaults();
    s_style.text.font_id = 0;
    s_style.text.font_size = FONT_SIZE;
    s_style.text.letter_tracking = 0;
    s_style.placeholder.font_id = 0;
    s_style.placeholder.font_size = FONT_SIZE;
    s_style.pad_x = PAD_X;
    s_style.caret_blink_rate = 0.0F;     /* always-on caret -> deterministic render */
    memset(&s_props, 0, sizeof s_props); /* zero-init = plain text field (no filter/mask, default keyboard) */
}

void setUp(void) {
    nt_test_assert_install();
    nt_input_init(); /* clean input state per test */
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
    ui_walker_fixture_fill_stub_font(&s_fx); /* tofu advance = size/2 */
    init_style();
    s_list_x_row = false;
}

void tearDown(void) {
    nt_clipboard_fake_set_available(true); /* a test may flip this false; restore unconditionally so a mid-test assert-fail can't cascade */
    ui_walker_fixture_shutdown(&s_fx);
    nt_input_shutdown();
}

static const nt_pointer_t IDLE_PTR = {.x = 0.0F, .y = 0.0F, .active = true};

/* First IMAGE render command in the frozen list (the field's bg sprite, when bg.art is set). */
static const Clay_RenderCommand *find_first_image_cmd(const nt_ui_context_t *ctx) {
    for (int32_t i = 0; i < ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE) {
            return c;
        }
    }
    return NULL;
}

/* The field-root RECTANGLE render command (the full-field-width flat bg rect), or NULL. The caret and
 * selection rects are narrow floats; the field bg is the one whose width matches IN_W. */
static const Clay_RenderCommand *find_field_bg_rect(const nt_ui_context_t *ctx) {
    for (int32_t i = 0; i < ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && c->boundingBox.width >= IN_W - 1.0F) {
            return c;
        }
    }
    return NULL;
}

/* One frame with a single field at the top of a 300x200 list with 1000-tall content. */
static void field_in_scroll_frame(const nt_pointer_t *p, uint32_t id, char *buf, size_t cap) {
    const nt_ui_scroll_style_t list = nt_ui_scroll_style_defaults();
    ui_fx_frame_begin(s_fx.ctx, p);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        nt_ui_scroll_begin(s_fx.ctx, NULL, CLAY_ID("list").id, &list, &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(200)}}});
        CLAY({.id = CLAY_ID("list_content"), .layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(1000)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id, buf, cap, &s_props, &s_style, &s_field_decl, true, NULL);
            if (s_list_x_row) {
                CLAY({.id = CLAY_ID("x_row"), .layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(60)}}}) {
                    (void)nt_ui_step(s_fx.ctx, CLAY_ID("x_row").id, &(nt_ui_step_desc_t){.drag_axes = NT_UI_DRAG_X});
                }
            }
        }
        nt_ui_scroll_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
}

/* Inside a list a tap focuses the field on its release; a press still waiting for the list does not. */
static void test_input_in_scroll_focuses_on_tap_release(void) {
    char buf[32] = "hello";
    const uint32_t id = 0x1F00D01U;
    const float x = IN_X + 50.0F;
    const float y = IN_Y + (IN_H * 0.5F);
    nt_pointer_t p = ui_fx_pointer(x, y, false, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(x, y, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
    p = ui_fx_pointer(x, y, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
}

/* A list with two fields and a slider, fed from g_nt_input (one nt_input_poll per frame). */
static float s_cancel_value = 0.25F;
static void cancel_list_frame(char *buf_a, char *buf_b, size_t cap) {
    const nt_ui_scroll_style_t list = nt_ui_scroll_style_defaults();
    nt_ui_slider_style_t sl = nt_ui_slider_style_defaults();
    const nt_atlas_region_ref_t art = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    for (int i = 0; i < 4; ++i) {
        sl.states[i].track = art;
        sl.states[i].fill = art;
        sl.states[i].thumb = art;
    }
    sl.track_w = 200.0F;
    sl.track_h = 20.0F;
    sl.thumb_w = 20.0F;
    sl.thumb_h = 20.0F;
    ui_fx_frame_begin_ex(s_fx.ctx, UI_FX_DT, g_nt_input.pointers, NT_INPUT_MAX_POINTERS, g_nt_input.primary);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        nt_ui_scroll_begin(s_fx.ctx, NULL, CLAY_ID("list").id, &list, &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(200)}}});
        CLAY({.id = CLAY_ID("list_content"), .layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(1000)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, 0x1F00DA1U, buf_a, cap, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, 0x1F00DB2U, buf_b, cap, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_slider_float(s_fx.ctx, NULL, 0, nt_ui_id("cancel_sl"), NULL, &s_cancel_value, 0.0F, 1.0F, 0.0F, &sl,
                                     &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(20)}}}, true);
        }
        nt_ui_scroll_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
}

/* In a list, a touch whose down and cancel reach one nt_input_poll changes nothing: the focus stays on the field
 * that had it and the slider keeps its value. */
static void test_input_in_scroll_cancel_in_one_poll_keeps_focus_and_value(void) {
    char buf_a[32] = "a";
    char buf_b[32] = "b";
    const float x = IN_X + 50.0F;
    const float y_a = IN_Y + (IN_H * 0.5F);
    const float y_b = IN_Y + IN_H + (IN_H * 0.5F);
    const float y_sl = IN_Y + (2.0F * IN_H) + 10.0F;
    nt_input_init();
    s_cancel_value = 0.25F;
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    nt_input_feed(nt_test_contact_down(7U, x, y_a, 1.0F, NT_POINTER_TOUCH, 1U));
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    nt_input_feed(nt_test_contact_up(7U));
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, 0x1F00DA1U), "a tap focuses field A");

    nt_input_feed(nt_test_contact_down(9U, IN_X + 180.0F, y_sl, 1.0F, NT_POINTER_TOUCH, 1U));
    nt_input_feed(nt_test_contact_cancel(9U));
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    TEST_ASSERT_TRUE_MESSAGE(s_cancel_value == 0.25F, "a cancelled tap on the track keeps the slider value");
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, 0x1F00DA1U), "a cancelled tap on the slider keeps field A focused");

    nt_input_feed(nt_test_contact_down(8U, x, y_b, 1.0F, NT_POINTER_TOUCH, 1U));
    nt_input_feed(nt_test_contact_cancel(8U));
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    cancel_list_frame(buf_a, buf_b, sizeof buf_a);
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, 0x1F00DB2U), "a cancelled tap does not focus field B");
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, 0x1F00DA1U), "a cancelled tap keeps field A focused");
}

/* Esc while a focused field's press is held inside a list: the release does not refocus it. */
static void test_input_in_scroll_esc_during_press_stays_unfocused(void) {
    char buf[32] = "hello";
    const uint32_t id = 0x1F00D03U;
    const float x = IN_X + 50.0F;
    const float y = IN_Y + (IN_H * 0.5F);
    nt_pointer_t p = ui_fx_pointer(x, y, false, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(x, y, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(x, y, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
    p = ui_fx_pointer(x, y, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, true));
    p = ui_fx_pointer(x, y, true, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, false));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
    p = ui_fx_pointer(x, y, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
}

/* A list drag that starts on an unfocused field scrolls and leaves the field unfocused. */
static void test_input_in_scroll_drag_never_focuses(void) {
    char buf[32] = "hello";
    const uint32_t id = 0x1F00D02U;
    const float x = IN_X + 50.0F;
    const float y = IN_Y + (IN_H * 0.5F);
    nt_pointer_t p = ui_fx_pointer(x, y, false, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(x, y, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(x, y - 40.0F, true, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_EQUAL_UINT32(CLAY_ID("list").id, nt_ui_test_capture_active_id(s_fx.ctx, 0U));
    p = ui_fx_pointer(x, y, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
}

/* One frame with a single field. Feeds the given pointer; returns the change flag. */
static bool field_frame(const nt_pointer_t *p, uint32_t id, char *buf, size_t cap, bool enabled, bool *submitted) {
    bool changed = false;
    ui_fx_frame_begin(s_fx.ctx, p);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        changed = nt_ui_input_text(s_fx.ctx, NULL, 0, id, buf, cap, &s_props, &s_style, &s_field_decl, enabled, submitted);
    }
    nt_ui_end(s_fx.ctx);
    return changed;
}

/* Warm up so Clay caches the field bbox for next frame's hit-test, and the field is focused. */
static void warmup_focus(uint32_t id, char *buf, size_t cap) {
    (void)field_frame(&IDLE_PTR, id, buf, cap, true, NULL);
    /* Press inside the field to focus it (caret lands via hit-test on the warmed bbox). */
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, cap, true, NULL);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), false, false, true);
    (void)field_frame(&rel, id, buf, cap, true, NULL);
}

/* Press a physical key exactly one frame, with the field focused + idle pointer. */
static bool key_frame(uint32_t id, char *buf, size_t cap, nt_key_t key) {
    nt_input_feed(nt_test_key(key, true)); /* fresh press edge this frame */
    const bool changed = field_frame(&IDLE_PTR, id, buf, cap, true, NULL);
    nt_input_feed(nt_test_key(key, false)); /* release so the next press is a fresh edge */
    return changed;
}

/* One frame with two stacked fields (A on top, B below). Both buffers are char[32]. Feeds the pointer. */
static void two_field_frame(const nt_pointer_t *p, uint32_t id_a, char *a, uint32_t id_b, char *b) {
    ui_fx_frame_begin(s_fx.ctx, p);
    CLAY({.id = CLAY_ID("root2"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col2"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_a, a, 32U, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_b, b, 32U, &s_props, &s_style, &s_field_decl, true, NULL);
        }
    }
    nt_ui_end(s_fx.ctx);
}

/* One frame with three stacked fields (A, B, C), each independently enabled. All buffers are char[32]. */
static void three_field_frame(const nt_pointer_t *p, uint32_t ia, char *a, bool a_enabled, uint32_t ib, char *b, bool b_enabled, uint32_t ic, char *c, bool c_enabled) {
    ui_fx_frame_begin(s_fx.ctx, p);
    CLAY({.id = CLAY_ID("root3"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col3"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, ia, a, 32U, &s_props, &s_style, &s_field_decl, a_enabled, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, ib, b, 32U, &s_props, &s_style, &s_field_decl, b_enabled, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, ic, c, 32U, &s_props, &s_style, &s_field_decl, c_enabled, NULL);
        }
    }
    nt_ui_end(s_fx.ctx);
}

/* One frame with a single GROW-width field inside a fixed-width parent: the field has a real rendered
 * width but its decl carries NO width, exercising the responsive-width (bbox-fallback) scroll path. */
static void grow_field_frame(const nt_pointer_t *p, uint32_t id, char *buf, size_t cap) {
    ui_fx_frame_begin(s_fx.ctx, p);
    CLAY({.id = CLAY_ID("rootG"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}, .layout = {.sizing = {CLAY_SIZING_FIXED(IN_W), CLAY_SIZING_FIXED(IN_H)}}}) {
        const Clay_ElementDeclaration grow_decl = {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(IN_H)}}};
        (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id, buf, cap, &s_props, &s_style, &grow_decl, true, NULL);
    }
    nt_ui_end(s_fx.ctx);
}

/* ---- Test 1: insert two Cyrillic codepoints char-by-char; 4 bytes + NUL, caret at 4. ---- */
static void test_insert_cyrillic_codepoints(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    nt_input_feed(nt_test_char(CP_A));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_UINT(2U, (unsigned)strlen(buf)); /* 'А' = 2 bytes */

    nt_input_feed(nt_test_char(CP_B));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_UINT(4U, (unsigned)strlen(buf)); /* + 'б' = 4 bytes */

    /* Exact bytes: D0 90 D0 B1. */
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[0]);
    TEST_ASSERT_EQUAL_UINT8(0x90U, (uint8_t)buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[2]);
    TEST_ASSERT_EQUAL_UINT8(0xB1U, (uint8_t)buf[3]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[4]);
}

/* ---- Test 2: Backspace deletes ONE codepoint (2 bytes), not one byte; buffer stays valid. ---- */
static void test_backspace_one_codepoint(void) {
    char buf[32];
    strcpy(buf, "\xD0\x90\xD0\xB1"); /* "Аб" */
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    /* Caret is at the click position (start); jump to end first. */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_END);

    (void)key_frame(id, buf, sizeof buf, NT_KEY_BACKSPACE);
    TEST_ASSERT_EQUAL_UINT(2U, (unsigned)strlen(buf)); /* removed 'б' (2 bytes) */
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[0]);
    TEST_ASSERT_EQUAL_UINT8(0x90U, (uint8_t)buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[2]);

    (void)key_frame(id, buf, sizeof buf, NT_KEY_BACKSPACE);
    TEST_ASSERT_EQUAL_UINT(0U, (unsigned)strlen(buf)); /* removed 'А' */
}

/* ---- Test 3: ArrowLeft moves back one codepoint (2 bytes for Cyrillic); insert lands mid-buffer. ---- */
static void test_arrow_left_codepoint(void) {
    char buf[32];
    strcpy(buf, "\xD0\x90\xD0\xB1"); /* "Аб" */
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    (void)key_frame(id, buf, sizeof buf, NT_KEY_END);        /* caret = 4 */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_ARROW_LEFT); /* caret = 2 (one codepoint) */

    /* Insert 'X' at caret 2 -> between 'А' and 'б'. */
    nt_input_feed(nt_test_char((uint32_t)'X'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_UINT(5U, (unsigned)strlen(buf));
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[0]); /* А */
    TEST_ASSERT_EQUAL_UINT8(0x90U, (uint8_t)buf[1]);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)'X', (uint8_t)buf[2]);
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[3]); /* б */
    TEST_ASSERT_EQUAL_UINT8(0xB1U, (uint8_t)buf[4]);
}

/* ---- Test 4: a multi-byte codepoint that does not fit is dropped WHOLE; NUL preserved, no OOB. ---- */
static void test_clamp_no_split_no_oob(void) {
    /* cap 5 -> room for 4 bytes + NUL. "Аб" fills it exactly; a 3rd Cyrillic must be dropped. */
    char buf[5] = {0};
    char guard = (char)0x7E; /* canary byte just past the buffer */
    (void)guard;
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    nt_input_feed(nt_test_char(CP_A));
    nt_input_feed(nt_test_char(CP_B));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_UINT(4U, (unsigned)strlen(buf));
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[4]); /* NUL intact at the last slot */

    /* A third 2-byte codepoint would need bytes 4..5 -> overflow. Must be dropped whole. */
    nt_input_feed(nt_test_char(CP_A));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_UINT(4U, (unsigned)strlen(buf)); /* unchanged */
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[4]);   /* still NUL, no split byte written */
}

/* ---- Test 5: numeric predicate drops 'A', keeps '5'. ---- */
static void test_numeric_predicate(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    s_props.allow = nt_ui_filter_numeric;
    warmup_focus(id, buf, sizeof buf);

    nt_input_feed(nt_test_char((uint32_t)'A')); /* rejected */
    nt_input_feed(nt_test_char((uint32_t)'5')); /* accepted */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("5", buf);
}

/* ---- Test 6: click hit-test maps x to the nearest codepoint boundary. ---- */
static void test_click_hit_test_boundary(void) {
    char buf[32];
    strcpy(buf, "abcd"); /* 4 single-byte glyphs, 10px advance each */
    const uint32_t id = nt_ui_id("f");
    /* Two warm frames so the bbox is cached. */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);

    /* Click at ~2.4 glyphs from the text origin -> nearest boundary is after glyph 2 (caret=2). */
    const float click_x = IN_X + PAD_X + (GLYPH_W * 2.4F);
    nt_pointer_t press = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, sizeof buf, true, NULL);
    nt_pointer_t rel = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), false, false, true);
    (void)field_frame(&rel, id, buf, sizeof buf, true, NULL);

    /* Insert 'Z' at the caret; if hit-test landed at boundary 2 it splices "abZcd". */
    nt_input_feed(nt_test_char((uint32_t)'Z'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("abZcd", buf);
}

/* ---- Test 7: Tab advances focus to the next field; Esc unfocuses; a non-focused field ignores chars. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_focus_tab_esc(void) {
    char a[32] = {0};
    char b[32] = {0};
    const uint32_t id_a = nt_ui_id("fa");
    const uint32_t id_b = nt_ui_id("fb");

    /* One frame to register both fields + warm their bboxes. */
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_a, a, sizeof a, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_b, b, sizeof b, &s_props, &s_style, &s_field_decl, true, NULL);
        }
    }
    nt_ui_end(s_fx.ctx);

    /* Press inside field A to focus it. */
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    ui_fx_frame_begin(s_fx.ctx, &press);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_a, a, sizeof a, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_b, b, sizeof b, &s_props, &s_style, &s_field_decl, true, NULL);
        }
    }
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id_a));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id_b));

    /* Tab: A keeps focus for the rest of this frame; B takes it at the next begin. */
    nt_input_feed(nt_test_key(NT_KEY_TAB, true));
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_a, a, sizeof a, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_b, b, sizeof b, &s_props, &s_style, &s_field_decl, true, NULL);
        }
    }
    nt_ui_end(s_fx.ctx);
    nt_input_feed(nt_test_key(NT_KEY_TAB, false));
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id_a));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id_b));

    /* A typed char next frame only edits B (now focused); A stays empty. */
    nt_input_feed(nt_test_char((uint32_t)'q'));
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_a, a, sizeof a, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_b, b, sizeof b, &s_props, &s_style, &s_field_decl, true, NULL);
        }
    }
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id_b));
    TEST_ASSERT_EQUAL_STRING("", a);
    TEST_ASSERT_EQUAL_STRING("q", b);

    /* Esc: unfocus B. */
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, true));
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_a, a, sizeof a, &s_props, &s_style, &s_field_decl, true, NULL);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id_b, b, sizeof b, &s_props, &s_style, &s_field_decl, true, NULL);
        }
    }
    nt_ui_end(s_fx.ctx);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, false));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id_a));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id_b));
}

/* ---- Test 7b: focus is dropped when the focused field is not re-declared next frame. ---- */
static void test_focus_orphan_cleared(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id)); /* field holds focus */

    /* Frame 1 without the field: begin still sees last frame's seen=1, so focus survives this begin
     * but seen stays 0 (the field never runs). */
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) {}
    nt_ui_end(s_fx.ctx);

    /* Frame 2's begin runs the orphan sweep on seen==0 -> focus is cleared so a global Esc=quit is
     * no longer gated forever. */
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) {}
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
}

/* ---- A focused field owns the keyboard: nt_ui_wants_keyboard is true from the next nt_ui_begin, through the
 *      frame its Esc unfocuses it (the game must not also act on that Esc), and false after. ---- */
static void test_focused_field_wants_keyboard(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_TRUE(nt_ui_wants_keyboard(s_fx.ctx));
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, true));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, false));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_wants_keyboard(s_fx.ctx), "the Esc that unfocused the field was the field's");
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_FALSE(nt_ui_wants_keyboard(s_fx.ctx));
}

/* ---- Test 7c: focus is dropped the frame a focused field is declared disabled. ---- */
static void test_focus_dropped_when_disabled(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id)); /* field holds focus */

    /* Re-declare the same field disabled: it can't be clicked to refocus and gates out Esc, so
     * holding focus would soft-lock nt_ui_wants_keyboard forever. The disabled declaration must drop it. */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, false, NULL);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
}

/* ---- Test 8: Enter raises submit; on_change is true the frame the buffer mutates. ---- */
static void test_submit_and_change(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    nt_input_feed(nt_test_char((uint32_t)'x'));
    const bool changed = field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_TRUE(changed); /* on_change fired the frame 'x' spliced in */

    /* A frame with no edit returns false. */
    const bool no_change = field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_FALSE(no_change);

    /* Enter raises submit. */
    nt_input_feed(nt_test_key(NT_KEY_ENTER, true));
    bool submitted = false;
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, &submitted);
    nt_input_feed(nt_test_key(NT_KEY_ENTER, false));
    TEST_ASSERT_TRUE(submitted);
}

/* ---- The keys belong to the field focused at nt_ui_begin: a press that focuses a field in the frame of an
 *      Enter does not submit it (the Enter was the menu's or the game's), the next Enter does. ---- */
static void test_field_focused_mid_frame_reads_no_key(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    nt_input_feed(nt_test_key(NT_KEY_ENTER, true));
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    bool submitted = false;
    (void)field_frame(&press, id, buf, sizeof buf, true, &submitted);
    nt_input_feed(nt_test_key(NT_KEY_ENTER, false));
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
    TEST_ASSERT_FALSE_MESSAGE(submitted, "the Enter of the frame a press focuses the field is not its");
    nt_input_feed(nt_test_key(NT_KEY_ENTER, true));
    nt_pointer_t held = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, false, false);
    (void)field_frame(&held, id, buf, sizeof buf, true, &submitted);
    nt_input_feed(nt_test_key(NT_KEY_ENTER, false));
    TEST_ASSERT_TRUE(submitted);
}

/* ---- Test 9: a non-focused field never consumes typed chars. ---- */
static void test_unfocused_ignores_chars(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    /* Never focus it (no press). */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    nt_input_feed(nt_test_char((uint32_t)'z'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("", buf);
}

/* Hold/release a modifier across a key-frame: many selection ops need Shift or Ctrl DOWN while
 * the action key fires its press edge. Sets both keys, runs one field frame, then clears. */
static void chord_frame(uint32_t id, char *buf, size_t cap, nt_key_t mod, nt_key_t key) {
    nt_input_feed(nt_test_key(mod, true));
    nt_input_feed(nt_test_key(key, true));
    (void)field_frame(&IDLE_PTR, id, buf, cap, true, NULL);
    nt_input_feed(nt_test_key(key, false));
    nt_input_feed(nt_test_key(mod, false));
}

/* ---- Test 12: Shift+arrows extend a selection; a plain arrow collapses it. ---- */
static void test_shift_select_and_collapse(void) {
    char buf[32];
    strcpy(buf, "abcd");
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    (void)key_frame(id, buf, sizeof buf, NT_KEY_HOME); /* caret = 0, selection empty */

    /* Shift+Right twice selects "ab"; typing replaces the selection. */
    chord_frame(id, buf, sizeof buf, NT_KEY_LSHIFT, NT_KEY_ARROW_RIGHT);
    chord_frame(id, buf, sizeof buf, NT_KEY_LSHIFT, NT_KEY_ARROW_RIGHT);
    nt_input_feed(nt_test_char((uint32_t)'Z'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("Zcd", buf); /* "ab" replaced by 'Z' */
}

/* ---- Test 13: Shift+Right over Cyrillic selects whole codepoints; replace stays UTF-8-valid. ---- */
static void test_shift_select_cyrillic(void) {
    char buf[32];
    strcpy(buf, "\xD0\x90\xD0\xB1"); /* "Аб" */
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    (void)key_frame(id, buf, sizeof buf, NT_KEY_HOME);

    /* Shift+Right selects the first codepoint 'А' (2 bytes); Backspace deletes the selection. */
    chord_frame(id, buf, sizeof buf, NT_KEY_LSHIFT, NT_KEY_ARROW_RIGHT);
    (void)key_frame(id, buf, sizeof buf, NT_KEY_BACKSPACE);
    TEST_ASSERT_EQUAL_UINT(2U, (unsigned)strlen(buf)); /* 'б' remains, 2 bytes */
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[0]);
    TEST_ASSERT_EQUAL_UINT8(0xB1U, (uint8_t)buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[2]);
}

/* ---- Test 14: Ctrl+A selects the whole buffer; typing replaces everything. ---- */
static void test_ctrl_a_select_all(void) {
    char buf[32];
    strcpy(buf, "hello");
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_A);
    nt_input_feed(nt_test_char((uint32_t)'!'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("!", buf);
}

/* ---- Test 15: double-click selects the word under the caret (codepoint-class scan). ---- */
static void test_double_click_word_select(void) {
    char buf[32];
    strcpy(buf, "foo bar"); /* two words */
    const uint32_t id = nt_ui_id("f");
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL); /* warm the bbox */

    /* Two presses inside "foo" within the dbl window => double-click selects "foo". */
    const float click_x = IN_X + PAD_X + (GLYPH_W * 1.0F); /* over the 'o' of foo */
    nt_pointer_t p1 = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&p1, id, buf, sizeof buf, true, NULL);
    nt_pointer_t r1 = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), false, false, true);
    (void)field_frame(&r1, id, buf, sizeof buf, true, NULL);
    nt_pointer_t p2 = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&p2, id, buf, sizeof buf, true, NULL);

    /* Backspace now deletes the selected word "foo" (the leading space stays). */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_BACKSPACE);
    TEST_ASSERT_EQUAL_STRING(" bar", buf);
}

/* ---- word-select fires via the field's single step,
 *      not a separate gesture detector. A double-click in "foo bar" lands the caret at the word end. ---- */
static void test_word_select_fires_via_events(void) {
    char buf[32];
    strcpy(buf, "foo bar");
    const uint32_t id = nt_ui_id("f");
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL); /* warm the bbox */

    const float click_x = IN_X + PAD_X + (GLYPH_W * 1.0F); /* over the 'o' of foo */
    nt_pointer_t p1 = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&p1, id, buf, sizeof buf, true, NULL);
    nt_pointer_t r1 = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), false, false, true);
    (void)field_frame(&r1, id, buf, sizeof buf, true, NULL);
    nt_pointer_t p2 = ui_fx_pointer(click_x, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&p2, id, buf, sizeof buf, true, NULL);

    /* The events double_clicked drove word-select: the caret sits at the end of "foo" (byte 3). */
    uint32_t caret = 99U;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, &caret, NULL, NULL));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(3U, caret, "double-click via events must select the whole word 'foo' (caret at byte 3)");
}

/* ---- The field runs exactly ONE mutating interaction step on its id: a press-release cycle does not
 *      double-count capture or grow the state pool across repeated identical press-release frames
 *      once warmed. ---- */
static void test_field_press_release_no_double_count(void) {
    char buf[32];
    strcpy(buf, "abc");
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf); /* establishes the state cell once */

    const uint32_t after_warm = nt_ui_state_used_slots(s_fx.ctx);

    /* A fresh press-release cycle must not grow the pool. */
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, sizeof buf, true, NULL);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), false, false, true);
    (void)field_frame(&rel, id, buf, sizeof buf, true, NULL);

    TEST_ASSERT_EQUAL_UINT32_MESSAGE(after_warm, nt_ui_state_used_slots(s_fx.ctx), "a press-release must not grow the state pool");
}

/* ---- Test 16: Ctrl+C copies the selection; Ctrl+V pastes it (round-trip via the fake clipboard). ---- */
static void test_clipboard_copy_paste_roundtrip(void) {
    char buf[32];
    strcpy(buf, "abcd");
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    /* Select "ab" (Home, Shift+Right x2), copy it. */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_HOME);
    chord_frame(id, buf, sizeof buf, NT_KEY_LSHIFT, NT_KEY_ARROW_RIGHT);
    chord_frame(id, buf, sizeof buf, NT_KEY_LSHIFT, NT_KEY_ARROW_RIGHT);
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_C);
    TEST_ASSERT_EQUAL_STRING("ab", nt_clipboard_get_text());

    /* Caret to end, paste -> "abcdab". */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_END);
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_STRING("abcdab", buf);
}

/* ---- Test 17: Ctrl+X copies then deletes the selection. ---- */
static void test_clipboard_cut(void) {
    char buf[32];
    strcpy(buf, "hello");
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    /* Ctrl+A select-all then Ctrl+X: clipboard holds "hello", buffer empties. */
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_A);
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_X);
    TEST_ASSERT_EQUAL_STRING("hello", nt_clipboard_get_text());
    TEST_ASSERT_EQUAL_STRING("", buf);
}

/* ---- Test 17b: Ctrl+X is a full no-op when the clipboard is unavailable (no data loss). ---- */
static void test_clipboard_cut_unavailable_noop(void) {
    char buf[32] = {0}; /* the whole buffer is compared, so the tail must be defined */
    strcpy(buf, "hello");
    char snapshot[32];
    memcpy(snapshot, buf, sizeof buf);
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    nt_clipboard_fake_set_available(false);
    /* Select-all then Ctrl+X: with no clipboard, nothing is deleted -- the buffer is byte-identical. */
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_A);
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_X);
    TEST_ASSERT_EQUAL_MEMORY(snapshot, buf, sizeof buf); /* buffer untouched */

    /* The selection also survived: typing a char now replaces the whole still-active selection. */
    nt_input_feed(nt_test_char((uint32_t)'!'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("!", buf);

    /* tearDown restores availability unconditionally (covers a mid-test assert-fail too). */
}

/* ---- Test 18: paste longer than remaining capacity is clamped (no OOB, NUL intact, no split). ---- */
static void test_clipboard_paste_clamp(void) {
    /* cap 5 -> room for 4 bytes + NUL. Paste "ABCDEFGH"; only "ABCD" fits. */
    char buf[5] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    nt_clipboard_set_text("ABCDEFGH");
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_UINT(4U, (unsigned)strlen(buf));
    TEST_ASSERT_EQUAL_STRING("ABCD", buf);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[4]); /* NUL intact at the last slot */
}

/* ---- Test 19: paste clamp never splits a multi-byte codepoint. ---- */
static void test_clipboard_paste_clamp_no_split(void) {
    /* cap 5 -> 4 bytes. Paste "Абв" (3 Cyrillic = 6 bytes); "Аб" (4 bytes) fits, 'в' dropped whole. */
    char buf[5] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    nt_clipboard_set_text("\xD0\x90\xD0\xB1\xD0\xB2"); /* Абв */
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_UINT(4U, (unsigned)strlen(buf)); /* "Аб" only */
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[0]);
    TEST_ASSERT_EQUAL_UINT8(0x90U, (uint8_t)buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[2]);
    TEST_ASSERT_EQUAL_UINT8(0xB1U, (uint8_t)buf[3]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[4]); /* no split byte written */
}

/* ---- Test 20: a numeric-filtered field drops non-numeric pasted chars. ---- */
static void test_clipboard_paste_filtered(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    s_props.allow = nt_ui_filter_numeric;
    warmup_focus(id, buf, sizeof buf);
    nt_clipboard_set_text("a1b2c3"); /* letters dropped, digits kept */
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_STRING("123", buf);
}

static void test_clipboard_paste_filters_before_capacity_clamp(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("f");
    s_props.allow = nt_ui_filter_numeric;
    warmup_focus(id, buf, sizeof buf);
    nt_clipboard_set_text("aaaaaaaa123456789");
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_STRING("1234567", buf);
}

/* Paste stops at max_length (NUL-inclusive) inside a larger buffer. */
static void test_clipboard_paste_stops_at_max_length(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    s_props.max_length = 4U;
    warmup_focus(id, buf, sizeof buf);
    nt_clipboard_set_text("123456");
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_STRING("123", buf);
}

/* Replacing a selection must shrink the tracked length, or the paste clamps against the old text. */
static void test_clipboard_paste_over_selection_fills_capacity(void) {
    char buf[8] = "abcdef";
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_A);
    nt_clipboard_set_text("1234567");
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_STRING("1234567", buf);
}

/* ---- Test 21: paste replaces a non-empty selection. ---- */
static void test_clipboard_paste_replaces_selection(void) {
    char buf[32];
    strcpy(buf, "abcd");
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    nt_clipboard_set_text("XY");
    /* Select "ab" then paste -> "XYcd". */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_HOME);
    chord_frame(id, buf, sizeof buf, NT_KEY_LSHIFT, NT_KEY_ARROW_RIGHT);
    chord_frame(id, buf, sizeof buf, NT_KEY_LSHIFT, NT_KEY_ARROW_RIGHT);
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_STRING("XYcd", buf);
}

/* ---- Test 22: password mask renders one mask glyph per codepoint (non-visual render-state probe). ---- */
static void test_password_mask_render(void) {
    /* "Аб" = 2 codepoints / 4 bytes -> the mask string is exactly 2 glyphs, not 4. */
    const char *src = "\xD0\x90\xD0\xB1";
    ui_fx_frame_begin(s_fx.ctx, NULL); /* scratch frame for the mask alloc */
    const char *masked = nt_ui_input_build_display_text(src, (uint32_t)strlen(src));
    TEST_ASSERT_EQUAL_UINT(2U, (unsigned)strlen(masked)); /* 2 codepoints -> 2 mask chars */
    TEST_ASSERT_EQUAL_UINT8((uint8_t)'*', (uint8_t)masked[0]);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)'*', (uint8_t)masked[1]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)masked[2]);
    nt_ui_end(s_fx.ctx);
}

/* ---- Test 23: a password field edits the real buffer (mask is render-only) + keyboard enum plumbs. ---- */
static void test_password_buffer_and_keyboard(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    s_props.password = true;
    s_props.keyboard = NT_UI_KB_PASSWORD;
    warmup_focus(id, buf, sizeof buf);

    /* Typing fills the REAL buffer (the mask only affects rendering). */
    nt_input_feed(nt_test_char((uint32_t)'s'));
    nt_input_feed(nt_test_char((uint32_t)'e'));
    nt_input_feed(nt_test_char((uint32_t)'c'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("sec", buf); /* native: keyboard enum stored, edit behavior unchanged */
}

/* ---- Test 24: Delete key removes the codepoint to the RIGHT of the caret; caret stays put. ---- */
static void test_delete_key_right(void) {
    char buf[32];
    strcpy(buf, "\xD0\x90\xD0\xB1"); /* "Аб" */
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    (void)key_frame(id, buf, sizeof buf, NT_KEY_HOME); /* caret = 0 */

    (void)key_frame(id, buf, sizeof buf, NT_KEY_DELETE);
    TEST_ASSERT_EQUAL_UINT(2U, (unsigned)strlen(buf)); /* removed 'А' (2 bytes), caret still 0 */
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[0]);   /* 'б' remains */
    TEST_ASSERT_EQUAL_UINT8(0xB1U, (uint8_t)buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[2]);

    /* A second Delete clears the last codepoint. */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_DELETE);
    TEST_ASSERT_EQUAL_UINT(0U, (unsigned)strlen(buf));
}

/* ---- Test 25: a malformed/truncated UTF-8 paste yields a valid buffer; only the valid 'A' lands. ---- */
static void test_clipboard_paste_malformed_utf8(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    /* lone 0xFF (reject), 0xC0 (overlong lead, no continuation), 0xE0 (3-byte lead, truncated),
     * then a valid 'A'. The decoder must resync and splice only 'A' -- never read OOB. */
    nt_clipboard_set_text("\xFF\xC0\xE0\x41");
    chord_frame(id, buf, sizeof buf, NT_KEY_LCTRL, NT_KEY_V);
    TEST_ASSERT_EQUAL_STRING("A", buf); /* only the valid codepoint survived */

    /* The buffer is valid UTF-8 end-to-end (a full decode accepts with no reject). */
    uint32_t state = NT_UTF8_ACCEPT;
    uint32_t cp = 0U;
    for (const char *p = buf; *p != '\0'; ++p) {
        const uint32_t s = nt_utf8_decode(&state, &cp, (uint8_t)*p);
        TEST_ASSERT_NOT_EQUAL_UINT(NT_UTF8_REJECT, s);
    }
    TEST_ASSERT_EQUAL_UINT(NT_UTF8_ACCEPT, state); /* ends on a codepoint boundary */
}

/* ---- Test 26: press -> move -> release selects the spanned range (drag-select). ---- */
static void test_drag_select_range(void) {
    char buf[32];
    strcpy(buf, "abcd"); /* 4 single-byte glyphs, 10px advance each */
    const uint32_t id = nt_ui_id("f");
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL); /* warm the bbox */

    /* Press at the start (caret/anchor = 0), drag to ~3 glyphs, release: selects "abc". */
    const float x0 = IN_X + PAD_X + (GLYPH_W * 0.1F);
    const float x3 = IN_X + PAD_X + (GLYPH_W * 3.0F);
    nt_pointer_t press = ui_fx_pointer(x0, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, sizeof buf, true, NULL);
    nt_pointer_t move = ui_fx_pointer(x3, IN_Y + (IN_H * 0.5F), true, false, false);
    (void)field_frame(&move, id, buf, sizeof buf, true, NULL);
    nt_pointer_t rel = ui_fx_pointer(x3, IN_Y + (IN_H * 0.5F), false, false, true);
    (void)field_frame(&rel, id, buf, sizeof buf, true, NULL);

    /* Backspace deletes the dragged selection "abc", leaving "d". */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_BACKSPACE);
    TEST_ASSERT_EQUAL_STRING("d", buf);
}

/* ---- Test 27: a password field never mutates the game buffer when its masked display renders. ---- */
static void test_password_buffer_unchanged_after_render(void) {
    char buf[32] = {0};               /* the whole buffer is compared, so the tail must be defined */
    strcpy(buf, "\xD0\x90\xD0\xB1!"); /* "Аб!" -- mixed multi-byte + ASCII */
    char snapshot[32];
    memcpy(snapshot, buf, sizeof buf);
    const uint32_t id = nt_ui_id("f");
    s_props.password = true;
    warmup_focus(id, buf, sizeof buf);

    /* A plain render frame (no edit) must leave every byte of the game buffer intact. */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_MEMORY(snapshot, buf, sizeof buf);
}

/* ---- Test 29: key-repeat fires once on press, then after the initial delay repeats at the fast rate;
 * a release stops it. Driven directly with fake pressed/down edges so timing is deterministic. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_key_repeat_timing(void) {
    uint16_t rk = 0U;
    float rt = 0.0F;
    const float dt = 0.016F; /* ~60fps */

    /* Press edge: fires immediately (initial action) and arms the delay (~0.275s, ImGui default). */
    TEST_ASSERT_TRUE(nt_ui_input_key_repeat_step(&rk, &rt, NT_KEY_ARROW_LEFT, true, true, dt));

    /* Held (no new press) until the initial delay elapses: no repeat yet. */
    int frames_to_first_repeat = 0;
    bool fired = false;
    for (int i = 0; i < 200; ++i) {
        fired = nt_ui_input_key_repeat_step(&rk, &rt, NT_KEY_ARROW_LEFT, false, true, dt);
        ++frames_to_first_repeat;
        if (fired) {
            break;
        }
    }
    TEST_ASSERT_TRUE(fired);
    /* First repeat lands after the DELAY (~0.275s / 0.016 ~ 17 frames), not on frame 1. */
    TEST_ASSERT_TRUE(frames_to_first_repeat >= 14);

    /* Subsequent repeats land at the faster RATE (~0.05s / 0.016 ~ 3 frames) — far quicker than delay. */
    int frames_to_next_repeat = 0;
    fired = false;
    for (int i = 0; i < 200; ++i) {
        fired = nt_ui_input_key_repeat_step(&rk, &rt, NT_KEY_ARROW_LEFT, false, true, dt);
        ++frames_to_next_repeat;
        if (fired) {
            break;
        }
    }
    TEST_ASSERT_TRUE(fired);
    TEST_ASSERT_TRUE(frames_to_next_repeat < frames_to_first_repeat); /* rate < delay */

    /* Release (not down): no fire, and the armed key disarms. */
    TEST_ASSERT_FALSE(nt_ui_input_key_repeat_step(&rk, &rt, NT_KEY_ARROW_LEFT, false, false, dt));
    TEST_ASSERT_EQUAL_UINT16(0U, rk);

    /* A different repeatable key pressed while the first is held: last-pressed wins (re-arms to it). */
    (void)nt_ui_input_key_repeat_step(&rk, &rt, NT_KEY_ARROW_LEFT, true, true, dt);              /* arm LEFT */
    TEST_ASSERT_TRUE(nt_ui_input_key_repeat_step(&rk, &rt, NT_KEY_ARROW_RIGHT, true, true, dt)); /* RIGHT wins */
    TEST_ASSERT_EQUAL_UINT16((uint16_t)NT_KEY_ARROW_RIGHT, rk);
    /* LEFT still down but no longer armed: it does not repeat. */
    TEST_ASSERT_FALSE(nt_ui_input_key_repeat_step(&rk, &rt, NT_KEY_ARROW_LEFT, false, true, dt));
}

/* ---- Test 11: style defaults are a valid baseline (caret_width > 0, sensible blink); zero-init
 * props is a plain text field (default keyboard). ---- */
static void test_style_defaults_valid(void) {
    nt_ui_input_style_t s = nt_ui_input_style_defaults();
    TEST_ASSERT_TRUE(s.caret_width > 0.0F);
    TEST_ASSERT_TRUE(s.text.font_size > 0.0F);
    nt_ui_input_props_t p;
    memset(&p, 0, sizeof p);
    TEST_ASSERT_EQUAL_INT(NT_UI_KB_TEXT, p.keyboard);
}

/* ---- Test 28: placeholder shows only when empty AND unfocused; hidden when focused or non-empty. ---- */
static void test_placeholder_empty_unfocused_only(void) {
    /* Empty + unfocused -> the hint renders. */
    TEST_ASSERT_EQUAL_STRING("edit me", nt_ui_input_placeholder_for("", "edit me", false));
    /* Empty but focused -> hidden (the user clicked in). */
    TEST_ASSERT_NULL(nt_ui_input_placeholder_for("", "edit me", true));
    /* Non-empty -> hidden regardless of focus (the real text shows). */
    TEST_ASSERT_NULL(nt_ui_input_placeholder_for("x", "edit me", false));
    TEST_ASSERT_NULL(nt_ui_input_placeholder_for("x", "edit me", true));

    /* No placeholder string (NULL or "") -> nothing, even when empty + unfocused. */
    TEST_ASSERT_NULL(nt_ui_input_placeholder_for("", NULL, false));
    TEST_ASSERT_NULL(nt_ui_input_placeholder_for("", "", false));
}

/* ---- Test 29: idle skin bg.art set -> field draws the sprite (IMAGE cmd) with the payload pinned. ---- */
static void test_bg_art_emits_image(void) {
    char buf[8] = {0};
    s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){(nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_WHITE_HASH}, 0xFFFFFFFFU};
    (void)field_frame(&IDLE_PTR, nt_ui_id("bg"), buf, sizeof buf, true, NULL);

    const Clay_RenderCommand *img = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL_MESSAGE(img, "bg.art set must emit a background IMAGE command");
    const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)img->renderData.image.imageData;
    TEST_ASSERT_EQUAL_UINT32(minimal_ui_atlas_object(&s_fx.atlas).id, p->sprite.atlas.id);
    TEST_ASSERT_EQUAL_UINT32(s_fx.atlas.white_region_idx, p->sprite.region);
}

/* ---- Test 30: no bg.art -> flat bg color only, no IMAGE command. ---- */
static void test_no_bg_art_no_image(void) {
    char buf[8] = {0};
    /* init_style() (defaults) leaves every skin's bg.art zero-init (atlas.id == 0 = none). */
    (void)field_frame(&IDLE_PTR, nt_ui_id("nobg"), buf, sizeof buf, true, NULL);
    TEST_ASSERT_NULL_MESSAGE(find_first_image_cmd(s_fx.ctx), "unset bg.art must not emit an IMAGE command");
}

static uint32_t count_borders(void) {
    uint32_t n = 0;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        n += (s_fx.ctx->frozen_cmds.internalArray[i].commandType == CLAY_RENDER_COMMAND_TYPE_BORDER) ? 1U : 0U;
    }
    return n;
}

/* ---- Test 30b: an art that is set but not resolved draws no background, not a fill, also under the
 * cross-fade; a transparent one draws no pixels. The border stays either way. ---- */
static void test_bg_art_never_falls_back_to_a_fill(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("nofill");
    for (int fade = 0; fade < 2; ++fade) {
        s_style.state_speed = (float)fade * 10.0F;
        s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){nt_atlas_ref(s_fx.atlas.handle, 0xDEADBEEFCAFEBABEULL), 0xFF2060A0U};
        (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
        TEST_ASSERT_NULL(find_field_bg_rect(s_fx.ctx));
        TEST_ASSERT_NULL(find_first_image_cmd(s_fx.ctx));
        TEST_ASSERT_EQUAL_UINT32(1U, count_borders());

        s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH), 0x00FFFFFFU};
        (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
        TEST_ASSERT_NULL(find_field_bg_rect(s_fx.ctx));
        const Clay_RenderCommand *img = find_first_image_cmd(s_fx.ctx);
        TEST_ASSERT_NOT_NULL(img);
        TEST_ASSERT_EQUAL_HEX32(0x00FFFFFFU, ((const nt_ui_image_payload_t *)img->renderData.image.imageData)->style.color_packed);
        TEST_ASSERT_EQUAL_UINT32(1U, count_borders());
    }
}

/* Region in the first IMAGE command, or UINT32_MAX if none. */
static uint32_t first_image_region(void) {
    const Clay_RenderCommand *img = find_first_image_cmd(s_fx.ctx);
    if (img == NULL) {
        return 0xFFFFFFFFU;
    }
    return ((const nt_ui_image_payload_t *)img->renderData.image.imageData)->sprite.region;
}

/* Pointer hovering the field center (active, not pressed) -> in.hovered, no focus. */
static nt_pointer_t hover_ptr(void) {
    nt_pointer_t p = {0};
    p.x = IN_X + (IN_W * 0.5F);
    p.y = IN_Y + (IN_H * 0.5F);
    p.active = true;
    return p;
}

/* ---- Test 31: focus selects skin[FOCUSED].bg.art (distinct region in the payload). ---- */
static void test_skin_focused_selected(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("swap");
    s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){(nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_WHITE_HASH}, 0xFFFFFFFFU};
    s_style.skin[NT_UI_INPUT_FOCUSED].bg = (nt_ui_bg_t){(nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_POLYGON_HASH}, 0xFFFFFFFFU};
    warmup_focus(id, buf, sizeof buf); /* leaves the field focused */
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));

    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(s_fx.atlas.polygon_region_idx, first_image_region()); /* focused art, not idle */
}

/* ---- Test 31b: enabled=false selects skin[DISABLED].bg.art. ---- */
static void test_skin_disabled_selected(void) {
    char buf[8] = {0};
    s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){(nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_WHITE_HASH}, 0xFFFFFFFFU};
    s_style.skin[NT_UI_INPUT_DISABLED].bg = (nt_ui_bg_t){(nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_POLYGON_HASH}, 0xFFFFFFFFU};
    (void)field_frame(&IDLE_PTR, nt_ui_id("dis"), buf, sizeof buf, false, NULL);   /* enabled=false */
    TEST_ASSERT_EQUAL_UINT32(s_fx.atlas.polygon_region_idx, first_image_region()); /* disabled art, not idle */
}

/* ---- Test 31c: hovering selects skin[HOVER].bg.art. ---- */
static void test_skin_hover_selected(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("hov");
    s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){(nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_WHITE_HASH}, 0xFFFFFFFFU};
    s_style.skin[NT_UI_INPUT_HOVER].bg = (nt_ui_bg_t){(nt_atlas_region_ref_t){.atlas = s_fx.atlas.handle, .name_hash = MINIMAL_UI_ATLAS_POLYGON_HASH}, 0xFFFFFFFFU};
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL); /* warm bbox */
    nt_pointer_t h = hover_ptr();
    (void)field_frame(&h, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));                          /* hovered, not focused */
    TEST_ASSERT_EQUAL_UINT32(s_fx.atlas.polygon_region_idx, first_image_region()); /* hover art, not idle */
}

/* ---- Test 32: a drag is abandoned when focus leaves the field mid-drag (no stale caret move). ---- */
static void test_drag_abandoned_on_focus_loss(void) {
    char buf[32];
    strcpy(buf, "hello world");
    const uint32_t id = nt_ui_id("f");
    /* Warm the bbox with idle frames (not warmup_focus -- a second press at the same spot would land
     * inside the double-click window and trip word-select, which clears the drag we want to arm). */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);

    /* A single press at the left edge focuses the field and arms a drag; caret/anchor collapse there. */
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
    uint32_t caret0 = 99U;
    uint8_t drag0 = 0U;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, &caret0, &drag0, NULL));
    TEST_ASSERT_EQUAL_UINT8(1U, drag0); /* drag armed by the press */

    /* Esc while still holding -> the field unfocuses (Esc handler runs after the drag block; the pointer
     * did not move this frame, so the caret is unchanged here). */
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, true));
    nt_pointer_t hold = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, false, false);
    (void)field_frame(&hold, id, buf, sizeof buf, true, NULL);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, false));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));

    /* Still held, drag the pointer far right while UNFOCUSED. The abandoned drag must NOT move the caret
     * (the held-drag branch is gated on focus). */
    nt_pointer_t drag_far = ui_fx_pointer(IN_X + IN_W - PAD_X - 1.0F, IN_Y + (IN_H * 0.5F), true, false, false);
    (void)field_frame(&drag_far, id, buf, sizeof buf, true, NULL);
    uint32_t caret1 = 99U;
    uint8_t drag1 = 9U;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, &caret1, &drag1, NULL));
    TEST_ASSERT_EQUAL_UINT8(0U, drag1);       /* drag abandoned on focus loss */
    TEST_ASSERT_EQUAL_UINT32(caret0, caret1); /* caret did not follow the far-right drag */
}

/* ---- Test 33: props->max_length caps content in BYTES, independently of buffer_size. ---- */
static void test_max_length_byte_cap(void) {
    char buf[32] = {0}; /* buffer_size-1 = 31 would otherwise allow far more */
    const uint32_t id = nt_ui_id("f");
    s_props.max_length = 4U; /* 4 = NUL-inclusive cap -> 3 content bytes */
    warmup_focus(id, buf, sizeof buf);

    /* Type 5 ASCII chars in one frame; only 3 fit under max_length (the 4th/5th drop, no partial). */
    nt_input_feed(nt_test_char((uint32_t)'a'));
    nt_input_feed(nt_test_char((uint32_t)'b'));
    nt_input_feed(nt_test_char((uint32_t)'c'));
    nt_input_feed(nt_test_char((uint32_t)'d'));
    nt_input_feed(nt_test_char((uint32_t)'e'));
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_EQUAL_STRING("abc", buf); /* capped by max_length, not by the 32-byte buffer */
}

/* ---- Test 34: clicking a different field while one is focused moves focus there (no Tab). ---- */
static void test_click_refocus_other_field(void) {
    char a[32] = {0};
    char b[32] = {0};
    const uint32_t id_a = nt_ui_id("ra");
    const uint32_t id_b = nt_ui_id("rb");
    two_field_frame(&IDLE_PTR, id_a, a, id_b, b); /* warm both bboxes */

    /* Click field A (top row) -> A focused. */
    const float ay = IN_Y + (IN_H * 0.5F);
    nt_pointer_t press_a = ui_fx_pointer(IN_X + PAD_X + 1.0F, ay, true, true, false);
    two_field_frame(&press_a, id_a, a, id_b, b);
    nt_pointer_t rel_a = ui_fx_pointer(IN_X + PAD_X + 1.0F, ay, false, false, true);
    two_field_frame(&rel_a, id_a, a, id_b, b);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id_a));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id_b));

    /* Click field B (second row) WITHOUT Tab -> focus moves to B, A unfocuses. */
    const float by = IN_Y + IN_H + (IN_H * 0.5F);
    nt_pointer_t press_b = ui_fx_pointer(IN_X + PAD_X + 1.0F, by, true, true, false);
    two_field_frame(&press_b, id_a, a, id_b, b);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id_a));
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id_b));
}

/* ---- Test 35: Tab skips a disabled field; focus lands on the next ENABLED field, not lost. ---- */
static void test_tab_skips_disabled_field(void) {
    char a[32] = {0};
    char b[32] = {0};
    char c[32] = {0};
    const uint32_t ia = nt_ui_id("ta");
    const uint32_t ib = nt_ui_id("tb");
    const uint32_t ic = nt_ui_id("tc");
    three_field_frame(&IDLE_PTR, ia, a, true, ib, b, false, ic, c, true); /* warm; middle field B disabled */

    /* Click field A (top row) to focus it. */
    const float ay = IN_Y + (IN_H * 0.5F);
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, ay, true, true, false);
    three_field_frame(&press, ia, a, true, ib, b, false, ic, c, true);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, ay, false, false, true);
    three_field_frame(&rel, ia, a, true, ib, b, false, ic, c, true);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ia));

    /* Tab: B is disabled, so the seek skips it; C takes focus at the next begin. */
    nt_input_feed(nt_test_key(NT_KEY_TAB, true));
    three_field_frame(&IDLE_PTR, ia, a, true, ib, b, false, ic, c, true);
    nt_input_feed(nt_test_key(NT_KEY_TAB, false));
    three_field_frame(&IDLE_PTR, ia, a, true, ib, b, false, ic, c, true);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, ia));
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, ib)); /* a disabled field never holds focus */
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ic));  /* seek skipped B and reached C */
}

/* Delete, Enter and Tab in one frame: the source edits and submits; the destination sees none of them. */
static void test_tab_does_not_replay_edit_or_submit(void) {
    char a[32] = "a";
    char b[32] = "b";
    const uint32_t ia = nt_ui_id("edit_a");
    const uint32_t ib = nt_ui_id("edit_b");
    two_field_frame(&IDLE_PTR, ia, a, ib, b);
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    two_field_frame(&press, ia, a, ib, b);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), false, false, true);
    two_field_frame(&rel, ia, a, ib, b);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ia));

    nt_input_feed(nt_test_key(NT_KEY_DELETE, true));
    nt_input_feed(nt_test_key(NT_KEY_ENTER, true));
    nt_input_feed(nt_test_key(NT_KEY_TAB, true));
    bool submitted_a = false;
    bool submitted_b = false;
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root2"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        CLAY({.id = CLAY_ID("col2"), .layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, ia, a, sizeof a, &s_props, &s_style, &s_field_decl, true, &submitted_a);
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, ib, b, sizeof b, &s_props, &s_style, &s_field_decl, true, &submitted_b);
        }
    }
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_EQUAL_STRING("", a);
    TEST_ASSERT_EQUAL_STRING("b", b);
    TEST_ASSERT_TRUE(submitted_a);
    TEST_ASSERT_FALSE(submitted_b);

    nt_input_feed(nt_test_key(NT_KEY_DELETE, false));
    nt_input_feed(nt_test_key(NT_KEY_ENTER, false));
    nt_input_feed(nt_test_key(NT_KEY_TAB, false));
    nt_input_feed(nt_test_char((uint32_t)'x'));
    two_field_frame(&IDLE_PTR, ia, a, ib, b);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ib));
    TEST_ASSERT_EQUAL_STRING("", a);
    TEST_ASSERT_EQUAL_STRING("xb", b);
}

static void test_escape_cancels_tab_advance(void) {
    char a[32] = {0};
    char b[32] = {0};
    const uint32_t ia = nt_ui_id("escape_a");
    const uint32_t ib = nt_ui_id("escape_b");
    two_field_frame(&IDLE_PTR, ia, a, ib, b);
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    two_field_frame(&press, ia, a, ib, b);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), false, false, true);
    two_field_frame(&rel, ia, a, ib, b);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ia));

    nt_input_feed(nt_test_key(NT_KEY_TAB, true));
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, true));
    two_field_frame(&IDLE_PTR, ia, a, ib, b);
    nt_input_feed(nt_test_key(NT_KEY_TAB, false));
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, false));
    two_field_frame(&IDLE_PTR, ia, a, ib, b);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, ia) || nt_ui_input_focused(s_fx.ctx, ib)); /* no Tab was left pending */
}

/* B focused, then a press on A (declared before B) with a Tab and a typed char in one frame: the frame's
 * keys are B's, the field focused at nt_ui_begin, whatever took the focus first in the declaration, so the
 * char lands in B and B's Tab moves focus on to C; an Esc of the next owner leaves A's fresh focus alone. */
static void test_press_and_tab_in_one_frame(void) {
    char a[32] = {0};
    char b[32] = {0};
    char c[32] = {0};
    const uint32_t ia = nt_ui_id("pa");
    const uint32_t ib = nt_ui_id("pb");
    const uint32_t ic = nt_ui_id("pc");
    three_field_frame(&IDLE_PTR, ia, a, true, ib, b, true, ic, c, true);
    const float by = IN_Y + IN_H + (IN_H * 0.5F);
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, by, true, true, false);
    three_field_frame(&press, ia, a, true, ib, b, true, ic, c, true);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, by, false, false, true);
    three_field_frame(&rel, ia, a, true, ib, b, true, ic, c, true);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ib));

    const float ay = IN_Y + (IN_H * 0.5F);
    press = ui_fx_pointer(IN_X + PAD_X + 1.0F, ay, true, true, false);
    nt_input_feed(nt_test_key(NT_KEY_TAB, true));
    nt_input_feed(nt_test_char((uint32_t)'q'));
    three_field_frame(&press, ia, a, true, ib, b, true, ic, c, true);
    nt_input_feed(nt_test_key(NT_KEY_TAB, false));
    rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, ay, false, false, true);
    three_field_frame(&rel, ia, a, true, ib, b, true, ic, c, true);
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, ic), "B's Tab moves focus to C");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("q", b, "the char of that frame is B's");
    TEST_ASSERT_EQUAL_STRING("", a);

    /* C's Esc in the frame a press focuses A unfocuses C only: A keeps the focus the press gave it. */
    press = ui_fx_pointer(IN_X + PAD_X + 1.0F, ay, true, true, false);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, true));
    three_field_frame(&press, ia, a, true, ib, b, true, ic, c, true);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, false));
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ia));
}

/* A disabled, C focused: Tab off the last field wraps past A to B, the first enabled field. */
static void test_tab_wrap_skips_disabled_first_field(void) {
    char a[32] = {0};
    char b[32] = {0};
    char c[32] = {0};
    const uint32_t ia = nt_ui_id("wa");
    const uint32_t ib = nt_ui_id("wb");
    const uint32_t ic = nt_ui_id("wc");
    three_field_frame(&IDLE_PTR, ia, a, false, ib, b, true, ic, c, true);

    const float cy = IN_Y + (2.0F * IN_H) + (IN_H * 0.5F);
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, cy, true, true, false);
    three_field_frame(&press, ia, a, false, ib, b, true, ic, c, true);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, cy, false, false, true);
    three_field_frame(&rel, ia, a, false, ib, b, true, ic, c, true);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ic));

    nt_input_feed(nt_test_key(NT_KEY_TAB, true));
    three_field_frame(&IDLE_PTR, ia, a, false, ib, b, true, ic, c, true);
    nt_input_feed(nt_test_key(NT_KEY_TAB, false));
    three_field_frame(&IDLE_PTR, ia, a, false, ib, b, true, ic, c, true);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, ib));
}

/* ---- Test 36: a responsive (GROW) width field still scrolls to keep the caret visible. ---- */
static void test_scroll_responsive_width(void) {
    char buf[64];
    strcpy(buf, "the quick brown fox jumps over the lazy dog"); /* ~430px @10px/glyph >> ~228px inner width */
    const uint32_t id = nt_ui_id("gw");
    grow_field_frame(&IDLE_PTR, id, buf, sizeof buf);
    grow_field_frame(&IDLE_PTR, id, buf, sizeof buf); /* warm: the GROW field gets a measured bbox width */

    /* Click to focus. */
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    grow_field_frame(&press, id, buf, sizeof buf);
    nt_pointer_t rel = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), false, false, true);
    grow_field_frame(&rel, id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));

    /* Jump the caret to END: the long (GROW-width) line must scroll right to keep the caret in view. */
    nt_input_feed(nt_test_key(NT_KEY_END, true));
    grow_field_frame(&IDLE_PTR, id, buf, sizeof buf);
    nt_input_feed(nt_test_key(NT_KEY_END, false));

    float scroll_x = -1.0F;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, NULL, NULL, &scroll_x));
    TEST_ASSERT_TRUE_MESSAGE(scroll_x > 0.0F, "responsive-width field must scroll to keep the caret visible");
}

/* ---- Test 37: a fully-offscreen clipped field emits balanced SCISSOR_START/END (no underflow). ---- */
static void test_offscreen_clip_scissor_balanced(void) {
    char buf[16] = {0};
    const uint32_t id = nt_ui_id("off");
    /* Float the field far below the 600px viewport so its content-clip is fully offscreen. Clay culled
     * the clip's SCISSOR_START on offscreen while still emitting SCISSOR_END (closeClipElement), leaving
     * the render stream unbalanced -> a renderer scissor-stack underflow. The vendored patch forces the
     * START to emit. Count the frozen command stream to assert the pair is balanced. */
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("rootOff"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = 2000.0F}}}) {
        (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id, buf, sizeof buf, &s_props, &s_style, &s_field_decl, true, NULL);
    }
    nt_ui_end(s_fx.ctx);

    int starts = 0;
    int ends = 0;
    for (int32_t k = 0; k < s_fx.ctx->frozen_cmds.length; ++k) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[k];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_SCISSOR_START) {
            ++starts;
        }
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_SCISSOR_END) {
            ++ends;
        }
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(ends, starts, "offscreen clip must emit balanced SCISSOR_START/END");
}

/* ---- Test 37b: a fill and a border whose next color is 0 fade out under state_speed, they do not snap. ---- */
static void test_state_speed_fades_out_to_zero(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("fade_out");
    s_style.state_speed = 0.5F / UI_FX_DT; /* half the way per frame */
    s_style.skin[NT_UI_INPUT_FOCUSED] = (nt_ui_input_skin_t){0};
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);

    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
    const Clay_RenderCommand *rc = find_field_bg_rect(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(rc);
    TEST_ASSERT_INT_WITHIN(1, 128, (int)rc->renderData.rectangle.backgroundColor.a);
    TEST_ASSERT_INT_WITHIN(1, 0x20, (int)rc->renderData.rectangle.backgroundColor.r); /* fades, does not darken */
    TEST_ASSERT_EQUAL_UINT32(1U, count_borders());

    for (int i = 0; i < 12; ++i) {
        (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    }
    TEST_ASSERT_NULL(find_field_bg_rect(s_fx.ctx));
    TEST_ASSERT_EQUAL_UINT32(0U, count_borders());
}

/* ---- A field that was hidden or drew art takes its color at once, it does not ease from the old one. ---- */
static void test_state_speed_snaps_after_a_gap(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("gap");
    s_style.state_speed = 0.5F / UI_FX_DT;
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) {}
    nt_ui_end(s_fx.ctx);

    s_style.skin[NT_UI_INPUT_IDLE].bg.color = 0xFFD0D0D0U;
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    const Clay_RenderCommand *rc = find_field_bg_rect(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(rc);
    TEST_ASSERT_INT_WITHIN(1, 0xD0, (int)rc->renderData.rectangle.backgroundColor.r);

    s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH), 0xFFFFFFFFU};
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    s_style.skin[NT_UI_INPUT_IDLE].bg = (nt_ui_bg_t){.color = 0xFF202020U};
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    rc = find_field_bg_rect(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(rc);
    TEST_ASSERT_INT_WITHIN(1, 0x20, (int)rc->renderData.rectangle.backgroundColor.r);
}

/* ---- Test 37c: the skin owns the border, so one on the decl asserts instead of showing when the skin has none. ---- */
static void test_decl_border_asserts(void) {
    char buf[8] = {0};
    Clay_ElementDeclaration decl = s_field_decl;
    decl.border = (Clay_BorderElementConfig){.color = {255.0F, 0.0F, 0.0F, 255.0F}, .width = {.top = 1}};
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT((void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("f"), buf, sizeof buf, &s_props, &s_style, &decl, true, NULL)); }
    nt_ui_end(s_fx.ctx);
}

/* ---- Test 38: state_speed > 0 cross-fades the bg between skin states (mid-transition color sits
 * strictly between the idle and focused bg for at least one frame); state_speed == 0 snaps instantly. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_state_speed_eases_bg_color(void) {
    char buf[8] = {0};
    /* Idle bg = 0x20 grey, focused bg = 0x30 grey (defaults). A cross-fade lands strictly between. */
    const float idle_r = (float)0x20;
    const float focused_r = (float)0x30;

    /* --- state_speed == 0 (default): focusing snaps the bg to the focused color the same frame. --- */
    {
        const uint32_t id = nt_ui_id("snap");
        s_style.state_speed = 0.0F;
        warmup_focus(id, buf, sizeof buf); /* leaves the field focused */
        TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
        (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
        const Clay_RenderCommand *rc = find_field_bg_rect(s_fx.ctx);
        TEST_ASSERT_NOT_NULL_MESSAGE(rc, "field must emit a flat bg RECTANGLE");
        TEST_ASSERT_EQUAL_INT_MESSAGE((int)focused_r, (int)rc->renderData.rectangle.backgroundColor.r, "state_speed==0 must snap bg to the focused skin");
    }

    /* --- state_speed > 0: the slot retains the idle color, so focusing eases toward focused; the first
     * post-focus frame's bg is strictly between idle and focused. --- */
    {
        const uint32_t id = nt_ui_id("ease");
        char eb[8] = {0};
        s_style.state_speed = 10.0F; /* k = 10 / 60 per frame -> partial step, not a full snap */

        /* Render unfocused frames so the cross-fade anim slot is created + settled at the idle bg. */
        (void)field_frame(&IDLE_PTR, id, eb, sizeof eb, true, NULL);
        (void)field_frame(&IDLE_PTR, id, eb, sizeof eb, true, NULL);
        const Clay_RenderCommand *r_idle = find_field_bg_rect(s_fx.ctx);
        TEST_ASSERT_NOT_NULL(r_idle);
        /* OKLab round-trip (sRGB->linear->cbrt->back) is exact only to ~1 unit on a settled value. */
        TEST_ASSERT_TRUE_MESSAGE(fabsf(r_idle->renderData.rectangle.backgroundColor.r - idle_r) <= 1.5F, "settled unfocused bg must be the idle skin color");

        /* Press to focus: the slot now eases from idle toward focused. */
        nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
        (void)field_frame(&press, id, eb, sizeof eb, true, NULL);
        TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
        const Clay_RenderCommand *r_mid = find_field_bg_rect(s_fx.ctx);
        TEST_ASSERT_NOT_NULL(r_mid);
        const float mid_r = r_mid->renderData.rectangle.backgroundColor.r;
        TEST_ASSERT_TRUE_MESSAGE(mid_r > idle_r && mid_r < focused_r, "state_speed>0 must cross-fade bg strictly between idle and focused for >=1 frame");
    }

    s_style.state_speed = 0.0F; /* restore the default for any later test sharing s_style */
}

/* Reference OKLab math (mirrors engine/ui/nt_ui_input.c) so the test can compute the EXPECTED
 * perceptual interpolant independently of the engine and prove it != the naive sRGB midpoint.
 * Per-term parens are omitted on the 3x3 matrix multiplies (matrix form is the readable shape here). */
static float t_s2l(float c) { return (c <= 0.04045F) ? (c / 12.92F) : powf((c + 0.055F) / 1.055F, 2.4F); }
static float t_l2s(float c) { return (c <= 0.0031308F) ? (c * 12.92F) : ((1.055F * powf(c, 1.0F / 2.4F)) - 0.055F); }
static float t_clamp01(float c) {
    if (c < 0.0F) {
        return 0.0F;
    }
    return (c > 1.0F) ? 1.0F : c;
}

typedef struct {
    float l, a, b;
} t_oklab;

// NOLINTBEGIN(readability-math-missing-parentheses)

static t_oklab t_to_oklab(uint32_t packed) {
    const float r = t_s2l((float)(packed & 0xFFU) / 255.0F);
    const float g = t_s2l((float)((packed >> 8) & 0xFFU) / 255.0F);
    const float b = t_s2l((float)((packed >> 16) & 0xFFU) / 255.0F);
    const float lc = 0.4122214708F * r + 0.5363325363F * g + 0.0514459929F * b;
    const float mc = 0.2119034982F * r + 0.6806995451F * g + 0.1073969566F * b;
    const float sc = 0.0883024619F * r + 0.2817188376F * g + 0.6299787005F * b;
    const float L = cbrtf(lc);
    const float M = cbrtf(mc);
    const float S = cbrtf(sc);
    return (t_oklab){
        .l = 0.2104542553F * L + 0.7936177850F * M - 0.0040720468F * S,
        .a = 1.9779984951F * L - 2.4285922050F * M + 0.4505937099F * S,
        .b = 0.0259040371F * L + 0.7827717662F * M - 0.8086757660F * S,
    };
}

static void t_from_oklab(t_oklab o, float *R, float *G, float *B) {
    const float l_ = o.l + 0.3963377774F * o.a + 0.2158037573F * o.b;
    const float m_ = o.l - 0.1055613458F * o.a - 0.0638541728F * o.b;
    const float s_ = o.l - 0.0894841775F * o.a - 1.2914855480F * o.b;
    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;
    float r = 4.0767416621F * l - 3.3077115913F * m + 0.2309699292F * s;
    float g = -1.2684380046F * l + 2.6097574011F * m - 0.3413193965F * s;
    float b = -0.0041960863F * l - 0.7034186147F * m + 1.7076147010F * s;
    *R = t_clamp01(t_l2s(r)) * 255.0F;
    *G = t_clamp01(t_l2s(g)) * 255.0F;
    *B = t_clamp01(t_l2s(b)) * 255.0F;
}
// NOLINTEND(readability-math-missing-parentheses)

/* ---- The eased bg midpoint is the OKLab interpolation of from/to, NOT the naive sRGB midpoint. A
 * single ease step with k = state_speed*frame_dt = 0.5 lands cur exactly halfway: from + (to-from)*0.5
 * in OKLab. The from/to pair (saturated blue -> yellow) has OKLab-mid clearly off the sRGB-mid on every
 * channel, so the rendered rect must match the OKLab-mid and differ from the sRGB-mid. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_state_speed_oklab_midpoint(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("oklab_mid");
    /* field_frame runs at 60 Hz; state_speed*dt = 0.5 -> first eased frame == exact OKLab mid. */
    s_style.state_speed = 0.5F / UI_FX_DT;
    const uint32_t from = 0xFFE04020U; /* saturated blue (0xAABBGGRR: r=0x20 g=0x40 b=0xE0) */
    const uint32_t to = 0xFF20C0E0U;   /* saturated yellow (r=0xE0 g=0xC0 b=0x20) */
    s_style.skin[NT_UI_INPUT_IDLE].bg.color = from;
    s_style.skin[NT_UI_INPUT_FOCUSED].bg.color = to;

    /* Settle unfocused so the cell holds the idle (from) colour. */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);

    /* Focus: the first eased frame steps cur from `from` toward `to` by k=0.5 -> exact OKLab midpoint. */
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
    const Clay_RenderCommand *rc = find_field_bg_rect(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(rc);
    const Clay_Color got = rc->renderData.rectangle.backgroundColor;

    /* Expected OKLab midpoint, computed independently. */
    const t_oklab of = t_to_oklab(from);
    const t_oklab ot = t_to_oklab(to);
    const t_oklab mid = {(of.l + ot.l) * 0.5F, (of.a + ot.a) * 0.5F, (of.b + ot.b) * 0.5F};
    float er = 0.0F;
    float eg = 0.0F;
    float eb = 0.0F;
    t_from_oklab(mid, &er, &eg, &eb);
    /* OKLab mid ~ (120.4, 143.8, 166.7) vs sRGB mid (128,128,128). The rendered rect matches OKLab. */
    TEST_ASSERT_TRUE_MESSAGE(fabsf(got.r - er) <= 1.5F, "eased bg.r matches the OKLab midpoint");
    TEST_ASSERT_TRUE_MESSAGE(fabsf(got.g - eg) <= 1.5F, "eased bg.g matches the OKLab midpoint");
    TEST_ASSERT_TRUE_MESSAGE(fabsf(got.b - eb) <= 1.5F, "eased bg.b matches the OKLab midpoint");

    /* And it is NOT the naive sRGB midpoint: blue channel differs by ~39 units (167 vs 128). */
    const float srgb_mid_b = 128.0F;
    TEST_ASSERT_TRUE_MESSAGE(fabsf(got.b - srgb_mid_b) > 10.0F, "OKLab midpoint must differ from the naive sRGB midpoint (no muddy lerp)");

    init_style(); /* restore the shared style for later tests */
}

/* ---- The fade persists across frames in the field's ONE state cell (state-pool occupancy does not
 * grow per frame) and the eased bg.r moves MONOTONICALLY toward the focused target, staying
 * in [0,255] -- proving the cell retains its in-flight OKLab colour rather than re-snapping. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_state_speed_cell_reuse(void) {
    char buf[8] = {0};
    const uint32_t id = nt_ui_id("reuse");
    s_style.state_speed = 4.0F; /* slow ease so several intermediate frames are observable */
    /* Idle 0x20 grey -> focused 0xD0 grey: bg.r climbs from 32 toward 208. */
    const float focused_r = (float)0xD0;
    s_style.skin[NT_UI_INPUT_FOCUSED].bg.color = 0xFFD0D0D0U;

    /* Warm: two settled unfocused frames create the cell once. */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);

    /* Focus, then ease over many frames. The cell must be REUSED each frame (occupancy flat), and the
     * eased bg.r must be non-decreasing toward the focused target (monotone ease == persisted cell). */
    nt_pointer_t press = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
    (void)field_frame(&press, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));

    float prev_r = -1.0F;
    for (int frame = 0; frame < 16; ++frame) {
        (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
        const Clay_RenderCommand *rc = find_field_bg_rect(s_fx.ctx);
        TEST_ASSERT_NOT_NULL(rc);
        const float r = rc->renderData.rectangle.backgroundColor.r;
        TEST_ASSERT_TRUE_MESSAGE(r >= 0.0F && r <= 255.0F, "eased bg.r stays in [0,255]");
        TEST_ASSERT_TRUE_MESSAGE(r >= prev_r - 0.5F, "eased bg.r is monotone toward the focused target (cell persisted, not re-snapped)");
        TEST_ASSERT_TRUE_MESSAGE(r <= focused_r + 0.5F, "eased bg.r never overshoots the focused target");
        prev_r = r;
    }

    /* The whole focus-and-ease run reused ONE cell: state-pool occupancy did not grow per frame. */
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1U, nt_ui_state_used_slots(s_fx.ctx), "a fading field takes one state cell");

    init_style(); /* restore the shared style */
}

/* ---- edit_step inserts at a UTF-8 multibyte boundary; the caret lands ON a codepoint boundary
 * (never mid-sequence). Insert 'X' between two Cyrillic codepoints and read the caret via the probe:
 * it must be 3 (after 'А' + 'X'), a valid boundary, and the 4 surrounding bytes stay a valid UTF-8 run. ---- */
static void test_edit_step_insert_caret_on_codepoint_boundary(void) {
    char buf[32];
    strcpy(buf, "\xD0\x90\xD0\xB1"); /* "Аб" */
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    (void)key_frame(id, buf, sizeof buf, NT_KEY_END);        /* caret = 4 */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_ARROW_LEFT); /* caret = 2 (one codepoint left) */

    nt_input_feed(nt_test_char((uint32_t)'X')); /* splice 'X' between 'А' and 'б' */
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);

    /* 'X' spliced between 'А' and 'б' -> the buffer is a valid UTF-8 run. */
    TEST_ASSERT_EQUAL_STRING("\xD0\x90X\xD0\xB1", buf);

    /* The caret sits AFTER the inserted single-byte 'X', i.e. byte 3 -- on a codepoint boundary. */
    uint32_t caret = 99U;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, &caret, NULL, NULL));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(3U, caret, "caret lands on the codepoint boundary after the inserted 'X'");

    /* The byte at the caret is a valid lead (not a 10xxxxxx continuation): no mid-sequence split. */
    TEST_ASSERT_NOT_EQUAL_UINT8_MESSAGE(0x80U, (uint8_t)buf[caret] & 0xC0U, "caret byte is not a UTF-8 continuation byte");
}

/* ---- edit_step backspace deletes ACROSS a whole multibyte char and leaves the caret on a
 * codepoint boundary (the prev-boundary walk skips the continuation byte). After deleting 'б' the
 * caret is 2 (the 'А' boundary), and the buffer is the single valid 2-byte 'А'. ---- */
static void test_edit_step_backspace_across_multibyte_caret_boundary(void) {
    char buf[32];
    strcpy(buf, "\xD0\x90\xD0\xB1"); /* "Аб" */
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);
    (void)key_frame(id, buf, sizeof buf, NT_KEY_END); /* caret = 4 */

    (void)key_frame(id, buf, sizeof buf, NT_KEY_BACKSPACE); /* delete 'б' (2 bytes) */

    uint32_t caret = 99U;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, &caret, NULL, NULL));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(2U, caret, "backspace across a 2-byte char lands the caret on the prev codepoint boundary");
    TEST_ASSERT_EQUAL_UINT(2U, (unsigned)strlen(buf)); /* only 'А' remains */
    TEST_ASSERT_EQUAL_UINT8(0xD0U, (uint8_t)buf[0]);
    TEST_ASSERT_EQUAL_UINT8(0x90U, (uint8_t)buf[1]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, (uint8_t)buf[2]);

    /* A second backspace clears 'А' and the caret returns to 0. */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_BACKSPACE);
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, &caret, NULL, NULL));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0U, caret, "caret at buffer start after the buffer empties");
}

/* ---- scroll_step caret-follow on a FIXED-width field. A line wider than the inner content box
 * scrolls right when the caret jumps to END (caret near the right edge -> scroll_x > 0 so it stays
 * visible), and scrolls back to 0 when the caret returns HOME (left edge in view again). ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_scroll_step_caret_follow_fixed_width(void) {
    char buf[64];
    /* IN_W=240, pad_x=6 -> inner ~228px. 30 glyphs * 10px = 300px >> inner, so END must scroll. */
    strcpy(buf, "abcdefghijklmnopqrstuvwxyz0123");
    const uint32_t id = nt_ui_id("f");
    warmup_focus(id, buf, sizeof buf);

    /* HOME first: caret at 0, the left edge is visible, scroll pinned at 0. */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_HOME);
    float scroll_home = -1.0F;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, NULL, NULL, &scroll_home));
    /* scroll_x is clamped >= 0; HOME keeps the left edge in view so it sits at (effectively) 0. */
    TEST_ASSERT_TRUE_MESSAGE(scroll_home >= 0.0F && scroll_home < 0.5F, "caret at HOME keeps scroll pinned at 0");

    /* END: the caret is past the right edge of the inner box, so scroll_step slides the view right. */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_END);
    float scroll_end = -1.0F;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, NULL, NULL, &scroll_end));
    TEST_ASSERT_TRUE_MESSAGE(scroll_end > 0.0F, "caret at END scrolls the view so the caret stays visible");

    /* The caret's right edge must sit within the inner content width (caret visible, not scissored). */
    const float inner_w = IN_W - (PAD_X * 2.0F);
    const float caret_px = (float)strlen(buf) * GLYPH_W; /* prefix width to the end caret */
    const float caret_right_in_view = (caret_px + s_style.caret_width) - scroll_end;
    TEST_ASSERT_TRUE_MESSAGE(caret_right_in_view <= inner_w + 0.5F, "the end caret's right edge stays within the inner content box");

    /* Back HOME: the left edge re-enters view, scroll collapses to 0 again. */
    (void)key_frame(id, buf, sizeof buf, NT_KEY_HOME);
    float scroll_back = -1.0F;
    TEST_ASSERT_TRUE(nt_ui_input_test_state(s_fx.ctx, id, NULL, NULL, &scroll_back));
    TEST_ASSERT_TRUE_MESSAGE(scroll_back >= 0.0F && scroll_back < 0.5F, "returning HOME scrolls the view back to 0");
}

/* ---- Death tests (NT_ASSERT_FULL only) ---- */
#if NT_ASSERT_MODE == NT_ASSERT_FULL

static void test_assert_null_buffer(void) {
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT((void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("f"), NULL, 32U, &s_props, &s_style, &s_field_decl, true, NULL)); }
    nt_ui_end(s_fx.ctx);
}

static void test_assert_zero_cap(void) {
    char buf[4] = {0};
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT((void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("f"), buf, 0U, &s_props, &s_style, &s_field_decl, true, NULL)); }
    nt_ui_end(s_fx.ctx);
}

static void test_assert_null_props(void) {
    char buf[4] = {0};
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT((void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("f"), buf, sizeof buf, NULL, &s_style, &s_field_decl, true, NULL)); }
    nt_ui_end(s_fx.ctx);
}

static void test_assert_null_style(void) {
    char buf[4] = {0};
    ui_fx_frame_begin(s_fx.ctx, NULL);
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT((void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("f"), buf, sizeof buf, &s_props, NULL, &s_field_decl, true, NULL)); }
    nt_ui_end(s_fx.ctx);
}

#endif /* NT_ASSERT_MODE == NT_ASSERT_FULL */

/* ---- A field declared inside a modal paints its text ABOVE the panel. Caret, selection and the text
 *      wrapper are floating children; while floating zIndex was global they sorted into band 0 and the
 *      whole line drew under the modal backdrop. ---- */
static void test_field_text_above_modal_band(void) {
    char buf[32] = "abc";
    nt_ui_modal_style_t mst = nt_ui_modal_style_defaults();
    mst.ease_speed = 0.0F;

    ui_fx_frame_begin(s_fx.ctx, NULL);
    nt_ui_modal_open(s_fx.ctx, 0x1F0001U);
    if (nt_ui_modal_begin(s_fx.ctx, 0x1F0001U, &mst, NULL)) {
        CLAY({.id = CLAY_ID("modal_panel"), .layout = {.sizing = {CLAY_SIZING_FIXED(400.0F), CLAY_SIZING_FIXED(200.0F)}}, .backgroundColor = {10, 10, 10, 255}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("modal_field"), buf, sizeof buf, &s_props, &s_style, &s_field_decl, true, NULL);
        }
        nt_ui_modal_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);

    int32_t text_at = -1;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length && text_at < 0; ++i) {
        if (s_fx.ctx->frozen_cmds.internalArray[i].commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
            text_at = i;
        }
    }
    /* By id: the field's caret is a floating RECTANGLE in the same band. */
    const Clay_RenderCommand *panel = ui_fx_find_rect(s_fx.ctx, CLAY_ID("modal_panel").id);
    TEST_ASSERT_TRUE_MESSAGE(text_at >= 0, "the field must emit its text");
    TEST_ASSERT_NOT_NULL_MESSAGE(panel, "the modal panel must emit its background");
    const int32_t panel_at = (int32_t)(panel - s_fx.ctx->frozen_cmds.internalArray);
    TEST_ASSERT_TRUE_MESSAGE(text_at > panel_at, "field text must paint AFTER the modal panel, not under it");
}

#define BASE_FIELD 0x1F0101U
#define MODAL_FIELD 0x1F0102U
#define FIELD_MODAL 0x1F0103U

/* One frame: a field in the base UI, then the modal, whatever its open state, holding a second field. */
static bool modal_field_frame_decl(const nt_pointer_t *p, float ease, char *base_buf, char *modal_buf);
/* As modal_field_frame_decl, the game opening or closing the modal first. */
static bool modal_field_frame(const nt_pointer_t *p, bool open, float ease, char *base_buf, char *modal_buf) {
    if (open) {
        nt_ui_modal_open(s_fx.ctx, FIELD_MODAL);
    } else {
        nt_ui_close(s_fx.ctx, FIELD_MODAL);
    }
    return modal_field_frame_decl(p, ease, base_buf, modal_buf);
}

static bool modal_field_frame_decl(const nt_pointer_t *p, float ease, char *base_buf, char *modal_buf) {
    ui_fx_frame_begin(s_fx.ctx, p);
    CLAY({.id = CLAY_ID("base_root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        (void)nt_ui_input_text(s_fx.ctx, NULL, 0, BASE_FIELD, base_buf, 32U, &s_props, &s_style, &s_field_decl, true, NULL);
    }
    nt_ui_modal_style_t mst = nt_ui_modal_style_defaults();
    mst.ease_speed = ease;
    mst.flags |= NT_UI_MODAL_LISTEN_ESC;
    const bool visible = nt_ui_modal_begin(s_fx.ctx, FIELD_MODAL, &mst, NULL);
    if (visible) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(400.0F), CLAY_SIZING_FIXED(200.0F)}}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, MODAL_FIELD, modal_buf, 32U, &s_props, &s_style, &s_field_decl, true, NULL);
        }
        nt_ui_modal_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
    return visible;
}

/* Taps the modal's field (press and release in one frame). */
static void tap_modal_field(bool open, float ease, char *a, char *b) {
    const nt_ui_bbox_t fb = nt_ui_get_bbox(s_fx.ctx, MODAL_FIELD);
    TEST_ASSERT_TRUE(fb.found);
    nt_pointer_t tap = ui_fx_pointer(fb.x + 10.0F, fb.y + 10.0F, false, true, true);
    tap.type = NT_POINTER_TOUCH;
    (void)modal_field_frame(&tap, open, ease, a, b);
}

/* ---- A closing modal only paints its fade: its field loses focus and takes no tap while it fades. ---- */
static void test_closing_modal_is_inert(void) {
    char a[32] = "base";
    char b[32] = "modal";
    for (int f = 0; f < 90; ++f) { /* fully open: the eased panel stops moving */
        (void)modal_field_frame(&IDLE_PTR, true, 8.0F, a, b);
    }
    tap_modal_field(true, 8.0F, a, b);
    (void)modal_field_frame(&IDLE_PTR, true, 8.0F, a, b);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, MODAL_FIELD));
    (void)modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    (void)modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, MODAL_FIELD), "a field in a closing modal loses focus");
    tap_modal_field(false, 8.0F, a, b);
    const bool visible = modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    TEST_ASSERT_TRUE_MESSAGE(visible, "the modal still fades");
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, MODAL_FIELD), "a closing modal's field takes no tap");
}

/* ---- Tab from a base field skips the field of a modal that is fading out: it is inert, no Tab stop. ---- */
static void test_tab_skips_a_closing_modal(void) {
    char a[32] = "base";
    char b[32] = "modal";
    for (int f = 0; f < 90; ++f) {
        (void)modal_field_frame(&IDLE_PTR, true, 8.0F, a, b);
    }
    (void)modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    (void)modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    const nt_ui_bbox_t fb = nt_ui_get_bbox(s_fx.ctx, BASE_FIELD);
    TEST_ASSERT_TRUE(fb.found);
    nt_pointer_t tap = ui_fx_pointer(fb.x + 10.0F, fb.y + 10.0F, false, true, true);
    tap.type = NT_POINTER_TOUCH;
    (void)modal_field_frame(&tap, false, 8.0F, a, b);
    (void)modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, BASE_FIELD));
    nt_input_feed(nt_test_key(NT_KEY_TAB, true));
    (void)modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    nt_input_feed(nt_test_key(NT_KEY_TAB, false));
    const bool visible = modal_field_frame(&IDLE_PTR, false, 8.0F, a, b);
    TEST_ASSERT_TRUE_MESSAGE(visible, "the modal still fades");
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, BASE_FIELD), "Tab wraps to the base field, past the inert one");
}

// #region keyboard context and blur
/* A focused chat field, then a press on the world (no target): the press frame's keys stay the field's, and the
 * game has the keyboard from the next frame. */
static void test_world_press_blurs_the_focused_field(void) {
    char buf[32] = {0};
    const uint32_t id = nt_ui_id("chat");
    warmup_focus(id, buf, sizeof buf);
    (void)field_frame(&IDLE_PTR, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_TRUE(nt_ui_wants_keyboard(s_fx.ctx));
    nt_pointer_t world = ui_fx_pointer(700.0F, 500.0F, true, true, false);
    (void)field_frame(&world, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "a first press off the field unfocuses it at begin");
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_wants_keyboard(s_fx.ctx), "the press frame's keys stay with the owner fixed at begin");
    world = ui_fx_pointer(700.0F, 500.0F, false, false, true);
    (void)field_frame(&world, id, buf, sizeof buf, true, NULL);
    TEST_ASSERT_FALSE(nt_ui_input_focused(s_fx.ctx, id));
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_wants_keyboard(s_fx.ctx), "the keys are the game's after a world press");
}

/* A focused field in a list: a drag that starts on the list keeps the focus; a tap on the list blurs it on the
 * tap's release, not on its press. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_list_drag_keeps_focus_and_a_tap_blurs(void) {
    char buf[32] = "hello";
    const uint32_t id = 0x1F00D04U;
    const float fx = IN_X + 50.0F;
    const float fy = IN_Y + (IN_H * 0.5F);
    nt_pointer_t p = ui_fx_pointer(fx, fy, false, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, fy, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, fy, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));

    const float ly = IN_Y + 150.0F; /* the list's empty area under the field */
    p = ui_fx_pointer(fx, ly, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, ly - 40.0F, true, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_EQUAL_UINT32(CLAY_ID("list").id, nt_ui_test_capture_active_id(s_fx.ctx, 0U));
    p = ui_fx_pointer(fx, ly - 40.0F, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "a list drag keeps the focus");
    for (int f = 0; f < 60; ++f) {
        p = ui_fx_pointer(fx, ly, false, false, false);
        field_in_scroll_frame(&p, id, buf, sizeof buf); /* the fling settles */
    }

    p = ui_fx_pointer(fx, ly, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "a press the list may still take keeps the focus");
    p = ui_fx_pointer(fx, ly, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "the tap's release blurs the field");
}

/* A focused field in a list: a tap on the list whose release is cancelled is no tap, so the field keeps the focus. */
static void test_cancelled_list_tap_keeps_focus(void) {
    char buf[32] = "hello";
    const uint32_t id = 0x1F00D06U;
    const float fx = IN_X + 50.0F;
    const float fy = IN_Y + (IN_H * 0.5F);
    nt_pointer_t p = ui_fx_pointer(fx, fy, false, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, fy, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, fy, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
    const float ly = IN_Y + 150.0F; /* the list's empty area under the field */
    p = ui_fx_pointer(fx, ly, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, ly, false, false, true);
    p.cancelled = true;
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "a cancelled release blurs nothing");
}

/* A focused field in a list: a press on a horizontal slider row the list may still take keeps the focus; once the
 * row's own drag takes it, the field loses focus as on any press off it. */
static void test_slider_drag_in_a_list_blurs_the_field(void) {
    char buf[32] = "hello";
    const uint32_t id = 0x1F00D05U;
    const float fx = IN_X + 50.0F;
    const float fy = IN_Y + (IN_H * 0.5F);
    s_list_x_row = true;
    nt_pointer_t p = ui_fx_pointer(fx, fy, false, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, fy, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    p = ui_fx_pointer(fx, fy, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));

    const float ry = IN_Y + 60.0F; /* the row under the field */
    p = ui_fx_pointer(fx, ry, true, true, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "a press the list may still take keeps the focus");
    p = ui_fx_pointer(fx + 40.0F, ry, true, false, false);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_EQUAL_UINT32(CLAY_ID("x_row").id, nt_ui_test_capture_active_id(s_fx.ctx, 0U));
    p = ui_fx_pointer(fx + 40.0F, ry, false, false, true);
    field_in_scroll_frame(&p, id, buf, sizeof buf);
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "the row's own drag blurs the field");
}

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena2[NT_UI_TEST_ARENA_SIZE];
#define KEYS_POPUP 0x6B0001U

/* One frame of two contexts, one input poll: s_fx.ctx holds a field, `other` a popup the game opens when `open`.
 * The game begins the front context first and passes the back one no_keys = nt_ui_wants_keyboard(front); `other`
 * sees only an idle pointer, as a game hiding a pointer from the context behind. */
static void two_ctx_frame(nt_ui_context_t *other, bool other_front, const nt_pointer_t *p, uint32_t id, char *buf, bool open) {
    nt_input_poll();
    bool front_keys = false;
    for (int k = 0; k < 2; ++k) {
        if ((k == 0) == other_front) {
            nt_ui_begin(other, UI_FX_DESC(UI_FX_VIEW_W, UI_FX_VIEW_H, .dt = UI_FX_DT, .pointers = &IDLE_PTR, .pointer_count = 1U, .no_keys = front_keys));
            front_keys = nt_ui_wants_keyboard(other);
            if (open) {
                nt_ui_popup_open(other, KEYS_POPUP);
            }
            nt_ui_popup_style_t ps = nt_ui_popup_style_defaults();
            ps.ease_speed = 0.0F;
            const nt_ui_popup_anchor_t anc = {.x = 500.0F, .y = 350.0F, .prefer_side = NT_UI_POPUP_BELOW};
            if (nt_ui_popup_begin(other, KEYS_POPUP, &ps, &anc, NULL)) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(60), CLAY_SIZING_FIXED(30)}}}) {}
                nt_ui_popup_end(other);
            }
            nt_ui_end(other);
        } else {
            nt_ui_begin(s_fx.ctx, UI_FX_DESC(UI_FX_VIEW_W, UI_FX_VIEW_H, .dt = UI_FX_DT, .pointers = p, .pointer_count = 1U, .no_keys = front_keys));
            front_keys = nt_ui_wants_keyboard(s_fx.ctx);
            CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
                (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id, buf, 32U, &s_props, &s_style, &s_field_decl, true, NULL);
            }
            nt_ui_end(s_fx.ctx);
        }
    }
}

static void two_ctx_esc(nt_ui_context_t *other, bool other_front, uint32_t id, char *buf) {
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, true));
    two_ctx_frame(other, other_front, &IDLE_PTR, id, buf, false);
    nt_input_feed(nt_test_key(NT_KEY_ESCAPE, false));
    two_ctx_frame(other, other_front, &IDLE_PTR, id, buf, false);
}

/* A focused field in one context and a popup in another: the front context has the keys and the one behind gets
 * no_keys, so one Esc acts in the front context only; the back one has the keys once the front stops wanting them. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_one_esc_acts_in_one_context(void) {
    const nt_ui_create_desc_t desc = nt_ui_create_desc_defaults();
    for (int front = 0; front < 2; ++front) {
        const bool other_front = front != 0;
        nt_ui_context_t *other = nt_ui_create_context(s_arena2, sizeof s_arena2, &desc);
        TEST_ASSERT_NOT_NULL(other);
        nt_ui_set_font(other, 0U, s_fx.stub_font);
        char buf[32] = {0};
        const uint32_t id = nt_ui_id("keys_field");
        two_ctx_frame(other, other_front, &IDLE_PTR, id, buf, false);
        two_ctx_frame(other, other_front, &IDLE_PTR, id, buf, true);
        nt_pointer_t p = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
        two_ctx_frame(other, other_front, &p, id, buf, false);
        p = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), false, false, true);
        two_ctx_frame(other, other_front, &p, id, buf, false);
        two_ctx_frame(other, other_front, &IDLE_PTR, id, buf, false);
        TEST_ASSERT_TRUE(nt_ui_is_open(other, KEYS_POPUP));
        TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, id));
        TEST_ASSERT_EQUAL_MESSAGE(other_front, nt_ui_wants_keyboard(other), "the front context has the keys");
        TEST_ASSERT_EQUAL_MESSAGE(!other_front, nt_ui_wants_keyboard(s_fx.ctx), "the back one has none");
        two_ctx_esc(other, other_front, id, buf);
        if (other_front) {
            TEST_ASSERT_FALSE_MESSAGE(nt_ui_is_open(other, KEYS_POPUP), "the popup's Esc closes it");
            TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "and leaves the field behind focused");
            TEST_ASSERT_TRUE_MESSAGE(nt_ui_wants_keyboard(s_fx.ctx), "which has the keys once the popup is gone");
        } else {
            TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, id), "the field's Esc unfocuses it");
            TEST_ASSERT_TRUE_MESSAGE(nt_ui_is_open(other, KEYS_POPUP), "and leaves the popup behind open");
            TEST_ASSERT_TRUE_MESSAGE(nt_ui_wants_keyboard(other), "which has the keys once the field lets them go");
        }
        nt_ui_destroy_context(other);
    }
}

/* The soft-keyboard hint the frame declared last: the window call every focused field makes, recorded here in
 * place of the stub window backend's. */
static nt_text_input_mode_t s_hint = NT_TEXT_INPUT_TEXT;
void nt_window_set_text_input_mode(nt_text_input_mode_t mode) { s_hint = mode; }

/* One frame of two contexts, each with a field (numeric in front, email behind); each context gets its own pointer
 * and the back one no_keys = nt_ui_wants_keyboard(front). */
static void hint_frame(nt_ui_context_t *back, const nt_pointer_t *front_p, const nt_pointer_t *back_p, char *front_buf, char *back_buf) {
    nt_input_poll();
    nt_ui_input_props_t front_props = {.keyboard = NT_UI_KB_NUMERIC};
    nt_ui_input_props_t back_props = {.keyboard = NT_UI_KB_EMAIL};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(UI_FX_VIEW_W, UI_FX_VIEW_H, .dt = UI_FX_DT, .pointers = front_p, .pointer_count = 1U));
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
        (void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("front_field"), front_buf, 32U, &front_props, &s_style, &s_field_decl, true, NULL);
    }
    nt_ui_end(s_fx.ctx);
    const bool front_keys = nt_ui_wants_keyboard(s_fx.ctx);
    nt_ui_begin(back, UI_FX_DESC(UI_FX_VIEW_W, UI_FX_VIEW_H, .dt = UI_FX_DT, .pointers = back_p, .pointer_count = 1U, .no_keys = front_keys));
    CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y + 100.0F}}}) {
        (void)nt_ui_input_text(back, NULL, 0, nt_ui_id("back_field"), back_buf, 32U, &back_props, &s_style, &s_field_decl, true, NULL);
    }
    nt_ui_end(back);
}

/* A press that focuses a field sets its hint in that frame, though the field reads keys from the next one. */
static void test_keyboard_hint_on_the_focus_frame(void) {
    char buf[32] = {0};
    const nt_ui_input_props_t props = {.keyboard = NT_UI_KB_NUMERIC};
    s_hint = NT_TEXT_INPUT_TEXT;
    nt_pointer_t p = IDLE_PTR;
    for (int f = 0; f < 3; ++f) {
        if (f == 2) {
            p = ui_fx_pointer(IN_X + PAD_X + 1.0F, IN_Y + (IN_H * 0.5F), true, true, false);
        }
        ui_fx_frame_begin(s_fx.ctx, &p);
        CLAY({.id = CLAY_ID("root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = IN_X, .y = IN_Y}}}) {
            (void)nt_ui_input_text(s_fx.ctx, NULL, 0, nt_ui_id("hint_field"), buf, 32U, &props, &s_style, &s_field_decl, true, NULL);
        }
        nt_ui_end(s_fx.ctx);
    }
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, nt_ui_id("hint_field")));
    TEST_ASSERT_EQUAL_INT(NT_TEXT_INPUT_NUMERIC, s_hint);
}

/* Focused fields in two contexts: the hint is the one of the field that owns the keys, not of the last declared. */
static void test_keyboard_hint_follows_the_key_owner(void) {
    const nt_ui_create_desc_t desc = nt_ui_create_desc_defaults();
    nt_ui_context_t *back = nt_ui_create_context(s_arena2, sizeof s_arena2, &desc);
    TEST_ASSERT_NOT_NULL(back);
    nt_ui_set_font(back, 0U, s_fx.stub_font);
    char front_buf[32] = {0};
    char back_buf[32] = {0};
    const float x = IN_X + PAD_X + 1.0F;
    const float fy = IN_Y + (IN_H * 0.5F);
    const float by = fy + 100.0F;
    hint_frame(back, &IDLE_PTR, &IDLE_PTR, front_buf, back_buf);
    hint_frame(back, &IDLE_PTR, &IDLE_PTR, front_buf, back_buf);
    nt_pointer_t p = ui_fx_pointer(x, by, true, true, false);
    hint_frame(back, &IDLE_PTR, &p, front_buf, back_buf);
    p = ui_fx_pointer(x, by, false, false, true);
    hint_frame(back, &IDLE_PTR, &p, front_buf, back_buf);
    p = ui_fx_pointer(x, fy, true, true, false);
    hint_frame(back, &p, &IDLE_PTR, front_buf, back_buf);
    p = ui_fx_pointer(x, fy, false, false, true);
    hint_frame(back, &p, &IDLE_PTR, front_buf, back_buf);
    hint_frame(back, &IDLE_PTR, &IDLE_PTR, front_buf, back_buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, nt_ui_id("front_field")));
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_input_focused(back, nt_ui_id("back_field")), "the back field keeps its focus without keys");
    TEST_ASSERT_FALSE(nt_ui_wants_keyboard(back));
    TEST_ASSERT_EQUAL_INT_MESSAGE(NT_TEXT_INPUT_NUMERIC, s_hint, "the front field owns the keys, so its hint stays");
    nt_ui_destroy_context(back);
}
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_input_in_scroll_focuses_on_tap_release);
    RUN_TEST(test_input_in_scroll_drag_never_focuses);
    RUN_TEST(test_input_in_scroll_esc_during_press_stays_unfocused);
    RUN_TEST(test_input_in_scroll_cancel_in_one_poll_keeps_focus_and_value);
    RUN_TEST(test_insert_cyrillic_codepoints);
    RUN_TEST(test_backspace_one_codepoint);
    RUN_TEST(test_arrow_left_codepoint);
    RUN_TEST(test_clamp_no_split_no_oob);
    RUN_TEST(test_numeric_predicate);
    RUN_TEST(test_click_hit_test_boundary);
    RUN_TEST(test_focus_tab_esc);
    RUN_TEST(test_focus_orphan_cleared);
    RUN_TEST(test_focus_dropped_when_disabled);
    RUN_TEST(test_focused_field_wants_keyboard);
    RUN_TEST(test_submit_and_change);
    RUN_TEST(test_unfocused_ignores_chars);
    RUN_TEST(test_field_focused_mid_frame_reads_no_key);
    RUN_TEST(test_shift_select_and_collapse);
    RUN_TEST(test_shift_select_cyrillic);
    RUN_TEST(test_ctrl_a_select_all);
    RUN_TEST(test_double_click_word_select);
    RUN_TEST(test_word_select_fires_via_events);
    RUN_TEST(test_field_press_release_no_double_count);
    RUN_TEST(test_clipboard_copy_paste_roundtrip);
    RUN_TEST(test_clipboard_cut);
    RUN_TEST(test_clipboard_cut_unavailable_noop);
    RUN_TEST(test_clipboard_paste_clamp);
    RUN_TEST(test_clipboard_paste_clamp_no_split);
    RUN_TEST(test_clipboard_paste_filtered);
    RUN_TEST(test_clipboard_paste_filters_before_capacity_clamp);
    RUN_TEST(test_clipboard_paste_replaces_selection);
    RUN_TEST(test_clipboard_paste_over_selection_fills_capacity);
    RUN_TEST(test_clipboard_paste_stops_at_max_length);
    RUN_TEST(test_password_mask_render);
    RUN_TEST(test_password_buffer_and_keyboard);
    RUN_TEST(test_delete_key_right);
    RUN_TEST(test_clipboard_paste_malformed_utf8);
    RUN_TEST(test_drag_select_range);
    RUN_TEST(test_password_buffer_unchanged_after_render);
    RUN_TEST(test_style_defaults_valid);
    RUN_TEST(test_placeholder_empty_unfocused_only);
    RUN_TEST(test_key_repeat_timing);
    RUN_TEST(test_bg_art_emits_image);
    RUN_TEST(test_no_bg_art_no_image);
    RUN_TEST(test_bg_art_never_falls_back_to_a_fill);
    RUN_TEST(test_skin_focused_selected);
    RUN_TEST(test_skin_disabled_selected);
    RUN_TEST(test_skin_hover_selected);
    RUN_TEST(test_drag_abandoned_on_focus_loss);
    RUN_TEST(test_max_length_byte_cap);
    RUN_TEST(test_click_refocus_other_field);
    RUN_TEST(test_tab_skips_disabled_field);
    RUN_TEST(test_tab_does_not_replay_edit_or_submit);
    RUN_TEST(test_escape_cancels_tab_advance);
    RUN_TEST(test_press_and_tab_in_one_frame);
    RUN_TEST(test_tab_wrap_skips_disabled_first_field);
    RUN_TEST(test_scroll_responsive_width);
    RUN_TEST(test_offscreen_clip_scissor_balanced);
    RUN_TEST(test_state_speed_fades_out_to_zero);
    RUN_TEST(test_state_speed_snaps_after_a_gap);
    RUN_TEST(test_decl_border_asserts);
    RUN_TEST(test_state_speed_eases_bg_color);
    RUN_TEST(test_state_speed_oklab_midpoint);
    RUN_TEST(test_state_speed_cell_reuse);
    RUN_TEST(test_edit_step_insert_caret_on_codepoint_boundary);
    RUN_TEST(test_edit_step_backspace_across_multibyte_caret_boundary);
    RUN_TEST(test_scroll_step_caret_follow_fixed_width);
    RUN_TEST(test_field_text_above_modal_band);
    RUN_TEST(test_closing_modal_is_inert);
    RUN_TEST(test_tab_skips_a_closing_modal);
    RUN_TEST(test_release_and_press_between_frames_reach_widgets_in_order);
    RUN_TEST(test_world_press_blurs_the_focused_field);
    RUN_TEST(test_list_drag_keeps_focus_and_a_tap_blurs);
    RUN_TEST(test_cancelled_list_tap_keeps_focus);
    RUN_TEST(test_one_esc_acts_in_one_context);
    RUN_TEST(test_keyboard_hint_follows_the_key_owner);
    RUN_TEST(test_keyboard_hint_on_the_focus_frame);
    RUN_TEST(test_slider_drag_in_a_list_blurs_the_field);
    RUN_TEST(test_cancel_through_nt_input_clicks_nothing);
    RUN_TEST(test_scene_press_moved_onto_a_button_stays_the_games);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_assert_null_buffer);
    RUN_TEST(test_assert_zero_cap);
    RUN_TEST(test_assert_null_props);
    RUN_TEST(test_assert_null_style);
#endif
    return UNITY_END();
}
