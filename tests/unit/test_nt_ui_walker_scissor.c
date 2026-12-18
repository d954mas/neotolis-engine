#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "clay.h"
#include "graphics/nt_gfx.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_internal.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

#define MAX_TEST_CMDS 32
static Clay_RenderCommand s_test_cmds[MAX_TEST_CMDS];

void setUp(void) {
    nt_test_assert_install();
    memset(s_test_cmds, 0, sizeof s_test_cmds);
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

static void inject_frozen_cmds(int32_t count) { ui_walker_fixture_inject_cmds(&s_fx, s_test_cmds, count, MAX_TEST_CMDS); }

static void read_scissor(const nt_ui_custom_frame_t *frame, void *userdata) {
    (void)frame;
    nt_gfx_test_scissor_rect(userdata);
}

/* The walk leaves the scissor at its whole rect, so a clip is sampled by a probe inside it. */
static void set_probe(int idx, nt_ui_custom_data_t *probe, int rect[4]) {
    rect[0] = rect[1] = rect[2] = rect[3] = -1;
    *probe = (nt_ui_custom_data_t){.type = NT_UI_CUSTOM_TYPE_CALLBACK, .data = rect, .emit = read_scissor};
    s_test_cmds[idx].commandType = CLAY_RENDER_COMMAND_TYPE_CUSTOM;
    s_test_cmds[idx].renderData.custom.customData = probe;
}

/* START(bbox), a probe, END: the probe samples the scissor a draw inside the clip sees. */
static void inject_probed_clip(Clay_BoundingBox bbox, bool horizontal, bool vertical, nt_ui_custom_data_t *probe, int rect[4]) {
    s_test_cmds[0].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[0].boundingBox = bbox;
    s_test_cmds[0].renderData.clip.horizontal = horizontal;
    s_test_cmds[0].renderData.clip.vertical = vertical;
    set_probe(1, probe, rect);
    s_test_cmds[2].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    inject_frozen_cmds(3);
}

static void walk_probe_inside_clip(Clay_BoundingBox bbox, bool axes, int rect[4]) {
    nt_ui_custom_data_t probe;
    inject_probed_clip(bbox, axes, axes, &probe, rect);
    nt_ui_walk(s_fx.ctx);
}

/* No clip open: the scissor is the walk's whole rect. */
static void assert_scissor_is_viewport(void) {
    const nt_ui_viewport_t vp = s_fx.ctx->mapping.viewport;
    int rect[4] = {0};
    nt_gfx_test_scissor_rect(rect);
    const int whole[4] = {vp.x, vp.y, vp.w, vp.h};
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, rect, 4);
}

/* 8 nested SCISSOR_START / 8 SCISSOR_END must succeed (depth 8
 * is at the limit but not over). */
static void test_scissor_depth_8_ok(void) {
    for (int32_t i = 0; i < 8; ++i) {
        s_test_cmds[i].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
        s_test_cmds[i].boundingBox = (Clay_BoundingBox){.x = 0, .y = 0, .width = 800, .height = 600};
        s_test_cmds[i].renderData.clip.horizontal = true;
        s_test_cmds[i].renderData.clip.vertical = true;
    }
    for (int32_t i = 8; i < 16; ++i) {
        s_test_cmds[i].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    }
    inject_frozen_cmds(16);

    nt_ui_walk(s_fx.ctx);

    assert_scissor_is_viewport();
}

/* Hard cap NT_UI_WALKER_SCISSOR_DEPTH_CAP push asserts on overflow. */
static void test_scissor_depth_cap_asserts(void) {
    /* MAX_TEST_CMDS may be smaller than CAP+1; use a heap array sized to CAP+1. */
    const int32_t over = NT_UI_WALKER_SCISSOR_DEPTH_CAP + 1;
    Clay_RenderCommand *cmds = (Clay_RenderCommand *)calloc((size_t)over, sizeof(Clay_RenderCommand));
    TEST_ASSERT_NOT_NULL(cmds);
    for (int32_t i = 0; i < over; ++i) {
        cmds[i].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
        cmds[i].boundingBox = (Clay_BoundingBox){.x = 0, .y = 0, .width = 800, .height = 600};
        cmds[i].renderData.clip.horizontal = true;
        cmds[i].renderData.clip.vertical = true;
    }
    s_fx.ctx->frozen_cmds.internalArray = cmds;
    s_fx.ctx->frozen_cmds.length = over;
    s_fx.ctx->frozen_cmds.capacity = over;

    NT_TEST_EXPECT_ASSERT(nt_ui_walk(s_fx.ctx));
    free(cmds);
}

/* 2 SCISSOR_START + 1 SCISSOR_END leaves depth > 0
 * at walk exit -> the final NT_ASSERT(depth == 0) must fire. */
