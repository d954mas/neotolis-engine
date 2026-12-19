/* nt_ui probe — flat POD tree extraction + always-compiled `enabled` signal.
 *
 * Asymmetric known geometry (200×60 @ (150,80) in 800×600) mirrors
 * test_nt_ui_3d_hittest.c so axis-swap / flip bugs surface in the projection cases. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "graphics/nt_gfx.h"
#include "input/nt_input.h"
#include "math/nt_math.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_fx_frame.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_button.h"
#include "ui/nt_ui_input.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_slider.h"
#include "unity.h"

#if NT_UI_DEBUG_TOOLS

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

#define SCREEN_W 800.0F
#define SCREEN_H 600.0F
#define BBOX_X 150.0F
#define BBOX_Y 80.0F
#define BBOX_W 200.0F
#define BBOX_H 60.0F

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
    /* inspector_active stays OFF (fixture default) — proves the always-compiled signal. */
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

/* Register a widget id with the given enabled state — exactly the slot write
 * nt_ui_button_begin performs internally, isolated from button rendering. */
static void register_widget(uint32_t id, bool enabled) { nt_ui_widget_register(s_fx.ctx, id, &NT_UI_BUTTON_DEF, NULL, enabled); }

static const nt_ui_label_style_t s_label_style = {
    .font_id = 0,
    .font_size = 14,
    .color = NT_RGBA8(255, 255, 255, 255),
};

/* Linear scan for the collected node carrying `id`; NULL if absent. */
static const nt_ui_probe_node_t *find_node(const nt_ui_probe_node_t *nodes, uint32_t count, uint32_t id) {
    for (uint32_t i = 0; i < count; ++i) {
        if (nodes[i].id == id) {
            return &nodes[i];
        }
    }
    return NULL;
}

/* ---- enabled signal ---- */

/* A disabled widget reports enabled=false with the inspector OFF. */
static void test_enabled_false_with_inspector_off(void) {
    nt_pointer_t mouse = ui_fx_pointer(0.0F, 0.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const uint32_t id = nt_ui_id("disabled_btn");
    register_widget(id, false);
    TEST_ASSERT_FALSE(nt_ui_internal_widget_enabled(s_fx.ctx, id));
    nt_ui_end(s_fx.ctx);
}

/* An enabled widget reports enabled=true. */
static void test_enabled_true(void) {
    nt_pointer_t mouse = ui_fx_pointer(0.0F, 0.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    const uint32_t id = nt_ui_id("enabled_btn");
    register_widget(id, true);
    TEST_ASSERT_TRUE(nt_ui_internal_widget_enabled(s_fx.ctx, id));
    nt_ui_end(s_fx.ctx);
}

/* An id that was never registered defaults to enabled=true. */
static void test_enabled_default_true_unregistered(void) {
    nt_pointer_t mouse = ui_fx_pointer(0.0F, 0.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    TEST_ASSERT_TRUE(nt_ui_internal_widget_enabled(s_fx.ctx, nt_ui_id("never_registered")));
    nt_ui_end(s_fx.ctx);
}

/* A DISABLED input field forwards its real enabled state to the probe (must read false,
 * not the hardcoded true the compose path used to register). */
static void test_input_disabled_reports_enabled_false(void) {
    nt_ui_input_style_t style = nt_ui_input_style_defaults();
    style.text.font_id = 0;
    style.placeholder.font_id = 0;
    nt_ui_input_props_t props;
    memset(&props, 0, sizeof props);
    const Clay_ElementDeclaration field = {.layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}};
    char buf[8] = "";

    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    const uint32_t id = nt_ui_id("disabled_input");
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    (void)nt_ui_input_text(s_fx.ctx, NULL, 0, id, buf, sizeof buf, &props, &style, &field, false, NULL);
    TEST_ASSERT_FALSE(nt_ui_internal_widget_enabled(s_fx.ctx, id));
    nt_ui_end(s_fx.ctx);
}

/* A DISABLED slider forwards its real enabled state to the probe (must read false). */
static void test_slider_disabled_reports_enabled_false(void) {
    const nt_atlas_region_ref_t art = nt_atlas_ref_idx(s_fx.atlas.handle, 0, s_fx.atlas.white_region_idx);
    nt_ui_slider_style_t style = nt_ui_slider_style_defaults();
    for (int i = 0; i < 4; ++i) {
        style.states[i].track = art;
        style.states[i].fill = art;
        style.states[i].thumb = art;
    }
    style.track_w = BBOX_W;
    style.track_h = 20.0F;
    style.thumb_w = 20.0F;
    style.thumb_h = 24.0F;
    style.state_speed = 0.0F;
    style.value_speed = 0.0F;
    const Clay_ElementDeclaration track = {.layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(20.0F)}}};
    float value = 0.5F;

    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    const uint32_t id = nt_ui_id("disabled_slider");
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    (void)nt_ui_slider_float(s_fx.ctx, NULL, 0, id, NULL, &value, 0.0F, 1.0F, 0.0F, &style, &track, false);
    TEST_ASSERT_FALSE(nt_ui_internal_widget_enabled(s_fx.ctx, id));
    nt_ui_end(s_fx.ctx);
}

/* ---- collect contract ---- */

