/* Root-motion and event consumers over prepared time spans:
 *   - nt_skeletal_advance_span: wrap, reverse, multi-wrap, clamp, sub-ulp boundary,
 *     extreme durations, -0.0 canonicalization, and |cycles| < 2^26 bounds
 *   - nt_skeletal_root_motion_sample & delta: straight, curved C^k, reverse inverse,
 *     multi-wrap, FPS-independence, opposite hemispheres, empty/NULL fast paths
 *   - nt_skeletal_events_begin/next: forward (u0, u1], reverse [u1, u0), double-precision
 *     boundaries, e == 0 and e == duration without duplication, turnaround at seam,
 *     simultaneous author order (incl. multi-tie seam), multi-wrap k = +-100, non-looping
 *   - Baked bank: static-pose + moving-root clip (1-frame collapse + lookup) and
 *     FP16 tolerance tightening after root extraction.
 */

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "nt_skeletal_format.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_gpu.h"
#include "test_helpers/nt_assert_trap.h"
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

#define PI_D 3.14159265358979323846

static void assert_eq_i32(int32_t expected, int32_t actual) {
    if (expected != actual) {
        char buf[96];
        (void)snprintf(buf, sizeof(buf), "expected %d, got %d", expected, actual);
        TEST_FAIL_MESSAGE(buf);
    }
}

static double hit_unwrapped_time(const nt_skeletal_event_t *events, const nt_skeletal_time_span_t *span, const nt_skeletal_event_hit_t *hit) {
    return ((double)hit->cycle * span->duration) + (double)events[hit->index].time;
}

static void assert_near_d(double expected, double actual, double tol) {
    if (!(fabs(expected - actual) <= tol)) {
        char buf[128];
        (void)snprintf(buf, sizeof(buf), "expected %.12g, got %.12g (tol %.3g)", expected, actual, tol);
        TEST_FAIL_MESSAGE(buf);
    }
}

static void assert_rigid_near(nt_skeletal_rigid_t expected, nt_skeletal_rigid_t actual, double t_tol, double q_tol) {
    for (int c = 0; c < 3; ++c) {
        assert_near_d((double)expected.t[c], (double)actual.t[c], t_tol);
    }
    const double dot =
        ((double)expected.q[0] * (double)actual.q[0]) + ((double)expected.q[1] * (double)actual.q[1]) + ((double)expected.q[2] * (double)actual.q[2]) + ((double)expected.q[3] * (double)actual.q[3]);
    const double sign = (dot < 0.0) ? -1.0 : 1.0;
    for (int c = 0; c < 4; ++c) {
        assert_near_d((double)expected.q[c], sign * (double)actual.q[c], q_tol);
    }
}

static void assert_rigid_exact_identity(nt_skeletal_rigid_t r) {
    TEST_ASSERT_TRUE(r.t[0] == 0.0F && r.t[1] == 0.0F && r.t[2] == 0.0F);
    TEST_ASSERT_TRUE(r.q[0] == 0.0F && r.q[1] == 0.0F && r.q[2] == 0.0F && r.q[3] == 1.0F);
}

static nt_skeletal_rigid_t ref_rigid_mul(nt_skeletal_rigid_t a, nt_skeletal_rigid_t b) {
    const double qx = (double)a.q[0];
    const double qy = (double)a.q[1];
    const double qz = (double)a.q[2];
    const double qw = (double)a.q[3];
    const double vx = (double)b.t[0];
    const double vy = (double)b.t[1];
    const double vz = (double)b.t[2];
    const double tx = 2.0 * ((qy * vz) - (qz * vy));
    const double ty = 2.0 * ((qz * vx) - (qx * vz));
    const double tz = 2.0 * ((qx * vy) - (qy * vx));

    nt_skeletal_rigid_t out;
    out.t[0] = (float)((double)a.t[0] + vx + (qw * tx) + ((qy * tz) - (qz * ty)));
    out.t[1] = (float)((double)a.t[1] + vy + (qw * ty) + ((qz * tx) - (qx * tz)));
    out.t[2] = (float)((double)a.t[2] + vz + (qw * tz) + ((qx * ty) - (qy * tx)));

    const double rx = (qw * (double)b.q[0]) + (qx * (double)b.q[3]) + (qy * (double)b.q[2]) - (qz * (double)b.q[1]);
    const double ry = (qw * (double)b.q[1]) - (qx * (double)b.q[2]) + (qy * (double)b.q[3]) + (qz * (double)b.q[0]);
    const double rz = (qw * (double)b.q[2]) + (qx * (double)b.q[1]) - (qy * (double)b.q[0]) + (qz * (double)b.q[3]);
    const double rw = (qw * (double)b.q[3]) - (qx * (double)b.q[0]) - (qy * (double)b.q[1]) - (qz * (double)b.q[2]);
    const double inv = 1.0 / sqrt((rx * rx) + (ry * ry) + (rz * rz) + (rw * rw));
    out.q[0] = (float)(rx * inv);
    out.q[1] = (float)(ry * inv);
    out.q[2] = (float)(rz * inv);
    out.q[3] = (float)(rw * inv);
    return out;
}

