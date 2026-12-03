#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "nt_half.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal_bank/nt_skeletal_bank.h"
#include "unity.h"

#define TEST_RIG_ID UINT64_C(0x5B4A39281706F5E4)

/* 3-joint asymmetric hierarchy (helper root 0 + two skinned joints 1, 2) with P = 2 != J = 3. */
static const uint16_t k_parent[3] = {NT_SKELETAL_NO_PARENT, 0U, 1U};
static const uint16_t k_subtree_end[3] = {3U, 3U, 3U};
static const uint32_t k_joint_id[3] = {0x1000U, 0x1001U, 0x2002U};
static const nt_skeletal_trs_t k_rest[3] = {
    {.t = {0.1F, -0.2F, 0.3F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.2F, 0.5F, -0.3F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.0F, 1.2F, 0.1F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
};

static const uint16_t k_remap_a[2] = {2U, 1U};
static const nt_skeletal_mat34_t k_ib_a[2] = {
    {.r = {{1.0F, 0.0F, 0.0F, -0.3F}, {0.0F, 1.0F, 0.0F, -1.5F}, {0.0F, 0.0F, 1.0F, -0.1F}}},
    {.r = {{1.0F, 0.0F, 0.0F, -0.3F}, {0.0F, 1.0F, 0.0F, -0.3F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
};

static const uint16_t k_remap_b[2] = {1U, 2U};
static const nt_skeletal_mat34_t k_ib_b[2] = {
    {.r = {{1.0F, 0.0F, 0.0F, 0.4F}, {0.0F, 1.0F, 0.0F, -0.2F}, {0.0F, 0.0F, 1.0F, 0.5F}}},
    {.r = {{1.0F, 0.0F, 0.0F, -0.1F}, {0.0F, 1.0F, 0.0F, 0.7F}, {0.0F, 0.0F, 1.0F, -0.5F}}},
};

/* Clip 0: 4 samples over 1.0 s (step 1/3 s), joint 1 T + joint 2 off-axis Q animated. */
static const uint16_t k_clip0_t_joint[1] = {1U};
static const uint16_t k_clip0_q_joint[1] = {2U};
static const float k_clip0_blocks[4 * 7] = {
    0.2F, 0.5F, -0.3F, 0.0F, 0.0F,        0.0F,        1.0F,        0.8F, 0.7F, -0.1F, 0.17364818F, 0.0F, 0.19080900F, 0.96608800F,
    1.5F, 0.4F, 0.2F,  0.0F, 0.34202014F, 0.34202014F, 0.87523960F, 0.2F, 0.5F, -0.3F, 0.0F,        0.0F, 0.70710678F, 0.70710678F,
};

/* Clip 2: 3 samples over 0.6 s, joint 2 T animated. */
static const uint16_t k_clip2_t_joint[1] = {2U};
static const float k_clip2_blocks[3 * 3] = {
    0.0F, 1.2F, 0.1F, 0.5F, 1.6F, -0.2F, -0.3F, 0.9F, 0.4F,
};

static nt_skeletal_skeleton_t make_skeleton(void) {
    return (nt_skeletal_skeleton_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .parent = k_parent,
        .subtree_end = k_subtree_end,
        .joint_id = k_joint_id,
        .rest = k_rest,
        .joint_count = 3U,
    };
}

static nt_skin_binding_t make_binding_a(void) {
    return (nt_skin_binding_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .remap = k_remap_a,
        .inverse_bind = k_ib_a,
        .palette_count = 2U,
    };
}

static nt_skin_binding_t make_binding_b(void) {
    return (nt_skin_binding_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .remap = k_remap_b,
        .inverse_bind = k_ib_b,
        .palette_count = 2U,
    };
}

static nt_skeletal_clip_t make_clip0(void) {
    return (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .duration = 1.0,
        .base = k_rest,
        .blocks = k_clip0_blocks,
        .t_joint = k_clip0_t_joint,
        .q_joint = k_clip0_q_joint,
        .sample_count = 4U,
        .joint_count = 3U,
        .n_t = 1U,
        .n_q = 1U,
    };
}

static nt_skeletal_clip_t make_clip1_static(double duration) {
    return (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .duration = duration,
        .base = k_rest,
        .sample_count = 1U,
        .joint_count = 3U,
    };
}

static nt_skeletal_clip_t make_clip2(void) {
    return (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .duration = 0.6,
        .base = k_rest,
        .blocks = k_clip2_blocks,
        .t_joint = k_clip2_t_joint,
        .sample_count = 3U,
        .joint_count = 3U,
        .n_t = 1U,
    };
}

static void cpu_palette_at(const nt_skeletal_skeleton_t *skel, const nt_skin_binding_t *bind, const nt_skeletal_clip_t *clip, double time, nt_skeletal_mat34_t out[2]) {
    nt_skeletal_trs_t local[3];
    nt_skeletal_mat34_t model[3];
    nt_skeletal_sample(clip, time, local);
    nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);
    nt_skin_palette_build(bind, model, skel->joint_count, out, bind->palette_count);
}

void setUp(void) {
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 4, .max_programs = 4, .max_pipelines = 4, .max_buffers = 4, .max_textures = 8, .max_meshes = 4, .max_vertex_inputs = 4, .max_render_targets = 4));
    nt_gfx_begin_frame();
    nt_gfx_fake_capture_texture_data(true);
}

void tearDown(void) {
    nt_assert_handler = NULL;
    if (g_nt_gfx.initialized) {
        nt_gfx_shutdown();
    }
    nt_gfx_fake_reset();
}

static void next_frame(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
}

// #region layout and fp32/fp16 bake
static void test_bake_fp32_layout_asymmetric_palette_parity_and_zero_tail(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c1 = make_clip1_static(0.5);
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips[3] = {&c0, &c1, &c2};

    /* J = 3, P = 2 -> 6 texels/frame (not 9). Width 14 -> fpr = 2, 2 spare texels/row, 8 frames -> height 4. */
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 3U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 14U,
                                     .label = "crowd_fp32",
                                 });

    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    TEST_ASSERT_EQUAL_UINT16(14U, bank.width);
    TEST_ASSERT_EQUAL_UINT16(4U, bank.height);
    TEST_ASSERT_EQUAL_UINT16(2U, bank.frames_per_row);
    TEST_ASSERT_EQUAL_UINT16(6U, bank.texels_per_frame);
    TEST_ASSERT_EQUAL_UINT32(8U, bank.frame_count);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.clips[0].first_frame);
    TEST_ASSERT_EQUAL_UINT32(4U, bank.clips[1].first_frame);
    TEST_ASSERT_EQUAL_UINT32(5U, bank.clips[2].first_frame);

    const nt_texture_desc_t td = nt_gfx_fake_last_texture_desc();
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA32F, td.format);
    TEST_ASSERT_EQUAL(NT_FILTER_NEAREST, td.min_filter);
    TEST_ASSERT_EQUAL(NT_FILTER_NEAREST, td.mag_filter);
    TEST_ASSERT_EQUAL(NT_WRAP_CLAMP_TO_EDGE, td.wrap_u);
    TEST_ASSERT_EQUAL(NT_WRAP_CLAMP_TO_EDGE, td.wrap_v);
    TEST_ASSERT_FALSE(td.gen_mipmaps);
    TEST_ASSERT_EQUAL_UINT8(1U, td.level_count);
    TEST_ASSERT_EQUAL_STRING("crowd_fp32", td.label);

    const float *texels = (const float *)nt_gfx_fake_last_texture_data();
    TEST_ASSERT_NOT_NULL(texels);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)14U * 4U * 16U, nt_gfx_fake_last_texture_data_size());

    for (uint32_t ci = 0U; ci < 3U; ++ci) {
        const nt_skeletal_clip_t *clip = clips[ci];
        for (uint32_t i = 0U; i < clip->sample_count; ++i) {
            double t = 0.0;
            if (clip->sample_count > 1U) {
                t = (i == clip->sample_count - 1U) ? clip->duration : (((double)i / (double)(clip->sample_count - 1U)) * clip->duration);
            }
            nt_skeletal_mat34_t expected[2];
            cpu_palette_at(&skel, &bind, clip, t, expected);
            const nt_deformation_binding_t b = nt_skeletal_bank_lookup(&bank, ci, t);
            TEST_ASSERT_EQUAL_UINT32(bank.texture.id, b.texture.id);
            TEST_ASSERT_EQUAL_UINT16(b.x0, b.x1);
            TEST_ASSERT_EQUAL_UINT16(b.y0, b.y1);
            TEST_ASSERT_TRUE(b.alpha == 0.0F);
            const float *actual = texels + ((((size_t)b.y0 * bank.width) + b.x0) * 4U);
            TEST_ASSERT_EQUAL_MEMORY(expected, actual, sizeof(expected));
        }
    }

    const float zeros[8] = {0};
    for (uint16_t y = 0U; y < bank.height; ++y) {
        const float *tail = texels + ((((size_t)y * bank.width) + 12U) * 4U);
        TEST_ASSERT_EQUAL_MEMORY(zeros, tail, sizeof(zeros));
    }

    nt_skeletal_bank_shutdown(&bank);
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_texture_destroy_count());
    const nt_skeletal_bank_t zero = {0};
    TEST_ASSERT_EQUAL_MEMORY(&zero, &bank, sizeof(bank));
}

