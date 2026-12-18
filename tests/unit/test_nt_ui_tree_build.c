/* Post-EndLayout build pass tests.
 *
 * Verifies nt_ui_internal_build_tree composes accum + opacity correctly down
 * the Clay element tree, seeds floating roots from parentId, and marks
 * synthetic SCISSOR_START commands with nt_layout_index = -1. */

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "core/nt_assert.h"
#include "input/nt_input.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_inspector.h"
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

// #region helpers
/* Tests probe tree_baked by scanning all entries and matching on rotation /
 * opacity values (each test uses distinct non-identity values). */
static bool near_eq(float a, float b, float eps) { return fabsf(a - b) <= eps; }

static bool baked_is_identity(const nt_ui_baked_xform_t *bk) {
    if (bk == NULL) {
        return false;
    }
    return near_eq(bk->m[0], 1.0F, 1e-5F) && near_eq(bk->m[4], 0.0F, 1e-5F) && near_eq(bk->m[1], 0.0F, 1e-5F) && near_eq(bk->m[5], 1.0F, 1e-5F) && near_eq(bk->m[12], 0.0F, 1e-5F) &&
           near_eq(bk->m[13], 0.0F, 1e-5F) && near_eq(bk->opacity, 1.0F, 1e-5F);
}

/* Decompose the rotation from the composed affine. Sound ONLY for rotate-then-uniform-scale
 * compositions (columns orthogonal, equal length). Asserts to fail loud if the caller
 * accidentally introduces shear or non-uniform scale — atan2f(c, a) lies in those cases. */
static float baked_rotation(const nt_ui_baked_xform_t *bk) {
    const float col0_len = sqrtf((bk->m[0] * bk->m[0]) + (bk->m[1] * bk->m[1]));
    const float col1_len = sqrtf((bk->m[4] * bk->m[4]) + (bk->m[5] * bk->m[5]));
    const float ortho = (bk->m[0] * bk->m[4]) + (bk->m[1] * bk->m[5]);
    NT_ASSERT(fabsf(ortho) < 1e-3F && "baked_rotation: composed affine has shear; helper unsound");
    NT_ASSERT(fabsf(col0_len - col1_len) < 1e-3F && "baked_rotation: composed affine has non-uniform scale; helper unsound");
    (void)col0_len;
    (void)col1_len;
    (void)ortho;
    return atan2f(bk->m[1], bk->m[0]);
}

static void tree_build_setup_ctx_max_elements(uint32_t max_elements) {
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

static void retained_ids_declare_frame(int32_t first, int32_t count) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    for (int32_t i = first; i < first + count; ++i) {
        CLAY({.id = CLAY_IDI("retained_item", i), .layout = {.sizing = {CLAY_SIZING_FIXED(10.0F), CLAY_SIZING_FIXED(10.0F)}}}) {}
    }
    nt_ui_end(s_fx.ctx);
}

/* With max_elements 32, the root plus 31 elements reaches Clay's last layout slot. */
static void overflow_declare_boxes(void) { retained_ids_declare_frame(0, 31); }

static void overflow_declare_text(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    for (int32_t i = 0; i < 30; ++i) {
        CLAY({.id = CLAY_IDI("retained_item", i), .layout = {.sizing = {CLAY_SIZING_FIXED(10.0F), CLAY_SIZING_FIXED(10.0F)}}}) {}
    }
    CLAY_TEXT(CLAY_STRING("overflow"), CLAY_TEXT_CONFIG({.fontSize = 16}));
    nt_ui_end(s_fx.ctx);
}

/* After a frame of 30 other ids, the clip and its box take hashmap slots 32 and 33. */
static void retained_ids_declare_clipped_box(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("retained_pad"), .layout = {.sizing = {CLAY_SIZING_FIXED(0.0F), CLAY_SIZING_FIXED(0.0F)}}}) {}
    CLAY({.id = CLAY_ID("retained_clip"), .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}}, .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("retained_box"), .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}}}) {}
    }
    nt_ui_end(s_fx.ctx);
}

// #endregion

// #region tests

/* ---- 1. Empty layout — only auto root container; tree_baked[0] = identity. ---- */
static void test_identity_root(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_end(s_fx.ctx);

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(1, N);
    const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, 0);
    TEST_ASSERT_NOT_NULL(bk);
    TEST_ASSERT_TRUE_MESSAGE(baked_is_identity(bk), "root container baked must be identity");
    /* Root container is layoutElementTreeRoots[0]. */
    TEST_ASSERT_EQUAL_INT32(0, nt_ui_internal_test_get_tree_root_for_elem(s_fx.ctx, 0));
}

