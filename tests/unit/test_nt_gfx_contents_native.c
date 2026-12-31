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
 * answers instead, and that a replay frame leaves rendering untouched (see render architecture, Resource contents). */

#if NT_GFX_CAPTURE_ENABLED
static _Alignas(16) uint8_t s_storage[1U << 20];

static const char *const k_vs_fullscreen = "void main(){vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";
static const char *const k_fs_sample = "precision mediump float; uniform sampler2D tex; out vec4 color; void main(){color=texture(tex,vec2(0.5));}";
static const char *const k_fs_sample_uint = "precision mediump float; precision mediump usampler2D; uniform usampler2D tex; out vec4 color; void main(){color=vec4(texture(tex,vec2(0.5)));}";
static const char *const k_fs_sample_array = "precision mediump float; uniform mediump sampler2DArray tex; out vec4 color; void main(){color=texture(tex,vec3(0.5,0.5,1.0));}";

void setUp(void) {
    memset(s_storage, 0xCD, sizeof(s_storage)); /* a read that writes nothing finds no earlier test's bytes */
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 8192;
    desc.capture_string_capacity = 16384;
    desc.frame_capacity[NT_GFX_FRAME_UNIFORM] = 4096;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
}

void tearDown(void) { nt_gfx_shutdown(); }

// #region helpers
static nt_pipeline_t make_pipeline(const char *vs_source, const char *fs_source) {
    const nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = vs_source});
    const nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = fs_source});
    const nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.vertex_shader = vs, .fragment_shader = fs});
    nt_test_gfx_link_wait(pipeline, g_nt_window.fb_width, g_nt_window.fb_height);
    return pipeline;
}

/* The open frame ends; the next begin_frame opens the run's first frame. */
static void run_open(void *storage, uint32_t capacity, nt_gfx_points_t points) {
    nt_gfx_capture_replay_begin(storage, capacity, points);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
}

/* Publishes the run frame recording now and opens the next. */
static nt_gfx_capture_view_t run_next(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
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

/* The index of the nth CONTENT record of object (0: the window color), or count. Handles of different kinds can be
 * equal numbers: a record matches by kind and handle. */
static uint32_t content_of(const nt_gfx_capture_view_t *v, nt_gfx_object_kind_t kind, uint32_t object, uint32_t nth) {
    for (uint32_t i = 0; i < v->count; i++) {
        const nt_gfx_event_t *e = &v->events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == (uint8_t)kind && e->object == object && !e->data.content.depth && nth-- == 0) {
            return i;
        }
    }
    return v->count;
}

