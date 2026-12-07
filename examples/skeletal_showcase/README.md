# Skeletal showcase

`Skeleton & Pose` edits joint offsets on the code-defined humanoid and imported
Khronos rigs. `Skinned Meshes` plays their imported clips on textured meshes with
explicit palette upload. It includes the former Playback controls and optional
bones; there is no separate Playback scene, IK, mixer or animation library.

Build and run the native example with:

```bash
cmake --preset native-debug
cmake --build --preset native-debug --target skeletal_showcase
cd build/examples/skeletal_showcase/native-debug && ./skeletal_showcase.exe
```

The packs are loaded from `assets/skeletal_showcase.ntpack`,
`assets/skeletal_showcase_clips.ntpack`, and (on demand for R6)
`assets/skeletal_showcase_extra_clips.ntpack` relative to the working directory,
so run the executable from its own build directory.

The WASM shell is built after the native packs exist:

```bash
cmake --preset wasm-debug
cmake --build --preset wasm-debug --target skeletal_showcase
```

The build also copies `CREDITS.md`, `README.md`, and `licenses/` alongside the
shell output (`site_promo/index.md` carries the site copy).

The scene list contains `Skeleton & Pose`, `Skinned Meshes`, `Order &
Instancing`, `Mixing & Crossfades`, `Baked Crowd`, `Stress` and `Root Motion`. The top selector selects a
scene; the right panel holds the scene's controls. Stage
orbit is owned by the shell: drag with the left mouse button inside the stage,
drag with the right mouse button to pan, and use the wheel to zoom. UI controls
do not move the camera.

## Packs

`build_packs.c` builds three packs. The rig pack, `skeletal_showcase.ntpack`,
holds the sprite and text shaders, the UI atlas, the font, the two Khronos rigs,
and the KayKit Knight rig. Each imported rig has an NSKL skeleton, NSKN skin
binding and skinned MESH assets; KayKit Knight imports two NSKN bindings sharing
one 41-joint NSKL pose (`kaykit.nskn` for 6 body meshes on `skin 0`, and
`kaykit_clothes.nskn` for `helmet.mesh` and `cape.mesh` on `skin 1` with
reversed joint remap order and a non-identity mesh bind space `C`, identical
`rig_compat_id = 0xBCBA9BB7CCF7501A`). The clips pack,
`skeletal_showcase_clips.ntpack`, holds the four Khronos clips (Fox `Survey`,
`Walk`, `Run` and the CesiumMan walk) plus ten KayKit clips (seven core clips
and three root-motion clips: `dodge_back_retained`, `dodge_back_extracted`,
`aim_yaw`). Both mount at
init, and `Skinned Meshes` plays clips from the second pack on skeletons of the
first (and can reload the clips pack live during playback). The optional third
pack, `skeletal_showcase_extra_clips.ntpack`, holds `Knight Cheer (extra)`
(`skeletal_showcase/kaykit/cheer.nanm`, 30 fps, `q_bits = 12`, 8.36 KB raw /
3.47 KB gzip) exported from the same `raw/KayKit_Knight_Mixing.glb`; it stays
unmounted at startup until mounted on demand via `Mount +Cheer` (R6: adding a
clip pack at runtime without rebuilding the character). `raw/README.md` and
`CREDITS.md` list the raw inputs and their attribution.

Each glb is parsed once; its primary rig is imported with the default selection
(skin 0, no cut), and KayKit Knight additionally imports `skin 1`
(`kaykit_clothes.nskn`) with its two garment meshes (`helmet.mesh`, `cape.mesh`),
fed to both builder contexts. Skinned meshes are primitive 0 of each skin-bound
node (`Fox`, `CesiumMan`, 6 Knight body meshes on `skin 0`, 2 Knight garment
meshes on `skin 1`), exported with `POSITION`, `JOINTS` and `WEIGHTS`, float32
`TEXCOORD_0` and, for CesiumMan and KayKit, `NORMAL` (the Fox primitive has none). Base-color textures come from each primitive
material and ship uncompressed with mipmaps. Both CPU and GPU use the same textured
unlit shading; normals are not used. The Khronos clips are sampled at 24 fps
and KayKit at 30 fps; the builder prints
one report line per clip:

```
clip skeletal_showcase/fox/run.nanm: sample_count=29 duration=1.166667 cpu_error_lin=0.116841 (t=0.991667 joint=12) cpu_error_t=1.776836 (t=0.866667 joint=10)
```

`cpu_error_lin` is the largest Frobenius distance between the 3x3 parts of a
joint's model matrix sampled at runtime and the source curve, `cpu_error_t` the
largest translation distance in scene units, each with the time and joint it
was found at. Fox Survey, Walk and CesiumMan are whole frames at 24 fps and
report small errors; Fox Run is authored at 27.8 frames, so the builder logs a
`not a whole number` warning, ships 28 frames, and its report shows the larger
interpolation error the skeletal spec documents. Both are expected. The
generated headers in `generated/` (one per pack) are committed and
deterministic.

## Skeleton & Pose

The right panel selects joints and edits their local offsets. The stage shows
the selected subtree in amber.

The UI font is the existing `examples/ui_showcase/raw/font.ttf` Roboto Regular
file, distributed under the Apache License 2.0 by Google. Its original
metadata is retained in the source file; see the Roboto project license at
https://github.com/googlefonts/roboto/blob/main/LICENSE. The slider and
checkbox sprites (`bar_track.png`, `bar_fill_smooth.png`, `bar_thumb.png`,
`box_off.png`, `checkmark.png`) come from the same directory. The rig is
original code-defined data in `main.c`, with 21 joints and a symmetric rest
pose. `Test` is a reproducible asymmetric pose for checking forward-kinematic
propagation.

The `Rig` dropdown switches the scene between `Humanoid` (the code-defined rig
above), `Fox`, `CesiumMan`, and `Knight`. Fox and CesiumMan are the Khronos glTF sample
assets in `raw/` (see `raw/README.md` and the `*-LICENSE.txt` files for their
CC-BY 4.0 attribution); `build_packs.c` imports each one with the default rig
selection (skin 0, no cut) into an NSKL skeleton, and this scene shows only its
rest pose; the clips play in `Skinned Meshes`. Imported joints carry
`joint_id` hashes but no names, so their list reads `j00 C14E6FD1`. Every rig
is framed the same way: after FK at rest the scene computes the joint
centroid and extent, aims the camera at the centroid, and scales the camera
distance, near/far planes, bone width, joint spheres, axis length and the grid
cell by `extent / humanoid extent` (Fox is authored in centimetres, CesiumMan
is about 1.5 units tall). While an imported skeleton is not ready the stage
stays empty and the panel shows `loading...`. Joints whose whole ancestor
chain, themselves included, has zero rest translation draw as thin grey
scaffolding, so the link up to the first translated joint does not read as a
limb. NSKL does not mark exporter wrappers, so besides CesiumMan
`Z_UP`/`Armature` and Fox `root` this also covers Fox's skin joints
`_rootJoint` and `b_Root_00`, which rest at the origin. `Test` on an imported
rig bends every third joint outside that scaffolding about Z. The scene holds
at most 48 joints; the pack builder asserts it. Visual QA: CesiumMan stands
upright, Fox faces along its authored axis.

The properties panel shows the selected joint's local offset in degrees and its
resulting model-space 3x4 matrix. Offsets are composed in the fixed order
`q_offset = qz * qy * qx`, then `q_local = q_offset * q_rest`; the displayed
matrix comes from the full `nt_skeletal_fk` pass. `Axes on` draws local X/Y/Z
axes in RGB.

## Skinned Meshes

The scene owns one character clock (`time`, `duration`). Every frame the example
refetches the selected skeleton and clip views right after `resource_step`,
before the controls and the scene read them; the scene then advances `time`
via `nt_skeletal_advance_time(time, duration, dt * speed, loop)`, samples the
clip with `nt_skeletal_sample` and runs `nt_skeletal_fk` (over the rest pose
when no clip is selected). The stage draws the mesh with depth test and depth
writes. `Bones` enables the bone overlay; the humanoid also shows a hand marker.

Controls, top to bottom:

- `Character`: `Humanoid`, `Fox`, `CesiumMan` or `Knight`. Switching deselects
  the clip and refits the camera. Clip controls wait for the skeleton to load.
  `Knight` renders all 8 imported meshes (6 body parts on `skin 0` plus helmet
  and cape on `skin 1`, sharing 1 evaluated pose and one non-identity entity
  world TRS `pos=(0.2, 0, 0.1), rotY=0.3, scale=1.05`).
- `Clip`: every loaded clip whose `rig_compat_id` matches the selected
  skeleton, so CesiumMan lists its one clip and the Fox skeleton takes
  `Fox Survey`, `Fox Walk` and `Fox Run` in any order without being reloaded.
  Selecting a clip resets the track to time 0 and logs its name, duration and
  sample count once.
- `Play`/`Pause`: pause is `speed = 0` on the track, no special case.
- `Step`: pauses and seeks to the adjacent sample (backwards with `Reverse`)
  in frame arithmetic: with `Loop` on the index wraps, so a step at the last
  reachable sample lands on 0; with `Loop` off it clamps at the ends. The seek
  is a `time` write, not an `advance`: advancing by one grid interval lands one
  ulp short of the wrap point for many clip lengths.
- `Time`: a slider over the sample indices; a drag pauses and writes the clock
  as `frame * step`, so a seek lands exactly on the stored sample. With `Loop`
  on the last index is the sample before `duration`, the wrap point. Disabled
  without a scrubbable range (no clip, or a clip with a single reachable
  sample).
- `Speed x0.00..2.00`: the speed magnitude, step 0.05.
- `Loop`: passes `looping = true` to `nt_skeletal_advance_time`; off, the clock
  clamps to `[0, duration]` and holds.
- `Reverse`: negates the speed. Pause, step, loop and clamp all follow the
  sign.
- `Reload clips`: queues an unmount + remount of `skeletal_showcase_clips.ntpack`
  at the top of the next frame (before `nt_resource_step()` and `refresh_views()`)
  while playback is running, proving view refetch across reload without stale
  pointers or crashes.
- `Mount +Cheer` / `Unmount extra`: mounts or unmounts the optional third pack
  `skeletal_showcase_extra_clips.ntpack` at runtime (R6), adding
  `Knight Cheer (extra)` to the `Clip` dropdown on the running Knight without
  rebuilding the rig.
- The status line `<clip>  time / duration s` is the read-out for checks; `no
  clip` while none is selected.

`Reset` and `R` deselect the clip and restore speed x1, looping, playing and
forward. The `Step` and `Time` grid comes from the clip itself,
`duration / (sample_count - 1)`, not from a constant.

