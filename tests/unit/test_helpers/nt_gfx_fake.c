#include "test_helpers/nt_gfx_fake.h"
#include "core/nt_assert.h"
#include "graphics/nt_gfx_frame.h"
#include "graphics/nt_gfx_internal.h"
#include "hash/nt_hash.h"

#include <stdlib.h>
#include <string.h>

#if NT_GFX_CAPTURE_ENABLED
void nt_gfx_backend_capture_initial_state(void) {}
/* No GPU storage: textures read as UNSUPPORTED, buffers as zeros (tests of the fake check records, not bytes). */
// NOLINTNEXTLINE(readability-non-const-parameter) -- the backend contract writes bytes on CAPTURED
nt_gfx_content_status_t nt_gfx_backend_read_texture(uint32_t slot, nt_texture_format_t format, uint16_t width, uint16_t height, uint8_t levels, void *out, uint64_t room, uint32_t *bytes) {
    (void)slot, (void)format, (void)width, (void)height, (void)levels, (void)out, (void)room, (void)bytes;
    return NT_GFX_CONTENT_UNSUPPORTED;
}
bool nt_gfx_backend_read_buffer(uint32_t slot, uint32_t size, void *out) {
    (void)slot;
    memset(out, 0, size);
    return true;
}
/* A 24-bit window depth as normalized uint32: each pixel holds its row and column, bottom-up like glReadPixels. */
nt_gfx_content_status_t nt_gfx_backend_read_window_depth(uint32_t width, uint32_t height, void *out, uint64_t room, uint32_t *bytes) {
    const uint64_t need = (uint64_t)width * height * 4U;
    if (need > room) {
        return NT_GFX_CONTENT_BUDGET;
    }
    for (uint32_t i = 0; i < width * height; i++) {
        const uint32_t depth = ((i / width) << 16) | (i % width);
        memcpy((uint8_t *)out + ((size_t)i * 4U), &depth, sizeof(depth));
    }
    *bytes = (uint32_t)need;
    return NT_GFX_CONTENT_CAPTURED;
}
#endif

// #region sampler units
typedef struct {
    bool used;
    uint32_t sampler_hashes[NT_GFX_MAX_TEXTURE_SLOTS];
    uint8_t sampler_classes[NT_GFX_MAX_TEXTURE_SLOTS];
    uint8_t texture_types[NT_GFX_MAX_TEXTURE_SLOTS];
    uint8_t sampler_count;
    uint32_t block_sizes[NT_GFX_MAX_UNIFORM_BUFFER_SLOTS];
    const char *label;
} nt_gfx_fake_program_t;

static nt_gfx_fake_program_t s_fake_program_template;
/* Separate from the sampler template, which every sampler setter replaces whole. */
static uint32_t s_fake_block_template[NT_GFX_MAX_UNIFORM_BUFFER_SLOTS];
static nt_gfx_fake_program_t *s_fake_program_table;
static uint32_t *s_fake_pipeline_programs; /* the program slot each pipeline was created with */
static uint32_t s_fake_max_pipelines;      /* the program pool has the same size */
/* Buffer and texture records at the frontend slot, as the GL tables: a create into a live record
 * or a destroy of an empty one asserts. A restore clears them like GL's memset. */
static bool *s_fake_buffer_live;
static uint32_t s_fake_max_buffers;
static bool *s_fake_texture_live;
static uint32_t s_fake_max_textures;

void nt_gfx_fake_set_samplers(const char *const *names, uint8_t count) { nt_gfx_fake_set_samplers_typed(names, NULL, NULL, count); }

void nt_gfx_fake_set_samplers_typed(const char *const *names, const uint8_t *sampler_classes, const uint8_t *texture_types, uint8_t count) {
    NT_ASSERT(count <= NT_GFX_MAX_TEXTURE_SLOTS);
    s_fake_program_template = (nt_gfx_fake_program_t){.used = true, .sampler_count = count};
    for (uint8_t i = 0; i < count; i++) {
        s_fake_program_template.sampler_hashes[i] = nt_hash32_str(names[i]).value;
        s_fake_program_template.sampler_classes[i] = sampler_classes != NULL ? sampler_classes[i] : NT_GFX_SAMPLER_CLASS_FLOAT;
        s_fake_program_template.texture_types[i] = texture_types != NULL ? texture_types[i] : NT_TEXTURE_2D;
    }
}

static nt_pipeline_desc_t fake_new_pair(void) {
    return (nt_pipeline_desc_t){
        .vertex_shader = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"}),
        .fragment_shader = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"}),
    };
}

nt_pipeline_desc_t nt_gfx_fake_pipeline_desc(const char *const *names, uint8_t count) {
    nt_gfx_fake_set_samplers(names, count);
    return fake_new_pair();
}

nt_pipeline_t nt_gfx_fake_make_pipeline(const char *const *names, uint8_t count) { return nt_gfx_fake_make_pipeline_typed(names, NULL, NULL, count); }

nt_pipeline_t nt_gfx_fake_make_pipeline_typed(const char *const *names, const uint8_t *sampler_classes, const uint8_t *texture_types, uint8_t count) {
    nt_gfx_fake_set_samplers_typed(names, sampler_classes, texture_types, count);
    const nt_pipeline_desc_t desc = fake_new_pair();
    return nt_gfx_make_pipeline(&desc);
}

bool nt_gfx_backend_program_sampler_info(uint32_t program_backend, uint32_t name_hash, nt_gfx_sampler_info_t *out_info) {
    NT_ASSERT(program_backend != 0 && program_backend <= s_fake_max_pipelines && s_fake_program_table[program_backend].used && "program_sampler_info: requires a live program");
    NT_ASSERT(out_info != NULL && "program_sampler_info: out_info is required");
    const nt_gfx_fake_program_t *rec = &s_fake_program_table[program_backend];
    for (uint8_t i = 0; i < rec->sampler_count; i++) {
        if (rec->sampler_hashes[i] == name_hash) {
            out_info->unit = i;
            out_info->sampler_class = rec->sampler_classes[i];
            out_info->texture_type = rec->texture_types[i];
            return true;
        }
    }
    return false;
}