static void test_bake_width_zero_respects_max_texture_size_and_lost_caps(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    /* Fake reports max_texture_size = 4096 -> default width 2048. */
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 0U});
    TEST_ASSERT_EQUAL_UINT16(2048U, bank.width);
    nt_skeletal_bank_shutdown(&bank);

    /* Smaller max_texture_size clamps width = 0. */
    const uint32_t saved_max = g_nt_gfx.gpu_caps.max_texture_size;
    g_nt_gfx.gpu_caps.max_texture_size = 1024U;
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 0U});
    TEST_ASSERT_EQUAL_UINT16(1024U, bank.width);
    nt_skeletal_bank_shutdown(&bank);

    /* Context lost during caps probe (max_texture_size == 0): width = 0 takes WebGL 2 default 2048. */
    nt_gfx_fake_set_context_lost(true);
    next_frame();
    g_nt_gfx.gpu_caps.max_texture_size = 0U;
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 0U});
    TEST_ASSERT_EQUAL_UINT16(2048U, bank.width);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    nt_skeletal_bank_shutdown(&bank);

    g_nt_gfx.gpu_caps.max_texture_size = saved_max;
    nt_gfx_fake_set_context_lost(false);
    next_frame();
}

static void test_bank_retains_no_asset_pointers_after_bake(void) {
    /* Copy all asset arrays onto the stack, bake, then poison every single asset array and descriptor. */
    uint16_t parent[3];
    uint16_t subtree[3];
    uint32_t jid[3];
    nt_skeletal_trs_t rest[3];
    uint16_t remap[2];
    nt_skeletal_mat34_t ib[2];
    uint16_t t_joint[1] = {2U};
    float blocks[3 * 3];
    memcpy(parent, k_parent, sizeof(parent));
    memcpy(subtree, k_subtree_end, sizeof(subtree));
    memcpy(jid, k_joint_id, sizeof(jid));
    memcpy(rest, k_rest, sizeof(rest));
    memcpy(remap, k_remap_a, sizeof(remap));
    memcpy(ib, k_ib_a, sizeof(ib));
    memcpy(blocks, k_clip2_blocks, sizeof(blocks));

    nt_skeletal_skeleton_t skel = {.rig_compat_id = {.value = TEST_RIG_ID}, .parent = parent, .subtree_end = subtree, .joint_id = jid, .rest = rest, .joint_count = 3U};
    nt_skin_binding_t bind = {.rig_compat_id = {.value = TEST_RIG_ID}, .remap = remap, .inverse_bind = ib, .palette_count = 2U};
    nt_skeletal_clip_t clip = {.rig_compat_id = {.value = TEST_RIG_ID}, .duration = 0.6, .base = rest, .blocks = blocks, .t_joint = t_joint, .sample_count = 3U, .joint_count = 3U, .n_t = 1U};
    const nt_skeletal_clip_t *clips[1] = {&clip};
    nt_skeletal_bank_desc_t desc = {.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &desc);

    /* Poison every asset backing array and wrapper — bank lookup must remain completely valid. */
    memset(parent, 0xDD, sizeof(parent));
    memset(subtree, 0xDD, sizeof(subtree));
    memset(jid, 0xDD, sizeof(jid));
    memset(rest, 0xDD, sizeof(rest));
    memset(remap, 0xDD, sizeof(remap));
    memset(ib, 0xDD, sizeof(ib));
    memset(t_joint, 0xDD, sizeof(t_joint));
    memset(blocks, 0xDD, sizeof(blocks));
    memset(&desc, 0xDD, sizeof(desc));
    memset((void *)clips, 0xDD, sizeof(clips));
    memset(&skel, 0xDD, sizeof(skel));
    memset(&bind, 0xDD, sizeof(bind));
    memset(&clip, 0xDD, sizeof(clip));

    const nt_deformation_binding_t b = nt_skeletal_bank_lookup(&bank, 0U, 0.3);
    TEST_ASSERT_EQUAL_UINT32(bank.texture.id, b.texture.id);
    TEST_ASSERT_EQUAL_UINT16(6U, b.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, b.y0);
    TEST_ASSERT_TRUE(b.alpha == 0.0F);

    nt_skeletal_bank_shutdown(&bank);
}