### CPU comparison

`CPU reference (pauses)` freezes the player and draws the CPU-deformed mesh in
place of GPU skinning, with the same pose, camera, texture, sampler and depth
settings. The visual check is that nothing changes when toggled. `Step`, the
time slider and clip selection move the reference; disable it to enable Play
again. Reset also remains paused while the reference is enabled.

The MESH type registration's `on_post_resolve` copies each imported mesh when
its provider publishes, decodes SOA/index compression, and keeps its own source
bytes independent of the pack and the GPU. Four packed weight bytes divided by
255 feed a scalar CPU deformation. Its RAW result is rasterized by the static
mesh renderer and survives context loss in CPU memory. The reference is rebuilt
only when the model pose differs from the one it was built from. Activated
meshes are immutable, so each rebuild re-activates the reference mesh; scrubbing
pays that per frame until #542 adds a vertex update. This is a verification mode
of the example, not a general CPU renderer or a required engine animation path.

### Body and clothes

`Humanoid motion` is an asymmetric, code-authored two-second clip. White body
and blue shirt have mixed-weight vertices. The shirt vertices use a different
mesh space: `C` scales by 1.25 and translates by (0.3, 0.25, -0.2).
Its vertices contain `inverse(C) * authored_position` and its binding contains
`IB_body * C`, so the two transforms cancel before deformation. Both meshes
receive the same nonidentity entity world transform, applied once after skinning.

Shared pose evaluates one track but builds two palettes because the inverse
binds differ. `Independent clothes` samples the clip for the clothes 0.45 s ahead
of the body's clock (wrapped or clamped like the track). These are skinned garments,
without cloth physics. `Bones & marker` transforms a point (0.2, 0.1, 0.15) on the
left hand through `E * G[hand]`; there is no socket object or attachment API.

## Order & Instancing

The instance slider selects an active prefix of 256 preallocated entities and
tracks. Inactive tracks pause; changing the count preserves their times.
`Shared binding` evaluates one pose and copies its deformation binding to all
active entities. Otherwise each active track produces its own palette. Tracks
keep advancing in either mode. One workspace is reused for sample/FK.

The game submits items in the displayed order without sorting. Alternating
meshes uses body and a shirt mesh in the body's authored space under the same
inverse binds; alternating materials uses two actual material handles.

| Mode | Pass 1 (Depth) draws | Pass 2 (Color) draws |
| --- | --- | --- |
| Grouped | 1 | 1 |
| Alternating meshes | N | N |
| Alternating materials | 1 | N |

`Two passes (Depth + Color)` executes two real sequential
`nt_gfx_begin_pass`/`nt_gfx_end_pass` passes over the single
`nt_skeletal_gpu_flush()` performed in `ordering_prepare()`: Pass 1 renders to
an offscreen `512×512` `DEPTH24`-only `nt_render_target_t` using a single
skinned depth material (`skinned.vert` + depth fragment shader, 0 surface
textures — collapsing alternating materials to 1 draw), and Pass 2 renders the
Color pass on the left half of the stage plus a linearized depth-texture
preview quad on the right half, reading the exact same prepared deformation bindings
and packed instance slice with zero extra palette uploads (`glTexSubImage2D = 1`). Per-pass counters show
measured draw calls and instances plus the expected count for that completed
frame, excluding UI.

The shared dynamic palette texture is 2048 by 256 RGBA32F texels (8.0 MiB CPU
staging + 8.0 MiB GPU texture = 16.0 MiB total; sized for 2,048 two-binding
Knight characters in `Stress`, while `nt_skeletal_gpu_flush` uploads only the
occupied rows). Each 21-joint humanoid palette uses 63 texels
(1008 useful bytes), so 32 palettes fit in one row (`ceil(N / 32) * 32768`
upload bytes for N independent palettes). Both views together draw 2N instances.

## Mixing & Crossfades

This scene is the game-side recipe for the engine's stateless skeletal kernels.
It owns four fixed track slots, clip assignments, gains, joint factors, one
snapshot and the order of `advance -> sample -> mix/override -> FK -> palette`.
There is no animation-player or graph hidden behind the controls. The optional
reusable player remains issue #569.

The scene uses one 41-joint KayKit rig, six mesh parts and seven 30 fps clips:
Idle, Walking_A, Running_A, Jump_Full_Short,
Unarmed_Melee_Attack_Punch_A, Death_A and Lie_StandUp. The result and optional source previews share
the same sampled poses and clocks. Frame-local samples and model matrices come
from `g_nt_mem_scratch`; the persistent snapshot is 40 bytes per joint. Slot
overflow is an `NT_ASSERT`, and a zero-gain occupied track still advances.

The five modes expose distinct composition rules:

- Crossfade mixes source and target with gains `(1-a, a)`. Run-to-death is the
  default high-contrast recipe; run-to-jump and idle-to-run remain available.
  Get up holds the final death pose while blending into Lie_StandUp.
- Blend space keeps idle/walk/run on one displayed normalized phase. The two-cycle mode
  uses `(1-v, v)`; the three-cycle mode uses adjacent triangular weights.
- Partial body compares a flat weighted mix (`0.25` below the spine, `3` on
  the spine subtree) with strict locomotion/action isolation. It releases the
  outgoing locomotion slot when the base transition completes.
- Override first builds the locomotion base, then applies the punch to the
  upper-body mask at alpha `0.8`; changing the base gain sum does not change
  the override strength. It also releases the completed base source.
- Interruption captures the current locomotion signal before reusing source
  slots. A new target starts at alpha zero from that frozen pose. Repeat asks
  for another target every `0.3 s`, while the independent arm action keeps its
  own clock.

Show sources draws the result and active source, target and action slots with
one palette per visible character and six render items per character. The
caption above the stage maps their positions. Mode changes and Reset demo preserve the camera;
switching top-level scenes still uses the shell's normal refit.

The culling sphere starts with `skin.any_pose_radius + max(clip.r_root)`. The
scene adds `4/255 * any_pose_radius` because its packed MESH has four normalized
UINT8 weight lanes. The base formula is valid for this committed derivative
because `prepare_kaykit_mixing.mjs` preserves root translation and rotations
while removing authored non-root translations and scale channels;
`raw/README.md` records the source, hashes and exact edit. A different asset
that changes non-root translation or local scale cannot reuse this bound
without a game-supplied radius or disabled culling.

## Baked Crowd

Demonstrates runtime-baked GPU crowds (`nt_skeletal_bank`), live
`RGBA16F` ↔ `RGBA32F` rebaking, and explicit `Baked ↔ CPU` switching on the
full imported KayKit Knight character (41 joints, 2 `NSKN` bindings `body` +
`clothes`, 8 skinned meshes, all 7 clips baked into one shared bank pair reused
with `Stress`). In `CPU` mode the scene draws without requiring ready banks.

All skinned scenes submit through the unified direct
`nt_mesh_renderer_draw_skinned` API (packing `nt_skinned_mesh_instance_t`
blocks into gfx frame storage), while `Baked Crowd` keeps one `nt_entity` +
`nt_transform_comp` per NPC to exercise entity destroy/respawn slot reuse.

Controls:

- `NPCs` (`1..256`, default `36` in a `6×6` square grid): active prefix of
  preallocated NPCs using game-owned `times[]` / `durations[]` arrays.
- `Path`: `Baked` / `CPU` / `Mixed 50/50` — explicit hard switch preserving
  clip, phase, and world TRS with zero material changes and zero
  allocations. When all visible NPCs are baked, `nt_skeletal_gpu` is never
  called (`Palette up: 0.0 KiB`).
- `Format`: `RGBA16F` (`fp16_tolerance = 0.005F`, `544 KiB`) ↔ `RGBA32F`
  (`1,088 KiB`), triggering an in-place `nt_skeletal_bank_bake` (exact 2×
  texture byte change).
- `Respawn NPCs`: destroys and recreates all `s_baked_crowd_entities` in place,
  exercising `nt_entity` + `nt_transform_comp` swap-and-pop and slot reuse
  (increments `Respawns`).
- `Mount +Cheer` & `Swap bank (+Cheer)` / `Revert bank (7)`: mounts the R6
  extra clip pack (`skeletal_showcase_extra_clips.ntpack`) and bakes a
  replacement 8-clip bank pair (`Bank (2x8 clips)`), verifies
  `nt_gfx_texture_ready`, swaps it live, and shuts down the previous bank
  (increments `Swaps`, 0 palette uploads).
- `NPC #0 on CPU`: switches only NPC `#0` to the CPU dynamic palette path while
  the rest of the crowd stays baked in the same scene.
- `Radius culling` and `Pause`: frustum sphere culling and freeze-frame toggle
  for comparing `Baked ↔ CPU` or `RGBA16F ↔ RGBA32F` on the same pose.

Edge-case coverage lives in automated real-GL suites rather than extra showcase
toggles: [test_skeletal_bank_native.c](../../tests/unit/test_skeletal_bank_native.c)
(native GL: two-bank A/B/A batch splits + independent surface-sampler reapply,
row-crossing frames, `sample_count == 1` clips, reverse wrap, nearest-frame
LOD, and same-bank baked crossfade) and
[skeletal_bank.spec.ts](../../tests/browser/skeletal_bank.spec.ts) (`browser_smoke`
real WebGL2 in CI: row-crossing, `sample_count == 1`, forward loop wrap,
reverse playback/wrap, and single-draw batching through `skin.glsl`).
`baked_snap_nearest` (7 lines) stays in game code (used by `Stress` Nearest
LOD) rather than `nt_skeletal_gpu.h`.

## Stress

