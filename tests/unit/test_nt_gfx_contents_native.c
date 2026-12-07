#include <stdlib.h>
#include <string.h>

#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_capture_text.h"
#include "hash/nt_hash.h"
#include "pool/nt_pool.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "unity.h"
#include "window/nt_window.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glad/gl.h>

/* Replay-frame resource contents on a real GL 3.3 context: what each read stores, when the run cache
 * answers instead, and that a replay frame leaves rendering untouched (see Frame observation, Resource contents). */

#if NT_GFX_CAPTURE_ENABLED
static _Alignas(16) uint8_t s_storage[1U << 20];

static const char *const k_vs_fullscreen = "void main(){vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";
static const char *const k_fs_sample = "precision mediump float; uniform sampler2D tex; out vec4 color; void main(){color=texture(tex,vec2(0.5));}";
static const char *const k_fs_sample_uint = "precision mediump float; precision mediump usampler2D; uniform usampler2D tex; out vec4 color; void main(){color=vec4(texture(tex,vec2(0.5)));}";

void setUp(void) {
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 8192;
    desc.capture_string_capacity = 16384;
    desc.frame_capacity[NT_GFX_FRAME_UNIFORM] = 4096;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame();
}

void tearDown(void) { nt_gfx_shutdown(); }

// #region helpers
static nt_pipeline_t make_pipeline(const char *vs_source, const char *fs_source) {
    const nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = vs_source});
    const nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = fs_source});
    const nt_program_t program = nt_gfx_make_program(vs, fs, NULL);
    nt_test_gfx_link_wait(program);
    return nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
}

/* The open frame ends; the next begin_frame opens the run's first frame. */
static void run_open(void *storage, uint32_t capacity, nt_gfx_points_t points) {
    nt_gfx_capture_replay_begin(storage, capacity, points);
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
}

/* Publishes the run frame recording now and opens the next. */
static nt_gfx_capture_view_t run_next(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
    return nt_gfx_capture_read();
}

static nt_gfx_capture_view_t run_close(void) {
    nt_gfx_capture_replay_end();
    return run_next();
}

/* A window pass that samples tex with pip: binding it is the access the stream starts from. */
static void sample_in_window_pass(nt_pipeline_t pip, nt_vertex_input_t vi, nt_texture_t tex) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pip);
    nt_gfx_bind_vertex_input(vi);
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("tex"), .texture = tex};
    nt_gfx_apply_texture_bindings(&binding, 1);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
}

/* The index of the nth CONTENT record of object (0: the window), or count. Handles of different kinds can be equal
 * numbers, and only textures, buffers and the window have contents: a buffer's handle is told apart by its kind. */
static uint32_t content_of(const nt_gfx_capture_view_t *v, nt_gfx_object_kind_t kind, uint32_t object, uint32_t nth) {
    for (uint32_t i = 0; i < v->count; i++) {
        const nt_gfx_event_t *e = &v->events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == (uint8_t)kind && e->object == object && nth-- == 0) {
            return i;
        }
    }
    return v->count;
}

static uint32_t content_at(const nt_gfx_capture_view_t *v, uint32_t texture, uint32_t nth) { return content_of(v, NT_GFX_OBJECT_TEXTURE, texture, nth); }

static const nt_gfx_event_t *content_kind(const nt_gfx_capture_view_t *v, nt_gfx_object_kind_t kind, uint32_t object, uint32_t nth) {
    const uint32_t i = content_of(v, kind, object, nth);
    TEST_ASSERT_LESS_THAN_UINT32_MESSAGE(v->count, i, "no such CONTENT record");
    return &v->events[i];
}

static const nt_gfx_event_t *content(const nt_gfx_capture_view_t *v, uint32_t texture, uint32_t nth) { return content_kind(v, NT_GFX_OBJECT_TEXTURE, texture, nth); }

static void assert_captured(const nt_gfx_event_t *e, const uint8_t *storage, const void *expected, uint32_t bytes) {
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, e->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(bytes, e->data.content.payload.bytes);
    TEST_ASSERT_EQUAL_MEMORY(expected, storage + e->data.content.payload.offset, bytes);
    TEST_ASSERT_EQUAL_HEX64(nt_hash64(storage + e->data.content.payload.offset, bytes).value, e->data.content.payload.hash);
}

/* Issued calls of one kind under the CONTENT record at index op. */
static uint32_t calls_under(const nt_gfx_capture_view_t *v, uint32_t op, nt_gfx_gl_call_t call) {
    uint32_t n = 0;
    for (uint32_t i = op + 1; i < v->count; i++) {
        n += v->events[i].kind == NT_GFX_EVENT_BACKEND && v->events[i].link == op + 1 && v->events[i].detail == (uint32_t)call ? 1U : 0U;
    }
    return n;
}

