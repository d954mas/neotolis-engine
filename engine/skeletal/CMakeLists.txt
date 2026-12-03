# Header-only deformation binding ABI shared by skeletal_gpu, skeletal_bank, and skin_comp.
add_library(nt_deformation_binding INTERFACE)
target_sources(nt_deformation_binding INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/nt_deformation_binding.h")
target_include_directories(nt_deformation_binding INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nt_deformation_binding INTERFACE nt_gfx_interface)

nt_add_module(nt_skeletal LOG_DOMAIN "skeletal"
    nt_skeletal.c
    nt_skeletal.h
)

target_link_libraries(nt_skeletal PUBLIC nt_core nt_hash)
# The clip decoder reads the NANM wire format.
target_link_libraries(nt_skeletal PRIVATE nt_shared)
# The sampler's nlerp normalizes with sqrtf; on Linux/GNU ld libm is separate
# from libc (Windows/macOS fold it in). PUBLIC so a test over hand-built clip
# views links it too. Mirrors engine/math + engine/metrics.
if(NOT WIN32)
    target_link_libraries(nt_skeletal PUBLIC m)
endif()

target_compile_definitions(nt_skeletal PUBLIC NT_SKELETAL_CHECKS=$<BOOL:${NT_SKELETAL_CHECKS}>)
