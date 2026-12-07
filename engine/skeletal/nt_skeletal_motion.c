#include "skeletal/nt_skeletal.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Root-motion and event consumers over prepared time spans.
 * Separate TU inside nt_skeletal with zero references to nt_skeletal.c so
 * non-LTO builds that omit motion/events link zero bytes of this file.
 */

// #region time span
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_time_span_t nt_skeletal_advance_span(double time, double duration, double delta, bool looping) {
    NT_ASSERT(nt_skeletal_finite(time));
    NT_ASSERT(nt_skeletal_finite(duration) && duration >= 0.0);
    NT_ASSERT(nt_skeletal_finite(delta));

    if (duration == 0.0) {
        return (nt_skeletal_time_span_t){.prev = 0.0, .cur = 0.0, .duration = 0.0, .cycles = 0, .looping = looping};
    }

    NT_ASSERT(time >= 0.0 && time <= duration);

    if (looping) {
        const double prev = (time == duration) ? 0.0 : time;
        if (delta == 0.0) {
            return (nt_skeletal_time_span_t){.prev = prev, .cur = prev, .duration = duration, .cycles = 0, .looping = true};
        }
        const double next = prev + delta;
        const double cycles_d = next / duration;
        /* Exact integer cycle count requires |cycles| < 2^51 (leaves headroom below
         * double's 2^53 consecutive-integer limit for exact quotient recovery). */
        NT_ASSERT(cycles_d > -2251799813685248.0 && cycles_d < 2251799813685248.0);
        const double rem = fmod(next, duration);
        /* fmod is exact in IEEE 754, so (next/duration - rem/duration) sits within
         * 0.25 of the true truncated integer quotient for all |cycles| < 2^51. */
        const double q_est = cycles_d - (rem / duration);
        int64_t k = (int64_t)((q_est >= 0.0) ? (q_est + 0.5) : (q_est - 0.5));
        double cur = rem;
        if (cur < 0.0) {
            cur += duration;
            k -= 1;
            /* A sub-ulp negative remainder from 0 rounds cur onto duration;
             * normalize back to 0 and cancel the borrowed cycle. */
            if (cur >= duration) {
                cur = 0.0;
                k += 1;
            }
        } else if (cur == 0.0) {
            cur = 0.0;
        }
        return (nt_skeletal_time_span_t){.prev = prev, .cur = cur, .duration = duration, .cycles = k, .looping = true};
    }

    double cur = time + delta;
    if (cur < 0.0) {
        cur = 0.0;
    } else if (cur > duration) {
        cur = duration;
    }
    return (nt_skeletal_time_span_t){.prev = time, .cur = cur, .duration = duration, .cycles = 0, .looping = false};
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void validate_span(const nt_skeletal_time_span_t *span) {
    NT_ASSERT(span != NULL);
    NT_ASSERT(nt_skeletal_finite(span->duration) && span->duration >= 0.0);
    NT_ASSERT(nt_skeletal_finite(span->prev) && nt_skeletal_finite(span->cur));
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

static nt_skeletal_rigid_t rigid_mul(nt_skeletal_rigid_t a, nt_skeletal_rigid_t b) {
    float rot_bt[3];
    rigid_quat_rotate(a.q, b.t, rot_bt);

    nt_skeletal_rigid_t out;
    out.t[0] = a.t[0] + rot_bt[0];
    out.t[1] = a.t[1] + rot_bt[1];
    out.t[2] = a.t[2] + rot_bt[2];
    rigid_quat_mul(a.q, b.q, out.q);
    return out;
}

static nt_skeletal_rigid_t rigid_inverse(nt_skeletal_rigid_t a) {
    nt_skeletal_rigid_t inv;
    inv.q[0] = -a.q[0];
    inv.q[1] = -a.q[1];
    inv.q[2] = -a.q[2];
    inv.q[3] = a.q[3];
    float rot_t[3];
    rigid_quat_rotate(inv.q, a.t, rot_t);
    inv.t[0] = -rot_t[0];
    inv.t[1] = -rot_t[1];
    inv.t[2] = -rot_t[2];
    return inv;
}

static nt_skeletal_rigid_t rigid_pow(nt_skeletal_rigid_t base, int64_t k) {
    /* Unsigned negation avoids signed overflow UB on INT64_MIN. */
    uint64_t exp = (k < 0) ? (0ULL - (uint64_t)k) : (uint64_t)k;
    nt_skeletal_rigid_t step = (k < 0) ? rigid_inverse(base) : base;
    nt_skeletal_rigid_t acc = rigid_identity();
    while (exp != 0ULL) {
        if ((exp & 1ULL) != 0ULL) {
            acc = rigid_mul(acc, step);
        }
        exp >>= 1U;
        if (exp != 0ULL) {
            step = rigid_mul(step, step);
        }
    }
    return acc;
}
// #endregion

// #region root motion
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_rigid_t nt_skeletal_root_motion_sample(const nt_skeletal_root_motion_t *rm, double time) {
    if (rm == NULL || rm->samples == NULL) {
        return rigid_identity();
    }
    NT_ASSERT(rm->sample_count >= 2U);
    NT_ASSERT(nt_skeletal_finite(rm->duration) && rm->duration > 0.0);
    NT_ASSERT(nt_skeletal_finite(time) && time >= 0.0 && time <= rm->duration);

    const double inv_step = (double)(rm->sample_count - 1U) / rm->duration;
    float u = 0.0F;
    const uint32_t i = nt_skeletal_grid_index(time, inv_step, rm->sample_count, &u);
    const nt_skeletal_rigid_t *a = &rm->samples[i];
    const nt_skeletal_rigid_t *b = &rm->samples[i + 1U];

    if (u == 0.0F) {
#if NT_SKELETAL_CHECKS
        rigid_check(a);
#endif
        return *a;
    }
    if (u == 1.0F) {
#if NT_SKELETAL_CHECKS
        rigid_check(b);
#endif
        return *b;
    }

#if NT_SKELETAL_CHECKS
    rigid_check(a);
    rigid_check(b);
#endif
    nt_skeletal_rigid_t out;
    for (int c = 0; c < 3; ++c) {
        out.t[c] = (a->t[c] * (1.0F - u)) + (b->t[c] * u);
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
        out.q[c] = q[c] * inv;
    }
    return out;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_rigid_t nt_skeletal_root_motion_delta(const nt_skeletal_root_motion_t *rm, const nt_skeletal_time_span_t *span) {
    validate_span(span);

    if (rm == NULL || rm->samples == NULL) {
        NT_ASSERT(rm == NULL || rm->sample_count == 0U);
        return rigid_identity();
    }
    NT_ASSERT(rm->sample_count >= 2U);
    NT_ASSERT(nt_skeletal_finite(rm->duration) && rm->duration > 0.0);
    if (span->cycles == 0 && span->prev == span->cur) {
        return rigid_identity();
    }
    NT_ASSERT(span->duration == rm->duration);

    const nt_skeletal_rigid_t r_prev = nt_skeletal_root_motion_sample(rm, span->prev);
    const nt_skeletal_rigid_t r_cur = nt_skeletal_root_motion_sample(rm, span->cur);
    if (span->cycles == 0) {
        /* Subtract before rotating to avoid FP32 cancellation at large root offsets
         * and save one quaternion rotation on the common same-cycle path. */
        const float inv_q[4] = {-r_prev.q[0], -r_prev.q[1], -r_prev.q[2], r_prev.q[3]};
        const float diff[3] = {r_cur.t[0] - r_prev.t[0], r_cur.t[1] - r_prev.t[1], r_cur.t[2] - r_prev.t[2]};
        nt_skeletal_rigid_t out;
        rigid_quat_rotate(inv_q, diff, out.t);
        rigid_quat_mul(inv_q, r_cur.q, out.q);
        return out;
    }

    const nt_skeletal_rigid_t inv_prev = rigid_inverse(r_prev);
    const nt_skeletal_rigid_t cycle_xf = rm->samples[rm->sample_count - 1U];
#if NT_SKELETAL_CHECKS
    rigid_check(&cycle_xf);
#endif
    const nt_skeletal_rigid_t c_pow = rigid_pow(cycle_xf, span->cycles);
    return rigid_mul(rigid_mul(inv_prev, c_pow), r_cur);
}
// #endregion

// #region events
#if NT_SKELETAL_CHECKS
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void event_check_at(const nt_skeletal_event_t *events, uint32_t count, uint32_t idx, double duration) {
    const double t = (double)events[idx].time;
    NT_ASSERT(nt_skeletal_finite(t) && t >= 0.0 && t <= duration);
    if (idx > 0U) {
        NT_ASSERT((double)events[idx - 1U].time <= t);
    }
    if (idx + 1U < count) {
        NT_ASSERT(t <= (double)events[idx + 1U].time);
    }
}
#endif

/* First index in [0, count) with (double)events[i].time >= target. All
 * comparisons stay in double so float rounding cannot skip or prematurely fire
 * events near a step boundary. */
static uint32_t event_lower_bound(const nt_skeletal_event_t *events, uint32_t count, double target, double duration) {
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
        if ((double)events[mid].time < target) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* First index in [0, count) with (double)events[i].time > target. */
static uint32_t event_upper_bound(const nt_skeletal_event_t *events, uint32_t count, double target, double duration) {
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
        if ((double)events[mid].time <= target) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* Computes [lo, hi) index slice for iter->cycle in O(1) using bounds
 * precomputed by nt_skeletal_events_begin, advancing past empty boundary cycles. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void events_prepare_cycle(nt_skeletal_event_iter_t *iter) {
    if (iter->dir > 0) {
        while (iter->cycle <= iter->end_cycle) {
            const uint32_t lo = (iter->cycle == 0) ? iter->start_bound : 0U;
            const uint32_t hi = (iter->cycle == iter->end_cycle) ? iter->end_bound : iter->event_count;
            if (lo < hi) {
                iter->cursor = lo;
                iter->slice_end = hi;
                return;
            }
            if (iter->cycle == iter->end_cycle) {
                break;
            }
            iter->cycle += 1;
        }
        iter->dir = 0;
        return;
    }

    while (iter->cycle >= iter->end_cycle) {
        uint32_t lo = 0U;
        uint32_t hi = iter->event_count;
        if (!iter->span.looping) {
            lo = iter->end_bound;
            hi = iter->start_bound;
        } else if (iter->cycle < iter->span.cycles) {
            /* Trailing seam slice at cycle = k - 1 when cur == 0: events at e == D
             * sit at (k - 1)*D + D = k*D, which is the closed lower endpoint. */
            lo = iter->seam_start;
            hi = iter->event_count;
        } else {
            if (iter->cycle == 0) {
                hi = iter->start_bound;
            } else if (iter->cycle == -1 && iter->span.prev == 0.0) {
                /* (-1)*D + D = 0.0 == prev is excluded by the half-open upper bound. */
                hi = iter->seam_start;
            }
            if (iter->cycle == iter->span.cycles) {
                lo = iter->end_bound;
            }
        }
        if (lo < hi) {
            iter->cursor = hi;
            iter->slice_end = lo;
            return;
        }
        if (iter->cycle == iter->end_cycle) {
            break;
        }
        iter->cycle -= 1;
    }
    iter->dir = 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_event_iter_t nt_skeletal_events_begin(const nt_skeletal_event_t *events, uint32_t event_count, const nt_skeletal_time_span_t *span) {
    NT_ASSERT(events != NULL || event_count == 0U);
    validate_span(span);

    nt_skeletal_event_iter_t iter = {
        .events = events,
        .span = *span,
        .event_count = event_count,
    };

    if (event_count == 0U || span->duration == 0.0) {
        return iter;
    }
    if (span->cycles == 0 && span->prev == span->cur) {
        return iter;
    }

    const double d = span->duration;
    const bool forward = (span->cycles > 0) || (span->cycles == 0 && span->cur > span->prev);
    iter.dir = forward ? 1 : -1;
    iter.cycle = 0;
    if (forward) {
        iter.start_bound = event_upper_bound(events, event_count, span->prev, d);
        iter.end_bound = event_upper_bound(events, event_count, span->cur, d);
        iter.end_cycle = span->cycles;
    } else {
        iter.start_bound = event_lower_bound(events, event_count, span->prev, d);
        iter.end_bound = event_lower_bound(events, event_count, span->cur, d);
        iter.seam_start = span->looping ? event_lower_bound(events, event_count, d, d) : event_count;
        const bool has_seam_end = span->looping && span->cur == 0.0 && iter.seam_start < event_count;
        /* Guard against INT64_MIN - 1 underflow; advance_span caps cycles well inside int64. */
        NT_ASSERT(!has_seam_end || span->cycles > INT64_MIN);
        iter.end_cycle = has_seam_end ? (span->cycles - 1) : span->cycles;
    }

    events_prepare_cycle(&iter);
    return iter;
}

bool nt_skeletal_events_next(nt_skeletal_event_iter_t *iter, nt_skeletal_event_hit_t *out_hit) {
    NT_ASSERT(iter != NULL);
    NT_ASSERT(out_hit != NULL);

    if (iter->dir == 0) {
        return false;
    }

    uint32_t idx = 0U;
    if (iter->dir > 0) {
        idx = iter->cursor++;
    } else {
        idx = --iter->cursor;
    }

    const nt_skeletal_event_t *ev = &iter->events[idx];
#if NT_SKELETAL_CHECKS
    event_check_at(iter->events, iter->event_count, idx, iter->span.duration);
#endif
    out_hit->id = ev->id;
    out_hit->index = idx;
    out_hit->cycle = iter->cycle;
    out_hit->unwrapped_time = ((double)iter->cycle * iter->span.duration) + (double)ev->time;

    if (iter->cursor == iter->slice_end) {
        if (iter->cycle == iter->end_cycle) {
            iter->dir = 0;
        } else {
            iter->cycle += iter->dir;
            events_prepare_cycle(iter);
        }
    }
    return true;
}
// #endregion
