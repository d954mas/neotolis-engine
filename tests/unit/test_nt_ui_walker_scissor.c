#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_frame.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_internal.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;
static nt_pointer_t s_mouse;

void setUp(void) {
    nt_test_assert_install();
    memset(&s_mouse, 0, sizeof s_mouse);
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

static void read_scissor(const nt_ui_custom_frame_t *frame, void *userdata) {
    (void)frame;
    nt_gfx_test_scissor_rect(userdata);
}

/* A CUSTOM element filling its parent: it samples the scissor a draw at its place sees. */
typedef struct {
    int rect[4];
    nt_ui_custom_data_t data;
} probe_t;

static void probe_init(probe_t *p) {
    p->rect[0] = p->rect[1] = p->rect[2] = p->rect[3] = -1;
    p->data = (nt_ui_custom_data_t){.type = NT_UI_CUSTOM_TYPE_CALLBACK, .data = p->rect, .emit = read_scissor};
}

#define PROBE(p)                                                                                                                                                                                       \
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}, .custom = {.customData = &(p)->data}}) {}

/* A float attached to its parent and clipped to it (clipTo = ATTACHED_PARENT), with a probe inside. */
#define FLOAT_PROBE(p)                                                                                                                                                                                 \
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(50), CLAY_SIZING_FIXED(50)}}, .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT}}) { PROBE(p) }

static void begin(float layout_w, float layout_h, nt_ui_viewport_t vp, const float *view_proj) {
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.mapping = {layout_w, layout_h, vp}, .pointers = &s_mouse, .pointer_count = 1, .px_per_dp = 1.0F, .view_proj = view_proj});
}

static void end_and_walk(void) {
    nt_ui_end(s_fx.ctx);
    nt_ui_walk(s_fx.ctx);
}

/* A clip element of layout box b, floated over the root, with a probe inside. */
static void declare_clip(Clay_BoundingBox b, bool horizontal, bool vertical, probe_t *p) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(b.width), CLAY_SIZING_FIXED(b.height)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {b.x, b.y}},
          .clip = {.horizontal = horizontal, .vertical = vertical}}) {
        PROBE(p)
    }
}

/* One clip of box b under a layout_w x layout_h layout drawn into vp; rect gets the scissor its probe saw. */
static void walk_scaled_clip(float layout_w, float layout_h, nt_ui_viewport_t vp, Clay_BoundingBox b, bool horizontal, bool vertical, int rect[4]) {
    probe_t p;
    probe_init(&p);
    begin(layout_w, layout_h, vp, NULL);
    declare_clip(b, horizontal, vertical, &p);
    end_and_walk();
    memcpy(rect, p.rect, sizeof p.rect);
}

static void walk_clip(Clay_BoundingBox b, bool axes, int rect[4]) { walk_scaled_clip(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, b, axes, axes, rect); }

/* No clip open: the scissor is the walk's whole rect. */
static void assert_scissor_is_viewport(void) {
    const nt_ui_viewport_t vp = s_fx.ctx->mapping.viewport;
    int rect[4] = {0};
    nt_gfx_test_scissor_rect(rect);
    const int whole[4] = {vp.x, vp.y, vp.w, vp.h};
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, rect, 4);
}

// #region 2D clips
/* Clay box (100, 100, 200, 200) in an 800x600 viewport reaches gfx top-left as is, and gfx hands the backend
 * the GL rect (100, 600 - 100 - 200 = 300, 200, 200); the walk's exit sets the whole viewport back. */
static void test_scissor_top_left_to_gl_bottom_left(void) {
    int rect[4];
    walk_clip((Clay_BoundingBox){100.0F, 100.0F, 200.0F, 200.0F}, true, rect);
    const int expected[4] = {100, 100, 200, 200};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, rect, 4);
    ui_walker_fixture_end_frame(&s_fx);
    const uint32_t count = nt_gfx_fake_scissor_count();
    const int whole[4] = {0, 0, 800, 600};
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, nt_gfx_fake_scissor_at(count - 1U), 4);
    const int *gl = nt_gfx_fake_scissor_at(count - 2U);
    const int gl_expected[4] = {100, 300, 200, 200};
    TEST_ASSERT_EQUAL_INT_ARRAY(gl_expected, gl, 4);
}