static void assert_fp16_frame_bit_exact(const uint16_t *frame, const nt_skeletal_mat34_t expected[2]) {
    for (uint16_t p = 0U; p < 2U; ++p) {
        for (uint32_t r = 0U; r < 3U; ++r) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                const uint16_t exp_h = nt_f32_to_f16(expected[p].r[r][c]);
                TEST_ASSERT_EQUAL_UINT16(exp_h, frame[((size_t)p * 12U) + ((size_t)r * 4U) + c]);
            }
        }
    }
}

static void test_bake_fp16_matches_nt_half_bits_zeros_tail_and_checks_translation_only(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips[2] = {&c0, &c2};

    /* Width 14 -> fpr = 2, 2 spare texels/row, 7 frames -> height 4, 1 spare frame on row 3. */
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 2U,
                                     .format = NT_TEXTURE_FORMAT_RGBA16F,
                                     .width = 14U,
                                     .fp16_tolerance = 0.002F,
                                 });

    const nt_texture_desc_t td = nt_gfx_fake_last_texture_desc();
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA16F, td.format);
    TEST_ASSERT_EQUAL_STRING("skeletal_bank", td.label);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)14U * 4U * 8U, nt_gfx_fake_last_texture_data_size());

    const uint16_t *texels = (const uint16_t *)nt_gfx_fake_last_texture_data();
    TEST_ASSERT_NOT_NULL(texels);

    for (uint32_t ci = 0U; ci < 2U; ++ci) {
        const nt_skeletal_clip_t *clip = clips[ci];
        for (uint32_t i = 0U; i < clip->sample_count; ++i) {
            const double t = (i == clip->sample_count - 1U) ? clip->duration : (((double)i / (double)(clip->sample_count - 1U)) * clip->duration);
            nt_skeletal_mat34_t expected[2];
            cpu_palette_at(&skel, &bind, clip, t, expected);
            const nt_deformation_binding_t b = nt_skeletal_bank_lookup(&bank, ci, t);
            const uint16_t *frame = texels + ((((size_t)b.y0 * bank.width) + b.x0) * 4U);
            assert_fp16_frame_bit_exact(frame, expected);
        }
    }

    /* Row tails (x = 12, 13) and unused last slot (row 3, x = 6..13) must be zeroed. */
    const uint16_t zeros[8] = {0};
    for (uint16_t y = 0U; y < bank.height; ++y) {
        TEST_ASSERT_EQUAL_MEMORY(zeros, texels + ((((size_t)y * bank.width) + 12U) * 4U), sizeof(zeros));
    }
    const uint16_t slot_zeros[24] = {0};
    TEST_ASSERT_EQUAL_MEMORY(slot_zeros, texels + ((((size_t)3U * bank.width) + 6U) * 4U), sizeof(slot_zeros));
    nt_skeletal_bank_shutdown(&bank);

    /* Tight fp16_tolerance (1e-5) with exact 0 translation and non-trivial 3x3 rotation must pass
     * (pins that fp16_tolerance applies only to the translation column c == 3). */
    const nt_skeletal_trs_t rot_only[3] = {
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.25881904F, 0.96592583F}, .s = {1.0F, 1.0F, 1.0F}},
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.17364818F, 0.0F, 0.0F, 0.98480775F}, .s = {1.0F, 1.0F, 1.0F}},
    };
    const nt_skeletal_mat34_t id_ib[2] = {
        {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
        {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
    };
    nt_skin_binding_t id_bind = make_binding_a();
    id_bind.inverse_bind = id_ib;
    nt_skeletal_clip_t rot_clip = make_clip1_static(0.0);
    rot_clip.base = rot_only;
    const nt_skeletal_clip_t *rot_clips[1] = {&rot_clip};
    nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &id_bind, .clips = rot_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 1e-5F});
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    nt_skeletal_bank_shutdown(&bank);
}

