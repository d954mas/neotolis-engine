#ifndef NT_SKELETAL_H
#define NT_SKELETAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/nt_assert.h"
#include "hash/nt_hash.h"
#include "nt_skeletal_format.h"

/* Affine 3x4, column-vector convention, rows [m_r0 m_r1 m_r2 m_r3]:
 * r[i][3] is translation. Preserves the shear that hierarchical TRS produces. */
typedef struct {
    float r[3][4];
} nt_skeletal_mat34_t;

/* C++ spells these differently and GCC rejects the C keywords there; the ABI is
 * pinned by the C build every consumer shares. */
#ifndef __cplusplus
_Static_assert(sizeof(nt_skeletal_mat34_t) == 48, "pose ABI: nt_skeletal_mat34_t is 48 bytes");
_Static_assert(_Alignof(nt_skeletal_mat34_t) == 4, "pose ABI: mat34 alignment 4");
#endif

/*
 * nt_skeletal — pose ABI, skeleton view, 3x4 affine kernels, FK, rig identity,
 * skin binding view and palette build, clip view and sampler, and the track
 * clock.
 *
 * Column vectors: L = T*R*S, G[j] = G[parent[j]]*L[j], roots G = L.
 * Every kernel is void, allocates nothing and retains no pointer past the
 * call. Preconditions are NT_ASSERT contracts, never recoverable results.
 */

#ifndef NT_SKELETAL_CHECKS
#error "NT_SKELETAL_CHECKS must be defined by the nt_skeletal target (0 or 1)"
#endif

/* x - x rejects NaN and infinity without libm; requires strict IEEE math. Double
 * so one inline serves float and double callers. */
static inline bool nt_skeletal_finite(double v) { return (v - v) == 0.0; } // NOLINT(misc-redundant-expression)

/* Local joint transform, AoS in joint order. Quaternion is unit xyzw; the
 * kernels' unit check assumes float32 inputs. */
typedef struct {
    float t[3];
    float q[4];
    float s[3];
} nt_skeletal_trs_t;

/* C++ spells these differently and GCC rejects the C keywords there; the ABI is
 * pinned by the C build every consumer shares. */
#ifndef __cplusplus
_Static_assert(sizeof(nt_skeletal_trs_t) == 40, "pose ABI: nt_skeletal_trs_t is 40 bytes");
_Static_assert(offsetof(nt_skeletal_trs_t, t) == 0, "pose ABI: t at offset 0");
_Static_assert(offsetof(nt_skeletal_trs_t, q) == 12, "pose ABI: q at offset 12");
_Static_assert(offsetof(nt_skeletal_trs_t, s) == 28, "pose ABI: s at offset 28");
_Static_assert(_Alignof(nt_skeletal_trs_t) == 4, "pose ABI: alignment 4");
#endif

#define NT_SKELETAL_NO_PARENT UINT16_MAX

/* Immutable borrowed view of one rig. The owner is whoever built the arrays
 * (a skeleton activator or a test fixture); it keeps them alive and unchanged
 * until it republishes or destroys them. Kernels read the view for the
 * duration of the call and never store the pointer, so the caller frees
 * nothing here. Every array is non-NULL and holds joint_count entries. */
typedef struct {
    nt_hash64_t rig_compat_id;
    const uint16_t *parent;        /* NT_SKELETAL_NO_PARENT = root; parent[j] < j (preorder) */
    const uint16_t *subtree_end;   /* subtree of j = [j, subtree_end[j]) */
    const uint32_t *joint_id;      /* stable id, nt_hash32_str(node name) */
    const nt_skeletal_trs_t *rest; /* local rest pose */
    uint16_t joint_count;
} nt_skeletal_skeleton_t;