/* A nested clip intersects its parent's; a draw after it is back under the parent's. */
static void test_scissor_intersection_nested(void) {
    probe_t inner;
    probe_t outer;
    probe_init(&inner);
    probe_init(&outer);
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(100)}, .padding = {.left = 50, .top = 50}}, .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(150), CLAY_SIZING_FIXED(150)}}, .clip = {.horizontal = true, .vertical = true}}){PROBE(&inner)} CLAY(
            {.layout = {.sizing = {CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(1)}}, .custom = {.customData = &outer.data}}) {}
    }
    end_and_walk();
    const int both[4] = {50, 50, 50, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(both, inner.rect, 4);
    const int parent[4] = {0, 0, 100, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(parent, outer.rect, 4);
}

/* The walk exits with the scissor at its whole rect, whatever clip it drew under. */
static void test_walker_exit_leaves_whole_scissor(void) {
    int rect[4];
    walk_clip((Clay_BoundingBox){10.0F, 10.0F, 100.0F, 100.0F}, true, rect);
    assert_scissor_is_viewport();
}

/* Clay's bounding box is viewport-local. With a viewport offset (split-screen pane), the scissor adds the offset
 * on both axes; gfx flips against the pass height, not the viewport's. */
static void test_scissor_respects_viewport_offset(void) {
    int rect[4];
    walk_scaled_clip(800.0F, 600.0F, (nt_ui_viewport_t){100, 50, 800, 600}, (Clay_BoundingBox){10.0F, 10.0F, 100.0F, 100.0F}, true, true, rect);
    const int expected[4] = {110, 60, 100, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, rect, 4);
    ui_walker_fixture_end_frame(&s_fx);
    /* The 800x600 window pass: y_gl = 600 - 60 - 100 = 440; the exit sets the viewport back after it. */
    TEST_ASSERT_EQUAL_INT(440, nt_gfx_fake_scissor_at(nt_gfx_fake_scissor_count() - 2U)[1]);
}

/* A horizontal-only clip cuts x; y spans the parent's, here the whole viewport. */
static void test_scissor_horizontal_only(void) {
    int rect[4];
    walk_scaled_clip(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){50.0F, 100.0F, 200.0F, 50.0F}, true, false, rect);
    const int expected[4] = {50, 0, 200, 600};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, rect, 4);
}

static void test_scissor_vertical_only(void) {
    int rect[4];
    walk_scaled_clip(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){50.0F, 100.0F, 200.0F, 50.0F}, false, true, rect);
    const int expected[4] = {0, 100, 800, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, rect, 4);
}

/* Zero extent at a fractional edge must not round out to a 1 px column. */
static void test_scissor_empty_clip_has_zero_extent(void) {
    int rect[4];
    walk_clip((Clay_BoundingBox){50.5F, 100.25F, 0.0F, 50.0F}, true, rect);
    TEST_ASSERT_EQUAL_INT(0, rect[2]);
    TEST_ASSERT_EQUAL_INT(50, rect[0]);
}

/* A NaN size (e.g. CLAY_SIZING_FIXED(NAN)) crashes; the corner AABB alone would turn it into a 0-width clip. */
static void test_scissor_nan_bbox_asserts(void) {
    probe_t p;
    probe_init(&p);
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
    declare_clip((Clay_BoundingBox){50.0F, 100.0F, NAN, 50.0F}, true, true, &p);
    NT_TEST_EXPECT_ASSERT(nt_ui_end(s_fx.ctx));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "clip bbox must be finite"));
}

