#ifndef NT_POSTFX_PRESENT_H
#define NT_POSTFX_PRESENT_H

#include "graphics/nt_gfx.h"

/* Fullscreen draws of a single-sampled color texture into the pass the caller has open, stretched over
 * its viewport; contract in docs/spec/render/anti-aliasing.md. The module owns its shaders and empty
 * vertex input, and never opens a pass or makes a render target. */
void nt_postfx_present_init(void);
void nt_postfx_present_shutdown(void);
/* Rebuilds GPU resources after context restore; after a loss during it the game calls it again at the next restore. */
void nt_postfx_present_restore_gpu(void);
/* Both record nothing on a lost context or while their shaders link (startup, restore). The copy samples
 * through the source's own sampler, so the game picks how it stretches (LINEAR, or NEAREST for pixel art). */
void nt_postfx_present_copy(nt_texture_t source);
/* FXAA over display-encoded color through a LINEAR clamp sampler; a plain copy until the FXAA shaders link. */
void nt_postfx_present_fxaa(nt_texture_t source);

#endif /* NT_POSTFX_PRESENT_H */
