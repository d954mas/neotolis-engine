/* Tooltip tests — engine-owned hover-delay reveal via popup-core WITHOUT a catcher
 * and WITHOUT a second mutating step on the target id. Driven through
 * the walker fixture + NT_TEST_ACCESS probes (no GL surface). UNITY_EXCLUDE_FLOAT: compare floats via
 * an eps helper.
 *
 * Hover model: nt_ui_query_interaction reports hovered only for a widget in the front-most arbitration
 * registry, which is populated by nt_ui_step (NOT query). A tooltip therefore attaches to an
 * INTERACTIVE target that steps itself; the tooltip read stays idempotent (query) so it never adds a
 * second mutating step on the target id. Arbitration reads the PREV-frame registry, so the
 * target is stepped each frame and the cursor needs one warm frame before hover registers. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>

#include "atlas/nt_atlas.h"
#include "clay.h"
#include "sprite_comp/nt_sprite_comp.h" /* NT_SPRITE_FLAG_FLIP_Y */
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_fx_frame.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_popup.h"
#include "ui/nt_ui_tooltip.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

#define VIEW_W 800.0F
#define VIEW_H 600.0F

#define TGT_ID 0x709001U

/* The target is a root child with no positioning, so Clay lays it out at the origin: bbox (0,0,W,H).
 * The hover pointer must land inside that real rect, not at a fictional offset. */
#define TGT_W 120.0F
#define TGT_H 30.0F

#define DT (1.0F / 60.0F)
#define DELAY 0.30F

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

static nt_ui_tooltip_style_t test_style(void) {
    nt_ui_tooltip_style_t st = nt_ui_tooltip_style_defaults();
    st.delay_secs = DELAY;
    return st;
}

/* Floats the target at the given y (a fixed bbox); the bottom-pinned case overflows downward so the
 * popup edge-flips ABOVE (caret-flip). x stays 0 so the centered tooltip stays in the viewport. */
#define TGT_BOTTOM_Y 560.0F

/* One full frame: declare the INTERACTIVE target (nt_ui_step registers it for arbitration +
 * bakes its bbox) + declare the tooltip after it; returns whether the tooltip panel was declared. */
static bool tooltip_frame_at(const nt_pointer_t *p, nt_ui_tooltip_style_t *st, bool at_bottom) {
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(VIEW_W, VIEW_H, .dt = DT, .pointers = p, .pointer_count = 1));
    if (at_bottom) {
        /* Float the target near the bottom border (mirrors the dropdown edge-flip fixture). */
        CLAY({.floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = 0.0F, .y = TGT_BOTTOM_Y}}}) {
            CLAY({.id = (Clay_ElementId){.id = TGT_ID}, .layout = {.sizing = {CLAY_SIZING_FIXED(TGT_W), CLAY_SIZING_FIXED(TGT_H)}}}) { (void)nt_ui_step(s_fx.ctx, TGT_ID, NULL); }
        }
    } else {
        CLAY({.id = (Clay_ElementId){.id = TGT_ID}, .layout = {.sizing = {CLAY_SIZING_FIXED(TGT_W), CLAY_SIZING_FIXED(TGT_H)}}}) { (void)nt_ui_step(s_fx.ctx, TGT_ID, NULL); }
    }
    const bool shown = nt_ui_tooltip(s_fx.ctx, NT_UI_DATA_LAYER(1), 2U, TGT_ID, "hint text", st);
    nt_ui_end(s_fx.ctx);
    return shown;
}

static bool tooltip_frame(const nt_pointer_t *p, nt_ui_tooltip_style_t *st) { return tooltip_frame_at(p, st, false); }

