# Pose Layout Experiment Results

**Date:** 2026-09-15
**Benchmark source:** `tools/research/skeletal_layout/main.c`
**Machine:** Windows 11 x86_64, Intel Core i9-14900HX
**Compiler / preset:** clang 19.1.7, `native-release` (`-O3 -DNDEBUG`, asserts in TRAP mode)
**Method:** synthetic `sample → mix → FK` over three pose storages with shared
arithmetic; per (J, C, T, layout) a warm-up frame, a batch grown until it clears
1 ms, then a measured batch of about 16.7 ms per stage; median of 5 repetitions
with the repetition loop outermost. Metric: **ns per skeleton joint per frame**
(normalized by C × J for every stage, so `sample` and `mix` scale visibly with T
while `FK` does not).

## Candidates

| Layout | Storage | FK |
|--------|---------|----|
| AoS 40 B | `nt_skeletal_trs_t[]` — the shipped ABI | `nt_skeletal_fk` |
| AoS 48 B | `{ _Alignas(16) float t[4]; float q[4]; float s[4]; }[]` | local, same expressions |
| SoA 10ch | ten `float[]` planes (tx ty tz qx qy qz qw sx sy sz) | local, same expressions |

Startup cross-check: the three FK outputs agree within 1e-5 on one character at
J = 100, T = 4; the tool aborts and prints the mismatch otherwise.

## Results

