/* Hit-test clips: each element hits inside the pixels of its clip from last frame's clip table (the scissor
 * it drew under), then inside its own box through its inverse affine. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "clay.h"
#include "input/nt_input.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_internal.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

#define SCREEN_W 800.0F
#define SCREEN_H 600.0F
#define DEG2RAD(d) ((d) * 3.14159265358979323846F / 180.0F)

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

/* A clip floated over the root with a plain (non-floating) child button placed by padding: the button takes the
 * clip's content entry. */
static void declare_clip_with_child(float clip_x, float clip_y, float clip_w, float clip_h, float btn_x, float btn_y, float btn_w, float btn_h, const nt_ui_transform_t *clip_xform) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    void *clip_ud = (clip_xform != NULL) ? (void *)NT_UI_DATA_XFORM(0U, clip_xform, 1.0F) : NULL;
    const float pad_l = btn_x - clip_x;
    const float pad_t = btn_y - clip_y;
    CLAY({.id = CLAY_ID("clip_outer"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = clip_x, .y = clip_y}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(clip_w), CLAY_SIZING_FIXED(clip_h)}, .padding = {.left = (uint16_t)pad_l, .top = (uint16_t)pad_t}},
          .clip = {.horizontal = true, .vertical = true},
          .userData = clip_ud}) {
        CLAY({.id = CLAY_ID("clipbtn"), .layout = {.sizing = {CLAY_SIZING_FIXED(btn_w), CLAY_SIZING_FIXED(btn_h)}}}) {}
    }
    nt_ui_end(s_fx.ctx);
}

static void test_clip_axis_aligned_misses_outside_clip(void) {
    declare_clip_with_child(0.0F, 0.0F, 200.0F, 200.0F, 100.0F, 100.0F, 200.0F, 100.0F, NULL);

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    nt_ui_bbox_t clip_b = nt_ui_get_bbox(s_fx.ctx, nt_ui_id("clip_outer"));
    nt_ui_bbox_t btn_b = nt_ui_get_bbox(s_fx.ctx, nt_ui_id("clipbtn"));
    TEST_ASSERT_TRUE_MESSAGE(clip_b.found, "clip_outer bbox missing");
    TEST_ASSERT_TRUE_MESSAGE(btn_b.found, "clipbtn bbox missing");
    /* btn is drawn under clip_outer's entry, so the
     * probe at (250,150) outside clip_outer rejects. */
    const uint32_t id = nt_ui_id("clipbtn");
    const bool h = nt_ui_test_hit(s_fx.ctx, id, 250.0F, 150.0F, NULL);
    nt_ui_end(s_fx.ctx);
    (void)clip_b;
    (void)btn_b;
    TEST_ASSERT_FALSE_MESSAGE(h, "inside button bbox but past clip right edge must be MISS");
}

static void test_clip_axis_aligned_hits_inside_clip(void) {
    declare_clip_with_child(0.0F, 0.0F, 200.0F, 200.0F, 100.0F, 100.0F, 200.0F, 100.0F, NULL);

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const uint32_t id = nt_ui_id("clipbtn");
    /* (150, 150): inside both clip and button. */
    const bool h = nt_ui_test_hit(s_fx.ctx, id, 150.0F, 150.0F, NULL);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(h, "inside both clip and button must be HIT");
}

/* ---- Test 3: rotated button inside an axis-aligned clip. ---- */
static void test_clip_with_rotated_button(void) {
    /* Button rotated 30° about its center; clip 400x400 covers the rotated extent. */
    const nt_ui_transform_t rot30 = {.offset_x = 0, .offset_y = 0, .rotation_z = DEG2RAD(30.0F), .scale_x = 1.0F, .scale_y = 1.0F, .scale_z = 1.0F};

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("clip_outer"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = 0.0F, .y = 0.0F}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(400.0F), CLAY_SIZING_FIXED(400.0F)}},
          .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("clipbtn"),
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {.x = 100.0F, .y = 100.0F}},
              .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(100.0F)}},
              .userData = (void *)NT_UI_DATA_XFORM(0U, &rot30, 1.0F)}) {}
    }
    nt_ui_end(s_fx.ctx);

    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const uint32_t id = nt_ui_id("clipbtn");
    const bool h_center = nt_ui_test_hit(s_fx.ctx, id, 200.0F, 150.0F, NULL);
    /* (420, 250) > clip's 400 right edge → the clip entry rejects. */
    const bool h_past_clip = nt_ui_test_hit(s_fx.ctx, id, 420.0F, 250.0F, NULL);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(h_center, "(rotated button) center inside clip + inside rotated bbox must be HIT");
    TEST_ASSERT_FALSE_MESSAGE(h_past_clip, "(rotated button) past clip right edge must be MISS regardless of rotated extent");
}

/* ---- Test 4: a clip rotated 45° about its center (200,200) cuts by the AABB of its drawn diamond, as the scissor
 *      does (58.6 .. 341.4). Its child, scrolled up-left to cover that AABB, rotates with it. ---- */
