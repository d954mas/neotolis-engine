# Anti-aliasing

The engine ships the parts of anti-aliasing and leaves the policy to the game: multisampled render
targets in `nt_gfx` ([Multisampled targets](architecture.md#multisampled-targets)), the
`nt_postfx_present` helper (a copy and FXAA), and a reference recipe in `examples/aa_showcase` (region
`anti-aliasing` in `main.c`) that a game copies. There is no anti-aliasing module, render graph or
setting object: the game owns its targets, its passes and the player's choice.

Related: [Rendering Architecture](architecture.md), [Module Layout](../core/module-layout.md)

## Modes

The player picks one mode; a game lists only the modes it ships. Combined modes (FXAA over MSAA)
are left out: they cost both, and FXAA softens again the edges MSAA already smoothed.

| Mode | What it smooths | Cost |
|---|---|---|
| Off | nothing | nothing at 100 % render scale, where the scene draws straight into the window; below it, the scene target, its depth and the upscale draw |
| FXAA | every contrast edge in the final image: geometry, alpha-tested cutouts, shading; it also softens text and fine texture detail drawn into the scene | one fullscreen draw at render resolution; a post target only below 100 % render scale |
| MSAA N | geometry edges only (coverage per sample); not alpha-tested cutouts or shading | N× the color and depth storage, a resolve at `end_pass` and the resolve target; bandwidth on tiled mobile GPUs unless the driver resolves on tile |

MSAA counts come from `gpu_caps.sample_counts`, which already holds only the counts that `RGBA8`, `R8` and
every `DEPTH*` format allocate. The window's own `nt_gfx_desc_t.antialias` is a separate fixed choice
made at init; a game with a scene target leaves it off.

## nt_postfx_present

The helper draws a single-sampled color texture over the viewport of the pass the caller has open,
stretched to it: `nt_postfx_present_copy(source)` as is, `nt_postfx_present_fxaa(source)`
anti-aliased. It opens no pass and makes no target, so the caller decides where the result lands and
draws over it in the same pass (the UI, an inset). The source is a ready `sampler2D` color texture.
The copy samples it through the texture's own sampler, so the game picks how a stretch filters
(`LINEAR`, or `NEAREST` for pixel art); FXAA samples through a `LINEAR` clamped sampler whatever the
texture's default, so an `RGBA32F` source needs `gpu_caps.has_float_texture_linear`. Integer and depth
sources assert; a multisampled one, and `RGBA32F` with linear filtering it lacks, assert in gfx at the
bind. When the viewport matches the source size, taps land on texel centres, and an `RGBA8` copy into an
`RGBA8` target is exact (an sRGB source decodes on sampling, and a float one passes `mediump`).

FXAA takes display-encoded color, after any tonemap, and detects edges on Rec. 601 luma of the sampled
values; an sRGB texture samples as linear values, so the caller does not pass one. The algorithm is
FXAA 3.11 quality, preset 12: search taps 1, 2.5, 4.5 and 8.5 texels along the edge, then a last step
of 12 texels without a tap; edge thresholds 0.125 / 0.0312 (quality first) and subpixel blend 0.75. The
UV and luma math runs in `highp` (the samples themselves are `mediump`): in fp16 the texel-step UV sums
lose precision past about 1024 pixels and the edge search lands on the wrong texels. Alpha is filtered with the color: flat regions keep the
source alpha exactly.

Each draw is one attribute-less triangle (`gl_VertexID`), so the helper owns no buffer. It owns two
programs (and with them their pipelines) over one vertex shader, and one empty vertex input; it destroys
its shader stages once the programs are made, and its sampler is a gfx-cached sampler object, not
destroyed by the helper. A draw binds its pipeline, vertex input and texture, restores none of them and
binds no uniform block. Init, restore and the lost-context return follow `nt_postfx_blur`
([Module Layout](../core/module-layout.md)). While the context is lost, and while a program links after
init or a restore, its draw records nothing; until the FXAA program links, `nt_postfx_present_fxaa`
draws the copy, so the caller needs no fallback. A link failure asserts.

## Frame recipe

The game keeps the mode, the MSAA count, the render scale and the size its targets were made for. Changing the choice is a setter that destroys the targets when a value changes; it runs before
the frame's first pass, because destroying a live texture between the first `nt_gfx_begin_pass` and
`nt_gfx_end_frame` breaks the frame rule. Each frame:

1. **Check the context.** A loss leaves handles 0; render target 0 is the window, so the frame skips
   its GPU work and its passes until the restore. A loss met during step 2 skips the passes too.
2. **Apply, before the first pass.** If the MSAA count is not in `sample_counts` (a restored context
   may run on another adapter), choose Off. Off at 100 % needs no targets: stop here. Compute the scene
   size as the window size times the scale, rounded (the recipe's 50 % floor keeps it at least one
   pixel; a size above `gpu_caps.max_texture_size` asserts in gfx at the make). If the size changed or the
   scene target is no longer valid (none yet, or a context loss freed it), destroy the textures (after a
   loss they are husks only their owner destroys) and make new ones:
   - Off and FXAA: `RGBA8` color read `LINEAR` and a depth texture, one target. FXAA below 100 % also
     makes a single-sampled post target of the same size.
   - MSAA: color and depth with `samples = N` and default filters (multisampled storage has no
     sampler), one target, and a single-sampled `LINEAR` resolve target with no depth.
3. **Scene pass** into the scene target, or into the window for Off at 100 %. MSAA names the resolve target and sets `discard_color` and
   `discard_depth`: the resolve happens at `end_pass`, and the discards let ANGLE's Vulkan backend
   resolve on tile. Every pass, the window's included, sets `discard_depth` when nothing reads depth
   later, so no depth image is stored. Off at 100 % keeps this pass open for the overlays and the UI of
   step 5.
4. **FXAA below 100 %:** a pass on the post target and `nt_postfx_present_fxaa(scene color)`, so FXAA
   treats each scene texel once and the upscale stays a plain bilinear draw.
5. **Window pass.** FXAA at 100 % calls `nt_postfx_present_fxaa(scene color)` here, with no target
   and no copy. Otherwise `nt_postfx_present_copy` draws the single-sampled scene color (Off), the
   resolve (MSAA) or the post result over the window. Then the overlays and the UI, which stay at window resolution and are not
   anti-aliased by the scene's mode.

Effects that sample the scene read the single-sampled scene color: the scene texture under Off and
FXAA, the resolve under MSAA.

## Limits

- FXAA reads display-encoded values. A linear HDR scene tonemaps first and runs FXAA on the result.
- MSAA resolves `RGBA8`, `R8` or `RGBA16F` color; an HDR scene resolves before its tonemap, so bright edges
  against dark ones lose their gradient. A tonemap per sample needs a custom resolve, which the
  engine does not have.
- An effect that needs scene depth names a depth texture to receive it, with MSAA or without (see [Multisampled targets](architecture.md#multisampled-targets)).
  Under MSAA an edge pixel then has one depth but several surfaces, so a per-pixel effect can halo there; compare the
  fragment's own depth with the resolved one.
- Render scale below 100 % blurs the whole scene; the recipe keeps the UI at window resolution.

## Later

A higher-quality post filter (SMAA) would be another `engine/postfx` helper with the same shape. Temporal
anti-aliasing needs a history target, camera jitter and motion vectors, all owned by the game.
