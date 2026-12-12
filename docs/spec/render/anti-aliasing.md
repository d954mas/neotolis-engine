# Anti-aliasing

The engine ships the parts of anti-aliasing and leaves the policy to the game: multisampled render
targets in `nt_gfx` ([Multisampled targets](architecture.md#multisampled-targets)), the
`nt_postfx_fxaa` helper, and a reference recipe in `examples/rtt_showcase` (region
`anti-aliasing` in `main.c`) that a game copies. There is no anti-aliasing module, render graph or
setting object: the game owns its targets, its passes and the player's choice.

Related: [Rendering Architecture](architecture.md), [Module Layout](../core/module-layout.md)

## Modes

The player picks one mode; a game lists only the modes it ships. Combined modes (FXAA over MSAA)
are left out: each covers what the other does, at the cost of both.

| Mode | What it smooths | Cost |
|---|---|---|
| Off | nothing | the scene target and its depth |
| FXAA | every contrast edge in the final image: geometry, alpha-tested cutouts, shading; it also softens text and fine texture detail drawn into the scene | one fullscreen draw at render resolution; a post target only below 100 % render scale |
| MSAA N | geometry edges only (coverage per sample); not alpha-tested cutouts or shading | N× the color and depth storage, a resolve at `end_pass` and the resolve target; bandwidth on tiled mobile GPUs unless the driver resolves on tile |

MSAA counts come from `gpu_caps.sample_counts`, which already holds only the counts that `RGBA8` and
every `DEPTH*` format allocate. The window's own `nt_gfx_desc_t.antialias` is a separate fixed choice
made at init; a game with a scene target leaves it off.

## nt_postfx_fxaa

`nt_postfx_fxaa_draw(source)` draws `source`, anti-aliased, over the viewport of the pass the
caller has open: the window pass at 100 % render scale, a post target below it. It opens no pass and
makes no target, so the caller decides where the result lands and draws over it in the same pass
(the UI, an inset). The source is a ready, single-sampled `sampler2D` color texture holding
display-encoded color, after any tonemap: FXAA detects edges on Rec. 601 luma of the stored values.
Taps land on texel centres when the viewport matches the source size; the helper samples through its
own `LINEAR` clamped sampler, whatever the texture's default. Integer and depth sources assert; a
multisampled one asserts in gfx at the bind.

The algorithm is FXAA 3.11 quality with preset-12 search steps (1, 1.5, 2, 4, 12), edge thresholds
0.125 / 0.0312 and subpixel blend 0.75. The shader runs in `highp`: in fp16 the texel-step UV sums
lose precision past about 1024 pixels and the edge search lands on the wrong texels. The draw is one
attribute-less triangle (`gl_VertexID`), so the helper owns no buffer. Alpha is the source's.

The helper owns its shader stages, program (and with it its pipeline), sampler and empty vertex
input. It binds its pipeline, vertex input and texture, restores none of them and binds no uniform
block. Init, restore and the lost-context return follow `nt_postfx_blur`
([Module Layout](../core/module-layout.md)): `draw` returns false while the context is lost and while
its program links after init or a restore; nothing is recorded, and the caller presents its plain
copy that frame. A link failure asserts.

## Frame recipe

The game keeps the mode, the MSAA count and the render scale, and what its targets were made for.
Each frame:

1. **Restore.** In the frame that restores the context, destroy the target textures (the loss freed
   the targets and left the textures as husks only their owner destroys) and forget their size. The
   new context may run on another adapter: if the MSAA count is no longer in `sample_counts`, fall back
   to Off.
2. **Apply, before the first pass.** Compute the scene size as the window size times the scale, in a
   type wide enough for the product, rounded and at least one pixel. If the size, mode, count or scale
   changed, destroy the textures and make new ones (destroying a live texture between the first
   `nt_gfx_begin_pass` and `nt_gfx_end_frame` breaks the frame rule):
   - Off and FXAA: `RGBA8` color read `LINEAR` and a depth texture, one target. FXAA below 100 % also
     makes a single-sampled post target of the same size.
   - MSAA: color and depth with `samples = N` and default filters (multisampled storage has no
     sampler), one target, and a single-sampled `LINEAR` resolve target with no depth.
3. **Check the context.** A loss during the makes leaves handles 0; render target 0 is the window, so
   the frame skips its passes until the restore.
4. **Scene pass** into the scene target. MSAA names the resolve target and sets `discard_color` and
   `discard_depth`: the resolve happens at `end_pass`, and the discards let ANGLE's Vulkan backend
   resolve on tile. Off and FXAA set `discard_depth` when nothing reads depth later.
5. **FXAA below 100 %:** a pass on the post target and `nt_postfx_fxaa_draw(scene color)`, so FXAA
   treats each scene texel once and the upscale stays a plain bilinear draw.
6. **Window pass.** FXAA at 100 % calls `nt_postfx_fxaa_draw(scene color)` here, with no target and
   no copy. Otherwise draw the single-sampled scene color (Off), the resolve (MSAA) or the post result
   over the window. Then the overlays and the UI, which stay at window resolution and are not
   anti-aliased by the scene's mode.

Effects that sample the scene (the showcase's blur inset) read the single-sampled scene color: the
scene texture under Off and FXAA, the resolve under MSAA.

## Limits

- FXAA reads display-encoded values. A linear HDR scene tonemaps first and runs FXAA on the result.
- MSAA resolves `RGBA8` or `RGBA16F` color; an HDR scene resolves before its tonemap, so bright edges
  against dark ones lose their gradient. A tonemap per sample needs a custom resolve, which the
  engine does not have.
- Depth never resolves: an effect that needs scene depth under MSAA renders a single-sampled depth
  pass of its own.
- Render scale below 100 % blurs the whole scene; the recipe keeps the UI at window resolution.

## Later

A higher-quality post filter (SMAA) would be another `engine/postfx` helper with the same shape:
draw into the caller's pass, own its resources, no target. Temporal anti-aliasing needs a history
target, camera jitter and motion vectors, all owned by the game; the engine adds nothing for it until
a game needs it.
