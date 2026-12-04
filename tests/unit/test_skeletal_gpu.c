#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"

#include <string.h>

#include "core/nt_assert.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_gpu.h"
#include "skin_comp/nt_skin_comp.h"
#include "test_helpers/nt_assert_trap.h"
#include "unity.h"

#define TEXEL_FLOATS 4U

static nt_skeletal_gpu_t s_gpu;
static nt_skeletal_gpu_t s_gpu_b;

void setUp(void) {
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = 4, .max_buffers = 5, .max_textures = 8, .max_meshes = 4, .max_vertex_inputs = 4, .max_render_targets = 4));
    nt_gfx_begin_frame();
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 8});
    nt_skin_comp_init(&(nt_skin_comp_desc_t){.capacity = 4});
    memset(&s_gpu, 0, sizeof(s_gpu));
    memset(&s_gpu_b, 0, sizeof(s_gpu_b));
}

void tearDown(void) {
    nt_assert_handler = NULL;
    if (!g_nt_gfx.initialized) {
        s_gpu.texture = (nt_texture_t){0};
        s_gpu_b.texture = (nt_texture_t){0};
    }
    nt_skeletal_gpu_shutdown(&s_gpu_b);
    nt_skeletal_gpu_shutdown(&s_gpu);
    nt_skin_comp_shutdown();
    nt_entity_shutdown();
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
}

static void next_frame(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
    nt_skeletal_gpu_begin_frame(&s_gpu);
}

static void gpu_init(uint16_t width, uint16_t height) { nt_skeletal_gpu_init(&s_gpu, &(nt_skeletal_gpu_desc_t){.width = width, .height = height}); }

/* Fills B[p] with a pattern unique per (p, row, column). */
static void fill_frame(nt_skeletal_mat34_t *frame, uint16_t count, float base) {
    for (uint16_t p = 0; p < count; p++) {
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 4; c++) {
                frame[p].r[r][c] = base + (float)((p * 12) + (r * 4) + c);
            }
        }
    }
}

/* The first flush rectangle always starts at texel (0, 0): its data pointer is the staging base. */
static const float *staging_base(void) {
    TEST_ASSERT_TRUE(nt_gfx_fake_update_texture_count() > 0);
    nt_gfx_fake_update_texture_rect_t first = nt_gfx_fake_update_texture_rect_at(0);
    TEST_ASSERT_EQUAL_UINT16(0, first.x);
    TEST_ASSERT_EQUAL_UINT16(0, first.y);
    return (const float *)first.data;
}

static const float *staging_texel(uint16_t width, uint16_t x, uint16_t y) { return staging_base() + ((((size_t)y * width) + x) * TEXEL_FLOATS); }

/* After flush: texel (x0 + 3p + r, y0) == row r of B[p]. */
static void assert_frame_at(uint16_t width, const nt_deformation_binding_t *b, const nt_skeletal_mat34_t *expected, uint16_t count) {
    for (uint16_t p = 0; p < count; p++) {
        for (int r = 0; r < 3; r++) {
            const float *texel = staging_texel(width, (uint16_t)(b->x0 + (3 * p) + r), b->y0);
            /* Bit-exact: the pattern values are small integers, nothing is computed. */
            TEST_ASSERT_EQUAL_MEMORY(expected[p].r[r], texel, 4 * sizeof(float));
        }
    }
}

// #region init
static void test_init_creates_one_nearest_rgba32f_texture(void) {
    gpu_init(12, 2);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_texture_create_count());
    nt_texture_desc_t d = nt_gfx_fake_last_texture_desc();
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA32F, d.format);
    TEST_ASSERT_EQUAL(NT_FILTER_NEAREST, d.min_filter);
    TEST_ASSERT_EQUAL(NT_FILTER_NEAREST, d.mag_filter);
    TEST_ASSERT_EQUAL(NT_WRAP_CLAMP_TO_EDGE, d.wrap_u);
    TEST_ASSERT_EQUAL(NT_WRAP_CLAMP_TO_EDGE, d.wrap_v);
    TEST_ASSERT_FALSE(d.gen_mipmaps);
    TEST_ASSERT_TRUE(d.level_count <= 1);
    TEST_ASSERT_EQUAL_UINT16(12, d.width);
    TEST_ASSERT_EQUAL_UINT16(2, d.height);
}

