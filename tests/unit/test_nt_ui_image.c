/* Unit tests for nt_ui_image. Walker fixture with test backend; death tests
 * gated to NT_ASSERT_FULL. */

#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "renderers/nt_sprite_renderer.h"
#include "sprite_comp/nt_sprite_comp.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_sprite_test_emit.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_test_arena.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_image.h"
#include "ui/nt_ui_internal.h"
#include "unity.h"

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

/* Default untinted style. */
static const nt_ui_image_style_t s_style_default = {
    .color_packed = 0xFFFFFFFF,
    .flip_bits = 0,
    .slice9_lrtb = {0, 0, 0, 0},
    .slice9_scale = 1.0F,
};

void setUp(void) {
    nt_test_assert_install();
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

/* Helper: find the first IMAGE render command. */
static const Clay_RenderCommand *find_first_image_cmd(const nt_ui_context_t *ctx) {
    for (int32_t i = 0; i < ctx->frozen_cmds.length; ++i) {
        const Clay_RenderCommand *c = &ctx->frozen_cmds.internalArray[i];
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE) {
            return c;
        }
    }
    return NULL;
}

/* ---- Test 1: basic image emits IMAGE command ---- */
static void test_image_basic(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NULL, ref, &s_style_default, NULL); }
    nt_ui_end(s_fx.ctx);

    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_NOT_NULL(c->renderData.image.imageData);

    /* Payload carries the atlas object and region index. */
    const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)c->renderData.image.imageData;
    TEST_ASSERT_EQUAL_UINT32(minimal_ui_atlas_object(&s_fx.atlas).id, p->sprite.atlas.id);
    TEST_ASSERT_EQUAL_UINT32(s_fx.atlas.white_region_idx, p->sprite.region);
}

/* ---- Test 2: slice9 override copies to payload ---- */
static void test_image_slice9_override(void) {
    static const nt_ui_image_style_t s = {
        .color_packed = 0xFFFFFFFF,
        .flip_bits = 0,
        .slice9_lrtb = {4, 4, 4, 4},
        .slice9_scale = 1.0F,
    };
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NULL, ref, &s, NULL); }
    nt_ui_end(s_fx.ctx);

    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)c->renderData.image.imageData;
    TEST_ASSERT_EQUAL_UINT16(4, p->slice9_override[0]);
    TEST_ASSERT_EQUAL_UINT16(4, p->slice9_override[1]);
    TEST_ASSERT_EQUAL_UINT16(4, p->slice9_override[2]);
    TEST_ASSERT_EQUAL_UINT16(4, p->slice9_override[3]);
}

/* ---- Test 3: the tint rides the payload, not Clay's backgroundColor ---- */
static void test_image_tint_color(void) {
    static const nt_ui_image_style_t s = {
        .color_packed = 0x80FF8040, /* A=0x80, B=0xFF, G=0x80, R=0x40 */
        .flip_bits = 0,
        .slice9_lrtb = {0, 0, 0, 0},
        .slice9_scale = 1.0F,
    };
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NULL, ref, &s, NULL); }
    nt_ui_end(s_fx.ctx);

    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_HEX32(0x80FF8040U, ((const nt_ui_image_payload_t *)c->renderData.image.imageData)->color_packed);
    TEST_ASSERT_EQUAL_INT32(0, (int32_t)c->renderData.image.backgroundColor.a);
}

/* ---- Test 4: element_data passthrough ---- */
static void test_image_element_data_passthrough(void) {
    int marker = 77;
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NT_UI_DATA_FULL(5, &marker), ref, &s_style_default, NULL); }
    nt_ui_end(s_fx.ctx);

    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_NOT_NULL(c->userData);
    const nt_ui_element_data_t *d = (const nt_ui_element_data_t *)c->userData;
    TEST_ASSERT_EQUAL_UINT8(5U, d->layer);
    TEST_ASSERT_EQUAL_PTR(&marker, d->user_data);
}

