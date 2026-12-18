#ifndef NT_UI_SCALE_H
#define NT_UI_SCALE_H

/* nt_ui_scale: maps a reference resolution to the framebuffer for adaptive UI.
 * Pure math; the caller recomputes per frame and feeds the projection and nt_ui_begin. */

#include <stdint.h>

#include "ui/nt_ui.h" /* nt_ui_viewport_t */

typedef enum {
    NT_UI_SCALE_STRETCH,   /* logical = ref; the viewport is the whole framebuffer -- aspect distorted */
    NT_UI_SCALE_LETTERBOX, /* fit inside, bars; logical = ref */
    NT_UI_SCALE_CROP,      /* fit outside, edges clipped (negative viewport origin); logical = ref */
    NT_UI_SCALE_EXPAND,    /* fit inside; logical grows past ref to fill the framebuffer */
} nt_ui_scale_mode_t;

typedef struct {
    float ref_w;
    float ref_h;
    nt_ui_scale_mode_t mode;
} nt_ui_scale_desc_t;

typedef struct {
    float logical_w; /* layout size: nt_ui_begin and nt_ui_make_screen_view_proj */
    float logical_h;
    nt_ui_viewport_t viewport; /* the one device rect: nt_ui_begin, Globals.resolution */
} nt_ui_scale_t;

/* fb_w, fb_h > 0: skip the UI frame on an empty framebuffer (minimized window). The viewport is
 * rounded once, size first: whole pixels, at most half a pixel of aspect error per axis. */
nt_ui_scale_t nt_ui_compute_scale(const nt_ui_scale_desc_t *desc, int32_t fb_w, int32_t fb_h);

/* Standard UI projection used by 2D demos: logical x=[0,w], y=[0,h] maps to
 * GL Y-up world. nt_ui_walk folds Clay Y-down into world_mat4 for 2D/screen passes. */
void nt_ui_make_screen_view_proj(float logical_w, float logical_h, float out_view_proj[16]);

#endif /* NT_UI_SCALE_H */