static void test_scissor_unbalanced_asserts_at_exit(void) {
    s_test_cmds[0].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[0].boundingBox = (Clay_BoundingBox){.x = 0, .y = 0, .width = 800, .height = 600};
    s_test_cmds[0].renderData.clip.horizontal = true;
    s_test_cmds[0].renderData.clip.vertical = true;
    s_test_cmds[1].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[1].boundingBox = (Clay_BoundingBox){.x = 0, .y = 0, .width = 800, .height = 600};
    s_test_cmds[1].renderData.clip.horizontal = true;
    s_test_cmds[1].renderData.clip.vertical = true;
    s_test_cmds[2].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    inject_frozen_cmds(3);

    NT_TEST_EXPECT_ASSERT(nt_ui_walk(s_fx.ctx));
}

/* Clay scissor (x=100, y=100, w=200, h=200) in an 800x600 viewport reaches gfx top-left as is, and
 * gfx hands the backend the GL rect (100, 600 - 100 - 200 = 300, 200, 200); the END that follows sets
 * the whole viewport back. */
static void test_scissor_top_left_to_gl_bottom_left(void) {
    int rect[4];
    walk_probe_inside_clip((Clay_BoundingBox){.x = 100.0F, .y = 100.0F, .width = 200.0F, .height = 200.0F}, true, rect);
    TEST_ASSERT_EQUAL_INT(100, rect[0]);
    TEST_ASSERT_EQUAL_INT(100, rect[1]);
    TEST_ASSERT_EQUAL_INT(200, rect[2]);
    TEST_ASSERT_EQUAL_INT(200, rect[3]);
    ui_walker_fixture_end_frame(&s_fx);
    const uint32_t count = nt_gfx_fake_scissor_count();
    const int whole[4] = {0, 0, 800, 600};
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, nt_gfx_fake_scissor_at(count - 1U), 4);
    const int *gl = nt_gfx_fake_scissor_at(count - 2U);
    TEST_ASSERT_EQUAL_INT(100, gl[0]);
    TEST_ASSERT_EQUAL_INT(300, gl[1]);
    TEST_ASSERT_EQUAL_INT(200, gl[2]);
    TEST_ASSERT_EQUAL_INT(200, gl[3]);
}

/* Nested scissor intersects, not replaces. */
static void test_scissor_intersection_nested(void) {
    s_test_cmds[0].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[0].boundingBox = (Clay_BoundingBox){.x = 0.0F, .y = 0.0F, .width = 100.0F, .height = 100.0F};
    s_test_cmds[0].renderData.clip.horizontal = true;
    s_test_cmds[0].renderData.clip.vertical = true;
    s_test_cmds[1].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[1].boundingBox = (Clay_BoundingBox){.x = 50.0F, .y = 50.0F, .width = 150.0F, .height = 150.0F};
    s_test_cmds[1].renderData.clip.horizontal = true;
    s_test_cmds[1].renderData.clip.vertical = true;
    int inner[4];
    int rect[4];
    nt_ui_custom_data_t inner_probe;
    nt_ui_custom_data_t outer_probe;
    set_probe(2, &inner_probe, inner);
    s_test_cmds[3].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    set_probe(4, &outer_probe, rect);
    s_test_cmds[5].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    inject_frozen_cmds(6);

    nt_ui_walk(s_fx.ctx);

    const int both[4] = {50, 50, 50, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(both, inner, 4);
    /* Popping the inner clip re-applies the outer rect (0, 0, 100, 100). */
    TEST_ASSERT_EQUAL_INT(0, rect[0]);
    TEST_ASSERT_EQUAL_INT(0, rect[1]);
    TEST_ASSERT_EQUAL_INT(100, rect[2]);
    TEST_ASSERT_EQUAL_INT(100, rect[3]);
}

/* The walk exits with the scissor at its whole rect, whatever clip it opened. */
static void test_walker_exit_leaves_whole_scissor(void) {
    s_test_cmds[0].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[0].boundingBox = (Clay_BoundingBox){.x = 10, .y = 10, .width = 100, .height = 100};
    s_test_cmds[0].renderData.clip.horizontal = true;
    s_test_cmds[0].renderData.clip.vertical = true;
    s_test_cmds[1].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    inject_frozen_cmds(2);

    nt_ui_walk(s_fx.ctx);

    assert_scissor_is_viewport();
}

/* Clay's bounding box is viewport-local. With a viewport offset (split-screen pane), the scissor adds
 * the offset on both axes; gfx flips against the pass height, not the viewport's. */
static void test_scissor_respects_viewport_offset(void) {
    /* Local scissor at (10, 10) in an unscaled viewport that starts at (100, 50). */
    int rect[4];
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 10.0F, .y = 10.0F, .width = 100.0F, .height = 100.0F}, true, true, &probe, rect);
    s_fx.ctx->mapping.viewport = (nt_ui_viewport_t){100, 50, 800, 600};

    nt_ui_walk(s_fx.ctx);

    TEST_ASSERT_EQUAL_INT_MESSAGE(110, rect[0], "scissor x must include viewport offset");
    TEST_ASSERT_EQUAL_INT_MESSAGE(60, rect[1], "scissor y must include viewport offset");
    TEST_ASSERT_EQUAL_INT(100, rect[2]);
    TEST_ASSERT_EQUAL_INT(100, rect[3]);
    ui_walker_fixture_end_frame(&s_fx);
    /* The 800x600 window pass: y_gl = 600 - 60 - 100 = 440; the END after it sets the viewport back. */
    TEST_ASSERT_EQUAL_INT(440, nt_gfx_fake_scissor_at(nt_gfx_fake_scissor_count() - 2U)[1]);
}