static void test_init_width_zero_is_min_2048_max_texture_size(void) {
    /* The fake reports max_texture_size 4096. */
    gpu_init(0, 1);
    TEST_ASSERT_EQUAL_UINT16(2048, nt_gfx_fake_last_texture_desc().width);
    const uint32_t saved_max = g_nt_gfx.gpu_caps.max_texture_size;
    g_nt_gfx.gpu_caps.max_texture_size = 1024U;
    nt_skeletal_gpu_init(&s_gpu_b, &(nt_skeletal_gpu_desc_t){.width = 0, .height = 1});
    g_nt_gfx.gpu_caps.max_texture_size = saved_max;
    TEST_ASSERT_EQUAL_UINT16(1024, s_gpu_b.width);
    TEST_ASSERT_EQUAL_UINT16(1024, nt_gfx_fake_last_texture_desc().width);
}

/* A context lost during the caps probe reports max_texture_size 0; the default width still applies. */
static void test_init_width_zero_with_unknown_caps_takes_the_default(void) {
    nt_gfx_fake_set_context_lost(true);
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}); /* the failed create latches the loss */
    const uint32_t max_size = g_nt_gfx.gpu_caps.max_texture_size;
    g_nt_gfx.gpu_caps.max_texture_size = 0;
    gpu_init(0, 1);
    g_nt_gfx.gpu_caps.max_texture_size = max_size;
    nt_deformation_binding_t b;
    next_frame();
    TEST_ASSERT_NOT_NULL(nt_skeletal_gpu_reserve(&s_gpu, 600, &b)); /* 1800 texels need the 2048 default */
    nt_gfx_fake_set_context_lost(false);
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_init_rejects_zero_height(void) {
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_init(&s_gpu, &(nt_skeletal_gpu_desc_t){.width = 12, .height = 0}));
}

static void test_init_rejects_width_below_three(void) {
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_init(&s_gpu, &(nt_skeletal_gpu_desc_t){.width = 2, .height = 1}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "at least one 3-texel"));
}
#endif
// #endregion

// #region reserve
static void test_reserve_packs_frames_row_major_without_spanning(void) {
    gpu_init(12, 3);
    next_frame();
    nt_deformation_binding_t a;
    nt_deformation_binding_t b;
    nt_deformation_binding_t c;
    nt_skeletal_mat34_t *fa = nt_skeletal_gpu_reserve(&s_gpu, 2, &a);
    nt_skeletal_mat34_t *fb = nt_skeletal_gpu_reserve(&s_gpu, 2, &b);
    nt_skeletal_mat34_t *fc = nt_skeletal_gpu_reserve(&s_gpu, 1, &c);

    TEST_ASSERT_EQUAL_UINT16(0, a.x0);
    TEST_ASSERT_EQUAL_UINT16(0, a.y0);
    TEST_ASSERT_EQUAL_UINT16(6, b.x0);
    TEST_ASSERT_EQUAL_UINT16(0, b.y0);
    /* Row 0 is full: the next frame starts row 1, nothing spans. */
    TEST_ASSERT_EQUAL_UINT16(0, c.x0);
    TEST_ASSERT_EQUAL_UINT16(1, c.y0);

    /* CPU binding: one frame twice, alpha 0, the module's texture. */
    TEST_ASSERT_EQUAL_UINT16(6, b.x1);
    TEST_ASSERT_EQUAL_UINT16(0, b.y1);
    TEST_ASSERT_EQUAL_UINT16(0, c.x1);
    TEST_ASSERT_EQUAL_UINT16(1, c.y1);
    TEST_ASSERT_TRUE(a.alpha == 0.0F);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, a.texture.id);
    TEST_ASSERT_EQUAL_UINT32(a.texture.id, b.texture.id);
    TEST_ASSERT_EQUAL_UINT32(a.texture.id, c.texture.id);

    /* The returned pointers address exactly the texels the origins name. */
    nt_skeletal_mat34_t ea[2];
    nt_skeletal_mat34_t eb[2];
    nt_skeletal_mat34_t ec[1];
    fill_frame(ea, 2, 100.0F);
    fill_frame(eb, 2, 200.0F);
    fill_frame(ec, 1, 300.0F);
    memcpy(fa, ea, sizeof(ea));
    memcpy(fb, eb, sizeof(eb));
    memcpy(fc, ec, sizeof(ec));
    nt_skeletal_gpu_flush(&s_gpu);
    assert_frame_at(12, &a, ea, 2);
    assert_frame_at(12, &b, eb, 2);
    assert_frame_at(12, &c, ec, 1);
}