static nt_skeletal_rigid_t make_yaw_rigid(float x, float y, float z, double yaw_deg) {
    const double half = yaw_deg * (PI_D / 360.0);
    return (nt_skeletal_rigid_t){
        .t = {x, y, z},
        .q = {0.0F, (float)sin(half), 0.0F, (float)cos(half)},
    };
}

void setUp(void) { nt_assert_handler = NULL; }
void tearDown(void) { nt_assert_handler = NULL; }

// #region advance_span
void test_advance_span_forward_reverse_and_clamp(void) {
    /* Forward single and multi-wrap. */
    nt_skeletal_time_span_t s = nt_skeletal_advance_span(0.5, 2.0, 1.0, true);
    assert_near_d(0.5, s.prev, 1e-15);
    assert_near_d(1.5, s.cur, 1e-15);
    assert_eq_i32(0, s.cycles);
    TEST_ASSERT_TRUE(s.looping);

    s = nt_skeletal_advance_span(0.5, 2.0, 10.6, true); /* 11.1 = 5*2.0 + 1.1 */
    assert_near_d(0.5, s.prev, 1e-15);
    assert_near_d(1.1, s.cur, 1e-12);
    assert_eq_i32(5, s.cycles);

    /* Exact cycle boundary increments k and wraps cur to 0. */
    s = nt_skeletal_advance_span(0.5, 1.0, 0.5, true);
    assert_near_d(0.5, s.prev, 1e-15);
    assert_near_d(0.0, s.cur, 1e-15);
    assert_eq_i32(1, s.cycles);

    /* Reverse single and multi-wrap. */
    s = nt_skeletal_advance_span(0.5, 2.0, -1.0, true); /* -0.5 = -1*2.0 + 1.5 */
    assert_near_d(0.5, s.prev, 1e-15);
    assert_near_d(1.5, s.cur, 1e-12);
    assert_eq_i32(-1, s.cycles);

    s = nt_skeletal_advance_span(0.5, 2.0, -10.6, true); /* -10.1 = -6*2.0 + 1.9 */
    assert_near_d(0.5, s.prev, 1e-15);
    assert_near_d(1.9, s.cur, 1e-12);
    assert_eq_i32(-6, s.cycles);

    /* Non-looping clamps at both ends with cycles == 0. */
    s = nt_skeletal_advance_span(1.8, 2.0, 0.5, false);
    assert_near_d(1.8, s.prev, 1e-15);
    assert_near_d(2.0, s.cur, 1e-15);
    assert_eq_i32(0, s.cycles);
    TEST_ASSERT_FALSE(s.looping);

    s = nt_skeletal_advance_span(0.2, 2.0, -1.0, false);
    assert_near_d(0.2, s.prev, 1e-15);
    assert_near_d(0.0, s.cur, 1e-15);
    assert_eq_i32(0, s.cycles);
}

static void assert_pos_zero_d(double actual) {
    uint64_t bits = 0;
    memcpy(&bits, &actual, sizeof(bits));
    TEST_ASSERT_TRUE(bits == 0ULL);
}

void test_advance_span_boundaries_multiwrap_and_neg_zero(void) {
    /* Sub-ulp negative step from 0 rounds cur to duration -> cur=0, k=0 (no phantom -1 cycle). */
    nt_skeletal_time_span_t s = nt_skeletal_advance_span(0.0, 1.0, -1e-17, true);
    assert_pos_zero_d(s.prev);
    assert_pos_zero_d(s.cur);
    assert_eq_i32(0, s.cycles);

    /* Looping with time == duration normalizes prev to 0 before stepping. */
    s = nt_skeletal_advance_span(1.0, 1.0, 0.25, true);
    assert_near_d(0.0, s.prev, 1e-15);
    assert_near_d(0.25, s.cur, 1e-15);
    assert_eq_i32(0, s.cycles);

    /* delta == 0 pauses with zero cycles; duration == 0 returns empty span. */
    s = nt_skeletal_advance_span(0.7, 2.0, 0.0, true);
    assert_near_d(0.7, s.prev, 0.0);
    assert_near_d(0.7, s.cur, 0.0);
    assert_eq_i32(0, s.cycles);
    s = nt_skeletal_advance_span(5.0, 0.0, 10.0, false);
    assert_pos_zero_d(s.prev);
    assert_pos_zero_d(s.cur);
    assert_pos_zero_d(s.duration);
    assert_eq_i32(0, s.cycles);

    /* Large cycle count within exact < 2^26 range preserves exact cycles and remainder. */
    s = nt_skeletal_advance_span(0.0, 3.0, (3.0 * 10000000.0) + 1.0, true);
    assert_eq_i32(10000000, s.cycles);
    assert_near_d(1.0, s.cur, 1e-12);

    s = nt_skeletal_advance_span(0.0, 3.0, -((3.0 * 10000000.0) + 1.0), true);
    assert_eq_i32(-10000001, s.cycles);
    assert_near_d(2.0, s.cur, 1e-12);

    /* Non-binary duration multi-wrap uses Veltkamp split matching exact fmod remainder
     * (naive next - k*duration drifts by ~5.5e-10 here because 5e7 * (double)0.3 rounds). */
    const double nonbin_delta = (0.3 * 50000000.0) + 0.1;
    const double exact_rem = fmod(nonbin_delta, 0.3);
    s = nt_skeletal_advance_span(0.0, 0.3, nonbin_delta, true);
    assert_eq_i32(50000000, s.cycles);
    assert_near_d(exact_rem, s.cur, 1e-15);

    const double nonbin_neg = -nonbin_delta;
    const double exact_neg_rem = fmod(nonbin_neg, 0.3) + 0.3;
    s = nt_skeletal_advance_span(0.0, 0.3, nonbin_neg, true);
    assert_eq_i32(-50000001, s.cycles);
    assert_near_d(exact_neg_rem, s.cur, 1e-15);

    /* Extreme duration > 1e299 scales before Veltkamp split so cur stays finite in [0, duration). */
    s = nt_skeletal_advance_span(0.0, 1e308, -1.5e308, true);
    assert_eq_i32(-2, s.cycles);
    assert_near_d(0.5e308, s.cur, 1e294);

    s = nt_skeletal_advance_span(0.9 * DBL_MAX, DBL_MAX, 0.5 * DBL_MAX, true);
    assert_eq_i32(1, s.cycles);
    assert_near_d(0.4 * DBL_MAX, s.cur, 1e294);

    /* Exact negative lower bound cycles == -(2^26 - 1) succeeds. */
    s = nt_skeletal_advance_span(0.0, 1.0, -67108863.0, true);
    assert_eq_i32(-67108863, s.cycles);
    assert_pos_zero_d(s.cur);

    /* Negative zero inputs canonicalize to +0.0. */
    s = nt_skeletal_advance_span(-0.0, 1.0, 0.0, true);
    assert_pos_zero_d(s.prev);
    assert_pos_zero_d(s.cur);

    s = nt_skeletal_advance_span(-0.0, 1.0, -0.0, false);
    assert_pos_zero_d(s.prev);
    assert_pos_zero_d(s.cur);
}
// #endregion

