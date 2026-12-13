#include <string.h>

#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_frame.h"
#include "graphics/nt_gfx_internal.h"
#include "log/nt_log.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_gfx_test_notes.h"
#include "unity.h"

static uint32_t s_error_logs;
static nt_program_t s_draw_program; /* linked by setUp's begin_frame */

static void count_error_logs(nt_log_level_t level, const char *domain, const char *msg, void *user) {
    (void)domain;
    (void)msg;
    (void)user;
    s_error_logs += level == NT_LOG_LEVEL_ERROR;
}

void setUp(void) {
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 256;
    desc.capture_string_capacity = 16384;
    desc.frame_capacity[NT_GFX_FRAME_VERTEX] = 4096;
    desc.frame_capacity[NT_GFX_FRAME_UNIFORM] = 4096;
    nt_gfx_init(&desc);
    s_draw_program = nt_gfx_fake_make_program(NULL, 0);
    nt_gfx_begin_frame(0, 0);
}

void tearDown(void) {
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
}

static void draw_setup(void) {
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_draw_program});
    nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(vi);
}

static void draw_teardown(void) { nt_gfx_end_pass(); }

#if NT_GFX_CAPTURE_ENABLED
static void record_next_frame(void) {
    nt_gfx_capture_request();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

static uint32_t result_of(nt_gfx_capture_view_t capture, nt_gfx_operation_t operation, nt_gfx_object_kind_t kind) {
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == operation && e->object_kind == kind) {
            result = (uint32_t)e->result;
        }
    }
    return result;
}
#endif

static void test_passes_sum_and_begin_frame_resets(void) {
    TEST_ASSERT_EQUAL_UINT64(2, g_nt_gfx.counters.frame_sequence);
    draw_setup();
    nt_gfx_draw(0, 3);
    draw_teardown();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    draw_setup();
    nt_gfx_draw_instanced(0, 6, 4);
    draw_teardown();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT64(2, g_nt_gfx.last_frame.frame_sequence);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_draw_calls(&g_nt_gfx.last_frame));
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_DRAW_INSTANCED]);
    TEST_ASSERT_EQUAL_UINT64(27, g_nt_gfx.last_frame.vertices);
    TEST_ASSERT_EQUAL_UINT64(4, g_nt_gfx.last_frame.instances);
    TEST_ASSERT_EQUAL_UINT32(2, g_nt_gfx.last_frame.accepted[NT_GFX_OP_PIPELINE]);
    /* Closing a frame opens the next one with fresh counters. */
    TEST_ASSERT_EQUAL_UINT64(3, g_nt_gfx.counters.frame_sequence);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_draw_calls(&g_nt_gfx.counters));

    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT64(3, g_nt_gfx.last_frame.frame_sequence);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_draw_calls(&g_nt_gfx.last_frame));
}

static void test_instanced_products_are_widened_before_multiplication(void) {
    draw_setup();
    nt_gfx_draw_instanced(0, 65538, 65537);
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(4295163906), g_nt_gfx.counters.vertices);
    draw_teardown();
}

/* begin_frame wipes a new loss; pass calls on the lost context are no-ops, not traps. */
static void test_loss_is_wiped_at_begin_frame_and_pass_calls_are_no_ops(void) {
    nt_program_t program = nt_gfx_fake_make_program(NULL, 0);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_gfx_program_ready(program));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();

    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored); /* the whole iteration sees it */
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_restored);
}

/* A loss no failing call meets changes no state: its work is issued and does nothing, and the next begin_frame wipes. */
static void test_loss_during_an_iteration_is_wiped_at_the_next_begin_frame(void) {
    nt_program_t program = nt_gfx_fake_make_program(NULL, 0);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(program));
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_gfx_program_ready(program));
}

/* The first create that meets a loss the browser has not reported yet latches it with one error log; later creates end CONTEXT_LOST quietly. */
static void test_the_first_create_on_a_loss_latches_it_with_one_log(void) {
    const nt_buffer_desc_t buffer_desc = {.type = NT_BUFFER_VERTEX, .size = 8};
    const nt_texture_desc_t texture_desc = {.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8};
    const nt_render_target_desc_t rt_desc = {.color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8})};
    const nt_shader_desc_t shader_desc = {.type = NT_SHADER_VERTEX, .source = "void main(){}"};
    nt_gfx_fake_set_context_lost(true);
    s_error_logs = 0;
    for (uint32_t known = 0; known < 2; known++) {
        TEST_ASSERT_EQUAL(known != 0, g_nt_gfx.context_lost);
        TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_buffer(&buffer_desc).id);
        TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
        TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_texture(&texture_desc).id);
        TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_render_target(&rt_desc).id);
        TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_shader(&shader_desc).id);
        TEST_ASSERT_EQUAL_UINT32(known == 0 && NT_LOG_MIN_LEVEL <= NT_LOG_LEVEL_ERROR ? 1U : 0U, s_error_logs);
        nt_gfx_end_frame();
        nt_gfx_begin_frame(0, 0);
        s_error_logs = 0;
    }
}

/* A loss and restore between two iterations (a background tab) wipe and restore in one begin_frame. */
static void test_loss_and_restore_between_iterations_restore_in_one_begin_frame(void) {
    nt_program_t program = nt_gfx_fake_make_program(NULL, 0);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    TEST_ASSERT_FALSE(nt_gfx_program_ready(program));
}

/* Owners create in a straight line: once a failed create latched the loss, every dependent create and draw takes its lost path. */
static void test_a_latched_loss_carries_a_whole_creation_chain(void) {
    nt_gfx_fake_set_context_lost(true);
    s_error_logs = 0;
    const nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    const nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    const nt_program_t program = nt_gfx_make_program(vs, fs, NULL);
    const nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    const nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 64});
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){
        .layout = {.attr_count = 1, .stride = 12, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3}}},
        .vertex_buffer = vbo,
    });
    TEST_ASSERT_EQUAL_UINT32(0, vs.id | fs.id | program.id | pipeline.id | vbo.id | vi.id);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(vi);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    TEST_ASSERT_EQUAL_UINT32(NT_LOG_MIN_LEVEL <= NT_LOG_LEVEL_ERROR ? 1U : 0U, s_error_logs);
    nt_gfx_destroy_vertex_input(vi);
    nt_gfx_destroy_buffer(vbo);
    nt_gfx_destroy_program(program);
    nt_gfx_destroy_shader(fs);
    nt_gfx_destroy_shader(vs);
    nt_gfx_destroy_texture((nt_texture_t){0});
    nt_gfx_deactivate_mesh(0);
    TEST_ASSERT_EQUAL_UINT32(NT_LOG_MIN_LEVEL <= NT_LOG_LEVEL_ERROR ? 1U : 0U, s_error_logs);
}

/* A pass and a segment that opened before the loss latched still close, so the frame ends normally. */
static void test_a_loss_latched_inside_a_pass_closes_the_pass(void) {
#if NT_GFX_CAPTURE_ENABLED
    record_next_frame();
#endif
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_begin_segment("latched");
    nt_gfx_fake_set_context_lost(true);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}).id);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_gfx_end_segment();
    nt_gfx_end_pass();
#if NT_GFX_CAPTURE_ENABLED
    const nt_gfx_capture_view_t capture = nt_test_capture_open();
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_ACCEPTED, result_of(capture, NT_GFX_OP_END_PASS, NT_GFX_OBJECT_NONE));
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_ACCEPTED, result_of(capture, NT_GFX_OP_SEGMENT_END, NT_GFX_OBJECT_NONE));
#endif
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
}

/* Init on a lost context probes zero caps and must not make frame buffers on them: it latches the loss. */
static void test_init_on_a_lost_context_latches_the_loss(void) {
    nt_gfx_shutdown();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.frame_capacity[NT_GFX_FRAME_VERTEX] = 4096;
    nt_gfx_init(&desc);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_gfx_fake_set_context_lost(false);
}

/* The latch keeps the tables until begin_frame takes the lost event, also when the context is back by then. */
static void test_a_latched_loss_wipes_when_its_event_is_taken(void) {
    for (uint32_t taken = 0; taken < 2; taken++) {
        const nt_program_t program = nt_gfx_fake_make_program(NULL, 0);
        nt_test_gfx_link_wait(program, 0, 0);
        nt_gfx_fake_set_context_lost(true);
        TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}).id);
        TEST_ASSERT_TRUE(nt_gfx_program_ready(program));
        if (taken == 0) {
            nt_gfx_end_frame();
            nt_gfx_begin_frame(0, 0);
            TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
            TEST_ASSERT_FALSE(nt_gfx_program_ready(program));
        }
        nt_gfx_fake_set_context_lost(false);
        nt_gfx_end_frame();
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
        TEST_ASSERT_FALSE(nt_gfx_program_ready(program));
        nt_gfx_destroy_program(program);
    }
}

