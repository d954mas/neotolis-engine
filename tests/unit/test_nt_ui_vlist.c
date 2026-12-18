/* Virtualized-list clipper tests.
 *
 * Pure window math (mid-scroll range, edge clamp, degenerate/bounds-safety) drives the
 * NT_TEST_ACCESS probe — no Clay frame needed. Recycle-id stability/distinctness uses the
 * pure fmix. Full-frame cases declare a real vlist and read back the layout: spacers size
 * the content to count*extent, exactly one scroll/clip is registered, and the axis selects
 * the layout direction. UNITY_EXCLUDE_FLOAT: compare via eps. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "core/nt_assert.h"
#include "memory/nt_mem_scratch.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_scroll.h"
#include "ui/nt_ui_state.h"
#include "ui/nt_ui_vlist.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

static bool s_rv_hard_edge; /* reveal tests: rubber_band_c 0 */

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
    s_rv_hard_edge = false;
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

/* ---- (a) windowing range mid-scroll: floor/ceil math over a representative offset ---- */
static void test_vlist_window_midscroll(void) {
    /* pos is Clay's negative-down childOffset: scrolled 200px down over 40px rows. */
    nt_ui_vlist_range_t r = nt_ui_vlist_test_window(-200.0F, 200.0F, 40.0F, 100U, 0);
    /* first = floor(200/40) = 5; visible = ceil(200/40)+1 = 6; last = 5+6-1 = 10. */
    TEST_ASSERT_EQUAL_UINT32(5U, r.first);
    TEST_ASSERT_EQUAL_UINT32(10U, r.last);

    /* Overscan widens both sides by `overscan` rows. */
    r = nt_ui_vlist_test_window(-200.0F, 200.0F, 40.0F, 100U, 2);
    TEST_ASSERT_EQUAL_UINT32(3U, r.first); /* 5 - 2 */
    TEST_ASSERT_EQUAL_UINT32(12U, r.last); /* 3 + (6+4) - 1 */
}

/* ---- (b) edge clamp: top, fully-scrolled, sub-viewport ---- */
static void test_vlist_window_edge_clamp(void) {
    /* Top: pos 0 -> first 0. */
    nt_ui_vlist_range_t r = nt_ui_vlist_test_window(0.0F, 200.0F, 40.0F, 100U, 0);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);

    /* Fully scrolled (content 4000, viewport 200 -> max offset -3800): last clamps to count-1. */
    r = nt_ui_vlist_test_window(-3800.0F, 200.0F, 40.0F, 100U, 0);
    TEST_ASSERT_EQUAL_UINT32(99U, r.last);

    /* Sub-viewport: content (3*40=120) < viewport 200 -> whole list visible. */
    r = nt_ui_vlist_test_window(0.0F, 200.0F, 40.0F, 3U, 0);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_EQUAL_UINT32(2U, r.last);
}

/* ---- (c) degenerate inputs (bounds-safety, no-assert path) ---- */
static void test_vlist_window_degenerate_safe(void) {
    /* count == 0 -> empty window (first > last); a `for (i<=last)` loop never runs. */
    nt_ui_vlist_range_t r = nt_ui_vlist_test_window(-100.0F, 200.0F, 40.0F, 0U, 0);
    TEST_ASSERT_TRUE(r.first > r.last);

    /* item_extent <= 0 -> safe single in-range item, no div-by-zero. */
    r = nt_ui_vlist_test_window(-100.0F, 200.0F, 0.0F, 100U, 0);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_EQUAL_UINT32(0U, r.last);
    r = nt_ui_vlist_test_window(-100.0F, 200.0F, -5.0F, 100U, 0);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_EQUAL_UINT32(0U, r.last);

    /* viewport <= 0 -> safe single item. */
    r = nt_ui_vlist_test_window(0.0F, 0.0F, 40.0F, 100U, 0);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_EQUAL_UINT32(0U, r.last);

    /* NaN pos -> coerced to top, last stays in range. */
    r = nt_ui_vlist_test_window(NAN, 200.0F, 40.0F, 100U, 0);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_TRUE(r.last <= 99U);

    /* Absurd overscan never produces first > last (non-empty) nor last > count-1. */
    r = nt_ui_vlist_test_window(-3800.0F, 200.0F, 40.0F, 100U, 1000000);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_EQUAL_UINT32(99U, r.last);
    TEST_ASSERT_TRUE(r.first <= r.last);
}

/* ---- (c2) non-positive / NaN stride: safe window -> zero spacers ----
 * A degenerate item_extent reaches the probe as a stride <= 0 (begin clamps it to safe_extent=0); the
 * window collapses to {0,0}, so both spacers are 0 -- never a negative or NaN FIXED spacer. */
static void test_vlist_window_bad_stride_safe(void) {
    /* A non-positive stride (e.g. -10) -> safe single in-range item, never negative. */
    nt_ui_vlist_range_t r = nt_ui_vlist_test_window(-100.0F, 200.0F, -10.0F, 100U, 2);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_EQUAL_UINT32(0U, r.last);
    /* NaN stride -> same safe collapse (the !(x > 0) guard also rejects NaN). */
    r = nt_ui_vlist_test_window(-100.0F, 200.0F, NAN, 100U, 2);
    TEST_ASSERT_EQUAL_UINT32(0U, r.first);
    TEST_ASSERT_EQUAL_UINT32(0U, r.last);
}