/* ---- 2. Single CLAY child with HAS_TRANSFORM (rotation 30deg) — baked composes. ---- */
static void test_single_xform_root(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t t = nt_ui_transform_defaults();
    t.rotation_z = DEG2RAD(30.0F);
    CLAY({.id = CLAY_ID("rot_container"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = 100.0F, .y = 100.0F}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}},
          .userData = (void *)NT_UI_DATA_XFORM(0, &t, 1.0F)}) {}
    nt_ui_end(s_fx.ctx);

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(2, N);
    /* rot_container is a floating root; its index is somewhere in [1, N). The
     * exact slot depends on Clay's allocation order. Find it by scanning all
     * baked entries: only one should have non-identity rotation. */
    bool found = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (!baked_is_identity(bk) && fabsf(baked_rotation(bk) - DEG2RAD(30.0F)) <= 1e-3F) {
            found = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found, "expected to find a baked entry with rotation 30deg");
}

/* ---- 3. Two stacked transforms — leaf inherits composed rotation. ---- */
static void test_chain_xform_2level(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t outer = nt_ui_transform_defaults();
    outer.rotation_z = DEG2RAD(10.0F);
    nt_ui_transform_t inner = nt_ui_transform_defaults();
    inner.rotation_z = DEG2RAD(20.0F);
    CLAY({.id = CLAY_ID("outer"),
          .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
          .userData = (void *)NT_UI_DATA_XFORM(0, &outer, 1.0F)}) {
        CLAY({.id = CLAY_ID("inner"), .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &inner, 1.0F)}) {}
    }
    nt_ui_end(s_fx.ctx);

    /* Find inner — its baked Z-rotation should be 30deg (10 + 20 composed). */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found_inner = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (fabsf(baked_rotation(bk) - DEG2RAD(30.0F)) <= 1e-3F) {
            found_inner = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found_inner, "inner leaf must inherit composed rotation 10+20=30deg");
}

/* ---- 4. Opacity inheritance — leaf opacity = parent * own. ---- */
static void test_opacity_inheritance_2level(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t id_xform = nt_ui_transform_defaults();
    CLAY({.id = CLAY_ID("p"), .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &id_xform, 0.5F)}) {
        CLAY({.id = CLAY_ID("c"), .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &id_xform, 0.4F)}) {}
    }
    nt_ui_end(s_fx.ctx);

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    /* Inner opacity = 0.5 * 0.4 = 0.2. Outer = 0.5. Find both. */
    bool found_inner = false, found_outer = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (near_eq(bk->opacity, 0.20F, 1e-3F)) {
            found_inner = true;
        } else if (near_eq(bk->opacity, 0.50F, 1e-3F)) {
            found_outer = true;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found_outer, "outer opacity 0.5 not found");
    TEST_ASSERT_TRUE_MESSAGE(found_inner, "inner opacity 0.5*0.4=0.2 not found");
}

/* Floating ATTACH_TO_ROOT seeds identity (parent rotation NOT inherited); the
 * lexical parent `wrap` still composes its own 45° via main-tree DFS. */