static nt_ui_probe_node_t s_nodes[NT_UI_PROBE_MAX_NODES];

/* A panel with a registered button child reporting role/enabled; collect emits flat POD nodes. */
static void test_collect_flat_pod_nodes(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("panel"), .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {
        CLAY({.id = CLAY_ID("child_box"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    TEST_ASSERT_EQUAL_UINT32(n, count);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2U, n);

    const nt_ui_probe_node_t *panel = find_node(s_nodes, n, nt_ui_id("panel"));
    const nt_ui_probe_node_t *child = find_node(s_nodes, n, nt_ui_id("child_box"));
    TEST_ASSERT_NOT_NULL(panel);
    TEST_ASSERT_NOT_NULL(child);
    TEST_ASSERT_EQUAL_STRING("panel", panel->id_string);
    TEST_ASSERT_EQUAL_UINT32(NT_UI_PROBE_NO_PARENT, panel->parent);
}

/* A `cap` smaller than the node count truncates: out_count saturates at cap, out_truncated=true. The
 * cap PARAMETER exercises the same early-stop path the 1024-node BSS cap hits, without a huge tree. */
static void test_collect_cap_truncation_signaled(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("panel"), .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {
        CLAY({.id = CLAY_ID("child_a"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
        CLAY({.id = CLAY_ID("child_b"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    /* Full collect to learn the real node count, then a cap one below it. */
    uint32_t full = 0;
    bool full_trunc = true;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &full, &full_trunc);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2U, n);
    TEST_ASSERT_FALSE(full_trunc); /* whole tree fits: not truncated */

    const uint32_t cap = n - 1U;
    uint32_t count = 0;
    bool truncated = false;
    const uint32_t got = nt_ui_probe_collect(s_fx.ctx, s_nodes, cap, &count, &truncated);
    TEST_ASSERT_EQUAL_UINT32(cap, got);
    TEST_ASSERT_EQUAL_UINT32(cap, count);
    TEST_ASSERT_TRUE(truncated);
}

/* Copy-on-collect: the id_string copy survives a SECOND nt_ui_begin. */
static void test_collect_id_string_copied(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("persistent")}) {}
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *node = find_node(s_nodes, n, nt_ui_id("persistent"));
    TEST_ASSERT_NOT_NULL(node);
    TEST_ASSERT_EQUAL_STRING("persistent", node->id_string);

    /* A second begin (re-using Clay's id-string arena) would dangle a borrowed pointer. */
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("other_tree_a")}) {}
    CLAY({.id = CLAY_ID("other_tree_b")}) {}
    nt_ui_end(s_fx.ctx);

    /* The owned copy in the FIRST collect is still intact. */
    TEST_ASSERT_EQUAL_STRING("persistent", node->id_string);
}

/* visible: an opacity-0 subtree reports visible=false; a plain on-screen node reports true. */
static void test_collect_visible_clip_opacity(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_transform_t ident = nt_ui_transform_defaults();
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("vis_box"), .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {}
    /* opacity 0 subtree -> composed opacity below the visible threshold. */
    CLAY({.id = CLAY_ID("hidden_box"), .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}, .userData = (void *)NT_UI_DATA_XFORM(0U, &ident, 0.0F)}) {}
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *vis = find_node(s_nodes, n, nt_ui_id("vis_box"));
    const nt_ui_probe_node_t *hid = find_node(s_nodes, n, nt_ui_id("hidden_box"));
    TEST_ASSERT_NOT_NULL(vis);
    TEST_ASSERT_NOT_NULL(hid);
    TEST_ASSERT_TRUE(vis->visible);
    TEST_ASSERT_FALSE(hid->visible);
    /* the invisible node is STILL emitted, carrying visible=false. */
}

/* shown: a child half under its clip's edge reports the part the clip leaves; an unclipped node's shown is its
 * bounds. Layout: a 100x100 clip at the top-left, its child 60 high at y 70 (30 of it inside). */
static void test_collect_shown_is_the_unclipped_part(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("clipper"), .layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(100)}, .padding = {.top = 70}}, .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("half_row"), .layout = {.sizing = {CLAY_SIZING_FIXED(80), CLAY_SIZING_FIXED(60)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *row = find_node(s_nodes, n, nt_ui_id("half_row"));
    const nt_ui_probe_node_t *clip = find_node(s_nodes, n, nt_ui_id("clipper"));
    TEST_ASSERT_NOT_NULL(row);
    TEST_ASSERT_NOT_NULL(clip);
    TEST_ASSERT_TRUE(row->visible);
    TEST_ASSERT_TRUE(fabsf(row->bounds[3] - 60.0F) < 0.01F);
    TEST_ASSERT_TRUE(fabsf(row->shown[3] - 30.0F) < 0.01F); /* y 70..100 */
    TEST_ASSERT_TRUE(fabsf(row->shown[1] - 70.0F) < 0.01F);
    TEST_ASSERT_TRUE(fabsf(row->shown[2] - 80.0F) < 0.01F);
    for (int k = 0; k < 4; ++k) {
        TEST_ASSERT_TRUE(fabsf(clip->shown[k] - clip->bounds[k]) < 0.01F); /* no clip above it */
    }
}

static bool near(float a, float b) { return fabsf(a - b) < 0.01F; }

/* shown is the whole pixels the draw covers. Layout 1000 wide on a 400 px viewport: a 1-wide clip at x 10 spans
 * pixels 4..4.4 and covers no pixel center, so its child shows nothing; a 3-wide one spans 4..5.2 and covers pixel 4. */
static const nt_ui_probe_node_t *probe_child_of_thin_clip(float clip_w) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.mapping = {1000.0F, 600.0F, {0, 0, 400, 240}}, .pointers = &mouse, .pointer_count = 1, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("pad"), .layout = {.padding = {.left = 10}}}) {
        CLAY({.id = CLAY_ID("thin"), .layout = {.sizing = {CLAY_SIZING_FIXED(clip_w), CLAY_SIZING_FIXED(100)}}, .clip = {.horizontal = true, .vertical = true}}) {
            CLAY({.id = CLAY_ID("inside"), .layout = {.sizing = {CLAY_SIZING_FIXED(50), CLAY_SIZING_FIXED(50)}}}) {}
        }
    }
    nt_ui_end(s_fx.ctx);
    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *node = find_node(s_nodes, n, nt_ui_id("inside"));
    TEST_ASSERT_NOT_NULL(node);
    return node;
}

