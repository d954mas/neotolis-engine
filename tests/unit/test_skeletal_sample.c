/* System and engine headers before Unity: <stdnoreturn.h> and the Windows SDK
 * clash over __declspec(noreturn) in the other order. */
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "skeletal/nt_skeletal.h"

#include "unity.h"

#include "test_helpers/nt_assert_trap.h"

/* Unity is built with UNITY_EXCLUDE_FLOAT, so float comparisons go through
 * fabsf like everywhere else in the suite. */
#define ASSERT_FLOAT_NEAR(expected, actual, tol) TEST_ASSERT_TRUE_MESSAGE(fabsf((expected) - (actual)) <= (tol), "float not within tolerance")
#define ASSERT_DOUBLE_NEAR(expected, actual, tol) TEST_ASSERT_TRUE_MESSAGE(fabs((expected) - (actual)) <= (tol), "double not within tolerance")

#define ASSERT_BITS_EQUAL(expected, actual, count) TEST_ASSERT_EQUAL_MEMORY(expected, actual, (count) * sizeof(float))

/*
 * One asymmetric clip gives each joint a different mix of sampled rows and
 * base-pose channels, so a swapped joint index or component offset shows up:
 *
 *   joint 0: t sampled (t row 0), q sampled (q row 0), s from base
 *   joint 1: t from base,         q from base,         s sampled (s row 0)
 *   joint 2: t from base,         q sampled (q row 1), s from base
 *   joint 3: nothing sampled at all
 *
 * Two rotation rows keep the row indexing honest: a sampler that ignored the
 * row index would still pass with one row of each kind. The grid is binary
 * exact (duration 1, 5 samples, step 0.25) so grid times land on the stored
 * samples bit for bit.
 */
enum { CLIP_JOINTS = 4, CLIP_SAMPLES = 5, CLIP_STRIDE = 14 };
enum { BLOCK_Q0_OFFSET = 3, BLOCK_Q1_OFFSET = 7, BLOCK_S_OFFSET = 11 };

static float g_blocks[CLIP_SAMPLES * CLIP_STRIDE];
static uint16_t g_t_joint[1] = {0};
static uint16_t g_q_joint[2] = {0, 2};
static uint16_t g_s_joint[1] = {1};
static nt_skeletal_trs_t g_base[CLIP_JOINTS];
static nt_skeletal_clip_t g_clip;

static void quat_axis_angle(float *q, float ax, float ay, float az, float degrees) {
    const float len = sqrtf((ax * ax) + (ay * ay) + (az * az));
    const float half = (degrees * 3.14159265358979F / 180.0F) * 0.5F;
    const float s = sinf(half) / len;
    q[0] = ax * s;
    q[1] = ay * s;
    q[2] = az * s;
    q[3] = cosf(half);
}

/* Every base rotation is a distinct non-identity unit quaternion, so "a
 * channel without a row keeps the base" cannot pass on an identity the clip
 * would have produced anyway. */
static void build_base(nt_skeletal_trs_t *d, uint16_t count) {
    for (uint16_t j = 0; j < count; ++j) {
        d[j].t[0] = 100.0F + (float)j;
        d[j].t[1] = 200.0F + (float)j;
        d[j].t[2] = 300.0F + (float)j;
        quat_axis_angle(d[j].q, 1.0F, 0.0F, 0.0F, 15.0F + (10.0F * (float)j));
        d[j].s[0] = 1.0F + (float)j;
        d[j].s[1] = 2.0F + (float)j;
        d[j].s[2] = 3.0F + (float)j;
    }
}