// #region root motion
/* Curved cycle: moves along an arc while turning +30 deg yaw per 1.0 s cycle. */
static void build_curved_rm(nt_skeletal_rigid_t samples[11]) {
    for (uint32_t i = 0; i <= 10U; ++i) {
        const double u = (double)i / 10.0;
        const double yaw = 30.0 * u;
        const double rad = yaw * (PI_D / 180.0);
        /* Circular arc of radius R=2 around (-2, 0, 0) tangent to +Z at u=0. */
        const float x = (float)(2.0 * (1.0 - cos(rad)));
        const float z = (float)(2.0 * sin(rad));
        samples[i] = make_yaw_rigid(x, 0.0F, z, yaw);
    }
    samples[0] = (nt_skeletal_rigid_t){.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}};
}

void test_root_motion_curved_cycle_multiwrap_reverse_and_fps_invariance(void) {
    nt_skeletal_rigid_t samples[11];
    build_curved_rm(samples);
    const double dur = 1.0;

    /* NULL (with either 0 or nonzero pose sample_count) / stationary / zero-duration fast paths return bit-exact identity. */
    const nt_skeletal_time_span_t s_step = nt_skeletal_advance_span(0.2, dur, 0.3, true);
    assert_rigid_exact_identity(nt_skeletal_root_motion_delta(NULL, 0U, &s_step));
    assert_rigid_exact_identity(nt_skeletal_root_motion_delta(NULL, 11U, &s_step));
    assert_rigid_exact_identity(nt_skeletal_root_motion_sample(NULL, 0U, dur, 0.5));
    assert_rigid_exact_identity(nt_skeletal_root_motion_sample(NULL, 11U, dur, 0.5));
    const nt_skeletal_time_span_t s_zero = nt_skeletal_advance_span(0.37, dur, 0.0, true);
    assert_rigid_exact_identity(nt_skeletal_root_motion_delta(samples, 11U, &s_zero));
    assert_rigid_exact_identity(nt_skeletal_root_motion_delta(samples, 1U, &s_zero));
    const nt_skeletal_time_span_t s_empty_zero_dur = nt_skeletal_advance_span(0.0, 0.0, 0.0, false);
    assert_rigid_exact_identity(nt_skeletal_root_motion_delta(samples, 11U, &s_empty_zero_dur));
    assert_rigid_exact_identity(nt_skeletal_root_motion_delta(samples, 1U, &s_empty_zero_dur));

    /* Same-cycle delta subtracts before rotating: no FP32 cancellation at large offsets. */
    const nt_skeletal_rigid_t far_samples[2] = {
        make_yaw_rigid(1000000.0F, 0.0F, 0.0F, 45.0),
        make_yaw_rigid(1000000.0F, 0.0F, 0.01F, 45.0),
    };
    const nt_skeletal_time_span_t far_sp = nt_skeletal_advance_span(0.0, 1.0, 1.0, false);
    const nt_skeletal_rigid_t far_delta = nt_skeletal_root_motion_delta(far_samples, 2U, &far_sp);
    const double expected_comp = 0.01 * sqrt(0.5);
    assert_near_d(-expected_comp, (double)far_delta.t[0], 1e-5);
    assert_near_d(0.0, (double)far_delta.t[1], 1e-5);
    assert_near_d(expected_comp, (double)far_delta.t[2], 1e-5);

    /* FPS-independence: 60 small steps over 7.45 s == 1 single big step of 7.45 s! */
    nt_skeletal_rigid_t accum_small = {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}};
    double t = 0.25;
    const double total_dt = 7.45;
    const uint32_t steps = 60U;
    for (uint32_t i = 0; i < steps; ++i) {
        const nt_skeletal_time_span_t sp = nt_skeletal_advance_span(t, dur, total_dt / (double)steps, true);
        const nt_skeletal_rigid_t d = nt_skeletal_root_motion_delta(samples, 11U, &sp);
        accum_small = ref_rigid_mul(accum_small, d);
        t = sp.cur;
    }
    const nt_skeletal_time_span_t sp_big = nt_skeletal_advance_span(0.25, dur, total_dt, true);
    assert_eq_i32(7, sp_big.cycles);
    const nt_skeletal_rigid_t d_big = nt_skeletal_root_motion_delta(samples, 11U, &sp_big);
    assert_rigid_near(accum_small, d_big, 5e-4, 5e-4);

    /* Reverse exact inverse: stepping forward 7.45 s then reverse -7.45 s returns to identity. */
    const nt_skeletal_time_span_t sp_rev = nt_skeletal_advance_span(sp_big.cur, dur, -total_dt, true);
    assert_eq_i32(-7, sp_rev.cycles);
    const nt_skeletal_rigid_t d_rev = nt_skeletal_root_motion_delta(samples, 11U, &sp_rev);
    const nt_skeletal_rigid_t roundtrip = ref_rigid_mul(d_big, d_rev);
    assert_rigid_near((nt_skeletal_rigid_t){.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}}, roundtrip, 1e-4, 1e-4);

    /* Single wrap k == +1 and k == -1 (fast paths in rigid_delta_wrapped) cancel cleanly. */
    const nt_skeletal_time_span_t sp_p1 = nt_skeletal_advance_span(0.2, dur, 1.0, true);
    const nt_skeletal_time_span_t sp_m1 = nt_skeletal_advance_span(0.2, dur, -1.0, true);
    assert_eq_i32(1, sp_p1.cycles);
    assert_eq_i32(-1, sp_m1.cycles);
    const nt_skeletal_rigid_t d_p1 = nt_skeletal_root_motion_delta(samples, 11U, &sp_p1);
    const nt_skeletal_rigid_t d_m1 = nt_skeletal_root_motion_delta(samples, 11U, &sp_m1);
    assert_rigid_near((nt_skeletal_rigid_t){.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}}, ref_rigid_mul(d_p1, d_m1), 1e-4, 1e-4);

    /* 12 cycles * 30 deg = 360 deg closes the circle back to origin (within float tolerance)! */
    const nt_skeletal_time_span_t sp_circle = nt_skeletal_advance_span(0.0, dur, 12.0, true);
    assert_eq_i32(12, sp_circle.cycles);
    const nt_skeletal_rigid_t d_circle = nt_skeletal_root_motion_delta(samples, 11U, &sp_circle);
    assert_rigid_near((nt_skeletal_rigid_t){.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}}, d_circle, 1e-3, 1e-4);

    /* Large multi-wrap k = +100 and k = -100 cancel to identity. */
    const nt_skeletal_time_span_t sp_p100 = nt_skeletal_advance_span(0.15, dur, 100.0, true);
    const nt_skeletal_time_span_t sp_m100 = nt_skeletal_advance_span(0.15, dur, -100.0, true);
    const nt_skeletal_rigid_t d_p100 = nt_skeletal_root_motion_delta(samples, 11U, &sp_p100);
    const nt_skeletal_rigid_t d_m100 = nt_skeletal_root_motion_delta(samples, 11U, &sp_m100);
    assert_rigid_near((nt_skeletal_rigid_t){.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}}, ref_rigid_mul(d_p100, d_m100), 5e-3, 1e-3);
}

