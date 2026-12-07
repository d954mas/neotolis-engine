#include "skeletal/nt_skeletal_gpu.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "nt_half.h"

#define NT_SKELETAL_BANK_DEFAULT_WIDTH 2048U
#define NT_SKELETAL_BANK_TEXEL_LANES 4U
#define NT_SKELETAL_BANK_FP16_MAX 65504.0F

/* Each palette entry occupies 3 RGBA texels in one row (matching skeletal_gpu and skin.glsl). */
_Static_assert(sizeof(nt_skeletal_mat34_t) == (size_t)3U * NT_SKELETAL_BANK_TEXEL_LANES * sizeof(float), "one palette entry is three RGBA32F texels");

static size_t format_texel_bytes(nt_texture_format_t format) {
    return (format == NT_TEXTURE_FORMAT_RGBA16F) ? (NT_SKELETAL_BANK_TEXEL_LANES * sizeof(uint16_t)) : (NT_SKELETAL_BANK_TEXEL_LANES * sizeof(float));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inside matrix loop
static void pack_frame_fp16(const nt_skeletal_mat34_t *palette, uint16_t palette_count, float tol, uint16_t *dst) {
#if !NT_SKELETAL_CHECKS
    (void)tol;
#endif
    for (uint16_t p = 0U; p < palette_count; ++p) {
        for (uint32_t r = 0U; r < 3U; ++r) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                const float v = palette[p].r[r][c];
                /* Signed range comparison rejects NaN, +-Inf, and |v| > 65504 without libm. */
                NT_ASSERT(v >= -NT_SKELETAL_BANK_FP16_MAX && v <= NT_SKELETAL_BANK_FP16_MAX && "skeletal_bank: FP16 matrix entry exceeds 65504 or is non-finite");
                const uint16_t h = nt_f32_to_f16(v);
#if NT_SKELETAL_CHECKS
                if (c == 3U && tol > 0.0F) {
                    const float d = nt_f16_to_f32(h) - v;
                    NT_ASSERT(d >= -tol && d <= tol && "skeletal_bank: FP16 translation quantization error exceeds fp16_tolerance");
                }
#endif
                dst[((size_t)p * 12U) + ((size_t)r * 4U) + c] = h;
            }
        }
    }
}