/* ---- Test 5: flip_bits copied to payload ---- */
static void test_image_flip_bits(void) {
    static const nt_ui_image_style_t s = {
        .color_packed = 0xFFFFFFFF,
        .flip_bits = 3, /* FLIP_X | FLIP_Y */
        .slice9_lrtb = {0, 0, 0, 0},
        .slice9_scale = 1.0F,
    };
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NULL, ref, &s, NULL); }
    nt_ui_end(s_fx.ctx);

    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)c->renderData.image.imageData;
    TEST_ASSERT_EQUAL_UINT8(3, p->flip_bits);
}

/* ---- Test 6: flags + origin copied to payload ---- */
static void test_image_flags_origin(void) {
    static const nt_ui_image_style_t s = {
        .color_packed = 0xFFFFFFFF,
        .origin_x = 0.25F,
        .origin_y = 0.75F,
        .flip_bits = 0,
        .flags = NT_UI_IMAGE_ORIGIN_OVERRIDE | NT_UI_IMAGE_SLICE9_OVERRIDE,
        .slice9_scale = 1.0F,
    };
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NULL, ref, &s, NULL); }
    nt_ui_end(s_fx.ctx);

    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)c->renderData.image.imageData;
    TEST_ASSERT_EQUAL_UINT8(NT_UI_IMAGE_ORIGIN_OVERRIDE | NT_UI_IMAGE_SLICE9_OVERRIDE, p->flags);
    TEST_ASSERT_TRUE(p->origin_x == 0.25F); /* NOLINT(cert-flp30-c) exact literal */
    TEST_ASSERT_TRUE(p->origin_y == 0.75F); /* NOLINT(cert-flp30-c) exact literal */
}

/* ---- Test 7: defaults() sets origin to 0.5 and flags to 0 ---- */
static void test_image_style_defaults(void) {
    nt_ui_image_style_t d = nt_ui_image_style_defaults();
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFF, d.color_packed);
    TEST_ASSERT_TRUE(d.origin_x == 0.5F); /* NOLINT(cert-flp30-c) exact literal */
    TEST_ASSERT_TRUE(d.origin_y == 0.5F); /* NOLINT(cert-flp30-c) exact literal */
    TEST_ASSERT_EQUAL_UINT8(0, d.flags);
    TEST_ASSERT_EQUAL_UINT8(0, d.flip_bits);
}

/* Fixture white region 0 is registered under this name hash (ui_atlas.c region0). */
#define UI_ATLAS_WHITE_HASH 0x57484954454E4555ULL /* "WHITEENU" */

/* ---- Test 8: a ref by name resolves to the white index under a ready atlas ---- */
static void test_image_resolves_from_invalid_under_ready_atlas(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    const nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NULL, ref, &s_style_default, NULL); }
    nt_ui_end(s_fx.ctx);

    /* (a) an IMAGE command was emitted. */
    const Clay_RenderCommand *c = find_first_image_cmd(s_fx.ctx);
    TEST_ASSERT_NOT_NULL(c);
    /* (b) the payload resolved to the white region index. */
    const nt_ui_image_payload_t *p = (const nt_ui_image_payload_t *)c->renderData.image.imageData;
    TEST_ASSERT_EQUAL_UINT32(s_fx.atlas.white_region_idx, p->sprite.region);
}

/* ---- Test 9: an unresolved ref keeps the element's box and draws nothing ---- */
static void test_image_unresolved_keeps_box_draws_nothing(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    /* The atlas is ready, the name is not in it. */
    const nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, 0xDEADBEEFCAFEBABEULL);
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(20)}}};
    CLAY({.id = CLAY_ID("wrap")}) { nt_ui_image(s_fx.ctx, NULL, ref, &s_style_default, &decl); }
    nt_ui_end(s_fx.ctx);

    TEST_ASSERT_NULL(find_first_image_cmd(s_fx.ctx));
    TEST_ASSERT_EQUAL_UINT32(0U, s_fx.ctx->frozen_cmds.length);
    Clay_SetCurrentContext(s_fx.ctx->clay);
    const Clay_ElementData wrap = Clay_GetElementData(CLAY_ID("wrap"));
    TEST_ASSERT_TRUE(wrap.found);
    TEST_ASSERT_TRUE(wrap.boundingBox.width == 40.0F);  /* NOLINT(cert-flp30-c) exact literal */
    TEST_ASSERT_TRUE(wrap.boundingBox.height == 20.0F); /* NOLINT(cert-flp30-c) exact literal */
}