void test_root_motion_sample_shortest_path_opposite_hemispheres(void) {
    /* Negated endpoint q must produce the exact same midpoint rotation. */
    nt_skeletal_rigid_t a_samples[2] = {
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        make_yaw_rigid(1.0F, 0.0F, 0.0F, 60.0),
    };
    nt_skeletal_rigid_t b_samples[2] = {a_samples[0], a_samples[1]};
    for (int c = 0; c < 4; ++c) {
        b_samples[1].q[c] = -b_samples[1].q[c];
    }
    const nt_skeletal_rigid_t mid_a = nt_skeletal_root_motion_sample(a_samples, 2U, 1.0, 0.5);
    const nt_skeletal_rigid_t mid_b = nt_skeletal_root_motion_sample(b_samples, 2U, 1.0, 0.5);
    assert_rigid_near(mid_a, mid_b, 1e-6, 1e-6);
    assert_rigid_near(make_yaw_rigid(0.5F, 0.0F, 0.0F, 30.0), mid_a, 1e-5, 1e-4);

    /* Exact 180-deg tie (dot == 0) stays finite/unit, and 2^-20 grid snap copies exact sample. */
    const nt_skeletal_rigid_t tie_samples[2] = {
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        {.t = {2.0F, 0.0F, 0.0F}, .q = {0.0F, 1.0F, 0.0F, 0.0F}},
    };
    const nt_skeletal_rigid_t tie_mid = nt_skeletal_root_motion_sample(tie_samples, 2U, 1.0, 0.5);
    const double tie_norm =
        ((double)tie_mid.q[0] * (double)tie_mid.q[0]) + ((double)tie_mid.q[1] * (double)tie_mid.q[1]) + ((double)tie_mid.q[2] * (double)tie_mid.q[2]) + ((double)tie_mid.q[3] * (double)tie_mid.q[3]);
    assert_near_d(1.0, tie_norm, 1e-5);
    assert_rigid_exact_identity(nt_skeletal_root_motion_sample(tie_samples, 2U, 1.0, 1e-8));
}
// #endregion