/* Failures outside the create calls confirm a loss too: a sampler recreate on a cache hit and a readback. */
static void test_a_sampler_recreate_and_a_readback_latch_a_loss(void) {
    const nt_sampler_desc_t desc = {.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR};
    const nt_sampler_t sampler = nt_gfx_make_sampler(&desc);
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
#if NT_GFX_CAPTURE_ENABLED
    record_next_frame();
#endif
    nt_gfx_fake_set_context_lost(true);
    TEST_ASSERT_EQUAL_UINT32(sampler.id, nt_gfx_make_sampler(&desc).id);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
#if NT_GFX_CAPTURE_ENABLED
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_CONTEXT_LOST, result_of(nt_test_capture_open(), NT_GFX_OP_CREATE, NT_GFX_OBJECT_SAMPLER));
#endif

    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(1, 1);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    nt_gfx_end_frame();
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    uint8_t pixel[4];
    nt_gfx_fake_set_context_lost(true);
    TEST_ASSERT_FALSE(nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, 1, 1, pixel, sizeof(pixel)));
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_gfx_begin_frame(0, 0);
}

/* Loading after init lands in the first frame, so its creations are counted like any frame's. */
static void test_first_frame_counts_initial_resource_creation(void) {
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    nt_gfx_init(&desc);
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8});
    (void)nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    (void)nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT64(1, g_nt_gfx.last_frame.frame_sequence);
    /* The three loads; the texture also creates its default sampler, and init the default uniform stream's buffer. */
    TEST_ASSERT_EQUAL_UINT32(5, g_nt_gfx.last_frame.accepted[NT_GFX_OP_CREATE]);
}

/* The devapi capture readback runs after end_frame: work there is legal and counts in the open frame. */
static void test_work_after_end_frame_counts_in_the_open_frame(void) {
    nt_gfx_end_frame();
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8});
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.last_frame.accepted[NT_GFX_OP_CREATE]);
}

static void test_shutdown_discards_an_open_frame(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    draw_setup();
    nt_gfx_draw(0, 3);
    draw_teardown();
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    nt_gfx_init(&desc);
    TEST_ASSERT_EQUAL_UINT64(0, g_nt_gfx.last_frame.frame_sequence);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_draw_calls(&g_nt_gfx.counters));
    TEST_ASSERT_EQUAL_UINT64(1, g_nt_gfx.counters.frame_sequence);
}

static void test_clear_preserves_bound_draw_state(void) {
    draw_setup();
    nt_gfx_apply_texture_bindings(NULL, 0);
    uint32_t pipeline = nt_gfx_test_bound_pipeline();
    uint32_t input = nt_gfx_test_bound_vertex_input();
    bool textures = nt_gfx_test_texture_set_applied();
    nt_gfx_clear(&(nt_clear_desc_t){.color = true, .depth = true, .clear_depth = 0.5F});
    TEST_ASSERT_EQUAL_UINT32(pipeline, nt_gfx_test_bound_pipeline());
    TEST_ASSERT_EQUAL_UINT32(input, nt_gfx_test_bound_vertex_input());
    TEST_ASSERT_EQUAL(textures, nt_gfx_test_texture_set_applied());
    nt_gfx_draw(0, 3);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    draw_teardown();
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_clear_requires_an_open_pass_and_descriptor(void) {
    NT_TEST_EXPECT_ASSERT(nt_gfx_clear(&(nt_clear_desc_t){.color = true}));
    NT_TEST_EXPECT_ASSERT(nt_gfx_clear(&(nt_clear_desc_t){0}));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(nt_gfx_clear(NULL));
    nt_gfx_end_pass();
}

static void test_begin_frame_needs_the_open_frame_ended(void) {
    NT_TEST_EXPECT_ASSERT(nt_gfx_begin_frame(0, 0));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "begin_frame: the open frame has no nt_gfx_end_frame"));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(nt_gfx_begin_frame(0, 0));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "begin_frame: the open frame has no nt_gfx_end_frame"));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

static void test_end_frame_needs_an_open_frame_without_a_pass(void) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(nt_gfx_end_frame());
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "end_frame: needs an open frame with no open pass"));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    NT_TEST_EXPECT_ASSERT(nt_gfx_end_frame());
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "end_frame: needs an open frame with no open pass"));
}

static void test_begin_pass_needs_an_open_frame_without_a_pass_also_on_a_loss(void) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "begin_pass: needs an open frame with no open pass"));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    NT_TEST_EXPECT_ASSERT(nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "begin_pass: needs an open frame with no open pass"));
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_gfx_end_frame();
    NT_TEST_EXPECT_ASSERT(nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "begin_pass: needs an open frame with no open pass"));
}

static void test_scissor_and_viewport_require_an_open_pass(void) {
    NT_TEST_EXPECT_ASSERT(nt_gfx_set_scissor(0, 0, 1, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "set_scissor: must be called inside a pass"));
    NT_TEST_EXPECT_ASSERT(nt_gfx_set_scissor_enabled(true));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "set_scissor_enabled: must be called inside a pass"));
    NT_TEST_EXPECT_ASSERT(nt_gfx_set_viewport(0, 0, 1, 1));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "set_viewport: must be called inside a pass"));
}

static void test_bindings_require_an_open_pass(void) {
    const float block[4] = {0};
    NT_TEST_EXPECT_ASSERT(nt_gfx_bind_uniform_block(0, block, sizeof(block)));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "bind_uniform_block: must be called inside a pass"));
}

static void test_draw_state_in_a_pass_on_a_lost_context_does_not_assert(void) {
    const float block[4] = {0};
    nt_gfx_end_frame();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    /* On a lost context the game's pass opens without recording; its draw state calls return quietly. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_set_scissor(0, 0, 1, 1);
    nt_gfx_set_scissor_enabled(true);
    nt_gfx_set_viewport(0, 0, 1, 1);
    nt_gfx_bind_uniform_block(0, block, sizeof(block));
    TEST_ASSERT_EQUAL_UINT32(0, g_nt_gfx_stream.used);
    TEST_ASSERT_EQUAL_UINT32(0, g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used); /* nothing allocated */
    nt_gfx_end_pass();
}

static void test_segments_require_an_open_frame(void) {
    nt_gfx_end_frame();
    NT_TEST_EXPECT_ASSERT(nt_gfx_begin_segment("frame"));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "begin_segment: must be called inside a frame"));
    NT_TEST_EXPECT_ASSERT(nt_gfx_end_segment());
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "end_segment: must be called inside a frame"));
}
#endif

#if NT_GFX_CAPTURE_ENABLED
/* The begin_frame that consumes a request starts recording the frame it opens. */

static void test_resource_operations_keep_published_handles_after_destroy(void) {
    record_next_frame();
    nt_buffer_t buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 24});
    nt_gfx_destroy_buffer(buffer);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    bool created = false;
    bool destroyed = false;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->object_kind == NT_GFX_OBJECT_BUFFER && e->object == buffer.id && e->result == NT_GFX_RESULT_ACCEPTED) {
            created |= e->operation == NT_GFX_OP_CREATE;
            destroyed |= e->operation == NT_GFX_OP_DESTROY;
        }
    }
    TEST_ASSERT_TRUE(created);
    TEST_ASSERT_TRUE(destroyed);
}

static void test_clear_copies_requests_and_skips_known_loss(void) {
    const nt_clear_desc_t requests[2] = {{.color = true, .clear_color = {0.25F, 0.5F, 0.75F, 1}, .clear_depth = 0.25F}, {.depth = true, .clear_color = {0.75F, 0.25F, 0.5F, 1}, .clear_depth = 0.75F}};
    record_next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    for (uint32_t i = 0; i < 2; i++) {
        nt_clear_desc_t desc = requests[i];
        nt_gfx_clear(&desc);
        memset(&desc, 0, sizeof(desc));
    }
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    uint32_t found = 0;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *event = &capture.events[i];
        if (event->kind == NT_GFX_EVENT_OP && event->operation == NT_GFX_OP_CLEAR) {
            if (found >= 2) {
                TEST_FAIL_MESSAGE("Unexpected extra clear request");
                return;
            }
            TEST_ASSERT_EQUAL_MEMORY(requests[found].clear_color, event->data.clear.clear_color, sizeof(requests[found].clear_color));
            TEST_ASSERT_EQUAL_MEMORY(&requests[found].clear_depth, &event->data.clear.clear_depth, sizeof(float));
            TEST_ASSERT_EQUAL(requests[found].color, event->data.clear.color);
            TEST_ASSERT_EQUAL(requests[found].depth, event->data.clear.depth);
            found++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(2, found);
    TEST_ASSERT_EQUAL_UINT32(2, g_nt_gfx.last_frame.accepted[NT_GFX_OP_CLEAR]);
    nt_gfx_fake_set_context_lost(true);
    record_next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_clear(&(nt_clear_desc_t){.color = true});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_CONTEXT_LOST, result_of(nt_gfx_capture_read(), NT_GFX_OP_CLEAR, NT_GFX_OBJECT_RENDER_TARGET));
    TEST_ASSERT_EQUAL_UINT32(0, g_nt_gfx.last_frame.accepted[NT_GFX_OP_CLEAR]);
}

