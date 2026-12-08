/* Integrated v1 skeletal gate (runs on native and Node/WASM):
 *   - zero hot-path heap allocations across a full v1 frame (CPU + baked + 2-pass)
 *     and balanced bank allocations (enforced via -Wl,--wrap on WASM/Linux)
 *   - clip reload during playback with immediate unmount invalidation and view refetch
 *   - R6 on-demand extra clip pack mount + replacement bank swap
 *   - entity destroy and slot reuse with draw_skinned
 *   - CPU <-> Baked hard switches and context loss/restore in every mode
 *   - capacity overflow assertions */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "nt_crc32.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_skeletal_format.h"
#include "nt_vertex_locations.h"
#include "render/nt_render_defs.h"
#include "renderers/nt_mesh_renderer.h"
#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_assets.h"
#include "skeletal/nt_skeletal_gpu.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "transform_comp/nt_transform_comp.h"
#include "unity.h"

// #region allocator wrapper
#if defined(NT_TEST_WRAP_ALLOC) && NT_TEST_WRAP_ALLOC
extern void *__real_malloc(size_t size);
extern void *__real_calloc(size_t nmemb, size_t size);
extern void *__real_realloc(void *ptr, size_t size);
extern void __real_free(void *ptr);

static bool s_alloc_track;
static int s_alloc_depth;
static uint32_t s_alloc_calls;
static uint32_t s_free_calls;
static int32_t s_live_allocs;

void *__wrap_malloc(size_t size) {
    const bool outer = s_alloc_track && s_alloc_depth == 0;
    ++s_alloc_depth;
    void *p = __real_malloc(size);
    --s_alloc_depth;
    if (outer && p != NULL) {
        ++s_alloc_calls;
        ++s_live_allocs;
    }
    return p;
}

void *__wrap_calloc(size_t nmemb, size_t size) {
    const bool outer = s_alloc_track && s_alloc_depth == 0;
    ++s_alloc_depth;
    void *p = __real_calloc(nmemb, size);
    --s_alloc_depth;
    if (outer && p != NULL) {
        ++s_alloc_calls;
        ++s_live_allocs;
    }
    return p;
}

void *__wrap_realloc(void *ptr, size_t size) {
    const bool outer = s_alloc_track && s_alloc_depth == 0;
    ++s_alloc_depth;
    void *p = __real_realloc(ptr, size);
    --s_alloc_depth;
    if (outer) {
        if (ptr == NULL && p != NULL) {
            ++s_alloc_calls;
            ++s_live_allocs;
        } else if (size == 0U && ptr != NULL) {
            ++s_free_calls;
            --s_live_allocs;
        } else if (p != NULL) {
            ++s_alloc_calls;
        }
    }
    return p;
}

void __wrap_free(void *ptr) {
    const bool outer = s_alloc_track && s_alloc_depth == 0;
    if (outer && ptr != NULL) {
        ++s_free_calls;
        --s_live_allocs;
    }
    ++s_alloc_depth;
    __real_free(ptr);
    --s_alloc_depth;
}

static void alloc_track_verify_hook(void) {
    /* Prove --wrap intercepts malloc, calloc, realloc, and free so zero hot-path counts cannot be a no-op. */
    volatile size_t probe_size = 16U;
    s_alloc_calls = 0U;
    s_free_calls = 0U;
    s_live_allocs = 0;
    s_alloc_track = true;
    void *volatile p0 = malloc(probe_size);
    TEST_ASSERT_NOT_NULL((void *)p0);
    void *volatile p1 = calloc(2U, probe_size);
    TEST_ASSERT_NOT_NULL((void *)p1);
    void *volatile p2 = realloc((void *)p0, probe_size * 4U);
    TEST_ASSERT_NOT_NULL((void *)p2);
    free((void *)p2);
    free((void *)p1);
    s_alloc_track = false;
    TEST_ASSERT_TRUE(s_alloc_calls >= 3U);
    TEST_ASSERT_TRUE(s_free_calls >= 2U);
    TEST_ASSERT_EQUAL_INT32(0, s_live_allocs);
}

static void alloc_track_begin(void) {
    alloc_track_verify_hook();
    s_alloc_calls = 0U;
    s_free_calls = 0U;
    s_live_allocs = 0;
    s_alloc_track = true;
}

static void alloc_track_reset_counts(void) {
    s_alloc_calls = 0U;
    s_free_calls = 0U;
}

static void alloc_track_end(void) { s_alloc_track = false; }
#else
static uint32_t s_alloc_calls;
static uint32_t s_free_calls;
static int32_t s_live_allocs;
static void alloc_track_begin(void) {}
static void alloc_track_reset_counts(void) {}
static void alloc_track_end(void) {}
#endif
// #endregion

// #region wire builders (portable, no filesystem)
enum { GATE_JOINTS = 3, GATE_PALETTE = 2, GATE_SAMPLES = 3, GATE_MAX_ENTITIES = 16, GATE_CHURN_COUNT = 8 };