/* out = T*R*S from a unit quaternion; the rotation columns carry the scale and
 * column 3 the translation. NT_SKELETAL_CHECKS validates finite t/s and unit q. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static inline void nt_skeletal_mat34_from_trs(const nt_skeletal_trs_t *trs, nt_skeletal_mat34_t *out) {
    NT_ASSERT(trs != NULL);
    NT_ASSERT(out != NULL);

    const float x = trs->q[0];
    const float y = trs->q[1];
    const float z = trs->q[2];
    const float w = trs->q[3];

    const float xx = x * x;
    const float yy = y * y;
    const float zz = z * z;
#if NT_SKELETAL_CHECKS
    for (int c = 0; c < 3; ++c) {
        NT_ASSERT(nt_skeletal_finite((double)trs->t[c]));
        NT_ASSERT(nt_skeletal_finite((double)trs->s[c]));
    }
    NT_ASSERT((xx + yy + zz + (w * w) - 1.0F) < 1e-3F && (1.0F - (xx + yy + zz + (w * w))) < 1e-3F);
#endif
    const float xy = x * y;
    const float xz = x * z;
    const float yz = y * z;
    const float wx = w * x;
    const float wy = w * y;
    const float wz = w * z;

    const float sx = trs->s[0];
    const float sy = trs->s[1];
    const float sz = trs->s[2];

    out->r[0][0] = (1.0F - (2.0F * (yy + zz))) * sx;
    out->r[0][1] = (2.0F * (xy - wz)) * sy;
    out->r[0][2] = (2.0F * (xz + wy)) * sz;
    out->r[0][3] = trs->t[0];

    out->r[1][0] = (2.0F * (xy + wz)) * sx;
    out->r[1][1] = (1.0F - (2.0F * (xx + zz))) * sy;
    out->r[1][2] = (2.0F * (yz - wx)) * sz;
    out->r[1][3] = trs->t[1];

    out->r[2][0] = (2.0F * (xz - wy)) * sx;
    out->r[2][1] = (2.0F * (yz + wx)) * sy;
    out->r[2][2] = (1.0F - (2.0F * (xx + yy))) * sz;
    out->r[2][3] = trs->t[2];
}

/* out = a*b, both read as affine 4x4 with the implicit row [0 0 0 1].
 * out must alias neither a nor b. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static inline void nt_skeletal_mat34_mul(const nt_skeletal_mat34_t *restrict a, const nt_skeletal_mat34_t *restrict b, nt_skeletal_mat34_t *restrict out) {
    NT_ASSERT(a != NULL);
    NT_ASSERT(b != NULL);
    NT_ASSERT(out != NULL);
    NT_ASSERT(out != a && out != b);

    for (int i = 0; i < 3; ++i) {
        const float a0 = a->r[i][0];
        const float a1 = a->r[i][1];
        const float a2 = a->r[i][2];
        out->r[i][0] = (a0 * b->r[0][0]) + (a1 * b->r[1][0]) + (a2 * b->r[2][0]);
        out->r[i][1] = (a0 * b->r[0][1]) + (a1 * b->r[1][1]) + (a2 * b->r[2][1]);
        out->r[i][2] = (a0 * b->r[0][2]) + (a1 * b->r[1][2]) + (a2 * b->r[2][2]);
        out->r[i][3] = (a0 * b->r[0][3]) + (a1 * b->r[1][3]) + (a2 * b->r[2][3]) + a->r[i][3];
    }
}

/* out = the top three rows of a cglm column-major mat4 (m[col*4 + row]).
 * m and out must not overlap. The plain float pointer avoids casting pose
 * buffers to aligned mat4*. */
void nt_skeletal_mat34_from_mat4(const float m[16], nt_skeletal_mat34_t *out);

/* Forward kinematics over [first, first + count): model[j] = model[parent[j]] *
 * mat34_from_trs(local[j]), roots take the local matrix unchanged.
 * count >= 1 and first + count <= joint_count are required.
 *
 * local and model are caller-owned, must not overlap, and model holds
 * joint_count entries even when the range is a subtree. A range that starts at
 * a root may span several roots; a range that starts inside a subtree must stay
 * inside it, so every in-range parent is either in the range or is
 * parent[first]. Precondition, not guarded because it is unverifiable: when
 * parent[first] != NT_SKELETAL_NO_PARENT, model[parent[first]] is already current. */
void nt_skeletal_fk(const nt_skeletal_skeleton_t *skel, const nt_skeletal_trs_t *restrict local, nt_skeletal_mat34_t *restrict model, uint16_t first, uint16_t count);

// #region skin
/*
 * A binding describes how one mesh's vertices attach to a skeleton: a palette of
 * joints the vertices address by palette index, and one inverse bind matrix per
 * palette entry taking mesh space to that joint's space at the bind pose. Mesh
 * space is the primitive's vertex space; the skinned mesh node's transform is
 * ignored, which is the glTF rule for a skinned primitive. Every
 * mesh exported from the same skin shares one binding, and a binding is only
 * valid with the skeleton whose rig_compat_id it carries.
 *
 * Model, inverse bind and palette matrices all use the nt_skeletal_mat34_t layout.
 */

