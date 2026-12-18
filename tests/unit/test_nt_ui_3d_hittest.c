/* 3D raycast hit-test.
 *
 * Validates use_raycast_input=true path: the frame's view_proj caches its inverse,
 * ui_hit_test unprojects pixel → world ray → widget local → bbox.
 *
 * Asymmetric test data: NON-square bbox 200×60 at non-origin (150, 80) within
 * an 800×600 viewport. Ortho view_proj matches the engine's GL Y-up convention. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "input/nt_input.h"
#include "math/nt_math.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_debug_hit_zones.h"
#include "ui/nt_ui_input.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_modal.h"
#include "ui/nt_ui_popup.h"
#include "ui/nt_ui_scroll.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

#define SCREEN_W 800.0F
#define SCREEN_H 600.0F
#define BBOX_X 150.0F
#define BBOX_Y 80.0F
#define BBOX_W 200.0F
#define BBOX_H 60.0F

/* Builds a 3D ctx via the fixture's bind-all path but recreates the ctx with use_raycast_input=true. */
static void setup_3d_ctx(void) {
    /* Tear down the fixture's 2D ctx and rebuild with the 3D flag. */
    nt_ui_destroy_context(s_fx.ctx);
    nt_ui_create_desc_t desc = nt_ui_create_desc_defaults();
    desc.use_raycast_input = true;
    s_fx.ctx = nt_ui_create_context(s_arena, sizeof s_arena, &desc);
    TEST_ASSERT_NOT_NULL(s_fx.ctx);
    nt_ui_set_font(s_fx.ctx, 0U, s_fx.stub_font);
    nt_ui_set_atlas_white_region(s_fx.ctx, s_fx.atlas.handle, s_fx.atlas.white_region_idx);
    nt_ui_set_sprite_material(s_fx.ctx, s_fx.sprite_material);
    nt_ui_set_text_material(s_fx.ctx, s_fx.text_material);
}

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
    setup_3d_ctx();
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

/* Y-DOWN ortho — matches Clay layout convention so baked.m (no Y-flip in 3D ctx)
 * maps Clay (Y-down) directly to world (Y-down). Game provides this when it wants
 * 2D-equivalent rendering in 3D mode; for Y-up world (e.g. perspective game camera)
 * the game must include a Y-flip in the baked.m chain or in view_proj math. */
static void make_ortho_clay_y_down(float view_proj[16]) {
    mat4 m;
    glm_ortho(0.0F, SCREEN_W, SCREEN_H, 0.0F, -1.0F, 1.0F, m);
    memcpy(view_proj, m, sizeof(float) * 16);
}

/* Declare bbox at Clay (BBOX_X, BBOX_Y, BBOX_W, BBOX_H), apply Y-flip via transform offset_y
 * so the widget's world position matches the Y-up GL space at (BBOX_X, SCREEN_H - BBOX_Y - BBOX_H). */
static void declare_bbox_3d(void) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("hit3d"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}},
          .userData = NULL}) {}
    nt_ui_end(s_fx.ctx);
}

/* One frame: begin + view_proj (+ optional occlusion cutoff) + declare hit3d + step. occlusion < 0
 * leaves the default (+inf, no cutoff). */
static nt_ui_interaction_t step_bbox_3d(float px, float py, float occlusion) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_pointer_t mouse = {0};
    mouse.x = px;
    mouse.y = py;
    mouse.active = true;
    const float cutoff[1] = {occlusion};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = SCREEN_W,
                                                .layout_h = SCREEN_H,
                                                .pointers = &mouse,
                                                .pointer_count = 1,
                                                .view_proj = vp,
                                                .occlusion = (occlusion >= 0.0F) ? cutoff : NULL,
                                                .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H},
                                                .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("hit3d"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}, .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {}
    nt_ui_interaction_t in = nt_ui_step(s_fx.ctx, nt_ui_id("hit3d"), NULL);
    nt_ui_end(s_fx.ctx);
    return in;
}

/* Widget sits at world distance ~1.0 (ortho near=-1/far=+1, Clay z=0 → t=0.5, dist=0.5*2). A cutoff
 * below that occludes the only hit, so the resolve finds nothing in range → hot stays 0 → the gate
 * skips the widget. */