/* LETTERBOX with unequal axis scales: 640x480 layout in a 960x600 rect at x = 320 (1.5 x 1.25). */
static void test_scissor_scaled_letterbox(void) {
    int rect[4];
    walk_scaled_clip(640.0F, 480.0F, (nt_ui_viewport_t){320, 0, 960, 600}, (Clay_BoundingBox){10.0F, 20.0F, 30.0F, 40.0F}, true, true, rect);
    /* x = 320 + 10 * 1.5 = 335, w = 45; y = 20 * 1.25 = 25, h = 50. */
    const int expected[4] = {335, 25, 45, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, rect, 4);
}

/* EXPAND at a uniform 2x. */
static void test_scissor_scaled_expand(void) {
    int rect[4];
    walk_scaled_clip(640.0F, 480.0F, (nt_ui_viewport_t){0, 0, 1280, 960}, (Clay_BoundingBox){100.0F, 50.0F, 200.0F, 100.0F}, true, true, rect);
    const int expected[4] = {200, 100, 400, 200};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, rect, 4);
}

/* Fractional scales keep exactly the pixels a fill of the clip covers (pixel centers inside). */
static void test_scissor_fractional_scale_keeps_covered_pixels(void) {
    int rect[4];
    /* 1.6x: x 10.3 -> 16.48 (first center 16.5), right 60.5 -> 96.8 (last center 96.5); y 20.7 -> 33.12, bottom 50.7 -> 81.12. */
    walk_scaled_clip(500.0F, 375.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){10.3F, 20.7F, 50.2F, 30.0F}, true, true, rect);
    const int first[4] = {16, 33, 81, 48};
    TEST_ASSERT_EQUAL_INT_ARRAY(first, rect, 4);
    /* 2.5x: x 10.3 -> 25.75, right 30.3 -> 75.75; y 0.7 -> 1.75, bottom 10.7 -> 26.75. */
    walk_scaled_clip(320.0F, 240.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){10.3F, 0.7F, 20.0F, 10.0F}, true, true, rect);
    const int second[4] = {26, 2, 50, 25};
    TEST_ASSERT_EQUAL_INT_ARRAY(second, rect, 4);
}

/* An edge on a pixel center: the pixel starts the clip on the left/top and ends it on the right/bottom
 * (half-open coverage), where rounding half up would shift the rect by one. */
static void test_scissor_edge_on_pixel_center(void) {
    int rect[4];
    walk_clip((Clay_BoundingBox){10.5F, 20.5F, 20.0F, 30.0F}, true, rect);
    const int expected[4] = {10, 20, 20, 30};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, rect, 4);
}

/* Disjoint nested clips at a fractional scale give an empty scissor. */
static void test_scissor_empty_intersection_at_fractional_scale(void) {
    probe_t p;
    probe_init(&p);
    begin(500.0F, 375.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(20.0F), CLAY_SIZING_FIXED(20.0F)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {10.3F, 10.0F}},
          .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(20.0F), CLAY_SIZING_FIXED(20.0F)}},
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {30.4F, 0.0F}, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT},
              .clip = {.horizontal = true, .vertical = true}}) {
            PROBE(&p)
        }
    }
    end_and_walk();
    TEST_ASSERT_EQUAL_INT(0, p.rect[2]);
}

/* A clip no pixel center falls in is empty: 10.0..10.2 at 1.6x is 16.0..16.32 px. */
static void test_scissor_sub_pixel_clip_is_empty(void) {
    int rect[4];
    walk_scaled_clip(500.0F, 375.0F, (nt_ui_viewport_t){0, 0, 800, 600}, (Clay_BoundingBox){10.0F, 20.0F, 0.2F, 30.0F}, true, true, rect);
    TEST_ASSERT_EQUAL_INT(16, rect[0]);
    TEST_ASSERT_EQUAL_INT(0, rect[2]);
    TEST_ASSERT_EQUAL_INT(48, rect[3]);
}

/* The first clip is cut to the UI rect too: a clip larger than the layout is the whole rect. */
static void test_first_clip_larger_than_the_layout_is_the_rect(void) {
    int rect[4];
    walk_clip((Clay_BoundingBox){-100.0F, -50.0F, 2000.0F, 2000.0F}, true, rect);
    const int whole[4] = {0, 0, 800, 600};
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, rect, 4);
}
// #endregion