static void test_render_target_work_on_a_known_loss_ends_context_lost(void) {
    const nt_render_target_desc_t rt_desc = {.color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8})};
    nt_render_target_t target = nt_gfx_make_render_target(&rt_desc);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, target.id);
    nt_gfx_fake_set_context_lost(true);
    record_next_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_render_target(&rt_desc).id);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_CONTEXT_LOST, result_of(capture, NT_GFX_OP_CREATE, NT_GFX_OBJECT_RENDER_TARGET));
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
/* The frame rule traps before the destroy is recorded, so the capture holds no DESTROY at all. */
static void test_rejected_destroys_assert_inside_a_recorded_frame(void) {
    nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8});
    record_next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(nt_gfx_destroy_texture(texture));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "frame rule"));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    for (uint32_t i = 0; i < capture.count; i++) {
        TEST_ASSERT_FALSE(capture.events[i].operation == NT_GFX_OP_DESTROY && capture.events[i].object_kind == NT_GFX_OBJECT_TEXTURE);
    }
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_RGBA8, nt_gfx_texture_format(texture)); /* still alive */
}
#endif

/* The frontend INITIAL record carries the window size the frame began with. */
/* A frame's first record names what the frame starts on: the window size, the device and its uniform offset alignment. */
static void test_initial_frontend_records_the_window_size_and_the_device(void) {
    memcpy(g_nt_gfx_device_info.vendor, "ACME", sizeof("ACME"));
    memcpy(g_nt_gfx_device_info.renderer, "ACME Fast 9000", sizeof("ACME Fast 9000"));
    memcpy(g_nt_gfx_device_info.api_version, "4.6", sizeof("4.6"));
    nt_gfx_capture_request();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(320, 200);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    g_nt_gfx_device_info.vendor[0] = '\0';
    g_nt_gfx_device_info.renderer[0] = '\0';
    g_nt_gfx_device_info.api_version[0] = '\0';
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    const nt_gfx_event_t *frontend = &capture.events[0];
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_INITIAL_FRONTEND, frontend->detail);
    TEST_ASSERT_EQUAL_UINT32(320, frontend->data.frontend.width);
    TEST_ASSERT_EQUAL_UINT32(200, frontend->data.frontend.height);
    TEST_ASSERT_EQUAL_UINT32(256, frontend->data.frontend.ubo_align); /* the fake device's */
    TEST_ASSERT_EQUAL_STRING("ACME", capture.strings + frontend->data.frontend.vendor);
    TEST_ASSERT_EQUAL_STRING("ACME Fast 9000", capture.strings + frontend->data.frontend.renderer);
    TEST_ASSERT_EQUAL_STRING("4.6", capture.strings + frontend->data.frontend.api_version);
}

/* The wipe runs before the frame opens and the restore inside it, so the snapshot
 * shows the lost tables and the lost context's device, and one CONTEXT operation follows. */
static void test_restore_is_one_context_operation_after_the_lost_snapshot(void) {
    nt_program_t program = nt_gfx_fake_make_program(NULL, 0);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    nt_gfx_fake_set_uniform_buffer_offset_alignment(64); /* the context comes back on another device */
    nt_gfx_fake_lose_and_restore_context();
    record_next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    TEST_ASSERT_EQUAL_UINT32(64, g_nt_gfx.gpu_caps.uniform_buffer_offset_alignment);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_EVENT_INITIAL, capture.events[0].kind);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_INITIAL_FRONTEND, capture.events[0].detail);
    TEST_ASSERT_EQUAL_UINT32(1, capture.events[0].data.frontend.context_lost);
    TEST_ASSERT_EQUAL_UINT32(256, capture.events[0].data.frontend.ubo_align);
    uint32_t restores = 0;
    bool pipeline_defined = false;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        restores += e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTEXT && e->result == NT_GFX_RESULT_ACCEPTED;
        pipeline_defined |= e->kind == NT_GFX_EVENT_DEFINITION && e->object_kind == NT_GFX_OBJECT_PIPELINE && e->object == pipeline.id;
    }
    TEST_ASSERT_EQUAL_UINT32(1, restores);
    TEST_ASSERT_FALSE(pipeline_defined);
    TEST_ASSERT_EQUAL_UINT32(1, capture.counters.accepted[NT_GFX_OP_CONTEXT]);
    record_next_frame(); /* a snapshot taken on the restored context names it */
    const nt_gfx_capture_view_t next = nt_test_capture_open();
    TEST_ASSERT_EQUAL_UINT32(0, next.events[0].data.frontend.context_lost);
    TEST_ASSERT_EQUAL_UINT32(64, next.events[0].data.frontend.ubo_align);
}

/* A failed recreate leaves no context: the engine stays lost for good with one error log. */
static void test_failed_restore_stays_lost_with_one_error_log(void) {
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_fake_fail_next_backend_restore_lost();
    s_error_logs = 0;
    record_next_frame();
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
        nt_gfx_end_pass();
        nt_gfx_end_frame();
        nt_gfx_begin_frame(0, 0);
    }
    TEST_ASSERT_EQUAL_UINT32(NT_LOG_MIN_LEVEL <= NT_LOG_LEVEL_ERROR ? 1 : 0, s_error_logs);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_backend_restore_count());
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_CONTEXT_LOST, result_of(nt_gfx_capture_read(), NT_GFX_OP_CONTEXT, NT_GFX_OBJECT_NONE));
}

static void test_restore_meeting_a_new_loss_stays_lost_and_the_next_restore_works(void) {
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_fake_lose_context_during_next_restore();
    s_error_logs = 0;
    record_next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(g_nt_gfx.context_restored);
    TEST_ASSERT_EQUAL_UINT32(0, s_error_logs);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();

    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_CONTEXT_LOST, result_of(capture, NT_GFX_OP_CONTEXT, NT_GFX_OBJECT_NONE));
    TEST_ASSERT_EQUAL_UINT32(0, capture.counters.accepted[NT_GFX_OP_CONTEXT]);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
}

/* The explicit sampler outlives the loss; its backend is recreated lazily at the bind. */
static void test_lazy_sampler_recreate_on_a_latched_loss_ends_context_lost(void) {
    nt_sampler_t sampler = nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR});
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_program_t program = nt_gfx_fake_make_program((const char *const[]){"u_tex"}, 1);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    record_next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_fake_set_context_lost(true);
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = texture, .sampler = sampler};
    nt_gfx_apply_texture_bindings(&binding, 1);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_CONTEXT_LOST, result_of(capture, NT_GFX_OP_TEXTURE_SET, NT_GFX_OBJECT_PIPELINE));
}

/* A stage whose GPU object died with the context is unready, not a backend failure. */
static void test_link_with_a_stage_left_unready_by_a_loss_ends_unready(void) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_gfx_fake_lose_and_restore_context();
    record_next_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_program(vs, fs, NULL).id);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_UNREADY, result_of(nt_gfx_capture_read(), NT_GFX_OP_CREATE, NT_GFX_OBJECT_PROGRAM));
}

/* Loss frees render targets like vertex inputs, so the restore defines none. */
static void test_restore_defines_no_render_targets(void) {
    nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8})});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, target.id);
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(nt_gfx_render_target_valid(target));

    nt_gfx_fake_set_context_lost(false);
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    TEST_ASSERT_EQUAL_UINT32(1, capture.counters.accepted[NT_GFX_OP_CONTEXT]);
    for (uint32_t i = 0; i < capture.count; i++) {
        TEST_ASSERT_FALSE(capture.events[i].kind == NT_GFX_EVENT_DEFINITION && capture.events[i].object_kind == NT_GFX_OBJECT_RENDER_TARGET);
    }
}

/* Renderers make their pipeline on every material transition: a hit is one CACHE pair, no definition. */
static void test_pipeline_cache_hit_defines_nothing(void) {
    const nt_pipeline_desc_t desc = {.program = s_draw_program, .depth_test = true};
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&desc);
    record_next_frame();
    TEST_ASSERT_EQUAL_UINT32(pipeline.id, nt_gfx_make_pipeline(&desc).id);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    uint32_t start = 0;
    while (start < capture.count && capture.events[start].kind != NT_GFX_EVENT_OP) {
        start++;
    }
    uint32_t begins = 0;
    uint32_t cache = 0;
    for (uint32_t i = start; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        TEST_ASSERT_FALSE(e->kind == NT_GFX_EVENT_DEFINITION && e->object_kind == NT_GFX_OBJECT_PIPELINE);
        begins += (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_PIPELINE) ? 1U : 0U;
        cache += (e->kind == NT_GFX_EVENT_OP && e->object == pipeline.id && e->result == NT_GFX_RESULT_CACHE) ? 1U : 0U;
    }
    TEST_ASSERT_EQUAL_UINT32(1, begins);
    TEST_ASSERT_EQUAL_UINT32(1, cache);
}

static void test_sampler_cache_hit_defines_nothing(void) {
    const nt_sampler_desc_t sampler_desc = {.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR};
    nt_sampler_t sampler = nt_gfx_make_sampler(&sampler_desc);
    record_next_frame();
    TEST_ASSERT_EQUAL_UINT32(sampler.id, nt_gfx_make_sampler(&sampler_desc).id);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    /* The request starts after the inherited definitions. */
    uint32_t start = 0;
    while (start < capture.count && capture.events[start].kind != NT_GFX_EVENT_OP) {
        start++;
    }
    bool cache = false;
    for (uint32_t i = start; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        TEST_ASSERT_FALSE(e->kind == NT_GFX_EVENT_DEFINITION && e->object_kind == NT_GFX_OBJECT_SAMPLER);
        cache |= e->kind == NT_GFX_EVENT_OP && e->object == sampler.id && e->result == NT_GFX_RESULT_CACHE;
    }
    TEST_ASSERT_TRUE(cache);
}

