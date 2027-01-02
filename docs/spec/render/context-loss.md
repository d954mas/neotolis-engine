# Context Loss

On the web the browser may take the GPU context away and give it back later; every GPU object is then gone.
Covers what the game sees, the calls it makes after a restore, and what each module brings back.
Native has no context loss.

How gfx notices a loss: [Render Architecture, Frame observation](architecture.md#frame-observation).

Related: [Frame Lifecycle](../runtime/frame-lifecycle.md), [Resource System, Context loss](../assets/resource.md#context-loss), [Material Model](material.md), [Fonts](font.md)

## What the game sees

- **Lost.** `g_nt_gfx.context_lost` is set. Creates return 0 and draws record nothing, so the game may keep
  running its frame. The exception is render target 0, which is the window: a target made during a loss is 0, so skip the
  passes that were meant for it. Test `context_lost`, not readiness: gfx may notice a loss before the
  browser reports it, and pipelines and textures stay ready until the `nt_gfx_begin_frame` that gets the report.
- **Restored.** The `nt_gfx_begin_frame` that restores the context sets `g_nt_gfx.context_restored` until the next one.
  A loss and a restore between two iterations also take this path. A new loss may come in the same iteration; the game then
  repeats the recovery at the next `context_restored`.
- **Never restored.** If the browser cannot make the context again, `context_lost` stays set for good.

## Which handles survive

- **Buffers, textures and shaders stay as *husks*:** the handle is valid, the GPU object behind it is gone. The game and
  the resource names hold them through the loss, so their owner destroys them after the restore. Binding, sampling or
  writing a husk asserts.
- **Pipelines, vertex inputs and render targets are freed by the loss.** They are assembled from other handles and made
  again by their users; a handle held across the loss is stale.

Destroying handle 0 does nothing for buffers, textures and shaders, so an owner whose create met a loss destroys without
a check. Destroying a stale one logs an error and changes nothing.

## Recovery

```c
nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
if (g_nt_gfx.context_restored) {
    nt_shape_renderer_restore_gpu(); /* and every other restore entry point in use */
    recreate_game_objects();         /* destroy the husks, make the objects, bind names again */
    nt_resource_restore_gpu();       /* once */
}
/* ... */
nt_resource_step();
nt_material_step();
nt_font_step();
/* first pass */
```

The calls inside the branch may go in any order. The branch comes before the steps and before the first pass, because it
destroys GPU objects (the [frame rule](architecture.md#draw-phase-command-stream)). The frame then renders normally: what is not back yet passes the same readiness
gates as during loading.

### Restore entry points

| Call | Brings back |
| --- | --- |
| `nt_resource_restore_gpu()` | GPU assets of packs, under their names: [Resource System, Context loss](../assets/resource.md#context-loss) |
| `nt_shape_renderer_restore_gpu()` | shaders, pipelines, templates. Settings stay; shapes queued before the call are dropped |
| `nt_postfx_blur_restore_gpu()`, `nt_postfx_present_restore_gpu()` | shaders, pipelines and the module's other objects |
| `nt_skeletal_gpu_restore_gpu(&gpu)` | the palette texture; one call for each pool |

The engine calls none of them. Each does nothing for a module that is not initialized, so a game may call them all.
They return nothing: a loss on the way latches in gfx and leaves handles 0, and the game calls them again at the next
`context_restored`. A failure on a live context is a bug and asserts, in the call or, for a link, in a later `nt_gfx_begin_frame`.
Each destroys before it creates, so pools need no spare room.

While the shaders of these modules link, as after init, they draw nothing: shape flush drops its queue; for the others
see [Module Layout](../core/module-layout.md) and [Anti-Aliasing](anti-aliasing.md).

### What comes back by itself

- **Materials** keep their handles. `nt_material_step` takes new pipelines once the shaders are back.
- **Fonts** keep their payload. `nt_font_step` makes the curve texture again and clears the glyph cache.
- **Sprite, text and mesh renderers** own no buffer and no pipeline; vertex inputs are made again on use.
- **gfx** makes its frame buffers again in `nt_gfx_begin_frame`, and samplers on use, under the same ids.

`nt_ui` owns no GPU object.

### What the game brings back

- **Its own shaders, buffers and textures.** They are husks: destroy each, make it again from its source data and
  [bind](../assets/resource.md#names) it again if a name showed it.
- **Its own pipelines, vertex inputs and render targets.** The loss freed them: overwrite the stale handle, there is nothing
  to destroy. The attachment textures of a target are husks. Contents are drawn again.
- **Skeletal banks:** bake them again from their views.
- **Stored handles of pack objects.** A mesh gets a new handle. From the first `nt_resource_step` after the
  restore a draw with the old handle or with 0 asserts: skip those entities until the name is ready, then write the new
  handle to their mesh components. Sprites find their regions again in `nt_sprite_comp_sync_resources`.
  Sorted render lists of earlier frames are invalid.

## Drawing until everything is back

A material without a ready pipeline is a normal state: `nt_sprite_renderer_set_material` and `nt_text_renderer_set_material`
accept it, and the mesh, sprite and text renderers draw nothing with it. Text also draws nothing until `nt_font_step` has made the curve texture.

A ready pipeline is not enough for a texture: a draw whose material texture is still missing asserts. Draw after
`nt_material_ready`, or give materials a [placeholder](material.md#placeholder-texture).