static uint32_t calls_in(const nt_gfx_capture_view_t *v, nt_gfx_gl_call_t call) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < v->count; i++) {
        n += v->events[i].kind == NT_GFX_EVENT_BACKEND && v->events[i].detail == (uint32_t)call ? 1U : 0U;
    }
    return n;
}

/* The view formats to capture text that parses back whole, read calls and CONTENT records included. */
static void assert_text_round_trip(const nt_gfx_capture_view_t *v) {
    const size_t len = nt_gfx_capture_format(v, NULL, 0);
    char *text = (char *)malloc(len + 1);
    nt_gfx_event_t *events = (nt_gfx_event_t *)malloc((size_t)v->count * sizeof(nt_gfx_event_t));
    char *strings = (char *)malloc(1U << 16);
    TEST_ASSERT_TRUE(text != NULL && events != NULL && strings != NULL);
    nt_gfx_capture_format(v, text, len + 1);
    const nt_gfx_capture_parsed_t parsed = nt_gfx_capture_parse(text, len, events, v->count, strings, 1U << 16);
    TEST_ASSERT_NULL_MESSAGE(parsed.error, parsed.error);
    TEST_ASSERT_EQUAL_UINT32(v->count, parsed.view.count);
    TEST_ASSERT_EQUAL_UINT32(v->points, parsed.view.points);
    free(strings);
    free(events);
    free(text);
}

/* Issued calls of one kind under the game's requests: CONTENT reads excluded. */
static uint32_t game_calls(const nt_gfx_capture_view_t *v, nt_gfx_gl_call_t call) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < v->count; i++) {
        const nt_gfx_event_t *e = &v->events[i];
        n += e->kind == NT_GFX_EVENT_BACKEND && e->detail == (uint32_t)call && e->link != 0 && v->events[e->link - 1U].operation != NT_GFX_OP_CONTENT ? 1U : 0U;
    }
    return n;
}

static void fill(uint8_t *bytes, uint32_t n, uint32_t seed) {
    for (uint32_t i = 0; i < n; i++) {
        bytes[i] = (uint8_t)((i * 37U) + seed);
    }
}
// #endregion

/* Every level of a sampled texture, back to back, exactly as created; read at stream start (link 0). */
static void test_texture_levels_read_exactly(void) {
    uint8_t data[(16 + 4 + 1) * 4];
    fill(data, sizeof(data), 3);
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data, .level_count = 3});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip, vi, tex);
    const nt_gfx_capture_view_t view = run_close();
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_POINTS_STREAM_START, view.points);
    const nt_gfx_event_t *e = content(&view, tex.id, 0);
    TEST_ASSERT_EQUAL_UINT32(0, e->link);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_OBJECT_TEXTURE, e->object_kind);
    assert_captured(e, s_storage, data, sizeof(data));
    /* Stream-start reads are end_frame's work: inside the execution range. */
    const uint32_t at = content_at(&view, tex.id, 0);
    TEST_ASSERT_TRUE(at >= view.execute_begin && at < view.execute_end);
    /* STREAM_START reads no pass. */
    for (uint32_t i = 0; i < view.count; i++) {
        TEST_ASSERT_FALSE(view.events[i].kind == NT_GFX_EVENT_OP && view.events[i].operation == NT_GFX_OP_CONTENT && view.events[i].link != 0);
    }
}

/* The frame's first access decides: a target sampled before a pass clears it is read at stream start. */
static void test_the_first_access_decides(void) {
    uint8_t data[64];
    fill(data, sizeof(data), 11);
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip, vi, color);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {1.0F, 0.0F, 0.0F, 1.0F}});
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t view = run_close();
    assert_captured(content(&view, color.id, 0), s_storage, data, sizeof(data));
}