static const uint16_t k_parent[GATE_JOINTS] = {NT_SKELETAL_NO_PARENT, 0U, 1U};
static const uint16_t k_subtree_end[GATE_JOINTS] = {3U, 3U, 3U};
static const uint32_t k_joint_id[GATE_JOINTS] = {0x100U, 0x200U, 0x300U};
static const nt_skeletal_trs_t k_rest[GATE_JOINTS] = {
    {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.0F, 0.5F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.0F, 0.5F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
};
static const uint16_t k_remap[GATE_PALETTE] = {2U, 1U};
static const nt_skeletal_mat34_t k_ib[GATE_PALETTE] = {
    {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, -1.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
    {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, -0.5F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
};

static uint64_t gate_rig_id(void) {
    const nt_skeletal_skeleton_t skel = {.parent = k_parent, .subtree_end = k_subtree_end, .joint_id = k_joint_id, .rest = k_rest, .joint_count = GATE_JOINTS};
    return nt_skeletal_rig_compat_id(&skel).value;
}

static uint32_t build_nskl(uint8_t *out, uint64_t rig_id) {
    const NtSklHeader hdr = {.magic = NT_SKL_MAGIC, .version = NT_SKELETAL_FORMAT_VERSION, .joint_count = GATE_JOINTS, .rig_compat_id = rig_id};
    uint8_t *p = out;
    memcpy(p, &hdr, sizeof hdr);
    p += sizeof hdr;
    memcpy(p, k_parent, sizeof k_parent);
    p += sizeof k_parent;
    memcpy(p, k_subtree_end, sizeof k_subtree_end);
    p += sizeof k_subtree_end;
    memcpy(p, k_joint_id, sizeof k_joint_id);
    p += sizeof k_joint_id;
    memcpy(p, k_rest, sizeof k_rest);
    p += sizeof k_rest;
    return (uint32_t)(p - out);
}

static uint32_t build_nskn(uint8_t *out, uint64_t rig_id) {
    const NtSknHeader hdr = {.magic = NT_SKN_MAGIC, .version = NT_SKELETAL_FORMAT_VERSION, .palette_count = GATE_PALETTE, .rig_compat_id = rig_id, .reach = 0.5F, .any_pose_radius = 1.5F};
    uint8_t *p = out;
    memcpy(p, &hdr, sizeof hdr);
    p += sizeof hdr;
    memcpy(p, k_ib, sizeof k_ib);
    p += sizeof k_ib;
    memcpy(p, k_remap, sizeof k_remap);
    p += sizeof k_remap;
    return (uint32_t)(p - out);
}

/* One sampled translation track on joint 1 with delta-coded u16 samples so each clip variant differs. */
static uint32_t build_nanm(uint8_t *out, uint64_t rig_id, float duration, float tx_offset, float tx_step) {
    const NtAnmHeader hdr = {
        .magic = NT_ANM_MAGIC,
        .version = NT_SKELETAL_FORMAT_VERSION,
        .joint_count = GATE_JOINTS,
        .sample_count = GATE_SAMPLES,
        .duration = duration,
        .rig_compat_id = rig_id,
        .r_joints = 2.0F,
        .r_root = 0.5F,
        .s_max = 1.0F,
        .n_t = 1U,
        .n_q = 0U,
        .n_s = 0U,
        ._pad = {0U, 0U, 0U},
    };
    const float t_range[1][3][2] = {{{tx_offset, tx_step}, {0.5F, 0.0F}, {0.0F, 0.0F}}};
    const uint16_t t_rows[1][3][GATE_SAMPLES] = {{{0U, 100U, 100U}, {0U, 0U, 0U}, {0U, 0U, 0U}}};
    const uint16_t t_joint[1] = {1U};
    uint8_t *p = out;
    memcpy(p, &hdr, sizeof hdr);
    p += sizeof hdr;
    memcpy(p, k_rest, sizeof k_rest);
    p += sizeof k_rest;
    memcpy(p, t_range, sizeof t_range);
    p += sizeof t_range;
    memcpy(p, t_rows, sizeof t_rows);
    p += sizeof t_rows;
    memcpy(p, t_joint, sizeof t_joint);
    p += sizeof t_joint;
    return (uint32_t)(p - out);
}

typedef struct {
    uint64_t resource_id;
    uint8_t asset_type;
    const uint8_t *data;
    uint32_t size;
} pack_input_t;

static uint32_t build_ntpack(uint8_t *out, uint32_t cap, const pack_input_t *inputs, uint16_t count) {
    const uint32_t manifest_end = (uint32_t)sizeof(NtPackHeader) + ((uint32_t)count * (uint32_t)sizeof(NtAssetEntry));
    const uint32_t data_start = NT_PACK_ALIGN_UP(manifest_end, (uint32_t)NT_PACK_DATA_ALIGN);
    uint32_t cursor = data_start;
    NtAssetEntry entries[8];
    TEST_ASSERT_TRUE(count <= 8U);
    for (uint16_t i = 0U; i < count; ++i) {
        cursor = NT_PACK_ALIGN_UP(cursor, (uint32_t)NT_PACK_ASSET_ALIGN);
        entries[i] = (NtAssetEntry){
            .resource_id = inputs[i].resource_id,
            .offset = cursor,
            .size = inputs[i].size,
            .owner_entry = i,
            .asset_type = inputs[i].asset_type,
        };
        cursor += inputs[i].size;
    }
    TEST_ASSERT_TRUE(cursor <= cap);
    memset(out, 0, cursor);
    for (uint16_t i = 0U; i < count; ++i) {
        memcpy(out + entries[i].offset, inputs[i].data, inputs[i].size);
    }
    memcpy(out + sizeof(NtPackHeader), entries, (size_t)count * sizeof(NtAssetEntry));
    const uint32_t crc = nt_crc32(out + data_start, cursor - data_start);
    const NtPackHeader hdr = {
        .magic = NT_PACK_MAGIC,
        .version = NT_PACK_VERSION,
        .asset_count = count,
        .header_size = data_start,
        .total_size = cursor,
        .checksum = crc,
    };
    memcpy(out, &hdr, sizeof hdr);
    return cursor;
}

typedef struct {
    float pos[3];
    uint8_t joints[4];
    uint8_t weights[4];
} gate_vertex_t;

static nt_mesh_t make_fake_skinned_mesh(void) {
    static const gate_vertex_t verts[3] = {
        {{0.0F, 0.0F, 0.0F}, {0, 1, 0, 0}, {255, 0, 0, 0}},
        {{1.0F, 0.0F, 0.0F}, {0, 1, 0, 0}, {128, 127, 0, 0}},
        {{0.0F, 1.0F, 0.0F}, {1, 0, 0, 0}, {255, 0, 0, 0}},
    };
    static const uint16_t idx[3] = {0, 1, 2};
    static const NtStreamDesc streams[3] = {
        {.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_POSITION},
        {.type = NT_STREAM_UINT8, .count = 4, .location = NT_LOC_JOINTS},
        {.type = NT_STREAM_UINT8, .count = 4, .normalized = 1, .location = NT_LOC_WEIGHTS},
    };
    return nt_gfx_make_mesh(&(nt_mesh_desc_t){
        .vertices = verts,
        .indices = idx,
        .streams = streams,
        .vertex_count = 3U,
        .index_count = 3U,
        .stream_count = 3U,
        .index_type = NT_INDEX_UINT16,
    });
}
// #endregion

// #region shared fixture state
static uint8_t s_skl_wire[256];
static uint8_t s_skn_wire[256];
static uint8_t s_clip_a_wire[512];
static uint8_t s_clip_b_wire[512];
static uint8_t s_clip_c_wire[512];
static uint8_t s_rig_pack[1024];
static uint8_t s_clips_pack[2048];
static uint8_t s_extra_pack[1024];
static uint32_t s_rig_pack_size;
static uint32_t s_clips_pack_size;
static uint32_t s_extra_pack_size;

static nt_hash64_t s_id_skel;
static nt_hash64_t s_id_skin;
static nt_hash64_t s_id_clip_a;
static nt_hash64_t s_id_clip_b;
static nt_hash64_t s_id_clip_c;

static void build_fixture_packs(void) {
    const uint64_t rig_id = gate_rig_id();
    const uint32_t skl_sz = build_nskl(s_skl_wire, rig_id);
    const uint32_t skn_sz = build_nskn(s_skn_wire, rig_id);
    const uint32_t ca_sz = build_nanm(s_clip_a_wire, rig_id, 1.0F, 0.0F, 0.01F);
    const uint32_t cb_sz = build_nanm(s_clip_b_wire, rig_id, 1.5F, 0.5F, 0.02F);
    const uint32_t cc_sz = build_nanm(s_clip_c_wire, rig_id, 0.8F, -0.5F, 0.015F);

    s_id_skel = nt_hash64_str("gate/rig.nskl");
    s_id_skin = nt_hash64_str("gate/rig.nskn");
    s_id_clip_a = nt_hash64_str("gate/clip_a.nanm");
    s_id_clip_b = nt_hash64_str("gate/clip_b.nanm");
    s_id_clip_c = nt_hash64_str("gate/clip_c.nanm");

    const pack_input_t rig_in[2] = {
        {.resource_id = s_id_skel.value, .asset_type = NT_ASSET_SKELETON, .data = s_skl_wire, .size = skl_sz},
        {.resource_id = s_id_skin.value, .asset_type = NT_ASSET_SKIN_BINDING, .data = s_skn_wire, .size = skn_sz},
    };
    const pack_input_t clips_in[2] = {
        {.resource_id = s_id_clip_a.value, .asset_type = NT_ASSET_CLIP, .data = s_clip_a_wire, .size = ca_sz},
        {.resource_id = s_id_clip_b.value, .asset_type = NT_ASSET_CLIP, .data = s_clip_b_wire, .size = cb_sz},
    };
    const pack_input_t extra_in[1] = {
        {.resource_id = s_id_clip_c.value, .asset_type = NT_ASSET_CLIP, .data = s_clip_c_wire, .size = cc_sz},
    };
    s_rig_pack_size = build_ntpack(s_rig_pack, (uint32_t)sizeof s_rig_pack, rig_in, 2U);
    s_clips_pack_size = build_ntpack(s_clips_pack, (uint32_t)sizeof s_clips_pack, clips_in, 2U);
    s_extra_pack_size = build_ntpack(s_extra_pack, (uint32_t)sizeof s_extra_pack, extra_in, 1U);
}

static bool s_stack_initialized;

static void init_v1_stack_with_textures(uint16_t max_skeletal_assets, uint16_t max_textures) {
    nt_gfx_fake_reset();
    nt_gfx_desc_t gfx = nt_gfx_desc_defaults();
    gfx.max_textures = max_textures;
    gfx.max_buffers = 32;
    gfx.max_meshes = 8;
    gfx.max_pipelines = 16;
    gfx.max_programs = 8;
    gfx.max_shaders = 16;
    gfx.max_render_targets = 4;
    gfx.frame_capacity[NT_GFX_FRAME_VERTEX] = 16U * 1024U;
    nt_gfx_init(&gfx);

    TEST_ASSERT_EQUAL(NT_OK, nt_resource_init(&(nt_resource_desc_t){0}));
    nt_resource_set_activate_time_budget(0.0F);
    nt_skeletal_assets_init(max_skeletal_assets);

    TEST_ASSERT_EQUAL(NT_OK, nt_entity_init(&(nt_entity_desc_t){.max_entities = GATE_MAX_ENTITIES}));
    TEST_ASSERT_EQUAL(NT_OK, nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = GATE_MAX_ENTITIES}));
    TEST_ASSERT_EQUAL(NT_OK, nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = GATE_MAX_ENTITIES}));
    TEST_ASSERT_EQUAL(NT_OK, nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = GATE_MAX_ENTITIES}));
    TEST_ASSERT_EQUAL(NT_OK, nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = GATE_MAX_ENTITIES}));
    nt_material_init(&(nt_material_desc_t){.max_materials = 8});
    nt_mesh_renderer_init();
    s_stack_initialized = true;
}

