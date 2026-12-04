nt_add_module(nt_skin_comp LOG_DOMAIN "skin_comp"
    nt_skin_comp.c
    nt_skin_comp.h
)
target_link_libraries(nt_skin_comp PUBLIC nt_comp_storage nt_deformation_binding)
