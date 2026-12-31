# Engine Principle Catalog

The measurable form of the engine's philosophy for lens 1 of the review. Each principle
below is stated as a **checkable rule** (not a vibe), with the exact AGENTS.md / spec
clause to cite, a default severity, the path scope where it applies, and a
compliant (✅) vs violating (❌) example. A finding on this axis MUST cite the rule it
breaks — "feels un-idiomatic" without a catalog rule is not a finding.

Precedence: a documented engine rule overrides generic C/SOLID advice. Where AGENTS.md
endorses something a generic linter would flag (big `#define` caps, long functions
grouped by `// #region`, error returns as public API contract), **suppress the generic
smell**. Skip anything clang-format / clang-tidy / the size tracker already enforces.

## Table of contents

1. No heap in hot path
2. Fail early — NT_ASSERT, never assert-as-error, never side-effects-in-assert
3. Explicit over implicit
4. Runtime simplicity — no parsers, builder does heavy work
5. Tiny size
6. Platform abstraction
7. Data-oriented where useful (scoped)
8. Engine/game boundary
9. Module composition, not monoliths
10. Spec is source of truth
11. Comments: short WHY only
12. No gold-plating / speculative generality
13. EM_JS_DEPS covers every referenced JS runtime helper
14. Cache identity is exact, or hashed whole — never a linear fold
15. No ceremony — code that serves other new code

---

## 1. No heap in hot path — P0

**Rule:** flag `malloc` / `calloc` / `realloc` / `free` / `aligned_alloc` / any container
that reallocs, introduced in a hot-path function: frame loop, fixed update, render-item
generation, batching, per-frame resource resolve, dense SoA/ECS iteration.
**Cite:** AGENTS.md §"Engine principles" (No heap in hot path).
**Scope:** `engine/render*`, `engine/renderers/`, `engine/sort/`, per-frame paths, ECS iteration. **Inverted in the builder** — heap is fine offline (see §4).
✅ frame-scratch allocator, preallocated storage sized by a `#define` cap.
❌ `NtDrawItem *items = malloc(n * sizeof *items);` inside the render-item build loop.

## 2. Fail early — NT_ASSERT correctness — P0

**Rule:** three distinct violations, all P0:
(a) an **error code silently swallows** an invariant breach or broken data that indicates a bug (instead of `NT_ASSERT`);
(b) `assert()` (plain C assert) used for error handling — it vanishes under `NDEBUG`;
(c) a **side effect lives inside `NT_ASSERT(...)`** — assertion expressions must only check invariants, never mutate state.
**Cite:** AGENTS.md §"Asserts and errors".
**Scope:** all runtime code. FULL and TRAP are the only supported modes; a failed assertion never continues. Bounds assertions are valid for programmer invariants. Untrusted/runtime input (parsers, network, pack data) and documented recoverable outcomes need a hard guard.
✅ `NT_ASSERT(slot < cap); arr[slot] = v;` (check and use separate) · error return `NULL` for "resource not found" (documented API contract).
❌ `NT_ASSERT(arr[i++] == expected);` (mutates state while checking an invariant) · `if (bad_data) return NT_ERR;` where bad_data means a builder bug (should assert).

## 3. Explicit over implicit — P1/P2

**Rule:** flag hidden behavior a caller cannot see at the call site: a silent fallback that
masks a failure, a hidden global/singleton mutated as a side effect, implicit type/format
conversion, "magic" that runs without the game asking. P1 if it changes behavior silently;
P2 if it only obscures.
**Cite:** AGENTS.md §"Engine principles" (Explicit over implicit) / docs/spec/core/principles.md.
**Scope:** all engine code.
✅ game calls `nt_render_pass_begin(...)` explicitly; order is game code.
❌ a renderer that auto-inserts a sort pass "for convenience" when the game didn't request it.

## 4. Runtime simplicity — no parsers, builder does heavy work — P1

**Rule:** flag source-format import / parsing / heavy validation added to the **runtime**.
The builder does heavy work offline; the runtime loads packs, checks magic/version/type,
and resolves. Heavy validation belongs in the builder (as `NT_BUILD_ASSERT`), not runtime.
**Cite:** AGENTS.md §"Engine principles" (Prebuilt assets).
**Scope:** runtime = `engine/`; builder = `tools/builder/` (opposite rule — validate hard there).
✅ builder bakes glyph geometry; runtime reads the baked blob.
❌ runtime linking a TTF/PNG parser to import a source asset on load.