static void build_clip(void) {
    for (uint32_t k = 0; k < CLIP_SAMPLES; ++k) {
        float *blk = g_blocks + ((size_t)k * CLIP_STRIDE);
        blk[0] = (float)k;
        blk[1] = ((float)k * 2.0F) + 0.5F;
        blk[2] = (float)k * -0.25F;
        quat_axis_angle(blk + BLOCK_Q0_OFFSET, 0.0F, 1.0F, 0.0F, (float)k * 20.0F);
        /* Row 1 turns about z in 22.5 deg steps: the nlerp midpoint of two such
         * rotations is the rotation at their mean angle, a value the test can
         * write down without reproducing the kernel. */
        quat_axis_angle(blk + BLOCK_Q1_OFFSET, 0.0F, 0.0F, 1.0F, (float)k * 22.5F);
        blk[BLOCK_S_OFFSET + 0] = 1.0F + ((float)k * 0.5F);
        blk[BLOCK_S_OFFSET + 1] = 2.0F - ((float)k * 0.25F);
        blk[BLOCK_S_OFFSET + 2] = 0.5F + ((float)k * 0.125F);
    }

    build_base(g_base, CLIP_JOINTS);

    const nt_skeletal_clip_t clip = {
        .rig_compat_id = {.value = 0x0123456789ABCDEFULL},
        .duration = 1.0,
        .base = g_base,
        .blocks = g_blocks,
        .t_joint = g_t_joint,
        .q_joint = g_q_joint,
        .s_joint = g_s_joint,
        .sample_count = CLIP_SAMPLES,
        .joint_count = CLIP_JOINTS,
        .n_t = 1,
        .n_q = 2,
        .n_s = 1,
    };
    g_clip = clip;
}

void setUp(void) { build_clip(); }

void tearDown(void) {}

static const float *block_of(uint32_t k) { return g_blocks + ((size_t)k * CLIP_STRIDE); }

/* ---- Base pose and rows ---- */

void test_channels_without_a_row_keep_the_base(void) {
    nt_skeletal_trs_t out[CLIP_JOINTS];
    nt_skeletal_sample(&g_clip, 0.4, out);

    TEST_ASSERT_EQUAL_MEMORY(&g_base[3], &out[3], sizeof(out[3]));
    ASSERT_BITS_EQUAL(g_base[0].s, out[0].s, 3);
    ASSERT_BITS_EQUAL(g_base[1].t, out[1].t, 3);
    ASSERT_BITS_EQUAL(g_base[1].q, out[1].q, 4);
    ASSERT_BITS_EQUAL(g_base[2].t, out[2].t, 3);
    ASSERT_BITS_EQUAL(g_base[2].s, out[2].s, 3);
}

void test_sampled_translation_and_scale_lerp_inside_an_interval(void) {
    nt_skeletal_trs_t out[CLIP_JOINTS];
    /* Halfway between sample 0 and sample 1 of the 0.25 s grid. */
    nt_skeletal_sample(&g_clip, 0.125, out);

    const float *a = block_of(0);
    const float *b = block_of(1);
    for (int c = 0; c < 3; ++c) {
        ASSERT_FLOAT_NEAR((a[c] + b[c]) * 0.5F, out[0].t[c], 1e-6F);
        ASSERT_FLOAT_NEAR((a[BLOCK_S_OFFSET + c] + b[BLOCK_S_OFFSET + c]) * 0.5F, out[1].s[c], 1e-6F);
    }
}

/* The second rotation row must come from its own block slot and land on its own
 * joint: 22.5 deg and 45 deg about z meet at 33.75 deg about z. */
void test_the_second_sampled_rotation_row_interpolates_on_its_own_joint(void) {
    nt_skeletal_trs_t out[CLIP_JOINTS];
    nt_skeletal_sample(&g_clip, 0.375, out);

    ASSERT_FLOAT_NEAR(0.0F, out[2].q[0], 1e-6F);
    ASSERT_FLOAT_NEAR(0.0F, out[2].q[1], 1e-6F);
    ASSERT_FLOAT_NEAR(0.29028483F, out[2].q[2], 1e-6F);
    ASSERT_FLOAT_NEAR(0.95694034F, out[2].q[3], 1e-6F);
}

void test_grid_times_reproduce_the_stored_samples_exactly(void) {
    nt_skeletal_trs_t out[CLIP_JOINTS];
    for (uint32_t k = 0; k < CLIP_SAMPLES; ++k) {
        const double time = (double)k * 0.25;
        nt_skeletal_sample(&g_clip, time, out);
        ASSERT_BITS_EQUAL(block_of(k), out[0].t, 3);
        ASSERT_BITS_EQUAL(block_of(k) + BLOCK_Q0_OFFSET, out[0].q, 4);
        ASSERT_BITS_EQUAL(block_of(k) + BLOCK_Q1_OFFSET, out[2].q, 4);
        ASSERT_BITS_EQUAL(block_of(k) + BLOCK_S_OFFSET, out[1].s, 3);
    }
}