static void init_v1_stack(uint16_t max_skeletal_assets) { init_v1_stack_with_textures(max_skeletal_assets, 16U); }

static void shutdown_v1_stack(void) {
    if (!s_stack_initialized) {
        return;
    }
    nt_mesh_renderer_shutdown();
    nt_material_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_resource_shutdown();
    nt_skeletal_assets_shutdown();
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
    s_stack_initialized = false;
}

static nt_entity_t spawn_transform_entity(float x) {
    const nt_entity_t e = nt_entity_create();
    TEST_ASSERT_TRUE(nt_transform_comp_add(e));
    TEST_ASSERT_TRUE(nt_drawable_comp_add(e));
    nt_transform_comp_set_position(e, x, 0.0F, 0.0F);
    nt_drawable_comp_set_color(e, 0xFFFFFFFFU);
    return e;
}

static void destroy_transform_entity(nt_entity_t e) {
    nt_drawable_comp_remove(e);
    nt_transform_comp_remove(e);
    nt_entity_destroy(e);
}

static void pack_skinned_instance(nt_skinned_mesh_instance_t *dst, const float world[16], const nt_deformation_binding_t *b, uint32_t color) {
    nt_mesh_instance_world_rows(dst->world_rows, world);
    dst->skin_origins[0] = b->x0;
    dst->skin_origins[1] = b->y0;
    dst->skin_origins[2] = b->x1;
    dst->skin_origins[3] = b->y1;
    dst->skin_alpha = b->alpha;
    dst->color = color;
}

void setUp(void) {
    nt_test_assert_install();
    build_fixture_packs();
}

void tearDown(void) {
    alloc_track_end();
    shutdown_v1_stack();
}
// #endregion