// #region events
static uint32_t collect_all(const nt_skeletal_event_t *events, uint32_t count, const nt_skeletal_time_span_t *span, nt_skeletal_event_hit_t *out, uint32_t cap) {
    nt_skeletal_event_iter_t it = nt_skeletal_events_begin(events, count, span);
    uint32_t n = 0U;
    nt_skeletal_event_hit_t hit;
    while (nt_skeletal_events_next(&it, &hit)) {
        if (n < cap) {
            out[n] = hit;
        }
        n++;
    }
    return n;
}

void test_events_seam_no_duplication_and_reverse_turnaround(void) {
    /* Event at 0.0 must fire ONCE per cycle forward and reverse, never duplicated at duration. */
    const nt_skeletal_event_t ev0[1] = {{.time = 0.0F, .id = 100U}};
    nt_skeletal_event_hit_t hits[16];

    /* Forward 0.0 -> 0.5 -> 1.0 (=0.0, k=1) -> 1.5: total 1 hit at wrap 1.0. */
    const nt_skeletal_time_span_t f1 = nt_skeletal_advance_span(0.0, 1.0, 0.5, true);
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(ev0, 1U, &f1, hits, 16U));
    const nt_skeletal_time_span_t f2 = nt_skeletal_advance_span(0.5, 1.0, 0.5, true);
    TEST_ASSERT_EQUAL_UINT32(1U, collect_all(ev0, 1U, &f2, hits, 16U));
    TEST_ASSERT_EQUAL_UINT32(100U, hits[0].id);
    assert_eq_i32(1, hits[0].cycle);
    assert_near_d(1.0, hit_unwrapped_time(ev0, &f2, &hits[0]), 1e-15);

    /* Turnaround immediately at 0.0 -> reverse -0.5: [ -0.5, 0.0 ) must NOT double-fire 0.0! */
    const nt_skeletal_time_span_t r1 = nt_skeletal_advance_span(0.0, 1.0, -0.5, true);
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(ev0, 1U, &r1, hits, 16U));

    /* Continue reverse 0.5 -> 0.0: [0.0, 0.5) fires 0.0 ONCE. */
    const nt_skeletal_time_span_t r2 = nt_skeletal_advance_span(0.5, 1.0, -0.5, true);
    TEST_ASSERT_EQUAL_UINT32(1U, collect_all(ev0, 1U, &r2, hits, 16U));
    assert_eq_i32(0, hits[0].cycle);
    assert_near_d(0.0, hit_unwrapped_time(ev0, &r2, &hits[0]), 1e-15);

    /* Event authored at e == duration (1.0) on a looping clip:
     * 2-frame reverse from 0.0 -> 0.8 (k=-1) -> 0.0 (k=0) MUST fire exactly once! */
    const nt_skeletal_event_t ev_d[1] = {{.time = 1.0F, .id = 200U}};
    const nt_skeletal_time_span_t rd1 = nt_skeletal_advance_span(0.0, 1.0, -0.2, true);
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(ev_d, 1U, &rd1, hits, 16U));
    const nt_skeletal_time_span_t rd2 = nt_skeletal_advance_span(0.8, 1.0, -0.8, true);
    TEST_ASSERT_EQUAL_UINT32(1U, collect_all(ev_d, 1U, &rd2, hits, 16U));
    TEST_ASSERT_EQUAL_UINT32(200U, hits[0].id);
    assert_eq_i32(-1, hits[0].cycle);
    assert_near_d(0.0, hit_unwrapped_time(ev_d, &rd2, &hits[0]), 1e-15);

    /* Forward wrap for e == duration fires once at unwrapped_time == 1.0, then turnaround reverse does NOT double-fire. */
    TEST_ASSERT_EQUAL_UINT32(1U, collect_all(ev_d, 1U, &f2, hits, 16U));
    assert_near_d(1.0, hit_unwrapped_time(ev_d, &f2, &hits[0]), 1e-15);
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(ev_d, 1U, &r1, hits, 16U));

    /* Simultaneous distinct events at 0.0 (x2) and duration (x2): exact (cycle, index) order on wrap seam.
     * Forward wrap: closing cycle's duration (200, 201) then opening cycle's 0.0 (100, 101).
     * Reverse into 0.0: exact mirror (101, 100 in cycle 0, then 201, 200 in cycle -1). */
    const nt_skeletal_event_t ev_both[4] = {
        {.time = 0.0F, .id = 100U},
        {.time = 0.0F, .id = 101U},
        {.time = 1.0F, .id = 200U},
        {.time = 1.0F, .id = 201U},
    };
    TEST_ASSERT_EQUAL_UINT32(4U, collect_all(ev_both, 4U, &f2, hits, 16U));
    TEST_ASSERT_EQUAL_UINT32(200U, hits[0].id);
    assert_eq_i32(0, hits[0].cycle);
    TEST_ASSERT_EQUAL_UINT32(201U, hits[1].id);
    assert_eq_i32(0, hits[1].cycle);
    TEST_ASSERT_EQUAL_UINT32(100U, hits[2].id);
    assert_eq_i32(1, hits[2].cycle);
    TEST_ASSERT_EQUAL_UINT32(101U, hits[3].id);
    assert_eq_i32(1, hits[3].cycle);

    TEST_ASSERT_EQUAL_UINT32(4U, collect_all(ev_both, 4U, &r2, hits, 16U));
    TEST_ASSERT_EQUAL_UINT32(101U, hits[0].id);
    assert_eq_i32(0, hits[0].cycle);
    TEST_ASSERT_EQUAL_UINT32(100U, hits[1].id);
    assert_eq_i32(0, hits[1].cycle);
    TEST_ASSERT_EQUAL_UINT32(201U, hits[2].id);
    assert_eq_i32(-1, hits[2].cycle);
    TEST_ASSERT_EQUAL_UINT32(200U, hits[3].id);
    assert_eq_i32(-1, hits[3].cycle);
}

