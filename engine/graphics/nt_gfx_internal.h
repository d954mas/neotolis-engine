#ifndef NT_GFX_INTERNAL_H
#define NT_GFX_INTERNAL_H

#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "pool/nt_pool.h"

#include <string.h>

extern nt_gfx_device_info_t g_nt_gfx_device_info;

// #region observation storage and owning-site counters
#if NT_GFX_CAPTURE_ENABLED
/* One texture, buffer or the window color in a replay run: how the frame first accesses it, and the run's cached bytes of it. */
typedef struct {
    uint64_t mark_frame;          /* frame_sequence of the last replay frame that accessed it */
    nt_gfx_payload_ref_t payload; /* its bytes while cached names the object */
    uint32_t cached;              /* the handle payload holds the bytes of in this run; 0 = none */
    bool clears;                  /* that access is a pass clearing it whole */
} nt_gfx_content_entry_t;

typedef struct {
    bool request_pending;   /* the next frame records */
    uint32_t marker_depth;  /* tracked in every frame, recorded or not */
    nt_gfx_event_t *base;   /* two halves of capacity records, then two halves of string_capacity bytes, one allocation */
    nt_gfx_event_t *events; /* the half that records; the other holds done */
    char *strings;          /* the strings half that records, swapped with events */
    uint32_t capacity;
    uint32_t string_capacity;
    nt_gfx_capture_view_t view;       /* the recording frame, empty when none records; events and payload_bytes unset; series set in a replay frame */
    nt_gfx_capture_view_t done;       /* the last finished frame */
    nt_gfx_event_t *call;             /* issued-call record being filled; NULL when not recording */
    uint32_t link;                    /* stamped on every reserved record: index + 1 of the open operation's OP record, or the executing command's */
    uint8_t *payload;                 /* the caller's storage of the current or last run */
    uint32_t payload_capacity;        /* payload bytes up to the index, which grows down from there */
    uint32_t payload_bytes;           /* the run's payload so far */
    uint32_t index_count;             /* entries of the run's index */
    uint64_t run;                     /* sequence of the run's first frame while replay frames open; 0 otherwise */
    nt_gfx_points_t points;           /* the current or last run's */
    nt_gfx_content_entry_t *textures; /* by slot, then buffers by slot: one allocation, made when capture_capacity is nonzero */
    nt_gfx_content_entry_t *buffers;
    nt_gfx_content_entry_t window;
} nt_gfx_capture_state_t;

extern nt_gfx_capture_state_t g_nt_gfx_capture;
#endif

#if NT_GFX_CAPTURE_ENABLED
void nt_gfx_backend_capture_initial_state(void);
/* Offset 0 denotes a NULL or empty string, or an inactive capture. */
nt_gfx_capture_string_t nt_gfx_capture_string(const char *s);
/* Replay-frame content reads (see render architecture, Resource contents). */
/* Every level into out (4-byte aligned) in nt_texture_desc_t.data layout when the read fits room: CAPTURED with the
 * stored *bytes, UNSUPPORTED when this platform or driver cannot read the storage exactly, BUDGET, or LOST. */
nt_gfx_content_status_t nt_gfx_backend_read_texture(uint32_t slot, nt_texture_format_t format, uint16_t width, uint16_t height, uint8_t levels, void *out, uint64_t room, uint32_t *bytes);
/* False on a context loss. */
bool nt_gfx_backend_read_buffer(uint32_t slot, uint32_t size, void *out);
/* The depth of the window, the bound pass target, into out when it fits room: rows bottom-up without padding,
 * normalized uint32. CAPTURED with *bytes (0 without a depth buffer), UNSUPPORTED on web, or BUDGET. */
nt_gfx_content_status_t nt_gfx_backend_read_window_depth(uint32_t width, uint32_t height, void *out, uint64_t room, uint32_t *bytes);
nt_gfx_event_t *nt_gfx_capture_reserve_recording(void);
/* Zeroes the next record in place; the caller publishes it by advancing count.
 * NULL only when not recording. A full array asserts.
 * Only the recording test is inline: every GL call of an unrecorded frame pays one branch. */
static inline nt_gfx_event_t *nt_gfx_capture_reserve(void) { return g_nt_gfx.capture_recording ? nt_gfx_capture_reserve_recording() : NULL; }
/* Arguments and record construction disappear entirely in capture-OFF builds. */
#define NT_GFX_RECORD(event_kind, event_operation, ...)                                                                                                                                                \
    do {                                                                                                                                                                                               \
        nt_gfx_event_t *const event = nt_gfx_capture_reserve();                                                                                                                                        \
        if (event != NULL) {                                                                                                                                                                           \
            event->kind = (event_kind);                                                                                                                                                                \
            event->operation = (uint8_t)(event_operation);                                                                                                                                             \
            __VA_ARGS__;                                                                                                                                                                               \
            g_nt_gfx_capture.view.count++;                                                                                                                                                             \
        }                                                                                                                                                                                              \
    } while (0)