/* Frame storage reaches its buffer inside the execution: one upload operation per storage. */
static void test_frame_storage_uploads_are_recorded_operations(void) {
    record_next_frame();
    uint32_t offset = 0;
    memset(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, 24, 4, &offset), 0, 24);
    draw_setup();
    nt_gfx_draw(0, 3);
    draw_teardown();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    uint32_t uploads = 0;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_BUFFER_UPLOAD) {
            TEST_ASSERT_EQUAL_UINT32(nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX).id, e->object);
            TEST_ASSERT_EQUAL_UINT64(24, e->data.upload.size);
            TEST_ASSERT_EQUAL_UINT32(0, e->data.upload.offset);
            uploads++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1, uploads);
    TEST_ASSERT_EQUAL_UINT32(1, capture.counters.accepted[NT_GFX_OP_BUFFER_UPLOAD]);
    TEST_ASSERT_EQUAL_UINT32(24, capture.counters.frame_bytes[NT_GFX_FRAME_VERTEX]);
}

static void test_creator_op_records_carry_their_handle_and_result(void) {
    record_next_frame();
    nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8})});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, target.id);
    /* A creator that ends without an object still records it as 0: a create that meets a loss. */
    nt_gfx_fake_set_context_lost(true);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}).id);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_depth = 1.0F});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    bool target_result = false;
    bool invalid_buffer = false;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        /* Every operation ended, and every gfx record's operation came before it. */
        TEST_ASSERT_TRUE(e->kind != NT_GFX_EVENT_OP || e->result != NT_GFX_RESULT_NONE);
        TEST_ASSERT_TRUE(e->kind > NT_GFX_EVENT_ARGUMENT || e->link <= i);
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CREATE) {
            target_result |= e->object_kind == NT_GFX_OBJECT_RENDER_TARGET && e->object == target.id && e->result == NT_GFX_RESULT_ACCEPTED;
            invalid_buffer |= e->object_kind == NT_GFX_OBJECT_BUFFER && e->object == 0 && e->result == NT_GFX_RESULT_CONTEXT_LOST;
        }
    }
    TEST_ASSERT_TRUE(target_result);
    TEST_ASSERT_TRUE(invalid_buffer);
}

/* accepted[] and the recorded ACCEPTED results come from the same END, per operation. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one frame mixes accepted, cached and rejected operations
static void test_accepted_counters_match_recorded_results(void) {
    record_next_frame();
    draw_setup();
    nt_gfx_draw(0, 3);
    nt_gfx_set_scissor_enabled(false); /* unchanged: a cache result, not counted */
    nt_gfx_bind_pipeline((nt_pipeline_t){0});
    draw_teardown();
    nt_gfx_fake_set_context_lost(true); /* a create that meets the loss ends CONTEXT_LOST, not counted */
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8});
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    uint32_t recorded[NT_GFX_OP_COUNT] = {0};
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->result == NT_GFX_RESULT_ACCEPTED) {
            recorded[e->operation]++;
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT32(0, recorded[NT_GFX_OP_DRAW]);
    for (uint32_t op = 0; op < NT_GFX_OP_COUNT; op++) {
        TEST_ASSERT_EQUAL_UINT32(recorded[op], capture.counters.accepted[op]);
    }
}

static void test_capture_defines_inherited_resources_and_unknown_scissor(void) {
    nt_buffer_t buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 24});
    record_next_frame();
    nt_gfx_destroy_buffer(buffer);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t initial = nt_gfx_capture_read();
    bool buffer_found = false;
    bool scissor_unknown = false;
    for (uint32_t i = 0; i < initial.count; i++) {
        const nt_gfx_event_t *e = &initial.events[i];
        if (e->kind == NT_GFX_EVENT_DEFINITION && e->object_kind == NT_GFX_OBJECT_BUFFER && e->object == buffer.id) {
            TEST_ASSERT_EQUAL_UINT64(24, e->data.buffer.size);
            buffer_found = true;
        }
        if (e->kind == NT_GFX_EVENT_INITIAL && e->operation == NT_GFX_OP_SCISSOR && e->result == NT_GFX_RESULT_UNKNOWN) {
            scissor_unknown = true;
        }
    }
    TEST_ASSERT_TRUE(buffer_found);
    TEST_ASSERT_TRUE(scissor_unknown);
}

static uint32_t initial_records(nt_gfx_capture_view_t capture, nt_gfx_operation_t operation, nt_gfx_result_t result) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < capture.count; i++) {
        count += (capture.events[i].kind == NT_GFX_EVENT_INITIAL && capture.events[i].operation == operation && capture.events[i].result == result) ? 1U : 0U;
    }
    return count;
}

/* A context loss forgets the scissor rectangle. */
static void test_capture_initial_state_forgets_lost_bindings(void) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_end_pass();
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(0, initial_records(capture, NT_GFX_OP_SCISSOR, NT_GFX_RESULT_UNKNOWN));

    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    capture = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(1, initial_records(capture, NT_GFX_OP_SCISSOR, NT_GFX_RESULT_UNKNOWN));
}

/* The initial-state definition of a texture in a capture of the next frame. */
static const nt_gfx_event_t *capture_texture_definition(nt_texture_t tex) {
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        if (e->kind == NT_GFX_EVENT_DEFINITION && e->object_kind == NT_GFX_OBJECT_TEXTURE && e->object == tex.id) {
            return e;
        }
    }
    return NULL;
}

/* A reused slot is a new object: the full handle differs, the backend is the slot; a husk has none. */
static void test_capture_defines_reused_slots_and_husks_without_backend(void) {
    static const uint8_t pixel[4] = {255, 255, 255, 255};
    const nt_texture_desc_t desc = {.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8, .data = pixel};
    nt_texture_t first = nt_gfx_make_texture(&desc);
    nt_gfx_destroy_texture(first);
    nt_texture_t reused = nt_gfx_make_texture(&desc);
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(first.id), nt_pool_slot_index(reused.id));
    TEST_ASSERT_NOT_EQUAL_UINT32(first.id, reused.id);
    const nt_gfx_event_t *live = capture_texture_definition(reused);
    TEST_ASSERT_NOT_NULL(live);
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(reused.id), live->data.texture.slot);

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    const nt_gfx_event_t *husk = capture_texture_definition(reused);
    TEST_ASSERT_NOT_NULL(husk);
    TEST_ASSERT_EQUAL_UINT32(0, husk->data.texture.slot);
}

/* An equal bind and a merged indexed draw each end CACHE in the capture. */
static void test_capture_shows_cache_for_equal_binds_and_merged_draws(void) {
    static const float verts[9] = {0};
    static const uint16_t indices[6] = {0, 1, 2, 0, 1, 2};
    nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = verts, .size = sizeof(verts)});
    nt_buffer_t ibo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_INDEX, .usage = NT_USAGE_IMMUTABLE, .data = indices, .size = sizeof(indices), .index_type = NT_INDEX_UINT16});
    nt_vertex_input_t vi = nt_gfx_make_vertex_input(
        &(nt_vertex_input_desc_t){.layout = {.attr_count = 1, .stride = 12, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3}}}, .vertex_buffer = vbo, .index_buffer = ibo});
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = nt_gfx_fake_make_program(NULL, 0)});
    record_next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    for (uint32_t repeat = 0; repeat < 2; repeat++) {
        nt_gfx_bind_pipeline(pipeline);
        nt_gfx_bind_vertex_input(vi);
        nt_gfx_set_viewport(0, 0, 4, 4);
        nt_gfx_draw_indexed(repeat * 3U, 3, 3);
    }
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    const nt_gfx_operation_t ops[] = {NT_GFX_OP_PIPELINE, NT_GFX_OP_VERTEX_INPUT, NT_GFX_OP_VIEWPORT, NT_GFX_OP_DRAW_INDEXED};
    for (uint32_t o = 0; o < sizeof(ops) / sizeof(ops[0]); o++) {
        uint32_t cache = 0;
        for (uint32_t i = 0; i < capture.count; i++) {
            const nt_gfx_event_t *e = &capture.events[i];
            cache += (e->kind == NT_GFX_EVENT_OP && e->operation == ops[o] && e->result == NT_GFX_RESULT_CACHE) ? 1U : 0U;
        }
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, cache, "one CACHE result per operation");
    }
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&capture.counters));
}

/* The scissor rectangle carries over frames: the snapshot shows the state the GL context holds.
 * A block bind always records; its BEGIN carries the resolved range. */
