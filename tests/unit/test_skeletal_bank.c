#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "nt_half.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_gpu.h"
#include "unity.h"

/* FP16 death tests longjmp out of pack_frame_fp16 while transient bake work is live on heap. */
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/lsan_interface.h>
#define NT_TEST_LSAN_DISABLE() __lsan_disable()
#define NT_TEST_LSAN_ENABLE() __lsan_enable()
#endif
#elif defined(__SANITIZE_ADDRESS__)
#include <sanitizer/lsan_interface.h>
#define NT_TEST_LSAN_DISABLE() __lsan_disable()
#define NT_TEST_LSAN_ENABLE() __lsan_enable()
#endif
#ifndef NT_TEST_LSAN_DISABLE
#define NT_TEST_LSAN_DISABLE() ((void)0)
#define NT_TEST_LSAN_ENABLE() ((void)0)
#endif

static bool s_lsan_disabled;

#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_lsan_begin_death(void) {
    if (!s_lsan_disabled) {
        NT_TEST_LSAN_DISABLE();
        s_lsan_disabled = true;
    }
}
#endif

static void test_lsan_end_death(void) {
    if (s_lsan_disabled) {
        NT_TEST_LSAN_ENABLE();
        s_lsan_disabled = false;
    }
}

/* File-scope static zero bank guarantees tail-padding bytes are zeroed under C17. */
static const nt_skeletal_bank_t k_zero_bank = {0};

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
    nt_gfx_desc_t gfx_desc = nt_gfx_desc_defaults();
    gfx_desc.max_textures = 8;
    nt_gfx_init(&gfx_desc);
    nt_gfx_begin_frame(0, 0);
    nt_gfx_fake_capture_texture_data(true);
}

void tearDown(void) {
    test_lsan_end_death();
    nt_assert_handler = NULL;
    if (g_nt_gfx.initialized) {
        nt_gfx_shutdown();
    }
    nt_gfx_fake_reset();
}

static void next_frame(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

// #region layout and fp32/fp16 bake
static void test_bake_fp32_layout_asymmetric_palette_parity_and_zero_tail(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c1 = make_clip1_static(0.5);
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips[3] = {&c0, &c1, &c2};

    /* J = 3, P = 2 -> 6 texels/frame (not 9). Width 14 -> fpr = 2, 2 spare texels/row, 8 frames -> height 4.
     * Negative fp16_tolerance pins that RGBA32F ignores it. */
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 3U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 14U,
                                     .fp16_tolerance = -1.0F,
                                     .label = "crowd_fp32",
                                 });

    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    TEST_ASSERT_NOT_NULL(bank.clips);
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
    TEST_ASSERT_EQUAL_UINT32(14U * 4U * 16U, (uint32_t)nt_gfx_fake_last_texture_data_size());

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
    TEST_ASSERT_EQUAL_MEMORY(&k_zero_bank, &bank, sizeof(bank));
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

    /* Context lost during caps probe (max_texture_size == 0): width = 0 takes default 2048, keeps layout, texture INVALID. */
    nt_gfx_fake_set_context_lost(true);
    next_frame();
    g_nt_gfx.gpu_caps.max_texture_size = 0U;
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 0U});
    TEST_ASSERT_EQUAL_UINT16(2048U, bank.width);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_EQUAL_UINT32(1U, bank.clip_count);
    const nt_deformation_binding_t lost_b = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT32(0U, lost_b.texture.id);
    nt_skeletal_bank_shutdown(&bank);

    /* Hand-built static clip (!has_rows, sample_count = 2, duration = 0) collapses to 1 stored frame matching nt_skeletal_sample. */
    g_nt_gfx.gpu_caps.max_texture_size = saved_max;
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_skeletal_clip_t static2 = make_clip1_static(0.0);
    static2.sample_count = 2U;
    const nt_skeletal_clip_t *static_clips[1] = {&static2};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = static_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    TEST_ASSERT_EQUAL_UINT32(1U, bank.frame_count);
    TEST_ASSERT_EQUAL_UINT32(1U, bank.clips[0].sample_count);
    const nt_deformation_binding_t sb = nt_skeletal_bank_lookup(&bank, 0U, 0.0);
    TEST_ASSERT_TRUE(sb.alpha == 0.0F);
    nt_skeletal_bank_shutdown(&bank);
}

