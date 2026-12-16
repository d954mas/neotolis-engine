#include "window/nt_window.h"

#include <math.h>

#include "core/nt_assert.h"

/* Global window state, shared by all platform backends. */
nt_window_t g_nt_window = {.max_dpr = 2.0F, .resizable = true, .display_scale = 1.0F};

void nt_window_apply_sizes(float canvas_w, float canvas_h, float device_dpr) {
    float effective_dpr = fminf(device_dpr, g_nt_window.max_dpr);
    if (effective_dpr < 1.0F) {
        effective_dpr = 1.0F; /* Safety: never go below 1x */
    }

    g_nt_window.width = (uint32_t)canvas_w;
    g_nt_window.height = (uint32_t)canvas_h;
    g_nt_window.dpr = effective_dpr;
    g_nt_window.fb_width = (uint32_t)roundf(canvas_w * effective_dpr);
    g_nt_window.fb_height = (uint32_t)roundf(canvas_h * effective_dpr);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): flat asserts
void nt_window_assert_cursor_image(uint32_t cursor, const nt_cursor_image_desc_t *desc) {
    NT_ASSERT(cursor >= NT_CURSOR_GAME && cursor < NT_CURSOR_GAME + NT_CURSOR_MAX_GAME);
    NT_ASSERT(desc != NULL && desc->rgba != NULL);
    NT_ASSERT(desc->width >= 1U && desc->width <= 256U && desc->height >= 1U && desc->height <= 256U);
    NT_ASSERT(desc->hot_x < desc->width && desc->hot_y < desc->height);
    /* Browsers ignore a larger cursor. */
    NT_ASSERT(desc->size >= 1.0F && desc->size <= 128.0F && desc->size * (float)desc->height <= 128.0F * (float)desc->width);
}
