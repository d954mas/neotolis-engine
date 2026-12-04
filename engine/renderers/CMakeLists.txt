nt_add_module(nt_shape_renderer LOG_DOMAIN "shape_renderer"
    nt_shape_renderer.c
    nt_shape_renderer.h
)
target_link_libraries(nt_shape_renderer PUBLIC nt_core nt_math nt_gfx_interface)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)

# Base mesh renderer (static draw/draw_list + direct draw_skinned in a separate TU
# so non-skinned builds omit draw_skinned and direct skinned builds omit skin_comp).
nt_add_module(nt_mesh_renderer LOG_DOMAIN "mesh_renderer"
    nt_mesh_renderer.c
    nt_mesh_renderer.h
    nt_mesh_renderer_draw_skinned.c
    nt_mesh_renderer_internal.h
)
target_link_libraries(nt_mesh_renderer PUBLIC
    nt_core nt_render nt_entity nt_transform_comp nt_mesh_comp nt_material_comp nt_drawable_comp nt_material nt_resource
)
target_link_libraries(nt_mesh_renderer PRIVATE nt_hash)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)

# Additive ECS skinned-list adapter layered on nt_mesh_renderer + nt_skin_comp.
nt_add_module(nt_skinned_mesh_renderer LOG_DOMAIN "skinned_mesh_renderer"
    nt_skinned_mesh_renderer.c
    nt_skinned_mesh_renderer.h
)
target_link_libraries(nt_skinned_mesh_renderer PUBLIC
    nt_mesh_renderer nt_skin_comp
)
target_link_libraries(nt_skinned_mesh_renderer PRIVATE nt_hash)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)

nt_add_module(nt_text_renderer LOG_DOMAIN "text_renderer"
    nt_text_renderer.c
    nt_text_renderer.h
)
target_link_libraries(nt_text_renderer PUBLIC nt_core nt_font nt_material)
target_link_libraries(nt_text_renderer PRIVATE nt_utf8)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)

nt_add_module(nt_sprite_renderer LOG_DOMAIN "sprite_renderer"
    nt_sprite_renderer.c
    nt_sprite_renderer.h
)
target_link_libraries(nt_sprite_renderer PUBLIC
    nt_core nt_render nt_atlas nt_sprite_comp nt_drawable_comp nt_material_comp
    nt_transform_comp nt_material nt_entity nt_resource
)
# Note: nt_gfx linkage provided by consumer (game links nt_gfx, tests link nt_gfx_fake)