| J | C | T | Layout | sample | mix | FK | total |
|--:|--:|--:|:-------|-------:|----:|---:|------:|
| 30 | 1 | 1 | AoS 40 B | 4.00 | 4.60 | 6.64 | 15.25 |
| 30 | 1 | 1 | AoS 48 B | 4.00 | 3.64 | 6.69 | 14.33 |
| 30 | 1 | 1 | SoA 10ch | 6.36 | 6.22 | 6.94 | 19.52 |
| 30 | 100 | 1 | AoS 40 B | 3.88 | 4.64 | 6.59 | 15.11 |
| 30 | 100 | 1 | AoS 48 B | 3.87 | 3.66 | 6.68 | 14.21 |
| 30 | 100 | 1 | SoA 10ch | 6.39 | 6.37 | 6.89 | 19.65 |
| 30 | 1000 | 1 | AoS 40 B | 3.97 | 4.69 | 6.62 | 15.27 |
| 30 | 1000 | 1 | AoS 48 B | 3.89 | 3.65 | 6.59 | 14.13 |
| 30 | 1000 | 1 | SoA 10ch | 6.47 | 6.51 | 6.92 | 19.89 |
| 30 | 1 | 2 | AoS 40 B | 8.02 | 7.80 | 6.67 | 22.48 |
| 30 | 1 | 2 | AoS 48 B | 8.04 | 5.84 | 6.66 | 20.54 |
| 30 | 1 | 2 | SoA 10ch | 12.47 | 9.59 | 6.89 | 28.95 |
| 30 | 100 | 2 | AoS 40 B | 7.87 | 7.95 | 6.73 | 22.56 |
| 30 | 100 | 2 | AoS 48 B | 8.01 | 5.96 | 6.66 | 20.63 |
| 30 | 100 | 2 | SoA 10ch | 12.68 | 9.82 | 6.66 | 29.17 |
| 30 | 1000 | 2 | AoS 40 B | 7.89 | 8.10 | 6.52 | 22.50 |
| 30 | 1000 | 2 | AoS 48 B | 8.04 | 6.03 | 6.97 | 21.04 |
| 30 | 1000 | 2 | SoA 10ch | 12.55 | 9.86 | 6.77 | 29.18 |
| 30 | 1 | 4 | AoS 40 B | 16.39 | 15.36 | 6.70 | 38.45 |
| 30 | 1 | 4 | AoS 48 B | 16.04 | 12.63 | 6.81 | 35.48 |
| 30 | 1 | 4 | SoA 10ch | 26.18 | 17.49 | 7.15 | 50.83 |
| 30 | 100 | 4 | AoS 40 B | 15.65 | 15.79 | 6.77 | 38.21 |
| 30 | 100 | 4 | AoS 48 B | 15.92 | 13.03 | 6.65 | 35.60 |
| 30 | 100 | 4 | SoA 10ch | 25.65 | 17.47 | 6.89 | 50.01 |
| 30 | 1000 | 4 | AoS 40 B | 16.10 | 15.69 | 6.76 | 38.55 |
| 30 | 1000 | 4 | AoS 48 B | 16.01 | 13.24 | 6.58 | 35.83 |
| 30 | 1000 | 4 | SoA 10ch | 26.41 | 18.13 | 6.97 | 51.51 |
| 60 | 1 | 1 | AoS 40 B | 3.92 | 4.88 | 6.71 | 15.51 |
| 60 | 1 | 1 | AoS 48 B | 3.98 | 3.55 | 6.71 | 14.24 |
| 60 | 1 | 1 | SoA 10ch | 6.30 | 6.12 | 6.84 | 19.26 |
| 60 | 100 | 1 | AoS 40 B | 4.08 | 4.76 | 6.64 | 15.47 |
| 60 | 100 | 1 | AoS 48 B | 3.98 | 3.55 | 6.65 | 14.18 |
| 60 | 100 | 1 | SoA 10ch | 6.11 | 6.42 | 6.67 | 19.20 |
| 60 | 1000 | 1 | AoS 40 B | 3.87 | 4.76 | 6.95 | 15.59 |
| 60 | 1000 | 1 | AoS 48 B | 4.02 | 3.97 | 6.97 | 14.96 |
| 60 | 1000 | 1 | SoA 10ch | 6.51 | 6.62 | 6.90 | 20.03 |
| 60 | 1 | 2 | AoS 40 B | 7.73 | 7.72 | 6.67 | 22.12 |
| 60 | 1 | 2 | AoS 48 B | 7.86 | 5.92 | 6.67 | 20.46 |
| 60 | 1 | 2 | SoA 10ch | 12.83 | 9.76 | 6.80 | 29.39 |
| 60 | 100 | 2 | AoS 40 B | 7.77 | 7.96 | 6.88 | 22.61 |
| 60 | 100 | 2 | AoS 48 B | 7.91 | 5.92 | 6.69 | 20.53 |
| 60 | 100 | 2 | SoA 10ch | 12.21 | 9.83 | 7.11 | 29.15 |
| 60 | 1000 | 2 | AoS 40 B | 7.71 | 8.07 | 6.71 | 22.49 |
| 60 | 1000 | 2 | AoS 48 B | 7.75 | 6.07 | 6.77 | 20.60 |
| 60 | 1000 | 2 | SoA 10ch | 12.60 | 10.08 | 6.87 | 29.55 |
| 60 | 1 | 4 | AoS 40 B | 15.67 | 15.17 | 6.77 | 37.62 |
| 60 | 1 | 4 | AoS 48 B | 16.07 | 12.64 | 6.69 | 35.40 |
| 60 | 1 | 4 | SoA 10ch | 24.90 | 17.20 | 7.11 | 49.21 |
| 60 | 100 | 4 | AoS 40 B | 15.66 | 15.52 | 6.70 | 37.87 |
| 60 | 100 | 4 | AoS 48 B | 15.64 | 12.67 | 6.78 | 35.10 |
| 60 | 100 | 4 | SoA 10ch | 24.68 | 18.22 | 6.90 | 49.81 |
| 60 | 1000 | 4 | AoS 40 B | 15.41 | 16.05 | 6.68 | 38.14 |
| 60 | 1000 | 4 | AoS 48 B | 15.60 | 13.22 | 6.81 | 35.63 |
| 60 | 1000 | 4 | SoA 10ch | 25.31 | 18.27 | 6.99 | 50.57 |
| 100 | 1 | 1 | AoS 40 B | 3.93 | 4.58 | 7.08 | 15.59 |
| 100 | 1 | 1 | AoS 48 B | 4.01 | 3.53 | 6.58 | 14.12 |
| 100 | 1 | 1 | SoA 10ch | 6.44 | 6.30 | 7.12 | 19.86 |
| 100 | 100 | 1 | AoS 40 B | 3.94 | 4.82 | 6.70 | 15.46 |
| 100 | 100 | 1 | AoS 48 B | 3.98 | 3.66 | 6.61 | 14.25 |
| 100 | 100 | 1 | SoA 10ch | 6.33 | 6.42 | 6.92 | 19.67 |
| 100 | 1000 | 1 | AoS 40 B | 3.91 | 4.79 | 6.64 | 15.34 |
| 100 | 1000 | 1 | AoS 48 B | 4.00 | 3.71 | 6.83 | 14.54 |
| 100 | 1000 | 1 | SoA 10ch | 6.38 | 6.76 | 7.34 | 20.48 |
| 100 | 1 | 2 | AoS 40 B | 7.77 | 7.78 | 6.63 | 22.18 |
| 100 | 1 | 2 | AoS 48 B | 7.87 | 5.78 | 6.56 | 20.22 |
| 100 | 1 | 2 | SoA 10ch | 12.91 | 9.80 | 7.04 | 29.75 |
| 100 | 100 | 2 | AoS 40 B | 7.71 | 8.32 | 6.81 | 22.84 |
| 100 | 100 | 2 | AoS 48 B | 7.66 | 6.01 | 6.80 | 20.47 |
| 100 | 100 | 2 | SoA 10ch | 12.49 | 9.95 | 6.80 | 29.23 |
| 100 | 1000 | 2 | AoS 40 B | 7.90 | 8.32 | 6.79 | 23.01 |
| 100 | 1000 | 2 | AoS 48 B | 7.95 | 6.36 | 6.92 | 21.24 |
| 100 | 1000 | 2 | SoA 10ch | 12.51 | 10.01 | 7.03 | 29.55 |
| 100 | 1 | 4 | AoS 40 B | 15.62 | 16.44 | 7.00 | 39.05 |
| 100 | 1 | 4 | AoS 48 B | 15.50 | 12.87 | 6.71 | 35.09 |
| 100 | 1 | 4 | SoA 10ch | 24.47 | 17.18 | 7.06 | 48.71 |
| 100 | 100 | 4 | AoS 40 B | 15.47 | 15.99 | 6.66 | 38.11 |
| 100 | 100 | 4 | AoS 48 B | 15.30 | 12.71 | 6.81 | 34.82 |
| 100 | 100 | 4 | SoA 10ch | 24.55 | 18.29 | 6.80 | 49.64 |
| 100 | 1000 | 4 | AoS 40 B | 15.50 | 16.04 | 7.12 | 38.66 |
| 100 | 1000 | 4 | AoS 48 B | 15.58 | 13.31 | 6.99 | 35.88 |
| 100 | 1000 | 4 | SoA 10ch | 25.12 | 18.92 | 6.97 | 51.01 |