uint32_t nt_gfx_backend_program_sampler_mask(uint32_t program_backend) {
    NT_ASSERT(program_backend != 0 && program_backend <= s_fake_max_pipelines && s_fake_program_table[program_backend].used && "program_sampler_mask: requires a live program");
    return (1U << s_fake_program_table[program_backend].sampler_count) - 1U;
}

void nt_gfx_fake_set_block(uint32_t slot, uint32_t size) {
    NT_ASSERT(slot < NT_GFX_MAX_UNIFORM_BUFFER_SLOTS);
    s_fake_block_template[slot] = size;
}

const uint32_t *nt_gfx_backend_program_block_sizes(uint32_t program_backend) {
    NT_ASSERT(program_backend != 0 && program_backend <= s_fake_max_pipelines && s_fake_program_table[program_backend].used && "program_block_sizes: requires a live program");
    return s_fake_program_table[program_backend].block_sizes;
}
// #endregion

#define NT_GFX_FAKE_HISTORY_CAPACITY 16
static uint32_t s_fake_last_sampler[NT_GFX_MAX_TEXTURE_SLOTS];
static uint32_t s_fake_bind_sampler_count;
static uint32_t s_fake_last_pass_target;
static uint32_t s_fake_last_pass_resolve;
static uint32_t s_fake_pass_targets[NT_GFX_FAKE_HISTORY_CAPACITY];
static uint32_t s_fake_pass_target_count;
static uint32_t s_fake_bound_textures[NT_GFX_FAKE_HISTORY_CAPACITY];
static uint32_t s_fake_bound_texture_slots[NT_GFX_FAKE_HISTORY_CAPACITY];
static uint32_t s_fake_bound_texture_count;
static uint32_t s_fake_render_target_create_count;
static uint32_t s_fake_render_target_destroy_count;
static uint32_t s_fake_texture_create_count;
static uint32_t s_fake_program_create_count;
static const char *s_fake_last_program_label;
static uint32_t s_fake_pipeline_create_count;
static uint32_t s_fake_bind_pipeline_count;
static uint32_t s_fake_bound_pipeline;
static uint32_t s_fake_update_texture_count;
static nt_gfx_fake_update_texture_rect_t s_fake_update_texture_rects[NT_GFX_FAKE_HISTORY_CAPACITY];
static uint32_t s_fake_update_buffer_count;
static uint32_t s_fake_last_vertex_buffer_hash;
static uint32_t s_fake_last_index_buffer_hash;
static uint32_t s_fake_backend_restore_count;
static uint32_t s_fake_gpu_caps_probe_count;
static uint32_t s_fake_uniform_buffer_offset_alignment = 256;
static uint32_t s_fake_ubo_bind_count;
static nt_gfx_fake_ubo_bind_t s_fake_ubo_binds[NT_GFX_FAKE_HISTORY_CAPACITY];
static uint16_t s_fake_last_pass_width;
static uint16_t s_fake_last_pass_height;
static nt_pass_desc_t s_fake_last_pass_desc;
static nt_clear_desc_t s_fake_last_clear_desc;
static nt_texture_desc_t s_fake_last_texture_desc;
static bool s_fake_capture_texture_data;
static uint8_t *s_fake_last_texture_data;
static size_t s_fake_last_texture_data_size;
static nt_buffer_desc_t s_fake_last_buffer_desc;
static uint32_t s_fake_last_color_texture_backend;
static uint32_t s_fake_last_depth_texture_backend;
static bool s_fake_context_lost;
static bool s_fake_loss_pending; /* the web lost-event latch until begin_frame takes it */
static uint32_t s_fake_texture_destroy_count;
static uint32_t s_fake_last_destroyed_texture;
static uint8_t s_fake_lose_buffer_creates;
static bool s_fake_hold_program_links;
static const char *s_fake_hold_program_label;
static bool s_fake_fail_program_link;
static bool s_fake_lose_context_on_sampler_create;
static bool s_fake_fail_next_backend_restore_lost;
static bool s_fake_lose_context_during_next_restore;
static uint32_t s_fake_last_update_buffer_offset;
static const void *s_fake_last_update_buffer_data;
static uint32_t s_fake_last_update_buffer_size;
static uint32_t s_fake_last_instance_offset;
static uint32_t s_fake_last_instance_vertex_input; /* recorder: last VI handle an instanced bind named */
static uint32_t s_fake_last_instance_buffer;       /* recorder: instance buffer backend of the last instanced bind */
static uint32_t s_fake_last_instance_layout;       /* recorder: instance layout slot of the last instanced bind */
static nt_pipeline_desc_t s_fake_last_pipeline_desc;
static uint32_t s_fake_vertex_input_create_count;
static uint32_t s_fake_bind_vertex_input_count;
static uint32_t s_fake_last_bound_vertex_input;            /* recorder: last handle bind_vertex_input received */
static nt_vertex_layout_t s_fake_last_vertex_input_layout; /* recorder: per-vertex layout of the last VI create */

uint32_t nt_gfx_fake_last_sampler(uint32_t slot) {
    if (slot >= NT_GFX_MAX_TEXTURE_SLOTS) {
        return 0;
    }
    return s_fake_last_sampler[slot];
}

