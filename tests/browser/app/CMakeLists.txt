# browser_smoke -- minimal standalone web target the Playwright browser specs drive through
# window.__nt hooks. Reuses the ui_showcase pack (same generated asset ids) and builds its own
# Basis fixture pack for the admission set of this configure.

set(BROWSER_APP_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/build/tests/browser/app/${NT_PRESET_NAME}")
set(BROWSER_APP_ASSETS_DIR "${BROWSER_APP_OUTPUT_DIR}/assets")
# Shared pack location -- the native ui_showcase build writes the pack here; we copy from it.
set(UI_SHOWCASE_PACK_DIR "${CMAKE_SOURCE_DIR}/build/examples/ui_showcase")
# The Basis fixture is bound to the NT_BASISU_HAS_* set: a native configure of one set
# produces it, the wasm configure of the same set copies it, other sets never see it.
set(BROWSER_FIXTURE_PACK_DIR "${CMAKE_SOURCE_DIR}/build/tests/browser/fixtures/${NT_BASISU_SET_TAG}")

# Embed assets/shaders/common/skin.glsl at configure time so browser_smoke (including tidy-ci) tests the exact engine shader.
set(SKIN_GLSL_SOURCE "${CMAKE_SOURCE_DIR}/assets/shaders/common/skin.glsl")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SKIN_GLSL_SOURCE}")
file(READ "${SKIN_GLSL_SOURCE}" _skin_glsl_src)
string(REPLACE "#pragma once" "" _skin_glsl_src "${_skin_glsl_src}")
string(REPLACE "#include \"nt/locations.glsl\"" "" _skin_glsl_src "${_skin_glsl_src}")
string(HEX "${_skin_glsl_src}" _skin_glsl_hex)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _skin_glsl_bytes "${_skin_glsl_hex}")
set(_skin_glsl_hdr "${CMAKE_CURRENT_BINARY_DIR}/generated/nt_skin_glsl_embed.h")
set(_skin_glsl_content "/* Generated from assets/shaders/common/skin.glsl */\nstatic const char k_nt_skin_glsl[] = {${_skin_glsl_bytes}0x00};\n")
set(_skin_glsl_existing "")
if(EXISTS "${_skin_glsl_hdr}")
    file(READ "${_skin_glsl_hdr}" _skin_glsl_existing)
endif()
if(NOT _skin_glsl_existing STREQUAL _skin_glsl_content)
    file(WRITE "${_skin_glsl_hdr}" "${_skin_glsl_content}")
endif()

# EXCLUDE_FROM_ALL: browser tests build this target explicitly; regular game builds omit its hooks.
add_executable(browser_smoke EXCLUDE_FROM_ALL main.c shape_probe.c mesh_probe.c skeletal_bank_probe.c contents_probe.c present_probe.c)
target_link_libraries(browser_smoke PRIVATE
    nt_core nt_app nt_input nt_window nt_math nt_log nt_time nt_resource
    nt_material nt_shared nt_atlas
    nt_ui_rich nt_sprite_renderer nt_text_renderer nt_shape_renderer nt_font nt_ui
    nt_render nt_hash nt_memory nt_metrics
    nt_mesh_renderer nt_skeletal nt_skeletal_gpu nt_postfx_present
)
target_compile_definitions(browser_smoke PRIVATE NT_TEST_PRESET_NAME="${NT_PRESET_NAME}")
# Reuse the showcase's generated asset header (ui_showcase.h) and the embedded skin.glsl header.
target_include_directories(browser_smoke PRIVATE
    "${CMAKE_SOURCE_DIR}/examples/ui_showcase/generated"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
if(TARGET ui_showcase_pack_build)
    add_dependencies(browser_smoke ui_showcase_pack_build)
endif()

# nt_clipboard (real, per platform): nt_ui links nt_clipboard_interface; the exe picks the real impl
# so Ctrl+C/X/V work in the field. web = async cache-on-paste, native = glfw.
# The real transcoder (not the stub): the fixture pack's Basis textures are the activation fixture.
if(EMSCRIPTEN)
    target_link_libraries(browser_smoke PRIVATE nt_platform_web nt_platform nt_gfx nt_http nt_clipboard nt_basisu_transcoder nt_meshwire_stub nt_crash)
else()
    target_link_libraries(browser_smoke PRIVATE nt_gfx nt_http_stub nt_fs nt_clipboard nt_platform nt_basisu_transcoder nt_meshwire_stub)
endif()

nt_set_warning_flags(browser_smoke)
nt_set_sanitizer_flags(browser_smoke)
set_target_properties(browser_smoke PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${BROWSER_APP_OUTPUT_DIR}")

# Basis fixture producer (native only); nt_example_packs wires build and copy.
if(NOT EMSCRIPTEN)
    add_executable(build_browser_fixture_pack build_fixture_pack.c)
    target_link_libraries(build_browser_fixture_pack PRIVATE nt_builder nt_log nt_meshwire)
    target_compile_definitions(build_browser_fixture_pack PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_set_static_crt(build_browser_fixture_pack)
    nt_set_warning_flags(build_browser_fixture_pack)
    nt_set_sanitizer_flags(build_browser_fixture_pack)
    set_target_properties(build_browser_fixture_pack PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${BROWSER_APP_OUTPUT_DIR}")
endif()
nt_example_packs(
    NAME browser_fixture
    TARGET browser_smoke
    BUILDER build_browser_fixture_pack
    PACK_DIR "${BROWSER_FIXTURE_PACK_DIR}"
    ASSETS_DIR "${BROWSER_APP_ASSETS_DIR}"
    PACKS basis_fixture.ntpack
)

# Copy the existing showcase pack into this target's assets/. It is produced by a prior native
# ui_showcase build (the builder can't run under wasm): a plain copy of the existing file; if it
# isn't there yet, report it (build the native preset first).
set(UI_SHOWCASE_PACK_SOURCE "${UI_SHOWCASE_PACK_DIR}/ui_showcase.ntpack")
if(EXISTS "${UI_SHOWCASE_PACK_SOURCE}")
    add_custom_command(
        OUTPUT "${BROWSER_APP_ASSETS_DIR}/ui_showcase.ntpack"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${BROWSER_APP_ASSETS_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${UI_SHOWCASE_PACK_SOURCE}" "${BROWSER_APP_ASSETS_DIR}/ui_showcase.ntpack"
        DEPENDS "${UI_SHOWCASE_PACK_SOURCE}"
        COMMENT "Copying ui_showcase.ntpack -> tests/browser/app/${NT_PRESET_NAME}/assets/"
    )
    add_custom_target(browser_smoke_showcase_pack DEPENDS "${BROWSER_APP_ASSETS_DIR}/ui_showcase.ntpack")
    add_dependencies(browser_smoke browser_smoke_showcase_pack)
else()
    # STATUS (not WARNING): the pack is absent on a fresh configure (it's produced by a later
    # native example build). The browser-test CI job builds the pack BEFORE configuring wasm,
    # so the copy lands; this branch is just the cold-configure path and must not look alarming.
    message(STATUS
        "browser_smoke: pack not found at ${UI_SHOWCASE_PACK_SOURCE} yet "
        "(build the native example preset first; it produces the pack).")
endif()

# Optional CDN base URL (mirrors ui_showcase).
if(NT_CDN_URL)
    target_compile_definitions(browser_smoke PRIVATE NT_CDN_URL="${NT_CDN_URL}")
endif()

# The hooks are always compiled in the wasm build (this app's whole purpose): NO test-hooks gate.
nt_configure_shell(browser_smoke TITLE "Browser Smoke - Neotolis Engine")