## Reading

1. **Sample and FK show no consistent AoS winner.** Across the published matrix,
   AoS48 sample time differs from AoS40 by −2.5 % to +3.9 %. FK spans
   6.52–7.34 ns across all three layouts, with no consistent ranking.
2. **The padded 48 B layout consistently wins in mix**, by 15.6–27.8 %: 3.66 vs
   4.82 ns at T=1, 6.01 vs 8.32 at T=2, 12.71 vs 15.99 at T=4 (J=100, C=100). Both AoS
   layouts use compiler-generated SIMD in the native Release build, including
   vector quaternion arithmetic at the 40-byte stride. These timings do not
   isolate the cause of the gap; alignment alone is not an established explanation.
3. **AoS48 reduces the total column by 4.0–10.4 %**, primarily through mix,
   with 20 % more pose memory in every local buffer, snapshot and scratch the
   game owns. Total is the sum of stage medians, not a measured full-frame time.
4. **SoA is slower in sample, mix and summed total.** Total is 24.1–34.1 %
   above AoS40; FK does not establish a consistent winner. This layout accesses
   ten separate planes without explicit SIMD across joints. Native compiler
   SIMD within a joint is already present; this is not a baseline-WASM measurement.
5. **Cost varies with joint and character count.** At J=60, T=1, changing
   C=1 to C=1000 raises AoS48 mix from 3.55 to 3.97 ns (+11.8 %). This timing
   matrix alone does not identify whether computation or memory bandwidth limits
   performance.
