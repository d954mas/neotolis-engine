# All skeletal runtime modules live in engine/skeletal/ while remaining separate
# CMake targets so games link only the pieces they use without LTO.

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

nt_add_module(nt_skeletal_assets LOG_DOMAIN "skeletal"
    nt_skeletal_assets.c
    nt_skeletal_assets.h
)
# The adapters are the only skeletal code that knows about packs: nt_skeletal
# itself stays free of nt_resource so a headless CPU build links no pack code.
target_link_libraries(nt_skeletal_assets PUBLIC nt_skeletal nt_resource)
target_link_libraries(nt_skeletal_assets PRIVATE nt_pool nt_shared)

nt_add_module(nt_skeletal_gpu LOG_DOMAIN "skeletal_gpu"
    nt_skeletal_gpu.c
    nt_skeletal_gpu.h
)
# nt_skeletal only for the nt_skeletal_mat34_t layout; no kernel is called.
target_link_libraries(nt_skeletal_gpu PUBLIC nt_core nt_skeletal nt_deformation_binding)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)

nt_add_module(nt_skeletal_bank LOG_DOMAIN "skeletal_bank"
    nt_skeletal_bank.c
    nt_skeletal_bank.h
)
target_link_libraries(nt_skeletal_bank PUBLIC nt_core nt_skeletal nt_deformation_binding)
target_link_libraries(nt_skeletal_bank PRIVATE nt_half)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)
