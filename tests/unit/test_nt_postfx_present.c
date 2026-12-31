#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h"
#include "postfx/nt_postfx_present.h"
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

/* The fake finishes program links at begin_frame. */
static void next_frame(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

void setUp(void) {
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 3, .max_programs = 2, .max_pipelines = 2, .max_buffers = 4, .max_textures = 16, .max_meshes = 1, .max_vertex_inputs = 1, .max_render_targets = 8));
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_reset();
    nt_gfx_fake_set_samplers((const char *const[]){"u_source"}, 1);
    nt_postfx_present_init();
    next_frame();
    nt_gfx_fake_draw_trace_reset(true);
}

void tearDown(void) {
    nt_postfx_present_shutdown();
    nt_gfx_shutdown();
}

/* Presents source with one call in a pass on a fresh target and returns the program it drew with. */
static nt_program_t program_of(void (*present)(nt_texture_t), nt_texture_t source) {
    const uint32_t draws_before = nt_gfx_fake_draw_trace_count();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = make_target(64, 32)});
    present(source);
    nt_gfx_end_pass();
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(draws_before + 1U, nt_gfx_fake_draw_trace_count());
    return nt_gfx_fake_draw_trace_at(draws_before).program;
}

/* One fullscreen triangle each into the caller's pass, with no pass, target or texture of the module's own.
 * FXAA samples through a LINEAR clamp sampler whatever the source's filter (its taps fall between texels),
 * the copy through the source's own sampler. */
static void test_fxaa_and_copy_draw_one_triangle_each_with_their_own_program(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_render_target_t dest = make_target(64, 32);
    const uint32_t targets_before = nt_gfx_fake_render_target_create_count();
    const uint32_t textures_before = nt_gfx_fake_texture_create_count();

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = dest});
    nt_postfx_present_fxaa(source);
    nt_postfx_present_copy(source);
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pass_target_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_render_target_backend_id(dest), nt_gfx_fake_pass_target_at(0));
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_NOT_EQUAL_UINT32(nt_gfx_fake_draw_trace_at(0).program.id, nt_gfx_fake_draw_trace_at(1).program.id);
    for (uint32_t i = 0; i < 2; i++) {
        const nt_gfx_fake_draw_t draw = nt_gfx_fake_draw_trace_at(i);
        TEST_ASSERT_EQUAL_UINT32(0, draw.num_indices);
        TEST_ASSERT_EQUAL_UINT32(0, draw.first_vertex);
        TEST_ASSERT_EQUAL_UINT32(3, draw.num_vertices);
    }
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(source), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(targets_before, nt_gfx_fake_render_target_create_count());
    TEST_ASSERT_EQUAL_UINT32(textures_before, nt_gfx_fake_texture_create_count());
    nt_gfx_begin_frame(0, 0);

    /* make_sampler dedupes, so equal descs name the module's sampler and the source's NEAREST default. */
    const nt_sampler_t linear =
        nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR, .wrap_u = NT_WRAP_CLAMP_TO_EDGE, .wrap_v = NT_WRAP_CLAMP_TO_EDGE});
    const nt_sampler_t nearest =
        nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_NEAREST, .mag_filter = NT_FILTER_NEAREST, .wrap_u = NT_WRAP_CLAMP_TO_EDGE, .wrap_v = NT_WRAP_CLAMP_TO_EDGE});
    TEST_ASSERT_NOT_EQUAL_UINT32(nt_gfx_test_sampler_backend_id(linear), nt_gfx_test_sampler_backend_id(nearest));
    (void)program_of(nt_postfx_present_fxaa, source);
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_sampler_backend_id(linear), nt_gfx_fake_last_sampler(0));
    (void)program_of(nt_postfx_present_copy, source);
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_sampler_backend_id(nearest), nt_gfx_fake_last_sampler(0));
}

