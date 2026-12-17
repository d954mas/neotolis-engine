#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_gfx_test_notes.h"
/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* clang-format off */
#include "core/nt_assert.h"
#include "font/nt_font.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_frame.h"
#include "graphics/nt_gfx_internal.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "material/nt_material.h"
#include "material/nt_program_ref.h"
#include "nt_font_format.h"
#include "nt_half.h"
#include "nt_pack_format.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_test_font_blob.h"
#include "time/nt_time.h"
#include "color/nt_color.h"
#include "unity.h"
/* clang-format on */

/* ---- Shared test state ---- */

static uint8_t *s_blob;
static uint32_t s_blob_size;
static nt_font_t s_font;
static uint32_t s_error_count;

static void capture_errors(nt_log_level_t level, const char *domain, const char *msg, void *user) {
    (void)domain;
    (void)msg;
    (void)user;
    if (level == NT_LOG_LEVEL_ERROR) {
        s_error_count++;
    }
}

/* ---- Default identity matrix ---- */

static const float s_identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
static const uint32_t s_white = 0xFFFFFFFFU;
/* nt_text_vertex_t */
#define TEXT_VERTEX_BYTES 40U
#define TEXT_AXES 12U
#define TEXT_GLYPH_DATA 24U
#define TEXT_COLOR 36U

/* The style most draws use: the setUp font, 32 px, white, nothing else set. */
static nt_text_style_t plain(void) { return (nt_text_style_t){.font = s_font, .size = 32.0F, .color = s_white}; }

/* The frame's selection; next_frame selects it again. */
static nt_material_t s_mat;

static nt_material_t create_test_material_with_blend(nt_blend_state_t blend) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_material_t material = nt_material_create(&(nt_material_create_desc_t){
        .program = nt_gfx_make_program(vs, fs, NULL),
        .blend = blend,
        .cull_mode = NT_CULL_NONE,
        .label = "text_test_material",
    });
    return material;
}

static void select_material(nt_material_t material) {
    s_mat = material;
    nt_text_renderer_set_material(material);
}

/* Each test runs in a fresh frame where only text allocates, so the frame's vertices are the text's. */
static uint32_t text_vertex_count(void) { return g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].used / TEXT_VERTEX_BYTES; }
static uint32_t text_quad_count(void) { return text_vertex_count() / 4U; }
static const uint8_t *text_vertices(void) { return g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].staging; }

/* Opens the next frame with the same selection: frame storage starts empty. */
static void open_frame(void) {
    nt_gfx_begin_frame(0, 0);
    nt_text_renderer_set_material(s_mat);
    nt_test_frame_begin_pass();
}

static void next_frame(void) {
    nt_test_frame_close();
    open_frame();
}

/* Draws "AB" and ends the frame, so the fake has executed it; the next frame keeps the selection. */
static void draw_and_execute(void) {
    const nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "AB");
    next_frame();
}

/* ---- nt_program_ref: the async link gate ---- */

static nt_resource_t publish_stage(const char *name, uint32_t shader_id) {
    nt_hash32_t pid = nt_hash32_str(name);
    nt_hash64_t rid = nt_hash64_str(name);
    nt_resource_create_pack(pid, 0);
    nt_resource_register(pid, rid, NT_ASSET_SHADER_CODE, shader_id);
    return nt_resource_request(rid, NT_ASSET_SHADER_CODE);
}

static void republish_stage(const char *name, uint32_t shader_id) { nt_resource_register(nt_hash32_str(name), nt_hash64_str(name), NT_ASSET_SHADER_CODE, shader_id); }

static nt_shader_t make_stage(nt_shader_type_t type) { return nt_gfx_make_shader(&(nt_shader_desc_t){.type = type, .source = (type == NT_SHADER_FRAGMENT) ? "f" : "void main(){}"}); }

/* A ref links once: update starts the link and keeps the program, ready or not, until the owner
 * drops it; after a context loss the owner drops it and the ref links again once the stages are back. */
void test_program_ref_links_once_and_relinks_after_drop(void) {
    nt_gfx_end_pass();
    nt_program_ref_t ref = {0};
    ref.vs = publish_stage("ref_vs", make_stage(NT_SHADER_VERTEX).id);
    ref.fs = publish_stage("ref_fs", make_stage(NT_SHADER_FRAGMENT).id);
    ref.label = "ref/test";
    nt_resource_step();

    TEST_ASSERT_TRUE(nt_program_ref_update(&ref));
    TEST_ASSERT_EQUAL_STRING("ref/test", nt_gfx_fake_last_program_label());
    const nt_program_t first = ref.program;
    TEST_ASSERT_FALSE(nt_gfx_program_ready(first)); /* the link finishes at a begin_frame */
    TEST_ASSERT_FALSE(nt_program_ref_update(&ref));
    nt_test_gfx_link_wait(first, 0, 0);
    TEST_ASSERT_FALSE(nt_program_ref_update(&ref));

    /* Context dies: handles stay valid, GPU objects do not; the ref keeps its program. */
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(false);
    TEST_ASSERT_FALSE(nt_gfx_program_ready(first));
    TEST_ASSERT_FALSE(nt_program_ref_update(&ref));
    TEST_ASSERT_EQUAL_UINT32(first.id, ref.program.id);

    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    nt_program_ref_drop(&ref);
    TEST_ASSERT_FALSE(nt_gfx_program_valid(first));

    /* The stages died too: no link until the resource step brings them back. */
    TEST_ASSERT_FALSE(nt_program_ref_update(&ref));
    TEST_ASSERT_EQUAL_UINT32(0, ref.program.id);
    republish_stage("ref_vs", make_stage(NT_SHADER_VERTEX).id);
    republish_stage("ref_fs", make_stage(NT_SHADER_FRAGMENT).id);
    nt_resource_step();

    TEST_ASSERT_TRUE(nt_program_ref_update(&ref));
    TEST_ASSERT_NOT_EQUAL_UINT32(first.id, ref.program.id);
    nt_test_gfx_link_wait(ref.program, 0, 0);

    nt_program_ref_drop(&ref);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
}

/* ---- Unity setUp / tearDown ---- */

static void test_assert_handler(const char *expr, const char *file, int line) {
    (void)fprintf(stderr, "ASSERT FAILED: %s at %s:%d\n", expr, file, line);
    (void)fflush(stderr);
}

void setUp(void) {
    nt_assert_handler = test_assert_handler;
    nt_gfx_fake_reset();
    nt_gfx_init(&NT_GFX_TEST_DESC(.capture_capacity = 4096U, .capture_string_capacity = 16384U, .max_shaders = 16, .max_programs = 8, .max_pipelines = 8, .max_buffers = 16, .max_textures = 32,
                                  .max_meshes = 8, .max_vertex_inputs = 16, .max_render_targets = 16));
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_samplers((const char *const[]){"u_curve_texture"}, 1);
    nt_resource_init(&(nt_resource_desc_t){0});

    nt_material_init(&(nt_material_desc_t){.max_materials = 8});
    nt_font_init(&(nt_font_desc_t){.max_fonts = 4});

    /* Build font and create handle */
    s_blob = nt_test_font_blob('A', 'C', &s_blob_size);
    nt_font_create_desc_t desc = {
        .max_glyphs = 16,
    };
    s_font = nt_font_create(&desc);

    nt_font_fill(s_font, s_blob, s_blob_size);

    nt_font_step();

    const nt_material_t material = create_test_material_with_blend(nt_blend_alpha());
    nt_test_gfx_link_wait(nt_material_get_info(material)->program, 0, 0);
    select_material(material);
    nt_test_frame_begin_pass();
}

void tearDown(void) {
    nt_log_remove_sink(capture_errors, NULL);
    nt_test_frame_teardown();
    nt_text_renderer_shutdown();
    nt_font_destroy(s_font);
    free(s_blob);
    s_blob = NULL;
    nt_font_shutdown();
    nt_material_shutdown();
    nt_resource_shutdown();

    nt_hash_shutdown();
    nt_gfx_shutdown();
}

