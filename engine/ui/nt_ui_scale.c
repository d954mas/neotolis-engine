#include "ui/nt_ui_scale.h"

#include <math.h>
#include <string.h>

#include "core/nt_assert.h"

/* One axis of a fitted rect: size rounded first, then centred (floor keeps a negative CROP margin exact). */
static void fit_axis(float logical, float scale, int32_t fb, int32_t *out_pos, int32_t *out_size) {
    const int32_t size = (int32_t)fmaxf(1.0F, roundf(logical * scale));
    *out_size = size;
    *out_pos = (int32_t)floorf((float)(fb - size) * 0.5F);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_ui_scale_t nt_ui_compute_scale(const nt_ui_scale_desc_t *desc, int32_t fb_w, int32_t fb_h) {
    NT_ASSERT(desc != NULL && "nt_ui_compute_scale: desc must be non-NULL");
    NT_ASSERT(desc->ref_w > 0.0F && desc->ref_h > 0.0F && "nt_ui_compute_scale: desc ref dims must be positive");
    NT_ASSERT(fb_w > 0 && fb_h > 0 && "nt_ui_compute_scale: skip the UI frame on an empty framebuffer");

    const float sx = (float)fb_w / desc->ref_w;
    const float sy = (float)fb_h / desc->ref_h;
    nt_ui_scale_t out = {.logical_w = desc->ref_w, .logical_h = desc->ref_h, .viewport = {0, 0, fb_w, fb_h}};
    switch (desc->mode) {
    case NT_UI_SCALE_STRETCH:
        return out;
    case NT_UI_SCALE_LETTERBOX:
    case NT_UI_SCALE_CROP: {
        const float s = desc->mode == NT_UI_SCALE_LETTERBOX ? fminf(sx, sy) : fmaxf(sx, sy);
        fit_axis(desc->ref_w, s, fb_w, &out.viewport.x, &out.viewport.w);
        fit_axis(desc->ref_h, s, fb_h, &out.viewport.y, &out.viewport.h);
        return out;
    }
    case NT_UI_SCALE_EXPAND: {
        const float s = fminf(sx, sy);
        out.logical_w = (float)fb_w / s; /* >= ref_w */
        out.logical_h = (float)fb_h / s;
        return out;
    }
    }
    NT_ASSERT(false && "nt_ui_compute_scale: unknown mode");
    return out;
}

void nt_ui_make_screen_view_proj(float logical_w, float logical_h, float out_view_proj[16]) {
    NT_ASSERT(out_view_proj != NULL && "nt_ui_make_screen_view_proj: out_view_proj must be non-NULL");
    NT_ASSERT(logical_w > 0.0F && logical_h > 0.0F && "nt_ui_make_screen_view_proj: logical dims must be positive");
    memset(out_view_proj, 0, sizeof(float) * 16U);
    out_view_proj[0] = 2.0F / logical_w;
    out_view_proj[5] = 2.0F / logical_h;
    out_view_proj[10] = -1.0F;
    out_view_proj[12] = -1.0F;
    out_view_proj[13] = -1.0F;
    out_view_proj[15] = 1.0F;
}
