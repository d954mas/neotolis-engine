/* Unit tests for nt_ui_compute_scale.
 *
 * Note on floats: Unity is compiled with UNITY_EXCLUDE_FLOAT (see
 * deps/unity/CMakeLists.txt). Float values are scaled to integers before comparing. */

#include <stdbool.h>
#include <stdint.h>

#include "test_helpers/nt_assert_trap.h"
#include "ui/nt_ui.h"
#include "unity.h"

void setUp(void) { nt_test_assert_install(); }
void tearDown(void) {}

/* Compare scaled-by-1000 to avoid float assertion. Tolerance = 1 = 0.001. */
static void assert_int_eq_scaled(int32_t expected_x1000, float actual, int32_t tolerance) {
    int32_t actual_x1000 = (int32_t)((actual * 1000.0F) + (actual >= 0.0F ? 0.5F : -0.5F));
    int32_t diff = actual_x1000 - expected_x1000;
    if (diff < 0) {
        diff = -diff;
    }
    TEST_ASSERT_LESS_OR_EQUAL_INT32(tolerance, diff);
}

static void assert_int_eq_scaled_1m(int32_t expected_x1000000, float actual, int32_t tolerance) {
    int32_t actual_x1000000 = (int32_t)((actual * 1000000.0F) + (actual >= 0.0F ? 0.5F : -0.5F));
    int32_t diff = actual_x1000000 - expected_x1000000;
    if (diff < 0) {
        diff = -diff;
    }
    TEST_ASSERT_LESS_OR_EQUAL_INT32(tolerance, diff);
}

static void assert_viewport(int32_t x, int32_t y, int32_t w, int32_t h, nt_ui_viewport_t vp) {
    TEST_ASSERT_EQUAL_INT32(x, vp.x);
    TEST_ASSERT_EQUAL_INT32(y, vp.y);
    TEST_ASSERT_EQUAL_INT32(w, vp.w);
    TEST_ASSERT_EQUAL_INT32(h, vp.h);
}

static nt_ui_view_t scale_800x600(nt_ui_scale_mode_t mode, int32_t fb_w, int32_t fb_h) {
    return nt_ui_compute_scale(&(nt_ui_scale_desc_t){.ref_w = 800.0F, .ref_h = 600.0F, .mode = mode}, fb_w, fb_h);
}

/* === STRETCH === */

/* Logical stays the reference; the viewport is the whole framebuffer, aspect distorted. */
static void test_stretch_fills_framebuffer(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_STRETCH, 1600, 600);
    assert_int_eq_scaled(800000, s.layout_w, 1);
    assert_int_eq_scaled(600000, s.layout_h, 1);
    assert_viewport(0, 0, 1600, 600, s.viewport);
}

/* === LETTERBOX === */

/* Wider window: scale 1, bars left and right. */
static void test_letterbox_wider_window(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_LETTERBOX, 1600, 600);
    assert_int_eq_scaled(800000, s.layout_w, 1);
    assert_int_eq_scaled(600000, s.layout_h, 1);
    assert_viewport(400, 0, 800, 600, s.viewport);
}

/* Taller window: bars top and bottom; y is from the top. */
static void test_letterbox_taller_window(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_LETTERBOX, 800, 1200);
    assert_viewport(0, 300, 800, 600, s.viewport);
}

/* Odd margins: the size rounds first (600 * 1.00125 = 600.75 -> 601), then the rect centres with floor. */
static void test_letterbox_odd_window_rounds_size_then_centres(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_LETTERBOX, 801, 700);
    assert_viewport(0, 49, 801, 601, s.viewport);
}

/* Centring the rounded size, not the exact one: 600 * 1.00375 = 602.25 -> 602, (700 - 602) / 2 = 49;
 * centring 602.25 would floor 48.875 to 48. */
static void test_letterbox_centres_the_rounded_size(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_LETTERBOX, 803, 700);
    assert_viewport(0, 49, 803, 602, s.viewport);
}