/* A target first cleared skips its stream-start read; every pass end reads before the discard. */
static void test_pass_ends_read_before_discard(void) {
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_DEPTH24});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .depth = depth});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {1.0F, 0.0F, 0.0F, 1.0F}, .clear_depth = 0.25F});
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .load_color = true, .load_depth = true, .discard_color = true});
    nt_gfx_clear(&(nt_clear_desc_t){.clear_color = {0.0F, 1.0F, 0.0F, 1.0F}, .color = true});
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t view = run_close();
    const nt_gfx_event_t *first = content(&view, color.id, 0);
    TEST_ASSERT_EQUAL_UINT32(0, first->link);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_SKIPPED_CLEARED, first->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(0, first->data.content.payload.bytes);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_SKIPPED_CLEARED, content(&view, depth.id, 0)->data.content.status);

    uint8_t red[64];
    uint8_t green[64];
    for (uint32_t i = 0; i < 16; i++) {
        memcpy(red + ((size_t)i * 4U), (const uint8_t[4]){255, 0, 0, 255}, 4);
        memcpy(green + ((size_t)i * 4U), (const uint8_t[4]){0, 255, 0, 255}, 4);
    }
    const nt_gfx_event_t *pass1 = content(&view, color.id, 1);
    const nt_gfx_event_t *pass2 = content(&view, color.id, 2);
    assert_captured(pass1, s_storage, red, sizeof(red));
    assert_captured(pass2, s_storage, green, sizeof(green));
    /* The point is the END_PASS request. */
    TEST_ASSERT_NOT_EQUAL_UINT32(0, pass1->link);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_OP_END_PASS, view.events[pass1->link - 1U].operation);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_OP_END_PASS, view.events[pass2->link - 1U].operation);
    TEST_ASSERT_NOT_EQUAL_UINT32(pass1->link, pass2->link);
    /* The read precedes the invalidate under the same END_PASS, when the driver has one. */
    const uint32_t read_at = content_at(&view, color.id, 2);
    for (uint32_t i = 0; i < view.count; i++) {
        if (view.events[i].kind == NT_GFX_EVENT_BACKEND && view.events[i].detail == NT_GFX_GL_glInvalidateFramebuffer && view.events[i].link == pass2->link) {
            TEST_ASSERT_GREATER_THAN_UINT32(read_at, i);
        }
    }
    /* DEPTH24 is stored as normalized 32-bit units; the top 24 bits hold the depth. */
    const nt_gfx_event_t *depth1 = content(&view, depth.id, 1);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, depth1->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(16U * 4U, depth1->data.content.payload.bytes);
    uint32_t unit = 0;
    memcpy(&unit, s_storage + depth1->data.content.payload.offset, sizeof(unit));
    TEST_ASSERT_UINT32_WITHIN(1U, 4194304U, unit >> 8);
    assert_text_round_trip(&view);
}

/* Depth reads the same stored units at a pass end and at a later run's stream start. */
static void test_depth_formats_read_stored_units(void) {
    const nt_texture_format_t formats[3] = {NT_TEXTURE_FORMAT_DEPTH16, NT_TEXTURE_FORMAT_DEPTH24, NT_TEXTURE_FORMAT_DEPTH32F};
    const uint32_t texel[3] = {2, 4, 4};
    for (uint32_t f = 0; f < 3; f++) {
        const nt_texture_t depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = formats[f]});
        const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = depth});
        run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_depth = 0.25F});
        nt_gfx_end_pass();
        nt_gfx_capture_view_t view = run_close();
        const nt_gfx_event_t *end = content(&view, depth.id, 1);
        TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, end->data.content.status);
        TEST_ASSERT_EQUAL_UINT32(16U * texel[f], end->data.content.payload.bytes);
        uint8_t first[64];
        memcpy(first, s_storage + end->data.content.payload.offset, end->data.content.payload.bytes);
        if (formats[f] == NT_TEXTURE_FORMAT_DEPTH32F) {
            const float quarter = 0.25F;
            TEST_ASSERT_EQUAL_MEMORY(&quarter, first, sizeof(quarter)); /* float depth stores the clear value exactly */
        } else if (formats[f] == NT_TEXTURE_FORMAT_DEPTH16) {
            uint16_t value = 0;
            memcpy(&value, first, sizeof(value));
            TEST_ASSERT_UINT32_WITHIN(1U, 16384U, value);
        }
        /* A new run has no cache: a load reads the storage through glGetTexImage. */
        run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .load_depth = true});
        nt_gfx_end_pass();
        view = run_close();
        const uint32_t at = content_at(&view, depth.id, 0);
        TEST_ASSERT_LESS_THAN_UINT32(view.count, at);
        TEST_ASSERT_EQUAL_UINT32(1, calls_under(&view, at, NT_GFX_GL_glGetTexImage));
        assert_captured(&view.events[at], s_storage, first, 16U * texel[f]);
        nt_gfx_destroy_render_target(rt);
        nt_gfx_destroy_texture(depth);
    }
}