void test_the_end_of_the_clip_is_the_last_sample(void) {
    nt_skeletal_trs_t out[CLIP_JOINTS];
    nt_skeletal_sample(&g_clip, g_clip.duration, out);
    ASSERT_BITS_EQUAL(block_of(CLIP_SAMPLES - 1), out[0].t, 3);
    ASSERT_BITS_EQUAL(block_of(CLIP_SAMPLES - 1) + BLOCK_Q0_OFFSET, out[0].q, 4);
    ASSERT_BITS_EQUAL(block_of(CLIP_SAMPLES - 1) + BLOCK_Q1_OFFSET, out[2].q, 4);
}

/* ---- A grid whose step is not a binary fraction ---- */

enum { GRID31_SAMPLES = 31 };
static float g_grid31[GRID31_SAMPLES * 3];
static uint16_t g_grid31_joint[1] = {0};
static nt_skeletal_trs_t g_one_base[1];

static void build_grid31(nt_skeletal_clip_t *clip, double duration) {
    for (uint32_t k = 0; k < GRID31_SAMPLES; ++k) {
        g_grid31[(k * 3U) + 0U] = (float)k * 0.1F;
        g_grid31[(k * 3U) + 1U] = 5.0F - ((float)k * 0.2F);
        g_grid31[(k * 3U) + 2U] = (float)k * (float)k * 0.01F;
    }
    build_base(g_one_base, 1);
    const nt_skeletal_clip_t c = {
        .duration = duration,
        .base = g_one_base,
        .blocks = g_grid31,
        .t_joint = g_grid31_joint,
        .sample_count = GRID31_SAMPLES,
        .joint_count = 1,
        .n_t = 1,
    };
    *clip = c;
}

/* k/30 * 30 lands a ulp off k for many k, and so does (k/30 * 0.7) * (30/0.7)
 * over a 0.7 s clip; both grids must still copy their stored block bit for bit. */
void test_a_non_binary_grid_reproduces_its_samples_exactly(void) {
    const double durations[2] = {1.0, (double)0.7F};
    for (uint32_t d = 0; d < 2; ++d) {
        nt_skeletal_clip_t clip;
        build_grid31(&clip, durations[d]);

        nt_skeletal_trs_t out;
        for (uint32_t k = 0; k < GRID31_SAMPLES; ++k) {
            nt_skeletal_sample(&clip, ((double)k / (double)(GRID31_SAMPLES - 1)) * durations[d], &out);
            ASSERT_BITS_EQUAL(g_grid31 + ((size_t)k * 3U), out.t, 3);
        }
    }
}

/* 30 intervals over a duration that is neither a binary fraction nor a whole
 * number: duration * inv_step lands a ulp off the last sample, and only the
 * clamp keeps the end of the clip an exact copy of the stored block. */
void test_the_end_of_a_non_binary_clip_is_still_the_last_block(void) {
    nt_skeletal_clip_t clip;
    build_grid31(&clip, (double)0.7F);

    nt_skeletal_trs_t out;
    nt_skeletal_sample(&clip, clip.duration, &out);
    ASSERT_BITS_EQUAL(g_grid31 + ((size_t)(GRID31_SAMPLES - 1U) * 3U), out.t, 3);
}

/* ---- Rotation interpolation ---- */

static float g_pair[2 * 4];
static uint16_t g_pair_joint[1] = {0};

static void build_quat_pair(nt_skeletal_clip_t *clip, const float *a, const float *b) {
    memcpy(g_pair, a, 4 * sizeof(float));
    memcpy(g_pair + 4, b, 4 * sizeof(float));
    build_base(g_one_base, 1);
    const nt_skeletal_clip_t c = {
        .duration = 1.0,
        .base = g_one_base,
        .blocks = g_pair,
        .q_joint = g_pair_joint,
        .sample_count = 2,
        .joint_count = 1,
        .n_q = 1,
    };
    *clip = c;
}

void test_a_negated_endpoint_gives_the_same_rotation(void) {
    float a[4];
    float b[4];
    quat_axis_angle(a, 0.3F, 1.0F, -0.4F, 25.0F);
    quat_axis_angle(b, 0.3F, 1.0F, -0.4F, 100.0F);
    float negated[4];
    for (int c = 0; c < 4; ++c) {
        negated[c] = -b[c];
    }

    nt_skeletal_clip_t clip;
    nt_skeletal_trs_t plain;
    build_quat_pair(&clip, a, b);
    nt_skeletal_sample(&clip, 0.37, &plain);

    nt_skeletal_trs_t flipped;
    build_quat_pair(&clip, a, negated);
    nt_skeletal_sample(&clip, 0.37, &flipped);

    ASSERT_BITS_EQUAL(plain.q, flipped.q, 4);
}