static void test_floating_attach_to_root_identity_seed(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t rot = nt_ui_transform_defaults();
    rot.rotation_z = DEG2RAD(45.0F);
    CLAY({.id = CLAY_ID("wrap"), .layout = {.sizing = {CLAY_SIZING_FIXED(400.0F), CLAY_SIZING_FIXED(400.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &rot, 1.0F)}) {
        CLAY({.id = CLAY_ID("tooltip"),
              .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = 100.0F, .y = 100.0F}},
              .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    /* tooltip's baked must be identity (ATTACH_TO_ROOT means its parent in the
     * tree is root container → tree_baked[0] = identity → tooltip identity).
     * Scan all floating roots; at least one should be identity. */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    int32_t tooltip_idx = -1;
    bool found_wrap_45 = false;
    for (int32_t i = 1; i < N; ++i) {
        const int32_t root_idx = nt_ui_internal_test_get_tree_root_for_elem(s_fx.ctx, i);
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (root_idx > 0 && baked_is_identity(bk)) {
            /* Floating root with identity baked = tooltip. */
            tooltip_idx = i;
        } else if (root_idx < 0 && fabsf(baked_rotation(bk) - DEG2RAD(45.0F)) <= 1e-3F) {
            /* Non-root element with 45deg = wrap (composed its own xform via main-tree DFS). */
            found_wrap_45 = true;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(tooltip_idx >= 0, "ATTACH_TO_ROOT floating with parent-rotation should have identity baked");
    TEST_ASSERT_TRUE_MESSAGE(found_wrap_45, "lexical parent (wrap) should have composed 45deg via main-tree DFS");
}

/* ---- 6. Floating ATTACH_TO_PARENT → inherits lexical parent's xform. ---- */
static void test_floating_attach_to_parent_inherits_xform(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t rot = nt_ui_transform_defaults();
    rot.rotation_z = DEG2RAD(45.0F);
    CLAY({.id = CLAY_ID("card"), .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &rot, 1.0F)}) {
        CLAY(
            {.id = CLAY_ID("badge"), .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {.x = 10.0F, .y = 10.0F}}, .layout = {.sizing = {CLAY_SIZING_FIXED(40.0F), CLAY_SIZING_FIXED(40.0F)}}}) {
        }
    }
    nt_ui_end(s_fx.ctx);

    /* badge has no own xform but its parent is card (45deg). Its tree_baked
     * rotation should be 45deg. Scan floating roots. */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found = false;
    for (int32_t i = 1; i < N; ++i) {
        const int32_t root_idx = nt_ui_internal_test_get_tree_root_for_elem(s_fx.ctx, i);
        if (root_idx > 0) {
            const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
            if (fabsf(baked_rotation(bk) - DEG2RAD(45.0F)) <= 1e-3F) {
                found = true;
                break;
            }
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found, "ATTACH_TO_PARENT floating should inherit lexical parent's 45deg rotation");
}

/* Regression: a floating child with a NEGATIVE zIndex (e.g. a tooltip drop-shadow) makes Clay sort it
 * ahead of the document root in layoutElementTreeRoots, pushing the doc root off array index 0. The build
 * pass must identity-seed the doc root by its parentId==0 marker (not by "index 0") and resolve the
 * negative-z float from its real parent — not trip the "parentId not in hashmap" assert on the doc root. */
static void test_negative_zindex_float_does_not_displace_root_seed(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t rot = nt_ui_transform_defaults();
    rot.rotation_z = DEG2RAD(35.0F);
    CLAY({.id = CLAY_ID("card"), .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &rot, 1.0F)}) {
        CLAY({.id = CLAY_ID("shadow"), .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = -1}, .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}}}) {}
    }
    nt_ui_end(s_fx.ctx); /* pre-fix: traps here — doc root (parentId 0) sorted off index 0 → not in hashmap */

    /* The negative-z float really did displace the doc root from tree-root index 0 (else no regression). */
    TEST_ASSERT_TRUE_MESSAGE(nt_ui_internal_test_get_tree_root_for_elem(s_fx.ctx, 0) != 0, "negative-zIndex float should sort ahead of the doc root (test no longer exercises the bug)");
    /* Doc root (element 0) still identity-seeded despite not being at tree-root index 0. */
    const nt_ui_baked_xform_t *root_bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, 0);
    TEST_ASSERT_TRUE_MESSAGE(baked_is_identity(root_bk), "doc root baked must stay identity when a negative-z float reorders tree roots");
    /* The shadow (floating, attach-to-parent) still inherits the card's 35deg via its real parent. */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found_shadow_35 = false;
    for (int32_t i = 1; i < N; ++i) {
        if (nt_ui_internal_test_get_tree_root_for_elem(s_fx.ctx, i) < 0) {
            continue;
        }
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (!baked_is_identity(bk) && fabsf(baked_rotation(bk) - DEG2RAD(35.0F)) <= 1e-3F) {
            found_shadow_35 = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found_shadow_35, "negative-z float should inherit its parent card's 35deg rotation");
}

/* ---- 7. Floating ATTACH_TO_ELEMENT_WITH_ID → inherits target element's xform. ---- */
static void test_floating_attach_to_element_with_id_inherits_xform(void) {
    nt_pointer_t mouse = {0};
    nt_ui_transform_t rot = nt_ui_transform_defaults();
    rot.rotation_z = DEG2RAD(15.0F);
    /* The second frame re-declares a retained anchor before attaching to it. */
    for (int frame = 0; frame < 2; ++frame) {
        nt_ui_begin(s_fx.ctx, &(nt_ui_frame_desc_t){
                                  .layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
        CLAY({.id = CLAY_ID("anchor"),
              .floating = {.attachTo = CLAY_ATTACH_TO_ROOT},
              .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}},
              .userData = (void *)NT_UI_DATA_XFORM(0, &rot, 1.0F)}) {}
        CLAY({.id = CLAY_ID("attached"),
              .floating = {.attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = CLAY_ID("anchor").id},
              .layout = {.sizing = {CLAY_SIZING_FIXED(20.0F), CLAY_SIZING_FIXED(20.0F)}}}) {}
        nt_ui_end(s_fx.ctx);
    }

    /* attached has no own xform; should inherit anchor's 15deg. */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    int32_t rot_count = 0;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (fabsf(baked_rotation(bk) - DEG2RAD(15.0F)) <= 1e-3F) {
            rot_count++;
        }
    }
    /* Both anchor (own xform) and attached (inherit) should show 15deg. */
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(2, rot_count);
}

static void declare_attached_to_anchor(void) {
    CLAY({.id = CLAY_ID("attached"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = CLAY_ID("anchor").id},
          .layout = {.sizing = {CLAY_SIZING_FIXED(20.0F), CLAY_SIZING_FIXED(20.0F)}}}) {}
}

/* Attaching to a parent retained from the previous frame but not yet declared in this one asserts at declaration. */
static void test_floating_retained_parent_asserts_at_declaration(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("anchor"), .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}}}) {}
    nt_ui_end(s_fx.ctx);

    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    TEST_ASSERT_TRUE(Clay_GetElementData(CLAY_ID("anchor")).found);
    NT_TEST_EXPECT_ASSERT(declare_attached_to_anchor());
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "Clay reported a contract violation"));
}

