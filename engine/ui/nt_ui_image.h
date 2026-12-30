#ifndef NT_UI_IMAGE_H
#define NT_UI_IMAGE_H

/* Stateless image widget. Style is static-const safe; data may be NULL. */

#include <stdint.h>

#include "atlas/nt_atlas.h" /* nt_atlas_region_ref_t */
#include "clay.h"
#include "material/nt_material.h" /* nt_material_t (custom-attr path) */
#include "ui/nt_ui.h"             /* nt_ui_element_data_t, nt_ui_image_style_t */

typedef struct nt_ui_context nt_ui_context_t;

extern const nt_ui_widget_def_t NT_UI_IMAGE_DEF;

/* Use instead of bare {0} — color_packed=0 would render fully transparent. */
static inline nt_ui_image_style_t nt_ui_image_style_defaults(void) { return (nt_ui_image_style_t){.color_packed = 0xFFFFFFFF, .origin_x = 0.5F, .origin_y = 0.5F, .slice9_scale = 1.0F}; }

/* decl may be NULL (GROW/GROW); engine owns image/backgroundColor/userData.
 * An unresolved region (atlas not published, name absent) keeps the element's box and draws nothing. */
void nt_ui_image(nt_ui_context_t *ctx, const nt_ui_element_data_t *data, nt_atlas_region_ref_t region, const nt_ui_image_style_t *style, const Clay_ElementDeclaration *decl);

/* Generic custom-attr atlas-region emit (radial/radial_image/SDF). Injection is name-bound:
 * the material attr_map names the floats; the walker fills a_layout/a_uvrect by name, bakes
 * the rest verbatim. Contract: material ready, custom_bytes == attr_map_count*16 (asserted)
 * <= NT_SPRITE_CUSTOM_STRIDE_MAX. data/decl may be NULL.
 * spec: docs/spec/ui/radial-widgets.md */
typedef struct {
    nt_atlas_sprite_t sprite; /* from nt_atlas_ref_resolve. Atlas 0: REGION draws nothing, GEOMETRY takes a_uvrect from the white region */
    nt_ui_image_style_t style;
    nt_material_t material;
    const float *custom_attrs;
    uint8_t custom_bytes;
    uint8_t geom_mode; /* NT_UI_IMAGE_GEOM_REGION | NT_UI_IMAGE_GEOM_GEOMETRY */
    /* OPTIONAL: expected attr names in block order, NULL-terminated. Debug-asserts the
     * material's attr_map matches so verbatim data attrs can't bake at wrong offsets. NULL = skip. */
    const char *const *attr_names;
} nt_ui_image_custom_t;

void nt_ui_image_custom(nt_ui_context_t *ctx, const nt_ui_element_data_t *data, const nt_ui_image_custom_t *img, const Clay_ElementDeclaration *decl);

#endif /* NT_UI_IMAGE_H */