/* ---- UTF-8 decode ASCII ---- */

void test_utf8_decode_ascii(void) {
    const nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "ABC");
    TEST_ASSERT_EQUAL_UINT32(3, text_quad_count());
}

void test_text_renderer_forwards_material_blend_state(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    blend.constant_color[2] = 0.75F;
    blend.src_rgb = NT_BLEND_CONSTANT_COLOR;
    blend.dst_rgb = NT_BLEND_ONE_MINUS_DST_COLOR;
    blend.src_alpha = NT_BLEND_SRC_ALPHA_SATURATE;
    blend.dst_alpha = NT_BLEND_ONE_MINUS_DST_ALPHA;
    blend.op_rgb = NT_BLEND_OP_SUBTRACT;
    blend.op_alpha = NT_BLEND_OP_MAX;
    nt_material_t material = create_test_material_with_blend(blend);

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(material);
    draw_and_execute();

    nt_blend_state_t actual = nt_gfx_fake_last_pipeline_blend();
    TEST_ASSERT_EQUAL_MEMORY(&blend, &actual, sizeof(blend));
}

/* The font texture lands on the unit its program assigned. */
void test_text_renderer_font_texture_lands_on_its_program_unit(void) {
    nt_material_t material = create_test_material_with_blend(nt_blend_alpha());
    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(material);
    draw_and_execute();

    const nt_program_t prog = nt_material_get_info(material)->program;
    const int curve_unit = nt_gfx_test_program_sampler_unit(prog, nt_hash32_str("u_curve_texture"));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(nt_font_get_curve_texture(s_font)), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)curve_unit, nt_gfx_fake_bound_texture_slot_at(0));
}

void test_text_renderer_rejects_unrelated_second_sampler(void) {
    nt_gfx_fake_set_samplers((const char *const[]){"u_curve_texture", "u_extra"}, 2);
    nt_material_t material = create_test_material_with_blend(nt_blend_alpha());
    nt_test_frame_finish_links();
    select_material(material);
    nt_test_assert_last_expr[0] = 0;
    NT_TEST_EXPECT_ASSERT(draw_and_execute());
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "active sampler coverage is incomplete"));
}

/* ---- UTF-8 decode Cyrillic ---- */

void test_utf8_decode_cyrillic(void) {
    const nt_text_style_t style = plain();
    /* "При" in Russian = 3 codepoints, 6 bytes */
    /* These are non-ASCII, so they won't be in our test font -> tofu glyphs */
    nt_text_renderer_draw(&style, s_identity, "\xd0\x9f\xd1\x80\xd0\xb8");
    /* Tofu glyphs still produce quads (has visible bbox) */
    TEST_ASSERT_EQUAL_UINT32(3, text_quad_count());
}

/* ---- UTF-8 decode CJK ---- */

void test_utf8_decode_cjk(void) {
    const nt_text_style_t style = plain();
    /* "你好" = 2 codepoints, 6 bytes */
    nt_text_renderer_draw(&style, s_identity, "\xe4\xbd\xa0\xe5\xa5\xbd");
    TEST_ASSERT_EQUAL_UINT32(2, text_quad_count());
}

/* ---- Measure returns nonzero ---- */

void test_measure_returns_nonzero(void) {
    /* "ABC" -> all in test font with advance=500, units_per_em=1000 */
    nt_text_size_t sz = nt_font_measure(s_font, "ABC", 32.0F, 0.0F);
    TEST_ASSERT_TRUE(sz.width > 0.0F);
    TEST_ASSERT_TRUE(sz.height > 0.0F);
}

/* ---- Measure empty string ---- */

void test_measure_empty_string(void) {
    nt_text_size_t sz = nt_font_measure(s_font, "", 32.0F, 0.0F);
    TEST_ASSERT_TRUE(sz.width == 0.0F);
    TEST_ASSERT_TRUE(sz.height == 0.0F);
}

/* ---- Measure NULL string ---- */

void test_measure_null_string(void) {
    nt_text_size_t sz = nt_font_measure(s_font, NULL, 32.0F, 0.0F);
    TEST_ASSERT_TRUE(sz.width == 0.0F);
    TEST_ASSERT_TRUE(sz.height == 0.0F);
}

/* The vertex carries the draw's packed color. */
void test_vertex_color_bytes(void) {
    nt_text_style_t style = plain();
    style.color = NT_RGBA8(10, 20, 30, 40);
    nt_text_renderer_draw(&style, s_identity, "AB");
    TEST_ASSERT_EQUAL_UINT32(2, text_quad_count());
    uint32_t color = 0;
    memcpy(&color, text_vertices() + TEXT_COLOR, sizeof color);
    TEST_ASSERT_EQUAL_HEX32(NT_RGBA8(10, 20, 30, 40), color);
}

/* The glyph's band row and band count are two uint16. */
void test_vertex_glyph_data_is_band_row_and_count(void) {
    nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "AB");
    TEST_ASSERT_EQUAL_UINT32(2, text_quad_count());
    const nt_glyph_cache_entry_t *b = nt_font_lookup_glyph(s_font, 'B');
    TEST_ASSERT_NOT_NULL(b);
    uint16_t glyph_data[2] = {0};
    memcpy(glyph_data, text_vertices() + ((size_t)4U * TEXT_VERTEX_BYTES) + TEXT_GLYPH_DATA, sizeof glyph_data); /* quad 1 = 'B' */
    TEST_ASSERT_EQUAL_UINT16(b->band_row, glyph_data[0]);
    TEST_ASSERT_EQUAL_UINT16(b->band_count, glyph_data[1]);
    TEST_ASSERT_NOT_EQUAL(b->band_row, b->band_count);
}

/* Glyph data and bounds are unnormalized 16-bit integers, the axes are halves in two 4-byte aligned
 * attributes, the color is normalized RGBA8. */
void test_vertex_input_layout(void) {
    const nt_vertex_layout_t layout = nt_gfx_fake_last_vertex_input_layout();
    static const nt_vertex_attr_t expected[] = {
        {.location = 0, .type = NT_VERTEX_FLOAT, .count = 3, .offset = 0},
        {.location = 1, .type = NT_VERTEX_HALF, .count = 4, .offset = TEXT_AXES},
        {.location = 5, .type = NT_VERTEX_HALF, .count = 2, .offset = TEXT_AXES + 8U},
        {.location = 2, .type = NT_VERTEX_UINT16, .count = 2, .offset = TEXT_GLYPH_DATA},
        {.location = 3, .type = NT_VERTEX_INT16, .count = 4, .offset = TEXT_GLYPH_DATA + 4U},
        {.location = 4, .type = NT_VERTEX_UINT8, .count = 4, .normalized = true, .offset = TEXT_COLOR},
    };
    TEST_ASSERT_EQUAL_UINT16(TEXT_VERTEX_BYTES, layout.stride);
    TEST_ASSERT_EQUAL_UINT8(sizeof expected / sizeof expected[0], layout.attr_count);
    for (uint8_t i = 0; i < layout.attr_count; i++) {
        TEST_ASSERT_EQUAL_UINT8(expected[i].location, layout.attrs[i].location);
        TEST_ASSERT_EQUAL_INT(expected[i].type, layout.attrs[i].type);
        TEST_ASSERT_EQUAL_UINT8(expected[i].count, layout.attrs[i].count);
        TEST_ASSERT_EQUAL_INT(expected[i].normalized, layout.attrs[i].normalized);
        TEST_ASSERT_EQUAL_UINT16(expected[i].offset, layout.attrs[i].offset);
    }
}

static void read_axes(uint32_t quad, float out[6]) {
    uint16_t axes[6];
    memcpy(axes, text_vertices() + ((size_t)quad * 4U * TEXT_VERTEX_BYTES) + TEXT_AXES, sizeof axes);
    for (int i = 0; i < 6; i++) {
        out[i] = nt_f16_to_f32(axes[i]);
    }
}