/* The run cache follows the handle, not the slot: a texture made in a freed slot is read again. */
static void test_a_new_texture_in_a_cached_slot_is_read(void) {
    uint8_t a[16];
    uint8_t b[16];
    fill(a, sizeof(a), 1);
    fill(b, sizeof(b), 99);
    const nt_texture_t first = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = a});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip, vi, first);
    const nt_gfx_capture_view_t one = run_next();
    assert_captured(content(&one, first.id, 0), s_storage, a, sizeof(a));
    nt_gfx_destroy_texture(first);
    const nt_texture_t second = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = b});
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(first.id), nt_pool_slot_index(second.id));
    sample_in_window_pass(pip, vi, second);
    const nt_gfx_capture_view_t two = run_close();
    assert_captured(content(&two, second.id, 0), s_storage, b, sizeof(b));
}

/* Vertex, index, instance and uniform bytes are what the draws read; unchanged buffers come from the cache. */
static void test_buffers_and_frame_storage_match_the_draws(void) {
    const float positions[6] = {-1.0F, -1.0F, 3.0F, -1.0F, -1.0F, 3.0F};
    const uint16_t indices[4] = {0, 1, 2, 0};
    const float instances[8] = {1.0F, 0.5F, 0.25F, 1.0F, 0.0F, 1.0F, 0.0F, 1.0F};
    const nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = positions, .size = sizeof(positions)});
    const nt_buffer_t ibo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_INDEX, .usage = NT_USAGE_IMMUTABLE, .data = indices, .size = sizeof(indices), .index_type = NT_INDEX_UINT16});
    const nt_buffer_t inst = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .data = instances, .size = sizeof(instances)});
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(
        &(nt_vertex_input_desc_t){.layout = {.attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 2}}, .attr_count = 1, .stride = 8}, .vertex_buffer = vbo, .index_buffer = ibo});
    const nt_instance_layout_t layout = nt_gfx_make_instance_layout(&(nt_vertex_layout_t){.attrs = {{.location = 1, .type = NT_VERTEX_FLOAT, .count = 4}}, .attr_count = 1, .stride = 16});
    const nt_pipeline_t pip = make_pipeline("layout(location=0) in vec2 pos; layout(location=1) in vec4 inst; out vec4 v; void main(){v=inst; gl_Position=vec4(pos,0.0,1.0);}",
                                            "precision mediump float; in vec4 v; layout(std140) uniform Draw { vec4 tint; }; out vec4 color; void main(){color=v*tint;}");
    const float tints[2][4] = {{1.0F, 1.0F, 1.0F, 1.0F}, {0.5F, 0.25F, 0.125F, 1.0F}};
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    nt_gfx_capture_view_t views[2];
    for (uint32_t frame = 0; frame < 2; frame++) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
        nt_gfx_bind_pipeline(pip);
        nt_gfx_bind_vertex_input_instanced(vi, layout, inst, 0);
        nt_gfx_bind_uniform_block(NT_GFX_SLOT_DRAW, tints[frame], sizeof(tints[frame]));
        nt_gfx_draw_indexed_instanced(0, 3, 3, 2);
        nt_gfx_end_pass();
        views[frame] = frame == 0 ? run_next() : run_close();
        const nt_gfx_capture_view_t *v = &views[frame];
        assert_captured(content_kind(v, NT_GFX_OBJECT_BUFFER, vbo.id, 0), s_storage, positions, sizeof(positions));
        assert_captured(content_kind(v, NT_GFX_OBJECT_BUFFER, ibo.id, 0), s_storage, indices, sizeof(indices));
        assert_captured(content_kind(v, NT_GFX_OBJECT_BUFFER, inst.id, 0), s_storage, instances, sizeof(instances));
        /* The uniform frame storage holds the block at the offset its UBO request names. */
        uint32_t ubo = v->count;
        for (uint32_t i = 0; i < v->count && ubo == v->count; i++) {
            ubo = v->events[i].kind == NT_GFX_EVENT_OP && v->events[i].operation == NT_GFX_OP_UBO ? i : ubo;
        }
        TEST_ASSERT_LESS_THAN_UINT32(v->count, ubo);
        const nt_gfx_event_t *storage = content_kind(v, NT_GFX_OBJECT_BUFFER, v->events[ubo].object, 0);
        TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, storage->data.content.status);
        TEST_ASSERT_EQUAL_MEMORY(tints[frame], s_storage + storage->data.content.payload.offset + v->events[ubo].data.ubo.offset, sizeof(tints[frame]));
    }
    /* Nothing wrote the buffers: the second frame references the first frame's bytes without reading. */
    TEST_ASSERT_EQUAL_UINT32(content_kind(&views[0], NT_GFX_OBJECT_BUFFER, vbo.id, 0)->data.content.payload.offset,
                             content_kind(&views[1], NT_GFX_OBJECT_BUFFER, vbo.id, 0)->data.content.payload.offset);
    TEST_ASSERT_EQUAL_UINT32(0, calls_in(&views[1], NT_GFX_GL_glGetBufferSubData));
    TEST_ASSERT_EQUAL_UINT32(3, calls_in(&views[0], NT_GFX_GL_glGetBufferSubData));
}