/* ---- Defaults are a valid (non-zero) style; the flat baseline declares no art/caret/border. ---- */
static void test_tooltip_defaults_valid(void) {
    nt_ui_tooltip_style_t st = nt_ui_tooltip_style_defaults();
    TEST_ASSERT_TRUE(st.delay_secs >= 0.0F);
    TEST_ASSERT_TRUE(st.font_size > 0.0F);
    TEST_ASSERT_TRUE(st.open_ease_speed == 0.0F);      /* plumbed knob; default snaps (0) */
    TEST_ASSERT_TRUE(st.slice9_scale > 0.0F);          /* never trips the slice9 walker assert */
    TEST_ASSERT_EQUAL_UINT(0U, st.panel.art.atlas.id); /* flat fallback by default (no art) */
    TEST_ASSERT_EQUAL_UINT(0U, st.caret.atlas.id);
    TEST_ASSERT_EQUAL_UINT(0U, st.border_color);
}

/* ---- Delayed reveal: the tooltip is NOT declared before delay_secs of accumulated hover and IS
 *      declared once the hover timer crosses the delay. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_tooltip_delayed_reveal(void) {
    nt_ui_tooltip_style_t st = test_style();

    /* Frame 1: pointer over the target, but the arbitration registry is empty (warm frame) -> not
     * hovered yet -> no accrual, tooltip stays hidden. */
    nt_pointer_t over = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);
    bool shown = tooltip_frame(&over, &st);
    TEST_ASSERT_FALSE(shown);

    /* Now the bbox exists; accrue hover frame by frame. ceil(DELAY/DT) frames cross the threshold. */
    const int needed = (int)ceilf(DELAY / DT);
    bool saw_reveal = false;
    for (int i = 0; i < needed + 4; ++i) {
        shown = tooltip_frame(&over, &st);
        const float hov = nt_ui_tooltip_test_hover_secs(s_fx.ctx, TGT_ID);
        if (hov < DELAY) {
            TEST_ASSERT_FALSE(shown); /* not yet past the delay -> hidden */
        } else if (shown) {
            saw_reveal = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(saw_reveal);
}

/* ---- A tooltip on a container reveals over an interactive child declared inside it and hides the first
 *      frame the pointer leaves. Only records are targets: the container's own gap counts only when the
 *      container blocks the pointer itself. ---- */
#define TGT_CHILD_ID 0x7A1D02U
static bool container_tooltip_frame(const nt_pointer_t *p, nt_ui_tooltip_style_t *st, bool block) {
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(VIEW_W, VIEW_H, .dt = DT, .pointers = p, .pointer_count = 1));
    CLAY({.id = (Clay_ElementId){.id = TGT_ID}, .layout = {.sizing = {CLAY_SIZING_FIXED(TGT_W), CLAY_SIZING_FIXED(TGT_H)}}}) {
        if (block) {
            nt_ui_block_pointer(s_fx.ctx, TGT_ID, NULL);
        }
        CLAY({.id = (Clay_ElementId){.id = TGT_CHILD_ID}, .layout = {.sizing = {CLAY_SIZING_FIXED(20), CLAY_SIZING_FIXED(TGT_H)}}}) { (void)nt_ui_step(s_fx.ctx, TGT_CHILD_ID, NULL); }
    }
    const bool shown = nt_ui_tooltip(s_fx.ctx, NT_UI_DATA_LAYER(1), 2U, TGT_ID, "hint text", st);
    nt_ui_end(s_fx.ctx);
    return shown;
}

static void test_tooltip_on_container_reveals_over_its_child(void) {
    const nt_pointer_t on_child = ui_fx_pointer(10.0F, TGT_H * 0.5F, false, false, false);
    const nt_pointer_t on_gap = ui_fx_pointer(TGT_W - 10.0F, TGT_H * 0.5F, false, false, false);
    const nt_pointer_t away = ui_fx_pointer(VIEW_W - 10.0F, VIEW_H - 10.0F, false, false, false);
    for (int block = 0; block < 2; ++block) {
        nt_ui_tooltip_style_t st = test_style();
        bool shown = false;
        for (int i = 0; i < (int)ceilf(DELAY / DT) + 4 && !shown; ++i) {
            shown = container_tooltip_frame(&on_child, &st, block != 0);
        }
        TEST_ASSERT_TRUE(shown);
        TEST_ASSERT_EQUAL(block != 0, container_tooltip_frame(&on_gap, &st, block != 0));
        TEST_ASSERT_FALSE(container_tooltip_frame(&away, &st, block != 0));
    }
}

