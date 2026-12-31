#ifndef NT_GFX_FAKE_H
#define NT_GFX_FAKE_H

#include "graphics/nt_gfx.h"

/* Subsequent links copy this sampler list; reset clears observations, not this list.
 * Needed directly only where the test makes the shaders itself (postfx, materials). */
void nt_gfx_fake_set_samplers(const char *const *names, uint8_t count);
/* A NULL list means float class, or 2D type, for every sampler. */
void nt_gfx_fake_set_samplers_typed(const char *const *names, const uint8_t *sampler_classes, const uint8_t *texture_types, uint8_t count);

/* A new shader pair whose program has exactly the active samplers `names`, in a desc with default
 * state. The fake ignores shader source, so the stages are placeholders. */
nt_pipeline_desc_t nt_gfx_fake_pipeline_desc(const char *const *names, uint8_t count);
nt_pipeline_t nt_gfx_fake_make_pipeline(const char *const *names, uint8_t count);
nt_pipeline_t nt_gfx_fake_make_pipeline_typed(const char *const *names, const uint8_t *sampler_classes, const uint8_t *texture_types, uint8_t count);

/* Subsequent links use a uniform block of `size` bytes at slot (0 = none) -- the size a draw
 * requires bound there. Kept until changed or until gfx init clears it. */
void nt_gfx_fake_set_block(uint32_t slot, uint32_t size);

/* Draw trace: recorded by the fake backend, so the engine's draw path stays
 * free of test bookkeeping. pipeline is the FRONTEND handle of the pipeline the
 * fake backend last bound, program the slot its shader pair links in. */
typedef struct {
    nt_pipeline_t pipeline;
    uint32_t program;
    uint32_t first_index;  /* indexed draws only */
    uint32_t num_indices;  /* 0 on a non-indexed draw */
    uint32_t first_vertex; /* non-indexed draws only */
    uint32_t num_vertices; /* non-indexed draws only */
    uint32_t instance_count;
    uint8_t index_type; /* NT_INDEX_NONE on a non-indexed draw */
} nt_gfx_fake_draw_t;

void nt_gfx_fake_draw_trace_reset(bool enabled);
uint32_t nt_gfx_fake_draw_trace_count(void);
nt_gfx_fake_draw_t nt_gfx_fake_draw_trace_at(uint32_t index);
bool nt_gfx_fake_draw_trace_overflowed(void);

/* Test-only backend observations and failure injection. */
uint32_t nt_gfx_fake_last_sampler(uint32_t slot);
uint32_t nt_gfx_fake_bind_sampler_count(void);
uint32_t nt_gfx_fake_last_pass_target(void);
/* Render-target backend slot the last executed end_pass resolved into; 0 = none. */
uint32_t nt_gfx_fake_last_pass_resolve(void);
uint32_t nt_gfx_fake_pass_target_count(void);
uint32_t nt_gfx_fake_pass_target_at(uint32_t index);
uint32_t nt_gfx_fake_bound_texture_count(void);
uint32_t nt_gfx_fake_bound_texture_at(uint32_t index);
uint32_t nt_gfx_fake_bound_texture_slot_at(uint32_t index);
uint32_t nt_gfx_fake_render_target_create_count(void);
uint32_t nt_gfx_fake_render_target_destroy_count(void);
uint32_t nt_gfx_fake_texture_create_count(void);
uint32_t nt_gfx_fake_program_create_count(void);
const char *nt_gfx_fake_last_program_label(void);
uint32_t nt_gfx_fake_pipeline_create_count(void);
uint32_t nt_gfx_fake_bind_pipeline_count(void);
/* The rect of the last backend readback: x, y, w, h with GL bottom-left y. */
const int *nt_gfx_fake_last_read_rect(void);
/* The last GL (bottom-left) scissor and viewport rects the executed frame stream gave the backend. */
const int *nt_gfx_fake_last_scissor_rect(void);
const int *nt_gfx_fake_last_viewport_rect(void);
/* Every backend scissor call, counted; the newest 16 stay readable by their index. */
uint32_t nt_gfx_fake_scissor_count(void);
const int *nt_gfx_fake_scissor_at(uint32_t index);
/* Program links finish in nt_gfx_begin_frame; these act there. Hold keeps every link pending. */
void nt_gfx_fake_hold_program_links(bool hold);
/* Keeps only the link started by the pipeline with this label pending; NULL releases it. */
void nt_gfx_fake_hold_program_link(const char *label);
/* Fails one link while the context still reads live: a dying GPU fails calls before the browser reports the loss. */
void nt_gfx_fake_fail_program_link(void);
/* Loses the context at the create. A live name failure asserts in the GL backend; native tests prove it. */
void nt_gfx_fake_lose_context_on_sampler_create(void);
/* Viewport size the front-end passed to the last begin_pass; 0 for the default framebuffer. */
uint16_t nt_gfx_fake_last_pass_width(void);
uint16_t nt_gfx_fake_last_pass_height(void);
nt_pass_desc_t nt_gfx_fake_last_pass_desc(void);
nt_clear_desc_t nt_gfx_fake_last_clear_desc(void);
nt_texture_desc_t nt_gfx_fake_last_texture_desc(void);
/* Opt-in copy of the base-level pixels handed to the last create_texture; freed by nt_gfx_fake_reset. */
void nt_gfx_fake_capture_texture_data(bool enabled);
const void *nt_gfx_fake_last_texture_data(void);
size_t nt_gfx_fake_last_texture_data_size(void);
/* Desc of the last buffer create the backend saw, failed ones included; pointers are borrowed. */
nt_buffer_desc_t nt_gfx_fake_last_buffer_desc(void);
/* Texture backends passed to the last render-target create; 0 = absent. */
uint32_t nt_gfx_fake_last_color_texture_backend(void);
uint32_t nt_gfx_fake_last_depth_texture_backend(void);
uint32_t nt_gfx_fake_update_texture_count(void);
typedef struct {
    uint8_t level;
    uint16_t layer;
    uint16_t x, y, w, h;
    const void *data; /* the caller's pointer, still readable while its owner keeps the staging alive */
} nt_gfx_fake_update_texture_rect_t;
/* Update i since the last reset (history capacity 16; zero past it). */
nt_gfx_fake_update_texture_rect_t nt_gfx_fake_update_texture_rect_at(uint32_t index);

