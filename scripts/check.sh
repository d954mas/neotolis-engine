#!/usr/bin/env bash
# Unified pre-commit check. Direct modes are read-only; format_and_check.sh
# opts into running the formatter under the same lock first. Modes:
#   scripts/check.sh                    gates + build + ctest + format/tidy on changed files
#   scripts/check.sh --full             default + whole-tree format + full tidy
#   scripts/check.sh --push             default + release/wasm builds + submodule + diagnostics matrices
#   scripts/check.sh --format [--full|--push]  format changed files under the same run lock first
# The cheap gates (module composition, EM_JS_DEPS, doc links, CRT pins) run in EVERY mode —
# they cost seconds and previously CI-only failures came exactly from skipping them.
# Remaining known CI-only class: GNU ld link order, checked by Linux lld --warn-backrefs (see AGENTS.md).
# All tidy runs use the tidy-ci DB (native-debug + devapi groups ON, configured
# --fresh from the flag list) so the lint matches the CI lint job exactly, whatever
# a developer's native-debug cache holds.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$ROOT_DIR"

FORMAT_FIRST=0
if [ "${1:-}" = "--format" ]; then
    FORMAT_FIRST=1
    shift
fi

MODE="default"
case "${1:-}" in
    "") ;;
    --full) MODE="full" ;;
    --push) MODE="push" ;;
    *)
        echo "usage: scripts/check.sh [--format] [--full|--push]"
        exit 2
        ;;
esac

NATIVE_BUILD_DIR="build/_cmake/native-debug"
CURRENT_STEP="startup"
RESULTS=()

# Two checks in one tree corrupt each other (shared test outputs, exes relinked
# under a running ctest); mkdir is the atomic lock that works on every host.
LOCK_DIR="build/.check.lock"
mkdir -p build
if ! mkdir "$LOCK_DIR" 2> /dev/null; then
    echo "check.sh: another run holds $LOCK_DIR in this tree -- wait for it, or rmdir the lock if it is stale"
    exit 2
fi

step() {
    CURRENT_STEP="$1"
    echo ""
    echo "== $1 =="
}

ok() {
    RESULTS+=("PASS  $CURRENT_STEP")
}

