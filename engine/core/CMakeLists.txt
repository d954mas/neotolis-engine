nt_add_module(nt_core LOG_DOMAIN "core"
    nt_assert.c
    nt_core.c
    nt_core.h
    nt_assert.h
    nt_types.h
    nt_platform.h
)

# nt_shared headers used in nt_core's public API
target_link_libraries(nt_core PUBLIC nt_shared nt_log_interface)

# Components share the configuration without linking the introspection collector; headers that only
# name hash types see NT_HASH_LABELS without linking nt_hash.
target_compile_definitions(nt_core PUBLIC
    NT_ASSERT_MODE=${NT_ASSERT_MODE}
    NT_INTROSPECT_ENABLED=$<BOOL:${NT_INTROSPECT_ENABLED}>
    NT_INTROSPECT_WRITE_ENABLED=$<BOOL:${NT_INTROSPECT_WRITE_ENABLED}>
    NT_HASH_LABELS=$<BOOL:${NT_HASH_LABELS}>
    NT_INPUT_GAMEPAD_ENABLED=$<BOOL:${NT_INPUT_GAMEPAD_ENABLED}>
    $<$<BOOL:${NT_INPUT_GAMEPAD_ENABLED}>:NT_INPUT_MAX_GAMEPADS=${NT_INPUT_MAX_GAMEPADS}>
)

# Build identity for nt_engine_build_string / _preset_string (used by engine.info, logs, game).
target_compile_definitions(nt_core PRIVATE
    NT_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
    NT_PRESET_NAME="${NT_PRESET_NAME}"
)
