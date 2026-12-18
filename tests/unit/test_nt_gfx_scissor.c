#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
/* Scissor and viewport API round-trip via NT_TEST_ACCESS probes. */

#include <stdbool.h>
#include <stdint.h>

#include "unity.h"

#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h"
#include "test_helpers/nt_assert_trap.h"

#define WINDOW_W 800
#define WINDOW_H 600

void setUp(void) {
    nt_test_assert_install();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 4, .max_meshes = 4, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(WINDOW_W, WINDOW_H);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    TEST_ASSERT_TRUE(g_nt_gfx.initialized);
}

void tearDown(void) { nt_gfx_shutdown(); }

/* ---- GFX-01: nt_gfx_set_scissor round-trips via probe ---- */
static void test_set_scissor_round_trips(void) {
    nt_gfx_set_scissor(10, 20, 100, 200);
    int rect[4] = {0};
    nt_gfx_test_scissor_rect(rect);
    TEST_ASSERT_EQUAL_INT(10, rect[0]);
    TEST_ASSERT_EQUAL_INT(20, rect[1]);
    TEST_ASSERT_EQUAL_INT(100, rect[2]);
    TEST_ASSERT_EQUAL_INT(200, rect[3]);
}

/* ---- GFX-02: nt_gfx_set_scissor_enabled round-trips via probe ---- */
static void test_set_scissor_enabled_round_trips(void) {
    nt_gfx_set_scissor(0, 0, 8, 8);
    nt_gfx_set_scissor_enabled(true);
    TEST_ASSERT_TRUE(nt_gfx_test_scissor_enabled());
    nt_gfx_set_scissor_enabled(false);
    TEST_ASSERT_FALSE(nt_gfx_test_scissor_enabled());
}

/* ---- GFX-03: nt_gfx_set_viewport round-trips ---- */
static void test_set_viewport_round_trips(void) {
    nt_gfx_set_viewport(0, 0, 1280, 720);
    int rect[4] = {0};
    nt_gfx_test_viewport_rect(rect);
    TEST_ASSERT_EQUAL_INT(0, rect[0]);
    TEST_ASSERT_EQUAL_INT(0, rect[1]);
    TEST_ASSERT_EQUAL_INT(1280, rect[2]);
    TEST_ASSERT_EQUAL_INT(720, rect[3]);
}

/* ---- GFX-03 (independence): viewport survives scissor toggle ---- */
static void test_viewport_survives_scissor_toggle(void) {
    nt_gfx_set_viewport(0, 0, 800, 600);
    nt_gfx_set_scissor(0, 0, 8, 8);
    nt_gfx_set_scissor_enabled(true);
    nt_gfx_set_scissor_enabled(false);
    int rect[4] = {0};
    nt_gfx_test_viewport_rect(rect);
    TEST_ASSERT_EQUAL_INT(800, rect[2]);
    TEST_ASSERT_EQUAL_INT(600, rect[3]);
}

/* The front-end mirror owns scissor enable, so a repeated value never reaches the backend. */
static void test_scissor_enable_dedups_before_the_backend(void) {
    nt_gfx_fake_reset();
    nt_gfx_set_scissor(0, 0, 8, 8);
    nt_gfx_set_scissor_enabled(true);
    nt_gfx_set_scissor_enabled(true);
    nt_gfx_set_scissor_enabled(false);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_set_scissor_enabled_count());
}

static void assert_rect(int x, int y, int w, int h, const int *rect) {
    TEST_ASSERT_EQUAL_INT(x, rect[0]);
    TEST_ASSERT_EQUAL_INT(y, rect[1]);
    TEST_ASSERT_EQUAL_INT(w, rect[2]);
    TEST_ASSERT_EQUAL_INT(h, rect[3]);
}

static nt_render_target_t make_target(uint16_t w, uint16_t h) {
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = w, .height = h, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, target.id);
    return target;
}

/* The API is top-left; the backend gets GL bottom-left against the window height. */
static void test_window_pass_flips_against_window_height(void) {
    nt_gfx_set_viewport(10, 20, 300, 100);
    nt_gfx_set_scissor(40, 50, 60, 70);
    int rect[4];
    nt_gfx_test_viewport_rect(rect);
    assert_rect(10, 20, 300, 100, rect);
    nt_gfx_test_scissor_rect(rect);
    assert_rect(40, 50, 60, 70, rect);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    assert_rect(10, WINDOW_H - 20 - 100, 300, 100, nt_gfx_fake_last_viewport_rect());
    assert_rect(40, WINDOW_H - 50 - 70, 60, 70, nt_gfx_fake_last_scissor_rect());
}

/* One API rect in a window pass, then in a shorter render target pass of the same frame: the second
 * flips against the target height, so the pass reset keeps the mirror from caching it away. */
static void test_render_target_pass_flips_against_its_height(void) {
    nt_gfx_set_viewport(1, 2, 3, 4);
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = make_target(64, 32), .clear_depth = 1.0F});
    nt_gfx_set_viewport(1, 2, 3, 4);
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    assert_rect(1, 32 - 2 - 4, 3, 4, nt_gfx_fake_last_viewport_rect());
    assert_rect(1, 32 - 2 - 4, 3, 4, nt_gfx_fake_last_scissor_rect());
}

/* The scissor rect is pass state: enabling it in the next pass without a new rect is a caller bug. */
static void test_scissor_rect_does_not_carry_into_next_pass(void) {
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(nt_gfx_set_scissor_enabled(true));
}

static void test_enable_without_rect_asserts(void) { NT_TEST_EXPECT_ASSERT(nt_gfx_set_scissor_enabled(true)); }

/* On a lost context gfx skips the rect, so enable cannot demand it. */
static void test_lost_context_enable_without_rect_does_not_assert(void) {
    nt_gfx_end_pass();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(WINDOW_W, WINDOW_H);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_set_scissor_enabled(true);
    nt_gfx_end_pass();
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_set_scissor_round_trips);
    RUN_TEST(test_set_scissor_enabled_round_trips);
    RUN_TEST(test_set_viewport_round_trips);
    RUN_TEST(test_viewport_survives_scissor_toggle);
    RUN_TEST(test_scissor_enable_dedups_before_the_backend);
    RUN_TEST(test_window_pass_flips_against_window_height);
    RUN_TEST(test_render_target_pass_flips_against_its_height);
    RUN_TEST(test_scissor_rect_does_not_carry_into_next_pass);
    RUN_TEST(test_enable_without_rect_asserts);
    RUN_TEST(test_lost_context_enable_without_rect_does_not_assert);
    return UNITY_END();
}