// #region tests
static void test_v1_steady_frame_zero_hot_heap_and_multipass(void) {
    init_v1_stack(8U);

    const nt_hash32_t p_rig = nt_hash32_str("gate_rig");
    const nt_hash32_t p_clips = nt_hash32_str("gate_clips");
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_rig, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_rig, s_rig_pack, s_rig_pack_size));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_clips, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_clips, s_clips_pack, s_clips_pack_size));

    const nt_resource_t r_skel = nt_resource_request(s_id_skel, NT_ASSET_SKELETON);
    const nt_resource_t r_skin = nt_resource_request(s_id_skin, NT_ASSET_SKIN_BINDING);
    const nt_resource_t r_ca = nt_resource_request(s_id_clip_a, NT_ASSET_CLIP);
    const nt_resource_t r_cb = nt_resource_request(s_id_clip_b, NT_ASSET_CLIP);
    nt_resource_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(r_skel));
    TEST_ASSERT_TRUE(nt_resource_is_ready(r_skin));
    TEST_ASSERT_TRUE(nt_resource_is_ready(r_ca));
    TEST_ASSERT_TRUE(nt_resource_is_ready(r_cb));

    const nt_skeletal_skeleton_t *skel = nt_skeletal_assets_skeleton(r_skel);
    const nt_skin_binding_t *skin = nt_skeletal_assets_skin_binding(r_skin);
    const nt_skeletal_clip_t *clips[2] = {nt_skeletal_assets_clip(r_ca), nt_skeletal_assets_clip(r_cb)};

    nt_skeletal_gpu_t gpu = {0};
    nt_skeletal_gpu_init(&gpu, &(nt_skeletal_gpu_desc_t){.width = 64, .height = 4});

    /* Bank bake frees its transient staging workspace, retaining only its 1 owned clips table. */
    nt_skeletal_bank_t bank = {0};
    alloc_track_begin();
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = skel,
                                     .binding = skin,
                                     .clips = clips,
                                     .clip_count = 2U,
                                     .format = NT_TEXTURE_FORMAT_RGBA16F,
                                     .width = 64U,
                                     .fp16_tolerance = 0.01F,
                                 });
#if defined(NT_TEST_WRAP_ALLOC) && NT_TEST_WRAP_ALLOC
    TEST_ASSERT_TRUE(s_alloc_calls >= 2U);
    TEST_ASSERT_TRUE(s_free_calls >= 1U);
    TEST_ASSERT_EQUAL_INT32(1, s_live_allocs);
#endif
    alloc_track_end();

    const char *skin_samplers[1] = {"u_skin_matrices"};
    const nt_program_t depth_prog = nt_gfx_fake_make_program(skin_samplers, 1U);
    const nt_program_t color_prog = nt_gfx_fake_make_program(skin_samplers, 1U);
    const nt_material_t depth_mat = nt_material_create(&(nt_material_create_desc_t){.program = depth_prog, .depth_test = true, .depth_write = true});
    const nt_material_t color_mat = nt_material_create(&(nt_material_create_desc_t){.program = color_prog, .depth_test = true, .depth_write = true});
    const nt_texture_t depth_tex = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 64, .height = 64, .format = NT_TEXTURE_FORMAT_DEPTH24});
    const nt_render_target_t depth_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.depth = depth_tex});
    const nt_mesh_t mesh = make_fake_skinned_mesh();
    const nt_instance_layout_t skin_layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);

    const nt_entity_t e_cpu = spawn_transform_entity(0.0F);
    const nt_entity_t e_baked0 = spawn_transform_entity(2.0F);
    const nt_entity_t e_baked1 = spawn_transform_entity(4.0F);
    nt_transform_comp_update();

    double time_a = 0.1;
    double time_b = 0.2;

    /* Frame 0 warms up lazy pipelines / vertex inputs; frames 1..10 enforce zero heap allocations. */
    for (int f = 0; f < 11; ++f) {
        if (f == 1) {
            alloc_track_begin();
            alloc_track_reset_counts();
        }
        nt_gfx_begin_frame(0, 0);
        nt_resource_step();
        skel = nt_skeletal_assets_skeleton(r_skel);
        skin = nt_skeletal_assets_skin_binding(r_skin);
        clips[0] = nt_skeletal_assets_clip(r_ca);
        clips[1] = nt_skeletal_assets_clip(r_cb);

        time_a = nt_skeletal_advance_span(time_a, clips[0]->duration, 0.016, true).cur;
        time_b = nt_skeletal_advance_span(time_b, clips[1]->duration, 0.016, true).cur;
        nt_skeletal_trs_t pose_a[GATE_JOINTS];
        nt_skeletal_trs_t pose_b[GATE_JOINTS];
        nt_skeletal_trs_t mixed[GATE_JOINTS];
        nt_skeletal_trs_t final_local[GATE_JOINTS];
        nt_skeletal_mat34_t model[GATE_JOINTS];
        nt_skeletal_sample(clips[0], time_a, pose_a);
        nt_skeletal_sample(clips[1], time_b, pose_b);
        const nt_skeletal_mix_input_t inputs[2] = {{.pose = pose_a, .gain = 0.6F}, {.pose = pose_b, .gain = 0.4F}};
        nt_skeletal_mix(inputs, 2U, skel->rest, skel->joint_count, mixed);
        nt_skeletal_override(mixed, pose_b, NULL, 0.25F, skel->joint_count, final_local);
        nt_skeletal_fk(skel, final_local, model, 0U, skel->joint_count);

        const uint32_t uploads_before = nt_gfx_fake_update_texture_count();
        nt_skeletal_gpu_begin_frame(&gpu);
        nt_deformation_binding_t cpu_b;
        nt_skeletal_mat34_t *pal = nt_skeletal_gpu_reserve(&gpu, skin->palette_count, &cpu_b);
        nt_skin_palette_build(skin, model, skel->joint_count, pal, skin->palette_count);
        nt_skeletal_gpu_flush(&gpu);
        const uint32_t uploads_after = nt_gfx_fake_update_texture_count();
        TEST_ASSERT_EQUAL_UINT32(uploads_before + 1U, uploads_after);

        const nt_deformation_binding_t baked_b = nt_skeletal_bank_lookup(&bank, 1U, time_b);

        /* Pack CPU (1 instance) and Baked (2 instances) ONCE and reuse both slices across Pass 1 and Pass 2. */
        uint32_t cpu_off = 0U;
        uint32_t baked_off = 0U;
        nt_skinned_mesh_instance_t *cpu_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, (uint32_t)sizeof(*cpu_inst), 4U, &cpu_off);
        nt_skinned_mesh_instance_t *baked_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, 2U * (uint32_t)sizeof(*baked_inst), 4U, &baked_off);
        pack_skinned_instance(cpu_inst, nt_transform_comp_world_matrix(e_cpu), &cpu_b, 0xFFFFFFFFU);
        pack_skinned_instance(&baked_inst[0], nt_transform_comp_world_matrix(e_baked0), &baked_b, 0xFFFFFFFFU);
        pack_skinned_instance(&baked_inst[1], nt_transform_comp_world_matrix(e_baked1), &baked_b, 0xFFFFFFFFU);
        const nt_buffer_t frame_vb = nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX);

        const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
        const uint64_t insts_before = g_nt_gfx.counters.instances;

        /* Pass 1: offscreen depth-only pass reading the frame's prepared bindings. */
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = depth_rt, .clear_depth = 1.0F});
        nt_mesh_renderer_draw_skinned(mesh, depth_mat, cpu_b.texture, skin_layout, frame_vb, cpu_off, 1U);
        nt_mesh_renderer_draw_skinned(mesh, depth_mat, baked_b.texture, skin_layout, frame_vb, baked_off, 2U);
        nt_gfx_end_pass();

        /* Pass 2: color pass reading the exact same prepared bindings with zero extra palette uploads. */
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0, 0, 0, 1}, .clear_depth = 1.0F});
        nt_mesh_renderer_draw_skinned(mesh, color_mat, cpu_b.texture, skin_layout, frame_vb, cpu_off, 1U);
        nt_mesh_renderer_draw_skinned(mesh, color_mat, baked_b.texture, skin_layout, frame_vb, baked_off, 2U);
        nt_gfx_end_pass();
        nt_gfx_end_frame();
        TEST_ASSERT_EQUAL_UINT32(uploads_after, nt_gfx_fake_update_texture_count());
        if (f >= 1) {
            TEST_ASSERT_EQUAL_UINT32(4U, nt_gfx_draw_calls(&g_nt_gfx.counters) - draws_before);
            TEST_ASSERT_EQUAL_UINT32(6U, (uint32_t)(g_nt_gfx.counters.instances - insts_before));
        }
    }

    TEST_ASSERT_EQUAL_UINT32(0U, s_alloc_calls);
    TEST_ASSERT_EQUAL_UINT32(0U, s_free_calls);
    alloc_track_end();

    nt_gfx_destroy_render_target(depth_rt);
    nt_gfx_destroy_texture(depth_tex);
    nt_gfx_destroy_mesh(mesh);
    alloc_track_begin();
    nt_skeletal_bank_shutdown(&bank);
