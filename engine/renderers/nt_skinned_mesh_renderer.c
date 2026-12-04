#include "renderers/nt_skinned_mesh_renderer.h"

#include "comp_storage/nt_comp_storage.h"
#include "core/nt_assert.h"
#include "drawable_comp/nt_drawable_comp.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "renderers/nt_mesh_renderer_internal.h"
#include "skin_comp/nt_skin_comp.h"
#include "transform_comp/nt_transform_comp.h"

#include <string.h>

static struct {
    nt_instance_layout_t layout;
    uint32_t skin_name_hash;
} s_skinned_mesh_renderer; /* layout.id != 0 between init and shutdown */

void nt_skinned_mesh_renderer_init(void) {
    NT_ASSERT(s_skinned_mesh_renderer.layout.id == 0);
    s_skinned_mesh_renderer.layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);
    s_skinned_mesh_renderer.skin_name_hash = nt_hash32_str("u_skin_matrices").value;
}

void nt_skinned_mesh_renderer_shutdown(void) { memset(&s_skinned_mesh_renderer, 0, sizeof(s_skinned_mesh_renderer)); }

static uint32_t find_skinned_run_end(const nt_render_item_t *items, uint32_t leader, uint32_t end, uint32_t texture_id, nt_skin_comp_view_t skin_view) {
    uint32_t run_end = leader + 1;
    while (run_end < end && items[run_end].batch_key == items[leader].batch_key) {
        const uint16_t skin_index = skin_view.sparse_indices[nt_entity_index((nt_entity_t){.id = items[run_end].entity})];
        NT_ASSERT(skin_index != NT_INVALID_COMP_INDEX && "skinned render item: entity has no skin component");
        if (skin_view.bindings[skin_index].texture.id != texture_id) {
            break;
        }
        run_end++;
    }
    return run_end;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_skinned_mesh_renderer_draw_list(uint32_t stream, const nt_render_item_t *items, uint32_t count) {
    NT_ASSERT(s_skinned_mesh_renderer.layout.id != 0);
    /* A lost context can leave the deformation texture or a mesh 0; nothing would draw. */
    if (g_nt_gfx.context_lost) {
        return;
    }
    NT_ASSERT(stream >= NT_GFX_FRAME_VERTEX && stream < NT_GFX_FRAME_STREAM_COUNT && "draw_list: not a frame vertex stream");
    NT_ASSERT(count == 0 || items != NULL);
    /* Inline sparse reads per instance; each run leader goes through the asserting accessors. */
    const nt_transform_comp_view_t transform_view = nt_transform_comp_view();
    const nt_drawable_comp_view_t drawable_view = nt_drawable_comp_view();
    const nt_skin_comp_view_t skin_view = nt_skin_comp_view();
    nt_mesh_draw_t draw = {.instance_layout = s_skinned_mesh_renderer.layout, .instances = nt_gfx_frame_buffer(stream)};
    nt_gfx_texture_binding_t skin = {.name = {.value = s_skinned_mesh_renderer.skin_name_hash}, .sampler = NT_SAMPLER_DEFAULT};
    for (uint32_t run_start = 0, run_end = 0; run_start < count; run_start = run_end) {
        const nt_entity_t leader = {.id = items[run_start].entity};
        skin.texture = nt_skin_comp_handle(leader)->texture;
        const nt_material_t material = *nt_material_comp_handle(leader);
        const nt_mesh_t mesh = *nt_mesh_comp_handle(leader);
        NT_ASSERT(skin.texture.id != 0 && "skinned draw requires a deformation texture");
        run_end = find_skinned_run_end(items, run_start, count, skin.texture.id, skin_view); /* the run shares the leader's texture */
        const nt_material_info_t *mat_info = nt_material_get_info(material);
        const nt_gfx_mesh_info_t *mesh_info = nt_gfx_get_mesh_info(mesh);
        NT_ASSERT(mat_info != NULL && mesh_info != NULL && "skinned render item references a destroyed material or mesh");
        if (!nt_mesh_renderer_resolve(&draw, material, mat_info, mesh)) {
            continue;
        }

        const uint32_t instance_count = run_end - run_start;
        NT_ASSERT(instance_count <= UINT32_MAX / sizeof(nt_skinned_mesh_instance_t) && "skinned draw_list: run exceeds the frame storage address range");
        uint32_t offset = 0;
        nt_skinned_mesh_instance_t *dst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(stream, instance_count * (uint32_t)sizeof(nt_skinned_mesh_instance_t), 4, &offset);
        for (uint32_t i = run_start; i < run_end; i++, dst++) {
            const uint16_t entity_index = nt_entity_index((nt_entity_t){.id = items[i].entity});
            const uint16_t transform_index = transform_view.sparse_indices[entity_index];
            const uint16_t drawable_index = drawable_view.sparse_indices[entity_index];
            NT_ASSERT(transform_index != NT_INVALID_COMP_INDEX && "skinned render item: entity has no transform component");
            NT_ASSERT(drawable_index != NT_INVALID_COMP_INDEX && "skinned render item: entity has no drawable component");
            /* The leader passed its accessor and every follower the run scan's skin assert. */
            const nt_deformation_binding_t binding = skin_view.bindings[skin_view.sparse_indices[entity_index]];
            nt_mesh_instance_world_rows(dst->world_rows, transform_view.world_matrices[transform_index]);
            dst->skin_origins[0] = binding.x0;
            dst->skin_origins[1] = binding.y0;
            dst->skin_origins[2] = binding.x1;
            dst->skin_origins[3] = binding.y1;
            dst->skin_alpha = binding.alpha;
            dst->color = drawable_view.colors_packed[drawable_index];
        }
        nt_mesh_renderer_record(&draw, mesh_info, &skin, offset, instance_count);
    }
}