static void test_reserve_wraps_a_frame_that_does_not_fit_the_row(void) {
    /* Width 7 holds two entries (6 texels) and one spare texel. */
    gpu_init(7, 2);
    next_frame();
    nt_deformation_binding_t a;
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 2, &a);
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b);
    TEST_ASSERT_EQUAL_UINT16(0, b.x0);
    TEST_ASSERT_EQUAL_UINT16(1, b.y0);
}

static void test_begin_frame_resets_the_cursor(void) {
    gpu_init(12, 2);
    next_frame();
    nt_deformation_binding_t a;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 3, &a);
    next_frame();
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &a);
    TEST_ASSERT_EQUAL_UINT16(0, a.x0);
    TEST_ASSERT_EQUAL_UINT16(0, a.y0);
}

static void test_palette_build_writes_into_the_reserved_frame(void) {
    gpu_init(12, 1);
    /* Two-entry binding over a two-joint model at identity: B[p] = inverse_bind[p]. */
    nt_skeletal_mat34_t inverse_bind[2];
    fill_frame(inverse_bind, 2, 1.0F);
    const uint16_t remap[2] = {1, 0};
    nt_skin_binding_t binding = {.remap = remap, .inverse_bind = inverse_bind, .palette_count = 2};
    nt_skeletal_mat34_t model[2];
    memset(model, 0, sizeof(model));
    model[0].r[0][0] = model[0].r[1][1] = model[0].r[2][2] = 1.0F;
    model[1] = model[0];

    next_frame();
    nt_deformation_binding_t b;
    nt_skeletal_mat34_t *frame = nt_skeletal_gpu_reserve(&s_gpu, 2, &b);
    nt_skin_palette_build(&binding, model, 2, frame, 2);
    nt_skeletal_gpu_flush(&s_gpu);
    assert_frame_at(12, &b, inverse_bind, 2);
}
// #endregion

// #region flush
static void assert_one_full_width_rect(uint16_t width, uint16_t rows) {
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_update_texture_count());
    nt_gfx_fake_update_texture_rect_t r = nt_gfx_fake_update_texture_rect_at(0);
    TEST_ASSERT_EQUAL_UINT16(0, r.x);
    TEST_ASSERT_EQUAL_UINT16(0, r.y);
    TEST_ASSERT_EQUAL_UINT16(width, r.w);
    TEST_ASSERT_EQUAL_UINT16(rows, r.h);
}

static void test_flush_uploads_touched_rows_as_one_rectangle(void) {
    gpu_init(12, 3);
    next_frame();
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 4, &b); /* row 0 exactly */
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b); /* row 1, 3 texels */
    nt_skeletal_gpu_flush(&s_gpu);
    assert_one_full_width_rect(12, 2);
}

static void test_flush_exactly_filled_rows_adds_no_row(void) {
    gpu_init(6, 3);
    next_frame();
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 2, &b);
    (void)nt_skeletal_gpu_reserve(&s_gpu, 2, &b);
    nt_skeletal_gpu_flush(&s_gpu);
    assert_one_full_width_rect(6, 2);
}

