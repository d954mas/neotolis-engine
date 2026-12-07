#ifndef NT_SKELETAL_GPU_H
#define NT_SKELETAL_GPU_H

#include <stdint.h>

#include "core/nt_types.h"
#include "graphics/nt_gfx.h"
#include "skeletal/nt_skeletal.h"

/* Borrowed deformation texture + two frame origins; CPU palettes have x1 == x0,
 * y1 == y0, alpha 0; bank lookups fill both origins. CPU bindings expire at
 * begin_frame or context loss; bank bindings expire at bake, shutdown, or context
 * loss. Origins are x/y pairs, not a linear index: the shader fetches with an
 * ivec2 and vertex attributes have no 32-bit integer type. */
typedef struct {
    nt_texture_t texture;
    uint16_t x0, y0, x1, y1;
    float alpha;
} nt_deformation_binding_t;

_Static_assert(sizeof(nt_deformation_binding_t) == 16, "nt_deformation_binding_t is 16 bytes");

/* CPU palettes share one RGBA32F staging buffer and one RGBA32F texture:
 * begin_frame -> reserve* -> flush -> consuming passes. Each P-entry palette
 * occupies 3*P contiguous texels in one row; texel (x + 3p + r, y) holds row r
 * of B[p]. Bindings expire at begin_frame or graphics invalidation; they carry
 * no stamp. begin_frame asserts once per gfx frame and reserve/flush assert current frame. */

/* width = 3 * max palette count makes every frame one row: no row tail is
 * wasted in the texture or in the flush upload. */
typedef struct {
    uint16_t width;  /* texels per row; 0 = min(2048, gpu_caps.max_texture_size) */
    uint16_t height; /* rows; capacity = width * height texels, overflow asserts */
} nt_skeletal_gpu_desc_t;

/* 2048 x 4 texels = 128 KiB staging + 128 KiB texture: 24 frames of 100 joints; raise height for crowds. */
static inline nt_skeletal_gpu_desc_t nt_skeletal_gpu_desc_defaults(void) { return (nt_skeletal_gpu_desc_t){.width = 0, .height = 4}; }

/* Caller-owned dynamic GPU palette pool; zero-initialize before init.
 * Fields are read-only outside nt_skeletal_gpu_* functions. */
typedef struct {
    float *staging;     /* width * height RGBA32F texels (4 floats each); NULL before init or after shutdown */
    uint64_t gfx_frame; /* gfx frame_sequence of the last begin_frame */
    nt_texture_t texture;
    uint16_t width;
    uint16_t height;
    uint16_t cursor_x;
    uint16_t cursor_y;
} nt_skeletal_gpu_t;

/* Requires nt_gfx_init. Zero-initialize `gpu` before first init. Allocates
 * gpu->staging (asserts on failure) and creates one texture; no other
 * allocation afterwards. */
void nt_skeletal_gpu_init(nt_skeletal_gpu_t *gpu, const nt_skeletal_gpu_desc_t *desc);
/* Destroys the live texture, frees gpu->staging, and zeroes *gpu; idempotent on
 * a zeroed struct. When gpu->texture is valid, call before nt_gfx_shutdown and
 * outside active passes (gfx frame rule). */
void nt_skeletal_gpu_shutdown(nt_skeletal_gpu_t *gpu);
/* Destroys and recreates gpu->texture after a context loss; staging survives
 * but the next frame rewrites it. A loss during it is retried by the next
 * restore. No-op on an uninitialized struct. */
void nt_skeletal_gpu_restore_gpu(nt_skeletal_gpu_t *gpu);

/* Resets the frame cursor; every earlier binding and reserved pointer from this
 * pool is invalid. Once per gfx frame after nt_gfx_begin_frame; a second call
 * on the same pool in one gfx frame asserts. */
void nt_skeletal_gpu_begin_frame(nt_skeletal_gpu_t *gpu);

/* Reserves a frame of `count` palette entries and returns the staging pointer
 * to fill (nt_skin_palette_build with capacity = count). Writes the binding of
 * that frame (borrowing gpu->texture). No GL call.
 * Asserts: begin_frame called this gfx frame, count > 0, 3*count <= width,
 * capacity. Valid until this pool's next begin_frame or shutdown, whichever
 * happens first. */
nt_skeletal_mat34_t *nt_skeletal_gpu_reserve(nt_skeletal_gpu_t *restrict gpu, uint16_t count, nt_deformation_binding_t *restrict out_binding);

/* Uploads every row touched since begin_frame to gpu->texture as one rectangle
 * (0, 0, gpu->width, rows); the unreserved tail of the last row rides along,
 * nothing reads it. Call once per frame after the last palette write and before
 * the first pass; a second call re-uploads the same bytes. */
void nt_skeletal_gpu_flush(nt_skeletal_gpu_t *gpu);

// #region bank
/*
 * Runtime-baked GPU skinning-matrix banks for crowds (skeletal spec, Baked
 * playback: runtime banks). Retains neither CPU texels nor asset pointers;
 * the bank owns its clip timing table and frees it on re-bake or shutdown.
 * Implemented in nt_skeletal_bank.c as a separate TU so games that only use
 * nt_skeletal_gpu_* do not link bank code without LTO.
 */

