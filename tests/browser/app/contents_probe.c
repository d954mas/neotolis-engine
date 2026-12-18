#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "nt_texture_format.h"
#include "window/nt_window.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define NT_TEST_KEEPALIVE EMSCRIPTEN_KEEPALIVE
#else
#define NT_TEST_KEEPALIVE
#endif

/* WebGL2 proof of replay-frame resource contents: what readPixels returns narrows exactly to each stored
 * layout, formats WebGL2 cannot read report UNSUPPORTED, the replay frame leaves the next frame's pixels
 * unchanged, a loss before execution reports LOST, and a mip chain read gets the room it needs (see render
 * architecture, Resource contents). */

uint32_t nt_test_contents_probe(void);
uint32_t nt_test_contents_lost_probe(void);
uint32_t nt_test_contents_budget_probe(void);
uint32_t nt_test_contents_array_probe(void);
double nt_test_contents_value(int index);

#define CONTENTS_NOT_READY 0x80000000U  /* programs still linking: the spec polls again */
#define CONTENTS_NO_CAPTURE 0x40000000U /* a build without capture records nothing */

/* Result slots the spec reads: 1 = CAPTURED with the expected bytes, negative otherwise (see verdict); SAME_PIXELS 1 equal,
 * -1 different; 0 = the case did not run. The WINDOW_*_BITS and WINDOW_SAMPLES slots hold the snapshot's window
 * format instead, -1 without a backend state record. */
enum {
    CONTENTS_RGBA8_LEVELS,
    CONTENTS_RGB8,
    CONTENTS_RG8,
    CONTENTS_R8,
    CONTENTS_SRGB8_ALPHA8,
    CONTENTS_RG16UI,
    CONTENTS_RGBA16F,
    CONTENTS_SRGB8,
    CONTENTS_COMPRESSED,
    CONTENTS_DEPTH_PASS_END,
    CONTENTS_HALF_PASS_END,
    CONTENTS_VERTEX_BUFFER,
    CONTENTS_INDEX_BUFFER,
    CONTENTS_WINDOW_PASS_END,
    CONTENTS_SAME_PIXELS,
    CONTENTS_RGBA8_PASS_END,
    CONTENTS_WINDOW_DEPTH_PASS_END,
    CONTENTS_WINDOW_ALPHA_BITS,
    CONTENTS_WINDOW_DEPTH_BITS,
    CONTENTS_WINDOW_SAMPLES,
    CONTENTS_COUNT,
};

static double s_values[CONTENTS_COUNT];

NT_TEST_KEEPALIVE double nt_test_contents_value(int index) { return index >= 0 && index < CONTENTS_COUNT ? s_values[index] : -1000.0; }

static const char *const k_vs_fullscreen = "void main(){vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";

static nt_program_t make_program(const char *vs_source, const char *fs_source) {
    const nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = vs_source});
    const nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = fs_source});
    const nt_program_t program = nt_gfx_make_program(vs, fs, "contents_probe");
    nt_gfx_destroy_shader(vs);
    nt_gfx_destroy_shader(fs);
    return program;
}

/* A window pass that samples tex: binding it is the access the stream starts from. */
static void sample_in_window_pass(nt_pipeline_t pip, nt_vertex_input_t vi, nt_texture_t tex) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pip);
    nt_gfx_bind_vertex_input(vi);
    const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("tex"), .texture = tex};
    nt_gfx_apply_texture_bindings(&binding, 1);
    nt_gfx_draw(0, 3);
    nt_gfx_end_pass();
}

static nt_program_t s_array_program;

static bool array_program_ready(void) {
    if (s_array_program.id == 0) {
        /* Window pixel (px, py) shows one texel of a two-layer 4x2 array: layer min(px / 4, 1), column px % 4; rows 0 and 1
         * show level 0, the rows above show row 0 of level 1 at half the column. */
        s_array_program = make_program(k_vs_fullscreen, "precision mediump float; uniform mediump sampler2DArray tex; out vec4 color; void main(){ivec2 p=ivec2(gl_FragCoord.xy);"
                                                        "int level=p.y>=2?1:0; color=texelFetch(tex,ivec3((p.x%4)>>level,level==1?0:p.y,min(p.x/4,1)),level);}");
    }
    return nt_gfx_program_ready(s_array_program);
}