/* ---- (c3) huge count: int64 window math keeps first/last in [0, count-1] (no long overflow) ----
 * `long` is 32-bit on Windows (LLP64) and WASM (ILP32), so a count near UINT32_MAX with a deep scroll
 * or a large overscan would wrap a `long` intermediate and break the "last never exceeds count-1"
 * contract. The int64 locals keep every clamp honest. */
static void test_vlist_window_huge_count(void) {
    const uint32_t count = 0xFFFFFFF0U; /* ~4.29e9, well past INT32_MAX */
    /* Deep scroll + large overscan: the window must clamp into range with last >= first. */
    nt_ui_vlist_range_t r = nt_ui_vlist_test_window(-1.0e9F, 200.0F, 40.0F, count, 1000000);
    TEST_ASSERT_TRUE(r.first <= r.last);
    TEST_ASSERT_TRUE(r.last <= count - 1U);
    /* Fully scrolled past the end (scrolled/extent overflows a 32-bit long): last clamps to count-1. */
    r = nt_ui_vlist_test_window(-((float)count * 40.0F), 200.0F, 40.0F, count, 8);
    TEST_ASSERT_TRUE(r.first <= r.last);
    TEST_ASSERT_EQUAL_UINT32(count - 1U, r.last);
}

/* ---- (d) per-id stability / distinctness / no adjacent-base collision (window <= ring) ---- */
static void test_vlist_item_id_recycle(void) {
    const uint32_t base = 0x7711U;
    const uint32_t ring = 512U; /* > 256 so the 0..255 indices below map to distinct slots */
    /* Stable across calls (== across frames, since it is pure). */
    TEST_ASSERT_EQUAL_UINT32(nt_ui_vlist_item_id_of(base, 42U, ring), nt_ui_vlist_item_id_of(base, 42U, ring));

    /* Distinct per index + always nonzero, over a wide window (all within one ring). */
    for (uint32_t i = 0U; i < 256U; ++i) {
        const uint32_t id_i = nt_ui_vlist_item_id_of(base, i, ring);
        TEST_ASSERT_NOT_EQUAL_UINT32(0U, id_i);
        for (uint32_t j = i + 1U; j < 256U; ++j) {
            TEST_ASSERT_NOT_EQUAL_UINT32(id_i, nt_ui_vlist_item_id_of(base, j, ring));
        }
    }

    /* The additive-collision case the fmix exists to avoid: id_of(b, k+1) != id_of(b+1, k)
     * for adjacent bases/indices (additive base+index would alias these). */
    for (uint32_t b = base; b < base + 32U; ++b) {
        for (uint32_t k = 0U; k < 32U; ++k) {
            TEST_ASSERT_NOT_EQUAL_UINT32(nt_ui_vlist_item_id_of(b, k + 1U, ring), nt_ui_vlist_item_id_of(b + 1U, k, ring));
        }
    }
}

/* ---- (d2) ring recycle: index and index+ring share a slot/id; one window stays distinct ---- */
static void test_vlist_item_id_ring(void) {
    const uint32_t base = 0x1234U;
    const uint32_t ring = 64U;
    /* index and index+ring (and +2*ring) fold onto the same slot -> identical id (frame-stable recycle). */
    for (uint32_t i = 0U; i < 200U; ++i) {
        const uint32_t id_i = nt_ui_vlist_item_id_of(base, i, ring);
        TEST_ASSERT_EQUAL_UINT32(id_i, nt_ui_vlist_item_id_of(base, i + ring, ring));
        TEST_ASSERT_EQUAL_UINT32(id_i, nt_ui_vlist_item_id_of(base, i + (2U * ring), ring));
    }
    /* Within a single ring (one window) every slot is distinct -> no DUPLICATE_ID across visible rows. */
    for (uint32_t i = 0U; i < ring; ++i) {
        for (uint32_t j = i + 1U; j < ring; ++j) {
            TEST_ASSERT_NOT_EQUAL_UINT32(nt_ui_vlist_item_id_of(base, i, ring), nt_ui_vlist_item_id_of(base, j, ring));
        }
    }
    /* ring<=1 disables recycling: slot == index (every index distinct, never folds). */
    TEST_ASSERT_NOT_EQUAL_UINT32(nt_ui_vlist_item_id_of(base, 0U, 1U), nt_ui_vlist_item_id_of(base, 1U, 1U));
    TEST_ASSERT_NOT_EQUAL_UINT32(nt_ui_vlist_item_id_of(base, 5U, 0U), nt_ui_vlist_item_id_of(base, 5U + 64U, 0U));
}

/* ---- Full-frame fixture: a 200x200 vlist over `count` rows of `extent`. ---- */
#define VL_ID 0x5111C17U
#define VL_VIEW 200.0F
#define VL_RING (nt_ui_vlist_style_defaults().id_ring) /* default-style recycle modulus (matches vlist_frame) */
#define VL_SCRL_TAG NT_UI_STATE_TAG('s', 'c', 'r', 'l')