// #region bake
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
void nt_skeletal_bank_bake(nt_skeletal_bank_t *bank, const nt_skeletal_bank_desc_t *desc) {
    NT_ASSERT(bank != NULL);
    NT_ASSERT(desc != NULL);
    NT_ASSERT(g_nt_gfx.initialized && "nt_skeletal_bank_bake: nt_gfx_init must run first");
    NT_ASSERT(desc->skeleton != NULL);
    NT_ASSERT(desc->binding != NULL);
    NT_ASSERT(desc->clips != NULL);
    NT_ASSERT(desc->clip_count >= 1U);
    NT_ASSERT(desc->format == NT_TEXTURE_FORMAT_RGBA32F || desc->format == NT_TEXTURE_FORMAT_RGBA16F);
    if (desc->format == NT_TEXTURE_FORMAT_RGBA16F) {
        NT_ASSERT(nt_skeletal_finite((double)desc->fp16_tolerance) && desc->fp16_tolerance >= 0.0F && "skeletal_bank: RGBA16F fp16_tolerance must be finite and >= 0");
    }

    const nt_skeletal_skeleton_t *skel = desc->skeleton;
    const nt_skin_binding_t *bind = desc->binding;
    NT_ASSERT(skel->joint_count >= 1U);
    NT_ASSERT(skel->parent != NULL && skel->subtree_end != NULL && skel->rest != NULL);
    NT_ASSERT(bind->palette_count >= 1U);
    NT_ASSERT(bind->remap != NULL && bind->inverse_bind != NULL);
    NT_ASSERT(bind->rig_compat_id.value == skel->rig_compat_id.value && "skeletal_bank: binding rig_compat_id mismatch");

    /* A context lost during the caps probe reports 0; WebGL 2 guarantees at least 2048. */
    const uint32_t max_size = nt_gfx_gpu_caps()->max_texture_size;
    uint32_t width = desc->width;
    if (width == 0U) {
        width = (max_size != 0U && max_size < NT_SKELETAL_BANK_DEFAULT_WIDTH) ? max_size : NT_SKELETAL_BANK_DEFAULT_WIDTH;
    }

    const uint32_t texels_per_frame = 3U * (uint32_t)bind->palette_count;
    NT_ASSERT(texels_per_frame <= width && "skeletal_bank: frame wider than bank texture");
    const uint32_t fpr = width / texels_per_frame;

    /* Pass 1: validate clips and compute total frames before allocating. */
    uint64_t frames_total = 0U;
    for (uint32_t c = 0U; c < desc->clip_count; ++c) {
        const nt_skeletal_clip_t *clip = desc->clips[c];
        NT_ASSERT(clip != NULL);
        NT_ASSERT(clip->rig_compat_id.value == skel->rig_compat_id.value && "skeletal_bank: clip rig_compat_id mismatch");
        NT_ASSERT(clip->joint_count == skel->joint_count && "skeletal_bank: clip joint_count mismatch");
        NT_ASSERT(clip->sample_count >= 1U);
        NT_ASSERT(nt_skeletal_finite(clip->duration) && clip->duration >= 0.0);
        NT_ASSERT(clip->base != NULL && "skeletal_bank: clip requires base pose");
        const bool has_rows = (clip->n_t | clip->n_q | clip->n_s) != 0U;
        NT_ASSERT((!has_rows || clip->sample_count >= 2U) && "skeletal_bank: sampled rows require sample_count >= 2");
        NT_ASSERT((!has_rows || clip->blocks != NULL) && "skeletal_bank: sampled rows require blocks");
        NT_ASSERT((clip->n_t == 0U || clip->t_joint != NULL) && "skeletal_bank: sampled t rows require t_joint");
        NT_ASSERT((clip->n_q == 0U || clip->q_joint != NULL) && "skeletal_bank: sampled q rows require q_joint");
        NT_ASSERT((clip->n_s == 0U || clip->s_joint != NULL) && "skeletal_bank: sampled s rows require s_joint");
        /* Clips with no sampled rows are constant (matching nt_skeletal_sample) and store one frame. */
        const uint32_t stored = has_rows ? clip->sample_count : 1U;
        NT_ASSERT((stored == 1U || clip->duration > 0.0) && "skeletal_bank: sampled clip requires valid duration > 0");
        const double inv_step = (stored > 1U) ? ((double)(stored - 1U) / clip->duration) : 0.0;
        NT_ASSERT((stored == 1U || nt_skeletal_finite(inv_step)) && "skeletal_bank: sampled clip requires valid duration > 0");
        NT_ASSERT(frames_total + (uint64_t)stored <= UINT32_MAX && "skeletal_bank: total frames exceed uint32");
        frames_total += (uint64_t)stored;
    }

    const uint64_t height = (frames_total + (uint64_t)fpr - 1U) / (uint64_t)fpr;
    NT_ASSERT(height >= 1U && height <= UINT16_MAX && "skeletal_bank: height exceeds uint16 origin range");
    NT_ASSERT((g_nt_gfx.context_lost || (width <= max_size && height <= max_size)) && "skeletal_bank: dimensions exceed max_texture_size");

    const size_t texel_bytes = format_texel_bytes(desc->format);
    const uint64_t staging_bytes = (uint64_t)width * height * (uint64_t)texel_bytes;
    const uint64_t local_bytes = (uint64_t)skel->joint_count * (uint64_t)sizeof(nt_skeletal_trs_t);
    const uint64_t model_bytes = (uint64_t)skel->joint_count * (uint64_t)sizeof(nt_skeletal_mat34_t);
    /* FP32 writes palettes directly into staging; only FP16 needs a scratch palette buffer. */
    const uint64_t palette_bytes = (desc->format == NT_TEXTURE_FORMAT_RGBA16F) ? ((uint64_t)bind->palette_count * (uint64_t)sizeof(nt_skeletal_mat34_t)) : 0U;
    const uint64_t total_bytes = staging_bytes + local_bytes + model_bytes + palette_bytes;
    NT_ASSERT(total_bytes <= (uint64_t)SIZE_MAX && "skeletal_bank: bake workspace overflows size_t");

    /* Allocate and populate the bank-owned clip table after all preconditions pass. */
    nt_skeletal_bank_clip_t *new_clips = (nt_skeletal_bank_clip_t *)calloc(desc->clip_count, sizeof(*new_clips));
    NT_ASSERT(new_clips != NULL && "skeletal_bank: clip table allocation failed");

    uint32_t frame_cursor = 0U;
    for (uint32_t c = 0U; c < desc->clip_count; ++c) {
        const nt_skeletal_clip_t *clip = desc->clips[c];
        const bool has_rows = (clip->n_t | clip->n_q | clip->n_s) != 0U;
        const uint32_t stored = has_rows ? clip->sample_count : 1U;
        new_clips[c] = (nt_skeletal_bank_clip_t){
            .duration = clip->duration,
            .inv_step = (stored > 1U) ? ((double)(stored - 1U) / clip->duration) : 0.0,
            .sample_count = stored,
            .first_frame = frame_cursor,
        };
        frame_cursor += stored;
    }

    /* Destroy any previous texture/husk and clip table before allocating new GPU storage. */
    if (bank->texture.id != 0U) {
        nt_gfx_destroy_texture(bank->texture);
    }
    free(bank->clips);

    /* Pass 2: bake frames directly from the populated clip table. */
    nt_texture_t tex = {0};
    if (!g_nt_gfx.context_lost) {
        /* Single zeroed allocation keeps unused row tails deterministic and frees in one call. */
        uint8_t *work = (uint8_t *)calloc(1U, (size_t)total_bytes);
        NT_ASSERT(work != NULL && "skeletal_bank: bake staging allocation failed");

        uint8_t *staging = work;
        nt_skeletal_trs_t *local = (nt_skeletal_trs_t *)(void *)(work + staging_bytes);
        nt_skeletal_mat34_t *model = (nt_skeletal_mat34_t *)(void *)(work + staging_bytes + local_bytes);
        nt_skeletal_mat34_t *palette = (palette_bytes != 0U) ? (nt_skeletal_mat34_t *)(void *)(work + staging_bytes + local_bytes + model_bytes) : NULL;

        for (uint32_t c = 0U; c < desc->clip_count; ++c) {
            const nt_skeletal_clip_t *clip = desc->clips[c];
            const nt_skeletal_bank_clip_t *entry = &new_clips[c];
            for (uint32_t i = 0U; i < entry->sample_count; ++i) {
                double time = 0.0;
                if (entry->sample_count > 1U) {
                    time = (i == entry->sample_count - 1U) ? entry->duration : (((double)i / (double)(entry->sample_count - 1U)) * entry->duration);
                }
                nt_skeletal_sample(clip, time, local);
                nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);

                const uint32_t g = entry->first_frame + i;
                const uint32_t x = (g % fpr) * texels_per_frame;
                const uint32_t y = g / fpr;
                const size_t texel_offset = ((size_t)y * (size_t)width) + (size_t)x;
                uint8_t *dst = staging + (texel_offset * texel_bytes);

                if (desc->format == NT_TEXTURE_FORMAT_RGBA32F) {
                    nt_skin_palette_build(bind, model, skel->joint_count, (nt_skeletal_mat34_t *)(void *)dst, bind->palette_count);
                } else {
                    nt_skin_palette_build(bind, model, skel->joint_count, palette, bind->palette_count);
                    pack_frame_fp16(palette, bind->palette_count, desc->fp16_tolerance, (uint16_t *)(void *)dst);
                }
            }
        }

        tex = nt_gfx_make_texture(&(nt_texture_desc_t){
            .width = (uint16_t)width,
            .height = (uint16_t)height,
            .format = desc->format,
            .min_filter = NT_FILTER_NEAREST,
            .mag_filter = NT_FILTER_NEAREST,
            .wrap_u = NT_WRAP_CLAMP_TO_EDGE,
            .wrap_v = NT_WRAP_CLAMP_TO_EDGE,
            .data = staging,
            .level_count = 1U,
            .gen_mipmaps = false,
            .label = desc->label != NULL ? desc->label : "skeletal_bank",
        });
        free(work);
        NT_ASSERT((tex.id != 0U || g_nt_gfx.context_lost) && "skeletal_bank: bank texture creation failed");
    }

    *bank = (nt_skeletal_bank_t){
        .clips = new_clips,
        .clip_count = desc->clip_count,
        .frame_count = (uint32_t)frames_total,
        .texture = tex,
        .width = (uint16_t)width,
        .height = (uint16_t)height,
        .frames_per_row = (uint16_t)fpr,
        .texels_per_frame = (uint16_t)texels_per_frame,
    };
}

