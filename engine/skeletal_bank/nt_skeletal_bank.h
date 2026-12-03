#ifndef NT_SKELETAL_BANK_H
#define NT_SKELETAL_BANK_H

#include <stdint.h>

#include "graphics/nt_gfx.h"
#include "skeletal/nt_skeletal.h"
#include "skin_comp/nt_deformation_binding.h"

/*
 * Runtime-baked GPU skinning-matrix banks for crowds (skeletal spec, Baked
 * playback: runtime banks). Retains neither CPU texels nor asset pointers;
 * clip timing lives in caller-owned clip_storage.
 */

/* Per-clip timing and layout entry written into caller-owned clip_storage. */
typedef struct {
    double duration;
    double inv_step; /* (sample_count - 1) / duration when sample_count >= 2, else 0 */
    uint32_t sample_count;
    uint32_t first_frame; /* global frame index of sample 0 */
} nt_skeletal_bank_clip_t;

_Static_assert(sizeof(nt_skeletal_bank_clip_t) == 24, "nt_skeletal_bank_clip_t is 24 bytes");

/* Skeleton, binding, and clip views are borrowed only during nt_skeletal_bank_bake.
 * Each live bank needs its own exclusive clip_storage kept unchanged until the
 * next bake or shutdown (use a separate array when preparing a replacement bank). */
typedef struct {
    const nt_skeletal_skeleton_t *skeleton;
    const nt_skin_binding_t *binding;
    const nt_skeletal_clip_t *const *clips; /* clip_count non-NULL clip views */
    nt_skeletal_bank_clip_t *clip_storage;  /* exclusive caller-owned array of clip_count entries */
    uint32_t clip_count;                    /* >= 1 */
    nt_texture_format_t format;             /* NT_TEXTURE_FORMAT_RGBA32F or NT_TEXTURE_FORMAT_RGBA16F */
    uint16_t width;                         /* texels per row; 0 = min(2048, gpu_caps.max_texture_size) */
    float fp16_tolerance;                   /* max per-axis translation error in scene units (> 0 for RGBA16F; ignored for RGBA32F) */
    const char *label;                      /* optional static debug label; NULL uses "skeletal_bank" */
} nt_skeletal_bank_desc_t;

/* Caller-owned bank; zero-initialize before first bake. Fields are read-only outside bake/shutdown. */
typedef struct {
    const nt_skeletal_bank_clip_t *clips; /* borrowed desc->clip_storage; NULL before first bake or after shutdown */
    uint32_t clip_count;
    uint32_t frame_count;
    nt_texture_t texture; /* owned GPU texture; check nt_gfx_texture_ready(bank.texture) (a post-bake loss leaves a non-zero husk) */
    uint16_t width;
    uint16_t height;
    uint16_t frames_per_row;
    uint16_t texels_per_frame; /* 3 * palette_count */
} nt_skeletal_bank_t;

/* Replaces any prior texture/husk, fills clip_storage, bakes all clip frames
 * into one transient staging workspace, uploads one NEAREST texture, and frees
 * staging. Call before the first nt_gfx_begin_pass or after nt_gfx_end_frame.
 * On context loss fills clip_storage and layout with texture INVALID so lookup
 * stays safe while lost; check nt_gfx_texture_ready(bank.texture) and rebake
 * after restore. */
void nt_skeletal_bank_bake(nt_skeletal_bank_t *bank, const nt_skeletal_bank_desc_t *desc);

/* Pure O(1) lookup for clip_index at time in [0, clip.duration] seconds; no
 * allocations or GPU calls. Returned binding borrows bank->texture and stays
 * valid until the next nt_skeletal_bank_bake, nt_skeletal_bank_shutdown, or
 * graphics context loss. */
nt_deformation_binding_t nt_skeletal_bank_lookup(const nt_skeletal_bank_t *bank, uint32_t clip_index, double time);

/* Destroys bank->texture (if valid) and zeroes bank; idempotent on a zeroed
 * bank. When bank->texture is valid, call before nt_gfx_shutdown and before
 * the first nt_gfx_begin_pass or after nt_gfx_end_frame (gfx frame rule). */
void nt_skeletal_bank_shutdown(nt_skeletal_bank_t *bank);

#endif /* NT_SKELETAL_BANK_H */