static void test_capture_initial_state_holds_carried_over_bindings(void) {
    const uint8_t block[128] = {0};
    const nt_buffer_t ubo = nt_gfx_frame_buffer(NT_GFX_FRAME_UNIFORM);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_end_pass();
    record_next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_bind_uniform_block(4, block, sizeof(block));
    nt_gfx_bind_uniform_block(5, block, sizeof(block)); /* offset 256 */
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    bool scissor_found = false;
    uint32_t ubo_begins = 0;
    uint32_t cache_results = 0;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        if (e->kind == NT_GFX_EVENT_INITIAL && e->operation == NT_GFX_OP_SCISSOR) {
            TEST_ASSERT_EQUAL_INT32(1, e->data.rect.x);
            TEST_ASSERT_EQUAL_INT32(2, e->data.rect.y);
            TEST_ASSERT_EQUAL_INT32(3, e->data.rect.width);
            TEST_ASSERT_EQUAL_INT32(4, e->data.rect.height);
            scissor_found = true;
        }
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_UBO && e->data.ubo.slot == 5) {
            TEST_ASSERT_EQUAL_UINT32(ubo.id, e->object);
            TEST_ASSERT_EQUAL_UINT32(256, e->data.ubo.offset);
            TEST_ASSERT_EQUAL_UINT32(128, e->data.ubo.size);
            ubo_begins++;
        }
        if (e->kind == NT_GFX_EVENT_OP && (e->operation == NT_GFX_OP_SCISSOR || e->operation == NT_GFX_OP_UBO) && e->result == NT_GFX_RESULT_CACHE) {
            cache_results++;
        }
    }
    TEST_ASSERT_TRUE(scissor_found);
    TEST_ASSERT_EQUAL_UINT32(1, ubo_begins);
    TEST_ASSERT_EQUAL_UINT32(1, cache_results); /* the scissor; a block bind never ends CACHE */
}

/* Size and formats come from the borrowed textures. */
static void test_depth_only_render_target_definition_has_no_color_fields(void) {
    nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 64, .height = 32, .format = NT_TEXTURE_FORMAT_DEPTH16});
    record_next_frame();
    nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = depth});
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const uint32_t depth_id = depth.id;
    TEST_ASSERT_NOT_EQUAL_UINT32(0, depth_id);
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_FALSE(capture.overflow);
    uint32_t definitions = 0;
    for (uint32_t i = 0; i < capture.count; i++) {
        const nt_gfx_event_t *e = &capture.events[i];
        if (e->kind != NT_GFX_EVENT_DEFINITION || e->object_kind != NT_GFX_OBJECT_RENDER_TARGET || e->object != rt.id) {
            continue;
        }
        TEST_ASSERT_EQUAL_UINT32(0, e->data.render_target.color);
        TEST_ASSERT_EQUAL_UINT32(depth_id, e->data.render_target.depth);
        TEST_ASSERT_EQUAL_UINT32(0, e->data.render_target.color_format);
        TEST_ASSERT_EQUAL_UINT32(NT_TEXTURE_FORMAT_DEPTH16, e->data.render_target.depth_format);
        TEST_ASSERT_EQUAL_UINT32(64, e->data.render_target.width);
        TEST_ASSERT_EQUAL_UINT32(32, e->data.render_target.height);
        definitions++;
    }
    TEST_ASSERT_EQUAL_UINT32(1, definitions);
}

static void test_draw_trace_preserves_arguments_and_live_prefix(void) {
    nt_program_t program = nt_gfx_fake_make_program(NULL, 0);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    record_next_frame();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(vi);
    uint32_t start = nt_test_capture_open().count;
    nt_gfx_draw_instanced(7, 9, 5);
    nt_gfx_capture_view_t live = nt_test_capture_open();
    bool found = false;
    for (uint32_t i = start; i < live.count; i++) {
        const nt_gfx_event_t *e = &live.events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_DRAW_INSTANCED) {
            TEST_ASSERT_EQUAL_UINT32(7, e->data.draw.first);
            TEST_ASSERT_EQUAL_UINT32(9, e->data.draw.vertices);
            TEST_ASSERT_EQUAL_UINT32(5, e->data.draw.instances);
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    nt_gfx_event_t copy[64];
    TEST_ASSERT_TRUE(live.count <= 64);
    memcpy(copy, live.events, live.count * sizeof(copy[0]));
    nt_gfx_draw(1, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_MEMORY(copy, live.events, live.count * sizeof(copy[0]));
}

static void test_capture_prefix_lifetime_and_saved_snapshot(void) {
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_capture_read().count);
    record_next_frame();
    nt_gfx_capture_view_t before = nt_test_capture_open();
    TEST_ASSERT_EQUAL_UINT64(0, before.counters.frame_sequence);
    TEST_ASSERT_TRUE(before.count > 0);
    nt_gfx_event_t saved = before.events[0];
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_counters_t snapshot = g_nt_gfx.last_frame;
    nt_gfx_capture_view_t after = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_MEMORY(&saved, &before.events[0], sizeof(saved));
    TEST_ASSERT_TRUE(after.count > before.count);
    TEST_ASSERT_GREATER_THAN_UINT32(0, after.execute_begin);
    TEST_ASSERT_EQUAL_MEMORY(&snapshot, &after.counters, sizeof(snapshot));

    /* Unrecorded frames keep the finalized capture. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_view_t retained = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(after.count, retained.count);
    TEST_ASSERT_EQUAL_UINT32(after.execute_begin, retained.execute_begin);
    TEST_ASSERT_EQUAL_UINT32(after.execute_end, retained.execute_end);
    TEST_ASSERT_EQUAL_MEMORY(&after.counters, &retained.counters, sizeof(snapshot));
    TEST_ASSERT_EQUAL_MEMORY(&saved, &retained.events[0], sizeof(saved));

    /* A request leaves the finished capture intact until its begin_frame starts recording. */
    nt_gfx_capture_request();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    nt_gfx_capture_view_t pending = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(after.count, pending.count);
    TEST_ASSERT_EQUAL_MEMORY(&after.counters, &pending.counters, sizeof(snapshot));
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

static void test_capture_overflow_does_not_stop_counters(void) {
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 1;
    desc.capture_string_capacity = 16384;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_counters_t *snapshot = &g_nt_gfx.last_frame;
    nt_gfx_capture_view_t capture = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(1, capture.count);
    TEST_ASSERT_TRUE(capture.overflow);
    TEST_ASSERT_EQUAL_UINT64(snapshot->frame_sequence, capture.counters.frame_sequence);
}

static void test_capture_request_records_only_the_next_frame(void) {
    nt_gfx_capture_request();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_capture_read().count);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_GREATER_THAN_UINT32(0, nt_test_capture_open().count);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_capture_read().count);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    uint64_t sequence = nt_gfx_capture_read().counters.frame_sequence;
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT64(sequence, nt_gfx_capture_read().counters.frame_sequence);
}

/* A request during a recorded frame records the next frame too; the finished one stays readable. */
static void test_request_during_recorded_frame_records_the_next_frame(void) {
    record_next_frame();
    const uint64_t first = g_nt_gfx.counters.frame_sequence;
    nt_gfx_capture_request();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.capture_recording);
    nt_gfx_capture_view_t finished = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT64(first, finished.counters.frame_sequence);
    TEST_ASSERT_GREATER_THAN_UINT32(0, finished.execute_begin);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.capture_recording);
    TEST_ASSERT_EQUAL_UINT64(first + 1U, nt_gfx_capture_read().counters.frame_sequence);
}

/* Frame f issues f + 1 passes and one note naming f. */
static void issue_frame(uint32_t f) {
    for (uint32_t p = 0; p <= f; p++) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
        nt_gfx_end_pass();
    }
    NT_GFX_NOTE("frame", NT_NOTE_U32("f", f));
}

static void expect_frame(nt_gfx_capture_view_t view, uint32_t f, uint64_t sequence) {
    TEST_ASSERT_EQUAL_UINT64(sequence, view.counters.frame_sequence);
    uint32_t passes = 0;
    uint32_t noted = UINT32_MAX;
    for (uint32_t i = 0; i < view.count; i++) {
        passes += view.events[i].kind == NT_GFX_EVENT_OP && view.events[i].operation == NT_GFX_OP_PASS;
        if (view.events[i].kind == NT_GFX_EVENT_NOTE_FIELD) {
            noted = view.events[i].field.value.u32;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(f + 1U, passes);
    TEST_ASSERT_EQUAL_UINT32(f, noted);
}

/* Continuous capture records every frame from the next begin_frame; each finished frame, complete with
   its counters, stays readable for the whole next frame; off lets the frame recording finish and
   records nothing after it. The halves alternate, so frames 0 and 1 also prove the second half. */
static void test_continuous_capture_keeps_each_finished_frame_for_the_next_frame(void) {
    nt_gfx_capture_set_continuous(true);
    TEST_ASSERT_FALSE(g_nt_gfx.capture_recording);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_capture_read().count); /* nothing finished yet */
    nt_gfx_capture_view_t finished = {0};
    for (uint32_t f = 0; f < 4; f++) {
        const uint64_t sequence = g_nt_gfx.counters.frame_sequence;
        issue_frame(f);
        if (f > 0) { /* the frame before, intact through this whole frame */
            expect_frame(finished, f - 1U, sequence - 1U);
        }
        nt_gfx_end_frame();
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_TRUE(g_nt_gfx.capture_recording);
        finished = nt_gfx_capture_read();
        TEST_ASSERT_EQUAL_MEMORY(&g_nt_gfx.last_frame, &finished.counters, sizeof(finished.counters));
        expect_frame(finished, f, sequence);
    }
    nt_gfx_capture_set_continuous(false);
    const uint64_t last = g_nt_gfx.counters.frame_sequence;
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.capture_recording);
    TEST_ASSERT_EQUAL_UINT64(last, nt_gfx_capture_read().counters.frame_sequence);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT64(last, nt_gfx_capture_read().counters.frame_sequence);
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_continuous_capture_needs_capacity_and_init_turns_it_off(void) {
    nt_gfx_capture_set_continuous(true);
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    nt_gfx_init(&desc);
    TEST_ASSERT_FALSE(g_nt_gfx.capture_continuous);
    NT_TEST_EXPECT_ASSERT(nt_gfx_capture_set_continuous(true));
    nt_gfx_capture_set_continuous(false);
    nt_gfx_begin_frame(0, 0);
}
#endif

/* Shutdown frees the one allocation after an odd number of finished frames (events in the second half). */
static void test_shutdown_after_an_odd_number_of_finished_frames(void) {
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx_capture.events != g_nt_gfx_capture.base);
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 256;
    desc.capture_string_capacity = 16384;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
}