void test_a_wide_pair_takes_the_short_way(void) {
    float a[4];
    float b[4];
    quat_axis_angle(a, 0.0F, 0.0F, 1.0F, 170.0F);
    quat_axis_angle(b, 0.0F, 0.0F, 1.0F, -170.0F);

    nt_skeletal_clip_t clip;
    build_quat_pair(&clip, a, b);
    nt_skeletal_trs_t out;
    nt_skeletal_sample(&clip, 0.5, &out);

    /* Halfway from +170 deg to -170 deg the short way is 180 deg about Z, not
     * the identity the long way would produce. */
    ASSERT_FLOAT_NEAR(0.0F, out.q[0], 1e-5F);
    ASSERT_FLOAT_NEAR(0.0F, out.q[1], 1e-5F);
    ASSERT_FLOAT_NEAR(1.0F, fabsf(out.q[2]), 1e-5F);
    ASSERT_FLOAT_NEAR(0.0F, out.q[3], 1e-5F);
}

/* ---- One-sample clips ---- */

void test_a_single_sample_clip_of_duration_zero_applies_its_base(void) {
    build_base(g_one_base, 1);
    const nt_skeletal_clip_t clip = {
        .duration = 0.0,
        .base = g_one_base,
        .sample_count = 1,
        .joint_count = 1,
    };

    nt_skeletal_trs_t out;
    nt_skeletal_sample(&clip, 0.0, &out);
    TEST_ASSERT_EQUAL_MEMORY(g_one_base, &out, sizeof(out));
}

/* A clip whose every channel folded into the base keeps its length: the game
 * may still hold a track on it, and every time inside it is the base. */
void test_a_single_sample_clip_with_a_duration_applies_its_base_at_any_time(void) {
    build_base(g_one_base, 1);
    const nt_skeletal_clip_t clip = {
        .duration = 2.0,
        .base = g_one_base,
        .sample_count = 1,
        .joint_count = 1,
    };

    nt_skeletal_trs_t out;
    nt_skeletal_sample(&clip, 2.0, &out);
    TEST_ASSERT_EQUAL_MEMORY(g_one_base, &out, sizeof(out));
    nt_skeletal_sample(&clip, 0.25, &out);
    TEST_ASSERT_EQUAL_MEMORY(g_one_base, &out, sizeof(out));
}

/* ---- Playback clock ---- */

void test_a_looping_clock_wraps_forward(void) {
    ASSERT_DOUBLE_NEAR(0.5, nt_skeletal_advance_span(1.5, 2.0, 1.0, true).cur, 1e-12);
    /* 2.5 durations in one step: the floor/modulo takes them all at once. */
    ASSERT_DOUBLE_NEAR(1.0, nt_skeletal_advance_span(0.0, 2.0, 5.0, true).cur, 1e-12);
}

void test_a_looping_clock_wraps_backwards_and_lands_on_zero_at_a_full_cycle(void) {
    ASSERT_DOUBLE_NEAR(1.5, nt_skeletal_advance_span(0.5, 2.0, -1.0, true).cur, 1e-12);
    ASSERT_DOUBLE_NEAR(0.0, nt_skeletal_advance_span(0.0, 2.0, 2.0, true).cur, 1e-12);
}

void test_a_non_looping_clock_clamps_at_both_ends(void) {
    ASSERT_DOUBLE_NEAR(2.0, nt_skeletal_advance_span(1.9, 2.0, 1.0, false).cur, 1e-12);
    ASSERT_DOUBLE_NEAR(0.0, nt_skeletal_advance_span(0.4, 2.0, -3.0, false).cur, 1e-12);
}

void test_delta_zero_holds_and_duration_zero_stays_at_zero(void) {
    ASSERT_DOUBLE_NEAR(1.234, nt_skeletal_advance_span(1.234, 2.0, 0.0, true).cur, 1e-12);
    ASSERT_DOUBLE_NEAR(0.0, nt_skeletal_advance_span(5.0, 0.0, 10.0, false).cur, 1e-12);
}