/* Immutable borrowed view (same ownership contract as nt_skeletal_skeleton_t): the
 * owner built the arrays, keeps them alive and unchanged until it republishes
 * or destroys them, and kernels neither store nor free them. Both arrays are
 * non-NULL and hold palette_count entries. */
typedef struct {
    nt_hash64_t rig_compat_id;
    const uint16_t *remap;                   /* palette entry p -> skeleton joint */
    const nt_skeletal_mat34_t *inverse_bind; /* mesh space -> joint space at the bind pose, per palette entry */
    float reach;                             /* joint space: the farthest a bound vertex sits from its joint; a skeleton-space radius needs the chain stretch (skeletal spec, Bounds and culling) */
    float any_pose_radius;                   /* skeleton space: sphere for any joint rotation over the rest chain (skeletal spec, Bounds and culling) */
    uint16_t palette_count;
} nt_skin_binding_t;

/* out[p] = model[remap[p]] * inverse_bind[p] for p in [0, palette_count).
 *
 * model is the caller's model-pose buffer of model_count joints and out the
 * caller's palette buffer of capacity entries; out must not overlap model.
 * NT_ASSERT checks palette_count <= capacity, non-overlapping out/model, and
 * remap[p] < model_count independently of NT_SKELETAL_CHECKS.
 *
 * No rig-id argument: the game asserts binding/skeleton compatibility once when
 * it pairs them, not on every frame. */
void nt_skin_palette_build(const nt_skin_binding_t *binding, const nt_skeletal_mat34_t *restrict model, uint16_t model_count, nt_skeletal_mat34_t *restrict out, uint16_t capacity);
// #endregion

// #region clip
/*
 * A clip is an immutable borrowed view with the same ownership contract as
 * nt_skeletal_skeleton_t: the owner (a clip activator or a test fixture) built
 * the arrays, keeps them alive and unchanged until it republishes or destroys
 * them, and the kernels neither store nor free them. NANM sampled wire rows
 * decode once into these FP32 tables through nt_skeletal_clip_decode.
 *
 * base is the whole local pose the clip starts from: the rig's rest with every
 * constant channel written in. Sampled rows live in sample_count frame blocks
 * of 3*n_t + 4*n_q + 3*n_s floats each, block i at blocks + i * stride and laid
 * out as t rows [n_t][3], then q rows [n_q][4], then s rows [n_s][3]; row k
 * overwrites the component of joint t_joint[k] / q_joint[k] / s_joint[k]. One
 * interpolated sample therefore reads two adjacent blocks and nothing else,
 * instead of striding through the clip once per channel. blocks is NULL when
 * no channel is sampled; a builder invariant, not checked at activation, is
 * that no joint component has two rows.
 */
/* Rigid transform (translation + unit xyzw quaternion) for prepared root-motion
 * curves R(t) and extracted per-step deltas. */
typedef struct {
    float t[3];
    float q[4];
} nt_skeletal_rigid_t;

/* Authored clip event on [0, duration], sorted ascending by time. */
typedef struct {
    float time;  /* seconds in [0, duration] */
    uint32_t id; /* nt_hash32_str(name) */
} nt_skeletal_event_t;

#ifndef __cplusplus
_Static_assert(sizeof(nt_skeletal_rigid_t) == 28, "pose ABI: nt_skeletal_rigid_t is 28 bytes");
_Static_assert(_Alignof(nt_skeletal_rigid_t) == 4, "pose ABI: rigid alignment 4");
_Static_assert(sizeof(nt_skeletal_event_t) == 8, "pose ABI: nt_skeletal_event_t is 8 bytes");
_Static_assert(_Alignof(nt_skeletal_event_t) == 4, "pose ABI: event alignment 4");
#endif

/* Prepared root-motion curve view borrowed from a clip or motion bank.
 * samples == NULL (sample_count == 0) means no curve (retained or constant-identity).
 * Otherwise samples[0] = identity and samples[sample_count - 1] = C = R(duration). */