static const nt_gfx_event_t *content(const nt_gfx_capture_view_t *v, nt_gfx_object_kind_t kind, uint32_t object, uint32_t nth) {
    const uint32_t i = content_of(v, kind, object, nth);
    TEST_ASSERT_LESS_THAN_UINT32_MESSAGE(v->count, i, "no such CONTENT record");
    return &v->events[i];
}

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
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_POINTS_STREAM_START, view.points);
    const nt_gfx_event_t *e = content(&view, NT_GFX_OBJECT_TEXTURE, color.id, 0);
    assert_captured(e, s_storage, data, sizeof(data));
    /* Stream-start reads are end_frame's work: link 0, inside the execution range. STREAM_START reads no pass end. */
    TEST_ASSERT_EQUAL_UINT32(0, e->link);
    TEST_ASSERT_TRUE(e >= view.events + view.execute_begin && e < view.events + view.execute_end);
    for (uint32_t i = 0; i < view.count; i++) {
        TEST_ASSERT_FALSE(view.events[i].kind == NT_GFX_EVENT_OP && view.events[i].operation == NT_GFX_OP_CONTENT && view.events[i].link != 0);
    }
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
    const nt_gfx_event_t *first = content(&view, NT_GFX_OBJECT_TEXTURE, color.id, 0);
    TEST_ASSERT_EQUAL_UINT32(0, first->link);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_SKIPPED_CLEARED, first->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(0, first->data.content.payload.bytes);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_SKIPPED_CLEARED, content(&view, NT_GFX_OBJECT_TEXTURE, depth.id, 0)->data.content.status);

    uint8_t red[64];
    uint8_t green[64];
    for (uint32_t i = 0; i < 16; i++) {
        memcpy(red + ((size_t)i * 4U), (const uint8_t[4]){255, 0, 0, 255}, 4);
        memcpy(green + ((size_t)i * 4U), (const uint8_t[4]){0, 255, 0, 255}, 4);
    }
    const nt_gfx_event_t *pass1 = content(&view, NT_GFX_OBJECT_TEXTURE, color.id, 1);
    const nt_gfx_event_t *pass2 = content(&view, NT_GFX_OBJECT_TEXTURE, color.id, 2);
    assert_captured(pass1, s_storage, red, sizeof(red));
    assert_captured(pass2, s_storage, green, sizeof(green));
    /* The point is the END_PASS request. */
    TEST_ASSERT_NOT_EQUAL_UINT32(0, pass1->link);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_OP_END_PASS, view.events[pass1->link - 1U].operation);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_OP_END_PASS, view.events[pass2->link - 1U].operation);
    TEST_ASSERT_NOT_EQUAL_UINT32(pass1->link, pass2->link);
    /* The read precedes the invalidate under the same END_PASS, when the driver has one. */
    const uint32_t read_at = content_of(&view, NT_GFX_OBJECT_TEXTURE, color.id, 2);
    for (uint32_t i = 0; i < view.count; i++) {
        if (view.events[i].kind == NT_GFX_EVENT_BACKEND && view.events[i].detail == NT_GFX_GL_glInvalidateFramebuffer && view.events[i].link == pass2->link) {
            TEST_ASSERT_GREATER_THAN_UINT32(read_at, i);
        }
    }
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
        const nt_gfx_event_t *end = content(&view, NT_GFX_OBJECT_TEXTURE, depth.id, 1);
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
        } else { /* DEPTH24: normalized 32-bit units, the top 24 bits hold the depth */
            uint32_t unit = 0;
            memcpy(&unit, first, sizeof(unit));
            TEST_ASSERT_UINT32_WITHIN(1U, 4194304U, unit >> 8);
        }
        /* A new run has no cache: a load reads the storage through glGetTexImage. */
        run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .load_depth = true});
        nt_gfx_end_pass();
        view = run_close();
        const uint32_t at = content_of(&view, NT_GFX_OBJECT_TEXTURE, depth.id, 0);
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
    assert_captured(content(&one, NT_GFX_OBJECT_TEXTURE, first.id, 0), s_storage, a, sizeof(a));
    nt_gfx_destroy_texture(first);
    const nt_texture_t second = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = b});
    TEST_ASSERT_EQUAL_UINT32(nt_pool_slot_index(first.id), nt_pool_slot_index(second.id));
    sample_in_window_pass(pip, vi, second);
    const nt_gfx_capture_view_t two = run_close();
    assert_captured(content(&two, NT_GFX_OBJECT_TEXTURE, second.id, 0), s_storage, b, sizeof(b));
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
        assert_captured(content(v, NT_GFX_OBJECT_BUFFER, vbo.id, 0), s_storage, positions, sizeof(positions));
        assert_captured(content(v, NT_GFX_OBJECT_BUFFER, ibo.id, 0), s_storage, indices, sizeof(indices));
        assert_captured(content(v, NT_GFX_OBJECT_BUFFER, inst.id, 0), s_storage, instances, sizeof(instances));
        /* The uniform frame storage holds the block at the offset its UBO request names. */
        uint32_t ubo = v->count;
        for (uint32_t i = 0; i < v->count && ubo == v->count; i++) {
            ubo = v->events[i].kind == NT_GFX_EVENT_OP && v->events[i].operation == NT_GFX_OP_UBO ? i : ubo;
        }
        TEST_ASSERT_LESS_THAN_UINT32(v->count, ubo);
        const nt_gfx_event_t *storage = content(v, NT_GFX_OBJECT_BUFFER, v->events[ubo].object, 0);
        TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, storage->data.content.status);
        TEST_ASSERT_EQUAL_MEMORY(tints[frame], s_storage + storage->data.content.payload.offset + v->events[ubo].data.ubo.offset, sizeof(tints[frame]));
    }
    /* Nothing wrote the buffers: the second frame references the first frame's bytes without reading. */
    TEST_ASSERT_EQUAL_UINT32(content(&views[0], NT_GFX_OBJECT_BUFFER, vbo.id, 0)->data.content.payload.offset, content(&views[1], NT_GFX_OBJECT_BUFFER, vbo.id, 0)->data.content.payload.offset);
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
        assert_captured(content(&one, NT_GFX_OBJECT_TEXTURE, color.id, 0), s_storage, blue, sizeof(blue));
        sample_in_window_pass(pip, vi, color);
        const nt_gfx_capture_view_t two = run_close();
        const uint32_t at = content_of(&two, NT_GFX_OBJECT_TEXTURE, color.id, 0);
        TEST_ASSERT_LESS_THAN_UINT32(two.count, at);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, calls_under(&two, at, NT_GFX_GL_glGetTexImage), "the written texture is read again");
        if (p == 0) {
            assert_captured(&two.events[at], s_storage, green, sizeof(green));
        }
        nt_gfx_destroy_render_target(rt);
        nt_gfx_destroy_texture(color);
    }
}