static void test_capture_read_after_shutdown_is_empty(void) {
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_GREATER_THAN_UINT32(0, nt_gfx_capture_read().count);
    nt_gfx_shutdown();
    nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(0, view.count);
    TEST_ASSERT_NULL(view.events);
    TEST_ASSERT_EQUAL_UINT64(0, view.counters.frame_sequence);
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
}

/* The label of the create DEFINITION of an object in the open frame: "" when its kind has no label field, NULL
 * when the frame defines no such object. */
static const char *definition_label(nt_gfx_object_kind_t kind, uint32_t object) {
    const nt_gfx_capture_view_t v = nt_test_capture_open();
    for (uint32_t i = 0; i < v.count; i++) {
        const nt_gfx_event_t *e = &v.events[i];
        if (e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE && e->object_kind == kind && e->object == object) {
            switch (kind) {
            case NT_GFX_OBJECT_SHADER:
                return v.strings + e->data.shader.label;
            case NT_GFX_OBJECT_PROGRAM:
                return v.strings + e->data.program.label;
            case NT_GFX_OBJECT_PIPELINE:
                return v.strings + e->data.pipeline.label;
            case NT_GFX_OBJECT_VERTEX_INPUT:
                return v.strings + e->data.vertex_input.label;
            case NT_GFX_OBJECT_BUFFER:
                return v.strings + e->data.buffer.label;
            case NT_GFX_OBJECT_TEXTURE:
                return v.strings + e->data.texture.label;
            case NT_GFX_OBJECT_RENDER_TARGET:
                return v.strings + e->data.render_target.label;
            default:
                return ""; /* samplers and instance layouts have no label field */
            }
        }
    }
    return NULL;
}

/* A create's DEFINITION and every later snapshot name the object by its desc label, a pipeline by its program's;
 * a sampler, shared by key, has none, and neither has an unlabeled object in a reused slot. */
static void test_definitions_carry_the_desc_label(void) {
    record_next_frame();
    const nt_buffer_t probe = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16, .label = "probe"});
    const nt_sampler_t shadow = nt_gfx_make_sampler(&(nt_sampler_desc_t){.compare_func = NT_COMPARE_LEQUAL, .label = "shadow"});
    static const uint32_t pixel = 0xFFFFFFFFU;
    const nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}", .label = "vs"});
    const nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}", .label = "fs"});
    const nt_program_t program = nt_gfx_make_program(vs, fs, "program");
    const nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){.label = "vi"});
    const nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .data = &pixel, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "texture"});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = texture, .label = "target"});
    TEST_ASSERT_EQUAL_STRING("vs", definition_label(NT_GFX_OBJECT_SHADER, vs.id));
    TEST_ASSERT_EQUAL_STRING("fs", definition_label(NT_GFX_OBJECT_SHADER, fs.id));
    TEST_ASSERT_EQUAL_STRING("program", definition_label(NT_GFX_OBJECT_PROGRAM, program.id));
    TEST_ASSERT_EQUAL_STRING("vi", definition_label(NT_GFX_OBJECT_VERTEX_INPUT, vi.id));
    TEST_ASSERT_EQUAL_STRING("texture", definition_label(NT_GFX_OBJECT_TEXTURE, texture.id));
    TEST_ASSERT_EQUAL_STRING("target", definition_label(NT_GFX_OBJECT_RENDER_TARGET, target.id));
    TEST_ASSERT_EQUAL_STRING("probe", definition_label(NT_GFX_OBJECT_BUFFER, probe.id));
    TEST_ASSERT_EQUAL_STRING("program", definition_label(NT_GFX_OBJECT_PIPELINE, pipeline.id)); /* named by its program */
    TEST_ASSERT_EQUAL_STRING("", definition_label(NT_GFX_OBJECT_SAMPLER, shadow.id));           /* shared by key: no name */

    record_next_frame(); /* the snapshot */
    TEST_ASSERT_EQUAL_STRING("program", definition_label(NT_GFX_OBJECT_PROGRAM, program.id));
    TEST_ASSERT_EQUAL_STRING("target", definition_label(NT_GFX_OBJECT_RENDER_TARGET, target.id));
    TEST_ASSERT_EQUAL_STRING("probe", definition_label(NT_GFX_OBJECT_BUFFER, probe.id));
    TEST_ASSERT_EQUAL_STRING("program", definition_label(NT_GFX_OBJECT_PIPELINE, pipeline.id));

    nt_gfx_destroy_buffer(probe);
    const nt_buffer_t unlabeled = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16});
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(probe.id), nt_pool_slot_index(unlabeled.id));
    TEST_ASSERT_EQUAL_STRING("", definition_label(NT_GFX_OBJECT_BUFFER, unlabeled.id));
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

/* A vertex input's DEFINITION in the open frame; *attrs is the first of the ATTRIBUTE records right after it and
 * *attr_count how many there are. */
static const nt_gfx_event_t *vertex_input_definition(nt_vertex_input_t vi, const nt_gfx_event_t **attrs, uint32_t *attr_count) {
    const nt_gfx_capture_view_t v = nt_test_capture_open();
    for (uint32_t i = 0; i < v.count; i++) {
        const nt_gfx_event_t *e = &v.events[i];
        if (e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_VERTEX_INPUT && e->object == vi.id) {
            uint32_t n = 0;
            while (i + 1U + n < v.count && e[1U + n].kind == NT_GFX_EVENT_DEFINITION && e[1U + n].operation == NT_GFX_OP_ATTRIBUTE && e[1U + n].object_kind == NT_GFX_OBJECT_VERTEX_INPUT &&
                   e[1U + n].object == vi.id) {
                n++;
            }
            *attrs = e + 1;
            *attr_count = n;
            return e;
        }
    }
    return NULL;
}

static void assert_vertex_layout(nt_vertex_input_t vi, nt_buffer_t buffer, const nt_vertex_layout_t *layout, nt_gfx_result_t result) {
    const nt_gfx_event_t *attrs = NULL;
    uint32_t attr_count = 0;
    const nt_gfx_event_t *definition = vertex_input_definition(vi, &attrs, &attr_count);
    TEST_ASSERT_NOT_NULL(definition);
    TEST_ASSERT_EQUAL_UINT32(result, definition->result);
    TEST_ASSERT_EQUAL_UINT32(layout->attr_count, attr_count);
    for (uint32_t a = 0; a < attr_count; a++) {
        TEST_ASSERT_EQUAL_UINT32(buffer.id, attrs[a].data.attribute.buffer);
        TEST_ASSERT_EQUAL_UINT32(layout->attrs[a].offset, attrs[a].data.attribute.offset);
        TEST_ASSERT_EQUAL_UINT32(layout->stride, attrs[a].data.attribute.stride);
        TEST_ASSERT_EQUAL_UINT32(layout->attrs[a].location, attrs[a].data.attribute.location);
        TEST_ASSERT_EQUAL_UINT32(layout->attrs[a].type, attrs[a].data.attribute.type);
        TEST_ASSERT_EQUAL_UINT32(layout->attrs[a].count, attrs[a].data.attribute.count);
        TEST_ASSERT_EQUAL_UINT32(layout->attrs[a].normalized, attrs[a].data.attribute.normalized);
        TEST_ASSERT_EQUAL_UINT32(0, attrs[a].data.attribute.divisor);
    }
}

/* Opens a replay run's only frame: its snapshot is in the open capture. */
static void replay_next_frame(void) {
    static uint8_t storage[4096];
    nt_gfx_capture_replay_begin(storage, sizeof(storage), NT_GFX_POINTS_STREAM_START);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_replay_end();
}

/* A vertex input's layout follows its definition at its create and in a replay frame's snapshot; a trace frame's
 * snapshot leaves it out, so its definitions say UNKNOWN. A reused slot shows the layout of the object that holds it now. */