static nt_ui_vlist_range_t vlist_frame(nt_ui_axis_t axis, uint32_t count, float extent) {
    nt_ui_vlist_range_t r = {1U, 0U};
    nt_pointer_t p = {0};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("root"), .layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}}) {
        nt_ui_vlist_style_t st = nt_ui_vlist_style_defaults();
        const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}};
        r = nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, count, extent, axis, &st, &decl);
        for (uint32_t i = r.first; i <= r.last && i < count; ++i) {
            const uint32_t iid = nt_ui_vlist_item_id(s_fx.ctx, i);
            const Clay_Sizing rs = (axis == NT_UI_AXIS_X) ? (Clay_Sizing){CLAY_SIZING_FIXED(extent), CLAY_SIZING_GROW(0)} : (Clay_Sizing){CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(extent)};
            CLAY({.id = (Clay_ElementId){.id = iid}, .layout = {.sizing = rs}}) {}
        }
        nt_ui_vlist_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
    return r;
}

/* ---- reveal: a 200 px list, gap 4, rows of `extent` (stride extent + 4), instant ease; padding 8 before and 20
 * after the rows down, 12 and 24 across ---- */

static float reveal_list_frame(nt_ui_axis_t axis, uint32_t count, float extent) {
    nt_pointer_t p = {0};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("root"), .layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}}) {
        nt_ui_vlist_style_t st = nt_ui_vlist_style_defaults();
        st.scroll.wheel_ease_speed = 0.0F;
        st.gap = 4.0F;
        if (s_rv_hard_edge) {
            st.scroll.rubber_band_c = 0.0F;
        }
        const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}, .padding = {.left = 12, .right = 24, .top = 8, .bottom = 20}}};
        const nt_ui_vlist_range_t r = nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, count, extent, axis, &st, &decl);
        for (uint32_t i = r.first; i <= r.last && i < count; ++i) {
            const Clay_Sizing rs = (axis == NT_UI_AXIS_X) ? (Clay_Sizing){CLAY_SIZING_FIXED(extent), CLAY_SIZING_GROW(0)} : (Clay_Sizing){CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(extent)};
            CLAY({.id = (Clay_ElementId){.id = nt_ui_vlist_item_id(s_fx.ctx, i)}, .layout = {.sizing = rs}}) {}
        }
        nt_ui_vlist_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
    const nt_ui_scroll_state_t *sc = (const nt_ui_scroll_state_t *)nt_ui_state_find(s_fx.ctx, VL_ID);
    return sc->pos[(axis == NT_UI_AXIS_X) ? 0 : 1];
}

static bool reveal_waiting(void) {
    const nt_ui_scroll_state_t *sc = (const nt_ui_scroll_state_t *)nt_ui_state_find(s_fx.ctx, VL_ID);
    return (sc->flags & (NT_UI_SCROLL_FLAG_REVEAL | NT_UI_SCROLL_FLAG_REVEAL_ROW)) != 0U;
}

/* A row by index on either axis, padding and gap in the stride: asked before the list exists it waits for the
 * list's layout, then lands the next frame; asked before begin it lands that frame. 100 rows of 40: row r spans
 * [lead + 44 r, lead + 44 r + 40) of a lead + 4396 + trail px content, so the last offset is that less the view. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) — inflated by the TEST_ASSERT macro expansion
static void test_vlist_reveal_row(void) {
    static const nt_ui_axis_t k_axes[] = {NT_UI_AXIS_Y, NT_UI_AXIS_X};
    for (uint32_t k = 0; k < 2U; ++k) {
        const nt_ui_axis_t ax = k_axes[k];
        const float lead = (ax == NT_UI_AXIS_X) ? 12.0F : 8.0F;
        const float last = lead + 4396.0F + ((ax == NT_UI_AXIS_X) ? 24.0F : 20.0F) - 200.0F;
        ui_walker_fixture_shutdown(&s_fx);
        ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
        nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 50U, NT_UI_REVEAL_NEAREST, 0.0F);
        TEST_ASSERT_TRUE(fabsf(reveal_list_frame(ax, 100U, 40.0F)) < 0.001F); /* no layout yet */
        TEST_ASSERT_TRUE(reveal_waiting());
        TEST_ASSERT_TRUE(fabsf(reveal_list_frame(ax, 100U, 40.0F) + (lead + 2040.0F)) < 0.5F); /* row 50's end at the far edge */
        TEST_ASSERT_TRUE(!reveal_waiting());
        const nt_ui_bbox_t row = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 50U, VL_RING));
        const nt_ui_bbox_t view = nt_ui_get_bbox(s_fx.ctx, VL_ID);
        const float row_end = (ax == NT_UI_AXIS_X) ? row.x + row.width : row.y + row.height;
        const float view_end = (ax == NT_UI_AXIS_X) ? view.x + view.width : view.y + view.height;
        TEST_ASSERT_TRUE(row.found && fabsf(row_end - view_end) < 0.5F);

        nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 10U, NT_UI_REVEAL_CENTER, 0.0F);
        TEST_ASSERT_TRUE(fabsf(reveal_list_frame(ax, 100U, 40.0F) + (lead + 360.0F)) < 0.5F); /* row 10 centered */
        nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 99U, NT_UI_REVEAL_CENTER, 0.0F);                  /* centered past the content's end: the last offset */
        TEST_ASSERT_TRUE(fabsf(reveal_list_frame(ax, 100U, 40.0F) + last) < 0.5F);
        nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 0U, NT_UI_REVEAL_NEAREST, 0.0F); /* behind: row 0's start at the near edge */
        TEST_ASSERT_TRUE(fabsf(reveal_list_frame(ax, 100U, 40.0F) + lead) < 0.5F);
        nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 500U, NT_UI_REVEAL_NEAREST, 0.0F); /* past the end: the last row */
        TEST_ASSERT_TRUE(fabsf(reveal_list_frame(ax, 100U, 40.0F) + (lead + 4196.0F)) < 0.5F);
    }
}

