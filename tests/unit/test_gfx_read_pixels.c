/* nt_gfx_read_pixels contract — cap assert / top-left orientation /
 * channel layout / bad-size assert. Links nt_gfx_fake (deterministic synthetic
 * gradient, no GL context — the only readback layer CTest can prove headless). */

#include "graphics/nt_gfx.h"
#include "test_helpers/nt_assert_trap.h"
#include "unity.h"
#include "window/nt_window.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

/* Readback reads an executed frame: between nt_gfx_end_frame and the next begin. */
void setUp(void) {
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    nt_gfx_init(&desc);
    nt_gfx_begin_frame();
    nt_gfx_end_frame();
    g_nt_window.fb_width = 8;
    g_nt_window.fb_height = 8;
}
void tearDown(void) { nt_gfx_shutdown(); }

/* Fake gradient (see test_helpers/nt_gfx_fake.c): at GL row r, col c (bottom-left),
 *   R = r & 0xFF, G = c & 0xFF, B = 0x40, A = 0xFF.
 * After the shared-layer Y-flip, out row 0 must carry GL row (h-1). */

/* out_cap < w*h*4 is a caller bug: it asserts before any write. */
void test_read_pixels_asserts_on_a_too_small_cap(void) {
    enum { W = 4, H = 4 };
    uint8_t buf[(W * H * 4) + 1];
    const uint8_t kGuard = 0xABU;
    memset(buf, kGuard, sizeof(buf));

    /* Cap one byte short of the required w*h*4. */
    NT_TEST_EXPECT_ASSERT((void)nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, W, H, buf, (uint32_t)(W * H * 4) - 1U));
    /* Nothing was written — every byte still the guard value. */
    for (size_t i = 0; i < sizeof(buf); i++) {
        TEST_ASSERT_EQUAL_UINT8(kGuard, buf[i]);
    }
}

/* With a sufficient buffer the gradient comes back TOP-LEFT oriented —
 * out row 0 equals what the stub placed at GL row (h-1). */
void test_read_pixels_top_left_orientation(void) {
    enum { W = 4, H = 4 };
    uint8_t buf[W * H * 4];
    memset(buf, 0, sizeof(buf));

    bool ok = nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, W, H, buf, (uint32_t)sizeof(buf));
    TEST_ASSERT_TRUE(ok);

    /* out row 0 R-channel must be GL row (h-1) = 3. out last row must be GL row 0. */
    for (int col = 0; col < W; col++) {
        size_t top = ((size_t)0 * W + (size_t)col) * 4U;
        size_t bottom = ((size_t)(H - 1) * W + (size_t)col) * 4U;
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(H - 1), buf[top + 0U]); /* top row carries GL row h-1 */
        TEST_ASSERT_EQUAL_UINT8(0U, buf[bottom + 0U]);            /* bottom row carries GL row 0 */
        /* Column index preserved by the flip (x unchanged). */
        TEST_ASSERT_EQUAL_UINT8((uint8_t)col, buf[top + 1U]);
    }
}

/* Channel contract: returned layout is 4-channel rgba8 — B marker and
 * opaque alpha present at every pixel. */
void test_read_pixels_channel_layout_rgba8(void) {
    enum { W = 3, H = 2 };
    uint8_t buf[W * H * 4];
    memset(buf, 0, sizeof(buf));

    bool ok = nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, W, H, buf, (uint32_t)sizeof(buf));
    TEST_ASSERT_TRUE(ok);

    for (int i = 0; i < W * H; i++) {
        TEST_ASSERT_EQUAL_UINT8(0x40U, buf[(i * 4) + 2]); /* B marker (4-channel stride) */
        TEST_ASSERT_EQUAL_UINT8(0xFFU, buf[(i * 4) + 3]); /* straight, opaque alpha */
    }
}

/* w<=0 or h<=0 is a caller bug: it asserts before any write. */
void test_read_pixels_asserts_on_a_bad_size(void) {
    uint8_t buf[16];
    const uint8_t kGuard = 0xCDU;
    memset(buf, kGuard, sizeof(buf));

    NT_TEST_EXPECT_ASSERT((void)nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, 0, 4, buf, (uint32_t)sizeof(buf)));
    NT_TEST_EXPECT_ASSERT((void)nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, 4, 0, buf, (uint32_t)sizeof(buf)));
    NT_TEST_EXPECT_ASSERT((void)nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, -1, 4, buf, (uint32_t)sizeof(buf)));
    NT_TEST_EXPECT_ASSERT((void)nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, 4, -1, buf, (uint32_t)sizeof(buf)));
    for (size_t i = 0; i < sizeof(buf); i++) {
        TEST_ASSERT_EQUAL_UINT8(kGuard, buf[i]);
    }
}

/* The window is 8x8 here: a rect past any edge is a caller bug, as for a render target. */
void test_read_pixels_asserts_on_a_rect_outside_the_window(void) {
    uint8_t buf[4 * 4];
    const int rects[][4] = {{-1, 0, 1, 1}, {0, -1, 1, 1}, {7, 0, 2, 1}, {0, 7, 1, 2}, {INT_MAX, 0, 1, 1}};
    for (size_t i = 0; i < sizeof(rects) / sizeof(rects[0]); i++) {
        NT_TEST_EXPECT_ASSERT((void)nt_gfx_read_pixels((nt_render_target_t){0}, rects[i][0], rects[i][1], rects[i][2], rects[i][3], buf, (uint32_t)sizeof(buf)));
        TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "read_pixels: rect outside the window"));
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_read_pixels_asserts_on_a_too_small_cap);
    RUN_TEST(test_read_pixels_top_left_orientation);
    RUN_TEST(test_read_pixels_channel_layout_rgba8);
    RUN_TEST(test_read_pixels_asserts_on_a_bad_size);
    RUN_TEST(test_read_pixels_asserts_on_a_rect_outside_the_window);
    return UNITY_END();
}