static void test_vertex_layouts_follow_creates_and_replay_snapshots(void) {
    const nt_buffer_t buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 64});
    nt_vertex_layout_t layout = {.attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3, .offset = 0}, {.location = 2, .type = NT_VERTEX_UINT8, .count = 4, .normalized = true, .offset = 12}},
                                 .attr_count = 2,
                                 .stride = 16};
    const nt_vertex_layout_t none = {0};
    record_next_frame();
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){.vertex_buffer = buffer, .layout = layout});
    const nt_vertex_input_t bare = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0}); /* attribute-less: a layout with no attributes */
    assert_vertex_layout(vi, buffer, &layout, NT_GFX_RESULT_UNKNOWN);
    assert_vertex_layout(bare, (nt_buffer_t){0}, &none, NT_GFX_RESULT_UNKNOWN);

    record_next_frame(); /* a trace frame's snapshot */
    const nt_gfx_event_t *attrs = NULL;
    uint32_t attr_count = 0;
    const nt_gfx_event_t *inherited = vertex_input_definition(vi, &attrs, &attr_count);
    TEST_ASSERT_NOT_NULL(inherited);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_RESULT_UNKNOWN, inherited->result);
    TEST_ASSERT_EQUAL_UINT32(0, attr_count);
    TEST_ASSERT_EQUAL_UINT32(buffer.id, inherited->data.vertex_input.vertex_buffer);

    replay_next_frame();
    assert_vertex_layout(vi, buffer, &layout, NT_GFX_RESULT_NONE);
    assert_vertex_layout(bare, (nt_buffer_t){0}, &none, NT_GFX_RESULT_NONE);

    /* Consecutive handles of one slot, one field changed. */
    nt_gfx_destroy_vertex_input(vi);
    layout.attrs[1].normalized = false;
    const nt_vertex_input_t next = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){.vertex_buffer = buffer, .layout = layout});
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(vi.id), nt_pool_slot_index(next.id));
    assert_vertex_layout(next, buffer, &layout, NT_GFX_RESULT_NONE); /* a create in a replay frame */
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    replay_next_frame();
    assert_vertex_layout(next, buffer, &layout, NT_GFX_RESULT_NONE);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

/* Reopens gfx with room for `spare` string bytes after a recorded frame's snapshot (frame storage buffers are
 * labeled), and records that frame. */
static void record_with_strings(uint32_t spare) {
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 256;
    desc.capture_string_capacity = 16384;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
    record_next_frame();
    const uint32_t snapshot = g_nt_gfx_capture.view.string_bytes;
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    desc.capture_string_capacity = snapshot + spare;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
    record_next_frame();
    TEST_ASSERT_EQUAL_UINT32(snapshot, g_nt_gfx_capture.view.string_bytes);
}

/* A string that does not fit sets overflow and publishes nothing: no note without all its fields, no
 * definition without its label. Exact room publishes. */
static void test_strings_that_do_not_fit_publish_nothing(void) {
    record_with_strings(3); /* "n" fits, the key "k" does not */
    uint32_t before = nt_test_capture_open().count;
    NT_GFX_NOTE("n", NT_NOTE_U32("k", 1U));
    TEST_ASSERT_TRUE(g_nt_gfx_capture.view.overflow);
    TEST_ASSERT_EQUAL_UINT32(before, nt_test_capture_open().count);

    record_with_strings(1); /* a marker name that does not fit: no MARKER_PUSH with an empty name */
    before = nt_test_capture_open().count;
    NT_GFX_MARKER_PUSH("m");
    TEST_ASSERT_TRUE(g_nt_gfx_capture.view.overflow);
    TEST_ASSERT_EQUAL_UINT32(before, nt_test_capture_open().count);
    NT_GFX_MARKER_POP();

    record_with_strings(4); /* exactly "n" and "k" */
    before = nt_test_capture_open().count;
    NT_GFX_NOTE("n", NT_NOTE_U32("k", 1U));
    TEST_ASSERT_FALSE(g_nt_gfx_capture.view.overflow);
    TEST_ASSERT_EQUAL_UINT32(before + 2U, nt_test_capture_open().count);

    record_with_strings(4);
    const nt_buffer_t buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16, .label = "long"});
    TEST_ASSERT_TRUE(g_nt_gfx_capture.view.overflow);
    TEST_ASSERT_NULL(definition_label(NT_GFX_OBJECT_BUFFER, buffer.id));
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

static void test_notes_copy_label_and_typed_fields(void) {
    NT_GFX_NOTE("unrecorded");
    TEST_ASSERT_EQUAL_UINT32(0, nt_test_capture_open().count);
    record_next_frame();
    const uint32_t first = nt_test_capture_open().count;
    char name[8] = "boss";
    NT_GFX_NOTE("wave", NT_NOTE_U32("u", 7U), NT_NOTE_I32("i", -3), NT_NOTE_U64("big", UINT64_MAX), NT_NOTE_F32("f", 0.5F), NT_NOTE_STR("name", name));
    NT_GFX_NOTE("bare");
    memcpy(name, "gone", 5);

    const nt_gfx_capture_view_t v = nt_test_capture_open();
    TEST_ASSERT_EQUAL_UINT32(first + 7U, v.count);
    const nt_gfx_event_t *e = &v.events[first];
    TEST_ASSERT_EQUAL(NT_GFX_EVENT_NOTE, e[0].kind);
    TEST_ASSERT_EQUAL_STRING("wave", v.strings + e[0].note.label);
    for (uint32_t i = 1; i <= 5; i++) {
        TEST_ASSERT_EQUAL(NT_GFX_EVENT_NOTE_FIELD, e[i].kind);
    }
    TEST_ASSERT_EQUAL(NT_GFX_NOTE_U32, e[1].field.type);
    TEST_ASSERT_EQUAL_STRING("u", v.strings + e[1].field.key);
    TEST_ASSERT_EQUAL_UINT32(7, e[1].field.value.u32);
    TEST_ASSERT_EQUAL(NT_GFX_NOTE_I32, e[2].field.type);
    TEST_ASSERT_EQUAL_INT32(-3, e[2].field.value.i32);
    TEST_ASSERT_EQUAL(NT_GFX_NOTE_U64, e[3].field.type);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, e[3].field.value.u64);
    TEST_ASSERT_EQUAL(NT_GFX_NOTE_F32, e[4].field.type);
    const float half = 0.5F;
    TEST_ASSERT_EQUAL_MEMORY(&half, &e[4].field.value.f32, sizeof(half));
    TEST_ASSERT_EQUAL(NT_GFX_NOTE_STR, e[5].field.type);
    TEST_ASSERT_EQUAL_STRING("name", v.strings + e[5].field.key);
    TEST_ASSERT_EQUAL_STRING("boss", v.strings + e[5].field.value.str); /* copied at the call */
    TEST_ASSERT_EQUAL(NT_GFX_EVENT_NOTE, e[6].kind);
    TEST_ASSERT_EQUAL_STRING("bare", v.strings + e[6].note.label);
}

static void test_notes_do_not_end_a_draw_merge(void) {
    record_next_frame();
    draw_setup();
    nt_gfx_draw(0, 3);
    NT_GFX_NOTE("between");
    nt_gfx_draw(3, 3);
    draw_teardown();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    const uint32_t note = nt_test_note(0, "between");
    TEST_ASSERT_LESS_THAN_UINT32(nt_test_capture_open().count, note);
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_CACHE, nt_test_next_draw_result(note));
}

static void test_markers_nest_in_call_order_and_may_wrap_post_render_work(void) {
    record_next_frame();
    NT_GFX_MARKER_PUSH("world");
    NT_GFX_MARKER_PUSH("shadows");
    NT_GFX_MARKER_POP();
    NT_GFX_MARKER_POP();
    nt_gfx_end_frame();
    NT_GFX_MARKER_PUSH("after end_frame");
    NT_GFX_MARKER_POP();

    static const char *const expected[] = {"world", "shadows", NULL, NULL, "after end_frame", NULL};
    const nt_gfx_capture_view_t v = nt_test_capture_open();
    uint32_t seen = 0;
    for (uint32_t i = 0; i < v.count; i++) {
        const nt_gfx_event_t *e = &v.events[i];
        if (e->kind != NT_GFX_EVENT_MARKER_PUSH && e->kind != NT_GFX_EVENT_MARKER_POP) {
            continue;
        }
        TEST_ASSERT_LESS_THAN_UINT32(6, seen);
        TEST_ASSERT_EQUAL(expected[seen] != NULL ? NT_GFX_EVENT_MARKER_PUSH : NT_GFX_EVENT_MARKER_POP, e->kind);
        if (expected[seen] != NULL) {
            TEST_ASSERT_EQUAL_STRING(expected[seen], v.strings + e->note.label);
        }
        seen++;
    }
    TEST_ASSERT_EQUAL_UINT32(6, seen);
    nt_gfx_begin_frame(0, 0);
}

/* Reopens gfx with room for spare records after a recorded frame's snapshot, inside that frame. */
static uint32_t record_with_spare(uint32_t snapshot, uint32_t spare) {
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = snapshot + spare;
    desc.capture_string_capacity = 16384;
    desc.frame_capacity[NT_GFX_FRAME_VERTEX] = 4096; /* as in setUp */
    desc.frame_capacity[NT_GFX_FRAME_UNIFORM] = 4096;
    nt_gfx_init(&desc);
    s_draw_program = nt_gfx_fake_make_program(NULL, 0);
    nt_gfx_begin_frame(0, 0);
    record_next_frame();
    return nt_test_capture_open().count;
}