/* Reads give the active texture unit back: the game's requests issue as many glActiveTexture calls as a trace frame. */
static void test_reads_leave_the_game_unit_switches_unchanged(void) {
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
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    }
    const uint32_t trace = game_calls((const nt_gfx_capture_view_t[]){nt_gfx_capture_read()}, NT_GFX_GL_glActiveTexture);
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip, vi, a);
    sample_in_window_pass(pip, vi, b);
    const nt_gfx_capture_view_t replay = run_close();
    TEST_ASSERT_GREATER_THAN_UINT32(0, calls_in(&replay, NT_GFX_GL_glGetTexImage));
    TEST_ASSERT_EQUAL_UINT32(trace, game_calls(&replay, NT_GFX_GL_glActiveTexture));
}

/* A replay frame restores the GL state its reads change and leaves its own and the next frame's pixels as they were. */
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
            nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
            nt_gfx_capture_replay_end();
        }
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {0.2F, 0.4F, 0.6F, 1.0F}});
        nt_gfx_end_pass();
        sample_in_window_pass(pip, vi, tex);
        nt_gfx_end_frame();
        TEST_ASSERT_TRUE(nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, 16, 16, pixels[frame], sizeof(pixels[frame])));
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    }
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_POINTS_EVERY_PASS, view.points);
    TEST_ASSERT_LESS_THAN_UINT32(view.count, content_of(&view, NT_GFX_OBJECT_TEXTURE, color.id, 0));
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
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_BUDGET, content(&view, NT_GFX_OBJECT_TEXTURE, large.id, 0)->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(0, content(&view, NT_GFX_OBJECT_TEXTURE, large.id, 0)->data.content.payload.bytes);
    assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, tiny.id, 0), s_storage, small, sizeof(small));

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
        assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, tex.id, 0), storage, texels, sizeof(texels));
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
    uint32_t after_first = 0;
    for (uint32_t frame = 0; frame < 10; frame++) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {0.5F, 0.5F, 0.5F, 1.0F}});
        nt_gfx_end_pass();
        sample_in_window_pass(pip, vi, tex);
        const nt_gfx_capture_view_t view = frame < 9 ? run_next() : run_close();
        if (frame == 0) { /* every level, back to back, exactly as created */
            assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, tex.id, 0), s_storage, data, sizeof(data));
        }
        texture_reads += calls_in(&view, NT_GFX_GL_glGetTexImage);
        after_first = frame == 0 ? view.payload_bytes : after_first;
        TEST_ASSERT_EQUAL_UINT32(after_first, view.payload_bytes);
    }
    /* Three levels once, then the render target's one level at every pass end. */
    TEST_ASSERT_EQUAL_UINT32(3U + 10U, texture_reads);
}

/* Every uncompressed format reads its stored bytes; a compressed one its blocks; ETC2 may read UNSUPPORTED
 * where a desktop driver decompressed it. */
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
        const uint16_t side = k_formats[f].compressed ? 8 : 5; /* 5-texel RGB8, SRGB8, RG8 and R8 rows are not 4-byte multiples */
        _Alignas(float) uint8_t data[8 * 8 * 16];
        const uint32_t bytes = (uint32_t)nt_texture_level_bytes(format, side, side);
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
        const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = side, .height = side, .format = format, .data = data});
        run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
        sample_in_window_pass(k_formats[f].uint_sampler ? uint_pip : float_pip, vi, tex);
        const nt_gfx_capture_view_t view = run_close();
        const nt_gfx_event_t *e = content(&view, NT_GFX_OBJECT_TEXTURE, tex.id, 0);
        if (format == NT_TEXTURE_FORMAT_ETC2_RGBA8 && e->data.content.status == NT_GFX_CONTENT_UNSUPPORTED) {
            continue; /* a desktop driver decompressed the blocks on upload */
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
    assert_captured(content(&view, NT_GFX_OBJECT_NONE, 0, 0), s_storage, expected, texels * 4U);
    free(expected);
}