static void test_occlusion_blocks_widget_beyond_cutoff(void) {
    const float cx = BBOX_X + (BBOX_W * 0.5F);
    const float cy = BBOX_Y + (BBOX_H * 0.5F);
    declare_bbox_3d();                                        /* frame 1: bake bbox */
    step_bbox_3d(cx, cy, -1.0F);                              /* frame 2: register (empty registry → skip; no cutoff) */
    nt_ui_interaction_t blocked = step_bbox_3d(cx, cy, 0.5F); /* frame 3: cutoff 0.5 < dist 1.0 */
    TEST_ASSERT_FALSE(blocked.hovered);
}

/* A cutoff beyond the widget distance leaves it interactive. */
static void test_occlusion_allows_widget_within_cutoff(void) {
    const float cx = BBOX_X + (BBOX_W * 0.5F);
    const float cy = BBOX_Y + (BBOX_H * 0.5F);
    declare_bbox_3d();
    step_bbox_3d(cx, cy, -1.0F);
    nt_ui_interaction_t allowed = step_bbox_3d(cx, cy, 2.0F); /* cutoff 2.0 > dist 1.0 */
    TEST_ASSERT_TRUE(allowed.hovered);
}

/* ---- Test 1: the frame's view_proj caches its inverse, and round-trip is sane. ---- */
static void test_view_proj_set_caches_inverse(void) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    /* No direct getter — round-trip via a hit-test. Declare a widget and probe its center. */
    declare_bbox_3d();

    /* Frame 2: probe. */
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    const uint32_t id = nt_ui_id("hit3d");
    /* For ortho Y-up view, Clay (BBOX_X, BBOX_Y) maps to GL (BBOX_X, SCREEN_H - BBOX_Y). The widget's
     * world position lives in Clay-layout space (no extra transform attached → identity baked).
     * Pixel center of widget = (BBOX_X + BBOX_W/2, BBOX_Y + BBOX_H/2) in Clay-pixel coords. */
    const float center_x = BBOX_X + (BBOX_W * 0.5F);
    const float center_y = BBOX_Y + (BBOX_H * 0.5F);
    const bool h = nt_ui_test_hit(s_fx.ctx, id, center_x, center_y);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(h, "ortho 3D ctx: center pixel must hit identity widget at its bbox center");
}

/* ---- Test 2: raycast accepts widget center, rejects clearly outside. ---- */
static void test_raycast_hit_accept_and_reject(void) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    declare_bbox_3d();

    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    const uint32_t id = nt_ui_id("hit3d");
    const float center_x = BBOX_X + (BBOX_W * 0.5F);
    const float center_y = BBOX_Y + (BBOX_H * 0.5F);
    /* Outside: 50 px past right edge. */
    const float outside_x = BBOX_X + BBOX_W + 50.0F;
    TEST_ASSERT_TRUE(nt_ui_test_hit(s_fx.ctx, id, center_x, center_y));
    TEST_ASSERT_FALSE(nt_ui_test_hit(s_fx.ctx, id, outside_x, center_y));
    nt_ui_end(s_fx.ctx);
}

/* ---- Test 3b: a 3D ctx frame needs a view_proj; a 2D ctx frame takes none. ---- */
static void begin_3d_without_view_proj(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
}

static void test_hit_test_asserts_when_view_proj_not_set(void) { NT_TEST_EXPECT_ASSERT(begin_3d_without_view_proj()); }

static void begin_2d_with_view_proj(void) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
}

static void test_set_view_proj_asserts_on_2d_ctx(void) {
    nt_ui_destroy_context(s_fx.ctx);
    nt_ui_create_desc_t desc = nt_ui_create_desc_defaults();
    s_fx.ctx = nt_ui_create_context(s_arena, sizeof s_arena, &desc);
    nt_ui_set_font(s_fx.ctx, 0U, s_fx.stub_font);
    NT_TEST_EXPECT_ASSERT(begin_2d_with_view_proj());
}

/* ---- Test 5: perspective view_proj — widget in front of camera should still hit at center pixel.
 *      Validates the ray-plane math path independent of ortho convention. ---- */