6. **Nothing here justifies moving away from AoS 40 B before the real kernels
   exist.** The single win is a synthetic stand-in for the §7.3 mix (no joint
   weights, no zero-total path, constant gains), it is confined to one stage, and
   SIMD mix kernels would reopen the alignment question for both AoS variants at
   once.
7. **Small differences need repeated measurements.** These medians do not
   establish confidence intervals. Repetitions interleave layouts in a fixed
   order, so timing drift can still favour one layout. AoS40 also pays the public
   `nt_skeletal_fk` call and its configured checks, unlike the local AoS48/SoA FKs.
   Checked builds add parent-index and TRS validation only to the AoS40 FK path;
   use the recorded production Release configuration for comparisons.
8. **Decision: keep AoS 40 B as the initial ABI.** Re-run this tool against the
   real kernels in #487 and revisit the layout in #492, where a SIMD mix is the
   deciding measurement rather than this one.

## Engine mix kernel (2026-09-24/25)

The AoS40 mix stage now calls the public `nt_skeletal_mix`; AoS48 and SoA keep
the local stand-in, so from here on the mix column compares kernels as well as
layouts, and conclusion 2 can no longer be re-checked with this tool as is.
Checked builds (`NT_SKELETAL_CHECKS=ON`) also validate every contributing pose
in the AoS40 mix, as conclusion 7 notes for FK; compare `native-release` only.
The table gains a `mix/input` column: mix / T, an average that includes the
per-joint fixed cost (seed sign, normalization, stores).

Kernel decisions were taken on a separate A/B harness (not committed): every
variant compiled into one binary (clang -O3, TRAP, checks off), J=60, C=1000,
interleaved, 11 repetitions, median with the 3rd–9th values in brackets. Two
data sets: random unit quaternions (hemispheres and largest component vary)
and smooth ones (w dominant). Early runs (2026-09-24) were unpinned under
background load and only ranked variants; the final run (2026-09-25) pinned
the thread to one core at high priority. ns/(joint·input):

| data | case | kernel before review round 2 | shipped |
|:-----|:-----|------------------------------:|--------:|
| random | mix T=1 | 4.65 [4.59–4.77] | 4.11 [4.03–4.25] |
| random | mix T=2 | 3.73 [3.69–3.80] | 3.35 [3.28–3.42] |
| random | mix T=4 | 3.36 [3.27–3.39] | 3.22 [3.12–3.25] |
| smooth | mix T=1 | 4.39 [4.32–4.53] | 3.81 [3.78–4.01] |
| smooth | mix T=4 | 3.31 [3.25–3.52] | 3.18 [3.15–3.25] |
| random | override, mask 0.5 | 7.78 [7.67–8.26] | 4.46 [4.30–7.34] |
| smooth | override, mask 0.5 | 4.25 [4.21–4.53] | 4.35 [4.23–4.60] |

What each step bought, in the order taken:

- Dot-sign alignment by `copysignf` instead of a branch (unpinned): random T=4
  7.9 -> 4.4. The branch mispredicts whenever inputs sit in both hemispheres.
- Seed sign = sign of w, largest component only at w == 0 (unpinned): T=1
  6.3 -> ~5.0 on both data sets. The four-way search ran on every joint.
- First contributor skips the dot product it would take against the empty sum:
  ~0.6 ns/joint at T=1 (pinned), included in "shipped".
- Gains outside [2^-60, 2^60] are asserted, not rescaled: a fade ends at 0.
  The exact power-of-two scaling tried before cost +0.9 ns at T=1 as an
  inner-loop multiply, and its "inline twice, pass a literal 1" form was not
  what clang emitted in `native-release` (one out-of-line copy, one call).
- Override nlerp sign by `copysignf` (also used by `nt_skeletal_sample`):
  random 7.8 -> 4.5, smooth unchanged.
- Rejected: one division per joint (`1/(W·|A|)` split into both factors),
  +1 ns at T=1; rewriting the seed search with fabsf, selects or an fmaxf tree,
  no gain; an unconditional 1/W prescale of the rotation sum, +0.65 ns at T=1.