static void test_bank_retains_no_asset_pointers_after_bake(void) {
    /* Copy all asset arrays onto the stack, bake, then poison every asset array and descriptor. */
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

    /* Poison every asset backing array and wrapper — bank owns its clip table. */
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
    nt_skeletal_bank_desc_t desc = nt_skeletal_bank_desc_defaults();
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA16F, desc.format);
    TEST_ASSERT_TRUE(desc.fp16_tolerance == 0.005F);
    desc.skeleton = &skel;
    desc.binding = &bind;
    desc.clips = clips;
    desc.clip_count = 2U;
    desc.width = 14U;
    desc.fp16_tolerance = 0.002F;
    nt_skeletal_bank_bake(&bank, &desc);

    const nt_texture_desc_t td = nt_gfx_fake_last_texture_desc();
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA16F, td.format);
    TEST_ASSERT_EQUAL_STRING("skeletal_bank", td.label);
    TEST_ASSERT_EQUAL_UINT32(14U * 4U * 8U, (uint32_t)nt_gfx_fake_last_texture_data_size());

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

    /* Default fp16_tolerance == 0 disables the quantization check even at large scene translations. */
    nt_skeletal_trs_t cm_base[3] = {k_rest[0], k_rest[1], k_rest[2]};
    cm_base[1].t[0] = 100.23F;
    nt_skeletal_clip_t cm_clip = make_clip1_static(0.0);
    cm_clip.base = cm_base;
    const nt_skeletal_clip_t *cm_clips[1] = {&cm_clip};
    nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = cm_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.0F});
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
static void assert_single_origin(nt_deformation_binding_t b, uint16_t x, uint16_t y) {
    TEST_ASSERT_EQUAL_UINT16(x, b.x0);
    TEST_ASSERT_EQUAL_UINT16(y, b.y0);
    TEST_ASSERT_EQUAL_UINT16(x, b.x1);
    TEST_ASSERT_EQUAL_UINT16(y, b.y1);
    TEST_ASSERT_TRUE(b.alpha == 0.0F);
}