/* Corners are the glyph's own box, and the axes are 1024 font units through the same transform:
 * non-uniform scale, a turn into z and the oblique lean all reach both. */
void test_corners_and_axes_follow_the_model(void) {
    /* x -> 2 along z, y -> -3 along y, moved by (5, 6, 7). */
    const float model[16] = {0, 0, 2, 0, 0, -3, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1};
    nt_text_style_t style = plain();
    style.size = 10.0F; /* 0.01 per font unit; 'A' spans (0,-200)..(400,800) */
    style.oblique = 0.5F;
    nt_text_renderer_draw(&style, model, "A");
    TEST_ASSERT_EQUAL_UINT32(1U, text_quad_count());

    static const float local[4][2] = {{0.0F, -2.0F}, {4.0F, -2.0F}, {4.0F, 8.0F}, {0.0F, 8.0F}}; /* BL BR TR TL */
    for (uint32_t corner = 0; corner < 4U; corner++) {
        float pos[3];
        memcpy(pos, text_vertices() + ((size_t)corner * TEXT_VERTEX_BYTES), sizeof pos);
        const float leaned_x = local[corner][0] + (0.5F * local[corner][1]);
        TEST_ASSERT_TRUE(fabsf(pos[0] - 5.0F) < 1e-4F);
        TEST_ASSERT_TRUE(fabsf(pos[1] - (6.0F - (3.0F * local[corner][1]))) < 1e-4F);
        TEST_ASSERT_TRUE(fabsf(pos[2] - (7.0F + (2.0F * leaned_x))) < 1e-4F);
    }

    static const float expected[6] = {0.0F, 0.0F, 20.48F, 0.0F, -30.72F, 10.24F};
    float axes[6];
    read_axes(0U, axes);
    for (int i = 0; i < 6; i++) {
        TEST_ASSERT_TRUE(fabsf(axes[i] - expected[i]) < 0.02F);
    }
}

/* The shader reads the corner from gl_VertexID & 3, so a run after other vertices starts on a whole quad. */
void test_run_starts_at_a_multiple_of_four_vertices(void) {
    uint32_t other = 0;
    (void)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, 20U, 4U, &other);
    nt_gfx_fake_draw_trace_reset(true);
    const nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "AB");
    uint32_t first = 0;
    memcpy(&first, g_nt_gfx_frame_storage[NT_GFX_FRAME_INDEX].staging, sizeof first);
    TEST_ASSERT_EQUAL_UINT32(4U, first);
}

/* FP16 axes would turn infinite and the text would vanish: such a scale is a caller bug. The bound is
 * 65504 / 1024 units_per_em world units per em: 63968.75 for the 1000-unit test font. */
void test_glyph_beyond_the_axis_range_asserts(void) {
    nt_text_style_t style = plain();
    style.size = 63960.0F;
    nt_text_renderer_draw(&style, s_identity, "A");
    style.size = 63970.0F;
    NT_TEST_EXPECT_ASSERT(nt_text_renderer_draw(&style, s_identity, "A"));
}

/* The font's curve texture is a draw texture, so a text material may declare textures of its
 * own; a name the program does not sample is ignored before its resource is resolved. */
void test_text_material_may_declare_its_own_textures(void) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_material_t textured = nt_material_create(&(nt_material_create_desc_t){
        .label = "test_material",
        .program = nt_gfx_make_program(vs, fs, NULL),
        .cull_mode = NT_CULL_NONE,
        .textures[0] = {.name = "u_extra", .resource = NT_RESOURCE_INVALID},
        .texture_count = 1,
    });

    nt_test_frame_finish_links();
    select_material(textured);
    const nt_text_style_t style = plain();
    nt_gfx_fake_reset();
    nt_text_renderer_draw(&style, s_identity, "A");
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_count()); /* the curve texture */
}

/* A zero frame storage budget would make every text draw silently vanish. */
void test_zero_frame_capacity_asserts_at_set_material(void) {
    nt_material_t material = create_test_material_with_blend(nt_blend_opaque());
    const uint32_t kinds[] = {NT_GFX_FRAME_VERTEX, NT_GFX_FRAME_INDEX};
    nt_test_frame_finish_links();
    for (uint32_t i = 0; i < 2U; i++) {
        const uint32_t capacity = g_nt_gfx_frame_storage[kinds[i]].capacity;
        g_nt_gfx_frame_storage[kinds[i]].capacity = 0;
        nt_test_assert_last_expr[0] = 0;
        NT_TEST_EXPECT_ASSERT(nt_text_renderer_set_material(material));
        g_nt_gfx_frame_storage[kinds[i]].capacity = capacity;
        TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "frame_capacity"));
    }
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
/* A selection belongs to its frame: the next frame's draws need a new set_material. */
void test_draw_after_previous_frame_selection_asserts(void) {
    const nt_text_style_t style = plain();
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    NT_TEST_EXPECT_ASSERT(nt_text_renderer_draw(&style, s_identity, "AB"));
}
#endif

/* ---- Measure width increases with more chars ---- */

void test_measure_width_increases(void) {
    nt_text_size_t sz_a = nt_font_measure(s_font, "A", 32.0F, 0.0F);
    nt_text_size_t sz_ab = nt_font_measure(s_font, "AB", 32.0F, 0.0F);
    TEST_ASSERT_TRUE(sz_ab.width > sz_a.width);
}

/* ---- Newlines reset x and advance y ---- */

void test_draw_newline_advances_to_next_line(void) {
    const nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "A\nB");
    TEST_ASSERT_EQUAL_UINT32(2, text_quad_count());

    const uint8_t *verts = text_vertices();
    float first_x = 0.0F;
    float first_y = 0.0F;
    float second_x = 0.0F;
    float second_y = 0.0F;
    memcpy(&first_x, verts + 0, sizeof(float));
    memcpy(&first_y, verts + 4, sizeof(float));
    memcpy(&second_x, verts + ((size_t)4U * TEXT_VERTEX_BYTES), sizeof(float));
    memcpy(&second_y, verts + ((size_t)4U * TEXT_VERTEX_BYTES) + 4U, sizeof(float));

    TEST_ASSERT_TRUE(first_x == second_x);
    TEST_ASSERT_TRUE(second_y < first_y);
}

/* Line breaks emit no quad, so the call records nothing: no binds, no draw. */
void test_a_call_without_quads_records_nothing(void) {
    const nt_text_style_t style = plain();
    const uint32_t used = g_nt_gfx_frame_storage[NT_GFX_FRAME_INDEX].used;
    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    nt_text_renderer_draw(&style, s_identity, "\r\n\n");
    TEST_ASSERT_EQUAL_UINT32(used, g_nt_gfx_frame_storage[NT_GFX_FRAME_INDEX].used);
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_bind_pipeline_count());
}

/* Two draws of one font and material are one GPU draw; another font splits it with only a texture set. */
void test_equal_draws_merge_and_a_font_change_splits(void) {
    nt_text_style_t style = plain();
    nt_font_t other = nt_font_create(&(nt_font_create_desc_t){.max_glyphs = 16});
    nt_font_fill(other, s_blob, s_blob_size);

    nt_font_step();

    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    nt_text_renderer_draw(&style, s_identity, "AB");
    nt_text_renderer_draw(&style, s_identity, "C");
    style.font = other;
    nt_text_renderer_draw(&style, s_identity, "A");
    style.font = s_font;
    nt_text_renderer_draw(&style, s_identity, "B");
    next_frame();

    TEST_ASSERT_EQUAL_UINT32(3U, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(18U, nt_gfx_fake_draw_trace_at(0).num_indices); /* AB + C merged */
    TEST_ASSERT_EQUAL_UINT32(6U, nt_gfx_fake_draw_trace_at(1).num_indices);
    TEST_ASSERT_EQUAL_UINT32(6U, nt_gfx_fake_draw_trace_at(2).num_indices);
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_bind_pipeline_count()); /* the font switch binds no pipeline */
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_bind_vertex_input_count());
    TEST_ASSERT_FALSE(nt_gfx_fake_draw_trace_overflowed());

    nt_test_frame_close();
    nt_font_destroy(other);
    open_frame();
}