/* clip.horizontal=true, clip.vertical=false: only x is clipped. y/h
 * should span the full viewport. */
static void test_scissor_horizontal_only(void) {
    int rect[4];
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 50.0F, .y = 100.0F, .width = 200.0F, .height = 50.0F}, true, false, &probe, rect);

    nt_ui_walk(s_fx.ctx);

    /* x = 50, w = 200 (clipped). y = 0, h = 600 (unclipped -> full viewport). */
    TEST_ASSERT_EQUAL_INT_MESSAGE(50, rect[0], "x must be clipped");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, rect[1], "y must span full viewport");
    TEST_ASSERT_EQUAL_INT_MESSAGE(200, rect[2], "w must be clipped");
    TEST_ASSERT_EQUAL_INT_MESSAGE(600, rect[3], "h must span full viewport");
}

/* clip.horizontal=false, clip.vertical=true: only y is clipped. */
static void test_scissor_vertical_only(void) {
    int rect[4];
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 50.0F, .y = 100.0F, .width = 200.0F, .height = 50.0F}, false, true, &probe, rect);

    nt_ui_walk(s_fx.ctx);

    /* x = 0, w = 800 (unclipped). y = 100, h = 50 (clipped). */
    TEST_ASSERT_EQUAL_INT(0, rect[0]);
    TEST_ASSERT_EQUAL_INT(100, rect[1]);
    TEST_ASSERT_EQUAL_INT(800, rect[2]);
    TEST_ASSERT_EQUAL_INT(50, rect[3]);
}

/* Both axes false + bbox set is Clay's floating clipTo=ATTACHED_PARENT marker
 * (clay.h:2695-2701). Walker must clip to bbox on BOTH axes -- not full viewport. */
static void test_scissor_neither_axis_clips_to_bbox(void) {
    int rect[4];
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 50.0F, .y = 100.0F, .width = 200.0F, .height = 50.0F}, false, false, &probe, rect);

    nt_ui_walk(s_fx.ctx);
    TEST_ASSERT_EQUAL_INT(50, rect[0]);
    TEST_ASSERT_EQUAL_INT(100, rect[1]);
    TEST_ASSERT_EQUAL_INT(200, rect[2]);
    TEST_ASSERT_EQUAL_INT(50, rect[3]);
}

/* A float attached to a collapsed clip element gets an empty marker; its subtree draws under a 0-area scissor. */
static void test_scissor_empty_floating_marker_culls(void) {
    int rect[4];
    walk_probe_inside_clip((Clay_BoundingBox){.x = 50.5F, .y = 100.25F, .width = 0.0F, .height = 50.0F}, false, rect);
    TEST_ASSERT_EQUAL_INT(0, rect[2]);
    walk_probe_inside_clip((Clay_BoundingBox){.x = 50.5F, .y = 100.25F, .width = 200.0F, .height = 0.0F}, false, rect);
    TEST_ASSERT_EQUAL_INT(0, rect[3]);
}

/* Zero extent at a fractional edge must not round out to a 1 px column. */
static void test_scissor_empty_clip_has_zero_extent(void) {
    int rect[4];
    walk_probe_inside_clip((Clay_BoundingBox){.x = 50.5F, .y = 100.25F, .width = 0.0F, .height = 50.0F}, true, rect);
    TEST_ASSERT_EQUAL_INT(0, rect[2]);
    TEST_ASSERT_EQUAL_INT(50, rect[0]);
}

