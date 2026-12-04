/* Skeletal link-composition witnesses:
 *   0 = no-animation baseline (ordinary mesh renderer)
 *   1 = headless CPU only (nt_skeletal, no gfx/resource)
 *   2 = CPU + render (skeletal + assets + gpu + skinned renderer, no bank)
 *   3 = baked + render (skeletal_bank + skinned renderer, no skeletal_gpu/assets)
 *   4 = full v1 (CPU + bank + render)
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if NT_SKEL_COMP_MODE != 1
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "transform_comp/nt_transform_comp.h"
#endif

#if NT_SKEL_COMP_MODE >= 1
#include "skeletal/nt_skeletal.h"
#endif
#if NT_SKEL_COMP_MODE == 2 || NT_SKEL_COMP_MODE == 4
#include "skeletal/nt_skeletal_assets.h"
#include "skeletal/nt_skeletal_gpu.h"
#endif
#if NT_SKEL_COMP_MODE == 3 || NT_SKEL_COMP_MODE == 4
#include "skeletal/nt_skeletal_bank.h"
#endif
#if NT_SKEL_COMP_MODE >= 2
#include "renderers/nt_skinned_mesh_renderer.h"
#include "skin_comp/nt_skin_comp.h"
#endif

static volatile float s_checksum;

#if NT_SKEL_COMP_MODE != 1
typedef void (*draw_list_fn)(uint32_t, const nt_render_item_t *, uint32_t);
static draw_list_fn volatile s_draw_static = nt_mesh_renderer_draw_list;
#endif
#if NT_SKEL_COMP_MODE == 1 || NT_SKEL_COMP_MODE == 2 || NT_SKEL_COMP_MODE == 4
typedef void (*sample_fn)(const nt_skeletal_clip_t *, double, nt_skeletal_trs_t *);
typedef void (*fk_fn)(const nt_skeletal_skeleton_t *, const nt_skeletal_trs_t *, nt_skeletal_mat34_t *, uint16_t, uint16_t);
typedef void (*mix_fn)(const nt_skeletal_mix_input_t *, uint32_t, const nt_skeletal_trs_t *, uint16_t, nt_skeletal_trs_t *);
typedef void (*palette_fn)(const nt_skin_binding_t *, const nt_skeletal_mat34_t *, uint16_t, nt_skeletal_mat34_t *, uint16_t);
static sample_fn volatile s_sample = nt_skeletal_sample;
static fk_fn volatile s_fk = nt_skeletal_fk;
static mix_fn volatile s_mix = nt_skeletal_mix;
static palette_fn volatile s_palette = nt_skin_palette_build;
#endif
#if NT_SKEL_COMP_MODE >= 2
typedef void (*draw_skinned_fn)(nt_mesh_t, nt_material_t, nt_texture_t, nt_instance_layout_t, nt_buffer_t, uint32_t, uint32_t);
static draw_list_fn volatile s_draw_skinned = nt_skinned_mesh_renderer_draw_list;
static draw_skinned_fn volatile s_draw_skinned_direct = nt_mesh_renderer_draw_skinned;
#endif
#if NT_SKEL_COMP_MODE == 2 || NT_SKEL_COMP_MODE == 4
typedef uint32_t (*act_fn)(const uint8_t *, uint32_t);
typedef void (*deact_fn)(uint32_t);
typedef const nt_skeletal_skeleton_t *(*view_skel_fn)(nt_resource_t);
typedef const nt_skin_binding_t *(*view_skin_fn)(nt_resource_t);
typedef const nt_skeletal_clip_t *(*view_clip_fn)(nt_resource_t);
typedef void (*gpu_op_fn)(nt_skeletal_gpu_t *);
static act_fn volatile s_act_skel = nt_skeletal_assets_activate_skeleton;
static act_fn volatile s_act_skin = nt_skeletal_assets_activate_skin_binding;
static act_fn volatile s_act_clip = nt_skeletal_assets_activate_clip;
static deact_fn volatile s_deact = nt_skeletal_assets_deactivate;
static view_skel_fn volatile s_view_skel = nt_skeletal_assets_skeleton;
static view_skin_fn volatile s_view_skin = nt_skeletal_assets_skin_binding;
static view_clip_fn volatile s_view_clip = nt_skeletal_assets_clip;
static gpu_op_fn volatile s_gpu_flush = nt_skeletal_gpu_flush;
static gpu_op_fn volatile s_gpu_restore = nt_skeletal_gpu_restore_gpu;
#endif
#if NT_SKEL_COMP_MODE == 3 || NT_SKEL_COMP_MODE == 4
typedef void (*bank_bake_fn)(nt_skeletal_bank_t *, const nt_skeletal_bank_desc_t *);
typedef nt_deformation_binding_t (*bank_lookup_fn)(const nt_skeletal_bank_t *, uint32_t, double);
static bank_bake_fn volatile s_bank_bake = nt_skeletal_bank_bake;
static bank_lookup_fn volatile s_bank_lookup = nt_skeletal_bank_lookup;
#endif

#if NT_SKEL_COMP_MODE >= 1
static float run_cpu_witness(double dt) {
    static const uint16_t parent[2] = {NT_SKELETAL_NO_PARENT, 0};
    static const uint16_t subtree_end[2] = {2, 2};
    static const uint32_t joint_id[2] = {0x11111111U, 0x22222222U};
    static const nt_skeletal_trs_t rest[2] = {
        {{0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
        {{0.0F, 0.5F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    };
    static const uint16_t q_joint[1] = {1};
    static const float blocks[2][4] = {
        {0.0F, 0.0F, 0.0F, 1.0F},
        {0.0F, 0.0F, 0.70710678F, 0.70710678F},
    };
    static const uint16_t remap[2] = {0, 1};
    static const nt_skeletal_mat34_t inv_bind[2] = {
        {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, -1.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
        {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, -1.5F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
    };

    nt_skeletal_skeleton_t skel = {.parent = parent, .subtree_end = subtree_end, .joint_id = joint_id, .rest = rest, .joint_count = 2};
#if NT_SKEL_COMP_MODE == 1
    uint8_t rig_scratch[NT_SKELETAL_RIG_ID_BYTES(2)];
    skel.rig_compat_id = nt_skeletal_rig_compat_id(&skel, rig_scratch, sizeof rig_scratch);
#else
    /* Packed-asset runtime builds read rig_compat_id from NSKL/NSKN/NANM headers. */
    skel.rig_compat_id = (nt_hash64_t){0x123456789ABCDEF0ULL};
