/* Full word-wrap + baseline solver: break-anywhere overflow, L/C/R alignment, max-line-height
 * over asymmetric atoms. Deterministic via a glyph-free FONT payload, no GL. The icon is the
 * 1x1 white region scaled, so icon_w == scale. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "atlas/nt_atlas.h"
#include "clay.h"
#include "core/nt_assert.h"
#include "font/nt_font.h"
#include "memory/nt_mem_scratch.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_rich_text.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

#define FONT_SIZE 20.0F  /* advance = size/2 per char => 10 px/char */
#define ICON_SCALE 16.0F /* white region is 1x1 -> icon box 16x16 px */

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
    s_fx.ctx->pending_rich = NULL;
    s_fx.ctx->rich_session_open = false;
    /* units_per_em=1000, ascent=800, descent=-200: advance = size/2/char. */
    ui_walker_fixture_fill_stub_font(&s_fx);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

static bool approx(float a, float b) { return fabsf(a - b) < 1e-4F; }

static nt_atlas_region_ref_t icon_ref(void) { return nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH); }

/* Build [text "HP "][icon][text " full"] with the given icon valign + container. */
static void build_hp_icon_full(nt_rich_valign_t valign) {
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    base.font_id[0] = s_fx.stub_font;
    nt_ui_rich_begin(s_fx.ctx, &base);
    nt_ui_rich_text_n(s_fx.ctx, "HP ", 3);
    const nt_atlas_region_ref_t img_ref_1 = icon_ref();
    nt_ui_rich_image(s_fx.ctx, &img_ref_1, valign, 0.0F, ICON_SCALE);
    nt_ui_rich_text_n(s_fx.ctx, " full", 5);
    nt_ui_rich_end(s_fx.ctx);
}