/* ---- Hide on leave: once revealed, moving the cursor off the target resets the timer to 0 and hides
 *      the tooltip. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_tooltip_hide_on_leave(void) {
    nt_ui_tooltip_style_t st = test_style();
    nt_pointer_t over = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);

    /* Warm + accrue past the delay until revealed. */
    tooltip_frame(&over, &st);
    bool shown = false;
    for (int i = 0; i < 64; ++i) {
        shown = tooltip_frame(&over, &st);
        if (shown) {
            break;
        }
    }
    TEST_ASSERT_TRUE(shown);
    TEST_ASSERT_TRUE(nt_ui_tooltip_test_hover_secs(s_fx.ctx, TGT_ID) >= DELAY);

    /* Move the cursor far away: the timer resets to 0 and the tooltip hides this same frame. */
    nt_pointer_t away = ui_fx_pointer(VIEW_W - 10.0F, VIEW_H - 10.0F, false, false, false);
    bool shown_after = tooltip_frame(&away, &st);
    TEST_ASSERT_FALSE(shown_after);
    TEST_ASSERT_TRUE(ui_fx_float_near(nt_ui_tooltip_test_hover_secs(s_fx.ctx, TGT_ID), 0.0F, 0.0001F));
}

/* ---- No catcher: even while the tooltip is shown, popup-core declares NO
 *      catcher, so base UI stays clickable. ---- */
static void test_tooltip_declares_no_catcher(void) {
    nt_ui_tooltip_style_t st = test_style();
    nt_pointer_t over = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);

    tooltip_frame(&over, &st);
    bool shown = false;
    for (int i = 0; i < 64; ++i) {
        shown = tooltip_frame(&over, &st);
        if (shown) {
            break;
        }
    }
    TEST_ASSERT_TRUE(shown);
    TEST_ASSERT_TRUE(tooltip_frame(&over, &st)); /* the next begin reads the top the shown frame claimed */
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_wants_keyboard(s_fx.ctx), "a catcher-less tooltip claims no top");
}

/* ---- No double-mutation: the tooltip reads the target via an IDEMPOTENT query, so the game's own
 *      mutating nt_ui_step on the SAME target id sees an unperturbed capture machine. A press on
 *      the target still produces pressed_now/clicked exactly as if the tooltip were not present. ---- */
static nt_ui_interaction_t target_frame_with_tooltip(const nt_pointer_t *p, nt_ui_tooltip_style_t *st) {
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(VIEW_W, VIEW_H, .dt = DT, .pointers = p, .pointer_count = 1));
    nt_ui_interaction_t in;
    CLAY({.id = (Clay_ElementId){.id = TGT_ID}, .layout = {.sizing = {CLAY_SIZING_FIXED(TGT_W), CLAY_SIZING_FIXED(TGT_H)}}}) {
        in = nt_ui_step(s_fx.ctx, TGT_ID, NULL); /* the game's single mutating step */
    }
    (void)nt_ui_tooltip(s_fx.ctx, NT_UI_DATA_LAYER(1), 2U, TGT_ID, "hint text", st); /* idempotent read on the same id */
    nt_ui_end(s_fx.ctx);
    return in;
}