// #region viewport and pass
/* One clip over the whole layout drawn into vp. */
static void walk_full_layout_clip(nt_ui_viewport_t vp) {
    int rect[4];
    walk_scaled_clip(800.0F, 600.0F, vp, (Clay_BoundingBox){0.0F, 0.0F, 800.0F, 600.0F}, true, true, rect);
    const int whole[4] = {vp.x, vp.y, vp.w, vp.h};
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, rect, 4);
}

/* A 640x480 sub-rect at (100, 80) of the 800x600 window: draws and clips inside it, flipped against the window. */
static void test_sub_rect_viewport_draws_and_clips_inside_it(void) {
    walk_full_layout_clip((nt_ui_viewport_t){100, 80, 640, 480});
    assert_scissor_is_viewport();
    ui_walker_fixture_end_frame(&s_fx);
    const int *vp = nt_gfx_fake_last_viewport_rect();
    const int gl[4] = {100, 600 - 80 - 480, 640, 480};
    TEST_ASSERT_EQUAL_INT_ARRAY(gl, vp, 4);
    TEST_ASSERT_EQUAL_INT(600 - 80 - 480, nt_gfx_fake_last_scissor_rect()[1]);
}

/* A walk into a render target flips against the target's height, not the window's. */
static void test_walk_into_render_target_flips_against_its_height(void) {
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 640, .height = 320, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    TEST_ASSERT_NOT_EQUAL_UINT32(0, target.id);
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target, .clear_depth = 1.0F});
    walk_full_layout_clip((nt_ui_viewport_t){0, 20, 640, 240});
    ui_walker_fixture_end_frame(&s_fx);
    TEST_ASSERT_EQUAL_INT(320 - 20 - 240, nt_gfx_fake_last_viewport_rect()[1]);
    TEST_ASSERT_EQUAL_INT(320 - 20 - 240, nt_gfx_fake_last_scissor_rect()[1]);
}

/* CROP: an exact size and a negative odd origin reach gfx as they are; the GL rect leaves the window too. */
static void test_crop_negative_origin_reaches_gfx(void) {
    walk_full_layout_clip((nt_ui_viewport_t){0, -301, 800, 1201});
    ui_walker_fixture_end_frame(&s_fx);
    TEST_ASSERT_EQUAL_INT(600 + 301 - 1201, nt_gfx_fake_last_viewport_rect()[1]);
}

/* A 3D context gets the same viewport: the game's view_proj maps into it. */
static void test_3d_walk_sets_the_viewport(void) {
    s_fx.ctx->use_raycast_input = true;
    const float identity[16] = {1.0F, 0, 0, 0, 0, 1.0F, 0, 0, 0, 0, 1.0F, 0, 0, 0, 0, 1.0F};
    begin(800.0F, 600.0F, (nt_ui_viewport_t){50, 60, 300, 200}, identity);
    end_and_walk();
    int vp[4];
    nt_gfx_test_viewport_rect(vp);
    const int expected[4] = {50, 60, 300, 200};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, vp, 4);
}

/* A walk that draws nothing yet still leaves the pass viewport and scissor at its rect. */
static void test_walk_before_atlas_ready_sets_the_rect(void) {
    s_fx.ctx->white_ref.atlas = nt_resource_request(nt_hash64_str("never_loaded_atlas"), NT_ASSET_ATLAS);
    begin(800.0F, 600.0F, (nt_ui_viewport_t){50, 60, 300, 200}, NULL);
    end_and_walk();
    int vp[4];
    nt_gfx_test_viewport_rect(vp);
    const int expected[4] = {50, 60, 300, 200};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, vp, 4);
    assert_scissor_is_viewport();
}
// #endregion

// #region 3D clips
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

/* A 3D clip of box b; view_proj replaces the begin's ortho before nt_ui_end resolves the clips. */
static void walk_3d_clip(Clay_BoundingBox b, const float view_proj[16], int rect[4]) {
    s_fx.ctx->use_raycast_input = true;
    float ortho[16];
    ortho_y_down(800.0F, 600.0F, ortho);
    probe_t p;
    probe_init(&p);
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, ortho);
    declare_clip(b, true, true, &p);
    memcpy(s_fx.ctx->view_proj, view_proj, sizeof s_fx.ctx->view_proj);
    end_and_walk();
    memcpy(rect, p.rect, sizeof p.rect);
}