/* Each material binds its own params once per change: A -> B -> A binds A again, equal draws bind
 * nothing, and every pass binds again. */
void test_material_params_bind_once_per_change(void) {
    const nt_text_style_t style = plain();
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_program_t shared = nt_gfx_make_program(vs, fs, NULL);
    static const float red[4] = {1, 0, 0, 1};
    static const float green[4] = {0, 1, 0, 1};
    nt_material_t a =
        nt_material_create(&(nt_material_create_desc_t){.label = "test_material", .program = shared, .blend = nt_blend_alpha(), .cull_mode = NT_CULL_NONE, .params = red, .params_size = sizeof(red)});
    nt_material_t b = nt_material_create(
        &(nt_material_create_desc_t){.label = "test_material", .program = shared, .blend = nt_blend_alpha(), .cull_mode = NT_CULL_NONE, .params = green, .params_size = sizeof(green)});

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(a);
    nt_text_renderer_draw(&style, s_identity, "A");
    nt_text_renderer_draw(&style, s_identity, "B");
    select_material(b);
    nt_text_renderer_draw(&style, s_identity, "A");
    select_material(a);
    nt_text_renderer_draw(&style, s_identity, "A");
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(3U, nt_gfx_fake_ubo_bind_count());

    /* The next frame's pass binds its blocks again. */
    nt_gfx_fake_reset();
    nt_text_renderer_draw(&style, s_identity, "A");
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_ubo_bind_count());

    /* A params write reaches the next draw. */
    nt_gfx_fake_reset();
    nt_material_set_params(a, green, sizeof(green));
    nt_text_renderer_draw(&style, s_identity, "A");
    const uint8_t *staging = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].staging;
    next_frame();
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_MEMORY(green, staging + nt_gfx_fake_ubo_bind_at(0).offset, sizeof(green));
}

/* Two materials on one program and one render state are one pipeline: the key is
 * the pipeline signature, not the material's identity. */
void test_materials_sharing_a_program_share_one_pipeline(void) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_program_t shared = nt_gfx_make_program(vs, fs, NULL);
    nt_material_t a = nt_material_create(&(nt_material_create_desc_t){.label = "test_material", .program = shared, .blend = nt_blend_alpha(), .cull_mode = NT_CULL_NONE});
    nt_material_t b = nt_material_create(&(nt_material_create_desc_t){.label = "test_material", .program = shared, .blend = nt_blend_alpha(), .cull_mode = NT_CULL_NONE});

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(a);
    draw_and_execute();
    select_material(b);
    draw_and_execute();

    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_pipeline_create_count());
}

/* Render state is folded in, so one program with two states is two pipelines. */
void test_one_program_with_two_render_states_builds_two_pipelines(void) {
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_program_t shared = nt_gfx_make_program(vs, fs, NULL);
    nt_material_t opaque_mat = nt_material_create(&(nt_material_create_desc_t){.label = "test_material", .program = shared, .blend = nt_blend_opaque(), .cull_mode = NT_CULL_NONE});
    nt_material_t blended = nt_material_create(&(nt_material_create_desc_t){.label = "test_material", .program = shared, .blend = nt_blend_alpha(), .cull_mode = NT_CULL_NONE});

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(opaque_mat);
    draw_and_execute();
    select_material(blended);
    draw_and_execute();

    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_pipeline_create_count());
}

/* Programs come out of the pool in creation order, so two shader pairs get
 * neighbouring ids; one cull step on the neighbour must not land on the same key. */
void test_neighbouring_programs_one_cull_step_apart_get_their_own_pipelines(void) {
    nt_shader_t vs0 = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs0 = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_program_t p0 = nt_gfx_make_program(vs0, fs0, NULL);
    nt_shader_t vs1 = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs1 = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_program_t p1 = nt_gfx_make_program(vs1, fs1, NULL);
    TEST_ASSERT_EQUAL_UINT32(p0.id + 1, p1.id);
    nt_material_t a = nt_material_create(&(nt_material_create_desc_t){.label = "test_material", .program = p0, .blend = nt_blend_alpha(), .cull_mode = NT_CULL_BACK});
    nt_material_t b = nt_material_create(&(nt_material_create_desc_t){.label = "test_material", .program = p1, .blend = nt_blend_alpha(), .cull_mode = NT_CULL_NONE});

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    select_material(a);
    draw_and_execute();
    select_material(b);
    draw_and_execute();

    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_pipeline_create_count());
    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(p0.id, nt_gfx_fake_draw_trace_at(0).program.id);
    TEST_ASSERT_EQUAL_UINT32(p1.id, nt_gfx_fake_draw_trace_at(1).program.id);
}

/* Reusing the program slot changes its generation. The next selection must resolve
 * the replacement even when the material handle is unchanged. */
void test_a_reused_program_slot_does_not_hit_the_dead_entry(void) {
    nt_material_t mat = create_test_material_with_blend(nt_blend_opaque());
    const nt_program_t dead = nt_material_get_info(mat)->program;

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(mat);
    draw_and_execute();
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_pipeline_create_count());

    nt_test_frame_close();
    nt_gfx_destroy_program(dead);
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    nt_program_t reborn = nt_gfx_make_program(vs, fs, NULL); /* same pool slot, new generation */
    TEST_ASSERT_NOT_EQUAL_UINT32(dead.id, reborn.id);

    nt_material_set_program(mat, NT_PROGRAM_INVALID);
    nt_material_set_program(mat, reborn);
    open_frame();

    select_material(mat);
    draw_and_execute();

    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_pipeline_create_count());
}

/* One glyph slot: 'A' takes it, B and C find every slot in use this frame and draw as tofu. */
void test_full_glyph_cache_still_draws_the_entire_run(void) {
    nt_text_style_t style = plain();
    nt_font_create_desc_t desc = {
        .max_glyphs = 2,
    };
    nt_font_t tiny_font = nt_font_create(&desc);
    nt_font_fill(tiny_font, s_blob, s_blob_size);

    nt_font_step();
    style.font = tiny_font;

    const uint32_t uploads = nt_gfx_fake_update_texture_count();
    nt_text_renderer_draw(&style, s_identity, "ABCABC");
    nt_test_frame_close();

    TEST_ASSERT_EQUAL_UINT32(uploads + 1U, nt_gfx_fake_update_texture_count()); /* only 'A' uploads its row */
    TEST_ASSERT_EQUAL_UINT64(36U, g_nt_gfx.counters.indices);
    TEST_ASSERT_EQUAL_UINT64(24U, g_nt_gfx.counters.vertices);
    nt_font_destroy(tiny_font);
    open_frame();
}

void test_decoration_only_run_draws(void) {
    nt_text_style_t style = plain();
    uint32_t blob_size = 0;
    uint8_t *blob = nt_test_font_blob('A', 'C', &blob_size);
    NtFontGlyphEntry entry;
    memcpy(&entry, blob + sizeof(NtFontAssetHeader), sizeof(entry));
    entry.bbox_x1 = entry.bbox_x0;
    entry.curve_count = 0;
    memcpy(blob + sizeof(NtFontAssetHeader), &entry, sizeof(entry));
    nt_font_create_desc_t desc = nt_font_create_desc_defaults();
    nt_font_t font = nt_font_create(&desc);
    nt_font_fill(font, blob, blob_size);

    nt_font_step();
    style.font = font;
    style.underline = true;
    style.strikethrough = true;

    nt_gfx_fake_draw_trace_reset(true);
    nt_text_renderer_draw(&style, s_identity, "A");
    nt_test_frame_close();
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_draw_trace_count());
    nt_gfx_fake_draw_t draw = nt_gfx_fake_draw_trace_at(0U);
    TEST_ASSERT_EQUAL_UINT32(nt_material_get_info(s_mat)->program.id, draw.program.id);
    TEST_ASSERT_EQUAL_UINT32(12U, draw.num_indices);
    TEST_ASSERT_EQUAL_UINT64(8U, g_nt_gfx.counters.vertices); /* glyph + decoration quad */
    TEST_ASSERT_FALSE(nt_gfx_fake_draw_trace_overflowed());
    nt_font_destroy(font);
    open_frame();
    free(blob);
}

