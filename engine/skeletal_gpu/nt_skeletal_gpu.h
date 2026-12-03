#ifndef NT_SKELETAL_GPU_H
#define NT_SKELETAL_GPU_H

#include <stdint.h>

#include "core/nt_types.h"
#include "graphics/nt_gfx.h"
#include "skeletal/nt_skeletal.h"
#include "skin_comp/nt_deformation_binding.h"

/* CPU palettes share one RGBA32F texture: begin_frame -> reserve* -> flush -> consuming passes.
 * Each P-entry palette occupies 3*P contiguous texels in one row; texel (x + 3p + r, y) holds row r of B[p].
 * Bindings expire at begin_frame or graphics invalidation; they carry no stamp. begin_frame asserts once per gfx frame. */

/* width = 3 * max palette count makes every frame one row: no row tail is
 * wasted in the texture or in the flush upload. */
typedef struct {
    uint16_t width;  /* texels per row; 0 = min(2048, gpu_caps.max_texture_size) */
    uint16_t height; /* rows; capacity = width * height texels, overflow asserts */
} nt_skeletal_gpu_desc_t;

/* 2048 x 4 texels = 128 KB staging + 128 KB texture: 24 frames of 100 joints; raise height for crowds. */
static inline nt_skeletal_gpu_desc_t nt_skeletal_gpu_desc_defaults(void) { return (nt_skeletal_gpu_desc_t){.width = 0, .height = 4}; }

/* Caller-owned dynamic GPU palette pool; zero-initialize before init.
 * Fields are read-only outside nt_skeletal_gpu_* functions. */
typedef struct {
    float *staging;     /* width * height RGBA32F texels (4 floats each); freed by shutdown */
    uint64_t gfx_frame; /* gfx frame_sequence of the last begin_frame */
    nt_texture_t texture;
    uint16_t width;
    uint16_t height;
    uint16_t cursor_x;
    uint16_t cursor_y;
    bool initialized;
} nt_skeletal_gpu_t;

/* Requires nt_gfx_init. Zero-initialize `gpu` before first init. Allocates
 * gpu->staging (asserts on failure) and creates gpu->texture; no other
 * allocation afterwards. */
void nt_skeletal_gpu_init(nt_skeletal_gpu_t *gpu, const nt_skeletal_gpu_desc_t *desc);
/* Destroys gpu->texture, frees gpu->staging, and zeroes *gpu; idempotent on a
 * zeroed struct. */
void nt_skeletal_gpu_shutdown(nt_skeletal_gpu_t *gpu);
/* Destroys and recreates gpu->texture after a context loss; staging survives
 * but the next frame rewrites it. A loss during it is retried by the next restore.
 * No-op on an uninitialized struct. */
void nt_skeletal_gpu_restore_gpu(nt_skeletal_gpu_t *gpu);

/* Resets the frame cursor; every earlier binding and reserved pointer from this
 * pool is invalid. Once per gfx frame after nt_gfx_begin_frame; a second call
 * on the same pool in one gfx frame asserts. */
void nt_skeletal_gpu_begin_frame(nt_skeletal_gpu_t *gpu);

/* Reserves a frame of `count` palette entries and returns the staging pointer
 * to fill (nt_skin_palette_build with capacity = count). Writes the binding
 * of that frame (borrowing gpu->texture). No GL call. Asserts: count > 0,
 * 3*count <= gpu->width, capacity. Valid until this pool's next begin_frame. */
nt_skeletal_mat34_t *nt_skeletal_gpu_reserve(nt_skeletal_gpu_t *gpu, uint16_t count, nt_deformation_binding_t *out_binding);

/* Uploads every row touched since begin_frame as one rectangle (0, 0,
 * gpu->width, rows); the unreserved tail of the last row rides along, nothing
 * reads it. Call once per frame after the last palette write and before the
 * first pass; a second call re-uploads the same bytes. */
void nt_skeletal_gpu_flush(nt_skeletal_gpu_t *gpu);

#endif /* NT_SKELETAL_GPU_H */
