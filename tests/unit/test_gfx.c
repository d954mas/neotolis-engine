#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_frame.h"
#include "graphics/nt_gfx_internal.h"
#include "hash/nt_hash.h"
#include "nt_mesh_format.h"
#include "nt_shader_format.h"
#include "nt_texture_format.h"
#include "nt_vertex_locations.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "unity.h"

#include <math.h>
#include <setjmp.h>
#include <string.h>

/* --- Assert catching (setjmp/longjmp via hookable handler) --- */

static jmp_buf s_assert_jmp;
static const char *s_assert_expr; /* assert expressions are string literals */

static void test_assert_handler(const char *expr, const char *file, int line) {
    s_assert_expr = expr;
    (void)file;
    (void)line;
    longjmp(s_assert_jmp, 1);
}

#define EXPECT_ASSERT(code)                                                                                                                                                                            \
    do {                                                                                                                                                                                               \
        nt_assert_handler = test_assert_handler;                                                                                                                                                       \
        if (setjmp(s_assert_jmp) == 0) {                                                                                                                                                               \
            code;                                                                                                                                                                                      \
            nt_assert_handler = NULL;                                                                                                                                                                  \
            TEST_FAIL_MESSAGE("Expected NT_ASSERT to fire");                                                                                                                                           \
        }                                                                                                                                                                                              \
        nt_assert_handler = NULL;                                                                                                                                                                      \
    } while (0)

/* 4x4 RGBA8 test pixel data (64 bytes) */
static const uint8_t s_test_pixels_4x4[4 * 4 * 4] = {
    255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255,
    255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255,
};

/* 4x4 RGBA16F test data (128 bytes = 4*4*8, 0x3C00 = half-float 1.0) */
static const uint16_t s_test_half_4x4[4 * 4 * 4] = {
    0x3C00, 0, 0, 0x3C00, 0, 0x3C00, 0, 0x3C00, 0, 0, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0, 0x3C00, 0x3C00, 0, 0, 0x3C00, 0, 0x3C00, 0, 0x3C00, 0, 0, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0, 0x3C00,
    0x3C00, 0, 0, 0x3C00, 0, 0x3C00, 0, 0x3C00, 0, 0, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0, 0x3C00, 0x3C00, 0, 0, 0x3C00, 0, 0x3C00, 0, 0x3C00, 0, 0, 0x3C00, 0x3C00, 0x3C00, 0x3C00, 0, 0x3C00,
};

/* 4x4 RG16UI test data (64 bytes = 4*4*4) */
static const uint16_t s_test_rg16ui_4x4[4 * 4 * 2] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
};

void setUp(void) {
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
}

void tearDown(void) {
    nt_assert_handler = NULL;
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
}

static void test_gfx_timer_requires_name_and_output(void) {
    uint64_t out = 0;
    EXPECT_ASSERT(nt_gfx_begin_segment(NULL));
    EXPECT_ASSERT(nt_gfx_poll_segment_time_ns(NULL, &out));
    EXPECT_ASSERT(nt_gfx_poll_segment_time_ns("frame", NULL));
}

static void test_gfx_timer_requires_arguments_during_context_loss(void) {
    g_nt_gfx.context_lost = true;
    test_gfx_timer_requires_name_and_output();
    g_nt_gfx.context_lost = false;
}

/* ---- Pool: alloc returns nonzero ---- */

void test_gfx_pool_alloc_returns_nonzero(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 4);
    uint32_t id = nt_pool_alloc(&pool);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, id);
    nt_pool_shutdown(&pool);
}

/* ---- Pool: two allocs return different ids ---- */

void test_gfx_pool_alloc_unique(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 4);
    uint32_t a = nt_pool_alloc(&pool);
    uint32_t b = nt_pool_alloc(&pool);
    TEST_ASSERT_NOT_EQUAL_UINT32(a, b);
    nt_pool_shutdown(&pool);
}

/* ---- Pool: free then realloc gives new generation ---- */

void test_gfx_pool_free_and_realloc(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 4);
    uint32_t first = nt_pool_alloc(&pool);
    nt_pool_free(&pool, first);
    uint32_t second = nt_pool_alloc(&pool);
    /* Same slot index, different generation -> different id */
    TEST_ASSERT_NOT_EQUAL_UINT32(first, second);
    /* Same slot index */
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(first), nt_pool_slot_index(second));
    nt_pool_shutdown(&pool);
}

void test_gfx_pool_alloc_skips_zero_at_generation_wrap(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 1);
    pool.slots[1].id = (uint32_t)UINT16_MAX << NT_POOL_SLOT_SHIFT;

    uint32_t id = nt_pool_alloc(&pool);
    bool valid = nt_pool_valid(&pool, id);
    nt_pool_shutdown(&pool);

    TEST_ASSERT_EQUAL_UINT32((1U << NT_POOL_SLOT_SHIFT) | 1U, id);
    TEST_ASSERT_TRUE(valid);
}

void test_gfx_pool_free_skips_zero_before_reallocation(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 1);
    uint32_t initial = nt_pool_alloc(&pool);
    uint32_t slot = nt_pool_slot_index(initial);
    uint32_t near_wrap = ((uint32_t)UINT16_MAX << NT_POOL_SLOT_SHIFT) | slot;
    pool.slots[slot].id = near_wrap;

    nt_pool_free(&pool, near_wrap);
    uint32_t next = nt_pool_alloc(&pool);
    bool stale_valid = nt_pool_valid(&pool, near_wrap);
    nt_pool_shutdown(&pool);

    TEST_ASSERT_EQUAL_UINT32((2U << NT_POOL_SLOT_SHIFT) | slot, next);
    TEST_ASSERT_FALSE(stale_valid);
}

/* ---- Pool: valid accepts live handle ---- */

void test_gfx_pool_valid_accepts_live(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 4);
    uint32_t id = nt_pool_alloc(&pool);
    TEST_ASSERT_TRUE(nt_pool_valid(&pool, id));
    nt_pool_shutdown(&pool);
}

/* ---- Pool: valid rejects zero ---- */

void test_gfx_pool_valid_rejects_zero(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 4);
    TEST_ASSERT_FALSE(nt_pool_valid(&pool, 0));
    nt_pool_shutdown(&pool);
}

/* ---- Pool: valid rejects stale handle ---- */

void test_gfx_pool_valid_rejects_stale(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 4);
    uint32_t id = nt_pool_alloc(&pool);
    nt_pool_free(&pool, id);
    TEST_ASSERT_FALSE(nt_pool_valid(&pool, id));
    nt_pool_shutdown(&pool);
}

/* ---- Pool: full pool returns zero ---- */

void test_gfx_pool_full_returns_zero(void) {
    nt_pool_t pool;
    nt_pool_init(&pool, 2);
    nt_pool_alloc(&pool);
    nt_pool_alloc(&pool);
    uint32_t third = nt_pool_alloc(&pool);
    TEST_ASSERT_EQUAL_UINT32(0, third);
    nt_pool_shutdown(&pool);
}

/* ---- Pool: slot_index extracts correctly ---- */

void test_gfx_slot_index_extracts_correctly(void) {
    /* Construct a known handle: generation=3, slot=5 */
    uint32_t id = (3U << NT_POOL_SLOT_SHIFT) | 5U;
    TEST_ASSERT_EQUAL_UINT32(5, nt_pool_slot_index(id));
}

/* ---- High-level: init/shutdown transitions initialized flag ---- */

void test_gfx_init_shutdown(void) {
    /* setUp already called nt_gfx_init, so initialized should be true */
    TEST_ASSERT_TRUE(g_nt_gfx.initialized);
    nt_gfx_shutdown();
    TEST_ASSERT_FALSE(g_nt_gfx.initialized);
    /* Re-init for tearDown */
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
}

/* ---- High-level: make/destroy shader ---- */

void test_gfx_make_destroy_shader(void) {
    nt_shader_t shd = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "test"});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, shd.id);
    nt_gfx_destroy_shader(shd);
    /* After destroy, making a new one should still work */
    nt_shader_t shd2 = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "test2"});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, shd2.id);
}

/* ---- High-level: make/destroy buffer ---- */

void test_gfx_make_destroy_buffer(void) {
    nt_buffer_t buf = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 64});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, buf.id);
    nt_gfx_destroy_buffer(buf);
}

/* ---- High-level: nt_gfx_desc_defaults provides usable config ---- */

void test_gfx_defaults_applied(void) {
    /* Shutdown current, re-init with defaults */
    nt_gfx_shutdown();
    nt_gfx_desc_t defaults = nt_gfx_desc_defaults();
    nt_gfx_init(&defaults);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.initialized);

    /* Verify we can allocate more than 4 shaders (proves defaults > test setUp) */
    nt_shader_t shaders[10];
    for (int i = 0; i < 10; i++) {
        shaders[i] = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"});
        TEST_ASSERT_NOT_EQUAL_UINT32(0, shaders[i].id);
    }

    /* Re-init for tearDown */
    nt_gfx_shutdown();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
}

/* ---- Pipeline: create with valid shaders, destroy ---- */

void test_gfx_make_pipeline(void) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "f"});
    nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, vs.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, fs.id);

    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){
        .program = prog,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, pip.id);
}

/* ---- State machine: valid frame cycle ---- */

void test_gfx_state_machine_valid_cycle(void) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    /* Reaching here without crash means state machine accepted the sequence */
}

/* ---- Double destroy: shader ---- */

void test_gfx_double_destroy_shader(void) {
    nt_shader_t shd = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "test"});
    nt_gfx_destroy_shader(shd);
    /* Second destroy on stale handle — must be no-op */
    nt_gfx_destroy_shader(shd);
}

/* Zero also fills the stages of a free program slot, so the invalid handle must match no program. */
void test_gfx_destroy_shader_ignores_the_invalid_handle(void) {
    nt_program_t prog =
        nt_gfx_make_program(nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"}), nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "f"}), NULL);
    const uint32_t destroys = g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY];
    nt_gfx_destroy_shader((nt_shader_t){0});
    TEST_ASSERT_EQUAL_UINT32(destroys, g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY]);
    TEST_ASSERT_TRUE(nt_gfx_program_valid(prog));
}

/* ---- Double destroy: buffer ---- */

void test_gfx_double_destroy_buffer(void) {
    nt_buffer_t buf = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 64});
    nt_gfx_destroy_buffer(buf);
    nt_gfx_destroy_buffer(buf);
}

/* ---- Pipeline: an invalid program is a developer error ---- */

void test_gfx_pipeline_asserts_invalid_program(void) { EXPECT_ASSERT(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = NT_PROGRAM_INVALID})); }

/* ---- Program: helpers ---- */

static nt_shader_t make_test_vs(void) { return nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"}); }

static nt_shader_t make_test_fs(void) { return nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "f"}); }

/* Draws require a bound vertex input; an indexed one satisfies every draw
 * variant (draw_indexed asserts a captured index type). */
static void bind_test_vertex_input(void) {
    static const float verts[9] = {0};
    static const uint16_t indices[3] = {0, 1, 2};
    nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = verts, .size = sizeof(verts)});
    nt_buffer_t ibo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_INDEX, .usage = NT_USAGE_IMMUTABLE, .data = indices, .size = sizeof(indices), .index_type = NT_INDEX_UINT16});
    nt_gfx_bind_vertex_input(nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){
        .layout = {.attr_count = 1, .stride = 12, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3}}},
        .vertex_buffer = vbo,
        .index_buffer = ibo,
    }));
}

/* ---- Program: one per shader pair ---- */

void test_gfx_make_program_returns_the_program_of_an_equal_pair(void) {
    nt_gfx_fake_reset();
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    const uint32_t accepted = g_nt_gfx.counters.accepted[NT_GFX_OP_CREATE];

    nt_program_t first = nt_gfx_make_program(vs, fs, "first");
    nt_program_t linking = nt_gfx_make_program(vs, fs, "second");
    TEST_ASSERT_EQUAL_UINT32(accepted + 1U, g_nt_gfx.counters.accepted[NT_GFX_OP_CREATE]); /* a hit is CACHE */
    nt_test_gfx_link_wait(first, 0, 0);
    nt_program_t ready = nt_gfx_make_program(vs, fs, NULL);

    TEST_ASSERT_NOT_EQUAL_UINT32(0, first.id);
    TEST_ASSERT_EQUAL_UINT32(first.id, linking.id);
    TEST_ASSERT_EQUAL_UINT32(first.id, ready.id);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(ready)); /* a hit does not start the link again */
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_program_create_count());
    TEST_ASSERT_EQUAL_STRING("first", nt_gfx_fake_last_program_label());
}

/* Handles are consecutive, so v0+f1 and v1+f0 meet in any linear fold of a pair. */
void test_gfx_programs_of_neighbouring_pairs_stay_distinct(void) {
    nt_gfx_fake_reset();
    nt_shader_t vs[2];
    nt_shader_t fs[2];
    for (uint32_t i = 0; i < 2; i++) {
        vs[i] = make_test_vs();
        fs[i] = make_test_fs();
    }
    TEST_ASSERT_EQUAL_UINT32(vs[0].id + fs[1].id, vs[1].id + fs[0].id);
    nt_program_t programs[4];
    for (uint32_t i = 0; i < 4; i++) {
        programs[i] = nt_gfx_make_program(vs[i >> 1U], fs[i & 1U], NULL);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, programs[i].id);
        for (uint32_t j = 0; j < i; j++) {
            TEST_ASSERT_NOT_EQUAL_UINT32_MESSAGE(programs[j].id, programs[i].id, "two distinct pairs share a program");
        }
    }
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_UINT32(programs[i].id, nt_gfx_make_program(vs[i >> 1U], fs[i & 1U], NULL).id);
    }
    TEST_ASSERT_EQUAL_UINT32(4, nt_gfx_fake_program_create_count());
}

/* ---- Program: valid after create, ready once a begin_frame finished the link ---- */

void test_gfx_program_valid_and_ready(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    TEST_ASSERT_TRUE(nt_gfx_program_valid(prog));
    TEST_ASSERT_FALSE(nt_gfx_program_ready(prog));
    nt_test_gfx_link_wait(prog, 0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(prog));
}

/* ---- Program: either stage takes it along ---- */

void test_gfx_destroying_either_shader_invalidates_the_program(void) {
    for (uint32_t role = 0; role < 2; role++) {
        const nt_shader_t stages[2] = {make_test_vs(), make_test_fs()};
        nt_program_t prog = nt_gfx_make_program(stages[0], stages[1], NULL);
        nt_test_gfx_link_wait(prog, 0, 0);
        nt_gfx_destroy_shader(stages[role]);
        TEST_ASSERT_FALSE(nt_gfx_program_valid(prog));
        TEST_ASSERT_FALSE(nt_gfx_program_ready(prog));
        EXPECT_ASSERT(nt_gfx_make_program(stages[0], stages[1], NULL)); /* the pair is gone with its shader */
    }
}

/* ---- Program: destroyed slot is reusable ---- */

void test_gfx_program_slot_reused_after_destroy(void) {
    nt_shader_t vs = make_test_vs();
    for (int i = 0; i < 8; i++) { /* twice the pool capacity */
        nt_shader_t fs = make_test_fs();
        nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
        nt_test_gfx_link_wait(prog, 0, 0);
        TEST_ASSERT_TRUE(nt_gfx_program_ready(prog));
        nt_gfx_destroy_shader(fs);
    }
}

/* ---- Program: exhausting the pool is a configuration error ---- */

void test_gfx_program_pool_full_asserts(void) {
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs[5];
    nt_program_t programs[4];
    for (uint32_t i = 0; i < 5; i++) {
        fs[i] = make_test_fs();
    }
    for (uint32_t i = 0; i < 4; i++) { /* setUp: max_programs = 4 */
        programs[i] = nt_gfx_make_program(vs, fs[i], NULL);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, programs[i].id);
    }
    TEST_ASSERT_EQUAL_UINT32(programs[3].id, nt_gfx_make_program(vs, fs[3], NULL).id); /* a hit needs no slot */
    EXPECT_ASSERT(nt_gfx_make_program(vs, fs[4], NULL));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "program pool full"));
}

/* ---- Shader: exhausting the pool is a configuration error ---- */

void test_gfx_shader_pool_full_asserts(void) {
    for (int i = 0; i < 8; i++) { /* setUp: max_shaders = 8 */
        TEST_ASSERT_NOT_EQUAL_UINT32(0, make_test_vs().id);
    }
    EXPECT_ASSERT(make_test_vs());
}

/* A latched loss is checked before the pool: a lost create on a full pool returns invalid. */
void test_gfx_shader_pool_full_while_lost_returns_invalid(void) {
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_NOT_EQUAL_UINT32(0, make_test_vs().id);
    }
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_EQUAL_UINT32(0, make_test_vs().id);
}

/* ---- Program: invalid stage handle asserts ---- */

void test_gfx_make_program_asserts_invalid_shader(void) {
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    EXPECT_ASSERT(nt_gfx_make_program((nt_shader_t){0}, fs, NULL));
    EXPECT_ASSERT(nt_gfx_make_program(vs, (nt_shader_t){0}, NULL));
}

/* ---- Program: the link runs across frames and only a begin_frame finishes it ---- */

void test_gfx_program_links_at_a_begin_frame(void) {
    nt_gfx_fake_hold_program_links(true);
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    TEST_ASSERT_TRUE(nt_gfx_program_valid(prog));
    TEST_ASSERT_FALSE(nt_gfx_program_ready(prog));
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, pip.id);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    EXPECT_ASSERT(nt_gfx_bind_pipeline(pip));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "program is not ready"));
    nt_gfx_end_pass();
    for (int i = 0; i < 3; i++) {
        nt_gfx_end_frame();
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_FALSE(nt_gfx_program_ready(prog));
    }

    nt_gfx_fake_hold_program_links(false);
    TEST_ASSERT_FALSE(nt_gfx_program_ready(prog)); /* readiness changes only at a frame boundary */
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(prog));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pip);
    bind_test_vertex_input();
    nt_gfx_draw(0, 3);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    nt_gfx_end_pass();
}

/* ---- Program: destroying a stage of a pending link drops the link and frees the slot ---- */

void test_gfx_destroy_shader_while_linking_frees_the_slot(void) {
    nt_gfx_fake_hold_program_links(true);
    nt_shader_t vs = make_test_vs();
    nt_shader_t doomed_fs = make_test_fs();
    nt_program_t neighbour = nt_gfx_make_program(vs, make_test_fs(), NULL);
    nt_program_t pending = nt_gfx_make_program(vs, doomed_fs, NULL);
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = pending});
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* one poll found both links unfinished */
    nt_gfx_destroy_shader(doomed_fs);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(pending));
    TEST_ASSERT_FALSE(nt_gfx_pipeline_valid(pip));
    TEST_ASSERT_TRUE(nt_gfx_program_valid(neighbour));

    /* The destroyed link is gone: the fake's per-slot record asserts if begin_frame finished it. */
    nt_gfx_fake_hold_program_links(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(neighbour));

    nt_program_t reused = nt_gfx_make_program(vs, make_test_fs(), NULL);
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(pending.id), nt_pool_slot_index(reused.id));
    TEST_ASSERT_NOT_EQUAL_UINT32(pending.id, reused.id);
    TEST_ASSERT_FALSE(nt_gfx_program_ready(reused));
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(reused));
    TEST_ASSERT_FALSE(nt_gfx_program_valid(pending));
}

/* ---- A backend failure on a context that reads live waits for the browser's loss report ---- */

/* Latches the failure, then runs the wait up to its last frame: nothing restores before the report. */
static nt_program_t fail_link_and_wait(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_gfx_fake_fail_program_link();
    for (int i = 0; i < NT_GFX_LOSS_REPORT_FRAMES; i++) {
        nt_gfx_end_frame();
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
        TEST_ASSERT_FALSE(g_nt_gfx.context_restored);
    }
    return prog;
}

void test_gfx_unreported_loss_asserts_after_the_wait(void) {
    (void)fail_link_and_wait();
    nt_gfx_end_frame();
    EXPECT_ASSERT(nt_gfx_begin_frame(0, 0));
}

void test_gfx_late_loss_report_recovers(void) {
    nt_program_t prog = fail_link_and_wait();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog)); /* the reported loss frees the program with its link */

    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_program_t fresh = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(fresh, 0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(fresh));
    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog));
}

/* ---- Program: a lost context yields an invalid handle, not an assert ---- */

void test_gfx_make_program_context_lost_returns_invalid(void) {
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();

    /* No begin_frame in between: g_nt_gfx.context_lost is still false, so the
     * failed backend create reports the loss. */
    nt_gfx_fake_set_context_lost(true);
    nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
    nt_gfx_fake_set_context_lost(false);

    TEST_ASSERT_EQUAL_UINT32(0, prog.id);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog));
}

/* The aftermath of a loss, not the loss itself: the context is back, the stage
 * handles are still live, but their GPU objects are gone until the owner
 * recreates them. That is recoverable, so linking rejects instead of trapping. */
void test_gfx_make_program_rejects_a_stage_left_unready_by_a_loss(void) {
    nt_gfx_fake_reset();
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* wipes the backend tables, latches context_lost */
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* recovery completes; the stages stay unready */

    /* Neither loss gate can explain the rejection below. */
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_gfx_backend_query_context_lost());
    nt_shader_t live_vs = make_test_vs();
    nt_shader_t live_fs = make_test_fs();

    const uint32_t links_before = nt_gfx_fake_program_create_count();
    nt_assert_handler = test_assert_handler;
    if (setjmp(s_assert_jmp) != 0) {
        nt_assert_handler = NULL;
        TEST_FAIL_MESSAGE("a stage left unready by a context loss must return invalid without asserting");
    }
    nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
    /* Each dead stage rejects on its own, also next to a live one. */
    nt_program_t dead_vs = nt_gfx_make_program(vs, live_fs, NULL);
    nt_program_t dead_fs = nt_gfx_make_program(live_vs, fs, NULL);
    nt_assert_handler = NULL;

    TEST_ASSERT_EQUAL_UINT32(0, prog.id);
    TEST_ASSERT_EQUAL_UINT32(0, dead_vs.id);
    TEST_ASSERT_EQUAL_UINT32(0, dead_fs.id);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog));
    /* Rejected before the backend, so no GL program leaked on the way out. */
    TEST_ASSERT_EQUAL_UINT32(links_before, nt_gfx_fake_program_create_count());
}

void test_gfx_program_link_context_loss_releases_every_slot(void) {
    nt_gfx_fake_reset();
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    nt_program_t programs[4];

    nt_assert_handler = test_assert_handler;
    if (setjmp(s_assert_jmp) != 0) {
        nt_assert_handler = NULL;
        nt_gfx_fake_set_context_lost(false);
        TEST_FAIL_MESSAGE("Context loss during program link must return invalid without asserting");
    }
    /* The failed create confirms the loss and latches it; later links stop before the backend. */
    nt_gfx_fake_set_context_lost(true);
    for (uint32_t attempt = 0; attempt < 12; attempt++) {
        nt_program_t program = nt_gfx_make_program(vs, fs, NULL);
        TEST_ASSERT_EQUAL_UINT32(0, program.id);
        TEST_ASSERT_FALSE(nt_gfx_program_valid(program));
        TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
        TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_program_create_count());
    }

    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    vs = make_test_vs();
    for (uint32_t i = 0; i < 4; i++) {
        programs[i] = nt_gfx_make_program(vs, make_test_fs(), NULL);
        nt_test_gfx_link_wait(programs[i], 0, 0);
        TEST_ASSERT_TRUE(nt_gfx_program_ready(programs[i]));
    }
    nt_assert_handler = NULL;
    TEST_ASSERT_EQUAL_UINT32(5, nt_gfx_fake_program_create_count());
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_TRUE(nt_gfx_program_valid(programs[i]));
    }
}

