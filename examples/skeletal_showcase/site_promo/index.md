---
title: Skeletal Showcase
description: Interactive C17/WebGL 2 skeletal animation showcase — FK, clip playback, GPU vs CPU skinning, instanced multipass rendering, live mixing/crossfades, runtime-baked crowds, and dynamic clip pack loading.
---

Interactive showcase of the Neotolis skeletal animation stack across seven scenes:

- **Skeleton & Pose** — forward kinematics and joint offsets on a procedural humanoid and imported glTF rigs (Fox, CesiumMan, Knight).
- **Skinned Meshes** — clip playback, GPU vs CPU reference deformation, live clip-pack reload, and on-demand mounting of an additional clip pack without rebuilding the character (R6).
- **Order & Instancing** — adjacency batching, shared vs per-character palettes, and sequential offscreen depth + color passes reusing one palette upload per frame.
- **Mixing & Crossfades** — stateless N-way normalized mixing, phase-synchronized blend spaces, partial-body weights, masked override, and fixed-memory snapshot interruption.
- **Baked Crowd** — runtime-baked GPU skinning matrix banks (`RGBA16F` / `RGBA32F`), live CPU ↔ Baked switching, R6 replacement-bank swap, and entity destroy/slot reuse.
- **Stress** — large two-binding crowds through direct instancing (`nt_mesh_renderer_draw_skinned`), frustum culling, nearest-frame LOD, and per-stage CPU/GPU metrics.
- **Root Motion** — prepared time spans (`nt_skeletal_advance_span`), extracted rigid SE(3) root-motion deltas (XZ, YAW, curved multi-wrap arcs), and half-open event traversal across CPU and baked-bank paths.

Remaining post-v1 extensions (IK, ragdoll, retargeting, additive clips, continuous CPU ↔ baked bridge, resident codec, SIMD) are intentionally outside this build.

[Full credits and license notices](/wasm/skeletal_showcase/CREDITS.md).