#endif

    const nt_skeletal_clip_t clip = {
        .rig_compat_id = skel.rig_compat_id,
        .duration = 1.0,
        .base = rest,
        .blocks = &blocks[0][0],
        .q_joint = q_joint,
        .s_max = 1.0F,
        .sample_count = 2,
        .joint_count = 2,
        .n_q = 1,
    };
    const nt_skin_binding_t binding = {
        .rig_compat_id = skel.rig_compat_id,
        .remap = remap,
        .inverse_bind = inv_bind,
        .palette_count = 2,
    };

    nt_skeletal_track_t track = {.time = 0.0, .duration = clip.duration, .speed = 1.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING};
    nt_skeletal_tracks_advance(&track, 1U, dt);

    float sum = 0.0F;
#if NT_SKEL_COMP_MODE == 1 || NT_SKEL_COMP_MODE == 2 || NT_SKEL_COMP_MODE == 4
    nt_skeletal_trs_t sampled[2];
    nt_skeletal_trs_t mixed[2];
    nt_skeletal_trs_t final_local[2];
    s_sample(&clip, track.time, sampled);
    const nt_skeletal_mix_input_t inputs[2] = {{.pose = rest, .weights = NULL, .gain = 0.25F}, {.pose = sampled, .weights = NULL, .gain = 0.75F}};
    s_mix(inputs, 2U, rest, 2U, mixed);
    nt_skeletal_override(mixed, sampled, NULL, 0.5F, 2U, final_local);

    nt_skeletal_mat34_t model[2];
    nt_skeletal_mat34_t palette[2];
    s_fk(&skel, final_local, model, 0U, 2U);
    s_palette(&binding, model, 2U, palette, 2U);
    sum += palette[1].r[0][0] + palette[1].r[1][1] + palette[1].r[0][3] + palette[1].r[1][3];
#endif

#if NT_SKEL_COMP_MODE == 2 || NT_SKEL_COMP_MODE == 4
    nt_skeletal_gpu_t gpu = {0};
    nt_skeletal_gpu_init(&gpu, &(nt_skeletal_gpu_desc_t){.width = 16, .height = 2});
    nt_skeletal_gpu_begin_frame(&gpu);
    nt_deformation_binding_t def = {0};
    nt_skeletal_mat34_t *dst = nt_skeletal_gpu_reserve(&gpu, 2U, &def);
    s_palette(&binding, model, 2U, dst, 2U);
    s_gpu_flush(&gpu);
    sum += (float)def.x0 + def.alpha + dst[1].r[0][3];
    nt_skeletal_gpu_shutdown(&gpu);