uint32_t nt_gfx_fake_bind_sampler_count(void) { return s_fake_bind_sampler_count; }
uint32_t nt_gfx_fake_last_pass_target(void) { return s_fake_last_pass_target; }
uint32_t nt_gfx_fake_last_pass_resolve(void) { return s_fake_last_pass_resolve; }
uint32_t nt_gfx_fake_pass_target_count(void) { return s_fake_pass_target_count; }
uint32_t nt_gfx_fake_pass_target_at(uint32_t index) { return index < s_fake_pass_target_count ? s_fake_pass_targets[index] : 0; }
uint32_t nt_gfx_fake_bound_texture_count(void) { return s_fake_bound_texture_count; }
uint32_t nt_gfx_fake_bound_texture_at(uint32_t index) { return index < s_fake_bound_texture_count ? s_fake_bound_textures[index] : 0; }
uint32_t nt_gfx_fake_bound_texture_slot_at(uint32_t index) { return index < s_fake_bound_texture_count ? s_fake_bound_texture_slots[index] : UINT32_MAX; }
uint32_t nt_gfx_fake_render_target_create_count(void) { return s_fake_render_target_create_count; }
uint32_t nt_gfx_fake_render_target_destroy_count(void) { return s_fake_render_target_destroy_count; }
uint32_t nt_gfx_fake_texture_create_count(void) { return s_fake_texture_create_count; }
uint32_t nt_gfx_fake_program_create_count(void) { return s_fake_program_create_count; }
const char *nt_gfx_fake_last_program_label(void) { return s_fake_last_program_label; }
uint32_t nt_gfx_fake_pipeline_create_count(void) { return s_fake_pipeline_create_count; }
uint32_t nt_gfx_fake_bind_pipeline_count(void) { return s_fake_bind_pipeline_count; }
uint32_t nt_gfx_fake_update_texture_count(void) { return s_fake_update_texture_count; }
nt_gfx_fake_update_texture_rect_t nt_gfx_fake_update_texture_rect_at(uint32_t index) {
    bool valid = index < s_fake_update_texture_count && index < NT_GFX_FAKE_HISTORY_CAPACITY;
    return valid ? s_fake_update_texture_rects[index] : (nt_gfx_fake_update_texture_rect_t){0};
}
uint32_t nt_gfx_fake_update_buffer_count(void) { return s_fake_update_buffer_count; }
const void *nt_gfx_fake_last_update_buffer_data(void) { return s_fake_last_update_buffer_data; }
uint32_t nt_gfx_fake_last_update_buffer_size(void) { return s_fake_last_update_buffer_size; }
uint32_t nt_gfx_fake_last_vertex_buffer_hash(void) { return s_fake_last_vertex_buffer_hash; }
uint32_t nt_gfx_fake_last_index_buffer_hash(void) { return s_fake_last_index_buffer_hash; }
uint32_t nt_gfx_fake_backend_restore_count(void) { return s_fake_backend_restore_count; }
uint32_t nt_gfx_fake_gpu_caps_probe_count(void) { return s_fake_gpu_caps_probe_count; }
uint32_t nt_gfx_fake_ubo_bind_count(void) { return s_fake_ubo_bind_count; }
nt_gfx_fake_ubo_bind_t nt_gfx_fake_ubo_bind_at(uint32_t index) {
    bool valid = index < s_fake_ubo_bind_count && index < NT_GFX_FAKE_HISTORY_CAPACITY;
    return valid ? s_fake_ubo_binds[index] : (nt_gfx_fake_ubo_bind_t){0};
}
void nt_gfx_fake_set_uniform_buffer_offset_alignment(uint32_t alignment) { s_fake_uniform_buffer_offset_alignment = alignment; }
uint16_t nt_gfx_fake_last_pass_width(void) { return s_fake_last_pass_width; }
uint16_t nt_gfx_fake_last_pass_height(void) { return s_fake_last_pass_height; }
nt_pass_desc_t nt_gfx_fake_last_pass_desc(void) { return s_fake_last_pass_desc; }
nt_clear_desc_t nt_gfx_fake_last_clear_desc(void) { return s_fake_last_clear_desc; }
nt_texture_desc_t nt_gfx_fake_last_texture_desc(void) { return s_fake_last_texture_desc; }
void nt_gfx_fake_capture_texture_data(bool enabled) { s_fake_capture_texture_data = enabled; }
const void *nt_gfx_fake_last_texture_data(void) { return s_fake_last_texture_data; }
size_t nt_gfx_fake_last_texture_data_size(void) { return s_fake_last_texture_data_size; }
nt_buffer_desc_t nt_gfx_fake_last_buffer_desc(void) { return s_fake_last_buffer_desc; }
uint32_t nt_gfx_fake_last_color_texture_backend(void) { return s_fake_last_color_texture_backend; }
uint32_t nt_gfx_fake_last_depth_texture_backend(void) { return s_fake_last_depth_texture_backend; }
uint32_t nt_gfx_fake_texture_destroy_count(void) { return s_fake_texture_destroy_count; }
uint32_t nt_gfx_fake_last_destroyed_texture(void) { return s_fake_last_destroyed_texture; }
void nt_gfx_fake_lose_context_on_buffer_creates(uint8_t mask) { s_fake_lose_buffer_creates = mask; }
void nt_gfx_fake_hold_program_links(bool hold) { s_fake_hold_program_links = hold; }
void nt_gfx_fake_hold_program_link(const char *label) { s_fake_hold_program_label = label; }
void nt_gfx_fake_fail_program_link(void) { s_fake_fail_program_link = true; }
void nt_gfx_fake_lose_context_on_sampler_create(void) { s_fake_lose_context_on_sampler_create = true; }
void nt_gfx_fake_fail_next_backend_restore_lost(void) { s_fake_fail_next_backend_restore_lost = true; }
void nt_gfx_fake_lose_context_during_next_restore(void) { s_fake_lose_context_during_next_restore = true; }
void nt_gfx_fake_set_context_lost(bool lost) {
    s_fake_context_lost = lost;
    /* Like the browser: the lost event waits until begin_frame takes it, even after the context is back. */
    s_fake_loss_pending = s_fake_loss_pending || lost;
}
void nt_gfx_fake_lose_and_restore_context(void) { s_fake_loss_pending = true; }
uint32_t nt_gfx_fake_last_update_buffer_offset(void) { return s_fake_last_update_buffer_offset; }
uint32_t nt_gfx_fake_last_instance_offset(void) { return s_fake_last_instance_offset; }
uint32_t nt_gfx_fake_last_instance_vertex_input(void) { return s_fake_last_instance_vertex_input; }
uint32_t nt_gfx_fake_last_instance_buffer(void) { return s_fake_last_instance_buffer; }
uint32_t nt_gfx_fake_last_instance_layout(void) { return s_fake_last_instance_layout; }
nt_pipeline_desc_t nt_gfx_fake_last_pipeline_desc(void) { return s_fake_last_pipeline_desc; }
uint32_t nt_gfx_fake_vertex_input_create_count(void) { return s_fake_vertex_input_create_count; }
uint32_t nt_gfx_fake_bind_vertex_input_count(void) { return s_fake_bind_vertex_input_count; }
uint32_t nt_gfx_fake_last_bound_vertex_input(void) { return s_fake_last_bound_vertex_input; }
nt_vertex_layout_t nt_gfx_fake_last_vertex_input_layout(void) { return s_fake_last_vertex_input_layout; }