#if defined(NT_TEST_WRAP_ALLOC) && NT_TEST_WRAP_ALLOC
    TEST_ASSERT_EQUAL_INT32(-1, s_live_allocs); /* freed bank's owned clips table */
#endif
    alloc_track_end();
    nt_skeletal_gpu_shutdown(&gpu);
    shutdown_v1_stack();
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_clip_reload_during_playback_no_stale_views_or_growth(void) {
    /* Tight skeletal asset pool: 2 rig + 2 clips = 4 slots; unmount+remount must reuse them without overflow. */
    init_v1_stack(4U);

    const nt_hash32_t p_rig = nt_hash32_str("gate_rig");
    const nt_hash32_t p_clips = nt_hash32_str("gate_clips");
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_rig, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_rig, s_rig_pack, s_rig_pack_size));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_clips, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_clips, s_clips_pack, s_clips_pack_size));

    const nt_resource_t r_skel = nt_resource_request(s_id_skel, NT_ASSET_SKELETON);
    const nt_resource_t r_ca = nt_resource_request(s_id_clip_a, NT_ASSET_CLIP);
    nt_resource_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(r_skel));
    TEST_ASSERT_TRUE(nt_resource_is_ready(r_ca));

    double clip_time = 0.25;
    const double clip_duration = nt_skeletal_assets_clip(r_ca)->duration;

    alloc_track_begin();
    const int32_t live_baseline = s_live_allocs;
    for (int cycle = 0; cycle < 8; ++cycle) {
        nt_resource_unmount(p_clips);
        /* Unmount immediately clears published state so views return NULL even before nt_resource_step. */
        TEST_ASSERT_FALSE(nt_resource_is_ready(r_ca));
        TEST_ASSERT_NULL(nt_skeletal_assets_clip(r_ca));
        nt_resource_step();
        TEST_ASSERT_FALSE(nt_resource_is_ready(r_ca));
        /* Clock state owns no pack pointers: advancing across unload stays valid. */
        clip_time = nt_skeletal_advance_span(clip_time, clip_duration, 0.05, true).cur;

        TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_clips, 100));
        TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_clips, s_clips_pack, s_clips_pack_size));
        nt_resource_step();
        TEST_ASSERT_TRUE(nt_resource_is_ready(r_ca));
        /* Stable resource handle stays identical across reload. */
        TEST_ASSERT_EQUAL_UINT32(r_ca.id, nt_resource_find(s_id_clip_a).id);

        const nt_skeletal_clip_t *view = nt_skeletal_assets_clip(r_ca);
        const nt_skeletal_skeleton_t *skel = nt_skeletal_assets_skeleton(r_skel);
        TEST_ASSERT_NOT_NULL(view);
        TEST_ASSERT_NOT_NULL(skel);
        nt_skeletal_trs_t local[GATE_JOINTS];
        nt_skeletal_mat34_t model[GATE_JOINTS];
        nt_skeletal_sample(view, clip_time, local);
        nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);
        /* clip_a: tx = 0 at t=0, 1.0 at t=0.5, 2.0 at t=1.0 -> linear 2.0 * clip_time on joint 1. */
        TEST_ASSERT_TRUE(fabsf(model[1].r[0][3] - (float)(2.0 * clip_time)) < 1e-4F);
    }
    TEST_ASSERT_EQUAL_INT32(live_baseline, s_live_allocs);
    alloc_track_end();

    shutdown_v1_stack();
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_r6_extra_clip_pack_and_replacement_bank_swap(void) {
    init_v1_stack(6U);

    const nt_hash32_t p_rig = nt_hash32_str("gate_rig");
    const nt_hash32_t p_clips = nt_hash32_str("gate_clips");
    const nt_hash32_t p_extra = nt_hash32_str("gate_extra");
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_rig, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_rig, s_rig_pack, s_rig_pack_size));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_clips, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_clips, s_clips_pack, s_clips_pack_size));

    const nt_resource_t r_skel = nt_resource_request(s_id_skel, NT_ASSET_SKELETON);
    const nt_resource_t r_skin = nt_resource_request(s_id_skin, NT_ASSET_SKIN_BINDING);
    const nt_resource_t r_ca = nt_resource_request(s_id_clip_a, NT_ASSET_CLIP);
    const nt_resource_t r_cb = nt_resource_request(s_id_clip_b, NT_ASSET_CLIP);
    const nt_resource_t r_cc = nt_resource_request(s_id_clip_c, NT_ASSET_CLIP);
    nt_resource_step();
    TEST_ASSERT_NULL(nt_skeletal_assets_clip(r_cc));

    const nt_skeletal_skeleton_t *skel = nt_skeletal_assets_skeleton(r_skel);
    const nt_skin_binding_t *skin = nt_skeletal_assets_skin_binding(r_skin);
    const nt_skeletal_clip_t *base_clips[2] = {nt_skeletal_assets_clip(r_ca), nt_skeletal_assets_clip(r_cb)};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = skel,
                                     .binding = skin,
                                     .clips = base_clips,
                                     .clip_count = 2U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 64U,
                                 });
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));

    alloc_track_begin();
    const int32_t live_before = s_live_allocs;
    const uint32_t tex_delta_before = nt_gfx_fake_texture_create_count() - nt_gfx_fake_texture_destroy_count();

    for (int cycle = 0; cycle < 4; ++cycle) {
        /* Mount additional clip pack during playback, play its clip on the running character, then swap bank. */
        TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_extra, 100));
        TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_extra, s_extra_pack, s_extra_pack_size));
        nt_resource_step();

        const nt_skeletal_clip_t *cc = nt_skeletal_assets_clip(r_cc);
        TEST_ASSERT_NOT_NULL(cc);
        TEST_ASSERT_TRUE(skel->rig_compat_id.value == cc->rig_compat_id.value);

        nt_skeletal_trs_t local[GATE_JOINTS];
        nt_skeletal_mat34_t model[GATE_JOINTS];
        nt_skeletal_sample(cc, 0.4, local);
        nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);
        /* clip_c at midpoint t=0.4 (sample 1): -0.5 + 100*0.015 = +1.0. */
        TEST_ASSERT_TRUE(fabsf(model[1].r[0][3] - 1.0F) < 1e-4F);

        const nt_skeletal_clip_t *all_clips[3] = {nt_skeletal_assets_clip(r_ca), nt_skeletal_assets_clip(r_cb), cc};
        nt_skeletal_bank_t next_bank = {0};
        nt_skeletal_bank_bake(&next_bank, &(nt_skeletal_bank_desc_t){
                                              .skeleton = skel,
                                              .binding = skin,
                                              .clips = all_clips,
                                              .clip_count = 3U,
                                              .format = NT_TEXTURE_FORMAT_RGBA32F,
                                              .width = 64U,
                                          });
        TEST_ASSERT_TRUE(nt_gfx_texture_ready(next_bank.texture));
        nt_skeletal_bank_shutdown(&bank);
        bank = next_bank;

        const nt_deformation_binding_t b = nt_skeletal_bank_lookup(&bank, 2U, 0.4);
        TEST_ASSERT_EQUAL_UINT32(bank.texture.id, b.texture.id);
        /* Midpoint t=0.4 of 3-sample clip snaps cleanly to sample 1 (alpha == 0). */
        TEST_ASSERT_TRUE(b.alpha == 0.0F);
        TEST_ASSERT_EQUAL_UINT16(b.x0, b.x1);
        TEST_ASSERT_EQUAL_UINT16(b.y0, b.y1);

        /* Unmount extra pack and swap back to 2-clip bank: zero leaks or texture slot growth. */
        nt_resource_unmount(p_extra);
        TEST_ASSERT_NULL(nt_skeletal_assets_clip(r_cc));
        nt_resource_step();
        TEST_ASSERT_FALSE(nt_resource_is_ready(r_cc));

        nt_skeletal_bank_t back_bank = {0};
        nt_skeletal_bank_bake(&back_bank, &(nt_skeletal_bank_desc_t){
                                              .skeleton = skel,
                                              .binding = skin,
                                              .clips = base_clips,
                                              .clip_count = 2U,
                                              .format = NT_TEXTURE_FORMAT_RGBA32F,
                                              .width = 64U,
                                          });
        nt_skeletal_bank_shutdown(&bank);
        bank = back_bank;
    }

    TEST_ASSERT_EQUAL_INT32(live_before, s_live_allocs);
    TEST_ASSERT_EQUAL_UINT32(tex_delta_before, nt_gfx_fake_texture_create_count() - nt_gfx_fake_texture_destroy_count());
    alloc_track_end();

    nt_skeletal_bank_shutdown(&bank);
    shutdown_v1_stack();
}

