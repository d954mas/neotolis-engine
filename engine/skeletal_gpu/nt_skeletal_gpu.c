#include "skeletal_gpu/nt_skeletal_gpu.h"

#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"

#define NT_SKELETAL_GPU_DEFAULT_WIDTH 2048U
#define NT_SKELETAL_GPU_TEXEL_FLOATS 4U

/* reserve hands out 3 texels per palette entry; the pose ABI must not pad the matrix. */
_Static_assert(sizeof(nt_skeletal_mat34_t) == (size_t)3 * NT_SKELETAL_GPU_TEXEL_FLOATS * sizeof(float), "one palette entry is three RGBA32F texels");

// #region lifecycle
static void create_texture(nt_skeletal_gpu_t *gpu, uint8_t slot) {
    gpu->textures[slot] = nt_gfx_make_texture(&(nt_texture_desc_t){
        .width = gpu->width,
        .height = gpu->height,
        .format = NT_TEXTURE_FORMAT_RGBA32F,
        .min_filter = NT_FILTER_NEAREST,
        .mag_filter = NT_FILTER_NEAREST,
        .wrap_u = NT_WRAP_CLAMP_TO_EDGE,
        .wrap_v = NT_WRAP_CLAMP_TO_EDGE,
        .label = gpu->label,
    });
    /* make_texture asserts a size above max_texture_size, so only a lost context leaves no texture. */
    NT_ASSERT((gpu->textures[slot].id != 0 || g_nt_gfx.context_lost) && "skeletal_gpu: palette texture creation failed");
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
void nt_skeletal_gpu_init(nt_skeletal_gpu_t *gpu, const nt_skeletal_gpu_desc_t *desc) {
    NT_ASSERT(gpu != NULL);
    NT_ASSERT(gpu->staging == NULL && "nt_skeletal_gpu_init: pool already initialized");
    NT_ASSERT(desc != NULL);
    NT_ASSERT(desc->height > 0);
    NT_ASSERT(desc->texture_count <= NT_SKELETAL_GPU_MAX_TEXTURES);
    NT_ASSERT(g_nt_gfx.initialized && "nt_skeletal_gpu_init: nt_gfx_init must run first");

    memset(gpu, 0, sizeof(*gpu));
    /* A context lost during the caps probe reports 0; WebGL 2 guarantees at least the default width. */
    uint32_t max_size = nt_gfx_gpu_caps()->max_texture_size;
    uint32_t width = desc->width;
    if (width == 0) {
        width = (max_size != 0 && max_size < NT_SKELETAL_GPU_DEFAULT_WIDTH) ? max_size : NT_SKELETAL_GPU_DEFAULT_WIDTH;
    }
    NT_ASSERT((g_nt_gfx.context_lost || (width <= max_size && desc->height <= max_size)) && "skeletal_gpu: palette texture exceeds max_texture_size");
    gpu->width = (uint16_t)width;
    gpu->height = desc->height;
    gpu->texture_count = desc->texture_count > 0U ? desc->texture_count : 1U;
    gpu->label = desc->label != NULL ? desc->label : "skeletal_gpu_palettes";

    size_t texels = (size_t)gpu->width * gpu->height;
    gpu->staging = (float *)calloc(texels, NT_SKELETAL_GPU_TEXEL_FLOATS * sizeof(float));
    NT_ASSERT(gpu->staging != NULL && "skeletal_gpu: palette staging allocation failed");
    for (uint8_t i = 0; i < gpu->texture_count; ++i) {
        create_texture(gpu, i);
    }
}

void nt_skeletal_gpu_shutdown(nt_skeletal_gpu_t *gpu) {
    NT_ASSERT(gpu != NULL);
    if (gpu->staging == NULL) {
        return;
    }
    for (uint8_t i = 0; i < gpu->texture_count; ++i) {
        if (gpu->textures[i].id != 0U) {
            NT_ASSERT(g_nt_gfx.initialized && "nt_skeletal_gpu_shutdown: call before nt_gfx_shutdown while texture is valid");
            nt_gfx_destroy_texture(gpu->textures[i]);
        }
    }
    free(gpu->staging);
    memset(gpu, 0, sizeof(*gpu));
}

void nt_skeletal_gpu_restore_gpu(nt_skeletal_gpu_t *gpu) {
    NT_ASSERT(gpu != NULL);
    if (gpu->staging == NULL) {
        return;
    }
    NT_ASSERT(g_nt_gfx.initialized && "nt_skeletal_gpu_restore_gpu: nt_gfx_init must be active");
    for (uint8_t i = 0; i < gpu->texture_count; ++i) {
        if (gpu->textures[i].id != 0U) {
            nt_gfx_destroy_texture(gpu->textures[i]);
        }
        create_texture(gpu, i);
    }
}
// #endregion

// #region frame
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
void nt_skeletal_gpu_begin_frame(nt_skeletal_gpu_t *gpu) {
    NT_ASSERT(gpu != NULL);
    NT_ASSERT(gpu->staging != NULL && "nt_skeletal_gpu_begin_frame: pool not initialized");
    NT_ASSERT(g_nt_gfx.initialized && g_nt_gfx.counters.frame_sequence != 0U && "skeletal_gpu: call nt_gfx_begin_frame first");
    /* Repeated preparation can overwrite ranges already used by this frame's draws. */
    NT_ASSERT(gpu->gfx_frame != g_nt_gfx.counters.frame_sequence && "skeletal_gpu: begin_frame twice in one gfx frame");
    if (gpu->gfx_frame != 0U && gpu->texture_count > 1U) {
        gpu->texture_index = (uint8_t)((gpu->texture_index + 1U) % gpu->texture_count);
    }
    gpu->gfx_frame = g_nt_gfx.counters.frame_sequence;
    gpu->cursor_x = 0;
    gpu->cursor_y = 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
nt_skeletal_mat34_t *nt_skeletal_gpu_reserve(nt_skeletal_gpu_t *restrict gpu, uint16_t count, nt_deformation_binding_t *restrict out_binding) {
    NT_ASSERT(gpu != NULL);
    NT_ASSERT(gpu->staging != NULL && "nt_skeletal_gpu_reserve: pool not initialized");
    NT_ASSERT(g_nt_gfx.initialized && gpu->gfx_frame != 0U && gpu->gfx_frame == g_nt_gfx.counters.frame_sequence && "skeletal_gpu: call nt_skeletal_gpu_begin_frame first");
    NT_ASSERT(out_binding != NULL);
    NT_ASSERT(count > 0);
    const uint16_t width = gpu->width;
    const uint32_t texels = 3U * count;
    NT_ASSERT(texels <= width && "skeletal_gpu: frame wider than the texture");

    /* Frames never span a row (shader fetches x + 3p + r on one row). */
    uint16_t x = gpu->cursor_x;
    uint16_t y = gpu->cursor_y;
    if ((uint32_t)x + texels > width) {
        x = 0;
        y++;
    }
    NT_ASSERT(y < gpu->height && "skeletal_gpu: texture capacity exceeded");

    *out_binding = (nt_deformation_binding_t){.texture = gpu->textures[gpu->texture_index], .x0 = x, .y0 = y, .x1 = x, .y1 = y, .alpha = 0.0F};
    gpu->cursor_x = (uint16_t)(x + texels);
    gpu->cursor_y = y;
    const size_t texel = ((size_t)y * width) + x;
    return (nt_skeletal_mat34_t *)(gpu->staging + (texel * NT_SKELETAL_GPU_TEXEL_FLOATS));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
void nt_skeletal_gpu_flush(nt_skeletal_gpu_t *gpu) {
    NT_ASSERT(gpu != NULL);
    NT_ASSERT(gpu->staging != NULL && "nt_skeletal_gpu_flush: pool not initialized");
    NT_ASSERT(g_nt_gfx.initialized && gpu->gfx_frame != 0U && gpu->gfx_frame == g_nt_gfx.counters.frame_sequence && "skeletal_gpu: call nt_skeletal_gpu_begin_frame first");
    const uint16_t rows = (uint16_t)(gpu->cursor_y + (gpu->cursor_x > 0 ? 1 : 0));
    if (rows > 0 && !g_nt_gfx.context_lost) {
        const nt_texture_t tex = gpu->textures[gpu->texture_index];
        NT_ASSERT(tex.id != 0U && "skeletal_gpu: texture missing after restore -- call nt_skeletal_gpu_restore_gpu");
        nt_gfx_update_texture(tex, 0, 0, gpu->width, rows, gpu->staging);
    }
}
// #endregion