/* A 3D clip projects through view_proj into layout pixels: an ortho over the layout keeps the clip's rows, a
 * half-size one doubles it. */
static void test_3d_clip_projects_through_view_proj(void) {
    int rect[4];
    float vp[16];
    ortho_y_down(800.0F, 600.0F, vp);
    walk_3d_clip((Clay_BoundingBox){20.0F, 10.0F, 100.0F, 50.0F}, vp, rect);
    const int same[4] = {20, 10, 100, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(same, rect, 4);
    ortho_y_down(400.0F, 300.0F, vp);
    walk_3d_clip((Clay_BoundingBox){20.0F, 10.0F, 100.0F, 50.0F}, vp, rect);
    const int doubled[4] = {40, 20, 200, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(doubled, rect, 4);
}

/* A clip wholly behind the camera shows nothing of what it holds. */
static void test_3d_clip_behind_camera_clips_everything(void) {
    float vp[16] = {0};
    vp[15] = -1.0F; /* w = -1 for every point */
    int rect[4];
    walk_3d_clip((Clay_BoundingBox){20.0F, 10.0F, 100.0F, 50.0F}, vp, rect);
    TEST_ASSERT_TRUE(rect[2] == 0 || rect[3] == 0);
}

/* A clip through both depth planes keeps the part between them. The view_proj maps layout to itself and
 * puts the near plane (z_clip = -w) at x = 49 and the far plane (z_clip = w) at x = 65:
 * z_clip = x / 8 + z - 7.125, w = 1. */
static void test_3d_clip_keeps_the_part_between_near_and_far(void) {
    float vp[16];
    ortho_y_down(800.0F, 600.0F, vp);
    vp[2] = 0.125F;
    vp[10] = 1.0F;
    vp[14] = -7.125F;
    int rect[4];
    walk_3d_clip((Clay_BoundingBox){0.0F, 10.0F, 100.0F, 50.0F}, vp, rect);
    const int front[4] = {49, 10, 16, 50};
    TEST_ASSERT_EQUAL_INT_ARRAY(front, rect, 4);
}

/* A corner just in front of the camera projects millions of pixels away; the clip stays inside the UI
 * rect, and its edges reach pixel conversion bounded. */
static void test_3d_clip_near_w_zero_stays_in_the_rect(void) {
    float vp[16] = {0};
    vp[0] = 1.0F; /* x_clip = x, w = 1e-6: x / w reaches 1e8 */
    vp[15] = 1e-6F;
    int rect[4];
    walk_3d_clip((Clay_BoundingBox){20.0F, 10.0F, 100.0F, 50.0F}, vp, rect);
    TEST_ASSERT_TRUE(rect[0] >= 0 && rect[1] >= 0 && rect[0] + rect[2] <= 800 && rect[1] + rect[3] <= 600);
}

static nt_ui_custom_frame_t s_clip_frame;
static int s_clip_frame_scissor[4];
static void record_clip_frame(const nt_ui_custom_frame_t *frame, void *userdata) {
    (void)userdata;
    s_clip_frame = *frame;
    nt_gfx_test_scissor_rect(s_clip_frame_scissor);
}

/* A biased 3D element draws nearer the camera, so larger under perspective; its clip is the AABB of the
 * box as drawn, through the same biased matrix. */
static void test_3d_clip_follows_the_depth_bias(void) {
    s_fx.ctx->use_raycast_input = true;
    s_fx.ctx->element_depth_bias_ndc = 0.2F;
    /* (x, y, z) -> (x/400 - 1, 1 - y/300, z, 1 + z): the layout at z = 0, a nearer element larger. */
    const float persp[16] = {1.0F / 400.0F, 0, 0, 0, 0, -1.0F / 300.0F, 0, 0, 0, 0, 1.0F, 1.0F, -1.0F, 1.0F, 0, 1.0F};
    probe_t p;
    probe_init(&p);
    nt_ui_custom_data_t clip_frame = {.type = NT_UI_CUSTOM_TYPE_CALLBACK, .emit = record_clip_frame};
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, persp);
    CLAY({.id = CLAY_ID("bias_root"), .layout = {.padding = {300, 0, 200, 0}}}) {
        CLAY({.id = CLAY_ID("bias_clip"),
              .layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(100)}},
              .clip = {.horizontal = true, .vertical = true},
              .custom = {.customData = &clip_frame}}) {
            CLAY({.id = CLAY_ID("bias_probe"), .layout = {.sizing = {CLAY_SIZING_FIXED(10), CLAY_SIZING_FIXED(10)}}, .custom = {.customData = &p.data}}) {}
        }
    }
    end_and_walk();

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
    TEST_ASSERT_EQUAL_INT_ARRAY(drawn, p.rect, 4);
    const int whole[4] = {0, 0, 800, 600}; /* the clip element's custom draw stays under its parent's entry */
    TEST_ASSERT_EQUAL_INT_ARRAY(whole, s_clip_frame_scissor, 4);
}
// #endregion