static void test_entity_destroy_and_slot_reuse_under_draw_skinned(void) {
    init_v1_stack(4U);

    const char *skin_samplers[1] = {"u_skin_matrices"};
    const nt_program_t prog = nt_gfx_fake_make_program(skin_samplers, 1U);
    const nt_material_t mat = nt_material_create(&(nt_material_create_desc_t){.program = prog});
    const nt_mesh_t mesh = make_fake_skinned_mesh();
    const nt_instance_layout_t skin_layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);
    nt_skeletal_gpu_t gpu = {0};
    nt_skeletal_gpu_init(&gpu, &(nt_skeletal_gpu_desc_t){.width = 64, .height = 4});

    nt_entity_t ents[GATE_CHURN_COUNT];
    for (uint32_t i = 0U; i < GATE_CHURN_COUNT; ++i) {
        ents[i] = spawn_transform_entity((float)i);
    }

    /* Warm up once (finishes async program link + lazy pipeline/vertex input), then churn with zero heap growth. */
    nt_transform_comp_update();
    nt_gfx_begin_frame(0, 0);
    nt_skeletal_gpu_begin_frame(&gpu);
    nt_deformation_binding_t warm_b;
    (void)nt_skeletal_gpu_reserve(&gpu, GATE_PALETTE, &warm_b);
    nt_skeletal_gpu_flush(&gpu);
    uint32_t warm_off = 0U;
    nt_skinned_mesh_instance_t *warm_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, (uint32_t)sizeof(*warm_inst), 4U, &warm_off);
    pack_skinned_instance(warm_inst, nt_transform_comp_world_matrix(ents[0]), &warm_b, 0xFFFFFFFFU);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0, 0, 0, 1}, .clear_depth = 1.0F});
    nt_mesh_renderer_draw_skinned(mesh, mat, warm_b.texture, skin_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), warm_off, 1U);
    nt_gfx_end_pass();
    nt_gfx_end_frame();

    alloc_track_begin();
    alloc_track_reset_counts();
    for (int cycle = 0; cycle < 16; ++cycle) {
        for (uint32_t i = 0U; i < GATE_CHURN_COUNT; i += 2U) {
            const uint16_t old_idx = nt_entity_index(ents[i]);
            const uint16_t old_gen = nt_entity_generation(ents[i]);
            destroy_transform_entity(ents[i]);
            TEST_ASSERT_FALSE(nt_entity_is_alive(ents[i]));
            ents[i] = spawn_transform_entity((float)(i + (uint32_t)cycle));
            TEST_ASSERT_EQUAL_UINT16(old_idx, nt_entity_index(ents[i]));
            TEST_ASSERT_NOT_EQUAL_UINT16(old_gen, nt_entity_generation(ents[i]));
        }
        nt_transform_comp_update();
        /* Surviving odd entities keep their original positions undisturbed across swap-and-pop churn. */
        for (uint32_t i = 1U; i < GATE_CHURN_COUNT; i += 2U) {
            TEST_ASSERT_TRUE(fabsf(nt_transform_comp_world_matrix(ents[i])[12] - (float)i) < 1e-6F);
        }

        nt_gfx_begin_frame(0, 0);
        const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
        const uint64_t insts_before = g_nt_gfx.counters.instances;
        nt_skeletal_gpu_begin_frame(&gpu);
        uint32_t off = 0U;
        nt_skinned_mesh_instance_t *inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, GATE_CHURN_COUNT * (uint32_t)sizeof(*inst), 4U, &off);
        for (uint32_t i = 0U; i < GATE_CHURN_COUNT; ++i) {
            nt_deformation_binding_t b;
            (void)nt_skeletal_gpu_reserve(&gpu, GATE_PALETTE, &b);
            pack_skinned_instance(&inst[i], nt_transform_comp_world_matrix(ents[i]), &b, 0xFFFFFFFFU);
        }
        nt_skeletal_gpu_flush(&gpu);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0, 0, 0, 1}, .clear_depth = 1.0F});
        nt_mesh_renderer_draw_skinned(mesh, mat, gpu.texture, skin_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), off, GATE_CHURN_COUNT);
        nt_gfx_end_pass();
        nt_gfx_end_frame();
        TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_draw_calls(&g_nt_gfx.counters) - draws_before);
        TEST_ASSERT_EQUAL_UINT32(GATE_CHURN_COUNT, (uint32_t)(g_nt_gfx.counters.instances - insts_before));
    }
    TEST_ASSERT_EQUAL_UINT32(0U, s_alloc_calls);
    TEST_ASSERT_EQUAL_UINT32(0U, s_free_calls);
    alloc_track_end();

    nt_gfx_destroy_mesh(mesh);
    nt_skeletal_gpu_shutdown(&gpu);
    shutdown_v1_stack();
}

