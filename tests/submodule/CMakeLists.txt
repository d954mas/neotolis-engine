cmake_minimum_required(VERSION 3.21)
project(submodule_test LANGUAGES C)

# ENGINE_ROOT must be provided: path to neotolis-engine source root
# Usage: cmake -S tests/submodule -B build/submodule-test -DENGINE_ROOT=../..
if(NOT DEFINED ENGINE_ROOT)
    message(FATAL_ERROR "ENGINE_ROOT must be set to the engine source directory")
endif()

get_filename_component(ENGINE_ROOT "${ENGINE_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
include(${ENGINE_ROOT}/cmake/nt_toolchain_check.cmake)
add_subdirectory(${ENGINE_ROOT} ${CMAKE_BINARY_DIR}/engine)

add_executable(submodule_test main.c)
nt_set_sanitizer_flags(submodule_test)
target_link_libraries(submodule_test PRIVATE
    nt_skeletal_gpu
    nt_skeletal_assets
    nt_gfx_stub
    nt_basisu_transcoder_stub
    nt_resource
    nt_entity
    nt_comp_storage
    nt_material
    nt_sort
    nt_render
    nt_core
    nt_time
    nt_pool
    nt_hash
    # GNU ld resolves archives left-to-right, so swappable impls and nt_log must
    # trail every lib that references them (nt_resource -> nt_http/nt_fs -> nt_log).
    # Native list: nt_fs_stub does not exist under EMSCRIPTEN.
    nt_http_stub
    $<$<NOT:$<BOOL:${EMSCRIPTEN}>>:nt_fs_stub>
    nt_meshwire_stub
    nt_log_stub
)

add_subdirectory(ui)
add_subdirectory(skeletal)