static void test_tooltip_no_double_mutation(void) {
    nt_ui_tooltip_style_t st = test_style();
    const float cx = TGT_W * 0.5F;
    const float cy = TGT_H * 0.5F;

    /* Frame 1: hover only (bake bbox + warm registry). */
    nt_pointer_t f1 = ui_fx_pointer(cx, cy, false, false, false);
    target_frame_with_tooltip(&f1, &st);

    /* Frame 2: press over the target -> pressed_now (capture latched once, not twice). */
    nt_pointer_t f2 = ui_fx_pointer(cx, cy, false, false, false);
    f2.buttons[NT_BUTTON_LEFT].is_down = true;
    f2.buttons[NT_BUTTON_LEFT].is_pressed = true;
    nt_ui_interaction_t in2 = target_frame_with_tooltip(&f2, &st);
    TEST_ASSERT_TRUE(in2.pressed_now);

    /* Frame 3: release over the target -> clicked exactly once. */
    nt_pointer_t f3 = ui_fx_pointer(cx, cy, false, false, false);
    f3.buttons[NT_BUTTON_LEFT].is_released = true;
    nt_ui_interaction_t in3 = target_frame_with_tooltip(&f3, &st);
    TEST_ASSERT_TRUE(in3.clicked);
}

/* A caret ref pre-resolved to the fixture atlas's white region (index 0) so the tooltip actually
 * declares the caret (atlas.id != 0 && region != INVALID). */
static nt_ui_tooltip_style_t caret_style(void) {
    nt_ui_tooltip_style_t st = test_style();
    st.caret = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    st.caret_size = 14U;
    return st;
}

/* Accrue hover past the delay at the given target placement; once revealed, run a few MORE frames so the
 * popup's prev-frame bbox feeds the edge-flip (frame 1 measures, frame 2 flips) before the probes read. */
static void reveal_at(nt_pointer_t *over, nt_ui_tooltip_style_t *st, bool at_bottom) {
    tooltip_frame_at(over, st, at_bottom); /* warm frame */
    bool shown = false;
    for (int i = 0; i < 64; ++i) {
        if (tooltip_frame_at(over, st, at_bottom)) {
            shown = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(shown, "tooltip never revealed");
    for (int i = 0; i < 3; ++i) {
        tooltip_frame_at(over, st, at_bottom); /* settle: popup bbox -> edge-flip side */
    }
}

/* The tooltip panel is the HIGHEST-band rectangle in the frame: the target and its label sit in the
 * base band. Returns false under panel art, where the panel emits an IMAGE and no
 * rectangle exists to carry a cornerRadius. */
static bool tooltip_panel_rect(Clay_BoundingBox *out_box, float *out_radius) {
    int32_t best = 0;
    bool found = false;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && c->zIndex > 0 && (!found || c->zIndex > best)) {
            best = c->zIndex;
            *out_box = c->boundingBox;
            *out_radius = c->renderData.rectangle.cornerRadius.topLeft;
            found = true;
        }
    }
    return found;
}

/* An image command of the given width — used to prove the art panel IS a picture, not just absent. */
static bool tooltip_image_of_width(float width, Clay_BoundingBox *out_box) {
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE && ui_fx_float_near(c->boundingBox.width, width, 0.5F)) {
            *out_box = c->boundingBox;
            return true;
        }
    }
    return false;
}

/* The caret carries no zIndex of its own, so it covers the panel only because its floating root is
 * registered later. Pin that ordering: a moved declaration or an unstable sort would bury it. */
static bool caret_paints_after_panel(float caret_size) {
    int32_t panel_at = -1;
    int32_t caret_at = -1;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && c->zIndex > 0) {
            panel_at = i;
        } else if (c->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE && ui_fx_float_near(c->boundingBox.width, caret_size, 0.5F)) {
            caret_at = i;
        }
    }
    return panel_at >= 0 && caret_at > panel_at;
}

/* The caret is the only square image of caret_size in these frames; its flip bits ride the payload. */
static bool tooltip_caret(float caret_size, Clay_BoundingBox *out_box, uint8_t *out_flip) {
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_IMAGE || !ui_fx_float_near(c->boundingBox.width, caret_size, 0.5F) || !ui_fx_float_near(c->boundingBox.height, caret_size, 0.5F)) {
            continue;
        }
        const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)c->renderData.image.imageData;
        *out_box = c->boundingBox;
        *out_flip = (p != NULL) ? p->flip_bits : 0U;
        return true;
    }
    return false;
}