#endif

#if NT_SKEL_COMP_MODE == 3 || NT_SKEL_COMP_MODE == 4
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_clip_t clip_storage[1];
    const nt_skeletal_clip_t *clips[1] = {&clip};
    s_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                           .skeleton = &skel,
                           .binding = &binding,
                           .clips = clips,
                           .clip_storage = clip_storage,
                           .clip_count = 1U,
                           .format = NT_TEXTURE_FORMAT_RGBA32F,
                           .width = 0,
                       });
    const nt_deformation_binding_t bdef = s_bank_lookup(&bank, 0U, track.time);
    sum += (float)bdef.x1 + bdef.alpha;
    nt_skeletal_bank_shutdown(&bank);
#endif
    return sum;
}
#endif

int main(int argc, char **argv) {
    (void)argv;
    const double dt = (argc > 1) ? 0.5 : 0.25;
    float sum = 1.0F;

#if NT_SKEL_COMP_MODE != 1
    if (s_draw_static == NULL) {
        return 1;
    }
    nt_gfx_desc_t gfx = nt_gfx_desc_defaults();
    nt_gfx_init(&gfx);
    /* nt_gfx_stub returns invalid texture handles; lost-context state lets
     * skeletal_gpu exercise staging/reserve and lets skeletal_bank run Pass 1
     * layout + lookup while keeping Pass 2 linked without GPU textures. */
    g_nt_gfx.initialized = true;
    g_nt_gfx.context_lost = true;
    g_nt_gfx.gpu_caps.max_texture_size = 2048U;
    g_nt_gfx.last_frame.frame_sequence = 1U;
    g_nt_gfx.counters.frame_sequence = 2U;
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 4});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 4});
    nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = 4});
    nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = 4});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 4});
#if NT_SKEL_COMP_MODE >= 2
    if (s_draw_skinned == NULL || s_draw_skinned_direct == NULL) {
        return 2;
    }
    nt_skin_comp_init(&(nt_skin_comp_desc_t){.capacity = 4});
#endif
#if NT_SKEL_COMP_MODE == 2 || NT_SKEL_COMP_MODE == 4
    if (s_act_skel == NULL || s_act_skin == NULL || s_act_clip == NULL || s_deact == NULL || s_view_skel == NULL || s_view_skin == NULL || s_view_clip == NULL || s_gpu_restore == NULL) {
        return 3;
    }
    nt_skeletal_assets_init(4U);
#endif
    nt_material_init(&(nt_material_desc_t){.max_materials = 4});
    nt_mesh_renderer_init();
#if NT_SKEL_COMP_MODE >= 2
    nt_skinned_mesh_renderer_init();
#endif
    nt_gfx_begin_frame();
    const nt_entity_t e = nt_entity_create();
    (void)nt_transform_comp_add(e);
    (void)nt_mesh_comp_add(e);
    (void)nt_material_comp_add(e);
    (void)nt_drawable_comp_add(e);
#if NT_SKEL_COMP_MODE >= 2
    (void)nt_skin_comp_add(e);
#endif
    /* Mode 0 varies via transform_comp; skeletal modes fix the transform so dt
     * must flow through skeletal evaluation to produce distinct checksums. */
    nt_transform_comp_set_position(e, (NT_SKEL_COMP_MODE == 0) ? (float)dt : 1.0F, 0.0F, 0.0F);
    nt_transform_comp_update();
    sum += nt_transform_comp_world_matrix(e)[12];
#endif

#if NT_SKEL_COMP_MODE >= 1
    sum += run_cpu_witness(dt);
#endif

#if NT_SKEL_COMP_MODE != 1
    nt_gfx_end_frame();
#if NT_SKEL_COMP_MODE >= 2
    nt_skinned_mesh_renderer_shutdown();
#endif
    nt_mesh_renderer_shutdown();
    nt_material_shutdown();
#if NT_SKEL_COMP_MODE == 2 || NT_SKEL_COMP_MODE == 4
    nt_skeletal_assets_shutdown();
#endif
#if NT_SKEL_COMP_MODE >= 2
    nt_skin_comp_shutdown();
#endif
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_gfx_shutdown();
#endif

    s_checksum = sum;
    if (!isfinite(s_checksum)) {
        return 4;
    }
    printf("skeletal-composition %.9g\n", (double)s_checksum);
    return 0;
}
