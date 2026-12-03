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

/* Two-joint asymmetric hierarchy with non-identity inverse binds and swapped remap. */
static const uint16_t k_parent[2] = {NT_SKELETAL_NO_PARENT, 0U};
static const uint16_t k_subtree_end[2] = {2U, 2U};
static const uint32_t k_joint_id[2] = {0x1001U, 0x2002U};
static const nt_skeletal_trs_t k_rest[2] = {
    {.t = {0.2F, 0.5F, -0.3F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
    {.t = {0.0F, 1.2F, 0.1F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}, .s = {1.0F, 1.0F, 1.0F}},
};

static const uint16_t k_remap_a[2] = {1U, 0U};
static const nt_skeletal_mat34_t k_ib_a[2] = {
    {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, -1.2F}, {0.0F, 0.0F, 1.0F, -0.1F}}},
    {.r = {{1.0F, 0.0F, 0.0F, -0.2F}, {0.0F, 1.0F, 0.0F, -0.5F}, {0.0F, 0.0F, 1.0F, 0.3F}}},
};

static const uint16_t k_remap_b[2] = {0U, 1U};
static const nt_skeletal_mat34_t k_ib_b[2] = {
    {.r = {{1.0F, 0.0F, 0.0F, 0.4F}, {0.0F, 1.0F, 0.0F, -0.2F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
    {.r = {{1.0F, 0.0F, 0.0F, -0.1F}, {0.0F, 1.0F, 0.0F, 0.7F}, {0.0F, 0.0F, 1.0F, -0.5F}}},
};

/* Clip 0: 4 samples over 1.0 s (non-binary step 1/3 s), root T + child Q animated. */
static const uint16_t k_clip0_t_joint[1] = {0U};
static const uint16_t k_clip0_q_joint[1] = {1U};
static const float k_clip0_blocks[4 * 7] = {
    /* sample 0: t0, q1 (0 deg Z) */
    0.2F,
    0.5F,
    -0.3F,
    0.0F,
    0.0F,
    0.0F,
    1.0F,
    /* sample 1: t0, q1 (30 deg Z) */
    0.8F,
    0.7F,
    -0.1F,
    0.0F,
    0.0F,
    0.25881904F,
    0.96592583F,
    /* sample 2: t0, q1 (60 deg Z) */
    1.5F,
    0.4F,
    0.2F,
    0.0F,
    0.0F,
    0.5F,
    0.86602540F,
    /* sample 3: t0, q1 (90 deg Z) */
    0.2F,
    0.5F,
    -0.3F,
    0.0F,
    0.0F,
    0.70710678F,
    0.70710678F,
};

/* Clip 2: 3 samples over 0.6 s, child T animated. */
static const uint16_t k_clip2_t_joint[1] = {1U};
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
        .joint_count = 2U,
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
        .s_joint = NULL,
        .sample_count = 4U,
        .joint_count = 2U,
        .n_t = 1U,
        .n_q = 1U,
        .n_s = 0U,
    };
}

/* Static clip: sample_count == 1 with non-zero duration and no sampled rows. */
static nt_skeletal_clip_t make_clip1_static(double duration) {
    return (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .duration = duration,
        .base = k_rest,
        .blocks = NULL,
        .t_joint = NULL,
        .q_joint = NULL,
        .s_joint = NULL,
        .sample_count = 1U,
        .joint_count = 2U,
        .n_t = 0U,
        .n_q = 0U,
        .n_s = 0U,
    };
}

static nt_skeletal_clip_t make_clip2(void) {
    return (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = TEST_RIG_ID},
        .duration = 0.6,
        .base = k_rest,
        .blocks = k_clip2_blocks,
        .t_joint = k_clip2_t_joint,
        .q_joint = NULL,
        .s_joint = NULL,
        .sample_count = 3U,
        .joint_count = 2U,
        .n_t = 1U,
        .n_q = 0U,
        .n_s = 0U,
    };
}