void nt_gfx_fake_reset(void) {
    for (uint32_t i = 0; i < NT_GFX_MAX_TEXTURE_SLOTS; i++) {
        s_fake_last_sampler[i] = 0;
    }
    s_fake_bind_sampler_count = 0;
    s_fake_last_pass_target = 0;
    s_fake_last_pass_resolve = 0;
    s_fake_pass_target_count = 0;
    s_fake_bound_texture_count = 0;
    s_fake_render_target_create_count = 0;
    s_fake_render_target_destroy_count = 0;
    s_fake_texture_create_count = 0;
    s_fake_program_create_count = 0;
    s_fake_last_program_label = NULL;
    s_fake_pipeline_create_count = 0;
    s_fake_bind_pipeline_count = 0;
    s_fake_update_texture_count = 0;
    s_fake_update_buffer_count = 0;
    s_fake_last_vertex_buffer_hash = 0;
    s_fake_last_index_buffer_hash = 0;
    s_fake_backend_restore_count = 0;
    s_fake_gpu_caps_probe_count = 0;
    s_fake_uniform_buffer_offset_alignment = 256;
    s_fake_ubo_bind_count = 0;
    s_fake_last_pass_width = 0;
    s_fake_last_pass_height = 0;
    s_fake_last_pass_desc = (nt_pass_desc_t){0};
    s_fake_last_clear_desc = (nt_clear_desc_t){0};
    s_fake_last_texture_desc = (nt_texture_desc_t){0};
    s_fake_capture_texture_data = false;
    free(s_fake_last_texture_data);
    s_fake_last_texture_data = NULL;
    s_fake_last_texture_data_size = 0;
    s_fake_last_buffer_desc = (nt_buffer_desc_t){0};
    s_fake_last_color_texture_backend = 0;
    s_fake_last_depth_texture_backend = 0;
    s_fake_last_update_buffer_offset = 0;
    s_fake_last_update_buffer_data = NULL;
    s_fake_last_update_buffer_size = 0;
    s_fake_last_instance_offset = 0;
    s_fake_last_instance_vertex_input = 0;
    s_fake_last_instance_buffer = 0;
    s_fake_last_instance_layout = 0;
    s_fake_last_pipeline_desc = (nt_pipeline_desc_t){0};
    s_fake_vertex_input_create_count = 0;
    s_fake_bind_vertex_input_count = 0;
    s_fake_last_bound_vertex_input = 0;
    s_fake_last_vertex_input_layout = (nt_vertex_layout_t){0};
    s_fake_context_lost = false;
    s_fake_loss_pending = false;
    s_fake_texture_destroy_count = 0;
    s_fake_last_destroyed_texture = 0;
    s_fake_lose_buffer_creates = 0;
    s_fake_hold_program_links = false;
    s_fake_hold_program_label = NULL;
    s_fake_fail_program_link = false;
    s_fake_lose_context_on_sampler_create = false;
    s_fake_fail_next_backend_restore_lost = false;
    s_fake_lose_context_during_next_restore = false;
}

/* Deliberately outside nt_gfx_fake_reset: a test may reset the other observations mid-scenario and
 * still read draws recorded before that. Scope is the explicit nt_gfx_fake_draw_trace_reset alone
 * (plus the disarm in backend_init). */
static nt_gfx_fake_draw_t s_fake_draws[128];
static uint32_t s_fake_draw_count;
static bool s_fake_draw_enabled;
static bool s_fake_draw_overflow;

void nt_gfx_fake_draw_trace_reset(bool enabled) {
    s_fake_draw_count = 0;
    s_fake_draw_overflow = false;
    s_fake_draw_enabled = enabled;
}

uint32_t nt_gfx_fake_draw_trace_count(void) { return s_fake_draw_count; }
bool nt_gfx_fake_draw_trace_overflowed(void) { return s_fake_draw_overflow; }

nt_gfx_fake_draw_t nt_gfx_fake_draw_trace_at(uint32_t index) {
    NT_ASSERT(index < s_fake_draw_count);
    return s_fake_draws[index];
}