static void test_lookup_row_crossing_snap_thresholds_first_frame_and_single_sample(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();           /* 4 samples, frames 0..3 */
    const nt_skeletal_clip_t c1 = make_clip1_static(0.0); /* 1 sample, frame 4, duration 0 */
    const nt_skeletal_clip_t c2 = make_clip2();           /* 3 samples, frames 5..7 (first_frame = 5) */
    const nt_skeletal_clip_t c3 = make_clip1_static(2.0); /* 1 sample, frame 8, duration 2 */
    const nt_skeletal_clip_t *clips[4] = {&c0, &c1, &c2, &c3};

    /* Width 12, P = 2 (6 texels/frame) -> fpr = 2:
     * row 0: frame 0 (0,0), frame 1 (6,0)
     * row 1: frame 2 (0,1), frame 3 (6,1)
     * row 2: frame 4 (0,2), frame 5 (6,2)
     * row 3: frame 6 (0,3), frame 7 (6,3)
     * row 4: frame 8 (0,4) */
    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 4U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});

    /* Midpoint across row boundary: frame 1 (6,0) -> frame 2 (0,1), alpha = 0.5. */
    const nt_deformation_binding_t cross = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT32(bank.texture.id, cross.texture.id);
    TEST_ASSERT_EQUAL_UINT16(6U, cross.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, cross.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, cross.x1);
    TEST_ASSERT_EQUAL_UINT16(1U, cross.y1);
    TEST_ASSERT_TRUE(fabsf(cross.alpha - 0.5F) < 1e-6F);

    /* Interpolated lookup on clip with first_frame > 0 crossing row 2 -> row 3: frame 5 (6,2) -> frame 6 (0,3), alpha = 0.5. */
    const nt_deformation_binding_t c2_mid = nt_skeletal_bank_lookup(&bank, 2U, 0.15);
    TEST_ASSERT_EQUAL_UINT16(6U, c2_mid.x0);
    TEST_ASSERT_EQUAL_UINT16(2U, c2_mid.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, c2_mid.x1);
    TEST_ASSERT_EQUAL_UINT16(3U, c2_mid.y1);
    TEST_ASSERT_TRUE(fabsf(c2_mid.alpha - 0.5F) < 1e-6F);

    /* Tight 2^-20 snap tests: lower/upper inside 2^-21, non-snapping just outside at 2^-19, plus cross-row upper snap. */
    assert_single_origin(nt_skeletal_bank_lookup(&bank, 0U, (1.0 / 3.0) + (0x1p-21 / 3.0)), 6U, 0U);
    assert_single_origin(nt_skeletal_bank_lookup(&bank, 0U, (1.0 / 3.0) - (0x1p-21 / 3.0)), 6U, 0U);
    /* Upper snap across row 0 -> row 1: frame 1 + (1 - 2^-21) must snap to frame 2 at (0, 1). */
    assert_single_origin(nt_skeletal_bank_lookup(&bank, 0U, (2.0 / 3.0) - (0x1p-21 / 3.0)), 0U, 1U);

    const nt_deformation_binding_t no_snap_lo = nt_skeletal_bank_lookup(&bank, 0U, (1.0 / 3.0) + (0x1p-19 / 3.0));
    TEST_ASSERT_EQUAL_UINT16(6U, no_snap_lo.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, no_snap_lo.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, no_snap_lo.x1);
    TEST_ASSERT_EQUAL_UINT16(1U, no_snap_lo.y1);
    TEST_ASSERT_TRUE(no_snap_lo.alpha > 0.0F && no_snap_lo.alpha < 1e-5F);

    const nt_deformation_binding_t no_snap_hi = nt_skeletal_bank_lookup(&bank, 0U, (1.0 / 3.0) - (0x1p-19 / 3.0));
    TEST_ASSERT_EQUAL_UINT16(0U, no_snap_hi.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, no_snap_hi.y0);
    TEST_ASSERT_EQUAL_UINT16(6U, no_snap_hi.x1);
    TEST_ASSERT_EQUAL_UINT16(0U, no_snap_hi.y1);
    TEST_ASSERT_TRUE(no_snap_hi.alpha > 0.9999F && no_snap_hi.alpha < 1.0F);

    /* End time t == duration lands on frame 3; sample_count == 1 clips return one origin with alpha == 0. */
    assert_single_origin(nt_skeletal_bank_lookup(&bank, 0U, 1.0), 6U, 1U);
    assert_single_origin(nt_skeletal_bank_lookup(&bank, 1U, 0.0), 0U, 2U);
    assert_single_origin(nt_skeletal_bank_lookup(&bank, 3U, 1.37), 0U, 4U);

    nt_skeletal_bank_shutdown(&bank);
}

static void test_lookup_integrates_with_advance_time_loop_and_reverse(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 6U});

    double t = nt_skeletal_advance_span(0.05, c0.duration, -0.15, true).cur;
    const nt_deformation_binding_t s = nt_skeletal_bank_lookup(&bank, 0U, t);
    TEST_ASSERT_EQUAL_UINT16(0U, s.x0);
    TEST_ASSERT_EQUAL_UINT16(2U, s.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, s.x1);
    TEST_ASSERT_EQUAL_UINT16(3U, s.y1);
    TEST_ASSERT_TRUE(fabsf(s.alpha - 0.7F) < 1e-4F);

    t = nt_skeletal_advance_span(t, c0.duration, 5.0, false).cur;
    const nt_deformation_binding_t clamped = nt_skeletal_bank_lookup(&bank, 0U, t);
    TEST_ASSERT_EQUAL_UINT16(0U, clamped.x0);
    TEST_ASSERT_EQUAL_UINT16(3U, clamped.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, clamped.x1);
    TEST_ASSERT_EQUAL_UINT16(3U, clamped.y1);
    TEST_ASSERT_TRUE(clamped.alpha == 0.0F);

    nt_skeletal_bank_shutdown(&bank);
}
// #endregion