static nt_program_t make_skin_program_owned(nt_shader_t *out_vs, nt_shader_t *out_fs) {
    static const char *const k_samplers[1] = {"u_skin_matrices"};
    nt_gfx_fake_set_samplers(k_samplers, 1U);
    *out_vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = ""});
    *out_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = ""});
    return nt_gfx_make_program(*out_vs, *out_fs, "gate_skin");
}

static void test_hard_switches_and_context_loss_restore_all_modes(void) {
    /* Tight texture pool (2 slots: 1 skeletal_gpu + 1 skeletal_bank): any leaked husk across 10 loss/restore cycles traps. */
    init_v1_stack_with_textures(8U, 2U);

    const nt_hash32_t p_rig = nt_hash32_str("gate_rig");
    const nt_hash32_t p_clips = nt_hash32_str("gate_clips");
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_rig, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_rig, s_rig_pack, s_rig_pack_size));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_mount(p_clips, 100));
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_parse_pack(p_clips, s_clips_pack, s_clips_pack_size));

    const nt_resource_t r_skel = nt_resource_request(s_id_skel, NT_ASSET_SKELETON);
    const nt_resource_t r_skin = nt_resource_request(s_id_skin, NT_ASSET_SKIN_BINDING);
    const nt_resource_t r_ca = nt_resource_request(s_id_clip_a, NT_ASSET_CLIP);
    const nt_resource_t r_cb = nt_resource_request(s_id_clip_b, NT_ASSET_CLIP);
    nt_resource_step();

    const nt_skeletal_skeleton_t *skel = nt_skeletal_assets_skeleton(r_skel);
    const nt_skin_binding_t *skin = nt_skeletal_assets_skin_binding(r_skin);
    const nt_skeletal_clip_t *clips[2] = {nt_skeletal_assets_clip(r_ca), nt_skeletal_assets_clip(r_cb)};

    nt_skeletal_gpu_t gpu = {0};
    nt_skeletal_gpu_init(&gpu, &(nt_skeletal_gpu_desc_t){.width = 64, .height = 4});
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = skel,
                                     .binding = skin,
                                     .clips = clips,
                                     .clip_count = 2U,
                                     .format = NT_TEXTURE_FORMAT_RGBA16F,
                                     .width = 64U,
                                     .fp16_tolerance = 0.01F,
                                 });

    nt_shader_t vs = {0};
    nt_shader_t fs = {0};
    nt_program_t prog = make_skin_program_owned(&vs, &fs);
    const nt_material_t mat = nt_material_create(&(nt_material_create_desc_t){.program = prog});
    nt_mesh_t mesh = make_fake_skinned_mesh();
    const nt_instance_layout_t skin_layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);
    static const float k_id_world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    double clip_time = 0.3;

    alloc_track_begin();
    const int32_t live_before = s_live_allocs;

    /* Alternate CPU and Baked playback across 10 context loss/restore cycles with real draw verification. */
    for (int cycle = 0; cycle < 10; ++cycle) {
        const bool use_baked = (cycle % 2) != 0;

        /* Lose context */
        nt_gfx_fake_set_context_lost(true);
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
        /* While lost, draw_skinned returns safely and skeletal_gpu/bank do not crash. */
        nt_skeletal_gpu_begin_frame(&gpu);
        nt_skeletal_gpu_flush(&gpu);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0, 0, 0, 1}, .clear_depth = 1.0F});
        nt_mesh_renderer_draw_skinned(mesh, mat, (nt_texture_t){0}, skin_layout, (nt_buffer_t){0}, 0U, 1U);
        nt_gfx_end_pass();
        nt_gfx_end_frame();

        /* Restore context and recreate GPU resources. */
        nt_gfx_fake_set_context_lost(false);
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
        nt_skeletal_gpu_restore_gpu(&gpu);
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                         .skeleton = skel,
                                         .binding = skin,
                                         .clips = clips,
                                         .clip_count = 2U,
                                         .format = NT_TEXTURE_FORMAT_RGBA16F,
                                         .width = 64U,
                                         .fp16_tolerance = 0.01F,
                                     });
        nt_gfx_destroy_program(prog);
        nt_gfx_destroy_shader(fs);
        nt_gfx_destroy_shader(vs);
        prog = make_skin_program_owned(&vs, &fs);
        nt_material_set_program(mat, prog);
        nt_gfx_destroy_mesh(mesh);
        mesh = make_fake_skinned_mesh();
        TEST_ASSERT_TRUE(nt_gfx_texture_ready(gpu.texture));
        TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
        nt_gfx_end_frame();

        /* Next frame finishes async program link so draw_skinned actually records a draw. */
        nt_gfx_begin_frame(0, 0);
        TEST_ASSERT_TRUE(nt_gfx_program_ready(prog));
        nt_deformation_binding_t b;
        if (!use_baked) {
            nt_skeletal_trs_t local[GATE_JOINTS];
            nt_skeletal_mat34_t model[GATE_JOINTS];
            nt_skeletal_sample(clips[0], clip_time, local);
            nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);
            nt_skeletal_gpu_begin_frame(&gpu);
            nt_skeletal_mat34_t *pal = nt_skeletal_gpu_reserve(&gpu, skin->palette_count, &b);
            nt_skin_palette_build(skin, model, skel->joint_count, pal, skin->palette_count);
            nt_skeletal_gpu_flush(&gpu);
        } else {
            b = nt_skeletal_bank_lookup(&bank, 0U, clip_time);
        }
        const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
        const uint64_t insts_before = g_nt_gfx.counters.instances;
        uint32_t off = 0U;
        nt_skinned_mesh_instance_t *inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, (uint32_t)sizeof(*inst), 4U, &off);
        pack_skinned_instance(inst, k_id_world, &b, 0xFFFFFFFFU);
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0, 0, 0, 1}, .clear_depth = 1.0F});
        nt_mesh_renderer_draw_skinned(mesh, mat, b.texture, skin_layout, nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX), off, 1U);
        nt_gfx_end_pass();
        nt_gfx_end_frame();
        TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_draw_calls(&g_nt_gfx.counters) - draws_before);
        TEST_ASSERT_EQUAL_UINT32(1U, (uint32_t)(g_nt_gfx.counters.instances - insts_before));
        clip_time = nt_skeletal_advance_span(clip_time, clips[0]->duration, 0.05, true).cur;
    }

    TEST_ASSERT_EQUAL_INT32(live_before, s_live_allocs);
    alloc_track_end();

    nt_gfx_destroy_program(prog);
    nt_gfx_destroy_shader(fs);
    nt_gfx_destroy_shader(vs);
    nt_gfx_destroy_mesh(mesh);
    nt_skeletal_bank_shutdown(&bank);
    nt_skeletal_gpu_shutdown(&gpu);
    shutdown_v1_stack();
}

