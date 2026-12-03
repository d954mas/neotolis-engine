# Engine directory policy does not propagate back up into its embedding project.
get_directory_property(_nt_skel_link_options DIRECTORY "${ENGINE_ROOT}" LINK_OPTIONS)
get_directory_property(_nt_skel_compile_options DIRECTORY "${ENGINE_ROOT}" COMPILE_OPTIONS)
get_directory_property(_nt_skel_compile_definitions DIRECTORY "${ENGINE_ROOT}" COMPILE_DEFINITIONS)

function(nt_add_skeletal_composition name mode)
    add_executable(${name} composition.c)
    nt_set_warning_flags(${name})
    nt_set_sanitizer_flags(${name})
    nt_set_static_crt(${name})
    target_compile_options(${name} PRIVATE ${_nt_skel_compile_options})
    target_compile_definitions(${name} PRIVATE
        ${_nt_skel_compile_definitions}
        NT_SKEL_COMP_MODE=${mode})
    target_link_options(${name} PRIVATE ${_nt_skel_link_options})

    if(mode EQUAL 1)
        # Headless CPU only: nt_skeletal without resource, gfx, or renderer.
        target_link_libraries(${name} PRIVATE nt_skeletal nt_hash nt_core nt_log_stub)
    else()
        if(mode EQUAL 0)
            target_link_libraries(${name} PRIVATE nt_mesh_renderer)
        elseif(mode EQUAL 2)
            target_link_libraries(${name} PRIVATE nt_skinned_mesh_renderer nt_skeletal_gpu nt_skeletal_assets nt_skeletal nt_skin_comp)
        elseif(mode EQUAL 3)
            target_link_libraries(${name} PRIVATE nt_skinned_mesh_renderer nt_skeletal_bank nt_skin_comp)
        elseif(mode EQUAL 4)
            target_link_libraries(${name} PRIVATE nt_skinned_mesh_renderer nt_skeletal_bank nt_skeletal_gpu nt_skeletal_assets nt_skeletal nt_skin_comp)
        endif()
        target_link_libraries(${name} PRIVATE
            nt_material nt_resource nt_entity nt_transform_comp nt_mesh_comp nt_material_comp
            nt_drawable_comp nt_comp_storage nt_render nt_sort nt_math nt_hash nt_pool nt_core
            nt_memory nt_time nt_gfx_stub nt_basisu_transcoder_stub nt_meshwire_stub nt_http_stub)
        if(NOT EMSCRIPTEN)
            target_link_libraries(${name} PRIVATE nt_fs_stub)
        endif()
        target_link_libraries(${name} PRIVATE nt_log_stub)
    endif()

    if(NOT WIN32)
        target_link_libraries(${name} PRIVATE m)
    endif()
    set_target_properties(${name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/out")
    if(EMSCRIPTEN)
        target_link_options(${name} PRIVATE
            --emit-symbol-map
            "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/out/${name}.map")
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/out/${name}.paths"
            CONTENT "$<TARGET_FILE:${name}>\n$<TARGET_FILE_DIR:${name}>/$<TARGET_FILE_BASE_NAME:${name}>.wasm\n$<TARGET_FILE:${name}>.symbols\n")
    endif()
endfunction()

nt_add_skeletal_composition(skeletal_none 0)
nt_add_skeletal_composition(skeletal_cpu 1)
nt_add_skeletal_composition(skeletal_cpu_render 2)
nt_add_skeletal_composition(skeletal_baked_render 3)
nt_add_skeletal_composition(skeletal_full 4)

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/archives.txt"
    CONTENT "$<TARGET_FILE:nt_skeletal>\n$<TARGET_FILE:nt_skeletal_bank>\n$<TARGET_FILE:nt_mesh_renderer>\n$<TARGET_FILE:nt_skin_comp>\n$<TARGET_FILE:nt_skeletal_gpu>\n$<TARGET_FILE:nt_skinned_mesh_renderer>\n$<TARGET_FILE:nt_skeletal_assets>\n")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/executables.txt"
    CONTENT "$<TARGET_FILE:skeletal_none>\n$<TARGET_FILE:skeletal_cpu>\n$<TARGET_FILE:skeletal_cpu_render>\n$<TARGET_FILE:skeletal_baked_render>\n$<TARGET_FILE:skeletal_full>\n")
