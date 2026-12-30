#ifndef NT_UI_RADIAL_IMAGE_H
#define NT_UI_RADIAL_IMAGE_H

/* Dedicated TEXTURED radial widget — textures a real atlas region and reveals the
 * un-swept sector via four reveal modes (swept sector = full color). Separate from
 * nt_ui_image; rides the custom-attr image path (REGION geom). Works with any
 * rectangular region (full-bleed or packed). slice9 is rejected in v1 (UV non-linear
 * across patches). Angular convention: 0 = +X, CCW+; swapping the angles reverses sweep.
 * design + reveal modes + v1 limits: docs/spec/ui/radial-widgets.md
 * "Radial widgets & the custom-attr image path" */

#include <stdint.h>

#include "atlas/nt_atlas.h" /* nt_atlas_region_ref_t */
#include "clay.h"
#include "material/nt_material.h"
#include "ui/nt_ui.h"        /* nt_ui_element_data_t */
#include "ui/nt_ui_image.h"  /* nt_ui_image_style_defaults */
#include "ui/nt_ui_radial.h" /* nt_ui_radial_fill_to_end (shared fill->angle math) */

typedef struct nt_ui_context nt_ui_context_t;

/* Reveal mode applied to the UN-SWEPT (remaining) sector; the swept sector is
 * always full color. Encoded as u_reveal_mode.x in the material. */
typedef enum {
    NT_UI_RADIAL_REVEAL_DESATURATE = 0, /* un-swept -> grayscale (luma), alpha preserved */
    NT_UI_RADIAL_REVEAL_DIM = 1,        /* un-swept -> multiplied by dim_factor */
    NT_UI_RADIAL_REVEAL_HIDE = 2,       /* un-swept -> discarded (fully hidden) */
    NT_UI_RADIAL_REVEAL_TINT = 3,       /* un-swept -> mixed toward tint_color */
} nt_ui_radial_reveal_mode_t;

/* Visual-only style. `image` must not set slice9 (asserted: region-only). mode + dim_factor are baked on the material
 * (u_reveal_mode); tint is per-widget (a_tint), so differently-tinted radials still
 * share one material and batch. material .id==0 invalid. */
typedef struct {
    nt_ui_image_style_t image;
    float inner_radius_norm;    /* [0,1); 0 = solid sector, >0 = ring */
    nt_material_t material;     /* radial-image material; .id==0 invalid */
    uint32_t tint_color_packed; /* 0xAABBGGRR; TINT mode target color (per-widget) */
    float tint_strength;        /* [0,1]; TINT mix strength (per-widget) */
} nt_ui_radial_image_style_t;
_Static_assert(sizeof(nt_ui_radial_image_style_t) == 44, "nt_ui_radial_image_style_t stable ABI (44 B)");

/* Use instead of bare {0} — image.color_packed=0 renders fully transparent, image.slice9_scale
 * must be positive. material stays .id==0 until the game assigns the radial-image
 * material for the chosen reveal mode. tint defaults to white @ 0.6 strength. */
static inline nt_ui_radial_image_style_t nt_ui_radial_image_style_defaults(void) {
    return (nt_ui_radial_image_style_t){
        .image = nt_ui_image_style_defaults(),
        .inner_radius_norm = 0.0F,
        .material = (nt_material_t){0},
        .tint_color_packed = 0xFFFFFFFFU, /* white */
        .tint_strength = 0.6F,
    };
}

/* The shader's `Material` block, the params of a reveal material (one material per reveal
 * mode): reveal_mode = {mode, dim_factor, 0, 0}. TINT is per-widget
 * (style->tint_color_packed/tint_strength -> a_tint), not a material param. */
typedef struct {
    float reveal_mode[4];
} nt_ui_radial_image_params_t;

/* Two-angle form. angle_start/angle_end in radians, mathematical convention
 * (0=+X, CCW+). An unresolved region keeps the box and draws nothing; the material needs its
 * program even then (asserted). data may be NULL. decl may be NULL
 * (GROW/GROW); the widget owns image/backgroundColor/userData. Must be called
 * between nt_ui_begin and nt_ui_end on the active ctx. Sweep caveat as
 * nt_ui_radial.h: a negative fill*sweep_total puts end before start -> the
 * complementary span, not a short reverse arc. */
void nt_ui_radial_image(nt_ui_context_t *ctx, const nt_ui_element_data_t *data, nt_atlas_region_ref_t region, float angle_start, float angle_end, const nt_ui_radial_image_style_t *style,
                        const Clay_ElementDeclaration *decl);

/* fill convenience: angle_end = angle_start + clamp(fill,0,1) * sweep_total
 * (shares nt_ui_radial_fill_to_end). The common cooldown / nt_ui_hold_progress idiom.
 * fill is clamped [0,1]; sweep_total is the full sweep in radians. */
void nt_ui_radial_image_fill(nt_ui_context_t *ctx, const nt_ui_element_data_t *data, nt_atlas_region_ref_t region, float angle_start, float fill, float sweep_total,
                             const nt_ui_radial_image_style_t *style, const Clay_ElementDeclaration *decl);

#endif /* NT_UI_RADIAL_IMAGE_H */