static void test_second_bank_for_another_binding_shares_only_clips(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind_a = make_binding_a();
    const nt_skin_binding_t bind_b = make_binding_b();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank_a = {0};
    nt_skeletal_bank_t bank_b = {0};
    nt_skeletal_bank_bake(&bank_a, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_a, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    nt_skeletal_mat34_t frame_a[2];
    memcpy(frame_a, nt_gfx_fake_last_texture_data(), sizeof(frame_a));

    nt_skeletal_bank_bake(&bank_b, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_b, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    nt_skeletal_mat34_t frame_b[2];
    memcpy(frame_b, nt_gfx_fake_last_texture_data(), sizeof(frame_b));

    TEST_ASSERT_NOT_EQUAL_UINT32(bank_a.texture.id, bank_b.texture.id);
    TEST_ASSERT_TRUE(fabsf(frame_a[0].r[0][3] - frame_b[0].r[0][3]) > 0.1F);

    nt_skeletal_mat34_t expected_b[2];
    cpu_palette_at(&skel, &bind_b, &c0, 0.0, expected_b);
    TEST_ASSERT_EQUAL_MEMORY(expected_b, frame_b, sizeof(expected_b));

    nt_skeletal_bank_shutdown(&bank_a);
    nt_skeletal_bank_shutdown(&bank_b);
    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_texture_destroy_count());
}
// #endregion

// #region lookup
static void test_lookup_row_crossing_snap_thresholds_and_single_sample(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();           /* 4 samples, frames 0..3 */
    const nt_skeletal_clip_t c1 = make_clip1_static(0.0); /* 1 sample, frame 4, duration 0 */
    const nt_skeletal_clip_t c2 = make_clip1_static(2.0); /* 1 sample, frame 5, duration 2 */
    const nt_skeletal_clip_t *clips[3] = {&c0, &c1, &c2};

    /* Width 12, P = 2 (6 texels/frame) -> fpr = 2:
     * row 0: frame 0 (x=0), frame 1 (x=6)
     * row 1: frame 2 (x=0), frame 3 (x=6)
     * row 2: frame 4 (x=0), frame 5 (x=6) */
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 3U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});

    /* Midpoint across row boundary: frame 1 (6,0) -> frame 2 (0,1), alpha = 0.5. */
    const nt_deformation_binding_t cross = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT32(bank.texture.id, cross.texture.id);
    TEST_ASSERT_EQUAL_UINT16(6U, cross.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, cross.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, cross.x1);
    TEST_ASSERT_EQUAL_UINT16(1U, cross.y1);
    TEST_ASSERT_TRUE(fabsf(cross.alpha - 0.5F) < 1e-6F);

    /* Explicit 2^-20 snap tests: lower snap (alpha ~ 3e-8), upper snap (alpha ~ 1 - 3e-8), and non-snapping exterior (alpha ~ 3e-4). */
    const nt_deformation_binding_t snap_lo = nt_skeletal_bank_lookup(&bank, 0U, (1.0 / 3.0) + 1e-8);
    TEST_ASSERT_EQUAL_UINT16(6U, snap_lo.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, snap_lo.y0);
    TEST_ASSERT_EQUAL_UINT16(6U, snap_lo.x1);
    TEST_ASSERT_EQUAL_UINT16(0U, snap_lo.y1);
    TEST_ASSERT_TRUE(snap_lo.alpha == 0.0F);

    const nt_deformation_binding_t snap_hi = nt_skeletal_bank_lookup(&bank, 0U, (1.0 / 3.0) - 1e-8);
    TEST_ASSERT_EQUAL_UINT16(6U, snap_hi.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, snap_hi.y0);
    TEST_ASSERT_EQUAL_UINT16(6U, snap_hi.x1);
    TEST_ASSERT_EQUAL_UINT16(0U, snap_hi.y1);
    TEST_ASSERT_TRUE(snap_hi.alpha == 0.0F);

    const nt_deformation_binding_t no_snap = nt_skeletal_bank_lookup(&bank, 0U, (1.0 / 3.0) + 1e-4);
    TEST_ASSERT_EQUAL_UINT16(6U, no_snap.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, no_snap.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, no_snap.x1);
    TEST_ASSERT_EQUAL_UINT16(1U, no_snap.y1);
    TEST_ASSERT_TRUE(no_snap.alpha > 2e-4F && no_snap.alpha < 4e-4F);

    /* End time t == duration lands on frame 3 with alpha == 0. */
    const nt_deformation_binding_t end = nt_skeletal_bank_lookup(&bank, 0U, 1.0);
    TEST_ASSERT_EQUAL_UINT16(6U, end.x0);
    TEST_ASSERT_EQUAL_UINT16(1U, end.y0);
    TEST_ASSERT_EQUAL_UINT16(6U, end.x1);
    TEST_ASSERT_EQUAL_UINT16(1U, end.y1);
    TEST_ASSERT_TRUE(end.alpha == 0.0F);

    /* sample_count == 1 (duration 0 and duration > 0): single origin, alpha == 0. */
    const nt_deformation_binding_t st0 = nt_skeletal_bank_lookup(&bank, 1U, 0.0);
    TEST_ASSERT_EQUAL_UINT16(0U, st0.x0);
    TEST_ASSERT_EQUAL_UINT16(2U, st0.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, st0.x1);
    TEST_ASSERT_EQUAL_UINT16(2U, st0.y1);
    TEST_ASSERT_TRUE(st0.alpha == 0.0F);

    const nt_deformation_binding_t st2 = nt_skeletal_bank_lookup(&bank, 2U, 1.37);
    TEST_ASSERT_EQUAL_UINT16(6U, st2.x0);
    TEST_ASSERT_EQUAL_UINT16(2U, st2.y0);
    TEST_ASSERT_EQUAL_UINT16(6U, st2.x1);
    TEST_ASSERT_EQUAL_UINT16(2U, st2.y1);
    TEST_ASSERT_TRUE(st2.alpha == 0.0F);

    nt_skeletal_bank_shutdown(&bank);
}