static void cpu_palette_at(const nt_skeletal_skeleton_t *skel, const nt_skin_binding_t *bind, const nt_skeletal_clip_t *clip, double time, nt_skeletal_mat34_t out[2]) {
    nt_skeletal_trs_t local[2];
    nt_skeletal_mat34_t model[2];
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
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
}

static void next_frame(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame();
}

// #region init and layout
static void test_init_is_cpu_only_and_computes_layout(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c1 = make_clip1_static(0.5);
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips[3] = {&c0, &c1, &c2};

    /* P = 2 -> 6 texels/frame. Width 14 -> fpr = 2, 2 spare tail texels. Total frames = 4 + 1 + 3 = 8 -> height = 4. */
    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 3U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 14U,
                                 });

    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_EQUAL_UINT16(14U, bank.width);
    TEST_ASSERT_EQUAL_UINT16(4U, bank.height);
    TEST_ASSERT_EQUAL_UINT16(2U, bank.frames_per_row);
    TEST_ASSERT_EQUAL_UINT32(8U, bank.frame_count);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.clips[0].first_frame);
    TEST_ASSERT_EQUAL_UINT32(4U, bank.clips[1].first_frame);
    TEST_ASSERT_EQUAL_UINT32(5U, bank.clips[2].first_frame);

    nt_skeletal_bank_shutdown(&bank);
}

static void test_init_width_zero_respects_max_texture_size_and_lost_caps(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    /* Fake reports max_texture_size = 4096 -> default width 2048. */
    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 1U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 0U,
                                 });
    TEST_ASSERT_EQUAL_UINT16(2048U, bank.width);
    nt_skeletal_bank_shutdown(&bank);

    /* Smaller max_texture_size clamps width = 0. */
    const uint32_t saved_max = g_nt_gfx.gpu_caps.max_texture_size;
    g_nt_gfx.gpu_caps.max_texture_size = 1024U;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 1U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 0U,
                                 });
    TEST_ASSERT_EQUAL_UINT16(1024U, bank.width);
    nt_skeletal_bank_shutdown(&bank);

    /* Unknown caps (0, e.g. lost context probe or stub) falls back to 2048. */
    g_nt_gfx.gpu_caps.max_texture_size = 0U;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 1U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 0U,
                                 });
    TEST_ASSERT_EQUAL_UINT16(2048U, bank.width);
    nt_skeletal_bank_shutdown(&bank);
    g_nt_gfx.gpu_caps.max_texture_size = saved_max;
}

static void test_init_copies_views_so_stack_desc_and_clip_array_can_die(void) {
    nt_skeletal_skeleton_t skel = make_skeleton();
    nt_skin_binding_t bind = make_binding_a();
    nt_skeletal_clip_t c0 = make_clip0();
    nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips[2] = {&c0, &c2};
    nt_skeletal_bank_desc_t desc = {
        .skeleton = &skel,
        .binding = &bind,
        .clips = clips,
        .clip_count = 2U,
        .format = NT_TEXTURE_FORMAT_RGBA32F,
        .width = 12U,
    };

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &desc);

    /* Poison every caller-side descriptor and view wrapper; only the backing asset arrays remain live. */
    memset(&desc, 0xDD, sizeof(desc));
    memset((void *)clips, 0xDD, sizeof(clips));
    memset(&skel, 0xDD, sizeof(skel));
    memset(&bind, 0xDD, sizeof(bind));
    memset(&c0, 0xDD, sizeof(c0));
    memset(&c2, 0xDD, sizeof(c2));

    nt_skeletal_bank_bake(&bank);
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_texture_create_count());

    const nt_skeletal_skeleton_t ref_skel = make_skeleton();
    const nt_skin_binding_t ref_bind = make_binding_a();
    const nt_skeletal_clip_t ref_c2 = make_clip2();
    nt_skeletal_mat34_t expected[2];
    cpu_palette_at(&ref_skel, &ref_bind, &ref_c2, 0.3, expected);

    const nt_skeletal_bank_lookup_t s = nt_skeletal_bank_lookup(&bank, 1U, 0.3);
    TEST_ASSERT_TRUE(s.alpha == 0.0F);
    const float *texels = (const float *)nt_gfx_fake_last_texture_data();
    TEST_ASSERT_NOT_NULL(texels);
    const float *frame = texels + ((((size_t)s.y0 * bank.width) + s.x0) * 4U);
    TEST_ASSERT_EQUAL_MEMORY(expected, frame, sizeof(expected));

    nt_skeletal_bank_shutdown(&bank);
}
// #endregion