/* ---- Program: a context loss frees every slot, linking or ready ---- */

static void make_program_grid(nt_shader_t stages[4], nt_program_t out[4]) {
    for (uint32_t i = 0; i < 4; i++) {
        stages[i] = i < 2 ? make_test_vs() : make_test_fs();
    }
    for (uint32_t i = 0; i < 4; i++) { /* setUp: max_programs = 4 */
        out[i] = nt_gfx_make_program(stages[i >> 1U], stages[2U + (i & 1U)], i == 3 ? "held" : NULL);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, out[i].id);
    }
}

void test_gfx_context_loss_frees_every_program_slot(void) {
    nt_shader_t old_stages[4];
    nt_program_t old[4];
    nt_gfx_fake_hold_program_link("held");
    make_program_grid(old_stages, old);
    nt_test_gfx_link_wait(old[0], 0, 0);
    TEST_ASSERT_FALSE(nt_gfx_program_ready(old[3])); /* the loss meets one link pending */

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_FALSE(nt_gfx_program_valid(old[i]));
        TEST_ASSERT_FALSE(nt_gfx_program_ready(old[i]));
    }
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_fake_hold_program_link(NULL);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);

    /* The dead stages are still there and take no slot of the new set. */
    nt_shader_t stages[4];
    nt_program_t fresh[4];
    make_program_grid(stages, fresh);
    TEST_ASSERT_EQUAL_UINT32(1, nt_pool_slot_index(fresh[0].id)); /* low slots first, where make_program scans */
    for (uint32_t i = 0; i < 4; i++) {
        nt_gfx_destroy_shader(old_stages[i]);
    }
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_TRUE(nt_gfx_program_ready(fresh[i]));
        TEST_ASSERT_FALSE(nt_gfx_program_valid(old[i]));
    }
}

/* ---- Program: pipelines borrow it, they never link ---- */

void test_gfx_two_pipelines_share_one_program(void) {
    nt_gfx_fake_reset();
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);

    nt_pipeline_t a = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = false});
    nt_pipeline_t b = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = true});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, a.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, b.id);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_program_create_count());
}

/* ---- Program-owned sampler units ---- */

static nt_program_t make_sampler_program(const char *const *names, uint8_t count) {
    nt_program_t prog = nt_gfx_fake_make_program(names, count);
    nt_test_gfx_link_wait(prog, 0, 0);
    return prog;
}

void test_gfx_sampler_queries_use_each_program_backend(void) {
    nt_program_t first = make_sampler_program((const char *const[]){"u_a", "u_b"}, 2);
    nt_program_t second = make_sampler_program((const char *const[]){"u_b"}, 1);

    TEST_ASSERT_EQUAL_INT(0, nt_gfx_test_program_sampler_unit(first, nt_hash32_str("u_a")));
    TEST_ASSERT_EQUAL_INT(1, nt_gfx_test_program_sampler_unit(first, nt_hash32_str("u_b")));
    TEST_ASSERT_EQUAL_UINT32(0x3U, nt_gfx_test_program_sampler_mask(first));
    TEST_ASSERT_EQUAL_INT(-1, nt_gfx_test_program_sampler_unit(first, nt_hash32_str("u_missing")));

    /* The second program's table is its own: same name, its own unit. */
    TEST_ASSERT_EQUAL_INT(0, nt_gfx_test_program_sampler_unit(second, nt_hash32_str("u_b")));
    TEST_ASSERT_EQUAL_INT(-1, nt_gfx_test_program_sampler_unit(second, nt_hash32_str("u_a")));
    TEST_ASSERT_EQUAL_UINT32(0x1U, nt_gfx_test_program_sampler_mask(second));
}

void test_gfx_new_program_does_not_inherit_a_destroyed_sampler_table(void) {
    nt_gfx_fake_set_samplers((const char *const[]){"u_a", "u_b"}, 2);
    nt_shader_t old_fs = make_test_fs();
    nt_program_t old = nt_gfx_make_program(make_test_vs(), old_fs, NULL);
    nt_test_gfx_link_wait(old, 0, 0);
    TEST_ASSERT_EQUAL_UINT32(0x3U, nt_gfx_test_program_sampler_mask(old));
    nt_gfx_destroy_shader(old_fs);

    nt_program_t fresh = make_sampler_program((const char *const[]){"u_c"}, 1);
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(old.id), nt_pool_slot_index(fresh.id));
    TEST_ASSERT_EQUAL_INT(0, nt_gfx_test_program_sampler_unit(fresh, nt_hash32_str("u_c")));
    TEST_ASSERT_EQUAL_INT(-1, nt_gfx_test_program_sampler_unit(fresh, nt_hash32_str("u_a")));
    TEST_ASSERT_EQUAL_UINT32(0x1U, nt_gfx_test_program_sampler_mask(fresh));
}

static nt_texture_t make_binding_test_texture(uint8_t marker) {
    uint8_t pixels[4 * 4 * 4] = {marker};
    nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .data = pixels,
        .format = NT_TEXTURE_FORMAT_RGBA8,
    });
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(texture));
    return texture;
}

static nt_texture_t make_binding_test_texture_format(nt_texture_format_t format) {
    const void *data = s_test_pixels_4x4;
    if (format == NT_TEXTURE_FORMAT_DEPTH24) {
        data = NULL;
    } else if (format == NT_TEXTURE_FORMAT_RG16UI) {
        data = s_test_rg16ui_4x4;
    }
    nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .data = data,
        .format = format,
    });
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(texture));
    return texture;
}

static void begin_texture_binding_test_pass(nt_program_t program) {
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, pipeline.id);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
}

/* Fake binds are observable once end_frame executes the recorded pass. */
static void end_texture_binding_test_pass(void) {
    nt_gfx_end_pass();
    nt_gfx_end_frame();
}

static void apply_texture_set(const nt_gfx_texture_binding_t *bindings, uint8_t count) {
    nt_gfx_apply_texture_bindings(bindings, count);
    TEST_ASSERT_TRUE(nt_gfx_test_texture_set_applied());
}

void test_gfx_apply_texture_bindings_maps_names_to_canonical_units(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_a", "u_b"}, 2);
    nt_texture_t texture_a = make_binding_test_texture(1);
    nt_texture_t texture_b = make_binding_test_texture(2);
    begin_texture_binding_test_pass(program);

    const nt_gfx_texture_binding_t bindings[] = {
        {.name = nt_hash32_str("u_b"), .texture = texture_b, .sampler = NT_SAMPLER_DEFAULT},
        {.name = nt_hash32_str("u_a"), .texture = texture_a, .sampler = NT_SAMPLER_DEFAULT},
    };
    apply_texture_set(bindings, 2);
    end_texture_binding_test_pass();

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_slot_at(0));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture_a), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_slot_at(1));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture_b), nt_gfx_fake_bound_texture_at(1));
}

void test_gfx_apply_texture_bindings_skips_backend_for_textureless_program(void) {
    nt_program_t program = make_sampler_program(NULL, 0);
    begin_texture_binding_test_pass(program);

    /* bind_pipeline already applies the empty set, so a samplerless program draws without apply. */
    bind_test_vertex_input();
    nt_gfx_draw(0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));

    apply_texture_set(NULL, 0);
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bind_sampler_count());
}

void test_gfx_apply_texture_bindings_rejects_partial_set_before_backend_bind(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_a", "u_b"}, 2);
    nt_texture_t texture_a = make_binding_test_texture(1);
    nt_texture_t texture_b = make_binding_test_texture(2);
    begin_texture_binding_test_pass(program);

    const nt_gfx_texture_binding_t bindings[] = {
        {.name = nt_hash32_str("u_a"), .texture = texture_a, .sampler = NT_SAMPLER_DEFAULT},
        {.name = nt_hash32_str("u_b"), .texture = texture_b, .sampler = NT_SAMPLER_DEFAULT},
    };
    apply_texture_set(bindings, 2);

    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(bindings, 1));
    EXPECT_ASSERT((void)nt_gfx_apply_texture_bindings(NULL, 0));
    TEST_ASSERT_FALSE(nt_gfx_test_texture_set_applied());
    end_texture_binding_test_pass();

    /* Only the complete set reached the backend. */
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bind_sampler_count());
}

void test_gfx_apply_texture_bindings_ignores_inactive_entry_before_handle(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_active"}, 1);
    nt_texture_t texture = make_binding_test_texture(1);
    begin_texture_binding_test_pass(program);

    const nt_gfx_texture_binding_t bindings[] = {
        {.name = nt_hash32_str("u_inactive"), .texture = {0}, .sampler = NT_SAMPLER_DEFAULT},
        {.name = nt_hash32_str("u_active"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT},
    };
    apply_texture_set(bindings, 2);
    end_texture_binding_test_pass();

    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(texture), nt_gfx_fake_bound_texture_at(0));
}

void test_gfx_apply_texture_bindings_rejects_duplicate_active_name_before_bind(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_active"}, 1);
    nt_texture_t texture = make_binding_test_texture(1);
    begin_texture_binding_test_pass(program);

    const nt_gfx_texture_binding_t bindings[] = {
        {.name = nt_hash32_str("u_active"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT},
        {.name = nt_hash32_str("u_active"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT},
    };
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(bindings, 2));
    end_texture_binding_test_pass();

    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bind_sampler_count());
}

void test_gfx_apply_texture_bindings_enforces_uint_sampler_class(void) {
    const uint8_t sampler_class = NT_GFX_SAMPLER_CLASS_UINT;
    nt_program_t program = nt_gfx_fake_make_program_typed((const char *const[]){"u_ids"}, &sampler_class, NULL, 1);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_texture_t color = make_binding_test_texture_format(NT_TEXTURE_FORMAT_RGBA8);
    nt_texture_t integer = make_binding_test_texture_format(NT_TEXTURE_FORMAT_RG16UI);
    begin_texture_binding_test_pass(program);

    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_ids"), .texture = color, .sampler = NT_SAMPLER_DEFAULT};
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1));

    binding.texture = integer;
    apply_texture_set(&binding, 1);
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count()); /* the rejected set bound nothing */
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(integer), nt_gfx_fake_bound_texture_at(0));
}

void test_gfx_apply_texture_bindings_enforces_shadow_sampler_class(void) {
    const uint8_t sampler_class = NT_GFX_SAMPLER_CLASS_SHADOW;
    nt_program_t program = nt_gfx_fake_make_program_typed((const char *const[]){"u_shadow"}, &sampler_class, NULL, 1);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_texture_t depth = make_binding_test_texture_format(NT_TEXTURE_FORMAT_DEPTH24);
    nt_sampler_t compare = nt_gfx_make_sampler(&(nt_sampler_desc_t){
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .compare_func = NT_COMPARE_LESS,
    });
    begin_texture_binding_test_pass(program);

    /* Raw depth without comparison is a plain sampler2D read; a shadow sampler must compare. */
    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_shadow"), .texture = depth, .sampler = NT_SAMPLER_DEFAULT};
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1));

    binding.sampler = compare;
    apply_texture_set(&binding, 1);
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count()); /* the rejected set bound nothing */
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(depth), nt_gfx_fake_bound_texture_at(0));
}

/* sampler2D accepts colour and raw depth, but neither an integer texture nor a comparison sampler. */
void test_gfx_apply_texture_bindings_enforces_float_sampler_class(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_texture_t integer = make_binding_test_texture_format(NT_TEXTURE_FORMAT_RG16UI);
    nt_texture_t depth = make_binding_test_texture_format(NT_TEXTURE_FORMAT_DEPTH24);
    nt_sampler_t compare = nt_gfx_make_sampler(&(nt_sampler_desc_t){
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .compare_func = NT_COMPARE_LESS,
    });
    begin_texture_binding_test_pass(program);

    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = integer, .sampler = NT_SAMPLER_DEFAULT};
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1));
    binding.texture = depth;
    binding.sampler = compare;
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1));

    binding.sampler = NT_SAMPLER_DEFAULT;
    apply_texture_set(&binding, 1);
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count()); /* the rejected sets bound nothing */
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(depth), nt_gfx_fake_bound_texture_at(0));
}

/* sampler2DArray takes an array and nothing else; sampler2D takes no array. */
void test_gfx_apply_texture_bindings_enforces_sampler_texture_type(void) {
    const uint8_t types[2] = {NT_TEXTURE_2D_ARRAY, NT_TEXTURE_2D};
    nt_program_t program = nt_gfx_fake_make_program_typed((const char *const[]){"u_layers", "u_tex"}, NULL, types, 2);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_texture_t flat = make_binding_test_texture_format(NT_TEXTURE_FORMAT_RGBA8);
    nt_texture_t array = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .type = NT_TEXTURE_2D_ARRAY, .layers = 2});
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(array));
    begin_texture_binding_test_pass(program);

    nt_gfx_texture_binding_t bindings[2] = {
        {.name = nt_hash32_str("u_layers"), .texture = flat, .sampler = NT_SAMPLER_DEFAULT},
        {.name = nt_hash32_str("u_tex"), .texture = flat, .sampler = NT_SAMPLER_DEFAULT},
    };
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(bindings, 2));
    bindings[0].texture = array;
    bindings[1].texture = array;
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(bindings, 2));

    bindings[1].texture = flat;
    apply_texture_set(bindings, 2);
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count()); /* the rejected sets bound nothing */
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(array), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(flat), nt_gfx_fake_bound_texture_at(1));
}

void test_gfx_apply_texture_bindings_requires_pass_and_pipeline(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_texture_t texture = make_binding_test_texture(1);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    /* Stale handle: the slot is live again under a new generation. */
    nt_texture_t stale = make_binding_test_texture(2);
    nt_gfx_destroy_texture(stale);
    nt_texture_t reused = make_binding_test_texture(3);
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(stale.id), nt_pool_slot_index(reused.id));
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT};
    const nt_gfx_texture_binding_t stale_binding = {.name = nt_hash32_str("u_tex"), .texture = stale, .sampler = NT_SAMPLER_DEFAULT};

    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1)); /* outside a pass */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1)); /* no pipeline bound */
    nt_gfx_bind_pipeline(pipeline);
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(NULL, 1));
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&stale_binding, 1));

    TEST_ASSERT_FALSE(nt_gfx_test_texture_set_applied());
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_count());
}

void test_gfx_pipeline_change_preserves_texture_set_only_for_same_program(void) {
    nt_program_t first_program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_program_t second_program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_pipeline_t first_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = first_program});
    nt_pipeline_t same_program_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = first_program, .depth_test = true});
    nt_pipeline_t second_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = second_program});
    nt_texture_t texture = make_binding_test_texture(1);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(first_pipeline);
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT};
    apply_texture_set(&binding, 1);

    nt_gfx_bind_pipeline(same_program_pipeline);
    TEST_ASSERT_TRUE(nt_gfx_test_texture_set_applied());
    bind_test_vertex_input();
    nt_gfx_draw(0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));

    nt_gfx_bind_pipeline(second_pipeline);
    TEST_ASSERT_FALSE(nt_gfx_test_texture_set_applied());
    EXPECT_ASSERT(nt_gfx_draw(0, 0));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    end_texture_binding_test_pass();
}

void test_gfx_draws_require_complete_texture_set_for_bound_program(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    begin_texture_binding_test_pass(program);
    bind_test_vertex_input();

    EXPECT_ASSERT(nt_gfx_draw_instanced(0, 0, 1));
    EXPECT_ASSERT(nt_gfx_draw_indexed(0, 0, 0));
    EXPECT_ASSERT(nt_gfx_draw_indexed_instanced(0, 0, 0, 1));

    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_draw_calls(&g_nt_gfx.counters));
    end_texture_binding_test_pass();
}

void test_gfx_apply_texture_bindings_publishes_nothing_while_context_is_lost(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_texture_t texture = make_binding_test_texture(1);
    begin_texture_binding_test_pass(program);
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT};
    apply_texture_set(&binding, 1);

    /* Loss is observed by begin_frame only: a material transition never polls the platform. */
    const nt_gfx_texture_binding_t other = {.name = binding.name, .texture = make_binding_test_texture(2), .sampler = NT_SAMPLER_DEFAULT};
    nt_gfx_fake_set_context_lost(true);
    apply_texture_set(&other, 1); /* another texture, so the apply must record a bind */
    nt_gfx_fake_set_context_lost(false);
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());

    const uint32_t texture_binds = nt_gfx_fake_bound_texture_count();
    const uint32_t sampler_binds = nt_gfx_fake_bind_sampler_count();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_apply_texture_bindings(NULL, 0);
    TEST_ASSERT_FALSE(nt_gfx_test_texture_set_applied());
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(texture_binds, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(sampler_binds, nt_gfx_fake_bind_sampler_count());
}

/* A husk is a texture the owner did not recreate after a restore: like a buffer or target husk it
 * asserts. It is second so the first entry proves nothing of the set reached the backend. */
void test_gfx_apply_texture_bindings_asserts_a_texture_husk(void) {
    nt_texture_t husk = make_binding_test_texture(1);
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(husk));

    nt_program_t program = make_sampler_program((const char *const[]){"u_a", "u_b"}, 2);
    nt_texture_t live = make_binding_test_texture(2);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    bind_test_vertex_input();
    nt_gfx_texture_binding_t bindings[] = {
        {.name = nt_hash32_str("u_a"), .texture = live, .sampler = NT_SAMPLER_DEFAULT},
        {.name = nt_hash32_str("u_b"), .texture = live, .sampler = NT_SAMPLER_DEFAULT},
    };
    apply_texture_set(bindings, 2);
    bindings[1].texture = husk;
    EXPECT_ASSERT(nt_gfx_apply_texture_bindings(bindings, 2));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "recreate it after context restore"));
    end_texture_binding_test_pass();
    /* Only the first, complete set reached the backend. */
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bind_sampler_count());
}

/* The browser gives the context back; the next begin_frame takes the loss and restores. */
static void restore_lost_context(void) {
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
}

/* Primary resources a loss left as husks, and the program it freed. */
typedef struct {
    nt_shader_t vs, fs;
    nt_program_t program;
    nt_buffer_t buffer;
    nt_texture_t texture;
} husks_t;

static husks_t make_primaries(void) {
    husks_t h = {
        .vs = make_test_vs(),
        .fs = make_test_fs(),
        .buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}),
        .texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = s_test_pixels_4x4}),
    };
    h.program = nt_gfx_make_program(h.vs, h.fs, NULL);
    return h;
}

static husks_t make_husks(void) {
    husks_t h = make_primaries();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(h.program));
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(h.texture));
    return h;
}

static void destroy_husks(husks_t h) {
    nt_gfx_destroy_shader(h.vs);
    nt_gfx_destroy_shader(h.fs);
    nt_gfx_destroy_buffer(h.buffer);
    nt_gfx_destroy_texture(h.texture);
}

/* A husk never reaches the backend: after a restore its old number may name a new object, and the
 * fake's emptied records assert if a destroy reaches them. The next create reuses the slot. */
void test_gfx_husks_skip_the_backend_and_their_slots_are_reused_after_restore(void) {
    husks_t h = make_husks();
    restore_lost_context();
    const uint32_t texture_destroys = nt_gfx_fake_texture_destroy_count();
    destroy_husks(h);
    TEST_ASSERT_EQUAL_UINT32(texture_destroys, nt_gfx_fake_texture_destroy_count());
    husks_t fresh = make_primaries();
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(h.program.id), nt_pool_slot_index(fresh.program.id));
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(h.texture.id), nt_pool_slot_index(fresh.texture.id));
    TEST_ASSERT_FALSE(nt_gfx_program_valid(h.program));
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(h.texture));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(fresh.texture));
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(fresh.texture.id), nt_gfx_test_texture_backend_id(fresh.texture));
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(fresh.buffer.id), nt_gfx_test_buffer_backend_id(fresh.buffer));
    nt_test_gfx_link_wait(fresh.program, 0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(fresh.program));
    destroy_husks(fresh);
}

/* A failed restore keeps the dead backend records; the destroy count shows texture husks never reach them. */
void test_gfx_husks_after_a_failed_restore_reach_no_backend_record(void) {
    husks_t h = make_husks();
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_fake_fail_next_backend_restore_lost();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    const uint32_t texture_destroys = nt_gfx_fake_texture_destroy_count();
    nt_gfx_destroy_buffer(h.buffer);
    nt_gfx_shutdown(); /* shader and texture husks still in their pools */
    TEST_ASSERT_EQUAL_UINT32(texture_destroys, nt_gfx_fake_texture_destroy_count());
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
}

/* A texture whose default sampler met the loss gives its exact slot and backend record back. */
void test_gfx_texture_rolled_back_by_its_sampler_frees_its_slot(void) {
    nt_texture_t probe = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = s_test_pixels_4x4});
    const uint32_t slot = nt_pool_slot_index(probe.id);
    nt_gfx_destroy_texture(probe);
    const uint32_t destroys = nt_gfx_fake_texture_destroy_count();
    nt_gfx_fake_lose_context_on_sampler_create();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = s_test_pixels_4x4, .min_filter = NT_FILTER_LINEAR}).id);
    TEST_ASSERT_EQUAL_UINT32(destroys + 1U, nt_gfx_fake_texture_destroy_count());
    TEST_ASSERT_EQUAL_UINT32(slot, nt_gfx_fake_last_destroyed_texture());
    restore_lost_context();
    nt_texture_t next = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = s_test_pixels_4x4});
    TEST_ASSERT_EQUAL_UINT32(slot, nt_pool_slot_index(next.id));
    nt_gfx_destroy_texture(next);
}

/* A create that meets a loss gives its pool slot back: a leak would cost one slot per loss. */
void test_gfx_creates_that_meet_a_loss_free_their_pool_slots(void) {
    nt_gfx_fake_set_context_lost(true);
    TEST_ASSERT_EQUAL_UINT32(0, make_test_vs().id);
    restore_lost_context();
    nt_gfx_fake_set_context_lost(true);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}).id);
    restore_lost_context();
    /* setUp: max_shaders = 8; max_buffers = 8, four of them the frame storage buffers. */
    nt_shader_t shaders[8];
    nt_buffer_t buffers[4];
    for (uint32_t i = 0; i < 8; i++) {
        shaders[i] = make_test_vs();
        TEST_ASSERT_NOT_EQUAL_UINT32(0, shaders[i].id);
    }
    for (uint32_t i = 0; i < 4; i++) {
        buffers[i] = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8});
        TEST_ASSERT_NOT_EQUAL_UINT32(0, buffers[i].id);
    }
    for (uint32_t i = 0; i < 8; i++) {
        nt_gfx_destroy_shader(shaders[i]);
    }
    for (uint32_t i = 0; i < 4; i++) {
        nt_gfx_destroy_buffer(buffers[i]);
    }
}

void test_gfx_texture_set_clears_on_pass_begin_and_failed_bind(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    nt_texture_t texture = make_binding_test_texture(1);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = texture, .sampler = NT_SAMPLER_DEFAULT};
    apply_texture_set(&binding, 1);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    TEST_ASSERT_FALSE(nt_gfx_test_texture_set_applied());

    nt_gfx_bind_pipeline(pipeline);
    apply_texture_set(&binding, 1);
    nt_gfx_bind_pipeline((nt_pipeline_t){UINT32_MAX});
    TEST_ASSERT_FALSE(nt_gfx_test_texture_set_applied());
    end_texture_binding_test_pass();
}

/* A program is immutable: a lost context does not repair one, so recovery is a
 * new handle from a new link, never the old handle coming back to life. */