void test_unready_font_skips_glyph_and_decoration_uploads(void) {
    nt_text_style_t style = plain();
    nt_log_add_sink(capture_errors, NULL);
    /* A font made during a loss stays unready on the restored context until its next step. */
    nt_gfx_end_pass();
    nt_gfx_fake_set_context_lost(true);
    nt_font_create_desc_t desc = nt_font_create_desc_defaults();
    nt_font_t font = nt_font_create(&desc);
    nt_font_fill(font, s_blob, s_blob_size);

    nt_font_step();
    style.font = font;
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0); /* takes the loss and restores */
    /* The game relinks the material, so only the font gates the draws below. */
    nt_program_t relinked = nt_gfx_make_program(nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"}),
                                                nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"}), NULL);
    nt_material_set_program(s_mat, relinked);
    nt_test_gfx_link_wait(relinked, 0, 0);

    s_error_count = 0;
    const uint32_t uploads = nt_gfx_fake_update_texture_count();
    const uint32_t binds = nt_gfx_fake_bound_texture_count();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_text_renderer_set_material(s_mat);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_text_renderer_draw(&style, s_identity, "ABC");
#if NT_FONT_EMBOLDEN_ENABLED
    style.weight_em = 0.04F;
#endif
    style.underline = true;
    style.strikethrough = true;
    nt_text_renderer_draw(&style, s_identity, "ABC");
    TEST_ASSERT_EQUAL_UINT32(0U, text_quad_count());
    nt_test_frame_close();

    TEST_ASSERT_EQUAL_UINT32(uploads, nt_gfx_fake_update_texture_count());
    TEST_ASSERT_EQUAL_UINT32(binds, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT64(0U, g_nt_gfx.counters.indices);
    TEST_ASSERT_EQUAL_UINT32(0U, s_error_count);

    nt_font_step();
    const nt_glyph_cache_entry_t *glyph = nt_font_lookup_glyph(font, 'A');
    TEST_ASSERT_NOT_NULL(glyph);
    TEST_ASSERT_FALSE(glyph->is_tofu);
    open_frame();
    nt_text_renderer_draw(&style, s_identity, "ABC");
    nt_test_frame_close();
    TEST_ASSERT_GREATER_THAN_UINT32(uploads, nt_gfx_fake_update_texture_count());
    TEST_ASSERT_EQUAL_UINT64(30U, g_nt_gfx.counters.indices);
    TEST_ASSERT_EQUAL_UINT64(20U, g_nt_gfx.counters.vertices);
    TEST_ASSERT_EQUAL_UINT32(0U, s_error_count);
    nt_font_destroy(font);
    open_frame();
}

/* Alternating UI materials should reuse cached pipelines instead of rebuilding their VAOs. */
void test_switching_back_to_a_material_reuses_its_pipeline(void) {
    nt_material_t a = create_test_material_with_blend(nt_blend_alpha());
    nt_material_t b = create_test_material_with_blend(nt_blend_opaque());

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(a);
    draw_and_execute();
    select_material(b);
    draw_and_execute();
    select_material(a);
    draw_and_execute();

    /* Three switches, two distinct materials: the third must be a cache hit. */
    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_pipeline_create_count());
}

/* Shutdown leaves nothing behind: the next draw builds a pipeline for the new
 * program rather than reusing the entry built on the old one. */
void test_a_new_program_after_shutdown_does_not_reuse_the_old_pipeline(void) {
    nt_material_t mat = create_test_material_with_blend(nt_blend_opaque());
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(mat);
    draw_and_execute();
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_pipeline_create_count());

    nt_test_frame_close();
    nt_text_renderer_shutdown();
    nt_material_set_program(mat, nt_gfx_make_program(vs, fs, NULL));
    open_frame();

    select_material(mat);
    draw_and_execute();

    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_pipeline_create_count());
}

/* A material still holding a destroyed program is what the whole restore window
 * looks like, so the selection draws nothing rather than trapping. */
void test_a_destroyed_program_draws_nothing(void) {
    nt_material_t material = create_test_material_with_blend(nt_blend_opaque());
    nt_test_frame_finish_links();
    nt_test_frame_close();
    /* The material keeps the handle: recovery destroys programs, not materials. */
    nt_gfx_destroy_program(nt_material_get_info(material)->program);
    open_frame();

    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    select_material(material);
    const nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "AB");
    TEST_ASSERT_EQUAL_UINT32(0U, text_quad_count());
    next_frame();

    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_pipeline_create_count());
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_draw_trace_count());
}

/* A loss the browser reports before gfx latches it: the selection's vertex input create latches the
 * loss, and the selection draws nothing. */
void test_vertex_input_create_that_meets_a_loss_draws_nothing(void) {
    nt_test_frame_close();
    nt_text_renderer_shutdown(); /* drops the vertex input built in setUp */
    nt_gfx_fake_draw_trace_reset(true);
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_set_context_lost(true); /* after begin_frame, so the program still reads ready */
    const uint32_t creates = nt_gfx_fake_vertex_input_create_count();
    nt_text_renderer_set_material(s_mat);
    TEST_ASSERT_EQUAL_UINT32(creates + 1U, nt_gfx_fake_vertex_input_create_count());
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    nt_test_frame_begin_pass();
    draw_and_execute();
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_draw_trace_count());
    nt_gfx_fake_draw_trace_reset(false);
}

/* A context loss needs no restore call: the material keeps its handle, a relink rebuilds its
 * pipeline, and the vertex input comes back over the new frame buffers. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_context_loss_recovers_without_a_restore_call(void) {
    nt_material_t material = create_test_material_with_blend(nt_blend_opaque());
    const nt_program_t first = nt_material_get_info(material)->program;

    nt_test_frame_finish_links();
    nt_gfx_fake_reset();
    select_material(material);
    draw_and_execute();
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_pipeline_create_count());

    /* Context dies: handles stay valid, GPU objects do not. */
    nt_gfx_end_pass();
    nt_gfx_fake_set_context_lost(true);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(nt_gfx_program_valid(first));
    TEST_ASSERT_FALSE(nt_gfx_program_ready(first));

    nt_gfx_fake_set_context_lost(false);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_destroy_program(first);
    TEST_ASSERT_TRUE(nt_material_valid(material));

    /* The game's gate relinks and re-assigns onto the same material. */
    nt_program_t second = nt_gfx_make_program(nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"}),
                                              nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"}), NULL);
    nt_material_set_program(material, second);
    nt_test_gfx_link_wait(second, 0, 0);
    nt_font_step();

    nt_gfx_fake_reset();
    nt_gfx_fake_draw_trace_reset(true);
    select_material(material);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    draw_and_execute();

    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_pipeline_create_count());
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_draw_trace_count());
    TEST_ASSERT_EQUAL_UINT32(second.id, nt_gfx_fake_draw_trace_at(0).program.id);
    TEST_ASSERT_EQUAL_UINT64(12U, g_nt_gfx.last_frame.indices);
}

/* ---- _draw_n produces byte-identical vertex stream to _draw ---- */

void test_draw_n_matches_draw(void) {
    const nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "AB");
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count()); /* 2 visible glyphs × 4 verts */
    uint8_t buf_draw[8U * TEXT_VERTEX_BYTES];
    memcpy(buf_draw, text_vertices(), sizeof buf_draw);

    next_frame();
    nt_text_renderer_draw_n(&style, s_identity, "AB", 2U);
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count());
    TEST_ASSERT_EQUAL_MEMORY(buf_draw, text_vertices(), sizeof buf_draw);
}