## 5. Tiny size — P1

**Rule:** flag new heavyweight dependencies, `<stdio.h>`/printf-family, or format libraries
pulled into the **runtime** binary; large static tables that could be built offline. Binary
size is tracked per PR — a review flags size-principle violations the tracker can't attribute
(e.g. a new TU that will grow once used). Do not flag a measured size increase that keeps
logic concise and clear (e.g. passing small plain-value structs by value rather than unpacking
into scalars) or removes per-call work from a hot path: clear logic and hot-path performance
both outrank size.
**Cite:** AGENTS.md §"Engine principles" (Keep it simple and small).
**Scope:** runtime `engine/`, examples shipped to web.
✅ compile-time table generated by the builder, `#if`-gated debug tools.
❌ pulling in a general-purpose JSON/regex lib for a runtime feature.

## 6. Platform abstraction — P1

**Rule:** flag a module calling a browser / OS / GL API directly instead of going through
the engine wrapper (`engine/platform/`, `engine/window/`, `engine/graphics/`, `engine/fs/`,
`engine/http/`, `engine/time/`).
**Cite:** AGENTS.md §"Engine principles" (Platform abstraction).
**Scope:** every module except the wrapper that owns the platform call.
✅ `nt_time_now()` in a system.
❌ `emscripten_get_now()` / raw `glBindBuffer` called from `engine/ui/`.

## 7. Data-oriented where useful — P2 (scoped)

**Rule:** renderer and components should be SoA, dense iteration, typed handles. But this is
**scoped** — input, window, and app are deliberately simple structs; do NOT flag them for
"not being data-oriented". Flag the reverse: an AoS/pointer-chasing pattern added to the
renderer or a dense component storage.
**Cite:** AGENTS.md §"Engine principles" (Data-oriented … Not everything).
**Scope:** `engine/render*`, component storages ONLY.
✅ `NtTransform` stored SoA, iterated densely.
❌ `struct Sprite { Sprite *next; ... }` linked list walked per frame in the renderer.

## 8. Engine/game boundary — P1

**Rule:** flag game responsibility leaking into the engine, or vice versa. Engine owns
platform/memory/entities/resources/GPU-backend/render-primitives/input/audio. Game owns
gameplay, system order, render passes, sort/batch policy, level logic, content organization.
**Cite:** docs/spec/core/principles.md §"Engine/Game Boundary" (strict) + AGENTS.md §"Engine principles".
**Scope:** all engine code.
✅ engine exposes sort keys; the game picks the sort policy per pass.
❌ engine hardcoding a render-pass order or a gameplay-specific batching choice.

## 9. Module composition, not monoliths — P1

**Rule:** flag a monolithic subsystem where the spec wants composable modules; flag a module
reaching into another's internals instead of its interface; flag a real impl linked where a
stub/interface belongs (breaks the interface/impl composition — CI has loud-link gates, but
architectural leaks that pass the gate are still findings).
**Cite:** AGENTS.md §"Engine principles" (no monolithic subsystems) + the module-composition convention.
**Scope:** `engine/`, `CMakeLists.txt`, interface/stub/impl targets.
✅ module links the header-only `nt_X_interface`; the exe links real or stub.
❌ `nt_gfx_stub` transitively pulling in a real impl, or a module `#include`-ing another's private header.

## 10. Spec is source of truth — P1

**Rule:** flag code that diverges from the relevant `docs/spec/` chapter **without the
divergence being explicitly flagged** in the change (AGENTS.md forbids silently "normalizing"
behavior by guessing). A flagged, justified deviation is fine; a silent one is a finding.
**Cite:** AGENTS.md §"Read before changing" + the specific `docs/spec/` chapter.
**Scope:** all engine code with a corresponding spec chapter.
✅ "Deviates from docs/spec/assets/resource.md, Resource step, because …" in the PR/commit.
❌ a step creates assets before it releases, where the chapter says release comes first — with no note.

## 11. Comments: short WHY only — P2