/* A NaN size (e.g. CLAY_SIZING_FIXED(NAN)) crashes; the corner AABB alone would turn it into a 0-width clip. */
static void test_scissor_nan_bbox_asserts(void) {
    s_test_cmds[0].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[0].boundingBox = (Clay_BoundingBox){.x = 50.0F, .y = 100.0F, .width = NAN, .height = 50.0F};
    s_test_cmds[1].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    inject_frozen_cmds(2);
    NT_TEST_EXPECT_ASSERT(nt_ui_walk(s_fx.ctx));
}

/* One clip under a layout of layout_w x layout_h drawn into `vp`; the scissor gfx got. */
static void walk_scaled_clip(float layout_w, float layout_h, nt_ui_viewport_t vp, Clay_BoundingBox bbox, bool horizontal, bool vertical, int rect[4]) {
    nt_ui_custom_data_t probe;
    inject_probed_clip(bbox, horizontal, vertical, &probe, rect);
    s_fx.ctx->mapping.layout_w = layout_w;
    s_fx.ctx->mapping.layout_h = layout_h;
    s_fx.ctx->mapping.viewport = vp;
    nt_ui_walk(s_fx.ctx);
}

/* LETTERBOX with unequal axis scales: 640x480 layout in a 960x600 rect at x = 320 (1.5 x 1.25). */
static void test_scissor_scaled_letterbox(void) {
    int rect[4];
    walk_scaled_clip(640.0F, 480.0F, (nt_ui_viewport_t){320, 0, 960, 600}, (Clay_BoundingBox){.x = 10.0F, .y = 20.0F, .width = 30.0F, .height = 40.0F}, true, true, rect);
    /* x = 320 + 10 * 1.5 = 335, w = 45; y = 20 * 1.25 = 25, h = 50. */
    TEST_ASSERT_EQUAL_INT(335, rect[0]);
    TEST_ASSERT_EQUAL_INT(25, rect[1]);
    TEST_ASSERT_EQUAL_INT(45, rect[2]);
    TEST_ASSERT_EQUAL_INT(50, rect[3]);
}

/* EXPAND at a uniform 2x. */
static void test_scissor_scaled_expand(void) {
    int rect[4];
    walk_scaled_clip(640.0F, 480.0F, (nt_ui_viewport_t){0, 0, 1280, 960}, (Clay_BoundingBox){.x = 100.0F, .y = 50.0F, .width = 200.0F, .height = 100.0F}, true, true, rect);
    TEST_ASSERT_EQUAL_INT(200, rect[0]);
    TEST_ASSERT_EQUAL_INT(100, rect[1]);
    TEST_ASSERT_EQUAL_INT(400, rect[2]);
    TEST_ASSERT_EQUAL_INT(200, rect[3]);
}

/* Fractional scales keep exactly the pixels a fill of the clip covers (pixel centers inside). */
static void test_scissor_fractional_scale_keeps_covered_pixels(void) {
    int rect[4];
    /* 1.6x: x 10.3 -> 16.48 (first center 16.5), right 60.5 -> 96.8 (last center 96.5); y 20.7 -> 33.12, bottom 50.7 -> 81.12. */
    walk_scaled_clip(500.0F, 375.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){.x = 10.3F, .y = 20.7F, .width = 50.2F, .height = 30.0F}, true, true, rect);
    TEST_ASSERT_EQUAL_INT(16, rect[0]);
    TEST_ASSERT_EQUAL_INT(33, rect[1]);
    TEST_ASSERT_EQUAL_INT(81, rect[2]);
    TEST_ASSERT_EQUAL_INT(48, rect[3]);
    /* 2.5x: x 10.3 -> 25.75, right 30.3 -> 75.75; y 0.7 -> 1.75, bottom 10.7 -> 26.75. */
    walk_scaled_clip(320.0F, 240.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){.x = 10.3F, .y = 0.7F, .width = 20.0F, .height = 10.0F}, true, true, rect);
    TEST_ASSERT_EQUAL_INT(26, rect[0]);
    TEST_ASSERT_EQUAL_INT(2, rect[1]);
    TEST_ASSERT_EQUAL_INT(50, rect[2]);
    TEST_ASSERT_EQUAL_INT(25, rect[3]);
}

/* An edge on a pixel center: the pixel starts the clip on the left/top and ends it on the right/bottom
 * (half-open coverage), where rounding half up would shift the rect by one. */
static void test_scissor_edge_on_pixel_center(void) {
    int rect[4];
    walk_scaled_clip(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){.x = 10.5F, .y = 20.5F, .width = 20.0F, .height = 30.0F}, true, true, rect);
    TEST_ASSERT_EQUAL_INT(10, rect[0]);
    TEST_ASSERT_EQUAL_INT(20, rect[1]);
    TEST_ASSERT_EQUAL_INT(20, rect[2]);
    TEST_ASSERT_EQUAL_INT(30, rect[3]);
}