static void test_flush_twice_re_uploads_the_same_rectangle(void) {
    gpu_init(12, 2);
    next_frame();
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b);
    nt_skeletal_gpu_flush(&s_gpu);
    assert_one_full_width_rect(12, 1);
    nt_skeletal_gpu_flush(&s_gpu);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_update_texture_count());
    nt_gfx_fake_update_texture_rect_t first = nt_gfx_fake_update_texture_rect_at(0);
    nt_gfx_fake_update_texture_rect_t second = nt_gfx_fake_update_texture_rect_at(1);
    TEST_ASSERT_EQUAL_MEMORY(&first, &second, sizeof(first));
}

static void test_flush_of_an_empty_frame_uploads_nothing(void) {
    gpu_init(12, 2);
    next_frame();
    nt_skeletal_gpu_flush(&s_gpu);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_update_texture_count());
}
// #endregion

// #region restore
static void test_restore_recreates_the_texture_and_new_bindings_use_it(void) {
    gpu_init(12, 2);
    next_frame();
    nt_deformation_binding_t before;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &before);

    nt_skeletal_gpu_restore_gpu(&s_gpu);
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_texture_destroy_count());
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_texture_create_count());
    nt_texture_desc_t d = nt_gfx_fake_last_texture_desc();
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA32F, d.format);
    TEST_ASSERT_EQUAL(NT_FILTER_NEAREST, d.min_filter);
    TEST_ASSERT_FALSE(d.gen_mipmaps);

    next_frame();
    nt_deformation_binding_t after;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &after);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, after.texture.id);
    TEST_ASSERT_NOT_EQUAL_UINT32(before.texture.id, after.texture.id);
}

static void test_restore_when_inactive_is_a_no_op(void) {
    nt_skeletal_gpu_restore_gpu(&s_gpu);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_texture_create_count());
}

/* A loss during restore leaves the texture 0; frames keep reserving into staging, and the next restore makes it again. */
static void test_a_loss_during_restore_is_retried_by_the_next_one(void) {
    gpu_init(12, 2);
    nt_gfx_fake_set_context_lost(true);
    nt_skeletal_gpu_restore_gpu(&s_gpu);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_deformation_binding_t b;
    next_frame();
    TEST_ASSERT_NOT_NULL(nt_skeletal_gpu_reserve(&s_gpu, 1, &b));
    TEST_ASSERT_EQUAL_UINT32(0, b.texture.id);
    const uint32_t uploads = nt_gfx_fake_update_texture_count();
    nt_skeletal_gpu_flush(&s_gpu);
    TEST_ASSERT_EQUAL_UINT32(uploads, nt_gfx_fake_update_texture_count());
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_skeletal_gpu_restore_gpu(&s_gpu);
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, b.texture.id);
    nt_skeletal_gpu_flush(&s_gpu);
    TEST_ASSERT_EQUAL_UINT32(uploads + 1U, nt_gfx_fake_update_texture_count());
}
// #endregion

// #region skin_comp
static void test_skin_comp_add_starts_from_the_zero_binding(void) {
    nt_entity_t e = nt_entity_create();
    TEST_ASSERT_TRUE(nt_skin_comp_add(e));
    TEST_ASSERT_TRUE(nt_skin_comp_has(e));
    nt_deformation_binding_t zero = {0};
    TEST_ASSERT_EQUAL_MEMORY(&zero, nt_skin_comp_handle(e), sizeof(zero));
}