static void fake_record_draw(uint32_t first_index, uint32_t num_indices, uint32_t first_vertex, uint32_t num_vertices, uint32_t instance_count, uint8_t index_type) {
    if (!s_fake_draw_enabled) {
        return;
    }
    if (s_fake_draw_count == sizeof(s_fake_draws) / sizeof(s_fake_draws[0])) {
        s_fake_draw_overflow = true;
        return;
    }
    s_fake_draws[s_fake_draw_count++] = (nt_gfx_fake_draw_t){
        .pipeline = nt_gfx_test_pipeline_of_backend(s_fake_bound_pipeline),
        .program = s_fake_pipeline_programs[s_fake_bound_pipeline],
        .first_index = first_index,
        .num_indices = num_indices,
        .first_vertex = first_vertex,
        .num_vertices = num_vertices,
        .instance_count = instance_count,
        .index_type = index_type,
    };
}

void nt_gfx_backend_init(const nt_gfx_desc_t *desc) {
    NT_ASSERT(desc != NULL);
    nt_gfx_fake_draw_trace_reset(false);
    s_fake_bound_pipeline = 0;
    free(s_fake_program_table);
    free(s_fake_pipeline_programs);
    free(s_fake_buffer_live);
    free(s_fake_texture_live);
    s_fake_max_pipelines = desc->max_pipelines;
    s_fake_max_buffers = desc->max_buffers;
    s_fake_max_textures = desc->max_textures;
    nt_gfx_fake_set_samplers(NULL, 0);
    memset(s_fake_block_template, 0, sizeof(s_fake_block_template));
    /* Init-only: a mid-test reset must never forget a record that is still live. */
    s_fake_program_table = (nt_gfx_fake_program_t *)calloc((size_t)s_fake_max_pipelines + 1U, sizeof(nt_gfx_fake_program_t));
    s_fake_pipeline_programs = (uint32_t *)calloc((size_t)s_fake_max_pipelines + 1U, sizeof(uint32_t));
    s_fake_buffer_live = (bool *)calloc((size_t)s_fake_max_buffers + 1U, sizeof(bool));
    s_fake_texture_live = (bool *)calloc((size_t)s_fake_max_textures + 1U, sizeof(bool));
    NT_ASSERT(s_fake_program_table && s_fake_pipeline_programs && s_fake_buffer_live && s_fake_texture_live && "gfx fake backend init: out of memory");
}

void nt_gfx_backend_shutdown(void) {
    free(s_fake_program_table);
    free(s_fake_pipeline_programs);
    free(s_fake_buffer_live);
    free(s_fake_texture_live);
    free(s_fake_last_texture_data);
    s_fake_program_table = NULL;
    s_fake_pipeline_programs = NULL;
    s_fake_buffer_live = NULL;
    s_fake_texture_live = NULL;
    s_fake_capture_texture_data = false;
    s_fake_last_texture_data = NULL;
    s_fake_last_texture_data_size = 0;
    s_fake_max_pipelines = 0;
    s_fake_max_buffers = 0;
    s_fake_max_textures = 0;
}

bool nt_gfx_backend_take_context_loss(void) {
    const bool loss = s_fake_loss_pending;
    s_fake_loss_pending = false;
    return loss;
}

bool nt_gfx_backend_query_context_lost(void) { return s_fake_context_lost; }

void nt_gfx_backend_check_timer_disjoint(void) {}

/* The GL rects the front end hands the backend, after its top-left -> bottom-left flip. */
static int s_last_scissor_rect[4];
static int s_last_viewport_rect[4];
static int s_scissor_history[NT_GFX_FAKE_HISTORY_CAPACITY][4]; /* a ring of the newest backend scissor rects */
static uint32_t s_scissor_count;
const int *nt_gfx_fake_last_scissor_rect(void) { return s_last_scissor_rect; }
const int *nt_gfx_fake_last_viewport_rect(void) { return s_last_viewport_rect; }
uint32_t nt_gfx_fake_scissor_count(void) { return s_scissor_count; }
const int *nt_gfx_fake_scissor_at(uint32_t index) {
    NT_ASSERT(index < s_scissor_count && s_scissor_count - index <= NT_GFX_FAKE_HISTORY_CAPACITY);
    return s_scissor_history[index % NT_GFX_FAKE_HISTORY_CAPACITY];
}

void nt_gfx_backend_set_scissor(int x, int y, int w, int h) {
    s_last_scissor_rect[0] = x;
    s_last_scissor_rect[1] = y;
    s_last_scissor_rect[2] = w;
    s_last_scissor_rect[3] = h;
    memcpy(s_scissor_history[s_scissor_count % NT_GFX_FAKE_HISTORY_CAPACITY], s_last_scissor_rect, sizeof(s_last_scissor_rect));
    s_scissor_count++;
}

void nt_gfx_backend_begin_pass(const nt_pass_desc_t *desc, uint32_t render_target_backend, uint16_t width, uint16_t height) {
    nt_gfx_backend_set_scissor(0, 0, width, height); /* as the GL backend: a pass starts with the whole-target box */
    s_fake_last_pass_desc = *desc;
    s_fake_last_pass_target = render_target_backend;
    s_fake_last_pass_width = width;
    s_fake_last_pass_height = height;
    if (s_fake_pass_target_count < NT_GFX_FAKE_HISTORY_CAPACITY) {
        s_fake_pass_targets[s_fake_pass_target_count++] = render_target_backend;
    }
}

void nt_gfx_backend_end_pass(const nt_pass_desc_t *desc, uint32_t resolve_backend, uint16_t width, uint16_t height) {
    (void)desc;
    if (resolve_backend != 0) {
        nt_gfx_backend_set_scissor(0, 0, width, height); /* as the GL backend: the resolve blit honors the scissor */
    }
    s_fake_last_pass_resolve = resolve_backend;
}

void nt_gfx_backend_clear(const nt_clear_desc_t *desc) { s_fake_last_clear_desc = *desc; }