/* Disjoint nested clips at a fractional scale give an empty scissor. */
static void test_scissor_empty_intersection_at_fractional_scale(void) {
    s_test_cmds[0].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[0].boundingBox = (Clay_BoundingBox){.x = 10.3F, .y = 10.0F, .width = 20.0F, .height = 20.0F};
    s_test_cmds[0].renderData.clip.horizontal = true;
    s_test_cmds[0].renderData.clip.vertical = true;
    s_test_cmds[1].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[1].boundingBox = (Clay_BoundingBox){.x = 40.7F, .y = 10.0F, .width = 20.0F, .height = 20.0F};
    s_test_cmds[1].renderData.clip.horizontal = true;
    s_test_cmds[1].renderData.clip.vertical = true;
    s_test_cmds[2].commandType = CLAY_RENDER_COMMAND_TYPE_CUSTOM;
    int rect[4] = {-1, -1, -1, -1};
    nt_ui_custom_data_t probe = {.type = NT_UI_CUSTOM_TYPE_CALLBACK, .data = rect, .emit = read_scissor};
    s_test_cmds[2].renderData.custom.customData = &probe;
    s_test_cmds[3].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    s_test_cmds[4].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    inject_frozen_cmds(5);
    s_fx.ctx->mapping.layout_w = 500.0F;
    s_fx.ctx->mapping.layout_h = 375.0F;
    nt_ui_walk(s_fx.ctx);
    TEST_ASSERT_EQUAL_INT(0, rect[2]);
}

/* A clip no pixel center falls in is empty: 10.0..10.2 at 1.6x is 16.0..16.32 px. */
static void test_scissor_sub_pixel_clip_is_empty(void) {
    int rect[4];
    walk_scaled_clip(500.0F, 375.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){.x = 10.0F, .y = 20.0F, .width = 0.2F, .height = 30.0F}, true, true, rect);
    TEST_ASSERT_EQUAL_INT(16, rect[0]);
    TEST_ASSERT_EQUAL_INT(0, rect[2]);
    TEST_ASSERT_EQUAL_INT(48, rect[3]);
}

/* One clip over the whole layout: the walk's root clip, the rect gfx gets and the backend's GL rects all come
 * from the one viewport. */
static void inject_full_layout_clip(void) {
    s_test_cmds[0].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
    s_test_cmds[0].boundingBox = (Clay_BoundingBox){.x = 0.0F, .y = 0.0F, .width = 800.0F, .height = 600.0F};
    s_test_cmds[0].renderData.clip.horizontal = true;
    s_test_cmds[0].renderData.clip.vertical = true;
    s_test_cmds[1].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    inject_frozen_cmds(2);
}

/* A 640x480 sub-rect at (100, 80) of the 800x600 window: draws and clips inside it, flipped against the window. */
static void test_sub_rect_viewport_draws_and_clips_inside_it(void) {
    inject_full_layout_clip();
    s_fx.ctx->mapping.viewport = (nt_ui_viewport_t){100, 80, 640, 480};
    nt_ui_walk(s_fx.ctx);
    int rect[4];
    nt_gfx_test_scissor_rect(rect);
    TEST_ASSERT_EQUAL_INT(100, rect[0]);
    TEST_ASSERT_EQUAL_INT(80, rect[1]);
    TEST_ASSERT_EQUAL_INT(640, rect[2]);
    TEST_ASSERT_EQUAL_INT(480, rect[3]);
    float corner[2];
    nt_ui_layout_to_screen(s_fx.ctx, (const float[2]){800.0F, 600.0F}, corner);
    TEST_ASSERT_EQUAL_INT(740, (int)corner[0]);
    TEST_ASSERT_EQUAL_INT(560, (int)corner[1]);
    ui_walker_fixture_end_frame(&s_fx);
    const int *vp = nt_gfx_fake_last_viewport_rect();
    TEST_ASSERT_EQUAL_INT(100, vp[0]);
    TEST_ASSERT_EQUAL_INT(600 - 80 - 480, vp[1]);
    TEST_ASSERT_EQUAL_INT(640, vp[2]);
    TEST_ASSERT_EQUAL_INT(480, vp[3]);
    TEST_ASSERT_EQUAL_INT(600 - 80 - 480, nt_gfx_fake_last_scissor_rect()[1]);
}

/* A walk into a render target flips against the target's height, not the window's. */
static void test_walk_into_render_target_flips_against_its_height(void) {
    inject_full_layout_clip();
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 640, .height = 320, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, target.id);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_depth = 1.0F});
    s_fx.ctx->mapping.viewport = (nt_ui_viewport_t){0, 20, 640, 240};
    nt_ui_walk(s_fx.ctx);
    ui_walker_fixture_end_frame(&s_fx);
    TEST_ASSERT_EQUAL_INT(320 - 20 - 240, nt_gfx_fake_last_viewport_rect()[1]);
    TEST_ASSERT_EQUAL_INT(320 - 20 - 240, nt_gfx_fake_last_scissor_rect()[1]);
}