/* ---- Test 10: a tint of alpha 0 draws nothing at any opacity; the box stays ---- */
static void test_image_transparent_tint_draws_nothing(void) {
    const nt_ui_transform_t identity = nt_ui_transform_defaults();
    static const uint32_t tints[] = {0x00000000U, 0x00FFFFFFU};
    static const float opacities[] = {1.0F, 0.5F};
    const nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(20)}}};
    for (int i = 0; i < 4; ++i) {
        nt_ui_image_style_t style = s_style_default;
        style.color_packed = tints[i & 1];
        nt_pointer_t mouse = {0};
        nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
        CLAY({.id = CLAY_ID("wrap"), .userData = (void *)NT_UI_DATA_XFORM(0U, &identity, opacities[i >> 1])}) { nt_ui_image(s_fx.ctx, NULL, ref, &style, &decl); }
        nt_ui_end(s_fx.ctx);
        nt_ui_walk(s_fx.ctx);
        TEST_ASSERT_EQUAL_UINT32(0U, nt_ui_get_last_walk_draw_calls(s_fx.ctx));
        const nt_ui_bbox_t box = nt_ui_get_bbox(s_fx.ctx, CLAY_ID("wrap").id);
        TEST_ASSERT_TRUE(box.found && box.width == 40.0F && box.height == 20.0F); /* NOLINT(cert-flp30-c) exact literals */
    }
}

/* ---- Test 11: the parent opacity folds into the tint alpha ---- */
static void test_image_tint_folds_opacity(void) {
    const nt_ui_transform_t identity = nt_ui_transform_defaults();
    nt_ui_image_style_t style = s_style_default;
    style.color_packed = 0x80FF8040U;
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(40), CLAY_SIZING_FIXED(20)}}};
    CLAY({.userData = (void *)NT_UI_DATA_XFORM(0U, &identity, 0.5F)}) { nt_ui_image(s_fx.ctx, NULL, nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH), &style, &decl); }
    nt_ui_end(s_fx.ctx);
    nt_ui_walk(s_fx.ctx);
    static const uint8_t want[4] = {0x40, 0x80, 0xFF, 0x40};
    uint8_t got[4];
    nt_sprite_renderer_test_last_emit_color(0U, got);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, 4);
}

/* ---- Death tests (NT_ASSERT_FULL only) ---- */
#if NT_ASSERT_MODE == NT_ASSERT_FULL

/* ---- Test 8: NULL style asserts ---- */
static void test_image_null_style_asserts(void) {
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT(nt_ui_image(s_fx.ctx, NULL, ref, NULL, NULL)); }
    nt_ui_end(s_fx.ctx);
}

/* ---- Test 9: invalid atlas (id=0) asserts ---- */
static void test_image_invalid_atlas_asserts(void) {
    nt_resource_t bad = {.id = 0};
    nt_pointer_t mouse = {0};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    nt_atlas_region_ref_t ref = nt_atlas_ref(bad, MINIMAL_UI_ATLAS_WHITE_HASH);
    CLAY({.id = CLAY_ID("root")}) { NT_TEST_EXPECT_ASSERT(nt_ui_image(s_fx.ctx, NULL, ref, &s_style_default, NULL)); }
    nt_ui_end(s_fx.ctx);
}

#endif /* NT_ASSERT_MODE == NT_ASSERT_FULL */

/* ---- Test 10: slice9 and single-quad paths orient the source alike ---- */
/* Atlas V of the emitted vertex nearest the top of the screen (world is Y-up,
 * so that is the largest position[1]). */
static uint16_t top_edge_v(uint32_t vertex_count) {
    float best_y = -1.0F;
    uint16_t best_v = 0;
    for (uint32_t i = 0; i < vertex_count; ++i) {
        float pos[3];
        uint16_t uv[2];
        nt_sprite_renderer_test_last_emit_position(i, pos);
        nt_sprite_renderer_test_last_emit_texcoord(i, uv);
        if (pos[1] > best_y) {
            best_y = pos[1];
            best_v = uv[1];
        }
    }
    return best_v;
}

