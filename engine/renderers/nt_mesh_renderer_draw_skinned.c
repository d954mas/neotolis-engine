#include "renderers/nt_mesh_renderer.h"

#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "nt_vertex_locations.h"
#include "renderers/nt_mesh_renderer_internal.h"

/* clang-format off */
const nt_vertex_layout_t nt_skinned_mesh_instance_layout = {
    .attr_count = 6,
    .stride = sizeof(nt_skinned_mesh_instance_t),
    .attrs = {
        {.location = NT_INST_LOC_WORLD_ROW0, .type = NT_VERTEX_FLOAT, .count = 4, .offset = 0},
        {.location = NT_INST_LOC_WORLD_ROW1, .type = NT_VERTEX_FLOAT, .count = 4, .offset = 16},
        {.location = NT_INST_LOC_WORLD_ROW2, .type = NT_VERTEX_FLOAT, .count = 4, .offset = 32},
        {.location = NT_INST_LOC_SKIN_FRAMES, .type = NT_VERTEX_UINT16, .count = 4, .offset = offsetof(nt_skinned_mesh_instance_t, skin_origins)},
        {.location = NT_INST_LOC_SKIN_ALPHA, .type = NT_VERTEX_FLOAT, .count = 1, .offset = offsetof(nt_skinned_mesh_instance_t, skin_alpha)},
        {.location = NT_INST_LOC_COLOR, .type = NT_VERTEX_UINT8, .count = 4, .normalized = true, .offset = offsetof(nt_skinned_mesh_instance_t, color)},
    },
};
/* clang-format on */

void nt_mesh_renderer_draw_skinned(nt_mesh_t mesh, nt_material_t material, nt_texture_t deformation, nt_instance_layout_t layout, nt_buffer_t instances, uint32_t offset, uint32_t count) {
    /* A lost context can leave the deformation texture or a mesh 0; nothing would draw. */
    if (g_nt_gfx.context_lost) {
        return;
    }
    NT_ASSERT(nt_gfx_texture_ready(deformation) && "skinned draw requires a ready deformation texture");
    const nt_gfx_texture_binding_t skin = {.name = {.value = NT_MESH_RENDERER_SKIN_NAME_HASH}, .texture = deformation, .sampler = NT_SAMPLER_DEFAULT};
    nt_mesh_renderer_draw_one(mesh, material, layout, instances, offset, count, &skin);
}
