#ifndef NT_SKELETAL_GPU_H
#define NT_SKELETAL_GPU_H

#include <stdint.h>

#include "core/nt_types.h"
#include "graphics/nt_gfx.h"
#include "skeletal/nt_deformation_binding.h"
#include "skeletal/nt_skeletal.h"

/* CPU palettes share one RGBA32F staging buffer and 1..NT_SKELETAL_GPU_MAX_TEXTURES
 * ring-buffered RGBA32F textures: begin_frame -> reserve* -> flush -> consuming passes.
 * Each P-entry palette occupies 3*P contiguous texels in one row; texel (x + 3p + r, y)
 * holds row r of B[p]. Bindings expire at begin_frame or graphics invalidation; they carry
 * no stamp. begin_frame asserts once per gfx frame and reserve/flush assert current frame. */

#define NT_SKELETAL_GPU_MAX_TEXTURES 3U

/* width = 3 * max palette count makes every frame one row: no row tail is
 * wasted in the texture or in the flush upload. */
typedef struct {
    uint16_t width;        /* texels per row; 0 = min(2048, gpu_caps.max_texture_size) */
    uint16_t height;       /* rows; capacity = width * height texels, overflow asserts */
    uint8_t texture_count; /* ring size: 0 -> 1, valid 1..NT_SKELETAL_GPU_MAX_TEXTURES */
    const char *label;     /* optional static debug label; NULL uses "skeletal_gpu_palettes" */
} nt_skeletal_gpu_desc_t;

/* 2048 x 4 texels = 128 KiB staging + 128 KiB texture: 24 frames of 100 joints; raise height for crowds. */
static inline nt_skeletal_gpu_desc_t nt_skeletal_gpu_desc_defaults(void) { return (nt_skeletal_gpu_desc_t){.width = 0, .height = 4, .texture_count = 1}; }

/* Caller-owned dynamic GPU palette pool; zero-initialize before init.
 * Fields are read-only outside nt_skeletal_gpu_* functions. */
typedef struct {
    float *staging;     /* width * height RGBA32F texels (4 floats each); NULL before init or after shutdown */
    uint64_t gfx_frame; /* gfx frame_sequence of the last begin_frame */
    nt_texture_t textures[NT_SKELETAL_GPU_MAX_TEXTURES];
    const char *label;
    uint16_t width;
    uint16_t height;
    uint16_t cursor_x;
    uint16_t cursor_y;
    uint8_t texture_count;
    uint8_t texture_index;
} nt_skeletal_gpu_t;

/* Requires nt_gfx_init. Zero-initialize `gpu` before first init. Allocates
 * gpu->staging (asserts on failure) and creates texture_count textures; no
 * other allocation afterwards. */
void nt_skeletal_gpu_init(nt_skeletal_gpu_t *gpu, const nt_skeletal_gpu_desc_t *desc);
/* Destroys live textures, frees gpu->staging, and zeroes *gpu; idempotent on a
 * zeroed struct. When any texture is valid, call before nt_gfx_shutdown and
 * outside active passes (gfx frame rule). */
void nt_skeletal_gpu_shutdown(nt_skeletal_gpu_t *gpu);
/* Destroys and recreates all pool textures after a context loss; staging
 * survives but the next frame rewrites it. A loss during it is retried by the
 * next restore. No-op on an uninitialized struct. */
void nt_skeletal_gpu_restore_gpu(nt_skeletal_gpu_t *gpu);

/* Advances the texture ring (when texture_count > 1) and resets the frame
 * cursor; every earlier binding and reserved pointer from this pool is invalid.
 * Once per gfx frame after nt_gfx_begin_frame; a second call on the same pool
 * in one gfx frame asserts. */
void nt_skeletal_gpu_begin_frame(nt_skeletal_gpu_t *gpu);

/* Reserves a frame of `count` palette entries and returns the staging pointer
 * to fill (nt_skin_palette_build with capacity = count). Writes the binding of
 * that frame (borrowing gpu->textures[gpu->texture_index]). No GL call.
 * Asserts: begin_frame called this gfx frame, count > 0, 3*count <= width,
 * capacity. Valid until this pool's next begin_frame. */
nt_skeletal_mat34_t *nt_skeletal_gpu_reserve(nt_skeletal_gpu_t *restrict gpu, uint16_t count, nt_deformation_binding_t *restrict out_binding);

/* Uploads every row touched since begin_frame to the active ring texture as one
 * rectangle (0, 0, gpu->width, rows); the unreserved tail of the last row rides
 * along, nothing reads it. Call once per frame after the last palette write and
 * before the first pass; a second call re-uploads the same bytes. */
void nt_skeletal_gpu_flush(nt_skeletal_gpu_t *gpu);

#endif /* NT_SKELETAL_GPU_H */