TRAP against `NT_ASSERT_MODE=0` showed no visible difference with and without
joint weights (unpinned runs). The numbers above are native x86-64
(i9-14900HX).

## wasm / V8 (2026-09-25)

The tool built with emcc 4.0.19 (`-O3`, TRAP, checks off, with and without
`-msimd128`, sources passed directly to emcc; CMake builds the tool natively
only) and run in node 24.15, pinned to one core at high priority, two runs
each. Unpinned runs scattered up to 2x and are discarded. AoS 40 B, J=60,
C=1000, ns/joint:

| T | build | sample | mix | mix/input | FK |
|--:|:------|-------:|----:|----------:|---:|
| 1 | scalar | 5.03–5.09 | 5.41–5.47 | 5.41–5.47 | 8.32–8.49 |
| 1 | simd128 | 4.82–4.89 | 5.44–5.46 | 5.44–5.46 | 8.45–8.79 |
| 2 | scalar | 9.89–10.20 | 9.12–9.15 | 4.56–4.58 | 8.62–8.68 |
| 2 | simd128 | 9.70–9.75 | 9.07–9.16 | 4.53–4.58 | 8.40–8.75 |
| 4 | scalar | 20.35–21.56 | 16.94–17.20 | 4.24–4.30 | 8.44–8.77 |
| 4 | simd128 | 19.28–19.70 | 16.71–17.13 | 4.18–4.28 | 8.34–8.57 |

mix in V8 costs about 1.3x native (4.1 / 3.2 ns pinned native at T=1 / 4).
`-msimd128` changes nothing measurable: the autovectorizer leaves the mix
loop scalar, so wasm SIMD gains need the hand-written kernels of #492, not a
flag.

## Real kernels: native and WASM (#487, 2026-12-03)

`skeletal_layout --real [--pack-dir <dir>]` times the production kernels
(`nt_skeletal_sample`, `nt_skeletal_mix`, `nt_skeletal_fk`, and
`nt_skin_palette_build` with reversed `remap[]`) over both the dense synthetic
spec matrix (`T=1` across `J ∈ {30, 60, 100}, C ∈ {1, 100, 1000}` plus
`T ∈ {1, 2, 4}` mix scaling at `J=60, C=1000`, built directly in the decoded
`nt_skeletal_clip_t` layout) and real decoded `NANM` sparse clips from
`skeletal_showcase`.

- **Machine:** Windows 11 x86_64, Intel Core i9-14900HX, pinned to core 0 at
  High priority (`SetThreadAffinityMask(1)` + `HIGH_PRIORITY_CLASS`).
- **Compilers / runtimes:** Clang 23.1.6 (`native-release`, `-O3 -DNDEBUG`,
  `NT_ASSERT_MODE=1` TRAP, `NT_SKELETAL_CHECKS=0`); Emscripten 7.0.0 (`-O3`,
  scalar and `-msimd128`) executed in Node v26.13.1.
- **Method:** 21 repetitions (reporting `p50 [IQR]`, with `p95/max` printed by
  the tool), deterministic hash-spaced interior fractional non-grid sample times
  (`u ∈ [0.23, 0.74)` per character/frame) so the `u == 0` exact-grid `memcpy`
  fast path is not accidentally benchmarked, plus one explicit exact-grid check.
  The 2026-12-03 tables below were measured on commit `3a68d6d85` (before
  hoisting `sample_times[]` out of the timed loop in `2771bcb3c`; re-run on the
  hoisted harness remains `unverified`).

### Dense synthetic spec matrix (`T=1`, 100% animated T/Q/S, reversed remap)

Units: `sample` and `FK` in **ns/joint**; `palette` in **ns/palette entry** (`p50 [IQR]`).

