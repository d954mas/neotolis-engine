#include "skeletal/nt_skeletal.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "core/nt_builtins.h"

/*
 * Root-motion and event consumers over prepared time spans.
 * Separate TU inside nt_skeletal with zero references to nt_skeletal.c so
 * non-LTO builds that omit motion/events link zero bytes of this file.
 */

// #region span validation
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void validate_span(const nt_skeletal_time_span_t *span) {
    NT_ASSERT(span != NULL);
    NT_ASSERT(nt_skeletal_finite(span->duration) && span->duration >= 0.0);
    NT_ASSERT(span->cycles > -67108864 && span->cycles < 67108864);
    NT_ASSERT(span->looping || span->cycles == 0);
    if (span->duration == 0.0) {
        NT_ASSERT(span->prev == 0.0 && span->cur == 0.0 && span->cycles == 0);
    } else if (span->looping) {
        NT_ASSERT(span->prev >= 0.0 && span->prev < span->duration);
        NT_ASSERT(span->cur >= 0.0 && span->cur < span->duration);
    } else {
        NT_ASSERT(span->prev >= 0.0 && span->prev <= span->duration);
        NT_ASSERT(span->cur >= 0.0 && span->cur <= span->duration);
    }
}
// #endregion

// #region rigid helpers
static nt_skeletal_rigid_t rigid_identity(void) { return (nt_skeletal_rigid_t){.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}}; }

#if NT_SKELETAL_CHECKS
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void rigid_check(const nt_skeletal_rigid_t *r) {
    for (int c = 0; c < 3; ++c) {
        NT_ASSERT(nt_skeletal_finite((double)r->t[c]));
    }
    const float n = (r->q[0] * r->q[0]) + (r->q[1] * r->q[1]) + (r->q[2] * r->q[2]) + (r->q[3] * r->q[3]);
    NT_ASSERT(fabsf(n - 1.0F) < 1e-3F);
}
#endif

static void rigid_quat_rotate(const float q[4], const float v[3], float out[3]) {
    const float tx = 2.0F * ((q[1] * v[2]) - (q[2] * v[1]));
    const float ty = 2.0F * ((q[2] * v[0]) - (q[0] * v[2]));
    const float tz = 2.0F * ((q[0] * v[1]) - (q[1] * v[0]));
    out[0] = v[0] + (q[3] * tx) + ((q[1] * tz) - (q[2] * ty));
    out[1] = v[1] + (q[3] * ty) + ((q[2] * tx) - (q[0] * tz));
    out[2] = v[2] + (q[3] * tz) + ((q[0] * ty) - (q[1] * tx));
}

static void rigid_quat_mul(const float a[4], const float b[4], float out[4]) {
    const float qx = (a[3] * b[0]) + (a[0] * b[3]) + (a[1] * b[2]) - (a[2] * b[1]);
    const float qy = (a[3] * b[1]) - (a[0] * b[2]) + (a[1] * b[3]) + (a[2] * b[0]);
    const float qz = (a[3] * b[2]) + (a[0] * b[1]) - (a[1] * b[0]) + (a[2] * b[3]);
    const float qw = (a[3] * b[3]) - (a[0] * b[0]) - (a[1] * b[1]) - (a[2] * b[2]);
    const float inv = 1.0F / sqrtf((qx * qx) + (qy * qy) + (qz * qz) + (qw * qw));
    out[0] = qx * inv;
    out[1] = qy * inv;
    out[2] = qz * inv;
    out[3] = qw * inv;
}

/* Pointer-taking and out of line: only called on the cold cycle-wrap path,
 * avoiding 28 B by-value copies and duplicated inlines on the hot delta path. */
NT_NOINLINE static void rigid_mul(const nt_skeletal_rigid_t *a, const nt_skeletal_rigid_t *b, nt_skeletal_rigid_t *out) {
    float rot_bt[3];
    rigid_quat_rotate(a->q, b->t, rot_bt);

    nt_skeletal_rigid_t res;
    res.t[0] = a->t[0] + rot_bt[0];
    res.t[1] = a->t[1] + rot_bt[1];
    res.t[2] = a->t[2] + rot_bt[2];
    rigid_quat_mul(a->q, b->q, res.q);
    *out = res;
}