#if NT_ASSERT_MODE == 2
static void test_capacity_overflows_assert(void) {
    /* 1. skeletal_gpu capacity overflow */
    init_v1_stack(2U);
    nt_skeletal_gpu_t gpu = {0};
    nt_skeletal_gpu_init(&gpu, &(nt_skeletal_gpu_desc_t){.width = 6, .height = 1}); /* fits exactly one 2-entry palette */
    nt_gfx_begin_frame(0, 0);
    nt_skeletal_gpu_begin_frame(&gpu);
    nt_deformation_binding_t b;
    (void)nt_skeletal_gpu_reserve(&gpu, 2U, &b);
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_gpu_reserve(&gpu, 2U, &b));
    nt_gfx_end_frame();
    nt_skeletal_gpu_shutdown(&gpu);

    /* 2. skeletal_assets pool overflow (capacity = 2; 3rd activation asserts) */
    const uint32_t h0 = nt_skeletal_assets_activate_skeleton(s_skl_wire, (uint32_t)NT_SKL_SIZE(GATE_JOINTS));
    const uint32_t h1 = nt_skeletal_assets_activate_skin_binding(s_skn_wire, (uint32_t)NT_SKN_SIZE(GATE_PALETTE));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_assets_activate_skeleton(s_skl_wire, (uint32_t)NT_SKL_SIZE(GATE_JOINTS)));
    nt_skeletal_assets_deactivate(h1);
    nt_skeletal_assets_deactivate(h0);
    shutdown_v1_stack();
}
#endif
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_v1_steady_frame_zero_hot_heap_and_multipass);
    RUN_TEST(test_clip_reload_during_playback_no_stale_views_or_growth);
    RUN_TEST(test_r6_extra_clip_pack_and_replacement_bank_swap);
    RUN_TEST(test_entity_destroy_and_slot_reuse_under_draw_skinned);
    RUN_TEST(test_hard_switches_and_context_loss_restore_all_modes);
#if NT_ASSERT_MODE == 2
    RUN_TEST(test_capacity_overflows_assert);
#endif
    return UNITY_END();
}