/* CROP: an exact size and a negative odd origin reach gfx as they are; the GL rect leaves the window too. */
static void test_crop_negative_origin_reaches_gfx(void) {
    inject_full_layout_clip();
    s_fx.ctx->mapping.viewport = (nt_ui_viewport_t){0, -301, 800, 1201};
    nt_ui_walk(s_fx.ctx);
    int rect[4];
    nt_gfx_test_scissor_rect(rect);
    TEST_ASSERT_EQUAL_INT(-301, rect[1]);
    TEST_ASSERT_EQUAL_INT(1201, rect[3]);
    ui_walker_fixture_end_frame(&s_fx);
    TEST_ASSERT_EQUAL_INT(600 + 301 - 1201, nt_gfx_fake_last_viewport_rect()[1]);
}

/* A 3D context gets the same viewport: the game's view_proj maps into it. */
static void test_3d_walk_sets_the_viewport(void) {
    s_fx.ctx->use_raycast_input = true;
    inject_frozen_cmds(0);
    s_fx.ctx->mapping.viewport = (nt_ui_viewport_t){50, 60, 300, 200};
    nt_ui_walk(s_fx.ctx);
    int vp[4];
    nt_gfx_test_viewport_rect(vp);
    TEST_ASSERT_EQUAL_INT(50, vp[0]);
    TEST_ASSERT_EQUAL_INT(60, vp[1]);
    TEST_ASSERT_EQUAL_INT(300, vp[2]);
    TEST_ASSERT_EQUAL_INT(200, vp[3]);
}

/* A Y-down ortho over [0, w] x [0, h] (column-major, z unused). */
static void ortho_y_down(float w, float h, float out[16]) {
    memset(out, 0, 16 * sizeof(float));
    out[0] = 2.0F / w;
    out[5] = -2.0F / h;
    out[10] = -1.0F;
    out[12] = -1.0F;
    out[13] = 1.0F;
    out[15] = 1.0F;
}

static void walk_3d_clip(float ortho_w, float ortho_h, int rect[4]) {
    s_fx.ctx->use_raycast_input = true;
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 20.0F, .y = 10.0F, .width = 100.0F, .height = 50.0F}, true, true, &probe, rect);
    ortho_y_down(ortho_w, ortho_h, s_fx.ctx->view_proj); /* after the fixture's begin */
    nt_ui_walk(s_fx.ctx);
}

/* A 3D clip projects through view_proj into layout pixels: an ortho over the layout keeps the clip's rows, a
 * half-size one doubles it. */
static void test_3d_clip_projects_through_view_proj(void) {
    int rect[4];
    walk_3d_clip(800.0F, 600.0F, rect);
    const int same[4] = {20, 10, 100, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(same, rect, 4);
    walk_3d_clip(400.0F, 300.0F, rect);
    const int doubled[4] = {40, 20, 200, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(doubled, rect, 4);
}

/* A clip wholly behind the camera shows nothing of what it holds. */
static void test_3d_clip_behind_camera_clips_everything(void) {
    s_fx.ctx->use_raycast_input = true;
    int rect[4];
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 20.0F, .y = 10.0F, .width = 100.0F, .height = 50.0F}, true, true, &probe, rect);
    memset(s_fx.ctx->view_proj, 0, sizeof s_fx.ctx->view_proj);
    s_fx.ctx->view_proj[15] = -1.0F; /* w = -1 for every point */
    nt_ui_walk(s_fx.ctx);
    TEST_ASSERT_TRUE(rect[2] == 0 || rect[3] == 0);
}

/* A clip through both depth planes keeps the part between them. The view_proj maps layout to itself and
 * puts the near plane (z_clip = -w) at x = 49 and the far plane (z_clip = w) at x = 65:
 * z_clip = x / 8 + z - 7.125, w = 1. */
static void test_3d_clip_keeps_the_part_between_near_and_far(void) {
    s_fx.ctx->use_raycast_input = true;
    int rect[4];
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 0.0F, .y = 10.0F, .width = 100.0F, .height = 50.0F}, true, true, &probe, rect);
    ortho_y_down(800.0F, 600.0F, s_fx.ctx->view_proj);
    s_fx.ctx->view_proj[2] = 0.125F;
    s_fx.ctx->view_proj[10] = 1.0F;
    s_fx.ctx->view_proj[14] = -7.125F;
    nt_ui_walk(s_fx.ctx);
    const int front[4] = {49, 10, 16, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(front, rect, 4);
}