#if NT_GFX_CAPTURE_ENABLED

enum { STORAGE = 32U << 20 }; /* the window color at a pass end is the canvas size */
static uint8_t *s_storage;    /* made on the first probe: the app's other pages need no 32 MB */
static nt_program_t s_float_program;
static nt_program_t s_uint_program;
static nt_program_t s_vertex_program;
static bool s_made;

typedef struct {
    nt_texture_format_t format;
    uint16_t width, height;
    uint8_t levels;
    bool uint_sampler;
    _Alignas(uint32_t) uint8_t data[160];
    uint32_t bytes;
    nt_texture_t texture;
} sampled_t;

typedef struct {
    sampled_t sampled[9];
    uint32_t sampled_count;
    nt_texture_t color8, color16f, depth;
    nt_render_target_t rt8, rt16f, rt_depth;
    nt_pipeline_t float_pip, uint_pip, vertex_pip;
    nt_vertex_input_t empty_vi, mesh_vi;
    nt_buffer_t vbo, ibo;
} scene_t;

static const float k_positions[6] = {-1.0F, -1.0F, 1.0F, -1.0F, -1.0F, 1.0F}; /* the lower-left half: a row flip shows */
static const uint16_t k_indices[4] = {0, 1, 2, 0};

static void fill(uint8_t *bytes, uint32_t n, uint32_t seed) {
    for (uint32_t i = 0; i < n; i++) {
        bytes[i] = (uint8_t)((i * 37U) + seed);
    }
}

static void add_sampled(scene_t *s, nt_texture_format_t format, uint16_t width, uint16_t height, uint8_t levels, bool uint_sampler) {
    sampled_t *t = &s->sampled[s->sampled_count++];
    *t = (sampled_t){.format = format, .width = width, .height = height, .levels = levels, .uint_sampler = uint_sampler};
    for (uint8_t level = 0; level < levels; level++) {
        t->bytes += (uint32_t)nt_texture_level_bytes(format, nt_texture_level_extent(width, level), nt_texture_level_extent(height, level));
    }
    fill(t->data, t->bytes, s->sampled_count * 11U);
    if (format == NT_TEXTURE_FORMAT_RGBA16F) { /* -0, both subnormal ends, the largest finite and both infinities: each of these classes narrows exactly */
        static const uint16_t k_halves[8] = {0x3E00, 0x8000, 0x7BFF, 0x0001, 0x7C00, 0xFC00, 0x03FF, 0x3C00};
        memcpy(t->data, k_halves, sizeof(k_halves));
    }
    if (levels <= 1) {
        t->texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = width, .height = height, .format = format, .data = t->data});
        return;
    }
    /* A chain starts empty and takes one write per level: the read then proves each landed at its own level. */
    t->texture = nt_gfx_make_texture(&(nt_texture_desc_t){.width = width, .height = height, .format = format, .level_count = levels});
    const uint8_t *level_data = t->data;
    for (uint8_t level = 0; level < levels; level++) {
        const uint16_t w = (uint16_t)nt_texture_level_extent(width, level);
        const uint16_t h = (uint16_t)nt_texture_level_extent(height, level);
        nt_gfx_update_texture(t->texture, (nt_texture_rect_t){.level = level, .w = w, .h = h}, level_data);
        level_data += nt_texture_level_bytes(format, w, h);
    }
}