CPU-path (#487) and baked-crowd (#479) stress scene for the imported two-binding
KayKit Knight character (41 joints, 2 `NSKN` bindings on 1 `NSKL` pose, 8
skinned meshes = 4,276 vertices / 14,136 indices per character), using direct
instanced submission (`nt_mesh_renderer_draw_skinned` over two shared
`nt_gfx_frame_alloc` instance blocks — one for the 6 body meshes, one for the 2
clothes meshes).

Controls:

- `Path`: `CPU` (`1..2048` chars, backed by the shared `2048 × 256` RGBA32F
  dynamic palette texture = 4,096 palettes; `flush` uploads only the occupied
  rows), `Baked FP32` (`1..2048` chars, 2 banks = `1,088 KiB`), or `Baked FP16`
  (`1..2048` chars, 2 banks = `544 KiB`).
- `Nearest LOD` (baked modes): `Off (24-fetch)`, `Far half (mixed)` (fixed
  grid split: first half of visible grid rows — the far half under the default
  `+Z` camera — snapped to 12-fetch, remaining half 24-fetch), or `All (12-fetch)`.
- `Characters` slider + exact preset buttons (`100 / 256 / 512 / 1024 / 1536 /
  2048`, available in both CPU and Baked modes for 1:1 comparison): active
  prefix of preallocated 8-mesh characters; grid width scales automatically
  (`16` cols for `≤ 512`, `32` for `≤ 1024`, `48` for `≤ 2048`).
- `Passes` (`1..3`, default 1): submits the same direct-instanced draws P times
  after a single palette flush (CPU) or zero palette uploads (Baked), reusing
  both instance blocks across all meshes on each binding and across every pass
  (cutting vertex-buffer upload bytes by 82% and GL calls by 54% at 3 passes vs
  per-entity `draw_list_skinned`).
- `Radius culling`: single-clip frustum sphere test (`(r_joints + max(reach) * s_max)
  * (1 + 4/255)`) before `sample`/`FK`/`palette` or bank lookup; culled
  characters advance only their lightweight track clock.
- `Pause` and `16x16 viewport`: freezes track clocks or shrinks the stage
  viewport to isolate vertex/skinning cost from fragment fill.

Live metrics use existing `nt_time_now()`, `g_nt_gfx.counters`, and
`nt_gfx_begin_segment` / `nt_gfx_poll_segment_time_ns` (no separate perf
framework): visible/culled counts, smoothed `Frame` ms/FPS, separate CPU
(`Sample`, `FK`, `Palette+pack`, `Flush`) or Baked (`Lookup+pack`, `Bank bake`,
`Fetch 1x / 2x`) timings, `GPU timer` segment time, draws, instances, separated
`Palette up` vs `Inst up` bytes, and resident staging+texture or bank memory.
Native CLI flags for scripted runs:
- `Stress`: `--scene stress --mode cpu|baked-fp32|baked-fp16 --lod off|mixed|all --frames N --chars C --passes P --cull 0|1 --viewport-small 0|1`
  (prints one steady-state summary line including `gpu_ms` and collected
  `gpu_samples` at the end of the `--frames` window, using a separate
  `"stress_skinned_meas"` GPU segment so warm-up queries cannot mix into
  measured averages).
- `Baked Crowd`: `--scene baked_crowd [--frames N]` (selects the scene on startup).
- `Root Motion`: `--scene root_motion [--frames N]` (selects the scene on startup).

### Root Motion

Demonstrates prepared time spans (`nt_skeletal_advance_span`), extracted rigid
root-motion deltas (`nt_skeletal_root_motion_delta`), and half-open unwrapped
event traversal (`nt_skeletal_events_begin` / `nt_skeletal_events_next`) over
both decoded CPU clips and baked playback (`nt_skeletal_motion_bank_t` shared
across body and clothes GPU banks):

- `Knight Dodge (XZ)`: compares `Dodge_Backward` extracted with
  `NT_SKELETAL_ROOT_XZ` against the retained clip (`Extracted root (XZ)` toggle),
  with events at `0.000 s` (`seam`), `0.033 s` (`launch`), `0.200 s` (`apex`),
  and `0.400 s` (`land`).
- `Knight Aim (YAW)`: plays `2H_Ranged_Aiming` extracted with
  `NT_SKELETAL_ROOT_YAW` (non-identity net cycle yaw `C.q != I`) and events at
  `0.000 s` (`seam`), `0.400 s` (`aim_turn`), and `1.200 s` (`aim_hold`).
- `Humanoid Curved (XZ+YAW)`: procedural curved walk on the `Humanoid` rig with
  simultaneous `XZ | YAW` root arc (`45°`, radius `2.4 m` per cycle, looping a
  circle via `C^k`), pelvis `Y` bob retained in pose, and seam + footstep events
  (`seam`, `foot_l`, `mid`, `foot_r`, `end_seam`).
- Controls: `Play`/`Pause`, `Reset Xform`, `Loop`, `Reverse`, `Apply delta to
  world`, `Baked bank (RGBA16F)` (Knight extracted clips), `Speed` (`0.1x..6.0x`
  for multi-wrap), `Seek` (sets time directly with zero delta and zero events),
  and live world pose / delta / event log readouts.

## Shell

The Controls panel header contains the common `Reset` button; `Reset` and `R`
reset the active scene and shared camera, re-applying the fit of the active
rig. Switching scenes resets the camera and refits the incoming rig, and the
Controls visibility setting is preserved.

To add a scene, define one typed state block and its callbacks in the scene
region of `main.c`, then append one descriptor to `s_scene_registry` with its
title and reset/update/cancel_input/declare_controls/draw callbacks. The
shell calls callbacks only for the active scene, preserves state while a scene
is inactive, closes scene input on transitions, and owns the stage camera,
the pending camera fit and panel visibility. Keep scene widget IDs under a
scene-specific prefix and keep all state fixed-size and example-local.

Source: [examples/skeletal_showcase/main.c](main.c).

## Visual QA

Skeleton & Pose: start the native executable, confirm the T-pose and ground
grid, select `left_forearm`, rotate it in the properties panel, then compare
the opposite arm and legs. Try `Test`, `Rest`, the `Controls` toggle, `Reset`,
and stage orbit/pan/zoom. Then switch `Rig` to `CesiumMan` and `Fox`, orbit
each one, and check that the framing, joint size and grid match the
humanoid's.

Playback: switch the scene to `Skinned Meshes`; Fox stands at rest and the status
line reads `no clip`. Open `Clip`: the three Fox entries are listed and
`CesiumMan` is not. Select `Fox Walk` and confirm the legs cycle and the
status time wraps at the duration; select `Fox Run` and confirm the skeleton
is not reloaded (the framing does not jump) and the log shows the new clip
line. Uncheck `Loop` and confirm the time clamps at the duration and the pose
holds; check `Reverse` and confirm it runs back to 0 and holds. Pause, press
`Step` a few times and confirm the time moves by one sample per press; drag `Time`
and confirm the pose follows. Switch `Character` to `CesiumMan`: `Clip` lists
only `CesiumMan`; select it and confirm the walk plays upright.

Mixing: switch to `Mixing & Crossfades`, enable Show sources and visit all five
modes. Crossfade starts with the high-contrast Run to Death recipe; also try Get
up, Run to Jump and Idle to Run while watching the complementary gains. Blend space
keeps every cycle clock phase-aligned, including the zero-gain clip. Partial
body leaves the legs on locomotion while the punch affects the torso and arms;
strict isolation removes the action from the legs completely. Override stays at
80% on the upper body while Base gain scale changes. In Interruption, press
Jump during the initial idle-to-run transition: the label changes to Frozen
snapshot at alpha zero. Enable Repeat and confirm handoffs rise while snapshot
and scene byte counts stay constant.

### Capture and compare

Enable the existing DevAPI groups when configuring a capture build:

```bash
cmake --preset native-debug -DNT_DEVAPI_ENABLED=ON -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_CAPTURE=ON -DNT_DEVAPI_GROUP_UI=ON
cmake --build --preset native-debug --target skeletal_showcase
```

Run from `build/examples/skeletal_showcase/native-debug`, select Skinned Meshes,
choose the pose, enable CPU reference, disable Bones and keep Controls visible for
the report. Keep the engine loop running; only the character player pauses. From
the repository root, with Pillow and NumPy installed:

```bash
python -m tools.devapi.scenarios.skeletal_compare --port 17890 --out build/skeletal-compare
```

This uses `SocketTransport` and `DevApiClient.capture_frame(scale=1)`: it
captures the stage with the CPU reference, clicks `CPU reference` off, captures
GPU skinning at the same pose and clicks it back on. It saves both stage images
and a JSON report, and exits with an error if the pose moved between the
captures or any-channel delta >2 affects more than 0.5% of the union of visible
model pixels. Empty coverage fails. The background must stay uniform and clear;
UI, ground and bones must be outside the compared area. Matching images are
expected: CPU computes positions while the static renderer still rasterizes them
on the GPU.

After activating the pinned SDK, build the WebGL2 capture variant:

```bash
cmake --preset wasm-debug -DNT_DEVAPI_ENABLED=ON -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_CAPTURE=ON -DNT_DEVAPI_GROUP_UI=ON
cmake --build --preset wasm-debug --target skeletal_showcase
python -m http.server 8125 --bind 127.0.0.1 --directory build/examples/skeletal_showcase/wasm-debug
```

Open `http://127.0.0.1:8125`, select the same pose, then capture once with and
once without `CPU reference` through the existing browser bridge. Capture replies are deferred; wait for the actual PNG. Keep one waiting loop per page: a loop left
running keeps polling and takes the next command's reply.

```js
const command = {method: "capture.frame", request_id: 1, params: {scale: 1}};
let reply = window.__devapi.submit(JSON.stringify(command));
while (!reply) {
    await new Promise(requestAnimationFrame);
    reply = window.__devapi.poll();
}
const response = JSON.parse(reply);
if (!response.ok) throw new Error(JSON.stringify(response.error));
const image = new Image();
image.src = "data:image/png;base64," + response.result.data;
document.body.append(image);
```

`--target web --web-dir build/examples/skeletal_showcase/wasm-debug` runs it on a
WebGL2 build through `tools/devapi/launch.py` instead. Real WebGL2
`WEBGL_lose_context` → `restoreContext` bank rebake is verified by
`skeletal_baked_crowd.py` below; full loss/retry across `Skinned Meshes` and
dynamic CPU palettes remains outside this scenario.

The mixing scene has a parallel reusable scenario. It selects the scene,
enables source previews, captures all five modes plus the Run-to-Death and
Death-to-Stand-up midpoints, exercises a same-frame interruption and repeats
interruptions long enough to prove slot/snapshot reuse:

```bash
python -m tools.devapi.scenarios.skeletal_mixing --port 17890 --out build/skeletal-mixing-native
```

`--target web --web-dir build/examples/skeletal_showcase/wasm-debug` runs it on WebGL2. The JSON report records visible alpha, slot count, snapshot bytes,
scene bytes and repeated handoff count alongside the PNGs.

The mixing scenario passed on native and WebGL2 for all five modes (pre-`V1d` /
single-skin Knight baseline; re-run `unverified`). Both runs observed
`Frozen snapshot source; handoffs 1` at alpha zero and multiple later
handoffs with unchanged snapshot and scene byte counts. The two high-contrast
midpoints also passed on both backends with alpha between 0.45 and 0.70.

Verification of the deformation comparison (`skeletal_compare` and `skeletal_v1_gate`, channel
tolerance 2, max fraction 0.005):

- **Native GL:** 0 mismatched pixels for Fox Walk, CesiumMan, the procedural
  humanoid (shared and independent clothes), and the two-binding imported
  **Knight** on shipped `V1d` (see [v1 Integration Gate (#488)](#v1-integration-gate-488)
  below). The ordering table was checked for N=17 with two passes.
- **WebGL2 Chromium (`--target web`):** **Knight** verified on shipped `V1d`
  with 0 mismatched pixels (see [v1 Integration Gate (#488)](#v1-integration-gate-488)
  below; Fox/CesiumMan/humanoid WebGL2 pairs were not separately re-captured).
- **Stress gfx capture:**
  - Direct `nt_mesh_renderer_draw_skinned` CPU & Baked FP16 (`ntcapture 5`,
    100 chars, 1 pass, native GL & WebGL2): verified in `skeletal_v1_gate.py`
    (CPU: 1 `glTexSubImage2D` upload / 8 `DRAW_INDEXED_INSTANCED`; Baked FP16:
    0 `glTexSubImage2D` / 8 `DRAW_INDEXED_INSTANCED`), plus Baked FP16 at 512
    chars (`0 B` palette upload, 2 bank textures bound, 8 draws = 4,096 instances).
- **Baked Crowd scenario (`tools/devapi/scenarios/skeletal_baked_crowd.py`, #479):**
  passed on both **native GL** (`native-debug`) and **WebGL2 Chromium** (`--target web` on `wasm-debug` with ASan+UBSan), reading the normal `Controls` panel: verifies 1-bank-per-binding batching (`Draws: 8`, `Palette up: 0.0 KiB`, all 7 Knight clips) on the exact `skeletal_showcase/stage` 3D crop, live `RGBA16F` ↔ `RGBA32F` rebake (exact 2× `VRAM` KiB, incremented `Bakes`, intact `Draws: 8`), paused non-zero-phase `Path` switches (`Baked → CPU → Mixed 50/50 → Baked`, `Palette up: 0.0 → >0 → 0.0 KiB`, `Draws: 8 / 8 / 16 / 8`, exact `NPC #0 time` preserved and paused Baked vs CPU silhouette IoU > 0.85), single-character `NPC #0 on CPU` override (`Draws: 16`), and on WebGL2 real `WEBGL_lose_context` (`isContextLost() === true` observed → `restoreContext()` → `isContextLost() === false` → incremented `Bakes`, `Ready: yes`, `Draws: 8`, `Palette up: 0.0 KiB`, non-empty 3D stage).

```bash
python -m tools.devapi.scenarios.skeletal_baked_crowd --host-bin build/examples/skeletal_showcase/native-debug/skeletal_showcase.exe --out build/skeletal-baked-native
python -m tools.devapi.scenarios.skeletal_baked_crowd --target web --web-dir build/examples/skeletal_showcase/wasm-debug --out build/skeletal-baked-web
```

This covers unlit position deformation, batching, baked crowds, and WebGL2
context-loss bank restoration; lighting normals remain outside this showcase.

## Runtime bank bake measurements (#478)

Measured with `nt_skeletal_bank_bake` (`native-release`, Clang 23.1.6, `-O3 -DNDEBUG`,
`NT_ASSERT_MODE=1`, `NT_SKELETAL_CHECKS=OFF`, `width = 0` → 2048, CPU bake + FP16 conversion +
transient staging allocation/free with a stubbed `nt_gfx_make_texture`, 1 warm-up + median of 11
repetitions on Windows x86_64):

| Workload | J | P | Clips | Frames | Texture (`fpr`) | FP32 bytes | FP32 bake | FP16 bytes | FP16 bake | Max `\|B\|` | Max FP16 `\|Δt\|` |
| --- | ---: | ---: | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Benchmark workload (`100J, 20×60`) | 100 | 100 | 20 | 1200 | `2048×200` (6) | 6,400.0 KiB | 3.560 ms | 3,200.0 KiB | 7.029 ms | 7.58 | 0.001953 |
| Fox (cm scale) | 25 | 24 | 3 | 130 | `2048×5` (28) | 160.0 KiB | 0.055 ms | 80.0 KiB | 0.204 ms | 88.64 | 0.029655 |
| CesiumMan | 21 | 19 | 1 | 49 | `2048×2` (35) | 64.0 KiB | 0.051 ms | 32.0 KiB | 0.069 ms | 1.00 | 0.000244 |
| KayKit Knight | 41 | 41 | 7 | 268 | `2048×17` (16) | 544.0 KiB | 0.308 ms | 272.0 KiB | 0.605 ms | 2.22 | 0.000965 |

No allocations occur after `nt_skeletal_bank_bake` frees its single transient staging workspace.

## Early performance measurements (#487)

### Environment and methodology

- **Host:** Windows 11 x86_64, Intel Core i9-14900HX, NVIDIA GeForce RTX 4080
  Laptop GPU (native OpenGL 4.6), Intel UHD Graphics `0x0000A788` (Chromium
  WebGL2 via ANGLE D3D11 `vs_5_0`/`ps_5_0`).
- **Toolchains:** Clang 23.1.6 (`native-release`, `-O3 -DNDEBUG`,
  `NT_ASSERT_MODE=1` TRAP, `NT_SKELETAL_CHECKS=OFF`), Emscripten 7.0.0 (`-O3`,
  scalar and `-msimd128`), Node v26.13.1, Arm `malioc` v2026.5.0
  (`Mali-G76` r0p0 Bifrost, driver r51p0).
- **Mobile phone status (verified, #479):** Huawei P40 (`ANA-NX9`, Kirin 990,
  Mali-G76 MP16, Chromium 156, vsync-off) measurements under
  [Stage C: Mobile phone](#stage-c-mobile-phone-huawei-p40--mali-g76-mp16) cover
  a full 5 min/arm warm sustained ABBA of shipped `V1d` vs 1-fetch `V2`
  (closing the second-shader decision per
  [measuring performance on phones](../../docs/perf-measurement.md)) plus a
  short 60 s/arm warm CPU-vs-Baked ABBA (`512 × 1`) and 12 s scaling windows
  (`256`–`2,048`). A 5–10 min/arm sustained CPU-vs-Baked ABBA remains optional.

### Real-kernel CPU and WASM summary

Full 21-rep tables (`p50 [IQR]`, with `p95/max` printed by the tool, pinned
core 0, High priority, hash-spaced interior fractional non-grid sample times;
measured on commit `3a68d6d85` before hoisting `sample_times[]` out of the
timed loop in `2771bcb3c`) and `llvm-objdump` / `wasm-dis` findings live in
[tools/research/skeletal_layout/RESULTS.md](../../tools/research/skeletal_layout/RESULTS.md).
Key medians (`J=60, C=100` dense synthetic and `C=100` imported Knight Run):

| Workload | Native x86-64 | WASM scalar (Node V8) | WASM `-msimd128` (Node V8) |
| :--- | ---: | ---: | ---: |
| Dense `sample` (fractional `u != 0`) | 5.49 ns/j | 6.30 ns/j | 6.47 ns/j |
| Dense `sample` (exact grid `u == 0` memcpy) | 2.04 ns/j | 2.52 ns/j | 2.57 ns/j |
| Dense `FK` | 7.65 ns/j | 8.96 ns/j | 8.07 ns/j |
| Dense `palette` (reversed remap) | 2.73 ns/e | 5.88 ns/e | **3.03 ns/e** (1.94×) |
| Dense `mix` (`J=60, C=1000, T=1/2/4`) | 4.18 / 3.66 / 3.58 ns/(j·in) | 6.07 / 5.04 / 4.72 | 5.63 / 4.86 / 4.61 |
| Knight Run body (`41J, 1/22/0`, sparse) | 2.11 / 10.47 / 2.73 | 3.44 / 13.93 / 6.78 | 2.65 / 11.05 / 3.15 |
| Knight Run clothes (`41J`, `skin 1`) | 2.10 / 10.32 / 2.72 | 3.15 / 14.34 / 9.24* | 2.61 / 11.97 / 3.16 |

*\*Single-run WASM scalar outlier vs `6.78 ns/e` on the same-size `41`-entry body binding.*

Disassembly confirmed 1 cold trap block (`ud2`/`unreachable`) per kernel and
automatic LLVM SLP vectorization of `nt_skeletal_mat34_mul` in
`nt_skin_palette_build` under `-msimd128` (`33 v128 / 9 f32`), while `sample`
and `mix` stay mostly scalar (input for #492).

### Stress scene (CPU path, native-release + `NT_GFX_GPU_TIMING_ENABLED=ON`, RTX 4080)

Imported Knight (`41J`, 2 bindings, 8 meshes = 4,276 verts / 14,136 indices per
char), shared `2048 × 64` RGBA32F palette texture (2.0 MiB staging + 2.0 MiB GPU
texture = 4.0 MiB total; pre-direct-instancing `draw_list_skinned` + `V1`
baseline, 180 measured frames after warm-up):

| Chars | Passes | Viewport | Draws | Instances | Palettes | Upload B (`occ`) | Sample / FK / Pal | Flush | GPU skinned | Frame |
| ---: | ---: | :--- | ---: | ---: | ---: | ---: | :--- | ---: | ---: | ---: |
| 100 | 1 | full | 8 | 800 | 200 | 425,984 B (92.4%) | 2.20 / 10.32 / 2.75 | 0.012 ms | 0.124 ms | 0.160 ms |
| 256 | 1 | full | 8 | 2,048 | 512 | 1,048,576 B (96.1%) | 2.19 / 10.09 / 2.80 | 0.465 ms | 0.430 ms | 0.750 ms |
| 512 | 1 | full | 8 | 4,096 | 1,024 | 2,097,152 B (96.1%) | 2.33 / 10.59 / 2.80 | 0.468 ms | 0.550 ms | 0.986 ms |
| 512 | 3 | full | 24 | 12,288 | 1,024 | 2,097,152 B (96.1%) | 3.19 / 10.37 / 2.99 | 1.204 ms | 1.474 ms | 1.880 ms |
| 512 | 1 | `16×16` | 8 | 4,096 | 1,024 | 2,097,152 B (96.1%) | 2.25 / 10.61 / 2.80 | 0.433 ms | 0.531 ms | 0.951 ms |
| 512 | 3 | `16×16` | 24 | 12,288 | 1,024 | 2,097,152 B (96.1%) | 2.31 / 10.04 / 2.90 | 1.264 ms | 1.438 ms | 1.864 ms |

- **Direct instancing vs `draw_list_skinned` (`512` chars, `3` passes):**
  switching `Stress` from 4,096 per-mesh ECS entities to 2 shared
  `nt_gfx_frame_alloc` instance blocks drawn with `nt_mesh_renderer_draw_skinned`
  cut 3-pass `buffer_bytes` from `881,650` to `161,016 B` (−82%), `frame_peak`
  from `867,200` to `146,480 B` (−83%) (pre-`10b0947fe`, before hiding live HUD
  timing labels under `--frames`), and total GL calls from `263` to `120`
  (−54%), while tiling pose workspaces to 32 characters cut static `.bss` from
  `2.06 MiB` to `132 KiB`. Post-refactor steady-state timings on shipped `V1d`
  and direct instancing are recorded under [Baked crowd & CPU vs Baked comparison (#479)](#baked-crowd--cpu-vs-baked-comparison-479).
- **Texture ring finding (deferred to #925):** a prototype 1..3 texture ring
  inside `nt_skeletal_gpu_t` was tested on GPU-bound native OpenGL (`512` chars
  / 3 passes), where `ring=1/2/3` all tracked `gpu_ms` closely due to driver
  swapchain backpressure while tripling GPU palette memory at `ring=3`. Because
  no win was confirmed on native and WebGL2/mobile remain open, `nt_skeletal_gpu_t`
  keeps a single preallocated RGBA32F texture; ring buffering stays deferred to
  #925 until a real game and target device show a measured need.

### Skinning vertex shader A/B decision (`assets/shaders/common/skin.glsl`)

Four earlier variants (`V0`, `V1`, `V1b`, `V2`) were measured dynamically on 512
Knight body+clothes characters = 4,096 instances/pass (12,288 instances / 6.57M
skinned vertices across 3 passes; ABBA windows, 30 warm-up + 30 measured frames
per window; vertex-bound verified by `16×16` vs full viewport and `p=1/2/3`
linear scaling). The shipped
shader (`V1d`) refactors the same single-program `alpha == 0` fast path into
bilinear 3-`vec4` row accumulation; see Stage A/B/C below for dynamic `V1d`
measurements across PC native GL, Intel UHD WebGL2, and Huawei P40 Mali-G76:

- `V0`: branch-free 2-fetch (always reads `a_skin_frames.xy` and `.zw`, lerps by `a_skin_alpha`).
- `V1`: single program with `if (a_skin_alpha == 0.0)` around the 4-joint `mat4x3` blend (12 fetches on `alpha == 0`, 24 fetches on `alpha != 0`).
- `V1b`: factored `m0`, early return on `a_skin_alpha == 0.0`, else `m1` + lerp.
- `V1d` (**shipped**): algebraically identical bilinear 3-`vec4` row accumulation (`r0, r1, r2` over `frame0`, then `if (a_skin_alpha != 0.0)` scale by `1 - a_skin_alpha` + accumulate `frame1` with `a_weights * a_skin_alpha`, single final `mat4x3` transpose) — eliminates the 8 B Mali-G76 stack spill of `V1` and lowers both shortest- and longest-path static cycles.
- `V2`: throwaway 1-fetch control (upper bound of a dedicated second program).

**Static analysis (`malioc` Mali-G76 r0p0 Bifrost + Chromium `WEBGL_debug_shaders` ANGLE D3D11 `vs_5_0`):**

| Variant | Mali-G76 Regs (occ) | Stack spill | Shortest `A / LS / T` (bound) | Longest `A / LS / T` (bound) | ANGLE HLSL lowering |
| :--- | :--- | ---: | :--- | :--- | :--- |
| `V0` (2-fetch) | 64 (50%) | 0 B | `9.30 / 8.00 / 12.00` (`T=12.0`) | `9.30 / 8.00 / 12.00` (`T=12.0`) | 0 `if`, `textures2D[].Load()` |
| `V1` (`if alpha==0`) | 64 (50%) | 8 B | `5.63 / 8.00 / 6.00` (`LS=8.0`, −33%) | `9.47 / 12.00 / 12.00` (`LS,T=12.0`) | preserves `if (_a_skin_alpha == 0.0)` |
| `V1b` (factored) | 64 (50%) | 4 B | `5.63 / 10.00 / 6.00` (`LS=10.0`, −17%) | `9.47 / 12.00 / 12.00` (`LS,T=12.0`) | preserves `if (_a_skin_alpha == 0.0)` |
| **`V1d` (3-`vec4`, shipped)** | **64 (50%)** | **0 B** | **`5.53 / 8.00 / 6.00` (`LS=8.0`, −33%)** | **`8.50 / 8.00 / 12.00` (`T=12.0`)** | **preserves `if ((_a_skin_alpha != 0.0))` around 2nd 12-`Load()` call (#479)** |
| `V2` (1-fetch) | 64 (50%) | 0 B | `5.37 / 7.00 / 6.00` (`LS=7.0`, −42%) | `5.37 / 7.00 / 6.00` (`LS=7.0`) | 0 `if`, `textures2D[].Load()` |

**Pre-`V1d` dynamic ABBA medians (`V0`/`V1`/`V1b`/`V2` only, 3 passes, 6.57M skinned vertices/frame; RTX 4080 = `GL_TIME_ELAPSED` GPU segment, Intel UHD WebGL2 = `requestAnimationFrame` wall frame time; shipped `V1d` dynamic results are in Stage A/B/C below):**

| Regime (viewport) | RTX 4080 GL `V0` (GPU) | RTX 4080 GL `V1` (GPU) | RTX 4080 GL `V2` (GPU) | Intel UHD WebGL2 `V0` (wall) | Intel UHD WebGL2 `V1` (wall) | Intel UHD WebGL2 `V1b` (wall) | Intel UHD WebGL2 `V2` (wall) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `α == 0` (`16×16`) | 1.450 ms | 1.457 ms (+0.5%) | 1.448 ms (−0.2%) | 21.65 ms | **16.45 ms (−24.0%)** | 16.90 ms (−21.9%) | 13.55 ms (−37.4%) |
| `α == 0` (`full`) | 1.679 ms | 1.679 ms (0.0%) | 1.674 ms (−0.3%) | 22.20 ms | **16.75 ms (−24.5%)** | — | 13.65 ms (−38.5%) |
| `α > 0` (`16×16`) | 1.454 ms | 1.469 ms (+1.1%) | — | 21.80 ms | **22.20 ms (+1.8%)** | 21.95 ms (+0.7%) | — |
| `mixed 50/50` (`16×16`) | 1.456 ms | 1.468 ms (+0.8%) | — | 22.10 ms | **17.55 ms (−20.6%)** | 17.85 ms (−19.2%) | — |

- **Decision:** ship **`V1d`** inside the single `assets/shaders/common/skin.glsl`
  program; do **not** add a second 1-fetch program (`V2`). `V1d` keeps the
  single-program ABI with zero pipeline/material split and is verified
  statically on Arm `malioc` Mali-G76 with `0 B` stack spill (`5.53/8.00/6.00`
  shortest and `8.50/8.00/12.00` longest `A/LS/T` cycles, vs `8 B` spill and
  `LS=12.0` on `V1`), functionally via native GL tests, real-WebGL2 Playwright
  probe (`tests/browser/skeletal_bank.spec.ts`), and WebGL2 DevAPI smoke, in
  `WEBGL_debug_shaders` ANGLE D3D11 HLSL lowering (branch preserved),
  dynamically in PC native GL and Intel UHD WebGL2 ABBA runs (`−20.8%` to
  `−23.7%` frame time on `alpha == 0`), in a short 60 s/arm warm Huawei P40 /
  Mali-G76 MP16 `512 × 1` CPU-vs-Baked ABBA run (`11.20` vs `11.11 FPS/100MHz`
  for 24-fetch vs 12-fetch, `+6.9%` over CPU at `10.48`), and in a full
  5 min/arm warm sustained Huawei P40 / Mali-G76 MP16 direct **`V1d` vs `V2`**
  ABBA run (see Stage C below: **`11.236` vs `11.279 FPS/100MHz` mean**,
  **`11.235` vs `11.238` median** = `+0.38%` / `+0.03%`, and at matched
  `600.0 MHz` `67.19` vs `67.03 FPS` full vp / `70.30` vs `70.05–70.28 FPS`
  `16×16` vp — zero measurable branch penalty on Mali-G76).

### Extended real-GPU `nt_skeletal_bank_bake` and WASM memory HWM

CPU bake + live `nt_gfx_make_texture` (`width = 0` → 2048, median of 7 after 1
warm-up; replacement-bank peak = 2× live GPU texture + 1× transient staging +
2× clip metadata table):

| Workload | J / P | Clips / Frames | Texture (`occ`) | FP32 / FP16 tex | Native GL FP32 / FP16 | WebGL2 FP32 / FP16 | Repl. peak FP32 / FP16 |
| :--- | :---: | :---: | :--- | ---: | ---: | ---: | ---: |
| Benchmark (`100J, 20×60`) | 100 / 100 | 20 / 1,200 | `2048×200` (87.9%) | 6,400 / 3,200 KiB | 4.847 / 6.743 ms | 2.7–5.1 / 6.3–8.1 ms | 18.75 / 9.38 MiB |
| Fox (cm scale) | 25 / 24 | 3 / 130 | `2048×5` (91.4%) | 160 / 80 KiB | 0.107 / 0.153 ms | 0.1 / 0.2 ms | 480 / 240 KiB |
| CesiumMan | 21 / 19 | 1 / 49 | `2048×2` (68.2%) | 64 / 32 KiB | 0.046 / 0.059 ms | 0.1 / 0.1 ms | 192 / 96 KiB |
| Knight body (`skin 0`) | 41 / 41 | 7 / 268 | `2048×17` (94.7%) | 544 / 272 KiB | 0.405 / 0.593 ms | 0.3 / 0.6 ms | 1,632 / 816 KiB |
| Knight clothes (`skin 1`) | 41 / 41 | 7 / 268 | `2048×17` (94.7%) | 544 / 272 KiB | 0.447 / 0.599 ms | 0.3 / 0.6 ms | 1,632 / 816 KiB |

- **WASM linear memory HWM** (`-sINITIAL_MEMORY=4194304 -sALLOW_MEMORY_GROWTH=1`):
  baking `100J × 1,200F` in FP16 first, then FP32 grew `WebAssembly.Memory`
  from **`4.00 MiB` (`4,194,304 B`) → `4.81 MiB` (`5,046,272 B`)** after the
  3.125 MiB FP16 staging buffer, and **`→ 7.56 MiB` (`7,929,856 B`)** after the
  6.25 MiB FP32 staging buffer. Because WASM linear memory never shrinks after
  `free()`, transient bake staging sets a permanent session HWM; FP16 cuts both
  GPU memory and the WASM HWM spike in half.
- **`nt_skeletal_bank_desc_t` defaults confirmed:** `width = 0` → 2048 achieves
  88–95% row occupancy across both 41J and 100J rigs with < 0.7 ms per binding
  for imported characters. No API changes needed.

### Link-time composition and incremental `.wasm.gz` without LTO

Verified by `scripts/check_skeletal_composition.py` (`tests/submodule/skeletal`,
Emscripten 7.0.0, `Release`, no LTO, `NT_ASSERT_MODE=1` TRAP,
`NT_SKELETAL_CHECKS=OFF`):

| Target | Included modules | Raw `.wasm` | `.wasm.gz` | Delta vs `skeletal_none` (raw / gz) | Verified absent symbols |
| :--- | :--- | ---: | ---: | ---: | :--- |
| `skeletal_none` | ordinary `nt_mesh_renderer` baseline | 17,547 B | 8,819 B | — | all `nt_skeletal*`, `nt_skin_*`, `nt_skinned_*`, `draw*_skinned` |
| `skeletal_cpu` | headless `nt_skeletal` only | 16,116 B | 8,094 B | (no gfx/renderer) | `nt_resource_*`, `nt_gfx_*`, `nt_mesh_renderer_*`, `skeletal_assets/gpu/bank` |
| `skeletal_cpu_render` | CPU + assets + GPU + direct skinned draw | 24,764 B | 12,313 B | **+7,217 B / +3,494 B** | `nt_skeletal_bank_*` |
| `skeletal_baked_render` | bank + direct skinned draw (no CPU mix/GPU) | 23,782 B | 11,839 B | **+6,235 B / +3,020 B** | `nt_skeletal_gpu_*`, `nt_skeletal_assets_*`, `mix`/`override`/`clip_decode` |
| `skeletal_full` | full v1 (CPU + bank + assets + GPU + render) | 27,529 B | 13,686 B | **+9,982 B / +4,867 B** | — |

The table retains activators, `deactivate`, view getters, `restore_gpu`, and
`nt_mesh_renderer_draw_skinned` (while `skeletal_none` omits
`nt_mesh_renderer_draw_skinned.c.o` at archive link time, keeping 0 B overhead).
All skeletal runtime modules now live in **three** CMake targets in
`engine/skeletal/` (`nt_skeletal`, `nt_skeletal_assets`, `nt_skeletal_gpu` with
`nt_skeletal_gpu.c` and `nt_skeletal_bank.c` isolated in separate TUs inside
`libnt_skeletal_gpu.a`) plus `nt_mesh_renderer_draw_skinned.c` inside
`nt_mesh_renderer`.

## Baked crowd & CPU vs Baked comparison (#479)

All Stage A, B, and C runs below exercise the **shipped `V1d` shader** and
direct `nt_mesh_renderer_draw_skinned` submission on the imported two-binding
KayKit Knight (`41J`, 2 bindings, 8 skinned meshes = 4,276 vertices / 14,136
indices per character, `--cull 0`). Per-frame **palette uploads** and
**instance-buffer uploads** are reported separately. In the tables below,
`Standalone path storage` lists each path's own storage (`544 KiB` / `1,088 KiB`
for the two Knight banks in a baked-only app with no `nt_skeletal_gpu`);
`skeletal_showcase` itself keeps its `16.0 MiB` dynamic pool resident until
shutdown for the CPU comparison scenes and adds the shared banks on top.

### Stage A: PC Native GL (`native-release` + `NT_GFX_GPU_TIMING_ENABLED=ON`, RTX 4080)

180 measured frames after warm-up (`--frames 180 --cull 0`). Note: the `100`–`512`
and `4,096`-char rows below were measured on the pre-unification `2048 × 64`
CPU pool (`4.0 MiB` resident, `512` CPU cap) with a temporary `4,096` baked cap
before unifying both paths at `2,048` characters (`2048 × 256` = `16.0 MiB`
resident); `nt_skeletal_gpu_flush` uploads only occupied rows, so per-frame
upload bytes at `100`–`512` are identical on the unified `2,048` build.

| Workload (`Chars × Passes`, vp) | Path / LOD | CPU Frame | Skeletal prep | Flush | GPU skinned | Palette up / Inst up | Standalone path storage |
| :--- | :--- | ---: | :--- | ---: | ---: | ---: | ---: |
| `100 × 1` (full) | CPU | 0.180 ms | 2.2 / 10.6 / 2.9 ns | 0.015 ms | 0.122 ms | 416 / 12.5 KiB | 4.0 MiB (pre-unify) |
| `100 × 1` (full) | Baked FP16 (24-fetch) | 0.088 ms | 12.2 ns/c (0.001 ms) | 0 | 0.105 ms | 0 / 12.5 KiB | 544 KiB (2 banks) |
| `100 × 1` (full) | Baked FP16 All-LOD (12-fetch) | 0.087 ms | 12.4 ns/c (0.001 ms) | 0 | 0.090 ms | 0 / 12.5 KiB | 544 KiB (2 banks) |
| `256 × 1` (full) | CPU | 0.691 ms | 2.2 / 10.6 / 2.9 ns | 0.421 ms | 0.330 ms | 1,024 / 32.0 KiB | 4.0 MiB (pre-unify) |
| `256 × 1` (full) | Baked FP16 (24-fetch) | 0.093 ms | 14.3 ns/c (0.004 ms) | 0 | 0.233 ms | 0 / 32.0 KiB | 544 KiB (2 banks) |
| `256 × 1` (full) | Baked FP16 All-LOD (12-fetch) | 0.096 ms | 13.7 ns/c (0.004 ms) | 0 | 0.225 ms | 0 / 32.0 KiB | 544 KiB (2 banks) |
| `512 × 1` (full) | CPU | 1.058 ms | 2.20 / 10.59 / 2.89 ns | 0.596 ms | 0.578 ms | 2,048 / 64.0 KiB | 4.0 MiB (pre-unify) |
| `512 × 1` (full) | Baked FP32 (24-fetch) | 0.105 ms | 10.0 ns/c (0.005 ms) | 0 | 0.609 ms | 0 / 64.0 KiB | 1,088 KiB (2 banks) |
| `512 × 1` (full) | Baked FP16 (24-fetch) | 0.105 ms | 11.3 ns/c (0.006 ms) | 0 | 0.605 ms | 0 / 64.0 KiB | 544 KiB (2 banks) |
| `512 × 1` (full) | Baked FP16 Mixed (50/50) | 0.109 ms | 10.8 ns/c (0.006 ms) | 0 | 0.566 ms | 0 / 64.0 KiB | 544 KiB (2 banks) |
| `512 × 1` (full) | Baked FP16 All-LOD (12-fetch) | 0.111 ms | 11.4 ns/c (0.006 ms) | 0 | 0.573 ms | 0 / 64.0 KiB | 544 KiB (2 banks) |
| `512 × 3` (full / `16×16`) | CPU | 1.938 / 2.021 ms | 2.2 / 10.6 / 2.9 ns | 1.453 / 1.469 ms | 1.408 / 1.598 ms | 2,048 / 64.0 KiB | 4.0 MiB (pre-unify) |
| `512 × 3` (full / `16×16`) | Baked FP32 (24-fetch) | 0.163 / 0.154 ms | ~11 ns/c (0.006 ms) | 0 | 1.603 / 1.512 ms | 0 / 64.0 KiB | 1,088 KiB (2 banks) |
| `512 × 3` (full / `16×16`) | Baked FP16 (24-fetch) | 0.164 / 0.158 ms | ~11 ns/c (0.006 ms) | 0 | 1.569 / 1.570 ms | 0 / 64.0 KiB | 544 KiB (2 banks) |
| `512 × 3` (full / `16×16`) | Baked FP16 Mixed (50/50) | 0.160 / 0.152 ms | ~11 ns/c (0.006 ms) | 0 | 1.553 / 1.442 ms | 0 / 64.0 KiB | 544 KiB (2 banks) |
| `512 × 3` (full / `16×16`) | Baked FP16 All-LOD (12-fetch) | 0.155 / 0.165 ms | ~11 ns/c (0.006 ms) | 0 | 1.577 / 1.580 ms | 0 / 64.0 KiB | 544 KiB (2 banks) |
| `2,048 × 1` (unified build, 30f) | CPU | 4.642 ms | 3.22 / 14.99 / 4.52 ns | 2.184 ms | n/a (timer off) | **8,192** / 256 KiB | 16.0 MiB (CPU+GPU) |
| `2,048 × 1` (unified build, 30f) | Baked FP16 (24-fetch) | **0.149 ms** (31×) | 14.2 ns/c (0.029 ms) | 0 | n/a (timer off) | **0** / 256 KiB | 544 KiB (2 banks) |

High-count Baked FP16 scaling (1 pass, full viewport, `--cull 0`, RTX 4080; `4,096` row measured on pre-unification `4,096`-cap build):

| Chars | Draws | Instances | Skinned verts | LOD | CPU Frame | Lookup+pack | GPU skinned | Palette up / Inst up |
| ---: | ---: | ---: | ---: | :--- | ---: | ---: | ---: | ---: |
| 1,024 | 8 | 8,192 | 4.38M | Off (24-fetch) / All (12-fetch) | 0.141 / 0.193 ms | 12.1 / 16.5 ns/c | 1.159 / 1.095 ms | 0 / 128 KiB |
| 2,048 | 8 | 16,384 | 8.76M | Off (24-fetch) / All (12-fetch) | 0.232 / 0.209 ms | ~13 ns/c | 2.029 / 2.041 ms | 0 / 256 KiB |
| 4,096* | 8 | 32,768 | 17.51M | Off (24-fetch) / All (12-fetch) | 0.422 / 0.381 ms | 14.7 / 15.1 ns/c (0.060 ms) | 4.321 / 4.122 ms | 0 / 512 KiB |

### Stage B: PC WebGL2 (`wasm-release`, Intel UHD `0x0000A788` ANGLE D3D11 `vs_5_0`/`ps_5_0`)

Sustained `requestAnimationFrame` wall frame time (`--disable-gpu-vsync`, 60 warm-up + 120 measured frames per window, ABBA forward + reverse order at `512 × 3`, `--cull 0`; measured on the pre-unification `2048 × 64` / `4,096`-cap build):

| Workload (`Chars × Passes`) | Path / LOD | Mean wall ms (ABBA fwd / rev) | FPS | WASM CPU skeletal prep | Palette up / Inst up | Standalone path storage |
| :--- | :--- | ---: | ---: | :--- | ---: | ---: |
| `512 × 1` (full) | CPU | 7.22 ms | 138.5 | 0.755 ms (`0.060 + 0.270 + 0.340 + 0.085`) | 2,048 / 64 KiB | 4.0 MiB (pre-unify) |
| `512 × 1` (full) | Baked FP32 (24-fetch) | 9.42 ms | 106.2 | 0.015 ms (29 ns/c) | 0 / 64 KiB | 1,088 KiB (2 banks) |
| `512 × 1` (full) | Baked FP16 (24-fetch) | 6.27 ms | 159.5 | 0.005 ms (10 ns/c) | 0 / 64 KiB | 544 KiB (2 banks) |
| `512 × 1` (full) | Baked FP16 Mixed (50/50) | 5.79 ms | 172.8 | 0.010 ms (20 ns/c) | 0 / 64 KiB | 544 KiB (2 banks) |
| `512 × 1` (full) | Baked FP16 All-LOD (12-fetch) | **5.04 ms** | **198.3** | 0.015 ms (29 ns/c) | 0 / 64 KiB | 544 KiB (2 banks) |
| `512 × 3` (full, ABBA) | CPU | **15.10 ms** (`15.30 / 14.89`) | 66.2 | ~0.680 ms (`sample+FK+pal+flush`) | 2,048 / 64 KiB | 4.0 MiB (pre-unify) |
| `512 × 3` (full, ABBA) | Baked FP32 (24-fetch) | 18.52 ms (`19.29 / 17.75`) | 54.0 | 0.012 ms | 0 / 64 KiB | 1,088 KiB (2 banks) |
| `512 × 3` (full, ABBA) | Baked FP16 (24-fetch) | 18.89 ms (`19.56 / 18.21`) | 52.9 | 0.008 ms | 0 / 64 KiB | 544 KiB (2 banks) |
| `512 × 3` (full, ABBA) | Baked FP16 Mixed (50/50) | 16.95 ms (`17.79 / 16.10`) | 59.0 | 0.008 ms | 0 / 64 KiB | 544 KiB (2 banks) |
| `512 × 3` (full, ABBA) | Baked FP16 All-LOD (12-fetch) | **14.96 ms** (`15.38 / 14.54`) | **66.8** | 0.010 ms | 0 / 64 KiB | 544 KiB (2 banks) |
| `1,024 × 1` (full) | Baked FP16 24-fetch → All-LOD | 12.96 → **9.89 ms** (−23.7%) | 77.2 → **101.1** | 0.015–0.020 ms (15–20 ns/c) | 0 / 128 KiB | 544 KiB (2 banks) |
| `2,048 × 1` (full) | Baked FP16 24-fetch → All-LOD | 25.14 → **19.32 ms** (−23.2%) | 39.8 → **51.8** | 0.030–0.035 ms (15–17 ns/c) | 0 / 256 KiB | 544 KiB (2 banks) |
| `4,096* × 1` (full) | Baked FP16 24-fetch → All-LOD | 50.03 → **38.29 ms** (−23.5%) | 20.0 → **26.1** | 0.075–0.145 ms (18–35 ns/c) | 0 / 512 KiB | 544 KiB (2 banks) |

Key Stage A & B findings:

- **CPU prep collapse:** at 512 characters, baked playback cuts CPU skeletal
  work by **~10× on native** (`1.058 ms → 0.105 ms` total frame; `0.006 ms`
  lookup+pack; **31× at 2,048 chars**: `4.642 ms → 0.149 ms`) and **~60× in
  WASM** (`~0.680 ms → 0.010 ms`) and eliminates the `2,048–8,192 KiB/frame`
  `texSubImage2D` palette upload (`0 B`). The two Knight FP16 banks occupy
  `544 KiB` GPU memory (`0 B` CPU staging) in a standalone baked-only path
  (which does not allocate `nt_skeletal_gpu`, vs `4.0–16.0 MiB` for a dynamic
  CPU staging+GPU pool); `skeletal_showcase` itself keeps its `16.0 MiB`
  dynamic pool resident until shutdown for the CPU comparison scenes and adds
  the shared `544 KiB` (`1,088 KiB` FP32) bank pair on top.
- **`V1d` ANGLE HLSL & hardware early-out verified:** `WEBGL_debug_shaders`
  confirms ANGLE D3D11 preserves `if ((_a_skin_alpha != 0.0))` around the
  second 12-`Load()` `f_nt_skin_accum_frame` call. On Intel UHD WebGL2
  (vertex-bound, confirmed by `16×16` matching full viewport), 24-fetch adds
  `+24–31%` wall time over 12-fetch, 50/50 mixed cuts half of that delta, and
  nearest-frame 12-fetch LOD saves **−20.8% frame time (+26.3% FPS)** at
  `512 × 3` (matching/beating CPU wall time `14.96` vs `15.10 ms` in 24 draws =
  8/pass) and **−23.2% to −23.7% (+30.2% to +31.0% FPS)** across `1,024`,
  `2,048`, and `4,096*` 1-pass runs (8 draws).
- **Rebake note:** cold/1-pass bake of `2 × 7` Knight clips takes `~0.6–1.2 ms`
  in WebGL2; live rebaking in the middle of a saturated 3-pass frame causes a
  one-time D3D11 pipeline sync stall (`75–134 ms`), confirming bake belongs at
  load/transition boundaries rather than mid-action frames.

### Stage C: Mobile phone (Huawei P40 / Mali-G76 MP16)

Measured on **Huawei P40 `ANA-NX9`** (Kirin 990, Mali-G76 MP16, Android 10,
Chromium `156.0.8078.0`, `ANGLE (ARM, Mali-G76, OpenGL ES 3.2)`, `720×1242`
canvas at `dpr=3`), single optimized `-O3` WASM build (`cmake --preset
wasm-release -DNT_DEVAPI_ENABLED=ON -DNT_DEVAPI_GROUP_CORE=ON
-DNT_DEVAPI_GROUP_UI=ON -DNT_UI_DEBUG_TOOLS=ON -DNT_METRICS_ENABLED=ON`,
`NT_ASSERT_MODE=1`, `NT_SKELETAL_CHECKS=OFF`) for all arms, vsync-off via
`/data/local/tmp/chrome-command-line` (`_ --disable-gpu-vsync
--disable-frame-rate-limit`, removed after the run), following
[measuring performance on phones](../../docs/perf-measurement.md).
(`FPS / 100 MHz` below is the mean of the six 10 s tick ratios per arm.)

**Short warm ABBA (`512 × 1` pass, 4,096 inst / 2.19M verts, `--cull 0`,
60 s per arm × fwd + rev, 10 s ticks, GPU clock via
`/sys/class/devfreq/gpufreq/cur_freq`, `shell_frame` HAL temp `45.1 → 39.6 °C`;
shorter than the 5–10 min/arm matched-temperature sustained protocol in
[measuring performance on phones](../../docs/perf-measurement.md)):**

| Path / LOD | FPS (fwd / rev, avg) | GPU MHz (fwd / rev) | **FPS / 100 MHz** (fwd / rev, **avg**) | p95 ms (fwd / rev) | p99 ms (fwd / rev) | WASM CPU prep (`512` chars) | Palette up |
| :--- | ---: | ---: | ---: | ---: | ---: | :--- | ---: |
| CPU | 21.84 / 26.58 (24.21) | 211.4 / 250.2 | 10.34 / 10.62 (**10.48**) | 111.5 / 84.9 ms | 141.8 / 123.6 ms | `3.2–6.0 ms` + `0.5–42.9 ms` flush stall | 2,048 KiB |
| Baked FP32 (24-fetch) | 24.34 / 28.91 (26.62) | 215.7 / 260.1 | 11.28 / 11.12 (**11.20**, +6.9%) | 56.4 / 51.5 ms | 86.8 / 62.0 ms | `0.1–0.6 ms` | 0 B |
| Baked FP16 (24-fetch) | 24.51 / 29.61 (27.06) | 219.9 / 263.4 | 11.15 / 11.24 (**11.20**, +6.9%) | **56.2 / 44.2 ms** | **79.2 / 71.2 ms** | **`0.1 ms`** (~50×) | 0 B |
| Baked FP16 Mixed (50/50) | 24.76 / 29.55 (27.16) | 220.3 / 271.3 | 11.24 / 10.90 (**11.07**, +5.6%) | 56.5 / 51.5 ms | 89.9 / 73.2 ms | `0.1 ms` | 0 B |
| Baked FP16 All-LOD (12-fetch) | 28.78 / 29.72 (29.25) | 260.7 / 266.7 | 11.08 / 11.14 (**11.11**, +6.0%) | **55.9 / 43.9 ms** | **78.3 / 68.5 ms** | **`0.1 ms`** | 0 B |

**Scaling & `16×16` vertex-isolation calibration (`12 s` warm windows, `shell 42.2–44.7 °C`, `GPU ~195–225 MHz`):**

| Workload | CPU `FPS/100MHz` (`p95`, CPU+flush) | Baked FP16 24-fetch (`p95`, prep) | Baked FP16 12-fetch (`p95`, prep) |
| :--- | :--- | :--- | :--- |
| `256 × 1` (full) | `20.40` (`55.6 ms`, `3.1 + 16.4 ms`) | `19.27` (`38.0 ms`, `0.2 ms`) | **`21.83`** (`37.6 ms`, `0.1 ms`) |
| `512 × 1` (`16×16` vp) | `10.68` (`95.1 ms`, `3.4 + 4.3 ms`) | `11.45` (`72.8 ms`, `0.1 ms`) | **`11.80`** (`55.9 ms`, `0.1 ms`) |
| `1,024 × 1` (full) | `5.49` (`200.2 ms`, `6.4 + 0.9 ms`, 4 MiB up) | `5.32` (`199.0 ms`, `0.2 ms`, 0 B up) | `5.32` (`159.9 ms`, `0.2 ms`, 0 B up) |
| `2,048 × 1` (full) | `2.55` (`372.4 ms`, `13.1 + 1.9 ms`, 8 MiB up) | `2.65` (`387.4 ms`, `0.3 ms`, 0 B up) | `2.67` (`343.3 ms`, `0.3 ms`, 0 B up) |

**Direct `V1d` vs `V2` warm sustained ABBA (`512 × 1` pass, Baked FP16 All
12-fetch, `--cull 0`, 5 min/arm × `V1d → V2 → V2 → V1d` after >10 min warm-up,
10 s ticks = 120 ticks total, fresh Chromium process per arm, byte-identical
`-O3` `index.wasm`/`index.js` differing only in the 6-line `if (a_skin_alpha !=
0.0)` branch inside `skeletal_showcase.ntpack`):**

| Arm (5 min / 30 ticks) | FPS mean | GPU MHz mean | **FPS / 100 MHz** (mean / med) | p95 med | p99 med | `> 33 ms` | `shell_frame` (`bat`) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| `A1` (`V1d`) | 67.19 | 600.0 | **11.199** / 11.232 | 18.6 ms | 48.2 ms | 1.7% | `37.98 → 39.21 °C` (`39–40 °C`) |
| `B1` (`V2`) | 67.03 | 600.0 | **11.173** / 11.181 | 18.7 ms | 47.9 ms | 1.8% | `38.89 → 39.51 °C` (`40 °C`) |
| `B2` (`V2`) | 51.42 | 451.8 | **11.385** / 11.361 | 18.6 ms | 42.1 ms | 19.9% | `39.26 → 39.62 °C` (`40 °C`, peak `40.57 °C`) |
| `A2` (`V1d`) | 31.70 | 281.5 | **11.273** / 11.243 | 37.5 ms | 53.1 ms | 45.5% | `39.27 → 37.95 °C` (`40 → 39 °C`) |
| **All 60 ticks `V1d` vs `V2`** | 49.45 vs 59.23 | 440.7 vs 525.9 | **11.236 vs 11.279** (**+0.38%**, med **+0.03%**) | 21.0 vs 18.7 ms | 49.8 vs 47.9 ms | 23.6% vs 10.8% | `38.80` vs `39.54 °C` mean |
| **Matched `600 MHz` (`A1` vs `B1`)** | **67.19 vs 67.03** | **600.0 vs 600.0** | **11.199 vs 11.173** (**−0.24%**) | **18.6 vs 18.7 ms** | **48.2 vs 47.9 ms** | **1.7% vs 1.8%** | `38.0–39.2` vs `38.9–39.5 °C` |
| **Matched `~270 MHz` (`A2` 29t vs `B2` 12t)** | **30.50 vs 30.51** | 270.5 vs 267.8 | **11.279 vs 11.394** (**+1.0%**) | **37.5 vs 37.2 ms** | **53.2 vs 52.8 ms** | — | `38.0–39.3` vs `39.6–40.6 °C` |
| **Warm `16×16` vp (`600 MHz`, 60 s/arm)** | **70.30** (`A2`) vs **70.28 / 70.05** (`B1/B2`) | **600.0** | **11.717** vs **11.714 / 11.676** (**−0.2%**) | **17.4** vs **17.8 / 17.6 ms** | **31.5** vs **32.2 / 33.5 ms** | **0.6%** vs **0.6 / 1.2%** | `37.8–38.4 °C` (`A1` hit a system 14.4 FPS/509 MHz throttle) |

Key Stage C mobile findings (#479 / #487):

- **Baked beats CPU on mobile CPU budget, upload traffic, and `512 × 1` pacing:**
  in the 60 s/arm Mali-G76 MP16 ABBA run at `512 × 1`, Baked FP16 delivers
  **+6.9% `FPS/100MHz`** (`11.20` vs `10.48`), cuts **`p95` frame time by ~49%**
  (`44–56 ms` vs `85–112 ms`) and **`p99` by ~43%** (`71–79 ms` vs
  `124–142 ms`) by eliminating the `2 MiB/frame` `texSubImage2D` flush stall,
  and cuts WASM CPU skeletal work by **~50×** (`3.2–6.0 ms` → `0.1 ms`, and
  `15.0 ms → 0.3 ms` at 2,048 chars). For a standalone baked-only app (no
  `nt_skeletal_gpu` allocated), resident bank memory is `544 KiB` vs `16 MiB`
  for the dynamic pool; in `skeletal_showcase`, the `16 MiB` CPU+GPU pool stays
  allocated alongside the shared `544 KiB` Knight banks for live comparison.
  In the shorter 12 s calibration windows, raw `FPS/100MHz` is mixed (CPU
  slightly ahead at `256` vs 24-fetch and `1,024`, behind at `256` vs 12-fetch,
  `512`, and `2,048`), and `p95` favors Baked everywhere except `2,048 × 1`
  24-fetch (`387.4 ms` vs CPU `372.4 ms`, whereas 12-fetch led at `343.3 ms`).
- **Clock normalization caught thermal/governor drift in both runs:** in the
  60 s/arm CPU-vs-Baked run raw FPS rose ~20% as `shell_frame` cooled `45.1 →
  39.6 °C` while `FPS/100MHz` stayed within 1–2%; in the 5 min/arm `V1d` vs `V2`
  run the thermal daemon stepped GPU clocks from `600` to `~270 MHz` mid-`B2`
  (`shell 40.1 °C`), making naive raw FPS diverge by 20% while `FPS/100MHz`
  stayed locked at `11.20–11.39` across both regimes.
- **No vertical `RGBA16F GL_LINEAR` bank, no second 1-fetch shader (`V2`), and
  no engine-side 2-bone LOD (closed):** the full 5 min/arm sustained Mali-G76
  ABBA proves `V1d` (`alpha == 0`) matches a branch-free 1-fetch `V2` shader
  within **`+0.38%` mean / `+0.03%` median `FPS/100MHz`** (`−0.24%` at exact
  `600.0 MHz`, `−0.2%` in `16×16` vertex isolation), and `24-fetch` vs
  `12-fetch` also matched within `< 1%` at `512 × 1`. One shipped `skin.glsl`
  (`V1d`) carries zero measurable mobile branch cost; game-side **mesh-LOD**
  (fewer vertices for distant crowds using the existing `NSKN`/bank) is the
  primary lever for higher mobile crowd counts.

## v1 Integration Gate (#488)

Closing epic #472 adds automated CI gates and full showcase verification across
native OpenGL and WebGL2:

- **Integrated C gate (`tests/unit/test_skeletal_v1_gate.c`, native + Node/WASM):**
  runs under `-Wl,--wrap=malloc/calloc/realloc/free` in `wasm-release` and Linux
  `native-release-test` (with a hook self-check so a 0 count cannot be a silent
  no-op) to prove **0 hot-path heap allocations** across full steady v1 frames
  (CPU mix/override + `nt_skeletal_gpu` + `nt_skeletal_bank` + sequential
  2-pass Depth/Color + direct `nt_mesh_renderer_draw_skinned`), balanced 1-alloc
  bank metadata lifetime (freed on re-bake/shutdown), live clip-pack reload
  during playback without stale views or pool growth, R6 extra clip pack mount
  + replacement bank swap, entity destroy/respawn slot reuse, 10 context-loss /
  restore cycles under tight texture/shader pools (`max_textures = 2`), and
  capacity-overflow assertions.
- **Native GL sequential 2-pass gate (`tests/unit/test_skeletal_v1_gate_native.c`):**
  verifies real OpenGL sequential `DEPTH24`-only pass → Color pass reading the
  exact same prepared bindings (`glTexSubImage2D` delta = 1 for CPU, 0 for
  Baked), matching CPU-deformed color and depth references.
- **WebGL2 Playwright smoke (`tests/browser/skeletal_bank.spec.ts` on `browser_smoke`):**
  verifies real Chromium WebGL2 sequential `DEPTH24`-only + Color 2-pass with
  1 `glTexSubImage2D` upload and real `WEBGL_lose_context` → `restoreContext`
  recovery of both `nt_skeletal_gpu` and `nt_skeletal_bank` against CPU
  references.
- **No-LTO composition & static zero-heap archive check (`scripts/check_skeletal_composition.py`):**
  verified in `wasm-release` without LTO (`skeletal_none` 8,819 B gz,
  `skeletal_cpu_render` +3,494 B gz, `skeletal_baked_render` +3,020 B gz,
  `skeletal_full` +4,867 B gz) plus per-TU isolation inside `libnt_skeletal_gpu.a`
  and negative `llvm-nm` assertions that `libnt_skeletal.a` and
  `libnt_mesh_renderer.a` reference zero `malloc`/`calloc`/`realloc`/`free`
  symbols. Full `skeletal_showcase` (`wasm-release`): `index.wasm` 417.5 KB raw
  / 163.7 KB gz, `index.js` 21.2 KB raw / 8.7 KB gz, packs 1.51 MB raw /
  318.7 KB gz (`skeletal_showcase.ntpack` 281.6 KB gz,
  `skeletal_showcase_clips.ntpack` 33.7 KB gz,
  `skeletal_showcase_extra_clips.ntpack` 3.5 KB gz).
- **Showcase end-to-end DevAPI gate (`tools/devapi/scenarios/skeletal_v1_gate.py`,
  verified on native GL + real Chromium WebGL2):** exercises all six scenes,
  live `Reload clips` (verifying reloaded clip readiness and time advancement),
  R6 `Mount +Cheer` + `Knight Cheer (extra)`, shipped **`V1d` GPU-vs-CPU
  parity** on the 2-binding 8-mesh Knight (`0 / 8,040` mismatched pixels on
  native GL, `0 / 7,191` on WebGL2), `Order & Instancing` 2-pass `ntcapture 5`
  (`accepted.PASS = 2`, `gl.glTexSubImage2D = 1`, `32,768 B`, `Pass 1 Depth 1/1`
  + `Pass 2 Color 17/17`), `Baked Crowd` replacement bank swap
  (`Bank (2x8 clips)`, `Swaps: 1`), `Respawn NPCs` (`Respawns: 1`), `Stress`
  direct `nt_mesh_renderer_draw_skinned` `ntcapture 5` (`CPU`: `glTexSubImage2D = 1`
  / `425,984 B` / 8 instanced draws; `Baked FP16`: `0` / `0 B` / 8 instanced
  draws), zero unexpected console/page errors, and 6 real `WEBGL_lose_context` →
  `restoreContext` recoveries across 5 scenes (Skinned, Order 2-pass, Mixing,
  Baked Crowd, and Stress CPU & Baked FP16).
- **Unverified:** a full 5–10 min/arm matched-temperature sustained mobile-phone
  CPU-vs-Baked ABBA (Stage C holds the 60 s/arm Mali-G76 run plus the full
  5 min/arm sustained `V1d` vs `V2` ABBA; run per `docs/perf-measurement.md`
  when a dedicated phone session is scheduled).

## Outside v1 (Extensions)

The showcase demonstrates v1 only; post-v1 extensions are tracked separately in
the skeletal specification: IK (#481), retargeting (#483), additive composition
(#552), root motion and event traversal (#491), explicit SIMD pose layout (#492),
resident-memory clip codec (#493), evaluation-rate LOD (#494), optional reusable
animation player (#569), ragdoll, and continuous bridge.