#else
#define NT_GFX_RECORD(...) ((void)0)
#endif

/* One public operation = one BEGIN and one END, in every build. BEGIN declares
 * the operation and its OP record as a wrapper-local scope, so operations
 * nested inside the implementation cannot clobber them. END counts an ACCEPTED
 * result in accepted[op]; capture builds also complete the OP record. */
typedef struct {
    nt_gfx_operation_t operation;
#if NT_GFX_CAPTURE_ENABLED
    nt_gfx_event_t *record; /* NULL when not recorded */
#endif
} nt_gfx_scope_t;

#if NT_GFX_CAPTURE_ENABLED
/* Records the request; the operation's records link to it until its END restores the parent's link. */
static inline nt_gfx_event_t *nt_gfx_begin_record(nt_gfx_operation_t operation, nt_gfx_object_kind_t kind, uint32_t object) {
    nt_gfx_event_t *const event = nt_gfx_capture_reserve();
    if (event != NULL) {
        event->kind = NT_GFX_EVENT_OP;
        event->operation = (uint8_t)operation;
        event->object_kind = (uint8_t)kind;
        event->object = object;
        g_nt_gfx_capture.link = ++g_nt_gfx_capture.view.count;
    }
    return event;
}
#endif

static inline void nt_gfx_end_op(const nt_gfx_scope_t *scope, nt_gfx_result_t result) {
    if (result == NT_GFX_RESULT_ACCEPTED) {
        g_nt_gfx.counters.accepted[scope->operation]++;
    }
#if NT_GFX_CAPTURE_ENABLED
    if (scope->record != NULL) {
        scope->record->result = (uint8_t)result;
        g_nt_gfx_capture.link = scope->record->link;
    }
#endif
}

#if NT_GFX_CAPTURE_ENABLED
#define NT_GFX_BEGIN(scope_op, scope_kind, scope_object) const nt_gfx_scope_t nt_gfx_scope = {(scope_op), nt_gfx_begin_record((scope_op), (scope_kind), (scope_object))}
/* The trailing statements fill the request fields of the OP record. */
#define NT_GFX_BEGIN_REQUEST(scope_op, scope_kind, scope_object, ...)                                                                                                                                  \
    NT_GFX_BEGIN(scope_op, scope_kind, scope_object);                                                                                                                                                  \
    if (nt_gfx_scope.record != NULL) {                                                                                                                                                                 \
        nt_gfx_event_t *const event = nt_gfx_scope.record;                                                                                                                                             \
        __VA_ARGS__;                                                                                                                                                                                   \
    }
/* Creators end with the handle they produced (zero on failure); the result is
 * evaluated first so the implementation has written the handle. */
#define NT_GFX_END_OBJECT(result, created)                                                                                                                                                             \
    do {                                                                                                                                                                                               \
        const nt_gfx_result_t nt_gfx_result = (result);                                                                                                                                                \
        if (nt_gfx_scope.record != NULL) {                                                                                                                                                             \
            nt_gfx_scope.record->object = (created);                                                                                                                                                   \
        }                                                                                                                                                                                              \
        nt_gfx_end_op(&nt_gfx_scope, nt_gfx_result);                                                                                                                                                   \
    } while (0)
#else
/* Request arguments and record construction disappear entirely in capture-OFF builds, so they must be side-effect-free. */
#define NT_GFX_BEGIN(scope_op, scope_kind, scope_object) const nt_gfx_scope_t nt_gfx_scope = {(scope_op)}
#define NT_GFX_BEGIN_REQUEST(scope_op, scope_kind, scope_object, ...) NT_GFX_BEGIN(scope_op, scope_kind, scope_object)
#define NT_GFX_END_OBJECT(result, created) nt_gfx_end_op(&nt_gfx_scope, (result))
#endif
#define NT_GFX_END(result) nt_gfx_end_op(&nt_gfx_scope, (result))
// #endregion

/* ---- Render state machine ---- */

/* States from PASS on are a frame being drawn: the frame rule forbids destroying live objects. */
typedef enum {
    NT_GFX_STATE_IDLE = 0, /* frame open, no pass yet */
    NT_GFX_STATE_ENDED,    /* after init or end_frame: passes wait for begin_frame */
    NT_GFX_STATE_PASS,
    NT_GFX_STATE_DRAWN, /* frame open, a pass has ended */
} nt_gfx_render_state_t;