void test_gfx_context_restore_yields_a_new_program_handle(void) {
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.max_programs = 1;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_reset();
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    nt_program_t old = nt_gfx_make_program(vs, fs, NULL);
    nt_test_gfx_link_wait(old, 0, 0);

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(old));
    TEST_ASSERT_FALSE(nt_gfx_program_ready(old));

    nt_shader_t pending_vs = make_test_vs();
    nt_shader_t pending_fs = make_test_fs();
    uint32_t links_before = nt_gfx_fake_program_create_count();
    nt_program_t pending = nt_gfx_make_program(pending_vs, pending_fs, NULL);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_EQUAL_UINT32(0, pending.id);
    TEST_ASSERT_EQUAL_UINT32(links_before, nt_gfx_fake_program_create_count());
    nt_gfx_destroy_shader(pending_vs);
    nt_gfx_destroy_shader(pending_fs);

    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_program_t fresh = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(fresh, 0, 0);

    TEST_ASSERT_NOT_EQUAL_UINT32(old.id, fresh.id); /* generation moved on */
    TEST_ASSERT_TRUE(nt_gfx_program_ready(fresh));
    TEST_ASSERT_FALSE(nt_gfx_program_valid(old));
}

/* A background tab loses and restores the context between two iterations; the
 * boundary must sync it before the next iteration links on the new context. */
void test_gfx_frame_boundary_syncs_loss_before_creates(void) {
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    nt_gfx_fake_lose_and_restore_context();

    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_program(vs, fs, NULL).id); /* stages died with the old context */
    nt_program_t fresh = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(fresh, 0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(fresh));
}

/* ---- Shader: destroying one reclaims its programs and the pipelines built on them ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_gfx_destroy_shader_destroys_only_its_programs_and_their_pipelines(void) {
    nt_shader_t vs = make_test_vs();
    nt_shader_t other_vs = make_test_vs();
    nt_shader_t doomed_fs = make_test_fs();
    nt_shader_t fs = make_test_fs();
    nt_program_t prog = nt_gfx_make_program(vs, doomed_fs, NULL);
    nt_program_t keep = nt_gfx_make_program(vs, fs, NULL); /* shares the other stage */
    nt_program_t prog2 = nt_gfx_make_program(other_vs, doomed_fs, NULL);
    nt_test_gfx_link_wait(keep, 0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_ready(prog) && nt_gfx_program_ready(prog2));
    nt_pipeline_t a = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});
    nt_pipeline_t untouched = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = keep});
    nt_pipeline_t b = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = true});
    nt_pipeline_t c = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog2});
    TEST_ASSERT_NOT_EQUAL_UINT32(a.id, b.id);

    /* The shader, its two programs and their three pipelines are each their own accepted DESTROY. */
    const uint32_t destroys = g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY];
    nt_gfx_destroy_shader(doomed_fs);
    TEST_ASSERT_EQUAL_UINT32(destroys + 6U, g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY]);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog) || nt_gfx_program_valid(prog2));
    TEST_ASSERT_FALSE(nt_gfx_pipeline_valid(a) || nt_gfx_pipeline_valid(b) || nt_gfx_pipeline_valid(c));
    TEST_ASSERT_TRUE(nt_gfx_program_ready(keep) && nt_gfx_pipeline_valid(untouched));
    TEST_ASSERT_EQUAL_UINT32(keep.id, nt_gfx_make_program(vs, fs, NULL).id);

    /* The slots come back under new handles: three programs and three pipelines fit the pools of four again. */
    nt_program_t reborn[3];
    nt_pipeline_t reborn_pip[3];
    const nt_shader_t reborn_vs[3] = {vs, other_vs, other_vs};
    const nt_shader_t same_slot_fs = make_test_fs();
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(doomed_fs.id), nt_pool_slot_index(same_slot_fs.id)); /* a reused shader slot is a new pair */
    const nt_shader_t reborn_fs[3] = {same_slot_fs, fs, make_test_fs()};
    for (uint32_t i = 0; i < 3; i++) {
        reborn[i] = nt_gfx_make_program(reborn_vs[i], reborn_fs[i], NULL);
        TEST_ASSERT_TRUE(nt_gfx_program_valid(reborn[i]));
        TEST_ASSERT_TRUE(reborn[i].id != prog.id && reborn[i].id != prog2.id && reborn[i].id != keep.id);
        reborn_pip[i] = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = reborn[i]});
        TEST_ASSERT_TRUE(nt_gfx_pipeline_valid(reborn_pip[i]));
        TEST_ASSERT_TRUE(reborn_pip[i].id != a.id && reborn_pip[i].id != b.id && reborn_pip[i].id != c.id);
    }
    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog) || nt_gfx_program_valid(prog2));

    /* A pipeline of a neighbour program still draws. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(untouched);
    bind_test_vertex_input();
    nt_gfx_draw(0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));

    /* The dead ones bind to nothing, so the next draw has no pipeline at all. */
    nt_gfx_bind_pipeline(a);
    EXPECT_ASSERT(nt_gfx_draw(0, 0));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    nt_gfx_end_pass();
}

static void expect_pipeline_blend_assert(nt_blend_state_t blend) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "f"});
    nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
    EXPECT_ASSERT(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){
        .program = prog,
        .blend = blend,
    }));
}

static void expect_pipeline_blend_accept(nt_blend_state_t blend) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "f"});
    nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){
        .program = prog,
        .blend = blend,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, pip.id);
    nt_gfx_destroy_shader(fs);
    nt_gfx_destroy_shader(vs);
}

void test_gfx_pipeline_asserts_null_desc(void) { EXPECT_ASSERT(nt_gfx_make_pipeline(NULL)); }

/* The loss freed the program, so while it is latched the handle must not read as the developer error of a stale program. */
void test_gfx_pipeline_context_lost_returns_invalid(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(prog, 0, 0);

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});
    nt_gfx_fake_set_context_lost(false);

    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog));
    TEST_ASSERT_EQUAL_UINT32(0, pip.id);
}

/* After the restore the context is live again, so a program the loss discarded is a stale handle. */
void test_gfx_pipeline_asserts_program_lost_before_restore(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(prog, 0, 0);

    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(prog));

    EXPECT_ASSERT(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog}));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "stale program"));
}

void test_gfx_pipeline_pool_full_asserts(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    for (uint8_t cull = 0; cull < 2; cull++) { /* setUp: max_pipelines = 4; equal descs share one slot */
        for (int depth = 0; depth < 2; depth++) {
            TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = depth != 0, .cull_mode = cull}).id);
        }
    }
    EXPECT_ASSERT(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .cull_mode = 2}));
}

/* ---- Pipeline deduplication ---- */

void test_gfx_make_pipeline_returns_the_live_pipeline_of_an_equal_desc(void) {
    nt_gfx_fake_reset();
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    const uint32_t accepted = g_nt_gfx.counters.accepted[NT_GFX_OP_CREATE];
    nt_pipeline_t first = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = true});
    nt_pipeline_t again = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = true});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, first.id);
    TEST_ASSERT_EQUAL_UINT32(first.id, again.id);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_pipeline_create_count());
    TEST_ASSERT_EQUAL_UINT32(accepted + 1U, g_nt_gfx.counters.accepted[NT_GFX_OP_CREATE]); /* a hit is CACHE */
}

/* make_pipeline scans from slot 1, so freed pipelines must come back low slots first: after a
 * full pool empties, the next pipeline is found on the first compare. */
void test_gfx_freed_pipeline_slots_are_reused_low_first(void) {
    nt_shader_t fs = make_test_fs();
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), fs, NULL);
    nt_test_gfx_link_wait(prog, 0, 0);
    for (uint8_t i = 0; i < 4; i++) { /* setUp: max_pipelines = 4 */
        TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = (i & 1U) != 0, .cull_mode = (uint8_t)(i >> 1U)}).id);
    }
    nt_gfx_destroy_shader(fs);
    prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(prog, 0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, nt_pool_slot_index(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog}).id));
    for (uint8_t i = 1; i < 4; i++) {
        TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = (i & 1U) != 0, .cull_mode = (uint8_t)(i >> 1U)}).id);
    }

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* latches the loss, frees pipeline slots */
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* recovery completes */
    prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    TEST_ASSERT_EQUAL_UINT32(1, nt_pool_slot_index(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog}).id));
}

/* A dead program's keys go with its slots: the program reusing the slot makes its own pipeline. */
void test_gfx_make_pipeline_after_program_destroy_creates_again(void) {
    nt_gfx_fake_reset();
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    nt_program_t old_prog = nt_gfx_make_program(vs, fs, NULL);
    nt_pipeline_t old_pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = old_prog});
    nt_gfx_destroy_shader(fs);
    TEST_ASSERT_FALSE(nt_gfx_pipeline_valid(old_pip));

    nt_program_t prog = nt_gfx_make_program(vs, make_test_fs(), NULL);
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(old_prog.id), nt_pool_slot_index(prog.id));
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});
    TEST_ASSERT_TRUE(nt_gfx_pipeline_valid(pip));
    TEST_ASSERT_NOT_EQUAL_UINT32(old_pip.id, pip.id);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_pipeline_create_count());
}

/* A loss latched mid-frame keeps the slots until the next frame wipes them; make must not hand
 * one out in between. */
void test_gfx_make_pipeline_misses_while_a_loss_is_latched(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    const nt_pipeline_desc_t desc = {.program = prog};
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_make_pipeline(&desc).id);
    g_nt_gfx.context_lost = true;
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_make_pipeline(&desc).id);
    g_nt_gfx.context_lost = false;
}

/* The wipe empties the keys, so a desc made before the loss still reaches the stale-program assert. */
void test_gfx_make_pipeline_on_a_lost_program_asserts_even_after_a_hit(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(prog, 0, 0);
    const nt_pipeline_desc_t desc = {.program = prog};
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_make_pipeline(&desc).id);
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    EXPECT_ASSERT(nt_gfx_make_pipeline(&desc));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "stale program"));
}

/* ---- Pipeline identity ---- */

static nt_pipeline_desc_t key_base_desc(uint32_t program_id) {
    nt_pipeline_desc_t d;
    memset(&d, 0, sizeof(d));
    d.program.id = program_id;
    d.depth_test = true;
    d.depth_write = true;
    d.blend = nt_blend_alpha();
    d.cull_mode = 1;
    return d;
}

/* One-step variants of every lane. Programs come out of the pool in creation
 * order, so a lane step on a neighbouring program must never reach the same key. */
static uint32_t key_variant_descs(uint32_t program_id, nt_pipeline_desc_t *out) {
    uint32_t n = 0;
    nt_pipeline_desc_t d;
#define VARIANT(stmt)                                                                                                                                                                                  \
    do {                                                                                                                                                                                               \
        d = key_base_desc(program_id);                                                                                                                                                                 \
        stmt;                                                                                                                                                                                          \
        out[n++] = d;                                                                                                                                                                                  \
    } while (0)
    VARIANT((void)0);
    VARIANT(d.depth_test = false);
    VARIANT(d.depth_write = false);
    VARIANT(d.depth_func = NT_DEPTH_LEQUAL);
    VARIANT(d.cull_mode = 0);
    VARIANT(d.cull_mode = 2);
    VARIANT(d.polygon_offset = true);
    VARIANT(d.blend.enabled = false);
    VARIANT(d.blend.src_rgb = NT_BLEND_ONE);
    VARIANT(d.blend.dst_rgb = NT_BLEND_ONE);
    VARIANT(d.blend.src_alpha = NT_BLEND_ZERO);
    VARIANT(d.blend.dst_alpha = NT_BLEND_ONE);
    VARIANT(d.blend.op_rgb = NT_BLEND_OP_SUBTRACT);
    VARIANT(d.blend.op_alpha = NT_BLEND_OP_MAX);
    VARIANT(d.blend.constant_color[0] = 0.5F);
    VARIANT(d.blend.constant_color[1] = 0.5F);
    VARIANT(d.blend.constant_color[2] = 0.5F);
    VARIANT(d.blend.constant_color[3] = 0.5F);
    VARIANT(d.depth_func = NT_DEPTH_ALWAYS);
    VARIANT(d.depth_func = NT_DEPTH_GEQUAL);
    VARIANT(d.depth_func = NT_DEPTH_GREATER);
    VARIANT(d.depth_func = NT_DEPTH_EQUAL);
    VARIANT(d.depth_func = NT_DEPTH_NOTEQUAL);
    VARIANT(d.depth_func = NT_DEPTH_NEVER);
    VARIANT(d.polygon_offset = true; d.polygon_offset_factor = 2.0F);
    VARIANT(d.polygon_offset = true; d.polygon_offset_units = 2.0F);
#undef VARIANT
    return n;
}

#define KEY_VARIANT_COUNT 26

/* A fresh gfx whose pipeline pool fits one test's whole population. */
static void reinit_gfx_with_pipelines(uint16_t max_pipelines) {
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
    nt_gfx_init(
        &NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = max_pipelines, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 4));
    nt_gfx_begin_frame(0, 0);
}

/* Programs come out of the pool in creation order: a one-lane step on the neighbouring program
 * must still make its own pipeline, and making every desc again must hit every one of them. */
void test_gfx_make_pipeline_lane_variants_on_neighbouring_programs_stay_distinct(void) {
    reinit_gfx_with_pipelines(2 * KEY_VARIANT_COUNT);
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    nt_program_t programs[2];
    programs[0] = nt_gfx_make_program(vs, fs, NULL);
    programs[1] = nt_gfx_make_program(vs, make_test_fs(), NULL);
    TEST_ASSERT_EQUAL_UINT32(programs[0].id + 1U, programs[1].id);
    nt_pipeline_desc_t descs[2 * KEY_VARIANT_COUNT];
    uint32_t n = 0;
    for (uint32_t p = 0; p < 2; p++) {
        TEST_ASSERT_EQUAL_UINT32(KEY_VARIANT_COUNT, key_variant_descs(programs[p].id, &descs[n]));
        n += KEY_VARIANT_COUNT;
    }
    nt_pipeline_t pips[2 * KEY_VARIANT_COUNT];
    for (uint32_t i = 0; i < n; i++) {
        pips[i] = nt_gfx_make_pipeline(&descs[i]);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, pips[i].id);
        for (uint32_t j = 0; j < i; j++) {
            TEST_ASSERT_NOT_EQUAL_UINT32_MESSAGE(pips[j].id, pips[i].id, "two distinct descs share a pipeline");
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_UINT32(pips[i].id, nt_gfx_make_pipeline(&descs[i]).id);
    }
    TEST_ASSERT_EQUAL_UINT32(n, nt_gfx_fake_pipeline_create_count());
}

/* Depth lanes are exact even when the depth test is off. */
void test_gfx_make_pipeline_keeps_every_depth_lane_value(void) {
    reinit_gfx_with_pipelines(16);
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    static const nt_depth_func_t functions[] = {NT_DEPTH_LESS, NT_DEPTH_LEQUAL, NT_DEPTH_ALWAYS, NT_DEPTH_GEQUAL, NT_DEPTH_GREATER, NT_DEPTH_EQUAL, NT_DEPTH_NOTEQUAL, NT_DEPTH_NEVER};
    nt_pipeline_t pips[16];
    for (uint32_t i = 0; i < 16; i++) {
        pips[i] = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog, .depth_test = i >= 8, .depth_write = true, .depth_func = functions[i % 8], .cull_mode = 2});
        TEST_ASSERT_NOT_EQUAL_UINT32(0, pips[i].id);
        for (uint32_t j = 0; j < i; j++) {
            TEST_ASSERT_NOT_EQUAL_UINT32(pips[j].id, pips[i].id);
        }
    }
}

/* A disabled blend is opaque whatever its factors or constant say; a disabled offset ignores its values. */
void test_gfx_make_pipeline_canonicalizes_disabled_blend_and_offset(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_pipeline_desc_t opaque = key_base_desc(prog.id);
    opaque.blend = nt_blend_opaque();
    nt_pipeline_desc_t disabled = key_base_desc(prog.id);
    disabled.blend.enabled = false;
    disabled.blend.constant_color[1] = 0.5F;
    disabled.blend.op_rgb = NT_BLEND_OP_MAX;
    disabled.blend.op_alpha = NT_BLEND_OP_MIN;
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_make_pipeline(&opaque).id, nt_gfx_make_pipeline(&disabled).id);

    nt_pipeline_desc_t no_offset = key_base_desc(prog.id);
    no_offset.polygon_offset_factor = 3.0F;
    no_offset.polygon_offset_units = 3.0F;
    const nt_pipeline_desc_t base = key_base_desc(prog.id);
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_make_pipeline(&base).id, nt_gfx_make_pipeline(&no_offset).id);
}

void test_gfx_make_pipeline_splits_on_float_payloads(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    const nt_pipeline_desc_t a = key_base_desc(prog.id);
    const nt_pipeline_t pa = nt_gfx_make_pipeline(&a);
    nt_pipeline_desc_t b = key_base_desc(prog.id);
    b.blend.constant_color[3] = 0.25F;
    TEST_ASSERT_NOT_EQUAL_UINT32(pa.id, nt_gfx_make_pipeline(&b).id);

    /* Bit patterns, not values: -0.0 is a different pipeline from +0.0. */
    b = key_base_desc(prog.id);
    b.blend.constant_color[0] = -0.0F;
    TEST_ASSERT_NOT_EQUAL_UINT32(pa.id, nt_gfx_make_pipeline(&b).id);
}

/* An out-of-range lane value must trap before it can truncate onto a valid neighbour
 * and turn into a hit on a desc make_pipeline would have rejected. */
void test_gfx_make_pipeline_asserts_out_of_range_lanes(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_pipeline_desc_t d = key_base_desc(prog.id);
    d.cull_mode = 3;
    EXPECT_ASSERT(nt_gfx_make_pipeline(&d));
    d = key_base_desc(prog.id);
    const int bad_depth_func = NT_DEPTH_NEVER + 1; /* memcpy: an enum cast of a literal trips the analyzer */
    memcpy(&d.depth_func, &bad_depth_func, sizeof(d.depth_func));
    EXPECT_ASSERT(nt_gfx_make_pipeline(&d));
    d = key_base_desc(prog.id);
    d.blend.src_rgb = 16;
    EXPECT_ASSERT(nt_gfx_make_pipeline(&d));
    d = key_base_desc(prog.id);
    d.blend.op_alpha = 8;
    EXPECT_ASSERT(nt_gfx_make_pipeline(&d));
    /* Validity has no exceptions: a disabled blend's factors are still range-checked. */
    d = key_base_desc(prog.id);
    d.blend.enabled = false;
    d.blend.dst_alpha = 16;
    EXPECT_ASSERT(nt_gfx_make_pipeline(&d));
}

void test_gfx_pipeline_rejects_invalid_blend_factor(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.src_rgb = UINT8_MAX;
    expect_pipeline_blend_assert(blend);

    blend = nt_blend_alpha();
    blend.dst_rgb = UINT8_MAX;
    expect_pipeline_blend_assert(blend);

    /* Ranges hold for a disabled blend too: garbage is a bug, not "don't care". */
    blend = nt_blend_opaque();
    blend.src_rgb = 16;
    expect_pipeline_blend_assert(blend);
}

void test_gfx_pipeline_rejects_invalid_blend_operation(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.op_rgb = UINT8_MAX;
    expect_pipeline_blend_assert(blend);
}

void test_gfx_pipeline_rejects_invalid_alpha_blend_factors(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.src_alpha = UINT8_MAX;
    expect_pipeline_blend_assert(blend);

    blend = nt_blend_alpha();
    blend.dst_alpha = UINT8_MAX;
    expect_pipeline_blend_assert(blend);
}

void test_gfx_pipeline_rejects_invalid_alpha_blend_operation(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.op_alpha = UINT8_MAX;
    expect_pipeline_blend_assert(blend);
}

void test_gfx_pipeline_rejects_invalid_blend_constant_color(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.constant_color[0] = -0.1F;
    expect_pipeline_blend_assert(blend);

    blend = nt_blend_alpha();
    blend.constant_color[1] = 1.1F;
    expect_pipeline_blend_assert(blend);

    blend = nt_blend_alpha();
    blend.constant_color[2] = NAN;
    expect_pipeline_blend_assert(blend);
}

void test_gfx_pipeline_rejects_src_alpha_saturate_as_destination_factor(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.dst_rgb = NT_BLEND_SRC_ALPHA_SATURATE;
    expect_pipeline_blend_assert(blend);

    blend = nt_blend_alpha();
    blend.dst_alpha = NT_BLEND_SRC_ALPHA_SATURATE;
    expect_pipeline_blend_assert(blend);
}

void test_gfx_pipeline_rejects_mixed_constant_color_and_alpha_factors(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.src_rgb = NT_BLEND_CONSTANT_COLOR;
    blend.dst_rgb = NT_BLEND_CONSTANT_ALPHA;
    expect_pipeline_blend_assert(blend);
}

void test_gfx_pipeline_accepts_constant_color_rgb_with_constant_alpha_source_alpha(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.src_rgb = NT_BLEND_CONSTANT_COLOR;
    blend.dst_rgb = NT_BLEND_ZERO;
    blend.src_alpha = NT_BLEND_CONSTANT_ALPHA;
    blend.dst_alpha = NT_BLEND_ZERO;
    expect_pipeline_blend_accept(blend);
}

void test_gfx_pipeline_accepts_src_alpha_saturate_for_source_alpha(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.src_alpha = NT_BLEND_SRC_ALPHA_SATURATE;
    expect_pipeline_blend_accept(blend);
}

/* ---- Texture: make with valid data ---- */

void test_gfx_make_texture_valid(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .data = s_test_pixels_4x4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
    nt_gfx_destroy_texture(tex);
}

void test_gfx_make_texture_requires_explicit_format(void) {
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .data = s_test_pixels_4x4,
    }));
}

/* ---- Texture: NULL desc is a caller bug ---- */

void test_gfx_make_texture_null_desc(void) { EXPECT_ASSERT(nt_gfx_make_texture(NULL)); }

/* ---- Texture: zero width ---- */

void test_gfx_make_texture_zero_width(void) {
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 0,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
    }));
}

/* ---- Texture: zero height ---- */

void test_gfx_make_texture_zero_height(void) {
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 0,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
    }));
}

/* ---- Texture: NPOT dimensions accepted ---- */

void test_gfx_make_texture_npot(void) {
    /* WebGL 2 / GL 3.3 fully support NPOT textures */
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 3,
        .height = 5,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
    nt_gfx_destroy_texture(tex);
}

/* ---- Texture: mag_filter clamped from mipmap variant ---- */

void test_gfx_make_texture_mag_filter_rejects_mipmap(void) {
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
        .mag_filter = NT_FILTER_LINEAR_MIPMAP_LINEAR,
    }));
}

/* ---- Texture: gen_mipmaps with mipmap min_filter ---- */

void test_gfx_make_texture_gen_mipmaps(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
        .min_filter = NT_FILTER_LINEAR_MIPMAP_LINEAR,
        .gen_mipmaps = true,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
    nt_gfx_destroy_texture(tex);
}

/* ---- Texture: a single-level texture may carry a mipmap min_filter ---- */

void test_gfx_make_texture_mipmap_filter_no_mipmaps(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
        .min_filter = NT_FILTER_LINEAR_MIPMAP_LINEAR,
        .gen_mipmaps = false,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);

    begin_texture_binding_test_pass(program);
    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = tex, .sampler = NT_SAMPLER_DEFAULT};
    apply_texture_set(&binding, 1);
    end_texture_binding_test_pass();
    nt_gfx_destroy_texture(tex);
}

// #region compressed and multi-level textures