static void test_lookup_integrates_with_tracks_advance_loop_and_reverse(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 6U});

    nt_skeletal_track_t tr = {.time = 0.05, .duration = c0.duration, .speed = -1.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING};
    nt_skeletal_tracks_advance(&tr, 1U, 0.15);
    const nt_deformation_binding_t s = nt_skeletal_bank_lookup(&bank, 0U, tr.time);
    TEST_ASSERT_EQUAL_UINT16(0U, s.x0);
    TEST_ASSERT_EQUAL_UINT16(2U, s.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, s.x1);
    TEST_ASSERT_EQUAL_UINT16(3U, s.y1);
    TEST_ASSERT_TRUE(fabsf(s.alpha - 0.7F) < 1e-4F);

    tr.flags = NT_SKELETAL_TRACK_OCCUPIED;
    tr.speed = 1.0F;
    nt_skeletal_tracks_advance(&tr, 1U, 5.0);
    const nt_deformation_binding_t clamped = nt_skeletal_bank_lookup(&bank, 0U, tr.time);
    TEST_ASSERT_EQUAL_UINT16(0U, clamped.x0);
    TEST_ASSERT_EQUAL_UINT16(3U, clamped.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, clamped.x1);
    TEST_ASSERT_EQUAL_UINT16(3U, clamped.y1);
    TEST_ASSERT_TRUE(clamped.alpha == 0.0F);

    nt_skeletal_bank_shutdown(&bank);
}
// #endregion

