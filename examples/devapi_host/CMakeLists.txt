add_executable(devapi_host main.c)
target_link_libraries(devapi_host PRIVATE nt_version)
# The host wires a REAL nt_ui "hud" so ui.* resolve against a probe-able tree; nt_ui pulls its full
# renderer chain (resource/font/material/atlas/sprite+text/nt_gfx) which must resolve at link even
# though the host never calls nt_ui_walk. The host inits nt_gfx and clears a color pattern each frame
# (no draw calls) for capture and the recorder.
# GNU ld is single-pass — list each CONSUMER before its PROVIDER: nt_devapi before nt_ui+nt_gfx, nt_ui
# before its renderer chain. nt_devapi is transitive via nt_devapi_net; pin it explicitly.
# Transport split (mirrors engine/devapi/CMakeLists.txt): web links nt_devapi_web (push/pull JS
# bridge, NO socket) + nt_platform_web; native links nt_devapi_net (TCP). Both consume nt_devapi_default.
if(EMSCRIPTEN)
    set(DEVAPI_HOST_TRANSPORT nt_devapi_web nt_platform_web)
else()
    set(DEVAPI_HOST_TRANSPORT nt_devapi_net)
endif()
target_link_libraries(devapi_host PRIVATE
    nt_core nt_app nt_input nt_window nt_log ${DEVAPI_HOST_TRANSPORT} nt_devapi_default
    nt_ui
    nt_sprite_renderer nt_text_renderer nt_material nt_font nt_atlas nt_resource
    # Obs providers must trail their consumers above for GNU ld single-pass.
    nt_metrics nt_log_ring
    # entity.set reaches these via describe()/apply(); only nt_entity is transitive, so list explicitly.
    nt_transform_comp nt_drawable_comp nt_comp_storage nt_entity nt_math
    nt_platform
    nt_gfx nt_basisu_transcoder_stub nt_meshwire_stub)
# nt_resource reads packs over nt_http on web and from nt_fs on native.
# Provider trails its consumer (nt_resource above) for GNU ld single-pass.
if(EMSCRIPTEN)
    target_link_libraries(devapi_host PRIVATE nt_http)
else()
    target_link_libraries(devapi_host PRIVATE nt_fs)
endif()

nt_configure_shell(devapi_host TITLE "DevAPI Host - Neotolis Engine")
if(EMSCRIPTEN)
    # fpng auto-detects non-x86 (EMSCRIPTEN) and takes its scalar path, but pin FPNG_NO_SSE=1 explicitly
    # so the WASM build never reaches the SSE intrinsics.
    target_compile_definitions(nt_fpng PRIVATE FPNG_NO_SSE=1)
endif()

# Strict warning and sanitizer policy
nt_set_warning_flags(devapi_host)
nt_set_sanitizer_flags(devapi_host)

# Per-project output: build/examples/devapi_host/[preset]/
set_target_properties(devapi_host PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build/examples/devapi_host/${NT_PRESET_NAME}"
)