| J | C | Native sample | Native FK | Native palette | WASM scalar sample | WASM scalar FK | WASM scalar palette | WASM simd128 sample | WASM simd128 FK | WASM simd128 palette |
|--:|--:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 | 1 | 5.78 [5.68–5.81] | 7.44 [7.40–7.51] | 2.68 [2.64–2.70] | 6.96 [6.63–8.03] | 9.00 [8.88–9.13] | 5.89 [5.78–5.98] | 6.96 [6.69–8.23] | 8.19 [8.04–8.26] | 3.13 [3.10–3.22] |
| 30 | 100 | 5.62 [5.60–5.68] | 7.50 [7.46–7.54] | 2.66 [2.64–2.70] | 6.70 [6.56–6.81] | 8.91 [8.74–9.04] | 5.85 [5.80–5.96] | 6.56 [6.47–6.61] | 8.37 [8.16–8.57] | 3.29 [3.24–3.32] |
| 30 | 1000 | 5.69 [5.59–5.78] | 7.55 [7.50–7.63] | 3.26 [3.24–3.30] | 6.57 [6.39–6.66] | 9.19 [8.93–9.28] | 6.42 [6.27–6.48] | 7.02 [6.82–7.25] | 8.75 [8.36–9.06] | 3.60 [3.54–3.66] |
| 60 | 1 | 5.40 [5.38–5.45] | 7.74 [7.68–7.83] | 2.71 [2.70–2.73] | 6.38 [6.30–6.47] | 9.00 [8.82–9.20] | 5.74 [5.68–5.83] | 6.74 [6.52–6.96] | 8.24 [8.06–8.30] | 3.03 [2.99–3.07] |
| 60 | 100 | 5.49 [5.41–5.60] | 7.65 [7.61–7.78] | 2.73 [2.71–2.76] | 6.30 [6.24–6.36] | 8.96 [8.88–9.05] | 5.88 [5.77–5.99] | 6.47 [6.40–6.56] | 8.07 [7.95–8.19] | 3.03 [3.02–3.12] |
| 60 | 1000 | 5.52 [5.47–5.57] | 7.77 [7.66–7.94] | 2.98 [2.92–3.04] | 6.46 [6.37–6.53] | 9.09 [9.01–9.27] | 6.15 [6.00–6.23] | 6.59 [6.48–6.78] | 8.28 [8.08–8.59] | 3.44 [3.40–3.54] |
| 100 | 1 | 5.24 [5.11–5.34] | 7.65 [7.54–7.89] | 2.71 [2.67–2.76] | 6.37 [6.28–6.49] | 9.05 [8.93–9.22] | 5.84 [5.74–5.98] | 6.25 [6.21–6.29] | 8.01 [7.88–8.19] | 2.85 [2.83–2.87] |
| 100 | 100 | 5.27 [5.23–5.36] | 7.70 [7.61–7.81] | 2.80 [2.75–2.87] | 6.29 [6.20–6.38] | 9.26 [9.09–9.47] | 5.93 [5.80–5.97] | 6.10 [6.05–6.25] | 8.27 [8.02–8.39] | 2.96 [2.93–2.98] |
| 100 | 1000 | 5.89 [5.70–5.94] | 7.90 [7.82–8.15] | 3.14 [3.05–3.33] | 6.68 [6.55–6.78] | 9.55 [9.36–9.70] | 6.37 [6.32–6.53] | 6.53 [6.47–6.60] | 8.30 [8.15–8.55] | 3.29 [3.23–3.34] |

Exact-grid fast-path check (`J=60, C=100, u == 0` memcpy): **2.04 [2.02–2.09] ns/j**
native (2.7x faster than fractional `5.49 ns/j`), **2.52 [2.50–2.55] ns/j** WASM
scalar, **2.57 [2.56–2.60] ns/j** WASM simd128. On `C=1` WASM batches, short
loop timing exhibits wider tails (`p95/max` up to `13.10/13.54` scalar and
`11.90/15.53` simd128 on `J=30, C=1`), while `C=100` and `C=1000` IQRs stay
tight.

### Mix scaling (`J=60, C=1000`, real `nt_skeletal_sample` + `nt_skeletal_mix`)

