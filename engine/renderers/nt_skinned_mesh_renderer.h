#ifndef NT_SKINNED_MESH_RENDERER_H
#define NT_SKINNED_MESH_RENDERER_H

#include "renderers/nt_mesh_renderer.h"

/* Call after nt_gfx_init: registers nt_skinned_mesh_instance_layout, whose handle a new
 * nt_gfx_init invalidates, so shut down before it and init again after. */
void nt_skinned_mesh_renderer_init(void);
void nt_skinned_mesh_renderer_shutdown(void);

/* ECS adapter for skinned items: adjacent equal batch keys and equal deformation textures form
 * one run, packed into frame vertex stream `stream` from transform, drawable, and skin_comp, and
 * drawn with u_skin_matrices bound as the draw texture. Call after preparing deformation bindings
 * (nt_skeletal_gpu_flush for CPU palettes; render/architecture.md, Draw-phase command stream). */
void nt_skinned_mesh_renderer_draw_list(uint32_t stream, const nt_render_item_t *items, uint32_t count);

#endif /* NT_SKINNED_MESH_RENDERER_H */