static void test_skin_comp_swap_and_pop_keeps_every_remaining_value(void) {
    gpu_init(12, 1);
    nt_entity_t e0 = nt_entity_create();
    nt_entity_t e1 = nt_entity_create();
    nt_entity_t e2 = nt_entity_create();
    nt_skin_comp_add(e0);
    nt_skin_comp_add(e1);
    nt_skin_comp_add(e2);
    /* Live bindings from the module, so a destroy in remove would reach the fake. */
    next_frame();
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, nt_skin_comp_handle(e0));
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, nt_skin_comp_handle(e1));
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, nt_skin_comp_handle(e2));
    nt_skin_comp_handle(e1)->alpha = 0.5F;
    nt_skin_comp_handle(e2)->alpha = 0.75F;
    nt_deformation_binding_t b1 = *nt_skin_comp_handle(e1);
    nt_deformation_binding_t b2 = *nt_skin_comp_handle(e2);
    TEST_ASSERT_EQUAL_UINT16(6, b2.x0);

    nt_skin_comp_remove(e0); /* the last slot moves into slot 0 */
    TEST_ASSERT_FALSE(nt_skin_comp_has(e0));
    TEST_ASSERT_EQUAL_MEMORY(&b1, nt_skin_comp_handle(e1), sizeof(b1));
    TEST_ASSERT_EQUAL_MEMORY(&b2, nt_skin_comp_handle(e2), sizeof(b2));
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_texture_destroy_count());
    nt_skin_comp_remove(e2);
    nt_skin_comp_remove(e1);
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_texture_destroy_count());

    /* Slot reuse starts from the zero binding again. */
    nt_entity_t e3 = nt_entity_create();
    nt_skin_comp_add(e3);
    nt_deformation_binding_t zero = {0};
    TEST_ASSERT_EQUAL_MEMORY(&zero, nt_skin_comp_handle(e3), sizeof(zero));
}

static void test_skin_comp_entity_destroy_frees_the_slot(void) {
    /* Capacity 4: a slot leaked by a missing on_destroy would fail the fifth add. */
    for (int i = 0; i < 5; i++) {
        nt_entity_t e = nt_entity_create();
        TEST_ASSERT_TRUE(nt_skin_comp_add(e));
        nt_entity_destroy(e);
        TEST_ASSERT_FALSE(nt_skin_comp_has(e));
    }
}

static void test_skin_comp_holds_a_reserved_binding_by_value(void) {
    gpu_init(12, 1);
    nt_entity_t e = nt_entity_create();
    nt_skin_comp_add(e);
    next_frame();
    (void)nt_skeletal_gpu_reserve(&s_gpu, 2, nt_skin_comp_handle(e));
    TEST_ASSERT_EQUAL_UINT16(0, nt_skin_comp_handle(e)->x0);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, nt_skin_comp_handle(e)->texture.id);
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b);
    TEST_ASSERT_EQUAL_UINT16(6, b.x0);
}
// #endregion

// #region asserts
#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_reserve_rejects_zero_count(void) {
    gpu_init(12, 1);
    next_frame();
    nt_deformation_binding_t b;
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&s_gpu, 0, &b));
}

static void test_reserve_rejects_a_frame_wider_than_the_texture(void) {
    gpu_init(12, 4);
    next_frame();
    nt_deformation_binding_t b;
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&s_gpu, 5, &b));
}

static void test_second_begin_frame_in_one_gfx_frame_asserts(void) {
    gpu_init(12, 1);
    next_frame();
    nt_skeletal_gpu_flush(&s_gpu);
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_begin_frame(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "twice in one gfx frame"));
}

/* Init on a lost context cannot check the size; the restored context reports 4096, and the restore asserts. */
static void test_restore_asserts_on_a_width_the_restored_context_rejects(void) {
    nt_gfx_fake_set_context_lost(true);
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .size = 8}); /* the failed create latches the loss */
    gpu_init(8192, 1);
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_restore_gpu(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "max_texture_size"));
}

static void test_reserve_asserts_when_the_texture_is_full(void) {
    gpu_init(6, 1);
    next_frame();
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 2, &b);
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b));
}

static void test_reserve_without_begin_frame_asserts(void) {
    gpu_init(12, 2);
    nt_deformation_binding_t b;
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call nt_skeletal_gpu_begin_frame first"));
    /* Also verify stale gfx_frame from frame N is rejected on frame N+1. */
    nt_assert_handler = NULL;
    next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call nt_skeletal_gpu_begin_frame first"));
}

