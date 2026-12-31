#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "clay.h"
#include "font/nt_font.h"
#include "graphics/nt_gfx.h"
#include "renderers/nt_sprite_renderer.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/ui_fx_desc.h"
#include "test_helpers/ui_walker_fixture.h"
#include "ui/nt_ui.h"
#include "unity.h"

/* Painter order of the walker: sprites and text record their draws in command order, and
 * clip changes land between the draws they separate. */

alignas(NT_UI_ARENA_ALIGN) static uint8_t s_arena[NT_UI_TEST_ARENA_SIZE];
static ui_walker_fixture_t s_fx;

#define MAX_TEST_CMDS 8
static Clay_RenderCommand s_test_cmds[MAX_TEST_CMDS];

void setUp(void) {
    nt_test_assert_install();
    memset(s_test_cmds, 0, sizeof s_test_cmds);
    ui_walker_fixture_init(&s_fx, s_arena, sizeof s_arena, UI_WALKER_FX_BIND_ALL);
}

void tearDown(void) { ui_walker_fixture_shutdown(&s_fx); }

static void inject_frozen_cmds(int32_t count) { ui_walker_fixture_inject_cmds(&s_fx, s_test_cmds, count, MAX_TEST_CMDS); }

static void make_rect(int idx, float x) {
    Clay_RenderCommand *c = &s_test_cmds[idx];
    c->commandType = CLAY_RENDER_COMMAND_TYPE_RECTANGLE;
    c->boundingBox = (Clay_BoundingBox){.x = x, .y = 0, .width = 10, .height = 10};
    c->renderData.rectangle.backgroundColor = (Clay_Color){.r = 255, .g = 255, .b = 255, .a = 255};
}

static const char s_text[] = "X";

static void make_text(int idx, float x) {
    Clay_RenderCommand *c = &s_test_cmds[idx];
    c->commandType = CLAY_RENDER_COMMAND_TYPE_TEXT;
    c->boundingBox = (Clay_BoundingBox){.x = x, .y = 0, .width = 10, .height = 10};
    c->renderData.text.stringContents = (Clay_StringSlice){.length = 1, .chars = s_text, .baseChars = s_text};
    c->renderData.text.textColor = (Clay_Color){.r = 255, .g = 255, .b = 255, .a = 255};
    c->renderData.text.fontId = 0;
    c->renderData.text.fontSize = 14;
}

/* The fixture's stub font draws nothing; TEXT needs a font with glyphs. */
static void bind_real_font(void) { nt_ui_set_font(s_fx.ctx, 0U, ui_walker_fixture_make_real_font(&s_fx)); }

static uint32_t material_pipeline_id(nt_material_t mat) { return nt_material_get_info(mat)->pipeline.id; }

static void walk(void) { nt_ui_walk(s_fx.ctx); }

/* A real frame: each command's clip comes from the element it draws. */
static void begin_frame(void) {
    nt_pointer_t mouse = {.x = -100.0F, .y = -100.0F};
    nt_ui_begin(s_fx.ctx, UI_FX_DESC(800.0F, 600.0F, .pointers = &mouse, .pointer_count = 1));
}

#define RECT()                                                                                                                                                                                         \
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(10), CLAY_SIZING_FIXED(10)}}, .backgroundColor = {255, 255, 255, 255}}) {}
/* A clip that is not the whole rect, so entering it changes the scissor. */
#define CLIP() CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(400), CLAY_SIZING_FIXED(300)}}, .clip = {.horizontal = true, .vertical = true}})

/* SPRITE -> TEXT -> SPRITE: the text draw sits between the two sprite draws, so the sprites do not
 * merge across it and the second sprite's indices follow the first's. */
static void test_sprite_text_sprite_records_in_command_order(void) {
    bind_real_font();
    make_rect(0, 0);
    make_text(1, 20);
    make_rect(2, 40);
    inject_frozen_cmds(3);

    nt_gfx_fake_draw_trace_reset(true);
    walk();
    ui_walker_fixture_end_frame(&s_fx);

    TEST_ASSERT_EQUAL_UINT32(3U, nt_gfx_fake_draw_trace_count());
    const nt_gfx_fake_draw_t first = nt_gfx_fake_draw_trace_at(0);
    const nt_gfx_fake_draw_t text = nt_gfx_fake_draw_trace_at(1);
    const nt_gfx_fake_draw_t second = nt_gfx_fake_draw_trace_at(2);
    const uint32_t sprite_pipeline = material_pipeline_id(s_fx.sprite_material);
    TEST_ASSERT_EQUAL_UINT32(sprite_pipeline, first.pipeline.id);
    TEST_ASSERT_EQUAL_UINT32(material_pipeline_id(s_fx.text_material), text.pipeline.id);
    TEST_ASSERT_EQUAL_UINT32(sprite_pipeline, second.pipeline.id);
    TEST_ASSERT_EQUAL_UINT32(6U, first.num_indices);
    TEST_ASSERT_EQUAL_UINT32(6U, second.num_indices);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(first.first_index + first.num_indices, second.first_index);
}

/* Probes run at CUSTOM commands around SCISSOR_START; the callback records nothing. */
static uint32_t s_probe_draws[2];
static uint32_t s_probe_scissors[2];
static uint32_t s_probe_count;