/* ---- letter_spacing shifts subsequent glyphs by spacing pixels ---- */

void test_draw_n_letter_spacing_advances_pen(void) {
    nt_text_style_t style = plain();
    /* Baseline: AB with zero spacing -- second glyph's first vertex x at advance(A). */
    nt_text_renderer_draw_n(&style, s_identity, "AB", 2U);
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count());
    float base_b_x = 0.0F;
    memcpy(&base_b_x, text_vertices() + ((size_t)4U * TEXT_VERTEX_BYTES), sizeof(float));

    /* Same call with spacing=7: B's first vertex shifts by exactly 7 px. */
    next_frame();
    style.letter_tracking = 7.0F;
    nt_text_renderer_draw_n(&style, s_identity, "AB", 2U);
    float spaced_b_x = 0.0F;
    memcpy(&spaced_b_x, text_vertices() + ((size_t)4U * TEXT_VERTEX_BYTES), sizeof(float));

    /* UNITY_EXCLUDE_FLOAT in this build: int-truncate to compare. */
    TEST_ASSERT_EQUAL_INT32((int32_t)(base_b_x + 7.0F), (int32_t)spaced_b_x);
}

/* ---- line_leading shifts subsequent lines by leading px on \n ---- */

void test_draw_n_line_leading_advances_pen_y(void) {
    nt_text_style_t style = plain();
    /* Baseline: "A\nB" with zero leading -- B at y = -natural_line_advance. */
    nt_text_renderer_draw_n(&style, s_identity, "A\nB", 3U);
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count());
    /* vertex 0 = A's first corner, vertex 4 = B's first corner. y is float[1]. */
    float base_b_y = 0.0F;
    memcpy(&base_b_y, text_vertices() + ((size_t)4U * TEXT_VERTEX_BYTES) + sizeof(float), sizeof(float));

    /* Same call with leading=10: B shifts by 10 more px downward. */
    next_frame();
    style.line_leading = 10.0F;
    nt_text_renderer_draw_n(&style, s_identity, "A\nB", 3U);
    float leading_b_y = 0.0F;
    memcpy(&leading_b_y, text_vertices() + ((size_t)4U * TEXT_VERTEX_BYTES) + sizeof(float), sizeof(float));

    /* B drew lower by exactly 10px (pen_y decreases by line_advance, which got +10). */
    TEST_ASSERT_EQUAL_INT32((int32_t)(base_b_y - 10.0F), (int32_t)leading_b_y);
}

/* ---- poisoned byte at utf8[len] does NOT contribute (no over-read) ---- */

void test_draw_n_does_not_over_read(void) {
    const nt_text_style_t style = plain();
    /* Reference: _draw on the clean "AB" string */
    nt_text_renderer_draw(&style, s_identity, "AB");
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count());
    uint8_t buf_ref[8U * TEXT_VERTEX_BYTES];
    memcpy(buf_ref, text_vertices(), sizeof buf_ref);

    /* Stack buffer with poisoned bytes at and past index 2. Stack-array literal
     * expresses "intentionally not NUL-terminated" without tripping
     * bugprone-not-null-terminated-result (matches test_font.c precedent). */
    const char buf[8] = {'A', 'B', 'X', 'X', 'X', 'X', 'X', 'X'};

    next_frame();
    nt_text_renderer_draw_n(&style, s_identity, buf, 2U);
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count());
    TEST_ASSERT_EQUAL_MEMORY(buf_ref, text_vertices(), sizeof buf_ref);
}

/* ---- Benchmark cases (printed as [BENCH] lines; cover draw hot-loop perf) ---- */

static void bench_draw_short_warm(void) {
    const nt_text_style_t style = plain();
    /* GPU-side glyph cache and font ASCII fast-path warm via setup. A frame per call keeps the
     * frame storage budget from saturating across 1000 draws. */
    const int n_calls = 1000;
    const uint64_t t0 = nt_time_nanos();
    for (int i = 0; i < n_calls; i++) {
        nt_text_renderer_draw_n(&style, s_identity, "ABC", 3U);
        next_frame();
    }
    const uint64_t t1 = nt_time_nanos();

    const double per_call_ns = (double)(t1 - t0) / (double)n_calls;
    (void)printf("[BENCH] draw_short_warm (3 chars + frame): %.2f ns/call\n", per_call_ns);
    (void)fflush(stdout);
}

static void bench_draw_mixed_ui(void) {
    const nt_text_style_t style = plain();
    /* 6 hot labels each redrawn over 200 frames. Approximates a stable UI re-render path where
     * the GPU glyph cache and the ASCII fast-path are both warm. */
    const char *const labels[] = {"OK", "AB", "BC", "CA", "ABC", "BCA"};
    const size_t lens[] = {2U, 2U, 2U, 2U, 3U, 3U};
    const int label_count = (int)(sizeof(labels) / sizeof(labels[0]));

    /* Warm up the glyph cache once. */
    for (int i = 0; i < label_count; i++) {
        nt_text_renderer_draw_n(&style, s_identity, labels[i], lens[i]);
    }
    next_frame();

    const int frames = 200;
    int total_calls = 0;
    const uint64_t t0 = nt_time_nanos();
    for (int f = 0; f < frames; f++) {
        for (int i = 0; i < label_count; i++) {
            nt_text_renderer_draw_n(&style, s_identity, labels[i], lens[i]);
            total_calls++;
        }
        next_frame();
    }
    const uint64_t t1 = nt_time_nanos();

    const double per_call_ns = (double)(t1 - t0) / (double)total_calls;
    (void)printf("[BENCH] draw_mixed_ui (6 labels × 200 frames): %.2f ns/call (%d calls)\n", per_call_ns, total_calls);
    (void)fflush(stdout);
}

/* ---- synthetic-oblique (faux-italic) ---- */

/* Oblique shears the model so a glyph's top edge shifts +x relative to its bottom (lean about the
 * baseline). 0 = upright: top and bottom share x under the identity model. The test font 'A' spans
 * em y -200..800 → ~33px tall at size 32, so oblique 0.5 leans the top ~16px. */
void test_oblique_leans_glyph_top(void) {
    nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(1U, text_quad_count());
    float bl_x = 0.0F; /* vertex 0 = BL */
    float tl_x = 0.0F; /* vertex 3 = TL */
    memcpy(&bl_x, text_vertices() + 0, sizeof(float));
    memcpy(&tl_x, text_vertices() + ((size_t)3U * TEXT_VERTEX_BYTES), sizeof(float));
    TEST_ASSERT_TRUE(bl_x == tl_x); /* upright: no shear -> top and bottom share x exactly */

    next_frame();
    style.oblique = 0.5F;
    nt_text_renderer_draw(&style, s_identity, "A");
    memcpy(&bl_x, text_vertices() + 0, sizeof(float));
    memcpy(&tl_x, text_vertices() + ((size_t)3U * TEXT_VERTEX_BYTES), sizeof(float));
    TEST_ASSERT_TRUE_MESSAGE(tl_x > bl_x + 1.0F, "oblique leans the glyph top toward +x");
}

/* ---- three-pass painter-order emit + sentinel decoration quad ---- */

static const uint32_t s_black = NT_RGBA8(0, 0, 0, 255);

/* Outline adds a second draw span (fill + outline pass) → exactly 2× the fill-only vertex count. */
#if NT_FONT_EMBOLDEN_ENABLED
void test_outline_emits_extra_span(void) {
    nt_text_style_t style = plain();
    nt_text_renderer_draw(&style, s_identity, "A");
    const uint32_t fill_only = text_vertex_count();
    TEST_ASSERT_EQUAL_UINT32(4U, fill_only); /* one visible glyph */
    next_frame();

    style.outline_w = 0.05F;
    style.outline_color = s_black;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(2U * fill_only, text_vertex_count()); /* fill + outline */
}
#endif