static void test_collect_shown_snaps_to_drawn_pixels(void) {
    TEST_ASSERT_FALSE(probe_child_of_thin_clip(1.0F)->visible);
    const nt_ui_probe_node_t *node = probe_child_of_thin_clip(3.0F);
    TEST_ASSERT_TRUE(node->visible);
    TEST_ASSERT_TRUE(near(node->shown[0], 4.0F));
    TEST_ASSERT_TRUE(near(node->shown[2], 1.0F));
}

/* shown follows the draw: a child slid +80 past its 100-wide clip shows x 80..100, not its untransformed overlap
 * (0..100) slid along to 80..180. */
static void test_collect_shown_of_a_slid_child(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_transform_t slide = nt_ui_transform_defaults();
    slide.offset_x = 80.0F;
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("clipper"), .layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(100)}}, .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("slid"), .layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(60)}}, .userData = (void *)NT_UI_DATA_XFORM(0U, &slide, 1.0F)}) {}
    }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *slid = find_node(s_nodes, n, nt_ui_id("slid"));
    TEST_ASSERT_NOT_NULL(slid);
    TEST_ASSERT_TRUE(slid->visible);
    TEST_ASSERT_TRUE(near(slid->bounds[0], 80.0F));
    TEST_ASSERT_TRUE(near(slid->shown[0], 80.0F));
    TEST_ASSERT_TRUE(near(slid->shown[2], 20.0F));
}

/* A floating element clipped to its attach parent's clip shows only inside it, though the walk enters it as a root. */
static void test_collect_shown_of_a_floating_clipped_to_its_parent(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("clipper"), .layout = {.sizing = {CLAY_SIZING_FIXED(100), CLAY_SIZING_FIXED(100)}}, .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("pop"),
              .layout = {.sizing = {CLAY_SIZING_FIXED(80), CLAY_SIZING_FIXED(20)}},
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT, .offset = {.x = 60}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *pop = find_node(s_nodes, n, nt_ui_id("pop"));
    TEST_ASSERT_NOT_NULL(pop);
    TEST_ASSERT_TRUE(pop->visible);
    TEST_ASSERT_TRUE(near(pop->bounds[2], 80.0F));
    TEST_ASSERT_TRUE(near(pop->shown[0], 60.0F));
    TEST_ASSERT_TRUE(near(pop->shown[2], 40.0F)); /* x 60..100 */
}

/* The window's edge clips too: an element 30 of 80 inside the right edge shows those 30. */
static void test_collect_shown_at_the_window_edge(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("edge"), .layout = {.sizing = {CLAY_SIZING_FIXED(80), CLAY_SIZING_FIXED(20)}}, .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = SCREEN_W - 30.0F}}}) {}
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *edge = find_node(s_nodes, n, nt_ui_id("edge"));
    TEST_ASSERT_NOT_NULL(edge);
    TEST_ASSERT_TRUE(edge->visible);
    TEST_ASSERT_TRUE(near(edge->shown[0], SCREEN_W - 30.0F));
    TEST_ASSERT_TRUE(near(edge->shown[2], 30.0F));
}