static void probe_cb(const nt_ui_custom_frame_t *frame, void *user) {
    (void)frame;
    (void)user;
    TEST_ASSERT_TRUE(s_probe_count < 2U);
    s_probe_draws[s_probe_count] = nt_gfx_draw_calls(&g_nt_gfx.counters);
    s_probe_scissors[s_probe_count] = g_nt_gfx.counters.accepted[NT_GFX_OP_SCISSOR];
    ++s_probe_count;
}

/* A rect, then a clip holding a rect, with one material and one page: only the clip change splits the rects, and
 * the clip is recorded after the first draw and before the second. */
static void test_scissor_change_splits_sprite_draws(void) {
    static nt_ui_custom_data_t probe = {.type = NT_UI_CUSTOM_TYPE_GAME, .data = NULL};
    s_probe_count = 0;
    nt_ui_set_custom_handler(s_fx.ctx, probe_cb, NULL);

    begin_frame();
    RECT()
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(1)}}, .custom = {.customData = &probe}}) {}
    CLIP(){CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(1)}}, .custom = {.customData = &probe}}){} RECT()} nt_ui_end(s_fx.ctx);

    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    walk();

    TEST_ASSERT_EQUAL_UINT32(2U, s_probe_count);
    TEST_ASSERT_EQUAL_UINT32(draws_before + 1U, s_probe_draws[0]);
    TEST_ASSERT_EQUAL_UINT32(draws_before + 1U, s_probe_draws[1]);
    TEST_ASSERT_EQUAL_UINT32(s_probe_scissors[0] + 1U, s_probe_scissors[1]);
    TEST_ASSERT_EQUAL_UINT32(draws_before + 2U, nt_gfx_draw_calls(&g_nt_gfx.counters));
}

/* Text on both sides of a clip change: each keeps its own clip, so the two runs do not merge. */
static void test_scissor_change_splits_text_draws(void) {
    bind_real_font();
    begin_frame();
    CLAY_TEXT(CLAY_STRING("X"), CLAY_TEXT_CONFIG({.fontId = 0, .fontSize = 14, .textColor = {255, 255, 255, 255}}));
    CLIP() { CLAY_TEXT(CLAY_STRING("X"), CLAY_TEXT_CONFIG({.fontId = 0, .fontSize = 14, .textColor = {255, 255, 255, 255}})); }
    nt_ui_end(s_fx.ctx);

    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    walk();

    TEST_ASSERT_EQUAL_UINT32(draws_before + 2U, nt_gfx_draw_calls(&g_nt_gfx.counters));
}

/* The same two texts without a clip change merge into one draw: the split above is the scissor's. */
static void test_compatible_texts_merge(void) {
    bind_real_font();
    make_text(0, 0);
    make_text(1, 20);
    inject_frozen_cmds(2);

    nt_gfx_fake_draw_trace_reset(true);
    walk();
    ui_walker_fixture_end_frame(&s_fx);

    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(2U, ui_walker_fx_quads(nt_gfx_fake_draw_trace_at(0)));
}

/* The same two rects without a clip change merge into one draw: the split above is the scissor's. */
static void test_compatible_sprites_merge(void) {
    make_rect(0, 0);
    make_rect(1, 20);
    inject_frozen_cmds(2);

    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    walk();

    TEST_ASSERT_EQUAL_UINT32(draws_before + 1U, nt_gfx_draw_calls(&g_nt_gfx.counters));
}

/* One material walked in two passes of one frame: a pass resets the bound state, so the second
 * pass binds the pipeline again and draws with it. The one-pass frame first pins that the first
 * walk of a frame binds exactly once, so the two-pass count leaves exactly one bind to the second. */
static void test_one_material_two_passes_rebinds(void) {
    make_rect(0, 0);
    inject_frozen_cmds(1);

    const uint32_t one_pass_before = nt_gfx_fake_bind_pipeline_count();
    walk();
    ui_walker_fixture_end_frame(&s_fx);
    TEST_ASSERT_EQUAL_UINT32(one_pass_before + 1U, nt_gfx_fake_bind_pipeline_count());

    ui_walker_fixture_next_frame(&s_fx);
    nt_gfx_fake_draw_trace_reset(true);
    const uint32_t two_pass_before = nt_gfx_fake_bind_pipeline_count();
    walk();
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    walk();
    ui_walker_fixture_end_frame(&s_fx);

    TEST_ASSERT_EQUAL_UINT32(two_pass_before + 2U, nt_gfx_fake_bind_pipeline_count());
    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_draw_trace_count());
    const nt_gfx_fake_draw_t first = nt_gfx_fake_draw_trace_at(0);
    const nt_gfx_fake_draw_t second = nt_gfx_fake_draw_trace_at(1);
    TEST_ASSERT_EQUAL_UINT32(first.pipeline.id, second.pipeline.id);
    TEST_ASSERT_EQUAL_UINT32(material_pipeline_id(s_fx.sprite_material), second.pipeline.id);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_sprite_text_sprite_records_in_command_order);
    RUN_TEST(test_scissor_change_splits_sprite_draws);
    RUN_TEST(test_scissor_change_splits_text_draws);
    RUN_TEST(test_compatible_texts_merge);
    RUN_TEST(test_compatible_sprites_merge);
    RUN_TEST(test_one_material_two_passes_rebinds);
    return UNITY_END();
}