static uint16_t walk_image_top_edge_v(const nt_ui_image_style_t *style) {
    nt_pointer_t mouse = {0};
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_PACKED_HASH);
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(80), CLAY_SIZING_FIXED(60)}}};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root")}) { nt_ui_image(s_fx.ctx, NULL, ref, style, &decl); }
    nt_ui_end(s_fx.ctx);
    nt_ui_walk(s_fx.ctx);
    return top_edge_v(nt_sprite_test_last_emit().vertex_count);
}

static void test_image_slice9_orientation_matches_single_quad(void) {
    nt_ui_image_style_t plain = nt_ui_image_style_defaults();
    const uint16_t plain_top_v = walk_image_top_edge_v(&plain);

    /* Asymmetric T/B so a swapped border assignment cannot pass. */
    nt_ui_image_style_t sliced = nt_ui_image_style_defaults();
    sliced.flags |= NT_UI_IMAGE_SLICE9_OVERRIDE;
    sliced.slice9_lrtb[0] = 2;
    sliced.slice9_lrtb[1] = 2;
    sliced.slice9_lrtb[2] = 2;
    sliced.slice9_lrtb[3] = 4;
    const uint16_t sliced_top_v = walk_image_top_edge_v(&sliced);

    /* The packed region spans V 0x8000..0xC000; its top source row is 0x8000.
     * Both paths must put that row at the top of the rect. */
    TEST_ASSERT_EQUAL_UINT16(MINIMAL_UI_ATLAS_PACKED_V0_RAW, plain_top_v);
    TEST_ASSERT_EQUAL_UINT16(plain_top_v, sliced_top_v);

    /* Grid row 3 is the local top, which the walker's matrix lands at the top of
     * the bbox; row 2 is the T seam, 2 px down the screen and 2 of the 8 source
     * rows into the region's V span. */
    float top_pos[3];
    float seam_pos[3];
    uint16_t seam_uv[2];
    nt_sprite_renderer_test_last_emit_position(12U, top_pos);
    nt_sprite_renderer_test_last_emit_position(8U, seam_pos);
    nt_sprite_renderer_test_last_emit_texcoord(8U, seam_uv);
    TEST_ASSERT_EQUAL_INT32(2000, (int32_t)((top_pos[1] - seam_pos[1]) * 1000.0F));
    TEST_ASSERT_EQUAL_UINT16(MINIMAL_UI_ATLAS_PACKED_V0_RAW + ((MINIMAL_UI_ATLAS_PACKED_V1_RAW - MINIMAL_UI_ATLAS_PACKED_V0_RAW) / 4U), seam_uv[1]);

    /* Both paths mirror by negating local positions; the top-edge V must still agree. */
    plain.flip_bits = NT_SPRITE_FLAG_FLIP_Y;
    sliced.flip_bits = NT_SPRITE_FLAG_FLIP_Y;
    const uint16_t plain_flipped_v = walk_image_top_edge_v(&plain);
    const uint16_t sliced_flipped_v = walk_image_top_edge_v(&sliced);
    TEST_ASSERT_EQUAL_UINT16(MINIMAL_UI_ATLAS_PACKED_V1_RAW, plain_flipped_v);
    TEST_ASSERT_EQUAL_UINT16(plain_flipped_v, sliced_flipped_v);
}

/* ---- Test 11: a zero-border override disables slice9 (nt_ui_fill's CROP reveal) ---- */
static void test_image_zero_border_override_emits_plain_quad(void) {
    nt_ui_image_style_t st = nt_ui_image_style_defaults();
    st.flags |= NT_UI_IMAGE_SLICE9_OVERRIDE;
    (void)walk_image_top_edge_v(&st);
    TEST_ASSERT_EQUAL_UINT32(4U, nt_sprite_test_last_emit().vertex_count);
}