static void test_raycast_hit_perspective(void) {
    /* Use the same test bbox but with a perspective camera looking down -Z at a widget on z=0 plane.
     * Camera at z=+5 looking toward origin. Wrap the widget in a transform that places it at world (0, 0, 0). */
    mat4 view;
    mat4 proj;
    glm_lookat((vec3){0.0F, 0.0F, 5.0F}, (vec3){0.0F, 0.0F, 0.0F}, (vec3){0.0F, 1.0F, 0.0F}, view);
    glm_perspective(glm_rad(60.0F), SCREEN_W / SCREEN_H, 0.1F, 100.0F, proj);
    mat4 vp_mat;
    glm_mat4_mul(proj, view, vp_mat);
    float vp[16];
    memcpy(vp, vp_mat, sizeof vp);

    /* Widget at Clay layout-space (0, 0, 100x100) with no transform → world position at (0, 0). */
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("persp"), .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}}, .userData = NULL}) {}
    nt_ui_end(s_fx.ctx);

    /* Frame 2 probe. Widget at world (0, 0) → projects to screen center (400, 300). */
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    const uint32_t id = nt_ui_id("persp");
    const bool h_center = nt_ui_test_hit(s_fx.ctx, id, SCREEN_W * 0.5F, SCREEN_H * 0.5F);
    const bool h_corner = nt_ui_test_hit(s_fx.ctx, id, 10.0F, 10.0F);
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE_MESSAGE(h_center, "perspective camera: screen-center pixel must hit widget projected to origin");
    TEST_ASSERT_FALSE_MESSAGE(h_corner, "perspective camera: top-left pixel must miss widget at world origin");
}

/* A list floating at (BBOX_X, BBOX_Y) with a row on its content: coplanar with the list's surface. */
#define LIST3D_ID 0x3D5C01U
static nt_ui_hot_t s_hot3d;
static nt_ui_interaction_t list_row_frame_3d(const nt_pointer_t *p) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    const nt_ui_scroll_style_t style = nt_ui_scroll_style_defaults();
    nt_ui_interaction_t row = {0};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = SCREEN_W,
                                                .layout_h = SCREEN_H,
                                                .dt = 1.0F / 60.0F,
                                                .pointers = p,
                                                .pointer_count = 1,
                                                .view_proj = vp,
                                                .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H},
                                                .px_per_dp = 1.0F});
    s_hot3d = nt_ui_pointer_hot(s_fx.ctx, 0U);
    CLAY({.id = CLAY_ID("list3d_root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}}) {
        nt_ui_scroll_begin(s_fx.ctx, NULL, LIST3D_ID, &style, &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(200)}}});
        CLAY({.id = CLAY_ID("list3d_content"), .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(1000)}}}) {
            CLAY({.id = CLAY_ID("list3d_row"), .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) { row = nt_ui_step(s_fx.ctx, nt_ui_id("list3d_row"), NULL); }
        }
        nt_ui_scroll_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
    return row;
}

static void test_coplanar_row_beats_its_scroll_surface(void) {
    nt_pointer_t p = {0};
    p.x = BBOX_X + 100.0F;
    p.y = BBOX_Y + 30.0F;
    p.active = true;
    (void)list_row_frame_3d(&p);
    (void)list_row_frame_3d(&p);
    (void)list_row_frame_3d(&p);
    TEST_ASSERT_EQUAL_UINT32(nt_ui_id("list3d_row"), s_hot3d.id); /* the coplanar row, declared after its surface */
    p.buttons[NT_BUTTON_LEFT].is_down = true;
    p.buttons[NT_BUTTON_LEFT].is_pressed = true;
    TEST_ASSERT_TRUE(list_row_frame_3d(&p).pressed_now);
    p.buttons[NT_BUTTON_LEFT].is_pressed = false;
    p.y -= 30.0F;
    (void)list_row_frame_3d(&p);
    TEST_ASSERT_EQUAL_UINT32(LIST3D_ID, nt_ui_test_capture_active_id(s_fx.ctx, 0U)); /* the drag scrolls */
    p.x = BBOX_X + 100.0F;
    p.y = BBOX_Y + 150.0F; /* empty list area: the surface itself */
    p.buttons[NT_BUTTON_LEFT].is_down = false;
    (void)list_row_frame_3d(&p);
    (void)list_row_frame_3d(&p);
    TEST_ASSERT_EQUAL_UINT32(LIST3D_ID, s_hot3d.id);
}

