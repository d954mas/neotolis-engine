#ifndef NT_DEFORMATION_BINDING_H
#define NT_DEFORMATION_BINDING_H

#include <stdint.h>

#include "graphics/nt_gfx.h"

/* Borrowed texture + two frame origins; CPU palettes have x1 == x0, y1 == y0,
 * alpha 0; bank lookups fill both origins. Origins are x/y pairs, not a linear
 * index: the shader fetches with an ivec2 and the vertex attribute types have
 * no 32-bit integer. */
typedef struct {
    nt_texture_t texture;
    uint16_t x0, y0, x1, y1;
    float alpha;
} nt_deformation_binding_t;

#ifndef __cplusplus
_Static_assert(sizeof(nt_deformation_binding_t) == 16, "nt_deformation_binding_t is 16 bytes");
#endif

#endif /* NT_DEFORMATION_BINDING_H */