typedef enum {
    NT_GFX_SAMPLER_CLASS_FLOAT = 0,
    NT_GFX_SAMPLER_CLASS_SHADOW,
    NT_GFX_SAMPLER_CLASS_UINT,
} nt_gfx_sampler_class_t;

typedef struct {
    uint8_t unit;
    uint8_t sampler_class;
    uint8_t texture_type; /* nt_texture_type_t the sampler takes */
} nt_gfx_sampler_info_t;

/* Slot a uniform block name binds to at link: the reserved names first, then the game's list
 * (ends at a NULL entry); NT_GFX_MAX_UNIFORM_BUFFER_SLOTS for an unknown name. */
static inline uint32_t nt_gfx_block_slot(const char *const *game_blocks, const char *name) {
    static const char *const reserved[NT_GFX_SLOT_GAME] = {"Globals", "Material", "Draw"};
    for (uint32_t slot = 0; slot < NT_GFX_SLOT_GAME; slot++) {
        if (strcmp(name, reserved[slot]) == 0) {
            return slot;
        }
    }
    for (uint32_t i = 0; i < NT_GFX_MAX_GAME_BLOCKS && game_blocks[i] != NULL; i++) {
        if (strcmp(name, game_blocks[i]) == 0) {
            return NT_GFX_SLOT_GAME + i;
        }
    }
    return NT_GFX_MAX_UNIFORM_BUFFER_SLOTS;
}

/* ---- Backend function signatures (implemented by each backend) ---- */

/* Program, buffer and texture destroys require a live record; the other destroys accept 0 (no-op, as
 * glDelete*). Every bind requires a live handle -- the front-end owns husk handling.
 * The backend keeps GL-mirror state only; calls name the program or vertex input. */

void nt_gfx_backend_init(const nt_gfx_desc_t *desc);
void nt_gfx_backend_shutdown(void);
/* Returns and clears the latch a lost event sets; C flag, no JS. begin_frame
 * alone takes it. */
bool nt_gfx_backend_take_context_loss(void);
/* Asks the browser directly (JS). The frontend asks at init, in begin_frame while lost and in the
 * restore; the backend asks after failed calls and reads. */
bool nt_gfx_backend_query_context_lost(void);
/* Frames a latched loss waits for the browser's report before it counts as a failure on a live context.
 * Longest delay seen in the field: 388 ms, 64 frames at 165 Hz. Frames, not time: browser tasks run between frames. */
#define NT_GFX_LOSS_REPORT_FRAMES 120

void nt_gfx_backend_check_timer_disjoint(void);
/* width x height is the viewport: the render target's size, or the frame's window size for the default framebuffer.
 * A frame executes whole passes, so end_pass takes the arguments of the pass's begin_pass: the width x height pixels
 * resolve or copy into every attachment of render-target slot resolve_backend (0 = none), then desc's discards apply. */
void nt_gfx_backend_begin_pass(const nt_pass_desc_t *desc, uint32_t render_target_backend, uint16_t width, uint16_t height);
void nt_gfx_backend_end_pass(const nt_pass_desc_t *desc, uint32_t resolve_backend, uint16_t width, uint16_t height);
void nt_gfx_backend_clear(const nt_clear_desc_t *desc);

uint32_t nt_gfx_backend_create_shader(const nt_shader_desc_t *desc);
void nt_gfx_backend_destroy_shader(uint32_t backend_handle);

/* Programs, pipelines, vertex inputs, buffers, textures and render targets: `slot` is the frontend
 * pool slot and the backend handle, and its record is empty on entry. A bool create returns false
 * only on a lost context; a render target on the web also on an incomplete framebuffer. The frontend never passes a husk to a destroy. */

/* Starts the link. */
bool nt_gfx_backend_create_program(uint32_t vs_backend, uint32_t fs_backend, uint32_t slot, const char *label);
/* poll asks the driver whether the link completed (parallel compile) instead of waiting for it.
 * UNREADY while the link runs; ACCEPTED once linked, with uniform locations cached and one texture
 * unit per active sampler element (reflection order, 0..n-1, n <= NT_GFX_MAX_TEXTURE_SLOTS);
 * CONTEXT_LOST on a loss. A link or reflection that fails while the context reads live logs its record; native then asserts, web returns CONTEXT_LOST. */
nt_gfx_result_t nt_gfx_backend_finish_program(uint32_t backend_handle, bool poll);
void nt_gfx_backend_destroy_program(uint32_t backend_handle);