/* Ids absent for a frame are pruned, so a churning id set never fills the map. */
static void test_retained_ids_prune_ids_absent_this_frame(void) {
    enum { MAX_ELEMENTS = 32, PER_FRAME = 10, FRAMES = 20 };
    tree_build_setup_ctx_max_elements(MAX_ELEMENTS);
    for (int32_t frame = 0; frame < FRAMES; ++frame) {
        retained_ids_declare_frame(frame * PER_FRAME, PER_FRAME);
    }
    TEST_ASSERT_FALSE(nt_ui_get_bbox(s_fx.ctx, CLAY_IDI("retained_item", 0).id).found);
    TEST_ASSERT_TRUE(nt_ui_get_bbox(s_fx.ctx, CLAY_IDI("retained_item", (FRAMES - 1) * PER_FRAME).id).found);
}

/* A full frame followed by a full frame of different ids never overflows the id hashmap. */
static void test_retained_ids_disjoint_full_frames_fit(void) {
    enum { MAX_ELEMENTS = 32, PER_FRAME = MAX_ELEMENTS - 2 };
    tree_build_setup_ctx_max_elements(MAX_ELEMENTS);
    retained_ids_declare_frame(0, PER_FRAME);
    retained_ids_declare_frame(PER_FRAME, PER_FRAME);
    retained_ids_declare_frame(0, PER_FRAME);
    TEST_ASSERT_TRUE(nt_ui_get_bbox(s_fx.ctx, CLAY_IDI("retained_item", 0).id).found);
}

/* Hit-testing walks hit_* mirrors by hashmap slot, which can exceed max_elements. */
static void test_retained_ids_hit_through_clip_in_upper_slot(void) {
    tree_build_setup_ctx_max_elements(32U);
    retained_ids_declare_frame(0, 30);
    retained_ids_declare_clipped_box();
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    const bool hit = nt_ui_test_hit(s_fx.ctx, CLAY_ID("retained_box").id, 25.0F, 25.0F);
    const bool found = nt_ui_get_bbox(s_fx.ctx, CLAY_ID("retained_box").id).found;
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_TRUE(hit);
    TEST_ASSERT_TRUE(found);
}

static void test_layout_element_overflow_asserts(void) {
    tree_build_setup_ctx_max_elements(32U);
    NT_TEST_EXPECT_ASSERT(overflow_declare_boxes());
}

static void test_layout_text_overflow_asserts(void) {
    tree_build_setup_ctx_max_elements(32U);
    NT_TEST_EXPECT_ASSERT(overflow_declare_text());
}

/* Before the first nt_ui_end, a just-declared id has no previous-frame bbox. */
static void test_retained_ids_first_frame_has_no_bbox(void) {
    tree_build_setup_ctx_max_elements(32U);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_IDI("retained_item", 0), .layout = {.sizing = {CLAY_SIZING_FIXED(10.0F), CLAY_SIZING_FIXED(10.0F)}}}) {}
    const bool found = nt_ui_get_bbox(s_fx.ctx, CLAY_IDI("retained_item", 0).id).found;
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_FALSE(found);
}

/* A new id that reuses a pruned slot must not read the old owner's hit data. */
static void test_retained_ids_reused_slot_has_no_stale_bbox(void) {
    tree_build_setup_ctx_max_elements(32U);
    retained_ids_declare_frame(0, 1);
    retained_ids_declare_frame(1, 1);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_IDI("retained_item", 2), .layout = {.sizing = {CLAY_SIZING_FIXED(10.0F), CLAY_SIZING_FIXED(10.0F)}}}) {}
    const bool found = nt_ui_get_bbox(s_fx.ctx, CLAY_IDI("retained_item", 2).id).found;
    nt_ui_end(s_fx.ctx);
    TEST_ASSERT_FALSE(found);
}

/* ---- 8. Floating chain — A's xform propagates to B (attached to A). ---- */
static void test_floating_inside_floating_chain(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t rotA = nt_ui_transform_defaults();
    rotA.rotation_z = DEG2RAD(10.0F);
    nt_ui_transform_t rotB = nt_ui_transform_defaults();
    rotB.rotation_z = DEG2RAD(20.0F);
    CLAY({.id = CLAY_ID("A"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT},
          .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}},
          .userData = (void *)NT_UI_DATA_XFORM(0, &rotA, 1.0F)}) {}
    CLAY({.id = CLAY_ID("B"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID, .parentId = CLAY_ID("A").id},
          .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}},
          .userData = (void *)NT_UI_DATA_XFORM(0, &rotB, 1.0F)}) {}
    nt_ui_end(s_fx.ctx);

    /* B should have composed rotation 10+20 = 30deg. */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (fabsf(baked_rotation(bk) - DEG2RAD(30.0F)) <= 1e-3F) {
            found = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found, "floating chain A→B should produce composed rotation 10+20=30deg");
}