void test_events_double_precision_simultaneous_multiwrap_and_nonlooping(void) {
    /* Double-precision boundary: 0.3F = 0.30000001192092896 in double. Stepping in
     * double across float rounding points must fire exactly once, never skip. */
    const nt_skeletal_event_t ev_prec[1] = {{.time = 0.3F, .id = 1U}};
    nt_skeletal_event_hit_t hits[32];
    const double steps_t[5] = {0.29999999, 0.30000000, 0.30000001, 0.30000002, 0.30000003};
    uint32_t fired = 0U;
    for (int i = 0; i < 4; ++i) {
        const nt_skeletal_time_span_t sp = {.prev = steps_t[i], .cur = steps_t[i + 1], .duration = 1.0, .cycles = 0, .looping = false};
        fired += collect_all(ev_prec, 1U, &sp, hits, 32U);
    }
    TEST_ASSERT_EQUAL_UINT32(1U, fired);

    /* Simultaneous events preserve author order forward and exact mirror order reverse. */
    const nt_skeletal_event_t ev_multi[4] = {
        {.time = 0.0F, .id = 10U},
        {.time = 0.5F, .id = 20U},
        {.time = 0.5F, .id = 21U},
        {.time = 1.0F, .id = 30U},
    };
    const nt_skeletal_time_span_t nl_fwd = nt_skeletal_advance_span(0.0, 1.0, 1.0, false);
    TEST_ASSERT_EQUAL_UINT32(3U, collect_all(ev_multi, 4U, &nl_fwd, hits, 32U)); /* (0, 1] -> 20, 21, 30 */
    TEST_ASSERT_EQUAL_UINT32(20U, hits[0].id);
    TEST_ASSERT_EQUAL_UINT32(21U, hits[1].id);
    TEST_ASSERT_EQUAL_UINT32(30U, hits[2].id);

    const nt_skeletal_time_span_t nl_rev = nt_skeletal_advance_span(1.0, 1.0, -1.0, false);
    TEST_ASSERT_EQUAL_UINT32(3U, collect_all(ev_multi, 4U, &nl_rev, hits, 32U)); /* [0, 1) -> 21, 20, 10 */
    TEST_ASSERT_EQUAL_UINT32(21U, hits[0].id);
    TEST_ASSERT_EQUAL_UINT32(20U, hits[1].id);
    TEST_ASSERT_EQUAL_UINT32(10U, hits[2].id);

    /* Multi-wrap k = +100 and k = -100: every event fires exactly 100 times in monotonic unwrapped order. */
    const nt_skeletal_time_span_t mw_fwd = nt_skeletal_advance_span(0.25, 1.0, 100.0, true);
    assert_eq_i32(100, mw_fwd.cycles);
    nt_skeletal_event_iter_t it = nt_skeletal_events_begin(ev_multi, 4U, &mw_fwd);
    nt_skeletal_event_hit_t hit;
    uint32_t counts[4] = {0};
    double last_u = -1e9;
    while (nt_skeletal_events_next(&it, &hit)) {
        const double u = hit_unwrapped_time(ev_multi, &mw_fwd, &hit);
        TEST_ASSERT_TRUE(u >= last_u - 1e-12);
        last_u = u;
        counts[hit.index]++;
    }
    for (int i = 0; i < 4; ++i) {
        TEST_ASSERT_EQUAL_UINT32(100U, counts[i]);
    }

    const nt_skeletal_time_span_t mw_rev = nt_skeletal_advance_span(0.0, 1.0, -100.0, true);
    assert_eq_i32(-100, mw_rev.cycles);
    it = nt_skeletal_events_begin(ev_multi, 4U, &mw_rev);
    memset(counts, 0, sizeof(counts));
    last_u = 1e9;
    while (nt_skeletal_events_next(&it, &hit)) {
        const double u = hit_unwrapped_time(ev_multi, &mw_rev, &hit);
        TEST_ASSERT_TRUE(u <= last_u + 1e-12);
        last_u = u;
        counts[hit.index]++;
    }
    for (int i = 0; i < 4; ++i) {
        TEST_ASSERT_EQUAL_UINT32(100U, counts[i]);
    }

    /* Non-looping clamp holds emit nothing; duration == 0 and NULL/0 events emit nothing. */
    nt_skeletal_event_hit_t empty_hits[4];
    const nt_skeletal_time_span_t hold_hi = nt_skeletal_advance_span(1.0, 1.0, 0.5, false);
    const nt_skeletal_time_span_t hold_lo = nt_skeletal_advance_span(0.0, 1.0, -0.5, false);
    const nt_skeletal_time_span_t zero_dur = nt_skeletal_advance_span(0.0, 0.0, 0.5, true);
    const nt_skeletal_time_span_t ok_sp = nt_skeletal_advance_span(0.0, 1.0, 0.5, true);
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(ev_multi, 4U, &hold_hi, empty_hits, 4U));
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(ev_multi, 4U, &hold_lo, empty_hits, 4U));
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(ev_multi, 4U, &zero_dur, empty_hits, 4U));
    TEST_ASSERT_EQUAL_UINT32(0U, collect_all(NULL, 0U, &ok_sp, empty_hits, 4U));
}
// #endregion