/* Rows need no layout: a reveal asked with the frame that grows the list lands on the row that frame. */
static void test_vlist_reveal_grown_list(void) {
    (void)reveal_list_frame(NT_UI_AXIS_Y, 10U, 40.0F);
    (void)reveal_list_frame(NT_UI_AXIS_Y, 10U, 40.0F);
    nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 80U, NT_UI_REVEAL_NEAREST, 0.0F);
    TEST_ASSERT_TRUE(fabsf(reveal_list_frame(NT_UI_AXIS_Y, 100U, 40.0F) - -3368.0F) < 0.5F); /* row 80 ends (3568) at the bottom edge */
}

/* An empty list keeps the request until it has rows. */
static void test_vlist_reveal_empty_waits(void) {
    (void)reveal_list_frame(NT_UI_AXIS_Y, 0U, 40.0F);
    nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 5U, NT_UI_REVEAL_NEAREST, 0.0F);
    (void)reveal_list_frame(NT_UI_AXIS_Y, 0U, 40.0F);
    TEST_ASSERT_TRUE(reveal_waiting());
    TEST_ASSERT_TRUE(fabsf(reveal_list_frame(NT_UI_AXIS_Y, 100U, 40.0F) - -68.0F) < 0.5F); /* row 5 ends at 268 */
}

/* A row longer than the view shows its start, also from where it shows centered. */
static void test_vlist_reveal_long_row(void) {
    (void)reveal_list_frame(NT_UI_AXIS_Y, 10U, 300.0F);
    nt_ui_scroll_state_t *sc = (nt_ui_scroll_state_t *)nt_ui_state_find(s_fx.ctx, VL_ID);
    sc->pos[1] = -970.0F; /* row 3 [920, 1220) centered */
    sc->target[1] = -970.0F;
    nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 3U, NT_UI_REVEAL_CENTER, 0.0F);
    TEST_ASSERT_TRUE(fabsf(reveal_list_frame(NT_UI_AXIS_Y, 10U, 300.0F) - -920.0F) < 0.5F); /* row 3 starts at 8 + 3 * 304 */
}

/* A count that shrinks under the offset clamps the target and the bounds that frame; the rubber band springs the
 * offset back to the new end, a hard edge clamps it that frame. */
static void test_vlist_shrink_clamps(void) {
    (void)reveal_list_frame(NT_UI_AXIS_Y, 100U, 40.0F);
    nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 99U, NT_UI_REVEAL_NEAREST, 0.0F);
    TEST_ASSERT_TRUE(fabsf(reveal_list_frame(NT_UI_AXIS_Y, 100U, 40.0F) - -4204.0F) < 0.5F);
    TEST_ASSERT_TRUE(reveal_list_frame(NT_UI_AXIS_Y, 10U, 40.0F) < -264.0F - 1.0F); /* 464 px of content: the end is -264 */
    const nt_ui_scroll_state_t *sc = (const nt_ui_scroll_state_t *)nt_ui_state_find(s_fx.ctx, VL_ID);
    TEST_ASSERT_TRUE(fabsf(sc->target[1] - -264.0F) < 0.5F);
    float pos = 0.0F;
    for (int f = 0; f < 60; ++f) {
        pos = reveal_list_frame(NT_UI_AXIS_Y, 10U, 40.0F);
    }
    TEST_ASSERT_TRUE(fabsf(pos - -264.0F) < 0.5F);

    s_rv_hard_edge = true;
    (void)reveal_list_frame(NT_UI_AXIS_Y, 100U, 40.0F);
    nt_ui_vlist_reveal(s_fx.ctx, VL_ID, 99U, NT_UI_REVEAL_NEAREST, 0.0F);
    TEST_ASSERT_TRUE(fabsf(reveal_list_frame(NT_UI_AXIS_Y, 100U, 40.0F) - -4204.0F) < 0.5F);
    pos = reveal_list_frame(NT_UI_AXIS_Y, 10U, 40.0F);
    s_rv_hard_edge = false;
    TEST_ASSERT_TRUE(fabsf(pos - -264.0F) < 0.5F);
}