/* Per-clip timing and layout entry owned by nt_skeletal_bank_t. */
typedef struct {
    double duration;
    double inv_step; /* (sample_count - 1) / duration when sample_count >= 2, else 0 */
    uint32_t sample_count;
    uint32_t first_frame; /* global frame index of sample 0 */
} nt_skeletal_bank_clip_t;

_Static_assert(sizeof(nt_skeletal_bank_clip_t) == 24, "nt_skeletal_bank_clip_t is 24 bytes");

/* Skeleton, binding, and clip views are borrowed only during nt_skeletal_bank_bake. */
typedef struct {
    const nt_skeletal_skeleton_t *skeleton;
    const nt_skin_binding_t *binding;
    const nt_skeletal_clip_t *const *clips; /* clip_count non-NULL clip views */
    uint32_t clip_count;                    /* >= 1 */
    nt_texture_format_t format;             /* NT_TEXTURE_FORMAT_RGBA32F or NT_TEXTURE_FORMAT_RGBA16F */
    uint16_t width;                         /* texels per row; 0 = min(2048, gpu_caps.max_texture_size) */
    float fp16_tolerance;                   /* optional NT_SKELETAL_CHECKS max per-axis translation error in scene units (0 = disabled; ignored for RGBA32F) */
    const char *label;                      /* optional static debug label; NULL uses "skeletal_bank" */
} nt_skeletal_bank_desc_t;

static inline nt_skeletal_bank_desc_t nt_skeletal_bank_desc_defaults(void) {
    return (nt_skeletal_bank_desc_t){
        .format = NT_TEXTURE_FORMAT_RGBA16F,
        .fp16_tolerance = 0.005F,
    };
}

/* Private per-clip root-motion/event table stored inside bank->clips when any
 * baked clip carries root motion or events (NULL otherwise). */
struct nt_skeletal_bank_motion_s;

/* Caller-owned bank; zero-initialize before first bake. Fields are read-only outside bake/shutdown. */
typedef struct {
    nt_skeletal_bank_clip_t *clips;                 /* bank-owned single allocation (clip table + optional motion/events); NULL before first bake or after shutdown */
    const struct nt_skeletal_bank_motion_s *motion; /* non-owning pointer into bank->clips when any clip has root motion or events, else NULL */
    uint32_t clip_count;
    uint32_t frame_count;
    nt_texture_t texture; /* owned GPU texture; check nt_gfx_texture_ready(bank.texture) (a post-bake loss leaves a non-zero husk) */
    uint16_t width;
    uint16_t height;
    uint16_t frames_per_row;
    uint16_t texels_per_frame; /* 3 * palette_count */
} nt_skeletal_bank_t;

/* Replaces any prior texture/husk and owned clip table, bakes all clip frames
 * into one transient staging workspace, uploads one NEAREST texture, and frees
 * staging. Copies any clip root-motion curves and events into bank->clips so
 * baked crowds can unload CPU clip packs afterwards. Call before the first
 * nt_gfx_begin_pass or after nt_gfx_end_frame. On context loss populates clip
 * timing, layout, and motion/events with texture INVALID so lookup and motion
 * getters stay safe while lost; check nt_gfx_texture_ready(bank.texture) and
 * rebake after restore. */
void nt_skeletal_bank_bake(nt_skeletal_bank_t *bank, const nt_skeletal_bank_desc_t *desc);

/* Pure O(1) lookup for clip_index at time in [0, clip.duration] seconds; no
 * allocations or GPU calls. Returned binding borrows bank->texture and stays
 * valid until the next nt_skeletal_bank_bake, nt_skeletal_bank_shutdown, or
 * graphics context loss. */
nt_deformation_binding_t nt_skeletal_bank_lookup(const nt_skeletal_bank_t *bank, uint32_t clip_index, double time);

/* Borrowed root-motion curve for clip_index, or NULL when that clip has no
 * root-motion curve. Valid until the next nt_skeletal_bank_bake or
 * nt_skeletal_bank_shutdown (survives context loss). */
const nt_skeletal_root_motion_t *nt_skeletal_bank_root_motion(const nt_skeletal_bank_t *bank, uint32_t clip_index);

/* Borrowed sorted event array for clip_index; writes *out_count (required) and
 * returns NULL when count is 0. Valid until the next nt_skeletal_bank_bake or
 * nt_skeletal_bank_shutdown (survives context loss). */
const nt_skeletal_event_t *nt_skeletal_bank_events(const nt_skeletal_bank_t *bank, uint32_t clip_index, uint32_t *out_count);

/* Destroys bank->texture (if valid), frees bank->clips, and zeroes bank;
 * idempotent on a zeroed bank. When bank->texture is valid, call before
 * nt_gfx_shutdown and before the first nt_gfx_begin_pass or after
 * nt_gfx_end_frame (gfx frame rule). */
void nt_skeletal_bank_shutdown(nt_skeletal_bank_t *bank);
// #endregion

#endif /* NT_SKELETAL_GPU_H */