// #region context loss, replacement and lifecycle
static void test_context_loss_rebake_frees_husk_slot_and_reproduces_texels(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    const nt_skeletal_bank_desc_t desc = {.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &desc);
    const nt_texture_t first_tex = bank.texture;
    const size_t bytes = nt_gfx_fake_last_texture_data_size();
    uint8_t first_copy[12U * 2U * 16U];
    TEST_ASSERT_EQUAL_UINT64(sizeof(first_copy), bytes);
    memcpy(first_copy, nt_gfx_fake_last_texture_data(), bytes);

    /* Live rebake destroys the previous live texture before creating the replacement. */
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_texture_destroy_count());
    TEST_ASSERT_NOT_EQUAL_UINT32(first_tex.id, bank.texture.id);
    const nt_texture_t second_tex = bank.texture;

    /* Context loss turns second_tex into a husk (slot still valid until destroyed). */
    nt_gfx_fake_set_context_lost(true);
    next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(second_tex));
    uint16_t tw = 0U;
    uint16_t th = 0U;
    TEST_ASSERT_TRUE(nt_gfx_texture_size(second_tex, &tw, &th));

    nt_gfx_fake_set_context_lost(false);
    next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);

    /* Rebake after restore frees the husk slot and uploads bit-identical texels. */
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_FALSE(nt_gfx_texture_size(second_tex, &tw, &th));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    TEST_ASSERT_NOT_EQUAL_UINT32(second_tex.id, bank.texture.id);
    TEST_ASSERT_EQUAL_UINT64(bytes, nt_gfx_fake_last_texture_data_size());
    TEST_ASSERT_EQUAL_MEMORY(first_copy, nt_gfx_fake_last_texture_data(), bytes);

    nt_skeletal_bank_shutdown(&bank);
}