/* A card with a child, coplanar; the child steps before the card, so step order and declaration order disagree. */
static void card_child_frame_3d(const nt_pointer_t *p) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = SCREEN_W,
                                                .layout_h = SCREEN_H,
                                                .dt = 1.0F / 60.0F,
                                                .pointers = p,
                                                .pointer_count = 1,
                                                .view_proj = vp,
                                                .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H},
                                                .px_per_dp = 1.0F});
    s_hot3d = nt_ui_pointer_hot(s_fx.ctx, 0U);
    CLAY({.id = CLAY_ID("card3d"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}, .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {
        CLAY({.id = CLAY_ID("child3d"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) { (void)nt_ui_step(s_fx.ctx, nt_ui_id("child3d"), NULL); }
        (void)nt_ui_step(s_fx.ctx, nt_ui_id("card3d"), NULL);
    }
    nt_ui_end(s_fx.ctx);
}

static void test_coplanar_child_beats_parent_stepped_later(void) {
    nt_pointer_t p = {.x = BBOX_X + 20.0F, .y = BBOX_Y + 20.0F, .active = true};
#if NT_UI_DEBUG_TOOLS
    nt_ui_debug_set_recording(s_fx.ctx, true);
#endif
    card_child_frame_3d(&p);
    card_child_frame_3d(&p);
    card_child_frame_3d(&p);
    TEST_ASSERT_EQUAL_UINT32(nt_ui_id("child3d"), s_hot3d.id);
#if NT_UI_DEBUG_TOOLS
    TEST_ASSERT_EQUAL_UINT32(nt_ui_id("child3d"), nt_ui_internal_pick_zone_3d(s_fx.ctx, p.x, p.y)); /* the inspector pick agrees */
#endif
}

/* Two overlapping panels at different depths: the nearer one is declared first, so stacking order and
 * distance disagree. */
static void near_far_frame_3d(const nt_pointer_t *p) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_ui_transform_t near_t = nt_ui_transform_defaults();
    near_t.offset_z = 0.5F;
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = SCREEN_W,
                                                .layout_h = SCREEN_H,
                                                .dt = 1.0F / 60.0F,
                                                .pointers = p,
                                                .pointer_count = 1,
                                                .view_proj = vp,
                                                .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H},
                                                .px_per_dp = 1.0F});
    s_hot3d = nt_ui_pointer_hot(s_fx.ctx, 0U);
    CLAY({.id = CLAY_ID("near3d"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}},
          .userData = NT_UI_CLAY_DATA_XFORM(0, &near_t, 1.0F)}) {
        (void)nt_ui_step(s_fx.ctx, nt_ui_id("near3d"), NULL);
    }
    CLAY({.id = CLAY_ID("far3d"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}, .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {
        (void)nt_ui_step(s_fx.ctx, nt_ui_id("far3d"), NULL);
    }
    nt_ui_end(s_fx.ctx);
}

static void test_nearer_panel_beats_later_declared(void) {
    nt_pointer_t p = {.x = BBOX_X + 20.0F, .y = BBOX_Y + 20.0F, .active = true};
#if NT_UI_DEBUG_TOOLS
    nt_ui_debug_set_recording(s_fx.ctx, true);
#endif
    near_far_frame_3d(&p);
    near_far_frame_3d(&p);
    near_far_frame_3d(&p);
    TEST_ASSERT_EQUAL_UINT32(nt_ui_id("near3d"), s_hot3d.id);
#if NT_UI_DEBUG_TOOLS
    TEST_ASSERT_EQUAL_UINT32(nt_ui_id("near3d"), nt_ui_internal_pick_zone_3d(s_fx.ctx, p.x, p.y)); /* the inspector pick agrees */
#endif
}

/* ---- One liveness rule in 2D and 3D: a popup opening over a held press drops its capture. ---- */
static void test_3d_overlay_drops_a_capture_under_it(void) {
    nt_ui_popup_style_t st = nt_ui_popup_style_defaults();
    st.ease_speed = 0.0F;
    const nt_ui_popup_anchor_t anc = {.x = 500.0F, .y = 400.0F, .prefer_side = NT_UI_POPUP_BELOW};
    float vp[16];
    make_ortho_clay_y_down(vp);
    const uint32_t id = nt_ui_id("hit3d");
    for (int f = 0; f < 5; ++f) {
        nt_pointer_t p = {.x = BBOX_X + 20.0F, .y = BBOX_Y + 20.0F, .active = true};
        p.buttons[NT_BUTTON_LEFT] = (nt_button_state_t){.is_down = f >= 2, .is_pressed = f == 2};
        nt_ui_begin(s_fx.ctx,
                    &(nt_ui_frame_desc_t){
                        .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &p, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
        CLAY({.id = CLAY_ID("hit3d"),
              .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}},
              .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}){}(void)nt_ui_step(s_fx.ctx, id, NULL);
        if (f == 2) {
            TEST_ASSERT_EQUAL_UINT32(id, nt_ui_test_capture_active_id(s_fx.ctx, 0U));
        }
        if (f >= 3) {
            nt_ui_popup_open(s_fx.ctx, 0x3D0001U);
            if (nt_ui_popup_begin(s_fx.ctx, 0x3D0001U, &st, &anc, NULL)) {
                nt_ui_popup_end(s_fx.ctx);
            }
        }
        nt_ui_end(s_fx.ctx);
    }
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0U, nt_ui_test_capture_active_id(s_fx.ctx, 0U), "the 3D press under a new overlay loses its capture");
}