static void scene_make(scene_t *s) {
    const nt_gfx_gpu_caps_t *caps = nt_gfx_gpu_caps();
    add_sampled(s, NT_TEXTURE_FORMAT_RGBA8, 8, 2, 4, false);
    add_sampled(s, NT_TEXTURE_FORMAT_RGB8, 3, 3, 1, false);
    add_sampled(s, NT_TEXTURE_FORMAT_RG8, 3, 3, 1, false);
    add_sampled(s, NT_TEXTURE_FORMAT_R8, 3, 3, 1, false);
    add_sampled(s, NT_TEXTURE_FORMAT_SRGB8_ALPHA8, 2, 2, 1, false);
    add_sampled(s, NT_TEXTURE_FORMAT_RG16UI, 2, 2, 1, true);
    add_sampled(s, NT_TEXTURE_FORMAT_RGBA16F, 2, 1, 1, false);
    add_sampled(s, NT_TEXTURE_FORMAT_SRGB8, 2, 2, 1, false);
    if (caps->has_astc || caps->has_etc2 || caps->has_bc7) {
        nt_texture_format_t compressed = NT_TEXTURE_FORMAT_BC7_RGBA;
        if (caps->has_astc) {
            compressed = NT_TEXTURE_FORMAT_ASTC_4x4_RGBA;
        } else if (caps->has_etc2) {
            compressed = NT_TEXTURE_FORMAT_ETC2_RGBA8;
        }
        add_sampled(s, compressed, 4, 4, 1, false);
    }
    s->color8 = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8});
    s->rt8 = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = s->color8});
    if (caps->has_float_render_target) {
        s->color16f = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 1, .format = NT_TEXTURE_FORMAT_RGBA16F});
        s->rt16f = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = s->color16f});
    }
    s->depth = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .format = NT_TEXTURE_FORMAT_DEPTH24});
    s->rt_depth = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = s->depth});
    s->float_pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_float_program});
    s->uint_pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_uint_program});
    s->vertex_pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_vertex_program});
    s->empty_vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    s->vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_IMMUTABLE, .data = k_positions, .size = sizeof(k_positions)});
    s->ibo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_INDEX, .usage = NT_USAGE_IMMUTABLE, .data = k_indices, .size = sizeof(k_indices), .index_type = NT_INDEX_UINT16});
    s->mesh_vi = nt_gfx_make_vertex_input(
        &(nt_vertex_input_desc_t){.layout = {.attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 2}}, .attr_count = 1, .stride = 8}, .vertex_buffer = s->vbo, .index_buffer = s->ibo});
}

/* One frame's passes: cleared targets (RGBA16F only with the float render cap), then the window samples every texture and draws the mesh. */
static void scene_draw(const scene_t *s) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s->rt8, .clear_color = {64.0F / 255.0F, 128.0F / 255.0F, 191.0F / 255.0F, 1.0F}, .discard_color = true}); /* read before the discard */
    nt_gfx_end_pass();
    if (s->rt16f.id != 0) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s->rt16f, .clear_color = {1.5F, -0.0F, 65504.0F, 0x1p-24F}});
        nt_gfx_end_pass();
    }
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = s->rt_depth, .clear_depth = 0.25F});
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0.0F, 0.0F, 0.0F, 1.0F}, .clear_depth = 1.0F});
    nt_gfx_bind_vertex_input(s->empty_vi);
    for (uint32_t i = 0; i < s->sampled_count; i++) {
        nt_gfx_bind_pipeline(s->sampled[i].uint_sampler ? s->uint_pip : s->float_pip);
        const nt_gfx_texture_binding_t binding = {.name = nt_hash32_str("tex"), .texture = s->sampled[i].texture};
        nt_gfx_apply_texture_bindings(&binding, 1);
        nt_gfx_draw(0, 3);
    }
    nt_gfx_bind_pipeline(s->vertex_pip);
    nt_gfx_bind_vertex_input(s->mesh_vi);
    nt_gfx_draw_indexed(0, 3, 3);
    nt_gfx_end_pass();
}

/* Handles of different kinds can be equal numbers: a record names its object by kind and handle. */
static const nt_gfx_event_t *content(const nt_gfx_capture_view_t *v, nt_gfx_object_kind_t kind, uint32_t object, uint32_t nth) {
    for (uint32_t i = 0; i < v->count; i++) {
        const nt_gfx_event_t *e = &v->events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == (uint8_t)kind && e->object == object && !e->data.content.depth && nth-- == 0) {
            return e;
        }
    }
    return NULL;
}

/* The window's depth record: its pass end writes the only one. */
static const nt_gfx_event_t *window_depth(const nt_gfx_capture_view_t *v) {
    for (uint32_t i = 0; i < v->count; i++) {
        const nt_gfx_event_t *e = &v->events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == NT_GFX_OBJECT_NONE && e->data.content.depth) {
            return e;
        }
    }
    return NULL;
}