/* At opacity 0 a black tint folds to {0,0,0,0}, the "untinted" sentinel: it must draw nothing, not white. */
static void test_image_black_tint_faded_out_draws_no_opaque_white(void) {
    nt_ui_image_style_t st = nt_ui_image_style_defaults();
    st.color_packed = 0xFF000000U;
    const nt_ui_transform_t t = nt_ui_transform_defaults();
    nt_pointer_t mouse = {0};
    nt_atlas_region_ref_t ref = nt_atlas_ref(s_fx.atlas.handle, MINIMAL_UI_ATLAS_WHITE_HASH);
    const Clay_ElementDeclaration decl = {.layout = {.sizing = {CLAY_SIZING_FIXED(80), CLAY_SIZING_FIXED(60)}}};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
    CLAY({.id = CLAY_ID("root"), .userData = NT_UI_CLAY_DATA_XFORM(0U, &t, 0.0F)}) { nt_ui_image(s_fx.ctx, NULL, ref, &st, &decl); }
    nt_ui_end(s_fx.ctx);
    const uint32_t vertex_used = g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used;
    nt_ui_walk(s_fx.ctx);
    TEST_ASSERT_EQUAL_UINT32(1U, nt_ui_get_last_walk_image_command_count(s_fx.ctx));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(vertex_used, g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used, "an invisible image emits no vertices");
}

/* ---- Test 12: the slice9 grid lands exactly on the bbox, and the origin moves it ---- */
static void test_image_slice9_grid_covers_the_bbox(void) {
    nt_ui_image_style_t sliced = nt_ui_image_style_defaults();
    sliced.flags |= NT_UI_IMAGE_SLICE9_OVERRIDE;
    sliced.slice9_lrtb[0] = 2;
    sliced.slice9_lrtb[1] = 2;
    sliced.slice9_lrtb[2] = 2;
    sliced.slice9_lrtb[3] = 2;
    (void)walk_image_top_edge_v(&sliced);

    /* The bbox is 80x60 at layout (0,0); world is Y-up over a 600 px viewport,
     * so grid row 0 (local bottom) sits at world y = 600 - 60. */
    float v0[3];
    float v15[3];
    nt_sprite_renderer_test_last_emit_position(0U, v0);
    nt_sprite_renderer_test_last_emit_position(15U, v15);
    TEST_ASSERT_EQUAL_INT32(0, (int32_t)v0[0]);
    TEST_ASSERT_EQUAL_INT32(540, (int32_t)v0[1]);
    TEST_ASSERT_EQUAL_INT32(80, (int32_t)v15[0]);
    TEST_ASSERT_EQUAL_INT32(600, (int32_t)v15[1]);

    /* An explicit origin moves the grid off the bbox the same way it moves a
     * plain quad: pivot {0,0} anchors the grid's own corner at the bbox center. */
    sliced.flags |= NT_UI_IMAGE_ORIGIN_OVERRIDE;
    sliced.origin_x = 0.0F;
    sliced.origin_y = 0.0F;
    (void)walk_image_top_edge_v(&sliced);
    nt_sprite_renderer_test_last_emit_position(0U, v0);
    TEST_ASSERT_EQUAL_INT32(40, (int32_t)v0[0]);
    TEST_ASSERT_EQUAL_INT32(570, (int32_t)v0[1]);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_image_basic);
    RUN_TEST(test_image_slice9_override);
    RUN_TEST(test_image_tint_color);
    RUN_TEST(test_image_element_data_passthrough);
    RUN_TEST(test_image_flip_bits);
    RUN_TEST(test_image_flags_origin);
    RUN_TEST(test_image_style_defaults);
    RUN_TEST(test_image_resolves_from_invalid_under_ready_atlas);
    RUN_TEST(test_image_unresolved_keeps_box_draws_nothing);
    RUN_TEST(test_image_transparent_tint_draws_nothing);
    RUN_TEST(test_image_tint_folds_opacity);
    RUN_TEST(test_image_slice9_orientation_matches_single_quad);
    RUN_TEST(test_image_zero_border_override_emits_plain_quad);
    RUN_TEST(test_image_black_tint_faded_out_draws_no_opaque_white);
    RUN_TEST(test_image_slice9_grid_covers_the_bbox);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_image_null_style_asserts);
    RUN_TEST(test_image_invalid_atlas_asserts);
#endif
    return UNITY_END();
}