/* Reversing the delta must undo the same number of steps exactly, which is the
 * property a scrubbing or ping-pong game relies on. The numbers are binary
 * exact, so the wrap arithmetic has to return the original time bit for bit. */
void test_reversing_the_delta_returns_time_to_its_start(void) {
    const uint32_t k_steps = 7;
    double loop_t = 0.5;
    /* Non-looping: the seven forward steps of 0.125 s stay inside [0, 2], so no
     * clamp swallows part of the excursion. */
    double clamp_t = 0.5;

    for (uint32_t i = 0; i < k_steps; ++i) {
        loop_t = nt_skeletal_advance_span(loop_t, 2.0, 0.25, true).cur;
        clamp_t = nt_skeletal_advance_span(clamp_t, 2.0, 0.125, false).cur;
    }
    ASSERT_DOUBLE_NEAR(0.25, loop_t, 1e-12); /* 0.5 + 1.75 wraps once */
    ASSERT_DOUBLE_NEAR(1.375, clamp_t, 1e-12);

    for (uint32_t i = 0; i < k_steps; ++i) {
        loop_t = nt_skeletal_advance_span(loop_t, 2.0, -0.25, true).cur;
        clamp_t = nt_skeletal_advance_span(clamp_t, 2.0, -0.125, false).cur;
    }
    TEST_ASSERT_TRUE_MESSAGE(loop_t == 0.5, "the looping clock returns to its start");
    TEST_ASSERT_TRUE_MESSAGE(clamp_t == 0.5, "the non-looping clock returns to its start");
}

/* Five cycles of reverse in one step: the floor/modulo takes them all at once
 * instead of subtracting duration repeatedly. */
void test_a_looping_clock_wraps_several_cycles_backwards(void) { ASSERT_DOUBLE_NEAR(1.5, nt_skeletal_advance_span(0.5, 2.0, -5.0, true).cur, 1e-12); }

/* Non-binary duration and step: after three reverse frames the quotient and the
 * product round so that the residue comes back as the duration itself, which is
 * the start of the next cycle, not a time past its end. */
void test_a_looping_clock_restarts_when_the_residue_lands_on_the_duration(void) {
    double t = 0.0;
    for (uint32_t i = 0; i < 3U; ++i) {
        t = nt_skeletal_advance_span(t, 0.35, -7.0 / 60.0, true).cur;
        TEST_ASSERT_TRUE_MESSAGE(t >= 0.0 && t < 0.35, "a looping clock stays inside [0, duration)");
    }
    TEST_ASSERT_TRUE_MESSAGE(t == 0.0, "the residue of a full reverse cycle restarts the cycle at 0");
    /* duration == 0 returns 0 even when looping, and a sub-ulp negative wrap snaps to 0 instead of returning duration. */
    TEST_ASSERT_TRUE_MESSAGE(nt_skeletal_advance_span(0.25, 0.0, 0.5, true).cur == 0.0, "looping duration == 0 returns 0");
    const double tiny_neg = nt_skeletal_advance_span(0.0, 1.0, -1e-20, true).cur;
    TEST_ASSERT_TRUE_MESSAGE(tiny_neg >= 0.0 && tiny_neg < 1.0, "sub-ulp negative wrap stays in [0, duration)");
}

/* ---- Contracts ---- */

#if NT_ASSERT_MODE == NT_ASSERT_FULL
/* Which assert fired is part of the claim: a trap test that only sees "some
 * assert" passes just as happily on an unrelated precondition. */
#define ASSERT_TRAPPED_ON(fragment) TEST_ASSERT_TRUE_MESSAGE(strstr(nt_test_assert_last_expr, (fragment)) != NULL, "a different NT_ASSERT fired: " fragment)

void test_sample_traps_outside_the_clip(void) {
    nt_skeletal_trs_t out[CLIP_JOINTS];
    NT_TEST_EXPECT_ASSERT(nt_skeletal_sample(&g_clip, -0.1, out));
    ASSERT_TRAPPED_ON("time >= 0.0 && time <= clip->duration");
    NT_TEST_EXPECT_ASSERT(nt_skeletal_sample(&g_clip, 1.5, out));
    ASSERT_TRAPPED_ON("time >= 0.0 && time <= clip->duration");
}