/* ---- 9. Floating ATTACH_TO_PARENT with OWN xform — composed on seed. ---- */
static void test_floating_with_own_xform_composes_on_seed(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t outer = nt_ui_transform_defaults();
    outer.rotation_z = DEG2RAD(10.0F);
    nt_ui_transform_t inner = nt_ui_transform_defaults();
    inner.rotation_z = DEG2RAD(20.0F);
    CLAY({.id = CLAY_ID("outer"), .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &outer, 1.0F)}) {
        CLAY({.id = CLAY_ID("float"),
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT},
              .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}},
              .userData = (void *)NT_UI_DATA_XFORM(0, &inner, 1.0F)}) {}
    }
    nt_ui_end(s_fx.ctx);

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found_30 = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (fabsf(baked_rotation(bk) - DEG2RAD(30.0F)) <= 1e-3F) {
            found_30 = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found_30, "floating's own xform composes on top of parent seed: 10+20=30deg");
}

/* ---- 10. NT_UI_DATA_LAYER singleton — flags=0, no compose. ---- */
static void test_user_data_singleton_layer_only(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("plain"), .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}}, .userData = NT_UI_CLAY_DATA(5)}) {}
    nt_ui_end(s_fx.ctx);

    /* Layer-only userData should produce identity baked for the element. */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool any_non_identity = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (!baked_is_identity(bk)) {
            any_non_identity = true;
            break;
        }
    }
    TEST_ASSERT_FALSE_MESSAGE(any_non_identity, "layer-only userData must keep tree_baked at identity");
}