/* role: a registered widget reports role=WIDGET + def->name; an unregistered box falls back. */
static void test_collect_role_from_def_name(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("plain_box"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
    CLAY({.id = CLAY_ID("reg_btn"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
    register_widget(nt_ui_id("reg_btn"), true);
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *box = find_node(s_nodes, n, nt_ui_id("plain_box"));
    const nt_ui_probe_node_t *btn = find_node(s_nodes, n, nt_ui_id("reg_btn"));
    TEST_ASSERT_NOT_NULL(box);
    TEST_ASSERT_NOT_NULL(btn);
    TEST_ASSERT_EQUAL_INT(NT_UI_PROBE_ROLE_BOX, box->role);
    TEST_ASSERT_EQUAL_INT(NT_UI_PROBE_ROLE_WIDGET, btn->role);
    TEST_ASSERT_EQUAL_STRING(NT_UI_BUTTON_DEF.name, btn->role_name);
}

/* parent/children: a child reports parent == the panel's id; the panel counts its children. */
static void test_collect_parent_children(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("outer")}) {
        CLAY({.id = CLAY_ID("inner_a"), .layout = {.sizing = {CLAY_SIZING_FIXED(10), CLAY_SIZING_FIXED(10)}}}) {}
        CLAY({.id = CLAY_ID("inner_b"), .layout = {.sizing = {CLAY_SIZING_FIXED(10), CLAY_SIZING_FIXED(10)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *outer = find_node(s_nodes, n, nt_ui_id("outer"));
    const nt_ui_probe_node_t *a = find_node(s_nodes, n, nt_ui_id("inner_a"));
    const nt_ui_probe_node_t *b = find_node(s_nodes, n, nt_ui_id("inner_b"));
    TEST_ASSERT_NOT_NULL(outer);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_EQUAL_UINT32(nt_ui_id("outer"), a->parent);
    TEST_ASSERT_EQUAL_UINT32(nt_ui_id("outer"), b->parent);
    TEST_ASSERT_EQUAL_UINT16(2U, outer->child_count);
}

/* label vs text: a box with a "Save" text child reports label="Save", own text empty;
 * the text leaf itself reports its own text. */
static void test_collect_label_distinct_from_text(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("save_box"), .layout = {.sizing = {CLAY_SIZING_FIXED(80), CLAY_SIZING_FIXED(30)}}}) { nt_ui_label(s_fx.ctx, NULL, "Save", &s_label_style); }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *box = find_node(s_nodes, n, nt_ui_id("save_box"));
    TEST_ASSERT_NOT_NULL(box);
    TEST_ASSERT_EQUAL_STRING("Save", box->label);
    TEST_ASSERT_EQUAL_STRING("", box->text); /* own text empty; "Save" is the child's */

    /* The text leaf carries its OWN text "Save" (distinct from the parent's empty own-text). */
    bool found_text_leaf = false;
    for (uint32_t i = 0; i < n; ++i) {
        if (s_nodes[i].id != box->id && strcmp(s_nodes[i].text, "Save") == 0) {
            found_text_leaf = true;
        }
    }
    TEST_ASSERT_TRUE(found_text_leaf);
}

/* a disabled widget remains in the collected set carrying enabled=false. */
static void test_collect_all_nodes_disabled_present(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("dis_btn"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
    register_widget(nt_ui_id("dis_btn"), false);
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *btn = find_node(s_nodes, n, nt_ui_id("dis_btn"));
    TEST_ASSERT_NOT_NULL(btn); /* present despite disabled */
    TEST_ASSERT_FALSE(btn->enabled);
}

/* ---- projection ----
 *
 * Convention (locked here): bounds are device px, top-left, the space of the ctx viewport. The 2D path
 * projects the Clay corners through tree_baked[].m; the 3D path projects them through view_proj. The
 * ortho-equivalence case below proves a 3D-ortho element lands on the SAME pixel rect as the 2D-plain one. */

#define PROJ_EPS 0.5F

/* Unity float asserts are compiled out in this suite; compare via fabsf like test_nt_ui_tree_build. */
static bool near_eq(float a, float b) { return fabsf(a - b) <= PROJ_EPS; }

/* Rebuild the fixture ctx with use_raycast_input=true (clone of test_nt_ui_3d_hittest.c). */
static void probe_setup_3d_ctx(void) {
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

/* Y-DOWN ortho — Clay(x,y) maps to world(x,y) under identity baked.m (matches the 3D hittest fixture). */
static void make_ortho_clay_y_down(float view_proj[16]) {
    mat4 m;
    glm_ortho(0.0F, SCREEN_W, SCREEN_H, 0.0F, -1.0F, 1.0F, m);
    memcpy(view_proj, m, sizeof(float) * 16);
}

/* 2D-plain: a known asymmetric box reports its Clay bbox (the fixture maps layout 1:1). */
static void test_project_2d_plain(void) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("plain"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}, .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {}
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *node = find_node(s_nodes, n, nt_ui_id("plain"));
    TEST_ASSERT_NOT_NULL(node);
    TEST_ASSERT_TRUE(near_eq(node->bounds[0], BBOX_X));
    TEST_ASSERT_TRUE(near_eq(node->bounds[1], BBOX_Y));
    TEST_ASSERT_TRUE(near_eq(node->bounds[2], BBOX_W));
    TEST_ASSERT_TRUE(near_eq(node->bounds[3], BBOX_H));
}

/* 2D-affine: a pure-translation transform shifts the projected AABB by the offset (priming-frame:
 * the composed affine reads the PREVIOUS frame's baked transform). */
static void test_project_2d_affine_translation(void) {
    const float ox = 30.0F;
    const float oy = 20.0F;
    nt_ui_transform_t t = nt_ui_transform_defaults();
    t.offset_x = ox;
    t.offset_y = oy;
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);

    /* Prime one frame so the baked transform is in tree_baked for the collect frame. */
    for (int frame = 0; frame < 2; ++frame) {
        nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.mapping = {SCREEN_W, SCREEN_H, {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}}, .pointers = &mouse, .pointer_count = 1, .px_per_dp = 1.0F});
        CLAY({.id = CLAY_ID("xbox"),
              .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}},
              .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}},
              .userData = (void *)NT_UI_DATA_XFORM(0U, &t, 1.0F)}) {}
        nt_ui_end(s_fx.ctx);
    }

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *node = find_node(s_nodes, n, nt_ui_id("xbox"));
    TEST_ASSERT_NOT_NULL(node);
    /* Clay corners shift by (ox, oy). */
    TEST_ASSERT_TRUE(near_eq(node->bounds[0], BBOX_X + ox));
    TEST_ASSERT_TRUE(near_eq(node->bounds[1], BBOX_Y + oy));
    TEST_ASSERT_TRUE(near_eq(node->bounds[2], BBOX_W));
    TEST_ASSERT_TRUE(near_eq(node->bounds[3], BBOX_H));
}