void nt_gfx_backend_set_viewport(int x, int y, int w, int h) {
    s_last_viewport_rect[0] = x;
    s_last_viewport_rect[1] = y;
    s_last_viewport_rect[2] = w;
    s_last_viewport_rect[3] = h;
}

static int s_last_read_rect[4];

const int *nt_gfx_fake_last_read_rect(void) { return s_last_read_rect; }

/* Synthetic readback: r = GL row, g = column, bottom-left order like glReadPixels,
 * so the shared-layer Y-flip is observable (out row 0 must carry GL row h-1). */
bool nt_gfx_backend_read_pixels(uint32_t render_target_backend, int x, int y, int w, int h, void *out_rgba8) {
    (void)render_target_backend;
    s_last_read_rect[0] = x;
    s_last_read_rect[1] = y;
    s_last_read_rect[2] = w;
    s_last_read_rect[3] = h;
    uint8_t *p = (uint8_t *)out_rgba8;
    for (int row = 0; row < h; row++) {
        for (int col = 0; col < w; col++) {
            size_t i = (((size_t)row * (size_t)w) + (size_t)col) * 4U;
            p[i + 0U] = (uint8_t)(row & 0xFF);
            p[i + 1U] = (uint8_t)(col & 0xFF);
            p[i + 2U] = 0x40U;
            p[i + 3U] = 0xFFU;
        }
    }
    return !s_fake_context_lost; /* as the GL backend: a read on a lost context fails */
}

#if !defined(NT_PLATFORM_WEB)
/* Readback without a GPU: every read is done at once and returns zeroed bytes; the never-read
   assert lives in the GL backend. */
static uint8_t s_fake_readback[64U * 64U * 4U];

void nt_gfx_backend_read_pixels_to_buffer(uint32_t render_target_backend, int x, int y, int w, int h, uint32_t buffer_backend) {
    (void)render_target_backend;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)buffer_backend;
}

const void *nt_gfx_backend_wait_buffer(uint32_t buffer_backend) {
    (void)buffer_backend;
    return s_fake_readback;
}
#endif

uint32_t nt_gfx_backend_create_shader(const nt_shader_desc_t *desc) {
    (void)desc;
    if (s_fake_context_lost) {
        return 0; /* GL creates no name on a lost context */
    }
    return 1;
}

void nt_gfx_backend_destroy_shader(uint32_t backend_handle) { (void)backend_handle; }

bool nt_gfx_backend_create_program(uint32_t vs_backend, uint32_t fs_backend, uint32_t slot, const char *label) {
    s_fake_last_program_label = label;
    s_fake_program_create_count++;
    NT_ASSERT(slot > 0 && slot <= s_fake_max_pipelines && !s_fake_program_table[slot].used && "create_program: the record at the frontend slot must be empty");
    if (s_fake_context_lost) {
        return false; /* GL creates no name on a lost context */
    }
    (void)vs_backend;
    (void)fs_backend;
    s_fake_program_table[slot] = s_fake_program_template;
    memcpy(s_fake_program_table[slot].block_sizes, s_fake_block_template, sizeof(s_fake_block_template));
    s_fake_program_table[slot].label = label;
    return true;
}

nt_gfx_result_t nt_gfx_backend_finish_program(uint32_t backend_handle, bool poll) {
    (void)poll;
    NT_ASSERT(backend_handle != 0 && backend_handle <= s_fake_max_pipelines && s_fake_program_table[backend_handle].used && "finish_program: requires a live record");
    if (s_fake_fail_program_link) {
        s_fake_fail_program_link = false;
        return NT_GFX_RESULT_CONTEXT_LOST;
    }
    const char *label = s_fake_program_table[backend_handle].label;
    if (s_fake_hold_program_links || (s_fake_hold_program_label != NULL && label != NULL && strcmp(label, s_fake_hold_program_label) == 0)) {
        return NT_GFX_RESULT_UNREADY;
    }
    return NT_GFX_RESULT_ACCEPTED;
}

void nt_gfx_backend_destroy_program(uint32_t backend_handle) {
    NT_ASSERT(backend_handle != 0 && backend_handle <= s_fake_max_pipelines && s_fake_program_table[backend_handle].used && "destroy_program: requires a live record");
    memset(&s_fake_program_table[backend_handle], 0, sizeof(s_fake_program_table[backend_handle]));
}

void nt_gfx_backend_create_pipeline(const nt_pipeline_desc_t *desc, uint32_t program_backend, uint32_t slot) {
    s_fake_pipeline_create_count++;
    s_fake_last_pipeline_desc = *desc;
    s_fake_pipeline_programs[slot] = program_backend;
}

void nt_gfx_backend_destroy_pipeline(uint32_t backend_handle) { (void)backend_handle; }

bool nt_gfx_backend_create_vertex_input(const nt_vertex_input_desc_t *desc, uint32_t vbo_backend, uint32_t ibo_backend, uint32_t slot) {
    (void)vbo_backend;
    (void)ibo_backend;
    (void)slot;
    s_fake_vertex_input_create_count++;
    s_fake_last_vertex_input_layout = desc->layout;
    return !s_fake_context_lost; /* GL creates no name on a lost context */
}

void nt_gfx_backend_destroy_vertex_input(uint32_t backend_handle) { (void)backend_handle; }

void nt_gfx_backend_register_instance_layout(uint32_t slot, const nt_vertex_layout_t *layout) {
    (void)slot;
    (void)layout;
}