/* (1) mixed-run x-advance: total line width == measure("HP ") + icon_w + measure(" full"). */
static void test_mixed_run_advance_sums(void) {
    build_hp_icon_full(NT_RICH_VALIGN_BASELINE);
    nt_ui_rich_test_solve(s_fx.ctx, 10000.0F, FONT_SIZE); /* wide: one line */
    TEST_ASSERT_EQUAL_UINT32(1U, nt_ui_rich_test_line_count(s_fx.ctx));

    const float text1 = nt_font_measure_n(s_fx.stub_font, "HP ", 3, FONT_SIZE, 0.0F).width;
    const float text2 = nt_font_measure_n(s_fx.stub_font, " full", 5, FONT_SIZE, 0.0F).width;
    const float expect = text1 + ICON_SCALE + text2;

    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    float total = 0.0F;
    bool saw_icon = false;
    for (uint32_t i = 0; i < n; i++) {
        nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        TEST_ASSERT_EQUAL_UINT32(0U, a.line);
        total += a.w;
        if (a.kind == NT_RICH_ATOM_IMAGE) {
            saw_icon = true;
            TEST_ASSERT_TRUE_MESSAGE(approx(a.w, ICON_SCALE), "icon box width == scale (1x1 region)");
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(saw_icon, "icon atom present");
    TEST_ASSERT_TRUE_MESSAGE(approx(total, expect), "sum of atom widths == measure(t1)+icon+measure(t2)");
}

/* The solve's atom workspace is rewound: the head after the solve sits below the solve's peak. */
static void test_solve_rewinds_atom_scratch(void) {
    build_hp_icon_full(NT_RICH_VALIGN_BASELINE);
    const size_t before = g_nt_mem_scratch.used;
    const size_t high_before = g_nt_mem_scratch.high_water;
    nt_ui_rich_test_solve(s_fx.ctx, 10000.0F, FONT_SIZE);
    const size_t after = g_nt_mem_scratch.used;
    TEST_ASSERT_TRUE_MESSAGE(after > before, "solved atoms and links stay allocated");
    TEST_ASSERT_TRUE_MESSAGE(g_nt_mem_scratch.high_water > high_before && g_nt_mem_scratch.high_water > after, "atoms allocated above the final head were released");
}

/* Return the icon atom's solved y for a given valign (one wide line). */
static float icon_y_for_valign(nt_rich_valign_t valign) {
    build_hp_icon_full(valign);
    nt_ui_rich_test_solve(s_fx.ctx, 10000.0F, FONT_SIZE);
    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    for (uint32_t i = 0; i < n; i++) {
        nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        if (a.kind == NT_RICH_ATOM_IMAGE) {
            return a.y;
        }
    }
    TEST_FAIL_MESSAGE("no icon atom");
    return 0.0F;
}

/* (2) asymmetric-icon baseline: valign=middle vs baseline differ by the expected delta.
 * baseline y = baseline_y - h; middle y = baseline_y - (h/2 + x_height/2);
 * so y_middle - y_baseline = (icon_h - x_height) / 2, x_height = ascent_px*0.5. */
static void test_icon_baseline_vs_middle_delta(void) {
    const float y_baseline = icon_y_for_valign(NT_RICH_VALIGN_BASELINE);

    nt_arena_reset(&g_nt_mem_scratch);
    s_fx.ctx->pending_rich = NULL;
    s_fx.ctx->rich_session_open = false;
    const float y_middle = icon_y_for_valign(NT_RICH_VALIGN_MIDDLE);

    /* Deterministic line ascent: text ascent dominates (16px) vs icon middle. */
    const float ascent_px = (float)800 * (FONT_SIZE / 1000.0F); /* 16 */
    const float x_height = ascent_px * 0.5F;                    /* 8 */
    const float icon_h = ICON_SCALE;                            /* 16 */
    const float expect_delta = (icon_h - x_height) * 0.5F;

    TEST_ASSERT_FALSE_MESSAGE(approx(y_baseline, y_middle), "middle and baseline place the icon differently");
    TEST_ASSERT_TRUE_MESSAGE(approx(y_middle - y_baseline, expect_delta), "icon y delta == (icon_h - x_height)/2");
}

/* (3) forced wrap: a narrow container fits "HP " + icon but not " full" -> 2 lines,
 * icon stays on line 1. */
static void test_forced_wrap_keeps_icon_on_line1(void) {
    build_hp_icon_full(NT_RICH_VALIGN_BASELINE);
    /* "HP "=30, icon=16 -> 46 fits in 50; " "(10) overflows -> line 2. */
    nt_ui_rich_test_solve(s_fx.ctx, 50.0F, FONT_SIZE);

    TEST_ASSERT_EQUAL_UINT32(2U, nt_ui_rich_test_line_count(s_fx.ctx));

    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    bool icon_seen = false;
    for (uint32_t i = 0; i < n; i++) {
        nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        if (a.kind == NT_RICH_ATOM_IMAGE) {
            icon_seen = true;
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(0U, a.line, "icon stays on line 1 (index 0)");
        }
    }
    TEST_ASSERT_TRUE(icon_seen);
}

/* ---- full solver generalizations ---- */

#define RICH_ID 0x21C4U

/* Build a single text run from one font; helper for the wrap/align cases. */
static void build_text(const char *utf8, size_t len) {
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    base.font_id[0] = s_fx.stub_font;
    nt_ui_rich_begin(s_fx.ctx, &base);
    nt_ui_rich_text_n(s_fx.ctx, utf8, len);
    nt_ui_rich_end(s_fx.ctx);
}

static void reset_call(void) {
    nt_arena_reset(&g_nt_mem_scratch);
    s_fx.ctx->pending_rich = NULL;
    s_fx.ctx->rich_session_open = false;
}

static void test_word_crosses_style_boundary(void) {
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    base.font_id[0] = s_fx.stub_font;
    nt_ui_rich_begin(s_fx.ctx, &base);
    nt_ui_rich_text_n(s_fx.ctx, "a hel", 5);
    nt_ui_rich_push_color(s_fx.ctx, 0xFF0000FFU);
    nt_ui_rich_text_n(s_fx.ctx, "lo", 2);
    nt_ui_rich_pop(s_fx.ctx);
    nt_ui_rich_end(s_fx.ctx);
    nt_ui_rich_test_solve(s_fx.ctx, 50.0F, FONT_SIZE);

    TEST_ASSERT_EQUAL_UINT32(2U, nt_ui_rich_test_line_count(s_fx.ctx));
    float widths[2] = {0};
    for (uint32_t i = 0; i < nt_ui_rich_test_atom_count(s_fx.ctx); i++) {
        const nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        TEST_ASSERT_TRUE(a.line < 2U);
        widths[a.line] += a.w;
        TEST_ASSERT_TRUE(approx(a.x + a.w, widths[a.line]));
    }
    TEST_ASSERT_TRUE_MESSAGE(approx(widths[0], 20.0F), "only 'a ' stays on the first line");
    TEST_ASSERT_TRUE_MESSAGE(approx(widths[1], 50.0F), "the entire styled word 'hello' moves together");
}

static void test_whitespace_crosses_style_boundary(void) {
    static const char *const before[] = {"ab ", "ab"};
    static const char *const after[] = {"cd", " cd"};
    for (uint32_t c = 0; c < 2U; c++) {
        reset_call();
        nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
        base.font_id[0] = s_fx.stub_font;
        nt_ui_rich_begin(s_fx.ctx, &base);
        nt_ui_rich_text_n(s_fx.ctx, before[c], strlen(before[c]));
        nt_ui_rich_push_color(s_fx.ctx, 0xFF0000FFU);
        nt_ui_rich_text_n(s_fx.ctx, after[c], strlen(after[c]));
        nt_ui_rich_pop(s_fx.ctx);
        nt_ui_rich_end(s_fx.ctx);
        nt_ui_rich_test_solve(s_fx.ctx, 30.0F, FONT_SIZE);

        TEST_ASSERT_EQUAL_UINT32(2U, nt_ui_rich_test_line_count(s_fx.ctx));
        float widths[2] = {0};
        for (uint32_t i = 0; i < nt_ui_rich_test_atom_count(s_fx.ctx); i++) {
            const nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
            TEST_ASSERT_TRUE(a.line < 2U);
            widths[a.line] += a.w;
        }
        TEST_ASSERT_TRUE_MESSAGE(approx(widths[0], 30.0F), "space remains on the preceding line in either style");
        TEST_ASSERT_TRUE_MESSAGE(approx(widths[1], 20.0F), "the next word wraps at the actual space");
    }
}

static void test_overlong_styled_word_fills_lines_at_codepoint_boundaries(void) {
    static const char *const before[] = {"ab", "\xE2\x82\xAC\xE2\x82\xAC"};
    static const char *const after[] = {"cdef", "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC"};
    for (uint32_t c = 0; c < 2U; c++) {
        reset_call();
        nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
        base.font_id[0] = s_fx.stub_font;
        nt_ui_rich_begin(s_fx.ctx, &base);
        nt_ui_rich_text_n(s_fx.ctx, before[c], strlen(before[c]));
        nt_ui_rich_push_color(s_fx.ctx, 0xFF0000FFU);
        nt_ui_rich_text_n(s_fx.ctx, after[c], strlen(after[c]));
        nt_ui_rich_pop(s_fx.ctx);
        nt_ui_rich_end(s_fx.ctx);
        nt_ui_rich_test_solve(s_fx.ctx, 30.0F, FONT_SIZE);

        TEST_ASSERT_EQUAL_UINT32_MESSAGE(2U, nt_ui_rich_test_line_count(s_fx.ctx), "six glyphs fill two lines despite the style change after glyph two");
        float widths[2] = {0};
        for (uint32_t i = 0; i < nt_ui_rich_test_atom_count(s_fx.ctx); i++) {
            const nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
            TEST_ASSERT_TRUE(a.line < 2U);
            widths[a.line] += a.w;
            TEST_ASSERT_TRUE(a.x + a.w <= 30.0F + 1e-3F);
            TEST_ASSERT_TRUE(a.w >= 10.0F && approx(a.w / 10.0F, (float)(uint32_t)(a.w / 10.0F)));
        }
        TEST_ASSERT_TRUE(approx(widths[0], 30.0F));
        TEST_ASSERT_TRUE(approx(widths[1], 30.0F));
    }
}

static void test_image_and_object_boundaries_allow_wrap_without_spaces(void) {
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    base.font_id[0] = s_fx.stub_font;
    nt_ui_rich_begin(s_fx.ctx, &base);
    nt_ui_rich_text_n(s_fx.ctx, "ab", 2);
    const nt_atlas_region_ref_t img_ref_2 = icon_ref();
    nt_ui_rich_image(s_fx.ctx, &img_ref_2, NT_RICH_VALIGN_BASELINE, 0.0F, ICON_SCALE);
    nt_ui_rich_text_n(s_fx.ctx, "cd", 2);
    nt_ui_rich_object(s_fx.ctx, (nt_ui_rich_object_size_t){18.0F, 12.0F, 9.0F}, NULL, NULL);
    nt_ui_rich_text_n(s_fx.ctx, "ef", 2);
    nt_ui_rich_end(s_fx.ctx);
    nt_ui_rich_test_solve(s_fx.ctx, 30.0F, FONT_SIZE);

    TEST_ASSERT_EQUAL_UINT32(5U, nt_ui_rich_test_line_count(s_fx.ctx));
    TEST_ASSERT_EQUAL_UINT32(5U, nt_ui_rich_test_atom_count(s_fx.ctx));
    const float widths[] = {20.0F, ICON_SCALE, 20.0F, 18.0F, 20.0F};
    for (uint32_t i = 0; i < 5U; i++) {
        const nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        TEST_ASSERT_EQUAL_UINT32(i, a.line);
        TEST_ASSERT_TRUE(approx(a.x, 0.0F));
        TEST_ASSERT_TRUE(approx(a.w, widths[i]));
    }
}

/* (4) break-anywhere: a single word longer than container_w breaks mid-glyph so no
 * atom's x-extent exceeds the box. "AAAAAAAA" = 8 chars * 10px = 80px in a 30px box. */
static void test_break_anywhere_no_atom_exceeds_box(void) {
    const float container_w = 30.0F; /* fits 3 chars (30px) per line */
    build_text("AAAAAAAA", 8);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, container_w, FONT_SIZE, NT_RICH_ALIGN_LEFT);

    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(n > 1U, "over-long word split into multiple atoms");
    for (uint32_t i = 0; i < n; i++) {
        nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        TEST_ASSERT_TRUE_MESSAGE(a.x + a.w <= container_w + 1e-3F, "no atom x-extent exceeds container_w");
    }
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_rich_test_line_count(s_fx.ctx) >= 3U, "80px over 30px box wraps to >=3 lines");
}