/* While only the FXAA program links, the FXAA call presents a plain copy, so the caller needs no branch. */
static void test_fxaa_draws_the_copy_until_its_program_links(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_gfx_fake_hold_program_link("postfx/fxaa");
    nt_postfx_present_restore_gpu();
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(program_of(nt_postfx_present_copy, source).id, program_of(nt_postfx_present_fxaa, source).id);

    nt_gfx_fake_hold_program_link(NULL);
    next_frame();
    TEST_ASSERT_NOT_EQUAL_UINT32(program_of(nt_postfx_present_copy, source).id, program_of(nt_postfx_present_fxaa, source).id);
}

static void test_nothing_is_recorded_while_both_programs_link(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_gfx_fake_hold_program_links(true);
    nt_postfx_present_restore_gpu();
    next_frame();

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = make_target(64, 32)});
    nt_postfx_present_fxaa(source);
    nt_postfx_present_copy(source);
    nt_gfx_end_pass();
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_count());
}

/* A loss frees the programs and leaves the source a husk: the draws return before touching the source, and a restore on the
 * still-lost context makes nothing. The restore after the context returns rebuilds. */
static void test_a_lost_context_draws_nothing_and_the_next_restore_rebuilds(void) {
    nt_texture_t source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    nt_gfx_fake_set_context_lost(true);
    next_frame();
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(source));
    nt_postfx_present_fxaa(source);
    nt_postfx_present_copy(source);
    nt_postfx_present_restore_gpu();
    nt_gfx_end_frame();
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_postfx_present_restore_gpu();
    /* A husk source asserts even while the programs relink, before gfx would see the bind. */
    NT_TEST_EXPECT_ASSERT(nt_postfx_present_copy(source));
    /* The owner destroys its husk and makes the source again. */
    nt_gfx_destroy_texture(source);
    source = make_source(NT_TEXTURE_FORMAT_RGBA8);
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_count());

    TEST_ASSERT_NOT_EQUAL_UINT32(program_of(nt_postfx_present_copy, source).id, program_of(nt_postfx_present_fxaa, source).id);
}

/* Checked even while the programs link, before gfx would see the bind. */
static void test_a_source_that_is_not_sampled_color_asserts_without_draw(void) {
    nt_texture_t integer = make_source(NT_TEXTURE_FORMAT_RG16UI);
    nt_texture_t depth = make_source(NT_TEXTURE_FORMAT_DEPTH24);
    nt_gfx_fake_hold_program_links(true);
    nt_postfx_present_restore_gpu();
    next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = make_target(64, 32)});
    NT_TEST_EXPECT_ASSERT(nt_postfx_present_fxaa((nt_texture_t){0}));
    NT_TEST_EXPECT_ASSERT(nt_postfx_present_copy(integer));
    NT_TEST_EXPECT_ASSERT(nt_postfx_present_fxaa(depth));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_count());
    nt_gfx_begin_frame(0, 0);
}

static void test_lifecycle_misuse_asserts(void) {
    NT_TEST_EXPECT_ASSERT(nt_postfx_present_init());

    nt_postfx_present_shutdown();
    /* Restoring an inactive module is a no-op: a game restores every module it might own. */
    nt_postfx_present_restore_gpu();
    NT_TEST_EXPECT_ASSERT(nt_postfx_present_copy(make_source(NT_TEXTURE_FORMAT_RGBA8)));
    NT_TEST_EXPECT_ASSERT(nt_postfx_present_fxaa(make_source(NT_TEXTURE_FORMAT_RGBA8)));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_fxaa_and_copy_draw_one_triangle_each_with_their_own_program);
    RUN_TEST(test_fxaa_draws_the_copy_until_its_program_links);
    RUN_TEST(test_nothing_is_recorded_while_both_programs_link);
    RUN_TEST(test_a_lost_context_draws_nothing_and_the_next_restore_rebuilds);
    RUN_TEST(test_a_source_that_is_not_sampled_color_asserts_without_draw);
    RUN_TEST(test_lifecycle_misuse_asserts);
    return UNITY_END();
}