/* ---- 11. NT_UI_DATA_XFORM macro copies transform by value (caller stack lifetime). ---- */
static void test_user_data_xform_macro_copies_transform_by_value(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    {
        nt_ui_transform_t t = nt_ui_transform_defaults();
        t.rotation_z = DEG2RAD(25.0F);
        CLAY({.id = CLAY_ID("xformed"), .layout = {.sizing = {CLAY_SIZING_FIXED(60.0F), CLAY_SIZING_FIXED(60.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(3, &t, 0.7F)}) {}
        /* `t` goes out of scope here; the scratch-alloc copy keeps it alive. */
    }
    nt_ui_end(s_fx.ctx);

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found_xform = false;
    bool found_opacity = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (fabsf(baked_rotation(bk) - DEG2RAD(25.0F)) <= 1e-3F) {
            found_xform = true;
        }
        if (near_eq(bk->opacity, 0.7F, 1e-3F)) {
            found_opacity = true;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found_xform, "XFORM macro must preserve rotation");
    TEST_ASSERT_TRUE_MESSAGE(found_opacity, "XFORM macro must preserve opacity");
}

/* ---- 12. Singleton table: every slot has opacity=1.0F, flags=0. ---- */
static void test_singleton_opacity_default(void) {
    const nt_ui_element_data_t *d0 = nt_ui_make_element_data(0, NULL);
    const nt_ui_element_data_t *d128 = nt_ui_make_element_data(128, NULL);
    const nt_ui_element_data_t *d255 = nt_ui_make_element_data(255, NULL);
    TEST_ASSERT_TRUE(near_eq(d0->opacity, 1.0F, 1e-6F));
    TEST_ASSERT_TRUE(near_eq(d128->opacity, 1.0F, 1e-6F));
    TEST_ASSERT_TRUE(near_eq(d255->opacity, 1.0F, 1e-6F));
    TEST_ASSERT_EQUAL_UINT8(0, d0->flags);
    TEST_ASSERT_EQUAL_UINT8(0, d128->flags);
    TEST_ASSERT_EQUAL_UINT8(0, d255->flags);
}

/* Synthetic SCISSOR_START (root-scope clip wrap for a floating child with
 * clipTo=ATTACHED_PARENT) is marked with nt_layout_index = -1. */
static void test_synthetic_scissor_start_marked(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    CLAY({.id = CLAY_ID("clip_parent"), .layout = {.sizing = {CLAY_SIZING_FIXED(300.0F), CLAY_SIZING_FIXED(300.0F)}}, .clip = {.horizontal = true, .vertical = true}}) {
        CLAY({.id = CLAY_ID("the_float"),
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT},
              .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    /* Both kinds must coexist:
     *  (a) synthetic root-wrap (nt_layout_index = -1)
     *  (b) per-element from clip_parent's own clip (nt_layout_index >= 0). */
    int32_t synthetic_count = 0;
    int32_t per_element_count = 0;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_SCISSOR_START) {
            continue;
        }
        if (c->nt_layout_index < 0) {
            synthetic_count++;
        } else {
            per_element_count++;
        }
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(1, synthetic_count);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32_MESSAGE(1, per_element_count, "per-element SCISSOR_START from CLAY({.clip}) must survive with nt_layout_index >= 0");
}

/* ---- 14. Empty layout — tree_baked[0] still identity (no game CLAY blocks). ---- */
static void test_tree_baked_identity_init_on_empty_layout(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_end(s_fx.ctx);

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(1, N);
    /* All live elements should be identity (no userData attached). */
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        TEST_ASSERT_TRUE_MESSAGE(baked_is_identity(bk), "empty layout: every live element baked must be identity");
    }
}

/* min_arena_size delta between two max_elements values must include per-element
 * growth for tree_baked (40B) + tree_root_for_elem (4B) + hit_baked (40B) +
 * hit_clip_parent_id (4B). tree_dfs_stack is fixed-size and excluded. */
static void test_min_arena_size_includes_tree_storage(void) {
    nt_ui_create_desc_t desc_small = nt_ui_create_desc_defaults();
    desc_small.max_elements = 256U;
    nt_ui_create_desc_t desc_large = nt_ui_create_desc_defaults();
    desc_large.max_elements = 1024U;

    const size_t sz_small = nt_ui_min_arena_size(&desc_small);
    const size_t sz_large = nt_ui_min_arena_size(&desc_large);
    TEST_ASSERT_GREATER_THAN_size_t(sz_small, sz_large);

    /* Per-element bytes that grow with max_elements:
     *   tree_baked (80) + tree_root_for_elem (4) + hit_baked (80) + hit_clip_parent_id (4) = 168. */
    const size_t per_elem_bytes = 80U + 4U + 80U + 4U;
    const size_t expected_delta_floor = per_elem_bytes * (1024U - 256U);
    TEST_ASSERT_GREATER_OR_EQUAL_size_t(expected_delta_floor, sz_large - sz_small);
}

/* Each ctx owns its tree storage (no aliasing): two ctxs side-by-side produce
 * divergent baked entries when only one runs a HAS_TRANSFORM layout. */
static void test_multi_ctx_tree_storage_isolated(void) {
    /* Spin up a second ctx without re-running the fixture (which would shut
     * down the modules s_fx depends on). Use a separate arena slot. */
    static alignas(NT_UI_ARENA_ALIGN) uint8_t s_arena_b[NT_UI_TEST_ARENA_SIZE];
    const nt_ui_create_desc_t desc = nt_ui_create_desc_defaults();
    nt_ui_context_t *ctx_b = nt_ui_create_context(s_arena_b, sizeof s_arena_b, &desc);
    TEST_ASSERT_NOT_NULL(ctx_b);
    nt_ui_set_atlas_white_region(ctx_b, s_fx.atlas.handle, s_fx.atlas.white_region_idx);
    nt_ui_set_sprite_material(ctx_b, s_fx.sprite_material);
    nt_ui_set_text_material(ctx_b, s_fx.text_material);
    nt_ui_set_font(ctx_b, 0U, s_fx.stub_font);

    /* ctx A: declare a rotated container. ctx B: empty layout. */
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t rot = nt_ui_transform_defaults();
    rot.rotation_z = DEG2RAD(60.0F);
    CLAY({.id = CLAY_ID("ctx_a_rot"), .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &rot, 1.0F)}) {}
    nt_ui_end(s_fx.ctx);

    nt_ui_begin(ctx_b,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_end(ctx_b);

    /* ctx A has at least one element with 60deg rotation. */
    const int32_t Na = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool a_has_60 = false;
    for (int32_t i = 0; i < Na; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (fabsf(baked_rotation(bk) - DEG2RAD(60.0F)) <= 1e-3F) {
            a_has_60 = true;
            break;
        }
    }
    /* ctx B has no element with 60deg rotation. */
    const int32_t Nb = nt_ui_internal_test_get_tree_baked_count(ctx_b);
    bool b_has_60 = false;
    for (int32_t i = 0; i < Nb; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(ctx_b, i);
        if (fabsf(baked_rotation(bk) - DEG2RAD(60.0F)) <= 1e-3F) {
            b_has_60 = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(a_has_60, "ctx A should have a 60deg-rotated baked entry");
    TEST_ASSERT_FALSE_MESSAGE(b_has_60, "ctx B (empty layout) must NOT see ctx A's 60deg — storage aliasing");

    nt_ui_destroy_context(ctx_b);
}

/* last_build_tree_ms is populated and stays under 5 ms for ~100 elements
 * on native-debug (catches O(N²) build-tree blowups). */
static void test_build_tree_ms_recorded_and_under_budget(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    /* 100 nested boxes + 1 root = 101 elements. Realistic UI bound. */
    enum { N_BOXES = 100 };
    for (int32_t i = 0; i < N_BOXES; ++i) {
        CLAY({.id = CLAY_IDI("box", i), .layout = {.sizing = {CLAY_SIZING_FIXED(20.0F), CLAY_SIZING_FIXED(20.0F)}}}) {}
    }
    nt_ui_end(s_fx.ctx);

    const float ms = nt_ui_get_last_build_tree_ms(s_fx.ctx);
#if NT_UI_TIMING_ENABLED
    /* Field populated (not garbage). */
    TEST_ASSERT_TRUE_MESSAGE(ms >= 0.0F && ms < 1000.0F, "build_tree_ms outside [0, 1000] — likely uninit/garbage");
    /* Native-debug budget: 5 ms for 100 elements. O(N) DFS over N=101 with a
     * single compose_transform_level call per element should run in microseconds
     * on any reasonable hardware. 5 ms is a 1000× margin for slow CI / valgrind. */
    TEST_ASSERT_TRUE_MESSAGE(ms < 5.0F, "build_tree exceeded 5 ms perf budget for 100-element layout — likely O(N²) regression");
#else
    TEST_ASSERT_TRUE(ms == 0.0F);
#endif
}

#if NT_UI_DEBUG_TOOLS
// #region inspector_active tests

/* Inspector-emitted elements use NT_UI_CLAY_DATA(NT_UI_LAYER_DEBUG_*) singletons
 * with flags=0; every entry must end up with identity baked. */
static void test_inspector_subtree_baked_identity(void) {
    nt_ui_inspector_set_active(s_fx.ctx, true);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    /* No user CLAY blocks — let the inspector emit alone. */
    nt_ui_end(s_fx.ctx);

    /* Inspector emits many elements; tree_baked.length should now exceed the
     * empty-layout baseline. */
    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    TEST_ASSERT_GREATER_THAN_INT32_MESSAGE(10, N, "inspector_active should emit many CLAY elements");

    /* All entries identity — inspector userData is layer-only singletons. */
    int32_t non_identity = 0;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (!baked_is_identity(bk)) {
            non_identity++;
        }
    }
    TEST_ASSERT_EQUAL_INT32_MESSAGE(0, non_identity, "every inspector-emitted element should have identity baked");
}

/* The inspector tree pane is a real CLIP element (ntInsp_OuterScrollPane), so it emits a per-element
 * SCISSOR_START (nt_layout_index >= 0) that the build pass leaves untouched. Tree rows scroll IN-FLOW
 * now (no floating overlay), so the inspector itself no longer produces a synthetic scissor — the
 * generic synthetic-scissor build path is covered by test_synthetic_scissor_start_marked. */
static void test_inspector_active_synthetic_scissor_handled(void) {
    nt_ui_inspector_set_active(s_fx.ctx, true);
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_end(s_fx.ctx);

    int32_t per_element_count = 0;
    for (int32_t i = 0; i < s_fx.ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &s_fx.ctx->frozen_cmds.internalArray[i];
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_SCISSOR_START) {
            continue;
        }
        if (c->nt_layout_index >= 0) {
            per_element_count++;
        }
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT32_MESSAGE(1, per_element_count, "the inspector CLIP element (scroll pane) should emit a per-element SCISSOR_START");
}

// #endregion
#endif /* NT_UI_DEBUG_TOOLS */

// #endregion

// #region tests_shear_composition
/* Outer non-uniform scale + inner rotation produces shear in the composed
 * affine. Scene-graph order: accum_inner = accum_outer · L_inner = S(2,1) · R(30°).
 * All four affine coefficients must round-trip exactly (no atan2 decomposition). */
static void test_shear_composition_nonuniform_scale_then_rotation(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});

    nt_ui_transform_t outer = nt_ui_transform_defaults();
    outer.scale_x = 2.0F;
    outer.scale_y = 1.0F;
    nt_ui_transform_t inner = nt_ui_transform_defaults();
    inner.rotation_z = DEG2RAD(30.0F);

    CLAY({.id = CLAY_ID("shear_outer"),
          .layout = {.sizing = {CLAY_SIZING_FIXED(200.0F), CLAY_SIZING_FIXED(200.0F)}, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
          .userData = (void *)NT_UI_DATA_XFORM(0, &outer, 1.0F)}) {
        CLAY({.id = CLAY_ID("shear_inner"), .layout = {.sizing = {CLAY_SIZING_FIXED(50.0F), CLAY_SIZING_FIXED(50.0F)}}, .userData = (void *)NT_UI_DATA_XFORM(0, &inner, 1.0F)}) {}
    }
    nt_ui_end(s_fx.ctx);

    /* Expected composed linear part (scene-graph: accum_outer · L_inner):
     *   S(2,1) · R(30°) = [[2,0],[0,1]] · [[cos30,-sin30],[sin30,cos30]]
     *                   = [[2cos30, -2sin30], [sin30, cos30]]
     *                   ~ [[1.732, -1.000], [0.500, 0.866]]
     * Columns col0=(1.732, 0.5), col1=(-1.0, 0.866); col0·col1 ≈ -1.299 != 0 = shear. */
    const float exp_a = 2.0F * cosf(DEG2RAD(30.0F));
    const float exp_b = -2.0F * sinf(DEG2RAD(30.0F));
    const float exp_c = sinf(DEG2RAD(30.0F));
    const float exp_d = cosf(DEG2RAD(30.0F));

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found_inner = false;
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        if (fabsf(bk->m[0] - exp_a) < 1e-3F && fabsf(bk->m[4] - exp_b) < 1e-3F && fabsf(bk->m[1] - exp_c) < 1e-3F && fabsf(bk->m[5] - exp_d) < 1e-3F) {
            found_inner = true;
            /* Sanity: columns are non-orthogonal — shear is what we wanted. */
            const float ortho = (bk->m[0] * bk->m[4]) + (bk->m[1] * bk->m[5]);
            TEST_ASSERT_TRUE_MESSAGE(fabsf(ortho) > 0.1F, "composed affine should carry shear (col0.col1 != 0)");
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found_inner, "expected inner baked = S(2,1).R(30deg) exact (no atan2 decomposition)");
}

/* ---- 3D compose: rotation_y on a CLAY parent composes into the baked mat4's col0 X (cos(rot_y))
 *      and col2 Z (cos(rot_y)). Validates that the cglm euler_xyz pipeline survives single-axis
 *      Y rotation, which is the card-flip use case driving the 3D refactor. ---- */
static void test_transform_3d_rotation_y_compose(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx,
                &(nt_ui_frame_desc_t){.layout_w = SCREEN_W, .layout_h = SCREEN_H, .pointers = &mouse, .pointer_count = 1, .viewport = {0, 0, (int32_t)SCREEN_W, (int32_t)SCREEN_H}, .px_per_dp = 1.0F});
    nt_ui_transform_t t = nt_ui_transform_defaults();
    t.rotation_y = DEG2RAD(60.0F);
    CLAY({.id = CLAY_ID("rot_y_card"),
          .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {.x = 100.0F, .y = 100.0F}},
          .layout = {.sizing = {CLAY_SIZING_FIXED(100.0F), CLAY_SIZING_FIXED(100.0F)}},
          .userData = (void *)NT_UI_DATA_XFORM(0, &t, 1.0F)}) {}
    nt_ui_end(s_fx.ctx);

    const int32_t N = nt_ui_internal_test_get_tree_baked_count(s_fx.ctx);
    bool found = false;
    const float expected_cos = cosf(DEG2RAD(60.0F)); /* 0.5 */
    for (int32_t i = 0; i < N; ++i) {
        const nt_ui_baked_xform_t *bk = nt_ui_internal_test_get_tree_baked(s_fx.ctx, i);
        /* R_y produces: col0 = (cos, 0, -sin, 0); col2 = (sin, 0, cos, 0). m[0] = cos, m[10] = cos. */
        if (fabsf(bk->m[0] - expected_cos) < 1e-5F && fabsf(bk->m[10] - expected_cos) < 1e-5F) {
            found = true;
            break;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found, "expected baked entry with rot_y=60deg producing m[0]=m[10]=cos(60)=0.5");
}
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_identity_root);
    RUN_TEST(test_single_xform_root);
    RUN_TEST(test_chain_xform_2level);
    RUN_TEST(test_opacity_inheritance_2level);
    RUN_TEST(test_floating_attach_to_root_identity_seed);
    RUN_TEST(test_floating_attach_to_parent_inherits_xform);
    RUN_TEST(test_negative_zindex_float_does_not_displace_root_seed);
    RUN_TEST(test_floating_attach_to_element_with_id_inherits_xform);
    RUN_TEST(test_floating_retained_parent_asserts_at_declaration);
    RUN_TEST(test_retained_ids_prune_ids_absent_this_frame);
    RUN_TEST(test_retained_ids_disjoint_full_frames_fit);
    RUN_TEST(test_retained_ids_first_frame_has_no_bbox);
    RUN_TEST(test_retained_ids_reused_slot_has_no_stale_bbox);
    RUN_TEST(test_retained_ids_hit_through_clip_in_upper_slot);
    RUN_TEST(test_layout_element_overflow_asserts);
    RUN_TEST(test_layout_text_overflow_asserts);
    RUN_TEST(test_floating_inside_floating_chain);
    RUN_TEST(test_floating_with_own_xform_composes_on_seed);
    RUN_TEST(test_user_data_singleton_layer_only);
    RUN_TEST(test_user_data_xform_macro_copies_transform_by_value);
    RUN_TEST(test_singleton_opacity_default);
    RUN_TEST(test_synthetic_scissor_start_marked);
    RUN_TEST(test_tree_baked_identity_init_on_empty_layout);
    RUN_TEST(test_min_arena_size_includes_tree_storage);
    RUN_TEST(test_multi_ctx_tree_storage_isolated);
    RUN_TEST(test_build_tree_ms_recorded_and_under_budget);
    RUN_TEST(test_transform_3d_rotation_y_compose);
    RUN_TEST(test_shear_composition_nonuniform_scale_then_rotation);
#if NT_UI_DEBUG_TOOLS
    RUN_TEST(test_inspector_subtree_baked_identity);
    RUN_TEST(test_inspector_active_synthetic_scissor_handled);
#endif
    return UNITY_END();
}
