# Frame Lifecycle

The engine owns top-level frame execution; the game provides
init/fixed_update/update/render/shutdown callbacks. Defines the engine frame
order (input, resource step, scratch reset, fixed loop, transform update,
render), the fixed-update accumulator loop, the optional interpolation factor,
and the explicit no-system-registry policy.

Related: [Memory Policy](memory.md), [Platform Architecture](platform.md), [Transform](../data/transform.md)

The engine owns the top-level frame execution. The game provides callbacks.

## Engine callbacks exposed to game

```c
void game_init(void);
void game_fixed_update(float dt);
void game_update(float dt);
void game_render(void);
void game_shutdown(void);
```

## Engine frame order

```text
platform_step         ← nt_window_poll: native pumps device events into the next input
                        frame (web DOM listeners already did); publishes window sizes
nt_devapi_update      ← optional, dev-only: between frames, before nt_gfx_begin_frame
                        (stores the last finished capture, commands, injected input)
nt_gfx_begin_frame    ← takes the window framebuffer size for the frame (g_nt_window.fb_*),
                        closes the previous frame into g_nt_gfx.last_frame, syncs
                        context loss/restore, empties frame storage, opens this frame,
                        finishes program links (completed ones with parallel
                        compile; every pending one, blocking, without it);
                        capture builds keep the closed recorded frame for
                        nt_gfx_capture_read
if context_restored   ← the game's recovery branch (render/context-loss.md)
nt_input_poll         ← publishes the input frame (no event is applied here)
    → if pointer pressed && audio suspended → audio_try_resume()
nt_http_update        ← advances every HTTP request, packs opened by URL included
assign from ready packs ← game code: nt_resource_assign_all / nt_resource_assign
resource_step         ← reads packs, creates assigned assets, destroys released ones; before the
                        first pass
nt_material_step      ← right after it: materials take the pipelines of the shaders their names show
nt_font_step          ← makes the font curve texture at the start and after a loss; before the first pass
game-defined resource sync helpers
    → e.g. sprite_comp_sync_resources() after resource publication changes
audio_update          ← voice state management
nt_arena_reset(&g_nt_mem_scratch)  ← frame scratch arena cleared (see memory.md — memory categories)
fixed_update loop
game_update           ← CLAY layout, NT_UI_DATA_* allocations
transform_update
game_render           ← nt_ui_walk reads scratch pointers; any number of
                        gfx passes; from the first pass no live GPU object is
                        destroyed (the frame rule; readback buffers are exempt)
nt_gfx_end_frame      ← after the last pass, also when nothing renders; uploads
                        frame storage and executes the recorded draw-phase calls
nt_gfx_read_pixels    ← optional: reads the finished frame, before the swap; native
                        nt_gfx_read_pixels_to_buffer queues the read instead
nt_recorder_frame     ← optional, dev-only: records the finished frame; Windows queues
                        a read and encodes it three reads later, or at the end of the
                        recording (debug/recorder.md)
nt_devapi_frame_rendered ← optional, dev-only: builds a pending devapi capture reply
                        (debug/logging-errors-debugging.md)
nt_window_swap_buffers
```

The host owns the gfx frame boundary: `nt_gfx_init` opens the first frame and the
frame callback calls `nt_gfx_begin_frame` once at its start, before any other gfx
use (the resource and font steps included), also when nothing renders.
`nt_devapi_update` runs before it, between frames; gfx work of its commands (recorder
buffers) belongs to the frame just ended. Context
loss and restore are synced there; inside the callback only a failed gfx call
can still set `context_lost`. The callback ends with
`nt_gfx_end_frame` after its last pass and before `nt_window_swap_buffers`,
also when nothing renders. Pre-loop loading lands in the first frame, which
only loads; teardown work after the last callback lands in a frame that
`nt_gfx_shutdown` discards. Stats readers in the callback read the previous
callback's frame from `g_nt_gfx.last_frame`; devapi commands run between frames
and read the frame just ended from `g_nt_gfx.counters`. See
[frame observation](../render/architecture.md#frame-observation).

`nt_arena_reset(&g_nt_mem_scratch)` MUST run before any scratch allocation in the
current frame — typically right after `audio_update`. Allocating then
resetting in the same frame invalidates pointers already handed to
systems (e.g. `nt_ui` retains them through `nt_ui_walk`).

## Fixed update loop

```c
accumulator += frame_dt;
int fixed_steps = 0;

while (accumulator >= fixed_dt && fixed_steps < max_fixed_steps)
{
    game_fixed_update(fixed_dt);
    accumulator -= fixed_dt;
    fixed_steps++;
}
```

Recommended defaults:

```c
fixed_dt = 1.0f / 60.0f
max_fixed_steps = 4
```

## Update responsibilities

### `game_fixed_update(dt)`

Stable simulation: movement, AI, combat, timers, deterministic logic, future physics.

### `game_update(dt)`

Frame-based logic: camera, UI logic, effect fades, interpolation inputs, render-state preparation.

### `transform_update()`

Happens after gameplay movement, before render.

## Optional interpolation factor

```c
float alpha = accumulator / fixed_dt;
```

Can be used for render interpolation between previous/current transform state.

## Systems registry not used

The engine does not have a system registry. The game calls its systems explicitly in code. System order is defined explicitly. No phases, dependency graph, or scheduler.

```c
void game_fixed_update(float dt)
{
    movement_system_fixed(dt);
    ai_system_fixed(dt);
    combat_system_fixed(dt);
}

void game_update(float dt) {
    camera_system_update(dt);
    ui_system_update(dt);
}
```
