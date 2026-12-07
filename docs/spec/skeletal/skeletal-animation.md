# Skeletal Animation

**Status:** architecture specification v1.0, v1 implementation complete under epic #472 (closed by #488), plus post-v1 root-motion and event consumers (#491, closing R4). Covers the pose ABI, FK, binding math, streaming rig identity, clip sampling over a base pose and sampled rows, `nt_skeletal_advance_time`, prepared time spans, root-motion sampling/deltas and event traversal (`nt_skeletal_motion.c`), NSKL/NSKN/NANM wire formats at version 8 (NANM = FP32 base pose + quantized sampled rows + optional FP32 root curve + optional sorted events decoded once at activation, no bake certificate) including both sets of bounds, their builder encoders, the runtime adapters (`nt_skeletal_assets`), glTF import of rigs/skin bindings/skinned meshes/clips (with optional root extraction and events), GPU palette staging (`nt_skeletal_gpu`) and runtime matrix banks (`nt_skeletal_bank`), direct skinned drawing (`nt_mesh_renderer_draw_skinned`) and its single-program `skin.glsl` ABI, `mix`/`override` composition kernels, the seven-scene `skeletal_showcase`, and the v1 integration/no-hot-heap/multipass/context-restore/no-LTO composition gate (#488). Remaining post-v1 extensions (additive #552, IK #481, retargeting #483, SIMD #492, resident codec #493, eval-rate LOD #494, optional player #569) remain tracked separately. Responsibilities, coordinate spaces, ownership, memory and behavior are normative. Changes to this chapter land together with the code that implements them.

The [skeletal showcase](../../../examples/skeletal_showcase/README.md) composes these modules.

Related: [Principles](../core/principles.md), [API contracts](../core/api-contracts.md), [Render architecture](../render/architecture.md), [Items, sorting, batching](../render/items-sorting-batching.md), [Material](../render/material.md), [Resource](../assets/resource.md), [Builder](../builder/builder.md).

## Requirements