/* 16 bytes = one 4x4 block of BC7/ASTC/ETC2_RGBA8; ETC2_RGB8 needs only 8. */
static const uint8_t s_test_block_16[16] = {0};

static const nt_texture_format_t s_compressed_formats[] = {
    NT_TEXTURE_FORMAT_ETC2_RGB8,         NT_TEXTURE_FORMAT_ETC2_RGBA8,     NT_TEXTURE_FORMAT_ETC2_SRGB8,
    NT_TEXTURE_FORMAT_ETC2_SRGB8_ALPHA8, NT_TEXTURE_FORMAT_BC7_SRGB_ALPHA, NT_TEXTURE_FORMAT_ASTC_4x4_SRGB8_ALPHA8,
    NT_TEXTURE_FORMAT_BC7_RGBA,          NT_TEXTURE_FORMAT_ASTC_4x4_RGBA,
};

static void enable_compressed_caps(void) {
    g_nt_gfx.gpu_caps.has_etc2 = true;
    g_nt_gfx.gpu_caps.has_bc7 = true;
    g_nt_gfx.gpu_caps.has_astc = true;
}

static nt_texture_t make_compressed_texture(nt_texture_format_t format) {
    return nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .data = s_test_block_16,
        .format = format,
        .min_filter = NT_FILTER_LINEAR,
        .mag_filter = NT_FILTER_LINEAR,
    });
}

void test_gfx_make_texture_compressed_reports_storage_format(void) {
    enable_compressed_caps();
    for (size_t i = 0; i < sizeof(s_compressed_formats) / sizeof(s_compressed_formats[0]); i++) {
        nt_texture_t tex = make_compressed_texture(s_compressed_formats[i]);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
        TEST_ASSERT_EQUAL_INT(s_compressed_formats[i], nt_gfx_texture_format(tex));
        TEST_ASSERT_LESS_OR_EQUAL_UINT8(1, nt_gfx_fake_last_texture_desc().level_count);
        EXPECT_ASSERT(nt_gfx_update_texture(tex, (nt_texture_rect_t){.w = 4, .h = 4}, s_test_block_16));
        nt_gfx_destroy_texture(tex);
    }
}

void test_gfx_make_texture_compressed_binds_with_color_samplers(void) {
    enable_compressed_caps();
    const uint8_t uint_class = NT_GFX_SAMPLER_CLASS_UINT;
    nt_sampler_t linear = nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR});
    nt_sampler_t mipmapped = nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_LINEAR_MIPMAP_LINEAR, .mag_filter = NT_FILTER_LINEAR});
    nt_sampler_t comparison = nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_NEAREST, .mag_filter = NT_FILTER_NEAREST, .compare_func = NT_COMPARE_LESS});

    const size_t format_count = sizeof(s_compressed_formats) / sizeof(s_compressed_formats[0]);
    nt_texture_t textures[sizeof(s_compressed_formats) / sizeof(s_compressed_formats[0])];
    for (size_t i = 0; i < format_count; i++) {
        textures[i] = make_compressed_texture(s_compressed_formats[i]);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, textures[i].id);
    }

    nt_program_t color_program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    begin_texture_binding_test_pass(color_program);
    for (size_t i = 0; i < format_count; i++) {
        nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = textures[i], .sampler = linear};
        apply_texture_set(&binding, 1);
        binding.sampler = mipmapped;
        apply_texture_set(&binding, 1);
        binding.sampler = comparison;
        EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1));
    }
    end_texture_binding_test_pass();

    nt_gfx_begin_frame(0, 0);
    nt_program_t uint_program = nt_gfx_fake_make_program_typed((const char *const[]){"u_ids"}, &uint_class, NULL, 1);
    nt_test_gfx_link_wait(uint_program, 0, 0);
    begin_texture_binding_test_pass(uint_program);
    for (size_t i = 0; i < format_count; i++) {
        nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_ids"), .texture = textures[i], .sampler = linear};
        EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1));
    }
    end_texture_binding_test_pass();

    for (size_t i = 0; i < format_count; i++) {
        nt_gfx_destroy_texture(textures[i]);
    }
}

void test_gfx_make_texture_passes_level_count_through_to_the_backend(void) {
    static uint8_t chain[(16 * 16 * 4) + (8 * 8 * 4) + (4 * 4 * 4)];
    nt_gfx_fake_reset();
    nt_texture_t generated = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .data = chain,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .gen_mipmaps = true,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, generated.id);
    /* GL generates the chain: the descriptor still declares no level of its own. */
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(1, nt_gfx_fake_last_texture_desc().level_count);
    TEST_ASSERT_TRUE(nt_gfx_fake_last_texture_desc().gen_mipmaps);
    /* The meta counts the five generated levels: the last takes a write, a sixth does not exist. */
    nt_gfx_update_texture(generated, (nt_texture_rect_t){.level = 4, .w = 1, .h = 1}, chain);
    EXPECT_ASSERT(nt_gfx_update_texture(generated, (nt_texture_rect_t){.level = 5, .w = 1, .h = 1}, chain));

    nt_texture_t declared = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .data = chain,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .level_count = 3,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, declared.id);
    TEST_ASSERT_EQUAL_UINT8(3, nt_gfx_fake_last_texture_desc().level_count);
    nt_gfx_update_texture(declared, (nt_texture_rect_t){.level = 2, .w = 4, .h = 4}, chain);
    EXPECT_ASSERT(nt_gfx_update_texture(declared, (nt_texture_rect_t){.level = 3, .w = 2, .h = 2}, chain));

    nt_texture_t base_only = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .data = chain,
        .format = NT_TEXTURE_FORMAT_RGBA8,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, base_only.id);
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(1, nt_gfx_fake_last_texture_desc().level_count);
    EXPECT_ASSERT(nt_gfx_update_texture(base_only, (nt_texture_rect_t){.level = 1, .w = 8, .h = 8}, chain));
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_update_texture_count());

    nt_gfx_destroy_texture(generated);
    nt_gfx_destroy_texture(declared);
    nt_gfx_destroy_texture(base_only);
}

/* NULL data is storage only at any level count; each level then takes writes inside its own extent. */
void test_gfx_empty_chain_takes_writes_inside_each_level(void) {
    static const uint8_t texels[16 * 4 * 4] = {0};
    static const uint16_t extents[5][2] = {{16, 4}, {8, 2}, {4, 1}, {2, 1}, {1, 1}};
    nt_gfx_fake_reset();
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 16, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .level_count = 5});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
    TEST_ASSERT_EQUAL_UINT8(5, nt_gfx_fake_last_texture_desc().level_count);
    TEST_ASSERT_NULL(nt_gfx_fake_last_texture_desc().data);

    for (uint8_t level = 0; level < 5; level++) {
        nt_gfx_update_texture(tex, (nt_texture_rect_t){.level = level, .w = extents[level][0], .h = extents[level][1]}, texels);
        const nt_gfx_fake_update_texture_rect_t rect = nt_gfx_fake_update_texture_rect_at(level);
        TEST_ASSERT_EQUAL_UINT8(level, rect.level);
        TEST_ASSERT_EQUAL_UINT16(extents[level][0], rect.w);
        TEST_ASSERT_EQUAL_UINT16(extents[level][1], rect.h);
    }
    nt_gfx_update_texture(tex, (nt_texture_rect_t){.level = 1, .x = 6, .y = 1, .w = 2, .h = 1}, texels); /* the far corner of 8x2 */
    TEST_ASSERT_EQUAL_UINT8(1, nt_gfx_fake_update_texture_rect_at(5).level);
    TEST_ASSERT_EQUAL_UINT16(6, nt_gfx_fake_update_texture_rect_at(5).x);

    EXPECT_ASSERT(nt_gfx_update_texture(tex, (nt_texture_rect_t){.level = 1, .x = 7, .w = 2, .h = 1}, texels)); /* level 1 is 8 wide */
    EXPECT_ASSERT(nt_gfx_update_texture(tex, (nt_texture_rect_t){.level = 2, .w = 4, .h = 2}, texels));         /* level 2 is 4x1 */
    TEST_ASSERT_EQUAL_UINT32(6, nt_gfx_fake_update_texture_count());
    nt_gfx_destroy_texture(tex);
}

/* The layer count belongs to the array type alone, and array storage is uncompressed, non-integer colour. */
void test_gfx_array_texture_declares_its_layers(void) {
    enable_compressed_caps();
    const uint32_t creates = nt_gfx_fake_texture_create_count();
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .type = NT_TEXTURE_2D_ARRAY}));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .layers = 2}));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .type = NT_TEXTURE_2D_ARRAY, .layers = NT_GFX_MAX_ARRAY_LAYERS + 1}));
    const nt_texture_type_t unknown = (nt_texture_type_t)(NT_TEXTURE_2D_ARRAY + 1); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .type = unknown}));
    /* Each of these formats makes a 2D texture from the same descriptor. */
    const nt_texture_desc_t rejected[] = {
        {.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_DEPTH24},
        {.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RG16UI, .data = s_test_rg16ui_4x4},
        {.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_ETC2_RGBA8, .data = s_test_block_16, .min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR},
    };
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        nt_texture_desc_t desc = rejected[i];
        nt_texture_t flat = nt_gfx_make_texture(&desc);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, flat.id);
        nt_gfx_destroy_texture(flat);
        desc.type = NT_TEXTURE_2D_ARRAY;
        desc.layers = 1;
        EXPECT_ASSERT(nt_gfx_make_texture(&desc));
    }
    TEST_ASSERT_EQUAL_UINT32(creates + 3U, nt_gfx_fake_texture_create_count());

    nt_texture_t array = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .type = NT_TEXTURE_2D_ARRAY, .layers = NT_GFX_MAX_ARRAY_LAYERS});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, array.id);
    static const uint8_t texels[4 * 4 * 4] = {0};
    nt_gfx_update_texture(array, (nt_texture_rect_t){.layer = NT_GFX_MAX_ARRAY_LAYERS - 1, .w = 4, .h = 4}, texels); /* the last layer exists */
    nt_gfx_destroy_texture(array);
}

/* A write names one layer of one level; a 2D texture has layer 0 alone. */
void test_gfx_update_texture_writes_the_named_layer(void) {
    static const uint8_t texels[8 * 4 * 4] = {0};
    nt_gfx_fake_reset();
    nt_texture_t array = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 8, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .level_count = 2, .type = NT_TEXTURE_2D_ARRAY, .layers = 3});
    nt_texture_t flat = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 8, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});

    nt_gfx_update_texture(array, (nt_texture_rect_t){.level = 1, .layer = 2, .x = 1, .y = 1, .w = 3, .h = 1}, texels);
    TEST_ASSERT_EQUAL_UINT16(2, nt_gfx_fake_update_texture_rect_at(0).layer);

    EXPECT_ASSERT(nt_gfx_update_texture(array, (nt_texture_rect_t){.layer = 3, .w = 8, .h = 4}, texels));
    EXPECT_ASSERT(nt_gfx_update_texture(flat, (nt_texture_rect_t){.layer = 1, .w = 8, .h = 4}, texels));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_update_texture_count());
    nt_gfx_destroy_texture(array);
    nt_gfx_destroy_texture(flat);
}

void test_gfx_make_texture_rejects_bad_level_counts_before_allocation(void) {
    enable_compressed_caps();
    uint32_t creates = nt_gfx_fake_texture_create_count();

    /* 16x16 has a five-level chain; six declared levels cannot exist. */
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .data = s_test_pixels_4x4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .level_count = 6,
    }));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .data = s_test_pixels_4x4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .level_count = 3,
        .gen_mipmaps = true,
    }));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .data = s_test_block_16,
        .format = NT_TEXTURE_FORMAT_BC7_RGBA,
        .gen_mipmaps = true,
    }));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_BC7_RGBA,
    }));
    /* gen_mipmaps has nothing to build a chain from. */
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .gen_mipmaps = true,
    }));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .format = NT_TEXTURE_FORMAT_DEPTH24,
        .level_count = 2,
    }));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 16,
        .height = 16,
        .data = s_test_pixels_4x4,
        .format = NT_TEXTURE_FORMAT_RG16UI,
        .level_count = 2,
    }));

    TEST_ASSERT_EQUAL_UINT32(creates, nt_gfx_fake_texture_create_count());
    /* Nothing reached the pool: all eight slots are still free. */
    nt_texture_t textures[8];
    for (int i = 0; i < 8; i++) {
        textures[i] = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = s_test_pixels_4x4});
        TEST_ASSERT_NOT_EQUAL_UINT32(0, textures[i].id);
    }
    for (int i = 0; i < 8; i++) {
        nt_gfx_destroy_texture(textures[i]);
    }
}

/* Caps are the game's to check: a texture the GPU cannot hold is a caller bug. */
void test_gfx_make_texture_asserts_on_unsupported_gpu_requirements(void) {
    /* Fake caps report no compressed support. */
    uint32_t creates = nt_gfx_fake_texture_create_count();
    for (size_t i = 0; i < sizeof(s_compressed_formats) / sizeof(s_compressed_formats[0]); i++) {
        EXPECT_ASSERT(make_compressed_texture(s_compressed_formats[i]));
    }
    const uint16_t too_large = (uint16_t)(nt_gfx_gpu_caps()->max_texture_size + 1U);
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = too_large, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8}));
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = too_large, .format = NT_TEXTURE_FORMAT_RGBA8}));
    /* Asserted before the backend: no GL name was ever asked for, and no pool slot leaked. */
    TEST_ASSERT_EQUAL_UINT32(creates, nt_gfx_fake_texture_create_count());

    nt_texture_t textures[8];
    for (int i = 0; i < 8; i++) {
        textures[i] = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = s_test_pixels_4x4});
        TEST_ASSERT_NOT_EQUAL_UINT32(0, textures[i].id);
    }
    for (int i = 0; i < 8; i++) {
        nt_gfx_destroy_texture(textures[i]);
    }
}

/* 13x7 RGB8 chain: 273 + 54 + 9 + 3 bytes for 13x7, 6x3, 3x1, 1x1. */
static uint8_t s_rgb8_chain_13x7[339];
/* Same chain in ASTC: one 16-byte block per 4x4, so 128 + 32 + 16 + 16 bytes. */
static uint8_t s_astc_chain_13x7[192];

void test_gfx_make_texture_hands_the_contiguous_mip_chain_to_the_backend(void) {
    enable_compressed_caps();
    const struct {
        const uint8_t *chain;
        nt_texture_format_t format;
        uint8_t level_count;
    } cases[] = {
        {s_rgb8_chain_13x7, NT_TEXTURE_FORMAT_RGB8, 2},          {s_rgb8_chain_13x7, NT_TEXTURE_FORMAT_RGB8, 3},          {s_rgb8_chain_13x7, NT_TEXTURE_FORMAT_RGB8, 4},
        {s_astc_chain_13x7, NT_TEXTURE_FORMAT_ASTC_4x4_RGBA, 2}, {s_astc_chain_13x7, NT_TEXTURE_FORMAT_ASTC_4x4_RGBA, 3}, {s_astc_chain_13x7, NT_TEXTURE_FORMAT_ASTC_4x4_RGBA, 4},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        nt_gfx_fake_reset();
        nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
            .width = 13,
            .height = 7,
            .data = cases[i].chain,
            .format = cases[i].format,
            .level_count = cases[i].level_count,
        });
        TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
        /* One create carries every level: the backend walks the chain itself. */
        TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_texture_create_count());
        nt_texture_desc_t seen = nt_gfx_fake_last_texture_desc();
        TEST_ASSERT_EQUAL_UINT8(cases[i].level_count, seen.level_count);
        TEST_ASSERT_EQUAL_INT(cases[i].format, seen.format);
        TEST_ASSERT_EQUAL_PTR(cases[i].chain, seen.data);
        TEST_ASSERT_EQUAL_UINT16(13, seen.width);
        TEST_ASSERT_EQUAL_UINT16(7, seen.height);
        nt_gfx_destroy_texture(tex);
    }
}

void test_gfx_make_texture_bc7_requires_aligned_base_dimensions(void) {
    enable_compressed_caps();
    static const uint8_t blocks[128] = {0};
    const uint16_t sizes[][2] = {{13, 7}, {1, 1}, {8, 2}, {2, 8}};
    uint32_t creates = nt_gfx_fake_texture_create_count();
    const nt_texture_format_t formats[] = {NT_TEXTURE_FORMAT_BC7_RGBA, NT_TEXTURE_FORMAT_BC7_SRGB_ALPHA};
    for (uint32_t f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {
        for (uint32_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = sizes[i][0], .height = sizes[i][1], .format = formats[f], .data = blocks}));
        }
    }
    TEST_ASSERT_EQUAL_UINT32(creates, nt_gfx_fake_texture_create_count());
}

// #endregion

/* ---- Texture: destroy and reuse slot ---- */

void test_gfx_destroy_texture_and_reuse(void) {
    nt_texture_t first = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
    });
    uint32_t first_slot = first.id & 0xFFFF;
    nt_gfx_destroy_texture(first);
    nt_texture_t second = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
    });
    uint32_t second_slot = second.id & 0xFFFF;
    TEST_ASSERT_EQUAL_UINT32(first_slot, second_slot);
    TEST_ASSERT_NOT_EQUAL_UINT32(first.id, second.id);
    nt_gfx_destroy_texture(second);
}

/* ---- Texture: double destroy is safe ---- */

void test_gfx_double_destroy_texture(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
    });
    nt_gfx_destroy_texture(tex);
    nt_gfx_destroy_texture(tex); /* must be safe no-op */
}

/* ---- Buffer: exhausting the pool is a configuration error ---- */

void test_gfx_buffer_pool_full_asserts(void) {
    /* setUp: max_buffers = 8, frame storage holds four. */
    enum { FREE_BUFFERS = 8 - 4 };
    nt_buffer_t buffers[FREE_BUFFERS];
    for (int i = 0; i < FREE_BUFFERS; i++) {
        buffers[i] = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_STREAM, .size = 64});
        TEST_ASSERT_NOT_EQUAL_UINT32(0, buffers[i].id);
    }
    EXPECT_ASSERT(nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_STREAM, .size = 64}));
    for (int i = 0; i < FREE_BUFFERS; i++) {
        nt_gfx_destroy_buffer(buffers[i]);
    }
}

/* ---- Texture: exhausting the pool is a configuration error ---- */

void test_gfx_texture_pool_full_asserts(void) {
    nt_texture_t textures[8];
    for (int i = 0; i < 8; i++) {
        textures[i] = nt_gfx_make_texture(&(nt_texture_desc_t){
            .width = 4,
            .height = 4,
            .format = NT_TEXTURE_FORMAT_RGBA8,
            .data = s_test_pixels_4x4,
        });
        TEST_ASSERT_NOT_EQUAL_UINT32(0, textures[i].id);
    }
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
        .data = s_test_pixels_4x4,
    }));
    for (int i = 0; i < 8; i++) {
        nt_gfx_destroy_texture(textures[i]);
    }
}

/* ---- Activator: a zero dimension in pack bytes asserts ---- */

void test_activate_texture_zero_dimensions_assert(void) {
    uint8_t blob[sizeof(NtTextureAssetHeader)];
    NtTextureAssetHeader *hdr = (NtTextureAssetHeader *)blob;
    const uint32_t sizes[2][2] = {{0, 1}, {1, 0}};
    for (int i = 0; i < 2; i++) {
        memset(blob, 0, sizeof(blob));
        hdr->magic = NT_TEXTURE_MAGIC;
        hdr->version = NT_TEXTURE_VERSION;
        hdr->format = NT_TEXTURE_FORMAT_RGBA8;
        hdr->width = sizes[i][0];
        hdr->height = sizes[i][1];
        hdr->mip_count = 1;
        hdr->compression = NT_TEXTURE_COMPRESSION_NONE;
        EXPECT_ASSERT((void)nt_gfx_activate_texture(blob, (uint32_t)sizeof(blob)));
    }
}

/* ---- Activator: texture valid blob ---- */

void test_activate_texture_valid_blob(void) {
    uint32_t w = 2;
    uint32_t h = 2;
    uint32_t pixel_size = w * h * 4;
    uint32_t blob_size = (uint32_t)sizeof(NtTextureAssetHeader) + pixel_size;
    uint8_t blob[sizeof(NtTextureAssetHeader) + 16];
    NtTextureAssetHeader *hdr = (NtTextureAssetHeader *)blob;
    memset(blob, 0, sizeof(blob));
    hdr->magic = NT_TEXTURE_MAGIC;
    hdr->version = NT_TEXTURE_VERSION;
    hdr->format = NT_TEXTURE_FORMAT_RGBA8;
    hdr->width = w;
    hdr->height = h;
    hdr->mip_count = 1;
    hdr->compression = NT_TEXTURE_COMPRESSION_NONE;
    hdr->data_size = pixel_size;
    /* Fill pixel data with non-zero */
    memset(blob + sizeof(NtTextureAssetHeader), 0xFF, pixel_size);
    uint32_t handle = nt_gfx_activate_texture(blob, blob_size);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    nt_gfx_deactivate_texture(handle);
}

/* An uncompressed payload is exactly its pixels: four extra bytes, consistent with the blob, still assert. */
static void expect_raw_size_assert(uint32_t data_size) {
    uint8_t blob[sizeof(NtTextureAssetHeader) + 16];
    NtTextureAssetHeader *hdr = (NtTextureAssetHeader *)blob;
    memset(blob, 0, sizeof(blob));
    hdr->magic = NT_TEXTURE_MAGIC;
    hdr->version = NT_TEXTURE_VERSION;
    hdr->format = NT_TEXTURE_FORMAT_RGBA8;
    hdr->width = 1;
    hdr->height = 2;
    hdr->mip_count = 1;
    hdr->compression = NT_TEXTURE_COMPRESSION_NONE;
    hdr->data_size = data_size;
    EXPECT_ASSERT((void)nt_gfx_activate_texture(blob, (uint32_t)sizeof(NtTextureAssetHeader) + hdr->data_size));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "uncompressed data_size differs"));
}

void test_activate_texture_raw_payload_size_mismatch_asserts(void) {
    expect_raw_size_assert((1 * 2 * 4) + 4);
    expect_raw_size_assert((1 * 2 * 4) - 4);
}

#define RGB9E5_BLOB_BYTES (sizeof(NtTextureAssetHeader) + 96)

static uint32_t fill_rgb9e5_blob(uint8_t *blob, uint32_t w, uint32_t h, uint16_t mip_count, uint32_t data_size) {
    NtTextureAssetHeader *hdr = (NtTextureAssetHeader *)blob;
    memset(blob, 0, RGB9E5_BLOB_BYTES);
    hdr->magic = NT_TEXTURE_MAGIC;
    hdr->version = NT_TEXTURE_VERSION;
    hdr->format = NT_TEXTURE_FORMAT_RGB9E5;
    hdr->width = w;
    hdr->height = h;
    hdr->mip_count = mip_count;
    hdr->compression = NT_TEXTURE_COMPRESSION_NONE;
    hdr->data_size = data_size;
    return (uint32_t)sizeof(NtTextureAssetHeader) + data_size;
}

/* 3x2 RGB9E5 with its full chain: 3x2 then 1x1, 24 + 4 bytes. */
void test_activate_texture_raw_chain_uploads_every_level(void) {
    _Alignas(uint32_t) uint8_t blob[RGB9E5_BLOB_BYTES]; /* RGB9E5 data after the 28-byte header needs 4-byte alignment */
    uint32_t handle = nt_gfx_activate_texture(blob, fill_rgb9e5_blob(blob, 3, 2, 2, 24 + 4));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    const nt_texture_desc_t desc = nt_gfx_fake_last_texture_desc();
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_RGB9E5, desc.format);
    TEST_ASSERT_EQUAL_UINT8(2, desc.level_count);
    TEST_ASSERT_FALSE(desc.gen_mipmaps);
    TEST_ASSERT_EQUAL_PTR(blob + sizeof(NtTextureAssetHeader), desc.data);
    nt_gfx_deactivate_texture(handle);
}