/* A pass that writes a texture after its stream-start read leaves no stale cache: with no pass-end read, or with one before a discard. */
static void test_a_written_target_is_read_again(void) {
    const nt_gfx_points_t points[2] = {NT_GFX_POINTS_STREAM_START, NT_GFX_POINTS_EVERY_PASS};
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    for (uint32_t p = 0; p < 2; p++) {
        uint8_t blue[64];
        uint8_t green[64];
        for (uint32_t i = 0; i < 16; i++) {
            memcpy(blue + ((size_t)i * 4U), (const uint8_t[4]){0, 0, 255, 255}, 4);
            memcpy(green + ((size_t)i * 4U), (const uint8_t[4]){0, 255, 0, 255}, 4);
        }
        const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = blue});
        const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
        run_open(s_storage, sizeof(s_storage), points[p]);
        sample_in_window_pass(pip, vi, color); /* read first: the stream-start read fills the cache */
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .load_color = true, .discard_color = p == 1});
        nt_gfx_clear(&(nt_clear_desc_t){.clear_color = {0.0F, 1.0F, 0.0F, 1.0F}, .color = true});
        nt_gfx_end_pass();
        const nt_gfx_capture_view_t one = run_next();
        assert_captured(content(&one, color.id, 0), s_storage, blue, sizeof(blue));
        sample_in_window_pass(pip, vi, color);
        const nt_gfx_capture_view_t two = run_close();
        const uint32_t at = content_at(&two, color.id, 0);
        TEST_ASSERT_LESS_THAN_UINT32(two.count, at);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, calls_under(&two, at, NT_GFX_GL_glGetTexImage), "the written texture is read again");
        if (p == 0) {
            assert_captured(&two.events[at], s_storage, green, sizeof(green));
        }
        nt_gfx_destroy_render_target(rt);
        nt_gfx_destroy_texture(color);
    }
}

/* Reads give the active texture unit back: the game's requests issue the calls a trace frame of them issues. */
static void test_reads_leave_the_game_calls_unchanged(void) {
    uint8_t data[2][16];
    fill(data[0], sizeof(data[0]), 4);
    fill(data[1], sizeof(data[1]), 8);
    const nt_texture_t a = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data[0]});
    const nt_texture_t b = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data[1]});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    nt_gfx_capture_request();
    for (uint32_t frame = 0; frame < 2; frame++) { /* the second frame records */
        sample_in_window_pass(pip, vi, a);
        sample_in_window_pass(pip, vi, b);
        nt_gfx_end_frame();
        nt_gfx_begin_frame();
    }
    const uint32_t trace = game_calls((const nt_gfx_capture_view_t[]){nt_gfx_capture_read()}, NT_GFX_GL_glActiveTexture);
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip, vi, a);
    sample_in_window_pass(pip, vi, b);
    const nt_gfx_capture_view_t replay = run_close();
    TEST_ASSERT_GREATER_THAN_UINT32(0, calls_in(&replay, NT_GFX_GL_glGetTexImage));
    TEST_ASSERT_EQUAL_UINT32(trace, game_calls(&replay, NT_GFX_GL_glActiveTexture));
}

/* A replay frame restores the GL state its reads change and leaves the next frame's pixels as they were. */
static void test_a_replay_frame_leaves_rendering_unchanged(void) {
    uint8_t data[16];
    fill(data, sizeof(data), 40);
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data});
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    uint8_t pixels[3][16 * 16 * 4];
    for (uint32_t frame = 0; frame < 3; frame++) {
        if (frame == 1) {
            nt_gfx_capture_replay_begin(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
            nt_gfx_end_frame();
            nt_gfx_begin_frame();
            nt_gfx_capture_replay_end();
        }
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {0.2F, 0.4F, 0.6F, 1.0F}});
        nt_gfx_end_pass();
        sample_in_window_pass(pip, vi, tex);
        nt_gfx_end_frame();
        TEST_ASSERT_TRUE(nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, 16, 16, pixels[frame], sizeof(pixels[frame])));
        GLint value = -1;
        glGetIntegerv(GL_PACK_ALIGNMENT, &value);
        TEST_ASSERT_EQUAL_INT(4, value);
        glGetIntegerv(GL_COPY_READ_BUFFER, &value); /* GL 3.3 queries the binding by the target name */
        TEST_ASSERT_EQUAL_INT(0, value);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &value);
        TEST_ASSERT_EQUAL_INT(0, value);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &value);
        TEST_ASSERT_EQUAL_INT(0, value);
        nt_gfx_begin_frame();
    }
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_POINTS_EVERY_PASS, view.points);
    TEST_ASSERT_LESS_THAN_UINT32(view.count, content_at(&view, color.id, 0));
    TEST_ASSERT_EQUAL_MEMORY(pixels[0], pixels[1], sizeof(pixels[0]));
    TEST_ASSERT_EQUAL_MEMORY(pixels[0], pixels[2], sizeof(pixels[0]));
}