/* Row 0 starts past the leading padding: a 200 px pad over 20 px rows scrolled 300 shows rows 5..14, not 15 on. */
static void test_vlist_window_after_padding(void) {
    nt_ui_vlist_range_t r = {1U, 0U};
    for (int f = 0; f < 3; ++f) {
        nt_pointer_t p = {0};
        nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
        nt_ui_vlist_style_t st = nt_ui_vlist_style_defaults();
        st.scroll.wheel_ease_speed = 0.0F;
        st.overscan = 0;
        const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}, .padding = {.top = 200}}};
        r = nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, 100U, 20.0F, NT_UI_AXIS_Y, &st, &decl);
        for (uint32_t i = r.first; i <= r.last; ++i) {
            CLAY({.id = (Clay_ElementId){.id = nt_ui_vlist_item_id(s_fx.ctx, i)}, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(20)}}}) {}
        }
        nt_ui_vlist_end(s_fx.ctx);
        nt_ui_end(s_fx.ctx);
        if (f == 0) {
            nt_ui_scroll_to(s_fx.ctx, VL_ID, 0.0F, -300.0F);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(5U, r.first);
    const nt_ui_bbox_t row5 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 5U, VL_RING));
    TEST_ASSERT_TRUE(row5.found && fabsf(row5.y - nt_ui_get_bbox(s_fx.ctx, VL_ID).y) < 0.5F); /* at the top edge */
}

/* ---- (e) both axes: the layout direction follows the axis ---- */
static void test_vlist_axis_y_layout(void) {
    /* Y list: consecutive rows stack on Y (same X). */
    vlist_frame(NT_UI_AXIS_Y, 100U, 40.0F);
    vlist_frame(NT_UI_AXIS_Y, 100U, 40.0F);
    const nt_ui_bbox_t b0 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 0U, VL_RING));
    const nt_ui_bbox_t b1 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 1U, VL_RING));
    TEST_ASSERT_TRUE(b0.found);
    TEST_ASSERT_TRUE(b1.found);
    TEST_ASSERT_TRUE(b1.y > b0.y);
    TEST_ASSERT_TRUE(fabsf(b1.x - b0.x) < 0.5F);
}

static void test_vlist_axis_x_layout(void) {
    /* X list: consecutive rows run along X (same Y). */
    vlist_frame(NT_UI_AXIS_X, 100U, 40.0F);
    vlist_frame(NT_UI_AXIS_X, 100U, 40.0F);
    const nt_ui_bbox_t b0 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 0U, VL_RING));
    const nt_ui_bbox_t b1 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 1U, VL_RING));
    TEST_ASSERT_TRUE(b0.found);
    TEST_ASSERT_TRUE(b1.found);
    TEST_ASSERT_TRUE(b1.x > b0.x);
    TEST_ASSERT_TRUE(fabsf(b1.y - b0.y) < 0.5F);
}

/* ---- (f) spacer sizing: leading+trailing make content measure count*extent ---- */
static void test_vlist_spacer_content_size(void) {
    const uint32_t count = 100U;
    const float extent = 40.0F;
    vlist_frame(NT_UI_AXIS_Y, count, extent);
    vlist_frame(NT_UI_AXIS_Y, count, extent);

    /* Raw Clay queries need the current context (nt_ui_end parks it to NULL). */
    Clay_Context *saved = Clay_GetCurrentContext();
    Clay_SetCurrentContext(s_fx.ctx->clay);
    const Clay_ScrollContainerData scd = Clay_GetScrollContainerData((Clay_ElementId){.id = VL_ID});
    Clay_SetCurrentContext(saved);
    /* Content height = leading(first*extent) + visible*extent + trailing((count-1-last)*extent) = count*extent. */
    TEST_ASSERT_TRUE(fabsf(scd.contentDimensions.height - ((float)count * extent)) < 1.0F);

    /* At rest (top) first == 0: the first row sits at the container's top edge (leading spacer = 0). */
    const nt_ui_bbox_t row0 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 0U, VL_RING));
    const nt_ui_bbox_t cont = nt_ui_get_bbox(s_fx.ctx, VL_ID);
    TEST_ASSERT_TRUE(row0.found && cont.found);
    TEST_ASSERT_TRUE(fabsf(row0.y - cont.y) < 0.5F);
    /* Each row advances by exactly `extent` (childGap 0, item_extent stride). */
    const nt_ui_bbox_t row1 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 1U, VL_RING));
    TEST_ASSERT_TRUE(row1.found);
    TEST_ASSERT_TRUE(fabsf((row1.y - row0.y) - extent) < 0.5F);
}