void test_activate_texture_raw_chain_size_counts_every_level(void) {
    uint8_t blob[RGB9E5_BLOB_BYTES];
    /* Only level 0's bytes under a two-level header. */
    EXPECT_ASSERT((void)nt_gfx_activate_texture(blob, fill_rgb9e5_blob(blob, 3, 2, 2, 24)));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "uncompressed data_size differs"));
}

void test_activate_texture_raw_partial_chain_asserts(void) {
    uint8_t blob[RGB9E5_BLOB_BYTES];
    /* 4x4 has three levels; two is neither one nor the full chain. */
    EXPECT_ASSERT((void)nt_gfx_activate_texture(blob, fill_rgb9e5_blob(blob, 4, 4, 2, 64 + 16)));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "neither 1 nor the full chain"));
}

void test_activate_texture_raw_chain_with_gen_mipmaps_asserts(void) {
    uint8_t blob[RGB9E5_BLOB_BYTES];
    const uint32_t size = fill_rgb9e5_blob(blob, 3, 2, 2, 24 + 4);
    ((NtTextureAssetHeader *)blob)->flags = NT_TEXTURE_FLAG_GEN_MIPMAPS;
    EXPECT_ASSERT((void)nt_gfx_activate_texture(blob, size));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "level_count > 1 cannot be combined with gen_mipmaps"));
}

void test_texture_data_is_aligned_to_the_component_size(void) {
    static const struct {
        nt_texture_format_t format;
        uint32_t align;
    } k_cases[] = {{NT_TEXTURE_FORMAT_RGBA16F, 2}, {NT_TEXTURE_FORMAT_RG16UI, 2}, {NT_TEXTURE_FORMAT_RGBA32F, 4}, {NT_TEXTURE_FORMAT_RGB9E5, 4}};
    static const uint32_t words[(2 * 2 * 4) + 1] = {0}; /* a 4-byte aligned base to step off */
    const uint8_t *base = (const uint8_t *)words;
    for (uint32_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        const uint8_t *off = base + (k_cases[i].align / 2U); /* the largest alignment below the required one */
        EXPECT_ASSERT((void)nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = k_cases[i].format, .data = off}));
        TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "make_texture: data is not aligned"));
        const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = k_cases[i].format, .data = base + k_cases[i].align});
        EXPECT_ASSERT(nt_gfx_update_texture(tex, (nt_texture_rect_t){.w = 2, .h = 2}, off));
        TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "update_texture: data is not aligned"));
        const uint32_t updates = nt_gfx_fake_update_texture_count();
        nt_gfx_update_texture(tex, (nt_texture_rect_t){.w = 2, .h = 2}, base + k_cases[i].align);
        TEST_ASSERT_EQUAL_UINT32(updates + 1, nt_gfx_fake_update_texture_count());
        nt_gfx_destroy_texture(tex);
    }
    /* A byte format takes any address. */
    const nt_texture_t bytes = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = base + 1});
    const uint32_t updates = nt_gfx_fake_update_texture_count();
    nt_gfx_update_texture(bytes, (nt_texture_rect_t){.w = 2, .h = 2}, base + 3);
    TEST_ASSERT_EQUAL_UINT32(updates + 1, nt_gfx_fake_update_texture_count());
}

void test_make_texture_rgb9e5_gen_mipmaps_asserts(void) {
    const uint32_t texels[4] = {0};
    EXPECT_ASSERT((void)nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .data = texels, .format = NT_TEXTURE_FORMAT_RGB9E5, .gen_mipmaps = true}));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "RGB9E5 cannot generate mipmaps"));
}

/* ---- Activator: mesh valid blob (shared fixture = positive control) ---- */

static void fill_valid_mesh_blob(uint8_t *blob) {
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 1;
    hdr->index_type = 1;
    hdr->vertex_count = 1;
    hdr->index_count = 3;
    hdr->vertex_data_size = 12;
    hdr->index_data_size = 6;
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd->type = NT_STREAM_FLOAT32;
    sd->count = 3;
    sd->location = NT_LOC_POSITION;
}

#define MESH_BLOB_BYTES (sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 12 + 6)

void test_activate_mesh_valid_blob(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    uint32_t handle = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    nt_gfx_deactivate_mesh(handle);
}

// #region frame rule
typedef struct {
    nt_shader_t vs;
    nt_shader_t fs;
    nt_program_t prog;
    nt_pipeline_t pip;
    nt_buffer_t vbo;
    nt_vertex_input_t vi;
    nt_texture_t tex;
    nt_texture_t color;
    nt_render_target_t rt;
    uint32_t mesh;
} frame_rule_objects_t;

static frame_rule_objects_t make_frame_rule_objects(void) {
    static const float verts[9] = {0};
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    frame_rule_objects_t o = {.vs = make_test_vs(), .fs = make_test_fs()};
    o.prog = nt_gfx_make_program(o.vs, o.fs, NULL);
    nt_test_gfx_link_wait(o.prog, 0, 0);
    o.pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = o.prog});
    o.vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = verts, .size = sizeof(verts)});
    o.vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){
        .layout = {.attr_count = 1, .stride = 12, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3}}},
        .vertex_buffer = o.vbo,
    });
    o.tex = make_binding_test_texture(1);
    o.color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});
    o.rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = o.color});
    o.mesh = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob));
    TEST_ASSERT_TRUE(nt_gfx_pipeline_valid(o.pip) && nt_gfx_vertex_input_valid(o.vi) && nt_gfx_render_target_valid(o.rt) && o.mesh != 0);
    return o;
}

#define EXPECT_FRAME_RULE(code)                                                                                                                                                                        \
    do {                                                                                                                                                                                               \
        EXPECT_ASSERT(code);                                                                                                                                                                           \
        TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "frame rule"));                                                                                                                                     \
    } while (0)

/* From the first pass until end_frame recorded commands may name any live object; nothing is freed. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- EXPECT_ASSERT expansion inflates the metric
void test_frame_rule_rejects_every_live_destroy_while_drawn(void) {
    frame_rule_objects_t o = make_frame_rule_objects();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    EXPECT_FRAME_RULE(nt_gfx_destroy_texture(o.tex));
    nt_gfx_end_pass();

    EXPECT_FRAME_RULE(nt_gfx_destroy_shader(o.vs));
    EXPECT_FRAME_RULE(nt_gfx_destroy_vertex_input(o.vi));
    EXPECT_FRAME_RULE(nt_gfx_destroy_buffer(o.vbo));
    EXPECT_FRAME_RULE(nt_gfx_destroy_texture(o.tex));
    EXPECT_FRAME_RULE(nt_gfx_destroy_render_target(o.rt));
    EXPECT_FRAME_RULE(nt_gfx_deactivate_texture(o.color.id));
    EXPECT_FRAME_RULE(nt_gfx_deactivate_shader(o.fs.id));
    EXPECT_FRAME_RULE(nt_gfx_deactivate_mesh(o.mesh));
    TEST_ASSERT_TRUE(nt_gfx_program_ready(o.prog) && nt_gfx_pipeline_valid(o.pip));
    TEST_ASSERT_EQUAL_UINT32(o.prog.id, nt_gfx_make_program(o.vs, o.fs, NULL).id); /* asserts on a dead stage handle */
    TEST_ASSERT_TRUE(nt_gfx_vertex_input_valid(o.vi) && nt_gfx_texture_ready(o.tex) && nt_gfx_texture_ready(o.color) && nt_gfx_render_target_valid(o.rt));
    TEST_ASSERT_NOT_NULL(nt_gfx_get_mesh_info((nt_mesh_t){o.mesh}));

    /* Between frames every destroy runs, cascades included. */
    nt_gfx_end_frame();
    nt_gfx_deactivate_mesh(o.mesh);
    nt_gfx_destroy_texture(o.color);
    nt_gfx_destroy_buffer(o.vbo);
    nt_gfx_destroy_shader(o.fs);
    TEST_ASSERT_FALSE(nt_gfx_render_target_valid(o.rt));
    TEST_ASSERT_FALSE(nt_gfx_vertex_input_valid(o.vi));
    TEST_ASSERT_FALSE(nt_gfx_program_valid(o.prog));
    TEST_ASSERT_FALSE(nt_gfx_pipeline_valid(o.pip));
    nt_gfx_begin_frame(0, 0);
}

/* Stale and invalid handles name nothing a recorded command uses: their destroys keep their contracts. */
void test_frame_rule_ignores_stale_destroys_and_allows_the_frame_before_its_first_pass(void) {
    frame_rule_objects_t o = make_frame_rule_objects();
    nt_gfx_destroy_vertex_input(o.vi);
    nt_gfx_destroy_texture(o.tex);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    nt_gfx_destroy_vertex_input(o.vi);
    nt_gfx_destroy_texture((nt_texture_t){0});
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

/* A frame that starts lost records only its END_PASS (a backend no-op) but keeps the pass order and the rule. */
void test_frame_rule_holds_in_a_lost_frame(void) {
    frame_rule_objects_t o = make_frame_rule_objects();
    nt_gfx_end_frame();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_EQUAL_UINT32(0, g_nt_gfx_stream.used);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    TEST_ASSERT_EQUAL_UINT32(0, g_nt_gfx_stream.used);
    EXPECT_ASSERT(nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F}));
    EXPECT_ASSERT(nt_gfx_end_frame());
    nt_gfx_end_pass();
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx_stream.used);
    EXPECT_FRAME_RULE(nt_gfx_destroy_shader(o.fs));
    nt_gfx_end_frame();
}

/* The pass check precedes the lost-context return: a lost frame still rejects a bind outside a pass. */
void test_bind_outside_a_pass_asserts_on_a_lost_frame(void) {
    frame_rule_objects_t o = make_frame_rule_objects();
    nt_gfx_end_frame();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    EXPECT_ASSERT(nt_gfx_bind_pipeline(o.pip));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "bind_pipeline: must be called inside a pass"));
    nt_gfx_end_frame();
}

/* The desc checks precede the lost-context return: a lost frame still rejects a bad pass desc. */
void test_begin_pass_on_a_lost_context_still_checks_its_desc(void) {
    nt_gfx_end_frame();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    EXPECT_ASSERT(nt_gfx_begin_pass(NULL));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "desc != NULL"));
    EXPECT_ASSERT(nt_gfx_begin_pass(&(nt_pass_desc_t){.discard_color = true}));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "begin_pass: discarding the window color"));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    nt_gfx_end_frame();
}

/* An activation that a loss fails after making its vertex buffer frees it inside a drawn frame without asserting. */
void test_failed_mesh_activation_in_a_drawn_frame_frees_its_buffer(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_end_pass();
    const uint32_t accepted = g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY];
    nt_gfx_fake_lose_context_on_buffer_creates(2); /* at the index buffer */
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
    TEST_ASSERT_EQUAL_UINT32(accepted + 1U, g_nt_gfx.counters.accepted[NT_GFX_OP_DESTROY]);
}

/* Lifetime work before the first pass executes nothing the frame recorded so far: frame storage stays
 * unsent in every config, and the stream keeps its segment where GPU timing records one. */
void test_destroys_before_the_first_pass_leave_the_stream_pending(void) {
    frame_rule_objects_t o = make_frame_rule_objects();
    uint32_t offset = 0;
    memset(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, 16, 4, &offset), 7, 16);
    nt_gfx_begin_segment("frame");
    const uint32_t used = g_nt_gfx_stream.used;
#if NT_GFX_GPU_TIMING_ENABLED
    TEST_ASSERT_NOT_EQUAL_UINT32(0, used);
#endif
    const uint32_t updates = nt_gfx_fake_update_buffer_count();
    nt_gfx_destroy_shader(o.fs);
    nt_gfx_deactivate_mesh(o.mesh);
    TEST_ASSERT_EQUAL_UINT32(used, g_nt_gfx_stream.used);
    TEST_ASSERT_EQUAL_UINT32(updates, nt_gfx_fake_update_buffer_count());
    TEST_ASSERT_EQUAL_UINT32(0, g_nt_gfx.counters.frame_bytes[NT_GFX_FRAME_VERTEX]);
    nt_gfx_end_segment();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(updates + 1U, nt_gfx_fake_update_buffer_count());
    TEST_ASSERT_EQUAL_UINT32(16, nt_gfx_fake_last_update_buffer_size());
    nt_gfx_begin_frame(0, 0);
}

/* Pool exhaustion is a configuration error, not a recoverable activation failure. */
void test_activate_mesh_asserts_when_the_mesh_pool_is_full(void) {
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 1, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
    EXPECT_ASSERT(nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "mesh pool full"));
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
}
// #endregion

/* ---- Activator: mesh inconsistent sizes / 32-bit wrap ---- */

void test_activate_mesh_asserts_bad_stream_type(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader)))->type = 99;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_index_size_mismatch(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtMeshAssetHeader *)blob)->index_count = 4; /* 4 * 2 != index_data_size 6 */
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_index_count_with_type_none(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtMeshAssetHeader *)blob)->index_type = 0; /* index_count stays 3 */
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

/* Valid indexed mesh with two streams (f32x3 + f32x2); tests break one field */
static void fill_two_stream_mesh_blob(uint8_t *blob) {
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 2;
    hdr->index_type = 1;
    hdr->vertex_count = 1;
    hdr->index_count = 3;
    hdr->vertex_data_size = 20;
    hdr->index_data_size = 6;
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd[0] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_POSITION};
    sd[1] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 2, .location = NT_LOC_UV0};
}

#define MESH_BLOB2_BYTES (sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc)) + 20 + 6)

void test_activate_mesh_two_stream_blob_valid(void) {
    uint8_t blob[MESH_BLOB2_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_two_stream_mesh_blob(blob);
    uint32_t handle = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    nt_gfx_deactivate_mesh(handle);
}

void test_activate_mesh_asserts_normalized_float_stream(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader)))->normalized = 1;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_stream_location_out_of_range(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader)))->location = NT_GFX_MAX_VERTEX_ATTRS;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
    ((NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader)))->location = NT_GFX_MAX_VERTEX_ATTRS - 1;
    uint32_t handle = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    nt_gfx_deactivate_mesh(handle);
}

void test_activate_mesh_asserts_duplicate_stream_location(void) {
    uint8_t blob[MESH_BLOB2_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_two_stream_mesh_blob(blob);
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd[1].location = sd[0].location;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_misaligned_stream(void) {
    /* f32x3 + u8x3 = stride 15, not a multiple of the f32 type size (WebGL2 rule) */
    enum { BLOB_MIS = sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc)) + 15 };
    uint8_t blob[BLOB_MIS];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 2;
    hdr->index_type = 0;
    hdr->vertex_count = 1;
    hdr->vertex_data_size = 15;
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd[0] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = 0};
    sd[1] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 3, .normalized = 1, .location = 1};
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_misaligned_offset(void) {
    /* u8x2 + f32x1 + u8x2: f32 offset 2 misaligned, but stride 8 divides evenly by
     * every type size -- ONLY the offset branch can reject this blob */
    enum { BLOB_OFF = sizeof(NtMeshAssetHeader) + (3 * sizeof(NtStreamDesc)) + 8 };
    uint8_t blob[BLOB_OFF];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 3;
    hdr->index_type = 0;
    hdr->vertex_count = 1;
    hdr->vertex_data_size = 8;
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd[0] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 2, .normalized = 1, .location = 0};
    sd[1] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 1, .location = 1};
    sd[2] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 2, .normalized = 1, .location = 2};
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_size_mismatch(void) {
    /* vertex_data_size disagrees with vertex_count * stride */
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtMeshAssetHeader *)blob)->vertex_count = 2;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_32bit_size_wrap(void) {
    /* A 32-bit required-sum wraps to 46 <= blob size and would OOB-read. The blob is
     * arithmetically consistent (0x15555554 * 12 == 0xFFFFFFF0), so every product
     * cross-check passes and ONLY a 64-bit truncation check can catch it. */
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtMeshAssetHeader *)blob)->vertex_count = 0x15555554U;
    ((NtMeshAssetHeader *)blob)->vertex_data_size = 0xFFFFFFF0U;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

/* ---- Activator: shader valid blob ---- */

void test_activate_shader_valid_blob(void) {
    const char *source = "void main() {}\0";
    uint32_t code_size = (uint32_t)strlen(source) + 1;
    uint32_t blob_size = (uint32_t)sizeof(NtShaderCodeHeader) + code_size;
    uint8_t blob[sizeof(NtShaderCodeHeader) + 32];
    memset(blob, 0, sizeof(blob));

    NtShaderCodeHeader *hdr = (NtShaderCodeHeader *)blob;
    hdr->magic = NT_SHADER_CODE_MAGIC;
    hdr->version = NT_SHADER_CODE_VERSION;
    hdr->stage = NT_SHADER_STAGE_VERTEX;
    hdr->code_size = code_size;
    memcpy(blob + sizeof(NtShaderCodeHeader), source, code_size);

    uint32_t handle = nt_gfx_activate_shader(blob, blob_size);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    nt_gfx_deactivate_shader(handle);
}

void test_activate_shader_asserts_32bit_size_wrap(void) {
    uint8_t blob[sizeof(NtShaderCodeHeader) + 32];
    memset(blob, 0, sizeof(blob));
    NtShaderCodeHeader *hdr = (NtShaderCodeHeader *)blob;
    hdr->magic = NT_SHADER_CODE_MAGIC;
    hdr->version = NT_SHADER_CODE_VERSION;
    /* 32-bit sizeof(header) + code_size would wrap below blob size and OOB-read */
    hdr->code_size = 0xFFFFFFF8U;
    EXPECT_ASSERT((void)nt_gfx_activate_shader(blob, (uint32_t)sizeof(blob)));
}

void test_activate_shader_asserts_missing_nul(void) {
    uint8_t blob[sizeof(NtShaderCodeHeader) + 8];
    memset(blob, 0, sizeof(blob));
    NtShaderCodeHeader *hdr = (NtShaderCodeHeader *)blob;
    hdr->magic = NT_SHADER_CODE_MAGIC;
    hdr->version = NT_SHADER_CODE_VERSION;
    hdr->code_size = 4;
    /* deliberately no NUL inside code_size -- the assert under test must catch this */
    memcpy(blob + sizeof(NtShaderCodeHeader), "voidmain", 8); // NOLINT(bugprone-not-null-terminated-result)
    EXPECT_ASSERT((void)nt_gfx_activate_shader(blob, (uint32_t)sizeof(blob)));
}

/* ---- Deactivate mesh clears table ---- */

void test_deactivate_mesh_clears_table(void) {
    uint32_t streams_size = (uint32_t)sizeof(NtStreamDesc);
    uint32_t vdata_size = 12;
    uint32_t idata_size = 6;
    uint32_t blob_size = (uint32_t)sizeof(NtMeshAssetHeader) + streams_size + vdata_size + idata_size;
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 12 + 6];
    memset(blob, 0, sizeof(blob));

    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 1;
    hdr->index_type = 1;
    hdr->vertex_count = 1; /* 12 bytes of vertex data = 1 vertex at stride 12 */
    hdr->index_count = 3;
    hdr->vertex_data_size = vdata_size;
    hdr->index_data_size = idata_size;

    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd->type = NT_STREAM_FLOAT32;
    sd->count = 3;
    sd->location = NT_LOC_POSITION;

    uint32_t handle = nt_gfx_activate_mesh(blob, blob_size);
    TEST_ASSERT_NOT_NULL(nt_gfx_get_mesh_info((nt_mesh_t){.id = handle}));
    nt_gfx_deactivate_mesh(handle);
    TEST_ASSERT_NULL(nt_gfx_get_mesh_info((nt_mesh_t){.id = handle}));
}

/* ---- Mesh info fields ---- */

void test_mesh_info_fields(void) {
    uint32_t streams_size = (uint32_t)sizeof(NtStreamDesc);
    uint32_t vdata_size = 36; /* 3 vertices * 3 floats * 4 bytes */
    uint32_t idata_size = 6;  /* 3 uint16 indices */
    uint32_t blob_size = (uint32_t)sizeof(NtMeshAssetHeader) + streams_size + vdata_size + idata_size;
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 36 + 6];
    memset(blob, 0, sizeof(blob));

    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 1;
    hdr->index_type = 1;
    hdr->vertex_count = 3;
    hdr->index_count = 3;
    hdr->vertex_data_size = vdata_size;
    hdr->index_data_size = idata_size;

    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd->type = NT_STREAM_FLOAT32;
    sd->count = 3;
    sd->location = NT_LOC_POSITION;

    uint32_t handle = nt_gfx_activate_mesh(blob, blob_size);
    const nt_gfx_mesh_info_t *info = nt_gfx_get_mesh_info((nt_mesh_t){.id = handle});
    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT32(3, info->vertex_count);
    TEST_ASSERT_EQUAL_UINT32(3, info->index_count);
    TEST_ASSERT_EQUAL_UINT8(1, info->stream_count);
    TEST_ASSERT_EQUAL_UINT8(1, info->index_type);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, info->vbo.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, info->ibo.id);
    nt_gfx_deactivate_mesh(handle);
}

/* ---- Mesh wire decode (v3): SOA vertices, MESHOPT indices ---- */

void test_activate_mesh_soa_wire_decodes(void) {
    /* 2 streams (f32x3 + u8x4), 3 vertices (one triangle), no indices */
    enum { VD = 48 };
    uint8_t blob[sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc)) + VD];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 2;
    hdr->vertex_wire = NT_MESH_WIRE_VTX_SOA;
    hdr->vertex_count = 3;
    hdr->vertex_data_size = VD;
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd[0].type = NT_STREAM_FLOAT32;
    sd[0].count = 3;
    sd[0].location = 0;
    sd[1].type = NT_STREAM_UINT8;
    sd[1].count = 4;
    sd[1].normalized = 1;
    sd[1].location = 1;
    /* Distinct plane bytes: position plane p0..p23, then color plane c0..c7 */
    uint8_t *wire = blob + sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc));
    for (uint32_t i = 0; i < VD; i++) {
        wire[i] = (uint8_t)(0x10 + i);
    }
    uint32_t handle = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    /* The UPLOADED bytes must be the interleaved GPU form, not the planes:
     * v = plane0[v*12..] (36 B position plane) + plane1[v*4..] */
    uint8_t expected[VD];
    for (uint32_t v = 0; v < 3; v++) {
        memcpy(expected + ((size_t)v * 16), wire + ((size_t)v * 12), 12);
        memcpy(expected + ((size_t)v * 16) + 12, wire + 36 + ((size_t)v * 4), 4);
    }
    TEST_ASSERT_EQUAL_HEX32(nt_hash32(expected, VD).value, nt_gfx_fake_last_vertex_buffer_hash());
    nt_gfx_deactivate_mesh(handle);
}

/* meshopt v1 stream for the 2x5-grid triangle list (24 indices, 10 verts),
 * generated with the vendored codec -- keeps the positive path hermetic */
static const uint8_t k_meshopt_wire_24[] = {
    0xE1, 0xFE, 0x1E, 0x10, 0x0E, 0x10, 0x0E, 0x10, 0x0E, 0x0F, 0x0A, 0x00, //
    0x76, 0x87, 0x56, 0x67, 0x78, 0xA9, 0x86, 0x65, 0x89, 0x68, 0x98, 0x01, //
    0x69, 0x00, 0x00,
};