static void test_clip_rotated_parent(void) {
    const nt_ui_transform_t rot45 = {.offset_x = 0, .offset_y = 0, .rotation_z = DEG2RAD(45.0F), .scale_x = 1.0F, .scale_y = 1.0F, .scale_z = 1.0F};

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("clip_outer"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = 100.0F, .y = 100.0F}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}},
          .clip = {.horizontal = true, .vertical = true, .childOffset = {.x = -100.0F, .y = -100.0F}},
          .userData = (void *)NT_UI_DATA_XFORM(0U, &rot45, 1.0F)}) {
        CLAY({.id = CLAY_ID("clipbtn"), .layout = {.sizing = {CLAY_SIZING_FIXED(400.0F), CLAY_SIZING_FIXED(400.0F)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const uint32_t id = nt_ui_id("clipbtn");
    const bool h_center = nt_ui_test_hit(s_fx.ctx, id, 200.0F, 200.0F, NULL);
    /* (65, 65): in the AABB, outside the diamond, on the child. */
    const bool h_aabb_corner = nt_ui_test_hit(s_fx.ctx, id, 65.0F, 65.0F, NULL);
    /* (50, 200): left of the AABB, on the child. */
    const bool h_past_aabb = nt_ui_test_hit(s_fx.ctx, id, 50.0F, 200.0F, NULL);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(h_center, "(rotated clip) center must be HIT");
    TEST_ASSERT_TRUE_MESSAGE(h_aabb_corner, "(rotated clip) a drawn pixel of the AABB outside the diamond must be HIT");
    TEST_ASSERT_FALSE_MESSAGE(h_past_aabb, "(rotated clip) past the AABB must be MISS");
}

/* ---- Test 5: nested clips intersect. Outer 300x300, inner 100x100 at (50,50).
 *      A point inside the outer but outside the inner MUST MISS. ---- */
static void test_nested_clips_intersect(void) {
    /* Use non-floating children so Clay's openClipElementStack chain links each
     * descendant to its lexical clip parent (floating breaks this — see
     * declare_clip_with_child comment). Padding positions inner inside outer. */
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("clip_outer"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = 0.0F, .y = 0.0F}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(300.0F), CLAY_SIZING_FIXED(300.0F)}, .padding = {.left = 50U, .top = 50U}},
          .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("clip_inner"), .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}}, .clip = {.horizontal = true, .vertical = true}}) {
            CLAY({.id = CLAY_ID("clipbtn"), .layout = {.sizing = {CLAY_SIZING_FIXED(300.0F), CLAY_SIZING_FIXED(300.0F)}}}) {}
        }
    }
    nt_ui_end(s_fx.ctx);

    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const uint32_t id = nt_ui_id("clipbtn");
    /* (75, 75): inside both clips → HIT. */
    const bool h_in_both = nt_ui_test_hit(s_fx.ctx, id, 75.0F, 75.0F, NULL);
    /* (200, 200): inside outer (300x300), outside inner (50..150) → MISS via inner. */
    const bool h_in_outer_only = nt_ui_test_hit(s_fx.ctx, id, 200.0F, 200.0F, NULL);
    /* (10, 10): inside outer, above inner (10 < 50) → MISS via inner. */
    const bool h_above_inner = nt_ui_test_hit(s_fx.ctx, id, 10.0F, 10.0F, NULL);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(h_in_both, "nested clips: inside both must be HIT");
    TEST_ASSERT_FALSE_MESSAGE(h_in_outer_only, "nested clips: inside outer but outside inner must be MISS");
    TEST_ASSERT_FALSE_MESSAGE(h_above_inner, "nested clips: above-left of inner clip must be MISS");
}

/* A clip element hits under its parent's entry, as it draws: its own clip holds only its children, so its hit
 * padding reaches past its edge. */
static void test_clip_element_keeps_its_hit_padding(void) {
    declare_clip_with_child(100.0F, 100.0F, 200.0F, 200.0F, 100.0F, 100.0F, 50.0F, 50.0F, NULL);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const int16_t pad[4] = {16, 16, 16, 16};
    const bool padded = nt_ui_test_hit(s_fx.ctx, nt_ui_id("clip_outer"), 92.0F, 150.0F, pad);
    const bool unpadded = nt_ui_test_hit(s_fx.ctx, nt_ui_id("clip_outer"), 92.0F, 150.0F, NULL);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE(padded);
    TEST_ASSERT_FALSE(unpadded);
}

/* Padding grows the box, never its clip: a child flush with its clip's right edge does not hit past that edge. */
static void test_hit_padding_stops_at_the_clip(void) {
    declare_clip_with_child(100.0F, 100.0F, 200.0F, 200.0F, 200.0F, 100.0F, 100.0F, 50.0F, NULL);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const int16_t pad[4] = {0, 16, 0, 0};
    const bool inside = nt_ui_test_hit(s_fx.ctx, nt_ui_id("clipbtn"), 290.0F, 120.0F, pad);
    const bool past_clip = nt_ui_test_hit(s_fx.ctx, nt_ui_id("clipbtn"), 308.0F, 120.0F, pad);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE(inside);
    TEST_ASSERT_FALSE(past_clip);
}

/* A resize between frames moves clip and box together: both are read in the layout of the frame that drew them. */
static void test_resize_keeps_clip_and_box_together(void) {
    declare_clip_with_child(400.0F, 200.0F, 300.0F, 200.0F, 400.0F, 200.0F, 300.0F, 200.0F, NULL);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.mapping = {SCREEN_W, SCREEN_H, {0, 0, 1600, 1200}}, .pointers = &mouse, .pointer_count = 1, .px_per_dp = 1.0F});
    const bool hit = nt_ui_test_hit(s_fx.ctx, nt_ui_id("clipbtn"), 1100.0F, 500.0F, NULL); /* layout (550, 250) */
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE(hit);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_clip_element_keeps_its_hit_padding);
    RUN_TEST(test_hit_padding_stops_at_the_clip);
    RUN_TEST(test_resize_keeps_clip_and_box_together);
    RUN_TEST(test_clip_axis_aligned_misses_outside_clip);
    RUN_TEST(test_clip_axis_aligned_hits_inside_clip);
    RUN_TEST(test_clip_with_rotated_button);
    RUN_TEST(test_clip_rotated_parent);
    RUN_TEST(test_nested_clips_intersect);
    return UNITY_END();
}