/* A window pass end reads the window depth after its color, as the device holds it: one read of the whole window,
 * rows bottom-up without padding. A scissored clear makes the image asymmetric. */
static void test_a_window_pass_end_reads_the_window_depth(void) {
    const uint32_t width = g_nt_window.fb_width;
    const uint32_t height = g_nt_window.fb_height;
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_set_scissor(0, (int)height - 2, 3, 2); /* the window's bottom-left corner: the first three texels of the first two stored rows */
    nt_gfx_clear(&(nt_clear_desc_t){.clear_depth = 0.0F, .depth = true});
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t view = run_close();
    uint32_t bits = 0;
    uint32_t color = view.count;
    uint32_t depth = view.count;
    for (uint32_t i = 0; i < view.count; i++) {
        const nt_gfx_event_t *e = &view.events[i];
        if (e->kind == NT_GFX_EVENT_INITIAL && e->operation == NT_GFX_OP_STATE && e->detail == NT_GFX_INITIAL_BACKEND) {
            bits = e->data.backend_state.window_depth;
        }
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == NT_GFX_OBJECT_NONE && e->link != 0) {
            TEST_ASSERT_EQUAL_UINT32(view.count, e->data.content.depth ? depth : color); /* one of each */
            color = e->data.content.depth ? color : i;
            depth = e->data.content.depth ? i : depth;
        }
    }
    TEST_ASSERT_NOT_EQUAL_UINT32(0, bits); /* the test window has a depth buffer */
    TEST_ASSERT_LESS_THAN_UINT32(depth, color);
    TEST_ASSERT_LESS_THAN_UINT32(view.count, depth);
    TEST_ASSERT_EQUAL_UINT32(view.events[color].link, view.events[depth].link);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_OP_END_PASS, view.events[view.events[depth].link - 1U].operation);
    const uint32_t texel = 4; /* normalized uint32 whatever the depth bits */
    const uint32_t bytes = width * height * texel;
    uint8_t *expected = (uint8_t *)malloc(bytes);
    TEST_ASSERT_NOT_NULL(expected);
    memset(expected, 0xFF, bytes); /* depth 1 is every bit set in either unit */
    for (uint32_t row = 0; row < 2; row++) {
        memset(expected + ((size_t)row * width * texel), 0, (size_t)3 * texel);
    }
    assert_captured(&view.events[depth], s_storage, expected, bytes);
    free(expected);
    TEST_ASSERT_EQUAL_UINT32(1, calls_under(&view, depth, NT_GFX_GL_glReadPixels));
    assert_text_round_trip(&view);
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
            nt_gfx_update_texture(tex, (nt_texture_rect_t){.w = 2, .h = 2}, texels[1]);
            nt_gfx_update_buffer(vbo, 0, positions[1], sizeof(positions[1]));
        }
        sample_in_window_pass(pip, vi, tex);
        const nt_gfx_capture_view_t view = frame == 0 ? run_next() : run_close();
        assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, tex.id, 0), s_storage, texels[frame], sizeof(texels[frame]));
        assert_captured(content(&view, NT_GFX_OBJECT_BUFFER, vbo.id, 0), s_storage, positions[frame], sizeof(positions[frame]));
    }
}

/* An empty chain takes whole-level and sub-rectangle writes; the stream start reads every level back as written.
 * RGB8 at 10x4: the rows of levels 0 and 1 are not 4-byte multiples, and the last level's height clamps at 1. */
