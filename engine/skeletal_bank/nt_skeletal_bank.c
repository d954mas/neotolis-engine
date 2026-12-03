#include "skeletal_bank/nt_skeletal_bank.h"

#include <math.h>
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

// #region lifecycle
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
void nt_skeletal_bank_init(nt_skeletal_bank_t *bank, const nt_skeletal_bank_desc_t *desc) {
    NT_ASSERT(bank != NULL);
    NT_ASSERT(desc != NULL);
    NT_ASSERT(desc->skeleton != NULL);
    NT_ASSERT(desc->binding != NULL);
    NT_ASSERT(desc->clips != NULL);
    NT_ASSERT(desc->clip_count >= 1U);
    NT_ASSERT(desc->format == NT_TEXTURE_FORMAT_RGBA32F || desc->format == NT_TEXTURE_FORMAT_RGBA16F);
    if (desc->format == NT_TEXTURE_FORMAT_RGBA16F) {
        NT_ASSERT(nt_skeletal_finite((double)desc->fp16_tolerance) && desc->fp16_tolerance > 0.0F && "skeletal_bank: RGBA16F requires finite fp16_tolerance > 0");
    }

    const nt_skeletal_skeleton_t *skel = desc->skeleton;
    const nt_skin_binding_t *bind = desc->binding;
    NT_ASSERT(skel->joint_count >= 1U);
    NT_ASSERT(skel->parent != NULL && skel->subtree_end != NULL && skel->rest != NULL);
    NT_ASSERT(bind->palette_count >= 1U);
    NT_ASSERT(bind->remap != NULL && bind->inverse_bind != NULL);
    NT_ASSERT(bind->rig_compat_id.value == skel->rig_compat_id.value && "skeletal_bank: binding rig_compat_id mismatch");

    /* A lost context or uninitialized/stub gfx reports max_texture_size 0; fall back to WebGL 2 minimum. */
    const uint32_t max_size = g_nt_gfx.initialized ? nt_gfx_gpu_caps()->max_texture_size : 0U;
    uint32_t width = desc->width;
    if (width == 0U) {
        width = (max_size != 0U && max_size < NT_SKELETAL_BANK_DEFAULT_WIDTH) ? max_size : NT_SKELETAL_BANK_DEFAULT_WIDTH;
    }
    NT_ASSERT(width >= 1U && width <= UINT16_MAX);

    const uint32_t texels_per_frame = 3U * (uint32_t)bind->palette_count;
    NT_ASSERT(texels_per_frame <= width && "skeletal_bank: frame wider than bank texture");
    const uint32_t fpr = width / texels_per_frame;

    uint64_t frames_total = 0U;
    for (uint32_t c = 0U; c < desc->clip_count; ++c) {
        const nt_skeletal_clip_t *clip = desc->clips[c];
        NT_ASSERT(clip != NULL);
        NT_ASSERT(clip->rig_compat_id.value == skel->rig_compat_id.value && "skeletal_bank: clip rig_compat_id mismatch");
        NT_ASSERT(clip->joint_count == skel->joint_count && "skeletal_bank: clip joint_count mismatch");
        NT_ASSERT(clip->base != NULL);
        NT_ASSERT(clip->sample_count >= 1U);
        NT_ASSERT(nt_skeletal_finite(clip->duration) && clip->duration >= 0.0);
        NT_ASSERT((clip->sample_count == 1U || clip->duration > 0.0) && "skeletal_bank: sampled clip requires duration > 0");
        frames_total += (uint64_t)clip->sample_count;
    }
    NT_ASSERT(frames_total >= 1U && frames_total <= UINT32_MAX && "skeletal_bank: total frames exceed uint32");

    const uint64_t height = (frames_total + (uint64_t)fpr - 1U) / (uint64_t)fpr;
    NT_ASSERT(height >= 1U && height <= UINT16_MAX && "skeletal_bank: height exceeds uint16 origin range");
    NT_ASSERT((!g_nt_gfx.initialized || g_nt_gfx.context_lost || max_size == 0U || (width <= max_size && height <= max_size)) && "skeletal_bank: dimensions exceed max_texture_size");

    const uint64_t staging_bytes = (uint64_t)width * height * (uint64_t)format_texel_bytes(desc->format);
    NT_ASSERT(staging_bytes <= (uint64_t)SIZE_MAX && "skeletal_bank: staging size overflows size_t");

    /* Allocate only after every precondition has passed so assert-trip tests leak nothing. */
    nt_skeletal_bank_clip_t *clips = (nt_skeletal_bank_clip_t *)calloc(desc->clip_count, sizeof(nt_skeletal_bank_clip_t));
    NT_ASSERT(clips != NULL && "skeletal_bank: clip descriptor allocation failed");

    uint32_t cursor = 0U;
    for (uint32_t c = 0U; c < desc->clip_count; ++c) {
        clips[c].clip = *desc->clips[c];
        clips[c].first_frame = cursor;
        cursor += clips[c].clip.sample_count;
    }

    memset(bank, 0, sizeof(*bank));
    bank->skeleton = *skel;
    bank->binding = *bind;
    bank->clips = clips;
    bank->clip_count = desc->clip_count;
    bank->frame_count = (uint32_t)frames_total;
    bank->format = desc->format;
    bank->width = (uint16_t)width;
    bank->height = (uint16_t)height;
    bank->frames_per_row = (uint16_t)fpr;
    bank->fp16_tolerance = desc->fp16_tolerance;
    bank->label = desc->label;
}