/* 3D-ctx: an ortho-projected box yields the AABB of its 4 projected corners, equal to the
 * 2D-plain pixel rect (locks the framebuffer convention). */
static void test_project_3d_ortho_aabb(void) {
    probe_setup_3d_ctx();
    float vp[16];
    make_ortho_clay_y_down(vp);
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.mapping = {SCREEN_W, SCREEN_H, {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}}, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("box3d"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}, .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {}
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *node = find_node(s_nodes, n, nt_ui_id("box3d"));
    TEST_ASSERT_NOT_NULL(node);
    /* SAME rect as the 2D-plain equivalent: x=150, y=80, w=200, h=60. */
    TEST_ASSERT_TRUE(near_eq(node->bounds[0], BBOX_X));
    TEST_ASSERT_TRUE(near_eq(node->bounds[1], BBOX_Y));
    TEST_ASSERT_TRUE(near_eq(node->bounds[2], BBOX_W));
    TEST_ASSERT_TRUE(near_eq(node->bounds[3], BBOX_H));
    TEST_ASSERT_TRUE(node->visible);
}

/* 3D behind-camera: a view_proj that puts a corner at clip[3] <= 0 flags the node (visible=false),
 * never a garbage AABB (negative size / pixels far outside the framebuffer). */
static void test_project_3d_behind_camera_flag(void) {
    probe_setup_3d_ctx();
    /* Perspective frustum looking down -Z; place the panel's plane at/behind the eye so w<=0.
     * glm_perspective gives clip[3] = -z_eye; a Clay element baked at world z=0 with the camera
     * at the origin looking down -Z makes the near corners land at w<=0. */
    mat4 proj;
    glm_perspective(glm_rad(60.0F), SCREEN_W / SCREEN_H, 0.1F, 100.0F, proj);
    float vp[16];
    memcpy(vp, proj, sizeof vp); /* view = identity: eye at origin, Clay z=0 plane is AT the eye (w=0..<0) */

    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.mapping = {SCREEN_W, SCREEN_H, {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}}, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("behind"), .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}}, .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {
    }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *node = find_node(s_nodes, n, nt_ui_id("behind"));
    TEST_ASSERT_NOT_NULL(node);
    TEST_ASSERT_FALSE(node->visible); /* behind-camera flagged */
    /* No garbage AABB: width/height non-negative (sentinel bounds, not a flipped divide). */
    TEST_ASSERT_TRUE(node->bounds[2] >= 0.0F);
    TEST_ASSERT_TRUE(node->bounds[3] >= 0.0F);
}

/* 3D through both depth planes: an element crossing them is visible, its bounds the part between them, as
 * the walker clips it. The view_proj maps layout to itself and puts the near plane (z_clip = -w) at x = 199
 * and the far plane (z_clip = w) at x = 215: z_clip = x / 8 + z - 25.875, w = 1. */
static void test_project_3d_keeps_the_part_between_near_and_far(void) {
    probe_setup_3d_ctx();
    float vp[16];
    make_ortho_clay_y_down(vp);
    vp[2] = 0.125F;
    vp[10] = 1.0F;
    vp[14] = -25.875F;
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.mapping = {SCREEN_W, SCREEN_H, {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}}, .pointers = &mouse, .pointer_count = 1, .view_proj = vp, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("crossing"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = BBOX_X, .y = BBOX_Y}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {}
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *node = find_node(s_nodes, n, nt_ui_id("crossing"));
    TEST_ASSERT_NOT_NULL(node);
    TEST_ASSERT_TRUE(node->visible);
    TEST_ASSERT_TRUE(near_eq(node->bounds[0], 199.0F));
    TEST_ASSERT_TRUE(near_eq(node->bounds[1], BBOX_Y));
    TEST_ASSERT_TRUE(near_eq(node->bounds[2], 16.0F));
    TEST_ASSERT_TRUE(near_eq(node->bounds[3], BBOX_H));
}

/* Rebuild the fixture ctx with a chosen max_elements (mirror probe_setup_3d_ctx rebind/rebind). */
static void probe_setup_ctx_max_elements(uint32_t max_elements) {
    nt_ui_destroy_context(s_fx.ctx);
    nt_ui_create_desc_t desc = nt_ui_create_desc_defaults();
    desc.max_elements = max_elements;
    s_fx.ctx = nt_ui_create_context(s_arena, sizeof s_arena, &desc);
    TEST_ASSERT_NOT_NULL(s_fx.ctx);
    nt_ui_set_font(s_fx.ctx, 0U, s_fx.stub_font);
    nt_ui_set_atlas_white_region(s_fx.ctx, s_fx.atlas.handle, s_fx.atlas.white_region_idx);
    nt_ui_set_sprite_material(s_fx.ctx, s_fx.sprite_material);
    nt_ui_set_text_material(s_fx.ctx, s_fx.text_material);
}