// #region bake fp32 and fp16
static void test_bake_fp32_matches_cpu_palette_bit_for_bit_and_zeros_row_tail(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c1 = make_clip1_static(0.5);
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips[3] = {&c0, &c1, &c2};

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 3U,
                                     .format = NT_TEXTURE_FORMAT_RGBA32F,
                                     .width = 14U, /* fpr = 2, 2 spare texels per row */
                                     .label = "crowd_fp32",
                                 });
    nt_skeletal_bank_bake(&bank);

    TEST_ASSERT_EQUAL_UINT32(1U, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    const nt_texture_desc_t td = nt_gfx_fake_last_texture_desc();
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA32F, td.format);
    TEST_ASSERT_EQUAL(NT_FILTER_NEAREST, td.min_filter);
    TEST_ASSERT_EQUAL(NT_FILTER_NEAREST, td.mag_filter);
    TEST_ASSERT_EQUAL(NT_WRAP_CLAMP_TO_EDGE, td.wrap_u);
    TEST_ASSERT_EQUAL(NT_WRAP_CLAMP_TO_EDGE, td.wrap_v);
    TEST_ASSERT_FALSE(td.gen_mipmaps);
    TEST_ASSERT_EQUAL_UINT8(1U, td.level_count);
    TEST_ASSERT_EQUAL_UINT16(14U, td.width);
    TEST_ASSERT_EQUAL_UINT16(4U, td.height);
    TEST_ASSERT_EQUAL_STRING("crowd_fp32", td.label);

    const float *texels = (const float *)nt_gfx_fake_last_texture_data();
    TEST_ASSERT_NOT_NULL(texels);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)14U * 4U * 16U, nt_gfx_fake_last_texture_data_size());

    /* Every grid sample of all 3 clips must equal CPU palette bit-for-bit. */
    for (uint32_t ci = 0U; ci < 3U; ++ci) {
        const nt_skeletal_clip_t *clip = clips[ci];
        for (uint32_t i = 0U; i < clip->sample_count; ++i) {
            double t = 0.0;
            if (clip->sample_count > 1U) {
                t = (i == clip->sample_count - 1U) ? clip->duration : (((double)i * clip->duration) / (double)(clip->sample_count - 1U));
            }
            nt_skeletal_mat34_t expected[2];
            cpu_palette_at(&skel, &bind, clip, t, expected);
            const nt_skeletal_bank_lookup_t s = nt_skeletal_bank_lookup(&bank, ci, t);
            TEST_ASSERT_EQUAL_UINT16(s.x0, s.x1);
            TEST_ASSERT_EQUAL_UINT16(s.y0, s.y1);
            TEST_ASSERT_TRUE(s.alpha == 0.0F);
            const float *actual = texels + ((((size_t)s.y0 * bank.width) + s.x0) * 4U);
            TEST_ASSERT_EQUAL_MEMORY(expected, actual, sizeof(expected));
        }
    }

    /* Unused row tails (x = 12, 13 on every row) must be zeroed. */
    const float zeros[8] = {0};
    for (uint16_t y = 0U; y < bank.height; ++y) {
        const float *tail = texels + ((((size_t)y * bank.width) + 12U) * 4U);
        TEST_ASSERT_EQUAL_MEMORY(zeros, tail, sizeof(zeros));
    }

    nt_skeletal_bank_shutdown(&bank);
}