/* ---- BELOW: a top-placed target leaves room beneath, so the panel attaches under it and wears its
 *      caret on the TOP edge, unflipped (the art points up natively). ---- */
static void test_tooltip_caret_below(void) {
    nt_ui_tooltip_style_t below = caret_style();
    nt_pointer_t over_top = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);
    reveal_at(&over_top, &below, false);

    Clay_BoundingBox panel = {0};
    Clay_BoundingBox caret = {0};
    uint8_t flip = 0U;
    float radius = 0.0F;
    const nt_ui_bbox_t target = nt_ui_get_bbox(s_fx.ctx, TGT_ID);
    TEST_ASSERT_TRUE(target.found);
    TEST_ASSERT_TRUE(tooltip_panel_rect(&panel, &radius));
    TEST_ASSERT_TRUE_MESSAGE(ui_fx_float_near(panel.y, target.y + target.height, 0.5F), "BELOW attaches the panel's top edge to the target's bottom edge (CENTER would land elsewhere)");
    TEST_ASSERT_TRUE_MESSAGE(tooltip_caret((float)below.caret_size, &caret, &flip), "a resolvable caret ref must emit the caret");
    TEST_ASSERT_TRUE_MESSAGE(caret.y + caret.height <= panel.y + 0.5F, "a BELOW panel wears its caret on the TOP edge");
    TEST_ASSERT_TRUE_MESSAGE(caret_paints_after_panel((float)below.caret_size), "the caret must paint AFTER its panel");
    TEST_ASSERT_EQUAL_UINT8(0U, flip);
}

/* The caret floats on a panel declared in the same frame, so it appears with the panel's first frame. */
static void test_tooltip_caret_on_first_frame(void) {
    nt_ui_tooltip_style_t st = caret_style();
    nt_pointer_t over = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);
    bool shown = false;
    for (int i = 0; i < 64 && !shown; ++i) {
        shown = tooltip_frame_at(&over, &st, false);
    }
    TEST_ASSERT_TRUE_MESSAGE(shown, "tooltip never revealed");
    Clay_BoundingBox caret = {0};
    uint8_t flip = 0U;
    TEST_ASSERT_TRUE(tooltip_caret((float)st.caret_size, &caret, &flip));
}

/* ---- ABOVE: a bottom-pinned target forces the edge-flip, so the panel attaches over it and the caret
 *      moves to the BOTTOM edge pointing down (FLIP_Y). ---- */
static void test_tooltip_caret_above_on_flip(void) {
    nt_ui_tooltip_style_t above = caret_style();
    nt_pointer_t over_bottom = ui_fx_pointer(TGT_W * 0.5F, TGT_BOTTOM_Y + (TGT_H * 0.5F), false, false, false);
    reveal_at(&over_bottom, &above, true);

    Clay_BoundingBox panel = {0};
    Clay_BoundingBox caret = {0};
    uint8_t flip = 0U;
    float radius = 0.0F;
    const nt_ui_bbox_t target = nt_ui_get_bbox(s_fx.ctx, TGT_ID);
    TEST_ASSERT_TRUE(target.found);
    TEST_ASSERT_TRUE(tooltip_panel_rect(&panel, &radius));
    TEST_ASSERT_TRUE_MESSAGE(ui_fx_float_near(panel.y + panel.height, target.y, 0.5F), "ABOVE attaches the panel's bottom edge to the target's top edge");
    TEST_ASSERT_TRUE(tooltip_caret((float)above.caret_size, &caret, &flip));
    TEST_ASSERT_TRUE_MESSAGE(caret.y >= panel.y + panel.height - 0.5F, "an ABOVE panel wears its caret on the BOTTOM edge");
    TEST_ASSERT_EQUAL_UINT8((uint8_t)NT_SPRITE_FLAG_FLIP_Y, flip);
}