/* A note lands with all its fields or not at all, and nothing appends after an overflow. */
static void test_a_note_that_does_not_fit_overflows_whole(void) {
    record_next_frame();
    const uint32_t snapshot = nt_test_capture_open().count;

    TEST_ASSERT_EQUAL_UINT32(snapshot, record_with_spare(snapshot, 3));
    NT_GFX_NOTE("fits", NT_NOTE_U32("a", 1U), NT_NOTE_U32("b", 2U));
    nt_gfx_capture_view_t v = nt_test_capture_open();
    TEST_ASSERT_EQUAL_UINT32(snapshot + 3U, v.count);
    TEST_ASSERT_FALSE(v.overflow);

    TEST_ASSERT_EQUAL_UINT32(snapshot, record_with_spare(snapshot, 2));
    NT_GFX_NOTE("too big", NT_NOTE_U32("a", 1U), NT_NOTE_U32("b", 2U));
    NT_GFX_MARKER_PUSH("after");
    NT_GFX_MARKER_POP();
    v = nt_test_capture_open();
    TEST_ASSERT_EQUAL_UINT32(snapshot, v.count);
    TEST_ASSERT_TRUE(v.overflow);
}

static void test_exact_capacity_and_one_record_short(void) {
    record_next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    uint32_t needed = nt_gfx_capture_read().count;
    TEST_ASSERT_GREATER_THAN_UINT32(1, needed);
    for (uint32_t missing = 0; missing < 2; missing++) {
        nt_gfx_shutdown();
        nt_gfx_desc_t desc = nt_gfx_desc_defaults();
        desc.capture_capacity = needed - missing;
        desc.capture_string_capacity = 16384;
        desc.frame_capacity[NT_GFX_FRAME_VERTEX] = 4096; /* as in setUp: the recorded frame uploads */
        desc.frame_capacity[NT_GFX_FRAME_UNIFORM] = 4096;
        nt_gfx_init(&desc);
        s_draw_program = nt_gfx_fake_make_program(NULL, 0);
        nt_gfx_begin_frame(0, 0);
        record_next_frame();
        nt_gfx_end_frame();
        nt_gfx_begin_frame(0, 0);
        nt_gfx_capture_view_t view = nt_gfx_capture_read();
        TEST_ASSERT_EQUAL_UINT32(needed - missing, view.count);
        TEST_ASSERT_EQUAL(missing != 0, view.overflow);
    }
}
#endif

#if NT_GFX_CAPTURE_ENABLED && NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_marker_pop_without_push_asserts(void) { NT_TEST_EXPECT_ASSERT(NT_GFX_MARKER_POP()); }

/* The capture runs begin_frame to begin_frame, so a group must not cross one. */
static void test_a_marker_open_at_begin_frame_asserts(void) {
    NT_GFX_MARKER_PUSH("open");
    nt_gfx_end_frame();
    NT_TEST_EXPECT_ASSERT(nt_gfx_begin_frame(0, 0));
    NT_GFX_MARKER_POP();
    nt_gfx_begin_frame(0, 0);
}

/* Strings have no length limit, but a note's label, keys and string values and a marker name are required. */
static void test_a_note_string_is_required(void) {
    record_next_frame();
    char key[300];
    memset(key, 'k', sizeof(key) - 1U);
    key[sizeof(key) - 1U] = '\0';
    NT_GFX_NOTE("n", NT_NOTE_U32(key, 1U));
    TEST_ASSERT_EQUAL_UINT32(299, (uint32_t)strlen(nt_test_capture_open().strings + nt_test_capture_open().events[nt_test_note(0, "n") + 1U].field.key));
    NT_TEST_EXPECT_ASSERT(NT_GFX_NOTE("n", NT_NOTE_U32(NULL, 1U)));
    NT_TEST_EXPECT_ASSERT(NT_GFX_NOTE("n", NT_NOTE_STR("k", NULL)));
    NT_TEST_EXPECT_ASSERT(NT_GFX_NOTE(NULL));
    NT_TEST_EXPECT_ASSERT(nt_gfx_marker_push(NULL));
}
#endif

int main(void) {
    nt_log_add_sink(count_error_logs, NULL);
    UNITY_BEGIN();
    RUN_TEST(test_clear_preserves_bound_draw_state);
    RUN_TEST(test_passes_sum_and_begin_frame_resets);
    RUN_TEST(test_instanced_products_are_widened_before_multiplication);
    RUN_TEST(test_loss_is_wiped_at_begin_frame_and_pass_calls_are_no_ops);
    RUN_TEST(test_loss_during_an_iteration_is_wiped_at_the_next_begin_frame);
    RUN_TEST(test_the_first_create_on_a_loss_latches_it_with_one_log);
    RUN_TEST(test_loss_and_restore_between_iterations_restore_in_one_begin_frame);
    RUN_TEST(test_a_latched_loss_carries_a_whole_creation_chain);
    RUN_TEST(test_a_loss_latched_inside_a_pass_closes_the_pass);
    RUN_TEST(test_init_on_a_lost_context_latches_the_loss);
    RUN_TEST(test_a_latched_loss_wipes_when_its_event_is_taken);
    RUN_TEST(test_a_sampler_recreate_and_a_readback_latch_a_loss);
    RUN_TEST(test_first_frame_counts_initial_resource_creation);
    RUN_TEST(test_work_after_end_frame_counts_in_the_open_frame);
    RUN_TEST(test_shutdown_discards_an_open_frame);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_clear_requires_an_open_pass_and_descriptor);
    RUN_TEST(test_begin_frame_needs_the_open_frame_ended);
    RUN_TEST(test_end_frame_needs_an_open_frame_without_a_pass);
    RUN_TEST(test_begin_pass_needs_an_open_frame_without_a_pass_also_on_a_loss);
    RUN_TEST(test_scissor_and_viewport_require_an_open_pass);
    RUN_TEST(test_bindings_require_an_open_pass);
    RUN_TEST(test_draw_state_in_a_pass_on_a_lost_context_does_not_assert);
    RUN_TEST(test_segments_require_an_open_frame);
#endif
#if NT_GFX_CAPTURE_ENABLED
    RUN_TEST(test_clear_copies_requests_and_skips_known_loss);
    RUN_TEST(test_resource_operations_keep_published_handles_after_destroy);
    RUN_TEST(test_render_target_work_on_a_known_loss_ends_context_lost);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_rejected_destroys_assert_inside_a_recorded_frame);
#endif
    RUN_TEST(test_initial_frontend_records_the_window_size_and_the_device);
    RUN_TEST(test_restore_is_one_context_operation_after_the_lost_snapshot);
    RUN_TEST(test_failed_restore_stays_lost_with_one_error_log);
    RUN_TEST(test_restore_meeting_a_new_loss_stays_lost_and_the_next_restore_works);
    RUN_TEST(test_lazy_sampler_recreate_on_a_latched_loss_ends_context_lost);
    RUN_TEST(test_link_with_a_stage_left_unready_by_a_loss_ends_unready);
    RUN_TEST(test_restore_defines_no_render_targets);
    RUN_TEST(test_pipeline_cache_hit_defines_nothing);
    RUN_TEST(test_sampler_cache_hit_defines_nothing);
    RUN_TEST(test_frame_storage_uploads_are_recorded_operations);
    RUN_TEST(test_creator_op_records_carry_their_handle_and_result);
    RUN_TEST(test_accepted_counters_match_recorded_results);
    RUN_TEST(test_capture_defines_inherited_resources_and_unknown_scissor);
    RUN_TEST(test_capture_initial_state_holds_carried_over_bindings);
    RUN_TEST(test_capture_initial_state_forgets_lost_bindings);
    RUN_TEST(test_capture_defines_reused_slots_and_husks_without_backend);
    RUN_TEST(test_capture_shows_cache_for_equal_binds_and_merged_draws);
    RUN_TEST(test_depth_only_render_target_definition_has_no_color_fields);
    RUN_TEST(test_draw_trace_preserves_arguments_and_live_prefix);
    RUN_TEST(test_capture_prefix_lifetime_and_saved_snapshot);
    RUN_TEST(test_capture_overflow_does_not_stop_counters);
    RUN_TEST(test_capture_request_records_only_the_next_frame);
    RUN_TEST(test_request_during_recorded_frame_records_the_next_frame);
    RUN_TEST(test_continuous_capture_keeps_each_finished_frame_for_the_next_frame);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_continuous_capture_needs_capacity_and_init_turns_it_off);
#endif
    RUN_TEST(test_shutdown_after_an_odd_number_of_finished_frames);
    RUN_TEST(test_capture_read_after_shutdown_is_empty);
    RUN_TEST(test_exact_capacity_and_one_record_short);
    RUN_TEST(test_definitions_carry_the_desc_label);
    RUN_TEST(test_vertex_layouts_follow_creates_and_replay_snapshots);
    RUN_TEST(test_strings_that_do_not_fit_publish_nothing);
    RUN_TEST(test_notes_copy_label_and_typed_fields);
    RUN_TEST(test_notes_do_not_end_a_draw_merge);
    RUN_TEST(test_markers_nest_in_call_order_and_may_wrap_post_render_work);
    RUN_TEST(test_a_note_that_does_not_fit_overflows_whole);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_marker_pop_without_push_asserts);
    RUN_TEST(test_a_marker_open_at_begin_frame_asserts);
    RUN_TEST(test_a_note_string_is_required);
#endif
#endif
    return UNITY_END();
}