static void test_flush_without_begin_frame_asserts(void) {
    gpu_init(12, 2);
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_flush(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call nt_skeletal_gpu_begin_frame first"));
    /* Also verify stale gfx_frame from frame N is rejected on frame N+1. */
    nt_assert_handler = NULL;
    next_frame();
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_flush(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call nt_skeletal_gpu_begin_frame first"));
}

static void test_flush_missing_texture_after_restore_asserts(void) {
    gpu_init(12, 2);
    nt_gfx_fake_set_context_lost(true);
    nt_skeletal_gpu_restore_gpu(&s_gpu);
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b);
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_flush(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "texture missing after restore"));
}

static void test_shutdown_after_gfx_shutdown_asserts(void) {
    gpu_init(12, 2);
    nt_gfx_shutdown();
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_shutdown(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call before nt_gfx_shutdown"));
}

static void test_double_init_asserts(void) {
    gpu_init(12, 2);
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_init(&s_gpu, &(nt_skeletal_gpu_desc_t){.width = 12, .height = 2}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "already initialized"));
}

static void test_restore_after_gfx_shutdown_asserts(void) {
    gpu_init(12, 2);
    nt_gfx_shutdown();
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_restore_gpu(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "nt_gfx_init must be active"));
}

static void test_uninitialized_pool_and_oversized_init_assert(void) {
    nt_deformation_binding_t b;
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_begin_frame(&s_gpu_b));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "pool not initialized"));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&s_gpu_b, 1, &b));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "pool not initialized"));
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_flush(&s_gpu_b));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "pool not initialized"));
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_init(&s_gpu_b, &(nt_skeletal_gpu_desc_t){.width = 8192, .height = 1}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "exceeds max_texture_size"));
}

static void test_begin_reserve_and_flush_before_first_gfx_begin_frame_assert(void) {
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = 4, .max_buffers = 5, .max_textures = 8, .max_meshes = 4, .max_vertex_inputs = 4, .max_render_targets = 4));
    gpu_init(12, 2);
    nt_deformation_binding_t b;
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_begin_frame(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call nt_gfx_begin_frame first"));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&s_gpu, 1, &b));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call nt_skeletal_gpu_begin_frame first"));
    NT_TEST_EXPECT_ASSERT(nt_skeletal_gpu_flush(&s_gpu));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "call nt_skeletal_gpu_begin_frame first"));
}
#endif
// #endregion