static void test_per_level_writes_are_read_back(void) {
    enum { LEVELS = 4, TEXELS = (10 * 4) + (5 * 2) + 2 + 1 };
    static const uint16_t k_extents[LEVELS][2] = {{10, 4}, {5, 2}, {2, 1}, {1, 1}};
    uint8_t expected[TEXELS * 3];
    uint8_t patch[2 * 3];
    fill(expected, sizeof(expected), 3);
    fill(patch, sizeof(patch), 77);
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 10, .height = 4, .format = NT_TEXTURE_FORMAT_RGB8, .level_count = LEVELS});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    const uint8_t *level_texels = expected;
    for (uint32_t level = 0; level < LEVELS; level++) {
        nt_gfx_update_texture(tex, (nt_texture_rect_t){.level = (uint8_t)level, .w = k_extents[level][0], .h = k_extents[level][1]}, level_texels);
        level_texels += (size_t)k_extents[level][0] * k_extents[level][1] * 3U;
    }
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    nt_gfx_update_texture(tex, (nt_texture_rect_t){.level = 1, .x = 3, .y = 1, .w = 2, .h = 1}, patch); /* the end of level 1's second row */
    memcpy(expected + ((size_t)((10 * 4) + 5 + 3) * 3U), patch, sizeof(patch));
    sample_in_window_pass(pip, vi, tex);
    const nt_gfx_capture_view_t view = run_close();
    assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, tex.id, 0), s_storage, expected, sizeof(expected));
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
    const nt_gfx_event_t *pass_end = content(&one, NT_GFX_OBJECT_TEXTURE, color.id, 1);
    const uint32_t at = content_of(&two, NT_GFX_OBJECT_TEXTURE, color.id, 0);
    TEST_ASSERT_LESS_THAN_UINT32(two.count, at);
    TEST_ASSERT_EQUAL_UINT32(0, calls_under(&two, at, NT_GFX_GL_glGetTexImage));
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, two.events[at].data.content.status);
    TEST_ASSERT_EQUAL_UINT32(pass_end->data.content.payload.offset, two.events[at].data.content.payload.offset);
    TEST_ASSERT_EQUAL_UINT32(pass_end->data.content.payload.bytes, two.events[at].data.content.payload.bytes);
}

/* A run inherits what each target of a unit holds: the stream start names what GL has on the unit's 2D target and,
 * under its own type, on the array target beside it. A unit with no array has its 2D record alone. */
static void test_a_run_inherits_a_binding_per_texture_type(void) {
    uint8_t data[2 * 4];
    fill(data, sizeof(data), 9);
    const nt_texture_t flat = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data});
    const nt_texture_t array = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data, .type = NT_TEXTURE_2D_ARRAY, .layers = 2});
    const nt_pipeline_t pip_flat = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_pipeline_t pip_array = make_pipeline(k_vs_fullscreen, k_fs_sample_array);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    sample_in_window_pass(pip_flat, vi, flat);
    sample_in_window_pass(pip_array, vi, array);
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip_array, vi, array);
    const nt_gfx_capture_view_t view = run_close();
    uint32_t inherited[2] = {0, 0}; /* unit 0, by texture type */
    uint32_t inherited_sampler[2] = {0, 0};
    uint32_t records = 0;
    for (uint32_t i = 0; i < view.count; i++) {
        const nt_gfx_event_t *e = &view.events[i];
        if (e->kind == NT_GFX_EVENT_INITIAL && e->operation == NT_GFX_OP_TEXTURE) {
            records++;
            if (e->data.texture_unit.unit == 0) {
                inherited[e->data.texture_unit.texture_type] = e->data.texture_unit.texture;
                inherited_sampler[e->data.texture_unit.texture_type] = e->data.texture_unit.sampler;
            }
        }
    }
    GLint active = 0;
    GLint bound[2] = {0, 0}; /* what GL holds on unit 0, by texture type */
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound[NT_TEXTURE_2D]);
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &bound[NT_TEXTURE_2D_ARRAY]);
    glActiveTexture((GLenum)active);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_MAX_TEXTURE_SLOTS + 1U, records);
    TEST_ASSERT_NOT_EQUAL_INT(0, bound[NT_TEXTURE_2D]);
    TEST_ASSERT_NOT_EQUAL_INT(0, bound[NT_TEXTURE_2D_ARRAY]);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)bound[NT_TEXTURE_2D], inherited[NT_TEXTURE_2D]);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)bound[NT_TEXTURE_2D_ARRAY], inherited[NT_TEXTURE_2D_ARRAY]);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, inherited_sampler[NT_TEXTURE_2D]);
    TEST_ASSERT_EQUAL_UINT32(inherited_sampler[NT_TEXTURE_2D], inherited_sampler[NT_TEXTURE_2D_ARRAY]);
    assert_text_round_trip(&view);
}

/* An array's contents are not read: its record says so and no read call follows it. The program's sampler record
 * names the array type, and the layer write's eleven arguments format and parse back. */