/* ---- Panel art path drops cornerRadius (IMAGE bg can't round, same rule as dropdown/menu/tabbar): with
 *      a resolvable panel.art ref the panel uses art and applies NO cornerRadius even when corner_radius
 *      is set; the flat fallback (no art) keeps its rounded rect. ---- */
static void test_tooltip_panel_art_no_corner_radius(void) {
    /* Flat fallback first, so its rectangle gives the panel size the art run must reproduce. */
    Clay_BoundingBox panel = {0};
    float radius = 0.0F;
    nt_ui_tooltip_style_t flat = test_style();
    flat.corner_radius = 8U;
    nt_pointer_t over_flat = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);
    reveal_at(&over_flat, &flat, false);
    TEST_ASSERT_TRUE_MESSAGE(tooltip_panel_rect(&panel, &radius), "the flat panel must emit its rounded rectangle");
    TEST_ASSERT_TRUE(ui_fx_float_near(radius, 8.0F, 0.0001F));
    const float panel_w = panel.width;

    /* Art path, same text and padding: the panel becomes an IMAGE of the same width, and an image has no
     * rectangle to round — which is WHY corner_radius cannot apply, not merely that it was zeroed. */
    nt_ui_tooltip_style_t art = test_style();
    art.panel = (nt_ui_bg_t){nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH), 0xFFFFFFFFU};
    art.corner_radius = 8U; /* set but MUST be ignored under art */
    nt_pointer_t over_art = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);
    reveal_at(&over_art, &art, false);
    Clay_BoundingBox art_panel = {0};
    TEST_ASSERT_TRUE_MESSAGE(tooltip_image_of_width(panel_w, &art_panel), "the art panel must ship as an image of the panel's size");
    TEST_ASSERT_FALSE_MESSAGE(tooltip_panel_rect(&panel, &radius), "and emit no rectangle, so there is nothing to round");
}

/* ---- A transparent panel art stays art: its tint reaches the payload and no fill replaces it. ---- */
static void test_tooltip_transparent_panel_art_draws_no_fill(void) {
    nt_ui_tooltip_style_t st = test_style();
    st.panel = (nt_ui_bg_t){nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH), 0x00FFFFFFU};
    nt_pointer_t over = ui_fx_pointer(TGT_W * 0.5F, TGT_H * 0.5F, false, false, false);
    reveal_at(&over, &st, false);
    Clay_BoundingBox box = {0};
    float radius = 0.0F;
    TEST_ASSERT_FALSE(tooltip_panel_rect(&box, &radius));
    uint32_t images = 0;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE) {
            TEST_ASSERT_EQUAL_HEX32(0x00FFFFFFU, ((const nt_ui_image_payload_t *)c->renderData.image.imageData)->color_packed);
            images++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1U, images);
}

/* ---- The timer cell uses a SALTED id distinct from the target id (no aliasing of the target's own
 *      state). ---- */
static void test_tooltip_timer_id_salted(void) {
    TEST_ASSERT_NOT_EQUAL_UINT32(TGT_ID, nt_ui_tooltip_test_timer_id(TGT_ID));
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, nt_ui_tooltip_test_timer_id(TGT_ID));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_tooltip_defaults_valid);
    RUN_TEST(test_tooltip_delayed_reveal);
    RUN_TEST(test_tooltip_hide_on_leave);
    RUN_TEST(test_tooltip_on_container_reveals_over_its_child);
    RUN_TEST(test_tooltip_declares_no_catcher);
    RUN_TEST(test_tooltip_no_double_mutation);
    RUN_TEST(test_tooltip_caret_on_first_frame);
    RUN_TEST(test_tooltip_caret_below);
    RUN_TEST(test_tooltip_caret_above_on_flip);
    RUN_TEST(test_tooltip_panel_art_no_corner_radius);
    RUN_TEST(test_tooltip_transparent_panel_art_draws_no_fill);
    RUN_TEST(test_tooltip_timer_id_salted);
    return UNITY_END();
}