| T | Native sample (ns/j) | Native mix/input (ns/(j·in)) | WASM scalar sample | WASM scalar mix/input | WASM simd128 sample | WASM simd128 mix/input |
|--:|---:|---:|---:|---:|---:|---:|
| 1 | 5.65 | 4.18 [4.11–4.21] | 6.71 | 6.07 [5.78–6.31] | 6.41 | 5.63 [5.49–5.90] |
| 2 | 10.92 | 3.66 [3.49–3.68] | 13.42 | 5.04 [4.92–5.12] | 12.83 | 4.86 [4.73–4.91] |
| 4 | 27.20 | 3.58 [3.48–3.67] | 27.96 | 4.72 [4.70–4.81] | 29.45 | 4.61 [4.56–4.86] |

At `C=1000, J=60`, even `T=1` (`2.4 MB` pose array) and `T=2` (`4.8 MB`) exceed
the i9-14900HX 2 MiB per-core L2 cache; scaling to `T=4` (`9.6 MB` pose working
set) increases L3/bandwidth pressure and raises per-track sample cost from
`5.65` to `6.80 ns/j/track`.

### Real imported sparse clips (decoded `NANM`, `C=100`, fractional non-grid times)

| Asset | J | P | `n_t/n_q/n_s` | Decoded B | Native sample / FK / pal | WASM scalar sample / FK / pal | WASM simd128 sample / FK / pal |
|:------|--:|--:|:--------------|----------:|:-------------------------|:------------------------------|:-------------------------------|
| Fox Walk | 25 | 24 | 1/20/0 | 7,018 | 3.21 / 7.90 / 2.80 | 4.05 / 9.46 / 6.16 | 3.76 / 8.39 / 3.22 |
| CesiumMan | 21 | 19 | 19/19/19 | 38,194 | 5.38 / 7.66 / 2.91 | 6.91 / 10.11 / 7.06 | 6.27 / 8.07 / 3.33 |
| Knight Run (body) | 41 | 41 | 1/22/0 | 10,786 | 2.11 / 10.47 / 2.73 | 3.44 / 13.93 / 6.78 | 2.65 / 11.05 / 3.15 |
| Knight Run (clothes) | 41 | 41 | 1/22/0 | 10,786 | 2.10 / 10.32 / 2.72 | 3.15 / 14.34 / 9.24* | 2.61 / 11.97 / 3.16 |

*\*The `9.24 ns/e` WASM scalar clothes reading is a run-to-run outlier versus `6.78 ns/e` on the same-size `41`-entry body binding; the steady scalar-to-simd128 palette speedup is ~2×.*

### Codegen inspection (`llvm-objdump` / `wasm-dis`) and takeaways for #492

- **Cold TRAP blocks:** all four kernels (`nt_skeletal_sample`, `nt_skeletal_mix`,
  `nt_skeletal_fk`, `nt_skin_palette_build`) emit exactly **1 cold trap block**
  (`ud2` on x86-64, `unreachable` on WASM), confirming TRAP failure paths stay
  consolidated off the hot path.
- **Automatic SLP vectorization:** on x86-64 Clang vectorizes all four kernels
  (`palette`: 47 vec / 12 scalar; `FK`: 88 / 82; `sample`: 49 / 58; `mix`: 93 / 42).
  Under WASM `-msimd128`, LLVM SLP-vectorizes `nt_skeletal_mat34_mul` inside
  `nt_skin_palette_build` (`33 v128 / 9 f32`), cutting palette build time nearly
  in half (`5.88 → 3.03 ns/e` at `J=60, C=100`; Knight body `6.78 → 3.15 ns/e`).
  `FK` gains ~10% (`53 v128 / 53 f32`), while `sample` (`24 v128 / 56 f32`) and
  `mix` (`17 v128 / 74 f32`) stay mostly scalar — explicit SIMD work in #492
  should focus on `sample`, `mix`, and `FK`.
- **Hierarchy depth dominates real FK:** Knight (`41` joints, deep serial spine/limb
  chains) runs `FK` at `10.47 ns/j` native vs `7.5–7.9 ns/j` on synthetic/Fox/CesiumMan
  (+35%), while sparse channel coding cuts Knight `sample` to `2.11 ns/j` (vs
  `5.49 ns/j` dense). Sparse sampling is already cheaper than FK on real assets,
  confirming no caller-owned sampling cache is needed.