typedef struct {
    double duration;                    /* seconds, matches clip duration */
    const nt_skeletal_rigid_t *samples; /* sample_count entries on [0, duration], or NULL */
    uint32_t sample_count;              /* 0 = none, else >= 2 */
} nt_skeletal_root_motion_t;

#ifndef __cplusplus
_Static_assert(sizeof(nt_skeletal_root_motion_t) == (sizeof(void *) == 4U ? 16U : 24U), "pose ABI: nt_skeletal_root_motion_t has no dead trailing bytes");
#endif

typedef struct {
    nt_hash64_t rig_compat_id;     /* rig this clip plays on */
    double duration;               /* seconds, >= 0; > 0 when any row or root curve exists */
    const nt_skeletal_trs_t *base; /* joint_count entries */
    const float *blocks;           /* sample_count frame blocks, see above */
    const uint16_t *t_joint;       /* joint of sampled t row k */
    const uint16_t *q_joint;       /* joint of sampled q row k */
    const uint16_t *s_joint;       /* joint of sampled s row k */
    nt_skeletal_root_motion_t root_motion;
    const nt_skeletal_event_t *events; /* sorted ascending by time; NULL when event_count == 0 */
    /* The builder's three clip bounds (skeletal spec, Bounds and culling). */
    float r_joints;
    float r_root;
    float s_max;
    uint32_t sample_count;               /* samples on the uniform grid over [0, duration], >= 1; >= 2 when any row or root curve exists */
    uint16_t joint_count;                /* joints the clip and its poses address */
    uint16_t n_t, n_q, n_s, event_count; /* sampled rows per kind and event count */
} nt_skeletal_clip_t;

/* Grid interval holding time: index i and interpolant u in [0, 1] over
 * sample_count - 1 uniform intervals (inv_step = (sample_count - 1) / duration).
 * Times within 2^-20 of a grid point snap to u == 0 or u == 1; shared by
 * nt_skeletal_sample and nt_skeletal_bank_lookup so CPU and baked playback stay
 * phase-identical. */
static inline uint32_t nt_skeletal_grid_index(double time, double inv_step, uint32_t sample_count, float *out_u) {
    NT_ASSERT(sample_count >= 2U);
    NT_ASSERT(out_u != NULL);
    const uint32_t last = sample_count - 1U;

    double f = time * inv_step;
    NT_ASSERT(f >= 0.0);
    /* inv_step is a rounded quotient, so duration * inv_step can land a ulp
     * past the last sample; without the clamp u would extrapolate. */
    if (f > (double)last) {
        f = (double)last;
    }

    uint32_t i = (uint32_t)f; /* time >= 0, so truncation is the floor */
    if (i >= last) {
        i = last - 1U;
    }
    float u = (float)(f - (double)i);
    /* time * inv_step lands a ulp off an integer for most grid times of a
     * non-binary duration; the snap keeps those exact copies instead of lerps.
     * 2^-20 of one grid interval is far below any authored key spacing. */
    if (u < 0x1p-20F) {
        u = 0.0F;
    } else if (u > 1.0F - 0x1p-20F) {
        u = 1.0F;
    }
    *out_u = u;
    return i;
}

/* out[0, clip->joint_count) = the clip's local pose at time: a copy of base
 * with every sampled row interpolated on top. time is in [0, duration]
 * seconds; random seek and reverse need no cursor because the grid index is
 * computed, not stepped.
 *
 * Sampled T/S lerp and sampled Q take the shortest-path normalized lerp, and a
 * grid time reproduces its decoded block exactly. out is a caller-owned buffer
 * of joint_count entries that must not overlap base. */
void nt_skeletal_sample(const nt_skeletal_clip_t *clip, double time, nt_skeletal_trs_t *out);

/* Decodes a structurally validated NANM payload into caller-owned storage of
 * at least nt_anm_decoded_size(header) bytes, 4-aligned (both asserted) and
 * disjoint from the payload (not asserted); out borrows storage. Skeletal
 * spec, Runtime clip layout. */
void nt_skeletal_clip_decode(const uint8_t *payload, void *storage, size_t storage_size, nt_skeletal_clip_t *out);
// #endregion

// #region composition
/*
 * Stateless kernels over local poses of joint_count entries; the game chains
 * them in any order. Per-joint factors are float arrays of joint_count
 * entries, or NULL for 1. Ranges are always asserted; NT_SKELETAL_CHECKS adds
 * finite weights, finite T/S and unit quaternions of the blended poses.
 */