/* A corner just in front of the camera projects millions of pixels away; the clip stays inside the UI
 * rect, and its edges reach pixel conversion bounded. */
static void test_3d_clip_near_w_zero_stays_in_the_rect(void) {
    s_fx.ctx->use_raycast_input = true;
    int rect[4];
    nt_ui_custom_data_t probe;
    inject_probed_clip((Clay_BoundingBox){.x = 20.0F, .y = 10.0F, .width = 100.0F, .height = 50.0F}, true, true, &probe, rect);
    memset(s_fx.ctx->view_proj, 0, sizeof s_fx.ctx->view_proj);
    s_fx.ctx->view_proj[0] = 1.0F; /* x_clip = x, w = 1e-6: x / w reaches 1e8 */
    s_fx.ctx->view_proj[15] = 1e-6F;
    nt_ui_walk(s_fx.ctx);
    TEST_ASSERT_TRUE(rect[0] >= 0 && rect[1] >= 0 && rect[0] + rect[2] <= 800 && rect[1] + rect[3] <= 600);
}

/* The first clip is clamped to the UI rect too: a clip larger than the layout is the whole rect. */
static void test_first_clip_larger_than_the_layout_is_the_rect(void) {
    int rect[4];
    walk_probe_inside_clip((Clay_BoundingBox){.x = -100.0F, .y = -50.0F, .width = 2000.0F, .height = 2000.0F}, true, rect);
    const int whole[4] = {0, 0, 800, 600};
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, rect, 4);
}

static nt_ui_custom_frame_t s_clip_frame;
static void record_clip_frame(const nt_ui_custom_frame_t *frame, void *userdata) {
    (void)userdata;
    s_clip_frame = *frame;
}

/* A biased 3D element draws nearer the camera, so larger under perspective; its clip is the AABB of the
 * box as drawn, through the same biased matrix. */
static void test_3d_clip_follows_the_depth_bias(void) {
    s_fx.ctx->use_raycast_input = true;
    s_fx.ctx->element_depth_bias_ndc = 0.2F;
    /* (x, y, z) -> (x/400 - 1, 1 - y/300, z, 1 + z): the layout at z = 0, a nearer element larger. */
    const float persp[16] = {1.0F / 400.0F, 0, 0, 0, 0, -1.0F / 300.0F, 0, 0, 0, 0, 1.0F, 1.0F, -1.0F, 1.0F, 0, 1.0F};
    int rect[4] = {-1, -1, -1, -1};
    nt_ui_custom_data_t clip_frame = {.type = NT_UI_CUSTOM_TYPE_CALLBACK, .emit = record_clip_frame};
    nt_ui_custom_data_t probe = {.type = NT_UI_CUSTOM_TYPE_CALLBACK, .data = rect, .emit = read_scissor};
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1, .view_proj = persp));
    CLAY({.id = CLAY_ID("bias_root"), .layout = {.padding = {300, 0, 200, 0}}}) {
        CLAY({.id = CLAY_ID("bias_clip"),
              .layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(100)}},
              .clip = {.horizontal = true, .vertical = true},
              .custom = {.customData = &clip_frame}}) {
            CLAY({.id = CLAY_ID("bias_probe"), .layout = {.sizing = {CLAY_SIZING_FIXED(10), CLAY_SIZING_FIXED(10)}}, .custom = {.customData = &probe}}) {}
        }
    }
    nt_ui_end(s_fx.ctx);
    nt_ui_walk(s_fx.ctx);

    const float *m = s_clip_frame.world_mat4;
    TEST_ASSERT_TRUE(m[14] < 0.0F); /* the clip element is biased toward the camera */
    const Clay_BoundingBox box = ((const Clay_RenderCommand *)s_clip_frame.clay_cmd)->boundingBox;
    const float corners[4][2] = {{box.x, box.y}, {box.x + box.width, box.y}, {box.x + box.width, box.y + box.height}, {box.x, box.y + box.height}};
    float lo[2] = {INFINITY, INFINITY};
    float hi[2] = {-INFINITY, -INFINITY};
    for (int k = 0; k < 4; ++k) {
        const float x = (m[0] * corners[k][0]) + (m[4] * corners[k][1]) + m[12];
        const float y = (m[1] * corners[k][0]) + (m[5] * corners[k][1]) + m[13];
        const float z = (m[2] * corners[k][0]) + (m[6] * corners[k][1]) + m[14];
        const float w = 1.0F + z;
        const float px = ((((x / 400.0F) - 1.0F) / w) * 0.5F + 0.5F) * 800.0F;
        const float py = (0.5F - ((1.0F - (y / 300.0F)) / w) * 0.5F) * 600.0F;
        lo[0] = fminf(lo[0], px);
        lo[1] = fminf(lo[1], py);
        hi[0] = fmaxf(hi[0], px);
        hi[1] = fmaxf(hi[1], py);
    }
    const int l = (int)ceilf(lo[0] - 0.5F);
    const int t = (int)ceilf(lo[1] - 0.5F);
    const int drawn[4] = {l, t, (int)ceilf(hi[0] - 0.5F) - l, (int)ceilf(hi[1] - 0.5F) - t};
    TEST_ASSERT_TRUE(drawn[2] > 200); /* the bias shows: wider than the unbiased 200 */
    TEST_ASSERT_EQUAL_INT_ARRAY(drawn, rect, 4);
}

