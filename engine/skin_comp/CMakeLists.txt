# Header-only deformation binding ABI shared by skin_comp, skeletal_gpu, and skeletal_bank.
add_library(nt_deformation_binding INTERFACE)
target_sources(nt_deformation_binding INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/nt_deformation_binding.h")
target_include_directories(nt_deformation_binding INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nt_deformation_binding INTERFACE nt_gfx_interface)

nt_add_module(nt_skin_comp LOG_DOMAIN "skin_comp"
    nt_skin_comp.c
    nt_skin_comp.h
)
target_link_libraries(nt_skin_comp PUBLIC nt_comp_storage nt_deformation_binding)