void nt_gfx_backend_bind_vertex_input(uint32_t backend_handle, uint32_t layout_slot, uint32_t buffer_backend, uint32_t byte_offset) {
    NT_ASSERT(backend_handle != 0 && "bind_vertex_input: requires a live handle");
    s_fake_bind_vertex_input_count++;
    s_fake_last_bound_vertex_input = backend_handle;
    if (layout_slot != 0) {
        s_fake_last_instance_offset = byte_offset;
        s_fake_last_instance_vertex_input = backend_handle;
        s_fake_last_instance_buffer = buffer_backend;
        s_fake_last_instance_layout = layout_slot;
    }
}

bool nt_gfx_backend_create_buffer(const nt_buffer_desc_t *desc, uint32_t slot) {
    NT_ASSERT(slot > 0 && slot <= s_fake_max_buffers && !s_fake_buffer_live[slot] && "create_buffer: the record at the frontend slot must be empty");
    s_fake_last_buffer_desc = *desc;
#if !defined(NT_PLATFORM_WEB)
    NT_ASSERT((desc->type != NT_BUFFER_READBACK || desc->size <= sizeof(s_fake_readback)) && "fake create_buffer: readback larger than the fake storage");
#endif
    const bool lose = (s_fake_lose_buffer_creates & 1U) != 0;
    s_fake_lose_buffer_creates >>= 1U;
    if (lose) {
        s_fake_context_lost = true;
        s_fake_loss_pending = true;
    }
    if (s_fake_context_lost) {
        return false; /* GL creates no name on a lost context */
    }
    /* Hash at the upload boundary: the only place the GPU-form bytes exist. */
    if (desc->data != NULL && desc->size > 0) {
        uint32_t h = nt_hash32(desc->data, desc->size).value;
        if (desc->type == NT_BUFFER_INDEX) {
            s_fake_last_index_buffer_hash = h;
        } else if (desc->type == NT_BUFFER_VERTEX) {
            s_fake_last_vertex_buffer_hash = h;
        }
    }
    s_fake_buffer_live[slot] = true;
    return true;
}

void nt_gfx_backend_destroy_buffer(uint32_t backend_handle) {
    NT_ASSERT(backend_handle != 0 && backend_handle <= s_fake_max_buffers && s_fake_buffer_live[backend_handle] && "destroy_buffer: requires a live record");
    s_fake_buffer_live[backend_handle] = false;
}

bool nt_gfx_backend_create_texture(const nt_texture_desc_t *desc, uint32_t slot) {
    NT_ASSERT(slot > 0 && slot <= s_fake_max_textures && !s_fake_texture_live[slot] && "create_texture: the record at the frontend slot must be empty");
    s_fake_last_texture_desc = *desc;
    s_fake_texture_create_count++;
    if (s_fake_capture_texture_data) {
        free(s_fake_last_texture_data);
        s_fake_last_texture_data = NULL;
        s_fake_last_texture_data_size = 0;
    }
    if (s_fake_context_lost) {
        return false; /* glGenTextures returns no name on a lost context */
    }
    if (s_fake_capture_texture_data && desc->data != NULL) {
        const uint64_t bytes = nt_texture_level_bytes(desc->format, desc->width, desc->height) * (desc->layers != 0 ? desc->layers : 1U);
        if (bytes > 0U && bytes <= SIZE_MAX) {
            s_fake_last_texture_data = (uint8_t *)malloc((size_t)bytes);
            if (s_fake_last_texture_data != NULL) {
                memcpy(s_fake_last_texture_data, desc->data, (size_t)bytes);
                s_fake_last_texture_data_size = (size_t)bytes;
            }
        }
    }
    s_fake_texture_live[slot] = true;
    return true;
}

void nt_gfx_backend_destroy_texture(uint32_t backend_handle) {
    NT_ASSERT(backend_handle != 0 && backend_handle <= s_fake_max_textures && s_fake_texture_live[backend_handle] && "destroy_texture: requires a live record");
    s_fake_texture_live[backend_handle] = false;
    s_fake_last_destroyed_texture = backend_handle;
    s_fake_texture_destroy_count++;
}

bool nt_gfx_backend_create_render_target(const uint32_t textures[NT_GFX_RT_ATTACHMENTS], uint32_t slot, const char *label, uint16_t width, uint16_t height, nt_texture_format_t color,
                                         nt_texture_format_t depth) {
    NT_ASSERT(textures[NT_GFX_RT_COLOR] != 0 || textures[NT_GFX_RT_DEPTH] != 0);
    (void)slot;
    s_fake_render_target_create_count++;
    if (s_fake_context_lost) {
        return false; /* GL creates no name on a lost context */
    }
    s_fake_last_color_texture_backend = textures[NT_GFX_RT_COLOR];
    s_fake_last_depth_texture_backend = textures[NT_GFX_RT_DEPTH];
    return true;
}

void nt_gfx_backend_destroy_render_target(uint32_t backend_handle) {
    (void)backend_handle;
    s_fake_render_target_destroy_count++;
}

static void fake_bind_texture(uint32_t backend_handle, uint32_t slot) {
    NT_ASSERT(backend_handle != 0 && "bind_texture: requires a live handle");
    if (s_fake_bound_texture_count < NT_GFX_FAKE_HISTORY_CAPACITY) {
        s_fake_bound_texture_slots[s_fake_bound_texture_count] = slot;
        s_fake_bound_textures[s_fake_bound_texture_count++] = backend_handle;
    }
}

void nt_gfx_backend_update_buffer(uint32_t backend_handle, uint32_t offset, const void *data, uint32_t size) {
    (void)backend_handle;
    s_fake_last_update_buffer_offset = offset;
    s_fake_last_update_buffer_data = data;
    s_fake_last_update_buffer_size = size;
    s_fake_update_buffer_count++;
}

void nt_gfx_backend_begin_segment(const char *name) { (void)name; }
void nt_gfx_backend_end_segment(void) {}
void nt_gfx_backend_drop_timer_segments(void) {}

