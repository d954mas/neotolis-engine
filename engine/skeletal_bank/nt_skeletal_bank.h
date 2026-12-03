#ifndef NT_SKELETAL_BANK_H
#define NT_SKELETAL_BANK_H

#include <stdint.h>

#include "graphics/nt_gfx.h"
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
 * The bank keeps no CPU copy of baked texels. It copies the skeleton, binding and
 * clip view structs at init and borrows their backing arrays until shutdown, so
 * context-loss recovery destroys the texture husk and rebakes from those live views.
 */

/* Result of nt_skeletal_bank_lookup: two frame origins and linear blend factor.
 * Feed into nt_deformation_binding_t together with bank.texture at the call site. */
typedef struct {
    uint16_t x0, y0, x1, y1;
    float alpha;
} nt_skeletal_bank_lookup_t;

#ifndef __cplusplus
_Static_assert(sizeof(nt_skeletal_bank_lookup_t) == 12, "nt_skeletal_bank_lookup_t is 12 bytes");
#endif

/* Borrowed only for the duration of nt_skeletal_bank_init. The skeleton, binding
 * and clip view structs are copied by value; the arrays those views point to
 * (rest, parent, subtree_end, inverse_bind, remap, base, blocks, joint tables)
 * must remain alive and unchanged until nt_skeletal_bank_shutdown. */
typedef struct {
    const nt_skeletal_skeleton_t *skeleton;
    const nt_skin_binding_t *binding;
    const nt_skeletal_clip_t *const *clips; /* clip_count non-NULL clip views */
    uint32_t clip_count;                    /* >= 1 */
    nt_texture_format_t format;             /* NT_TEXTURE_FORMAT_RGBA32F or NT_TEXTURE_FORMAT_RGBA16F */
    uint16_t width;                         /* texels per row; 0 = min(2048, gpu_caps.max_texture_size) */
    float fp16_tolerance;                   /* max per-axis translation error in scene units (> 0 for RGBA16F; ignored for RGBA32F) */
    const char *label;                      /* optional static debug label for the GPU texture; NULL uses "skeletal_bank" */
} nt_skeletal_bank_desc_t;

/* Per-clip entry owned by nt_skeletal_bank_t.clips. */
typedef struct {
    nt_skeletal_clip_t clip; /* value copy; backing arrays borrowed until shutdown */
    uint32_t first_frame;    /* global frame index of sample 0 */
} nt_skeletal_bank_clip_t;

typedef struct {
    nt_skeletal_skeleton_t skeleton; /* value copy; backing arrays borrowed until shutdown */
    nt_skin_binding_t binding;       /* value copy; backing arrays borrowed until shutdown */
    nt_skeletal_bank_clip_t *clips;  /* single heap allocation owned by the bank; freed by shutdown */
    uint32_t clip_count;
    uint32_t frame_count; /* total baked frames across all clips */
    nt_texture_t texture; /* owned GPU texture (INVALID until bake or after context loss); destroyed by bake/shutdown */
    nt_texture_format_t format;
    uint16_t width;
    uint16_t height;
    uint16_t frames_per_row;
    float fp16_tolerance;
    const char *label;
} nt_skeletal_bank_t;

/* CPU-only layout and descriptor setup; issues no GPU call. Makes one heap
 * allocation for clip descriptors and leaves bank->texture INVALID. Asserts
 * equal rig_compat_id across skeleton, binding and clips, 3*P <= width,
 * height <= max_texture_size (on a live context) and uint16 origin bounds.
 * Call nt_skeletal_bank_shutdown before re-initializing a live bank. */
void nt_skeletal_bank_init(nt_skeletal_bank_t *bank, const nt_skeletal_bank_desc_t *desc);

/* Bakes every clip frame (sample -> FK -> palette build) into transient staging
 * and uploads one NEAREST non-mipmapped texture. Releases staging before return.
 * Destroys any previous bank->texture (including a context-loss husk); call
 * outside active render passes per the gfx frame rule. Asserts FP16 range
 * (|x| <= 65504) and translation error <= fp16_tolerance for RGBA16F. On context
 * loss leaves bank->texture INVALID so the caller checks nt_gfx_texture_ready
 * and retries bake after restore. */
void nt_skeletal_bank_bake(nt_skeletal_bank_t *bank);

/* Pure O(1) lookup for clip_index at time in [0, clip.duration] seconds.
 * Allocates nothing and touches no GPU state. Grid times (within 2^-20 of a
 * sample) and sample_count == 1 clips return a single origin with alpha == 0. */
nt_skeletal_bank_lookup_t nt_skeletal_bank_lookup(const nt_skeletal_bank_t *bank, uint32_t clip_index, double time);

/* Destroys bank->texture (if valid), frees bank->clips and zeroes bank.
 * Safe to call on a zero-initialized or already-shut-down bank. */
void nt_skeletal_bank_shutdown(nt_skeletal_bank_t *bank);

#endif /* NT_SKELETAL_BANK_H */