/* 1 when CAPTURED with exactly the expected bytes; -status otherwise; -100 for no record; -300 - n for n bytes;
 * -10000 - 1000 * i - value for the first differing byte i. */
static double verdict(const nt_gfx_event_t *e, const void *expected, uint32_t bytes) {
    if (e == NULL) {
        return -100.0;
    }
    if (e->data.content.status != NT_GFX_CONTENT_CAPTURED) {
        return -(double)e->data.content.status;
    }
    if (e->data.content.payload.bytes != bytes) {
        return -300.0 - e->data.content.payload.bytes;
    }
    for (uint32_t i = 0; i < bytes; i++) {
        if (s_storage[e->data.content.payload.offset + i] != ((const uint8_t *)expected)[i]) {
            return -10000.0 - (i * 1000.0) - s_storage[e->data.content.payload.offset + i];
        }
    }
    return 1.0;
}

/* window: the same scene's pixels as nt_gfx_read_pixels gives them, rows top-down. */
static void judge(const scene_t *s, const nt_gfx_capture_view_t *v, const uint8_t *window) {
    for (uint32_t i = 0; i < s->sampled_count; i++) {
        s_values[i] = verdict(content(v, NT_GFX_OBJECT_TEXTURE, s->sampled[i].texture.id, 0), s->sampled[i].data, s->sampled[i].bytes);
    }
    uint8_t rgba8[64];
    for (uint32_t i = 0; i < 16; i++) {
        memcpy(rgba8 + ((size_t)i * 4U), (const uint8_t[4]){64, 128, 191, 255}, 4); /* the clear's k/255 values store exactly */
    }
    s_values[CONTENTS_RGBA8_PASS_END] = verdict(content(v, NT_GFX_OBJECT_TEXTURE, s->color8.id, 1), rgba8, sizeof(rgba8));
    if (s->rt16f.id != 0) {
        const uint16_t halves[8] = {0x3E00, 0x8000, 0x7BFF, 0x0001, 0x3E00, 0x8000, 0x7BFF, 0x0001};
        s_values[CONTENTS_HALF_PASS_END] = verdict(content(v, NT_GFX_OBJECT_TEXTURE, s->color16f.id, 1), halves, sizeof(halves));
    }
    s_values[CONTENTS_DEPTH_PASS_END] = verdict(content(v, NT_GFX_OBJECT_TEXTURE, s->depth.id, 1), NULL, 0);
    s_values[CONTENTS_VERTEX_BUFFER] = verdict(content(v, NT_GFX_OBJECT_BUFFER, s->vbo.id, 0), k_positions, sizeof(k_positions));
    s_values[CONTENTS_INDEX_BUFFER] = verdict(content(v, NT_GFX_OBJECT_BUFFER, s->ibo.id, 0), k_indices, sizeof(k_indices));
    const size_t row = (size_t)g_nt_window.fb_width * 4U;
    const uint32_t rows = g_nt_window.fb_height;
    uint8_t *bottom_up = (uint8_t *)malloc(row * rows);
    for (uint32_t r = 0; r < rows; r++) {
        memcpy(bottom_up + ((rows - 1U - r) * row), window + (r * row), row);
    }
    /* 1 is the pass-end record: the stream-start one is cleared */
    s_values[CONTENTS_WINDOW_PASS_END] = verdict(content(v, NT_GFX_OBJECT_NONE, 0, 1), bottom_up, (uint32_t)(row * rows));
    free(bottom_up);
    s_values[CONTENTS_WINDOW_DEPTH_PASS_END] = verdict(window_depth(v), NULL, 0);
    s_values[CONTENTS_WINDOW_ALPHA_BITS] = s_values[CONTENTS_WINDOW_DEPTH_BITS] = s_values[CONTENTS_WINDOW_SAMPLES] = -1.0;
    for (uint32_t i = 0; i < v->count; i++) {
        const nt_gfx_event_t *e = &v->events[i];
        if (e->kind == NT_GFX_EVENT_INITIAL && e->operation == NT_GFX_OP_STATE && e->detail == NT_GFX_INITIAL_BACKEND) {
            s_values[CONTENTS_WINDOW_ALPHA_BITS] = e->data.backend_state.window_alpha;
            s_values[CONTENTS_WINDOW_DEPTH_BITS] = e->data.backend_state.window_depth;
            s_values[CONTENTS_WINDOW_SAMPLES] = e->data.backend_state.window_samples;
        }
    }
}
#endif