#define OVERLAY3D_ID 0x3D0002U

/* One frame of an open modal (backdrop closes it) or popup in a 3D ctx, its panel at the layout center. */
static void overlay_frame_3d(bool modal, nt_pointer_t p) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &p, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_modal_style_t ms = nt_ui_modal_style_defaults();
    ms.ease_speed = 0.0F;
    ms.flags = NT_UI_MODAL_CLOSE_ON_BACKDROP;
    nt_ui_popup_style_t ps = nt_ui_popup_style_defaults();
    ps.ease_speed = 0.0F;
    const nt_ui_popup_anchor_t anc = {.x = 350.0F, .y = 270.0F, .prefer_side = NT_UI_POPUP_BELOW};
    if (modal ? nt_ui_modal_begin(s_fx.ctx, OVERLAY3D_ID, &ms, NULL) : nt_ui_popup_begin(s_fx.ctx, OVERLAY3D_ID, &ps, &anc, NULL)) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(60)}}}) {}
        if (modal) {
            nt_ui_modal_end(s_fx.ctx);
        } else {
            nt_ui_popup_end(s_fx.ctx);
        }
    }
    nt_ui_end(s_fx.ctx);
}

static nt_pointer_t press_3d(float x, float y) {
    nt_pointer_t p = {.x = x, .y = y, .active = true};
    p.buttons[NT_BUTTON_LEFT] = (nt_button_state_t){.is_down = true, .is_pressed = true};
    return p;
}

static void open_overlay_3d(bool modal) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    const nt_pointer_t idle = {.x = 10.0F, .y = 10.0F, .active = true};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &idle, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    if (modal) {
        nt_ui_modal_open(s_fx.ctx, OVERLAY3D_ID);
    } else {
        nt_ui_popup_open(s_fx.ctx, OVERLAY3D_ID);
    }
    nt_ui_end(s_fx.ctx);
    for (int f = 0; f < 3; ++f) {
        overlay_frame_3d(modal, idle);
    }
}

/* ---- A 3D modal is modal for its surface: a ray past it is the game's and keeps the modal; a press on its
 *      backdrop closes it. ---- */
static void test_modal_3d_gates_only_its_surface(void) {
    open_overlay_3d(true);
    overlay_frame_3d(true, press_3d(-20.0F, -20.0F));
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_wants_pointer(s_fx.ctx, 0U), "a ray past the surface is the game's gesture");
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_is_open(s_fx.ctx, OVERLAY3D_ID), "a ray past the surface is not a backdrop press");
    overlay_frame_3d(true, (nt_pointer_t){.x = 10.0F, .y = 10.0F, .active = true});
    overlay_frame_3d(true, press_3d(20.0F, 20.0F));
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_wants_pointer(s_fx.ctx, 0U), "a press on the backdrop is the UI's");
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_is_open(s_fx.ctx, OVERLAY3D_ID), "a press on the backdrop closes the modal");
}

/* ---- A 3D popup closes on a ray past its surface, which stays the game's gesture. ---- */
static void test_popup_3d_closes_on_a_ray_past_its_surface(void) {
    open_overlay_3d(false);
    TEST_ASSERT_TRUE(nt_ui_is_open(s_fx.ctx, OVERLAY3D_ID));
    overlay_frame_3d(false, press_3d(-20.0F, -20.0F));
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_is_open(s_fx.ctx, OVERLAY3D_ID), "a ray past the surface dismisses the popup");
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_wants_pointer(s_fx.ctx, 0U), "and the gesture is the game's");
}