static void test_two_independent_pools_coexist(void) {
    nt_skeletal_gpu_init(&s_gpu, &(nt_skeletal_gpu_desc_t){.width = 12, .height = 2});
    TEST_ASSERT_EQUAL_STRING("skeletal_gpu_palettes", nt_gfx_fake_last_texture_desc().label);
    nt_skeletal_gpu_init(&s_gpu_b, &(nt_skeletal_gpu_desc_t){.width = 24, .height = 1});
    TEST_ASSERT_EQUAL_UINT16(12, s_gpu.width);
    TEST_ASSERT_EQUAL_UINT16(24, s_gpu_b.width);
    TEST_ASSERT_TRUE(s_gpu.staging != s_gpu_b.staging);
    TEST_ASSERT_NOT_EQUAL_UINT32(s_gpu.texture.id, s_gpu_b.texture.id);
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
    nt_skeletal_gpu_begin_frame(&s_gpu);
    nt_skeletal_gpu_begin_frame(&s_gpu_b);
    nt_deformation_binding_t ba;
    nt_deformation_binding_t bb;
    nt_skeletal_mat34_t *pa = nt_skeletal_gpu_reserve(&s_gpu, 2, &ba);
    nt_skeletal_mat34_t *pb = nt_skeletal_gpu_reserve(&s_gpu_b, 3, &bb);
    TEST_ASSERT_EQUAL_PTR(s_gpu.staging, pa);
    TEST_ASSERT_EQUAL_PTR(s_gpu_b.staging, pb);
    TEST_ASSERT_EQUAL_UINT32(s_gpu.texture.id, ba.texture.id);
    TEST_ASSERT_EQUAL_UINT32(s_gpu_b.texture.id, bb.texture.id);
    TEST_ASSERT_EQUAL_UINT16(6, s_gpu.cursor_x);
    TEST_ASSERT_EQUAL_UINT16(9, s_gpu_b.cursor_x);
    nt_skeletal_gpu_flush(&s_gpu);
    nt_skeletal_gpu_flush(&s_gpu_b);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_update_texture_count());
    const nt_gfx_fake_update_texture_rect_t ra = nt_gfx_fake_update_texture_rect_at(0);
    const nt_gfx_fake_update_texture_rect_t rb = nt_gfx_fake_update_texture_rect_at(1);
    TEST_ASSERT_EQUAL_UINT16(12, ra.w);
    TEST_ASSERT_EQUAL_PTR(s_gpu.staging, ra.data);
    TEST_ASSERT_EQUAL_UINT16(24, rb.w);
    TEST_ASSERT_EQUAL_PTR(s_gpu_b.staging, rb.data);
    nt_skeletal_gpu_shutdown(&s_gpu_b);
    const nt_skeletal_gpu_t zero = {0};
    TEST_ASSERT_EQUAL_MEMORY(&zero, &s_gpu_b, sizeof(zero));
    nt_skeletal_gpu_shutdown(&s_gpu_b);
    TEST_ASSERT_NOT_NULL(s_gpu.staging);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_init_creates_one_nearest_rgba32f_texture);
    RUN_TEST(test_init_width_zero_is_min_2048_max_texture_size);
    RUN_TEST(test_init_width_zero_with_unknown_caps_takes_the_default);
    RUN_TEST(test_two_independent_pools_coexist);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_init_rejects_zero_height);
    RUN_TEST(test_init_rejects_width_below_three);
#endif
    RUN_TEST(test_reserve_packs_frames_row_major_without_spanning);
    RUN_TEST(test_reserve_wraps_a_frame_that_does_not_fit_the_row);
    RUN_TEST(test_begin_frame_resets_the_cursor);
    RUN_TEST(test_palette_build_writes_into_the_reserved_frame);
    RUN_TEST(test_flush_uploads_touched_rows_as_one_rectangle);
    RUN_TEST(test_flush_exactly_filled_rows_adds_no_row);
    RUN_TEST(test_flush_twice_re_uploads_the_same_rectangle);
    RUN_TEST(test_flush_of_an_empty_frame_uploads_nothing);
    RUN_TEST(test_restore_recreates_the_texture_and_new_bindings_use_it);
    RUN_TEST(test_restore_when_inactive_is_a_no_op);
    RUN_TEST(test_a_loss_during_restore_is_retried_by_the_next_one);
    RUN_TEST(test_skin_comp_add_starts_from_the_zero_binding);
    RUN_TEST(test_skin_comp_swap_and_pop_keeps_every_remaining_value);
    RUN_TEST(test_skin_comp_entity_destroy_frees_the_slot);
    RUN_TEST(test_skin_comp_holds_a_reserved_binding_by_value);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_reserve_rejects_zero_count);
    RUN_TEST(test_reserve_rejects_a_frame_wider_than_the_texture);
    RUN_TEST(test_second_begin_frame_in_one_gfx_frame_asserts);
    RUN_TEST(test_reserve_asserts_when_the_texture_is_full);
    RUN_TEST(test_reserve_without_begin_frame_asserts);
    RUN_TEST(test_flush_without_begin_frame_asserts);
    RUN_TEST(test_flush_missing_texture_after_restore_asserts);
    RUN_TEST(test_shutdown_after_gfx_shutdown_asserts);
    RUN_TEST(test_double_init_asserts);
    RUN_TEST(test_restore_after_gfx_shutdown_asserts);
    RUN_TEST(test_uninitialized_pool_and_oversized_init_assert);
    RUN_TEST(test_begin_reserve_and_flush_before_first_gfx_begin_frame_assert);
    RUN_TEST(test_restore_asserts_on_a_width_the_restored_context_rejects);
#endif
    return UNITY_END();
}
