#ifndef NT_MESH_RENDERER_INTERNAL_H
#define NT_MESH_RENDERER_INTERNAL_H

#include "graphics/nt_gfx.h"
#include "material/nt_material.h"

#include <stdint.h>

/* Precomputed XXH32("u_skin_matrices", 15, 0) -- avoids per-draw hashing and
 * NT_HASH_LABELS locking/allocation on the draw hot path while keeping direct
 * nt_mesh_renderer_draw_skinned init-free. */
#define NT_MESH_RENDERER_SKIN_NAME_HASH UINT32_C(0xCC5434D6)

/* Internal to engine/renderers/ -- shared by nt_mesh_renderer and
 * nt_mesh_renderer_draw_skinned. The caller has checked g_nt_gfx.context_lost. */
void nt_mesh_renderer_draw_one(nt_mesh_t mesh, nt_material_t material, nt_instance_layout_t layout, nt_buffer_t instances, uint32_t offset, uint32_t count,
                               const nt_gfx_texture_binding_t *draw_texture);

#endif /* NT_MESH_RENDERER_INTERNAL_H */