/* Contents that do not fit leave out one by one; smaller later ones still land, and stored sources stay referenced. */
static void test_budget_leaves_contents_out_one_by_one(void) {
    uint8_t big[8 * 8 * 4];
    uint8_t small[4] = {1, 2, 3, 4};
    fill(big, sizeof(big), 5);
    const nt_texture_t large = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 8, .height = 8, .format = NT_TEXTURE_FORMAT_RGBA8, .data = big});
    const nt_texture_t tiny = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8, .data = small});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    /* Sources alone first: the run's payload is then exactly the program's two stages. */
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    const nt_gfx_capture_view_t sources = run_close();
    const uint32_t source_bytes = sources.payload_bytes;
    TEST_ASSERT_GREATER_THAN_UINT32(0, source_bytes);

    run_open(s_storage, source_bytes + 128U, NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip, vi, large);
    sample_in_window_pass(pip, vi, tiny);
    const nt_gfx_capture_view_t view = run_next();
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_BUDGET, content(&view, large.id, 0)->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(0, content(&view, large.id, 0)->data.content.payload.bytes);
    assert_captured(content(&view, tiny.id, 0), s_storage, small, sizeof(small));

    /* A full gap still finds bytes it holds: the next snapshot references both sources again. */
    run_close();
    run_open(s_storage, source_bytes + 32U, NT_GFX_POINTS_STREAM_START);
    (void)run_next();
    const nt_gfx_capture_view_t again = run_close();
    uint32_t references = 0;
    for (uint32_t i = 0; i < again.count; i++) {
        const nt_gfx_event_t *e = &again.events[i];
        if (e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_PROGRAM && e->data.program.slot != 0) {
            TEST_ASSERT_NOT_EQUAL_UINT32(0, e->data.program.vertex_glsl.bytes);
            TEST_ASSERT_NOT_EQUAL_UINT32(0, e->data.program.fragment_glsl.bytes);
            references++;
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT32(0, references);
    TEST_ASSERT_EQUAL_UINT32(source_bytes, again.payload_bytes);
}

/* Storage of any alignment and odd blobs before a float read: earlier bytes keep their hashes. */
static void test_reads_land_after_odd_blobs_at_any_alignment(void) {
    float texels[16];
    for (uint32_t i = 0; i < 16; i++) {
        texels[i] = (float)i * 0.25F;
    }
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA32F, .data = texels});
    /* The program's sources (109 + 104 bytes) leave the payload at an odd length before the texture. */
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, "precision mediump float;uniform sampler2D tex;out vec4 color;void main(){color=texture(tex,vec2(0.5));} ");
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    for (uint32_t shift = 0; shift < 4; shift++) {
        uint8_t *storage = s_storage + shift;
        run_open(storage, 65536, NT_GFX_POINTS_STREAM_START);
        sample_in_window_pass(pip, vi, tex);
        const nt_gfx_capture_view_t view = run_close();
        assert_captured(content(&view, tex.id, 0), storage, texels, sizeof(texels));
        for (uint32_t i = 0; i < view.count; i++) {
            const nt_gfx_event_t *e = &view.events[i];
            if (e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_PROGRAM && e->data.program.fragment_glsl.bytes != 0) {
                const nt_gfx_payload_ref_t ref = e->data.program.fragment_glsl;
                TEST_ASSERT_EQUAL_HEX64(nt_hash64(storage + ref.offset, ref.bytes).value, ref.hash);
            }
        }
    }
}

/* Ten frames of a static scene read each sampled texture once and store each pass result once. */
static void test_a_static_run_reads_and_stores_once(void) {
    uint8_t data[(16 + 4 + 1) * 4];
    fill(data, sizeof(data), 7);
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data, .level_count = 3});
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
    uint32_t texture_reads = 0;
    uint32_t after_second = 0;
    for (uint32_t frame = 0; frame < 10; frame++) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {0.5F, 0.5F, 0.5F, 1.0F}});
        nt_gfx_end_pass();
        sample_in_window_pass(pip, vi, tex);
        const nt_gfx_capture_view_t view = frame < 9 ? run_next() : run_close();
        texture_reads += calls_in(&view, NT_GFX_GL_glGetTexImage);
        after_second = frame == 1 ? view.payload_bytes : after_second;
        if (frame > 1) {
            TEST_ASSERT_EQUAL_UINT32(after_second, view.payload_bytes);
        }
    }
    /* Three levels once, then the render target's one level at every pass end. */
    TEST_ASSERT_EQUAL_UINT32(3U + 10U, texture_reads);
}