static void test_an_array_texture_reads_as_unsupported(void) {
    uint8_t data[2 * 4];
    fill(data, sizeof(data), 5);
    const nt_texture_t array = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA8, .data = data, .type = NT_TEXTURE_2D_ARRAY, .layers = 2});
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample_array);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    nt_gfx_update_texture(array, (nt_texture_rect_t){.layer = 1, .w = 1, .h = 1}, data);
    sample_in_window_pass(pip, vi, array);
    const nt_gfx_capture_view_t view = run_close();
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_UNSUPPORTED, content(&view, NT_GFX_OBJECT_TEXTURE, array.id, 0)->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(0, calls_in(&view, NT_GFX_GL_glGetTexImage));
    TEST_ASSERT_EQUAL_UINT32(1, calls_in(&view, NT_GFX_GL_glTexSubImage3D));
    uint32_t array_samplers = 0;
    for (uint32_t i = 0; i < view.count; i++) {
        const nt_gfx_event_t *e = &view.events[i];
        if (e->kind == NT_GFX_EVENT_INITIAL && e->operation == NT_GFX_OP_SAMPLER && e->data.program_sampler.texture_type == NT_TEXTURE_2D_ARRAY) {
            array_samplers++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1, array_samplers);
    assert_text_round_trip(&view);
}

/* Multisampled storage is never read; the resolve target's textures are recorded after the blit, read again after each
 * resolve. */
static void test_a_resolve_records_its_texture_after_the_blit(void) {
    if ((g_nt_gfx.gpu_caps.sample_counts[NT_TEXTURE_FORMAT_RGBA8] & g_nt_gfx.gpu_caps.sample_counts[NT_TEXTURE_FORMAT_DEPTH24] & 4U) == 0) {
        TEST_IGNORE_MESSAGE("the driver reports no exact 4x");
    }
    const nt_texture_t msaa = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .samples = 4});
    const nt_texture_t msaa_depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_DEPTH24, .samples = 4});
    const nt_texture_t resolved = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_texture_t resolved_depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_DEPTH24});
    const nt_render_target_t resolve_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = resolved, .depth = resolved_depth});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = msaa, .depth = msaa_depth});
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_EVERY_PASS);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {1.0F, 0.0F, 0.0F, 1.0F}, .discard_color = true, .resolve_target = resolve_rt});
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {0.0F, 1.0F, 0.0F, 1.0F}, .clear_depth = 1.0F, .resolve_target = resolve_rt});
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t view = run_close();

    uint32_t unsupported = 0;
    for (uint32_t nth = 0; content_of(&view, NT_GFX_OBJECT_TEXTURE, msaa.id, nth) < view.count; nth++) {
        const uint32_t status = content(&view, NT_GFX_OBJECT_TEXTURE, msaa.id, nth)->data.content.status;
        TEST_ASSERT_NOT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, status);
        unsupported += status == NT_GFX_CONTENT_UNSUPPORTED;
    }
    TEST_ASSERT_GREATER_THAN_UINT32(0, unsupported);

    /* The first access is the resolve, which writes the whole texture. */
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_SKIPPED_CLEARED, content(&view, NT_GFX_OBJECT_TEXTURE, resolved.id, 0)->data.content.status);
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_SKIPPED_CLEARED, content(&view, NT_GFX_OBJECT_TEXTURE, resolved_depth.id, 0)->data.content.status);
    uint8_t red[64];
    uint8_t green[64];
    const uint8_t near_depth[64] = {0};
    uint8_t far_depth[64];
    memset(far_depth, 0xFF, sizeof(far_depth));
    for (uint32_t i = 0; i < 16; i++) {
        memcpy(red + ((size_t)i * 4U), (const uint8_t[4]){255, 0, 0, 255}, 4);
        memcpy(green + ((size_t)i * 4U), (const uint8_t[4]){0, 255, 0, 255}, 4);
    }
    const uint32_t first_at = content_of(&view, NT_GFX_OBJECT_TEXTURE, resolved.id, 1);
    const nt_gfx_event_t *first = content(&view, NT_GFX_OBJECT_TEXTURE, resolved.id, 1);
    assert_captured(first, s_storage, red, sizeof(red));
    assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, resolved.id, 2), s_storage, green, sizeof(green));
    assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, resolved_depth.id, 1), s_storage, near_depth, sizeof(near_depth));
    assert_captured(content(&view, NT_GFX_OBJECT_TEXTURE, resolved_depth.id, 2), s_storage, far_depth, sizeof(far_depth));
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_OP_END_PASS, view.events[first->link - 1U].operation);
    uint32_t blits = 0;
    for (uint32_t i = 0; i < view.count; i++) {
        if (view.events[i].kind == NT_GFX_EVENT_BACKEND && view.events[i].detail == NT_GFX_GL_glBlitFramebuffer && view.events[i].link == first->link) {
            TEST_ASSERT_LESS_THAN_UINT32(first_at, i);
            blits++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1, blits);
    assert_text_round_trip(&view);
}