/* A walk that draws nothing yet still leaves the pass viewport and scissor at its rect. */
static void test_walk_before_atlas_ready_sets_the_rect(void) {
    inject_frozen_cmds(0);
    s_fx.ctx->mapping.viewport = (nt_ui_viewport_t){50, 60, 300, 200};
    s_fx.ctx->atlas.id = 0;
    nt_ui_walk(s_fx.ctx);
    int vp[4];
    nt_gfx_test_viewport_rect(vp);
    const int expected[4] = {50, 60, 300, 200};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, vp, 4);
    assert_scissor_is_viewport();
}

/* T6: depth exactly at CAP (64) must succeed. */
static void test_scissor_depth_at_cap_ok(void) {
    const int32_t cap = NT_UI_WALKER_SCISSOR_DEPTH_CAP;
    const int32_t total = cap * 2; /* push + pop each */
    Clay_RenderCommand *cmds = (Clay_RenderCommand *)calloc((size_t)total, sizeof(Clay_RenderCommand));
    TEST_ASSERT_NOT_NULL(cmds);
    for (int32_t i = 0; i < cap; ++i) {
        cmds[i].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_START;
        cmds[i].boundingBox = (Clay_BoundingBox){.x = 0, .y = 0, .width = 800, .height = 600};
        cmds[i].renderData.clip.horizontal = true;
        cmds[i].renderData.clip.vertical = true;
    }
    for (int32_t i = cap; i < total; ++i) {
        cmds[i].commandType = CLAY_RENDER_COMMAND_TYPE_SCISSOR_END;
    }
    ui_walker_fixture_inject_cmds(&s_fx, cmds, total, total);

    nt_ui_walk(s_fx.ctx);
    assert_scissor_is_viewport();
    free(cmds);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_scissor_depth_8_ok);
    RUN_TEST(test_scissor_depth_at_cap_ok);
    RUN_TEST(test_scissor_depth_cap_asserts);
    RUN_TEST(test_scissor_unbalanced_asserts_at_exit);
    RUN_TEST(test_scissor_top_left_to_gl_bottom_left);
    RUN_TEST(test_scissor_intersection_nested);
    RUN_TEST(test_walker_exit_leaves_whole_scissor);
    RUN_TEST(test_scissor_respects_viewport_offset);
    RUN_TEST(test_scissor_horizontal_only);
    RUN_TEST(test_scissor_vertical_only);
    RUN_TEST(test_scissor_neither_axis_clips_to_bbox);
    RUN_TEST(test_scissor_empty_floating_marker_culls);
    RUN_TEST(test_scissor_empty_clip_has_zero_extent);
    RUN_TEST(test_scissor_fractional_scale_keeps_covered_pixels);
    RUN_TEST(test_scissor_edge_on_pixel_center);
    RUN_TEST(test_scissor_empty_intersection_at_fractional_scale);
    RUN_TEST(test_scissor_sub_pixel_clip_is_empty);
    RUN_TEST(test_sub_rect_viewport_draws_and_clips_inside_it);
    RUN_TEST(test_walk_into_render_target_flips_against_its_height);
    RUN_TEST(test_crop_negative_origin_reaches_gfx);
    RUN_TEST(test_3d_walk_sets_the_viewport);
    RUN_TEST(test_3d_clip_projects_through_view_proj);
    RUN_TEST(test_3d_clip_behind_camera_clips_everything);
    RUN_TEST(test_3d_clip_keeps_the_part_between_near_and_far);
    RUN_TEST(test_3d_clip_near_w_zero_stays_in_the_rect);
    RUN_TEST(test_first_clip_larger_than_the_layout_is_the_rect);
    RUN_TEST(test_3d_clip_follows_the_depth_bias);
    RUN_TEST(test_walk_before_atlas_ready_sets_the_rect);
    RUN_TEST(test_scissor_nan_bbox_asserts);
    RUN_TEST(test_scissor_scaled_letterbox);
    RUN_TEST(test_scissor_scaled_expand);
    return UNITY_END();
}