/* Owned-scratch collect: scratch cap tracks the ctx RUNTIME max_elements (not the 1024 compile default),
 * so a within-budget tree comes back in full with truncated==false — no element-count cap. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity): TEST_ASSERT macros inflate the count; the body is linear asserts
static void test_collect_owned_tracks_max_elements(void) {
    const uint32_t small_max = 64U; /* well below NT_UI_PROBE_MAX_NODES (1024) — proves runtime, not compile-time, sizing */
    probe_setup_ctx_max_elements(small_max);
    TEST_ASSERT_EQUAL_UINT32(small_max, s_fx.ctx->probe_scratch_cap);
    TEST_ASSERT_NOT_NULL(s_fx.ctx->probe_scratch);

    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(SCREEN_W, SCREEN_H, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("panel"), .layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}}}) {
        CLAY({.id = CLAY_ID("child_a"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
        CLAY({.id = CLAY_ID("child_b"), .layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(40)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    uint32_t count = 0;
    bool truncated = true;
    const nt_ui_probe_node_t *nodes = nt_ui_probe_collect_owned(s_fx.ctx, &count, &truncated);
    TEST_ASSERT_NOT_NULL(nodes);
    TEST_ASSERT_EQUAL_PTR(s_fx.ctx->probe_scratch, nodes); /* returns the ctx-owned scratch */
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(3U, count);        /* panel + 2 children, all present */
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(small_max, count);    /* node count <= element budget (chrome excluded) */
    TEST_ASSERT_FALSE(truncated);                          /* full tree fits the max_elements-sized scratch */
    TEST_ASSERT_NOT_NULL(find_node(nodes, count, nt_ui_id("panel")));
    TEST_ASSERT_NOT_NULL(find_node(nodes, count, nt_ui_id("child_a")));
    TEST_ASSERT_NOT_NULL(find_node(nodes, count, nt_ui_id("child_b")));
}

// #region clip agreement
/* The walker's scissor, the probe's shown and hit-test read one clip table entry: in each case the scissor a draw of
 * "target" saw is its shown rect, and the target takes the pointer exactly inside it, at pixel centers and whole edges. */

static int s_seen[4];

static void read_scissor(const nt_ui_custom_frame_t *frame, void *userdata) {
    (void)frame;
    nt_gfx_test_scissor_rect(userdata);
}

static nt_ui_custom_data_t s_seen_data = {.type = NT_UI_CUSTOM_TYPE_CALLBACK, .data = s_seen, .emit = read_scissor};

/* A float 10 units past each edge of its clip and clipped to it: its own edges never decide a hit at the clip's. */
#define COVER(w, h)                                                                                                                                                                                    \
    CLAY({.id = CLAY_ID("target"),                                                                                                                                                                     \
          .layout = {.sizing = {CLAY_SIZING_FIXED((w) + 20.0F), CLAY_SIZING_FIXED((h) + 20.0F)}},                                                                                                      \
          .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT, .offset = {-10.0F, -10.0F}},                                                                         \
          .custom = {.customData = &s_seen_data}}) {}

static void walk_agreement(float layout_w, float layout_h, nt_ui_viewport_t vp, const float *view_proj, void (*declare)(void)) {
    nt_pointer_t mouse = ui_fx_pointer(-100.0F, -100.0F, false, false, false);
    s_seen[0] = s_seen[1] = s_seen[2] = s_seen[3] = -1;
    nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){.mapping = {layout_w, layout_h, vp}, .pointers = &mouse, .pointer_count = 1, .px_per_dp = 1.0F, .view_proj = view_proj});
    declare();
    nt_ui_end(s_fx.ctx);
    nt_ui_walk(s_fx.ctx);
}

static bool hits(float x, float y) { return nt_ui_probe_hits(s_fx.ctx, nt_ui_id("target"), x, y); }

/* The scissor is `expected` and is the target's shown rect. */
static void assert_seen_is_shown(const int expected[4]) {
    TEST_ASSERT_EQUAL_INT_ARRAY(expected, s_seen, 4);
    uint32_t count = 0;
    const uint32_t n = nt_ui_probe_collect(s_fx.ctx, s_nodes, NT_UI_PROBE_MAX_NODES, &count, NULL);
    const nt_ui_probe_node_t *t = find_node(s_nodes, n, nt_ui_id("target"));
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_TRUE(t->visible);
    for (int k = 0; k < 4; ++k) {
        TEST_ASSERT_EQUAL_INT(expected[k], (int)t->shown[k]);
    }
}

/* Each scissor edge, crossed at the middle of the other axis: the pixel centers on either side hit only inside, and
 * so does the whole edge itself where it is the clip box's edge (a depth plane cuts mid-pixel, so it has none). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void assert_edges_agree(bool whole_x, bool whole_y) {
    const float x0 = (float)s_seen[0];
    const float y0 = (float)s_seen[1];
    const float x1 = x0 + (float)s_seen[2];
    const float y1 = y0 + (float)s_seen[3];
    const float mx = x0 + ((float)s_seen[2] * 0.5F);
    const float my = y0 + ((float)s_seen[3] * 0.5F);
    TEST_ASSERT_FALSE(hits(x0 - 0.5F, my));
    TEST_ASSERT_TRUE(hits(x0 + 0.5F, my));
    TEST_ASSERT_TRUE(hits(x1 - 0.5F, my));
    TEST_ASSERT_FALSE(hits(x1 + 0.5F, my));
    TEST_ASSERT_FALSE(hits(mx, y0 - 0.5F));
    TEST_ASSERT_TRUE(hits(mx, y0 + 0.5F));
    TEST_ASSERT_TRUE(hits(mx, y1 - 0.5F));
    TEST_ASSERT_FALSE(hits(mx, y1 + 0.5F));
    if (whole_x) {
        TEST_ASSERT_TRUE(hits(x0, my));
        TEST_ASSERT_FALSE(hits(x1, my));
    }
    if (whole_y) {
        TEST_ASSERT_TRUE(hits(mx, y0));
        TEST_ASSERT_FALSE(hits(mx, y1));
    }
}

/* Layout 1000x600 on 400x240 px: the clip x 10.3..18, y 20.1..30 covers pixel centers 4..6 and 8..11. */
static void declare_sub_pixel_clip(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(7.7F), CLAY_SIZING_FIXED(9.9F)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {10.3F, 20.1F}},
          .clip = {.horizontal = true, .vertical = true}}) {
        COVER(7.7F, 9.9F)
    }
}