Requirements the system satisfies (from the developer's previous shipped game; the design is new, the needs are not):

- R1 live crossfade: both clips keep advancing during the blend (run→jump, idle→run).
- R2 parametric blend of N cycles (walk↔run by speed).
- R3 partial-body composition through per-joint weights that may exceed 1 (legs 0.25 / arms 3).
- R4 per-clip travel the game applies (root motion): carried by a root bone of the rig and extracted over prepared time spans (#491), not by a separate object signal.
- R5 sockets (bone world transforms) computed by the game from the final model pose ([Coordinate spaces](#coordinate-spaces)).
- R6 adding clips at runtime without rebuilding the character.
- R7 baked GPU playback for crowds, produced by one runtime call, and an explicit switch to CPU playback.
- R8 interrupting a transition with fixed memory and no visible pop.

Rejected, do not re-propose: CPU/baked material pairs or program kinds with kind↔program validation; `skeleton_comp`/`animation_player_comp`/`skin_comp.source_entity`; ten-channel SoA pose as the initial layout; ordered layer stack with `evaluate_layer` and frozen-snapshot transitions as the default; per-joint weights restricted to `[0,1]`; automatic weakest-track eviction; builder-baked page assets; a separate skinned-mesh metadata asset or skin fields inside MESH; mesh lists in NSKN; runtime mesh↔binding index checks (the builder guarantees them); per-bone bound envelopes; duplicated frames at texture-row breaks; an optional "retain CPU matrices" bank knob; a three-tier normal fallback ladder; blending model-space matrices per bone; animation catalogs (resources are found by name hash); `nt_pose_get/set_trs` accessors (the array is the accessor); STEP storage at runtime (a stepped source is evaluated onto the grid; stepped or nearest-frame playback is the player quantizing time); an object/armature curve next to the joints (root motion is a root bone); an `additive_ref_id` header field before additive clips (after v1, #552) consume it; a socket helper (`E·G[j]·S` is two matrix products, [Coordinate spaces](#coordinate-spaces)); a culling helper ([Bounds and culling](#bounds-and-culling)); value checks in activators ([Builder, codec, wire formats](#builder-codec-wire-formats)); a skeleton-root cut in the rig import (the wrapper is joint 0, [Skeleton (`NSKL`)](#skeleton-nskl)); a rest-pose comparison of the clip file's nodes (name and parent are the cross-file rule); clip selection by animation index (by name); a bake or rate certificate in the clip ([Baked playback: runtime banks](#baked-playback-runtime-banks)); a NANM section or offset table; a grid stretched to the source length, `ceil` frames or an assert on fractional frames (the grid step is `1/sample_fps`); an inverse-bind orthogonality gate; a rest normalization option; `nt_glb_scene_t` mirrors of skins, animations or TRS and an `object_node`; bounding the activator's `remap` against a skeleton; a rig-id argument or per-frame rig-id asserts in the kernels (equality is asserted once at binding, [Resources and lifetimes](#resources-and-lifetimes)); a defaults argument on `nt_skeletal_sample` (the base pose is the default, [Sampling](#sampling)); derived fields (`inv_step`, `stride`) in the clip view; FP16 clip rows, per-group format flags or an F32 wire option beside the one quantized NANM format.

## Decision

Own C17 implementation. The system is independent data plus explicit operations on that data. The game calls operations in the order it chooses, selects CPU or baked playback, and owns time, loading, physics, pass order and sorting. Numerical operations work without entities, renderer or resource manager.

Three asset types: **NSKL** Skeleton, **NANM** Clip, **NSKN** SkinBinding; MESH gains `joints`/`weights` streams. Clips are addressed by resource name hash through the existing resource API, from any pack mounted at any time; no catalog. Baked playback is produced **at runtime** (`nt_skeletal_bank` in `engine/skeletal`) from the same three assets by one explicit bake call into a game-owned bank; no baked asset ships in packs.

Both paths end in GPU skinning of the same mesh through **one vertex program**
that branches on `a_skin_alpha == 0.0` (single-frame fetch for CPU and
grid-snapped frames, two-frame fetch + lerp for interpolated baked frames):

- **CPU:** clips → sampled track poses → mix/override (additive after v1) → procedural edits/IK → FK → skinning palette → `skeletal_gpu` staging → GPU (frame1 = frame0, alpha 0).
- **Baked:** bank (matrices per frame, baked once) → clip time → two frame origins + alpha → GPU.

Skinned drawing (`nt_mesh_renderer_draw_skinned` in `nt_mesh_renderer`) draws meshes with joint indices and weights from prepared deformation data. It never discovers the animation source.

## Principles and boundaries

1. **Data apart from behavior.** Skeleton, clip, pose, weights and binding are data. Sample, mix, override, additive, FK, palette build, bake and upload are separate functions. No operation also advances time, loads, allocates or draws.
2. **One authority for the final pose.** The game orders writes to local/model buffers; nothing resamples after IK or physics.
3. **Predictable memory.** Heap only at init, character/bank creation, asset activation and explicit reconfiguration. Sampling, advance, composition, FK, IK, retargeting and frame preparation allocate nothing. Per-frame working memory (sampled track poses, capture scratch) comes from `g_nt_mem_scratch` or a buffer the game sized at init; kernels receive it as pointer + capacity and never allocate. Bank bake is a heavy explicit call at load time, not a frame operation.
4. **Capacity is configured, overflow asserts.** Track capacity, workspace size, bank size, palette staging, texture budgets are set at creation. Exceeding them is `NT_ASSERT`, like component storage: no growth, no eviction policy, no fallback. Recoverable outcomes exist at the resource boundary (readiness, pack parse) and at the existing gfx boundary (texture creation and context restoration may fail per [API contracts](../core/api-contracts.md); the game uses the existing readiness queries and retries restoration explicitly; no new readiness mirror).
5. **Validate at boundaries.** A loader validates its own payload before publishing views; an NSKL/NSKN/NANM activator asserts it, because packs are trusted builder output. An activator checks the structure a view needs to address memory and nothing about the values inside it — the locked rule of [Builder, codec, wire formats](#builder-codec-wire-formats). Cross-resource compatibility (`rig_compat_id`) is asserted at explicit binding; what the builder already guarantees (vertex indices within the palette, normalized weights) is not re-checked at runtime. Numerical functions are `void` with `NT_ASSERT` preconditions — cheap checks (pointers, aliasing, indices, counts, capacity and scalar ranges such as gains, `alpha`, joint weights ≥ 0 and masks in [0,1]) remain independent of `NT_SKELETAL_CHECKS`, including inside joint/palette loops. The flag gates expensive numerical validation (unit quaternions and finite TRS components) and is an explicit CMake option (OFF by default; Debug and release-test presets select ON, production Release presets select OFF). All enabled checks use plain `NT_ASSERT`s in both supported assert modes. Genuine alternative outcomes (degenerate IK chain) return a defined result. A game that must survive mismatched content compares the ids it already holds before binding.
6. **No extension framework.** No graph, layer stack, controller, solver registry, scheduler, palette cache or per-joint callback.
7. **Modularity at link time.** No-animation builds link no animation code. Do not rely on LTO.
8. **Contracts are invariant, layouts are revisable.** Ownership, spaces, compatibility, lifetimes and draw compatibility are invariant. Pose ABI, shader specialization, bank texture dimensions and attribute locations are implementation details owned by one header each and changed by measurement.

## Core data

### Skeleton (`NSKL`)

Immutable resource: joint count, parent indices, local rest pose, stable joint identifiers, `rig_compat_id` (`nt_hash64_t`). **Rig identity schema:** `rig_compat_id = hash64` (existing `nt_hash` streaming `nt_hash64_init/update/finish`, seed 0) over one padding-free little-endian byte sequence. The stable joint id is `uint32_t` = `nt_hash32_str(node name)`, so renaming a bone is a different rig; the schema version is 1 and a new value is a new rig identity. The convention byte is a reserved `uint8_t` fixed at 1: every rig the engine hashes carries the glTF convention (metres, Y-up, right-handed), so it is a schema constant, not a per-rig property. The sequence is `8 + 46·J` bytes:

```
"NRIG"  u8 schema  u8 convention  u16 joint_count                        8 B
per joint, index order:  u32 joint_id  u16 parent  f32 t[3] q[4] s[3]   46 B
```

Floats are exact canonical binary32, canonicalized in this order: quaternion sign first (largest |component| positive, the first maximum in x, y, z, w order winning ties), then `-0 → +0` on every float. The schema hashes exact binary32 bits, so the id identifies bit-identical rest data, not numerically near-equal data: a near-tie between opposite-sign quaternion components can flip the canonical sign between toolchains, and the two rigs are then different rigs. Inverse binds, mesh data, display names and clip codecs are excluded.

Published test vector — joint 0 id `0x11111111`, no parent, t (1, 2, 3), q (0, 0, 0, 1), s (1, 1, 1); joint 1 id `0x22222222`, parent 0, t (0, −0, 0.5), q (0, 0, −0.70710678, −0.70710678), s (1, 1, 1):

```
4E 52 49 47 01 01 02 00
11 11 11 11 FF FF  00 00 80 3F 00 00 00 40 00 00 40 40  00 00 00 00 00 00 00 00 00 00 00 00 00 00 80 3F  00 00 80 3F 00 00 80 3F 00 00 80 3F
22 22 22 22 00 00  00 00 00 00 00 00 00 00 00 00 00 3F  00 00 00 00 00 00 00 00 F3 04 35 3F F3 04 35 3F  00 00 80 3F 00 00 80 3F 00 00 80 3F
rig_compat_id = 0x03E59E1475239034
```

`nt_skeletal_rig_compat_id(skel)` in `engine/skeletal` is the single implementation of this schema (streaming into `nt_hash64_state_t` with zero caller scratch buffer): the glTF rig importer stamps the imported rig with it, and procedural rigs fill their own field with it; the encoders write the field as given. Clips and bindings are exported against the authoritative rig export; near-equal rigs from independent exports are different rigs by design. Joint indices `uint16_t`, `UINT16_MAX` = no parent. Builder orders joints in preorder; each subtree is a contiguous range; multiple roots allowed in the format (procedural rigs), while an imported rig has exactly one (below); helpers are every node on the path from the scene root to a skin joint — identity or not — and all of them are retained. `subtree_end[j]` (`uint16_t`) closes that range — the subtree of `j` is `[j, subtree_end[j])` — and is part of the skeleton: the builder writes it into NSKL and the activator validates preorder and range nesting. With multiple roots `subtree_end[root_k]` is the next root, or `joint_count` for the last one. A joint is not an entity. Skeleton contains no meshes, clips, time, GPU handles, inverse binds or mutable buffers. Rest pose ≠ bind pose. Shared by every character and clip of the rig.

**Skeleton space is glTF scene space.** The joints of an imported rig are every node on the paths from the *scene root* of the joints' hierarchy to each skin joint, identity wrappers included. `skin.skeleton` is a hint and is not used for selection: a rig that drops an identity ancestor silently moves skeleton space. Skin joints reaching two scene roots are a content error — one rig has one root. There is no cut: a wrapper the game would rather carry in `E` is still joint 0, and a clip file may wrap the same rig in other unanimated ancestors ([Builder, codec, wire formats](#builder-codec-wire-formats)).

**A `matrix` node on a rig path is decomposed** in the builder's rig importer — never in `engine/skeletal`, and never during parse, because a sheared matrix in a static-mesh scene must not abort a mesh-only build. Column lengths and the rotation run in double: a negative determinant becomes a negative X scale, and the quaternion comes from the standard trace/largest-diagonal extraction canonicalized to `w ≥ 0` (and `-0` to `+0`) so the stored bits do not depend on which branch ran. The decomposition is accepted only if `nt_skeletal_mat34_from_trs` recomposes every linear element within `64·FLT_EPSILON·|scale[col]|` of its column and the translation exactly; anything else is shear the runtime cannot represent. The matrices the importer rejects (non-finite, non-affine, a degenerate column, no recompose) are listed in the builder chapter (Builder validation). The decomposed bits are the rest bits `rig_compat_id` hashes.

### Clip (`NANM`)

Immutable, independently loadable resource: duration, `rig_compat_id`, version, a **base pose** (the rig's local rest with every still channel written in) and **sampled rows** — the joint components that move, on one uniform grid ([Sampling](#sampling)). Every clip is absolute; the additive reference identity arrives in the header after v1, #552. The builder-computed bounds `r_joints`, `r_root`, `s_max` ([Bounds and culling](#bounds-and-culling)) travel in the NANM header; the glTF clip import measures them, and a hand-built clip supplies its own (0 is a measurement — nothing moves — not a sentinel). There is no bake certificate: the bank bakes the clip's own grid ([Baked playback: runtime banks](#baked-playback-runtime-banks)). Skeleton owns no clips and declares no closed clip list. New clips are added by mounting new packs and resolving them by name (R6).

### Pose ABI

`nt_skeletal_trs_t { float t[3]; float q[4]; float s[3]; }` — 40 bytes, alignment 4, AoS in joint order. Quaternions unit xyzw. This is the documented kernel ABI: a pose view is `nt_skeletal_trs_t *` plus a joint count and `v[j]` is the accessor, for whole-pose kernels and for sparse edits (IK apply, procedural) alike. Changing the layout (SoA, SIMD padding) is an ABI migration through one header and its consumers, decided by a sample→mix→FK measurement (planned, #492), never a runtime dispatch. The migration candidate is AoSoA ×4 for local poses (blocks of four joints, SoA inside the block, as ozz's `SoaTransform`): it matches the 128-bit SIMD width of wasm simd128/SSE/NEON for sample and mix, while the model pose stays `nt_skeletal_mat34_t[]` (FK is per joint, all fields). What `tools/research/skeletal_layout/RESULTS.md` measured is ten-channel SoA, not AoSoA ×4: with the native compiler's per-joint SIMD but no explicit cross-joint SIMD, that layout is slower in sample, mix and summed total; FK timings do not establish a consistent winner. AoSoA ×4 is the unmeasured candidate, which that measurement runs with simd128 on; sparse edits would then go through lane accessors instead of `v[j]`. Disk formats are separate.

The public `nt_skeletal_mat34_from_trs` helper checks finite translation/scale and a unit quaternion under `NT_SKELETAL_CHECKS`; FK uses that check without repeating it. With `NT_SKELETAL_CHECKS=0` the validation is compiled out, including for direct calls to the helper.

cglm rule: kernels that call cglm link `nt_math`, which sets `CGLM_ALL_UNALIGNED` (`engine/math/CMakeLists.txt`), so `vec4`/`versor` are unaligned and `q[4]` may be passed to `glm_quat_*`. `mat4` stays aligned (16, 32 with AVX) regardless; pose and model buffers are never cast to `mat4*`/`mat3*` — FK and palette build use the engine's own 3×4 row kernels or copy through aligned locals. The kernels call no cglm: they are hand-written 3×4 math, and `nt_skeletal` links only `nt_core`, `nt_hash`, `nt_shared` (NANM headers) and libm (`sqrtf` in the clip decoder's smallest-three, the sampler's nlerp and `mix`).

`ModelPose` is a separate array of `nt_skeletal_mat34_t` — float32 affine 3×4 (three vec4 matrix rows `[m_r0 m_r1 m_r2 m_r3]`, 48 bytes) — in skeleton space; it preserves shear from hierarchical TRS. `SkinPalette` uses the same element type. Neither is local TRS.

`PoseInstance` = borrowed Skeleton view + caller-owned local and model buffers. The Skeleton view is `nt_skeletal_skeleton_t` and the SkinBinding view of [SkinBinding (`NSKN`)](#skinbinding-nskn) is `nt_skin_binding_t`, both in `nt_skeletal.h`. Independently mutable instances need separate buffers; shared instances are read-only for all sharers. Views are pointer+count; no resource lookup, generation pool or content hash in hot arguments.

### SkinBinding (`NSKN`)

Immutable resource describing how a mesh's vertices attach to the skeleton: `rig_compat_id`, palette→skeleton joint remap and inverse bind matrices (mesh space → joint space in the bind pose, where mesh space is the primitive's vertex space; the skinned mesh node's transform is ignored, which is the glTF rule rather than a builder choice). The two builder numbers `reach` (max over bound vertices of `|inverse_bind[p]·v|` — a joint-space distance, the farthest a vertex sits from its joint; it becomes a skeleton-space radius only through the stretch bound of [Bounds and culling](#bounds-and-culling)) and `any_pose_radius` are present in NSKN and in the view. Both are measured over the *source* float32 positions and influences, before any layout narrowing, and stored as float rounded towards +∞ so the stored value contains the double measurement. A lossy layout then moves a stored vertex past them: a FLOAT16 `POSITION` by at most `2^-11` of its mesh-space coordinate, a FLOAT16 weight lane by `2^-11` of the lane, a UINT8 weight lane by at most `1/255` absolute (the four bytes still sum to exactly 255). No builder gate covers that; a consumer pads the radii accordingly. Vertex `joints` address the palette, not the skeleton. Every mesh exported from the same glTF skin shares one binding; a binding is the sharing key for baked banks ([Baked playback: runtime banks](#baked-playback-runtime-banks)). Contains no mesh list, no per-mesh summaries and no geometry; the MESH asset is unchanged apart from its two streams, and the builder — which writes MESH and NSKN from one skin — guarantees that vertex indices lie inside the palette and weights are normalized.

### Joint factors

Per-joint factors are a plain `const float *` of `joint_count` entries, or NULL for 1 everywhere. The length is the pose's `joint_count` by contract, so no view type carries a second count. `mix` reads them as **weights** — per-joint ratios ≥ 0 without upper bound (R3: 3 = three times the influence of a gain-1 input); `override` (and the post-v1 `additive`, #552) as a **mask** — per-joint fractions in [0,1]. The parameter name and the kernel's documented range are the contract. Both ranges are plain comparisons asserted independently of `NT_SKELETAL_CHECKS` (they also reject NaN), as are finite gains ≥ 0; finite weights are a numerical check under the flag.

`DeformationBinding` ([GPU preparation](#gpu-preparation)): prepared GPU matrix source for one frame.

## Coordinate spaces

Column vectors. `L = T·R·S`; `G[j] = G[parent[j]]·L[j]`, roots `G = L`. Palette entry `p`: `j = remap[p]`, `B[p] = G[j]·inverse_bind[p]`, `vertex_world = E·Σ w[p]·B[p]·vertex_mesh`. `E` maps skeleton space to world. Entity/model transforms are neither baked into B nor applied twice. glTF import takes skeleton space to be scene space — the joints are every node from the scene root of the joints' hierarchy down to each skin joint ([Skeleton (`NSKL`)](#skeleton-nskl)); absent inverse binds mean identity, not inverse(rest). cglm mat4 → three vec4 rows is the explicit conversion `nt_skeletal_mat34_from_mat4`; its input and output must not overlap (a documented precondition, not asserted). Sockets (R5) are products the game writes after final FK with `nt_skeletal_mat34_from_trs` and `nt_skeletal_mat34_mul`, no helper in between:

- bone → skeleton space: `G[j]·S`, with `S = mat34_from_trs(socket_local)`;
- bone → world: `E·(G[j]·S)`, with `E = mat34_from_mat4(world)`;
- a point: `p_world = E·G[j]·S·p_socket`, a column vector with an implicit 1.

The results are exact affine 3×4 (shear and nonuniform scale survive) and nothing decomposes them back to TRS; the two-handed composition of [FK, procedural edits, IK, sockets, physics](#fk-procedural-edits-ik-sockets-physics) is the same products in game code.

**E for multi-mesh characters.** `transform_comp` currently computes standalone `T·R·S` without parent inheritance (`nt_transform_comp.c`), diverging from [Transform](../data/transform.md). v1 rule: the game writes the same world TRS to every mesh entity of a character before list construction; mesh entities are roots. General transform inheritance is a separate engine issue, not an animation prerequisite.

Skeleton math handles nonuniform scale; operations needing rigid/uniform transforms state that precondition. Imported shear is rejected (the matrix rule of [Skeleton (`NSKL`)](#skeleton-nskl)); no normalization option exists.

## Components and ownership

No dedicated skeletal ECS component exists in v1. Rig↔mesh association, pose memory, playback clocks, banks, clip and binding views, and prepared `nt_deformation_binding_t` values live in **game-owned character records** (a shared character definition: MESH + NSKN pairs, NSKL, clips, optional bank; per character: PoseInstance or bank lookup, playback times, world TRS, deformation bindings). Games that use ECS keep world transforms in `transform_comp` (and entities in `nt_entity`) and pack `nt_skinned_mesh_instance_t` directly into frame storage for `nt_mesh_renderer_draw_skinned` — avoiding per-submesh ECS entities, duplicated bindings, and a separate ECS adapter renderer. No `skin_comp`, `skeleton_comp`, `animation_player_comp` or `source_entity`: mirroring state the game already holds is ceremony.

Lifetimes: PoseInstance, playback clocks and banks live at stable game-owned addresses. Borrowed-view refreshes and resource unmounts happen outside render-pass recording; from instance packing through `nt_gfx_end_frame`, meshes, materials, deformation textures and referenced resources stay alive and unchanged. Changing mesh or binding invalidates the prepared binding.

## Tracks: caller-owned playback state

Playback state is game-owned data (plain `double` times, durations, speeds, and flags in whatever layout the game chooses). There is no Player object or track struct in the engine.

```c
double nt_skeletal_advance_time(double time, double duration, double delta, bool looping);
```

- `nt_skeletal_advance_time(time, duration, delta, looping)` is a pure clock step: `duration == 0` returns `0.0`; otherwise `t = time + delta`, then `looping == true` normalizes to `[0, duration)` by `t − floor(t/duration)·duration` (one step for reverse `delta < 0` and for multiple cycles at once, with a rounding residue on either boundary restarting the cycle at `0.0`) and `looping == false` clamps to `[0, duration]`. `delta == 0.0` pauses with no special case. Finite `time`, `duration ≥ 0`, finite `delta`, and for looping a cycle count `t/duration` within ±9.2·10¹⁸ are asserted; nothing else is written and nothing is called.
- **Occupancy ≠ gain.** A gain-0 slot keeps advancing if the game calls `nt_skeletal_advance_time` on it (blend spaces need synchronized cycles); assign/release/crossfade are game-side field writes; the engine has no assign function and no eviction policy. Note that advancing by one grid interval (`duration/(sample_count − 1)`) can land one ulp short of the wrap point, so a frame step is a `time` write in frame arithmetic, not an `advance_time` call; the skeletal showcase's Skinned Meshes scene drives one caller-owned clock this way (see its README). Time spans and signed cycle crossings for root-motion/event consumers are provided by `nt_skeletal_advance_span` ([Root motion and events](#root-motion-and-events)). Baked characters use the same `nt_skeletal_advance_time` / `nt_skeletal_advance_span` with a bank lookup instead of kernels.

## Time, sampling and composition

### Time

`dt ≥ 0`, speed may be negative. Looping time normalizes to `[0,duration)` by floor/modulo including reverse; non-looping clamps to `[0,duration]`; duration 0 = static pose. No ever-growing clock. Seek emits nothing. Sampling calls no callbacks.

### Sampling

**Runtime clip layout.** `nt_skeletal_clip_t` is an immutable borrowed FP32 view. On the wire the sampled rows are quantized ([Builder, codec, wire formats](#builder-codec-wire-formats)). `nt_skeletal_clip_decode(payload, storage, storage_size, out)` decodes once into caller-owned, headerless storage: base, FP32 blocks, optional `root_samples`, optional `events`, then u16 tables. It allocates nothing and retains no source pointer. Storage must be 4-aligned and disjoint from the payload; the payload needs no alignment, because every wire read is a `memcpy`. Payload structure must already be validated: the decoder asserts only its own arguments — non-NULL pointers, storage alignment and capacity ≥ `nt_anm_decoded_size(header)` — and revalidates neither table indices nor numeric values. Base and tables keep their bits. A decoded quaternion is unit within float rounding and may change hemisphere from one grid sample to the next (smallest-three makes its largest component positive); the sampler, `mix`, `override` and root-motion sampling take the shortest path and FK and banks are sign-invariant. Two adjacent samples close to 180° apart can round onto the other arc, so the midpoint turns the long way; the importer's report measures that between grid samples, and the fix is a higher `sample_fps`, not runtime work. The decoder masks the Q index to its low 2 bits, the only bits the format defines, so no value becomes an out-of-range write. The owner keeps storage unchanged and alive while the view is used. Builder measurements use this same decoder.

- **Base pose** `base[J]` (`nt_skeletal_trs_t`): the rig's local rest with every *still* channel written in — a channel whose every grid sample equals the first or, for a rotation, its negation (`q` and `−q` are one rotation, and a mix of both is still; the ozz/ACL rule — a cubic bulge between grid samples shows in the importer's report, never silently) — while every channel the source does not animate keeps the rest. Folding happens before quantization; base stays FP32. A sample starts as a copy of it, so the clip needs no defaults argument and a joint the clip never mentions poses exactly like the rig.
- **Sampled** rows share one uniform grid of `sample_count` samples on `[0, duration]` (`inv_step = (sample_count−1)/duration`, computed per call, so the view carries no derived field) and live in `sample_count` frame blocks of `stride = 3n_t + 4n_q + 3n_s` floats, block `i` at `blocks + i·stride`, laid out as `t` rows `[n_t][3]`, then `q` rows `[n_q][4]`, then `s` rows `[n_s][3]`. Row `k` overwrites the component of joint `t_joint[k]`/`q_joint[k]`/`s_joint[k]`. One sample therefore reads two adjacent blocks and nothing else instead of striding once per channel. `blocks` is NULL when the clip has no row; a clip with neither sampled rows nor a root curve ships `sample_count == 1` and may still carry a duration.
- Identity travels with the view: `rig_compat_id`, `joint_count`. A joint component has at most one row (a builder invariant by construction; activation does not check it).

**Contract.** `nt_skeletal_sample(clip, time, out)` writes `joint_count` local transforms: `out` is a copy of `base` with every row interpolated on top. `time` is a `double` in `[0, duration]`, asserted. For rows `f = time·inv_step` in double, `i = floor(f)` clamped so `i+1 ≤ sample_count−1`, `u = (float)(f − i)`; `u == 0` copies block `i` and `u == 1` copies block `i+1`, both bit for bit, so a grid time (within `2⁻²⁰` of an interval end) reproduces its decoded runtime sample bit for bit on that target. `u` within `2⁻²⁰` of 0 or 1 is snapped to it: `time·inv_step` lands a ulp off its integer for most grid times of a non-binary duration, and the snap keeps those exact copies instead of lerps (`2⁻²⁰` of one grid interval is far below any authored key spacing); the clamp at `time == duration` yields `u == 1` the same way. Otherwise T/S lerp as `a·(1−u) + b·u` and Q takes the shortest-path normalized lerp (`d = dot(a,b)`, `b' = −b` when the sign bit of `d` is set, else `b`, `q = normalize(a·(1−u) + b'·u)`; the sign bit keeps it branch-free, and `d = −0` is a 180° tie either way). Random seek and reverse need no cursor because the index is computed, not stepped. The clip carries no sampler mode: stepped or nearest-frame playback is a player policy, the game quantizes `time` before the call. The glTF importer evaluates every channel — LINEAR, CUBICSPLINE and STEP alike — onto the grid at a developer-chosen rate and reports the runtime-vs-source error ([Builder, codec, wire formats](#builder-codec-wire-formats)); the runtime never sees a cubic or a key. Direct-access codec. `out` is a caller-owned buffer of `joint_count` entries and must not overlap `base`.

### Composition kernels

Stateless kernels over local poses (`nt_skeletal.h`); the game chains them in any order. `mix` and `override` are implemented; `additive` comes after v1. Preconditions per [Principles and boundaries](#principles-and-boundaries), item 5.

**`nt_skeletal_mix(inputs, input_count, defaults, joint_count, out)`** — normalized N-way mixing. Input `t` (`nt_skeletal_mix_input_t`) has a pose view, optional joint weights `bw_t` (≥ 0) and a gain `g_t` that is 0 or in `[2⁻⁶⁰, 2⁶⁰]`. `out` overlaps neither `defaults` nor any input pose; unlike `override`, mix has no in-place form, as in ozz and Unreal: its callers blend track samples that live in their own scratch, and the separate output keeps `out` `restrict`.

Per joint: `w_t = g_t·bw_t[j]`; `W = Σ w_t`; if `W == 0` copy `defaults[j]`; else T/S = `Σ (w_t/W)·x_t`. Quaternion: a running sum `A`, starting at zero, over the inputs in supplied order — for each `q` with `w > 0`, flip its sign so `dot(A,q) ≥ 0`, and if `dot == 0` exactly (always true for the first contributor) use `canonicalize(q)`; `A += w·q`; `Q = normalize(A)` once (`|A + w·q|² ≥ |A|²`, so A never cancels). `canonicalize` makes `w` positive and, for `w == 0` exactly, the largest-magnitude component positive with the tie order x, y, z, w (the rig-identity rule).

Why: any fixed `canonicalize` makes `q` and `−q` equivalent on every input, the first included; the output's sign is invisible to FK, shortest-path nlerp and a further mix, and the `w` rule costs a compare instead of a search. Never align to rest (`+170°/−170°` would average to 0°, not 180°) or to a dominant input (it changes with gains). An input with `w_t == 0` at a joint reads nothing from its pose there, so a gain-0 track keeps its clock unsampled.

**No epsilon threshold**: a sole contributor at gain 0.0001 contributes fully; to fade toward rest, add rest as an input or use `override`. A fade ends by setting the gain to 0 — the asserted range rejects one decaying toward a subnormal, where `w·x` quantizes and `1/W` overflows. Non-zero `w_t` are normal floats and T/S sums stay in float range; a sum whose `|A|²` leaves float range is rescaled by `1/W` before normalizing. Cost `O(J·T)`, one normalization and one `1/W` per joint. **Supplied input order is part of the semantics** (the average is order-sensitive for widely separated rotations and not associative): no implementation (SIMD, planned, #492) may reassociate or tree-reduce across inputs; parallelism is across joints or characters only.

This one kernel covers R1 (two full-body inputs with gains `1−a`, `a`, both advancing), R2 (N cycles with gains from a gameplay parameter; phase set by the game as `time_t = phase·duration_t`), and R3 (run at gain 1, attack at gain 1 with joint weights legs 0.25 / arms 3 → per-joint coefficients 0.2/0.75). A partial input with weights `bw` has coefficient `bw/(1+bw)`, constant through any crossfade whose full-body inputs sum to gain 1.

**`nt_skeletal_override(base, top, mask, alpha, joint_count, out)`** — `a = alpha·mask[j]`, both in [0,1]; T/S lerp, Q shortest-path nlerp; `a == 0` copies `base` and `a == 1` copies `top` bit for bit, so a joint outside the mask keeps `base` exactly. Provides independent strength: "80 % upper-body aim regardless of locomotion's internal gains" — not expressible through `mix` (needs per-joint compensation, and `normalize((1−a)·normalize(A) + a·q) ≠ normalize(A + w·q)`). Permits `out == base`; every other overlap is a precondition violation.

**`nt_skeletal_additive(base, delta, mask, alpha, out)`** (after v1, #552) — prepared deltas against an explicit reference: `T += a·ΔT`, `Q = normalize(Q·nlerp(identity, ΔQ, a))`, `S *= lerp(1, ΔS, a)`; missing prepared channels are neutral; `−identity` deltas take shortest-path nlerp. The builder reconstructs source channels and computes deltas against an explicit reference; the reference pose identity in the NANM header, the delta preparation and its consumers belong to that post-v1 work.

### Transitions and interruption

A recipe over the [Composition kernels](#composition-kernels). A normal transition is a **live crossfade** (R1): both clips advance, the game ramps gains over its chosen duration and releases the outgoing track at 0. Continuity follows from continuous gains.

**Interruption** (R8: new target while a crossfade is in progress, fixed capacity): reference recipe, entirely game code with kernels. In the update that detects the interruption: evaluate the current signal (before its external gain/mask, before later composition and IK) into capture scratch; copy into **one preallocated snapshot per interruptible signal** (`40·J` bytes; scratch and snapshot never alias); release the replaced live sources; display `override(snapshot, target, NULL, 0, J, signal)` in that same update, then ramp `a`. Another interruption overwrites the same snapshot. Promise: C0 pose continuity at the handoff within float tolerance; from the next update the snapshot is frozen (C1 break accepted); not across seeks, mask jumps or hemisphere ambiguities. Zero-duration replacement is immediate. A game that allocates no snapshot explicitly accepts a pop. The snapshot is an ordinary game buffer: the engine adds no transition object, history chain or eviction.

`examples/skeletal_showcase`, scene `Mixing & Crossfades`, is the reference implementation of this game-owned recipe. It also shows live crossfades, phase-synchronized blend spaces, per-joint weighted mixing and masked override without adding a player or graph to the engine.

### Root motion and events

The clock **`nt_skeletal_advance_span(time, duration, delta, looping)`** lives in `engine/skeletal/nt_skeletal.c` (`nt_skeletal_advance_time` is its 1-line `.cur` wrapper), producing a caller-prepared **`nt_skeletal_time_span_t`** (`prev`, `cur`, `duration`, `cycles`, `looping`). For `duration == 0`, it returns an empty zero span; otherwise `time ∈ [0, duration]`, finite `delta`, and `|cycles| < 2⁵¹` (exact double integer range) are asserted. For looping playback, `time == duration` normalizes `prev` to `0.0` before stepping, computing exact `cur` via IEEE-754 `fmod` and exact `cycles = floor((prev + delta) / duration)`; a sub-ulp negative step from `0.0` whose remainder rounds to `duration` normalizes to a stationary empty span (`cur = 0.0`, `cycles = 0`). Non-looping clamps `cur` to `[0, duration]` with `cycles = 0`. A seek writes the game's clock directly without building a span, so seek emits zero delta and zero events.

Root-motion consumers, event traversal, and CPU motion banks live in `engine/skeletal/nt_skeletal_motion.c` (separate TU in `libnt_skeletal.a`, zero heap allocation, no callbacks, no cross-references with `nt_skeletal.c` or `nt_skeletal_bank.c`).

**Root motion (`nt_skeletal_rigid_t`, `nt_skeletal_root_motion_t`).** The builder extracts selected channels (`NT_SKELETAL_ROOT_TX/TY/TZ/YAW/ROT`, `YAW` and `ROT` mutually exclusive) from joint 0 of a single-root rig into a uniform FP32 rigid curve `R[0..N-1]` (`R(t) ∈ SE(3)`, `R(0) = I` bit-exact) anchored at `P_0 = Translate(root_origin_t)`:

- Each source root transform is factored as `L_0(t) = P_0 · R(t) · L'_0(t)` where `R(t)` holds the extracted channels relative to `t = 0` (`t_rel = t(t) − t(0)` masked to extracted axes; `q_rel = q(t)·q(0)⁻¹` for `ROT`, or its Y-axis twist component for `YAW` via swing-twist decomposition, rejecting near-singular `y² + w² < 1e-4`), and `L'_0(t) = R(t)⁻¹ · P_0⁻¹ · L_0(t)` stays in the clip pose with `root_origin_t = (extracted_mask ? t(0) : 0)` re-anchored at the origin (`P_0` is returned in `nt_builder_clip_report_t.root_origin_t` and is not stored on the NANM wire).
- **Uniform entity scale precondition:** applying rigid root-motion deltas to an entity transform `E` assumes uniform entity scale `s` (or unit scale): `E' = E · Δ` scales translation by `s` uniformly. Non-uniform entity scale shears rotated local translations and is outside the rigid SE(3) contract.
- **`nt_skeletal_root_motion_sample(rm, time)`** evaluates `R(time)` over `[0, duration]` using the same uniform grid and `2⁻²⁰` snap as `nt_skeletal_sample` (shortest-path nlerp on `q`, linear lerp on `t`).
- **`nt_skeletal_root_motion_delta(rm, span)`** computes the local-frame step `Δ = R(prev)⁻¹ · C^k · R(cur)` where `C = R(duration)` and `k = span->cycles` (exact identity when `rm == NULL`, `rm->samples == NULL`, or zero motion `prev == cur && k == 0`). `C^k` is evaluated by binary exponentiation on the unsigned magnitude `|k|` (handling `k < 0` via `inv(C)^|k|`, safe for any `int64_t`), so curved looping cycles accumulate exact circular/helical arcs independent of frame rate.
- **Blending root motion across tracks:** games blend per-track deltas (`Δ_A`, `Δ_B`) by track gain — never difference a blended absolute curve `R_blend(t) = (1 − α(t))R_A(t) + α(t)R_B(t)`. Differentiating `R_blend` gives `(1 − α)Ṙ_A + αṘ_B + α̇(R_B − R_A)`: the spurious `α̇(R_B − R_A)` term injects phantom sliding/spinning proportional to the mismatch between the two clips' accumulated origins rather than their instantaneous velocities.

**Events (`nt_skeletal_event_t`, `nt_skeletal_event_hit_t`, `nt_skeletal_event_iter_t`).** Clips may carry up to `UINT16_MAX` author events `{float time; uint32_t id;}` sorted stably by `(time, author_index)` in `[0, duration]` (`id = nt_hash32_str(name)`). **`nt_skeletal_events_begin(events, count, span)`** and **`nt_skeletal_events_next(&it, &out)`** yield every hit in chronological order with zero allocations, `O(log E)` begin and `O(1)` per hit, using `double` arithmetic over the unwrapped timeline `u = cycle·duration + time`:

- **Forward** (`u1 > u0`): half-open `(u0, u1]` in ascending `(cycle, index)` order.
- **Reverse** (`u1 < u0`): half-open `[u1, u0)` in descending `(cycle, index)` order.
- **Zero advance** (`u1 == u0`), `duration == 0`, or `count == 0`: emits nothing.
- **Seam contract:** on the unwrapped timeline, an event at `time == 0.0` sits at `cycle·duration` and an event at `time == duration` sits at `(cycle + 1)·duration` (reported with `hit.cycle = cycle`). Each authored event fires **once per cycle** on wrap with no duplication across adjacent frames or turnaround, and no event is silently dropped while looping; if an author places two distinct events at `0.0` and `duration`, both sit at the wrap instant `k·duration` and each fires once per wrap (`duration` of the closing cycle then `0.0` of the opening cycle forward; reversed backward). On non-looping spans, only cycle 0 is traversed (`time == duration` fires once when clamping into `duration`, `time == 0.0` fires when reversing into `0.0`).
- `nt_skeletal_event_hit_t` reports `{uint32_t id; uint32_t index; int64_t cycle; double unwrapped_time;}` so multi-wrap spans (`|k| > 1`) distinguish both which cycle and which sorted event entry each hit belongs to.

**CPU motion banks (`nt_skeletal_motion_clip_t`, `nt_skeletal_motion_bank_t`).** Games that bake GPU skinning banks (`nt_skeletal_bank_t`) and unload CPU clips — including multi-skin characters (`body` + `clothes`) that share one clip set across multiple GPU banks — copy all clips' `root_motion` curves and `events` once into caller-owned storage via `nt_skeletal_motion_bank_size(clips, clip_count)` and `nt_skeletal_motion_bank_build(clips, clip_count, storage, storage_size, &out)`. Storage must be aligned to `_Alignof(nt_skeletal_motion_clip_t)` and disjoint from every source curve/event array; `out.clips[i]` exposes `.root_motion`, `.events`, and `.event_count` directly, with zero heap allocation inside `libnt_skeletal.a`, zero GPU dependency, and complete immunity to GPU context loss.

`examples/skeletal_showcase`, scene `Root Motion`, exercises extracted vs retained Dodge (XZ), Aim (YAW), procedural curved-walk Humanoid (`XZ | YAW` with `C^k` arcs, preserved Y-bob, and seam/footstep events), reverse/multi-wrap/seek, and CPU vs baked (`nt_skeletal_motion_bank_t` + dual GPU banks) parity.

## FK, procedural edits, IK, sockets, physics

Composition ends at a local pose. The game applies local edits and runs FK (whole rig or the edited subtree; same contract). A local write makes the model pose stale until FK; no dirty graph. Sockets per [Coordinate spaces](#coordinate-spaces); no bone entities.

`nt_skeletal_fk(skel, local, model, first, count)` requires `count ≥ 1` and `first + count ≤ joint_count` and evaluates `[first, first + count)` — one contract for the whole rig and for a subtree, which the game enters as `first = j`, `count = subtree_end[j] − j`. A range starting at a root may span several roots; a range starting inside a subtree must stay inside it, asserted as `parent[first] == NT_SKELETAL_NO_PARENT || first + count ≤ subtree_end[first]`, so every in-range parent is either in the range or is `parent[first]`. `local` and `model` are caller-owned and must not overlap, asserted per call and `restrict`-qualified, as are the buffers of `nt_skin_palette_build`. `nt_skeletal_mat34_mul` also requires non-aliasing output and uses `restrict`; its alias assertion, FK parent-order checks and palette remap bounds remain active when `NT_SKELETAL_CHECKS=0`. Precondition, documented and not guarded because it is unverifiable: when `parent[first]` exists, `model[parent[first]]` is already current.

IK (extension after v1, #481): aim and analytic two-bone are functions over gathered transforms, target point, pole direction, local bend axis and parameters; they return rotation deltas **expressed in the joint's local frame** (applied by postmultiplying the local rotation) plus solved/clamped/degenerate status and target error before external weighting; the game applies deltas with a mask and re-runs FK. Replacing a solver = calling another C function. Two hands: main hand → weapon socket → off-hand target → off-hand IK → FK, no dependency cycle.

Ragdoll (extension after v1, #482): physics stays external; adapter maps body world transforms to a consistent target hierarchy and target local pose (`G_bone = inverse(E)·W_body·C_body_from_bone`), then the game blends with `override` and runs FK. Shear that TRS cannot hold is normalized under an explicit profile or rejected.

## Retargeting

Extension after v1, #483. Builder path preferred: source clip + skeletons + RetargetMap → ordinary target clip. Runtime transfer is an independent kernel over pose views: source sample → source FK → retarget → target locals; unmapped joints take supplied target defaults; additive transfer reconstructs absolute poses against both references. Names help prepare maps, never hot lookup.

## Baked playback: runtime banks

A **bank** (`nt_skeletal_gpu.h` in `nt_skeletal_gpu`, `nt_skeletal_bank_t`) is a game-owned object holding the skinning matrices `B = G·inverse_bind` of a set of **absolute** clips for one SkinBinding, one frame per grid sample of each clip, encoded as RGBA32F or RGBA16F texels. The bank owns one GPU texture and its compact 24-byte-per-clip metadata table (`bank->clips`, `nt_skeletal_bank_clip_t`: `{duration, inv_step, sample_count, first_frame}`, allocated once on `bake` after validating all preconditions and freed on re-bake or `shutdown`; `inv_step` removes the floating-point division when mapping time to frame index while row/column addressing still uses integer div/mod). Root-motion curves and events are gameplay data independent of GPU skin bindings and live in caller-owned `nt_skeletal_motion_bank_t` ([Root motion and events](#root-motion-and-events)) rather than inside `nt_skeletal_bank_t`. The bank retains **neither CPU texels nor borrowed asset pointers**: `desc` and all skeleton/binding/clip views are borrowed only for the duration of `nt_skeletal_bank_bake`. After baking, a baked-only crowd may unload or evict its CPU clip packs (at the cost of remounting/reloading them asynchronously if a later context loss requires a rebake); keeping them resident allows synchronous rebake on restore. On context loss or clip-list replacement (R6), the game passes current views to `nt_skeletal_bank_bake` again. The developer's contract (R7):

```c
nt_skeletal_bank_t bank = {0};
nt_skeletal_bank_desc_t desc = nt_skeletal_bank_desc_defaults();
desc.skeleton = skel; desc.binding = binding; desc.clips = clips; desc.clip_count = count;
nt_skeletal_bank_bake(&bank, &desc);                          /* validate + sample -> FK -> palette -> upload one texture */
nt_deformation_binding_t b = nt_skeletal_bank_lookup(&bank, clip_index, time); /* time in [0, duration] s -> binding — pure */
nt_skeletal_bank_shutdown(&bank);                             /* destroy texture, free clips, zero bank */
```

**Deliberate divergence** from [Principles, Design Philosophy](../core/principles.md#design-philosophy) (Runtime simplicity: the builder does heavy work, the runtime loads): the bake is a one-time explicit load-time operation on prebuilt data, chosen because the developer's rigs are small and load-time CPU bake measures under 1 ms for typical characters (~3–7 ms for 100 joints × 1,200 frames in native Release); serialized banks in packs remain a deferred fallback.

**`bake`** accepts a zero-initialized or previously baked `bank` and replaces it in place. `nt_skeletal_bank_desc_defaults()` supplies `{.format = NT_TEXTURE_FORMAT_RGBA16F, .fp16_tolerance = 0.005F}`. `bake` validates all preconditions before allocating `clips[]` or mutating `bank`: `g_nt_gfx.initialized`, `format` is `RGBA32F` or `RGBA16F` (with finite `fp16_tolerance >= 0.0F` for `RGBA16F`, where `0.0F` disables the per-axis translation error check and values `> 0.0F` are checked under `#if NT_SKELETAL_CHECKS`; ignored for `RGBA32F`), equal `rig_compat_id` across skeleton, binding and every clip, equal `joint_count` across skeleton and every clip, finite `(sample_count − 1) / duration` with `duration > 0` for clips that have sampled channels (constant clips with no sampled rows collapse to one stored frame even if `sample_count ≥ 2` and `duration == 0`, matching `nt_skeletal_sample`; clip `base`, sampled `blocks`/`*_joint`, `root_motion` and `events` pointers/counts are validated upfront in Pass 1 before mutating `bank`), `3P ≤ width` (`width = 0` takes `min(2048, gpu_caps.max_texture_size)`, falling back to 2048 when `max_texture_size == 0` on a lost probe), `fpr = floor(width / 3P)`, `height = ceil(frames_total / fpr)` addressable in `uint16`, and `width, height ≤ max_texture_size` when `!g_nt_gfx.context_lost`. It allocates the new `clips[]` array, frees any previous `bank->clips`, and destroys any previous `bank->texture` (including a context-loss husk; call before the first `nt_gfx_begin_pass` or after `nt_gfx_end_frame`, per the gfx frame rule). If `g_nt_gfx.context_lost` is already latched, it skips staging and upload, still fills `bank->clips` and layout fields, and sets `bank->texture` invalid so per-frame `nt_skeletal_bank_lookup` keeps working safely while lost (matching `skeletal_gpu`). Otherwise it runs the ordinary kernels frame by frame from the populated `bank->clips` ranges (`sample → fk → nt_skin_palette_build`; clips without sampled rows store one frame at time 0, sampled clips bake the clip's own grid `i·duration/(sample_count−1)`) into one zeroed transient staging workspace (`RGBA32F` writes palettes directly into staging with no scratch palette buffer or copy; `RGBA16F` converts through `nt_half.h` round-to-nearest-even — unconditionally asserting finite `|x| ≤ 65504` on all 12 matrix entries, and under `#if NT_SKELETAL_CHECKS` when `desc.fp16_tolerance > 0.0F` asserting per-axis translation error `|nt_f16_to_f32(h) − v| ≤ desc.fp16_tolerance` in scene units), uploads one `NEAREST`, `CLAMP_TO_EDGE`, single-level texture via `nt_gfx_make_texture`, and frees staging before return. **Context loss:** check `nt_gfx_texture_ready(bank.texture)` rather than `bank.texture.id == 0` (a loss after a live bake leaves a non-zero husk until rebake or shutdown; a loss before or during `make_texture` leaves `bank->texture` zeroed while keeping `bank->clips` and layout valid); after context restore the caller passes current views to `nt_skeletal_bank_bake(&bank, &desc)` again before the next draw. `nt_skeletal_bank_shutdown` destroys a valid `bank->texture`, frees `bank->clips`, and zeroes the struct; it must also run before `nt_gfx_shutdown` and before the first `nt_gfx_begin_pass` or after `nt_gfx_end_frame`. Adding clips (R6) is the same call (or baking into a fresh `nt_skeletal_bank_t`, verifying `nt_gfx_texture_ready`, swapping, and shutting down the old bank); no append API, no implicit growth.

**Texel layout** (shared with the dynamic palette texture, [GPU preparation](#gpu-preparation)): a **frame** is `3·P` contiguous texels in one texture row starting at its origin `(x, y)`; palette entry `p` occupies texels `(x + 3p + r, y)`, `r = 0..2`, texel `r` = matrix row `r` of the 3×4 affine `[m_r0 m_r1 m_r2 m_r3]`. Frames are packed row-major; no frame spans a texture row; unused row tails are zeroed; the two frames of an interpolated pair may lie in different texture rows (the binding carries two independent origins), so nothing is duplicated at row breaks. `nt_skeletal_bank_lookup(&bank, clip_index, time)` takes `time` in `[0, clip.duration]` seconds (matching `nt_skeletal_sample` and `nt_skeletal_advance_time`, with no division or `duration == 0` guard at the call site) and returns `nt_deformation_binding_t` directly with `bank->texture` populated (valid until the next `nt_skeletal_bank_bake`, `nt_skeletal_bank_shutdown`, or graphics context loss). A lookup into a `sample_count == 1` clip returns its one frame as both origins with `alpha = 0`. Otherwise it maps `time` through the shared `nt_skeletal_grid_index` (`sample_count − 1` uniform grid intervals and `2⁻²⁰` snap, identical to `nt_skeletal_sample`): grid times (including `time == 0` and non-looping clamped `time == duration`) snap to a single frame with `x1 == x0, y1 == y0, alpha = 0`, and looping clocks wrapped by `nt_skeletal_advance_time` stay phase-identical to CPU playback with no duplicate seam frame on closed cycles and no `looping` flag on `lookup`.

**No bake certificate.** Interpolating two baked matrices is not sampling the clip: between frames the shader lerps matrices, whose dominant term is the rotation-lerp scale shrink `cos(Δθ/2)`. No engine this design was checked against measures it (GPU Gems 3, ch. 2 "Animated Crowd Rendering", takes the nearest frame; bone-texture crowd shaders that lerp accept the shrink), so neither does this one: the bank bakes the clip's grid, the developer chose that grid's rate against the importer's CPU error report, and a nearest-frame lookup is a lookup-side option if the shrink is ever visible. Extracting travelling root translation via [Root motion and events](#root-motion-and-events) keeps baked poses near the origin so the default `0.005F` FP16 tolerance holds cleanly even on long-travel clips.

**Memory arithmetic for `desc`:** a 100-joint frame is 300 texels = 2,400 B FP16 / 4,800 B FP32; at width 2048 six frames fit per row, so 20 clips × 60 frames = 1,200 frames → 200 rows → 3,200 KiB (3.125 MiB) FP16 / 6,400 KiB (6.25 MiB) FP32 of texture (live-GPU bake timings for synthetic and imported rigs live in `examples/skeletal_showcase/README.md`). The `nt_skeletal_bank_desc_defaults()` settings (`width = 0` → `min(2048, max_texture_size)`, `RGBA16F` with `fp16_tolerance = 0.005F`) are confirmed by #487; in WASM (`-sALLOW_MEMORY_GROWTH=1`), a large transient bake staging buffer permanently raises the `WebAssembly.Memory` high-water mark even after `nt_skeletal_bank_bake` frees it (`4.00 → 4.81 MiB` for 3.125 MiB FP16 vs `→ 7.56 MiB` for 6.25 MiB FP32 on 100J × 1,200F). Banks are shared by every character on the same binding; different bindings need different banks (B depends on inverse binds). Baking G plus a per-binding inverse-bind texture is a measured alternative if binding duplication dominates, changing bank layout and shader together.

## CPU ↔ baked switching

The game stores mode and pending intent; the engine never switches by distance, IK weight or count. **v1: explicit hard switch** (R7) — matching clip/time preserves phase, not displayed continuity (bank frames are matrix-lerped between the clip's grid samples; CPU poses are exact). A continuous palette bridge (blend of the currently displayed bank pair with the CPU palette in the RGBA32F dynamic path) is an extension after v1, #485; it recomputes the displayed pair on the CPU (`sample → fk → palette` at the two grid times), without GPU readback and without a CPU texel copy.

## GPU preparation

`nt_skin_palette_build(binding, model, model_count, out, capacity)` computes B without uploads. `skeletal_gpu` (`nt_skeletal_gpu` in `engine/skeletal`) provides a caller-owned pool `nt_skeletal_gpu_t` (symmetric with `nt_skeletal_bank_t`, no hidden module singleton): each initialized pool owns **one** CPU staging buffer (`width × height` RGBA32F texels; `width = 0` → `min(2048, gpu_caps.max_texture_size)`, the rule of [Baked playback: runtime banks](#baked-playback-runtime-banks)) and **one** preallocated RGBA32F texture (NEAREST, no mips), exposing read-only `.staging`, `.texture`, `.width`, `.height`, `.cursor_x`, and `.cursor_y`. Per frame: `begin_frame → reserve* → flush → all passes`.

- `nt_skeletal_gpu_init(&gpu, &desc)` initializes a zeroed pool (`gpu->staging == NULL`), allocates staging, and creates one texture. Asserts on `width < 3` (cannot fit even one 3-texel palette entry), `height == 0`, failed staging allocation, dimensions above `max_texture_size` (a context lost during the caps probe reports 0: `width = 0` then takes 2048, the WebGL 2 minimum), and texture creation failing on a live context. `nt_skeletal_gpu_shutdown(&gpu)` destroys the live texture (asserting `g_nt_gfx.initialized` — call before `nt_gfx_shutdown` and outside active passes, matching `nt_skeletal_bank_shutdown`), frees staging, and zeroes the struct (idempotent).
- `nt_skeletal_gpu_begin_frame(&gpu)` resets the pool's frame cursor to `(0, 0)`. Once per gfx frame after `nt_gfx_begin_frame` (asserts `g_nt_gfx.last_frame.frame_sequence != 0` so init-frame calls before the first `nt_gfx_begin_frame` trap); a second call on the same pool in one gfx frame asserts to prevent resetting ranges already used by this frame's draws.
- `nt_skeletal_gpu_reserve(&gpu, count, &binding)` places a frame of `3·count` texels at the cursor under the texel layout of [Baked playback: runtime banks](#baked-playback-runtime-banks) — a frame that does not fit the current row starts the next one — writes `{texture, x0, y0, x1 = x0, y1 = y0, alpha = 0}` and returns the staging pointer of that frame, which the game hands to `nt_skin_palette_build(..., out = ptr, capacity = count)`. Zero-copy: the game keeps no palette buffer, and a palette that must outlive the frame (the continuous bridge, after v1, #485) is the game's own copy. No GL call. Asserts: `begin_frame` called this gfx frame, `count > 0`, `3·count ≤ width`, capacity (no growth, no eviction).
- `nt_skeletal_gpu_flush(&gpu)` uploads every row touched since `begin_frame` to `gpu->texture` as one rectangle `(0, 0, width, rows)` through `nt_gfx_update_texture` (one call; none when nothing was reserved or while `context_lost`). Asserts `begin_frame` called this gfx frame and `gpu->texture.id != 0` when uploading on a live context. The unreserved tail of the last row rides along — complete rows carry packing tails anyway and nothing reads them; `width = 3·P_max` makes every frame one row and removes both. Once per frame between the last palette write and the first pass; a second call re-uploads the same bytes.
- `nt_skeletal_gpu_restore_gpu(&gpu)` is a no-op on a zeroed/uninitialized pool (`gpu->staging == NULL`); otherwise it asserts `g_nt_gfx.initialized` and destroys/recreates `gpu->texture`; staging survives but the next frame rewrites it (the frame order of [Resources and lifetimes](#resources-and-lifetimes)). A loss during it leaves the texture 0 and the next context restore calls it again; `reserve` and `flush` keep working meanwhile and upload nothing.

`nt_deformation_binding_t` lives in `engine/skeletal/nt_skeletal_gpu.h` (part of `nt_skeletal_gpu`); `nt_skeletal_gpu_reserve` writes it and `nt_skeletal_bank_lookup` returns it directly.

```c
typedef struct {
    nt_texture_t texture;        /* borrowed bank or dynamic texture */
    uint16_t x0, y0, x1, y1;     /* origins of the two frames (CPU: x1==x0, y1==y0) */
    float alpha;                 /* CPU: 0 */
} nt_deformation_binding_t;      /* _Static_assert(sizeof == 16) */
```

Dynamic CPU bindings (`nt_skeletal_gpu_reserve`) are valid until that pool's next `nt_skeletal_gpu_begin_frame` or graphics context loss; bank bindings (`nt_skeletal_bank_lookup`) survive `begin_frame` and stay valid until the next `nt_skeletal_bank_bake`, `nt_skeletal_bank_shutdown`, or graphics context loss. The game's frame order ([Resources and lifetimes](#resources-and-lifetimes): prepare before drawing) keeps bindings current, and bindings carry no epoch; each `nt_skeletal_gpu_t` asserts only one `begin_frame` per gfx frame. Textures and assets stay alive through all consuming passes. Capacities are init parameters; overflow asserts. Identical pose+binding may share one prepared binding explicitly; no global dedup cache. Origins are separate x/y integers, not a linear index: the shader fetches with `texelFetch(ivec2)` and `nt_vertex_type_t` has no 32-bit integer attribute, so a linear index would cost the same four bytes plus a per-vertex div/mod.

## Renderer

`nt_mesh_renderer` (`renderers/nt_mesh_renderer.h`) provides one unified skinned draw entry point — direct `nt_mesh_renderer_draw_skinned(mesh, material, deformation, layout, buffer, offset, count)` — in its own translation unit (`nt_mesh_renderer_draw_skinned.c`), so non-skinned builds omit it at archive link time and skinned builds require no renderer init beyond registering `nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout)` once after `nt_gfx_init` ([Mesh draws](../render/architecture.md#mesh-draws)). When `!g_nt_gfx.context_lost`, it asserts `nt_gfx_texture_ready(deformation)`. Callers pack `nt_skinned_mesh_instance_t[]` blocks into gfx frame storage (via `nt_gfx_frame_alloc`) or a caller-owned vertex buffer and reuse each packed block across all meshes on that binding and across every render pass. No sampling, FK, mode selection, culling or sorting.

**One skinning vertex program per pass, with a single-frame fast path on `a_skin_alpha == 0.0`.**
`assets/shaders/common/skin.glsl` branches on the per-instance attribute
`a_skin_alpha == 0.0`: CPU palettes, static/grid-snapped frames, and
nearest-frame crowd lookups fetch only `a_skin_frames.xy` (12 texel fetches for
4 joints), while interpolated bank frames (`a_skin_alpha != 0.0`) fetch both
frame origins and lerp the blended 3×4 matrix (24 texel fetches). Because all
vertices of a skinned mesh instance share the same `a_skin_alpha`, SIMD waves
remain mostly uniform (only waves straddling an instance boundary in mixed draws
can diverge). There is still one vertex program per pass and no program kind,
per-run mode uniform, material pair or kind↔program validator: every material
submitted here implements the documented shader ABI. `assets/shaders/common/skin.glsl`
declares the skin, world and color inputs and owns the shared fetch, blend and
guarded-vector functions. Skinned vertex shaders include it instead of the static
renderer's `common/instance.glsl`; it reads `joints`/`weights` at
`NT_LOC_JOINTS`/`NT_LOC_WEIGHTS`, the locations skinned stream layouts must give
those streams (the builder does not check names), and the instance head at
`NT_INST_LOC_*` from `nt/locations.glsl`
([shader, Attribute locations](../render/shader.md#attribute-locations)), and
the mesh's vertex input feeds every stream at its pack location; no material
maps them. The instance offsets stay the renderer's implementation. A shader
that does not read the skin streams ignores them, so a skinned MESH still draws
through the plain instance layout and `nt_mesh_renderer_draw_list`. The program's
non-sampler uniforms must fit the backend's 16-entry cache. Shipped
`assets/shaders/common/skin.glsl` (`V1d`, bilinear 3-`vec4` row accumulation
branching on `a_skin_alpha != 0.0`) is verified statically on Arm `malioc`
(Mali-G76: `0 B` stack spill, `5.53/8.00/6.00` shortest and `8.50/8.00/12.00`
longest `A/LS/T` cycles), functionally via native GL tests, real-WebGL2
Playwright probe (`tests/browser/skeletal_bank.spec.ts`), and WebGL2 DevAPI
smoke, in ANGLE D3D11 HLSL lowering (`WEBGL_debug_shaders` preserves
`if ((_a_skin_alpha != 0.0))`), and dynamically in PC native GL, Intel UHD
WebGL2, a short 60 s/arm warm Huawei P40 / Mali-G76 MP16 `512 × 1` CPU-vs-Baked
ABBA run (#479, `11.20` vs `11.11 FPS/100MHz` for 24-fetch vs 12-fetch at
`512 × 1` — shorter 12 s scaling windows up to `2,048` were mixed — and `+6.9%`
over CPU at `10.48 FPS/100MHz`), and a full 5 min/arm warm sustained Huawei P40
/ Mali-G76 MP16 direct `V1d` vs `V2` ABBA run (`512 × 1` Baked FP16 All-LOD
12-fetch, byte-identical `-O3` WASM differing only in the 6-line `if` branch:
`11.236` vs `11.279 FPS/100MHz` mean, `11.235` vs `11.238` median = `+0.38%`
mean / `+0.03%` median; at matched `600.0 MHz`, `67.19` vs `67.03 FPS` full vp
and `70.30` vs `70.05–70.28 FPS` in `16×16` vp, well below the `> 10%`
threshold, see `examples/skeletal_showcase/README.md`). A dedicated 1-fetch
`V2` program is closed as unnecessary; a 5–10 min/arm sustained CPU-vs-Baked
ABBA remains optional in `Planned`.

**Sampler set.** The program samples `u_skin_matrices` as a `highp sampler2D`;
the material does not declare it and declares only its surface textures, within
`NT_MATERIAL_MAX_TEXTURES` = 4. The run's deformation texture with its default
sampler is the draw's `u_skin_matrices` draw texture
([Mesh draws](../render/architecture.md#mesh-draws)). Reapply when the material
or deformation texture changes; nothing is tracked across draw calls.

**Batching.** Callers group adjacent instances sharing `(mesh, material, deformation texture)` into one `nt_mesh_renderer_draw_skinned` call. Frame origins, alpha, world and color are per-instance, so different poses and baked frames merge freely in one instanced draw; the game's order wins.

**Instance layout** (`nt_skinned_mesh_instance_t`, 64 B) carries three world
rows, four UINT16 frame origin coordinates, one float alpha and the drawable
color as normalized RGBA8 (see [color](../render/architecture.md#color)). `joints` arrive through float
attributes with shader integer conversion and `weights` normalized, in the
stream layouts the builder chapter fixes (Skin streams, under Builder
validation). FLOAT16 lane sums deviate from 1 by at most `4·2⁻¹¹`, and no
builder gate exists for that deviation. Stored lane order is heaviest-first,
ties broken towards the lower joint index ([Builder, codec, wire formats](#builder-codec-wire-formats)): a contract of the export, not
an accident of the reduction. Instance byte offsets are not part of this
specification.

**Normals/tangents.** LBS approximation with the linear part of the blended
matrix and the world linear transform. One guard:
`len2 = dot(n,n); n = (len2 > EPS && len2 < BIG) ? n·inversesqrt(len2) : FIXED_UNIT`
with `EPS = 1e-12`, `BIG = 1e30` in `highp` — a two-sided comparison rather
than `isnan`/`isinf`, because NaN generation is optional in GLSL ES. The tangent
is Gram–Schmidt orthogonalized against the final normal with the same guard and
a deterministic orthogonal fallback. Finite output is promised for finite
matrices and weights, not correct lighting on collapsed geometry. The fast
profile is named `POSITIVE_UNIFORM_SCALE_FAST`: the developer uses this
material/shader only when joint and world scales are positive and uniform. The
builder does not validate that restriction; its default warning, an explicit
acknowledgement flag and a separate accurate-normal material/shader are
planned (#529). CPU skeleton math still supports nonuniform scale. The profile
is a material choice, not a runtime enum or automatic renderer branch.

**Passes.** All passes use the same frame binding and packed instance block. Baseline multipass: flush the palettes once and pack the frame's instances; then per pass call `nt_mesh_renderer_draw_skinned` with the pass material ([Frame order](../render/architecture.md#frame-order)). WebGL2 needs only 2D float textures with NEAREST filters, `texelFetch`, instanced attributes; no SSBO/compute/texture arrays/float render targets/float-linear filtering.

## Bounds and culling

Numbers, no stored per-bone data. All radii below are in skeleton space, except `reach`, which is joint space and enters through the stretch bound `a`; the builder validates every stored radius as finite and ≥ 0; activation does not re-check them ([Builder, codec, wire formats](#builder-codec-wire-formats)). A sphere of radius `r` becomes a world-space sphere centred at `E·origin` with radius `s_E·r`, where `s_E = max(abs(scale(E)))` for the TRS world transform required by [Coordinate spaces](#coordinate-spaces). `reach` and `any_pose_radius` are present in NSKN and written by the skin-binding import; `r_joints`, `r_root` and `s_max` are present in NANM and measured by the glTF clip import. There is no culling helper: the game computes its sphere from the five numbers as below and adds its own margin.

Single-clip playback uses `r = r_joints + reach·s_max`. `r_joints` is the largest joint-origin distance from the skeleton origin and `s_max` the largest product of local `max(abs(s))` along an ancestor chain (a conservative stretch bound, the largest singular value of every model matrix's linear part, including hierarchical shear; individual local scales or model-matrix column lengths do not bound it), both **measured** over the importer's dense set — every grid time, every authored key and three sub-samples per grid interval (its quarter points), on the decoded runtime pose — and stored rounded towards +∞. `r_root` is attained on the grid (the norm of a lerp is convex) and stored rounded towards +∞. The two others are maxima over that set, not a proof over the interpolated interior: between sub-samples an interpolated rotation can carry a joint a fraction of a percent farther (≈ `1 − cos(Δθ/8)` of the offset per interval, 0.2 % at 30° per frame). A tight measured value serves culling better than a chain-sum bound (bone lengths added up against a folded pose); the game adds its own margin, as the manual bounds margins of Unity's SkinnedMeshRenderer and Unreal's Bounds Scale do.

For **composed or edited poses**, the builder computes `any_pose_radius` from the rest hierarchy. Let `m[j] = max(abs(s_rest[j]))`. At a root, `a[j] = m[j]` and `d[j] = 0`; at a non-root, `a[j] = a[parent]·m[j]` and `d[j] = d[parent] + a[parent]·length(t_rest[j])`. Store only `any_pose_radius = max_palette_j(d[j] + a[j]·reach)`. Here `a` bounds accumulated stretch and `d` bounds distance from the root. Arbitrary joint rotations are allowed, but **all local scales, including root scales, and all non-root translations must equal rest**.

Use `r = R_root + any_pose_radius`, where `R_root` bounds the final root translation lengths. For convex mix/override, the largest contributing absolute-pose `r_root` suffices, including defaults selected by zero weights; additive or procedural root translation changes need a bound on their result. Poses that change the required rest translations or scales, and ragdolls, need a game-supplied radius or no culling.

The max of two clip radii is *not* a bound for their CPU TRS mix (two 80° bends mixed at 0.5 straighten the arm past both inputs). By contrast, a same-bank baked crossfade lerps the baked skinning matrices directly (`(1 − α) B0 + α B1`), which is a convex combination of Euclidean vertex positions, so `max(r_A, r_B)` bounds the crossfade up to bank FP16 quantization (covered by caller margin). Rest AABB is not an animated bound. Gameplay pose/time and visual pose/time are declared separately. Per-bone envelopes are deferred.

## Resources and lifetimes

`rig_compat_id` (`nt_hash64_t`) is shared by NSKL, NANM and NSKN (order, parents, rest semantics, units); binding a clip, skeleton and skin together asserts equality; nothing else is cross-checked at runtime ([Principles and boundaries](#principles-and-boundaries), item 5). Handles/generations still protect slots. Adapters validate their own payload, publish immutable views and own runtime memory.

**The v1 adapters** live inside `nt_skeletal_assets` (`engine/skeletal/nt_skeletal_assets.c`; exposed directly only under `#ifdef NT_TEST_ACCESS`) and are automatically registered with `nt_resource` by `nt_skeletal_assets_init(max_assets)` (call after `nt_resource_init`, and call `nt_resource_shutdown` before `nt_skeletal_assets_shutdown`); resource core references none of them. Each checks structure before slot acquisition or allocation. NSKL/NSKN copy the payload; NANM decodes directly into one final owned FP32 allocation. NANM checks the grid, the exact wire size and a decoded size ≤ `UINT32_MAX` before forming array pointers, then checks the wire joint indices. The adapter keeps no copy of the wire payload; the pack blob stays resident until `nt_resource_evict` or unmount ([Resource](../assets/resource.md), AssetMeta stability). The adapters are copy-out consumers in the sense of [Resource](../assets/resource.md): nothing reads the blob after activation. `nt_skeletal_assets_init(max_assets)` allocates **one** pool for all three types, so the game sizes the peak mounted set once instead of guessing three splits; activating past the capacity is an assert, not a load failure. The capacity counts every *activated* asset, not every published one: when one resource id is present in two mounted packs both copies activate and hold a slot, only the winner is published, and the loser is released when its own pack unmounts. The runtime handle is a generational `nt_pool` id, so a stale handle fails `nt_pool_valid` instead of naming a reused slot. `nt_skeletal_assets_skeleton/skin_binding/clip(nt_resource_t)` return `NULL` when `id == 0` or `!nt_resource_is_ready(res)` (still asserting an asset-type mismatch on non-zero handles); a non-NULL view stays valid until its asset is deactivated (unmount, reload, shutdown), so the game refetches it once per frame after `nt_resource_step`. Because `nt_resource_unmount`, `nt_resource_unregister`, and `nt_resource_invalidate` immediately clear published slots whose winner was released or invalidated, refetching returns `NULL` immediately before `nt_resource_step` too. The adapters cross-check no `rig_compat_id` — no second asset exists at activation.

Order per frame: draws finished → `resource_step` → refresh views → advance/compose/prepare palettes → flush palettes → pack instances → draw. A borrowed asset view lasts until its owner is deactivated/republished; `nt_skeletal_bank_bake` borrows skeleton, binding, and clip views only for the duration of the call and retains no asset pointers (CPU packs may unload after baking and are refetched only when rebaking), while the bank owns its clip table until its next `nt_skeletal_bank_bake` or `nt_skeletal_bank_shutdown`.

**Pack grouping.** Activation and unmount are whole-pack (default `NT_RESOURCE_MAX_PACKS` = 16), and mounting a pack that contains a non-FONT type whose activator is not registered asserts (`nt_resource.c`, parse). Builder manifests therefore group by **co-residency**: a rig/mesh pack (MESH, NSKL, NSKN); clip-group packs (NANM, e.g. base locomotion vs. dances loaded mid-game). Applications that link animation call `nt_skeletal_assets_init(max_assets)` after `nt_resource_init` and before mounting packs; the manifest keeps peak mounted packs (old + new + prefetch) within the limit or overrides it deliberately.

Not ready → the game continues old playback, holds a pose or omits the item. Planned unload: detach consumers, finish draws, release. Context loss invalidates deformation bindings; CPU poses, caller-owned playback clocks, and immutable CPU assets survive; owners recreate the dynamic palette texture, programs and vertex inputs and rebake bank textures from their views.

## Builder, codec, wire formats

Order: import → canonical hierarchy/remap → validate clips/skin → prepare absolute clips (additive: after v1, #552) → retarget if requested (planned, #483) → CPU codec → bounds ([Bounds and culling](#bounds-and-culling)) → pack. Clips stay independent. Rates and budgets are the developer's: `skin_drop_tolerance` gates a skinned mesh, `sample_fps` sets a clip's grid, and the clip report hands back the error for the build script to assert on or not. Content errors (invalid rigs, channels, ranges, weights) are `NT_BUILD_ASSERT` after a logged diagnostic, per the existing builder policy; the ATLAS graceful-error channel is not extended.

**v1 payloads:** `NSKL`, `NSKN` and `NANM`, all little-endian, all defined in
`shared/include/nt_skeletal_format.h` and shared by builder and runtime. The
runtime codec is FP32 direct-access over rows decoded once at activation. On the wire every sampled row is quantized, in one format with no F32 option: Q is smallest-three on a fixed int16 scale with the dropped component's index in a byte, at the precision `q_bits` (4..16) the builder argument next to `sample_fps` sets — per-sample rotation error under about 141° / (2^(q_bits−1) − 1), the largest found by search including the near-tie and largest-component-near-0.5 corners: 0.0043° at 16, 0.069° at 12, 20° at 4; T and S are 16 bit per track and component over that component's own range (`step = extent / 65535`, so 50 m of root motion is 0.76 mm; larger extents would need per-block ranges, not planned). Streams are track-major and delta-coded over time, and HTTP transport compression (gzip/brotli, [NTPACK](../assets/ntpack.md)) does the entropy coding. Decoding at activation keeps sampling, mixing, FK and banks on FP32 and is what makes delta coding possible; resident clip memory stays FP32 (#493 asks whether that ever matters).

Every target of this engine is little-endian, so headers travel as packed structs and arrays are copied as bytes; the builder pins that with a `__BYTE_ORDER__` static assert where the compiler defines it (GCC/Clang; MSVC targets are little-endian by platform). NANM arrays are read with `memcpy`: the byte-wide index array leaves trailing arrays at any offset, and there is no internal padding or section table. `NT_SKELETAL_FORMAT_VERSION` is a plain `uint16_t` (this layout = 8) compared **exactly** in all three payloads. The version is shared, so a change to any of the three payloads rebuilds every skeletal pack; there is no reader for another version and no conversion path.
`rig_compat_id` ships as the producer stamped it ([Skeleton (`NSKL`)](#skeleton-nskl)). The pack CRC32 detects accidental corruption, does not
authenticate content and does not replace payload-local validation; there is no
per-asset CRC.

**NSKL** — `NT_SKL_SIZE(J) = 16 + 48·J` bytes, exact:

| offset | field | note |
|---|---|---|
| 0 | `u32 magic` | `"NSKL"` |
| 4 | `u16 version` | exact match |
| 6 | `u16 joint_count` (J) | ≥ 1 |
| 8 | `u64 rig_compat_id` | as given by the producer ([Skeleton (`NSKL`)](#skeleton-nskl)) |
| 16 | `u16 parent[J]` | `0xFFFF` = root, else `< j` (preorder) |
| 16+2J | `u16 subtree_end[J]` | subtree of j = `[j, subtree_end[j])` |
| 16+4J | `u32 joint_id[J]` | `nt_hash32_str(node name)`, unique |
| 16+8J | `f32 rest[J][10]` | AoS `t[3] q[4] s[3]`, q unit xyzw |

**NSKN** — `NT_SKN_SIZE(P) = 24 + 50·P` bytes, exact. The two radii sit in the
header, before the matrices, because a culling consumer reads them alone and a
fixed offset costs it no arithmetic over P; the matrices then come first among
the arrays so the `u16` table ends the payload without padding:

| offset | field | note |
|---|---|---|
| 0 | `u32 magic` | `"NSKN"` |
| 4 | `u16 version` | |
| 6 | `u16 palette_count` (P) | ≥ 1 |
| 8 | `u64 rig_compat_id` | |
| 16 | `f32 reach` | joint space ([SkinBinding (`NSKN`)](#skinbinding-nskn)), finite and ≥ 0 — asserted by the encoder, never read by the activator |
| 20 | `f32 any_pose_radius` | skeleton space ([Bounds and culling](#bounds-and-culling)), finite and ≥ 0 — asserted by the encoder, never read by the activator |
| 24 | `f32 inverse_bind[P][12]` | `nt_skeletal_mat34_t` row order `r[3][4]` |
| 24+48P | `u16 remap[P]` | palette entry → skeleton joint |

`remap[p]` is not bounded against a skeleton at activation — no skeleton is
available there; `nt_skin_palette_build` asserts `remap[p] < model_count` where
both exist.

**NANM** — a 48-byte header, then arrays in one fixed order without padding (`root_samples` and `events` sit before the `u16` joint tables so decoded storage keeps every 4-byte-aligned array contiguous before the trailing 2-byte tables, and the joint tables remain at `data + size − 2R`):

| offset | field | note |
|---|---|---|
| 0 | `u32 magic` | `"NANM"` |
| 4 | `u16 version` | |
| 6 | `u16 joint_count` (J) | ≥ 1 |
| 8 | `u32 sample_count` (N) | ≥ 1; ≥ 2 when any row or root curve exists |
| 12 | `f32 duration` | finite, ≥ 0; > 0 when any row or root curve exists |
| 16 | `u64 rig_compat_id` | |
| 24 | `f32 r_joints` | finite, ≥ 0; [Bounds and culling](#bounds-and-culling) |
| 28 | `f32 r_root` | finite, ≥ 0; [Bounds and culling](#bounds-and-culling) |
| 32 | `f32 s_max` | finite, ≥ 0; [Bounds and culling](#bounds-and-culling) |
| 36 | `u16 n_t, n_q, n_s` | sampled joint rows per component kind |
| 42 | `u16 event_count` (E) | sorted author events (0..65535) |
| 44 | `u8 has_root_curve` | `0` or `1` (asserted structurally by activator) |
| 45 | `u8 _pad[3]` | zero |

| order | array | bytes |
|---|---|---|
| 1 | `f32 base[J][10]` | the base pose of [Sampling](#sampling), AoS `t[3] q[4] s[3]` |
| 2 | `f32 t_range[n_t][3][2]` | `{lo, step}` per component |
| 3 | `f32 s_range[n_s][3][2]` | `{lo, step}` per component |
| 4 | `u16 t_rows[n_t][3][N]` | `u` per sample, delta-coded |
| 5 | `u16 s_rows[n_s][3][N]` | `u` per sample, delta-coded |
| 6 | `u16 q_rows[n_q][3][N]` | int16 smallest-three components, delta-coded |
| 7 | `u8 q_index[n_q][N]` | dropped component `k` in the low 2 bits |
| 8 | `f32 root_samples[H·N][7]` | optional FP32 rigid curve `t[3] q[4]` (`H = has_root_curve`, `R[0] = I`) |
| 9 | `NtAnmEvent events[E]` | packed `{f32 time, u32 id}` (`8 B` each), stably sorted by time |
| 10 | `u16 t_joint[n_t], q_joint[n_q], s_joint[n_s]` | joint of each sampled row |

Every row stream holds the wrapping `u16` difference from the previous sample of its track, the first from 0. A T/S component decodes as `lo + (float)u·step`. A Q sample fills the three lanes other than `k`, in ascending lane order, with `i` times the float constant `1 / (√2·NT_ANM_Q_MAX)` (`NT_ANM_Q_MAX` = 32767) and sets `q[k] = sqrtf(1 − Σc²)`; the sum stays below 0.85 even at `q_bits` 4. The encoder picks `k` as the first largest `|component|` in x, y, z, w order, normalizes the quaternion in double and negates it so `q[k] ≥ 0`, rounds the other three half away from zero to multiples of `g = 2^(16−q_bits)` on the `√2·NT_ANM_Q_MAX` scale and clamps them to `±⌊NT_ANM_Q_MAX / g⌋·g`; for T/S it computes `step` from a double extent, rounds `u` against the stored float `lo`/`step` and clamps it, and a component whose `step` is 0 (constant, including underflow) writes `u = 0`. Those rules make the bytes, and so the payload hash, deterministic.

With `F = 3n_t + 4n_q + 3n_s`, `R = n_t + n_q + n_s`, `H = has_root_curve ∈ {0, 1}`, and `E = event_count`:

- `nt_anm_size(header) = 48 + 40J + 24(n_t + n_s) + 6NR + N·n_q + 28HN + 8E + 2R`.
- `nt_anm_decoded_size(header) = 40J + 4NF + 28HN + 8E + 2R` (no header).

Both sizes are computed in 64 bits; the encoder and the NANM activator assert that each fits `UINT32_MAX` before narrowing. `sample_count == 1` means neither sampled joint rows nor a root curve exist — a clip whose every channel folded into the base may still have a duration and events.

**Activation asserts structure only** — LOCKED. *Structure* is
what a view needs to address memory: the header, magic and exact version (the
resource core asserts these first), the exact size, the counts an array's existence depends on, the table indices the sampler
writes through, the NSKL preorder FK reads by, and the grid shape
(`sample_count`, a finite `duration ≥ 0`) the sampler indexes — the one float used for
structural validation. *Values* — finite floats, unit quaternions,
radii and bounds — are the importer's `NT_BUILD_ASSERT`s with the node name in
the diagnostic, the pack CRC32 against corruption in transit, and
`NT_SKELETAL_CHECKS` in the kernels that consume a pose
(`nt_skeletal_mat34_from_trs`). A structurally sound payload can only misbehave
numerically, and a numerically wrong pack is a builder bug the runtime cannot
repair, so no activator validates a numeric value: adding a value check to an activator
is a change to this contract, not hardening, and a review that asks for one
answers with this paragraph. Decoding a payload into its runtime layout is a
transform, not a check: it neither validates nor repairs values, and a field the
decoder writes through (the NANM Q index) is defined so that every bit pattern
stays in range. The list is:

- all three: a size equal to the exact size the counts imply (computed in 64
  bits); header, magic and `version` are the resource core's assert.
- NSKL: `joint_count ≥ 1`, `j < subtree_end[j] ≤ J`, and one exact-preorder rule
  walked in joint order — **each joint's parent is the nearest earlier joint
  whose range is still open** at that joint (`NO_PARENT` when none is) — plus
  `subtree_end[j] ≤ subtree_end[parent[j]]` for a non-root. That single rule
  carries preorder parents, sibling contiguity, root chaining and the last root
  closing at `J`, which is what makes FK's parent-before-child read safe. The
  walk pops each closed subtree once, so it is `O(J)` amortized.
- NSKN: `palette_count ≥ 1`.
- NANM: `joint_count ≥ 1`; `sample_count ≥ 1`; `duration` finite and ≥ 0 (it
  sizes the grid); `has_root_curve ∈ {0, 1}`; `sample_count ≥ 2` with
  `duration > 0` whenever a row or root curve exists, because interpolation
  reads two adjacent grid entries; a decoded size ≤ `UINT32_MAX`; every entry of
  the three `u16` joint tables below `joint_count` — the write indices the
  sampler turns into positions in the caller's pose.

The three asset types (7–9) and the bound the pack parser enforces on the enum
are specified in [Resource](../assets/resource.md) (Asset types); `nt_skeletal_assets_init`
registers all three activators automatically. The builder's public API
— `nt_builder_add_skeleton` for procedural rigs and the glTF importers
`nt_builder_import_rig`/`nt_builder_free_rig`, `nt_builder_add_scene_skinned_mesh`,
`nt_builder_add_scene_skin_binding` and `nt_builder_add_scene_clip` — is listed
in the builder chapter (Core builder API); the hand-built entry points and the
raw encoders are builder-internal. A source violation of any
rule above is `NT_BUILD_ASSERT`, because the importer is the only producer. The
value rules the importer asserts, naming the node: every float finite; every
quaternion unit (squared norm within 1e-3 of 1); joint ids unique; a finite rest
translation and scale. The encoders assert structure — non-NULL arrays, counts ≥ 1, the preorder walk,
bounds finite and ≥ 0, a float-representable duration, and a row or root curve
only over a grid — plus builder-side invariants on root-motion samples (valid
flags, `R(0) = I`, finite/unit samples) and events (finite in `[0, duration]`,
sorted ascending), and activation re-checks none of the numeric values. The clip encoder asserts `q_bits` in 4..16 and that the encoded and decoded sizes fit `UINT32_MAX` before it reads any row, and it asserts the codec's one limit: every T/S range must decode to finite floats (`lo + 65535·step`), which finite content near ±FLT_MAX can break. It writes every byte of the payload (the header's pad is zero), so the payload hash is the clip's identity. A shared
`shared/include/nt_half.h` provides FP32↔FP16 conversion for the builder
(FLOAT16 weights) and the bank.

glTF is the normative source reference; import selects the canonical rig (skin/node), helper joints and identity explicitly so independently imported clips reproduce the same identity. The scene API publishes the flattened nodes with their parent and skin index; the rig and clip importers read rest transforms, skins, animations and samplers from the parsed glTF directly.

**Rig, skinned mesh and binding import.** `nt_builder_import_rig` builds the rig of [Skeleton (`NSKL`)](#skeleton-nskl) out of one skin. `nt_builder_add_scene_skinned_mesh` exports one primitive: it reads every `JOINTS_n/WEIGHTS_n` pair through sparse-capable unpacking, checks each source accessor's type against the glTF accessor table (a FLOAT or normalized joint lane would unpack to a fraction, not an index), keeps the four largest influences per vertex with ties broken towards the lower joint index, gates each vertex on `Σ dropped / Σ source ≤ skin_drop_tolerance` (in `[0, 1]`; the caller passes it, conventionally `NT_BUILDER_SKIN_DROP_TOLERANCE` = 0.02) after a logged diagnostic, logs one warning per primitive that had a vertex reduced, naming how many were and the largest dropped ratio, and renormalizes what it kept. `nt_builder_add_scene_skin_binding` writes the binding from the same rig: inverse binds from the skin's accessor (identity when it has none), the rig's palette remap, `reach` measured over the *source* influences of every primitive of every node that uses the skin — so the order in which meshes and binding are exported does not matter — and `any_pose_radius` from the rest hierarchy per [Bounds and culling](#bounds-and-culling). The content errors of the rig, mesh and binding imports — each a diagnostic then `NT_BUILD_ASSERT` — are listed once, in the builder chapter (Builder validation).

**Clip import.** `nt_builder_add_scene_clip(ctx, scene, animation_name, rig, sample_fps, q_bits, resource_id, opts, &report)` turns one glTF animation into an absolute NANM clip on the rig (`opts` may be `NULL` for defaults; otherwise `nt_builder_clip_opts_t` supplies `root_extract` flags and optional author `events`). The animation is selected by name — `NULL` and `""` are one name, the unnamed animation — and exactly one animation of the file must carry it. Channels map to joints by `joint_id = nt_hash32_str(node name)`, the same path for the rig's own scene and for another one. The source curves are evaluated in double per the glTF sampler rules — held before the first key and after the last, LINEAR lerp for T/S and shortest-path slerp for Q (a pair closer than `1e-9` to parallel takes a normalized lerp, since exporters write identical adjacent keys and dots a few ulps above 1), STEP hold, CUBICSPLINE as the cubic Hermite with `[in, value, out]` tangents scaled by the key interval and the rotation result normalized; accessors are unpacked once through the sparse-capable path, rotation keys are normalized (glTF allows normalized BYTE/SHORT quaternions; a key with `|q|² < 0.5` is a zero key, rejected). Every animated node whose joint has a parent must hang under the node whose name hashes to that parent's joint id; a root joint checks nothing, since an unanimated wrapper above the rig root is not a rig difference: the same names under another hierarchy are a different rig, and that is the whole cross-file rule. The clip file's own rest is never compared: a channel the clip does not animate takes the rig's rest in the base pose, whatever the clip file's node says (the clip carries motion, the rig carries the pose). **The grid step is `1/sample_fps`** (up to the float rounding of the shipped duration): `frames = round(source_duration·sample_fps)`, at least 1, and the shipped `duration` is always `frames/sample_fps`, so a clip authored at that rate lands its keys on grid samples; a source that is not a whole number of frames at the chosen rate (beyond 1e-3 frame of exporter noise) holds its last pose for the fraction or loses it and is logged, sampled or not — the Unreal import rule, because the runtime grid is uniform. When `opts->root_extract != 0`, the rig must be single-root (`subtree_end[0] == joint_count`); joint 0 is factored into `P_0 · R(t) · L'_0(t)` per [Root motion and events](#root-motion-and-events), `report.root_origin_t` receives `P_0`'s translation, a constant-identity extracted curve folds out (`has_root_curve = 0`), and `L'_0` folds into `base[0]` when still (when rotation is not extracted or joint 0 has no rotation track, `base[0].q` keeps the rig's rest bits unchanged). `sample_count = frames + 1` when any joint channel or root curve is sampled, else 1 over the same snapped duration. Author events (if any) are validated before allocation (`time` finite in `[0, shipped_duration]`, non-empty `name`, `event_count ≤ UINT16_MAX`), hashed with `nt_hash32_str`, and stably sorted by `(time, author_index)`. Every channel, STEP included, is evaluated at the grid times, and the still ones fold into the base pose by the rule of [Sampling](#sampling) — the runtime holds no keys, so a step's hold between the grid sample before a key and the key itself is interpolated at runtime and shows in the report. The encoded bytes are decoded into owned storage through `nt_skeletal_clip_decode` and sampled by the runtime over the dense set of [Bounds and culling](#bounds-and-culling) against the exact curves through the same FK (recomposed through `Translate(root_origin_t) · R_rt(t) · G_rt[j]` whenever `root_extract != 0`); that pass fills the report (`sample_count`, `duration`, `root_origin_t`, `cpu_error_lin` = the largest Frobenius distance between the 3×3 parts of a joint's model matrix, unitless, `cpu_error_t` = the largest translation distance in scene units, each with the time and joint it was found at) and the clip bounds, measured on the same dense pass. Errors include quantization and interpolation. The measured bounds are written into the header of that same payload, which is then registered. The builder never fails a build on interpolation error; the build script reads the report. The content errors of the clip import — each a diagnostic naming the animation and, where one exists, the node, then `NT_BUILD_ASSERT` — are listed once, in the builder chapter (Builder validation). Measured on the Khronos assets at 24 fps and `q_bits` 12: Fox Survey and Walk and CesiumMan land within 0.3° and 0.08 cm (on a smooth clip like Survey, quantization rather than the grid dominates); Fox Run, authored at 27.8 frames with its late keys at fractional frame .8 — 0.2 frames from the nearest grid sample, off every sub-sample — reports 4.7° and 1.8 cm, the number a developer reads before choosing another rate; the tests export them at `q_bits` 12 and pin ceilings of 0.02 / 0.5 cm on `cpu_error_lin` / `cpu_error_t` (Survey, the quantization check: 0.002 / 0.045 cm; Run: 0.2 / 2.5 cm) and, for Run, floors of 0.1 / 1.5 cm.

## Modules and composition checks

- `engine/skeletal` exposes **three** separate CMake targets (one public header each) in one directory:
  - `nt_skeletal` (`nt_skeletal.h`): pose ABI (`nt_skeletal_mat34_t`, `nt_skeletal_trs_t`), skeleton view, 3×4 kernels, FK, streaming rig identity, skin binding view and palette build, clip sampling, `nt_skeletal_clip_decode`, `nt_skeletal_advance_span` / `nt_skeletal_advance_time`, `mix`, and `override` (`nt_skeletal.c`), plus root-motion sampling/deltas, event traversal, and caller-storage CPU motion banks in a separate TU (`nt_skeletal_motion.c`) with no cross-references to `nt_skeletal.c` so builds that do not call root-motion/event APIs omit it at archive link time without LTO (additive after v1, #552). Links only `nt_core`, `nt_hash`, `nt_shared`, and `libm` — no `resource`, `gfx`, or renderer. No socket or bounds helper: both are products the game writes ([Coordinate spaces](#coordinate-spaces), [Bounds and culling](#bounds-and-culling)).
  - `nt_skeletal_assets` (`nt_skeletal_assets.h`): optional NSKL/NSKN/NANM resource adapters (`nt_skeletal_assets_init` auto-registers all three types; internal activators exposed only under `NT_TEST_ACCESS`; [Resources and lifetimes](#resources-and-lifetimes)) over `nt_skeletal` + `nt_resource`. `nt_skeletal` itself links neither, so a headless CPU build links no pack code.
  - `nt_skeletal_gpu` (`nt_skeletal_gpu.h`): defines `nt_deformation_binding_t`, dynamic palette staging (`nt_skeletal_gpu.c`), and runtime matrix banks (`nt_skeletal_bank.c`) as separate translation units with no cross-references so non-LTO archive linking pulls only the TU a build calls (`nt_skeletal_gpu.c` pulls neither `nt_skeletal_bank` nor `nt_skeletal`; `nt_skeletal_bank.c` pulls neither `nt_skeletal_gpu` nor `nt_resource`/`nt_skeletal_assets`).
- Skinned rendering lives inside `nt_mesh_renderer` (`engine/renderers/nt_mesh_renderer_draw_skinned.c`, separate TU so non-skinned builds omit it at archive link time).
- `skeletal_ik`, `skeletal_retarget` as post-v1 extensions. Playback state and transitions are game-side field writes ([Tracks: caller-owned playback state](#tracks-caller-owned-playback-state)).
- Kernels retain no inputs and keep no mutable global evaluation state; concurrent calls (if a game ever schedules them) need immutable shared inputs, disjoint outputs/workspaces and caller synchronization — no engine job system, staging reservation or atomics exist or are planned.

v1 composition checks without LTO (`tests/submodule/skeletal`,
`scripts/check_skeletal_composition.py`, run in `check.sh --push`, CI
`native-debug`, and CI `wasm-release` for full WASM symbol-map isolation +
`.wasm.gz` measurement) verify five link configurations and all four archive
`llvm-nm` boundaries (`libnt_skeletal.a` with per-TU isolation between
`nt_skeletal.o` and `nt_skeletal_motion.o`, `libnt_skeletal_assets.a`,
`libnt_skeletal_gpu.a` with per-TU isolation between `nt_skeletal_gpu.o` and
`nt_skeletal_bank.o` and `nt_skeletal_bank.o` independent of `nt_skeletal_motion.o`,
and `libnt_mesh_renderer.a`): `skeletal_none` (zero
animation or skinned-renderer symbols, `skeletal_assets` included),
`skeletal_cpu` (headless `nt_skeletal` without `resource`/`gfx`/renderer),
`skeletal_cpu_render` (no `skeletal_bank`), `skeletal_baked_render` (no
`skeletal_gpu`/`skeletal_assets`, and no `mix`/`override`/`clip_decode` for
in-memory clips under WASM `--gc-sections`; pack-loaded baked builds still link
`nt_skeletal_assets` and `clip_decode`), and `skeletal_full` (all five witnesses
also verify zero `nt_skeletal_motion.c` symbols in WASM). Extensions add
CPU + IK (#481) and CPU + retarget (#483). A bank-only character allocates no
PoseInstance.

## Verification

**Implemented:** composition (`q/−q` for every input incl. the first, exact zero-dot pair, `±170°`, zero totals, all-zero joint weights, zero-influence inputs reading nothing, asymmetric parent/child weights through FK, non-unit scale, partial-weight coefficients through a crossfade, override strength under changing mix gains, exact override endpoints, the interruption recipe at fixed capacity with one reused snapshot); math (helpers, roots, non-identity binds, `bind·inverse_bind = I` at the bind pose, two bindings one pose, streaming rig identity against the published vector); clips (base-pose channels, a stepped source on the grid, cubic resampling and the error report (importer, against closed-form references and the Khronos clips), reverse, seek, duration 0, multi-loop, non-binary grids and durations, structural payload asserts: exact size, grid, write indices — and values that activate untouched; the quantized rows against a hand-written wire and literal encoder bytes, every smallest-three index, both ties and a negative largest component within the analytic bound, the encoder's range, q_bits and decoded-size asserts, the decoder's storage asserts); the rig, skinned-mesh and binding imports with their content errors, plus a two-binding (`skin 0` body + `skin 1` clothes with non-identity bind space and reversed remap) imported character test verifying wrong-binding divergence and single-clip culling soundness over all packed vertices (1/8-interval selective time sampling on 2 clips); playback clock (`nt_skeletal_advance_time`: wrap, clamp, reverse, pause, residue on the duration); lifetimes (auto-registered types, `NULL` on unready/invalid handles, immediate slot clear on unmount, slot reuse, unload/reload, one id in two packs, pool overflow); GPU preparation (frame placement under the texel layout, row wrap, one-rectangle flush, capacity/width asserts, texture recreate on restore and the failed-restore retry); runtime banks (native and Node/WASM unit suites: asymmetric `J ≠ P` layout, post-bake asset-array poisoning proving zero retained asset pointers, bank-owned `clips[]` freed on re-bake/shutdown with zero leak on death-test precondition asserts, `nt_skeletal_bank_desc_defaults()`, FP32 zero-copy bit-exact and FP16 exact-`nt_half` parity against CPU palettes, zeroed row tails and trailing slots, row-crossing and `first_frame > 0` and `sample_count == 1` lookups, tight `2⁻²⁰` grid snap including cross-row upper snap, `nt_skeletal_advance_time` integration for loop/reverse/clamp, second bank for another binding sharing only clips, R6 in-place rebake and replacement swap across clip count/width/format, context-loss husk slot reclamation + preserving layout/`clips[]` with `texture` INVALID on loss-before/during-bake + retry, shutdown idempotency and post-`nt_gfx_shutdown` asserts, upfront invariant asserts on `3·P ≤ width`, `height > max_texture_size`, `height > UINT16_MAX`, binding/clip `rig_compat_id`, `joint_count`, unconditional FP16 linear negative `65504` range and `#if NT_SKELETAL_CHECKS` `fp16_tolerance` with `0.0F` disable, plus real-GL 3D non-planar position/normal/tangent rendering with both joints rotating and swapped-order rebake through `skin.glsl` for both `RGBA32F` and `RGBA16F`, plus real-GL native bank crowd tests (`test_skeletal_bank_native`: A/B/A split with real non-white surface texture sampler reapply against an independent constant reference shader, 4-mode single-bank batching across grid/row-cross/static-1f/reverse-wrap, CPU↔Baked hard switch on one material, and nearest-LOD + baked crossfade in one draw), plus real-WebGL2 Playwright probes (`tests/browser/skeletal_bank.spec.ts` on `browser_smoke` verifying row-crossing, `sample_count == 1`, forward loop wrap, reverse playback/wrap and non-looping reverse clamp, single-draw batching, sequential `DEPTH24`-only + Color 2-pass with 1 `glTexSubImage2D` upload, and real `WEBGL_lose_context` → `restoreContext` recovery of both `nt_skeletal_gpu` and `nt_skeletal_bank` through `skin.glsl` against CPU references)); renderer contract tests (`nt_mesh_renderer_draw_skinned`: ready deformation texture assert, A/B/A deformation textures with complete sampler reapply, per-instance frames and colors, failure/retry and GPU restore, static rendering of a mesh with unmapped skin streams); real-GL CPU/GPU agreement for two palettes, matrix interpolation, all four weight lanes, and mixed `alpha == 0` / `alpha > 0` instanced draws, plus finite deterministic degenerate normal/tangent fallbacks; integrated v1 gate suites (#488: `test_skeletal_v1_gate` on native + `wasm-release` Node with `-Wl,--wrap=malloc/calloc/realloc/free` enforcing 0 hot-path heap allocations across full steady CPU+Baked+2-pass frames, balanced 1-alloc bank metadata lifetime, live clip-pack reload during playback, R6 extra clip pack mount + replacement bank swap, entity destroy/slot reuse, 10 context loss/restore cycles under tight pools, and capacity overflow asserts; `test_skeletal_v1_gate_native` verifying real-GL sequential `DEPTH24`-only + Color 2-pass reusing prepared bindings with `glTexSubImage2D` delta 1 for CPU and 0 for Baked); showcase end-to-end verification (`skeletal_v1_gate.py`, `skeletal_compare`, `skeletal_baked_crowd.py` on native GL and real-WebGL2 Chromium `wasm-debug`: shipped **`V1d` GPU/CPU parity**, live clip reload, R6 `skeletal_showcase_extra_clips.ntpack` mount + replacement bank swap, `Respawn NPCs`, `Order & Instancing` sequential `DEPTH24` + Color `ntcapture 5`, `Stress` `ntcapture 5` direct `draw_skinned`, and 6 real `WEBGL_lose_context` → `restoreContext` recoveries across 5 showcase scenes (Skinned, Order 2-pass, Mixing, Baked Crowd, Stress CPU & Baked FP16)); no-LTO composition symbol and static zero-heap archive checks (`scripts/check_skeletal_composition.py`, native and `wasm-release`); and PC + mobile performance measurements (#487 and #479: real-kernel native + WASM scalar/simd128 timings and disassembly in `tools/research/skeletal_layout/RESULTS.md`, static `malioc` + `WEBGL_debug_shaders` ANGLE D3D11 HLSL lowering on shipped `V1d`, PC native GL RTX 4080, Intel UHD WebGL2 ABBA, a short 60 s/arm warm Huawei P40 / Mali-G76 MP16 CPU-vs-Baked ABBA run at `512 × 1` plus 12 s scaling calibration windows up to 2,048 characters, and a full 5 min/arm warm sustained Huawei P40 / Mali-G76 MP16 direct `V1d` vs `V2` ABBA (`+0.38%` mean / `+0.03%` median `FPS/100MHz`), real-GPU bank bake + WASM HWM, and no-LTO `.wasm.gz` deltas in `examples/skeletal_showcase/README.md`). **Planned / post-v1:** ABI alignment under `-fsanitize=alignment`; full 5–10 min/arm matched-temperature sustained mobile-phone CPU-vs-Baked ABBA (per `docs/perf-measurement.md`).

**Benchmark workload.** Performance numbers come from one fixed workload: joints J ∈ {30, 60, 100}, characters C ∈ {1, 100, 1000}, tracks T ∈ {1, 2, 4}, a logical frame of `sample → mix → FK` (plus `palette`). The layout microbenchmark times each stage in a separate repeated batch after a full-frame warm-up; its total is the sum of the stage medians, not a separately measured full-frame time. The rig is a synthetic chain with branches (`parent[j] = j − 1` for 80 % of joints, otherwise a random earlier joint from a fixed LCG seed, relabelled to preorder) and the keyframes are deterministic random unit quaternions and translations. Poses for all characters are one contiguous C × J buffer per layout, so cache behaviour across characters is part of the measurement; every buffer is allocated once and reused. The reported metric is ns per skeleton joint per stage (ns per palette entry for `nt_skin_palette_build`), median with IQR/percentiles after warm-up. `tools/research/skeletal_layout/` runs both the initial three-storage layout comparison (AoS 40 B, padded AoS 48 B, ten-channel SoA) and `--real` (real `nt_skeletal_sample`, `nt_skeletal_mix`, `nt_skeletal_fk`, and `nt_skin_palette_build` at interior fractional non-grid times over the dense synthetic matrix — `T=1` across `J×C` plus `T∈{1,2,4}` at `J=60, C=1000` — and real decoded `NANM` sparse clips, #487). Explicit SIMD kernels revisit the layout in #492.

## Outside v1

Continuous bridge, IK, ragdoll, retargeting (builder and runtime), a resident-memory clip codec (#493), SIMD, evaluation-rate LOD — extensions with issues. Without issues: catalogs/AnimationSet, serialized banks in packs, morph targets (a future authored morph path applies mesh-local deltas before skinning and the world transform; representation deferred), mirroring, unskinned node animation, N-way mixing inside baked playback, dual quaternions, compute skinning, per-bone envelopes, a normal-angle bake gate (not transferable across bindings), a caller-owned sampling cache (only if the planned measurements, #487 and #492, show sampling dominates), FBX/DAE builder adapters into the same canonical rig/clip/skin data, runtime threading, `transform_comp` inheritance, joint-set/influence-count LOD (only after the planned LOD work, #494, and profiling); no LOD enum, seam or automatic distance policy.
