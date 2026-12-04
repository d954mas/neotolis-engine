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

The packs are loaded from `assets/skeletal_showcase.ntpack` and
`assets/skeletal_showcase_clips.ntpack` relative to the working directory, so
run the executable from its own build directory.

The WASM shell is built after the native packs exist:

```bash
cmake --preset wasm-debug
cmake --build --preset wasm-debug --target skeletal_showcase
```

The scene list contains `Skeleton & Pose`, `Skinned Meshes`, `Order &
Instancing`, `Mixing & Crossfades` and `Stress`. The top selector selects a
scene; the right panel holds the scene's controls. Stage
orbit is owned by the shell: drag with the left mouse button inside the stage,
drag with the right mouse button to pan, and use the wheel to zoom. UI controls
do not move the camera.

## Packs

`build_packs.c` builds two packs. The rig pack, `skeletal_showcase.ntpack`,
holds the sprite and text shaders, the UI atlas, the font, the two Khronos rigs,
and the KayKit Knight rig. Each imported rig has an NSKL skeleton, NSKN skin
binding and skinned MESH assets; KayKit Knight imports two NSKN bindings sharing
one 41-joint NSKL pose (`kaykit.nskn` for 6 body meshes on `skin 0`, and
`kaykit_clothes.nskn` for `helmet.mesh` and `cape.mesh` on `skin 1` with
reversed joint remap order and a non-identity mesh bind space `C`, identical
`rig_compat_id = 0xBCBA9BB7CCF7501A`). The clips pack,
`skeletal_showcase_clips.ntpack`, holds the four Khronos clips (Fox `Survey`,
`Walk`, `Run` and the CesiumMan walk) plus seven KayKit clips. Both packs mount at init, and
the Skinned Meshes scene plays the clips of the second pack on the skeletons of the
first, which is how the showcase exercises "a clip from another pack on an
already-loaded skeleton". `raw/README.md` lists the raw inputs and their
attribution.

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

The scene owns one character track. Every frame the example refetches the
selected skeleton and clip views right after `resource_step`, before the controls
and the scene read them; the scene then writes `track.speed` and `track.flags` from the controls, calls
`nt_skeletal_tracks_advance` with the frame `dt`, samples the clip at
`track.time` with `nt_skeletal_sample` and runs `nt_skeletal_fk` (over the
rest pose when no clip is selected). The stage draws the mesh with depth test
and depth writes. `Bones` enables the bone overlay; the humanoid also shows a hand marker.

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
- `Loop`: sets `NT_SKELETAL_TRACK_LOOPING`; off, the track clamps to
  `[0, duration]` and holds.
- `Reverse`: negates the speed. Pause, step, loop and clamp all follow the
  sign.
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

| Mode | Pass 1 draws | Pass 2 draws |
| --- | --- | --- |
| Grouped | 1 | 1 |
| Alternating meshes | N | N |
| Alternating materials | N | 1 |

`Two passes` draws the same poses/world transforms into two viewports within
one gfx pass. Pass 2 assigns one tint material and rebuilds the batch keys.
It does not test transitions between two `nt_gfx_begin_pass` calls. Both draws
reuse one palette upload. Per-pass counters show measured draw calls and
instances plus the expected count for that completed frame, excluding UI.

The shared dynamic palette texture is 2048 by 64 RGBA32F texels (2.0 MiB CPU
staging + 2.0 MiB GPU texture = 4.0 MiB total). Each 21-joint humanoid palette uses 63 texels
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

## Stress