void nt_skeletal_bank_shutdown(nt_skeletal_bank_t *bank) {
    if (bank == NULL) {
        return;
    }
    if (bank->texture.id != 0U) {
        nt_gfx_destroy_texture(bank->texture);
    }
    free(bank->clips);
    memset(bank, 0, sizeof(*bank));
}
// #endregion

// #region bake
/* Writes one palette frame into FP16 staging; returns false on range (> 65504 / non-finite)
 * or translation quantization error > tol so the caller frees staging before asserting. */
static bool pack_frame_fp16(const nt_skeletal_mat34_t *palette, uint16_t palette_count, float tol, uint16_t *dst, bool *out_range_ok, bool *out_tol_ok) {
    for (uint16_t p = 0U; p < palette_count; ++p) {
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                const float v = palette[p].r[r][c];
                if (!nt_skeletal_finite((double)v) || fabsf(v) > NT_SKELETAL_BANK_FP16_MAX) {
                    *out_range_ok = false;
                    return false;
                }
                const uint16_t h = nt_f32_to_f16(v);
                if (c == 3 && fabsf(nt_f16_to_f32(h) - v) > tol) {
                    *out_tol_ok = false;
                    return false;
                }
                dst[((size_t)p * 12U) + ((size_t)r * 4U) + (size_t)c] = h;
            }
        }
    }
    return true;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
void nt_skeletal_bank_bake(nt_skeletal_bank_t *bank) {
    NT_ASSERT(bank != NULL);
    NT_ASSERT(bank->clips != NULL && bank->clip_count >= 1U);
    NT_ASSERT(g_nt_gfx.initialized && "nt_skeletal_bank_bake: nt_gfx_init must run first");

    if (bank->texture.id != 0U) {
        nt_gfx_destroy_texture(bank->texture);
        bank->texture = (nt_texture_t){0};
    }
    if (g_nt_gfx.context_lost) {
        return;
    }

    const uint32_t max_size = nt_gfx_gpu_caps()->max_texture_size;
    NT_ASSERT((max_size == 0U || (bank->width <= max_size && bank->height <= max_size)) && "skeletal_bank: dimensions exceed max_texture_size");

    const uint16_t joint_count = bank->skeleton.joint_count;
    const uint16_t palette_count = bank->binding.palette_count;
    const uint32_t texels_per_frame = 3U * (uint32_t)palette_count;
    const uint32_t fpr = bank->frames_per_row;
    const size_t texel_bytes = format_texel_bytes(bank->format);

    const uint64_t staging_bytes = (uint64_t)bank->width * (uint64_t)bank->height * (uint64_t)texel_bytes;
    const uint64_t local_bytes = (uint64_t)joint_count * (uint64_t)sizeof(nt_skeletal_trs_t);
    const uint64_t model_bytes = (uint64_t)joint_count * (uint64_t)sizeof(nt_skeletal_mat34_t);
    const uint64_t palette_bytes = (uint64_t)palette_count * (uint64_t)sizeof(nt_skeletal_mat34_t);
    const uint64_t total_bytes = staging_bytes + local_bytes + model_bytes + palette_bytes;
    NT_ASSERT(total_bytes <= (uint64_t)SIZE_MAX && "skeletal_bank: bake workspace overflows size_t");

    /* Single zeroed allocation keeps unused row tails deterministic and frees in one call. */
    uint8_t *work = (uint8_t *)calloc(1U, (size_t)total_bytes);
    NT_ASSERT(work != NULL && "skeletal_bank: bake staging allocation failed");

    uint8_t *staging = work;
    nt_skeletal_trs_t *local = (nt_skeletal_trs_t *)(void *)(work + staging_bytes);
    nt_skeletal_mat34_t *model = (nt_skeletal_mat34_t *)(void *)(work + staging_bytes + local_bytes);
    nt_skeletal_mat34_t *palette = (nt_skeletal_mat34_t *)(void *)(work + staging_bytes + local_bytes + model_bytes);

    bool range_ok = true;
    bool tol_ok = true;
    for (uint32_t c = 0U; c < bank->clip_count && range_ok && tol_ok; ++c) {
        const nt_skeletal_bank_clip_t *entry = &bank->clips[c];
        const nt_skeletal_clip_t *clip = &entry->clip;
        const uint32_t samples = clip->sample_count;
        for (uint32_t i = 0U; i < samples; ++i) {
            double time = 0.0;
            if (samples > 1U) {
                time = (i == samples - 1U) ? clip->duration : (((double)i * clip->duration) / (double)(samples - 1U));
            }
            nt_skeletal_sample(clip, time, local);
            nt_skeletal_fk(&bank->skeleton, local, model, 0U, joint_count);
            nt_skin_palette_build(&bank->binding, model, joint_count, palette, palette_count);

            const uint32_t g = entry->first_frame + i;
            const uint32_t x = (g % fpr) * texels_per_frame;
            const uint32_t y = g / fpr;
            const size_t texel_offset = ((size_t)y * (size_t)bank->width) + (size_t)x;
            uint8_t *dst = staging + (texel_offset * texel_bytes);

            if (bank->format == NT_TEXTURE_FORMAT_RGBA32F) {
                memcpy(dst, palette, (size_t)palette_bytes);
            } else {
                if (!pack_frame_fp16(palette, palette_count, bank->fp16_tolerance, (uint16_t *)(void *)dst, &range_ok, &tol_ok)) {
                    break;
                }
            }
        }
    }

    if (!range_ok || !tol_ok) {
        free(work);
        NT_ASSERT(range_ok && "skeletal_bank: FP16 matrix entry exceeds 65504 or is non-finite");
        NT_ASSERT(tol_ok && "skeletal_bank: FP16 translation quantization error exceeds fp16_tolerance");
        return;
    }

    const nt_texture_t tex = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = bank->width,
        .height = bank->height,
        .format = bank->format,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .wrap_u = NT_WRAP_CLAMP_TO_EDGE,
        .wrap_v = NT_WRAP_CLAMP_TO_EDGE,
        .data = staging,
        .level_count = 1U,
        .gen_mipmaps = false,
        .label = bank->label != NULL ? bank->label : "skeletal_bank",
    });
    free(work);

    NT_ASSERT((tex.id != 0U || g_nt_gfx.context_lost) && "skeletal_bank: bank texture creation failed");
    bank->texture = tex;
}
// #endregion

