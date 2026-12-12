#ifndef NT_POSTFX_FXAA_H
#define NT_POSTFX_FXAA_H

#include "graphics/nt_gfx.h"

#include <stdbool.h>

/* The module owns its shader stages, program (and so its pipeline), sampler and attribute-less
 * vertex input; it never makes or keeps a render target or a caller texture. */
void nt_postfx_fxaa_init(void);
void nt_postfx_fxaa_shutdown(void);
/* Rebuilds GPU resources after context restore; a loss during it is retried by the next restore. */
void nt_postfx_fxaa_restore_gpu(void);
/* Draws source, anti-aliased, over the viewport of the pass the caller has open. The source is a
 * ready single-sampled sampler2D color texture holding display-encoded color (after any tonemap);
 * taps land on its texel centres when the viewport matches its size. Binds its pipeline, vertex
 * input and texture and restores none of them; no uniform block.
 * True when the draw was recorded. False on a lost context or while the program links (after init
 * and after a restore): nothing is recorded, and the caller draws its plain copy instead. */
bool nt_postfx_fxaa_draw(nt_texture_t source);

#endif /* NT_POSTFX_FXAA_H */