void test_sample_traps_when_the_output_overlaps_the_base(void) {
    /* The overlap assert fires before the memcpy, so passing the base as the
     * output is defined here. */
    NT_TEST_EXPECT_ASSERT(nt_skeletal_sample(&g_clip, 0.0, g_base));
    ASSERT_TRAPPED_ON("(uintptr_t)(clip->base + clip->joint_count) <= (uintptr_t)out");
}

/* A row without a grid to interpolate on is a builder error the view cannot
 * hide: the activator refuses the payload, a hand-built clip trips here. */
void test_sample_traps_on_a_row_without_a_grid(void) {
    nt_skeletal_clip_t clip = g_clip;
    nt_skeletal_trs_t out[CLIP_JOINTS];
    clip.sample_count = 1;
    NT_TEST_EXPECT_ASSERT(nt_skeletal_sample(&clip, 0.0, out));
    ASSERT_TRAPPED_ON("clip->sample_count >= 2U && clip->duration > 0.0");
}

void test_advance_time_traps_on_negative_duration(void) {
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, -1.0, 0.5, false));
    ASSERT_TRAPPED_ON("duration >= 0.0");
}

/* Non-finite inputs would make the cycle count's conversion to int64 undefined,
 * which traps on wasm instead of wrapping. */
void test_advance_time_traps_on_non_finite_inputs(void) {
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span((double)NAN, 1.0, 0.5, true));
    ASSERT_TRAPPED_ON("nt_skeletal_finite(time)");
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, (double)NAN, 0.5, true));
    ASSERT_TRAPPED_ON("nt_skeletal_finite(duration)");
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, (double)INFINITY, 0.5, true));
    ASSERT_TRAPPED_ON("nt_skeletal_finite(duration)");
}

void test_advance_time_traps_on_non_finite_delta_and_cycle_overflow(void) {
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, 1.0, (double)INFINITY, true));
    ASSERT_TRAPPED_ON("nt_skeletal_finite(delta)");
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, 1.0, (double)NAN, true));
    ASSERT_TRAPPED_ON("nt_skeletal_finite(delta)");
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, 1e-20, 1.0, true));
    ASSERT_TRAPPED_ON("cycles");
}
#endif

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_channels_without_a_row_keep_the_base);
    RUN_TEST(test_sampled_translation_and_scale_lerp_inside_an_interval);
    RUN_TEST(test_the_second_sampled_rotation_row_interpolates_on_its_own_joint);
    RUN_TEST(test_grid_times_reproduce_the_stored_samples_exactly);
    RUN_TEST(test_the_end_of_the_clip_is_the_last_sample);
    RUN_TEST(test_a_non_binary_grid_reproduces_its_samples_exactly);
    RUN_TEST(test_the_end_of_a_non_binary_clip_is_still_the_last_block);
    RUN_TEST(test_a_negated_endpoint_gives_the_same_rotation);
    RUN_TEST(test_a_wide_pair_takes_the_short_way);
    RUN_TEST(test_a_single_sample_clip_of_duration_zero_applies_its_base);
    RUN_TEST(test_a_single_sample_clip_with_a_duration_applies_its_base_at_any_time);
    RUN_TEST(test_a_looping_clock_wraps_forward);
    RUN_TEST(test_a_looping_clock_wraps_backwards_and_lands_on_zero_at_a_full_cycle);
    RUN_TEST(test_a_non_looping_clock_clamps_at_both_ends);
    RUN_TEST(test_delta_zero_holds_and_duration_zero_stays_at_zero);
    RUN_TEST(test_reversing_the_delta_returns_time_to_its_start);
    RUN_TEST(test_a_looping_clock_wraps_several_cycles_backwards);
    RUN_TEST(test_a_looping_clock_restarts_when_the_residue_lands_on_the_duration);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_sample_traps_outside_the_clip);
    RUN_TEST(test_sample_traps_when_the_output_overlaps_the_base);
    RUN_TEST(test_sample_traps_on_a_row_without_a_grid);
    RUN_TEST(test_advance_time_traps_on_negative_duration);
    RUN_TEST(test_advance_time_traps_on_non_finite_inputs);
    RUN_TEST(test_advance_time_traps_on_non_finite_delta_and_cycle_overflow);
#endif
    return UNITY_END();
}
