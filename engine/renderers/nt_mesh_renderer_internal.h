#ifndef NT_MESH_RENDERER_INTERNAL_H
#define NT_MESH_RENDERER_INTERNAL_H

#include "graphics/nt_gfx.h"
#include "material/nt_material.h"

#include <stdbool.h>
#include <stdint.h>

/* Precomputed XXH32("u_skin_matrices", 15, 0) -- avoids per-draw hashing and
 * NT_HASH_LABELS locking/allocation on the draw hot path while keeping direct
 * nt_mesh_renderer_draw_skinned init-free. */
#define NT_MESH_RENDERER_SKIN_NAME_HASH UINT32_C(0xCC5434D6)

/* Internal to engine/renderers/ -- shared by nt_mesh_renderer,
 * nt_mesh_renderer_draw_skinned, and nt_skinned_mesh_renderer. */
typedef struct {
    nt_material_t material;
    nt_mesh_t mesh;
    nt_pipeline_t pipeline;
    nt_vertex_input_t vertex_input;
    nt_instance_layout_t instance_layout;
    nt_buffer_t instances;
    uint32_t applied_material;
    uint32_t applied_draw;
} nt_mesh_draw_t;

bool nt_mesh_renderer_resolve(nt_mesh_draw_t *d, nt_material_t material, const nt_material_info_t *mi, nt_mesh_t mesh);
void nt_mesh_renderer_record(nt_mesh_draw_t *d, const nt_gfx_mesh_info_t *mesh_info, const nt_gfx_texture_binding_t *draw, uint32_t offset, uint32_t count);
void nt_mesh_renderer_draw_one(nt_mesh_t mesh, nt_material_t material, nt_instance_layout_t layout, nt_buffer_t instances, uint32_t offset, uint32_t count,
                               const nt_gfx_texture_binding_t *draw_texture);

#endif /* NT_MESH_RENDERER_INTERNAL_H */