static void assert_fp16_frame_close(const uint16_t *frame, const nt_skeletal_mat34_t expected[2], float tol) {
    for (uint16_t p = 0U; p < 2U; ++p) {
        for (uint32_t r = 0U; r < 3U; ++r) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                const float got = nt_f16_to_f32(frame[((size_t)p * 12U) + ((size_t)r * 4U) + c]);
                const float ref = expected[p].r[r][c];
                const float limit = (c == 3U) ? tol : 0.002F;
                TEST_ASSERT_TRUE(fabsf(got - ref) <= limit);
            }
        }
    }
}

static void test_bake_fp16_matches_cpu_within_tolerance(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t c2 = make_clip2();
    const nt_skeletal_clip_t *clips[2] = {&c0, &c2};
    const float tol = 0.002F;

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){
                                     .skeleton = &skel,
                                     .binding = &bind,
                                     .clips = clips,
                                     .clip_count = 2U,
                                     .format = NT_TEXTURE_FORMAT_RGBA16F,
                                     .width = 12U,
                                     .fp16_tolerance = tol,
                                 });
    nt_skeletal_bank_bake(&bank);

    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA16F, nt_gfx_fake_last_texture_desc().format);
    /* 12 * 4 texels * 8 bytes/texel = 384 bytes (half of FP32). */
    TEST_ASSERT_EQUAL_UINT64((uint64_t)12U * 4U * 8U, nt_gfx_fake_last_texture_data_size());

    const uint16_t *texels = (const uint16_t *)nt_gfx_fake_last_texture_data();
    TEST_ASSERT_NOT_NULL(texels);

    for (uint32_t ci = 0U; ci < 2U; ++ci) {
        const nt_skeletal_clip_t *clip = clips[ci];
        for (uint32_t i = 0U; i < clip->sample_count; ++i) {
            const double t = (i == clip->sample_count - 1U) ? clip->duration : (((double)i * clip->duration) / (double)(clip->sample_count - 1U));
            nt_skeletal_mat34_t expected[2];
            cpu_palette_at(&skel, &bind, clip, t, expected);
            const nt_skeletal_bank_lookup_t s = nt_skeletal_bank_lookup(&bank, ci, t);
            const uint16_t *frame = texels + ((((size_t)s.y0 * bank.width) + s.x0) * 4U);
            assert_fp16_frame_close(frame, expected, tol);
        }
    }

    nt_skeletal_bank_shutdown(&bank);
}

static void test_second_bank_for_another_binding_shares_only_clips(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind_a = make_binding_a();
    const nt_skin_binding_t bind_b = make_binding_b();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank_a;
    nt_skeletal_bank_t bank_b;
    nt_skeletal_bank_init(&bank_a, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_a, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    nt_skeletal_bank_init(&bank_b, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind_b, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});

    nt_skeletal_bank_bake(&bank_a);
    nt_skeletal_mat34_t frame_a[2];
    memcpy(frame_a, nt_gfx_fake_last_texture_data(), sizeof(frame_a));

    nt_skeletal_bank_bake(&bank_b);
    nt_skeletal_mat34_t frame_b[2];
    memcpy(frame_b, nt_gfx_fake_last_texture_data(), sizeof(frame_b));

    TEST_ASSERT_NOT_EQUAL_UINT32(bank_a.texture.id, bank_b.texture.id);
    TEST_ASSERT_TRUE(fabsf(frame_a[0].r[0][3] - frame_b[0].r[0][3]) > 0.1F);

    nt_skeletal_mat34_t expected_b[2];
    cpu_palette_at(&skel, &bind_b, &c0, 0.0, expected_b);
    TEST_ASSERT_EQUAL_MEMORY(expected_b, frame_b, sizeof(expected_b));

    nt_skeletal_bank_shutdown(&bank_a);
    nt_skeletal_bank_shutdown(&bank_b);
}
// #endregion

