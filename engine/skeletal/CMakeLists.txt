# Three skeletal CMake targets keep CPU-only, pack-backed, and GPU builds
# independent without LTO. Inside nt_skeletal_gpu, nt_skeletal_gpu.c and
# nt_skeletal_bank.c remain separate TUs with no cross-references so non-LTO
# links pull only the deformation producer a build calls.

nt_add_module(nt_skeletal LOG_DOMAIN "skeletal"
    nt_skeletal.c
    nt_skeletal.h
    nt_skeletal_mat34.h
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
    nt_deformation_binding.h
    nt_skeletal_gpu.c
    nt_skeletal_gpu.h
    nt_skeletal_bank.c
    nt_skeletal_bank.h
    nt_skeletal_mat34.h
)
target_link_libraries(nt_skeletal_gpu PUBLIC nt_core nt_skeletal nt_gfx_interface)
target_link_libraries(nt_skeletal_gpu PRIVATE nt_half)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)