/* Solve a two-word text "AAA BBB" at the given align and return line 0's leftmost x. */
static float line0_left_x(nt_rich_align_t align, float container_w) {
    build_text("AAA BBB", 7);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, container_w, FONT_SIZE, align);
    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    float min_x = 1e9F;
    for (uint32_t i = 0; i < n; i++) {
        nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        if (a.line == 0U && a.x < min_x) {
            min_x = a.x;
        }
    }
    return min_x;
}

/* (5) L/C/R align offsets: a line narrower than the box shifts by the align formula.
 * "AAA BBB" = two word atoms "AAA "(40px) + "BBB"(30px) = 70px line in a 200px box. */
static void test_align_lcr_offsets(void) {
    const float container_w = 200.0F;
    const float line_w = nt_font_measure_n(s_fx.stub_font, "AAA ", 4, FONT_SIZE, 0.0F).width + nt_font_measure_n(s_fx.stub_font, "BBB", 3, FONT_SIZE, 0.0F).width;

    const float left_x = line0_left_x(NT_RICH_ALIGN_LEFT, container_w);
    TEST_ASSERT_TRUE_MESSAGE(approx(left_x, 0.0F), "LEFT: line starts at 0");

    reset_call();
    const float center_x = line0_left_x(NT_RICH_ALIGN_CENTER, container_w);
    TEST_ASSERT_TRUE_MESSAGE(approx(center_x, (container_w - line_w) * 0.5F), "CENTER: line offset == (box - line)/2");

    reset_call();
    const float right_x = line0_left_x(NT_RICH_ALIGN_RIGHT, container_w);
    TEST_ASSERT_TRUE_MESSAGE(approx(right_x, container_w - line_w), "RIGHT: line offset == box - line");
}