// #region lookup
static void test_lookup_row_crossing_and_single_sample_and_grid_snap(void) {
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
    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 3U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});

    /* Midpoint between frame 1 (end of row 0) and frame 2 (start of row 1): t = 0.5 s = 1.5 * (1/3). */
    const nt_skeletal_bank_lookup_t cross = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT16(6U, cross.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, cross.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, cross.x1);
    TEST_ASSERT_EQUAL_UINT16(1U, cross.y1);
    TEST_ASSERT_TRUE(fabsf(cross.alpha - 0.5F) < 1e-6F);

    /* Non-binary grid time 1/3 s snaps to exact frame 1 with alpha == 0. */
    const nt_skeletal_bank_lookup_t grid1 = nt_skeletal_bank_lookup(&bank, 0U, 1.0 / 3.0);
    TEST_ASSERT_EQUAL_UINT16(6U, grid1.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, grid1.y0);
    TEST_ASSERT_EQUAL_UINT16(6U, grid1.x1);
    TEST_ASSERT_EQUAL_UINT16(0U, grid1.y1);
    TEST_ASSERT_TRUE(grid1.alpha == 0.0F);

    /* End time t == duration lands on frame 3 with alpha == 0. */
    const nt_skeletal_bank_lookup_t end = nt_skeletal_bank_lookup(&bank, 0U, 1.0);
    TEST_ASSERT_EQUAL_UINT16(6U, end.x0);
    TEST_ASSERT_EQUAL_UINT16(1U, end.y0);
    TEST_ASSERT_EQUAL_UINT16(6U, end.x1);
    TEST_ASSERT_EQUAL_UINT16(1U, end.y1);
    TEST_ASSERT_TRUE(end.alpha == 0.0F);

    /* sample_count == 1 (duration 0 and duration > 0): single origin, alpha == 0. */
    const nt_skeletal_bank_lookup_t st0 = nt_skeletal_bank_lookup(&bank, 1U, 0.0);
    TEST_ASSERT_EQUAL_UINT16(0U, st0.x0);
    TEST_ASSERT_EQUAL_UINT16(2U, st0.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, st0.x1);
    TEST_ASSERT_EQUAL_UINT16(2U, st0.y1);
    TEST_ASSERT_TRUE(st0.alpha == 0.0F);

    const nt_skeletal_bank_lookup_t st2 = nt_skeletal_bank_lookup(&bank, 2U, 1.37);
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

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 6U});

    /* Reverse looping track wrapping across 0 -> near duration. */
    nt_skeletal_track_t tr = {.time = 0.05, .duration = c0.duration, .speed = -1.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING};
    nt_skeletal_tracks_advance(&tr, 1U, 0.15); /* wraps to 0.9 s -> between frame 2 and 3 */
    const nt_skeletal_bank_lookup_t s = nt_skeletal_bank_lookup(&bank, 0U, tr.time);
    TEST_ASSERT_EQUAL_UINT16(0U, s.x0);
    TEST_ASSERT_EQUAL_UINT16(2U, s.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, s.x1);
    TEST_ASSERT_EQUAL_UINT16(3U, s.y1);
    TEST_ASSERT_TRUE(fabsf(s.alpha - 0.7F) < 1e-4F);

    /* Non-looping clamp holds end frame at alpha == 0. */
    tr.flags = NT_SKELETAL_TRACK_OCCUPIED;
    tr.speed = 1.0F;
    nt_skeletal_tracks_advance(&tr, 1U, 5.0);
    const nt_skeletal_bank_lookup_t clamped = nt_skeletal_bank_lookup(&bank, 0U, tr.time);
    TEST_ASSERT_EQUAL_UINT16(0U, clamped.x0);
    TEST_ASSERT_EQUAL_UINT16(3U, clamped.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, clamped.x1);
    TEST_ASSERT_EQUAL_UINT16(3U, clamped.y1);
    TEST_ASSERT_TRUE(clamped.alpha == 0.0F);

    nt_skeletal_bank_shutdown(&bank);
}
// #endregion