typedef struct {
    uint32_t buffer_backend, slot, offset, size;
} nt_gfx_fake_ubo_bind_t;

uint32_t nt_gfx_fake_ubo_bind_count(void);
nt_gfx_fake_ubo_bind_t nt_gfx_fake_ubo_bind_at(uint32_t index);
/* Reported as gpu_caps.uniform_buffer_offset_alignment by the next caps probe
 * (init or restore); 256 after nt_gfx_fake_reset, the largest GL permits. */
void nt_gfx_fake_set_uniform_buffer_offset_alignment(uint32_t alignment);
uint32_t nt_gfx_fake_update_buffer_count(void);
/* Borrowed bytes from the last update_buffer call. Valid only until the caller
 * reuses/frees its staging storage; renderer tests inspect it immediately. */
const void *nt_gfx_fake_last_update_buffer_data(void);
uint32_t nt_gfx_fake_last_update_buffer_size(void);
/* nt_hash32 of the bytes the last created VERTEX / INDEX buffer uploaded -- pins that mesh wire
 * decode ran before the upload. Scope is per buffer creation, not per mesh: a mesh that creates no
 * index buffer leaves the previous one readable. Only nt_gfx_fake_reset clears them. */
uint32_t nt_gfx_fake_last_vertex_buffer_hash(void);
uint32_t nt_gfx_fake_last_index_buffer_hash(void);
uint32_t nt_gfx_fake_backend_restore_count(void);
uint32_t nt_gfx_fake_gpu_caps_probe_count(void);
uint32_t nt_gfx_fake_texture_destroy_count(void);
/* Backend handle of the last destroyed texture. */
uint32_t nt_gfx_fake_last_destroyed_texture(void);
void nt_gfx_fake_lose_context_on_buffer_creates(uint8_t mask);
/* A failed web recreate leaves no context: the backend stays lost. */
void nt_gfx_fake_fail_next_backend_restore_lost(void);
/* The recreate succeeds but the context is lost again before begin_frame finishes. */
void nt_gfx_fake_lose_context_during_next_restore(void);
/* Live loss state; true also queues the lost event, which stays until begin_frame takes it, as in a
 * browser. The lose_context_on_* knobs do the same. Creates fail on a lost context, as GL's do. */
void nt_gfx_fake_set_context_lost(bool lost);
/* The browser lost and restored the context before begin_frame: only the latch is set. */
void nt_gfx_fake_lose_and_restore_context(void);
uint32_t nt_gfx_fake_last_update_buffer_offset(void);
uint32_t nt_gfx_fake_last_instance_offset(void);
uint32_t nt_gfx_fake_last_instance_vertex_input(void);
uint32_t nt_gfx_fake_last_instance_buffer(void);         /* instance buffer backend of the last instanced bind */
uint32_t nt_gfx_fake_last_instance_layout(void);         /* instance layout slot of the last instanced bind */
nt_pipeline_desc_t nt_gfx_fake_last_pipeline_desc(void); /* of the last pipeline created; the label is borrowed */
uint32_t nt_gfx_fake_vertex_input_create_count(void);
uint32_t nt_gfx_fake_bind_vertex_input_count(void);
uint32_t nt_gfx_fake_last_bound_vertex_input(void);
nt_vertex_layout_t nt_gfx_fake_last_vertex_input_layout(void);
void nt_gfx_fake_reset(void);

#endif