/* Sampler units and classes are immutable program state, recorded at link. */
bool nt_gfx_backend_program_sampler_info(uint32_t program_backend, uint32_t name_hash, nt_gfx_sampler_info_t *out_info);
uint32_t nt_gfx_backend_program_sampler_mask(uint32_t program_backend);
/* Data size per slot of the active uniform blocks the program binds at link; 0 = none. */
const uint32_t *nt_gfx_backend_program_block_sizes(uint32_t program_backend);

/* Fills a CPU record only, so it cannot fail. */
void nt_gfx_backend_create_pipeline(const nt_render_state_t *state, uint32_t program_backend, uint32_t slot);
void nt_gfx_backend_destroy_pipeline(uint32_t backend_handle);

/* Bakes the desc's vertex layout and the given buffer backends into an owned VAO. Restores the
 * previously bound VAO before returning. */
bool nt_gfx_backend_create_vertex_input(const nt_vertex_input_desc_t *desc, uint32_t vbo_backend, uint32_t ibo_backend, uint32_t slot);
void nt_gfx_backend_destroy_vertex_input(uint32_t backend_handle);
/* Stores a validated instance layout at slot 1..NT_GFX_MAX_INSTANCE_LAYOUTS; CPU only. */
void nt_gfx_backend_register_instance_layout(uint32_t slot, const nt_vertex_layout_t *layout);
/* Binds the vertex input's VAO. With layout_slot != 0 it then points that instance layout at
 * byte_offset of buffer_backend unless the VAO already holds this exact tuple. */
void nt_gfx_backend_bind_vertex_input(uint32_t backend_handle, uint32_t layout_slot, uint32_t buffer_backend, uint32_t byte_offset);

/* Frontend: tags a frame storage buffer with its stream, so an instanced bind bounds its
 * range by the stream's `used` bytes without a search. Destroying the buffer clears it. */
void nt_gfx_set_buffer_frame_stream(nt_buffer_t buf, uint32_t stream);

bool nt_gfx_backend_create_buffer(const nt_buffer_desc_t *desc, uint32_t slot);
void nt_gfx_backend_destroy_buffer(uint32_t backend_handle);
void nt_gfx_backend_update_buffer(uint32_t backend_handle, uint32_t offset, const void *data, uint32_t size);

/* Creates the name and every declared level, uploaded from desc->data when it is non-NULL:
 * levels 0..N-1 back to back, N = desc->level_count > 1 ? desc->level_count : 1; a level of an array
 * holds its desc->layers images back to back. */
bool nt_gfx_backend_create_texture(const nt_texture_desc_t *desc, uint32_t slot);
void nt_gfx_backend_destroy_texture(uint32_t backend_handle);
void nt_gfx_backend_update_texture(uint32_t backend_handle, nt_texture_rect_t rect, nt_texture_format_t format, const void *data);

enum { NT_GFX_RT_COLOR, NT_GFX_RT_DEPTH, NT_GFX_RT_ATTACHMENTS };
/* Builds an FBO over live texture backends; 0 = absent attachment. */
bool nt_gfx_backend_create_render_target(const uint32_t textures[NT_GFX_RT_ATTACHMENTS], uint32_t slot, const char *label, uint16_t width, uint16_t height, nt_texture_format_t color,
                                         nt_texture_format_t depth);
void nt_gfx_backend_destroy_render_target(uint32_t backend_handle);

uint32_t nt_gfx_backend_create_sampler(const nt_sampler_desc_t *desc);
void nt_gfx_backend_destroy_sampler(uint32_t backend_handle);
/* slot is the texture unit (0..MAX); the front-end always resolves a real sampler. */
void nt_gfx_backend_bind_texture_unit(uint32_t texture_backend, uint32_t sampler_backend, uint32_t slot);

void nt_gfx_backend_bind_pipeline(uint32_t backend_handle);

/* Scissor and viewport in GL bottom-left pixels: nt_gfx.c flips the public top-left rect (nt_gfx.h)
 * once before recording. The scissor test stays on: begin_pass sets
 * the box and the viewport to the whole target, and a resolve runs with the whole box. The scissor
 * dedup is front-end (nt_gfx.c mirrors it); the viewport and clear-value dedup is the backend GL cache.
 */
void nt_gfx_backend_set_scissor(int x, int y, int w, int h);
void nt_gfx_backend_set_viewport(int x, int y, int w, int h);

/* Framebuffer readback from render target slot render_target_backend (0 = the window).
 * Writes w*h rgba8 pixels into out_rgba8 in raw GL bottom-left order; the single Y-flip
 * to top-left is done in the shared nt_gfx.c layer. Returns false on read failure so the
 * caller never encodes garbage. */