print_summary() {
    local status=$?
    # A format/tidy failure exits while ctest still runs — reap the TREE (plain
    # kill leaves Windows grandchild test exes alive, holding their file locks).
    if [ -n "${CTEST_PID:-}" ]; then
        WINPID="$(ps -p "$CTEST_PID" 2> /dev/null | awk 'NR == 2 { print $4 }' || true)"
        { [ -n "$WINPID" ] && taskkill //PID "$WINPID" //T //F > /dev/null 2>&1; } || kill "$CTEST_PID" 2> /dev/null || true
        wait "$CTEST_PID" 2> /dev/null || true
    fi
    rmdir "$LOCK_DIR" 2> /dev/null || true
    echo ""
    echo "=================================================="
    echo "check.sh summary (mode: $MODE)"
    if [ "${#RESULTS[@]}" -gt 0 ]; then
        printf '  %s\n' "${RESULTS[@]}"
    fi
    if [ "$status" -eq 0 ]; then
        echo "RESULT: PASS"
    else
        echo "  FAIL  $CURRENT_STEP"
        if [ "$CURRENT_STEP" = "ctest (native-debug)" ] && [ -f "${CTEST_LOG:-}" ]; then
            print_ctest_failures "$CTEST_LOG"
            echo "  full ctest log: $CTEST_LOG"
        fi
        echo "RESULT: FAIL"
    fi
}
trap print_summary EXIT

# shellcheck source=lib/check_output.sh
source "$SCRIPT_DIR/lib/check_output.sh"
# shellcheck source=lib/toolchain.sh
source "$SCRIPT_DIR/lib/toolchain.sh"

step "toolchain (.toolchain-versions)"
require_installed llvm cmake ninja
require_python
if [ "$MODE" = "push" ]; then
    # PATH node runs the wasm tests and the push checks.
    require_installed emsdk
    require_node
fi
ok

# check.sh owns tidy-ci and submodule-test: a missing tree, or one older than the pins, is
# configured from scratch instead of failing the toolchain check.
needs_fresh() {
    [ ! -f "$1/CMakeCache.txt" ] || [ .toolchain-versions -nt "$1/CMakeCache.txt" ]
}

if [ "$FORMAT_FIRST" -eq 1 ]; then
    step "clang-format (apply to changed files)"
    bash "$SCRIPT_DIR/fmt.sh"
    ok
fi

# #region changed files
# shellcheck source=lib/changed_files.sh
source "$SCRIPT_DIR/lib/changed_files.sh"
CHANGED_FILES="$(compute_changed_files)"
CHANGED_NAMES_ALL="$(compute_changed_names_all)"

# Format set: changed .c/.h outside vendored deps/ and generated/ (fmt.sh skips
# generated too — they are generator outputs, "revert don't commit" per AGENTS).
FORMAT_FILES="$(printf '%s\n' "$CHANGED_FILES" | grep -E '\.(c|h)$' | grep -v 'deps/\|/generated/' || true)"
# Tidy set: changed .c under tidy.sh's find roots, minus its exclusions.
TIDY_FILES="$(printf '%s\n' "$CHANGED_FILES" \
    | grep -E '^(engine|shared|tools|examples|tests)/.*\.c$' \
    | grep -v 'deps/\|/web/\|_web\.c\|tools/research/' || true)"
# A changed header also lints the unchanged .c files that include it (run_tidy_gate).
CHANGED_HEADERS="$(printf '%s\n' "$CHANGED_FILES" | grep '\.h$' | grep -v 'deps/' || true)"
# #endregion

# The devapi groups CI's native-debug build and lint job turn ON: the tidy-ci DB
# gets them so devapi TUs land in compile_commands.json with correct flags, and
# the devapi-driven Frame Inspector scenarios build and run in that tree, while
# native-debug stays a capture build without devapi (CI's native-release job).
# Gamepads are ON there too, so tidy and the test-registration gate see the gamepad code and tests.
# Keep the list in sync with .github/workflows/ci.yml (the native-debug and lint jobs).
TIDY_CI_DIR="build/_cmake/tidy-ci"
DEVAPI_FLAGS=(
    -DNT_INPUT_MAX_GAMEPADS=4
    -DNT_DEVAPI_ENABLED=ON
    -DNT_DEVAPI_GROUP_UI=ON
    -DNT_DEVAPI_GROUP_TIME=ON
    -DNT_DEVAPI_GROUP_INPUT=ON
    -DNT_DEVAPI_GROUP_OBS=ON
    -DNT_DEVAPI_GROUP_ENTITY_WRITE=ON
    -DNT_DEVAPI_GROUP_CAPTURE=ON
    -DNT_DEVAPI_GROUP_GFX=ON
)
ensure_tidy_ci() {
    local db="$TIDY_CI_DIR/compile_commands.json"
    if needs_fresh "$TIDY_CI_DIR" || [ ! -f "$db" ]; then
        echo "Configuring $TIDY_CI_DIR from scratch (devapi groups ON to match CI lint)..."
        cmake --preset native-debug -B "$TIDY_CI_DIR" "${DEVAPI_FLAGS[@]}" --fresh > /dev/null
        return
    fi
    # Stale DB silently SKIPS new TUs in tidy (fail-open) — reconfigure when any
    # build file is newer than the DB. Warm reconfigure costs ~1 s.
    local stale
    stale="$(find CMakeLists.txt CMakePresets.json cmake engine shared tools examples tests deps \
        \( -name CMakeLists.txt -o -name '*.cmake' -o -name CMakePresets.json \) -newer "$db" -print -quit 2>/dev/null || true)"
    if [ -n "$stale" ]; then
        echo "tidy-ci DB stale (newer: $stale) — reconfiguring..."
        cmake --preset native-debug -B "$TIDY_CI_DIR" "${DEVAPI_FLAGS[@]}" > /dev/null
    fi
}

# A changed header lints every TU that includes it, from the just-built
# native-debug's ninja deps, plus the TUs only the tidy-ci DB compiles (devapi).
# A header no deps mention falls back to the full tree; CI lints the full tree.
run_tidy_gate() {
    local build_dir="$1"
    if [ -n "$CHANGED_HEADERS" ]; then
        echo "Changed headers:"
        printf '  %s\n' $CHANGED_HEADERS
        local dependents
        # shellcheck disable=SC2086 — newline-split into file args; repo paths have no spaces
        dependents="$(python scripts/tidy_dependents.py "$NATIVE_BUILD_DIR" "$build_dir" $CHANGED_HEADERS | tr -d '\r')"
        if [ "$dependents" = "FULL" ]; then
            echo "A changed header is in no recorded deps — running FULL clang-tidy"
            bash scripts/tidy.sh "$build_dir"
            return
        fi
        local files
        files="$(printf '%s\n%s\n' "$TIDY_FILES" "$dependents" | grep -E '^(engine|shared|tools|examples|tests)/.*\.c$' \
            | grep -v 'deps/\|/web/\|_web\.c\|tools/research/' | sort -u || true)"
        echo "clang-tidy on $(printf '%s\n' "$files" | grep -c .) TUs that include them or changed"
        # shellcheck disable=SC2086
        bash scripts/tidy.sh "$build_dir" $files
    elif [ -n "$TIDY_FILES" ]; then
        echo "Changed .c files:"
        printf '  %s\n' $TIDY_FILES
        # shellcheck disable=SC2086 — newline-split into file args; repo paths have no spaces
        bash scripts/tidy.sh "$build_dir" $TIDY_FILES
    else
        echo "tidy: nothing to check"
    fi
}

step "gates (module composition, EM_JS_DEPS, doc links, CRT pins, GL funnel, UI input router, test registration)"
bash scripts/check_no_real_impl_links.sh
bash scripts/check_link_failure_loud.sh
bash scripts/check_emjs_deps.sh
bash scripts/check_doc_links.sh
bash scripts/check_crt_pins.sh
python scripts/check_gl_calls.py
python scripts/check_ui_input.py
# Registration gate reads the tidy-ci compile DB + CTestTestfiles (devapi ON,
# so devapi-gated tests are visible) — keep the DB fresh first.
ensure_tidy_ci
bash scripts/check_tests_registered.sh "$TIDY_CI_DIR"
# The check scripts' own tests (~12 s) cover scripts/, the pack CMake graph and the
# devapi client only; CI's lint job runs them on every push.
if printf '%s\n' "$CHANGED_NAMES_ALL" | grep -qE '^(scripts/|cmake/|tools/devapi/)'; then
    python -m unittest discover -s scripts/tests -p 'test_*.py'
    bash scripts/tests/test_check.sh
    bash scripts/tests/test_tidy.sh
else
    echo "(no scripts/, cmake/ or tools/devapi/ changes — check-script tests defer to CI)"
fi
ok

step "build (native-debug)"
if [ ! -f "$NATIVE_BUILD_DIR/CMakeCache.txt" ]; then
    echo "ERROR: $NATIVE_BUILD_DIR is not configured — configure the preset first:"
    echo "  cmake --preset native-debug"
    exit 1
fi
cmake --build "$NATIVE_BUILD_DIR"
ok

# ctest runs in the BACKGROUND while format+tidy use the idle cores — its
# critical path is one single-threaded test. The wait + report happens after
# the tidy step; a format/tidy failure kills the orphan so no exe stays locked.
#
# The atlas tests (hull budget golden, transform sweep guard) cover builder
# geometry and the sweep script. In default mode they run ONLY when the change
# set touches those areas; --push/--full (and CI) always run them.
step "ctest (native-debug, parallel with format+tidy)"
# Everything the atlas tests depend on: builder+research sources, their deps,
# the sprite art the hull golden reads, the sweep scripts, and test registration.
# Matched against the UNFILTERED name union so deletions also trigger them.
GUARD_RELEVANT='^(tools/builder/|tools/research/|engine/atlas/|engine/hash/|shared/include/|deps/(clipper2|stb|miniz)/|assets/sprites/bigatlas/|scripts/(atlas/|test_atlas_)|tests/unit/test_atlas_|tests/unit/test_helpers/|tests/CMakeLists|cmake/|CMakeLists\.txt$|CMakePresets\.json$)'
CTEST_ARGS=()
if [ "$MODE" = "default" ] && ! printf '%s\n' "$CHANGED_NAMES_ALL" | grep -qE "$GUARD_RELEVANT"; then
    echo "(no builder/atlas paths in the change set — the atlas geometry tests defer to --push/--full)"
    CTEST_ARGS=(-E '^(test_atlas_hull_budget|test_atlas_transform_sweep_guard)$')
fi
CTEST_LOG="$NATIVE_BUILD_DIR/check-ctest.log" # kept on disk; overwritten per run
ctest --test-dir "$NATIVE_BUILD_DIR" -j "$(nproc)" --output-on-failure --no-tests=error "${CTEST_ARGS[@]}" > "$CTEST_LOG" 2>&1 &
CTEST_PID=$!
echo "(backgrounded, pid $CTEST_PID)"

collect_ctest() {
    CURRENT_STEP="ctest (native-debug)"
    local rc=0
    wait "$CTEST_PID" || rc=$?
    CTEST_PID=""
    if [ "$rc" -ne 0 ]; then
        cat "$CTEST_LOG"
        return "$rc"
    fi
    tail -n 3 "$CTEST_LOG"
    RESULTS+=("PASS  ctest (native-debug)")
}

if [ "$MODE" = "full" ]; then
    step "clang-format (whole tree)"
    # Same file set as the CI lint job's format check, minus vendored deps/.
    find engine shared tools examples \( -name '*.c' -o -name '*.h' \) \
        | grep -v 'deps/' \
        | xargs clang-format --dry-run --Werror
    ok

    step "clang-tidy (full)"
    ensure_tidy_ci
    bash scripts/tidy.sh "$TIDY_CI_DIR"
    ok
else
    step "clang-format (changed files)"
    if [ -n "$FORMAT_FILES" ]; then
        printf '  %s\n' $FORMAT_FILES
        # shellcheck disable=SC2086
        clang-format --dry-run --Werror $FORMAT_FILES
    else
        echo "format: nothing to check"
    fi
    ok

    step "clang-tidy (changed files)"
    ensure_tidy_ci
    run_tidy_gate "$TIDY_CI_DIR"
    ok
fi

collect_ctest

# The Frame Inspector scenarios drive its window over devapi (tools/devapi/ui_script.py), so they build and run in
# the devapi tree; after the native-debug ctest, as two display test runs must not overlap. In default mode only
# when the change set touches what they drive.
FI_RELEVANT='^(tools/frame_inspector/|tools/devapi/|engine/(ui|devapi|input|window|graphics|render|renderers|font)/|deps/clay/|tests/frame_inspector/|tests/fixtures/gfx_frame|tests/CMakeLists|cmake/|CMakeLists\.txt$|CMakePresets\.json$|scripts/check\.sh$)'
if [ "$MODE" != "default" ] || printf '%s\n' "$CHANGED_NAMES_ALL" | grep -qE "$FI_RELEVANT"; then
    step "frame inspector scenarios (tidy-ci, devapi ON)"
    cmake --build "$TIDY_CI_DIR" --target frame_inspector
    ctest --test-dir "$TIDY_CI_DIR" --output-on-failure --no-tests=error -R '^test_frame_inspector_.*_native$' -E monkey
    ok
else
    echo "(no Frame Inspector, devapi or UI paths in the change set — its devapi scenarios defer to --push/--full)"
fi

if [ "$MODE" = "push" ]; then
    # Release compiles the ENGINE TUs with NDEBUG and explicit TRAP asserts (NT_ASSERT_FULL-only code drops
    # out) and -O2: a variable only an assert reads is -Wunused under -Werror here and nowhere in the
    # debug builds. tests/ is NOT in this build (NT_BUILD_TESTS=OFF) -- test TUs meet NDEBUG only in
    # ci.yml's native-release job (native-release-test preset). Mirrors ci.yml's packs job.
    step "build (native-release)"
    NR_CACHE="build/_cmake/native-release/CMakeCache.txt"
    if [ ! -f "$NR_CACHE" ]; then
        echo "ERROR: build/_cmake/native-release not configured — run it yourself, so your own"
        echo "       -DNT_SKIP_EXAMPLE_PACKS carries over:  cmake --preset native-release"
        exit 1
    fi
    # Re-applying the preset restores every preset-owned value a stale or hand-edited cache drifted
    # from (TRAP asserts, tests OFF); options the preset does not set, such as NT_SKIP_EXAMPLE_PACKS, stay.
    cmake --preset native-release > /dev/null
    cmake --build build/_cmake/native-release
    ok

    step "build (wasm-debug)"
    if [ ! -d "build/_cmake/wasm-debug" ]; then
        echo "ERROR: build/_cmake/wasm-debug missing — configure the preset first:"
        echo "  cmake --preset wasm-debug"
        exit 1
    fi
    cmake --preset wasm-debug > /dev/null
    cmake --build build/_cmake/wasm-debug
    ok

    # The wasm-release preset catches Closure-stripped EM_JS helpers; wasm-debug
    # leaves Closure OFF. Measured warm cost: ~25 s.
    step "build (wasm-release)"
    if [ ! -d "build/_cmake/wasm-release" ]; then
        echo "ERROR: build/_cmake/wasm-release missing — configure the preset first:"
        echo "  cmake --preset wasm-release"
        exit 1
    fi
    cmake --preset wasm-release > /dev/null
    cmake --build build/_cmake/wasm-release
    ok

    # Mirrors the ci.yml "Submodule consumption test": the engine must stay
    # consumable via add_subdirectory with the documented link order.
    step "submodule consumption test"
    SUBMODULE_DIR="build/submodule-test"
    if needs_fresh "$SUBMODULE_DIR"; then
        cmake -S tests/submodule -B "$SUBMODULE_DIR" -DENGINE_ROOT=../.. -DCMAKE_TOOLCHAIN_FILE="$ROOT_DIR/cmake/nt_llvm_toolchain.cmake" -G Ninja --fresh
    fi
    cmake --build "$SUBMODULE_DIR"
    "./$SUBMODULE_DIR/submodule_test"
    python scripts/check_ui_composition.py "$SUBMODULE_DIR"
    python scripts/check_skeletal_composition.py "$SUBMODULE_DIR"
    ok

    step "diagnostics configuration and runtime matrix"
    python scripts/check_diagnostics_config.py
    python scripts/check_diagnostics_runtime.py
    ok
fi