/* Every uncompressed format reads its stored bytes; a compressed one its blocks, or UNSUPPORTED when the driver
 * decompressed them. */
static void test_native_formats_read_stored_bytes(void) {
    const struct {
        nt_texture_format_t format;
        bool uint_sampler;
        bool compressed;
    } k_formats[] = {
        {NT_TEXTURE_FORMAT_RGBA8, false, false},        {NT_TEXTURE_FORMAT_RGB8, false, false},  {NT_TEXTURE_FORMAT_RG8, false, false},     {NT_TEXTURE_FORMAT_R8, false, false},
        {NT_TEXTURE_FORMAT_SRGB8_ALPHA8, false, false}, {NT_TEXTURE_FORMAT_SRGB8, false, false}, {NT_TEXTURE_FORMAT_RGB9E5, false, false},  {NT_TEXTURE_FORMAT_RGBA16F, false, false},
        {NT_TEXTURE_FORMAT_RGBA32F, false, false},      {NT_TEXTURE_FORMAT_RG16UI, true, false}, {NT_TEXTURE_FORMAT_BC7_RGBA, false, true}, {NT_TEXTURE_FORMAT_ETC2_RGBA8, false, true},
    };
    const nt_pipeline_t float_pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_pipeline_t uint_pip = make_pipeline(k_vs_fullscreen, k_fs_sample_uint);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    const nt_gfx_gpu_caps_t *caps = nt_gfx_gpu_caps();
    for (uint32_t f = 0; f < sizeof(k_formats) / sizeof(k_formats[0]); f++) {
        const nt_texture_format_t format = k_formats[f].format;
        if ((format == NT_TEXTURE_FORMAT_BC7_RGBA && !caps->has_bc7) || (format == NT_TEXTURE_FORMAT_ETC2_RGBA8 && !caps->has_etc2)) {
            continue;
        }
        uint8_t data[8 * 8 * 16];
        const uint32_t bytes = (uint32_t)nt_texture_level_bytes(format, 8, 8);
        fill(data, bytes, (uint8_t)f);
        if (format == NT_TEXTURE_FORMAT_RGBA16F) { /* finite halves only: a NaN payload is not what this checks */
            for (uint32_t i = 1; i < bytes; i += 2) {
                data[i] &= 0x3BU;
            }
        }
        if (format == NT_TEXTURE_FORMAT_RGBA32F) {
            for (uint32_t i = 3; i < bytes; i += 4) {
                data[i] &= 0x3FU;
            }
        }
        const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 8, .height = 8, .format = format, .data = data});
        run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
        sample_in_window_pass(k_formats[f].uint_sampler ? uint_pip : float_pip, vi, tex);
        const nt_gfx_capture_view_t view = run_close();
        const nt_gfx_event_t *e = content(&view, tex.id, 0);
        if (k_formats[f].compressed && e->data.content.status == NT_GFX_CONTENT_UNSUPPORTED) {
            continue; /* the driver decompressed the blocks on upload */
        }
        assert_captured(e, s_storage, data, bytes);
        assert_text_round_trip(&view);
        nt_gfx_destroy_texture(tex);
    }
}

/* A window pass that loads reads the window color at stream start: the last frame's pixels at the window's extent. */
static void test_a_loading_window_pass_reads_the_window(void) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0.2F, 0.4F, 0.6F, 1.0F}, .clear_depth = 1.0F});
    nt_gfx_end_pass();
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.load_color = true, .clear_depth = 1.0F});
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t view = run_close();
    const uint32_t texels = g_nt_window.fb_width * g_nt_window.fb_height;
    uint8_t *expected = (uint8_t *)malloc((size_t)texels * 4U);
    TEST_ASSERT_NOT_NULL(expected);
    for (uint32_t i = 0; i < texels; i++) {
        memcpy(expected + ((size_t)i * 4U), (const uint8_t[4]){51, 102, 153, 255}, 4);
    }
    assert_captured(content_kind(&view, NT_GFX_OBJECT_NONE, 0, 0), s_storage, expected, texels * 4U);
    free(expected);
}