/* (6) max-line-height: a tall icon on a line of small text grows the line's height to
 * the icon box. line_h == max over atoms; the icon (16px) > text line-box drives it. */
static void test_max_line_height_over_atoms(void) {
    /* Tiny text (size 4 -> ascent 3.2 + descent 0.8 = 4px line) + a 16px icon on one line. */
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    base.font_id[0] = s_fx.stub_font;
    nt_ui_rich_begin(s_fx.ctx, &base);
    const nt_atlas_region_ref_t img_ref_3 = icon_ref();
    nt_ui_rich_image(s_fx.ctx, &img_ref_3, NT_RICH_VALIGN_TOP, 0.0F, ICON_SCALE);
    nt_ui_rich_text_n(s_fx.ctx, "x", 1);
    nt_ui_rich_end(s_fx.ctx);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, 10000.0F, 4.0F, NT_RICH_ALIGN_LEFT);

    TEST_ASSERT_EQUAL_UINT32(1U, nt_ui_rich_test_line_count(s_fx.ctx));
    /* The solved total height must be at least the icon box (16px), not the 4px text. */
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_rich_test_total_h(s_fx.ctx) >= ICON_SCALE - 1e-3F, "line height grows to the tall icon (max over atoms)");
}

/* (7) total width == container_w when explicit; the Clay FIXED block hosts it. */
static void test_total_width_is_container(void) {
    build_text("AAA BBB", 7);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, 200.0F, FONT_SIZE, NT_RICH_ALIGN_LEFT);
    TEST_ASSERT_TRUE_MESSAGE(approx(nt_ui_rich_test_total_w(s_fx.ctx), 200.0F), "explicit container_w drives the FIXED block width");
}