// #region baked bank FP16 tolerance with extracted root motion
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_bank_static_pose_with_root_samples_and_fp16_tolerance(void) {
    nt_gfx_desc_t gfx = nt_gfx_desc_defaults();
    nt_gfx_init(&gfx);

    static const uint16_t k_parent[2] = {NT_SKELETAL_NO_PARENT, 0U};
    static const uint16_t k_sub[2] = {2U, 2U};
    static const uint32_t k_jid[2] = {0x11U, 0x22U};
    static const nt_skeletal_trs_t k_rest[2] = {
        {{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
        {{0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    };
    nt_skeletal_skeleton_t skel = {.parent = k_parent, .subtree_end = k_sub, .joint_id = k_jid, .rest = k_rest, .joint_count = 2U};
    skel.rig_compat_id = nt_skeletal_rig_compat_id(&skel);

    static const uint16_t k_remap[2] = {0U, 1U};
    static const nt_skeletal_mat34_t k_inv[2] = {
        {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
        {.r = {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, -1.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}},
    };
    const nt_skin_binding_t bind = {.rig_compat_id = skel.rig_compat_id, .remap = k_remap, .inverse_bind = k_inv, .palette_count = 2U};

    /* Static-pose clip (n_t=n_q=n_s=0) with moving root_samples bakes as 1 GPU frame. */
    nt_skeletal_rigid_t src_rm[11];
    build_curved_rm(src_rm);
    const nt_skeletal_clip_t clip0 = {
        .rig_compat_id = skel.rig_compat_id,
        .duration = 1.0,
        .base = k_rest,
        .root_samples = src_rm,
        .sample_count = 11U,
        .joint_count = 2U,
    };
    const nt_skeletal_clip_t *clips[1] = {&clip0};

    nt_skeletal_bank_t bank = {0};
    nt_skeletal_bank_desc_t desc = nt_skeletal_bank_desc_defaults();
    desc.skeleton = &skel;
    desc.binding = &bind;
    desc.clips = clips;
    desc.clip_count = 1U;
    nt_skeletal_bank_bake(&bank, &desc);
    TEST_ASSERT_EQUAL_UINT32(1U, bank.clips[0].sample_count);
    const nt_deformation_binding_t b = nt_skeletal_bank_lookup(&bank, 0U, 0.5);
    TEST_ASSERT_EQUAL_UINT16(0U, b.x0);
    TEST_ASSERT_EQUAL_UINT16(0U, b.y0);
    TEST_ASSERT_EQUAL_UINT16(0U, b.x1);
    TEST_ASSERT_EQUAL_UINT16(0U, b.y1);
    TEST_ASSERT_TRUE(b.alpha == 0.0F);

    /* FP16 tolerance tightening: a retained clip traveling 30 m fails default 0.005F FP16
     * tolerance (half step at 30 is 0.015625 > 0.005), while extracting root motion leaves
     * the pose at origin and passes 0.005F cleanly! */
#if NT_SKELETAL_CHECKS && (NT_ASSERT_MODE == NT_ASSERT_FULL)
    const uint16_t t_joint[1] = {0U};
    const float big_travel[2 * 3] = {0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 30.01F};
    const nt_skeletal_clip_t retained_far = {
        .rig_compat_id = skel.rig_compat_id,
        .duration = 1.0,
        .base = k_rest,
        .blocks = big_travel,
        .t_joint = t_joint,
        .sample_count = 2U,
        .joint_count = 2U,
        .n_t = 1U,
    };
    const nt_skeletal_clip_t *far_clips[1] = {&retained_far};
    desc.clips = far_clips;
    desc.clip_count = 1U;
    desc.fp16_tolerance = 0.005F;
    nt_skeletal_bank_t far_bank = {0};
    NT_TEST_LSAN_DISABLE();
    NT_TEST_EXPECT_ASSERT(nt_skeletal_bank_bake(&far_bank, &desc));
    NT_TEST_LSAN_ENABLE();
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "fp16_tolerance"));
    memset(&far_bank, 0, sizeof(far_bank));

    const nt_skeletal_rigid_t extracted_rm[2] = {
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        {.t = {0.0F, 0.0F, 30.01F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    const nt_skeletal_clip_t extracted_far = {
        .rig_compat_id = skel.rig_compat_id,
        .duration = 1.0,
        .base = k_rest,
        .root_samples = extracted_rm,
        .sample_count = 2U,
        .joint_count = 2U,
    };
    const nt_skeletal_clip_t *ext_clips[1] = {&extracted_far};
    desc.clips = ext_clips;
    nt_skeletal_bank_bake(&far_bank, &desc);
    TEST_ASSERT_TRUE(nt_gfx_texture_ready(far_bank.texture));
    nt_skeletal_bank_shutdown(&far_bank);
#endif

    nt_skeletal_bank_shutdown(&bank);
    nt_gfx_shutdown();
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_motion_invalid_args_assert(void) {
    /* Unconditional advance_span preconditions. */
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, -0.1, 0.1, true));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, (double)NAN, 0.1, true));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(-0.1, 1.0, 0.1, true));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(1.1, 1.0, 0.1, true));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(1.1, 1.0, 0.1, false));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, 1.0, (double)NAN, true));
    /* Cycles outside exact |cycles| < 2^26 range must assert (including post-floor -67108863.5 -> -2^26). */
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, 1.0, 67108864.0, true));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "cycles_d"));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, 1.0, -67108863.5, true));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "67108864"));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_advance_span(0.0, 3.0, 18014398509481984.0, true));

    /* Unconditional root_motion_sample & delta preconditions (incl. time check even when samples == NULL). */
    const nt_skeletal_rigid_t two[2] = {
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        {.t = {1.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(NULL, 1U, 1.0, -0.1));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(two, 1U, 1.0, 0.5));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(two, 2U, 0.0, 0.0));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(two, 2U, 1.0, -0.1));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(two, 2U, 1.0, 1.1));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(two, 2U, 1e-320, 0.0)); /* non-finite inv_step */

    const nt_skeletal_time_span_t sp = nt_skeletal_advance_span(0.0, 1.0, 0.5, true);
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_delta(two, 1U, &sp));

    /* validate_span preconditions. */
    const nt_skeletal_time_span_t bad_cycles = {.prev = 0.0, .cur = 0.0, .duration = 1.0, .cycles = 67108864, .looping = true};
    const nt_skeletal_time_span_t bad_nonloop = {.prev = 0.0, .cur = 0.5, .duration = 1.0, .cycles = 1, .looping = false};
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_delta(two, 2U, &bad_cycles));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_delta(two, 2U, &bad_nonloop));

    /* Unconditional events_begin / events_next preconditions. */
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_events_begin(NULL, 1U, &sp));
    nt_skeletal_event_iter_t empty_it = nt_skeletal_events_begin(NULL, 0U, &sp);
    nt_skeletal_event_hit_t hit;
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_events_next(NULL, &hit));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_events_next(&empty_it, NULL));