static void test_loss_before_and_during_bake_frees_husk_and_retries_cleanly(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    const nt_skeletal_bank_desc_t desc = {.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U};

    /* Case 1: loss hits inside nt_gfx_make_texture (on default sampler create). */
    nt_skeletal_bank_t bank = {0};
    nt_gfx_fake_lose_context_on_sampler_create();
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(bank.texture));

    /* Restore and bake a live texture, then lose context so bank holds a non-zero husk. */
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_skeletal_bank_bake(&bank, &desc);
    const nt_texture_t husk = bank.texture;
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(husk));

    nt_gfx_fake_set_context_lost(true);
    next_frame();
    uint16_t tw = 0U;
    uint16_t th = 0U;
    TEST_ASSERT_TRUE(nt_gfx_texture_size(husk, &tw, &th));

    /* Case 2: bake while context_lost is already latched destroys the husk, skips upload, stays INVALID. */
    const uint32_t creates_before = nt_gfx_fake_texture_create_count();
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_EQUAL_UINT32(creates_before, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_FALSE(nt_gfx_texture_size(husk, &tw, &th));

    /* Restore and retry: succeeds. */
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));

    nt_skeletal_bank_shutdown(&bank);
}

static void test_shutdown_accepts_null_zero_and_double_call(void) {
    nt_skeletal_bank_shutdown(NULL);
    nt_skeletal_bank_t zero = {0};
    nt_skeletal_bank_shutdown(&zero);
    nt_skeletal_bank_shutdown(&zero);
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_texture_destroy_count());
}
// #endregion

// #region asserts
#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_bake_asserts_on_width_below_3p_and_height_above_max(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *one[1] = {&c0};
    const nt_skeletal_clip_t *two[2] = {&c0, &c0}; /* 8 frames -> at width 6 (fpr = 1), height = 8 */
    nt_skeletal_bank_t bank = {0};

    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = one, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 5U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "wider than bank texture"));

    /* width = 6 <= max_size = 6 passes width check and hits height = 8 > 6 specifically. */
    const uint32_t saved_max = g_nt_gfx.gpu_caps.max_texture_size;
    g_nt_gfx.gpu_caps.max_texture_size = 6U;
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = two, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 6U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "max_texture_size"));
    g_nt_gfx.gpu_caps.max_texture_size = saved_max;
}

static void test_bake_asserts_on_rig_id_joint_count_and_bad_clip_shapes(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *one[1] = {&c0};
    nt_skeletal_bank_t bank = {0};
    nt_test_assert_install();

    /* Binding rig_compat_id mismatch. */
    nt_skin_binding_t bad_bind = bind;
    bad_bind.rig_compat_id.value ^= 1ULL;
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bad_bind, .clips = one, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "binding rig_compat_id"));

    /* Clip rig_compat_id mismatch. */
    nt_skeletal_clip_t bad_clip = c0;
    bad_clip.rig_compat_id.value ^= 1ULL;
    const nt_skeletal_clip_t *bad_clips[1] = {&bad_clip};
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "clip rig_compat_id"));

    /* Clip joint_count mismatch. */
    bad_clip = c0;
    bad_clip.joint_count = 2U;
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "joint_count"));

    /* sample_count == 1 with sampled rows must assert before allocating staging. */
    bad_clip = make_clip1_static(1.0);
    bad_clip.n_t = 1U;
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "sampled rows"));

    /* Tiny subnormal duration overflowing (sample_count - 1) / duration to +Inf. */
    bad_clip = c0;
    bad_clip.duration = 1e-308;
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "valid duration"));
}