/* A clip element's background, border and betweenChildren separators (which scroll with the content) and its
 * children draw under its own entry: Clay emits the border and separators after the children, and one scissor
 * holds the whole run. */
static void test_clip_element_draws_under_one_scissor(void) {
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(100)}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {100, 100}},
          .backgroundColor = {0, 0, 255, 255},
          .clip = {.horizontal = true, .vertical = true, .childOffset = {0, -30}},
          .border = {.color = {255, 255, 255, 255}, .width = {.left = 1, .right = 1, .top = 1, .bottom = 1, .betweenChildren = 2}}}) {
        for (int k = 0; k < 3; ++k) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(40)}}, .backgroundColor = {255, 0, 0, 255}}) {}
        }
    }
    nt_ui_end(s_fx.ctx);
    nt_gfx_frame_execute(); /* the earlier calls of the frame reach the backend first */
    const uint32_t first = nt_gfx_fake_scissor_count();
    nt_ui_walk(s_fx.ctx);
    nt_gfx_frame_execute();
    /* GL bottom-left in the 800x600 pass: the walk's entry rect, the element's own entry, the walk's exit rect. */
    const int seq[3][4] = {{0, 0, 800, 600}, {100, 400, 200, 100}, {0, 0, 800, 600}};
    TEST_ASSERT_EQUAL_UINT32(3U, nt_gfx_fake_scissor_count() - first);
    for (uint32_t k = 0; k < 3U; ++k) {
        TEST_ASSERT_EQUAL_INT_ARRAY(seq[k], nt_gfx_fake_scissor_at(first + k), 4);
    }
    TEST_ASSERT_EQUAL_UINT32(1U, nt_ui_get_last_walk_scissor_command_count(s_fx.ctx));
}

// #region floats
/* A float clipped to its parent draws under its parent's whole clip, the outer clips included, through the
 * parent's transform. */
static void walk_float_in_transformed_clip(const nt_ui_transform_t *t, probe_t *in_clip, probe_t *in_float) {
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(300)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {0.0F, 0.0F}},
          .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(100)}, .padding = {.left = 100, .top = 50}},
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {100.0F, 50.0F}, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT},
              .clip = {.horizontal = true, .vertical = true},
              .userData = (void *)NT_UI_DATA_XFORM(0U, t, 1.0F)}) {
            PROBE(in_clip)
            FLOAT_PROBE(in_float)
        }
    }
    end_and_walk();
}

static void test_float_follows_a_translated_clip(void) {
    const nt_ui_transform_t t = {.offset_x = 50.0F, .scale_x = 1.0F, .scale_y = 1.0F, .scale_z = 1.0F};
    probe_t in_clip;
    probe_t in_float;
    probe_init(&in_clip);
    probe_init(&in_float);
    walk_float_in_transformed_clip(&t, &in_clip, &in_float);
    /* The clip (100, 50, 200, 100) moved by 50 is cut by the outer 300 x 300. */
    const int expected[4] = {150, 50, 150, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, in_clip.rect, 4);
    TEST_ASSERT_EQUAL_INT_ARRAY(in_clip.rect, in_float.rect, 4);
}