/* update_texture and update_buffer make the next stream start read the new bytes, not the run's cached ones. */
static void test_updates_are_read_again(void) {
    uint8_t texels[2][16];
    fill(texels[0], sizeof(texels[0]), 1);
    fill(texels[1], sizeof(texels[1]), 90);
    const float positions[2][6] = {{-1.0F, -1.0F, 3.0F, -1.0F, -1.0F, 3.0F}, {-1.0F, -1.0F, 1.0F, -1.0F, -1.0F, 1.0F}};
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = texels[0]});
    const nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .data = positions[0], .size = sizeof(positions[0])});
    const nt_vertex_input_t vi =
        nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){.layout = {.attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 2}}, .attr_count = 1, .stride = 8}, .vertex_buffer = vbo});
    const nt_pipeline_t pip = make_pipeline("layout(location=0) in vec2 pos; void main(){gl_Position=vec4(pos,0.0,1.0);}", k_fs_sample);
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    for (uint32_t frame = 0; frame < 2; frame++) {
        if (frame == 1) {
            nt_gfx_update_texture(tex, 0, 0, 2, 2, texels[1]);
            nt_gfx_update_buffer(vbo, 0, positions[1], sizeof(positions[1]));
        }
        sample_in_window_pass(pip, vi, tex);
        const nt_gfx_capture_view_t view = frame == 0 ? run_next() : run_close();
        assert_captured(content(&view, tex.id, 0), s_storage, texels[frame], sizeof(texels[frame]));
        assert_captured(content_kind(&view, NT_GFX_OBJECT_BUFFER, vbo.id, 0), s_storage, positions[frame], sizeof(positions[frame]));
    }
}

/* A pass-end read with no discard after it is the target's cached bytes: the next frame samples it without a read. */
static void test_a_pass_end_read_renews_the_cache(void) {
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {0.0F, 1.0F, 0.0F, 1.0F}});
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t one = run_next();
    sample_in_window_pass(pip, vi, color);
    const nt_gfx_capture_view_t two = run_close();
    const nt_gfx_event_t *pass_end = content(&one, color.id, 1);
    const uint32_t at = content_at(&two, color.id, 0);
    TEST_ASSERT_LESS_THAN_UINT32(two.count, at);
    TEST_ASSERT_EQUAL_UINT32(0, calls_under(&two, at, NT_GFX_GL_glGetTexImage));
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, two.events[at].data.content.status);
    TEST_ASSERT_EQUAL_UINT32(pass_end->data.content.payload.offset, two.events[at].data.content.payload.offset);
    TEST_ASSERT_EQUAL_UINT32(pass_end->data.content.payload.bytes, two.events[at].data.content.payload.bytes);
}

/* No record, no read: a frame out of records reads nothing into the payload. */
static void test_no_record_no_read(void) {
    nt_gfx_shutdown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 8;
    desc.capture_string_capacity = 256;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame();
    uint8_t data[16];
    fill(data, sizeof(data), 2);
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .load_color = true});
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t view = run_close();
    TEST_ASSERT_TRUE(view.overflow);
    TEST_ASSERT_EQUAL_UINT32(view.count, content_at(&view, color.id, 0));
    TEST_ASSERT_EQUAL_UINT32(0, view.payload_bytes);
}
#else
void setUp(void) {}
void tearDown(void) {}
#endif

int main(void) {
    /* One hidden window and GL context serve every test; setUp/tearDown reset only engine state. */
    if (!glfwInit()) {
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window = (nt_window_t){.max_dpr = 1.0F, .width = 16, .height = 16};
    nt_window_init();
    UNITY_BEGIN();
#if NT_GFX_CAPTURE_ENABLED
    RUN_TEST(test_texture_levels_read_exactly);
    RUN_TEST(test_the_first_access_decides);
    RUN_TEST(test_pass_ends_read_before_discard);
    RUN_TEST(test_depth_formats_read_stored_units);
    RUN_TEST(test_a_new_texture_in_a_cached_slot_is_read);
    RUN_TEST(test_buffers_and_frame_storage_match_the_draws);
    RUN_TEST(test_a_written_target_is_read_again);
    RUN_TEST(test_reads_leave_the_game_calls_unchanged);
    RUN_TEST(test_a_replay_frame_leaves_rendering_unchanged);
    RUN_TEST(test_budget_leaves_contents_out_one_by_one);
    RUN_TEST(test_reads_land_after_odd_blobs_at_any_alignment);
    RUN_TEST(test_a_static_run_reads_and_stores_once);
    RUN_TEST(test_native_formats_read_stored_bytes);
    RUN_TEST(test_a_loading_window_pass_reads_the_window);
    RUN_TEST(test_updates_are_read_again);
    RUN_TEST(test_a_pass_end_read_renews_the_cache);
    RUN_TEST(test_no_record_no_read);
#endif
    const int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