/* (8) CENTER/RIGHT align with container_w<=0 (grow case) keep every atom inside [0, total_w].
 * The block grows to max_line_w, so the per-line align offset must be computed against that, not the
 * resolved/screen width -- else center/right atoms land outside the block (worst on the first frame,
 * when the bbox fallback returns the full screen width). id 0 has no prev bbox -> screen-width path. */
static void assert_grow_align_in_block(nt_rich_align_t align) {
    build_text("AAA BBB CCC DDD", 15);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, -1.0F, FONT_SIZE, align); /* container_w<=0, no prev bbox -> grow + screen-width fallback */
    const float total_w = nt_ui_rich_test_total_w(s_fx.ctx);
    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(n > 0U, "atoms placed");
    for (uint32_t i = 0; i < n; i++) {
        nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        TEST_ASSERT_TRUE_MESSAGE(a.x >= -1e-3F, "atom x >= 0 (inside block left)");
        TEST_ASSERT_TRUE_MESSAGE(a.x + a.w <= total_w + 1e-3F, "atom right edge <= total_w (inside block)");
    }
}

static void test_grow_align_center_in_block(void) {
    assert_grow_align_in_block(NT_RICH_ALIGN_CENTER);
    reset_call();
    assert_grow_align_in_block(NT_RICH_ALIGN_RIGHT);
}

/* (9) a MIDDLE-valign image on an IMAGE-DOMINANT line (no text, or text far shorter than the
 * image) is seated INSIDE its reserved line box. Reserve and placement must use the same x-height
 * reference -- otherwise the icon centers against a different ascent than the box was reserved with.
 * Deterministic: a single 16px icon, MIDDLE valign, on a line with only tiny text. */