/* Shadow adds one more pass; shadow+outline = three passes. */
void test_shadow_emits_extra_span(void) {
    nt_text_style_t style = plain();
    style.shadow_dx = 2.0F;
    style.shadow_dy = 2.0F;
    style.shadow_color = s_black;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count()); /* fill + shadow */

#if NT_FONT_EMBOLDEN_ENABLED
    next_frame();
    style.outline_w = 0.05F;
    style.outline_color = s_black;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(12U, text_vertex_count()); /* fill + outline + shadow */
#endif
}

/* Shadow pass reuses the fill variant translated by (dx,dy)*scale — no new cache key, exact offset. */
void test_shadow_pass_offset(void) {
    nt_text_style_t style = plain();
    /* Shadow offset is em: px = d * size. Use size != units_per_em so the em contract is unambiguous
     * (a design-unit *scale would give a different number) — (0.1,-0.05)em at size 200 = (+20,-10). */
    style.shadow_dx = 0.1F;
    style.shadow_dy = -0.05F;
    style.shadow_color = s_black;
    style.size = 200.0F;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(2U, text_quad_count()); /* shadow (quad0) + fill (quad1) */
    const uint8_t *v = text_vertices();
    float shadow_x = 0.0F;
    float shadow_y = 0.0F;
    float fill_x = 0.0F;
    float fill_y = 0.0F;
    memcpy(&shadow_x, v + 0, sizeof(float)); /* quad0 v0 = shadow */
    memcpy(&shadow_y, v + sizeof(float), sizeof(float));
    memcpy(&fill_x, v + ((size_t)4U * TEXT_VERTEX_BYTES), sizeof(float)); /* quad1 v0 = fill */
    memcpy(&fill_y, v + ((size_t)4U * TEXT_VERTEX_BYTES) + sizeof(float), sizeof(float));
    TEST_ASSERT_EQUAL_INT32(20, (int32_t)(shadow_x - fill_x));
    TEST_ASSERT_EQUAL_INT32(-10, (int32_t)(shadow_y - fill_y));
    uint32_t shadow_color = 0;
    uint32_t fill_color = 0;
    memcpy(&shadow_color, v + TEXT_COLOR, sizeof shadow_color);
    memcpy(&fill_color, v + ((size_t)4U * TEXT_VERTEX_BYTES) + TEXT_COLOR, sizeof fill_color);
    TEST_ASSERT_EQUAL_HEX32(s_black, shadow_color); /* each pass carries its own color */
    TEST_ASSERT_EQUAL_HEX32(s_white, fill_color);
}

#if NT_FONT_EMBOLDEN_ENABLED
/* An outline color whose alpha byte is 0 is off, whatever its RGB or width. */
void test_outline_with_zero_alpha_emits_no_pass(void) {
    nt_text_style_t style = plain();
    style.outline_w = 0.05F;
    style.outline_color = 0x00FFFFFFU;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(4U, text_vertex_count()); /* fill only */
}

/* The shadow keeps the outline silhouette while the outline alpha fades to 0: the width picks it. */
void test_zero_alpha_outline_keeps_the_shadow_on_the_outline_silhouette(void) {
    nt_text_style_t style = plain();
    style.shadow_dx = 0.0F;
    style.shadow_dy = 0.0F;
    style.shadow_color = s_black;
    style.outline_w = 0.05F;
    style.outline_color = 0x00FFFFFFU;
    style.size = 200.0F;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(8U, text_vertex_count()); /* shadow + fill */
    const uint8_t *v = text_vertices();
    /* Glyph data and bounds name the cache variant: the shadow's is not the fill's. */
    TEST_ASSERT_NOT_EQUAL(0, memcmp(v + TEXT_GLYPH_DATA, v + ((size_t)4U * TEXT_VERTEX_BYTES) + TEXT_GLYPH_DATA, 12U));
}
#endif

/* A shadow color whose alpha byte is 0 is off, whatever its RGB. */
void test_shadow_with_zero_alpha_emits_no_pass(void) {
    nt_text_style_t style = plain();
    style.shadow_dx = 2.0F;
    style.shadow_dy = 2.0F;
    style.shadow_color = 0x00FFFFFFU;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(4U, text_vertex_count()); /* fill only */
}

/* Passes emit GROUPED (all shadows, then all fills) — never interleaved per glyph. With "AB" the order
 * must be [shadow_A, shadow_B, fill_A, fill_B]: both shadow quads sit +20 from their fills. If interleaved
 * ([shadow_A, fill_A, shadow_B, fill_B]) quad1 would be fill_A and the +20 check on quad1 vs quad3 fails. */
void test_passes_grouped_not_interleaved(void) {
    nt_text_style_t style = plain();
    style.shadow_dx = 0.1F;
    style.shadow_dy = 0.0F;
    style.shadow_color = s_black; /* em -> +20px at size 200 */
    style.size = 200.0F;
    nt_text_renderer_draw(&style, s_identity, "AB");
    TEST_ASSERT_EQUAL_UINT32(4U, text_quad_count()); /* 2 shadow + 2 fill */
    const uint8_t *v = text_vertices();
    float sh_a = 0.0F;
    float sh_b = 0.0F;
    float fl_a = 0.0F;
    float fl_b = 0.0F;
    memcpy(&sh_a, v + ((size_t)0U * 4U * TEXT_VERTEX_BYTES), sizeof(float)); /* quad0 = shadow_A */
    memcpy(&sh_b, v + ((size_t)1U * 4U * TEXT_VERTEX_BYTES), sizeof(float)); /* quad1 = shadow_B */
    memcpy(&fl_a, v + ((size_t)2U * 4U * TEXT_VERTEX_BYTES), sizeof(float)); /* quad2 = fill_A */
    memcpy(&fl_b, v + ((size_t)3U * 4U * TEXT_VERTEX_BYTES), sizeof(float)); /* quad3 = fill_B */
    TEST_ASSERT_EQUAL_INT32(20, (int32_t)(sh_a - fl_a));
    TEST_ASSERT_EQUAL_INT32(20, (int32_t)(sh_b - fl_b)); /* grouping: quad1 is shadow_B, not fill_A */
}

/* Underline emits exactly ONE solid sentinel quad (band_count=0) per line after the glyph passes. */
void test_underline_one_quad_per_segment(void) {
    nt_text_style_t style = plain();
    style.underline = true;
    nt_text_renderer_draw(&style, s_identity, "AB");
    /* 2 fill glyphs + 1 underline quad. */
    TEST_ASSERT_EQUAL_UINT32(3U, text_quad_count());

    /* The 3rd quad is the decoration sentinel: band_count (glyph_data[1]) is 0. */
    uint16_t band_count = 0xFFFFU;
    /* vertex 8 (quad2 v0), glyph_data[1]. */
    memcpy(&band_count, text_vertices() + ((size_t)8U * TEXT_VERTEX_BYTES) + TEXT_GLYPH_DATA + 2U, sizeof band_count);
    TEST_ASSERT_EQUAL_UINT16(0U, band_count);
    /* Zero axes: the shader's padding leaves the line exactly as thick as the font says. */
    float axes[6];
    read_axes(2U, axes);
    for (int i = 0; i < 6; i++) {
        TEST_ASSERT_TRUE(axes[i] == 0.0F);
    }
}