static void test_float_follows_a_scaled_clip(void) {
    const nt_ui_transform_t t = {.scale_x = 2.0F, .scale_y = 2.0F, .scale_z = 1.0F};
    probe_t in_clip;
    probe_t in_float;
    probe_init(&in_clip);
    probe_init(&in_float);
    walk_float_in_transformed_clip(&t, &in_clip, &in_float);
    /* Scaled 2x about its center (200, 100): (0, 0)..(400, 200), cut by the outer 300 x 300. */
    const int expected[4] = {0, 0, 300, 200};
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, in_clip.rect, 4);
    TEST_ASSERT_EQUAL_INT_ARRAY(in_clip.rect, in_float.rect, 4);
}

/* A clip scaled down below a pixel shows nothing, and neither does its float. */
static void test_float_in_a_collapsed_clip_draws_nothing(void) {
    nt_ui_transform_t t = nt_ui_transform_defaults();
    t.scale_x = 1.0e-6F;
    t.scale_y = 1.0e-6F;
    probe_t in_clip;
    probe_t in_float;
    probe_init(&in_clip);
    probe_init(&in_float);
    walk_float_in_transformed_clip(&t, &in_clip, &in_float);
    TEST_ASSERT_TRUE(in_float.rect[2] == 0 || in_float.rect[3] == 0);
}

/* Two clips with equal boxes but different axes: each float takes its own parent's, not the first box match. */
static void test_floats_in_equal_boxes_take_their_own_axes(void) {
    probe_t in_h;
    probe_t in_v;
    probe_init(&in_h);
    probe_init(&in_v);
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(100)}}, .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {50.0F, 60.0F}}, .clip = {.horizontal = true}}){FLOAT_PROBE(
        &in_h)} CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(100)}}, .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {50.0F, 60.0F}}, .clip = {.vertical = true}}){
        FLOAT_PROBE(&in_v)} end_and_walk();
    const int h_only[4] = {50, 0, 200, 600};
    const int v_only[4] = {0, 60, 800, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(h_only, in_h.rect, 4);
    TEST_ASSERT_EQUAL_INT_ARRAY(v_only, in_v.rect, 4);
}

/* A float clipped to a 3D clip takes the clip's projected pixels. */
static void test_float_in_a_3d_clip(void) {
    s_fx.ctx->use_raycast_input = true;
    float vp[16];
    ortho_y_down(400.0F, 300.0F, vp);
    probe_t in_float;
    probe_init(&in_float);
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, vp);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(50)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {20.0F, 10.0F}},
          .clip = {.horizontal = true, .vertical = true}}){FLOAT_PROBE(&in_float)} end_and_walk();
    const int doubled[4] = {40, 20, 200, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(doubled, in_float.rect, 4);
}

/* A frame holds NT_UI_MAX_CLIPS clips, a float on the last one included. */
static void declare_clips(int count, probe_t *in_float) {
    begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(100)}}}) {
        for (int i = 0; i < count; ++i) {
            CLAY({.id = CLAY_IDI("cap_clip", i), .layout = {.sizing = {CLAY_SIZING_FIXED(12), CLAY_SIZING_FIXED(100)}}, .clip = {.horizontal = true, .vertical = true}}) {
                if (i == count - 1) {
                    FLOAT_PROBE(in_float)
                }
            }
        }
    }
}

static void test_clip_table_holds_max_clips(void) {
    probe_t in_float;
    probe_init(&in_float);
    declare_clips(NT_UI_MAX_CLIPS, &in_float);
    end_and_walk();
    const int last[4] = {(NT_UI_MAX_CLIPS - 1) * 12, 0, 12, 100};
    TEST_ASSERT_EQUAL_INT_ARRAY(last, in_float.rect, 4);
}