static void test_agree_on_a_sub_pixel_clip(void) {
    walk_agreement(1000.0F, 600.0F, (nt_ui_viewport_t){0, 0, 400, 240}, NULL, declare_sub_pixel_clip);
    assert_seen_is_shown((const int[4]){4, 8, 3, 4});
    assert_edges_agree(true, true);
}

/* The same clip in a letterboxed viewport at (37, 21): x 41.12..44.2 and y 29.04..33 cover pixels 41..43 and 29..32. */
static void test_agree_in_a_letterbox(void) {
    walk_agreement(1000.0F, 600.0F, (nt_ui_viewport_t){37, 21, 400, 240}, NULL, declare_sub_pixel_clip);
    assert_seen_is_shown((const int[4]){41, 29, 3, 4});
    assert_edges_agree(true, true);
}

/* A clip edge a hair below a pixel center keeps that pixel out: y 20.50001 starts at row 21, 220.50001 ends at 221. */
static void declare_clip_past_a_pixel_center(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(200)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {100.0F, 20.50001F}},
          .clip = {.horizontal = true, .vertical = true}}) {
        COVER(300.0F, 200.0F)
    }
}

static void test_agree_on_an_edge_past_a_pixel_center(void) {
    walk_agreement(1920.0F, 1080.0F, (nt_ui_viewport_t){0, 0, 1920, 1080}, NULL, declare_clip_past_a_pixel_center);
    assert_seen_is_shown((const int[4]){100, 21, 300, 200});
    assert_edges_agree(true, true);
}

static void declare_clip_across_the_depth_range(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(BBOX_W), CLAY_SIZING_FIXED(BBOX_H)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {BBOX_X, BBOX_Y}},
          .clip = {.horizontal = true, .vertical = true}}) {
        COVER(BBOX_W, BBOX_H)
    }
}

/* A 3D clip through both depth planes: the view_proj maps layout to itself with z_clip = x / 8 + z - 25.9125, so the near
 * plane cuts at x 199.3 and the far one at 215.3, both mid-pixel. */
static void test_agree_on_a_3d_clip_through_near_and_far(void) {
    probe_setup_3d_ctx();
    float vp[16];
    make_ortho_clay_y_down(vp);
    vp[2] = 0.125F;
    vp[10] = 1.0F;
    vp[14] = -25.9125F;
    walk_agreement(SCREEN_W, SCREEN_H, (nt_ui_viewport_t){0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, vp, declare_clip_across_the_depth_range);
    assert_seen_is_shown((const int[4]){199, (int)BBOX_Y, 16, (int)BBOX_H});
    assert_edges_agree(false, true);
}

/* A square turned 45 degrees about its center (300, 300) under a clip at 159..260: the clip leaves the corner of the
 * diamond beyond x + y = 458.6, a triangle. */
static void declare_tilted_panel_cut_to_a_triangle(void) {
    static nt_ui_transform_t t;
    t = nt_ui_transform_defaults();
    t.rotation_z = 0.78539816F;
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(101), CLAY_SIZING_FIXED(101)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {159.0F, 159.0F}},
          .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("target"),
              .layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(200)}},
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT, .offset = {41.0F, 41.0F}},
              .custom = {.customData = &s_seen_data},
              .userData = (void *)NT_UI_DATA_XFORM(0U, &t, 1.0F)}) {}
    }
}