#if NT_GFX_CAPTURE_ENABLED
/* In an open frame: makes the storage and programs once; false while any program still links. */
static bool programs_ready(void) {
    if (!s_made) {
        s_storage = (uint8_t *)malloc(STORAGE);
        s_float_program = make_program(k_vs_fullscreen, "precision mediump float; uniform sampler2D tex; out vec4 color; void main(){color=texture(tex,vec2(0.5));}");
        s_uint_program =
            make_program(k_vs_fullscreen, "precision mediump float; precision mediump usampler2D; uniform usampler2D tex; out vec4 color; void main(){color=vec4(texture(tex,vec2(0.5)))/65535.0;}");
        s_vertex_program = make_program("layout(location=0) in vec2 pos; void main(){gl_Position=vec4(pos,0.0,1.0);}", "precision mediump float; out vec4 color; void main(){color=vec4(0.5);}");
        s_made = true;
    }
    return nt_gfx_program_ready(s_float_program) && nt_gfx_program_ready(s_uint_program) && nt_gfx_program_ready(s_vertex_program);
}

#ifdef __EMSCRIPTEN__
/* Synchronous: the context reports the loss at once, while its lost event is still queued. */
EM_JS(void, contents_lose_context, (void), {
    const loss = GLctx.getExtension('WEBGL_lose_context');
    if (loss) {
        loss.loseContext();
    }
})
#else
static void contents_lose_context(void) {}
#endif
#endif

/* A loss between recording and execution: the replay frame's reads report LOST, its texture's and its window's.
 * Returns the texture status | the window pass-end status << 8; 0xFF for a missing record. */
NT_TEST_KEEPALIVE uint32_t nt_test_contents_lost_probe(void) {
#if !NT_GFX_CAPTURE_ENABLED
    return CONTENTS_NO_CAPTURE;
#else
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!programs_ready()) {
        nt_gfx_end_frame();
        return CONTENTS_NOT_READY;
    }
    static const uint8_t k_texels[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .data = k_texels});
    const nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_float_program});
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    nt_gfx_capture_replay_begin(s_storage, STORAGE, NT_GFX_POINTS_EVERY_PASS);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_capture_replay_end();
    sample_in_window_pass(pip, vi, tex);
    contents_lose_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    const nt_gfx_event_t *texture = content(&view, NT_GFX_OBJECT_TEXTURE, tex.id, 0);
    const nt_gfx_event_t *window = content(&view, NT_GFX_OBJECT_NONE, 0, 1);
    nt_gfx_end_frame();
    return (texture != NULL ? texture->data.content.status : 0xFFU) | ((window != NULL ? window->data.content.status : 0xFFU) << 8);
#endif
}

#if NT_GFX_CAPTURE_ENABLED
/* One replay run of a frame that samples tex: its CONTENT status, 0xFE for other bytes, 0xFF for no record. */
static uint32_t budget_run(uint32_t capacity, nt_pipeline_t pip, nt_vertex_input_t vi, nt_texture_t tex, const uint8_t *texels, uint32_t bytes) {
    nt_gfx_capture_replay_begin(s_storage, capacity, NT_GFX_POINTS_STREAM_START);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_capture_replay_end();
    sample_in_window_pass(pip, vi, tex);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    const nt_gfx_event_t *e = content(&view, NT_GFX_OBJECT_TEXTURE, tex.id, 0);
    if (e == NULL) {
        return 0xFFU;
    }
    return e->data.content.status == NT_GFX_CONTENT_CAPTURED && verdict(e, texels, bytes) != 1.0 ? 0xFEU : e->data.content.status;
}
#endif