// #region context loss, R6 replacement and lifecycle
static void test_context_loss_and_r6_rebake_replaces_layout_format_and_frees_husks(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c1 = make_clip1_static(0.5);
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips1[1] = {&c0};
    const nt_skeletal_clip_t *clips3[3] = {&c0, &c1, &c2};
    const nt_skeletal_bank_desc_t desc1 = {.skeleton = &skel, .binding = &bind, .clips = clips1, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U};
    const nt_skeletal_bank_desc_t desc3 = {.skeleton = &skel, .binding = &bind, .clips = clips3, .clip_count = 3U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 14U, .fp16_tolerance = 0.002F};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_bake(&bank, &desc1);
    const nt_texture_t first_tex = bank.texture;
    const size_t bytes1 = nt_gfx_fake_last_texture_data_size();
    uint8_t first_copy[12U * 2U * 16U];
    TEST_ASSERT_EQUAL_UINT32((uint32_t)sizeof(first_copy), (uint32_t)bytes1);
    memcpy(first_copy, nt_gfx_fake_last_texture_data(), bytes1);

    /* R6 in-place rebake with different clip_count (1 -> 3), width (12 -> 14), format (FP32 -> FP16). */
    nt_skeletal_bank_bake(&bank, &desc3);
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_texture_destroy_count());
    TEST_ASSERT_NOT_EQUAL_UINT32(first_tex.id, bank.texture.id);
    TEST_ASSERT_NOT_NULL(bank.clips);
    TEST_ASSERT_EQUAL_UINT32(3U, bank.clip_count);
    TEST_ASSERT_EQUAL_UINT32(8U, bank.frame_count);
    TEST_ASSERT_EQUAL_UINT16(14U, bank.width);
    TEST_ASSERT_EQUAL_UINT16(4U, bank.height);
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA16F, nt_gfx_fake_last_texture_desc().format);
    const nt_deformation_binding_t b2 = nt_skeletal_bank_lookup(&bank, 2U, 0.3);
    TEST_ASSERT_EQUAL_UINT16(0U, b2.x0);
    TEST_ASSERT_EQUAL_UINT16(3U, b2.y0);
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

    /* Rebake back to desc1 after restore frees the husk slot and uploads bit-identical texels. */
    nt_skeletal_bank_bake(&bank, &desc1);
    TEST_ASSERT_FALSE(nt_gfx_texture_size(second_tex, &tw, &th));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    TEST_ASSERT_NOT_EQUAL_UINT32(second_tex.id, bank.texture.id);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)bytes1, (uint32_t)nt_gfx_fake_last_texture_data_size());
    TEST_ASSERT_EQUAL_MEMORY(first_copy, nt_gfx_fake_last_texture_data(), bytes1);

    nt_skeletal_bank_shutdown(&bank);
}

static void test_loss_before_and_during_bake_keeps_layout_frees_husk_and_retries(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    const nt_skeletal_bank_desc_t desc = {.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U};

    /* Case 1: loss hits inside nt_gfx_make_texture -> texture INVALID, clip table/layout stay valid so lookup does not trap. */
    nt_skeletal_bank_t bank = {0};
    nt_gfx_fake_lose_context_on_sampler_create();
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(bank.texture));
    TEST_ASSERT_EQUAL_UINT32(1U, bank.clip_count);
    const nt_deformation_binding_t b_during = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT32(0U, b_during.texture.id);
    TEST_ASSERT_EQUAL_UINT16(6U, b_during.x0);
    TEST_ASSERT_EQUAL_UINT16(1U, b_during.y1);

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

    /* Case 2: bake while context_lost is already latched destroys the husk, skips upload, keeps clip table/layout, texture INVALID. */
    const uint32_t creates_before = nt_gfx_fake_texture_create_count();
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_EQUAL_UINT32(creates_before, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_EQUAL_UINT32(1U, bank.clip_count);
    TEST_ASSERT_FALSE(nt_gfx_texture_size(husk, &tw, &th));
    const nt_deformation_binding_t b_before = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT32(0U, b_before.texture.id);

    /* Restore and retry: succeeds. */
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));

    nt_skeletal_bank_shutdown(&bank);
    TEST_ASSERT_EQUAL_MEMORY(&k_zero_bank, &bank, sizeof(bank));
}