NT_NOINLINE static void rigid_inverse(const nt_skeletal_rigid_t *a, nt_skeletal_rigid_t *out) {
    nt_skeletal_rigid_t inv;
    inv.q[0] = -a->q[0];
    inv.q[1] = -a->q[1];
    inv.q[2] = -a->q[2];
    inv.q[3] = a->q[3];
    float rot_t[3];
    rigid_quat_rotate(inv.q, a->t, rot_t);
    inv.t[0] = -rot_t[0];
    inv.t[1] = -rot_t[1];
    inv.t[2] = -rot_t[2];
    *out = inv;
}

/* Outlined cold cycle-wrap path keeps nt_skeletal_root_motion_delta's hot
 * same-cycle stack frame small and avoids duplicating wrap temporaries. */
NT_NOINLINE static void rigid_delta_wrapped(const nt_skeletal_rigid_t *r_prev, const nt_skeletal_rigid_t *cycle_xf, const nt_skeletal_rigid_t *r_cur, int32_t cycles, nt_skeletal_rigid_t *out) {
    nt_skeletal_rigid_t inv_prev;
    rigid_inverse(r_prev, &inv_prev);

    nt_skeletal_rigid_t c_pow;
    if (cycles == 1) {
        c_pow = *cycle_xf;
    } else if (cycles == -1) {
        rigid_inverse(cycle_xf, &c_pow);
    } else {
        uint32_t exp = (uint32_t)((cycles < 0) ? -cycles : cycles);
        nt_skeletal_rigid_t step;
        if (cycles < 0) {
            rigid_inverse(cycle_xf, &step);
        } else {
            step = *cycle_xf;
        }
        c_pow = rigid_identity();
        while (exp != 0U) {
            if ((exp & 1U) != 0U) {
                rigid_mul(&c_pow, &step, &c_pow);
            }
            exp >>= 1U;
            if (exp != 0U) {
                rigid_mul(&step, &step, &step);
            }
        }
    }

    nt_skeletal_rigid_t tmp;
    rigid_mul(&inv_prev, &c_pow, &tmp);
    rigid_mul(&tmp, r_cur, out);
}
// #endregion

