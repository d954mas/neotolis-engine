#ifndef NT_SKELETAL_BANK_H
#define NT_SKELETAL_BANK_H

#include <stdint.h>

#include "graphics/nt_gfx.h"
#include "skeletal/nt_deformation_binding.h"
#include "skeletal/nt_skeletal.h"

/*
 * Runtime-baked skinning-matrix banks for crowds (skeletal spec, Baked playback:
 * runtime banks).
 *
 * A bank is a caller-owned object that packs B[p] = G[remap[p]] * inverse_bind[p]
 * for one (skeleton, skin_binding) pair and a fixed list of absolute clips into
 * one 2D GPU texture (RGBA32F or RGBA16F, NEAREST, no mips). Texel layout matches
 * nt_skeletal_gpu: each frame is 3 * palette_count contiguous texels on one row;
 * texel (x + 3p + r, y) holds row r of B[p].
 *
 * The bank stores neither CPU texels nor borrowed asset pointers: desc and every
 * skeleton/binding/clip view are borrowed only for the duration of
 * nt_skeletal_bank_bake. On context restore or clip-list replacement, call
 * nt_skeletal_bank_bake again with current views.
 */

/* Borrowed only for the duration of nt_skeletal_bank_bake; nothing is retained after return. */
typedef struct {
    const nt_skeletal_skeleton_t *skeleton;
    const nt_skin_binding_t *binding;
    const nt_skeletal_clip_t *const *clips; /* clip_count non-NULL clip views */
    uint32_t clip_count;                    /* >= 1 */
    nt_texture_format_t format;             /* NT_TEXTURE_FORMAT_RGBA32F or NT_TEXTURE_FORMAT_RGBA16F */
    uint16_t width;                         /* texels per row; 0 = min(2048, gpu_caps.max_texture_size) */
    float fp16_tolerance;                   /* max per-axis translation error in scene units (> 0 for RGBA16F; checked under NT_SKELETAL_CHECKS; ignored for RGBA32F) */
    const char *label;                      /* optional static debug label for the GPU texture; NULL uses "skeletal_bank" */
} nt_skeletal_bank_desc_t;

/* Compact per-clip timing and layout entry owned by nt_skeletal_bank_t.clips. */
typedef struct {
    double duration;
    uint32_t sample_count;
    uint32_t first_frame; /* global frame index of sample 0 */
} nt_skeletal_bank_clip_t;

#ifndef __cplusplus
_Static_assert(sizeof(nt_skeletal_bank_clip_t) == 16, "nt_skeletal_bank_clip_t is 16 bytes");
#endif

/* Caller-owned bank; zero-initialize before the first nt_skeletal_bank_bake call. */
typedef struct {
    nt_skeletal_bank_clip_t *clips; /* single heap allocation owned by bank; freed by bake/shutdown */
    uint32_t clip_count;
    uint32_t frame_count; /* total baked frames across all clips */
    nt_texture_t texture; /* owned GPU texture (INVALID on context loss); destroyed by bake/shutdown */
    uint16_t width;
    uint16_t height;
    uint16_t frames_per_row;
    uint16_t texels_per_frame; /* 3 * palette_count */
} nt_skeletal_bank_t;

/* Validates layout and compatibility, replaces any previous bank texture/husk and
 * clip table, bakes every clip frame (sample -> FK -> palette build) into one
 * zeroed transient staging workspace, and uploads one NEAREST non-mipmapped texture.
 * Releases staging before return.
 *
 * bank must be zero-initialized before its first call; rebaking a live or lost bank
 * replaces it in place. Call before the first nt_gfx_begin_pass or after
 * nt_gfx_end_frame (per the gfx frame rule). Asserts equal rig_compat_id, 3*P <= width,
 * height <= max_texture_size, uint16 origins, FP16 finite |x| <= 65504, and (under
 * NT_SKELETAL_CHECKS) per-axis translation error <= fp16_tolerance. On context loss
 * frees transient staging, leaves bank->texture INVALID, and keeps the validated
 * clip table so the caller checks nt_gfx_texture_ready(bank.texture) and retries bake
 * with current views after restore. */
void nt_skeletal_bank_bake(nt_skeletal_bank_t *bank, const nt_skeletal_bank_desc_t *desc);

/* Pure O(1) lookup for clip_index at time in [0, clip.duration] seconds.
 * Allocates nothing and touches no GPU state. Returns nt_deformation_binding_t
 * carrying bank->texture directly. Grid times (within 2^-20 of a sample) and
 * sample_count == 1 clips return one origin with alpha == 0. */
nt_deformation_binding_t nt_skeletal_bank_lookup(const nt_skeletal_bank_t *bank, uint32_t clip_index, double time);

/* Destroys bank->texture (if valid), frees bank->clips and zeroes bank.
 * Safe to call with NULL, a zero-initialized, or an already-shut-down bank.
 * When bank->texture is valid, call before nt_gfx_shutdown and before the first
 * nt_gfx_begin_pass or after nt_gfx_end_frame (per the gfx frame rule). */
void nt_skeletal_bank_shutdown(nt_skeletal_bank_t *bank);

#endif /* NT_SKELETAL_BANK_H */