**Rule:** flag multi-paragraph comments, historical narrative ("pre-fix X was Y, commit
abc123 moved it…"), Phase/REVIEW/CHUNK tags, commit SHAs, PR/issue numbers, or "what changed"
narratives in source. WHY-invariants and short safety notes are correct and must NOT be flagged.
**Cite:** AGENTS.md §"Code and design" (Comments: short WHY only).
**Scope:** all source. (clang-tidy does not catch this — it is a real review lens, but low severity.)
✅ `// Direct-map avoids hash-table realloc in hot path.`
❌ a 6-line comment narrating the three commits that shaped the function.

## 12. No gold-plating / speculative generality — P2

**Rule:** flag abstraction added for imagined future needs, defensive copies, or universal
machinery where a concrete implementation suffices ("if a decision can be deferred without
loss of base architecture — it is deferred"). Do NOT demand rigor absent from the rest of the
codebase.
**Cite:** docs/spec/core/principles.md §"Simplicity Over Universality" + AGENTS.md §"Engine principles" (Keep it simple).
**Scope:** all engine code.
✅ a concrete function that does exactly what's needed now.
❌ a plugin registry / callback-vtable layer for a feature with a single call site.

## 13. EM_JS_DEPS covers every referenced JS runtime helper — P1/P2

**Rule:** every JS runtime helper referenced inside an `EM_JS`/`EM_ASM` body (`UTF8ToString`,
`stringToNewUTF8`, `lengthBytesUTF8`, `wasmExports['x']`, …) must be declared by name in that
TU's `EM_JS_DEPS`. A helper alive only through another dep's transitive `__deps` is an
emscripten implementation detail, not a guarantee — it breaks silently in Closure wasm-release
on an emsdk upgrade or a deps refactor, invisible to wasm-debug and native builds. P1 if no
declared dep pulls the helper today (release is broken now); P2 if it currently survives
transitively (latent).
**Cite:** docs/build.md §"Checks" (EM_JS_DEPS gate) + `scripts/check_emjs_deps.sh` header.
**Scope:** `engine/*/web/`, any TU with `EM_JS`/`EM_ASM`.
✅ `EM_JS_DEPS(nt_http_web, "$UTF8ToString")` and the body uses exactly that helper.
❌ body calls `lengthBytesUTF8(text)` while `EM_JS_DEPS` lists only `$stringToNewUTF8,$UTF8ToString`.

## 14. Cache identity is exact, or hashed whole — never a linear fold — P0/P1

**Rule:** a cache that hands back a GPU object (pipeline, vertex input, sampler) by key must
derive that key either bit-exact (packed lanes with `_Static_assert`ed widths, every input
range-asserted before packing) or as one `nt_hash64` over the whole canonical identity struct.
Flag any `handle * K + field` / `h = h*K + small_int` chain used as identity: nested folds give
the handle and some state lane the same coefficient, so `(p, field)` and `(p+1, field-1)` collide
exactly, and pool handles are sequential, so the second resource silently draws with the first
one's object as the common case. P0 when the key gates a pipeline/program;
P1 for other caches. Also flag a new cache key without a neighbour test (consecutive handles ×
one-step change of each field → all keys distinct).
**Cite:** AGENTS.md §"Code and design" (Cache identity) + docs/spec/render/architecture.md §"Cache identity".
**Scope:** `engine/renderers/`, `engine/graphics/`, `engine/material/`, any `*_cache_find`.
✅ `key = pipeline_key(desc)` (program handle + padding-free render state, compared as bytes, nt_gfx.c); `key |= (1ULL | location << 1) << (si * 5)` with static asserts.
❌ `key = program.id * 0x9E3779B97F4A7C15ULL + render_state_hash` compared with `==` on a hit.

## 15. No ceremony — code that serves other new code — P2

**Rule:** flag code whose only consumer is other code introduced by the same branch: a return
value every caller must branch on identically, a test hook compiled into production code, a
second field that is written and cleared together with an existing one, a public API / backend
hook / stub entry added only so another new piece can be checked, a `NT_TEST_ACCESS` copy of a
replaced code path, a guard for a scenario no engine path produces. For each one ask whether
existing state, an existing assert, or an existing skip path already covers the need, and whether
the branch that needs it is reachable at all. Review rounds are where this accumulates: an
"untested branch" finding gets a hook instead of the question whether the branch is reachable —
report the unreachable branch, not the missing coverage. Do NOT flag error returns that a public
API contract promises, or hooks the fake backend provides.
**Cite:** AGENTS.md §"No ceremony" + §"Engine principles" (Keep it simple).
**Scope:** all engine code and test helpers.
✅ draw skips on "set failed" inside gfx, the caller just calls `apply`.
❌ `bool apply` + five callers copying a "skip the draw" block + a production hook to force `false`.