/* Without pass-end reads a resolve still drops its textures from the run cache. */
static void test_a_resolved_target_is_read_again(void) {
    if ((g_nt_gfx.gpu_caps.sample_counts[NT_TEXTURE_FORMAT_RGBA8] & g_nt_gfx.gpu_caps.sample_counts[NT_TEXTURE_FORMAT_DEPTH24] & 4U) == 0) {
        TEST_IGNORE_MESSAGE("the driver reports no exact 4x");
    }
    const nt_pipeline_t pip = make_pipeline(k_vs_fullscreen, k_fs_sample);
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    nt_texture_t textures[2][2]; /* [resolved][color, depth] */
    nt_render_target_t targets[2];
    for (uint32_t i = 0; i < 2; i++) {
        const uint8_t samples = i == 0 ? 4 : 1;
        textures[i][0] = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .samples = samples});
        textures[i][1] = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_DEPTH24, .samples = samples});
        targets[i] = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = textures[i][0], .depth = textures[i][1]});
    }
    uint8_t before[64];
    memset(before, 0xFF, sizeof(before));
    const uint8_t after[64] = {0};
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = targets[1], .clear_color = {1.0F, 1.0F, 1.0F, 1.0F}, .clear_depth = 1.0F});
    nt_gfx_end_pass();
    run_open(s_storage, sizeof(s_storage), NT_GFX_POINTS_STREAM_START);
    sample_in_window_pass(pip, vi, textures[1][0]);
    sample_in_window_pass(pip, vi, textures[1][1]);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = targets[0], .resolve_target = targets[1]}); /* clears both to 0 */
    nt_gfx_end_pass();
    const nt_gfx_capture_view_t first = run_next();
    for (uint32_t a = 0; a < 2; a++) {
        assert_captured(content(&first, NT_GFX_OBJECT_TEXTURE, textures[1][a].id, 0), s_storage, before, sizeof(before));
        sample_in_window_pass(pip, vi, textures[1][a]);
    }
    const nt_gfx_capture_view_t second = run_close();
    for (uint32_t a = 0; a < 2; a++) {
        assert_captured(content(&second, NT_GFX_OBJECT_TEXTURE, textures[1][a].id, 0), s_storage, after, sizeof(after));
    }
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
    RUN_TEST(test_the_first_access_decides);
    RUN_TEST(test_pass_ends_read_before_discard);
    RUN_TEST(test_depth_formats_read_stored_units);
    RUN_TEST(test_a_new_texture_in_a_cached_slot_is_read);
    RUN_TEST(test_buffers_and_frame_storage_match_the_draws);
    RUN_TEST(test_a_written_target_is_read_again);
    RUN_TEST(test_reads_leave_the_game_unit_switches_unchanged);
    RUN_TEST(test_a_replay_frame_leaves_rendering_unchanged);
    RUN_TEST(test_budget_leaves_contents_out_one_by_one);
    RUN_TEST(test_reads_land_after_odd_blobs_at_any_alignment);
    RUN_TEST(test_a_static_run_reads_and_stores_once);
    RUN_TEST(test_native_formats_read_stored_bytes);
    RUN_TEST(test_a_loading_window_pass_reads_the_window);
    RUN_TEST(test_a_window_pass_end_reads_the_window_depth);
    RUN_TEST(test_updates_are_read_again);
    RUN_TEST(test_per_level_writes_are_read_back);
    RUN_TEST(test_a_pass_end_read_renews_the_cache);
    RUN_TEST(test_a_run_inherits_a_binding_per_texture_type);
    RUN_TEST(test_an_array_texture_reads_as_unsupported);
    RUN_TEST(test_a_resolve_records_its_texture_after_the_blit);
    RUN_TEST(test_a_resolved_target_is_read_again);
#endif
    const int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