static void test_middle_image_seated_in_reserved_box(void) {
    /* Tiny 2px text + a 16px MIDDLE icon: the image dominates the line ascent. */
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    base.font_id[0] = s_fx.stub_font;
    nt_ui_rich_begin(s_fx.ctx, &base);
    const nt_atlas_region_ref_t img_ref_4 = icon_ref();
    nt_ui_rich_image(s_fx.ctx, &img_ref_4, NT_RICH_VALIGN_MIDDLE, 0.0F, ICON_SCALE);
    nt_ui_rich_text_n(s_fx.ctx, "x", 1);
    nt_ui_rich_end(s_fx.ctx);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, 10000.0F, 2.0F, NT_RICH_ALIGN_LEFT); /* size 2 -> ascent 1.6px */

    TEST_ASSERT_EQUAL_UINT32(1U, nt_ui_rich_test_line_count(s_fx.ctx));
    const float total_h = nt_ui_rich_test_total_h(s_fx.ctx);
    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    bool saw = false;
    for (uint32_t i = 0; i < n; i++) {
        nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        if (a.kind == NT_RICH_ATOM_IMAGE) {
            saw = true;
            /* The icon's box must sit fully within the reserved line box [0, total_h]. */
            TEST_ASSERT_TRUE_MESSAGE(a.y >= -1e-3F, "MIDDLE icon top >= line box top (reserved box)");
            TEST_ASSERT_TRUE_MESSAGE(a.y + a.h <= total_h + 1e-3F, "MIDDLE icon bottom <= line box bottom (reserved box)");
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(saw, "icon atom present");
}

/* (10) degenerate width: rich_solve with container_w == 0 (and < 0) must terminate with a bounded
 * line count and no hang (the anti-hang clamp). The greedy break would spin on a 0/neg
 * box without the clamp; the test completing proves it does not. */
static void test_degenerate_width_no_hang(void) {
    build_text("AAA BBB CCC", 11);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, 0.0F, FONT_SIZE, NT_RICH_ALIGN_LEFT); /* width 0 -> clamp to 1px */
    const uint32_t lines0 = nt_ui_rich_test_line_count(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(lines0 > 0U, "width 0 still solves (clamped)");
    TEST_ASSERT_TRUE_MESSAGE(lines0 <= nt_ui_rich_test_atom_count(s_fx.ctx) + 1U, "line count bounded by atom count");

    reset_call();
    build_text("AAA BBB CCC", 11);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, -50.0F, FONT_SIZE, NT_RICH_ALIGN_LEFT); /* negative width -> clamp */
    const uint32_t lines1 = nt_ui_rich_test_line_count(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(lines1 > 0U, "negative width still solves (clamped, no hang)");
}

#define EURO_W 10.0F /* stub font advances size/2 per CODEPOINT -> 10px at size 20 */

/* One break-anywhere chunk must fit the box AND hold a whole number of euros (codepoint-safe cut):
 * a mid-codepoint split would yield a partial 3-byte sequence whose width is not a multiple of EURO_W. */
static void assert_chunk_codepoint_safe(nt_ui_rich_test_atom_t a, float container_w) {
    TEST_ASSERT_TRUE_MESSAGE(a.x + a.w <= container_w + 1e-3F, "no multibyte chunk exceeds the box");
    const float cps = a.w / EURO_W;
    const float rounded = (float)(int)(cps + 0.5F);
    TEST_ASSERT_TRUE_MESSAGE(approx(cps, rounded), "chunk width is a whole multiple of one codepoint (boundary-safe)");
    TEST_ASSERT_TRUE_MESSAGE(cps >= 1.0F - 1e-3F, "each chunk has >=1 whole codepoint");
}

/* (11) multibyte break-anywhere: an over-long word of 3-byte UTF-8 codepoints (U+20AC EURO SIGN,
 * "\xE2\x82\xAC") split by the box must cut only on codepoint boundaries. */
static void test_break_anywhere_multibyte_codepoint_safe(void) {
    static const char euros[] = "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC"; /* 6 euros = 18 bytes */
    const float container_w = 25.0F;                                                                        /* fits 2 euros (20px), not 3 (30px) per line */
    build_text(euros, 18);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, container_w, FONT_SIZE, NT_RICH_ALIGN_LEFT);

    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(n > 1U, "over-long multibyte word split into multiple atoms");
    float sum_w = 0.0F;
    for (uint32_t i = 0; i < n; i++) {
        const nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        assert_chunk_codepoint_safe(a, container_w);
        sum_w += a.w;
    }
    TEST_ASSERT_TRUE_MESSAGE(approx(sum_w, 6.0F * EURO_W), "all 6 euro codepoints preserved across chunks (no mid-codepoint cut)");
}

/* (12) break-anywhere chunk widths are KERNING-AWARE: each emitted chunk's reported width must equal
 * the STANDALONE whole-chunk measure (measured as one span, which carries inter-glyph kerning), NOT
 * the sum of isolated per-glyph measures (which drops kerning and lets a chunk exceed the box).
 *
 * The test stub font has no glyph table -> tofu fallback -> NO kerning, so isolated-sum and
 * whole-span measure are numerically equal here. The stub cannot express kerning (a glyph-free FONT payload
 * sets only metrics, no kern table), so this asserts the weaker-but-still-meaningful invariant:
 * chunk width == measure(whole chunk bytes). Reconstruct each chunk's byte span from the known word
 * (uniform 1-byte 'A' glyphs, EURO_W px each) and compare a.w to the standalone measure. */
