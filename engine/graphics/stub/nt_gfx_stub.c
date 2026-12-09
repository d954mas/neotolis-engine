#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"

/* This implementation has no GPU resources or draw state. */
nt_gfx_t g_nt_gfx;
static nt_gfx_device_info_t s_device_info;

const nt_gfx_device_info_t *nt_gfx_device_info(void) { return &s_device_info; }
/* Zero capacity: any frame storage allocation reaches the overflow. */
nt_gfx_frame_storage_t g_nt_gfx_frame_storage[NT_GFX_FRAME_STREAM_COUNT];

_Noreturn void nt_gfx_frame_alloc_overflow(uint32_t stream, uint32_t size, uint32_t align) {
    (void)stream;
    (void)size;
    (void)align;
    NT_ASSERT(false && "nt_gfx_stub has no frame storage");
    __builtin_trap();
}

void nt_gfx_init(const nt_gfx_desc_t *desc) {
    (void)desc;
    g_nt_gfx = (nt_gfx_t){0};
}

void nt_gfx_shutdown(void) { g_nt_gfx = (nt_gfx_t){0}; }

const nt_gfx_gpu_caps_t *nt_gfx_gpu_caps(void) { return &g_nt_gfx.gpu_caps; }

void nt_gfx_begin_frame(uint32_t fb_width, uint32_t fb_height) {
    (void)fb_width;
    (void)fb_height;
}
void nt_gfx_end_frame(void) {}
#if NT_GFX_CAPTURE_ENABLED
void nt_gfx_capture_request(void) {}
void nt_gfx_capture_replay_begin(void *storage, uint32_t capacity, nt_gfx_points_t points) { (void)storage, (void)capacity, (void)points; }
void nt_gfx_capture_replay_end(void) {}
nt_gfx_capture_view_t nt_gfx_capture_read(void) { return (nt_gfx_capture_view_t){0}; }
void nt_gfx_capture_set_continuous(bool on) { (void)on; }
void nt_gfx_note_record(const char *label, const nt_gfx_note_field_t *fields, uint32_t count) {
    (void)label;
    (void)fields;
    (void)count;
}
void nt_gfx_marker_push(const char *name) { (void)name; }
void nt_gfx_marker_pop(void) {}
#endif

void nt_gfx_begin_pass(const nt_pass_desc_t *desc) { (void)desc; }

void nt_gfx_end_pass(void) {}

void nt_gfx_clear(const nt_clear_desc_t *desc) { (void)desc; }

nt_shader_t nt_gfx_make_shader(const nt_shader_desc_t *desc) {
    (void)desc;
    return (nt_shader_t){0};
}

nt_program_t nt_gfx_make_program(nt_shader_t vs, nt_shader_t fs, const char *label) {
    (void)vs;
    (void)fs;
    (void)label;
    return (nt_program_t){0};
}

nt_pipeline_t nt_gfx_make_pipeline(const nt_pipeline_desc_t *desc) {
    (void)desc;
    return (nt_pipeline_t){0};
}

nt_vertex_input_t nt_gfx_make_vertex_input(const nt_vertex_input_desc_t *desc) {
    (void)desc;
    return (nt_vertex_input_t){0};
}

nt_instance_layout_t nt_gfx_make_instance_layout(const nt_vertex_layout_t *layout) {
    (void)layout;
    return (nt_instance_layout_t){0};
}

nt_buffer_t nt_gfx_make_buffer(const nt_buffer_desc_t *desc) {
    (void)desc;
    return (nt_buffer_t){0};
}

nt_texture_t nt_gfx_make_texture(const nt_texture_desc_t *desc) {
    (void)desc;
    return (nt_texture_t){0};
}

nt_sampler_t nt_gfx_make_sampler(const nt_sampler_desc_t *desc) {
    (void)desc;
    return (nt_sampler_t){0};
}

nt_render_target_t nt_gfx_make_render_target(const nt_render_target_desc_t *desc) {
    (void)desc;
    return NT_RENDER_TARGET_INVALID;
}

void nt_gfx_destroy_shader(nt_shader_t shd) { (void)shd; }

void nt_gfx_destroy_program(nt_program_t prog) { (void)prog; }

void nt_gfx_destroy_vertex_input(nt_vertex_input_t vi) { (void)vi; }

void nt_gfx_destroy_buffer(nt_buffer_t buf) { (void)buf; }

void nt_gfx_destroy_texture(nt_texture_t tex) { (void)tex; }

void nt_gfx_destroy_render_target(nt_render_target_t rt) { (void)rt; }

nt_texture_t nt_gfx_render_target_color(nt_render_target_t rt) {
    (void)rt;
    return (nt_texture_t){0};
}

bool nt_gfx_render_target_valid(nt_render_target_t rt) {
    (void)rt;
    return false;
}

bool nt_gfx_texture_ready(nt_texture_t tex) {
    (void)tex;
    return false;
}

bool nt_gfx_shader_ready(nt_shader_t shd) {
    (void)shd;
    return false;
}

bool nt_gfx_program_valid(nt_program_t prog) {
    (void)prog;
    return false;
}

bool nt_gfx_pipeline_valid(nt_pipeline_t pip) {
    (void)pip;
    return false;
}

bool nt_gfx_vertex_input_valid(nt_vertex_input_t vi) {
    (void)vi;
    return false;
}

bool nt_gfx_program_ready(nt_program_t prog) {
    (void)prog;
    return false;
}

nt_program_t nt_gfx_pipeline_program(nt_pipeline_t pip) {
    (void)pip;
    return (nt_program_t){0};
}

