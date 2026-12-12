#ifndef NT_POSTFX_FXAA_H
#define NT_POSTFX_FXAA_H

#include "graphics/nt_gfx.h"

#include <stdbool.h>

/* FXAA over the pass the caller has open; contract in docs/spec/render/anti-aliasing.md. The module
 * owns its shader stages, program and empty vertex input, and never makes a render target. */
void nt_postfx_fxaa_init(void);
void nt_postfx_fxaa_shutdown(void);
/* Rebuilds GPU resources after context restore; a loss during it is retried by the next restore. */
void nt_postfx_fxaa_restore_gpu(void);
/* Draws source (single-sampled, display-encoded color) anti-aliased over the caller's viewport. False on a
 * lost context or while the program links: nothing is recorded, and the caller draws its plain copy. */
bool nt_postfx_fxaa_draw(nt_texture_t source);

#endif /* NT_POSTFX_FXAA_H */