/* ---- A press on a lower popup's panel beyond the occlusion cutoff (behind a wall) holds nothing: it closes the top
 *      and the lower popup, as a press past both. ---- */
#define LOWER3D_ID 0x3D0004U
#define UPPER3D_ID 0x3D0005U
static void nested_popups_frame_3d(nt_pointer_t p, float occlusion, bool open_upper) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    const float cutoff[1] = {occlusion};
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.layout_w = SCREEN_W,
                                                .layout_h = SCREEN_H,
                                                .pointers = &p,
                                                .pointer_count = 1,
                                                .view_proj = vp,
                                                .occlusion = cutoff,
                                                .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H},
                                                .px_per_dp = 1.0F});
    nt_ui_popup_style_t ps = nt_ui_popup_style_defaults();
    ps.ease_speed = 0.0F;
    const nt_ui_popup_anchor_t lower = {.x = 350.0F, .y = 270.0F, .prefer_side = NT_UI_POPUP_BELOW};
    const nt_ui_popup_anchor_t upper = {.x = 100.0F, .y = 450.0F, .prefer_side = NT_UI_POPUP_BELOW};
    if (nt_ui_popup_begin(s_fx.ctx, LOWER3D_ID, &ps, &lower, NULL)) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(60)}}}) {}
        if (open_upper) {
            nt_ui_popup_open(s_fx.ctx, UPPER3D_ID);
        }
        if (nt_ui_popup_begin(s_fx.ctx, UPPER3D_ID, &ps, &upper, NULL)) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(60)}}}) {}
            nt_ui_popup_end(s_fx.ctx);
        }
        nt_ui_popup_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
}

static void test_3d_press_on_a_lower_panel_behind_the_cutoff_closes_it(void) {
    const nt_pointer_t idle = {.x = 10.0F, .y = 10.0F, .active = true};
    nt_ui_popup_open(s_fx.ctx, LOWER3D_ID);
    nested_popups_frame_3d(idle, INFINITY, false);
    nested_popups_frame_3d(idle, INFINITY, true);
    for (int f = 0; f < 3; ++f) {
        nested_popups_frame_3d(idle, INFINITY, false);
    }
    TEST_ASSERT_TRUE(nt_ui_is_open(s_fx.ctx, LOWER3D_ID) && nt_ui_is_open(s_fx.ctx, UPPER3D_ID));
    /* The panels lie at world distance ~1; a 0.5 cutoff puts the wall in front of them. */
    nested_popups_frame_3d(press_3d(360.0F, 290.0F), 0.5F, false);
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_is_open(s_fx.ctx, UPPER3D_ID), "the press is outside the top");
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_is_open(s_fx.ctx, LOWER3D_ID), "the wall hides the lower panel: it holds no press");
}

/* ---- A record under a 3D overlay is no target: a ray whose nearest hit is one, nearer than the overlay's surface,
 *      targets the top's catcher as in 2D, so its press is a backdrop press and never the game's. ---- */
static void raised_under_modal_frame(nt_pointer_t p) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_ui_transform_t near_t = nt_ui_transform_defaults();
    near_t.offset_z = 0.5F;
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &p, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("raised3d"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}},
          .userData = NT_UI_CLAY_DATA_XFORM(0, &near_t, 1.0F)}) {
        (void)nt_ui_step(s_fx.ctx, nt_ui_id("raised3d"), NULL);
    }
    nt_ui_modal_style_t ms = nt_ui_modal_style_defaults();
    ms.ease_speed = 0.0F;
    ms.flags = NT_UI_MODAL_CLOSE_ON_BACKDROP;
    if (nt_ui_modal_begin(s_fx.ctx, OVERLAY3D_ID, &ms, NULL)) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(60)}}}) {}
        nt_ui_modal_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
}