bool nt_gfx_texture_size(nt_texture_t tex, uint16_t *out_width, uint16_t *out_height) {
    (void)tex;
    NT_ASSERT(out_width != NULL && out_height != NULL);
    *out_width = 0;
    *out_height = 0;
    return false;
}

nt_texture_format_t nt_gfx_texture_format(nt_texture_t tex) {
    (void)tex;
    return NT_TEXTURE_FORMAT_INVALID;
}

void nt_gfx_bind_pipeline(nt_pipeline_t pip) { (void)pip; }

void nt_gfx_bind_vertex_input(nt_vertex_input_t vi) { (void)vi; }

void nt_gfx_bind_vertex_input_instanced(nt_vertex_input_t vi, nt_instance_layout_t layout, nt_buffer_t instance_buffer, uint32_t byte_offset) {
    (void)vi;
    (void)layout;
    (void)instance_buffer;
    (void)byte_offset;
}

void nt_gfx_apply_texture_bindings(const nt_gfx_texture_binding_t *bindings, uint8_t count) {
    (void)bindings;
    (void)count;
}

void nt_gfx_set_scissor(int x, int y, int w, int h) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

void nt_gfx_set_scissor_enabled(bool enabled) { (void)enabled; }

void nt_gfx_set_viewport(int x, int y, int w, int h) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

nt_sampler_t nt_gfx_get_texture_default_sampler(nt_texture_t tex) {
    (void)tex;
    return (nt_sampler_t){0};
}

void nt_gfx_draw(uint32_t first_vertex, uint32_t num_vertices) {
    (void)first_vertex;
    (void)num_vertices;
}

void nt_gfx_draw_instanced(uint32_t first_vertex, uint32_t num_vertices, uint32_t instance_count) {
    (void)first_vertex;
    (void)num_vertices;
    (void)instance_count;
}

void nt_gfx_draw_indexed(uint32_t first_index, uint32_t num_indices, uint32_t num_vertices) {
    (void)first_index;
    (void)num_indices;
    (void)num_vertices;
}

void nt_gfx_draw_indexed_instanced(uint32_t first_index, uint32_t num_indices, uint32_t num_vertices, uint32_t instance_count) {
    (void)first_index;
    (void)num_indices;
    (void)num_vertices;
    (void)instance_count;
}

// Signature follows the public readback API.
// NOLINTNEXTLINE(readability-non-const-parameter)
bool nt_gfx_read_pixels(nt_render_target_t src, int x, int y, int w, int h, uint8_t *out, uint32_t out_cap) {
    (void)src;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)out;
    (void)out_cap;
    return false;
}

#if !defined(NT_PLATFORM_WEB)
void nt_gfx_read_pixels_to_buffer(nt_render_target_t src, int x, int y, int w, int h, nt_buffer_t buf) {
    (void)src;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)buf;
}

const uint8_t *nt_gfx_wait_readback(nt_buffer_t buf) {
    (void)buf;
    return NULL;
}
#endif

void nt_gfx_bind_uniform_block(uint32_t slot, const void *data, uint32_t size) {
    (void)slot;
    (void)data;
    (void)size;
}

void nt_gfx_unbind_uniform_block(uint32_t slot) { (void)slot; }

void nt_gfx_update_buffer(nt_buffer_t buf, uint32_t offset, const void *data, uint32_t size) {
    (void)buf;
    (void)offset;
    (void)data;
    (void)size;
}

void nt_gfx_begin_segment(const char *name) {
    NT_ASSERT(name != NULL);
    (void)name;
}

void nt_gfx_end_segment(void) {}

bool nt_gfx_poll_segment_time_ns(const char *name, uint64_t *out_ns) {
    NT_ASSERT(name != NULL && out_ns != NULL);
    (void)name;
    *out_ns = 0;
    return false;
}

void nt_gfx_set_gpu_timing_enabled(bool enabled) { (void)enabled; }

bool nt_gfx_is_gpu_timing_supported(void) { return false; }

void nt_gfx_update_texture(nt_texture_t tex, uint8_t level, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const void *data) {
    (void)tex;
    (void)level;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)data;
}

uint32_t nt_gfx_activate_texture(const uint8_t *data, uint32_t size) {
    (void)data;
    (void)size;
    return 0;
}

uint32_t nt_gfx_activate_mesh(const uint8_t *data, uint32_t size) {
    (void)data;
    (void)size;
    return 0;
}

nt_mesh_t nt_gfx_make_mesh(const nt_mesh_desc_t *desc) {
    (void)desc;
    return NT_MESH_INVALID;
}

void nt_gfx_destroy_mesh(nt_mesh_t mesh) { (void)mesh; }

uint32_t nt_gfx_activate_shader(const uint8_t *data, uint32_t size) {
    (void)data;
    (void)size;
    return 0;
}

void nt_gfx_deactivate_texture(uint32_t handle) { (void)handle; }

void nt_gfx_deactivate_mesh(uint32_t handle) { (void)handle; }

void nt_gfx_deactivate_shader(uint32_t handle) { (void)handle; }

const nt_gfx_mesh_info_t *nt_gfx_get_mesh_info(nt_mesh_t mesh) {
    (void)mesh;
    return NULL;
}

nt_vertex_input_t nt_gfx_mesh_vertex_input(nt_mesh_t mesh, nt_buffer_t instance_buffer) {
    (void)mesh;
    (void)instance_buffer;
    return (nt_vertex_input_t){0};
}