// #region root motion
static void root_motion_sample_at(const nt_skeletal_rigid_t *samples, uint32_t sample_count, double inv_step, double time, nt_skeletal_rigid_t *out) {
    float u = 0.0F;
    const uint32_t i = nt_skeletal_grid_index(time, inv_step, sample_count, &u);
    const nt_skeletal_rigid_t *a = &samples[i];
    const nt_skeletal_rigid_t *b = &samples[i + 1U];

    if (u == 0.0F || u == 1.0F) {
        const nt_skeletal_rigid_t *src = (u == 0.0F) ? a : b;
#if NT_SKELETAL_CHECKS
        rigid_check(src);
#endif
        *out = *src;
        return;
    }

#if NT_SKELETAL_CHECKS
    rigid_check(a);
    rigid_check(b);
#endif
    for (int c = 0; c < 3; ++c) {
        out->t[c] = (a->t[c] * (1.0F - u)) + (b->t[c] * u);
    }
    const float d = (a->q[0] * b->q[0]) + (a->q[1] * b->q[1]) + (a->q[2] * b->q[2]) + (a->q[3] * b->q[3]);
    const float bu = copysignf(u, d);
    float q[4];
    float len2 = 0.0F;
    for (int c = 0; c < 4; ++c) {
        q[c] = (a->q[c] * (1.0F - u)) + (b->q[c] * bu);
        len2 += q[c] * q[c];
    }
    const float inv = 1.0F / sqrtf(len2);
    for (int c = 0; c < 4; ++c) {
        out->q[c] = q[c] * inv;
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_rigid_t nt_skeletal_root_motion_sample(const nt_skeletal_rigid_t *samples, uint32_t sample_count, double duration, double time) {
    NT_ASSERT(nt_skeletal_finite(duration) && duration >= 0.0);
    NT_ASSERT(time >= 0.0 && time <= duration);
    if (samples == NULL) {
        return rigid_identity();
    }
    NT_ASSERT(sample_count >= 2U);
    NT_ASSERT(duration > 0.0);
    const double inv_step = (double)(sample_count - 1U) / duration;
    NT_ASSERT(nt_skeletal_finite(inv_step));

    nt_skeletal_rigid_t out;
    root_motion_sample_at(samples, sample_count, inv_step, time, &out);
    return out;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_rigid_t nt_skeletal_root_motion_delta(const nt_skeletal_rigid_t *samples, uint32_t sample_count, const nt_skeletal_time_span_t *span) {
    validate_span(span);

    if (samples == NULL || (span->cycles == 0 && span->prev == span->cur)) {
        return rigid_identity();
    }
    NT_ASSERT(sample_count >= 2U);
    NT_ASSERT(span->duration > 0.0);
    const double inv_step = (double)(sample_count - 1U) / span->duration;
    NT_ASSERT(nt_skeletal_finite(inv_step));

    nt_skeletal_rigid_t r_prev;
    nt_skeletal_rigid_t r_cur;
    root_motion_sample_at(samples, sample_count, inv_step, span->prev, &r_prev);
    root_motion_sample_at(samples, sample_count, inv_step, span->cur, &r_cur);
    nt_skeletal_rigid_t out;
    if (span->cycles == 0) {
        /* Subtract before rotating to avoid FP32 cancellation at large root offsets
         * and save one quaternion rotation on the common same-cycle path. */
        const float inv_q[4] = {-r_prev.q[0], -r_prev.q[1], -r_prev.q[2], r_prev.q[3]};
        const float diff[3] = {r_cur.t[0] - r_prev.t[0], r_cur.t[1] - r_prev.t[1], r_cur.t[2] - r_prev.t[2]};
        rigid_quat_rotate(inv_q, diff, out.t);
        rigid_quat_mul(inv_q, r_cur.q, out.q);
        return out;
    }

    const nt_skeletal_rigid_t *cycle_xf = &samples[sample_count - 1U];
#if NT_SKELETAL_CHECKS
    rigid_check(cycle_xf);
    NT_ASSERT(samples[0].t[0] == 0.0F && samples[0].t[1] == 0.0F && samples[0].t[2] == 0.0F && samples[0].q[0] == 0.0F && samples[0].q[1] == 0.0F && samples[0].q[2] == 0.0F &&
              fabsf(samples[0].q[3]) == 1.0F);
#endif
    rigid_delta_wrapped(&r_prev, cycle_xf, &r_cur, span->cycles, &out);
    return out;
}
// #endregion

// #region events
#if NT_SKELETAL_CHECKS
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void event_check_order_at(const nt_skeletal_event_t *events, uint32_t count, uint32_t idx) {
    const double t = (double)events[idx].time;
    NT_ASSERT(nt_skeletal_finite(t) && t >= 0.0);
    if (idx > 0U) {
        NT_ASSERT((double)events[idx - 1U].time <= t);
    }
    if (idx + 1U < count) {
        NT_ASSERT(t <= (double)events[idx + 1U].time);
    }
}

static void event_check_at(const nt_skeletal_event_t *events, uint32_t count, uint32_t idx, double duration) {
    event_check_order_at(events, count, idx);
    NT_ASSERT((double)events[idx].time <= duration);
}
#endif

/* First index in [0, count) with (double)events[i].time > target (upper) or
 * >= target (!upper). Kept out of line so nt_skeletal_events_begin does not
 * inline 7 copies of the search loop. */
NT_NOINLINE static uint32_t event_bound(const nt_skeletal_event_t *events, uint32_t count, double target, bool upper, double duration) {
#if !NT_SKELETAL_CHECKS
    (void)duration;
#endif
    uint32_t lo = 0U;
    uint32_t hi = count;
    while (lo < hi) {
        const uint32_t mid = lo + ((hi - lo) / 2U);
#if NT_SKELETAL_CHECKS
        event_check_at(events, count, mid, duration);
#endif
        const double t = (double)events[mid].time;
        if (upper ? (t <= target) : (t < target)) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* Because u(cycle, i) = cycle * D + events[i].time is non-decreasing in
 * lexicographic (cycle, i) order, both forward (u0, u1] and reverse [u1, u0)
 * spans map to one contiguous half-open range in (cycle, i) space. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_event_iter_t nt_skeletal_events_begin(const nt_skeletal_event_t *events, uint32_t event_count, const nt_skeletal_time_span_t *span) {
    NT_ASSERT(events != NULL || event_count == 0U);
    validate_span(span);

    nt_skeletal_event_iter_t out;
    out.events = events;
    out.event_count = event_count;
    out.cycle = 0;
    out.end_cycle = 0;
    out.cursor = 0U;
    out.end_index = 0U;
    out.dir = 0;

    if (event_count == 0U || span->duration == 0.0 || (span->cycles == 0 && span->prev == span->cur)) {
        return out;
    }

    const double d = span->duration;
#if NT_SKELETAL_CHECKS
    event_check_at(events, event_count, 0U, d);
    event_check_at(events, event_count, event_count - 1U, d);
#endif
    const bool forward = (span->cycles > 0) || (span->cycles == 0 && span->cur > span->prev);
    if (forward) {
        int32_t c0 = 0;
        uint32_t i0 = event_bound(events, event_count, span->prev, true, d);
        if (span->cycles == 0 && (i0 == event_count || (double)events[i0].time > span->cur)) {
            return out;
        }
        int32_t c1 = span->cycles;
        uint32_t i1 = event_bound(events, event_count, span->cur, true, d);
        if (i0 == event_count) {
            c0 = 1;
            i0 = 0U;
        }
        if (c0 < c1 || (c0 == c1 && i0 < i1)) {
            if (i1 == 0U) {
                c1 -= 1;
                i1 = event_count;
            }
            out.cycle = c0;
            out.end_cycle = c1;
            out.cursor = i0;
            out.end_index = i1;
            out.dir = 1;
        }
        return out;
    }

    int32_t c_hi = 0;
    uint32_t i_hi = 0U;
    int32_t c_lo = span->cycles;
    uint32_t i_lo = 0U;
    if (span->cycles == 0 && !(span->looping && span->cur == 0.0)) {
        i_hi = event_bound(events, event_count, span->prev, false, d);
        if (i_hi == 0U || (double)events[i_hi - 1U].time < span->cur) {
            return out;
        }
        i_lo = event_bound(events, event_count, span->cur, false, d);
    } else {
        const bool need_seam = span->looping && (span->cur == 0.0 || span->prev == 0.0);
        const uint32_t seam = need_seam ? event_bound(events, event_count, d, false, d) : event_count;
        if (span->prev == 0.0) {
            /* (-1)*D + D = 0.0 == prev is excluded by the half-open upper bound. */
            c_hi = -1;
            i_hi = seam;
        } else {
            i_hi = event_bound(events, event_count, span->prev, false, d);
        }
        if (span->looping && span->cur == 0.0 && seam < event_count) {
            /* (k - 1)*D + D = k*D == cur is included by the closed lower bound. */
            c_lo = span->cycles - 1;
            i_lo = seam;
        } else {
            i_lo = event_bound(events, event_count, span->cur, false, d);
        }
    }
    if (i_hi == 0U) {
        c_hi -= 1;
        i_hi = event_count;
    }
    if (i_lo == event_count) {
        c_lo += 1;
        i_lo = 0U;
    }
    if (c_hi > c_lo || (c_hi == c_lo && i_hi > i_lo)) {
        out.cycle = c_hi;
        out.end_cycle = c_lo;
        out.cursor = i_hi;
        out.end_index = i_lo;
        out.dir = -1;
    }
    return out;
}

bool nt_skeletal_events_next(nt_skeletal_event_iter_t *iter, nt_skeletal_event_hit_t *out_hit) {
    NT_ASSERT(iter != NULL);
    NT_ASSERT(out_hit != NULL);

    if (iter->dir == 0) {
        return false;
    }

    const uint32_t idx = (iter->dir > 0) ? (iter->cursor++) : (--iter->cursor);
#if NT_SKELETAL_CHECKS
    event_check_order_at(iter->events, iter->event_count, idx);
#endif
    out_hit->id = iter->events[idx].id;
    out_hit->index = idx;
    out_hit->cycle = iter->cycle;

    if (iter->cycle == iter->end_cycle && iter->cursor == iter->end_index) {
        iter->dir = 0;
    } else if (iter->dir > 0) {
        if (iter->cursor == iter->event_count) {
            iter->cycle += 1;
            iter->cursor = 0U;
        }
    } else if (iter->cursor == 0U) {
        iter->cycle -= 1;
        iter->cursor = iter->event_count;
    }
    return true;
}
// #endregion