static void declare_and_end_clips(int count, probe_t *in_float) {
    declare_clips(count, in_float);
    nt_ui_end(s_fx.ctx);
}

/* Clay drops last frame's clip ids at the next begin unless declared again, so frames that each declare half the
 * pool under new ids never overflow it. */
static void test_clip_pool_frees_ids_not_declared_again(void) {
    for (int frame = 0; frame < 4; ++frame) {
        begin(800.0F, 600.0F, (nt_ui_viewport_t){0, 0, 800, 600}, NULL);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(100)}}}) {
            for (int i = 0; i < NT_UI_MAX_CLIPS / 2; ++i) {
                CLAY({.id = CLAY_IDI("swap_clip", (frame * NT_UI_MAX_CLIPS) + i),
                      .layout = {.sizing = {CLAY_SIZING_FIXED(12), CLAY_SIZING_FIXED(100)}},
                      .clip = {.horizontal = true, .vertical = true}}) {}
            }
        }
        end_and_walk();
    }
    TEST_ASSERT_EQUAL_UINT32((NT_UI_MAX_CLIPS / 2) + 1, s_fx.ctx->clip_count);
}

/* Clay's clip pool, which the table matches, reports the first clip past it. */
static void test_one_clip_past_the_max_fails(void) {
    probe_t in_float;
    probe_init(&in_float);
    NT_TEST_EXPECT_ASSERT(declare_and_end_clips(NT_UI_MAX_CLIPS + 1, &in_float));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "Clay reported a contract violation"));
}
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_scissor_top_left_to_gl_bottom_left);
    RUN_TEST(test_scissor_intersection_nested);
    RUN_TEST(test_walker_exit_leaves_whole_scissor);
    RUN_TEST(test_scissor_respects_viewport_offset);
    RUN_TEST(test_scissor_horizontal_only);
    RUN_TEST(test_scissor_vertical_only);
    RUN_TEST(test_scissor_empty_clip_has_zero_extent);
    RUN_TEST(test_scissor_nan_bbox_asserts);
    RUN_TEST(test_scissor_scaled_letterbox);
    RUN_TEST(test_scissor_scaled_expand);
    RUN_TEST(test_scissor_fractional_scale_keeps_covered_pixels);
    RUN_TEST(test_scissor_edge_on_pixel_center);
    RUN_TEST(test_scissor_empty_intersection_at_fractional_scale);
    RUN_TEST(test_scissor_sub_pixel_clip_is_empty);
    RUN_TEST(test_first_clip_larger_than_the_layout_is_the_rect);
    RUN_TEST(test_sub_rect_viewport_draws_and_clips_inside_it);
    RUN_TEST(test_walk_into_render_target_flips_against_its_height);
    RUN_TEST(test_crop_negative_origin_reaches_gfx);
    RUN_TEST(test_3d_walk_sets_the_viewport);
    RUN_TEST(test_walk_before_atlas_ready_sets_the_rect);
    RUN_TEST(test_3d_clip_projects_through_view_proj);
    RUN_TEST(test_3d_clip_behind_camera_clips_everything);
    RUN_TEST(test_3d_clip_keeps_the_part_between_near_and_far);
    RUN_TEST(test_3d_clip_near_w_zero_stays_in_the_rect);
    RUN_TEST(test_3d_clip_follows_the_depth_bias);
    RUN_TEST(test_clip_element_draws_under_one_scissor);
    RUN_TEST(test_float_follows_a_translated_clip);
    RUN_TEST(test_float_follows_a_scaled_clip);
    RUN_TEST(test_float_in_a_collapsed_clip_draws_nothing);
    RUN_TEST(test_floats_in_equal_boxes_take_their_own_axes);
    RUN_TEST(test_float_in_a_3d_clip);
    RUN_TEST(test_clip_table_holds_max_clips);
    RUN_TEST(test_one_clip_past_the_max_fails);
    RUN_TEST(test_clip_pool_frees_ids_not_declared_again);
    return UNITY_END();
}