static void test_agree_on_a_tilted_panel_cut_to_a_triangle(void) {
    walk_agreement(SCREEN_W, SCREEN_H, (nt_ui_viewport_t){0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, NULL, declare_tilted_panel_cut_to_a_triangle);
    assert_seen_is_shown((const int[4]){159, 159, 101, 101});
    TEST_ASSERT_TRUE(hits(259.5F, 259.5F));
    TEST_ASSERT_FALSE(hits(260.0F, 259.5F));
    TEST_ASSERT_FALSE(hits(259.5F, 260.0F));
    TEST_ASSERT_TRUE(hits(230.0F, 230.0F));
    TEST_ASSERT_FALSE(hits(228.0F, 228.0F));
    TEST_ASSERT_FALSE(hits(209.5F, 209.5F)); /* the center of shown lies off the diamond */
}

/* A clip at (100, 100, 200, 100) scaled 1.5 about its center and slid (30, 20) draws at (80, 95, 300, 150); the float
 * inside follows it. */
static void declare_float_in_a_transformed_clip(void) {
    static nt_ui_transform_t t;
    t = nt_ui_transform_defaults();
    t.offset_x = 30.0F;
    t.offset_y = 20.0F;
    t.scale_x = 1.5F;
    t.scale_y = 1.5F;
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(100)}},
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {100.0F, 100.0F}},
          .clip = {.horizontal = true, .vertical = true},
          .userData = (void *)NT_UI_DATA_XFORM(0U, &t, 1.0F)}) {
        COVER(200.0F, 100.0F)
    }
}

static void test_agree_on_a_float_in_a_transformed_clip(void) {
    walk_agreement(SCREEN_W, SCREEN_H, (nt_ui_viewport_t){0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, NULL, declare_float_in_a_transformed_clip);
    assert_seen_is_shown((const int[4]){80, 95, 300, 150});
    assert_edges_agree(true, true);
}

/* A clip on y only: a row wider than it shows across the whole viewport and is cut at the clip's top and bottom. */
static void declare_wide_row_in_a_y_clip(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(300), CLAY_SIZING_FIXED(100)}}, .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {0.0F, 100.0F}}, .clip = {.vertical = true}}) {
        CLAY({.id = CLAY_ID("target"), .layout = {.sizing = {CLAY_SIZING_FIXED(1000), CLAY_SIZING_FIXED(150)}}, .custom = {.customData = &s_seen_data}}) {}
    }
}

static void test_agree_on_a_wide_row_in_a_y_clip(void) {
    walk_agreement(SCREEN_W, SCREEN_H, (nt_ui_viewport_t){0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, NULL, declare_wide_row_in_a_y_clip);
    assert_seen_is_shown((const int[4]){0, 100, (int)SCREEN_W, 100});
    assert_edges_agree(true, true);
}
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_enabled_false_with_inspector_off);
    RUN_TEST(test_enabled_true);
    RUN_TEST(test_enabled_default_true_unregistered);
    RUN_TEST(test_input_disabled_reports_enabled_false);
    RUN_TEST(test_slider_disabled_reports_enabled_false);
    RUN_TEST(test_collect_flat_pod_nodes);
    RUN_TEST(test_collect_cap_truncation_signaled);
    RUN_TEST(test_collect_id_string_copied);
    RUN_TEST(test_collect_visible_clip_opacity);
    RUN_TEST(test_collect_shown_is_the_unclipped_part);
    RUN_TEST(test_collect_shown_of_a_slid_child);
    RUN_TEST(test_collect_shown_snaps_to_drawn_pixels);
    RUN_TEST(test_collect_shown_of_a_floating_clipped_to_its_parent);
    RUN_TEST(test_collect_shown_at_the_window_edge);
    RUN_TEST(test_collect_role_from_def_name);
    RUN_TEST(test_collect_parent_children);
    RUN_TEST(test_collect_label_distinct_from_text);
    RUN_TEST(test_collect_all_nodes_disabled_present);
    RUN_TEST(test_project_2d_plain);
    RUN_TEST(test_project_2d_affine_translation);
    RUN_TEST(test_project_3d_ortho_aabb);
    RUN_TEST(test_project_3d_behind_camera_flag);
    RUN_TEST(test_project_3d_keeps_the_part_between_near_and_far);
    RUN_TEST(test_collect_owned_tracks_max_elements);
    RUN_TEST(test_agree_on_a_sub_pixel_clip);
    RUN_TEST(test_agree_in_a_letterbox);
    RUN_TEST(test_agree_on_an_edge_past_a_pixel_center);
    RUN_TEST(test_agree_on_a_3d_clip_through_near_and_far);
    RUN_TEST(test_agree_on_a_tilted_panel_cut_to_a_triangle);
    RUN_TEST(test_agree_on_a_float_in_a_transformed_clip);
    RUN_TEST(test_agree_on_a_wide_row_in_a_y_clip);
    return UNITY_END();
}

#else /* NT_UI_DEBUG_TOOLS off: probe is DEBUG_TOOLS-gated; compile to a passing stub. */

/* main's UnityBegin/End refs pull unity.c.obj whole, and its UnityDefaultTestRun references
 * setUp/tearDown — define empty stubs so the stub links even though no RUN_TEST runs here. */
void setUp(void) {}
void tearDown(void) {}

int main(void) {
    UNITY_BEGIN();
    return UNITY_END();
}

#endif