static void test_3d_ray_on_a_record_under_an_overlay_hits_its_catcher(void) {
    const nt_pointer_t idle = {.x = BBOX_X + 20.0F, .y = BBOX_Y + 20.0F, .active = true};
    raised_under_modal_frame(idle);
    nt_ui_modal_open(s_fx.ctx, OVERLAY3D_ID);
    for (int f = 0; f < 3; ++f) {
        raised_under_modal_frame(idle);
    }
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(nt_ui_internal_popup_catcher_id(OVERLAY3D_ID), nt_ui_pointer_hot(s_fx.ctx, 0U).id, "a ray on a record that is not live targets the catcher");
    raised_under_modal_frame(press_3d(BBOX_X + 20.0F, BBOX_Y + 20.0F));
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_wants_pointer(s_fx.ctx, 0U), "the press never reaches the world");
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_is_open(s_fx.ctx, OVERLAY3D_ID), "it is a backdrop press");
}

/* ---- A 3D modal opening over a focused field of its context takes the focus and the keys, as in 2D. ---- */
#define FIELD3D_ID 0x3D0003U
static void field_under_modal_frame(nt_pointer_t p, bool modal, char *buf) {
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){
                    .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &p, .pointer_count = 1, .view_proj = vp, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    const nt_ui_input_style_t style = nt_ui_input_style_defaults();
    const nt_ui_input_props_t props = {0};
    CLAY({.id = CLAY_ID("field3d_root"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}}) {
        (void)nt_ui_input_text(s_fx.ctx, NULL, 0, FIELD3D_ID, buf, 32U, &props, &style, &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}, true,
                               NULL);
    }
    if (modal) {
        nt_ui_modal_open(s_fx.ctx, OVERLAY3D_ID);
    }
    nt_ui_modal_style_t ms = nt_ui_modal_style_defaults();
    ms.ease_speed = 0.0F;
    if (nt_ui_modal_begin(s_fx.ctx, OVERLAY3D_ID, &ms, NULL)) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(60)}}}) {}
        nt_ui_modal_end(s_fx.ctx);
    }
    nt_ui_end(s_fx.ctx);
}

static void test_3d_modal_takes_the_focus_of_a_field_under_it(void) {
    ui_walker_fixture_fill_stub_font(&s_fx);
    char buf[32] = {0};
    const nt_pointer_t idle = {.x = 10.0F, .y = 10.0F, .active = true};
    field_under_modal_frame(idle, false, buf);
    field_under_modal_frame(idle, false, buf);
    nt_pointer_t p = press_3d(BBOX_X + 20.0F, BBOX_Y + 20.0F);
    field_under_modal_frame(p, false, buf);
    p.buttons[NT_BUTTON_LEFT] = (nt_button_state_t){.is_released = true};
    field_under_modal_frame(p, false, buf);
    TEST_ASSERT_TRUE(nt_ui_input_focused(s_fx.ctx, FIELD3D_ID));
    for (int f = 0; f < 3; ++f) {
        field_under_modal_frame(idle, true, buf);
    }
    TEST_ASSERT_FALSE_MESSAGE(nt_ui_input_focused(s_fx.ctx, FIELD3D_ID), "the modal over the field takes its focus");
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_wants_keyboard(s_fx.ctx), "and the keys");
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_coplanar_row_beats_its_scroll_surface);
    RUN_TEST(test_coplanar_child_beats_parent_stepped_later);
    RUN_TEST(test_nearer_panel_beats_later_declared);
    RUN_TEST(test_view_proj_set_caches_inverse);
    RUN_TEST(test_raycast_hit_accept_and_reject);
    RUN_TEST(test_hit_test_asserts_when_view_proj_not_set);
    RUN_TEST(test_set_view_proj_asserts_on_2d_ctx);
    RUN_TEST(test_raycast_hit_perspective);
    RUN_TEST(test_occlusion_blocks_widget_beyond_cutoff);
    RUN_TEST(test_occlusion_allows_widget_within_cutoff);
    RUN_TEST(test_3d_overlay_drops_a_capture_under_it);
    RUN_TEST(test_3d_ray_on_a_record_under_an_overlay_hits_its_catcher);
    RUN_TEST(test_modal_3d_gates_only_its_surface);
    RUN_TEST(test_popup_3d_closes_on_a_ray_past_its_surface);
    RUN_TEST(test_3d_press_on_a_lower_panel_behind_the_cutoff_closes_it);
    RUN_TEST(test_3d_modal_takes_the_focus_of_a_field_under_it);
    return UNITY_END();
}
