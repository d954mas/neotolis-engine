#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h"
#include "postfx/nt_postfx_fxaa.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "unity.h"

#include <stdint.h>

static nt_render_target_t make_target(uint16_t width, uint16_t height) {
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = width, .height = height, .format = NT_TEXTURE_FORMAT_RGBA8});
    return nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
}

static nt_texture_t make_source(nt_texture_format_t format) { return nt_gfx_make_texture(&(nt_texture_desc_t){.width = 64, .height = 32, .format = format}); }

void setUp(void) {
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = 4, .max_buffers = 4, .max_textures = 8, .max_meshes = 1, .max_vertex_inputs = 4, .max_render_targets = 4));
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_reset();
    nt_gfx_fake_set_samplers((const char *const[]){"u_source"}, 1);
    nt_postfx_fxaa_init();
    /* The fake finishes the program's link at the next begin_frame. */
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_draw_trace_reset(true);
}

void tearDown(void) {
    nt_postfx_fxaa_shutdown();
    nt_gfx_shutdown();
}

/* One fullscreen triangle into the caller's pass: no pass, target or texture of its own. */
static void test_draw_records_one_triangle_in_the_callers_pass(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_render_target_t dest = make_target(64, 32);
    uint32_t targets_before = nt_gfx_fake_render_target_create_count();
    uint32_t textures_before = nt_gfx_fake_texture_create_count();

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = dest});
    TEST_ASSERT_TRUE(nt_postfx_fxaa_draw(source));
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pass_target_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_render_target_backend_id(dest), nt_gfx_fake_pass_target_at(0));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_draw_trace_count());
    nt_gfx_fake_draw_t draw = nt_gfx_fake_draw_trace_at(0);
    TEST_ASSERT_EQUAL_UINT32(0, draw.num_indices);
    TEST_ASSERT_EQUAL_UINT32(0, draw.first_vertex);
    TEST_ASSERT_EQUAL_UINT32(3, draw.num_vertices);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(source), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(targets_before, nt_gfx_fake_render_target_create_count());
    TEST_ASSERT_EQUAL_UINT32(textures_before, nt_gfx_fake_texture_create_count());
}

/* The taps sit between texels, so the bound sampler is LINEAR whatever the source's default filter. */
static void test_draw_binds_its_own_linear_clamp_sampler(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = make_target(64, 32)});
    TEST_ASSERT_TRUE(nt_postfx_fxaa_draw(source));
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    /* make_sampler dedupes, so the same desc names the module's sampler. */
    nt_sampler_t expected = nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR, .wrap_u = NT_WRAP_CLAMP_TO_EDGE, .wrap_v = NT_WRAP_CLAMP_TO_EDGE});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_test_sampler_backend_id(expected));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_sampler_backend_id(expected), nt_gfx_fake_last_sampler(0));
}

static void test_draw_records_nothing_and_says_so_while_its_program_links(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_render_target_t dest = make_target(64, 32);
    nt_gfx_fake_hold_program_links(true);
    nt_postfx_fxaa_restore_gpu();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = dest});
    TEST_ASSERT_FALSE(nt_postfx_fxaa_draw(source));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_count());

    nt_gfx_fake_hold_program_links(false);
    nt_gfx_begin_frame(0, 0);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = dest});
    TEST_ASSERT_TRUE(nt_postfx_fxaa_draw(source));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_draw_trace_count());
    nt_gfx_begin_frame(0, 0);
}

/* A second loss can land inside restore: the draw reports false without asserting, and the next restore rebuilds. */
static void test_a_loss_during_restore_is_retried_by_the_next_one(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_gfx_fake_set_context_lost(true);
    nt_postfx_fxaa_restore_gpu();
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_postfx_fxaa_draw(source));
    nt_gfx_end_frame();
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_postfx_fxaa_restore_gpu();
    /* The loss turned the caller's texture into a husk; the owner makes it again. */
    nt_gfx_destroy_texture(source);
    source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_render_target_t dest = make_target(64, 32);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = dest});
    TEST_ASSERT_TRUE(nt_postfx_fxaa_draw(source));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_draw_trace_count());
    nt_gfx_begin_frame(0, 0);
}

static void test_a_source_that_is_not_sampled_color_asserts_without_draw(void) {
    nt_texture_t integer = make_source(NT_TEXTURE_FORMAT_RG16UI);
    nt_texture_t depth = make_source(NT_TEXTURE_FORMAT_DEPTH24);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = make_target(64, 32)});
    NT_TEST_EXPECT_ASSERT(nt_postfx_fxaa_draw((nt_texture_t){0}));
    NT_TEST_EXPECT_ASSERT(nt_postfx_fxaa_draw(integer));
    NT_TEST_EXPECT_ASSERT(nt_postfx_fxaa_draw(depth));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_count());
}

static void test_lifecycle_misuse_asserts(void) {
    NT_TEST_EXPECT_ASSERT(nt_postfx_fxaa_init());

    nt_postfx_fxaa_shutdown();
    /* Restoring an inactive module is a no-op: a game restores every module it might own. */
    nt_postfx_fxaa_restore_gpu();
    NT_TEST_EXPECT_ASSERT(nt_postfx_fxaa_draw(make_source(NT_TEXTURE_FORMAT_RGBA8)));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_draw_records_one_triangle_in_the_callers_pass);
    RUN_TEST(test_draw_binds_its_own_linear_clamp_sampler);
    RUN_TEST(test_draw_records_nothing_and_says_so_while_its_program_links);
    RUN_TEST(test_a_loss_during_restore_is_retried_by_the_next_one);
    RUN_TEST(test_a_source_that_is_not_sampled_color_asserts_without_draw);
    RUN_TEST(test_lifecycle_misuse_asserts);
    return UNITY_END();
}