// #region context loss and lifecycle
static void test_context_loss_and_rebake_destroys_husk_and_reproduces_texels(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    nt_skeletal_bank_bake(&bank);
    const nt_texture_t first_tex = bank.texture;
    const size_t bytes = nt_gfx_fake_last_texture_data_size();
    uint8_t first_copy[12U * 2U * 16U];
    TEST_ASSERT_EQUAL_UINT64(sizeof(first_copy), bytes);
    memcpy(first_copy, nt_gfx_fake_last_texture_data(), bytes);

    /* Lose context -> texture becomes a husk; restore -> rebake destroys husk and uploads identical texels. */
    nt_gfx_fake_set_context_lost(true);
    next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(bank.texture));

    nt_gfx_fake_set_context_lost(false);
    next_frame();
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);

    nt_skeletal_bank_bake(&bank);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));
    TEST_ASSERT_NOT_EQUAL_UINT32(first_tex.id, bank.texture.id);
    TEST_ASSERT_EQUAL_UINT32(2U, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_EQUAL_UINT64(bytes, nt_gfx_fake_last_texture_data_size());
    TEST_ASSERT_EQUAL_MEMORY(first_copy, nt_gfx_fake_last_texture_data(), bytes);

    nt_skeletal_bank_shutdown(&bank);
}

static void test_loss_during_bake_leaves_invalid_texture_and_retries_cleanly(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});

    /* Case 1: loss hits inside nt_gfx_make_texture (on default sampler create). */
    nt_gfx_fake_lose_context_on_sampler_create();
    nt_skeletal_bank_bake(&bank);
    TEST_ASSERT_TRUE(g_nt_gfx.context_lost);
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);
    TEST_ASSERT_FALSE(nt_gfx_texture_ready(bank.texture));

    /* Case 2: bake called while context_lost is already latched skips upload and stays INVALID. */
    const uint32_t creates_before = nt_gfx_fake_texture_create_count();
    nt_skeletal_bank_bake(&bank);
    TEST_ASSERT_EQUAL_UINT32(creates_before, nt_gfx_fake_texture_create_count());
    TEST_ASSERT_EQUAL_UINT32(0U, bank.texture.id);

    /* Restore and retry: succeeds. */
    nt_gfx_fake_set_context_lost(false);
    next_frame();
    nt_skeletal_bank_bake(&bank);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(bank.texture));

    nt_skeletal_bank_shutdown(&bank);
}

static void test_shutdown_on_zero_and_unbaked_bank_is_safe(void) {
    nt_skeletal_bank_t zero = {0};
    nt_skeletal_bank_shutdown(&zero);
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_texture_destroy_count());

    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    nt_skeletal_bank_t unbaked;
    nt_skeletal_bank_init(&unbaked, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
    nt_skeletal_bank_shutdown(&unbaked);
    TEST_ASSERT_EQUAL_UINT32(0U, nt_gfx_fake_texture_destroy_count());
}
// #endregion

// #region asserts
#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_init_asserts_on_width_below_3p(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    nt_skeletal_bank_t bank = {0};

    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 5U}));
}

static void test_init_asserts_on_height_exceeding_max_texture_size(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0(); /* 4 frames; at width 6 -> height 4 */
    const nt_skeletal_clip_t *clips[1] = {&c0};
    nt_skeletal_bank_t bank = {0};

    const uint32_t saved_max = g_nt_gfx.gpu_caps.max_texture_size;
    g_nt_gfx.gpu_caps.max_texture_size = 3U; /* width 6 > 3 and height 4 > 3 */
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 6U}));
    g_nt_gfx.gpu_caps.max_texture_size = saved_max;
}

static void test_init_asserts_on_mismatched_rig_compat_id(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    nt_skeletal_clip_t bad_clip = make_clip0();
    bad_clip.rig_compat_id.value ^= 1ULL;
    const nt_skeletal_clip_t *clips[1] = {&bad_clip};
    nt_skeletal_bank_t bank = {0};

    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U}));
}

static void test_init_asserts_on_rgba16f_zero_tolerance_and_bad_format(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};
    nt_skeletal_bank_t bank = {0};

    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_init(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.0F}));
    NT_TEST_EXPECT_ASSERT(
        nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA8, .width = 12U}));
}

