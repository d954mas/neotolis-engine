nt_add_module(nt_skeletal_bank LOG_DOMAIN "skeletal_bank"
    nt_skeletal_bank.c
    nt_skeletal_bank.h
)
target_link_libraries(nt_skeletal_bank PUBLIC nt_core nt_skeletal nt_deformation_binding)
target_link_libraries(nt_skeletal_bank PRIVATE nt_half)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)
