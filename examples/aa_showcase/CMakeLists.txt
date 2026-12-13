set(AA_SHOWCASE_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/build/examples/aa_showcase/${NT_PRESET_NAME}")
set(AA_SHOWCASE_ASSETS_DIR "${AA_SHOWCASE_OUTPUT_DIR}/assets")
set(AA_SHOWCASE_PACK_DIR "${CMAKE_SOURCE_DIR}/build/examples/aa_showcase")

add_executable(aa_showcase main.c)
target_link_libraries(aa_showcase PRIVATE nt_version)
if(NT_DEVAPI_ENABLED)
    if(EMSCRIPTEN)
        target_link_libraries(aa_showcase PRIVATE nt_devapi_web nt_devapi_default)
    else()
        target_link_libraries(aa_showcase PRIVATE nt_devapi_net nt_devapi_default)
    endif()
endif()
target_link_libraries(aa_showcase PRIVATE
    nt_core nt_app nt_input nt_window nt_math nt_log nt_shape_renderer nt_material nt_postfx_present
    nt_resource nt_atlas nt_hash nt_memory nt_sprite_renderer nt_text_renderer nt_font nt_ui
    nt_render nt_shared
)
target_include_directories(aa_showcase PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/generated")
if(EMSCRIPTEN)
    target_link_libraries(aa_showcase PRIVATE nt_platform_web nt_platform nt_gfx nt_http nt_clipboard_stub nt_basisu_transcoder_stub nt_meshwire_stub)
else()
    target_link_libraries(aa_showcase PRIVATE nt_gfx nt_http_stub nt_fs nt_clipboard_stub nt_platform nt_basisu_transcoder_stub nt_meshwire_stub)
endif()

nt_set_warning_flags(aa_showcase)
nt_set_sanitizer_flags(aa_showcase)

set_target_properties(aa_showcase PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AA_SHOWCASE_OUTPUT_DIR}"
)

if(NOT EMSCRIPTEN)
    add_executable(build_aa_showcase_packs build_packs.c)
    target_link_libraries(build_aa_showcase_packs PRIVATE nt_builder nt_log nt_meshwire)
    target_compile_definitions(build_aa_showcase_packs PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_set_static_crt(build_aa_showcase_packs)
    nt_set_warning_flags(build_aa_showcase_packs)
    nt_set_sanitizer_flags(build_aa_showcase_packs)
    set_target_properties(build_aa_showcase_packs PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${AA_SHOWCASE_OUTPUT_DIR}"
    )
endif()

nt_example_packs(
    NAME aa_showcase
    TARGET aa_showcase
    BUILDER build_aa_showcase_packs
    PACK_DIR "${AA_SHOWCASE_PACK_DIR}"
    ASSETS_DIR "${AA_SHOWCASE_ASSETS_DIR}"
    GENERATED_DIR generated
    PACKS aa_showcase.ntpack
)

if(NT_CDN_URL)
    target_compile_definitions(aa_showcase PRIVATE NT_CDN_URL="${NT_CDN_URL}")
endif()

nt_configure_shell(aa_showcase TITLE "Anti-aliasing Showcase - Neotolis Engine")