/* One input of nt_skeletal_mix. Its influence on joint j is
 * gain * weights[j]; a zero influence reads nothing from the pose. */
typedef struct {
    const nt_skeletal_trs_t *pose; /* joint_count entries */
    const float *weights;          /* joint_count entries >= 0, or NULL for 1 */
    float gain;                    /* 0 or in [2^-60, 2^60] */
} nt_skeletal_mix_input_t;

/* Normalized N-way mix. Per joint with influences w_t and W = sum w_t: W == 0
 * copies defaults[j]; otherwise T/S = sum (w_t / W) * x_t and the rotation is
 * the normalized sum of w_t * q_t, each sign-aligned against the running sum
 * in supplied order, so input order is part of the result. Any non-zero
 * influence counts in full and is a normal float; T/S sums stay in float
 * range. input_count may be 0 (inputs may then be NULL); out overlaps neither
 * defaults nor any input pose. */
void nt_skeletal_mix(const nt_skeletal_mix_input_t *inputs, uint32_t input_count, const nt_skeletal_trs_t *defaults, uint16_t joint_count, nt_skeletal_trs_t *restrict out);

/* out[j] = base[j] blended toward top[j] by a = alpha * mask[j]: T/S lerp, Q
 * shortest-path normalized lerp. a == 0 copies base and a == 1 copies top bit
 * for bit, so a joint the mask leaves out keeps base exactly. alpha and
 * mask[j] are in [0, 1]. out may be base itself; any other overlap of out with base or top is
 * a precondition violation. */
void nt_skeletal_override(const nt_skeletal_trs_t *base, const nt_skeletal_trs_t *top, const float *mask, float alpha, uint16_t joint_count, nt_skeletal_trs_t *out);
// #endregion

// #region clock
/* Prepared playback time span produced by nt_skeletal_advance_span.
 * Unwrapped start is prev; unwrapped end is cycles * duration + cur. */
typedef struct {
    double prev;     /* [0, duration] ([0, duration) when looping && duration > 0) */
    double cur;      /* [0, duration] ([0, duration) when looping && duration > 0) */
    double duration; /* seconds, >= 0 */
    int64_t cycles;  /* signed cycle crossings k (0 when !looping or duration == 0) */
    bool looping;
} nt_skeletal_time_span_t;

/* Advances playback time by delta (typically speed * dt, may be negative) and
 * records the unwrapped time span and signed cycle crossings k. duration == 0
 * returns an empty zero span. For duration > 0, asserts time in [0, duration],
 * finite delta, and a wrapped cycle count |cycles| < 2^51 (exact double integer
 * range). Looping normalizes time == duration to 0 before stepping; sub-ulp
 * reverse steps from 0 that round cur to duration resolve to a stationary empty
 * span rather than inventing a full reverse cycle. */
nt_skeletal_time_span_t nt_skeletal_advance_span(double time, double duration, double delta, bool looping);

/* Convenience clock returning nt_skeletal_advance_span(time, duration, delta, looping).cur
 * for callers that do not consume root motion or events. */
double nt_skeletal_advance_time(double time, double duration, double delta, bool looping);
// #endregion

// #region motion and events
/*
 * Root-motion, event consumers, and CPU motion banks (nt_skeletal_motion.c,
 * separate TU inside nt_skeletal so non-LTO builds that omit motion/events link
 * zero bytes of this code). Pure, stateless, zero heap, no callbacks.
 */

/* Evaluates R(time) at time in [0, rm->duration] with exact copies at grid
 * samples and T lerp + shortest-path Q nlerp between them. Returns identity
 * when rm == NULL or rm->samples == NULL. */
nt_skeletal_rigid_t nt_skeletal_root_motion_sample(const nt_skeletal_root_motion_t *rm, double time);

/* Local-frame SE(3) root-motion delta over span: inverse(R(prev)) * C^k * R(cur),
 * where C = rm->samples[rm->sample_count - 1]. Returns exact identity when
 * rm == NULL, rm->samples == NULL, or the span is empty (prev == cur && cycles == 0);
 * asserts rm->sample_count >= 2 and rm->duration > 0 for non-NULL samples, and
 * span->duration == rm->duration when the span is non-empty. */