#if NT_SKELETAL_CHECKS
    /* Numerical checks active under NT_SKELETAL_CHECKS=1. */
    const nt_skeletal_rigid_t bad_q[2] = {
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 2.0F}},
        {.t = {1.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    const nt_skeletal_rigid_t bad_t[2] = {
        {.t = {NAN, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        {.t = {1.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    const nt_skeletal_rigid_t non_id_r0[2] = {
        {.t = {0.5F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        {.t = {1.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(bad_q, 2U, 1.0, 0.0));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_sample(bad_t, 2U, 1.0, 0.5));
    const nt_skeletal_time_span_t wrap_sp = nt_skeletal_advance_span(0.5, 1.0, 1.0, true);
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_root_motion_delta(non_id_r0, 2U, &wrap_sp));

    const nt_skeletal_event_t unsorted_ev[2] = {{.time = 0.8F, .id = 1U}, {.time = 0.2F, .id = 2U}};
    const nt_skeletal_event_t oob_ev[1] = {{.time = 2.0F, .id = 1U}};
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_events_begin(unsorted_ev, 2U, &sp));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_events_begin(oob_ev, 1U, &sp));
#endif
}
#endif
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_advance_span_forward_reverse_and_clamp);
    RUN_TEST(test_advance_span_boundaries_multiwrap_and_neg_zero);
    RUN_TEST(test_root_motion_curved_cycle_multiwrap_reverse_and_fps_invariance);
    RUN_TEST(test_root_motion_sample_shortest_path_opposite_hemispheres);
    RUN_TEST(test_events_seam_no_duplication_and_reverse_turnaround);
    RUN_TEST(test_events_double_precision_simultaneous_multiwrap_and_nonlooping);
    RUN_TEST(test_bank_static_pose_with_root_samples_and_fp16_tolerance);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_motion_invalid_args_assert);
#endif
    return UNITY_END();
}