// NOLINTNEXTLINE(readability-non-const-parameter) — out param signature must match real backend
bool nt_gfx_backend_poll_segment_time_ns(const char *name, uint64_t *out_ns) {
    (void)name;
    (void)out_ns;
    return false;
}

void nt_gfx_backend_set_gpu_timing_enabled(bool enabled) { (void)enabled; }

bool nt_gfx_backend_is_gpu_timing_supported(void) { return false; }

uint32_t nt_gfx_backend_create_sampler(const nt_sampler_desc_t *desc) {
    (void)desc;
    if (s_fake_lose_context_on_sampler_create) {
        s_fake_lose_context_on_sampler_create = false;
        s_fake_context_lost = true;
        s_fake_loss_pending = true;
    }
    if (s_fake_context_lost) {
        return 0; /* GL creates no name on a lost context */
    }
    static uint32_t s_counter;
    return ++s_counter; /* unique id so tests can differentiate samplers */
}

void nt_gfx_backend_destroy_sampler(uint32_t backend_handle) { (void)backend_handle; }

static void fake_bind_sampler(uint32_t backend_handle, uint32_t slot) {
    if (slot < NT_GFX_MAX_TEXTURE_SLOTS) {
        s_fake_last_sampler[slot] = backend_handle;
    }
    s_fake_bind_sampler_count++;
}

void nt_gfx_backend_bind_texture_unit(uint32_t texture_backend, uint32_t sampler_backend, uint32_t slot) {
    fake_bind_texture(texture_backend, slot);
    fake_bind_sampler(sampler_backend, slot);
}

void nt_gfx_backend_update_texture(uint32_t backend_handle, nt_texture_rect_t rect, nt_texture_format_t format, const void *data) {
    if (s_fake_update_texture_count < NT_GFX_FAKE_HISTORY_CAPACITY) {
        s_fake_update_texture_rects[s_fake_update_texture_count] =
            (nt_gfx_fake_update_texture_rect_t){.level = rect.level, .layer = rect.layer, .x = rect.x, .y = rect.y, .w = rect.w, .h = rect.h, .data = data};
    }
    s_fake_update_texture_count++;
    (void)backend_handle;
    (void)format;
    (void)data;
}

void nt_gfx_backend_bind_pipeline(uint32_t backend_handle) {
    NT_ASSERT(backend_handle != 0 && "bind_pipeline: requires a live handle");
    s_fake_bind_pipeline_count++;
    s_fake_bound_pipeline = backend_handle;
}

void nt_gfx_backend_bind_uniform_buffer(uint32_t backend_handle, uint32_t slot, uint32_t offset, uint32_t size) {
    NT_ASSERT(backend_handle != 0 && "bind_uniform_buffer: requires a live handle");
    if (s_fake_ubo_bind_count < NT_GFX_FAKE_HISTORY_CAPACITY) {
        s_fake_ubo_binds[s_fake_ubo_bind_count] = (nt_gfx_fake_ubo_bind_t){backend_handle, slot, offset, size};
    }
    s_fake_ubo_bind_count++;
}

void nt_gfx_backend_draw(uint32_t first_vertex, uint32_t num_vertices, uint32_t instance_count) { fake_record_draw(0, 0, first_vertex, num_vertices, instance_count, NT_INDEX_NONE); }

void nt_gfx_backend_draw_indexed(uint32_t first_index, uint32_t num_indices, uint32_t instance_count, uint8_t index_type) {
    fake_record_draw(first_index, num_indices, 0, 0, instance_count, index_type);
}

bool nt_gfx_backend_recreate_all_resources(void) {
    s_fake_backend_restore_count++;
    s_fake_loss_pending = false; /* a fresh context, like the web backend's */
    /* As in GL: a context that cannot be created keeps the dead records. */
    if (s_fake_fail_next_backend_restore_lost) {
        s_fake_fail_next_backend_restore_lost = false;
        s_fake_context_lost = true;
        return false;
    }
    /* The front-end drops husks without a destroy call, so the tables are released here, as in GL. */
    memset(s_fake_program_table, 0, ((size_t)s_fake_max_pipelines + 1U) * sizeof(nt_gfx_fake_program_t));
    memset(s_fake_buffer_live, 0, ((size_t)s_fake_max_buffers + 1U) * sizeof(bool));
    memset(s_fake_texture_live, 0, ((size_t)s_fake_max_textures + 1U) * sizeof(bool));
    if (s_fake_lose_context_during_next_restore) {
        s_fake_lose_context_during_next_restore = false;
        s_fake_loss_pending = true;
        s_fake_context_lost = true;
    }
    return true;
}

nt_gfx_gpu_caps_t nt_gfx_gl_ctx_detect_gpu_caps(void) {
    s_fake_gpu_caps_probe_count++;
    if (s_fake_context_lost) {
        return (nt_gfx_gpu_caps_t){0}; /* a lost GL context answers every query with nothing */
    }
    return (nt_gfx_gpu_caps_t){.max_texture_size = 4096,
                               .has_float_render_target = true,
                               .has_float_texture_linear = true,
                               .sample_counts = {[NT_TEXTURE_FORMAT_RGBA8] = 1 | 2 | 4 | 8,
                                                 [NT_TEXTURE_FORMAT_R8] = 1 | 2 | 4 | 8,
                                                 [NT_TEXTURE_FORMAT_RGBA16F] = 1 | 4,
                                                 [NT_TEXTURE_FORMAT_DEPTH16] = 1 | 2 | 4 | 8,
                                                 [NT_TEXTURE_FORMAT_DEPTH24] = 1 | 2 | 4 | 8,
                                                 [NT_TEXTURE_FORMAT_DEPTH32F] = 1 | 2 | 4 | 8},
                               .uniform_buffer_offset_alignment = s_fake_uniform_buffer_offset_alignment};
}