void nt_skeletal_bank_shutdown(nt_skeletal_bank_t *bank) {
    NT_ASSERT(bank != NULL);
    if (bank->texture.id != 0U) {
        NT_ASSERT(g_nt_gfx.initialized && "nt_skeletal_bank_shutdown: call before nt_gfx_shutdown while texture is valid");
        nt_gfx_destroy_texture(bank->texture);
    }
    free(bank->clips);
    memset(bank, 0, sizeof(*bank));
}
// #endregion

// #region lookup
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
nt_deformation_binding_t nt_skeletal_bank_lookup(const nt_skeletal_bank_t *bank, uint32_t clip_index, double time) {
    NT_ASSERT(bank != NULL);
    NT_ASSERT(clip_index < bank->clip_count);

    const nt_skeletal_bank_clip_t *entry = &bank->clips[clip_index];
    NT_ASSERT(time >= 0.0 && time <= entry->duration);

    const uint32_t texels_per_frame = bank->texels_per_frame;
    const uint32_t fpr = bank->frames_per_row;

    if (entry->sample_count == 1U) {
        const uint32_t g = entry->first_frame;
        const uint16_t x = (uint16_t)((g % fpr) * texels_per_frame);
        const uint16_t y = (uint16_t)(g / fpr);
        return (nt_deformation_binding_t){.texture = bank->texture, .x0 = x, .y0 = y, .x1 = x, .y1 = y, .alpha = 0.0F};
    }

    float alpha = 0.0F;
    const uint32_t i = nt_skeletal_grid_index(time, entry->inv_step, entry->sample_count, &alpha);

    uint32_t g0 = entry->first_frame + i;
    if (alpha == 1.0F) {
        g0++;
        alpha = 0.0F;
    }

    const uint32_t col0 = g0 % fpr;
    const uint32_t row0 = g0 / fpr;
    uint32_t col1 = col0;
    uint32_t row1 = row0;
    if (alpha != 0.0F) {
        col1 = col0 + 1U;
        if (col1 == fpr) {
            col1 = 0U;
            row1++;
        }
    }

    return (nt_deformation_binding_t){
        .texture = bank->texture,
        .x0 = (uint16_t)(col0 * texels_per_frame),
        .y0 = (uint16_t)row0,
        .x1 = (uint16_t)(col1 * texels_per_frame),
        .y1 = (uint16_t)row1,
        .alpha = alpha,
    };
}
// #endregion