static void test_bake_fp16_asserts_on_representability_overflow(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    nt_skeletal_trs_t huge_base[2] = {k_rest[0], k_rest[1]};
    huge_base[0].t[0] = 70000.0F; /* > 65504 */
    nt_skeletal_clip_t huge_clip = make_clip1_static(0.0);
    huge_clip.base = huge_base;
    const nt_skeletal_clip_t *clips[1] = {&huge_clip};

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank,
                          &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 1.0F});
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(&bank));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "65504"));
    nt_skeletal_bank_shutdown(&bank);
}

static void test_bake_fp16_asserts_on_translation_tolerance_violation(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    /* Magnitude ~100 (like centimetre-scale assets): FP16 ULP is 0.0625, so 100.03125 quantizes by ~0.03125 > 0.001. */
    nt_skeletal_trs_t cm_base[2] = {k_rest[0], k_rest[1]};
    cm_base[0].t[0] = 100.23F;
    nt_skeletal_clip_t cm_clip = make_clip1_static(0.0);
    cm_clip.base = cm_base;
    const nt_skeletal_clip_t *clips[1] = {&cm_clip};

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(
        &bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA16F, .width = 12U, .fp16_tolerance = 0.001F});
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(&bank));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "fp16_tolerance"));
    nt_skeletal_bank_shutdown(&bank);
}

static void test_bake_after_lost_init_asserts_when_restored_caps_reject_width(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_gfx_fake_set_context_lost(true);
    next_frame();
    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 8192U});

    nt_gfx_fake_set_context_lost(false);
    next_frame(); /* restored fake reports max_texture_size = 4096 */
    nt_test_assert_install();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(&bank));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "max_texture_size"));
    nt_skeletal_bank_shutdown(&bank);
}

static void test_lookup_asserts_on_out_of_range_clip_and_time(void) {
    const nt_skeletal_skeleton_t skel = make_skeleton();
    const nt_skin_binding_t bind = make_binding_a();
    const nt_skeletal_clip_t c0 = make_clip0();
    const nt_skeletal_clip_t *clips[1] = {&c0};

    nt_skeletal_bank_t bank;
    nt_skeletal_bank_init(&bank, &(nt_skeletal_bank_desc_t){.skeleton = &skel, .binding = &bind, .clips = clips, .clip_count = 1U, .format = NT_TEXTURE_FORMAT_RGBA32F, .width = 12U});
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
    RUN_TEST(test_init_is_cpu_only_and_computes_layout);
    RUN_TEST(test_init_width_zero_respects_max_texture_size_and_lost_caps);
    RUN_TEST(test_init_copies_views_so_stack_desc_and_clip_array_can_die);
    RUN_TEST(test_bake_fp32_matches_cpu_palette_bit_for_bit_and_zeros_row_tail);
    RUN_TEST(test_bake_fp16_matches_cpu_within_tolerance);
    RUN_TEST(test_second_bank_for_another_binding_shares_only_clips);
    RUN_TEST(test_lookup_row_crossing_and_single_sample_and_grid_snap);
    RUN_TEST(test_lookup_integrates_with_tracks_advance_loop_and_reverse);
    RUN_TEST(test_context_loss_and_rebake_destroys_husk_and_reproduces_texels);
    RUN_TEST(test_loss_during_bake_leaves_invalid_texture_and_retries_cleanly);
    RUN_TEST(test_shutdown_on_zero_and_unbaked_bank_is_safe);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_init_asserts_on_width_below_3p);
    RUN_TEST(test_init_asserts_on_height_exceeding_max_texture_size);
    RUN_TEST(test_init_asserts_on_mismatched_rig_compat_id);
    RUN_TEST(test_init_asserts_on_rgba16f_zero_tolerance_and_bad_format);
    RUN_TEST(test_bake_fp16_asserts_on_representability_overflow);
    RUN_TEST(test_bake_fp16_asserts_on_translation_tolerance_violation);
    RUN_TEST(test_bake_after_lost_init_asserts_when_restored_caps_reject_width);
    RUN_TEST(test_lookup_asserts_on_out_of_range_clip_and_time);
#endif
    return UNITY_END();
}