bool nt_gfx_backend_read_pixels(uint32_t render_target_backend, int x, int y, int w, int h, void *out_rgba8);

#if !defined(NT_PLATFORM_WEB)
/* Starts a BGRA8 read into readback buffer slot buffer_backend. */
void nt_gfx_backend_read_pixels_to_buffer(uint32_t render_target_backend, int x, int y, int w, int h, uint32_t buffer_backend);
/* Waits for the last read into the buffer and returns its persistently mapped bytes; a buffer never
 * read asserts. */
const void *nt_gfx_backend_wait_buffer(uint32_t buffer_backend);
#endif

/* Binds [offset, offset + size) of the buffer, validated by the frontend. */
void nt_gfx_backend_bind_uniform_buffer(uint32_t backend_handle, uint32_t slot, uint32_t offset, uint32_t size);

/* instance_count 1 issues the non-instanced call; index_type is NT_INDEX_UINT16 or NT_INDEX_UINT32. */
void nt_gfx_backend_draw(uint32_t first_vertex, uint32_t num_vertices, uint32_t instance_count);
void nt_gfx_backend_draw_indexed(uint32_t first_index, uint32_t num_indices, uint32_t instance_count, uint8_t index_type);

bool nt_gfx_backend_recreate_all_resources(void);

/* GPU caps detection — implemented per-backend. */
nt_gfx_gpu_caps_t nt_gfx_gl_ctx_detect_gpu_caps(void);

// #region GPU timer segments
/* Named GPU TIME_ELAPSED segments. begin/end pairs must be sequential —
 * TIME_ELAPSED cannot nest (one query active at a time). Backend hashes
 * the name internally for slot lookup AND emits glPushDebugGroup so the
 * name shows in RenderDoc / Apitrace (KHR_debug; no-op on WebGL2). */
void nt_gfx_backend_begin_segment(const char *name);
void nt_gfx_backend_end_segment(void);
bool nt_gfx_backend_poll_segment_time_ns(const char *name, uint64_t *out_ns);
void nt_gfx_backend_set_gpu_timing_enabled(bool enabled);
bool nt_gfx_backend_is_gpu_timing_supported(void);
/* Called on context loss: forget all segment GL query ids without trying to
 * delete them (context is gone). Next begin_segment lazy-allocates fresh. */
void nt_gfx_backend_drop_timer_segments(void);
// #endregion

#ifdef NT_TEST_ACCESS
/* Raw GL-mirror reads: a test can pin that destroy cleared an entry without
 * depending on the driver recycling the deleted GL name. */
uint32_t nt_gfx_gl_test_cached_vao(void);
uint32_t nt_gfx_gl_test_cached_program(void);
uint32_t nt_gfx_gl_test_cached_texture(nt_texture_type_t type, uint32_t slot);
uint32_t nt_gfx_gl_test_cached_sampler(uint32_t slot);
#endif

#ifdef NT_TEST_ACCESS
/* Backend handles owned by the frontend caches. */
uint32_t nt_gfx_test_sampler_backend_id(nt_sampler_t s);
uint32_t nt_gfx_test_texture_backend_id(nt_texture_t tex);
uint32_t nt_gfx_test_buffer_backend_id(nt_buffer_t buf);
uint32_t nt_gfx_test_render_target_backend_id(nt_render_target_t rt);
/* Pass-scoped bound state, read from its owner: the front-end. */
uint32_t nt_gfx_test_bound_pipeline(void);
/* Front-end handle that owns a pipeline backend handle (a pool slot). */
nt_pipeline_t nt_gfx_test_pipeline_of_backend(uint32_t backend_handle);
uint32_t nt_gfx_test_bound_vertex_input(void);
bool nt_gfx_test_texture_set_applied(void);
/* The active samplers of a ready pipeline's program. */
bool nt_gfx_test_pipeline_sampler_info(nt_pipeline_t pip, nt_hash32_t name, nt_gfx_sampler_info_t *out_info);
int nt_gfx_test_pipeline_sampler_unit(nt_pipeline_t pip, nt_hash32_t name);
uint32_t nt_gfx_test_pipeline_sampler_mask(nt_pipeline_t pip);
/* Activation staging buffer: current capacity and base pointer (0 / NULL once
 * the idle timer has freed it). Mesh decode and Basis transcode share it. */
uint32_t nt_gfx_test_stage_size(void);
const void *nt_gfx_test_stage_ptr(void);
#endif

#endif /* NT_GFX_INTERNAL_H */