/* ---- (f-x) X-axis parity: content measures count*extent on WIDTH, the clip scrolls on X (not Y),
 * and rows advance along X — the "horizontal strip + scrollbar tracks the giant list" contract. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) — inflated by the TEST_ASSERT macro expansion
static void test_vlist_spacer_content_size_x(void) {
    const uint32_t count = 100U;
    const float extent = 40.0F;
    vlist_frame(NT_UI_AXIS_X, count, extent);
    vlist_frame(NT_UI_AXIS_X, count, extent);

    Clay_Context *saved = Clay_GetCurrentContext();
    Clay_SetCurrentContext(s_fx.ctx->clay);
    const Clay_ScrollContainerData scd = Clay_GetScrollContainerData((Clay_ElementId){.id = VL_ID});
    Clay_SetCurrentContext(saved);
    TEST_ASSERT_TRUE(scd.found);
    /* Content WIDTH = leading + visible + trailing = count*extent (X is the scroll axis here). */
    TEST_ASSERT_TRUE(fabsf(scd.contentDimensions.width - ((float)count * extent)) < 1.0F);
    /* The clip + its scrollbar live on X only (horizontal strip), never Y. */
    TEST_ASSERT_TRUE(scd.config.horizontal);
    TEST_ASSERT_FALSE(scd.config.vertical);

    /* At rest (left) first == 0: row 0 sits at the container's LEFT edge (leading spacer = 0). */
    const nt_ui_bbox_t row0 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 0U, VL_RING));
    const nt_ui_bbox_t cont = nt_ui_get_bbox(s_fx.ctx, VL_ID);
    TEST_ASSERT_TRUE(row0.found && cont.found);
    TEST_ASSERT_TRUE(fabsf(row0.x - cont.x) < 0.5F);
    /* Each row advances by exactly `extent` along X. */
    const nt_ui_bbox_t row1 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 1U, VL_RING));
    TEST_ASSERT_TRUE(row1.found);
    TEST_ASSERT_TRUE(fabsf((row1.x - row0.x) - extent) < 0.5F);
}

/* ---- (f-gap) gap>0 renders as childGap AND reserves scroll space: content == count*item_extent +
 * (count-1)*gap, row 0 at the container top (no phantom leading gap), rows advance by item_extent+gap. ---- */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) — inflated by the TEST_ASSERT macro expansion
static void check_vlist_gap_renders(float gap) {
    const uint32_t count = 100U;
    const float item_extent = 40.0F;
    for (int frame = 0; frame < 2; ++frame) { /* frame 1 establishes dims; frame 2 reads them back */
        nt_pointer_t p = {0};
        nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
        CLAY({.id = CLAY_ID("root"), .layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}}) {
            nt_ui_vlist_style_t st = nt_ui_vlist_style_defaults();
            st.gap = gap;
            const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}};
            const nt_ui_vlist_range_t r = nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, count, item_extent, NT_UI_AXIS_Y, &st, &decl);
            for (uint32_t i = r.first; i <= r.last && i < count; ++i) {
                const uint32_t iid = nt_ui_vlist_item_id(s_fx.ctx, i);
                CLAY({.id = (Clay_ElementId){.id = iid}, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(item_extent)}}}) {}
            }
            nt_ui_vlist_end(s_fx.ctx);
        }
        nt_ui_end(s_fx.ctx);
    }

    Clay_Context *saved = Clay_GetCurrentContext();
    Clay_SetCurrentContext(s_fx.ctx->clay);
    const Clay_ScrollContainerData scd = Clay_GetScrollContainerData((Clay_ElementId){.id = VL_ID});
    Clay_SetCurrentContext(saved);
    /* Content reserves count rows + (count-1) gaps -> the scrollbar tracks the full gapped list. */
    const float expect = ((float)count * item_extent) + ((float)(count - 1U) * gap);
    TEST_ASSERT_TRUE(fabsf(scd.contentDimensions.height - expect) < 1.0F);

    /* At rest (top) row 0 sits at the container top: no phantom gap before the first row. */
    const nt_ui_bbox_t row0 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 0U, VL_RING));
    const nt_ui_bbox_t cont = nt_ui_get_bbox(s_fx.ctx, VL_ID);
    TEST_ASSERT_TRUE(row0.found && cont.found);
    TEST_ASSERT_TRUE(fabsf(row0.y - cont.y) < 0.5F);
    /* Consecutive rows advance by item_extent + gap (the childGap renders between them). */
    const nt_ui_bbox_t row1 = nt_ui_get_bbox(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 1U, VL_RING));
    TEST_ASSERT_TRUE(row1.found);
    TEST_ASSERT_TRUE(fabsf((row1.y - row0.y) - (item_extent + gap)) < 0.5F);
}

static void test_vlist_gap_renders(void) { check_vlist_gap_renders(10.0F); }
static void test_vlist_max_gap_renders(void) { check_vlist_gap_renders((float)UINT16_MAX); }

/* ---- (g) one-clip-only: exactly one scroll container, never one per row ---- */
static void test_vlist_one_clip(void) {
    vlist_frame(NT_UI_AXIS_Y, 100U, 40.0F);
    vlist_frame(NT_UI_AXIS_Y, 100U, 40.0F);

    /* The vlist owns a single scroll keyed by VL_ID. */
    TEST_ASSERT_TRUE(nt_ui_state_has_tag(s_fx.ctx, VL_ID, VL_SCRL_TAG));
    /* Rows are NOT scroll containers (no clip-per-row). */
    TEST_ASSERT_FALSE(nt_ui_state_has_tag(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 0U, VL_RING), VL_SCRL_TAG));
    TEST_ASSERT_FALSE(nt_ui_state_has_tag(s_fx.ctx, nt_ui_vlist_item_id_of(VL_ID, 3U, VL_RING), VL_SCRL_TAG));
}

