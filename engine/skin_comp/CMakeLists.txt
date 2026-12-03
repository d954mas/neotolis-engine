nt_add_module(nt_skin_comp LOG_DOMAIN "skin_comp"
    nt_skin_comp.c
    nt_skin_comp.h
    nt_deformation_binding.h
)
# nt_gfx_interface for nt_texture_t in nt_deformation_binding_t; no skeletal_gpu dependency.
target_link_libraries(nt_skin_comp PUBLIC nt_comp_storage nt_gfx_interface)