Initial CPU-path stress scene (#487) for the imported two-binding KayKit Knight
character (41 joints, 2 `NSKN` bindings on 1 `NSKL` pose, 8 skinned meshes =
4,276 vertices / 14,136 indices per character). Baked crowds are added later in
#479.

Controls:

- `Characters` (`1..512`, default 100): active prefix of preallocated 8-mesh
  characters; each visible character advances its own `Knight Run` track,
  evaluates one pose (`sample → FK`), and builds two palettes (body + clothes)
  into the shared `2048 × 64` RGBA32F dynamic palette texture (16 palettes/row →
  1,024 palettes max = 512 two-binding characters).
- `Passes` (`1..3`, default 1): submits the same direct-instanced draws P times
  after a single `nt_skeletal_gpu_flush(&gpu)` to measure multi-pass upload and
  instance-buffer reuse (all 6 body meshes share one `visible`-instance block
  and both clothes meshes share a second, packed once via `nt_gfx_frame_alloc`
  and drawn with `nt_mesh_renderer_draw_skinned` — 64 KiB max vs 768 KiB with
  per-entity `draw_list_skinned`, cutting vertex-buffer upload bytes by 82% and
  GL calls by 54% at 3 passes).
- `Radius culling`: single-clip frustum sphere test (`(r_joints + max(reach) * s_max)
  * (1 + 4/255)`) before `sample`/`FK`/`palette` work; culled characters
  advance only their lightweight track clock.
- `Pause`: freezes track clocks while keeping draw submission live.

Live metrics use existing `nt_time_now()`, `g_nt_gfx.counters`, and
`nt_gfx_begin_segment` / `nt_gfx_poll_segment_time_ns` (no separate perf
framework): visible/culled counts, smoothed `Frame` ms/FPS, separate `Sample`,
`FK`, `Palette + instance packing` (with `ns/j` and `ns/e`), `Flush`,
`GPU timer` segment time, draws, instances, palette
count, upload bytes, row occupancy, and resident staging+texture memory. Native
CLI flags for scripted runs: `--scene stress --frames N --chars C --passes P
--cull 0|1 --viewport-small 0|1` (prints one steady-state summary line including
`gpu_ms` and collected `gpu_samples` at the end of the `--frames` window, using
a separate `"stress_skinned_meas"` GPU segment so warm-up queries cannot mix
into measured averages).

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
WebGL2 build through `tools/devapi/launch.py` instead.
Context-loss restoration is reviewed in code; a full loss/retry run remains
outside this showcase's evidence.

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

Verification of the deformation comparison (`skeletal_compare`, channel
tolerance 2, max fraction 0.005):

- **Native GL (pre-`V1d` `V1` baseline):** 0 mismatched pixels for Fox Walk,
  CesiumMan, the procedural humanoid (shared and independent clothes), and the
  two-binding imported **Knight** (`Knight Run` at `t=0.200 s`, 8 meshes / 2
  bindings on 1 pose: `9,677` covered pixels, **0 mismatched**; shipped `V1d`
  is verified on native GL via `test_skinned_mesh_renderer_native` across all 4
  independent weight lanes and mixed `alpha == 0` / `alpha > 0` draws, while a
  fresh Knight `skeletal_compare` capture on `V1d` remains `unverified`). The
  ordering table was checked for N=17 with two passes.
- **WebGL2 Chromium (`--target web`, pre-`V1d` `V1` baseline):** **Knight**
  (`Knight Run` at `t=0.300 s`: `7,823` covered pixels, **0 mismatched**).
  Re-capture on shipped `V1d` (and Fox/CesiumMan/humanoid WebGL2 pairs) remains
  `unverified`.
- **Stress gfx capture (`ntcapture 4`, 100 chars, 1 pass, native GL & WebGL2, pre-refactor `draw_list_skinned` baseline):**
  exactly 1 `TEXTURE_UPLOAD` (`2048 × 13` = 416.0 KiB), 1 `TEXTURE_SET`
  (`count=2`, surface + `u_skin_matrices`), 8 `DRAW_INDEXED_INSTANCED` calls
  (`instances=100` each, packed at 6,400 B strides = 51,200 B in one frame
  vertex buffer), zero redundant state churn. After switching `Stress` to
  direct `nt_mesh_renderer_draw_skinned` (2 shared instance blocks = `12,800 B`
  at 100 chars, verified via `--frames` `buffer_bytes`/`frame_peak`), a fresh
  `ntcapture 4` re-capture remains `unverified`.

This covers unlit position deformation and batching; it does not verify
lighting normals, cloth simulation, or the full context-loss/retry sequence.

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
- **Mobile phone status (`unverified`):** per [measuring performance on phones](../../docs/perf-measurement.md),
  PC measurements and static `malioc` analysis do not replace sustained ABBA
  phone runs (FPS/GPU MHz). Phone verification remains `unverified` and is
  required before any future second-shader decision.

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
  `2.06 MiB` to `132 KiB`. Re-measuring the 6-row steady-state `Sample/FK/Pal`,
  `Flush`, `GPU skinned`, and `Frame` timing table above after direct
  instancing + tiling + `V1d` remains `unverified`.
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
bilinear 3-`vec4` row accumulation and is verified statically on Mali-G76 via
`malioc` and functionally via native GL tests; dynamic ABBA re-measurement of
`V1d` remains `unverified`:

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
| **`V1d` (3-`vec4`, shipped)** | **64 (50%)** | **0 B** | **`5.53 / 8.00 / 6.00` (`LS=8.0`, −33%)** | **`8.50 / 8.00 / 12.00` (`T=12.0`)** | `unverified` (not run in `WEBGL_debug_shaders`) |
| `V2` (1-fetch) | 64 (50%) | 0 B | `5.37 / 7.00 / 6.00` (`LS=7.0`, −42%) | `5.37 / 7.00 / 6.00` (`LS=7.0`) | 0 `if`, `textures2D[].Load()` |

**Pre-`V1d` dynamic ABBA medians (`V0`/`V1`/`V1b`/`V2` only, 3 passes, 6.57M skinned vertices/frame; RTX 4080 = `GL_TIME_ELAPSED` GPU segment, Intel UHD WebGL2 = `requestAnimationFrame` wall frame time; dynamic ABBA of shipped `V1d` is `unverified`):**

| Regime (viewport) | RTX 4080 GL `V0` (GPU) | RTX 4080 GL `V1` (GPU) | RTX 4080 GL `V2` (GPU) | Intel UHD WebGL2 `V0` (wall) | Intel UHD WebGL2 `V1` (wall) | Intel UHD WebGL2 `V1b` (wall) | Intel UHD WebGL2 `V2` (wall) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `α == 0` (`16×16`) | 1.450 ms | 1.457 ms (+0.5%) | 1.448 ms (−0.2%) | 21.65 ms | **16.45 ms (−24.0%)** | 16.90 ms (−21.9%) | 13.55 ms (−37.4%) |
| `α == 0` (`full`) | 1.679 ms | 1.679 ms (0.0%) | 1.674 ms (−0.3%) | 22.20 ms | **16.75 ms (−24.5%)** | — | 13.65 ms (−38.5%) |
| `α > 0` (`16×16`) | 1.454 ms | 1.469 ms (+1.1%) | — | 21.80 ms | **22.20 ms (+1.8%)** | 21.95 ms (+0.7%) | — |
| `mixed 50/50` (`16×16`) | 1.456 ms | 1.468 ms (+0.8%) | — | 22.10 ms | **17.55 ms (−20.6%)** | 17.85 ms (−19.2%) | — |

- **Decision:** ship **`V1d`** inside the single `assets/shaders/common/skin.glsl`
  program; do **not** add a second 1-fetch program (`V2`) yet. `V1d` keeps the
  single-program ABI with zero pipeline/material split and is verified statically
  on Arm `malioc` Mali-G76 with `0 B` stack spill (`5.53/8.00/6.00` shortest and
  `8.50/8.00/12.00` longest `A/LS/T` cycles, vs `8 B` spill and `LS=12.0` on
  `V1`) and functionally via native GL tests. Dynamic desktop/WebGL2 ABBA runs
  of `V1d`, ANGLE HLSL lowering, and sustained mobile-phone runs remain
  `unverified`. Re-open a dedicated 1-fetch program only if a sustained
  mobile-phone ABBA run measures **> 10% skinned-pass AND > 0.5 ms absolute**
  loss of `V1d` versus `V2`.

### Extended real-GPU `nt_skeletal_bank_bake` and WASM memory HWM

CPU bake + live `nt_gfx_make_texture` (`width = 0` → 2048, median of 7 after 1
warm-up; replacement-bank peak = 2× live GPU texture + 1× transient staging +
2× `clip_storage`):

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
| `skeletal_none` | ordinary `nt_mesh_renderer` baseline | 15,650 B | 7,940 B | — | all `nt_skeletal*`, `nt_skin_*`, `nt_skinned_*`, `draw*_skinned` |
| `skeletal_cpu` | headless `nt_skeletal` only | 16,730 B | 8,020 B | (no gfx/renderer) | `nt_resource_*`, `nt_gfx_*`, `nt_mesh_renderer_*`, `skeletal_assets/gpu/bank`, `skin_comp` |
| `skeletal_cpu_render` | CPU + assets + GPU + skinned renderer | 23,113 B | 11,521 B | **+7,463 B / +3,581 B** | `nt_skeletal_bank_*` |
| `skeletal_baked_render` | bank + skinned renderer (no CPU mix/GPU) | 22,511 B | 11,228 B | **+6,861 B / +3,288 B** | `nt_skeletal_gpu_*`, `nt_skeletal_assets_*`, `mix`/`override`/`clip_decode` |
| `skeletal_full` | full v1 (CPU + bank + assets + GPU + render) | 25,975 B | 12,975 B | **+10,325 B / +5,035 B** | — |

The table retains activators, `deactivate`, view getters, `restore_gpu`,
`nt_skinned_mesh_renderer_draw_list`, and `nt_mesh_renderer_draw_skinned`
(while `skeletal_none` omits `nt_mesh_renderer_draw_skinned.c.o` at archive
link time, keeping 0 B overhead). Pre-split `skeletal_full.map` code breakdown
on `996206058` (`libnt_skeletal.a` 6,045 B excluding `--gc-sections`-stripped
`nt_skeletal_rig_compat_id` 806 B and `nt_skeletal_mat34_from_mat4` 140 B,
`libnt_skeletal_bank.a` 2,553 B, `libnt_skeletal_assets.a` 1,596 B,
`libnt_skeletal_gpu.a` 1,096 B, `libnt_skin_comp.a` 529 B) is unchanged for
the five skeletal/component libraries; `nt_mesh_renderer` and additive
`nt_skinned_mesh_renderer` now split the renderer across two archives.