static void test_break_anywhere_chunk_width_is_whole_measure(void) {
    static const char word[] = "AAAAAAAA"; /* 8 chars * 10px = 80px */
    const float container_w = 30.0F;       /* fits 3 chars (30px) per line */
    build_text(word, 8);
    nt_ui_rich_test_solve_ex(s_fx.ctx, RICH_ID, container_w, FONT_SIZE, NT_RICH_ALIGN_LEFT);

    const uint32_t n = nt_ui_rich_test_atom_count(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(n > 1U, "over-long word split into multiple chunks");
    uint32_t consumed = 0; /* running byte offset into `word` (chunks are contiguous, in order) */
    for (uint32_t i = 0; i < n; i++) {
        const nt_ui_rich_test_atom_t a = nt_ui_rich_test_atom(s_fx.ctx, i);
        const uint32_t chunk_chars = (uint32_t)((a.w / EURO_W) + 0.5F);
        TEST_ASSERT_TRUE_MESSAGE(consumed + chunk_chars <= 8U, "chunks consume <= the whole word");
        /* The standalone whole-chunk measure (one span -> includes kerning if the font had any). */
        const float whole = nt_font_measure_n(s_fx.stub_font, word + consumed, chunk_chars, FONT_SIZE, 0.0F).width;
        TEST_ASSERT_TRUE_MESSAGE(approx(a.w, whole), "chunk width == standalone whole-chunk measure (not isolated per-glyph sum)");
        TEST_ASSERT_TRUE_MESSAGE(a.w <= container_w + 1e-3F, "no chunk exceeds container_w");
        consumed += chunk_chars;
    }
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(8U, consumed, "all 8 chars covered across chunks");
}

/* Build one text run "AAAA" off the defaults base (font_size seeded by nt_ui_rich_style_defaults). */
static void build_single_text(const char *s, size_t len) {
    nt_ui_rich_style_t base = nt_ui_rich_style_defaults();
    base.font_id[0] = s_fx.stub_font;
    nt_ui_rich_begin(s_fx.ctx, &base);
    nt_ui_rich_text_n(s_fx.ctx, s, len);
    nt_ui_rich_end(s_fx.ctx);
}

/* font_size is now a STYLE FIELD (injected into the interned styles by the test-solve). Solving the
 * SAME one-run content at size 8 vs 16 must scale the solved height and atom width exactly 2:1 --
 * proving font_size flows from the style through the solver (advance = size/2/char is linear in size). */
static void test_font_size_style_field_scales_solve(void) {
    build_single_text("AAAA", 4);
    nt_ui_rich_test_solve(s_fx.ctx, 10000.0F, 8.0F); /* wide: one line */
    TEST_ASSERT_EQUAL_UINT32(1U, nt_ui_rich_test_line_count(s_fx.ctx));
    const float h8 = nt_ui_rich_test_total_h(s_fx.ctx);
    const float w8 = nt_ui_rich_test_atom(s_fx.ctx, 0).w;

    build_single_text("AAAA", 4);
    nt_ui_rich_test_solve(s_fx.ctx, 10000.0F, 16.0F);
    TEST_ASSERT_EQUAL_UINT32(1U, nt_ui_rich_test_line_count(s_fx.ctx));
    const float h16 = nt_ui_rich_test_total_h(s_fx.ctx);
    const float w16 = nt_ui_rich_test_atom(s_fx.ctx, 0).w;

    TEST_ASSERT_TRUE_MESSAGE(h8 > 0.0F && w8 > 0.0F, "size 8 solves a positive height/width");
    TEST_ASSERT_TRUE_MESSAGE(approx(h16, 2.0F * h8), "block height scales 2:1 with style.font_size (8 -> 16)");
    TEST_ASSERT_TRUE_MESSAGE(approx(w16, 2.0F * w8), "atom-0 width scales 2:1 with style.font_size (8 -> 16)");
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_word_crosses_style_boundary);
    RUN_TEST(test_whitespace_crosses_style_boundary);
    RUN_TEST(test_overlong_styled_word_fills_lines_at_codepoint_boundaries);
    RUN_TEST(test_image_and_object_boundaries_allow_wrap_without_spaces);
    RUN_TEST(test_font_size_style_field_scales_solve);
    RUN_TEST(test_mixed_run_advance_sums);
    RUN_TEST(test_solve_rewinds_atom_scratch);
    RUN_TEST(test_icon_baseline_vs_middle_delta);
    RUN_TEST(test_forced_wrap_keeps_icon_on_line1);
    RUN_TEST(test_break_anywhere_no_atom_exceeds_box);
    RUN_TEST(test_align_lcr_offsets);
    RUN_TEST(test_max_line_height_over_atoms);
    RUN_TEST(test_total_width_is_container);
    RUN_TEST(test_grow_align_center_in_block);
    RUN_TEST(test_middle_image_seated_in_reserved_box);
    RUN_TEST(test_degenerate_width_no_hang);
    RUN_TEST(test_break_anywhere_multibyte_codepoint_safe);
    RUN_TEST(test_break_anywhere_chunk_width_is_whole_measure);
    return UNITY_END();
}