/* Two-bank replacement swap (R6): if context loss hits while creating the second
 * bank's texture, rolling back both fresh banks keeps the prior banks intact and
 * avoids leaking the first fresh texture slot. */
static void test_two_bank_replacement_swap_loss_on_second_texture_keeps_old_banks_intact(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind_a = make_binding_a();
    const nt_skin_binding_t bind_b = make_binding_b();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *one[1] = {&c0};
    const nt_skeletal_clip_t *two[2] = {&c0, &c2};

    nt_skeletal_bank_t bank_a = {0};
    nt_skeletal_bank_t bank_b = {0};
    nt_skeletal_bank_bake(&bank_a, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_a, .clips = one, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 16U});
    nt_skeletal_bank_bake(&bank_b, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_b, .clips = one, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 16U});
    const nt_texture_t old_a = bank_a.texture;
    const nt_texture_t old_b = bank_b.texture;

    nt_skeletal_bank_t next_a = {0};
    nt_skeletal_bank_t next_b = {0};
    nt_skeletal_bank_bake(&next_a, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_a, .clips = two, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 16U});
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(next_a.texture));

    /* Lose the GL context mid-frame before creating the second bank's texture (before
     * begin_frame latches g_nt_gfx.context_lost): old banks still pass texture_ready(),
     * while next_b's texture creation fails and returns INVALID. */
    nt_gfx_fake_set_context_lost(true);
    nt_skeletal_bank_bake(&next_b, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_b, .clips = two, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 16U});
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(next_b.texture));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank_a.texture));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank_b.texture));

    /* Roll back both replacement banks; old 1-clip banks remain intact and safe to look up. */
    const nt_texture_t leaked_a = next_a.texture;
    nt_skeletal_bank_shutdown(&next_a);
    nt_skeletal_bank_shutdown(&next_b);
    uint16_t tw = 0U;
    uint16_t th = 0U;
    TEST_ASSERT_FALSE(nt_gfx_texture_size(leaked_a, &tw, &th));
    TEST_ASSERT_EQUAL_UINT32(1U, bank_a.clip_count);
    TEST_ASSERT_EQUAL_UINT32(1U, bank_b.clip_count);
    TEST_ASSERT_EQUAL_UINT32(old_a.id, bank_a.texture.id);
    TEST_ASSERT_EQUAL_UINT32(old_b.id, bank_b.texture.id);
    (void)nt_skeletal_bank_lookup(&bank_a, 0U, 0.5);
    (void)nt_skeletal_bank_lookup(&bank_b, 0U, 0.5);

    /* After context loss latches and restores, retrying the 2-clip swap succeeds. */
    next_frame();
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_skeletal_bank_bake(&next_a, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_a, .clips = two, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 16U});
    nt_skeletal_bank_bake(&next_b, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_b, .clips = two, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 16U});
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(next_a.texture));
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(next_b.texture));
    nt_skeletal_bank_shutdown(&bank_a);
    nt_skeletal_bank_shutdown(&bank_b);
    bank_a = next_a;
    bank_b = next_b;
    TEST_ASSERT_EQUAL_UINT32(2U, bank_a.clip_count);
    TEST_ASSERT_EQUAL_UINT32(2U, bank_b.clip_count);
    (void)nt_skeletal_bank_lookup(&bank_a, 1U, 0.5);
    (void)nt_skeletal_bank_lookup(&bank_b, 1U, 0.5);

    nt_skeletal_bank_shutdown(&bank_a);
    nt_skeletal_bank_shutdown(&bank_b);
}

static void test_shutdown_zero_and_double_call_and_post_gfx_empty(void) {
    nt_skeletal_bank_t zero = {0};
    nt_skeletal_bank_shutdown(&zero);
    nt_skeletal_bank_shutdown(&zero);
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_texture_destroy_count());

    /* Shutting down an empty bank after nt_gfx_shutdown is safe (no texture to destroy). */
    nt_gfx_shutdown();
    nt_skeletal_bank_shutdown(&zero);
}
// #endregion

// #region asserts
#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void expect_bake_assert(nt_skeletal_bank_t *bank, const nt_skeletal_bank_desc_t *desc, const char *expr_substr) {
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(bank, desc));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, expr_substr));
}