#define MESHOPT_BLOB_BYTES (sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 120 + sizeof(k_meshopt_wire_24))

static void fill_meshopt_mesh_blob(uint8_t *blob) {
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 1;
    hdr->index_type = 1;
    hdr->index_wire = NT_MESH_WIRE_IDX_MESHOPT;
    hdr->vertex_count = 10;
    hdr->index_count = 24;
    hdr->vertex_data_size = 120;
    hdr->index_data_size = (uint32_t)sizeof(k_meshopt_wire_24);
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd->type = NT_STREAM_FLOAT32;
    sd->count = 3;
    sd->location = 0;
    memcpy(blob + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 120, k_meshopt_wire_24, sizeof(k_meshopt_wire_24));
}

void test_activate_mesh_meshopt_wire_decodes(void) {
    uint8_t blob[MESHOPT_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_meshopt_mesh_blob(blob);
    uint32_t handle = nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, handle);
    const nt_gfx_mesh_info_t *info = nt_gfx_get_mesh_info((nt_mesh_t){.id = handle});
    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT32(24, info->index_count);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, info->ibo.id);
    /* The UPLOADED bytes must be the decoded canonical triangle list */
    static const uint16_t expected_idx[24] = {0, 1, 5, 5, 1, 6, 6, 1, 2, 6, 2, 7, 7, 2, 3, 7, 3, 8, 8, 3, 4, 8, 4, 9};
    TEST_ASSERT_EQUAL_HEX32(nt_hash32(expected_idx, sizeof(expected_idx)).value, nt_gfx_fake_last_index_buffer_hash());
    nt_gfx_deactivate_mesh(handle);
}

void test_activate_mesh_asserts_corrupt_meshopt_stream(void) {
    uint8_t blob[MESHOPT_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_meshopt_mesh_blob(blob);
    /* Garbage in place of the codec header byte: the decode fails and activation asserts. */
    blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + 120] = 0x00;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_bad_wire_tags(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    ((NtMeshAssetHeader *)blob)->vertex_wire = 2;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
    ((NtMeshAssetHeader *)blob)->vertex_wire = 0;
    ((NtMeshAssetHeader *)blob)->index_wire = 2;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_raw_non_triangle_count(void) {
    /* GL draws only GL_TRIANGLES -- the activator asserts against a partial
     * trailing triangle even in RAW form */
    uint8_t blob[MESH_BLOB_BYTES + 2];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->index_count = 4;
    hdr->index_data_size = 8;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_raw_non_triangle_vertex_count(void) {
    /* non-indexed: vertex_count is the draw count -- 4 vertices would lose one */
    enum { VD4 = 48 };
    uint8_t blob[sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + VD4];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->magic = NT_MESH_MAGIC;
    hdr->version = NT_MESH_VERSION;
    hdr->stream_count = 1;
    hdr->vertex_count = 4;
    hdr->vertex_data_size = VD4;
    NtStreamDesc *sd = (NtStreamDesc *)(blob + sizeof(NtMeshAssetHeader));
    sd->type = NT_STREAM_FLOAT32;
    sd->count = 3;
    sd->location = 0;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_meshopt_without_indices(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->index_wire = NT_MESH_WIRE_IDX_MESHOPT;
    hdr->index_type = 0;
    hdr->index_count = 0;
    hdr->index_data_size = 6; /* wire bytes present but no index_type */
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_meshopt_non_triangle_count(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->index_wire = NT_MESH_WIRE_IDX_MESHOPT;
    hdr->index_count = 4;
    hdr->index_data_size = 6;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_meshopt_wire_larger_than_decoded(void) {
    uint8_t blob[MESH_BLOB_BYTES + 2];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->index_wire = NT_MESH_WIRE_IDX_MESHOPT;
    hdr->index_data_size = 8; /* > decoded 3 * 2 */
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_meshopt_undersized_wire(void) {
    /* a tiny wire block claiming thousands of indices must be rejected BEFORE
     * the decoded-buffer allocation (codec minimum is 1 byte per triangle) */
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->index_wire = NT_MESH_WIRE_IDX_MESHOPT;
    hdr->index_count = 3000; /* decoded 6000 B, wire 6 B < 1 + 1000 + 16 */
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

void test_activate_mesh_asserts_meshopt_decoded_size_overflow(void) {
    uint8_t blob[MESH_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    fill_valid_mesh_blob(blob);
    NtMeshAssetHeader *hdr = (NtMeshAssetHeader *)blob;
    hdr->index_wire = NT_MESH_WIRE_IDX_MESHOPT;
    hdr->index_type = 2;
    /* decoded = 0xC0000000 * 4 > UINT32_MAX: a 32-bit size_t malloc would wrap */
    hdr->index_count = 0xC0000000U;
    hdr->index_data_size = 6;
    EXPECT_ASSERT((void)nt_gfx_activate_mesh(blob, (uint32_t)sizeof(blob)));
}

/* ---- Uniform buffer tests ---- */

void test_update_buffer_at_offset(void) {
    nt_buffer_t buf = nt_gfx_make_buffer(&(nt_buffer_desc_t){
        .type = NT_BUFFER_VERTEX,
        .usage = NT_USAGE_STREAM,
        .size = 256,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, buf.id);
    uint8_t data[128];
    memset(data, 0xCD, sizeof(data));
    /* offset + size == capacity: must pass the range assert */
    nt_gfx_update_buffer(buf, 128, data, 128);
    nt_gfx_destroy_buffer(buf);
}

void test_update_buffer_rejects_out_of_range(void) {
    nt_buffer_t buf = nt_gfx_make_buffer(&(nt_buffer_desc_t){
        .type = NT_BUFFER_VERTEX,
        .usage = NT_USAGE_STREAM,
        .size = 256,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, buf.id);
    uint8_t data[64];
    memset(data, 0xEF, sizeof(data));
    EXPECT_ASSERT(nt_gfx_update_buffer(buf, 257, data, 0));          /* offset past capacity */
    EXPECT_ASSERT(nt_gfx_update_buffer(buf, 224, data, 64));         /* offset + size past capacity */
    EXPECT_ASSERT(nt_gfx_update_buffer(buf, 0xFFFFFFFFU, data, 64)); /* overflow-prone pair */
    EXPECT_ASSERT(nt_gfx_update_buffer(buf, 0, NULL, 64));           /* NULL data, nonzero size */
    nt_gfx_destroy_buffer(buf);
}

void test_update_buffer_rejects_immutable(void) {
    uint8_t initial[64] = {0};
    nt_buffer_t buf = nt_gfx_make_buffer(&(nt_buffer_desc_t){
        .type = NT_BUFFER_VERTEX,
        .usage = NT_USAGE_IMMUTABLE,
        .size = 64,
        .data = initial,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, buf.id);
    EXPECT_ASSERT(nt_gfx_update_buffer(buf, 0, initial, 64));
    nt_gfx_destroy_buffer(buf);
}

/* ---- RGBA16F texture creation ---- */

void test_gfx_make_texture_rgba16f(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RGBA16F,
        .data = s_test_half_4x4,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
    nt_gfx_destroy_texture(tex);
}

void test_gfx_rgba32f_filters_require_capability(void) {
    nt_texture_desc_t desc = {.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA32F};
    g_nt_gfx.gpu_caps.has_float_texture_linear = false;
    nt_texture_t nearest = nt_gfx_make_texture(&desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(nearest));
    nt_gfx_destroy_texture(nearest);

    desc.min_filter = NT_FILTER_NEAREST_MIPMAP_NEAREST;
    nearest = nt_gfx_make_texture(&desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(nearest));
    TEST_ASSERT_EQUAL_INT(NT_FILTER_NEAREST_MIPMAP_NEAREST, nt_gfx_fake_last_texture_desc().min_filter);
    nt_gfx_destroy_texture(nearest);

    desc.min_filter = NT_FILTER_LINEAR;
    EXPECT_ASSERT(nt_gfx_make_texture(&desc));
    desc.min_filter = NT_FILTER_NEAREST;
    desc.mag_filter = NT_FILTER_LINEAR;
    EXPECT_ASSERT(nt_gfx_make_texture(&desc));

    /* Half-float filtering is core even without either float extension. */
    g_nt_gfx.gpu_caps.has_float_render_target = false;
    desc.format = NT_TEXTURE_FORMAT_RGBA16F;
    desc.min_filter = NT_FILTER_LINEAR;
    nt_texture_t half = nt_gfx_make_texture(&desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(half));
    nt_gfx_destroy_texture(half);

    g_nt_gfx.gpu_caps.has_float_texture_linear = true;
    desc.format = NT_TEXTURE_FORMAT_RGBA32F;
    nt_texture_t linear = nt_gfx_make_texture(&desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(linear));
    nt_gfx_destroy_texture(linear);
}

void test_gfx_rgba16f_mipmap_generation_requires_render_capability(void) {
    const nt_texture_desc_t desc = {.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA16F, .data = s_test_half_4x4, .gen_mipmaps = true, .min_filter = NT_FILTER_LINEAR_MIPMAP_LINEAR};
    g_nt_gfx.gpu_caps.has_float_texture_linear = false;
    g_nt_gfx.gpu_caps.has_float_render_target = false;
    EXPECT_ASSERT(nt_gfx_make_texture(&desc));
    g_nt_gfx.gpu_caps.has_float_render_target = true;
    nt_texture_t texture = nt_gfx_make_texture(&desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(texture));
    TEST_ASSERT_TRUE(nt_gfx_fake_last_texture_desc().gen_mipmaps);
    nt_gfx_destroy_texture(texture);
}

void test_gfx_rgba32f_mipmap_generation_requires_both_capabilities(void) {
    const float pixels[2 * 2 * 4] = {0};
    const nt_texture_desc_t desc = {.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA32F, .data = pixels, .gen_mipmaps = true};
    g_nt_gfx.gpu_caps.has_float_texture_linear = false;
    g_nt_gfx.gpu_caps.has_float_render_target = true;
    EXPECT_ASSERT(nt_gfx_make_texture(&desc));
    g_nt_gfx.gpu_caps.has_float_texture_linear = true;
    g_nt_gfx.gpu_caps.has_float_render_target = false;
    EXPECT_ASSERT(nt_gfx_make_texture(&desc));
    g_nt_gfx.gpu_caps.has_float_render_target = true;
    nt_texture_t texture = nt_gfx_make_texture(&desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(texture));
    nt_gfx_destroy_texture(texture);
}

void test_gfx_rgba32f_sampler_overrides_require_capability(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    /* A 1x1 chain isolates filtering support from mip completeness. */
    nt_texture_t texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA32F});
    begin_texture_binding_test_pass(program);
    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = texture};
    const nt_sampler_desc_t filtered[] = {
        {.min_filter = NT_FILTER_LINEAR}, {.min_filter = NT_FILTER_LINEAR_MIPMAP_NEAREST}, {.min_filter = NT_FILTER_NEAREST_MIPMAP_LINEAR}, {.min_filter = NT_FILTER_LINEAR_MIPMAP_LINEAR},
        {.mag_filter = NT_FILTER_LINEAR},
    };
    const uint32_t filtered_count = sizeof(filtered) / sizeof(filtered[0]);
    for (uint32_t i = 0; i < filtered_count; i++) {
        binding.sampler = nt_gfx_make_sampler(&filtered[i]);
        g_nt_gfx.gpu_caps.has_float_texture_linear = false;
        EXPECT_ASSERT(nt_gfx_apply_texture_bindings(&binding, 1));
        TEST_ASSERT_FALSE(nt_gfx_test_texture_set_applied());

        g_nt_gfx.gpu_caps.has_float_texture_linear = true;
        apply_texture_set(&binding, 1);
    }
    g_nt_gfx.gpu_caps.has_float_texture_linear = false;
    binding.sampler = NT_SAMPLER_DEFAULT;
    apply_texture_set(&binding, 1);
    binding.sampler = nt_gfx_make_sampler(&(nt_sampler_desc_t){.min_filter = NT_FILTER_NEAREST_MIPMAP_NEAREST});
    apply_texture_set(&binding, 1);
    end_texture_binding_test_pass();
    /* One bind per accepted apply; the rejected ones reached nothing. */
    TEST_ASSERT_EQUAL_UINT32(filtered_count + 2U, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(filtered_count + 2U, nt_gfx_fake_bind_sampler_count());
}

/* ---- RG16UI texture creation ---- */

void test_gfx_make_texture_rg16ui(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RG16UI,
        .data = s_test_rg16ui_4x4,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
    nt_gfx_destroy_texture(tex);
}

/* ---- RG16UI: assert fires on non-NEAREST filter ---- */

void test_gfx_make_texture_rg16ui_rejects_linear(void) {
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RG16UI,
        .min_filter = NT_FILTER_LINEAR,
        .data = s_test_rg16ui_4x4,
    }));
}

/* ---- RG16UI: assert fires on gen_mipmaps ---- */

void test_gfx_make_texture_rg16ui_rejects_mipmaps(void) {
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_RG16UI,
        .gen_mipmaps = true,
        .data = s_test_rg16ui_4x4,
    }));
}

/* WebGL2 cannot render to SRGB8, so glGenerateMipmap would fail; SRGB8_ALPHA8 can. */
void test_gfx_make_texture_srgb8_rejects_mipmaps(void) {
    uint32_t creates = nt_gfx_fake_texture_create_count();
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_SRGB8, .gen_mipmaps = true, .data = s_test_pixels_4x4}));
    TEST_ASSERT_EQUAL_UINT32(creates, nt_gfx_fake_texture_create_count());
}

void test_gfx_make_depth_texture_uses_explicit_format(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_DEPTH16,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .wrap_u = NT_WRAP_REPEAT,
        .wrap_v = NT_WRAP_MIRRORED_REPEAT,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);
    nt_gfx_destroy_texture(tex);
}

void test_gfx_make_depth_texture_rejects_linear_without_compare_mode(void) {
    EXPECT_ASSERT(nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_DEPTH24,
        .min_filter = NT_FILTER_LINEAR,
        .mag_filter = NT_FILTER_NEAREST,
    }));
}

void test_gfx_update_depth_texture_rejected(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .format = NT_TEXTURE_FORMAT_DEPTH24,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
    });
    uint32_t depth = 0;

    EXPECT_ASSERT(nt_gfx_update_texture(tex, (nt_texture_rect_t){.w = 1, .h = 1}, &depth));
    nt_gfx_destroy_texture(tex);
}

/* ---- GPU caps: max_texture_size accessible ---- */

void test_gfx_gpu_caps_max_texture_size(void) {
    const nt_gfx_gpu_caps_t *caps = nt_gfx_gpu_caps();
    TEST_ASSERT_NOT_NULL(caps);
    TEST_ASSERT_EQUAL_UINT32(4096, caps->max_texture_size);
}

/* ---- update_texture: invalid handle ---- */

void test_gfx_update_texture_invalid_handle(void) {
    nt_texture_t tex = {0};
    uint8_t data[16] = {0};
    nt_gfx_update_texture(tex, (nt_texture_rect_t){.w = 1, .h = 1}, data); /* should log error, not crash */
}

/* Pipelines are baked objects: loss frees their slots outright (the vertex-
 * input rule), the handle goes stale, the bind is the ordinary invalid path,
 * and every slot is allocatable again. */
void test_gfx_pipeline_slots_freed_by_context_loss(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(prog, 0, 0);
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* latches the loss, frees pipeline slots */
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* recovery completes */

    TEST_ASSERT_FALSE(nt_gfx_pipeline_valid(pip));
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pip); /* stale: ordinary invalid path, no trap */
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);

    /* The loss freed the program too; a new pair links before new pipelines. */
    nt_program_t fresh = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_pipeline_t pips[4];
    for (uint32_t i = 0; i < 4; i++) {
        pips[i] = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = fresh, .depth_test = (i & 1U) != 0, .cull_mode = (uint8_t)(i >> 1U)});
        TEST_ASSERT_NOT_EQUAL_UINT32(0, pips[i].id);
    }
}

/* Render-target attachments are rejected earlier, so an update reaching a husk
 * is always a primary texture the owner never recreated. */
void test_gfx_update_texture_on_husk_asserts(void) {
    nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = 4,
        .height = 4,
        .data = s_test_pixels_4x4,
        .format = NT_TEXTURE_FORMAT_RGBA8,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, tex.id);

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_test_texture_backend_id(tex));

    EXPECT_ASSERT(nt_gfx_update_texture(tex, (nt_texture_rect_t){.w = 4, .h = 4}, s_test_pixels_4x4));
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_update_texture_count());
}

/* A husk write is the same owner bug as a husk bind, so it traps the same way. */
void test_gfx_update_buffer_on_husk_asserts(void) {
    nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){
        .type = NT_BUFFER_VERTEX,
        .usage = NT_USAGE_DYNAMIC,
        .size = 256,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, vbo.id);

    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);

    const uint8_t data[64] = {0};
    EXPECT_ASSERT(nt_gfx_update_buffer(vbo, 0, data, sizeof(data)));
}

/* ---- Per-frame draw call counter ---- */

/* The restore runs before the iteration builds anything, so what it rebuilds draws in the same iteration. */
void test_gfx_restored_iteration_draws_what_it_rebuilds(void) {
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);

    nt_program_t program = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_pipeline_t rebuilt = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(rebuilt);
    bind_test_vertex_input();
    nt_gfx_draw(0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    nt_gfx_end_pass();
}

void test_gfx_failed_bind_drops_the_previous_pipeline(void) {
    /* A rejected bind must not leave the previous pipeline live: draw only gates
     * on bound_pipeline, so the new pipeline's vertices would go through it. */
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "f"});
    nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
    nt_test_gfx_link_wait(prog, 0, 0);
    nt_pipeline_desc_t desc = {
        .program = prog,
    };
    nt_pipeline_t live = nt_gfx_make_pipeline(&desc);
    nt_shader_t doomed_fs = make_test_fs();
    nt_program_t doomed = nt_gfx_make_program(vs, doomed_fs, NULL);
    nt_pipeline_t dead = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = doomed});
    nt_gfx_destroy_shader(doomed_fs); /* takes the program and its pipeline: its handle keeps the id, the generation goes stale */

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});

    nt_gfx_bind_pipeline(live);
    bind_test_vertex_input();
    nt_gfx_draw(0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));

    nt_gfx_bind_pipeline(dead); /* rejected: stale handle */
    EXPECT_ASSERT(nt_gfx_draw(0, 0));
    EXPECT_ASSERT(nt_gfx_draw_indexed(0, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));

    nt_gfx_end_pass();
    nt_gfx_end_frame();

    TEST_ASSERT_TRUE(nt_gfx_pipeline_valid(live));
    nt_gfx_destroy_shader(vs);
    nt_gfx_destroy_shader(fs);
}

void test_gfx_frame_draw_calls(void) {
    /* Separate draw-call counter for nt_debug_overlay consumption.
     * Verifies counter starts at 0, increments by 1 per draw API, resets on begin_frame. */

    /* Minimal pipeline so draws have something bound (test backend accepts any handle). */
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "v"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "f"});
    nt_program_t prog = nt_gfx_make_program(vs, fs, NULL);
    nt_test_gfx_link_wait(prog, 0, 0);
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){
        .program = prog,
    });
    TEST_ASSERT_NOT_EQUAL_UINT32(0, pip.id);

    /* setUp opened a fresh frame, so the counter starts at 0. */
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_draw_calls(&g_nt_gfx.counters));

    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_draw_calls(&g_nt_gfx.counters));

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pip);
    bind_test_vertex_input();

    /* Fire each of the 4 entry points exactly once. */
    nt_gfx_draw(0, 0);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    nt_gfx_draw_indexed(0, 0, 0);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_draw_calls(&g_nt_gfx.counters));
    nt_gfx_draw_instanced(0, 0, 0);
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_draw_calls(&g_nt_gfx.counters));
    nt_gfx_draw_indexed_instanced(0, 0, 0, 0);
    TEST_ASSERT_EQUAL_UINT32(4, nt_gfx_draw_calls(&g_nt_gfx.counters));

    nt_gfx_end_pass();

    /* Counters persist across passes; only the next frame resets them. */
    TEST_ASSERT_EQUAL_UINT32(4, nt_gfx_draw_calls(&g_nt_gfx.counters));
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_draw_calls(&g_nt_gfx.counters));
    TEST_ASSERT_EQUAL_UINT32(4, nt_gfx_draw_calls(&g_nt_gfx.last_frame));

    nt_gfx_destroy_shader(vs);
    nt_gfx_destroy_shader(fs);
}

/* Bound state is pass-scoped: a bind with no pass open has no draw to reach, so it
 * traps instead of silently landing on the next pass. */
void test_gfx_binds_outside_a_pass_trap(void) {
    static const float verts[9] = {0};
    const float vec[4] = {1.0F, 2.0F, 3.0F, 4.0F};
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});
    nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = verts, .size = sizeof(verts)});
    nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){
        .layout = {.attr_count = 1, .stride = 12, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3}}},
        .vertex_buffer = vbo,
    });

    EXPECT_ASSERT(nt_gfx_bind_pipeline(pip));
    EXPECT_ASSERT(nt_gfx_bind_vertex_input(vi));
    EXPECT_ASSERT(nt_gfx_bind_vertex_input_instanced(vi, NT_INSTANCE_LAYOUT_INVALID, vbo, 0));
    EXPECT_ASSERT(nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, vec, sizeof(vec)));
}

/* The pass clear touches draw state, so begin_pass discards the bound pipeline
 * and vertex input rather than letting the next pass inherit them. */
void test_gfx_begin_pass_discards_bound_state(void) {
    nt_program_t prog = nt_gfx_make_program(make_test_vs(), make_test_fs(), NULL);
    nt_test_gfx_link_wait(prog, 0, 0);
    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pip);
    bind_test_vertex_input();
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_test_bound_pipeline());
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_gfx_test_bound_vertex_input());
    nt_gfx_end_pass();

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_test_bound_pipeline());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_test_bound_vertex_input());
    nt_gfx_end_pass();
}

/* Slots are recycled, so only the full handle tells a rebound pipeline apart
 * from the destroyed one that occupied its slot. */
void test_gfx_bound_pipeline_holds_the_generation(void) {
    nt_shader_t vs = make_test_vs();
    nt_shader_t fs = make_test_fs();
    nt_program_t old_prog = nt_gfx_make_program(vs, fs, NULL);
    nt_pipeline_t old_pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = old_prog});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, old_pip.id);
    nt_gfx_destroy_shader(fs);
    nt_program_t prog = nt_gfx_make_program(vs, make_test_fs(), NULL);
    nt_test_gfx_link_wait(prog, 0, 0);

    nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = prog});
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(old_pip.id), nt_pool_slot_index(pip.id));
    TEST_ASSERT_NOT_EQUAL_UINT32(old_pip.id, pip.id);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pip);
    TEST_ASSERT_EQUAL_UINT32(pip.id, nt_gfx_test_bound_pipeline());
    nt_gfx_end_pass();
}

static const uint8_t s_block_a[48] = {1, 2, 3};
static const uint8_t s_block_b[48] = {4, 5, 6};