/* A too-small id ring must assert before visible rows alias a recycled slot. */
static void test_vlist_window_exceeds_ring_asserts(void) {
    nt_ui_vlist_style_t st = nt_ui_vlist_style_defaults();
    st.id_ring = 8U; /* tiny ring; the 200px viewport over 10px rows wants ~29 rows >> ring-1 */
    st.overscan = 4;
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}};
    nt_pointer_t p = {0};

    /* Frame 1 (clean): lay out VL_ID so frame 2 reads its real 200px viewport. Viewport is 0 on
     * frame 1 -> a tiny single-row window, so no assert here. */
    nt_arena_reset(&g_nt_mem_scratch);
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
    nt_ui_vlist_range_t r = nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, 1000U, 10.0F, NT_UI_AXIS_Y, &st, &decl);
    for (uint32_t i = r.first; i <= r.last && i < 1000U; ++i) {
        CLAY({.id = (Clay_ElementId){.id = nt_ui_vlist_item_id(s_fx.ctx, i)}, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(10.0F)}}}) {}
    }
    nt_ui_vlist_end(s_fx.ctx);
    nt_ui_end(s_fx.ctx);

    /* Frame 2: the oversized window now fires the assert. It fires AFTER the owned scroll clip opens,
     * so the frame is abandoned mid-tree; tearDown closes it defensively (ui_walker_fixture_shutdown). */
    nt_arena_reset(&g_nt_mem_scratch);
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
    NT_TEST_EXPECT_ASSERT((void)nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, 1000U, 10.0F, NT_UI_AXIS_Y, &st, &decl));
}

/* Recycling bounds distinct IDs during nested 10k-row scroll sweeps. */
#define VL_OUTER_ID 0x0C0FFEE1U
#define VL_Y_ID 0x0C0FFEE2U
#define VL_X_ID 0x0C0FFEE3U
#define VL_BIG_COUNT 10000U
#define VL_BIG_ROW_H 34.0F
#define VL_BIG_COL_W 80.0F

static void vlist_nested_sweep_frame(float pos_y, uint32_t id_ring) {
    nt_arena_reset(&g_nt_mem_scratch); /* per-frame UI scratch (element_data/payloads), exactly like the app loop */
    nt_pointer_t p = {0};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});

    /* Pin vlist_y's offset so the window is deterministic (the state cell exists from frame 2 on).
     * pos==target==raw, vel 0, no gesture flags -> the integrator's in-bounds clamp holds it. */
    nt_ui_scroll_state_t *vs = (nt_ui_scroll_state_t *)nt_ui_state_find(s_fx.ctx, VL_Y_ID);
    if (vs != NULL) {
        vs->pos[1] = pos_y;
        vs->target[1] = pos_y;
        vs->raw[1] = pos_y;
        vs->vel[0] = 0.0F;
        vs->vel[1] = 0.0F;
        vs->flags = 0U;
    }

    nt_ui_scroll_style_t outer = nt_ui_scroll_style_defaults(); /* ALWAYS bar => a floating tree root */
    nt_ui_vlist_style_t vst = nt_ui_vlist_style_defaults();     /* owned scroll: ALWAYS bar */
    vst.id_ring = id_ring;                                      /* 0 = absolute row ids, default = recycled */
    const Clay_ElementDeclaration ydecl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}};
    const Clay_ElementDeclaration xdecl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(60.0F)}}};

    CLAY({.id = CLAY_ID("vlsweep_root"), .layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(400.0F)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        nt_ui_scroll_begin(s_fx.ctx, NULL, VL_OUTER_ID, &outer, &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}});
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 6}}) {
            const nt_ui_vlist_range_t ry = nt_ui_vlist_begin(s_fx.ctx, NULL, VL_Y_ID, VL_BIG_COUNT, VL_BIG_ROW_H, NT_UI_AXIS_Y, &vst, &ydecl);
            for (uint32_t i = ry.first; i <= ry.last && i < VL_BIG_COUNT; ++i) {
                CLAY({.id = (Clay_ElementId){.id = nt_ui_vlist_item_id(s_fx.ctx, i)}, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(VL_BIG_ROW_H)}}}) {}
            }
            nt_ui_vlist_end(s_fx.ctx);

            /* vlist_x AFTER vlist_y: its position-dependent row count shifts the container index (the repro). */
            const nt_ui_vlist_range_t rx = nt_ui_vlist_begin(s_fx.ctx, NULL, VL_X_ID, VL_BIG_COUNT, VL_BIG_COL_W, NT_UI_AXIS_X, &vst, &xdecl);
            for (uint32_t i = rx.first; i <= rx.last && i < VL_BIG_COUNT; ++i) {
                CLAY({.id = (Clay_ElementId){.id = nt_ui_vlist_item_id(s_fx.ctx, i)}, .layout = {.sizing = {CLAY_SIZING_FIXED(VL_BIG_COL_W), CLAY_SIZING_GROW(0)}}}) {}
            }
            nt_ui_vlist_end(s_fx.ctx);
        }
        nt_ui_scroll_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
}