static void expect_lookup_assert(const nt_skeletal_bank_t *bank, uint32_t clip_index, double time, const char *expr_substr) {
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_bank_lookup(bank, clip_index, time));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, expr_substr));
}

static void test_bake_asserts_on_width_and_height_overflow(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *one[1] = {&c0};
    const nt_skeletal_clip_t *two[2] = {&c0, &c0}; /* 8 frames -> at width 6 (fpr = 1), height = 8 */
    nt_skeletal_bank_t bank = {0};

    nt_test_assert_install();
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = one, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 5U},
                       "wider than bank texture");

    /* width = 6 <= max_size = 6 passes width check and hits height = 8 > 6 specifically. */
    const uint32_t saved_max = g_nt_gfx.gpu_caps.max_texture_size;
    g_nt_gfx.gpu_caps.max_texture_size = 6U;
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = two, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 6U}, "max_texture_size");
    g_nt_gfx.gpu_caps.max_texture_size = saved_max;

    /* height > UINT16_MAX asserts even while context_lost bypasses max_texture_size. */
    nt_gfx_fake_set_context_lost(true);
    next_frame();
    const nt_skeletal_clip_t tall = {
        .rig_compat_id = {.value = TEST_RIG_ID}, .duration = 1.0, .base = k_rest, .blocks = k_clip0_blocks, .t_joint = k_clip0_t_joint, .sample_count = 65536U, .joint_count = 3U, .n_t = 1U};
    const nt_skeletal_clip_t *tall_clips[1] = {&tall};
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = tall_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 6U},
                       "uint16 origin range");
    nt_gfx_fake_set_context_lost(false);
    next_frame();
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
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bad_bind, .clips = one, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U},
                       "binding rig_compat_id");

    /* Clip rig_compat_id and joint_count mismatches at clip_index == 1 (non-first clip). */
    nt_skeletal_clip_t bad_clip = c0;
    bad_clip.rig_compat_id.value ^= 1ULL;
    const nt_skeletal_clip_t *two_bad[2] = {&c0, &bad_clip};
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = two_bad, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U},
                       "clip rig_compat_id");

    bad_clip = c0;
    bad_clip.joint_count = 2U;
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = two_bad, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}, "joint_count");

    /* sample_count == 1 with sampled rows (n_q) must assert upfront. */
    bad_clip = make_clip1_static(1.0);
    bad_clip.n_q = 1U;
    const nt_skeletal_clip_t *bad_clips[1] = {&bad_clip};
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}, "sampled rows");

    /* Tiny subnormal duration overflowing (sample_count - 1) / duration to +Inf, and duration == 0 with sample_count >= 2. */
    bad_clip = c0;
    bad_clip.duration = 1e-308;
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U},
                       "valid duration");

    bad_clip = c0;
    bad_clip.duration = 0.0;
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U},
                       "valid duration");

    /* Malformed clip pointers must assert upfront in Pass 1 even when context_lost skips Pass 2,
     * and must not mutate an already-baked bank. */
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = one, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    const nt_texture_t prev_tex = bank.texture;
    const nt_skeletal_bank_clip_t *prev_clips = bank.clips;

    bad_clip = c0;
    bad_clip.base = NULL;
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}, "base pose");
    TEST_ASSERT_EQUAL_UINT32(prev_tex.id, bank.texture.id);
    TEST_ASSERT_EQUAL_PTR(prev_clips, bank.clips);

    nt_gfx_fake_set_context_lost(true);
    next_frame();
    bad_clip = c0;
    bad_clip.blocks = NULL;
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}, "blocks");
    bad_clip = c0;
    bad_clip.t_joint = NULL;
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = bad_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}, "t_joint");
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_skeletal_bank_shutdown(&bank);
}

static void test_bake_asserts_on_bad_desc_tolerance_and_gfx_order(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    nt_skeletal_bank_t bank = {0};

    nt_test_assert_install();
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 0U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}, "clip_count");

    const float bad_tols[3] = {-0.1F, INFINITY, NAN};
    for (uint32_t i = 0U; i < 3U; ++i) {
        expect_bake_assert(
            &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = bad_tols[i]},
            "fp16_tolerance");
    }
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA8, .width = 12U}, "RGBA16F");

    /* shutdown(NULL) asserts. */
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_shutdown(NULL));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "bank != NULL"));

    /* Bake and shutdown with live texture both assert after nt_gfx_shutdown. */
    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    nt_gfx_shutdown();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_shutdown(&bank));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "nt_gfx_shutdown"));
    expect_bake_assert(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}, "nt_gfx_init");
    bank.texture = (nt_texture_t){0};
    nt_skeletal_bank_shutdown(&bank);
}

