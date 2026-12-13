#ifndef NT_POSTFX_PRESENT_H
#define NT_POSTFX_PRESENT_H

#include "graphics/nt_gfx.h"

/* Fullscreen draws of a single-sampled color texture into the pass the caller has open, stretched over
 * its viewport through a LINEAR clamp sampler; contract in docs/spec/render/anti-aliasing.md. The module
 * owns its programs and empty vertex input, and never opens a pass or makes a render target. */
void nt_postfx_present_init(void);
void nt_postfx_present_shutdown(void);
/* Rebuilds GPU resources after context restore; a loss during it is retried by the next restore. */
void nt_postfx_present_restore_gpu(void);
/* Both record nothing on a lost context or while their program links (startup, restore). */
void nt_postfx_present_copy(nt_texture_t source);
/* FXAA over display-encoded color; a plain copy until the FXAA program links. */
void nt_postfx_present_fxaa(nt_texture_t source);

#endif /* NT_POSTFX_PRESENT_H */