/* A 1 px wide window still gets a 1x1 rect: 200 * 0.00125 = 0.25 rounds to 0 and clamps to 1. */
static void test_letterbox_narrow_window_keeps_one_pixel(void) {
    const nt_ui_view_t s = nt_ui_compute_scale(&(nt_ui_scale_desc_t){.ref_w = 800.0F, .ref_h = 200.0F, .mode = NT_UI_SCALE_LETTERBOX}, 1, 1000);
    assert_viewport(0, 499, 1, 1, s.viewport);
}

/* === CROP === */

/* Fit outside: the clipped axis gets a negative origin; scale 2. */
static void test_crop_wider_window(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_CROP, 1600, 600);
    assert_int_eq_scaled(800000, s.layout_w, 1);
    assert_int_eq_scaled(600000, s.layout_h, 1);
    assert_viewport(0, -300, 1600, 1200, s.viewport);
}

/* Negative odd margin: 600 * 2.00125 = 1200.75 -> 1201, (600 - 1201) / 2 = -300.5 -> floor -301. */
static void test_crop_negative_odd_margin_floors(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_CROP, 1601, 600);
    assert_viewport(0, -301, 1601, 1201, s.viewport);
}

/* === EXPAND === */

/* Logical grows on the wider axis; the viewport is the whole framebuffer. */
static void test_expand_wider_window(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_EXPAND, 1600, 600);
    assert_int_eq_scaled(1600000, s.layout_w, 1);
    assert_int_eq_scaled(600000, s.layout_h, 1);
    assert_viewport(0, 0, 1600, 600, s.viewport);
}

/* Uniform 2x keeps the reference layout. */
static void test_expand_uniform_2x(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_EXPAND, 1600, 1200);
    assert_int_eq_scaled(800000, s.layout_w, 1);
    assert_int_eq_scaled(600000, s.layout_h, 1);
    assert_viewport(0, 0, 1600, 1200, s.viewport);
}

/* A fractional layout: scale 900 / 800 = 1.125, so 1000 px tall is 888.889 layout units. */
static void test_expand_fractional_layout(void) {
    const nt_ui_view_t s = scale_800x600(NT_UI_SCALE_EXPAND, 900, 1000);
    assert_int_eq_scaled(800000, s.layout_w, 1);
    assert_int_eq_scaled(888889, s.layout_h, 1);
    assert_viewport(0, 0, 900, 1000, s.viewport);
}

/* === Contract === */

/* An empty framebuffer is the caller's skip, not a scale. */
static void test_empty_framebuffer_asserts(void) {
    NT_TEST_EXPECT_ASSERT(scale_800x600(NT_UI_SCALE_EXPAND, 0, 600));
    NT_TEST_EXPECT_ASSERT(scale_800x600(NT_UI_SCALE_EXPAND, 800, 0));
}

static void test_make_screen_view_proj(void) {
    float m[16];
    nt_ui_make_screen_view_proj(800.0F, 600.0F, m);
    assert_int_eq_scaled_1m(2500, m[0], 1);
    assert_int_eq_scaled_1m(3333, m[5], 1);
    assert_int_eq_scaled_1m(-1000000, m[10], 1);
    assert_int_eq_scaled_1m(-1000000, m[12], 1);
    assert_int_eq_scaled_1m(-1000000, m[13], 1);
    assert_int_eq_scaled_1m(1000000, m[15], 1);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_stretch_fills_framebuffer);
    RUN_TEST(test_letterbox_wider_window);
    RUN_TEST(test_letterbox_taller_window);
    RUN_TEST(test_letterbox_odd_window_rounds_size_then_centres);
    RUN_TEST(test_letterbox_centres_the_rounded_size);
    RUN_TEST(test_letterbox_narrow_window_keeps_one_pixel);
    RUN_TEST(test_crop_wider_window);
    RUN_TEST(test_crop_negative_odd_margin_floors);
    RUN_TEST(test_expand_wider_window);
    RUN_TEST(test_expand_uniform_2x);
    RUN_TEST(test_expand_fractional_layout);
    RUN_TEST(test_empty_framebuffer_asserts);
    RUN_TEST(test_make_screen_view_proj);
    return UNITY_END();
}