/* Each block is copied into the uniform frame stream at the next aligned offset and binds that range. */
void test_bind_uniform_block_copies_and_binds_its_range(void) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_uniform_block(1, s_block_a, sizeof(s_block_a));
    nt_gfx_bind_uniform_block(7, s_block_b, sizeof(s_block_b));
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_ubo_bind_count());
    nt_gfx_fake_ubo_bind_t a = nt_gfx_fake_ubo_bind_at(0);
    nt_gfx_fake_ubo_bind_t b = nt_gfx_fake_ubo_bind_at(1);
    TEST_ASSERT_EQUAL_UINT32(1, a.slot);
    TEST_ASSERT_EQUAL_UINT32(0, a.offset);
    TEST_ASSERT_EQUAL_UINT32(sizeof(s_block_a), a.size);
    TEST_ASSERT_EQUAL_UINT32(a.buffer_backend, b.buffer_backend);
    TEST_ASSERT_EQUAL_UINT32(7, b.slot);
    TEST_ASSERT_EQUAL_UINT32(256, b.offset);
    TEST_ASSERT_EQUAL_UINT32(sizeof(s_block_b), b.size);
    const uint8_t *staging = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].staging;
    TEST_ASSERT_EQUAL_MEMORY(s_block_a, staging + a.offset, sizeof(s_block_a));
    TEST_ASSERT_EQUAL_MEMORY(s_block_b, staging + b.offset, sizeof(s_block_b));
    const uint32_t used = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used;
    EXPECT_ASSERT(nt_gfx_bind_uniform_block(0, s_block_a, sizeof(s_block_a))); /* outside a pass */
    TEST_ASSERT_EQUAL_UINT32(used, g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used);
    nt_gfx_begin_frame(0, 0);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    EXPECT_ASSERT(nt_gfx_bind_uniform_block(0, NULL, sizeof(s_block_a)));
    EXPECT_ASSERT(nt_gfx_bind_uniform_block(0, s_block_a, 0));
    nt_gfx_end_pass();
}

/* The alignment is a device cap, re-read at init and at context restore; it need not be a power of two. */
void test_bind_uniform_block_follows_probed_alignment(void) {
    const uint32_t alignments[] = {16, 48, 512};
    for (uint32_t i = 0; i < sizeof(alignments) / sizeof(alignments[0]); i++) {
        nt_gfx_end_frame();
        nt_gfx_shutdown();
        nt_gfx_fake_reset();
        nt_gfx_fake_set_uniform_buffer_offset_alignment(alignments[i]);
        nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16));
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_EQUAL_UINT32(alignments[i], g_nt_gfx.gpu_caps.uniform_buffer_offset_alignment);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
        nt_gfx_bind_uniform_block(0, s_block_a, 32);
        nt_gfx_bind_uniform_block(0, s_block_b, 32);
        nt_gfx_end_pass();
        nt_gfx_end_frame();
        TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_ubo_bind_count());
        TEST_ASSERT_EQUAL_UINT32((32U + alignments[i] - 1U) / alignments[i] * alignments[i], nt_gfx_fake_ubo_bind_at(1).offset);
        nt_gfx_begin_frame(0, 0);
    }
    nt_gfx_fake_set_uniform_buffer_offset_alignment(64);
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    TEST_ASSERT_EQUAL_UINT32(64, g_nt_gfx.gpu_caps.uniform_buffer_offset_alignment);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_uniform_block(0, s_block_a, 32);
    nt_gfx_bind_uniform_block(0, s_block_b, 32);
    nt_gfx_end_pass();
    TEST_ASSERT_EQUAL_UINT32(64U + 32U, g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used);
}

// #region deferred draw-phase stream
static nt_program_t s_stream_program;

/* Before the test's first pass and baselines: linking advances frames. */
static void link_stream_test_program(void) { s_stream_program = make_sampler_program(NULL, 0); }

static nt_pipeline_t begin_stream_test_pass(void) {
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_stream_program});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    bind_test_vertex_input();
    return pipeline;
}

void test_stream_executes_draws_in_call_order_at_end_frame(void) {
    link_stream_test_program();
    nt_gfx_fake_draw_trace_reset(true);
    nt_pipeline_t first = begin_stream_test_pass();
    const uint32_t before_draw = g_nt_gfx_stream.used;
    nt_gfx_draw_indexed(0, 3, 3);
    TEST_ASSERT_EQUAL_UINT32(before_draw + 5, g_nt_gfx_stream.used); /* the draw itself is pending */
    nt_gfx_end_pass();
    nt_pipeline_t second = begin_stream_test_pass();
    nt_gfx_draw_indexed(1, 3, 3);
    nt_gfx_end_pass();
    const uint32_t recorded_bytes = g_nt_gfx_stream.used * 4U;

    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(0, g_nt_gfx_stream.used);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(first.id, nt_gfx_fake_draw_trace_at(0).pipeline.id);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_at(0).first_index);
    TEST_ASSERT_EQUAL_UINT8(NT_INDEX_UINT16, nt_gfx_fake_draw_trace_at(0).index_type);
    TEST_ASSERT_EQUAL_UINT32(second.id, nt_gfx_fake_draw_trace_at(1).pipeline.id);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_draw_trace_at(1).first_index);
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_EQUAL_UINT32(recorded_bytes, g_nt_gfx.last_frame.stream_bytes);
}

/* Fake getters see draw-phase calls only after end_frame executes them; the stream shows that a call was recorded. */
#define EXPECT_RECORDED(call)                                                                                                                                                                          \
    do {                                                                                                                                                                                               \
        const uint32_t before = g_nt_gfx_stream.used;                                                                                                                                                  \
        call;                                                                                                                                                                                          \
        TEST_ASSERT_TRUE_MESSAGE(g_nt_gfx_stream.used > before, #call);                                                                                                                                \
    } while (0)

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one stream check per recorded call
void test_stream_records_every_draw_phase_call(void) {
    link_stream_test_program();
    const float v[4] = {0};
    EXPECT_RECORDED(begin_stream_test_pass());
    EXPECT_RECORDED(nt_gfx_clear(&(nt_clear_desc_t){.color = true}));
    EXPECT_RECORDED(nt_gfx_set_scissor(0, 0, 4, 4));
    EXPECT_RECORDED(nt_gfx_set_viewport(0, 0, 4, 4));
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(0, v, sizeof(v)));
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(NT_GFX_SLOT_MATERIAL, v, sizeof(v)));
    EXPECT_RECORDED(nt_gfx_draw(0, 3));
    EXPECT_RECORDED(nt_gfx_draw_instanced(0, 3, 2));
    EXPECT_RECORDED(nt_gfx_draw_indexed(0, 3, 3));
    EXPECT_RECORDED(nt_gfx_draw_indexed_instanced(0, 3, 3, 2));
    EXPECT_RECORDED(nt_gfx_end_pass());
#if NT_GFX_GPU_TIMING_ENABLED
    EXPECT_RECORDED(nt_gfx_begin_segment("stream-test"));
    EXPECT_RECORDED(nt_gfx_end_segment());
#endif
}

#define EXPECT_NOT_RECORDED(call)                                                                                                                                                                      \
    do {                                                                                                                                                                                               \
        const uint32_t before = g_nt_gfx_stream.used;                                                                                                                                                  \
        call;                                                                                                                                                                                          \
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(before, g_nt_gfx_stream.used, #call);                                                                                                                         \
    } while (0)

/* An equal bind ends CACHE: nothing recorded, not counted as accepted. */
void test_equal_binds_record_nothing(void) {
    link_stream_test_program();
    nt_pipeline_t pipeline = begin_stream_test_pass();
    EXPECT_NOT_RECORDED(nt_gfx_bind_pipeline(pipeline));
    EXPECT_RECORDED(nt_gfx_set_viewport(0, 0, 4, 4));
    EXPECT_NOT_RECORDED(nt_gfx_set_viewport(0, 0, 4, 4));
    EXPECT_RECORDED(nt_gfx_set_scissor(1, 2, 3, 4));
    EXPECT_NOT_RECORDED(nt_gfx_set_scissor(1, 2, 3, 4));
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.counters.accepted[NT_GFX_OP_PIPELINE]);
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.counters.accepted[NT_GFX_OP_VIEWPORT]);
    nt_gfx_end_pass();
}

/* Bytes equal to the slot's binding in this pass end CACHE without a copy; other bytes or another
 * slot copy again. */
void test_uniform_block_dedups_equal_bytes_within_a_pass(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_a, sizeof(s_block_a)));
    const uint32_t used = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used;
    EXPECT_NOT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_a, sizeof(s_block_a)));
    TEST_ASSERT_EQUAL_UINT32(used, g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used);
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(4, s_block_a, sizeof(s_block_a)));
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_a, 32)); /* a shorter range is another binding */
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_b, 32));
    nt_gfx_end_pass();
}

/* A new pass binds the frame's staged copy of equal bytes again without copying; a slot keeps one
 * staged block, so other bytes copy. */
void test_uniform_block_rebinds_the_frame_copy_in_a_new_pass(void) {
    link_stream_test_program();
    const nt_pipeline_t pipeline = begin_stream_test_pass();
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_b, 32));
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    const uint32_t staged = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used;
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_b, 32)); /* every pass binds its blocks */
    TEST_ASSERT_EQUAL_UINT32(staged, g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used);
    EXPECT_NOT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_b, 32));
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_a, 32));
    TEST_ASSERT_TRUE(g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used > staged);
    nt_gfx_end_pass();
}

/* Dedup compares the whole of the slot's last binding: returning to earlier bytes or changing only
 * the last byte binds again. */
void test_uniform_block_dedup_compares_the_whole_last_binding(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_a, sizeof(s_block_a)));
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_b, sizeof(s_block_b)));
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_a, sizeof(s_block_a)));
    uint8_t last_changed[sizeof(s_block_a)];
    memcpy(last_changed, s_block_a, sizeof(last_changed));
    last_changed[sizeof(last_changed) - 1U] ^= 1U;
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, last_changed, sizeof(last_changed)));
    EXPECT_NOT_RECORDED(nt_gfx_bind_uniform_block(3, last_changed, sizeof(last_changed)));
    nt_gfx_end_pass();
}

/* The next frame starts the stream at offset 0 again and uploads its own bytes to that range. */
void test_uniform_block_uploads_the_frame_bytes_to_its_range(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    nt_gfx_bind_uniform_block(3, s_block_a, sizeof(s_block_a));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    begin_stream_test_pass();
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_b, sizeof(s_block_b))); /* offset 0 again */
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.counters.accepted[NT_GFX_OP_UBO]);
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_last_update_buffer_offset());
    TEST_ASSERT_EQUAL_UINT32(sizeof(s_block_b), nt_gfx_fake_last_update_buffer_size());
    TEST_ASSERT_EQUAL_MEMORY(s_block_b, nt_gfx_fake_last_update_buffer_data(), sizeof(s_block_b));
    nt_gfx_begin_frame(0, 0);
}

/* begin_frame forgets the staged blocks: equal bytes in the next frame copy and upload again. */
void test_uniform_block_copies_equal_bytes_again_in_a_new_frame(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    nt_gfx_bind_uniform_block(3, s_block_a, sizeof(s_block_a));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    begin_stream_test_pass();
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(3, s_block_a, sizeof(s_block_a)));
    TEST_ASSERT_EQUAL_UINT32(sizeof(s_block_a), g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].used);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_MEMORY(s_block_a, nt_gfx_fake_last_update_buffer_data(), sizeof(s_block_a));
    nt_gfx_begin_frame(0, 0);
}

/* A new program is checked again before its first draw, even with the blocks unchanged. */
void test_draw_checks_the_blocks_again_after_a_program_change(void) {
    link_stream_test_program();
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 32);
    const nt_program_t reads_material = make_sampler_program(NULL, 0);
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 0);
    const nt_pipeline_t second = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = reads_material});
    begin_stream_test_pass();
    nt_gfx_draw(0, 3);
    nt_gfx_bind_pipeline(second);
    EXPECT_ASSERT(nt_gfx_draw(3, 3));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "uniform block the program uses"));
    nt_gfx_end_pass();
}

/* A block size outside the std140 grain cannot match a C struct of 16-byte members. */
void test_uniform_block_size_is_a_multiple_of_16(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    EXPECT_ASSERT(nt_gfx_bind_uniform_block(3, s_block_a, 20));
    nt_gfx_end_pass();
}

/* An unbind records no backend call; an unbound slot ends CACHE. */
void test_uniform_block_unbinds_logically(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(NT_GFX_SLOT_MATERIAL, s_block_a, 32));
    EXPECT_NOT_RECORDED(nt_gfx_unbind_uniform_block(NT_GFX_SLOT_MATERIAL));
    TEST_ASSERT_EQUAL_UINT32(2, g_nt_gfx.counters.accepted[NT_GFX_OP_UBO]);
    EXPECT_NOT_RECORDED(nt_gfx_unbind_uniform_block(NT_GFX_SLOT_MATERIAL));
    TEST_ASSERT_EQUAL_UINT32(2, g_nt_gfx.counters.accepted[NT_GFX_OP_UBO]);
    EXPECT_ASSERT(nt_gfx_unbind_uniform_block(NT_GFX_MAX_UNIFORM_BUFFER_SLOTS));
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_SLOT_MATERIAL, nt_gfx_fake_ubo_bind_at(0).slot);
    nt_gfx_begin_frame(0, 0);
}

/* The first draw after a change checks every block its program uses, before it may merge. */
void test_draw_asserts_an_unbound_or_short_block(void) {
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 32);
    link_stream_test_program();
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 0);
    const nt_pipeline_t pipeline = begin_stream_test_pass();
    EXPECT_ASSERT(nt_gfx_draw(0, 3));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "uniform block the program uses"));
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_MATERIAL, s_block_a, 16);
    EXPECT_ASSERT(nt_gfx_draw(0, 3));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "uniform block the program uses"));
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_MATERIAL, s_block_a, 32);
    nt_gfx_draw(0, 3);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    /* A material without params unbinds the slot: the next draw, which would merge, asserts first. */
    nt_gfx_unbind_uniform_block(NT_GFX_SLOT_MATERIAL);
    EXPECT_ASSERT(nt_gfx_draw(3, 3));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "uniform block the program uses"));
    /* Rebinding the staged bytes passes the check again. */
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_MATERIAL, s_block_a, 32);
    nt_gfx_draw(3, 3);
    const nt_vertex_input_t vi = {nt_gfx_test_bound_vertex_input()};
    nt_gfx_end_pass();
    /* A new pass starts with no blocks. */
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(vi);
    EXPECT_ASSERT(nt_gfx_draw_indexed(0, 3, 3));
    nt_gfx_end_pass();
}

/* Pipeline, vertex input, viewport and the scissor rect are pass state: the next pass records them again. */
void test_bind_mirrors_follow_their_contract_scope(void) {
    link_stream_test_program();
    nt_pipeline_t pipeline = begin_stream_test_pass();
    nt_gfx_set_viewport(0, 0, 4, 4);
    nt_gfx_set_scissor(1, 2, 3, 4);
    const nt_vertex_input_t vi = {nt_gfx_test_bound_vertex_input()};
    nt_gfx_end_pass();

    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    EXPECT_RECORDED(nt_gfx_bind_pipeline(pipeline));
    EXPECT_RECORDED(nt_gfx_bind_vertex_input(vi));
    EXPECT_RECORDED(nt_gfx_set_viewport(0, 0, 4, 4));
    EXPECT_RECORDED(nt_gfx_set_scissor(1, 2, 3, 4));
    nt_gfx_end_pass();
    /* The mirror does not bypass the pass check. */
    EXPECT_ASSERT(nt_gfx_bind_pipeline(pipeline));
}

void test_context_loss_clears_carried_over_bind_mirrors(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_end_pass();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_FALSE(g_nt_gfx.context_lost);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    EXPECT_RECORDED(nt_gfx_set_scissor(1, 2, 3, 4));
    nt_gfx_end_pass();
}

/* A restore replaces the uniform frame buffer; blocks bind to the new one up to the slot limit. */
void test_restored_uniform_blocks_bind_again(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    nt_gfx_bind_uniform_block(0, s_block_a, sizeof(s_block_a));
    nt_gfx_bind_uniform_block(NT_GFX_MAX_UNIFORM_BUFFER_SLOTS - 1, s_block_a, sizeof(s_block_a));
    nt_gfx_end_pass();
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(0, s_block_a, sizeof(s_block_a)));
    EXPECT_RECORDED(nt_gfx_bind_uniform_block(NT_GFX_MAX_UNIFORM_BUFFER_SLOTS - 1, s_block_a, sizeof(s_block_a)));
    EXPECT_ASSERT(nt_gfx_bind_uniform_block(NT_GFX_MAX_UNIFORM_BUFFER_SLOTS, s_block_a, sizeof(s_block_a)));
    nt_gfx_end_pass();
}

/* A texture set records only the units whose texture or sampler changed in the pass. */
void test_texture_set_records_only_changed_units(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_a", "u_b"}, 2);
    nt_texture_t a = make_binding_test_texture(1);
    nt_texture_t b = make_binding_test_texture(2);
    nt_texture_t c = make_binding_test_texture(3);
    begin_texture_binding_test_pass(program);
    nt_gfx_texture_binding_t set[] = {
        {.name = nt_hash32_str("u_a"), .texture = a, .sampler = NT_SAMPLER_DEFAULT},
        {.name = nt_hash32_str("u_b"), .texture = b, .sampler = NT_SAMPLER_DEFAULT},
    };
    apply_texture_set(set, 2);
    EXPECT_NOT_RECORDED(apply_texture_set(set, 2));
    set[1].texture = c;
    apply_texture_set(set, 2);
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_bound_texture_count());

    nt_gfx_begin_frame(0, 0);
    begin_texture_binding_test_pass(program);
    apply_texture_set(set, 2); /* begin_pass discards the units */
    end_texture_binding_test_pass();
    TEST_ASSERT_EQUAL_UINT32(5, nt_gfx_fake_bound_texture_count());
}

static uint32_t merged_draws_after_end_frame(void) {
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const uint32_t draws = nt_gfx_fake_draw_trace_count();
    nt_gfx_begin_frame(0, 0);
    return draws;
}

/* Contiguous indexed draws with no state change between them become one backend draw. */
void test_contiguous_indexed_draws_merge(void) {
    link_stream_test_program();
    nt_gfx_fake_draw_trace_reset(true);
    nt_pipeline_t pipeline = begin_stream_test_pass();
    nt_gfx_draw_indexed(0, 3, 3);
    nt_gfx_bind_pipeline(pipeline); /* equal bind: records nothing */
    nt_gfx_draw_indexed(3, 6, 3);
    nt_gfx_draw_indexed(9, 3, 3);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    TEST_ASSERT_EQUAL_UINT32(1, g_nt_gfx.counters.accepted[NT_GFX_OP_DRAW_INDEXED]);
    TEST_ASSERT_EQUAL_UINT64(12, g_nt_gfx.counters.indices);
    TEST_ASSERT_EQUAL_UINT64(9, g_nt_gfx.counters.vertices);
    TEST_ASSERT_EQUAL_UINT32(1, merged_draws_after_end_frame());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_at(0).first_index);
    TEST_ASSERT_EQUAL_UINT32(12, nt_gfx_fake_draw_trace_at(0).num_indices);
}

/* Any recorded command or a gap in the range ends the merge. */
void test_indexed_draw_merge_boundaries(void) {
    link_stream_test_program();
    nt_gfx_fake_draw_trace_reset(true);
    begin_stream_test_pass();
    nt_gfx_draw_indexed(0, 3, 3);
    nt_gfx_set_scissor(0, 0, 1, 1); /* a real state change */
    nt_gfx_draw_indexed(3, 3, 3);
    nt_gfx_draw_indexed(9, 3, 3); /* not contiguous */
    nt_gfx_draw_indexed_instanced(12, 3, 3, 1);
    nt_gfx_draw_indexed_instanced(15, 3, 3, 1); /* instanced draws never merge */
    nt_gfx_draw_indexed(18, 3, 3);
    nt_gfx_draw_indexed(21, 3, 3); /* merges into 18 */
    nt_gfx_draw_indexed(24, 3, 3);
    nt_gfx_set_viewport(0, 0, 4, 4);
    nt_gfx_draw_indexed(27, 3, 3);
    nt_gfx_bind_uniform_block(0, s_block_a, sizeof(s_block_a));
    nt_gfx_draw_indexed(30, 3, 3);
    /* A segment is a command only with GPU timing compiled in; without it the draws join. */
    nt_gfx_begin_segment("merge-boundary");
    nt_gfx_draw_indexed(33, 3, 3);
    nt_gfx_end_segment();
    /* 0 | 3 | 9 | 12i | 15i | 18+21+24 | 27 | 30 [| 33] */
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_GPU_TIMING_ENABLED ? 9U : 8U, merged_draws_after_end_frame());
}

static void expect_init_assert(const nt_gfx_desc_t *desc, const char *message) {
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    EXPECT_ASSERT(nt_gfx_init(desc));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, message));
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
}

#define BLOCK_TEST_DESC(...)                                                                                                                                                                           \
    NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16, __VA_ARGS__)

/* A reserved name in the game's list would bind two slots by one name. */
void test_global_block_with_a_reserved_name_asserts_at_init(void) {
    expect_init_assert(&BLOCK_TEST_DESC(.game_blocks = {"Lighting", "Material"}), "nt_gfx_desc_t.game_blocks: a reserved or duplicate name");
}

void test_global_block_listed_twice_asserts_at_init(void) { expect_init_assert(&BLOCK_TEST_DESC(.game_blocks = {"Lighting", "Lighting"}), "nt_gfx_desc_t.game_blocks: a reserved or duplicate name"); }

/* A list that fills every entry has no NULL terminator and is valid. */
void test_full_global_block_list_inits(void) {
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_gfx_desc_t desc =
        NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 8, .max_textures = 8, .max_meshes = 8, .max_vertex_inputs = 8, .max_render_targets = 16);
    static const char *const names[NT_GFX_MAX_GAME_BLOCKS] = {"B0", "B1", "B2", "B3", "B4"};
    for (uint32_t i = 0; i < NT_GFX_MAX_GAME_BLOCKS; i++) {
        desc.game_blocks[i] = names[i];
    }
    nt_gfx_init(&desc);
    TEST_ASSERT_TRUE(g_nt_gfx.initialized);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_SLOT_GAME + 4U, nt_gfx_block_slot(desc.game_blocks, "B4"));
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_SLOT_DRAW, nt_gfx_block_slot(desc.game_blocks, "Draw"));
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_MAX_UNIFORM_BUFFER_SLOTS, nt_gfx_block_slot(desc.game_blocks, "Nope"));
    nt_gfx_begin_frame(0, 0);
}

void test_indexed_draw_merge_spans_texture_updates_but_not_passes(void) {
    link_stream_test_program();
    nt_texture_t texture = make_binding_test_texture(1);
    const uint8_t pixel[4] = {9, 9, 9, 9};
    nt_gfx_fake_draw_trace_reset(true);
    nt_pipeline_t pipeline = begin_stream_test_pass();
    nt_gfx_draw_indexed(0, 3, 3);
    nt_gfx_update_texture(texture, (nt_texture_rect_t){.w = 1, .h = 1}, pixel); /* never executes the stream */
    nt_gfx_draw_indexed(3, 3, 3);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    bind_test_vertex_input();
    nt_gfx_draw_indexed(6, 3, 3);
    TEST_ASSERT_EQUAL_UINT32(2, merged_draws_after_end_frame());
}

