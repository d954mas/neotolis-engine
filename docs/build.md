# Building, checks and troubleshooting

Operational reference for developers and agents. Shared working rules live in
[AGENTS.md](../AGENTS.md); engine behavior lives in the [specification](spec/index.md).
Update this file when build commands or configuration change.

## Setup

The runtime targets WASM through Emscripten; the builder is native. Engine code
uses C17 for compiler and toolchain compatibility. Prerequisites and the explicit
baseline/SIMD/paired build modes are in [README.md](../README.md#prerequisites).

On Windows use Git Bash / MSYS for `scripts/*.sh`; the system `bash.exe` may
launch WSL, which is not the supported shell for this Windows build.

```bash
git lfs pull
python scripts/setup_toolchain.py
source scripts/lib/toolchain.sh
cmake --preset native-debug
cmake --preset native-release
cmake --preset wasm-debug
cmake --preset wasm-release
bash scripts/check.sh
```

`source scripts/lib/toolchain.sh` again in every new shell that runs `cmake`
by hand; the check scripts source it themselves. LFS checkout is required:
asset pointer files are not usable example assets or benchmark inputs.

### Pinned toolchain

Local checks and every CI job use one set of tool versions, all in
`.toolchain-versions`: LLVM (clang, clang++, lld, clang-format, clang-tidy,
clangd), CMake and Ninja by exact version with the SHA-256 of each release
archive, the Emscripten SDK by its emsdk release tag, Python by minor and Node
by major version (their patch level follows the installer or the runner's
toolcache).

- **Install:** `python scripts/setup_toolchain.py [llvm] [build] [emsdk]`
  installs LLVM, CMake plus Ninja, and emsdk (default: all) into
  `~/.neotolis/toolchain/<tool>-<version>/` (`%USERPROFILE%` on Windows). Every
  checkout and worktree shares those directories, and branches with different
  pins coexist in them. CI runs the same script. Native presets select clang,
  clang++ and the linker through `cmake/nt_llvm_toolchain.cmake`; the system or
  image compiler is never used.
- **Enforcement:** `cmake/nt_toolchain_check.cmake` fails the configure unless
  CMake, Ninja and the compiler (Emscripten for wasm trees) are the pinned
  versions. `.toolchain-versions` is a configure dependency, so after a version
  bump the next build of any tree stops there: reconfigure it with
  `cmake --preset <name> --fresh`. The trees the checks own (`tidy-ci`,
  `submodule-test`, the diagnostics matrix) start from scratch by themselves
  when they are older than `.toolchain-versions`.
- **Python and Node:** install them yourself (Windows: the python.org and
  nodejs.org installers; Linux: the distro packages, deadsnakes or
  `uv python install`, NodeSource or nvm); check.sh rejects other versions.
  `setup_toolchain.py` needs Python 3.14 for `compression.zstd`. PATH Node runs
  every wasm test, Playwright and the push checks; configure wasm trees with
  plain `cmake --preset`, not `emcmake`, which would substitute emsdk's Node.
- **Editors:** point clangd at `~/.neotolis/toolchain/llvm-<version>/bin/clangd`
  so editor diagnostics match the pinned clang-tidy.

CI runs on explicit runner images (`ubuntu-26.04`, `windows-2025-vs2026`), never
`*-latest`: the image still provides glibc, libstdc++ and the GCC crt objects
on Linux, the MSVC STL and Windows SDK, Mesa, and the apt tools wabt, ffmpeg
and ccache. Move to a new image in its own change.

Bumping a version is one change to `.toolchain-versions` (new SHA-256 values
from the release archives), a whole-tree reformat commit when clang-format
changes, and a green full CI graph.

Link flags an engine module needs to work sit on that module's link interface,
so a game that adds the engine as a subdirectory gets them too: `nt_app` pins
the minimum browsers, `nt_gfx` selects WebGL2 (and `NT_GFX_WEB_GL_DEBUG`'s GL
checks), `nt_basisu_transcoder` links libc++. Build policy (Closure, the
allocator, SIMD, assertions) stays in the top-level `CMakeLists.txt` and is the
game's choice.

The minimum browsers are the ones Emscripten writes the JS loader for: Chrome
85, Firefox 79, Safari 15.0 (`MIN_*_VERSION`), the oldest Emscripten supports.
Safari 15.0 is also the first with WebGL2. Raising them is a deliberate change:
Emscripten then drops fallbacks, and old browsers stop loading the game.

### Example packs

Native example builds generate packs through `cmake/nt_example_packs.cmake`.
WASM builds copy packs produced by a native build; build native first. Missing
packs cause an explicit WASM build failure.

The first Sponza encode can take hours. To defer it, configure native builds
with `-DNT_SKIP_EXAMPLE_PACKS=sponza`; this cache setting persists. Reset it with
`-DNT_SKIP_EXAMPLE_PACKS=` when Sponza is needed. Warm encodes reuse
`build/examples/*/_cache`. Generated `examples/*/generated/*.h` and
`tools/*/generated/*.h` are deterministic tracked output; commit refreshed copies when a pack build reveals
they were stale.

Every native build runs each example's pack builder; it exits at once while
`<pack dir>/build_record.txt` is current. A new `build_packs.c` follows the
builder spec, "Build record"; its `nt_example_packs` call names
`GENERATED_DIR`, whose headers become build byproducts, so code that includes
them recompiles in the same build. Another target that includes them (a test,
`browser_smoke`) adds `add_dependencies(<target> <name>_pack_build)`, so
building it alone also runs that pack build; `ninja -t missingdeps` lists a
forgotten one. A header that appears or disappears reruns CMake once (globbed
byproduct list). A byproduct is deleted by
`cmake --build --target clean`; the next native build writes the tracked
headers again. A file added where an asset lookup would now find it first does
not rebuild packs (lookup misses are not recorded). Skipped examples do not
rebuild packs. WASM still requires a native build after asset edits.

## Build options

Configure the engine with `-D` cache values, not just preprocessor defines on the
final executable. Numeric feature definitions propagate through module targets.
[CMakeLists.txt](../CMakeLists.txt) defines defaults and
[CMakePresets.json](../CMakePresets.json) defines preset overrides. This table
covers the common options; module specs own detailed ON/OFF behavior.

Optional features and diagnostics have fixed CMake defaults, independent of
build type, include order, or unrelated features. Presets select their values explicitly;
headers require the definitions exported by their module targets. Reconfigure
older build directories with a preset or explicit values: empty `NT_ASSERT_MODE`
is no longer a valid configuration.

| Option | Plain CMake default | Preset/usage notes |
|---|---|---|
| `NT_STATIC_CRT` | ON | Static release CRT on Windows; OFF inherits the embedding application's CRT. |
| `NT_BUILD_TESTS` | ON | `native-release` OFF; `native-release-test` ON. |
| `NT_ASSERT_MODE` | 1 (TRAP) | Debug and release-test presets select FULL (2); production Release presets select TRAP (1). OFF (0) is rejected. |
| `NT_SKELETAL_CHECKS` | OFF | Expensive skeletal numerical checks (finite TRS values, unit quaternions). Cheap pointer, index, count and capacity assertions remain independent of this flag, including inside joint/palette loops. Debug/release-test presets select ON; production Release selects OFF. Explicit ON enables checks in any build type. |
| `NT_LOG_MIN_LEVEL` | 0 (INFO) | Debug/release-test 0; production Release 1 (WARN). Also 2 ERROR, 3 NONE. |
| `NT_RESOURCE_TIMING_ENABLED` | OFF | Debug/release-test ON; production Release OFF. |
| `NT_UI_TIMING_ENABLED` | OFF | Debug/release-test ON; production Release OFF. |
| `NT_GFX_GPU_TIMING_ENABLED` | OFF | Debug/release-test ON; production Release OFF. |
| `NT_GFX_CAPTURE_ENABLED` | OFF | Bounded gfx command capture. Debug/release-test ON; production Release OFF. Recording is opt-in at runtime. Ticks and all gfx counters exist in every build. Requires `NT_HASH_LABELS` (configure error otherwise). |
| `NT_HASH_LABELS` | OFF | Hash-to-string debug registry: each `nt_hash*_str` call takes a spinlock and keeps a heap copy of each new string, so capture text and devapi tags print names instead of hashes (Frame Inspector reads names from the capture text, whatever its own build). Required by `NT_GFX_CAPTURE_ENABLED`. Debug/release-test ON; production Release OFF. |
| `NT_GFX_MAX_VERTEX_STREAMS` | 8 | Frame vertex streams the game can size, 1-32. Sizes `nt_gfx_desc_t.frame_capacity` and the per-stream vertex inputs a mesh can own; budget `max_vertex_inputs` with [render architecture, Vertex inputs](spec/render/architecture.md#vertex-inputs) (Mesh vertex inputs). |
| `NT_UI_CHECKS` | OFF | The duplicate-key scan in combo lists, and the check that a scroll's own id is not stepped or blocked as a widget (a state probe per step or block). Debug/release-test ON; production Release OFF. Independent of inspector and assert mode; ordinary pointer, index and capacity assertions remain active when this flag is OFF. |
| `NT_UI_DEBUG_TOOLS` | OFF | Debug/release-test ON; production Release OFF. |
| `NT_LOG_RING_ENABLED`, `NT_METRICS_ENABLED`, `NT_INTROSPECT_ENABLED` | OFF | Independent options. Debug/release-test presets select ON; production Release selects OFF. |
| `NT_INTROSPECT_WRITE_ENABLED` | OFF | Debug/release-test presets select ON; production Release selects OFF. |
| `NT_GFX_NATIVE_GL_DEBUG` | OFF | Requests a native GL debug context and installs the KHR_debug callback when available. `native-debug` selects ON; native Release presets select OFF. Can be enabled explicitly in Release. |
| `NT_GFX_WEB_GL_DEBUG` | OFF | Opt-in Emscripten GL parameter checks and per-call logging. |
| `NT_WASM_CLOSURE` | OFF | `wasm-release` selects ON; `wasm-debug` selects OFF. Set explicitly to test either value with any build type. |
| `NT_HTTP_CURL` | OFF | Native presets select ON. Plain CMake and subproject builds require explicit ON for the libcurl backend; OFF uses the HTTP stub. CA sources follow the curl configuration; the engine does not override them. See [Linux OpenSSL CA cache](#linux-openssl-ca-cache). |
| `NT_HTTP_WEBSOCKETS` | OFF | Effective only when `NT_HTTP_CURL=ON` and Neotolis configures the vendored `CURL::libcurl`; otherwise configuration reports that it is ignored. ON keeps only HTTP(S) and WS(S), then publishes the global `NT_HTTP_WEBSOCKETS` property for consumers after `add_subdirectory(<engine>)`. A pre-provided curl target remains consumer-owned. |
| `NT_HYBRID_HPG` | ON | Windows hybrid-GPU preference hint; per-app Windows graphics preferences override it. |
| `NT_INPUT_MAX_GAMEPADS` | 0 | Gamepad slots in the public input frame, 0–32; 0 builds no gamepad code. All input and UI consumers inherit the layout from the engine target. |
| `NT_FONT_EMBOLDEN_ENABLED` | OFF | Explicit opt-in, including Debug. |
| `NT_UI_CLAY_DEBUG_VIEW` | OFF | Explicit opt-in, independent of the Neotolis inspector. |
| `NT_DEVAPI_ENABLED` | OFF | Group switches are dormant while the master gate is OFF. |
| `NT_DEVAPI_GROUP_GFX` | OFF | Gfx command recording over DevAPI (`gfx.*`); requires `NT_GFX_CAPTURE_ENABLED`. Ring sizes are compile definitions `NT_DEVAPI_GFX_RING_RECORDS` (default 163840 records, ~16 MiB) and `NT_DEVAPI_GFX_RING_FRAMES` (default 256), set through `CMAKE_C_FLAGS`, not CMake options; see [Gfx frame recording](spec/debug/logging-errors-debugging.md#gfx-frame-recording-devapi-gfx). |
| `NT_SKIP_EXAMPLE_PACKS` | Empty | Example pack generation to skip, such as `sponza`. |
| `NT_BASISU_HAS_ETC1S` | ON | Basis ETC1S: the builder emits it, the runtime decodes it. See [Basis Universal admission](#basis-universal-admission). |
| `NT_BASISU_HAS_UASTC` | ON | Basis UASTC LDR, same contract. Both codecs OFF is a configure error. |
| `NT_BASISU_HAS_ETC2` | ON | Basis textures may transcode to ETC2 RGB8/RGBA8. OFF makes a UASTC blob fall through to RGBA8 on ETC2-only devices. |
| `NT_BASISU_HAS_BC7` | ON | Basis textures may transcode to BC7. |
| `NT_BASISU_HAS_ASTC` | ON | Basis textures may transcode to ASTC 4x4. RGBA8 is always available. |

Contracts and less common options:

- [Log/assert policy, measurement producers and DevAPI group options](spec/debug/logging-errors-debugging.md).
- [Resource measurements and resident bytes](spec/assets/resource.md#optional-measurements-and-resident-bytes).
- [Font synthesis and rich markup](spec/ui/rich-text.md), [Clay debug view](spec/ui/nt-ui.md).
- [WASM build variants](../README.md#wasm-builds).

### Linux OpenSSL CA cache

The `native-release-linux-openssl` preset explicitly selects OpenSSL,
`CURL_CA_PATH=none` and `CURL_CA_FALLBACK=ON` for the vendored curl:

```bash
cmake --preset native-release-linux-openssl
cmake --build --preset native-release-linux-openssl
```

A game embedding the engine selects these same cache values in its own
Linux/OpenSSL preset or toolchain before configuring the engine. Other presets
and consumer-provided `CURL::libcurl` targets retain their own CA configuration.
The engine does not infer the TLS backend or migrate existing curl cache values.

Without a CA directory, curl caches the parsed CA store on the multi handle
from the first TLS connection until its 24-hour cache timeout or
`nt_http_shutdown`. The CA bundle is auto-detected at configure time. If no
bundle is found, the explicit fallback uses OpenSSL's default CA paths.
A binary run on a host missing its configured bundle fails certificate checks;
with a bundle, certificates present only in `/etc/ssl/certs` are not trusted.
Include private CAs in the selected bundle, or explicitly configure
`-DCURL_CA_PATH=<dir>` and accept that a CA directory disables this cache.

Use the preset's separate build directory, or explicitly reconfigure an older
build with `-DCURL_CA_PATH=none -DCURL_CA_FALLBACK=ON`. When switching that build
to a non-OpenSSL backend, explicitly set `-DCURL_CA_FALLBACK=OFF` and its intended
CA sources; selecting a different backend does not clear CMake cache values.

### Basis Universal admission

The five `NT_BASISU_HAS_*` options are one set; both codecs OFF is a
configure error, because a build without Basis textures links
`nt_basisu_transcoder_stub` instead of shrinking the set. The root
`CMakeLists.txt` delivers them as 0/1 definitions on `nt_shared`, which the
builder, the transcoder and `nt_gfx` link, so one configure always agrees
with itself: the builder asserts a texture's codec
before its cache lookup, `nt_basisu_info` asserts that a blob's codec is
compiled in, and the activator's selector never picks a target outside the set.
Transcoding takes the info `nt_basisu_info` returned for the same blob in this
build. The activator's selector skips excluded targets
([runtime formats](spec/assets/runtime-formats.md#texture-activation-ttex)).

The runtime library `nt_basisu_transcoder` compiles only the admitted decoders
and the ETC1S→X tables of the admitted targets (UASTC→X does not use the
tables those flags gate) on every platform, through the local patch described
in [deps/basisu/README.md](../deps/basisu/README.md). The builder's encoder
needs the upstream LDR superset, so it links `nt_basisu_transcoder_full`
(native only): a builder-side executable links the full variant, a game links
the runtime one, and no executable links both (same symbols).
`BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY=1` on both platforms: 8-bit
endpoints for ETC1S→ASTC opaque and grayscale blocks are worth the ~28 KB
brotli table on web (upstream's Emscripten default is 0), and native/web
bytes stay identical as a consequence.

Packs cross configures: the native builder writes them, the wasm configure
copies them. Put the options in the preset every configure inherits (the
engine's hidden `base` preset in `CMakePresets.json`; a game's own shared
preset or include before `add_subdirectory`). Use one set for the shared example
pack directory. To change it, reconfigure native and WASM, rebuild the native
packs, then rebuild WASM. Asset compression options must explicitly select an
admitted codec; changing the set does not rewrite those options. A stale pack
whose blob codec is excluded is a pack from another configure: `nt_basisu_info`
asserts on it (no FAILED fallback).

One full baseline serves all configurations. `test_basisu_golden_produce`
(native encoder + full transcoder) is built only when both codecs and all
compressed targets are enabled. It writes the 12 fixtures and 60 transcodes
listed in `tests/unit/basisu_fixtures.h` into `build/tests/basisu_golden/` and
checks all 72 files against `tests/fixtures/basisu_golden.sha256`. The
fixtures encode test-owned level chains, so the baseline pins the encoder and
the transcoder, never the builder's mip filtering. Regenerate
that checksum file only for an intentional baseline change:
`sha256sum *.basis *.bin | LC_ALL=C sort -k2` inside the golden directory.
`test_basisu_trimmed` decodes them byte-for-byte with the runtime library of
the current set, natively and, under Emscripten, through Node (`-sNODERAWFS`;
ctest registers it only when `node` is found). `test_basisu_roundtrip`, `test_gfx_basis_activate`,
`test_nt_gfx_basis_native` and `test_builder` follow the set, and the browser
smoke app activates its own fixture pack (below). Produce the full baseline
first, then check restricted sets in separate directories. They consume the
same files and never regenerate them. The examples require the default set
(sponza uses both codecs), so restricted configures skip them via
`NT_SKIP_EXAMPLE_PACKS`:

```bash
cmake --preset native-debug
cmake --build --preset native-debug --target test_basisu_golden_produce
ctest --preset native-debug --no-tests=error -R '^test_basisu_golden_produce$'
skip="aa_showcase;asteroids;atlas;bunnymark;rtt_showcase;skeletal_showcase;slice9_demo;sponza;text;textured_quad;ui_3d_demo;ui_showcase"
tests='^test_(basisu_trimmed|basisu_roundtrip|gfx_basis_activate|nt_gfx_basis_native|builder(_record_.*)?)$'
# UASTC only (the smallest transcoder)
cmake --preset native-debug -B build/_cmake/basisu-uastc-only -DNT_BASISU_HAS_ETC1S=OFF -DNT_SKIP_EXAMPLE_PACKS="$skip"
cmake --build build/_cmake/basisu-uastc-only --target test_basisu_trimmed test_basisu_roundtrip test_gfx_basis_activate test_nt_gfx_basis_native test_builder
ctest --test-dir build/_cmake/basisu-uastc-only --output-on-failure --no-tests=error -R "$tests"
# ETC1S with ETC2 as the only compressed target
cmake --preset native-debug -B build/_cmake/basisu-etc1s-etc2 -DNT_BASISU_HAS_UASTC=OFF -DNT_BASISU_HAS_BC7=OFF -DNT_BASISU_HAS_ASTC=OFF -DNT_SKIP_EXAMPLE_PACKS="$skip"
cmake --build build/_cmake/basisu-etc1s-etc2 --target test_basisu_trimmed test_basisu_roundtrip test_gfx_basis_activate test_nt_gfx_basis_native test_builder
ctest --test-dir build/_cmake/basisu-etc1s-etc2 --output-on-failure --no-tests=error -R "$tests"
# Both codecs with BC7 as the only compressed target
cmake --preset native-debug -B build/_cmake/basisu-bc7-only -DNT_BASISU_HAS_ETC2=OFF -DNT_BASISU_HAS_ASTC=OFF -DNT_SKIP_EXAMPLE_PACKS="$skip"
cmake --build build/_cmake/basisu-bc7-only --target test_basisu_trimmed test_basisu_roundtrip test_gfx_basis_activate test_nt_gfx_basis_native test_builder
ctest --test-dir build/_cmake/basisu-bc7-only --output-on-failure --no-tests=error -R "$tests"
```

CI runs exactly these three rows (`NT_BASISU_ROWS` in `ci.yml`): together they
cover both single-codec decoders and upload and sample every compressed target
through the runner's software GL. A single admitted target leaves nothing of
the per-codec order
([runtime formats](spec/assets/runtime-formats.md#texture-activation-ttex)) to
observe, so only the default set and the UASTC-only row pin it: the browser
fixture pins the first candidate, `test_gfx_basis_activate` the full orders. The `native-variants`
job runs the five suites per row, the browser job drives the two `basis fixture:` tests
per row in wasm Debug, and the default wasm ctest runs `test_basisu_trimmed`
with the production transcoder under Node. The default browser run still
covers all smoke tests. The runner's SwiftShader reports every compressed cap;
rows on real GPUs stay unverified.

### CRT, probes and profiling

All Windows CRT pinning goes through `nt_set_static_crt(_cxx)`, never raw `-U_DLL`;
`scripts/check_crt_pins.sh` enforces this. Set `NT_STATIC_CRT=OFF` when embedding
builder/runtime into an executable that selects `CMAKE_MSVC_RUNTIME_LIBRARY`.
Set `NT_HYBRID_HPG=OFF` for battery-friendly games/tools; ON exports the NVIDIA/AMD
preference symbols from the executable, without per-frame engine work.

`tests/` supplies `NT_TEST_ACCESS` to the libraries used by native tests. Disabling
`NT_BUILD_TESTS` removes probe state/bookkeeping from production measurements and
the release builder. Native unit tests are excluded under Emscripten; on WASM,
`NT_BUILD_TESTS` gates the registered test targets. `native-release-test` compiles
test translation units under NDEBUG; the production `native-release` does not.
`NT_TEST_ACCESS` also exposes `nt_gfx_test_stage_size` / `nt_gfx_test_stage_ptr`,
the capacity and base pointer of the shared activation staging buffer.

Basis coverage splits by backend. `test_gfx_basis_activate` drives the texture
activator on the fake backend with the real transcoder and the builder's encoder.
`test_nt_gfx_basis_native` (label `native`, `RESOURCE_LOCK gl_display`) uploads and
samples real compressed storage through GL; the `native-debug` and
`native-release-test` ctest runs both cover it. A format the host GPU lacks is
reported as IGNORE in the Unity test log; ctest still counts the executable as
passed, so read the log rather than the ctest summary for per-format coverage.

Measure performance in Release with the required timing flag explicitly ON.
Timing producers do not require metrics. `NT_LOG_MIN_LEVEL=3` uses the existing
stub source through `nt_log`; `nt_log_stub` remains a separate link-time choice.
Atlas benchmark scripts (`benchmark.sh`, `autoresearch-bench.sh`, `bench-vector.sh`
in `scripts/atlas/`) select INFO in `build/_cmake/native-release-atlas-bench`;
`--no-build` uses that build's executable.

## Build identity and crash records

The `nt_version` build step runs git against `NT_ENGINE_ROOT` on every build of
the target and replaces the generated header only when its value changes. An
unchanged tree recompiles nothing; a changed identity relinks its consumers.
`nt_core`, the builder and pack builds do not link `nt_version`, so changing the
commit identity alone does not rebuild packs. The returned version and crash
record format are defined in [Logging, Errors, Debugging](spec/debug/logging-errors-debugging.md#engine-version).

Crash capture uses `nt_gfx_interface`. A graphics executable selects `nt_gfx`;
a headless executable selects `nt_gfx_stub` without initializing graphics.
For left-to-right static archive linkers put the provider after the consumer:
`target_link_libraries(game PRIVATE nt_crash nt_gfx_stub nt_log)`.

To change the crash log capacity, set the definition on the engine target after
adding the engine to the game project:

```cmake
target_compile_definitions(nt_crash PRIVATE NT_CRASH_LOG_BYTES=16384)
```

Keep each build's symbols under its `game_version`. Native Release presets do
not enable `-g`; a game that needs field symbolization must enable debug
information when compiling the game and engine and retain the matching symbols.

- Windows: `llvm-symbolizer --obj=game.exe --relative-address 0x<offset>` with the
  build's `.pdb`.
- Linux: `llvm-symbolizer --obj=game 0x<offset>` or `addr2line -e game 0x<offset>`.
- Web: use the build's symbol map for `wasm-function[N]`.

## Checks

Run these from the repository root, with the SDK activated for WASM checks:

```bash
bash scripts/format_and_check.sh        # after edits, before committing
bash scripts/check.sh --push            # before pushing
bash scripts/check.sh --full            # whole-tree format/tidy sweep
```

`format_and_check.sh` runs the formatter under the same lock as the check;
`check.sh` alone is read-only. Modes pass through, so
`bash scripts/format_and_check.sh --push` combines formatting and the push gate.
Do not run competing check/ctest processes in one tree: shared outputs and
relinked executables cause false failures. `build/.check.lock` rejects a second
check with exit 2; remove it only after confirming the owner is dead.

The default gate checks module composition, EM_JS_DEPS, doc links/spec-index
coverage, CRT pins, the GL call funnel (`scripts/check_gl_calls.py`), the UI input router (`scripts/check_ui_input.py`) and test registration; builds native-debug (a capture build without DevAPI, as CI's native-release job); runs ctest; and
checks changed files with clang-format/clang-tidy. A changed header also lints
every TU that includes it (native-debug's ninja deps) plus the DevAPI-only TUs;
a header no deps mention, and `--full`, lint the whole tree. The check scripts' own tests run when `scripts/`, `cmake/` or
`tools/devapi/` change; CI runs them on every push. The atlas geometry tests run when builder/atlas paths change, or
always with `--push`/`--full`. The DevAPI-driven Frame Inspector scenarios build and run in `build/_cmake/tidy-ci`
(native-debug with CI's DevAPI groups) when Frame Inspector, DevAPI, UI, input, window, graphics, render, font,
Clay or build paths change, or always with `--push`/`--full`. Warm checks are much faster than the initial pack
encode. Vendored dependencies follow upstream style and are excluded from
format/tidy; review changes to them separately.

Tidy uses the DevAPI-enabled compile database in `build/_cmake/tidy-ci`, matching
CI. Before pushing new test/tool C files, run
`clang-tidy -p build/_cmake/tidy-ci <file>` directly in a shell that sourced
`scripts/lib/toolchain.sh`; new files can otherwise be missed. Rebuild native-debug after adding a C source to refresh its compile DB;
new-file and platform-`#if` clangd diagnostics need confirmation by a real build.

The push gate additionally builds native-release, wasm-debug and wasm-release,
then runs submodule consumption and the diagnostics matrices (their independent
builds run in parallel). These catch
NDEBUG-only warnings, Emscripten-specific warnings and Closure failures that the
native Debug build cannot catch. Before each of those builds the gate re-applies
its preset, so a stale or hand-edited cache cannot drop the preset's values;
options the preset does not set are kept. The full mode checks whole-tree format/tidy.

### CI jobs

`.github/workflows/ci.yml` keeps one dependency edge: the three wasm jobs
(`wasm-debug`, `wasm-release`, `wasm-analysis`) wait for `packs` (production
native-release build, example packs from the release builder, pack guards) and
`goldens` (the Basis baseline). Every other job starts at once:
`native-release` (release-test ctest, diagnostics matrices),
`native-debug` (devapi-enabled ctest, submodule consumption),
`windows-recorder` (builds `devapi_host` with the RECORDER group on Windows; nothing runs),
`native-variants` (optional features OFF, Basis rows, font and Clay mirrors),
`lint`, `devapi-smoke`, `web-smoke` and `browser-test` (smoke with gamepads OFF, Basis rows,
release diagnostics and gamepad-ON as four parallel parts). Deploy requires all of
them. Native test configures pass `NT_SKIP_EXAMPLE_PACKS="$NT_ALL_EXAMPLE_PACKS"`:
tests read their own fixtures. The `packs` job builds `gamepad_showcase` in a separate
native tree with four slots and checks all example headers. Only `native-debug`
adds it to the skip list because default configures reject unregistered names.
Capture tool packs and their header checks stay in `native-debug`.

Add any other new example to `NT_ALL_EXAMPLE_PACKS`; the
`packs` guard fails until it is listed.
The default WASM jobs run smoke, ctest and symbol checks on paired builds.
For the isolated four-slot example, run `bash scripts/build_gamepad.sh`
after building its native pack. Release and deploy package both variants.
The analysis job builds only the gamepad baseline for `size-report.sh`.
`size.sh` excludes top-level Markdown files from download totals.

Narrow configures
whose tests never use HTTP (Basis, font and Clay rows, goldens, the runtime
diagnostics matrix) pass `-DNT_HTTP_CURL=OFF`: vendored curl doubles configure time.
Shared job setup (LFS, toolchain, emsdk, ccache) lives in
`.github/actions/setup`, which runs `scripts/setup_toolchain.py` and caches its
directories per version.

### Optional-feature checks

```bash
python scripts/check_diagnostics_config.py
python scripts/check_diagnostics_runtime.py
```

Run the scripts serially; they use separate build directories and also run in
`check.sh --push`. The runtime matrix covers log/rich-parser consumers at every
log floor with FULL asserts, TRAP positive paths, timing producers ON/OFF,
metrics independence, UI key checks ON with inspector OFF and OFF with inspector ON,
and inspector ON with UI timing OFF. Gfx observation exercises capture ON and OFF,
including fake/frontend and inert stub paths.
The NONE rows with FULL and TRAP asserts also run the crash record cases: GPU
fields and copied game context survive with an empty log section.
`test_crash_stub_link` proves the headless `nt_crash` + `nt_gfx_stub` link.
`tests/browser/observation.spec.ts` independently intercepts WebGL calls and
upload payloads, checks uploads before render begin and compares output pixels
with recording off/on/full.

Browser diagnostics use `tests/browser/diagnostics.spec.ts`. Set
`NT_SHOWCASE_DIR` to the exact build, a distinct `NT_SHOWCASE_PORT`,
`CI=1` to forbid server reuse, and matching
`NT_DIAGNOSTICS_PRESET/LOG/UI/GPU/METRICS`. Debug and Release use timer values
above 32 bits to exercise the 64-bit bridge. General browser smoke tests drive
`tests/browser/app` (`window.__nt` hooks), not the showcase.

Crash records: `tests/browser/crash.spec.ts` loads the app with `?crash=trap|abort`
(fill the log ring, grow the heap, crash a frame), `?crash=reject` (trap in a
Promise callback) and `?crash=jserror` (a JS error through wasm frames), then
`?crash=read` (read and clear); CI runs it in the wasm-debug list and the
release diagnostics row `"0 0"`. Native `test_crash_record_<mode>` crashes one run (`WILL_FAIL` through
`cmake -E env`, which turns a signal death into a failure CTest can invert) and
its `_check` test reads the record. Under ASan no handlers are installed;
both test steps exit 77 and are skipped. Linux CI covers them in
`native-release-test` and lints the handlers against that unsanitized compile DB;
Windows only locally.

That app reuses the prebuilt `ui_showcase.ntpack` (target `ui_showcase_packs`)
and builds its own Basis fixture, `basis_fixture.ntpack` (target
`browser_smoke_packs`, producer `tests/browser/app/build_fixture_pack.c`): one
RGBA and one opaque RGB texture, ETC1S when `NT_BASISU_HAS_ETC1S` is ON and
UASTC otherwise (the pair `main.c` requests), written to
`build/tests/browser/fixtures/<set tag>/` so a wasm configure only ever copies
the pack of its own admission set. Build both with a native preset of the same
`NT_BASISU_*` values before configuring wasm — the showcase copy rule is
configure-time, so a pack produced later is missing from the app's `assets/`
until the next configure. The Playwright spec `context_loss.spec.ts` derives the
expected transcode target from the GPU caps and the build's targets and checks
texels of levels 0, 3 and 7; compressed targets on the SwiftShader runner prove
upload and sampling but not hardware decoding.

Verify font geometry changes with `NT_FONT_EMBOLDEN_ENABLED` OFF and ON. The ON
mirror includes `test_font`, `test_text_renderer`, `test_nt_ui_label` and all
`test_nt_ui_rich_*` suites. CI also exercises synthesis and the Clay debug view
under NDEBUG and compiles them with emcc in Release. To compare Clay arena sizes:

```bash
python scripts/check_clay_arena.py <off-build-dir> <on-build-dir>
```

Build `test_nt_ui_clay_debug_view` in both directories first, with identical
capacities. Runtime behavior of disabled synthesis/debug-view features remains
specified in the UI chapters linked above.

### DevAPI scenarios

`tools/devapi/scenarios/*.py` drive `examples/devapi_host` through one Python client on both targets.
Run them from the repo root with `python -m`; `tools/devapi/launch.py` starts the host:

- `--target native` (default) launches `--host-bin` (default
  `build/examples/devapi_host/devapi-smoke/devapi_host`, built below) on a free loopback port passed as
  `NT_DEVAPI_PORT`, with its directory as the working directory; `--port N` attaches to a running host
  instead.
- `--target web` serves `--web-dir` (default `build/examples/devapi_host/wasm-debug`) on a free loopback
  port and drives it in headless Chromium through playwright-python:
  `pip install -r tools/devapi/requirements-web.txt` then `python -m playwright install chromium`.
- `--out DIR` receives artifacts (captures, recordings; default `build/devapi-out`).

Exit 0 is a pass, 1 a failure, 2 a usage or launch error. There is no read timeout or retry: the caller's
outer deadline bounds a run. Two gfx helpers wait for a frame that will be stored, with no timeout:
`gfx_frames` and `gfx_read` retry `frame_not_ready`, and `gfx_step_frame` polls `gfx.frames` until the step frame is listed. `web_demo` is web-only (raw-bridge busy/reset, capture after WebGL context
loss, takeover). `record_demo` needs the RECORDER group, and `capture_demo`, `ui_demo`, `web_demo` and the skeletal
scripts need Pillow + numpy (`tools/devapi/requirements-capture.txt`).

CI `devapi-smoke` builds the native host with every group except RECORDER (Linux has no recorder
backend) and runs `devapi_demo`, `capture_demo`, `obs_demo`, `input_demo`, `time_render_demo`,
`ui_demo`, `write_demo` and `gfx_demo`. The skeletal scripts drive `skeletal_showcase` and run only by hand. Locally build it in its own `-B` directory: the
directory name is the preset name, and `native-debug` would overwrite the gate's engine libraries in
`build/engine/native-debug`. On Windows add `-DNT_DEVAPI_GROUP_RECORDER=ON` to run `record_demo`
too, the only check of the Windows recorder's behavior (CI `windows-recorder` only builds it):

```bash
cmake --preset native-debug -B build/_cmake/devapi-smoke -DNT_DEVAPI_ENABLED=ON -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_TIME=ON -DNT_DEVAPI_GROUP_CAPTURE=ON -DNT_DEVAPI_GROUP_GFX=ON -DNT_DEVAPI_GROUP_OBS=ON -DNT_DEVAPI_GROUP_UI=ON -DNT_DEVAPI_GROUP_ENTITY_WRITE=ON -DNT_DEVAPI_GROUP_INPUT=ON
cmake --build build/_cmake/devapi-smoke --target devapi_host
python -m tools.devapi.scenarios.capture_demo --host-bin "$PWD/build/examples/devapi_host/devapi-smoke/devapi_host"
```

On Windows the binary is `devapi_host.exe`.

`tools/devapi/ui_script.py` runs a text UI scenario against any host with the ui and time groups: it finds a label in
`ui.tree` by its text, clicks it with `input.click`, hovers it with `input.move`, presses keys with `input.*` and checks `expect` lines against the host's
state command. The Frame Inspector scenarios (`tests/frame_inspector/*.txt`, display ctests
`test_frame_inspector_*_native`) run this way in a native-debug build with the devapi ui and time groups, such as the
gate's `tidy-ci` tree (on Windows the binary is `frame_inspector.exe`):

```bash
python -m tools.devapi.ui_script --script tests/frame_inspector/commands.txt --state inspector.state \
    --host-bin "$PWD/build/tools/frame_inspector/tidy-ci/frame_inspector" -- \
    "$PWD/tests/fixtures/gfx_frame_native_skeletal.ntcapture.txt" --page commands --devapi
```

CI `web-smoke` builds a wasm-debug host with every group (this reconfigures the shared wasm-debug cache)
and runs those eight scenarios plus `web_demo` and `record_demo` on it:

```bash
cmake --preset wasm-debug -DNT_DEVAPI_ENABLED=ON -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_TIME=ON -DNT_DEVAPI_GROUP_CAPTURE=ON -DNT_DEVAPI_GROUP_GFX=ON -DNT_DEVAPI_GROUP_OBS=ON -DNT_DEVAPI_GROUP_RECORDER=ON -DNT_DEVAPI_GROUP_UI=ON -DNT_DEVAPI_GROUP_ENTITY_WRITE=ON -DNT_DEVAPI_GROUP_INPUT=ON
cmake --build --preset wasm-debug --target devapi_host
python -m tools.devapi.scenarios.record_demo --target web --out build/devapi-out
```

It also builds a `wasm-release` host, because that preset enables Closure over the `window.__devapi`
bridge and the `NtRecorder` calls, and runs the scenarios that reach that JS: `devapi_demo`, `web_demo`,
`capture_demo` and `record_demo`. The preset keeps its WARN log floor and has no UI debug tools or
introspect write, so this host builds only those scenarios' groups:

```bash
cmake --preset wasm-release -B build/_cmake/wasm-release-devapi -DNT_LOG_RING_ENABLED=ON -DNT_METRICS_ENABLED=ON -DNT_INTROSPECT_ENABLED=ON -DNT_DEVAPI_ENABLED=ON -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_TIME=ON -DNT_DEVAPI_GROUP_CAPTURE=ON -DNT_DEVAPI_GROUP_OBS=ON -DNT_DEVAPI_GROUP_RECORDER=ON
cmake --build build/_cmake/wasm-release-devapi --target devapi_host
python -m tools.devapi.scenarios.record_demo --target web --web-dir build/examples/devapi_host/wasm-release-devapi --out build/devapi-out
```

`record_demo` records in RUN at time scale 7 and fps 50, so a step exceeds the 100 ms drift bound, and
fails when `record.stop` reports `max_drift_ms` over 100; on web a listener takes that clip, and the
lockstep download that follows proves nothing else downloaded. Native then records 4 s of RUN at
fps 30 and checks that file with `check_recording.py --real-time`. It then records offline (MANUAL, 360
steps at fps 30) and checks the MP4 with `tools/devapi/check_recording.py`: streams, frame rate and
count, 48 kHz stereo audio as long as the video, flash/beep offset within a frame. That needs
ffmpeg/ffprobe on `PATH` or in `FFMPEG_DIR`. `nt_recorder` is OFF in the push gate: the CI web-smoke
`wasm-release` run links it under Closure. Native `test_recorder` covers frame selection and the audio
stream and exact bitrate forwarding. `test_devapi_recorder` checks required integer bitrate bounds.
`record_demo` also checks Windows peak overflow without touching an existing file, and the actual
unsigned WASM bridge plus H.264 level selection and encoder rejections against isolated WebCodecs
doubles. Its native RUN clip requests 100 Mbps and the native/web lockstep clip requests 50 Mbps;
these simple patterns check recording correctness, not dense-scene compression quality.

## Troubleshooting

### Tests and runtime evidence

- Read `build/_cmake/native-debug/check-ctest.log` or
  `Testing/Temporary/LastTestsFailed.log`; a truncated terminal tail is insufficient.
- `UNITY_EXCLUDE_FLOAT` is defined: Unity float assertions compile to nothing.
  Use meaningful comparisons, such as integer casts for small exact values.
- Sanitizer proofs exist only in native Debug builds outside Windows Clang:
  `ctest --preset native-debug --no-tests=error -R '^sanitizer_proof_(asan|ubsan)$'`.
  ASan and UBSan run in separate processes and require their own diagnostic; an
  unrelated failure does not pass. Windows Clang excludes these targets.
- A failing `NT_BUILD_ASSERT` aborts the process. Run deliberate assert-trip tests
  directly. If a dead test still locks its executable on Windows, use
  `taskkill //F //IM <test>.exe` from Git Bash before relinking.
- For a silent crash, use an available debugger; with LLDB:
  `lldb -b -o run -o bt <exe>`. The MSVC CRT buffers stdout to pipes and ignores
  `stdbuf`; debugger availability is machine-specific.
- Builder behavioral probes need a CMake target with the builder's PUBLIC
  dependencies. Ad-hoc linking `nt_builder.lib` misses glad/cgltf dependencies.
- For pixel-exact GL checks use DevAPI `capture.frame` (`glReadPixels`, also
  works headless), with `NT_DEVAPI_ENABLED` and the CAPTURE group enabled.
  A DevAPI client has no read timeout: run it under an outer deadline (a CI step
  `timeout-minutes`, a test runner or shell timeout).
  GDI/PrintWindow capture may not capture a GL framebuffer. For aesthetics/layout
  that cannot be verified locally, ask the developer to inspect specific results.

### CI and platform differences

- **GNU ld:** archives resolve left-to-right. Providers/stubs must follow
  consumers (`nt_resource ... nt_fs_stub nt_log_stub`; `nt_resource` needs `nt_http`
  on web and `nt_fs` on native). Linux links with the pinned lld and `--warn-backrefs
  --fatal-warnings`, which rejects every order GNU ld cannot resolve. A standalone math test may need conditional linking to `m` on
  non-Windows platforms. See `tests/submodule/CMakeLists.txt`.
- **Platform branches:** Windows tidy does not check Linux-only `#if` blocks.
  Review them as Linux code; use a justified local `NOLINT` where needed.
- **Headless smoke:** skip `glfwInit` when neither `DISPLAY` nor `WAYLAND_DISPLAY`
  exists in the Linux headless environment.
- **ASan/LeakSanitizer:** an assert test that longjmps past live heap allocations
  leaks even if Unity prints OK. Assert-trip paths must use stack/preallocated
  buffers, not heap allocations abandoned by the jump.
- **Shared display:** display tests (every `*_native` test and `test_clipboard`)
  carry `RESOURCE_LOCK gl_display` and the `display` label
  (`cmake/test_target.cmake`); name a new display test `*_native`. CI runs
  ctest through `scripts/ci_ctest.sh`: everything else in parallel, then the
  display tests alone, because `glfwInit` on the shared xvfb display fails
  sporadically while sanitizer tests load every core.
- **Assertion tests:** suites using `NT_TEST_EXPECT_ASSERT` require FULL (2),
  selected by `native-debug` and `native-release-test`. TRAP (1) bypasses
  the test handler. Configure the linked engine and tests together; a target-local
  override conflicts with the `NT_ASSERT_MODE` exported by `nt_core`.
- **Release test warnings:** production `--push` does not compile test TUs under
  NDEBUG; `native-release-test` in CI may expose their unused variables.
- **Windows spawn exhaustion:** random Emscripten subprocess failures with
  `3221225794` (`0xC0000142`) can be transient during parallel links. Retry once
  before investigating further.

## Asteroids

The [Asteroids example](../examples/asteroids/README.md) generates its meshes,
noise textures and scene at startup; its packs hold only shaders, the font, the
UI atlas, and Basis-compressed Mars and sky (about 3.4 MiB).

```bash
cmake --preset native-release -DNT_GFX_GPU_TIMING_ENABLED=ON -DNT_SKIP_EXAMPLE_PACKS=sponza
cmake --build --preset native-release --target asteroids
(cd build/examples/asteroids/native-release && ./asteroids --complexity 8)
```

The default complexity is 1 (2,000 asteroids); 8 is the original screenshot's
35,000 and 9 the 50,000 maximum. GPU timing is opt-in, as above. Attribution is
copied beside both native and web outputs; retain the Methane Asteroids Apache
notices and the Mars/Galaxy credits in CREDITS.md when distributing the demo.