/* One decoration quad PER LINE: two lines → two underline quads (continuous per same-style segment). */
void test_underline_quad_per_line(void) {
    nt_text_style_t style = plain();
    style.underline = true;
    nt_text_renderer_draw(&style, s_identity, "A\nB");
    /* 2 fill glyphs + 2 underline quads (one per line). */
    TEST_ASSERT_EQUAL_UINT32(4U, text_quad_count());
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
/* A NaN offset would become garbage geometry, so the style is rejected at draw. */
void test_nonfinite_shadow_offset_asserts_at_draw(void) {
    nt_text_style_t style = plain();
    style.shadow_dx = NAN;
    style.shadow_color = s_black;
    NT_TEST_EXPECT_ASSERT(nt_text_renderer_draw(&style, s_identity, "A"));
    TEST_ASSERT_EQUAL_UINT32(0U, text_vertex_count());
}
#endif

/* ---- main ---- */

#if !NT_FONT_EMBOLDEN_ENABLED && NT_ASSERT_MODE == NT_ASSERT_FULL
void test_embolden_off_rejects_nonzero_before_drawing(void) {
    nt_text_style_t style = plain();
    const float weights[] = {0.25F, -0.25F, 0x1p-20F, -0x1p-20F};
    for (uint32_t i = 0; i < sizeof weights / sizeof weights[0]; i++) {
        style.weight_em = weights[i];
        NT_TEST_EXPECT_ASSERT(nt_text_renderer_draw(&style, s_identity, "A"));
    }
    style = plain();
    const float outlines[] = {0.25F, 0x1p-20F};
    for (uint32_t i = 0; i < sizeof outlines / sizeof outlines[0]; i++) {
        style.outline_w = outlines[i];
        NT_TEST_EXPECT_ASSERT(nt_text_renderer_draw(&style, s_identity, "A"));
    }
    TEST_ASSERT_EQUAL_UINT32(0U, text_vertex_count()); /* rejected before drawing */

    style = plain();
    style.weight_em = -0.0F;
    nt_text_renderer_draw(&style, s_identity, "A");
    TEST_ASSERT_EQUAL_UINT32(4U, text_vertex_count());
}
#endif

#if NT_GFX_CAPTURE_ENABLED
/* A merged draw keeps its note before a CACHE draw; a font without a loaded resource notes its skip. */
void test_notes_survive_merges_and_an_unloaded_font_notes_its_skip(void) {
    nt_text_style_t style = plain();
    nt_font_t empty = nt_font_create(&(nt_font_create_desc_t){.max_glyphs = 16});
    nt_gfx_capture_request();
    next_frame();
    nt_text_renderer_draw(&style, s_identity, ""); /* empty: no note */
    nt_text_renderer_draw(&style, s_identity, "AB");
    nt_text_renderer_draw(&style, s_identity, "C");
    style.font = empty;
    nt_text_renderer_draw(&style, s_identity, "A");

    const uint32_t first = nt_test_note(0, "text");
    const uint32_t second = nt_test_note(first + 1U, "text");
    const uint32_t third = nt_test_note(second + 1U, "text");
    TEST_ASSERT_LESS_THAN_UINT32(nt_test_capture_open().count, third);
    TEST_ASSERT_EQUAL_STRING(nt_material_get_info(s_mat)->label, nt_test_note_str(first, "material"));
    TEST_ASSERT_EQUAL_UINT32(s_font.id, nt_test_note_u32(first, "font"));
    TEST_ASSERT_EQUAL_UINT32(s_font.id, nt_test_note_u32(second, "font"));
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_ACCEPTED, nt_test_next_draw_result(first));
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_CACHE, nt_test_next_draw_result(second));
    TEST_ASSERT_EQUAL_UINT32(empty.id, nt_test_note_u32(third, "font"));
    TEST_ASSERT_EQUAL_STRING("", nt_test_note_str(first, "drop"));
    TEST_ASSERT_EQUAL_STRING("font not loaded", nt_test_note_str(third, "drop"));
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_NONE, nt_test_next_draw_result(third)); /* the last note: scans to the end */
    TEST_ASSERT_EQUAL_UINT32(nt_test_capture_open().count, nt_test_note(third + 1U, "text"));
    nt_test_frame_close();
    nt_font_destroy(empty);
    open_frame();
}
#endif

int main(void) {
    UNITY_BEGIN();
#if !NT_FONT_EMBOLDEN_ENABLED && NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_embolden_off_rejects_nonzero_before_drawing);
#endif
    RUN_TEST(test_utf8_decode_ascii);
    RUN_TEST(test_text_renderer_forwards_material_blend_state);
    RUN_TEST(test_text_renderer_font_texture_lands_on_its_program_unit);
    RUN_TEST(test_text_renderer_rejects_unrelated_second_sampler);
    RUN_TEST(test_utf8_decode_cyrillic);
    RUN_TEST(test_utf8_decode_cjk);
    RUN_TEST(test_measure_returns_nonzero);
    RUN_TEST(test_measure_empty_string);
    RUN_TEST(test_measure_null_string);
    RUN_TEST(test_vertex_color_bytes);
    RUN_TEST(test_vertex_glyph_data_is_band_row_and_count);
    RUN_TEST(test_vertex_input_layout);
    RUN_TEST(test_corners_and_axes_follow_the_model);
    RUN_TEST(test_run_starts_at_a_multiple_of_four_vertices);
    RUN_TEST(test_glyph_beyond_the_axis_range_asserts);
    RUN_TEST(test_text_material_may_declare_its_own_textures);
    RUN_TEST(test_zero_frame_capacity_asserts_at_set_material);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_draw_after_previous_frame_selection_asserts);
#endif
    RUN_TEST(test_measure_width_increases);
    RUN_TEST(test_draw_newline_advances_to_next_line);
    RUN_TEST(test_a_call_without_quads_records_nothing);
    RUN_TEST(test_equal_draws_merge_and_a_font_change_splits);
#if NT_GFX_CAPTURE_ENABLED
    RUN_TEST(test_notes_survive_merges_and_an_unloaded_font_notes_its_skip);
#endif
    RUN_TEST(test_material_params_bind_once_per_change);
    RUN_TEST(test_a_destroyed_program_draws_nothing);
    RUN_TEST(test_vertex_input_create_that_meets_a_loss_draws_nothing);
    RUN_TEST(test_context_loss_recovers_without_a_restore_call);
    RUN_TEST(test_materials_sharing_a_program_share_one_pipeline);
    RUN_TEST(test_one_program_with_two_render_states_builds_two_pipelines);
    RUN_TEST(test_neighbouring_programs_one_cull_step_apart_get_their_own_pipelines);
    RUN_TEST(test_a_reused_program_slot_does_not_hit_the_dead_entry);
    RUN_TEST(test_program_ref_links_once_and_relinks_after_drop);
    RUN_TEST(test_full_glyph_cache_still_draws_the_entire_run);
    RUN_TEST(test_decoration_only_run_draws);
    RUN_TEST(test_unready_font_skips_glyph_and_decoration_uploads);
    RUN_TEST(test_switching_back_to_a_material_reuses_its_pipeline);
    RUN_TEST(test_a_new_program_after_shutdown_does_not_reuse_the_old_pipeline);
    RUN_TEST(test_draw_n_matches_draw);
    RUN_TEST(test_draw_n_letter_spacing_advances_pen);
    RUN_TEST(test_draw_n_line_leading_advances_pen_y);
    RUN_TEST(test_draw_n_does_not_over_read);
    RUN_TEST(test_oblique_leans_glyph_top);
#if NT_FONT_EMBOLDEN_ENABLED
    RUN_TEST(test_outline_emits_extra_span);
#endif
    RUN_TEST(test_shadow_emits_extra_span);
    RUN_TEST(test_shadow_pass_offset);
    RUN_TEST(test_shadow_with_zero_alpha_emits_no_pass);
#if NT_FONT_EMBOLDEN_ENABLED
    RUN_TEST(test_outline_with_zero_alpha_emits_no_pass);
    RUN_TEST(test_zero_alpha_outline_keeps_the_shadow_on_the_outline_silhouette);
#endif
    RUN_TEST(test_passes_grouped_not_interleaved);
    RUN_TEST(test_underline_one_quad_per_segment);
    RUN_TEST(test_underline_quad_per_line);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_nonfinite_shadow_offset_asserts_at_draw);
#endif
    RUN_TEST(bench_draw_short_warm);
    RUN_TEST(bench_draw_mixed_ui);
    return UNITY_END();
}