/* Reapplying an unchanged texture set ends CACHE, so the draws around it still merge. */
void test_unchanged_texture_set_ends_cache_and_keeps_the_merge(void) {
    nt_program_t program = make_sampler_program((const char *const[]){"u_tex"}, 1);
    nt_texture_t live = make_binding_test_texture(2);
    nt_gfx_fake_draw_trace_reset(true);
    begin_texture_binding_test_pass(program);
    bind_test_vertex_input();
    nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("u_tex"), .texture = live, .sampler = NT_SAMPLER_DEFAULT};
    apply_texture_set(&binding, 1);
    const uint32_t accepted = g_nt_gfx.counters.accepted[NT_GFX_OP_TEXTURE_SET];
    nt_gfx_draw_indexed(0, 3, 3);
    EXPECT_NOT_RECORDED(nt_gfx_apply_texture_bindings(&binding, 1));
    TEST_ASSERT_EQUAL_UINT32(accepted, g_nt_gfx.counters.accepted[NT_GFX_OP_TEXTURE_SET]);
    TEST_ASSERT_TRUE(nt_gfx_test_texture_set_applied());
    nt_gfx_draw_indexed(3, 3, 3);
    TEST_ASSERT_EQUAL_UINT32(1, merged_draws_after_end_frame());
    TEST_ASSERT_EQUAL_UINT32(6, nt_gfx_fake_draw_trace_at(0).num_indices);
}

/* The backend passes the count as GLsizei: a sum past INT32_MAX records a second draw. */
void test_indexed_draw_merge_keeps_the_count_in_glsizei(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    const uint32_t big = 2147483646U; /* INT32_MAX - 1, divisible by 3 */
    nt_gfx_draw_indexed(0, big - 3U, 3);
    const uint32_t used = g_nt_gfx_stream.used;
    nt_gfx_draw_indexed(big - 3U, 3, 3); /* the largest sum still merges */
    TEST_ASSERT_EQUAL_UINT32(used, g_nt_gfx_stream.used);
    nt_gfx_draw_indexed(big, 3, 3); /* past INT32_MAX: a second draw */
    TEST_ASSERT_EQUAL_UINT32(used + 5, g_nt_gfx_stream.used);
    nt_gfx_end_pass();
}

/* Plain draws follow the same rule; draws of different kinds never join. */
void test_contiguous_plain_draws_merge(void) {
    link_stream_test_program();
    nt_gfx_fake_draw_trace_reset(true);
    begin_stream_test_pass();
    nt_gfx_draw(0, 3);
    const uint32_t used = g_nt_gfx_stream.used;
    nt_gfx_draw(3, 6);
    TEST_ASSERT_EQUAL_UINT32(used, g_nt_gfx_stream.used);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_draw_calls(&g_nt_gfx.counters));
    TEST_ASSERT_EQUAL_UINT64(9, g_nt_gfx.counters.vertices);
    nt_gfx_draw_indexed(9, 3, 3); /* contiguous numbers, another kind */
    nt_gfx_draw(9, 3);            /* follows an indexed draw */
    nt_gfx_draw(15, 3);           /* not contiguous */
    TEST_ASSERT_EQUAL_UINT32(4, merged_draws_after_end_frame());
}

void test_indexed_draws_assert_whole_triangles(void) {
    link_stream_test_program();
    begin_stream_test_pass();
    EXPECT_ASSERT(nt_gfx_draw_indexed(0, 4, 3));
    EXPECT_ASSERT(nt_gfx_draw_indexed_instanced(0, 5, 3, 2));
    EXPECT_ASSERT(nt_gfx_draw(0, 4));
    EXPECT_ASSERT(nt_gfx_draw_instanced(0, 5, 2));
    nt_gfx_end_pass();
    /* The count is checked before the lost-context return. */
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    EXPECT_ASSERT(nt_gfx_draw_indexed(0, 4, 3));
    nt_gfx_fake_set_context_lost(false);
}

void test_stream_records_copies_of_descriptors(void) {
    nt_pass_desc_t pass = {.clear_color = {1.0F, 2.0F, 3.0F, 4.0F}, .clear_depth = 1.0F};
    nt_gfx_begin_pass(&pass);
    pass.clear_color[0] = 9.0F;
    nt_clear_desc_t clear = {.clear_color = {5.0F, 6.0F, 7.0F, 8.0F}, .color = true};
    nt_gfx_clear(&clear);
    clear.clear_color[0] = 9.0F;
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)nt_gfx_fake_last_pass_desc().clear_color[0]);
    TEST_ASSERT_EQUAL_UINT32(5, (uint32_t)nt_gfx_fake_last_clear_desc().clear_color[0]);
    nt_gfx_begin_frame(0, 0);
}

/* Segments recorded in a frame execute at end_frame, so the toggle waits for the frame to end. */
void test_gpu_timing_toggles_only_between_frames(void) {
    link_stream_test_program();
    EXPECT_ASSERT(nt_gfx_set_gpu_timing_enabled(false));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "toggle between"));
    begin_stream_test_pass();
    EXPECT_ASSERT(nt_gfx_set_gpu_timing_enabled(false));
    nt_gfx_end_pass();
    EXPECT_ASSERT(nt_gfx_set_gpu_timing_enabled(false));
    nt_gfx_end_frame();
    nt_gfx_set_gpu_timing_enabled(false);
    nt_gfx_set_gpu_timing_enabled(true);
    nt_gfx_begin_frame(0, 0);
}

/* A write is not a stream boundary: earlier draws stay pending until end_frame. */
void test_buffer_write_leaves_earlier_draws_pending(void) {
    link_stream_test_program();
    nt_gfx_fake_draw_trace_reset(true);
    nt_buffer_t buf = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16});
    begin_stream_test_pass();
    nt_gfx_draw_indexed(0, 3, 3);
    const uint32_t pending = g_nt_gfx_stream.used;
    const uint8_t data[16] = {0};
    nt_gfx_update_buffer(buf, 0, data, sizeof(data));
    TEST_ASSERT_NOT_EQUAL_UINT32(0, g_nt_gfx_stream.used);
    TEST_ASSERT_EQUAL_UINT32(pending, g_nt_gfx_stream.used);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_count());
    nt_gfx_draw_indexed(3, 3, 3); /* contiguous: the write does not end the merge */
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_draw_trace_at(0).first_index);
    TEST_ASSERT_EQUAL_UINT32(6, nt_gfx_fake_draw_trace_at(0).num_indices);
    TEST_ASSERT_EQUAL_UINT32(sizeof(data), nt_gfx_fake_last_update_buffer_size());
    nt_gfx_begin_frame(0, 0);
}

void test_stream_overflow_asserts(void) {
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.stream_capacity = 8;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
    EXPECT_ASSERT(nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F}));
    TEST_ASSERT_NOT_NULL(strstr(s_assert_expr, "gfx stream overflow"));
}
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_gfx_pool_alloc_returns_nonzero);
    RUN_TEST(test_gfx_pool_alloc_unique);
    RUN_TEST(test_gfx_pool_free_and_realloc);
    RUN_TEST(test_gfx_pool_alloc_skips_zero_at_generation_wrap);
    RUN_TEST(test_gfx_pool_free_skips_zero_before_reallocation);
    RUN_TEST(test_gfx_pool_valid_accepts_live);
    RUN_TEST(test_gfx_pool_valid_rejects_zero);
    RUN_TEST(test_gfx_pool_valid_rejects_stale);
    RUN_TEST(test_gfx_pool_full_returns_zero);
    RUN_TEST(test_gfx_slot_index_extracts_correctly);
    RUN_TEST(test_gfx_init_shutdown);
    RUN_TEST(test_gfx_make_destroy_shader);
    RUN_TEST(test_gfx_make_destroy_buffer);
    RUN_TEST(test_gfx_defaults_applied);
    RUN_TEST(test_gfx_make_pipeline);
    RUN_TEST(test_gfx_state_machine_valid_cycle);
    RUN_TEST(test_gfx_double_destroy_shader);
    RUN_TEST(test_gfx_destroy_shader_ignores_the_invalid_handle);
    RUN_TEST(test_gfx_double_destroy_buffer);
    RUN_TEST(test_gfx_pipeline_asserts_invalid_program);
    RUN_TEST(test_gfx_pipeline_asserts_program_lost_before_restore);
    RUN_TEST(test_gfx_two_pipelines_share_one_program);
    RUN_TEST(test_gfx_sampler_queries_use_each_program_backend);
    RUN_TEST(test_gfx_new_program_does_not_inherit_a_destroyed_sampler_table);
    RUN_TEST(test_gfx_apply_texture_bindings_maps_names_to_canonical_units);
    RUN_TEST(test_gfx_apply_texture_bindings_skips_backend_for_textureless_program);
    RUN_TEST(test_gfx_apply_texture_bindings_rejects_partial_set_before_backend_bind);
    RUN_TEST(test_gfx_apply_texture_bindings_ignores_inactive_entry_before_handle);
    RUN_TEST(test_gfx_apply_texture_bindings_rejects_duplicate_active_name_before_bind);
    RUN_TEST(test_gfx_apply_texture_bindings_enforces_uint_sampler_class);
    RUN_TEST(test_gfx_apply_texture_bindings_enforces_shadow_sampler_class);
    RUN_TEST(test_gfx_apply_texture_bindings_enforces_float_sampler_class);
    RUN_TEST(test_gfx_apply_texture_bindings_enforces_sampler_texture_type);
    RUN_TEST(test_gfx_apply_texture_bindings_requires_pass_and_pipeline);
    RUN_TEST(test_gfx_pipeline_change_preserves_texture_set_only_for_same_program);
    RUN_TEST(test_gfx_draws_require_complete_texture_set_for_bound_program);
    RUN_TEST(test_gfx_apply_texture_bindings_publishes_nothing_while_context_is_lost);
    RUN_TEST(test_gfx_apply_texture_bindings_asserts_a_texture_husk);
    RUN_TEST(test_gfx_creates_that_meet_a_loss_free_their_pool_slots);
    RUN_TEST(test_gfx_husks_skip_the_backend_and_their_slots_are_reused_after_restore);
    RUN_TEST(test_gfx_husks_after_a_failed_restore_reach_no_backend_record);
    RUN_TEST(test_gfx_texture_rolled_back_by_its_sampler_frees_its_slot);
    RUN_TEST(test_gfx_texture_set_clears_on_pass_begin_and_failed_bind);
    RUN_TEST(test_gfx_context_restore_yields_a_new_program_handle);
    RUN_TEST(test_gfx_frame_boundary_syncs_loss_before_creates);
    RUN_TEST(test_gfx_destroy_shader_destroys_only_its_programs_and_their_pipelines);
    RUN_TEST(test_gfx_make_program_returns_the_program_of_an_equal_pair);
    RUN_TEST(test_gfx_programs_of_neighbouring_pairs_stay_distinct);
    RUN_TEST(test_gfx_program_valid_and_ready);
    RUN_TEST(test_gfx_destroying_either_shader_invalidates_the_program);
    RUN_TEST(test_gfx_program_slot_reused_after_destroy);
    RUN_TEST(test_gfx_program_pool_full_asserts);
    RUN_TEST(test_gfx_shader_pool_full_asserts);
    RUN_TEST(test_gfx_shader_pool_full_while_lost_returns_invalid);
    RUN_TEST(test_gfx_make_program_asserts_invalid_shader);
    RUN_TEST(test_gfx_program_links_at_a_begin_frame);
    RUN_TEST(test_gfx_destroy_shader_while_linking_frees_the_slot);
    RUN_TEST(test_gfx_unreported_loss_asserts_after_the_wait);
    RUN_TEST(test_gfx_late_loss_report_recovers);
    RUN_TEST(test_gfx_make_program_context_lost_returns_invalid);
    RUN_TEST(test_gfx_make_program_rejects_a_stage_left_unready_by_a_loss);
    RUN_TEST(test_gfx_program_link_context_loss_releases_every_slot);
    RUN_TEST(test_gfx_context_loss_frees_every_program_slot);
    RUN_TEST(test_gfx_pipeline_asserts_null_desc);
    RUN_TEST(test_gfx_pipeline_context_lost_returns_invalid);
    RUN_TEST(test_gfx_pipeline_pool_full_asserts);
    RUN_TEST(test_gfx_make_pipeline_returns_the_live_pipeline_of_an_equal_desc);
    RUN_TEST(test_gfx_make_pipeline_lane_variants_on_neighbouring_programs_stay_distinct);
    RUN_TEST(test_gfx_make_pipeline_after_program_destroy_creates_again);
    RUN_TEST(test_gfx_freed_pipeline_slots_are_reused_low_first);
    RUN_TEST(test_gfx_make_pipeline_misses_while_a_loss_is_latched);
    RUN_TEST(test_gfx_make_pipeline_on_a_lost_program_asserts_even_after_a_hit);
    RUN_TEST(test_activate_mesh_asserts_misaligned_offset);
    RUN_TEST(test_activate_mesh_asserts_misaligned_stream);
    RUN_TEST(test_activate_mesh_two_stream_blob_valid);
    RUN_TEST(test_activate_mesh_asserts_normalized_float_stream);
    RUN_TEST(test_activate_mesh_asserts_stream_location_out_of_range);
    RUN_TEST(test_activate_mesh_asserts_duplicate_stream_location);
    RUN_TEST(test_activate_mesh_asserts_size_mismatch);
    RUN_TEST(test_activate_mesh_asserts_32bit_size_wrap);
    RUN_TEST(test_activate_mesh_asserts_bad_stream_type);
    RUN_TEST(test_activate_mesh_asserts_index_size_mismatch);
    RUN_TEST(test_activate_mesh_asserts_index_count_with_type_none);
    RUN_TEST(test_activate_shader_asserts_32bit_size_wrap);
    RUN_TEST(test_activate_shader_asserts_missing_nul);
    RUN_TEST(test_gfx_pipeline_rejects_invalid_blend_factor);
    RUN_TEST(test_gfx_pipeline_rejects_invalid_blend_operation);
    RUN_TEST(test_gfx_pipeline_rejects_invalid_alpha_blend_factors);
    RUN_TEST(test_gfx_pipeline_rejects_invalid_alpha_blend_operation);
    RUN_TEST(test_gfx_pipeline_rejects_invalid_blend_constant_color);
    RUN_TEST(test_gfx_make_pipeline_keeps_every_depth_lane_value);
    RUN_TEST(test_gfx_make_pipeline_canonicalizes_disabled_blend_and_offset);
    RUN_TEST(test_gfx_make_pipeline_splits_on_float_payloads);
    RUN_TEST(test_gfx_make_pipeline_asserts_out_of_range_lanes);
    RUN_TEST(test_gfx_pipeline_rejects_src_alpha_saturate_as_destination_factor);
    RUN_TEST(test_gfx_pipeline_rejects_mixed_constant_color_and_alpha_factors);
    RUN_TEST(test_gfx_pipeline_accepts_constant_color_rgb_with_constant_alpha_source_alpha);
    RUN_TEST(test_gfx_pipeline_accepts_src_alpha_saturate_for_source_alpha);
    /* Texture tests */
    RUN_TEST(test_gfx_make_texture_valid);
    RUN_TEST(test_gfx_make_texture_requires_explicit_format);
    RUN_TEST(test_gfx_make_texture_null_desc);
    RUN_TEST(test_gfx_make_texture_zero_width);
    RUN_TEST(test_gfx_make_texture_zero_height);
    RUN_TEST(test_gfx_make_texture_npot);
    RUN_TEST(test_gfx_make_texture_mag_filter_rejects_mipmap);
    RUN_TEST(test_gfx_make_texture_gen_mipmaps);
    RUN_TEST(test_gfx_make_texture_mipmap_filter_no_mipmaps);
    RUN_TEST(test_gfx_make_texture_compressed_reports_storage_format);
    RUN_TEST(test_gfx_make_texture_compressed_binds_with_color_samplers);
    RUN_TEST(test_gfx_make_texture_passes_level_count_through_to_the_backend);
    RUN_TEST(test_gfx_empty_chain_takes_writes_inside_each_level);
    RUN_TEST(test_gfx_array_texture_declares_its_layers);
    RUN_TEST(test_gfx_update_texture_writes_the_named_layer);
    RUN_TEST(test_gfx_make_texture_rejects_bad_level_counts_before_allocation);
    RUN_TEST(test_gfx_make_texture_asserts_on_unsupported_gpu_requirements);
    RUN_TEST(test_gfx_make_texture_hands_the_contiguous_mip_chain_to_the_backend);
    RUN_TEST(test_gfx_make_texture_bc7_requires_aligned_base_dimensions);
    RUN_TEST(test_gfx_destroy_texture_and_reuse);
    RUN_TEST(test_gfx_double_destroy_texture);
    RUN_TEST(test_gfx_buffer_pool_full_asserts);
    RUN_TEST(test_gfx_texture_pool_full_asserts);
    /* Activator tests */
    RUN_TEST(test_activate_texture_valid_blob);
    RUN_TEST(test_activate_texture_raw_payload_size_mismatch_asserts);
    RUN_TEST(test_activate_texture_raw_chain_uploads_every_level);
    RUN_TEST(test_activate_texture_raw_chain_size_counts_every_level);
    RUN_TEST(test_activate_texture_raw_partial_chain_asserts);
    RUN_TEST(test_activate_texture_raw_chain_with_gen_mipmaps_asserts);
    RUN_TEST(test_texture_data_is_aligned_to_the_component_size);
    RUN_TEST(test_make_texture_rgb9e5_gen_mipmaps_asserts);
    RUN_TEST(test_activate_texture_zero_dimensions_assert);
    RUN_TEST(test_activate_mesh_valid_blob);
    RUN_TEST(test_frame_rule_rejects_every_live_destroy_while_drawn);
    RUN_TEST(test_frame_rule_ignores_stale_destroys_and_allows_the_frame_before_its_first_pass);
    RUN_TEST(test_frame_rule_holds_in_a_lost_frame);
    RUN_TEST(test_bind_outside_a_pass_asserts_on_a_lost_frame);
    RUN_TEST(test_begin_pass_on_a_lost_context_still_checks_its_desc);
    RUN_TEST(test_failed_mesh_activation_in_a_drawn_frame_frees_its_buffer);
    RUN_TEST(test_destroys_before_the_first_pass_leave_the_stream_pending);
    RUN_TEST(test_activate_mesh_asserts_when_the_mesh_pool_is_full);
    RUN_TEST(test_activate_shader_valid_blob);
    RUN_TEST(test_deactivate_mesh_clears_table);
    RUN_TEST(test_mesh_info_fields);
    RUN_TEST(test_activate_mesh_soa_wire_decodes);
    RUN_TEST(test_activate_mesh_meshopt_wire_decodes);
    RUN_TEST(test_activate_mesh_asserts_corrupt_meshopt_stream);
    RUN_TEST(test_activate_mesh_asserts_bad_wire_tags);
    RUN_TEST(test_activate_mesh_asserts_raw_non_triangle_count);
    RUN_TEST(test_activate_mesh_asserts_raw_non_triangle_vertex_count);
    RUN_TEST(test_activate_mesh_asserts_meshopt_without_indices);
    RUN_TEST(test_activate_mesh_asserts_meshopt_non_triangle_count);
    RUN_TEST(test_activate_mesh_asserts_meshopt_wire_larger_than_decoded);
    RUN_TEST(test_activate_mesh_asserts_meshopt_undersized_wire);
    RUN_TEST(test_activate_mesh_asserts_meshopt_decoded_size_overflow);
    /* Uniform buffer tests */
    RUN_TEST(test_stream_executes_draws_in_call_order_at_end_frame);
    RUN_TEST(test_stream_records_every_draw_phase_call);
    RUN_TEST(test_equal_binds_record_nothing);
    RUN_TEST(test_bind_mirrors_follow_their_contract_scope);
    RUN_TEST(test_context_loss_clears_carried_over_bind_mirrors);
    RUN_TEST(test_restored_uniform_blocks_bind_again);
    RUN_TEST(test_uniform_block_dedups_equal_bytes_within_a_pass);
    RUN_TEST(test_uniform_block_rebinds_the_frame_copy_in_a_new_pass);
    RUN_TEST(test_uniform_block_dedup_compares_the_whole_last_binding);
    RUN_TEST(test_uniform_block_uploads_the_frame_bytes_to_its_range);
    RUN_TEST(test_uniform_block_copies_equal_bytes_again_in_a_new_frame);
    RUN_TEST(test_draw_checks_the_blocks_again_after_a_program_change);
    RUN_TEST(test_uniform_block_size_is_a_multiple_of_16);
    RUN_TEST(test_uniform_block_unbinds_logically);
    RUN_TEST(test_draw_asserts_an_unbound_or_short_block);
    RUN_TEST(test_texture_set_records_only_changed_units);
    RUN_TEST(test_contiguous_indexed_draws_merge);
    RUN_TEST(test_indexed_draw_merge_boundaries);
    RUN_TEST(test_indexed_draw_merge_spans_texture_updates_but_not_passes);
    RUN_TEST(test_unchanged_texture_set_ends_cache_and_keeps_the_merge);
    RUN_TEST(test_indexed_draw_merge_keeps_the_count_in_glsizei);
    RUN_TEST(test_contiguous_plain_draws_merge);
    RUN_TEST(test_indexed_draws_assert_whole_triangles);
    RUN_TEST(test_global_block_with_a_reserved_name_asserts_at_init);
    RUN_TEST(test_global_block_listed_twice_asserts_at_init);
    RUN_TEST(test_full_global_block_list_inits);
    RUN_TEST(test_stream_records_copies_of_descriptors);
    RUN_TEST(test_gpu_timing_toggles_only_between_frames);
    RUN_TEST(test_buffer_write_leaves_earlier_draws_pending);
    RUN_TEST(test_stream_overflow_asserts);
    RUN_TEST(test_update_buffer_at_offset);
    RUN_TEST(test_update_buffer_rejects_out_of_range);
    RUN_TEST(test_update_buffer_rejects_immutable);
    /* Global block registration tests */
    RUN_TEST(test_bind_uniform_block_copies_and_binds_its_range);
    RUN_TEST(test_bind_uniform_block_follows_probed_alignment);
    /* New pixel format tests */
    RUN_TEST(test_gfx_make_texture_rgba16f);
    RUN_TEST(test_gfx_rgba32f_filters_require_capability);
    RUN_TEST(test_gfx_rgba16f_mipmap_generation_requires_render_capability);
    RUN_TEST(test_gfx_rgba32f_mipmap_generation_requires_both_capabilities);
    RUN_TEST(test_gfx_rgba32f_sampler_overrides_require_capability);
    RUN_TEST(test_gfx_make_texture_rg16ui);
    RUN_TEST(test_gfx_make_texture_rg16ui_rejects_linear);
    RUN_TEST(test_gfx_make_texture_rg16ui_rejects_mipmaps);
    RUN_TEST(test_gfx_make_texture_srgb8_rejects_mipmaps);
    RUN_TEST(test_gfx_make_depth_texture_uses_explicit_format);
    RUN_TEST(test_gfx_make_depth_texture_rejects_linear_without_compare_mode);
    RUN_TEST(test_gfx_update_depth_texture_rejected);
    /* GPU caps tests */
    RUN_TEST(test_gfx_gpu_caps_max_texture_size);
    /* Texture update tests */
    RUN_TEST(test_gfx_update_texture_invalid_handle);
    RUN_TEST(test_gfx_pipeline_slots_freed_by_context_loss);
    RUN_TEST(test_gfx_update_texture_on_husk_asserts);
    RUN_TEST(test_gfx_update_buffer_on_husk_asserts);
    RUN_TEST(test_gfx_bound_pipeline_holds_the_generation);
    RUN_TEST(test_gfx_restored_iteration_draws_what_it_rebuilds);
    RUN_TEST(test_gfx_failed_bind_drops_the_previous_pipeline);
    RUN_TEST(test_gfx_frame_draw_calls);
    RUN_TEST(test_gfx_binds_outside_a_pass_trap);
    RUN_TEST(test_gfx_begin_pass_discards_bound_state);
    RUN_TEST(test_gfx_timer_requires_name_and_output);
    RUN_TEST(test_gfx_timer_requires_arguments_during_context_loss);
    return UNITY_END();
}