/* A WebGL2 level read lands at the level's stored offset and narrows in place there, so a mip chain needs room for the
 * largest sum of a level's offset and read: 6142 bytes for RGB8 1024x1 with 11 levels, whose largest level read is 4096
 * and whose reads sum to 8188. Returns the status with room at least the need | the status with room below it << 8. */
NT_TEST_KEEPALIVE uint32_t nt_test_contents_budget_probe(void) {
#if !NT_GFX_CAPTURE_ENABLED
    return CONTENTS_NO_CAPTURE;
#else
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!programs_ready()) {
        nt_gfx_end_frame();
        return CONTENTS_NOT_READY;
    }
    enum { WIDTH = 1024, LEVELS = 11, STORED = 6141, NEED = 6142, INDEX_MAX = 64, ENTRY = sizeof(nt_gfx_payload_ref_t) };
    static uint8_t s_texels[STORED];
    fill(s_texels, STORED, 3);
    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = WIDTH, .height = 1, .format = NT_TEXTURE_FORMAT_RGB8, .data = s_texels, .level_count = LEVELS});
    const nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_float_program});
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    /* A run that reads nothing: its payload is the live programs' sources, which every run stores first. */
    nt_gfx_capture_replay_begin(s_storage, STORAGE, NT_GFX_POINTS_STREAM_START);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_capture_replay_end();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const uint32_t sources = nt_gfx_capture_read().payload_bytes;
    /* The read starts up to 3 bytes past the sources, and up to INDEX_MAX source entries and its own entry take the
     * storage end: room is NEED..NEED+1027 in the first run and NEED-1028..NEED-1 in the second, each over 1000 bytes
     * from 8188 and 4096. */
    const uint32_t above = budget_run(sources + 3U + ((INDEX_MAX + 1U) * ENTRY) + NEED, pip, vi, tex, s_texels, STORED);
    const uint32_t below = budget_run(sources + ENTRY + NEED - 1U, pip, vi, tex, s_texels, STORED);
    nt_gfx_end_frame();
    return above | (below << 8);
#endif
}

/* 2D array textures on WebGL2, capture or not: a write per layer and level on an empty chain, then initial data with
 * mipmaps generated per layer. Returns the pixels that differ from both (0xFF: no read). */
