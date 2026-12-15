set(GAMEPAD_SHOWCASE_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/build/examples/gamepad_showcase/${NT_PRESET_NAME}")
set(GAMEPAD_SHOWCASE_ASSETS_DIR "${GAMEPAD_SHOWCASE_OUTPUT_DIR}/assets")
set(GAMEPAD_SHOWCASE_PACK_DIR "${CMAKE_SOURCE_DIR}/build/examples/gamepad_showcase")

add_executable(gamepad_showcase main.c gamepad_inspector.c)
target_link_libraries(gamepad_showcase PRIVATE nt_version)
if(NT_DEVAPI_ENABLED)
    if(EMSCRIPTEN)
        target_link_libraries(gamepad_showcase PRIVATE nt_devapi_web nt_devapi_default)
    else()
        target_link_libraries(gamepad_showcase PRIVATE nt_devapi_net nt_devapi_default)
    endif()
endif()
target_link_libraries(gamepad_showcase PRIVATE
    nt_core nt_app nt_input nt_window nt_math nt_log nt_shape_renderer nt_material
    nt_resource nt_atlas nt_hash nt_memory nt_sprite_renderer nt_text_renderer nt_font nt_ui
    nt_render nt_shared
)
target_include_directories(gamepad_showcase PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/generated")
if(EMSCRIPTEN)
    target_link_libraries(gamepad_showcase PRIVATE nt_platform_web nt_platform nt_gfx nt_http nt_clipboard_stub nt_basisu_transcoder_stub nt_meshwire_stub)
else()
    target_link_libraries(gamepad_showcase PRIVATE nt_gfx nt_http_stub nt_fs nt_clipboard_stub nt_platform nt_basisu_transcoder_stub nt_meshwire_stub)
endif()

nt_set_warning_flags(gamepad_showcase)
nt_set_sanitizer_flags(gamepad_showcase)

set_target_properties(gamepad_showcase PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${GAMEPAD_SHOWCASE_OUTPUT_DIR}"
)

if(NOT EMSCRIPTEN)
    add_executable(build_gamepad_showcase_packs build_packs.c)
    target_link_libraries(build_gamepad_showcase_packs PRIVATE nt_builder nt_log nt_meshwire)
    target_compile_definitions(build_gamepad_showcase_packs PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_set_static_crt(build_gamepad_showcase_packs)
    nt_set_warning_flags(build_gamepad_showcase_packs)
    nt_set_sanitizer_flags(build_gamepad_showcase_packs)
    set_target_properties(build_gamepad_showcase_packs PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${GAMEPAD_SHOWCASE_OUTPUT_DIR}"
    )
endif()

nt_example_packs(
    NAME gamepad_showcase
    TARGET gamepad_showcase
    BUILDER build_gamepad_showcase_packs
    PACK_DIR "${GAMEPAD_SHOWCASE_PACK_DIR}"
    ASSETS_DIR "${GAMEPAD_SHOWCASE_ASSETS_DIR}"
    GENERATED_DIR generated
    PACKS gamepad_showcase.ntpack
)

if(EMSCRIPTEN AND NT_CDN_URL)
    target_compile_definitions(gamepad_showcase PRIVATE NT_CDN_URL="${NT_CDN_URL}")
endif()

nt_configure_shell(gamepad_showcase TITLE "Gamepad Showcase - Neotolis Engine")

# Keep attribution beside both native and web distributions, not just in source.
configure_file(CREDITS.md "${GAMEPAD_SHOWCASE_OUTPUT_DIR}/CREDITS.md" COPYONLY)
configure_file(README.md "${GAMEPAD_SHOWCASE_OUTPUT_DIR}/README.md" COPYONLY)
file(GLOB GAMEPAD_LICENSES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/licenses/*")
foreach(GAMEPAD_LICENSE IN LISTS GAMEPAD_LICENSES)
    get_filename_component(GAMEPAD_LICENSE_NAME "${GAMEPAD_LICENSE}" NAME)
    configure_file("${GAMEPAD_LICENSE}" "${GAMEPAD_SHOWCASE_OUTPUT_DIR}/licenses/${GAMEPAD_LICENSE_NAME}" COPYONLY)
endforeach()