static void test_bake_fp16_asserts_on_linear_negative_overflow_and_per_axis_tolerance(void) {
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
    test_lsan_begin_death();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = huge_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 1.0F}));
    test_lsan_end_death();
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "65504"));

    /* Overflow > 65504 asserts unconditionally even when fp16_tolerance == 0.0F disables the error check. */
    test_lsan_begin_death();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = huge_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.0F}));
    test_lsan_end_death();
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "65504"));

    /* FP16 per-axis translation tolerance runs under NT_SKELETAL_CHECKS when > 0: test X (row 0) and Z (row 2) at cm magnitude ~100. */
    nt_skeletal_trs_t cm_base[3] = {k_rest[0], k_rest[1], k_rest[2]};
    cm_base[1].t[0] = 100.23F;
    nt_skeletal_clip_t cm_clip = make_clip1_static(0.0);
    cm_clip.base = cm_base;
    const nt_skeletal_clip_t *cm_clips[1] = {&cm_clip};
#if NT_SKELETAL_CHECKS
    test_lsan_begin_death();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = cm_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.001F}));
    test_lsan_end_death();
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "fp16_tolerance"));

    cm_base[1].t[0] = k_rest[1].t[0];
    cm_base[1].t[2] = 100.23F;
    test_lsan_begin_death();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = cm_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.001F}));
    test_lsan_end_death();
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "fp16_tolerance"));
#else
    nt_skeletal_bank_bake(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = cm_clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.001F});
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    nt_skeletal_bank_shutdown(&bank);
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

static void test_lookup_asserts_on_empty_bank_and_out_of_range_clip_and_time(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c1 = make_clip1_static(0.5);
    const nt_skeletal_clip_t *clips[2] = {&c0, &c1};

    nt_skeletal_bank_t bank = {0};
    nt_test_assert_install();
    expect_lookup_assert(&bank, 0U, 0.0, "clip_count");

    nt_skeletal_bank_bake(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 2U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    expect_lookup_assert(&bank, 2U, 0.0, "clip_count");
    expect_lookup_assert(&bank, 0U, -0.01, "entry->duration");
    expect_lookup_assert(&bank, 0U, 1.01, "entry->duration");
    expect_lookup_assert(&bank, 0U, (double)NAN, "entry->duration");
    expect_lookup_assert(&bank, 0U, (double)INFINITY, "entry->duration");
    expect_lookup_assert(&bank, 1U, 0.6, "entry->duration");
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
    RUN_TEST(test_lookup_row_crossing_snap_thresholds_first_frame_and_single_sample);
    RUN_TEST(test_lookup_integrates_with_advance_time_loop_and_reverse);
    RUN_TEST(test_context_loss_and_r6_rebake_replaces_layout_format_and_frees_husks);
    RUN_TEST(test_loss_before_and_during_bake_keeps_layout_frees_husk_and_retries);
    RUN_TEST(test_two_bank_replacement_swap_loss_on_second_texture_keeps_old_banks_intact);
    RUN_TEST(test_shutdown_zero_and_double_call_and_post_gfx_empty);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_bake_asserts_on_width_and_height_overflow);
    RUN_TEST(test_bake_asserts_on_rig_id_joint_count_and_bad_clip_shapes);
    RUN_TEST(test_bake_asserts_on_bad_desc_tolerance_and_gfx_order);
    RUN_TEST(test_bake_fp16_asserts_on_linear_negative_overflow_and_per_axis_tolerance);
    RUN_TEST(test_bake_after_lost_context_asserts_when_restored_caps_reject_width);
    RUN_TEST(test_lookup_asserts_on_empty_bank_and_out_of_range_clip_and_time);
#endif
    return UNITY_END();
}