// #region lookup
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
nt_skeletal_bank_lookup_t nt_skeletal_bank_lookup(const nt_skeletal_bank_t *bank, uint32_t clip_index, double time) {
    NT_ASSERT(bank != NULL);
    NT_ASSERT(bank->clips != NULL);
    NT_ASSERT(clip_index < bank->clip_count);

    const nt_skeletal_bank_clip_t *entry = &bank->clips[clip_index];
    const nt_skeletal_clip_t *clip = &entry->clip;
    NT_ASSERT(nt_skeletal_finite(time));
    NT_ASSERT(time >= 0.0 && time <= clip->duration);

    const uint32_t texels_per_frame = 3U * (uint32_t)bank->binding.palette_count;
    const uint32_t fpr = bank->frames_per_row;

    if (clip->sample_count == 1U) {
        const uint32_t g = entry->first_frame;
        const uint16_t x = (uint16_t)((g % fpr) * texels_per_frame);
        const uint16_t y = (uint16_t)(g / fpr);
        return (nt_skeletal_bank_lookup_t){.x0 = x, .y0 = y, .x1 = x, .y1 = y, .alpha = 0.0F};
    }

    const uint32_t last = clip->sample_count - 1U;
    const double inv_step = (double)last / clip->duration;
    double f = time * inv_step;
    if (f > (double)last) {
        f = (double)last;
    }

    uint32_t i = (uint32_t)f;
    if (i >= last) {
        i = last - 1U;
    }
    float alpha = (float)(f - (double)i);
    /* Match nt_skeletal_sample's 2^-20 grid snap so grid times land on one frame with alpha == 0. */
    if (alpha < 0x1p-20F) {
        alpha = 0.0F;
    } else if (alpha > 1.0F - 0x1p-20F) {
        alpha = 1.0F;
    }

    uint32_t g0 = entry->first_frame + i;
    uint32_t g1 = g0 + 1U;
    if (alpha == 0.0F) {
        g1 = g0;
    } else if (alpha == 1.0F) {
        g0 = g1;
        alpha = 0.0F;
    }

    return (nt_skeletal_bank_lookup_t){
        .x0 = (uint16_t)((g0 % fpr) * texels_per_frame),
        .y0 = (uint16_t)(g0 / fpr),
        .x1 = (uint16_t)((g1 % fpr) * texels_per_frame),
        .y1 = (uint16_t)(g1 / fpr),
        .alpha = alpha,
    };
}
// #endregion