nt_skeletal_rigid_t nt_skeletal_root_motion_delta(const nt_skeletal_root_motion_t *rm, const nt_skeletal_time_span_t *span);

/* One crossed event yielded by nt_skeletal_events_next. */
typedef struct {
    uint32_t id;
    uint32_t index;        /* index into the source events[] array */
    int64_t cycle;         /* unwrapped cycle where this event fired */
    double unwrapped_time; /* cycle * duration + (double)events[index].time */
} nt_skeletal_event_hit_t;

/* Stack-allocated pull iterator over a clip or motion bank's sorted event array.
 * Borrows `events` for the lifetime of iteration; caller frees nothing. */
typedef struct {
    const nt_skeletal_event_t *events;
    nt_skeletal_time_span_t span;
    int64_t cycle;
    int64_t end_cycle;
    uint32_t event_count;
    uint32_t seam_start;
    uint32_t start_bound;
    uint32_t end_bound;
    uint32_t cursor;
    uint32_t slice_end;
    int8_t dir; /* +1 forward, -1 reverse, 0 done */
} nt_skeletal_event_iter_t;

/* Begins traversing sorted events across span: forward (prev, cur], reverse
 * [cur, prev) on the unwrapped timeline u = cycle * duration + time. Every
 * authored event fires once per wrap seam without duplication across adjacent
 * frames or turnaround (e == 0 at cycle*D, e == duration at (cycle+1)*D with
 * hit.cycle = cycle); non-looping evaluates cycle 0 only. events may be NULL
 * when event_count == 0. */
nt_skeletal_event_iter_t nt_skeletal_events_begin(const nt_skeletal_event_t *events, uint32_t event_count, const nt_skeletal_time_span_t *span);

/* Advances the iterator and writes the next hit to out_hit in chronological
 * traversal order (ascending forward, descending reverse). Returns false when
 * no hits remain. */
bool nt_skeletal_events_next(nt_skeletal_event_iter_t *iter, nt_skeletal_event_hit_t *out_hit);

/* One clip's copied root-motion curve and sorted event table inside a motion bank. */
typedef struct {
    nt_skeletal_root_motion_t root_motion; /* samples == NULL when the clip has no root curve */
    const nt_skeletal_event_t *events;     /* NULL when event_count == 0 */
    uint16_t event_count;
} nt_skeletal_motion_clip_t;

/* Non-owning view into caller-provided storage built by nt_skeletal_motion_bank_build.
 * Holds zero heap ownership and zero GPU state: one motion bank can serve multiple
 * GPU skin banks (e.g. body + clothes) and survives CPU clip unload and context loss. */
typedef struct {
    const nt_skeletal_motion_clip_t *clips; /* [clip_count] inside caller storage */
    uint32_t clip_count;
} nt_skeletal_motion_bank_t;

/* Exact caller storage size in bytes required by nt_skeletal_motion_bank_build
 * for clips[0..clip_count). Asserts clips != NULL, clip_count >= 1, valid clip
 * root_motion/event invariants, and total size <= SIZE_MAX. */
size_t nt_skeletal_motion_bank_size(const nt_skeletal_clip_t *const *clips, uint32_t clip_count);

/* Deep-copies root_motion samples and events from clips[0..clip_count) into
 * caller-owned storage (aligned to _Alignof(nt_skeletal_motion_clip_t), size >=
 * nt_skeletal_motion_bank_size(clips, clip_count), disjoint from every source
 * root_motion.samples and events array) and writes the view to *out. Borrows
 * clips only during this call; caller owns and frees storage. */
void nt_skeletal_motion_bank_build(const nt_skeletal_clip_t *const *clips, uint32_t clip_count, void *storage, size_t storage_size, nt_skeletal_motion_bank_t *out);
// #endregion

/* rig_compat_id of the skeleton: streaming hash64 over the canonical
 * little-endian byte schema (tag "NRIG", schema version, convention id, joint
 * count, then per joint in index order the stable id, the parent index and the
 * rest TRS as canonical binary32). Zero heap, fixed 46 B stack buffer.
 * Activation/build time only, never a frame operation. Ignores
 * skel->rig_compat_id, which is the output slot this value fills. */
nt_hash64_t nt_skeletal_rig_compat_id(const nt_skeletal_skeleton_t *skel);

#endif /* NT_SKELETAL_H */