NT_TEST_KEEPALIVE uint32_t nt_test_contents_array_probe(void) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!array_program_ready()) {
        nt_gfx_end_frame();
        return CONTENTS_NOT_READY;
    }
    enum { W = 4, H = 2, LAYERS = 2, ROWS = H + 1 };
    static const uint8_t k_corner[2][4] = {{1, 2, 3, 255}, {4, 5, 6, 255}};
    const nt_texture_t array = nt_gfx_make_texture(&(nt_texture_desc_t){.width = W, .height = H, .format = NT_TEXTURE_FORMAT_RGBA8, .level_count = 2, .type = NT_TEXTURE_2D_ARRAY, .layers = LAYERS});
    for (uint32_t layer = 0; layer < LAYERS; layer++) {
        for (uint32_t level = 0; level < 2; level++) {
            uint8_t texels[W * H * 4];
            for (uint32_t i = 0; i < W * H; i++) {
                memcpy(&texels[(size_t)i * 4U], (const uint8_t[4]){(uint8_t)(40U + (layer * 100U)), (uint8_t)(60U + (level * 120U)), 0, 255}, 4);
            }
            nt_gfx_update_texture(array, (nt_texture_rect_t){.level = (uint8_t)level, .layer = (uint16_t)layer, .w = (uint16_t)(W >> level), .h = (uint16_t)(H >> level)}, texels);
        }
    }
    nt_gfx_update_texture(array, (nt_texture_rect_t){.layer = 1, .x = 2, .y = 1, .w = 2, .h = 1}, k_corner);
    const nt_pipeline_t pip = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_array_program});
    const nt_vertex_input_t vi = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0});
    sample_in_window_pass(pip, vi, array);
    nt_gfx_end_frame();
    uint8_t pixels[(W * LAYERS) * ROWS * 4];
    const bool read = nt_gfx_read_pixels((nt_render_target_t){0}, 0, (int)g_nt_window.fb_height - ROWS, W * LAYERS, ROWS, pixels, sizeof(pixels));
    uint32_t wrong = read ? 0U : 0xFFU;
    for (uint32_t py = 0; read && py < ROWS; py++) {
        for (uint32_t px = 0; px < W * LAYERS; px++) {
            const uint32_t layer = px / W;
            const uint32_t x = px % W;
            uint8_t expected[4] = {(uint8_t)(40U + (layer * 100U)), py == H ? 180 : 60, 0, 255};
            if (layer == 1 && py == 1 && x >= 2) {
                memcpy(expected, k_corner[x - 2], 4);
            }
            /* nt_gfx_read_pixels gives the top row first */
            wrong += memcmp(&pixels[(((size_t)(ROWS - 1U - py) * W * LAYERS) + px) * 4U], expected, 4) != 0 ? 1U : 0U;
        }
    }

    /* The window rows: the two rows of level 0, then level 1. Its 100 is their average, a value level 0 lacks. */
    static const uint8_t k_row_value[ROWS] = {0, 200, 100};
    uint8_t mip_data[W * H * 4 * LAYERS];
    for (uint32_t i = 0; i < W * H * LAYERS; i++) {
        const uint8_t v = k_row_value[(i / W) % H];
        memcpy(&mip_data[(size_t)i * 4U], i < W * H ? (const uint8_t[4]){v, 0, 0, 255} : (const uint8_t[4]){0, v, 0, 255}, 4);
    }
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_texture_t mipped =
        nt_gfx_make_texture(&(nt_texture_desc_t){.width = W, .height = H, .data = mip_data, .format = NT_TEXTURE_FORMAT_RGBA8, .gen_mipmaps = true, .type = NT_TEXTURE_2D_ARRAY, .layers = LAYERS});
    sample_in_window_pass(pip, vi, mipped);
    nt_gfx_end_frame();
    const bool read_mip = nt_gfx_read_pixels((nt_render_target_t){0}, 0, (int)g_nt_window.fb_height - ROWS, W * LAYERS, ROWS, pixels, sizeof(pixels));
    if (!read_mip) {
        return 0xFFU;
    }
    for (uint32_t py = 0; py < ROWS; py++) {
        for (uint32_t px = 0; px < W * LAYERS; px++) {
            const uint8_t v = k_row_value[py];
            const uint8_t expected[4] = {px < W ? v : 0, px < W ? 0 : v, 0, 255};
            wrong += memcmp(&pixels[(((size_t)(ROWS - 1U - py) * W * LAYERS) + px) * 4U], expected, 4) != 0 ? 1U : 0U;
        }
    }
    return wrong;
}

NT_TEST_KEEPALIVE uint32_t nt_test_contents_probe(void) {
    memset(s_values, 0, sizeof(s_values));
#if !NT_GFX_CAPTURE_ENABLED
    return CONTENTS_NO_CAPTURE;
#else
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    if (!programs_ready()) {
        nt_gfx_end_frame();
        return CONTENTS_NOT_READY;
    }
    static scene_t s_scene; /* one probe per page: the spec polls only until the programs link */
    scene_t *s = &s_scene;
    scene_make(s);
    /* The same frame before, during and after a replay frame. */
    const int w = (int)g_nt_window.fb_width;
    const int h = (int)g_nt_window.fb_height;
    const uint32_t size = (uint32_t)w * (uint32_t)h * 4U;
    uint8_t *pixels[2] = {(uint8_t *)malloc(size), (uint8_t *)malloc(size)};
    scene_draw(s);
    nt_gfx_end_frame();
    const bool before = nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, w, h, pixels[0], size);
    nt_gfx_capture_replay_begin(s_storage, STORAGE, NT_GFX_POINTS_EVERY_PASS);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_capture_replay_end();
    scene_draw(s);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    judge(s, &view, pixels[0]);
    scene_draw(s);
    nt_gfx_end_frame();
    const bool after = nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, w, h, pixels[1], size);
    s_values[CONTENTS_SAME_PIXELS] = before && after && memcmp(pixels[0], pixels[1], size) == 0 ? 1.0 : -1.0;
    free(pixels[0]);
    free(pixels[1]);
    return s->sampled_count;
#endif
}
