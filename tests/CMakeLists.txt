# Native unit tests (Unity framework via CTest)
# WASM tests run through CTest via Node.js when available
#
# This whole directory is gated by the NT_BUILD_TESTS option (top-level CMakeLists.txt):
# skipping it is how a release measurement build ends up with no probe surface at all.
# NT_TEST_ACCESS: single shared define that gates every module's test
# surface (the `// #region test_access` block at the bottom of each
# header). Applied at directory level here so all binaries below pick
# it up automatically; engine library targets that expose test surface
# get it explicitly so their compilation matches.

# Portable gfx fake used by both native unit tests and Emscripten Node unit tests.
add_library(nt_gfx_fake STATIC
    ../engine/graphics/nt_gfx.c
    ../engine/graphics/nt_gfx_frame.c
    unit/test_helpers/nt_gfx_fake.c
)
target_include_directories(nt_gfx_fake PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/unit")
target_link_libraries(nt_gfx_fake PUBLIC nt_core nt_pool nt_hash nt_gfx_interface nt_log_interface nt_basisu_transcoder_interface nt_meshwire_interface)
target_compile_definitions(nt_gfx_fake PRIVATE NT_LOG_DOMAIN_DEFAULT="gfx_fake" NT_TEST_ACCESS)
nt_set_warning_flags(nt_gfx_fake)
nt_set_sanitizer_flags(nt_gfx_fake)

if(NOT EMSCRIPTEN)
    # Tests-wide define + engine libs that have a test surface. New module
    # with test surface? Add its target name to NT_TEST_ACCESS_LIBS below.
    add_compile_definitions(NT_TEST_ACCESS)
    set(NT_TEST_ACCESS_LIBS
        nt_atlas nt_ui nt_ui_rich nt_gfx nt_gfx_fake nt_font nt_text_renderer
        nt_skeletal_assets nt_sprite_renderer nt_mesh_renderer nt_debug_overlay
        nt_shape_renderer nt_postfx_blur nt_memory nt_metrics
        nt_builder
    )
    foreach(_lib IN LISTS NT_TEST_ACCESS_LIBS)
        if(TARGET ${_lib})
            target_compile_definitions(${_lib} PRIVATE NT_TEST_ACCESS)
        endif()
    endforeach()

    # --- Color math tests (header-only nt_color.h; no lib, just the engine include root) ---
    add_executable(test_nt_color unit/test_nt_color.c)
    target_link_libraries(test_nt_color PRIVATE unity)
    # nt_color.h uses powf/cbrtf; standalone (no engine lib), so GNU ld needs libm explicitly (Windows has it in the CRT).
    if(NOT WIN32)
        target_link_libraries(test_nt_color PRIVATE m)
    endif()
    target_include_directories(test_nt_color PRIVATE "${CMAKE_SOURCE_DIR}/engine")
    nt_set_warning_flags(test_nt_color)
    nt_set_sanitizer_flags(test_nt_color)
    set_target_properties(test_nt_color PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_nt_color COMMAND test_nt_color)

    # --- Float16 tests (nt_half out-of-line TU from shared/) ---
    add_executable(test_half unit/test_half.c)
    target_link_libraries(test_half PRIVATE nt_half unity)
    # The test uses ldexpf/fabsf; standalone (no engine lib), so GNU ld needs libm explicitly (Windows has it in the CRT).
    if(NOT WIN32)
        target_link_libraries(test_half PRIVATE m)
    endif()
    nt_setup_test_target(test_half)

    # --- Skeletal animation kernels (pose ABI, 3x4 math, FK, sockets) ---
    # nt_math is the independent cglm reference path of the test, not a nt_skeletal
    # dependency; skeletal_rig.c is the shared asymmetric fixture rig.
    add_executable(test_skeletal unit/test_skeletal.c unit/test_helpers/skeletal_rig.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_skeletal PRIVATE nt_skeletal nt_hash nt_core nt_log_stub nt_math unity)
    target_include_directories(test_skeletal PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skeletal)

    # Clip sampler, object curve and the track clock, over hand-built clip views.
    add_executable(test_skeletal_sample unit/test_skeletal_sample.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_skeletal_sample PRIVATE nt_skeletal nt_hash nt_core nt_log_stub unity)
    target_include_directories(test_skeletal_sample PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skeletal_sample)

    # mix/override kernels and the interruption recipe over them.
    add_executable(test_skeletal_mix unit/test_skeletal_mix.c unit/test_helpers/skeletal_rig.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_skeletal_mix PRIVATE nt_skeletal nt_hash nt_core nt_log_stub nt_math unity)
    target_include_directories(test_skeletal_mix PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skeletal_mix)

    add_executable(test_skin unit/test_skin.c unit/test_helpers/skeletal_rig.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_skin PRIVATE nt_skeletal nt_hash nt_core nt_log_stub nt_math unity)
    target_include_directories(test_skin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skin)

    # Frame staging + upload of CPU palettes on the gfx fake.
    add_executable(test_skeletal_gpu unit/test_skeletal_gpu.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_skeletal_gpu PRIVATE nt_skeletal_gpu nt_skeletal nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_log_stub unity)
    target_include_directories(test_skeletal_gpu PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skeletal_gpu)

    # Frame storage: allocation, upload at execution and restore, on the gfx fake.
    add_executable(test_gfx_frame_storage unit/test_gfx_frame_storage.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_gfx_frame_storage PRIVATE nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_log_stub unity)
    target_include_directories(test_gfx_frame_storage PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_gfx_frame_storage)

    add_executable(test_core unit/test_core.c)
    target_link_libraries(test_core PRIVATE nt_core nt_log_stub unity)

    # Strict warning and sanitizer policy (same as engine code)
    nt_set_warning_flags(test_core)
    nt_set_sanitizer_flags(test_core)

    # Per-project output: build/tests/[preset]/
    set_target_properties(test_core PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )

    # Register with CTest
    add_test(NAME test_core COMMAND test_core)

    add_executable(test_version unit/test_version.c)
    target_link_libraries(test_version PRIVATE nt_version unity)
    nt_setup_test_target(test_version)

    # --- Video recorder core (frame selection, audio stream); the test defines the platform backend and log ---
    add_executable(test_recorder unit/test_recorder.c ${CMAKE_SOURCE_DIR}/engine/recorder/nt_recorder.c)
    target_link_libraries(test_recorder PRIVATE nt_core nt_window_stub nt_log_interface unity)
    target_compile_definitions(test_recorder PRIVATE NT_LOG_DOMAIN="recorder")
    if(NOT WIN32)
        target_link_libraries(test_recorder PRIVATE m)
    endif()
    nt_setup_test_target(test_recorder)

    # --- Crash record ---
    # Each case crashes one run (WILL_FAIL; cmake -E env reports a signal death as a failure CTest
    # can invert), then a second run reads the stored record. Under ASan no handlers are installed;
    # both steps exit 77 and are skipped.
    # The test defines its own nt_gfx_device_info; test_crash_stub_link covers the headless link.
    foreach(_target test_crash_record test_crash_stub_link)
        add_executable(${_target} unit/${_target}.c)
        target_link_libraries(${_target} PRIVATE nt_crash nt_gfx_interface nt_log)
        target_compile_definitions(${_target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        nt_set_static_crt(${_target})
        nt_set_warning_flags(${_target})
        nt_set_sanitizer_flags(${_target})
        set_target_properties(${_target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
        )
    endforeach()
    target_link_libraries(test_crash_stub_link PRIVATE nt_gfx_stub)
    add_test(NAME test_crash_stub_link COMMAND test_crash_stub_link "${CMAKE_CURRENT_BINARY_DIR}/test_crash_stub_link.txt")
    foreach(_mode trap abort segv)
        set(_record "${CMAKE_CURRENT_BINARY_DIR}/test_crash_record_${_mode}.txt")
        add_test(NAME test_crash_record_${_mode}
            COMMAND ${CMAKE_COMMAND} -E env $<TARGET_FILE:test_crash_record> ${_mode} ${_record})
        set_tests_properties(test_crash_record_${_mode} PROPERTIES
            WILL_FAIL TRUE SKIP_RETURN_CODE 77 TIMEOUT 30 FIXTURES_SETUP test_crash_record_${_mode})
        add_test(NAME test_crash_record_${_mode}_check COMMAND test_crash_record check ${_mode} ${_record})
        set_tests_properties(test_crash_record_${_mode}_check PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 30 FIXTURES_REQUIRED test_crash_record_${_mode})
    endforeach()

    # --- Sanitizer proof test ---
    # Triggers UB to prove ASan+UBSan are detecting. Skipped on Windows+Clang
    # where sanitizers are disabled (clang interception_win can't patch UCRT).
    # Sanitizers are Debug-only, so the proof exists only there.
    if(NOT (WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "Clang") AND CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_executable(test_sanitizer_proof unit/test_sanitizer_proof.c)
        nt_set_warning_flags(test_sanitizer_proof)
        nt_set_sanitizer_flags(test_sanitizer_proof)
        set_target_properties(test_sanitizer_proof PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
        )
        # Only the sanitizer's own diagnostic can satisfy the output oracle.
        foreach(_sanitizer asan ubsan)
            add_test(NAME sanitizer_proof_${_sanitizer} COMMAND test_sanitizer_proof ${_sanitizer})
        endforeach()
        set_tests_properties(sanitizer_proof_asan PROPERTIES
            PASS_REGULAR_EXPRESSION "AddressSanitizer: heap-buffer-overflow")
        set_tests_properties(sanitizer_proof_ubsan PROPERTIES
            PASS_REGULAR_EXPRESSION "runtime error: signed integer overflow")
    endif()

    # --- Swap demo tests ---
    add_executable(test_log_floor unit/test_log_floor.c)
    target_link_libraries(test_log_floor PRIVATE nt_log unity)
    target_compile_definitions(test_log_floor PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_log_floor)

    add_executable(test_nt_gfx_gpu_timing_native unit/test_nt_gfx_gpu_timing_native.c unit/test_helpers/nt_assert_trap.c)
    target_include_directories(test_nt_gfx_gpu_timing_native PRIVATE unit)
    target_link_libraries(test_nt_gfx_gpu_timing_native PRIVATE nt_gfx nt_basisu_transcoder_stub nt_log unity glad nt_meshwire_stub)
    target_compile_definitions(test_nt_gfx_gpu_timing_native PRIVATE NT_LOG_DOMAIN="gfx_timer_test")
    nt_setup_test_target(test_nt_gfx_gpu_timing_native)

    # Same source, different implementation linked.
    # Proves: swapping = one target_link_libraries change.

    # Swap test: real implementation (printf-based)
    add_executable(test_log_real unit/test_log_swap.c)
    target_link_libraries(test_log_real PRIVATE nt_log unity)
    nt_set_warning_flags(test_log_real)
    nt_set_sanitizer_flags(test_log_real)
    set_target_properties(test_log_real PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_log_real COMMAND test_log_real)

    # Swap test: stub implementation (no-op, same source)
    add_executable(test_log_stub unit/test_log_swap.c)
    target_link_libraries(test_log_stub PRIVATE nt_log_stub unity)
    nt_set_warning_flags(test_log_stub)
    nt_set_sanitizer_flags(test_log_stub)
    set_target_properties(test_log_stub PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_log_stub COMMAND test_log_stub)

    # --- Log sink + ring tests (L1 without devapi) ---
    # Drives the REAL nt_log (nt_log_write must fan out to the attached ring sink).
    # GNU-ld single-pass order: consumer (nt_log_ring) precedes provider (nt_log);
    # nt_core/nt_hash trail last. nt_log already pulls nt_core for the assert handler.
    add_executable(test_log_ring unit/test_log_ring.c)
    target_link_libraries(test_log_ring PRIVATE nt_log_ring nt_log nt_hash nt_core unity)
    target_compile_definitions(test_log_ring PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_set_warning_flags(test_log_ring)
    nt_set_sanitizer_flags(test_log_ring)
    set_target_properties(test_log_ring PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_log_ring COMMAND test_log_ring)

    # --- Platform memory probe (L1 native RSS) ---
    # nt_platform PUBLIC-links nt_core (+ psapi on Windows); nt_log_stub resolves
    # nt_core's log interface. Consumer (test) precedes provider (nt_platform).
    add_executable(test_platform_mem unit/test_platform_mem.c)
    target_link_libraries(test_platform_mem PRIVATE nt_platform nt_log_stub unity)
    nt_set_warning_flags(test_platform_mem)
    nt_set_sanitizer_flags(test_platform_mem)
    set_target_properties(test_platform_mem PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_platform_mem COMMAND test_platform_mem)

    # --- Platform CPU time probe (native only; nt_time bounds the busy loop) ---
    add_executable(test_platform_cpu unit/test_platform_cpu.c)
    target_link_libraries(test_platform_cpu PRIVATE nt_platform nt_time nt_log_stub unity)
    nt_set_warning_flags(test_platform_cpu)
    nt_set_sanitizer_flags(test_platform_cpu)
    set_target_properties(test_platform_cpu PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_platform_cpu COMMAND test_platform_cpu)

    # --- Perf collector (nt_metrics, L1 without devapi) ---
    # nt_metrics is the perf source of truth now: the host pushes nt_metrics_frame_t + sets user
    # counters, and the test drives those same public paths — so it links nt_metrics + nt_hash only,
    # no overlay/gfx/scratch/platform providers. GNU-ld order: consumer (nt_metrics) before nt_hash;
    # nt_core/nt_log_stub trail last.
    # nt_assert_trap.c backs the collision death-test (NT_TEST_EXPECT_ASSERT); needs unit/ on the
    # include path so it resolves "test_helpers/nt_assert_trap.h".
    add_executable(test_metrics unit/test_metrics.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_metrics PRIVATE
        nt_metrics nt_hash nt_log_stub unity
    )
    target_include_directories(test_metrics PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_metrics PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_metrics)

    # --- Log API tests (domain functions, macros, level filtering) ---
    add_executable(test_log_api unit/test_log_api.c)
    target_link_libraries(test_log_api PRIVATE nt_log unity)
    target_compile_definitions(test_log_api PRIVATE NT_LOG_DOMAIN_DEFAULT="test_mod" NT_LOG_REAL_IMPL=1)
    nt_set_warning_flags(test_log_api)
    nt_set_sanitizer_flags(test_log_api)
    set_target_properties(test_log_api PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_log_api COMMAND test_log_api)

    # --- Log API tests with stub backend ---
    add_executable(test_log_api_stub unit/test_log_api.c)
    target_link_libraries(test_log_api_stub PRIVATE nt_log_stub unity)
    target_compile_definitions(test_log_api_stub PRIVATE NT_LOG_DOMAIN_DEFAULT="test_mod")
    nt_set_warning_flags(test_log_api_stub)
    nt_set_sanitizer_flags(test_log_api_stub)
    set_target_properties(test_log_api_stub PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_log_api_stub COMMAND test_log_api_stub)

    # --- Time module tests ---
    add_executable(test_time unit/test_time.c)
    target_link_libraries(test_time PRIVATE nt_time unity)
    nt_set_warning_flags(test_time)
    nt_set_sanitizer_flags(test_time)
    set_target_properties(test_time PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_time COMMAND test_time)

    # --- App module tests ---
    add_executable(test_app unit/test_app.c)
    target_link_libraries(test_app PRIVATE nt_app_stub nt_log_stub unity)
    nt_set_warning_flags(test_app)
    nt_set_sanitizer_flags(test_app)
    set_target_properties(test_app PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_app COMMAND test_app)

    # --- Web frame-cap pacing (header-only; replays synthetic RAF clocks natively) ---
    add_executable(test_app_pace unit/test_app_pace.c)
    target_link_libraries(test_app_pace PRIVATE nt_app_interface unity)
    nt_set_warning_flags(test_app_pace)
    nt_set_sanitizer_flags(test_app_pace)
    set_target_properties(test_app_pace PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_app_pace COMMAND test_app_pace)

    # --- Managed loop (time-control) tests (L1: pause/manual/scale loop + sim-advance counter) ---
    add_executable(test_app_managed unit/test_app_managed.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_app_managed PRIVATE nt_app_stub nt_log_stub unity)
    target_include_directories(test_app_managed PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_set_warning_flags(test_app_managed)
    nt_set_sanitizer_flags(test_app_managed)
    set_target_properties(test_app_managed PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_app_managed COMMAND test_app_managed)

    # --- Window module tests ---
    add_executable(test_window unit/test_window.c)
    target_link_libraries(test_window PRIVATE nt_window_stub nt_log_stub unity)
    nt_set_warning_flags(test_window)
    nt_set_sanitizer_flags(test_window)
    set_target_properties(test_window PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_window COMMAND test_window)

    # --- Native window smoke test (real GLFW, hidden window) ---
    add_executable(test_window_native unit/test_window_native.c)
    target_link_libraries(test_window_native PRIVATE nt_window nt_input nt_log unity)
    target_compile_definitions(test_window_native PRIVATE NT_TEST_HYBRID_HPG=$<BOOL:${NT_HYBRID_HPG}>)
    nt_setup_test_target(test_window_native)
    set_property(TEST test_window_native APPEND PROPERTY LABELS native)

    # --- Input module tests ---
    add_executable(test_input unit/test_input.c)
    target_link_libraries(test_input PRIVATE nt_input nt_log_stub unity)
    nt_set_warning_flags(test_input)
    nt_set_sanitizer_flags(test_input)
    set_target_properties(test_input PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_input COMMAND test_input)

    if(NT_INPUT_MAX_GAMEPADS GREATER_EQUAL 4) # the scenarios use four slots
        add_executable(test_input_gamepad unit/test_input_gamepad.c)
        target_link_libraries(test_input_gamepad PRIVATE nt_input nt_log_stub unity)
        nt_setup_test_target(test_input_gamepad)

        add_executable(test_gamepad_showcase unit/test_gamepad_showcase.c ${CMAKE_SOURCE_DIR}/examples/gamepad_showcase/gamepad_inspector.c)
        target_include_directories(test_gamepad_showcase PRIVATE "${CMAKE_SOURCE_DIR}/examples/gamepad_showcase")
        target_link_libraries(test_gamepad_showcase PRIVATE nt_core nt_log_stub unity)
        nt_setup_test_target(test_gamepad_showcase)
    endif()

    # Cursor slots: includes nt_window_native.c directly to set the monitor scale and see what GLFW gets.
    add_executable(test_window_cursor_native unit/test_window_cursor_native.c unit/test_helpers/nt_assert_trap.c ${CMAKE_SOURCE_DIR}/engine/window/nt_window.c)
    target_include_directories(test_window_cursor_native PRIVATE unit)
    target_link_libraries(test_window_cursor_native PRIVATE nt_core nt_window_interface glfw glad nt_input nt_log unity)
    target_compile_definitions(test_window_cursor_native PRIVATE NT_LOG_DOMAIN="window" NT_GFX_NATIVE_GL_DEBUG=$<BOOL:${NT_GFX_NATIVE_GL_DEBUG}> _CRT_SECURE_NO_WARNINGS)
    if(UNIX)
        target_link_libraries(test_window_cursor_native PRIVATE m)
    endif()
    nt_setup_test_target(test_window_cursor_native)
    set_property(TEST test_window_cursor_native APPEND PROPERTY LABELS native)

    if(NT_INPUT_MAX_GAMEPADS GREATER 0)
        # Native GLFW gamepad adapter: includes nt_window_native.c directly for pure helper coverage
        # alongside real GLFW window/joystick lifecycle tests.
        add_executable(test_window_gamepad_native unit/test_window_gamepad_native.c ${CMAKE_SOURCE_DIR}/engine/window/nt_window.c)
        target_link_libraries(test_window_gamepad_native PRIVATE nt_core nt_window_interface glfw glad nt_input nt_log unity)
        target_compile_definitions(test_window_gamepad_native PRIVATE NT_LOG_DOMAIN="window" NT_GFX_NATIVE_GL_DEBUG=$<BOOL:${NT_GFX_NATIVE_GL_DEBUG}> _CRT_SECURE_NO_WARNINGS)
        if(UNIX)
            target_link_libraries(test_window_gamepad_native PRIVATE m)
        endif()
        nt_setup_test_target(test_window_gamepad_native)
        set_property(TEST test_window_gamepad_native APPEND PROPERTY LABELS native)
    endif()

    # --- Input inject + player-gate tests ---
    add_executable(test_input_inject unit/test_input_inject.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_input_inject PRIVATE nt_input nt_log_stub unity)
    target_include_directories(test_input_inject PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_set_warning_flags(test_input_inject)
    nt_set_sanitizer_flags(test_input_inject)
    set_target_properties(test_input_inject PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_input_inject COMMAND test_input_inject)

    # --- Typed character tests (FIFO + UTF-32 + per-frame capacity) ---
    add_executable(test_input_char unit/test_input_char.c)
    target_link_libraries(test_input_char PRIVATE nt_input nt_log_stub unity)
    nt_set_warning_flags(test_input_char)
    nt_set_sanitizer_flags(test_input_char)
    set_target_properties(test_input_char PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_input_char COMMAND test_input_char)

    add_executable(test_gfx_stub unit/test_gfx_stub.c unit/test_helpers/nt_assert_trap.c)
    target_include_directories(test_gfx_stub PRIVATE unit)
    target_link_libraries(test_gfx_stub PRIVATE nt_gfx_stub unity)
    nt_setup_test_target(test_gfx_stub)

    # --- Graphics module tests ---
    add_executable(test_gfx_observe unit/test_gfx_observe.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_gfx_observe PRIVATE nt_gfx_fake nt_basisu_transcoder_stub nt_log unity nt_meshwire_stub)
    nt_setup_test_target(test_gfx_observe)

    if(NT_GFX_CAPTURE_ENABLED)
        add_executable(test_gfx_capture_text unit/test_gfx_capture_text.c unit/test_helpers/nt_assert_trap.c)
        target_link_libraries(test_gfx_capture_text PRIVATE nt_gfx_capture_text nt_gfx_fake nt_basisu_transcoder_stub nt_log unity nt_meshwire_stub)
        target_compile_definitions(test_gfx_capture_text PRIVATE _CRT_SECURE_NO_WARNINGS NT_CAPTURE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frames_web.ntcapture.txt")
        nt_setup_test_target(test_gfx_capture_text)
    endif()
    if(TARGET fi_model)
        add_executable(test_frame_inspector_model unit/test_frame_inspector_model.c)
        target_link_libraries(test_frame_inspector_model PRIVATE fi_model nt_gfx_fake nt_fs nt_basisu_transcoder_stub nt_log unity nt_meshwire_stub)
        target_compile_definitions(test_frame_inspector_model PRIVATE NT_CAPTURE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frames_web.ntcapture.txt"
                                                                     NT_NATIVE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frame_native_skeletal.ntcapture.txt")
        nt_setup_test_target(test_frame_inspector_model)
        add_executable(test_frame_inspector_query unit/test_frame_inspector_query.c)
        target_link_libraries(test_frame_inspector_query PRIVATE fi_model nt_gfx_fake nt_fs nt_basisu_transcoder_stub nt_log unity nt_meshwire_stub)
        target_compile_definitions(test_frame_inspector_query PRIVATE NT_NATIVE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frame_native_skeletal.ntcapture.txt"
                                                                     NT_WEB_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frame_web_skeletal.ntcapture.txt")
        nt_setup_test_target(test_frame_inspector_query)
        add_test(NAME test_frame_inspector_serve
                 COMMAND ${CMAKE_COMMAND} -DINSPECTOR=$<TARGET_FILE:frame_inspector> -DCAPTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frame_native_skeletal.ntcapture.txt
                         -DWORK=${CMAKE_CURRENT_BINARY_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/frame_inspector_serve.cmake)
        set_tests_properties(test_frame_inspector_serve PROPERTIES TIMEOUT 120)
        # The window as a user drives it: tools/devapi/ui_script.py runs tests/frame_inspector/*.txt over devapi
        # (ui.tree finds a label, input.click clicks it, inspector.state answers expect), and --monkey clicks at
        # random. Real GLFW/GL, so display tests.
        set(_fi_native "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frame_native_skeletal.ntcapture.txt")
        set(_fi_web "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frames_web.ntcapture.txt")
        set(_fi_web_skeletal "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frame_web_skeletal.ntcapture.txt")
        if(NT_DEVAPI_ENABLED AND NT_DEVAPI_GROUP_UI AND NT_DEVAPI_GROUP_TIME)
            find_package(Python3 REQUIRED COMPONENTS Interpreter)
            function(nt_frame_inspector_script name)
                add_test(NAME test_frame_inspector_${name}_native
                         COMMAND "${Python3_EXECUTABLE}" -m tools.devapi.ui_script --script ${CMAKE_CURRENT_SOURCE_DIR}/frame_inspector/${name}.txt
                                 --state inspector.state --host-bin $<TARGET_FILE:frame_inspector> -- ${ARGN} --devapi
                         WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
                set_tests_properties(test_frame_inspector_${name}_native PROPERTIES TIMEOUT 120 RESOURCE_LOCK gl_display LABELS display)
            endfunction()
            nt_frame_inspector_script(commands ${_fi_native} --page commands)
            nt_frame_inspector_script(panel ${_fi_native} --select 221)
            nt_frame_inspector_script(information ${_fi_native} --page info)
            nt_frame_inspector_script(state ${_fi_native} --page init)
            nt_frame_inspector_script(history ${_fi_native} --page commands)
            nt_frame_inspector_script(follow ${_fi_native} ${_fi_native} --page commands)
            nt_frame_inspector_script(steps ${_fi_native} --select 654)
            nt_frame_inspector_script(startup ${_fi_native} --select 654 --filter glDrawElements)
            nt_frame_inspector_script(frames ${_fi_native} ${_fi_web} --page frames)
            nt_frame_inspector_script(close ${_fi_web} ${_fi_native} --page frames)
            nt_frame_inspector_script(compare ${_fi_native} ${_fi_web_skeletal} --frame 0 --base 1 --page compare)
            nt_frame_inspector_script(rejected ${_fi_native} "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gfx_frame_rejected.ntcapture.txt" --page commands)
        endif()
        add_test(NAME test_frame_inspector_monkey_native COMMAND frame_inspector ${_fi_native} ${_fi_web} ${_fi_web_skeletal} --monkey 10 846)
        set_tests_properties(test_frame_inspector_monkey_native PROPERTIES TIMEOUT 120 RESOURCE_LOCK gl_display LABELS display)
    endif()

    add_executable(test_gfx unit/test_gfx.c)
    target_link_libraries(test_gfx PRIVATE nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire)
    nt_set_warning_flags(test_gfx)
    nt_set_sanitizer_flags(test_gfx)
    set_target_properties(test_gfx PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_gfx COMMAND test_gfx)

    # --- Vertex-input object tests (lifecycle, cascade, bind mirrors) ---
    add_executable(test_gfx_vertex_input unit/test_gfx_vertex_input.c)
    target_link_libraries(test_gfx_vertex_input PRIVATE nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire)
    nt_set_warning_flags(test_gfx_vertex_input)
    nt_set_sanitizer_flags(test_gfx_vertex_input)
    set_target_properties(test_gfx_vertex_input PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_gfx_vertex_input COMMAND test_gfx_vertex_input)

    # --- Graphics readback tests (nt_gfx_read_pixels) ---
    # nt_gfx_fake bundles the shared nt_gfx.c (nt_gfx_read_pixels orchestration)
    # with the synthetic readback backend, so it alone proves the readback contract headless.
    add_executable(test_gfx_read_pixels unit/test_gfx_read_pixels.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_gfx_read_pixels PRIVATE nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire_stub)
    target_include_directories(test_gfx_read_pixels PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_set_warning_flags(test_gfx_read_pixels)
    nt_set_sanitizer_flags(test_gfx_read_pixels)
    set_target_properties(test_gfx_read_pixels PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_gfx_read_pixels COMMAND test_gfx_read_pixels)

    # --- Graphics render-target tests ---
    add_executable(test_nt_gfx_render_target unit/test_nt_gfx_render_target.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_nt_gfx_render_target PRIVATE nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire_stub)
    target_include_directories(test_nt_gfx_render_target PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_nt_gfx_render_target PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_gfx_render_target WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Real OpenGL framebuffer smoke: fills every texture slot, resizes, and reads back pixels.
    # Real OpenGL: a rejected bind must clear the backend slot mirrors (stub cannot show it).
    add_executable(test_nt_gfx_bind_mirrors_native unit/test_nt_gfx_bind_mirrors_native.c)
    target_link_libraries(test_nt_gfx_bind_mirrors_native PRIVATE nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_nt_gfx_bind_mirrors_native)
    set_property(TEST test_nt_gfx_bind_mirrors_native APPEND PROPERTY LABELS native)

    add_executable(test_nt_gfx_frame_storage_native unit/test_nt_gfx_frame_storage_native.c)
    target_link_libraries(test_nt_gfx_frame_storage_native PRIVATE nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_nt_gfx_frame_storage_native)
    set_property(TEST test_nt_gfx_frame_storage_native APPEND PROPERTY LABELS native)

    add_executable(test_nt_gfx_observe_native unit/test_nt_gfx_observe_native.c)
    target_link_libraries(test_nt_gfx_observe_native PRIVATE $<TARGET_NAME_IF_EXISTS:nt_gfx_capture_text> nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_nt_gfx_observe_native)
    set_property(TEST test_nt_gfx_observe_native APPEND PROPERTY LABELS native)

    # Replay-frame resource contents read from a real GL context.
    add_executable(test_nt_gfx_contents_native unit/test_nt_gfx_contents_native.c)
    target_include_directories(test_nt_gfx_contents_native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/unit)
    target_link_libraries(test_nt_gfx_contents_native PRIVATE $<TARGET_NAME_IF_EXISTS:nt_gfx_capture_text> nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_nt_gfx_contents_native)
    set_property(TEST test_nt_gfx_contents_native APPEND PROPERTY LABELS native)

    add_executable(test_nt_gfx_render_target_native unit/test_nt_gfx_render_target_native.c unit/test_helpers/nt_assert_trap.c)
    target_include_directories(test_nt_gfx_render_target_native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/unit)
    target_link_libraries(test_nt_gfx_render_target_native PRIVATE nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_nt_gfx_render_target_native)
    set_property(TEST test_nt_gfx_render_target_native APPEND PROPERTY LABELS native)

    # Real OpenGL shape-renderer ring: multi-flush uploads at ring offsets render pixel-correct.
    # Real GL + real transcoder + builder encoder. No nt_gfx_fake here: it bundles nt_gfx.c.
    add_executable(test_nt_gfx_basis_native unit/test_nt_gfx_basis_native.c)
    target_link_libraries(test_nt_gfx_basis_native PRIVATE nt_gfx nt_builder nt_basisu_transcoder_full nt_window nt_input nt_log unity glad nt_meshwire)
    target_compile_definitions(test_nt_gfx_basis_native PRIVATE _CRT_SECURE_NO_WARNINGS NT_COLOR_GLSL_PATH="${CMAKE_SOURCE_DIR}/assets/shaders/common/color.glsl")
    nt_setup_test_target(test_nt_gfx_basis_native TIMEOUT 300)
    set_property(TEST test_nt_gfx_basis_native APPEND PROPERTY LABELS native)

    add_executable(test_shape_renderer_native unit/test_shape_renderer_native.c)
    target_link_libraries(test_shape_renderer_native PRIVATE nt_shape_renderer nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_shape_renderer_native)
    set_property(TEST test_shape_renderer_native APPEND PROPERTY LABELS native)

    add_executable(test_skinned_mesh_renderer_native unit/test_skinned_mesh_renderer_native.c unit/test_helpers/nt_skin_native_fixture.c)
    target_link_libraries(test_skinned_mesh_renderer_native PRIVATE
        nt_mesh_renderer nt_skeletal_gpu nt_render nt_gfx nt_basisu_transcoder_stub
        nt_window nt_input nt_entity nt_transform_comp nt_mesh_comp nt_material_comp
        nt_drawable_comp nt_material nt_resource nt_hash nt_http_stub nt_fs_stub
        nt_log unity glad nt_meshwire_stub
    )
    target_compile_definitions(test_skinned_mesh_renderer_native PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_skinned_mesh_renderer_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skinned_mesh_renderer_native WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_property(TEST test_skinned_mesh_renderer_native APPEND PROPERTY LABELS native)

    add_executable(test_skeletal_bank_native unit/test_skeletal_bank_native.c unit/test_helpers/nt_skin_native_fixture.c)
    target_link_libraries(test_skeletal_bank_native PRIVATE
        nt_skeletal_gpu nt_mesh_renderer nt_render nt_entity nt_transform_comp nt_mesh_comp nt_material_comp
        nt_drawable_comp nt_material nt_resource nt_hash nt_gfx nt_basisu_transcoder_stub
        nt_window nt_input nt_http_stub nt_fs_stub nt_log unity glad nt_meshwire_stub
    )
    target_compile_definitions(test_skeletal_bank_native PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_skeletal_bank_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skeletal_bank_native WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_property(TEST test_skeletal_bank_native APPEND PROPERTY LABELS native)

    # Real-GL skeletal v1 integration gate: sequential DEPTH24-only -> Color passes sharing one prepared frame binding.
    add_executable(test_skeletal_v1_gate_native unit/test_skeletal_v1_gate_native.c unit/test_helpers/nt_skin_native_fixture.c)
    target_link_libraries(test_skeletal_v1_gate_native PRIVATE
        nt_skeletal_gpu nt_mesh_renderer nt_render nt_entity nt_transform_comp nt_mesh_comp nt_material_comp
        nt_drawable_comp nt_material nt_resource nt_hash nt_gfx nt_basisu_transcoder_stub
        nt_window nt_input nt_http_stub nt_fs_stub nt_log unity glad nt_meshwire_stub
    )
    target_compile_definitions(test_skeletal_v1_gate_native PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_skeletal_v1_gate_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skeletal_v1_gate_native WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_property(TEST test_skeletal_v1_gate_native APPEND PROPERTY LABELS native)

    add_executable(test_sprite_renderer_native unit/test_sprite_renderer_native.c unit/test_helpers/ui_atlas.c)
    target_link_libraries(test_sprite_renderer_native PRIVATE
        nt_sprite_renderer nt_atlas nt_sprite_comp nt_transform_comp nt_drawable_comp nt_material_comp
        nt_material nt_render nt_resource nt_hash nt_pool nt_entity nt_shared nt_gfx nt_basisu_transcoder_stub
        nt_window nt_input nt_http_stub nt_fs_stub nt_log unity glad nt_meshwire_stub
    )
    target_compile_definitions(test_sprite_renderer_native PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_sprite_renderer_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_sprite_renderer_native)
    set_property(TEST test_sprite_renderer_native APPEND PROPERTY LABELS native)

    add_executable(test_text_renderer_native unit/test_text_renderer_native.c unit/test_helpers/nt_test_font_blob.c)
    target_link_libraries(test_text_renderer_native PRIVATE
        nt_text_renderer nt_font nt_material nt_resource nt_hash nt_pool nt_gfx nt_basisu_transcoder_stub
        nt_window nt_input nt_http_stub nt_fs_stub nt_log unity glad nt_meshwire_stub
    )
    target_compile_definitions(test_text_renderer_native PRIVATE _CRT_SECURE_NO_WARNINGS NT_SHADER_DIR="${CMAKE_SOURCE_DIR}/assets/shaders/")
    target_include_directories(test_text_renderer_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_text_renderer_native)
    set_property(TEST test_text_renderer_native APPEND PROPERTY LABELS native)

    # --- Post-FX blur tests ---
    add_executable(test_nt_postfx_blur unit/test_nt_postfx_blur.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_nt_postfx_blur PRIVATE nt_postfx_blur nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire_stub)
    target_include_directories(test_nt_postfx_blur PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_nt_postfx_blur PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_postfx_blur WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Real GL: the stub never links, so this is the only link coverage the
    # helper's embedded shader pair has.
    add_executable(test_nt_postfx_blur_native unit/test_nt_postfx_blur_native.c)
    target_link_libraries(test_nt_postfx_blur_native PRIVATE nt_postfx_blur nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_nt_postfx_blur_native)
    set_property(TEST test_nt_postfx_blur_native APPEND PROPERTY LABELS native)

    # --- Post-FX FXAA tests ---
    add_executable(test_nt_postfx_present unit/test_nt_postfx_present.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_nt_postfx_present PRIVATE nt_postfx_present nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire_stub)
    target_include_directories(test_nt_postfx_present PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_nt_postfx_present)

    # Real GL: links the shader pair on the driver and checks the pixels FXAA writes.
    add_executable(test_nt_postfx_present_native unit/test_nt_postfx_present_native.c)
    target_link_libraries(test_nt_postfx_present_native PRIVATE nt_postfx_present nt_gfx nt_basisu_transcoder_stub nt_window nt_input nt_log unity glad nt_meshwire_stub)
    nt_setup_test_target(test_nt_postfx_present_native)
    set_property(TEST test_nt_postfx_present_native APPEND PROPERTY LABELS native)

    # --- base64 util (standalone nt_base64 module, no devapi) ---
    add_executable(test_base64 unit/test_base64.c)
    target_link_libraries(test_base64 PRIVATE nt_base64 unity)
    nt_setup_test_target(test_base64)

    # --- Graphics scissor/viewport tests ---
    # restore_gpu cases call into nt_sprite_renderer + nt_text_renderer; their
    # renderer libs (and transitive font/resource/hash/pool/material deps) are
    # required at link time.
    add_executable(test_nt_gfx_scissor unit/test_nt_gfx_scissor.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_nt_gfx_scissor PRIVATE
        nt_sprite_renderer nt_text_renderer nt_font nt_material
        nt_resource nt_hash nt_pool nt_gfx_fake nt_basisu_transcoder_stub nt_http_stub nt_fs_stub nt_log_stub unity
     nt_meshwire_stub)
    target_compile_definitions(test_nt_gfx_scissor PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_gfx_scissor)

    # --- Shape module tests ---
    add_executable(test_shape unit/test_shape.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_shape PRIVATE nt_shape_renderer nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire_stub)
    target_include_directories(test_shape PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_set_warning_flags(test_shape)
    nt_set_sanitizer_flags(test_shape)
    set_target_properties(test_shape PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_shape COMMAND test_shape)

    # --- Pack format tests ---
    add_executable(test_pack_format unit/test_pack_format.c)
    target_link_libraries(test_pack_format PRIVATE nt_shared unity)
    nt_set_warning_flags(test_pack_format)
    nt_set_sanitizer_flags(test_pack_format)
    set_target_properties(test_pack_format PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_pack_format COMMAND test_pack_format)

    # --- Texture format tests ---
    add_executable(test_texture_format unit/test_texture_format.c)
    target_link_libraries(test_texture_format PRIVATE nt_shared unity)
    nt_set_warning_flags(test_texture_format)
    nt_set_sanitizer_flags(test_texture_format)
    set_target_properties(test_texture_format PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_texture_format COMMAND test_texture_format)

    # --- Entity module tests ---
    add_executable(test_entity unit/test_entity.c)
    target_link_libraries(test_entity PRIVATE nt_entity nt_log_stub unity)
    nt_set_warning_flags(test_entity)
    nt_set_sanitizer_flags(test_entity)
    set_target_properties(test_entity PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_entity COMMAND test_entity)

    # --- Entity introspection facility (gated: the walk + text sink emit real output only with
    # NT_INTROSPECT_ENABLED; the OFF mirror compiles stubs that would fail these assertions). nt_introspect
    # consumes nt_entity (list it first) + nt_log_write (nt_log_stub trails). ---
    if(NT_INTROSPECT_ENABLED)
        add_executable(test_introspect unit/test_introspect.c)
        target_link_libraries(test_introspect PRIVATE nt_introspect nt_entity nt_core nt_log_stub unity)
        target_compile_definitions(test_introspect PRIVATE _CRT_SECURE_NO_WARNINGS)
        nt_set_warning_flags(test_introspect)
        nt_set_sanitizer_flags(test_introspect)
        set_target_properties(test_introspect PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
        )
        add_test(NAME test_introspect COMMAND test_introspect)
    endif()

    # --- Transform component tests ---
    add_executable(test_transform_comp unit/test_transform_comp.c)
    target_link_libraries(test_transform_comp PRIVATE nt_transform_comp nt_entity nt_log_stub unity)
    nt_set_warning_flags(test_transform_comp)
    nt_set_sanitizer_flags(test_transform_comp)
    set_target_properties(test_transform_comp PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_transform_comp COMMAND test_transform_comp)

    # --- Component tests (mesh, material, drawable) ---
    add_executable(test_components unit/test_components.c)
    target_link_libraries(test_components PRIVATE nt_mesh_comp nt_material_comp nt_drawable_comp nt_entity nt_hash nt_log_stub unity)
    nt_set_warning_flags(test_components)
    nt_set_sanitizer_flags(test_components)
    set_target_properties(test_components PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_components COMMAND test_components)

    # --- Render items tests ---
    add_executable(test_render_items unit/test_render_items.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_render_items PRIVATE nt_render nt_entity nt_drawable_comp nt_transform_comp nt_hash nt_gfx_fake nt_basisu_transcoder_stub nt_log_stub unity nt_meshwire_stub)
    target_include_directories(test_render_items PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_set_warning_flags(test_render_items)
    nt_set_sanitizer_flags(test_render_items)
    set_target_properties(test_render_items PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_render_items COMMAND test_render_items)

    # Exercise Sponza's real loader and link gate without its packs or a window.
    add_executable(test_sponza_program_assignment unit/test_sponza_program_assignment.c)
    target_include_directories(test_sponza_program_assignment PRIVATE "${CMAKE_SOURCE_DIR}/examples/sponza/generated")
    target_link_libraries(test_sponza_program_assignment PRIVATE
        nt_mesh_renderer nt_app_stub nt_input nt_window_stub nt_resource nt_blob nt_material
        nt_entity nt_transform_comp nt_mesh_comp nt_material_comp nt_drawable_comp nt_render
        nt_hash nt_math nt_time nt_shared nt_core nt_version
        nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_http_stub nt_fs_stub nt_log_stub unity
    )
    nt_setup_test_target(test_sponza_program_assignment)
    # Compile after the builder may have rewritten the header it includes.
    if(TARGET sponza_pack_build)
        add_dependencies(test_sponza_program_assignment sponza_pack_build)
    endif()

    # Exercise the asteroid demo's real generation, LOD selection, instance packing and submission.
    add_executable(test_asteroids_scene unit/test_asteroids_scene.c)
    target_link_libraries(test_asteroids_scene PRIVATE
        nt_text_renderer nt_font nt_app_stub nt_input nt_window_stub
        nt_ui nt_atlas nt_sprite_renderer nt_memory
        nt_resource nt_material nt_hash nt_math nt_time nt_shared nt_core nt_version nt_platform
        nt_gfx_fake nt_clipboard_stub nt_basisu_transcoder_stub nt_meshwire_stub nt_http_stub nt_fs_stub nt_log_stub unity
    )
    nt_setup_test_target(test_asteroids_scene)
    if(TARGET asteroids_pack_build)
        add_dependencies(test_asteroids_scene asteroids_pack_build)
    endif()

    # Exercise the skeletal showcase's real game-owned mixing controller.
    add_executable(test_skeletal_showcase_mixing unit/test_skeletal_showcase_mixing.c unit/test_helpers/nt_assert_trap.c)
    target_include_directories(test_skeletal_showcase_mixing PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/unit"
        "${CMAKE_SOURCE_DIR}/examples/skeletal_showcase/generated"
    )
    target_link_libraries(test_skeletal_showcase_mixing PRIVATE
        nt_core nt_version nt_app_stub nt_input nt_window_stub nt_math nt_log_stub nt_time nt_resource
        nt_material nt_shared nt_atlas nt_skeletal nt_skeletal_assets
        nt_sprite_renderer nt_text_renderer nt_font nt_ui nt_shape_renderer
        nt_render nt_hash nt_memory nt_entity nt_transform_comp nt_drawable_comp
        nt_mesh_comp nt_material_comp nt_skeletal_gpu nt_mesh_renderer
        nt_gfx_fake nt_http_stub nt_fs_stub nt_platform
        nt_basisu_transcoder_stub nt_meshwire_stub unity
    )
    nt_setup_test_target(test_skeletal_showcase_mixing)
    if(TARGET skeletal_showcase_pack_build)
        add_dependencies(test_skeletal_showcase_mixing skeletal_showcase_pack_build)
    endif()

    # --- Sort module tests ---
    add_executable(test_sort unit/test_sort.c unit/test_helpers/nt_assert_trap.c)
    target_include_directories(test_sort PRIVATE unit)
    target_link_libraries(test_sort PRIVATE nt_sort unity)
    nt_set_warning_flags(test_sort)
    nt_set_sanitizer_flags(test_sort)
    set_target_properties(test_sort PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_sort COMMAND test_sort)

    # --- Font module tests ---
    add_executable(test_font unit/test_font.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_font PRIVATE nt_font nt_gfx_fake nt_basisu_transcoder_stub nt_hash nt_pool nt_log stb_truetype unity nt_meshwire_stub)
    target_compile_definitions(test_font PRIVATE _CRT_SECURE_NO_WARNINGS NT_LILITA_TTF="${CMAKE_SOURCE_DIR}/assets/fonts/LilitaOne-RussianChineseKo.ttf")
    nt_setup_test_target(test_font)

    # --- Font measure benchmark ---
    # Measures hit vs miss ns/call for the nt_font_measure_n LRU cache.
    # Uses nt_time_nanos() for the ns clock (same module used by test_time).
    add_executable(test_nt_font_measure_bench unit/test_nt_font_measure_bench.c unit/test_helpers/nt_test_font_blob.c)
    target_link_libraries(test_nt_font_measure_bench PRIVATE nt_font nt_gfx_fake nt_basisu_transcoder_stub nt_hash nt_pool nt_time nt_log_stub unity nt_meshwire_stub)
    target_compile_definitions(test_nt_font_measure_bench PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_font_measure_bench)

    # --- UI 3D-vs-2D hit-test + compose benchmark ---
    # Validates Plan A perf cost before engine refactor. Synthetic mat4 vs current 2D path.
    add_executable(test_nt_ui_3d_bench unit/test_nt_ui_3d_bench.c)
    target_link_libraries(test_nt_ui_3d_bench PRIVATE nt_math nt_time unity)
    target_compile_definitions(test_nt_ui_3d_bench PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_ui_3d_bench)

    # --- Text renderer module tests ---
    # nt_assert_trap.c backs the dead-program death-test; needs unit/ on the include
    # path so it resolves "test_helpers/nt_assert_trap.h".
    add_executable(test_text_renderer unit/test_text_renderer.c unit/test_helpers/nt_assert_trap.c unit/test_helpers/nt_test_font_blob.c)
    target_link_libraries(test_text_renderer PRIVATE nt_text_renderer nt_font nt_gfx_fake nt_basisu_transcoder_stub nt_resource nt_hash nt_pool nt_material nt_time nt_http_stub nt_fs_stub nt_log unity nt_meshwire_stub)
    target_include_directories(test_text_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_text_renderer PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_text_renderer)

    # --- Material module tests ---
    add_executable(test_material unit/test_material.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_material PRIVATE nt_material nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_resource nt_hash nt_http_stub nt_fs_stub nt_log_stub unity)
    target_compile_definitions(test_material PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_material PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_set_warning_flags(test_material)
    nt_set_sanitizer_flags(test_material)
    set_target_properties(test_material PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_material COMMAND test_material)

    # --- Hash module tests ---
    add_executable(test_hash unit/test_hash.c)
    target_link_libraries(test_hash PRIVATE nt_hash unity)
    nt_set_warning_flags(test_hash)
    nt_set_sanitizer_flags(test_hash)
    set_target_properties(test_hash PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_hash COMMAND test_hash)

    # --- Resource module tests ---
    add_executable(test_blob unit/test_blob.c unit/test_helpers/nt_assert_trap.c)
    target_include_directories(test_blob PRIVATE unit)
    target_link_libraries(test_blob PRIVATE nt_blob unity)
    nt_setup_test_target(test_blob)

    add_executable(test_resource unit/test_resource.c unit/test_helpers/nt_assert_trap.c)
    add_executable(test_resource_timing unit/test_resource_timing.c)
    target_link_libraries(test_resource_timing PRIVATE nt_resource nt_http_stub nt_fs nt_log_stub unity)
    target_compile_definitions(test_resource_timing PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_resource_timing)
    # Real nt_fs/nt_http: test_resource drives the real loader pipeline (native
    # file reads + request-fail paths). Stubs make nt_fs_read_file return INVALID,
    # so assets never activate.
    target_link_libraries(test_resource PRIVATE nt_resource nt_blob nt_http nt_fs nt_log_stub unity)
    target_include_directories(test_resource PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_resource PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_resource WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    foreach(slot_capacity IN ITEMS 65537 65535)
        set(slot_target test_resource_slots)
        if(slot_capacity EQUAL 65535)
            set(slot_target test_resource_slots_65535)
        endif()
        add_executable(${slot_target}
            unit/test_resource_slots.c
            unit/test_helpers/nt_assert_trap.c
            ${CMAKE_SOURCE_DIR}/engine/resource/nt_resource.c
        )
        target_include_directories(${slot_target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
        target_link_libraries(${slot_target} PRIVATE nt_core nt_shared nt_gfx_interface nt_http_stub nt_fs_stub nt_log_stub nt_time nt_hash unity)
        target_compile_definitions(${slot_target} PRIVATE
            NT_RESOURCE_MAX_SLOTS=${slot_capacity}
            NT_RESOURCE_TIMING_ENABLED=$<BOOL:${NT_RESOURCE_TIMING_ENABLED}>
            NT_LOG_DOMAIN="resource"
            _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE
        )
        nt_setup_test_target(${slot_target} TIMEOUT 10)
    endforeach()

    # --- Atlas module tests ---
    add_executable(test_atlas unit/test_atlas.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_atlas PRIVATE nt_atlas nt_resource nt_hash nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_http_stub nt_fs_stub nt_log unity)
    target_include_directories(test_atlas PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_atlas PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_atlas)

    add_executable(test_atlas_validation unit/test_atlas_validation.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_atlas_validation PRIVATE nt_atlas nt_resource nt_hash nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_http_stub nt_fs_stub nt_log_stub unity)
    target_include_directories(test_atlas_validation PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_atlas_validation)

    # Parser stays independently testable without linking the benchmark executable.
    add_executable(test_atlas_bench_parse
        unit/test_atlas_bench_parse.c
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench/ntpack_parse.c
    )
    target_link_libraries(test_atlas_bench_parse PRIVATE unity)
    if(NOT WIN32)
        target_link_libraries(test_atlas_bench_parse PRIVATE m)
    endif()
    target_include_directories(test_atlas_bench_parse PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench
    )
    target_compile_definitions(test_atlas_bench_parse PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_bench_parse)

    add_executable(test_atlas_bench_cli
        unit/test_atlas_bench_cli.c
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench/atlas_bench_cli.c
    )
    target_link_libraries(test_atlas_bench_cli PRIVATE unity)
    target_include_directories(test_atlas_bench_cli PRIVATE
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench
        ${CMAKE_SOURCE_DIR}/shared/include   # nt_atlas_format.h (transform value indices)
    )
    target_compile_definitions(test_atlas_bench_cli PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_bench_cli WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(test_atlas_bench_json
        unit/test_atlas_bench_json.c
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench/bench_json.c
    )
    target_link_libraries(test_atlas_bench_json PRIVATE unity)
    target_include_directories(test_atlas_bench_json PRIVATE
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench
    )
    target_compile_definitions(test_atlas_bench_json PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_bench_json WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # --- Sprite component tests ---
    add_executable(test_sprite_comp unit/test_sprite_comp.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_sprite_comp PRIVATE
        nt_sprite_comp nt_atlas nt_entity nt_resource nt_hash nt_pool nt_shared nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_http_stub nt_fs_stub nt_log_stub unity
    )
    target_include_directories(test_sprite_comp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_sprite_comp PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_sprite_comp)

    # --- HTTP module tests ---
    add_executable(test_http unit/test_http.c)
    target_link_libraries(test_http PRIVATE nt_http_stub nt_log_stub unity)
    nt_set_warning_flags(test_http)
    nt_set_sanitizer_flags(test_http)
    set_target_properties(test_http PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_http COMMAND test_http)

    # Real-network acceptance for the native libcurl backend, loopback only: the
    # python wrapper starts tests/tools/http_echo_server.py on an OS-assigned port
    # (read back via a PORT= line), runs the exe with NT_HTTP_TEST_BASE set, then
    # stops the server. Skipped entirely without python3 (the wrapper cannot run)
    # or with NT_HTTP_CURL=OFF (native nt_http is then the always-fail stub).
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND AND NT_HTTP_CURL)
        add_executable(test_http_native_net unit/test_http_native_net.c)
        target_link_libraries(test_http_native_net PRIVATE nt_http nt_log_stub unity)
        target_compile_definitions(test_http_native_net PRIVATE _CRT_SECURE_NO_WARNINGS)
        nt_set_warning_flags(test_http_native_net)
        nt_set_sanitizer_flags(test_http_native_net)
        nt_set_static_crt(test_http_native_net)
        set_target_properties(test_http_native_net PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
        )
        add_test(NAME test_http_native_net
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/tools/run_http_net_test.py"
                    "$<TARGET_FILE:test_http_native_net>"
        )
        set_tests_properties(test_http_native_net PROPERTIES TIMEOUT 120)
    else()
        message(STATUS "test_http_native_net skipped (python3: ${Python3_Interpreter_FOUND}, NT_HTTP_CURL: ${NT_HTTP_CURL})")
    endif()

    # cJSON standalone round-trip. Links cjson only (proves cjson works WITHOUT devapi),
    # so it must NOT sit behind the NT_DEVAPI_ENABLED gate — cjson is built unconditionally.
    add_executable(test_devapi_cjson unit/test_devapi_cjson.c)
    target_link_libraries(test_devapi_cjson PRIVATE cjson unity)
    target_compile_definitions(test_devapi_cjson PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_devapi_cjson)

    # --- DevAPI module tests (NT_DEVAPI_ENABLED-gated) ---
    if(NT_DEVAPI_ENABLED)
        # Each devapi test links nt_devapi (framework) + only the group lib(s) it exercises, so it pulls
        # only those groups' providers. A group lib's PUBLIC NT_DEVAPI_GROUP_<X> define + its PRIVATE deps
        # propagate to the test, so no per-test group defines or provider lists are needed here. The
        # discovery test links the nt_devapi_default bundle (every group) and gets every group define.

        # registry register / dup-reject / owned-copy survival. Group-independent (registers its own
        # commands; the only built-in method it names is in a submit-before-init death test that
        # asserts before dispatch), so no group gate.
        # nt_core before nt_log_stub: nt_core references nt_log_write and nothing earlier does,
        # so on GNU ld (left-to-right) the log impl must trail nt_core or it is dropped.
        add_executable(test_devapi_registry unit/test_devapi_registry.c unit/test_helpers/nt_assert_trap.c)
        target_link_libraries(test_devapi_registry PRIVATE nt_devapi cjson nt_app_stub nt_core nt_log_stub unity)
        # unit/ on the include path so nt_assert_trap.c resolves "test_helpers/nt_assert_trap.h" (death tests).
        target_include_directories(test_devapi_registry PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
        target_compile_definitions(test_devapi_registry PRIVATE
            _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
        )
        nt_setup_test_target(test_devapi_registry)

        # submit() envelope, request_id echo, unknown-method, batch order +
        # continue-on-error, pointer lifetime (ASan via sanitizer flags). Group-independent.
        add_executable(test_devapi_envelope unit/test_devapi_envelope.c)
        target_link_libraries(test_devapi_envelope PRIVATE nt_devapi cjson nt_app_stub nt_core nt_log_stub unity)
        target_compile_definitions(test_devapi_envelope PRIVATE
            _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
        )
        nt_setup_test_target(test_devapi_envelope)

        # deferred-response mechanism: submit()->NULL on defer, K-1 NULL polls, K-th yields
        # the {ok,result,request_id} envelope, overflow rejected (ASan via sanitizer flags). Group-independent.
        add_executable(test_devapi_deferred unit/test_devapi_deferred.c)
        target_link_libraries(test_devapi_deferred PRIVATE nt_devapi cjson nt_app_stub nt_core nt_log_stub unity)
        target_compile_definitions(test_devapi_deferred PRIVATE
            _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
        )
        nt_setup_test_target(test_devapi_deferred)

        # Loopback transport: backpressure and the bounded wait_for_client gate. The TU includes
        # nt_devapi_net.c (static helpers), so the net lib is not linked; ws2_32 comes in directly.
        # Group-independent.
        add_executable(test_devapi_net_backpressure unit/test_devapi_net_backpressure.c)
        target_link_libraries(test_devapi_net_backpressure PRIVATE nt_devapi cjson nt_app_stub nt_core nt_log_stub unity)
        if(WIN32)
            target_link_libraries(test_devapi_net_backpressure PRIVATE ws2_32)
        endif()
        target_compile_definitions(test_devapi_net_backpressure PRIVATE
            _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1 NT_LOG_DOMAIN="devapi_net"
        )
        nt_setup_test_target(test_devapi_net_backpressure)

        # record.* group against a fake nt_recorder (the test defines its API), so it builds on platforms
        # without a recorder backend. Group-independent.
        add_executable(test_devapi_recorder unit/test_devapi_recorder.c ${CMAKE_SOURCE_DIR}/engine/devapi/nt_devapi_recorder.c)
        target_link_libraries(test_devapi_recorder PRIVATE nt_devapi cjson nt_app_stub nt_core nt_log_stub unity)
        target_compile_definitions(test_devapi_recorder PRIVATE
            _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
        )
        nt_setup_test_target(test_devapi_recorder)

        # core command group via submit(). engine.info.version comes from nt_version, so the
        # test asserts it against nt_version_engine() directly. Needs the core group.
        if(NT_DEVAPI_GROUP_CORE)
            add_executable(test_devapi_core unit/test_devapi_core.c)
            target_link_libraries(test_devapi_core PRIVATE nt_devapi_core nt_devapi cjson nt_window_stub nt_app_stub nt_version nt_core nt_log_stub unity)
            target_compile_definitions(test_devapi_core PRIVATE
                _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
            )
            nt_setup_test_target(test_devapi_core)
        endif()

        # discovery (endpoints / command.describe) + the game-layer registration path. The active-group
        # defines let it #ifdef-gate the per-group endpoint asserts.
        add_executable(test_devapi_discovery unit/test_devapi_discovery.c)
        # Discovery links the nt_devapi_default bundle (register_default registers every compiled-in
        # group). GNU-ld is single-pass: each group lib must precede the provider stubs, so list the
        # existing group libs explicitly (the bundle pulls them too; this pins the order) before the
        # stubs. obs/entity_write/capture pull real providers -- list them gated so a discovery-only
        # config (those groups OFF) links a minimal set.
        set(_disc_group_provider_libs "")
        if(NT_DEVAPI_GROUP_OBS)
            list(APPEND _disc_group_provider_libs
                nt_log_ring nt_metrics nt_introspect nt_entity
                nt_material nt_pool nt_resource nt_shared nt_hash nt_http_stub nt_fs_stub)
        endif()
        if(NT_DEVAPI_GROUP_ENTITY_WRITE)
            list(APPEND _disc_group_provider_libs
                nt_introspect nt_entity nt_transform_comp nt_drawable_comp nt_comp_storage
                nt_resource nt_math nt_shared nt_http_stub nt_fs_stub)
        endif()
        if(NT_DEVAPI_GROUP_CAPTURE)
            list(APPEND _disc_group_provider_libs nt_fpng)
        endif()
        target_link_libraries(test_devapi_discovery PRIVATE
            nt_devapi_default
            $<TARGET_NAME_IF_EXISTS:nt_devapi_core>
            $<TARGET_NAME_IF_EXISTS:nt_devapi_time>
            $<TARGET_NAME_IF_EXISTS:nt_devapi_input>
            $<TARGET_NAME_IF_EXISTS:nt_devapi_ui>
            $<TARGET_NAME_IF_EXISTS:nt_devapi_obs>
            $<TARGET_NAME_IF_EXISTS:nt_devapi_entity_write>
            $<TARGET_NAME_IF_EXISTS:nt_devapi_capture>
            $<TARGET_NAME_IF_EXISTS:nt_devapi_gfx>
            nt_devapi cjson
            nt_ui_stub nt_window_stub nt_app_stub nt_gfx_fake nt_basisu_transcoder_stub nt_input
            ${_disc_group_provider_libs}
            nt_core nt_log_stub unity nt_meshwire_stub)
        target_compile_definitions(test_devapi_discovery PRIVATE
            _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
        )
        nt_setup_test_target(test_devapi_discovery)

        # L2 time/render/frame group via submit(): discovery + forwarding to nt_app L1 +
        # bad_params + render.info + frame.current + yield-after-N-sim-advances + end-to-end step drain.
        # Links nt_app_stub (g_nt_app + nt_app_* the handlers forward to) and nt_gfx_fake
        # (g_nt_gfx.last_frame draw_calls -> 0 for render.info; no font/material chain).
        if(NT_DEVAPI_GROUP_TIME)
            add_executable(test_devapi_time unit/test_devapi_time.c)
            target_link_libraries(test_devapi_time PRIVATE nt_devapi_time nt_devapi cjson nt_app_stub nt_gfx_fake nt_basisu_transcoder_stub nt_core nt_log_stub unity nt_meshwire_stub)
            target_compile_definitions(test_devapi_time PRIVATE
                _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
            )
            nt_setup_test_target(test_devapi_time)
        endif()

        # L2 input group via submit(): discovery + forwarding to the L1 inject API + bad_params +
        # input.text UTF-8 decode + command.describe. Links nt_input (the input.* handlers call
        # the core nt_input_inject / nt_input_set_player_enabled).
        # Links nt_devapi_net for nt_devapi_update: the scheduling tests drive the real per-tick path
        # (net_poll + advance-gated schedule tick keyed off g_nt_app.frame), not just the schedule TU.
        if(NT_DEVAPI_GROUP_INPUT)
            add_executable(test_devapi_input unit/test_devapi_input.c)
            target_link_libraries(test_devapi_input PRIVATE nt_devapi_net nt_devapi_input nt_devapi cjson nt_window_stub nt_app_stub nt_input nt_core nt_log_stub unity)
            target_compile_definitions(test_devapi_input PRIVATE
                _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
            )
            nt_setup_test_target(test_devapi_input)
        endif()

        # L2 obs group via submit(): log.*/perf.*/entity.*/resource.* immediate reads. Links the real
        # obs-referenced L1 libs (the dev ring + metrics collector + overlay + entity/components +
        # resource) so the handlers read live state; nt_gfx_fake satisfies the overlay/resource gfx
        # symbols, nt_http_stub/nt_fs_stub the resource loader. Consumer-before-provider link order:
        # nt_devapi first, the obs libs next, nt_core / nt_log trailing last (GNU-ld single pass).
        # perf.* reads nt_metrics directly now (no overlay), and the test feeds nt_metrics via the
        # public count + sample paths — so no nt_debug_overlay/text_renderer/font/material deps. The
        # REAL nt_log is linked (not nt_log_stub) so nt_log_write fans out to the registered
        # nt_log_ring sink — the obs test feeds the ring via real log writes.
        if(NT_DEVAPI_GROUP_OBS)
            add_executable(test_devapi_obs unit/test_devapi_obs.c)
            target_link_libraries(test_devapi_obs PRIVATE
                nt_devapi_obs nt_devapi cjson nt_app_stub
                nt_log_ring nt_metrics
                nt_introspect nt_entity nt_transform_comp nt_drawable_comp nt_mesh_comp nt_material_comp nt_comp_storage
                nt_material nt_pool nt_resource nt_math nt_shared
                nt_gfx_fake nt_basisu_transcoder_stub nt_input nt_http_stub nt_fs_stub
                nt_core nt_log nt_hash unity
             nt_meshwire_stub)
            target_compile_definitions(test_devapi_obs PRIVATE
                _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
            )
            nt_setup_test_target(test_devapi_obs)
        endif()

        # L2 entity-write group (entity.set) via submit(): writes through the component apply() hooks.
        # Links the REAL transform/drawable (apply hooks + setters) + nt_introspect (nt_write_value type)
        # + nt_entity. nt_devapi also carries the obs group here, so its providers (metrics / log_ring /
        # resource) must resolve too. Consumer-before-provider: nt_devapi first, providers next, core/log last.
        if(NT_DEVAPI_GROUP_ENTITY_WRITE)
            add_executable(test_devapi_entity_write unit/test_devapi_entity_write.c)
            target_link_libraries(test_devapi_entity_write PRIVATE
                nt_devapi_entity_write nt_devapi cjson nt_app_stub
                nt_introspect nt_entity nt_transform_comp nt_drawable_comp nt_comp_storage
                nt_resource nt_math nt_shared
                nt_gfx_fake nt_basisu_transcoder_stub nt_input nt_http_stub nt_fs_stub
                nt_core nt_log_stub nt_hash unity
             nt_meshwire_stub)
            target_compile_definitions(test_devapi_entity_write PRIVATE
                _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
            )
            nt_setup_test_target(test_devapi_entity_write)
        endif()

        # capture group (capture.frame / capture.region) via submit(): the synthetic nt_gfx_fake
        # readback feeds the real strip+box+fpng+base64 chain when the test calls nt_devapi_frame_rendered().
        # The TU includes nt_devapi_capture.c (static helpers), so the group lib is not linked.
        # Consumer-before-provider GNU-ld order: nt_devapi first, nt_gfx_fake/nt_fpng next, core/log last.
        if(NT_DEVAPI_GROUP_CAPTURE)
            add_executable(test_devapi_capture unit/test_devapi_capture.c)
            target_link_libraries(test_devapi_capture PRIVATE
                nt_devapi cjson nt_window_stub nt_app_stub
                nt_gfx_fake nt_basisu_transcoder_stub nt_fpng nt_base64 nt_core nt_log_stub unity
             nt_meshwire_stub)
            target_compile_definitions(test_devapi_capture PRIVATE
                _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
            )
            nt_setup_test_target(test_devapi_capture)
        endif()

        # gfx group (gfx.record / gfx.frames / gfx.read) via submit() over nt_gfx_fake; the TU includes
        # nt_devapi_gfx.c with a small ring, so the group lib is not linked.
        if(NT_DEVAPI_GROUP_GFX)
            add_executable(test_devapi_gfx unit/test_devapi_gfx.c unit/test_helpers/nt_assert_trap.c)
            target_link_libraries(test_devapi_gfx PRIVATE
                nt_devapi cjson nt_app_stub nt_gfx_capture_text nt_version
                nt_gfx_fake nt_basisu_transcoder_stub nt_core nt_log unity nt_meshwire_stub)
            target_compile_definitions(test_devapi_gfx PRIVATE
                _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1 NT_DEVAPI_GROUP_GFX=1 NT_LOG_DOMAIN_DEFAULT="devapi"
            )
            nt_setup_test_target(test_devapi_gfx)
        endif()
    endif()

    # --- File system module tests ---
    add_executable(test_fs unit/test_fs.c)
    target_link_libraries(test_fs PRIVATE nt_fs unity)
    target_compile_definitions(test_fs PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_fs WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # --- Clipboard module tests (real/stub twins, same source) ---
    # Native impl: real round-trip needs an initialized GLFW (nt_window pulls glfw).
    add_executable(test_clipboard unit/test_clipboard.c)
    target_link_libraries(test_clipboard PRIVATE nt_clipboard nt_window nt_input nt_log_stub unity)
    target_compile_definitions(test_clipboard PRIVATE NT_CLIPBOARD_TEST_NATIVE)
    nt_setup_test_target(test_clipboard)

    # Stub impl: get -> "", set -> noop (same source, no GLFW).
    add_executable(test_clipboard_stub unit/test_clipboard.c)
    target_link_libraries(test_clipboard_stub PRIVATE nt_clipboard_stub nt_log_stub unity)
    nt_setup_test_target(test_clipboard_stub)

    # --- Builder tests ---
    add_executable(test_builder unit/test_builder.c)
    target_link_libraries(test_builder PRIVATE nt_builder nt_log unity nt_meshwire)
    target_compile_definitions(test_builder PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_builder WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    # One ctest (one process) per "record-*" case in main() of unit/test_builder.c.
    file(STRINGS unit/test_builder.c _record_cases REGEX "^ *{\"record-[a-z]+\"")
    list(TRANSFORM _record_cases REPLACE "^ *{\"record-([a-z]+)\".*" "\\1")
    foreach(_case ${_record_cases})
        add_test(NAME test_builder_record_${_case} COMMAND test_builder record-${_case}
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        set_tests_properties(test_builder_record_${_case} PROPERTIES TIMEOUT 120)
    endforeach()

    # Skeletal wire formats live in their own target: test_builder.c is already
    # ~10k lines and these tests need no atlas/glTF fixtures.
    add_executable(test_builder_hdr unit/test_builder_hdr.c)
    target_link_libraries(test_builder_hdr PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_builder_hdr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_builder_hdr PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_builder_hdr WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(test_builder_skeletal unit/test_builder_skeletal.c)
    target_link_libraries(test_builder_skeletal PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_builder_skeletal PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_builder_skeletal PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_builder_skeletal WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Rig import from glTF: node graph, rig, skinned mesh and binding paths, over
    # the hand-written rigged .glb fixture and the two Khronos sample assets.
    add_executable(test_builder_rig unit/test_builder_rig.c unit/test_helpers/rigged_glb.c)
    target_link_libraries(test_builder_rig PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_builder_rig PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_builder_rig PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_builder_rig WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Clip import from glTF: grid, STEP and constant channels, the error report
    # and the header bounds, over the animated fixture and the Khronos clips.
    add_executable(test_builder_clip unit/test_builder_clip.c unit/test_helpers/rigged_glb.c)
    target_link_libraries(test_builder_clip PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_builder_clip PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_builder_clip PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_builder_clip WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Builder -> pack -> runtime for the skeletal formats: the only place the
    # encoders and the activators meet, so a format skew is visible here first.
    add_executable(test_skeletal_assets unit/test_skeletal_assets.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_skeletal_assets PRIVATE
        nt_skeletal_assets nt_builder nt_resource nt_skeletal nt_hash nt_http_stub nt_fs_stub nt_log unity nt_meshwire)
    target_include_directories(test_skeletal_assets PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    target_compile_definitions(test_skeletal_assets PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_skeletal_assets WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(test_builder_codegen unit/test_builder_codegen.c)
    target_link_libraries(test_builder_codegen PRIVATE nt_builder nt_log unity nt_meshwire)
    target_compile_definitions(test_builder_codegen PRIVATE NT_LOG_DOMAIN="builder_codegen_test" _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    nt_setup_test_target(test_builder_codegen)
    # Builder assert tests longjmp mid-pipeline; leaked allocations are expected.
    set_tests_properties(test_builder PROPERTIES ENVIRONMENT "LSAN_OPTIONS=detect_leaks=0")

    # Golden hull vertex totals per public area budget on real sprite art.
    add_executable(test_atlas_hull_budget unit/test_atlas_hull_budget.c)
    target_link_libraries(test_atlas_hull_budget PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_atlas_hull_budget PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    target_compile_definitions(test_atlas_hull_budget PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_hull_budget WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Proves the graceful transparent-after-trim error path is leak-free:
    # runs under live LSan, no detect_leaks=0 masking.
    add_executable(test_atlas_transparent_trim unit/test_atlas_transparent_trim.c)
    target_link_libraries(test_atlas_transparent_trim PRIVATE nt_builder nt_log unity nt_meshwire)
    target_compile_definitions(test_atlas_transparent_trim PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_transparent_trim WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Live LSan covers graceful atlas errors and worker-pool cleanup.
    # Assert-heavy builder tests disable leak detection because longjmp skips cleanup.
    add_executable(test_atlas_unfittable unit/test_atlas_unfittable.c)
    target_link_libraries(test_atlas_unfittable PRIVATE nt_builder nt_log unity nt_meshwire)
    target_compile_definitions(test_atlas_unfittable PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_unfittable WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Packer determinism tripwire: fixed in-memory corpus keeps density and hull
    # metrics deterministic without timing assertions (bench parser is the probe).
    add_executable(test_atlas_pack_determinism
        unit/test_atlas_pack_determinism.c
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench/ntpack_parse.c
    )
    target_link_libraries(test_atlas_pack_determinism PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_atlas_pack_determinism PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    target_compile_definitions(test_atlas_pack_determinism PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_pack_determinism WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Transform-mask OUTPUT contract: golden byte-identity + mask/intersection/slice9
    # read-back from the unpacked atlas. Links ntpack_parse.c (SHA + region probe);
    # the test_helpers fixture is header-only.
    add_executable(test_atlas_transform_mask
        unit/test_atlas_transform_mask.c
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench/ntpack_parse.c
    )
    target_link_libraries(test_atlas_transform_mask PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_atlas_transform_mask PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    target_compile_definitions(test_atlas_transform_mask PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_transform_mask WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # D4 group axioms over the composition/inverse tables, plus their agreement
    # with transform_point_texel — a transposed entry fails here, not downstream.
    add_executable(test_atlas_d4 unit/test_atlas_d4.c)
    target_link_libraries(test_atlas_d4 PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_atlas_d4 PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
    )
    target_compile_definitions(test_atlas_d4 PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_d4)

    # Post-trim dedup baseline: fixture determinism plus per-alias region metadata
    # read back from the unpacked atlas. The test_helpers fixture is header-only.
    add_executable(test_atlas_dedup unit/test_atlas_dedup.c)
    target_link_libraries(test_atlas_dedup PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_atlas_dedup PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    target_compile_definitions(test_atlas_dedup PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_dedup WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # D4 alias probe contract: the F glyph's 8 orientations must stay pairwise
    # distinct, so a wrong relative transform cannot pass by symmetry.
    # Builder -> pack -> runtime: the only place the two format implementations
    # meet; a serializer/validator skew is invisible to every other suite.
    add_executable(test_atlas_builder_runtime_e2e unit/test_atlas_builder_runtime_e2e.c)
    target_link_libraries(test_atlas_builder_runtime_e2e PRIVATE nt_builder nt_atlas nt_resource nt_hash nt_gfx_fake nt_basisu_transcoder_stub nt_http_stub nt_fs_stub nt_log unity nt_meshwire)
    target_include_directories(test_atlas_builder_runtime_e2e PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    target_compile_definitions(test_atlas_builder_runtime_e2e PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_builder_runtime_e2e WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(test_atlas_dedup_d4 unit/test_atlas_dedup_d4.c)
    target_link_libraries(test_atlas_dedup_d4 PRIVATE nt_builder nt_log unity nt_meshwire)
    target_include_directories(test_atlas_dedup_d4 PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/tools/builder
        ${CMAKE_CURRENT_SOURCE_DIR}/unit
    )
    target_compile_definitions(test_atlas_dedup_d4 PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_atlas_dedup_d4 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # Designated-initializer round-trip + layout anchors: sprite opts stay append-only
    # (positional contract kept), atlas opts pin the current field order.
    add_executable(test_atlas_options_compat unit/test_atlas_options_compat.c)
    target_link_libraries(test_atlas_options_compat PRIVATE nt_builder nt_meshwire)
    nt_setup_test_target(test_atlas_options_compat)

    if(WIN32)
        # NO_DEFAULT_PATH avoids System32 bash.exe (WSL); derive candidates from git.exe too.
        find_package(Git QUIET)
        set(_nt_git_bash_paths "C:/Program Files/Git/bin" "C:/Program Files/Git/usr/bin" "$ENV{ProgramFiles}/Git/bin" "$ENV{ProgramFiles}/Git/usr/bin")
        if(GIT_EXECUTABLE)
            get_filename_component(_nt_git_bin_dir "${GIT_EXECUTABLE}" DIRECTORY)
            list(APPEND _nt_git_bash_paths "${_nt_git_bin_dir}" "${_nt_git_bin_dir}/../bin" "${_nt_git_bin_dir}/../usr/bin")
        endif()
        find_program(NT_GIT_BASH_EXECUTABLE bash
            PATHS ${_nt_git_bash_paths}
            NO_DEFAULT_PATH
        )
    else()
        find_program(NT_GIT_BASH_EXECUTABLE bash)
    endif()
    if(NT_GIT_BASH_EXECUTABLE)
        add_test(
            NAME test_atlas_transform_sweep_guard
            COMMAND "${NT_GIT_BASH_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/test_atlas_transform_sweep_guard.sh"
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        )
        add_test(
            NAME test_atlas_bench_transforms_e2e
            COMMAND "${NT_GIT_BASH_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/test_atlas_bench_transforms_e2e.sh"
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        )
        set_tests_properties(test_atlas_bench_transforms_e2e PROPERTIES
            ENVIRONMENT "NT_ATLAS_BENCH_EXE=${CMAKE_SOURCE_DIR}/build/tools/research/${NT_PRESET_NAME}/atlas_bench${CMAKE_EXECUTABLE_SUFFIX}"
        )
        # Bench-driven shell guards; generous ceiling still catches an infinite hang.
        set_tests_properties(test_atlas_transform_sweep_guard test_atlas_bench_transforms_e2e PROPERTIES TIMEOUT 600)
    else()
        message(WARNING "Git Bash not found; native shell guards are NOT registered")
    endif()

    # --- Basis encode + runtime transcode in one exe ---
    # Transcoder listed first on purpose: the runtime-first consumer link line that
    # must resolve against a single shared basisu TU. Do not reorder.
    add_executable(test_basisu_roundtrip unit/test_basisu_roundtrip.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_basisu_roundtrip PRIVATE nt_basisu_transcoder_full nt_builder nt_core nt_log unity nt_meshwire)
    target_include_directories(test_basisu_roundtrip PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_basisu_roundtrip PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_basisu_roundtrip)

    # One complete native baseline (full transcoder) feeds the runtime library on every platform.
    set(NT_BASISU_GOLDEN_DIR "${CMAKE_SOURCE_DIR}/build/tests/basisu_golden")
    file(MAKE_DIRECTORY "${NT_BASISU_GOLDEN_DIR}")
    if(NT_BASISU_HAS_ETC1S AND NT_BASISU_HAS_UASTC AND NT_BASISU_HAS_ETC2 AND NT_BASISU_HAS_BC7 AND NT_BASISU_HAS_ASTC)
        add_executable(test_basisu_golden_produce unit/test_basisu_golden_produce.c ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench/ntpack_parse.c)
        target_link_libraries(test_basisu_golden_produce PRIVATE nt_basisu_transcoder_full nt_builder nt_log unity nt_meshwire)
        if(NOT WIN32)
            target_link_libraries(test_basisu_golden_produce PRIVATE m)
        endif()
        target_include_directories(test_basisu_golden_produce PRIVATE ${CMAKE_SOURCE_DIR}/tools/research/atlas_bench)
        target_compile_definitions(test_basisu_golden_produce PRIVATE _CRT_SECURE_NO_WARNINGS NT_BASISU_GOLDEN_DIR="${NT_BASISU_GOLDEN_DIR}")
        nt_setup_test_target(test_basisu_golden_produce WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
        set_tests_properties(test_basisu_golden_produce PROPERTIES FIXTURES_SETUP basisu_golden)
    endif()

    add_executable(test_basisu_trimmed unit/test_basisu_trimmed.c)
    target_link_libraries(test_basisu_trimmed PRIVATE nt_basisu_transcoder nt_core nt_log_stub unity)
    target_compile_definitions(test_basisu_trimmed PRIVATE _CRT_SECURE_NO_WARNINGS NT_BASISU_GOLDEN_DIR="${NT_BASISU_GOLDEN_DIR}")
    nt_setup_test_target(test_basisu_trimmed)
    if(TARGET test_basisu_golden_produce)
        add_dependencies(test_basisu_trimmed test_basisu_golden_produce)
        set_tests_properties(test_basisu_trimmed PROPERTIES FIXTURES_REQUIRED basisu_golden)
    endif()

    # --- Basis activation on the fake backend: real transcoder + builder encoder ---
    # Consumers before the archives that define their symbols: GNU ld and
    # Emscripten resolve a static link left to right.
    add_executable(test_gfx_basis_activate unit/test_gfx_basis_activate.c)
    target_link_libraries(test_gfx_basis_activate PRIVATE nt_gfx_fake nt_builder nt_basisu_transcoder_full nt_log_stub unity nt_meshwire)
    nt_setup_test_target(test_gfx_basis_activate TIMEOUT 300)

    # --- basisu stub loud-fail contract: every entry point asserts ---
    add_executable(test_basisu_stub unit/test_basisu_stub.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_basisu_stub PRIVATE nt_basisu_transcoder_stub nt_core unity)
    target_include_directories(test_basisu_stub PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_basisu_stub)

    # --- meshwire real impl: SOA re-interleave + index-decode rejection ---
    add_executable(test_meshwire unit/test_meshwire.c)
    target_link_libraries(test_meshwire PRIVATE nt_meshwire nt_meshwire_encoder unity)
    nt_setup_test_target(test_meshwire)

    # --- meshwire byte-parity vs vendored upstream codec ---
    # The ONLY target allowed to compile deps/meshoptimizer (check_crt_pins.sh):
    # the C port must stay byte-compatible with the reference encoder/decoder.
    enable_language(CXX)
    add_library(meshopt_ref STATIC ${NT_ENGINE_ROOT}/deps/meshoptimizer/indexcodec.cpp)
    target_include_directories(meshopt_ref PUBLIC ${NT_ENGINE_ROOT}/deps/meshoptimizer)
    target_compile_options(meshopt_ref PRIVATE -w)
    nt_set_static_crt_cxx(meshopt_ref)
    set_target_properties(meshopt_ref PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(NOT WIN32 AND NOT EMSCRIPTEN)
        target_link_libraries(meshopt_ref PUBLIC stdc++)
    endif()
    add_executable(test_meshwire_diff unit/test_meshwire_diff.c)
    target_link_libraries(test_meshwire_diff PRIVATE nt_meshwire nt_meshwire_encoder meshopt_ref unity)
    nt_setup_test_target(test_meshwire_diff)

    # --- meshwire stub loud-fail contract (mirrors test_basisu_stub / _off) ---
    add_executable(test_meshwire_stub unit/test_meshwire_stub.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_meshwire_stub PRIVATE nt_meshwire_stub nt_core unity)
    target_include_directories(test_meshwire_stub PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_meshwire_stub)

    # --- Mesh renderer tests ---
    add_executable(test_mesh_renderer unit/test_mesh_renderer.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_mesh_renderer PRIVATE
        nt_mesh_renderer nt_render nt_gfx_fake nt_basisu_transcoder_stub
        nt_entity nt_transform_comp nt_mesh_comp nt_material_comp nt_drawable_comp
        nt_material nt_resource nt_hash nt_http_stub nt_fs_stub nt_log unity
     nt_meshwire_stub)
    target_compile_definitions(test_mesh_renderer PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_mesh_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_set_warning_flags(test_mesh_renderer)
    nt_set_sanitizer_flags(test_mesh_renderer)
    set_target_properties(test_mesh_renderer PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    add_test(NAME test_mesh_renderer COMMAND test_mesh_renderer)

    # --- Skinned mesh renderer tests ---
    add_executable(test_skinned_mesh_renderer unit/test_skinned_mesh_renderer.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_skinned_mesh_renderer PRIVATE
        nt_mesh_renderer nt_skeletal_gpu nt_render nt_gfx_fake nt_basisu_transcoder_stub
        nt_entity nt_transform_comp nt_mesh_comp nt_material_comp nt_drawable_comp
        nt_material nt_resource nt_hash nt_http_stub nt_fs_stub nt_log unity nt_meshwire_stub
    )
    target_compile_definitions(test_skinned_mesh_renderer PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_skinned_mesh_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_skinned_mesh_renderer)

    # --- Sprite renderer tests ---
    add_executable(test_sprite_renderer unit/test_sprite_renderer.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_sprite_renderer PRIVATE
        nt_sprite_renderer nt_atlas nt_sprite_comp nt_transform_comp
        nt_drawable_comp nt_material_comp nt_material nt_render
        nt_resource nt_hash nt_pool nt_entity nt_shared nt_gfx_fake nt_basisu_transcoder_stub nt_http_stub nt_fs_stub nt_log_stub unity
     nt_meshwire_stub)
    target_compile_definitions(test_sprite_renderer PRIVATE
        _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE
    )
    target_include_directories(test_sprite_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_sprite_renderer)

    # test_ui_radial registers in the nt_ui walker-test group below: it needs the
    # shared ui_walker_fixture + full UI libs.

    # --- nt_memory / nt_arena tests ---
    add_executable(test_nt_arena unit/test_nt_arena.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_nt_arena PRIVATE
        nt_memory nt_core nt_log_stub unity
    )
    target_include_directories(test_nt_arena PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_nt_arena)

    # --- nt_ui element_data macro tests (exercises macros -> scratch path) ---
    add_executable(test_nt_ui_element_data unit/test_nt_ui_element_data.c unit/test_helpers/nt_assert_trap.c)
    target_link_libraries(test_nt_ui_element_data PRIVATE
        nt_ui nt_memory nt_core
        nt_gfx_fake nt_basisu_transcoder_stub nt_input nt_resource nt_font nt_material nt_atlas
        nt_sprite_renderer nt_text_renderer nt_hash nt_pool
        nt_http_stub nt_fs_stub nt_log_stub unity
     nt_meshwire_stub)
    target_include_directories(test_nt_ui_element_data PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    target_compile_definitions(test_nt_ui_element_data PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_ui_element_data)

    # --- Debug overlay module tests (overlay as nt_metrics consumer + draw bind) ---
    # The overlay reads nt_metrics for the HUD, so the test feeds nt_metrics (count + sample); the
    # draw test still needs the text_renderer/gfx bind chain.
    add_executable(test_debug_overlay unit/test_debug_overlay.c unit/test_helpers/nt_test_font_blob.c)
    target_link_libraries(test_debug_overlay PRIVATE
        nt_debug_overlay nt_metrics nt_text_renderer nt_font nt_material nt_resource
        nt_gfx_fake nt_basisu_transcoder_stub nt_hash nt_pool nt_http_stub nt_fs_stub nt_log_stub unity
     nt_meshwire_stub)
    target_compile_definitions(test_debug_overlay PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(test_debug_overlay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
    nt_setup_test_target(test_debug_overlay)

    # --- nt_ui module + walker tests ---
    # Stub gfx backend + Unity. Death-tests use the shared
    # NT_TEST_EXPECT_ASSERT macro (test_helpers/nt_assert_trap).
    set(_nt_ui_test_helper_sources
        unit/test_helpers/ui_atlas.c
        unit/test_helpers/nt_assert_trap.c
        unit/test_helpers/ui_walker_fixture.c
        unit/test_helpers/nt_test_font_blob.c
        # In-memory clipboard impl: nt_ui now references nt_clipboard_get/set_text
        # (Ctrl+C/X/V). The real native backend is headless-flaky and the stub never
        # round-trips, so the test exes link a deterministic fake instead.
        unit/test_helpers/nt_clipboard_fake.c
    )

    # Helpers need `tests/unit/` on the include path so
    # `#include "test_helpers/ui_atlas.h"` resolves.
    set(_nt_ui_test_helper_includes
        "${CMAKE_CURRENT_SOURCE_DIR}/unit"
    )

    add_executable(test_nt_sprite_renderer_emit_region
        unit/test_nt_sprite_renderer_emit_region.c
        ${_nt_ui_test_helper_sources}
    )
    target_include_directories(test_nt_sprite_renderer_emit_region PRIVATE ${_nt_ui_test_helper_includes})
    # nt_ui is linked because the shared ui_walker_fixture helper -- which
    # every nt_ui-test binary depends on -- now compiles unconditionally
    # under the unified NT_TEST_ACCESS define.
    target_link_libraries(test_nt_sprite_renderer_emit_region PRIVATE
        nt_ui nt_sprite_renderer nt_text_renderer nt_font nt_material
        nt_resource nt_hash nt_pool nt_atlas nt_gfx_fake nt_basisu_transcoder_stub nt_core nt_input nt_http_stub nt_fs_stub nt_log_stub unity
     nt_meshwire_stub)
    target_compile_definitions(test_nt_sprite_renderer_emit_region PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_sprite_renderer_emit_region)

    # Shared list of libs every nt_ui test binary links against. Stub gfx
    # backend; nt_debug_overlay (+ nt_metrics, the perf source of truth it consumes) included for
    # walker tests that publish draw_calls / element_count into nt_metrics and read the HUD back.
    set(_nt_ui_test_libs
        nt_ui nt_sprite_renderer nt_text_renderer nt_font nt_material
        nt_resource nt_hash nt_pool nt_atlas nt_debug_overlay nt_metrics nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_core
        nt_input nt_window_stub nt_http_stub nt_fs_stub nt_log_stub unity
    )

    # devapi ui group via submit() over a REAL headless nt_ui ctx (the ONLY automated coverage of
    # ui.tree/element/contexts and of the id -> point a ui write presses). Declared HERE (not in the
    # devapi block above) because it reuses the nt_ui test-helper sources/includes, which are defined in
    # this section — a CMake variable read before its set() is empty. Gated on the same devapi options.
    # The heaviest link in the suite: real nt_ui pulls its renderer/resource chain (the ui_walker_fixture
    # helper builds + binds a probe-able ctx headlessly), and nt_devapi_net drives the shared inject
    # schedule so the point a ui write resolves is observable in g_nt_input.
    #   GNU ld single-pass ordering: consumers before providers. nt_devapi_net/nt_devapi (reference the
    # probe + mouse-action symbols) precede nt_ui; nt_ui (references the renderer/resource chain) precedes
    # those providers; nt_input (the inject API the ui group delegates to) + nt_core/nt_log_stub
    # trail last. NT_DEVAPI_GROUP_INPUT is defined too: the ui writes run the input group's mouse actions.
    if(NT_DEVAPI_ENABLED AND NT_DEVAPI_GROUP_UI)
        add_executable(test_devapi_ui
            unit/test_devapi_ui.c
            ${_nt_ui_test_helper_sources}
        )
        target_include_directories(test_devapi_ui PRIVATE ${_nt_ui_test_helper_includes})
        target_link_libraries(test_devapi_ui PRIVATE
            nt_devapi_net nt_devapi_ui nt_devapi_input nt_devapi cjson
            nt_ui nt_sprite_renderer nt_text_renderer nt_font nt_material
            nt_resource nt_hash nt_pool nt_atlas nt_debug_overlay
            nt_window_stub nt_app_stub nt_gfx_fake nt_basisu_transcoder_stub nt_input
            nt_core nt_http_stub nt_fs_stub nt_log_stub unity
         nt_meshwire_stub)
        target_compile_definitions(test_devapi_ui PRIVATE
            _CRT_SECURE_NO_WARNINGS NT_DEVAPI_ENABLED=1
        )
        nt_setup_test_target(test_devapi_ui)
    endif()

    set(_nt_ui_test_names
        test_nt_ui_timing
        test_nt_ui_lifecycle
        test_nt_ui_multictx
        test_nt_ui_begin_end
        test_nt_ui_measure_cb
        test_nt_ui_pointer_state
        test_nt_ui_walker_dispatch
        test_nt_ui_walker_scissor
        test_nt_ui_walker_custom
        test_nt_ui_walker_flush
        test_nt_ui_walker_readonly
        test_nt_ui_walker_batching
        test_nt_ui_label
        test_nt_ui_image
        test_nt_ui_panel
        test_nt_ui_scale
        test_nt_ui_fit
        test_nt_ui_transform
        test_nt_ui_interaction
        test_nt_ui_arbitration
        test_nt_ui_hittest
        test_nt_ui_viewport
        test_nt_ui_3d_hittest
        test_nt_ui_clip_hittest
        test_nt_ui_anim
        test_nt_ui_button
        test_nt_ui_checkbox
        test_nt_ui_radio
        test_nt_ui_toggle
        test_nt_ui_tree_build
        test_nt_ui_state
        test_nt_ui_scroll
        test_nt_ui_modal
        test_nt_ui_slider
        test_nt_ui_vlist
        test_ui_input
        test_nt_ui_progress
        test_ui_gestures
        test_ui_popup
        test_ui_scenarios
        test_ui_overlay_invariants
        test_ui_menu
        test_ui_dropdown
        test_ui_tabbar
        test_ui_tooltip
        test_ui_radial
        test_nt_ui_base_custom_attrs
        test_nt_ui_clay_debug_view
        test_nt_ui_rich_build
        test_nt_ui_rich_custom
        test_nt_ui_rich_wrap
        test_nt_ui_rich_emit
    )
    # Inspector + hit-zone tests are always compiled; their bodies are guarded
    # by `#if NT_UI_DEBUG_TOOLS` internally so OFF builds compile to a stub
    # main returning 0. Keeps compile_commands.json complete for tidy.
    list(APPEND _nt_ui_test_names
        test_nt_ui_debug_hit_zones
        test_nt_ui_inspector
        test_nt_ui_probe
    )

    foreach(_t IN LISTS _nt_ui_test_names)
        add_executable(${_t}
            unit/${_t}.c
            ${_nt_ui_test_helper_sources}
        )
        target_include_directories(${_t} PRIVATE ${_nt_ui_test_helper_includes})
        if(_t MATCHES "^test_nt_ui_rich_")
            target_link_libraries(${_t} PRIVATE nt_ui_rich)
        endif()
        target_link_libraries(${_t} PRIVATE ${_nt_ui_test_libs})
        target_compile_definitions(${_t} PRIVATE _CRT_SECURE_NO_WARNINGS)
        nt_setup_test_target(${_t})
    endforeach()

    add_executable(test_nt_ui_stats
        unit/test_nt_ui_stats.c
        ${_nt_ui_test_helper_sources}
    )
    target_include_directories(test_nt_ui_stats PRIVATE ${_nt_ui_test_helper_includes})
    target_link_libraries(test_nt_ui_stats PRIVATE ${_nt_ui_test_libs})
    target_compile_definitions(test_nt_ui_stats PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_ui_stats)

    # The rich-text PARSER test installs a real log sink to prove malformed markup logs once per
    # distinct message (nt_log_warn_unique dedup). It links the REAL nt_log impl instead of the no-op
    # nt_log_stub the other ui tests use -- so nt_log_add_sink / nt_log_write_unique actually fan out.
    # Provider (nt_log) trails its consumers; nt_hash/nt_core trail last (GNU-ld single-pass order).
    target_link_libraries(test_nt_ui_rich_emit PRIVATE nt_ui_rich_fx)

    string(REPLACE "nt_log_stub" "nt_log;nt_hash;nt_core" _nt_ui_rich_parse_libs "${_nt_ui_test_libs}")
    add_executable(test_nt_ui_rich_parse
        unit/test_nt_ui_rich_parse.c
        ${_nt_ui_test_helper_sources}
    )
    target_include_directories(test_nt_ui_rich_parse PRIVATE ${_nt_ui_test_helper_includes})
    target_link_libraries(test_nt_ui_rich_parse PRIVATE nt_ui_rich nt_ui_rich_fx ${_nt_ui_rich_parse_libs})
    target_compile_definitions(test_nt_ui_rich_parse PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_setup_test_target(test_nt_ui_rich_parse)

endif()

# --- WASM smoke test (Node.js loading via -sMODULARIZE) ---
if(EMSCRIPTEN)
    find_program(NT_NODE_EXECUTABLE NAMES node nodejs)

    add_executable(wasm_smoke wasm/smoke_entry.c)
    # nt_core links nt_log_interface (header only); the exe picks the impl. Smoke
    # test needs no real logging -> nt_log_stub.
    target_link_libraries(wasm_smoke PRIVATE nt_core nt_log_stub)

    # Strict warning and sanitizer policy (same as engine code)
    nt_set_warning_flags(wasm_smoke)
    nt_set_sanitizer_flags(wasm_smoke)

    # Per-project output: build/tests/[preset]/
    set_target_properties(wasm_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )

    # Node.js-specific WASM link options for smoke testing
    target_link_options(wasm_smoke PRIVATE
        "SHELL:-sMODULARIZE"
        "SHELL:-sEXPORT_NAME=createModule"
        "SHELL:-sENVIRONMENT=node"
        "SHELL:-sEXPORTED_FUNCTIONS=['_main']"
        "SHELL:-sEXPORTED_RUNTIME_METHODS=['ccall']"
    )
    if(NT_NODE_EXECUTABLE)
        add_test(
            NAME test_wasm_smoke
            COMMAND
                "${NT_NODE_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/wasm/smoke_test.js"
                --module
                "$<TARGET_FILE:wasm_smoke>"
        )
    else()
        message(STATUS "Node.js not found; skipping CTest registration for test_wasm_smoke")
    endif()

    # --- The real WASM transcoder against the native goldens (NODERAWFS reads
    # the host directory written by a native test_basisu_golden_produce run) ---
    set(NT_BASISU_GOLDEN_DIR "${CMAKE_SOURCE_DIR}/build/tests/basisu_golden")
    add_executable(test_basisu_trimmed unit/test_basisu_trimmed.c)
    target_link_libraries(test_basisu_trimmed PRIVATE nt_basisu_transcoder nt_core nt_log_stub unity)
    target_compile_definitions(test_basisu_trimmed PRIVATE NT_BASISU_GOLDEN_DIR="${NT_BASISU_GOLDEN_DIR}")
    nt_set_warning_flags(test_basisu_trimmed)
    nt_set_sanitizer_flags(test_basisu_trimmed)
    set_target_properties(test_basisu_trimmed PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    target_link_options(test_basisu_trimmed PRIVATE
        "SHELL:-sENVIRONMENT=node"
        "SHELL:-sNODERAWFS=1"
        "SHELL:-sALLOW_MEMORY_GROWTH=1"
    )
    if(NT_NODE_EXECUTABLE)
        add_test(NAME test_basisu_trimmed COMMAND "${NT_NODE_EXECUTABLE}" "$<TARGET_FILE:test_basisu_trimmed>")
    else()
        message(STATUS "Node.js not found; skipping CTest registration for test_basisu_trimmed")
    endif()

endif()

# Wire decoding and activation use literal fixtures without the native builder.
add_executable(test_skeletal_decode unit/test_skeletal_decode.c unit/test_helpers/nt_assert_trap.c)
target_include_directories(test_skeletal_decode PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit" "${CMAKE_SOURCE_DIR}/shared/include")
target_link_libraries(test_skeletal_decode PRIVATE nt_skeletal_assets nt_resource nt_skeletal nt_hash nt_http_stub nt_log_stub unity)
if(EMSCRIPTEN)
    if(TARGET nt_skeletal_assets)
        target_compile_definitions(nt_skeletal_assets PRIVATE NT_TEST_ACCESS)
    endif()
    target_compile_definitions(test_skeletal_decode PRIVATE NT_TEST_ACCESS)
    nt_set_warning_flags(test_skeletal_decode)
    nt_set_sanitizer_flags(test_skeletal_decode)
    set_target_properties(test_skeletal_decode PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    target_link_options(test_skeletal_decode PRIVATE "SHELL:-sENVIRONMENT=node")
    if(NT_NODE_EXECUTABLE)
        add_test(NAME test_skeletal_decode COMMAND "${NT_NODE_EXECUTABLE}" "$<TARGET_FILE:test_skeletal_decode>")
    else()
        message(STATUS "Node.js not found; skipping CTest registration for test_skeletal_decode")
    endif()
else()
    target_link_libraries(test_skeletal_decode PRIVATE nt_fs_stub)
    nt_setup_test_target(test_skeletal_decode)
endif()

# Root-motion and event consumers over prepared time spans (native and Node/WASM).
add_executable(test_skeletal_motion unit/test_skeletal_motion.c unit/test_helpers/nt_assert_trap.c)
target_include_directories(test_skeletal_motion PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
target_link_libraries(test_skeletal_motion PRIVATE nt_skeletal_gpu nt_skeletal nt_hash nt_half nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_log_stub unity)
if(EMSCRIPTEN)
    target_compile_definitions(test_skeletal_motion PRIVATE NT_TEST_ACCESS)
    nt_set_warning_flags(test_skeletal_motion)
    nt_set_sanitizer_flags(test_skeletal_motion)
    set_target_properties(test_skeletal_motion PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    target_link_options(test_skeletal_motion PRIVATE "SHELL:-sENVIRONMENT=node")
    if(NT_NODE_EXECUTABLE)
        add_test(NAME test_skeletal_motion COMMAND "${NT_NODE_EXECUTABLE}" "$<TARGET_FILE:test_skeletal_motion>")
    else()
        message(STATUS "Node.js not found; skipping CTest registration for test_skeletal_motion")
    endif()
else()
    nt_setup_test_target(test_skeletal_motion)
endif()

# Runtime-baked matrix banks (FP32/FP16 bake, lookup, R6 rebake, context loss) on native and Node/WASM.
add_executable(test_skeletal_bank unit/test_skeletal_bank.c unit/test_helpers/nt_assert_trap.c)
target_include_directories(test_skeletal_bank PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit")
target_link_libraries(test_skeletal_bank PRIVATE nt_skeletal_gpu nt_half nt_gfx_fake nt_basisu_transcoder_stub nt_meshwire_stub nt_log_stub unity)
if(EMSCRIPTEN)
    target_compile_definitions(test_skeletal_bank PRIVATE NT_TEST_ACCESS)
    nt_set_warning_flags(test_skeletal_bank)
    nt_set_sanitizer_flags(test_skeletal_bank)
    set_target_properties(test_skeletal_bank PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    target_link_options(test_skeletal_bank PRIVATE "SHELL:-sENVIRONMENT=node")
    if(NT_NODE_EXECUTABLE)
        add_test(NAME test_skeletal_bank COMMAND "${NT_NODE_EXECUTABLE}" "$<TARGET_FILE:test_skeletal_bank>")
    else()
        message(STATUS "Node.js not found; skipping CTest registration for test_skeletal_bank")
    endif()
else()
    nt_setup_test_target(test_skeletal_bank)
endif()

# Integrated skeletal v1 gate (reload, R6 + replacement bank, entity reuse, loss/restore, multipass, overflow,
# and zero hot-path heap via --wrap on non-ASan Linux and WASM Release).
add_executable(test_skeletal_v1_gate unit/test_skeletal_v1_gate.c unit/test_helpers/nt_assert_trap.c)
target_include_directories(test_skeletal_v1_gate PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/unit" "${CMAKE_SOURCE_DIR}/shared/include")
target_link_libraries(test_skeletal_v1_gate PRIVATE
    nt_skeletal_gpu nt_skeletal_assets nt_mesh_renderer
    nt_transform_comp nt_drawable_comp nt_mesh_comp nt_material_comp
    nt_material nt_render nt_entity nt_comp_storage nt_resource nt_skeletal nt_half
    nt_pool nt_hash nt_gfx_fake nt_http_stub nt_basisu_transcoder_stub nt_meshwire_stub nt_log_stub unity
)
if(EMSCRIPTEN OR (UNIX AND NOT APPLE))
    target_compile_definitions(test_skeletal_v1_gate PRIVATE $<$<NOT:$<CONFIG:Debug>>:NT_TEST_WRAP_ALLOC=1>)
    target_link_options(test_skeletal_v1_gate PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free>)
endif()
if(EMSCRIPTEN)
    target_compile_definitions(test_skeletal_v1_gate PRIVATE NT_TEST_ACCESS)
    nt_set_warning_flags(test_skeletal_v1_gate)
    nt_set_sanitizer_flags(test_skeletal_v1_gate)
    set_target_properties(test_skeletal_v1_gate PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/tests/${NT_PRESET_NAME}"
    )
    target_link_options(test_skeletal_v1_gate PRIVATE "SHELL:-sENVIRONMENT=node")
    if(NT_NODE_EXECUTABLE)
        add_test(NAME test_skeletal_v1_gate COMMAND "${NT_NODE_EXECUTABLE}" "$<TARGET_FILE:test_skeletal_v1_gate>")
    else()
        message(STATUS "Node.js not found; skipping CTest registration for test_skeletal_v1_gate")
    endif()
else()
    target_link_libraries(test_skeletal_v1_gate PRIVATE nt_fs_stub)
    nt_setup_test_target(test_skeletal_v1_gate)
endif()

# Crash output survives on EVERY test exe, incl. raw add_executable targets
# that bypass nt_setup_test_target (MSVC CRT buffers stdout to pipes).
get_directory_property(_nt_test_targets BUILDSYSTEM_TARGETS)
foreach(_nt_t IN LISTS _nt_test_targets)
    get_target_property(_nt_t_type ${_nt_t} TYPE)
    if(_nt_t_type STREQUAL "EXECUTABLE")
        target_sources(${_nt_t} PRIVATE "${NT_ENGINE_ROOT}/tests/unit/test_helpers/nt_test_unbuffered.c")
    endif()
endforeach()

# Every test gets a hang ceiling, including raw add_test registrations that
# bypass nt_setup_test_target. Tests with an explicit (larger) TIMEOUT keep it.
get_directory_property(_nt_all_tests TESTS)
foreach(_nt_t IN LISTS _nt_all_tests)
    get_test_property(${_nt_t} TIMEOUT _nt_t_timeout)
    if(NOT _nt_t_timeout)
        set_tests_properties(${_nt_t} PROPERTIES TIMEOUT 120)
    endif()
endforeach()

if(TARGET test_nt_ui_clay_debug_view)
    target_compile_definitions(test_nt_ui_clay_debug_view PRIVATE NT_TEST_CLAY_DEBUG_VIEW=$<BOOL:${NT_UI_CLAY_DEBUG_VIEW}>)
    target_compile_definitions(test_nt_ui_begin_end PRIVATE NT_TEST_CLAY_DEBUG_VIEW=$<BOOL:${NT_UI_CLAY_DEBUG_VIEW}>)
    target_compile_definitions(test_nt_ui_walker_custom PRIVATE NT_TEST_CLAY_DEBUG_VIEW=$<BOOL:${NT_UI_CLAY_DEBUG_VIEW}>)
endif()