/* Sweep vlist_y top<->bottom several times over 10k rows. */
static void vlist_nested_sweep(uint32_t id_ring) {
    const float content = (float)VL_BIG_COUNT * VL_BIG_ROW_H; /* 340000 */
    const float maxpos = -(content - VL_VIEW);                /* most-negative offset (fully scrolled) */

    /* Frame 1 establishes dims (the pin is a no-op: the state cell is created during this frame). */
    vlist_nested_sweep_frame(0.0F, id_ring);

    const int steps = 200;
    for (int rev = 0; rev < 4; ++rev) {
        for (int k = 0; k <= steps; ++k) {
            const float t = (float)k / (float)steps;
            const float frac = ((rev & 1) == 0) ? t : (1.0F - t); /* alternate sweep direction */
            vlist_nested_sweep_frame(maxpos * frac, id_ring);
        }
    }
}

static void test_vlist_nested_scroll_reversals_no_crash(void) { vlist_nested_sweep(nt_ui_vlist_style_defaults().id_ring); }

/* Without recycling, 85k distinct row ids stream through Clay's id hashmap; pruning keeps it bounded. */
static void test_vlist_no_recycle_sweep_no_crash(void) { vlist_nested_sweep(0U); }

/* Invalid gap asserts before the owned scroll opens, so the frame stays balanced. */
static void vlist_begin_with_gap_expect_assert(uint32_t root_id, float item_extent, float gap) {
    nt_ui_vlist_style_t st = nt_ui_vlist_style_defaults();
    st.gap = gap;
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}};
    nt_pointer_t p = {0};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
    CLAY({.id = (Clay_ElementId){.id = root_id}, .layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}}) {
        NT_TEST_EXPECT_ASSERT((void)nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, 100U, item_extent, NT_UI_AXIS_Y, &st, &decl));
    }
    nt_ui_end(s_fx.ctx);
}

static void test_vlist_begin_negative_gap_asserts(void) { vlist_begin_with_gap_expect_assert(nt_ui_id("badgap_neg"), 10.0F, -20.0F); }
static void test_vlist_begin_nan_gap_asserts(void) { vlist_begin_with_gap_expect_assert(nt_ui_id("badgap_nan"), 10.0F, NAN); }
static void test_vlist_begin_oversized_gap_asserts(void) { vlist_begin_with_gap_expect_assert(nt_ui_id("badgap_large"), 10.0F, 65536.0F); }

/* Negative overscan is a developer error: begin asserts. */
static void test_vlist_begin_negative_overscan_asserts(void) {
    nt_ui_vlist_style_t st = nt_ui_vlist_style_defaults();
    st.overscan = -1;
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}};
    nt_pointer_t p = {0};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F, .layout_h = 600.0F, .dt = 1.0F / 60.0F, .pointers = &p, .pointer_count = 1, .viewport = {0, 0, 800, 600}, .px_per_dp = 1.0F});
    CLAY({.id = (Clay_ElementId){.id = nt_ui_id("badoverscan")}, .layout = {.sizing = {CLAY_SIZING_FIXED(VL_VIEW), CLAY_SIZING_FIXED(VL_VIEW)}}}) {
        NT_TEST_EXPECT_ASSERT((void)nt_ui_vlist_begin(s_fx.ctx, NULL, VL_ID, 100U, 40.0F, NT_UI_AXIS_Y, &st, &decl));
    }
    nt_ui_end(s_fx.ctx);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_vlist_window_midscroll);
    RUN_TEST(test_vlist_window_edge_clamp);
    RUN_TEST(test_vlist_window_degenerate_safe);
    RUN_TEST(test_vlist_window_bad_stride_safe);
    RUN_TEST(test_vlist_window_huge_count);
    RUN_TEST(test_vlist_item_id_recycle);
    RUN_TEST(test_vlist_item_id_ring);
    RUN_TEST(test_vlist_axis_y_layout);
    RUN_TEST(test_vlist_axis_x_layout);
    RUN_TEST(test_vlist_spacer_content_size);
    RUN_TEST(test_vlist_reveal_row);
    RUN_TEST(test_vlist_reveal_grown_list);
    RUN_TEST(test_vlist_reveal_empty_waits);
    RUN_TEST(test_vlist_reveal_long_row);
    RUN_TEST(test_vlist_shrink_clamps);
    RUN_TEST(test_vlist_window_after_padding);
    RUN_TEST(test_vlist_spacer_content_size_x);
    RUN_TEST(test_vlist_gap_renders);
    RUN_TEST(test_vlist_max_gap_renders);
    RUN_TEST(test_vlist_one_clip);
    RUN_TEST(test_vlist_window_exceeds_ring_asserts);
    RUN_TEST(test_vlist_nested_scroll_reversals_no_crash);
    RUN_TEST(test_vlist_no_recycle_sweep_no_crash);
    RUN_TEST(test_vlist_begin_negative_gap_asserts);
    RUN_TEST(test_vlist_begin_nan_gap_asserts);
    RUN_TEST(test_vlist_begin_oversized_gap_asserts);
    RUN_TEST(test_vlist_begin_negative_overscan_asserts);
    return UNITY_END();
}