static void test_bake_asserts_on_bad_format_tolerance_and_uninitialized_gfx(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    nt_skeletal_bank_t bank = {0};

    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.0F}));
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = -0.1F}));
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = INFINITY}));
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA8, .width = 12U}));

    nt_gfx_shutdown();
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "nt_gfx_init"));
}

static void test_bake_fp16_asserts_on_linear_negative_overflow_and_tolerance(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    nt_skeletal_bank_t bank = {0};

    /* Negative linear 3x3 scale entry (-65505) is < 65520 (rounds finite in f16) yet exceeds 65504. */
    nt_skeletal_trs_t huge_base[3] = {k_rest[0], k_rest[1], k_rest[2]};
    huge_base[1].s[0] = -65505.0F;
    nt_skeletal_clip_t huge_clip = make_clip1_static(0.0);
    huge_clip.base = huge_base;
    const nt_skeletal_clip_t *huge_clips[1] = {&huge_clip};

    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = huge_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 1.0F}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "65504"));

#if NT_SKELETAL_CHECKS
    /* Magnitude ~100 (cm scale): FP16 ULP is 0.0625 -> quantization error > 0.001 asserts cleanly. */
    nt_skeletal_trs_t cm_base[3] = {k_rest[0], k_rest[1], k_rest[2]};
    cm_base[1].t[0] = 100.23F;
    nt_skeletal_clip_t cm_clip = make_clip1_static(0.0);
    cm_clip.base = cm_base;
    const nt_skeletal_clip_t *cm_clips[1] = {&cm_clip};
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = cm_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.001F}));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "fp16_tolerance"));
#endif
}

static void test_bake_after_lost_context_asserts_when_restored_caps_reject_width(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    const nt_skeletal_bank_desc_t desc = {.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 8192U};

    nt_gfx_fake_set_context_lost(true);
    next_frame();
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);

    nt_gfx_fake_set_context_lost(false);
    next_frame(); /* restored fake reports max_texture_size = 4096 */
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(&bank, &desc));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "max_texture_size"));
    nt_skeletal_bank_shutdown(&bank);
}

static void test_lookup_asserts_on_out_of_range_clip_and_time(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_bank_lookup(&bank, 1U, 0.0));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_bank_lookup(&bank, 0U, -0.01));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_bank_lookup(&bank, 0U, 1.01));
    nt_skeletal_bank_shutdown(&bank);
}
#endif
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_bake_fp32_layout_asymmetric_palette_parity_and_zero_tail);
    RUN_TEST(test_bake_width_zero_respects_max_texture_size_and_lost_caps);
    RUN_TEST(test_bank_retains_no_asset_pointers_after_bake);
    RUN_TEST(test_bake_fp16_matches_nt_half_bits_zeros_tail_and_checks_translation_only);
    RUN_TEST(test_second_bank_for_another_binding_shares_only_clips);
    RUN_TEST(test_lookup_row_crossing_snap_thresholds_and_single_sample);
    RUN_TEST(test_lookup_integrates_with_tracks_advance_loop_and_reverse);
    RUN_TEST(test_context_loss_rebake_frees_husk_slot_and_reproduces_texels);
    RUN_TEST(test_loss_before_and_during_bake_frees_husk_and_retries_cleanly);
    RUN_TEST(test_shutdown_accepts_null_zero_and_double_call);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_bake_asserts_on_width_below_3p_and_height_above_max);
    RUN_TEST(test_bake_asserts_on_rig_id_joint_count_and_bad_clip_shapes);
    RUN_TEST(test_bake_asserts_on_bad_format_tolerance_and_uninitialized_gfx);
    RUN_TEST(test_bake_fp16_asserts_on_linear_negative_overflow_and_tolerance);
    RUN_TEST(test_bake_after_lost_context_asserts_when_restored_caps_reject_width);
    RUN_TEST(test_lookup_asserts_on_out_of_range_clip_and_time);
#endif
    return UNITY_END();
}
