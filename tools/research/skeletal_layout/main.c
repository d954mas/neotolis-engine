/* AoS40 uses the public mix and FK calls and their configured checks; the
 * other layouts use local kernels. Workload, method and measurements: RESULTS.md. */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include "hash/nt_hash.h"
#include "nt_pack_format.h"
#include "nt_skeletal_format.h"
#include "skeletal/nt_skeletal.h"

#define MAX_JOINTS 100U
#define MAX_CHARS 1000U
#define MAX_TRACKS 4U
#define BENCH_REPS 5
#define REAL_REPS 21
#define REAL_CLIP_SAMPLES 61U
/* Three stages at ~16.7 ms each keep a measured (config, layout) near 50 ms. */
#define STAGE_SECONDS 0.0167
#define REAL_STAGE_SECONDS 0.008
#define RIG_SEED 0x9E3779B97F4A7C15ULL

// #region timing
static double get_time_sec(void) {
#ifdef _WIN32
    LARGE_INTEGER freq;
    LARGE_INTEGER count;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&count);
    return (double)count.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ((double)ts.tv_nsec * 1e-9);
#endif
}
// #endregion

// #region layouts and storage
typedef struct {
    _Alignas(16) float t[4];
    float q[4];
    float s[4];
} pose48_t;

_Static_assert(sizeof(pose48_t) == 48, "padded AoS candidate is 48 bytes");
_Static_assert(_Alignof(pose48_t) == 16, "padded AoS candidate is 16-byte aligned");

/* Ten channel planes. Passed as const: the struct is a borrowed set of plane
 * pointers, the planes themselves are what the kernels write. */
typedef struct {
    float *tx;
    float *ty;
    float *tz;
    float *qx;
    float *qy;
    float *qz;
    float *qw;
    float *sx;
    float *sy;
    float *sz;
} soa_pose_t;

typedef enum { LAYOUT_AOS40 = 0, LAYOUT_AOS48 = 1, LAYOUT_SOA = 2, LAYOUT_COUNT = 3 } layout_t;

typedef struct {
    uint16_t parent[MAX_JOINTS];
    uint16_t subtree_end[MAX_JOINTS];
    uint32_t joint_id[MAX_JOINTS];
    nt_skeletal_trs_t rest[MAX_JOINTS];
    nt_skeletal_skeleton_t view;
} rig_t;

typedef struct {
    nt_skeletal_trs_t *key40; /* 2 * MAX_TRACKS * MAX_JOINTS */
    pose48_t *key48;
    soa_pose_t key_soa;
    nt_skeletal_trs_t *trk40; /* MAX_TRACKS * MAX_CHARS * MAX_JOINTS */
    pose48_t *trk48;
    soa_pose_t trk_soa;
    nt_skeletal_trs_t *mix40; /* MAX_CHARS * MAX_JOINTS */
    pose48_t *mix48;
    soa_pose_t mix_soa;
    nt_skeletal_mat34_t *model[LAYOUT_COUNT]; /* MAX_CHARS * MAX_JOINTS */
    float gain[MAX_TRACKS];
    float phase[MAX_TRACKS];
    float step[MAX_TRACKS];
} bench_t;

static const char *layout_name(layout_t layout) {
    switch (layout) {
    case LAYOUT_AOS40:
        return "AoS 40 B";
    case LAYOUT_AOS48:
        return "AoS 48 B";
    case LAYOUT_SOA:
        return "SoA 10ch";
    default:
        return "?";
    }
}

static void *xmalloc(size_t bytes) {
    void *p = malloc(bytes);
    if (p == NULL) {
        (void)fprintf(stderr, "skeletal_layout: out of memory (%zu bytes)\n", bytes);
        abort();
    }
    return p;
}

static void soa_alloc(soa_pose_t *s, size_t count) {
    const size_t bytes = count * sizeof(float);
    s->tx = (float *)xmalloc(bytes);
    s->ty = (float *)xmalloc(bytes);
    s->tz = (float *)xmalloc(bytes);
    s->qx = (float *)xmalloc(bytes);
    s->qy = (float *)xmalloc(bytes);
    s->qz = (float *)xmalloc(bytes);
    s->qw = (float *)xmalloc(bytes);
    s->sx = (float *)xmalloc(bytes);
    s->sy = (float *)xmalloc(bytes);
    s->sz = (float *)xmalloc(bytes);
}

static void soa_free(const soa_pose_t *s) {
    free(s->tx);
    free(s->ty);
    free(s->tz);
    free(s->qx);
    free(s->qy);
    free(s->qz);
    free(s->qw);
    free(s->sx);
    free(s->sy);
    free(s->sz);
}

static void bench_alloc(bench_t *b) {
    const size_t keys = (size_t)2U * MAX_TRACKS * MAX_JOINTS;
    const size_t tracks = (size_t)MAX_TRACKS * MAX_CHARS * MAX_JOINTS;
    const size_t poses = (size_t)MAX_CHARS * MAX_JOINTS;

    b->key40 = (nt_skeletal_trs_t *)xmalloc(keys * sizeof(nt_skeletal_trs_t));
    b->key48 = (pose48_t *)xmalloc(keys * sizeof(pose48_t));
    soa_alloc(&b->key_soa, keys);
    b->trk40 = (nt_skeletal_trs_t *)xmalloc(tracks * sizeof(nt_skeletal_trs_t));
    b->trk48 = (pose48_t *)xmalloc(tracks * sizeof(pose48_t));
    soa_alloc(&b->trk_soa, tracks);
    b->mix40 = (nt_skeletal_trs_t *)xmalloc(poses * sizeof(nt_skeletal_trs_t));
    b->mix48 = (pose48_t *)xmalloc(poses * sizeof(pose48_t));
    soa_alloc(&b->mix_soa, poses);
    for (int l = 0; l < LAYOUT_COUNT; ++l) {
        b->model[l] = (nt_skeletal_mat34_t *)xmalloc(poses * sizeof(nt_skeletal_mat34_t));
    }
    for (uint32_t t = 0; t < MAX_TRACKS; ++t) {
        b->gain[t] = 1.0F / (float)(t + 1U);
        b->phase[t] = 0.1F * (float)t;
        b->step[t] = 0.013F * (float)(t + 1U);
    }
}

static void bench_free(const bench_t *b) {
    free(b->key40);
    free(b->key48);
    soa_free(&b->key_soa);
    free(b->trk40);
    free(b->trk48);
    soa_free(&b->trk_soa);
    free(b->mix40);
    free(b->mix48);
    soa_free(&b->mix_soa);
    for (int l = 0; l < LAYOUT_COUNT; ++l) {
        free(b->model[l]);
    }
}
// #endregion

// #region deterministic data
static uint32_t lcg_next(uint64_t *s) {
    *s = (*s * 6364136223846793005ULL) + 1442695040888963407ULL;
    return (uint32_t)(*s >> 33U);
}

static float lcg_signed(uint64_t *s) { return ((float)lcg_next(s) / 1073741824.0F) - 1.0F; }

static void random_trs(uint64_t *s, nt_skeletal_trs_t *out) {
    for (int i = 0; i < 3; ++i) {
        out->t[i] = lcg_signed(s) * 0.5F;
        out->s[i] = 0.75F + (lcg_signed(s) * 0.25F);
    }
    float n2 = 0.0F;
    for (int i = 0; i < 4; ++i) {
        out->q[i] = lcg_signed(s);
        n2 += out->q[i] * out->q[i];
    }
    if (n2 < 1e-6F) {
        out->q[0] = 0.0F;
        out->q[1] = 0.0F;
        out->q[2] = 0.0F;
        out->q[3] = 1.0F;
        return;
    }
    const float inv = 1.0F / sqrtf(n2);
    for (int i = 0; i < 4; ++i) {
        out->q[i] *= inv;
    }
}

static void pose48_store(pose48_t *p, const nt_skeletal_trs_t *v) {
    for (int i = 0; i < 3; ++i) {
        p->t[i] = v->t[i];
        p->s[i] = v->s[i];
    }
    p->t[3] = 0.0F;
    p->s[3] = 0.0F;
    for (int i = 0; i < 4; ++i) {
        p->q[i] = v->q[i];
    }
}

static void soa_store(const soa_pose_t *s, size_t i, const nt_skeletal_trs_t *v) {
    s->tx[i] = v->t[0];
    s->ty[i] = v->t[1];
    s->tz[i] = v->t[2];
    s->qx[i] = v->q[0];
    s->qy[i] = v->q[1];
    s->qz[i] = v->q[2];
    s->qw[i] = v->q[3];
    s->sx[i] = v->s[0];
    s->sy[i] = v->s[1];
    s->sz[i] = v->s[2];
}

/* Raw tree: 80 % of joints continue the chain, the rest branch off a random
 * earlier joint. parent[j] < j holds, contiguous subtrees do not -- rig_preorder
 * relabels the result so nt_skeletal_fk's preorder precondition holds. */
static void rig_gen_parents(uint16_t *raw_parent, uint16_t joint_count, uint64_t *s) {
    raw_parent[0] = NT_SKELETAL_NO_PARENT;
    for (uint16_t j = 1; j < joint_count; ++j) {
        if ((lcg_next(s) % 100U) < 80U) {
            raw_parent[j] = (uint16_t)(j - 1U);
        } else {
            raw_parent[j] = (uint16_t)(lcg_next(s) % (uint32_t)j);
        }
    }
}

/* CSR child lists in ascending child order (deterministic). */
static void rig_build_children(const uint16_t *raw_parent, uint16_t joint_count, uint16_t *start, uint16_t *list) {
    for (uint16_t j = 0; j <= joint_count; ++j) {
        start[j] = 0U;
    }
    for (uint16_t j = 1; j < joint_count; ++j) {
        start[raw_parent[j] + 1U] = (uint16_t)(start[raw_parent[j] + 1U] + 1U);
    }
    for (uint16_t j = 1; j <= joint_count; ++j) {
        start[j] = (uint16_t)(start[j] + start[j - 1U]);
    }
    uint16_t fill[MAX_JOINTS];
    for (uint16_t j = 0; j < joint_count; ++j) {
        fill[j] = start[j];
    }
    for (uint16_t j = 1; j < joint_count; ++j) {
        const uint16_t p = raw_parent[j];
        list[fill[p]] = j;
        fill[p] = (uint16_t)(fill[p] + 1U);
    }
}

/* Iterative preorder DFS from the single root; writes new_index/order and the
 * subtree_end of each relabelled joint. */
static void rig_preorder(const uint16_t *start, const uint16_t *list, uint16_t *new_index, uint16_t *order, uint16_t *subtree_end) {
    uint16_t stack_node[MAX_JOINTS];
    uint16_t stack_next[MAX_JOINTS];
    uint16_t visited = 0U;
    uint16_t sp = 0U;

    new_index[0] = visited;
    order[visited] = 0U;
    visited = (uint16_t)(visited + 1U);
    stack_node[sp] = 0U;
    stack_next[sp] = start[0];
    sp = (uint16_t)(sp + 1U);

    while (sp > 0U) {
        const uint16_t top = (uint16_t)(sp - 1U);
        const uint16_t node = stack_node[top];
        if (stack_next[top] < start[node + 1U]) {
            const uint16_t child = list[stack_next[top]];
            stack_next[top] = (uint16_t)(stack_next[top] + 1U);
            new_index[child] = visited;
            order[visited] = child;
            visited = (uint16_t)(visited + 1U);
            stack_node[sp] = child;
            stack_next[sp] = start[child];
            sp = (uint16_t)(sp + 1U);
        } else {
            subtree_end[new_index[node]] = visited;
            sp = (uint16_t)(sp - 1U);
        }
    }
}

static void rig_build(rig_t *rig, uint16_t joint_count, uint64_t seed) {
    uint16_t raw_parent[MAX_JOINTS];
    uint16_t start[MAX_JOINTS + 1U];
    uint16_t list[MAX_JOINTS];
    /* Zero-initialized: the relabelling is a DFS the analyzer cannot follow. */
    uint16_t new_index[MAX_JOINTS] = {0};
    uint16_t order[MAX_JOINTS] = {0};
    uint64_t s = seed;

    rig_gen_parents(raw_parent, joint_count, &s);
    rig_build_children(raw_parent, joint_count, start, list);
    rig_preorder(start, list, new_index, order, rig->subtree_end);

    for (uint16_t j = 0; j < joint_count; ++j) {
        const uint16_t raw = order[j];
        rig->parent[j] = (raw_parent[raw] == NT_SKELETAL_NO_PARENT) ? NT_SKELETAL_NO_PARENT : new_index[raw_parent[raw]];
        rig->joint_id[j] = (uint32_t)j + 1U;
        random_trs(&s, &rig->rest[j]);
    }
    memset(&rig->view.rig_compat_id, 0, sizeof(rig->view.rig_compat_id));
    rig->view.parent = rig->parent;
    rig->view.subtree_end = rig->subtree_end;
    rig->view.joint_id = rig->joint_id;
    rig->view.rest = rig->rest;
    rig->view.joint_count = joint_count;
}

static void keys_init(const bench_t *b, uint16_t joints, uint16_t tracks, uint64_t seed) {
    uint64_t s = seed;
    const size_t count = (size_t)2U * tracks * joints;
    for (size_t i = 0; i < count; ++i) {
        nt_skeletal_trs_t v;
        random_trs(&s, &v);
        b->key40[i] = v;
        pose48_store(&b->key48[i], &v);
        soa_store(&b->key_soa, i, &v);
    }
}
// #endregion

// #region shared arithmetic
static float wrap01(float x) { return x - floorf(x); }

/* Two-key sample: lerp on T and S, shortest-path nlerp on Q. */
static void lerp_parts(const float ta[3], const float qa[4], const float sa[3], const float tb[3], const float qb[4], const float sb[3], float alpha, float out_t[3], float out_q[4], float out_s[3]) {
    for (int i = 0; i < 3; ++i) {
        out_t[i] = ta[i] + (alpha * (tb[i] - ta[i]));
        out_s[i] = sa[i] + (alpha * (sb[i] - sa[i]));
    }
    float dot = 0.0F;
    for (int i = 0; i < 4; ++i) {
        dot += qa[i] * qb[i];
    }
    const float sgn = (dot < 0.0F) ? -1.0F : 1.0F;
    float acc[4];
    float n2 = 0.0F;
    for (int i = 0; i < 4; ++i) {
        acc[i] = qa[i] + (alpha * ((sgn * qb[i]) - qa[i]));
        n2 += acc[i] * acc[i];
    }
    const float inv = 1.0F / sqrtf(n2);
    for (int i = 0; i < 4; ++i) {
        out_q[i] = acc[i] * inv;
    }
}

typedef struct {
    float acc_t[3];
    float acc_s[3];
    float acc_q[4];
    float w_sum;
    int count;
} mix_acc_t;

/* Largest-magnitude component positive, tie order x, y, z, w (spec 7.3). */
static void quat_canonicalize(const float q[4], float out[4]) {
    int best = 0;
    float best_abs = fabsf(q[0]);
    for (int i = 1; i < 4; ++i) {
        const float a = fabsf(q[i]);
        if (a > best_abs) {
            best_abs = a;
            best = i;
        }
    }
    const float sgn = (q[best] < 0.0F) ? -1.0F : 1.0F;
    for (int i = 0; i < 4; ++i) {
        out[i] = q[i] * sgn;
    }
}

static void mix_begin(mix_acc_t *m) { memset(m, 0, sizeof(*m)); }

/* Running accumulator per spec 7.3: seed canonicalized, later inputs sign-
 * flipped so dot >= 0, one normalize per joint in mix_finish. */
static void mix_add(mix_acc_t *m, const float t[3], const float q[4], const float s[3], float w) {
    m->w_sum += w;
    for (int i = 0; i < 3; ++i) {
        m->acc_t[i] += w * t[i];
        m->acc_s[i] += w * s[i];
    }
    if (m->count == 0) {
        float c[4];
        quat_canonicalize(q, c);
        for (int i = 0; i < 4; ++i) {
            m->acc_q[i] = w * c[i];
        }
    } else {
        float dot = 0.0F;
        for (int i = 0; i < 4; ++i) {
            dot += m->acc_q[i] * q[i];
        }
        const float sw = (dot < 0.0F) ? -w : w;
        for (int i = 0; i < 4; ++i) {
            m->acc_q[i] += sw * q[i];
        }
    }
    m->count += 1;
}

static void mix_finish(const mix_acc_t *m, const nt_skeletal_trs_t *def, float out_t[3], float out_q[4], float out_s[3]) {
    if (m->w_sum <= 0.0F) {
        for (int i = 0; i < 3; ++i) {
            out_t[i] = def->t[i];
            out_s[i] = def->s[i];
        }
        for (int i = 0; i < 4; ++i) {
            out_q[i] = def->q[i];
        }
        return;
    }
    const float inv_w = 1.0F / m->w_sum;
    for (int i = 0; i < 3; ++i) {
        out_t[i] = m->acc_t[i] * inv_w;
        out_s[i] = m->acc_s[i] * inv_w;
    }
    float n2 = 0.0F;
    for (int i = 0; i < 4; ++i) {
        n2 += m->acc_q[i] * m->acc_q[i];
    }
    const float inv_n = 1.0F / sqrtf(n2);
    for (int i = 0; i < 4; ++i) {
        out_q[i] = m->acc_q[i] * inv_n;
    }
}

/* Same expressions as nt_skeletal_mat34_from_trs, reading loose parts. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void mat34_from_parts(const float t[3], const float q[4], const float s[3], nt_skeletal_mat34_t *out) {
    const float x = q[0];
    const float y = q[1];
    const float z = q[2];
    const float w = q[3];

    const float xx = x * x;
    const float yy = y * y;
    const float zz = z * z;
    const float xy = x * y;
    const float xz = x * z;
    const float yz = y * z;
    const float wx = w * x;
    const float wy = w * y;
    const float wz = w * z;

    const float sx = s[0];
    const float sy = s[1];
    const float sz = s[2];

    out->r[0][0] = (1.0F - (2.0F * (yy + zz))) * sx;
    out->r[0][1] = (2.0F * (xy - wz)) * sy;
    out->r[0][2] = (2.0F * (xz + wy)) * sz;
    out->r[0][3] = t[0];

    out->r[1][0] = (2.0F * (xy + wz)) * sx;
    out->r[1][1] = (1.0F - (2.0F * (xx + zz))) * sy;
    out->r[1][2] = (2.0F * (yz - wx)) * sz;
    out->r[1][3] = t[1];

    out->r[2][0] = (2.0F * (xz - wy)) * sx;
    out->r[2][1] = (2.0F * (yz + wx)) * sy;
    out->r[2][2] = (1.0F - (2.0F * (xx + yy))) * sz;
    out->r[2][3] = t[2];
}
// #endregion

// #region sample stage
static void stage_sample_aos40(const bench_t *b, uint32_t chars_n, uint16_t joints, uint16_t tracks, uint32_t frame) {
    for (uint16_t t = 0; t < tracks; ++t) {
        const nt_skeletal_trs_t *ka = &b->key40[(size_t)2U * t * joints];
        const nt_skeletal_trs_t *kb = &ka[joints];
        const float phase = b->phase[t] + ((float)frame * b->step[t]);
        for (uint32_t c = 0; c < chars_n; ++c) {
            const float alpha = wrap01(phase + ((float)c * 1e-4F));
            nt_skeletal_trs_t *out = &b->trk40[(((size_t)t * chars_n) + c) * joints];
            for (uint16_t j = 0; j < joints; ++j) {
                lerp_parts(ka[j].t, ka[j].q, ka[j].s, kb[j].t, kb[j].q, kb[j].s, alpha, out[j].t, out[j].q, out[j].s);
            }
        }
    }
}

static void stage_sample_aos48(const bench_t *b, uint32_t chars_n, uint16_t joints, uint16_t tracks, uint32_t frame) {
    for (uint16_t t = 0; t < tracks; ++t) {
        const pose48_t *ka = &b->key48[(size_t)2U * t * joints];
        const pose48_t *kb = &ka[joints];
        const float phase = b->phase[t] + ((float)frame * b->step[t]);
        for (uint32_t c = 0; c < chars_n; ++c) {
            const float alpha = wrap01(phase + ((float)c * 1e-4F));
            pose48_t *out = &b->trk48[(((size_t)t * chars_n) + c) * joints];
            for (uint16_t j = 0; j < joints; ++j) {
                lerp_parts(ka[j].t, ka[j].q, ka[j].s, kb[j].t, kb[j].q, kb[j].s, alpha, out[j].t, out[j].q, out[j].s);
            }
        }
    }
}

static void soa_load(const soa_pose_t *s, size_t i, float t[3], float q[4], float sc[3]) {
    t[0] = s->tx[i];
    t[1] = s->ty[i];
    t[2] = s->tz[i];
    q[0] = s->qx[i];
    q[1] = s->qy[i];
    q[2] = s->qz[i];
    q[3] = s->qw[i];
    sc[0] = s->sx[i];
    sc[1] = s->sy[i];
    sc[2] = s->sz[i];
}

static void soa_write(const soa_pose_t *s, size_t i, const float t[3], const float q[4], const float sc[3]) {
    s->tx[i] = t[0];
    s->ty[i] = t[1];
    s->tz[i] = t[2];
    s->qx[i] = q[0];
    s->qy[i] = q[1];
    s->qz[i] = q[2];
    s->qw[i] = q[3];
    s->sx[i] = sc[0];
    s->sy[i] = sc[1];
    s->sz[i] = sc[2];
}

static void stage_sample_soa(const bench_t *b, uint32_t chars_n, uint16_t joints, uint16_t tracks, uint32_t frame) {
    for (uint16_t t = 0; t < tracks; ++t) {
        const size_t base_a = (size_t)2U * t * joints;
        const size_t base_b = base_a + joints;
        const float phase = b->phase[t] + ((float)frame * b->step[t]);
        for (uint32_t c = 0; c < chars_n; ++c) {
            const float alpha = wrap01(phase + ((float)c * 1e-4F));
            const size_t base_o = (((size_t)t * chars_n) + c) * joints;
            for (uint16_t j = 0; j < joints; ++j) {
                float ta[3];
                float qa[4];
                float sa[3];
                float tb[3];
                float qb[4];
                float sb[3];
                float ot[3];
                float oq[4];
                float os[3];
                soa_load(&b->key_soa, base_a + j, ta, qa, sa);
                soa_load(&b->key_soa, base_b + j, tb, qb, sb);
                lerp_parts(ta, qa, sa, tb, qb, sb, alpha, ot, oq, os);
                soa_write(&b->trk_soa, base_o + j, ot, oq, os);
            }
        }
    }
}
// #endregion

// #region mix stage
static void stage_mix_aos40(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks) {
    const uint16_t joints = skel->joint_count;
    for (uint32_t c = 0; c < chars_n; ++c) {
        nt_skeletal_mix_input_t inputs[MAX_TRACKS];
        for (uint16_t t = 0; t < tracks; ++t) {
            inputs[t] = (nt_skeletal_mix_input_t){&b->trk40[(((size_t)t * chars_n) + c) * joints], NULL, b->gain[t]};
        }
        nt_skeletal_mix(inputs, tracks, skel->rest, joints, &b->mix40[(size_t)c * joints]);
    }
}

static void stage_mix_aos48(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks) {
    const uint16_t joints = skel->joint_count;
    for (uint32_t c = 0; c < chars_n; ++c) {
        pose48_t *out = &b->mix48[(size_t)c * joints];
        for (uint16_t j = 0; j < joints; ++j) {
            mix_acc_t m;
            mix_begin(&m);
            for (uint16_t t = 0; t < tracks; ++t) {
                const pose48_t *in = &b->trk48[((((size_t)t * chars_n) + c) * joints) + j];
                mix_add(&m, in->t, in->q, in->s, b->gain[t]);
            }
            mix_finish(&m, &skel->rest[j], out[j].t, out[j].q, out[j].s);
        }
    }
}

static void stage_mix_soa(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks) {
    const uint16_t joints = skel->joint_count;
    for (uint32_t c = 0; c < chars_n; ++c) {
        const size_t base_o = (size_t)c * joints;
        for (uint16_t j = 0; j < joints; ++j) {
            mix_acc_t m;
            mix_begin(&m);
            for (uint16_t t = 0; t < tracks; ++t) {
                float it[3];
                float iq[4];
                float is[3];
                soa_load(&b->trk_soa, (((((size_t)t * chars_n) + c) * joints) + j), it, iq, is);
                mix_add(&m, it, iq, is, b->gain[t]);
            }
            float ot[3];
            float oq[4];
            float os[3];
            mix_finish(&m, &skel->rest[j], ot, oq, os);
            soa_write(&b->mix_soa, base_o + j, ot, oq, os);
        }
    }
}
// #endregion

// #region FK stage
static void fk_aos48(const nt_skeletal_skeleton_t *skel, const pose48_t *local, nt_skeletal_mat34_t *model) {
    for (uint16_t j = 0; j < skel->joint_count; ++j) {
        nt_skeletal_mat34_t l;
        mat34_from_parts(local[j].t, local[j].q, local[j].s, &l);
        const uint16_t p = skel->parent[j];
        if (p == NT_SKELETAL_NO_PARENT) {
            model[j] = l;
        } else {
            nt_skeletal_mat34_mul(&model[p], &l, &model[j]);
        }
    }
}

static void fk_soa(const nt_skeletal_skeleton_t *skel, const soa_pose_t *local, size_t base, nt_skeletal_mat34_t *model) {
    for (uint16_t j = 0; j < skel->joint_count; ++j) {
        float t[3];
        float q[4];
        float s[3];
        soa_load(local, base + j, t, q, s);
        nt_skeletal_mat34_t l;
        mat34_from_parts(t, q, s, &l);
        const uint16_t p = skel->parent[j];
        if (p == NT_SKELETAL_NO_PARENT) {
            model[j] = l;
        } else {
            nt_skeletal_mat34_mul(&model[p], &l, &model[j]);
        }
    }
}
// #endregion

// #region stage dispatch
static void run_sample(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks, layout_t layout, uint32_t frame) {
    switch (layout) {
    case LAYOUT_AOS40:
        stage_sample_aos40(b, chars_n, skel->joint_count, tracks, frame);
        break;
    case LAYOUT_AOS48:
        stage_sample_aos48(b, chars_n, skel->joint_count, tracks, frame);
        break;
    case LAYOUT_SOA:
        stage_sample_soa(b, chars_n, skel->joint_count, tracks, frame);
        break;
    default:
        break;
    }
}

static void run_mix(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks, layout_t layout) {
    switch (layout) {
    case LAYOUT_AOS40:
        stage_mix_aos40(b, skel, chars_n, tracks);
        break;
    case LAYOUT_AOS48:
        stage_mix_aos48(b, skel, chars_n, tracks);
        break;
    case LAYOUT_SOA:
        stage_mix_soa(b, skel, chars_n, tracks);
        break;
    default:
        break;
    }
}

static void run_fk(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, layout_t layout) {
    const uint16_t joints = skel->joint_count;
    switch (layout) {
    case LAYOUT_AOS40:
        for (uint32_t c = 0; c < chars_n; ++c) {
            const size_t base = (size_t)c * joints;
            nt_skeletal_fk(skel, &b->mix40[base], &b->model[LAYOUT_AOS40][base], 0U, joints);
        }
        break;
    case LAYOUT_AOS48:
        for (uint32_t c = 0; c < chars_n; ++c) {
            const size_t base = (size_t)c * joints;
            fk_aos48(skel, &b->mix48[base], &b->model[LAYOUT_AOS48][base]);
        }
        break;
    case LAYOUT_SOA:
        for (uint32_t c = 0; c < chars_n; ++c) {
            const size_t base = (size_t)c * joints;
            fk_soa(skel, &b->mix_soa, base, &b->model[LAYOUT_SOA][base]);
        }
        break;
    default:
        break;
    }
}

static void run_frame(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks, layout_t layout, uint32_t frame) {
    run_sample(b, skel, chars_n, tracks, layout, frame);
    run_mix(b, skel, chars_n, tracks, layout);
    run_fk(b, skel, chars_n, layout);
}
// #endregion

// #region cross-layout check
static int verify_layouts(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint16_t tracks) {
    for (int l = 0; l < LAYOUT_COUNT; ++l) {
        run_frame(b, skel, 1U, tracks, (layout_t)l, 0U);
    }
    const size_t floats = (size_t)skel->joint_count * 12U;
    const float *ref = &b->model[LAYOUT_AOS40][0].r[0][0];
    for (int l = 1; l < LAYOUT_COUNT; ++l) {
        const float *got = &b->model[l][0].r[0][0];
        for (size_t i = 0; i < floats; ++i) {
            const float d = fabsf(ref[i] - got[i]);
            if (!(d <= 1e-5F)) {
                (void)printf("FK mismatch: %s vs %s, joint %zu element %zu: %.9g vs %.9g (delta %.9g)\n", layout_name(LAYOUT_AOS40), layout_name((layout_t)l), i / 12U, i % 12U, (double)ref[i],
                             (double)got[i], (double)d);
                return 0;
            }
        }
    }
    return 1;
}
// #endregion

// #region measurement
typedef struct {
    double sample;
    double mix;
    double fk;
} stage_ns_t;

static double median5(const double v[BENCH_REPS]) {
    double a[BENCH_REPS];
    memcpy(a, v, sizeof(a));
    for (int i = 1; i < BENCH_REPS; ++i) {
        const double key = a[i];
        int k = i - 1;
        while (k >= 0 && a[k] > key) {
            a[k + 1] = a[k];
            k--;
        }
        a[k + 1] = key;
    }
    return a[BENCH_REPS / 2];
}

static void run_one(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks, layout_t layout, int stage, uint32_t frame) {
    switch (stage) {
    case 0:
        run_sample(b, skel, chars_n, tracks, layout, frame);
        break;
    case 1:
        run_mix(b, skel, chars_n, tracks, layout);
        break;
    default:
        run_fk(b, skel, chars_n, layout);
        break;
    }
}

static uint32_t clamp_batch(double want) {
    if (!(want > 1.0)) {
        return 1U;
    }
    if (want > 1e8) {
        return 100000000U;
    }
    return (uint32_t)want;
}

/* One warm-up frame, then a batch grown until it clears 1 ms so the ~100 ns
 * timer tick is amortized, then the measured run. Returns ns per skeleton joint
 * per frame for the stage. */
static double time_stage(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks, layout_t layout, int stage) {
    run_frame(b, skel, chars_n, tracks, layout, 0U);

    uint32_t probe = 1U;
    double per = 0.0;
    while (probe <= 100000000U) {
        const double c0 = get_time_sec();
        for (uint32_t f = 0; f < probe; ++f) {
            run_one(b, skel, chars_n, tracks, layout, stage, f);
        }
        const double cal = get_time_sec() - c0;
        if (cal >= 0.001) {
            per = cal / (double)probe;
            break;
        }
        probe *= 4U;
    }
    const uint32_t batch = (per > 0.0) ? clamp_batch(STAGE_SECONDS / per) : 1U;

    const double t0 = get_time_sec();
    for (uint32_t f = 0; f < batch; ++f) {
        run_one(b, skel, chars_n, tracks, layout, stage, f);
    }
    const double elapsed = get_time_sec() - t0;
    const double joints = (double)batch * (double)chars_n * (double)skel->joint_count;
    return (elapsed * 1e9) / joints;
}

static stage_ns_t measure(const bench_t *b, const nt_skeletal_skeleton_t *skel, uint32_t chars_n, uint16_t tracks, layout_t layout) {
    stage_ns_t out;
    out.sample = time_stage(b, skel, chars_n, tracks, layout, 0);
    out.mix = time_stage(b, skel, chars_n, tracks, layout, 1);
    out.fk = time_stage(b, skel, chars_n, tracks, layout, 2);
    return out;
}

static void run_config(const bench_t *b, const rig_t *rig, uint32_t chars_n, uint16_t tracks) {
    double sample[LAYOUT_COUNT][BENCH_REPS];
    double mix[LAYOUT_COUNT][BENCH_REPS];
    double fk[LAYOUT_COUNT][BENCH_REPS];

    /* Interleave layouts across repetitions to limit long-term timing drift. */
    for (int r = 0; r < BENCH_REPS; ++r) {
        for (int l = 0; l < LAYOUT_COUNT; ++l) {
            const stage_ns_t t = measure(b, &rig->view, chars_n, tracks, (layout_t)l);
            sample[l][r] = t.sample;
            mix[l][r] = t.mix;
            fk[l][r] = t.fk;
        }
    }
    for (int l = 0; l < LAYOUT_COUNT; ++l) {
        const double s = median5(sample[l]);
        const double m = median5(mix[l]);
        const double f = median5(fk[l]);
        (void)printf("| %u | %u | %u | %s | %.2f | %.2f | %.2f | %.2f | %.2f |\n", (unsigned)rig->view.joint_count, (unsigned)chars_n, (unsigned)tracks, layout_name((layout_t)l), s, m,
                     m / (double)tracks, f, s + m + f);
    }
    (void)fflush(stdout);
}
// #endregion

// #region real-kernel benchmark
typedef struct {
    double p25;
    double p50;
    double p75;
    double p95;
    double max;
} pct_t;

static pct_t compute_pcts(const double v[REAL_REPS]) {
    double a[REAL_REPS];
    memcpy(a, v, sizeof(a));
    for (int i = 1; i < REAL_REPS; ++i) {
        const double key = a[i];
        int k = i - 1;
        while (k >= 0 && a[k] > key) {
            a[k + 1] = a[k];
            --k;
        }
        a[k + 1] = key;
    }
    return (pct_t){
        .p25 = a[REAL_REPS / 4],
        .p50 = a[REAL_REPS / 2],
        .p75 = a[(REAL_REPS * 3) / 4],
        .p95 = a[(REAL_REPS * 19) / 20],
        .max = a[REAL_REPS - 1],
    };
}

typedef struct {
    nt_skeletal_clip_t view;
    float *blocks;
    uint16_t *t_joint;
    uint16_t *q_joint;
    uint16_t *s_joint;
} synth_clip_t;

static void synth_clip_build(synth_clip_t *out, const rig_t *rig, uint64_t seed) {
    const uint16_t jn = rig->view.joint_count;
    const size_t stride = (size_t)10U * jn;
    out->blocks = (float *)xmalloc((size_t)REAL_CLIP_SAMPLES * stride * sizeof(float));
    out->t_joint = (uint16_t *)xmalloc(jn * sizeof(uint16_t));
    out->q_joint = (uint16_t *)xmalloc(jn * sizeof(uint16_t));
    out->s_joint = (uint16_t *)xmalloc(jn * sizeof(uint16_t));
    for (uint16_t j = 0; j < jn; ++j) {
        out->t_joint[j] = j;
        out->q_joint[j] = j;
        out->s_joint[j] = j;
    }
    uint64_t s = seed;
    const size_t q_off = (size_t)3U * jn;
    const size_t s_off = q_off + ((size_t)4U * jn);
    for (uint32_t f = 0; f < REAL_CLIP_SAMPLES; ++f) {
        float *blk = out->blocks + ((size_t)f * stride);
        for (uint16_t j = 0; j < jn; ++j) {
            nt_skeletal_trs_t trs;
            random_trs(&s, &trs);
            memcpy(blk + ((size_t)3U * j), trs.t, sizeof(trs.t));
            memcpy(blk + q_off + ((size_t)4U * j), trs.q, sizeof(trs.q));
            memcpy(blk + s_off + ((size_t)3U * j), trs.s, sizeof(trs.s));
        }
    }
    out->view = (nt_skeletal_clip_t){
        .rig_compat_id = rig->view.rig_compat_id,
        .duration = 2.0,
        .base = rig->view.rest,
        .blocks = out->blocks,
        .t_joint = out->t_joint,
        .q_joint = out->q_joint,
        .s_joint = out->s_joint,
        .s_max = 1.0F,
        .sample_count = REAL_CLIP_SAMPLES,
        .joint_count = jn,
        .n_t = jn,
        .n_q = jn,
        .n_s = jn,
    };
}

static void synth_clip_free(synth_clip_t *c) {
    free(c->blocks);
    free(c->t_joint);
    free(c->q_joint);
    free(c->s_joint);
    memset(c, 0, sizeof(*c));
}

typedef struct {
    const nt_skeletal_skeleton_t *skel;
    const nt_skin_binding_t *skin;
    const nt_skeletal_clip_t *clips[MAX_TRACKS];
    nt_skeletal_trs_t *trk;     /* MAX_TRACKS * MAX_CHARS * MAX_JOINTS */
    nt_skeletal_trs_t *mixed;   /* MAX_CHARS * MAX_JOINTS */
    nt_skeletal_mat34_t *model; /* MAX_CHARS * MAX_JOINTS */
    nt_skeletal_mat34_t *pal;   /* MAX_CHARS * MAX_JOINTS */
    float gain[MAX_TRACKS];
    bool force_grid;
} real_bench_t;

static float real_stage_sample(const real_bench_t *rb, uint32_t chars_n, uint16_t tracks, int stage, uint32_t idx) {
    const uint32_t c = idx % chars_n;
    const size_t jbase = (size_t)c * rb->skel->joint_count;
    if (stage == 0) {
        const size_t t = idx % (uint32_t)tracks;
        return rb->trk[(((t * chars_n) + c) * rb->skel->joint_count)].t[0];
    }
    if (stage == 1) {
        return rb->mixed[jbase].t[0];
    }
    if (stage == 2) {
        return rb->model[jbase].r[0][3];
    }
    return rb->pal[(size_t)c * rb->skin->palette_count].r[0][3];
}

static void real_run_stage(const real_bench_t *rb, uint32_t chars_n, uint16_t tracks, int stage, const double *sample_times) {
    const uint16_t jn = rb->skel->joint_count;
    if (stage == 0) {
        for (uint16_t t = 0; t < tracks; ++t) {
            const nt_skeletal_clip_t *clip = rb->clips[t];
            const double *times = &sample_times[(size_t)t * chars_n];
            for (uint32_t c = 0; c < chars_n; ++c) {
                nt_skeletal_sample(clip, times[c], &rb->trk[(((size_t)t * chars_n) + c) * jn]);
            }
        }
    } else if (stage == 1) {
        for (uint32_t c = 0; c < chars_n; ++c) {
            nt_skeletal_mix_input_t inputs[MAX_TRACKS];
            for (uint16_t t = 0; t < tracks; ++t) {
                inputs[t] = (nt_skeletal_mix_input_t){&rb->trk[(((size_t)t * chars_n) + c) * jn], NULL, rb->gain[t]};
            }
            nt_skeletal_mix(inputs, tracks, rb->skel->rest, jn, &rb->mixed[(size_t)c * jn]);
        }
    } else if (stage == 2) {
        const nt_skeletal_trs_t *src = (tracks > 1U) ? rb->mixed : rb->trk;
        for (uint32_t c = 0; c < chars_n; ++c) {
            const size_t base = (size_t)c * jn;
            nt_skeletal_fk(rb->skel, &src[base], &rb->model[base], 0U, jn);
        }
    } else {
        const uint16_t pn = rb->skin->palette_count;
        for (uint32_t c = 0; c < chars_n; ++c) {
            nt_skin_palette_build(rb->skin, &rb->model[(size_t)c * jn], jn, &rb->pal[(size_t)c * pn], pn);
        }
    }
}

static void real_fill_sample_times(const real_bench_t *rb, uint32_t chars_n, uint16_t tracks, uint32_t seed, double *out_times) {
    for (uint16_t t = 0; t < tracks; ++t) {
        const nt_skeletal_clip_t *clip = rb->clips[t];
        const uint32_t intervals = clip->sample_count > 1U ? (clip->sample_count - 1U) : 1U;
        const double step = clip->duration / (double)intervals;
        double *times = &out_times[(size_t)t * chars_n];
        for (uint32_t c = 0; c < chars_n; ++c) {
            if (rb->force_grid) {
                const uint32_t idx = (seed + c + t) % clip->sample_count;
                times[c] = (idx == intervals) ? clip->duration : ((double)idx * step);
            } else {
                /* Guaranteed interior fractional time (0.23..0.74 of a grid interval): never snaps to u==0/1. */
                const uint32_t idx = (seed + c + (t * 7U)) % intervals;
                const double frac = 0.23 + (0.51 * ((double)((c * 31U + seed * 13U + t * 17U) & 1023U) / 1024.0));
                times[c] = ((double)idx + frac) * step;
            }
        }
    }
}

static pct_t real_time_stage(const real_bench_t *rb, uint32_t chars_n, uint16_t tracks, int stage) {
    /* Small batches (C=1) step across a 64-row precomputed timestamp ring so L1 does not pin to 2 samples. */
    const uint32_t time_rows = (chars_n < 64U) ? 64U : 1U;
    const uint32_t row_mask = time_rows - 1U;
    const size_t row_stride = (size_t)tracks * chars_n;
    double *sample_times = (double *)xmalloc(time_rows * row_stride * sizeof(double));
    for (uint32_t row = 0; row < time_rows; ++row) {
        real_fill_sample_times(rb, chars_n, tracks, row * 7U, &sample_times[row * row_stride]);
    }

    /* Warm-up full chain so caches and inputs are valid. */
    real_run_stage(rb, chars_n, tracks, 0, sample_times);
    if (tracks > 1U) {
        real_run_stage(rb, chars_n, tracks, 1, sample_times);
    }
    real_run_stage(rb, chars_n, tracks, 2, sample_times);
    real_run_stage(rb, chars_n, tracks, 3, sample_times);

    static volatile float s_real_sink;
    uint32_t probe = 1U;
    double per = 0.0;
    while (probe <= 10000000U) {
        const double c0 = get_time_sec();
        float acc = 0.0F;
        for (uint32_t f = 0; f < probe; ++f) {
            real_run_stage(rb, chars_n, tracks, stage, &sample_times[(size_t)(f & row_mask) * row_stride]);
            acc += real_stage_sample(rb, chars_n, tracks, stage, f);
        }
        s_real_sink = acc;
        const double cal = get_time_sec() - c0;
        if (cal >= 0.001) {
            per = cal / (double)probe;
            break;
        }
        probe *= 4U;
    }
    const uint32_t batch = (per > 0.0) ? clamp_batch(REAL_STAGE_SECONDS / per) : 1U;
    const double denom_unit = (stage == 3) ? (double)rb->skin->palette_count : (double)rb->skel->joint_count;
    const double denom = (double)batch * (double)chars_n * denom_unit;

    double reps[REAL_REPS];
    for (int r = 0; r < REAL_REPS; ++r) {
        if (stage == 0) {
            for (uint32_t row = 0; row < time_rows; ++row) {
                real_fill_sample_times(rb, chars_n, tracks, ((uint32_t)r * 19U) + (row * 7U), &sample_times[row * row_stride]);
            }
        }
        const double t0 = get_time_sec();
        float acc = 0.0F;
        for (uint32_t f = 0; f < batch; ++f) {
            real_run_stage(rb, chars_n, tracks, stage, &sample_times[(size_t)(f & row_mask) * row_stride]);
            acc += real_stage_sample(rb, chars_n, tracks, stage, f + (uint32_t)r);
        }
        s_real_sink = acc;
        (void)s_real_sink;
        const double elapsed = get_time_sec() - t0;
        reps[r] = (elapsed * 1e9) / denom;
    }
    free(sample_times);
    return compute_pcts(reps);
}

static uint8_t *load_pack_entry(const char *pack_path, const char *resource_id, uint8_t asset_type, uint32_t *out_size) {
    FILE *f = fopen(pack_path, "rb");
    if (f == NULL) {
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    const long fsz = ftell(f);
    if (fsz < (long)sizeof(NtPackHeader)) {
        (void)fclose(f);
        return NULL;
    }
    (void)fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)xmalloc((size_t)fsz);
    if (fread(buf, 1, (size_t)fsz, f) != (size_t)fsz) {
        free(buf);
        (void)fclose(f);
        return NULL;
    }
    (void)fclose(f);
    const uint64_t want = nt_hash64_str(resource_id).value;
    NtPackHeader hdr;
    memcpy(&hdr, buf, sizeof(hdr));
    const size_t data_start = sizeof(NtPackHeader) + ((size_t)hdr.asset_count * sizeof(NtAssetEntry));
    if (hdr.magic != NT_PACK_MAGIC || (uint32_t)nt_hash64(buf + NT_PACK_CHECKSUM_START, (uint32_t)fsz - NT_PACK_CHECKSUM_START).value != hdr.checksum || hdr.version != NT_PACK_VERSION ||
        (uint64_t)data_start > (uint64_t)fsz) {
        free(buf);
        return NULL;
    }
    for (uint16_t i = 0; i < hdr.asset_count; ++i) {
        NtAssetEntry e;
        memcpy(&e, buf + sizeof(NtPackHeader) + ((size_t)i * sizeof(NtAssetEntry)), sizeof(e));
        if (e.resource_id == want && e.asset_type == asset_type) {
            if (e.size == 0U || e.offset < data_start || (uint64_t)e.offset + (uint64_t)e.size > (uint64_t)fsz) {
                free(buf);
                return NULL;
            }
            uint8_t *out = (uint8_t *)xmalloc(e.size);
            memcpy(out, buf + e.offset, e.size);
            free(buf);
            *out_size = e.size;
            return out;
        }
    }
    free(buf);
    return NULL;
}

static bool unpack_nskl(const uint8_t *buf, uint32_t size, nt_skeletal_skeleton_t *out) {
    if (size < sizeof(NtSklHeader)) {
        return false;
    }
    NtSklHeader h;
    memcpy(&h, buf, sizeof(h));
    if (h.magic != NT_SKL_MAGIC || h.version != NT_SKELETAL_FORMAT_VERSION || h.joint_count == 0U || h.joint_count > MAX_JOINTS || (uint64_t)size != NT_SKL_SIZE(h.joint_count)) {
        return false;
    }
    const size_t jn = h.joint_count;
    const uint16_t *parent = (const uint16_t *)(const void *)(buf + NT_SKL_PARENT_OFFSET);
    const uint16_t *subtree_end = (const uint16_t *)(const void *)(buf + NT_SKL_SUBTREE_END_OFFSET(jn));
    uint32_t top = NT_SKELETAL_NO_PARENT;
    for (uint32_t j = 0; j < h.joint_count; ++j) {
        const uint16_t p = parent[j];
        const uint16_t end = subtree_end[j];
        if ((uint32_t)end <= j || (uint32_t)end > h.joint_count) {
            return false;
        }
        while (top != NT_SKELETAL_NO_PARENT && (uint32_t)subtree_end[top] <= j) {
            top = parent[top];
        }
        if ((uint32_t)p != top || (p != NT_SKELETAL_NO_PARENT && end > subtree_end[p])) {
            return false;
        }
        top = j;
    }
    out->rig_compat_id = (nt_hash64_t){h.rig_compat_id};
    out->joint_count = h.joint_count;
    out->parent = parent;
    out->subtree_end = subtree_end;
    out->joint_id = (const uint32_t *)(const void *)(buf + NT_SKL_JOINT_ID_OFFSET(jn));
    out->rest = (const nt_skeletal_trs_t *)(const void *)(buf + NT_SKL_REST_OFFSET(jn));
    return true;
}

static bool unpack_nskn(const uint8_t *buf, uint32_t size, uint16_t joint_count, nt_skin_binding_t *out) {
    if (size < sizeof(NtSknHeader)) {
        return false;
    }
    NtSknHeader h;
    memcpy(&h, buf, sizeof(h));
    if (h.magic != NT_SKN_MAGIC || h.version != NT_SKELETAL_FORMAT_VERSION || h.palette_count == 0U || h.palette_count > MAX_JOINTS || (uint64_t)size != NT_SKN_SIZE(h.palette_count)) {
        return false;
    }
    const uint16_t *remap = (const uint16_t *)(const void *)(buf + NT_SKN_REMAP_OFFSET(h.palette_count));
    for (uint16_t p = 0; p < h.palette_count; ++p) {
        if (remap[p] >= joint_count) {
            return false;
        }
    }
    out->rig_compat_id = (nt_hash64_t){h.rig_compat_id};
    out->palette_count = h.palette_count;
    out->reach = h.reach;
    out->any_pose_radius = h.any_pose_radius;
    out->inverse_bind = (const nt_skeletal_mat34_t *)(const void *)(buf + NT_SKN_INVERSE_BIND_OFFSET);
    out->remap = remap;
    return true;
}

static bool validate_nanm(const uint8_t *buf, uint32_t size, uint16_t joint_count, NtAnmHeader *out) {
    if (size < sizeof(NtAnmHeader)) {
        return false;
    }
    memcpy(out, buf, sizeof(*out));
    if (out->magic != NT_ANM_MAGIC || out->version != NT_SKELETAL_FORMAT_VERSION || out->joint_count == 0U || out->joint_count != joint_count || out->sample_count == 0U) {
        return false;
    }
    if (!nt_skeletal_finite((double)out->duration) || out->duration < 0.0F || out->has_root_curve > 1U || (uint64_t)size != nt_anm_size(out) || nt_anm_decoded_size(out) > UINT32_MAX) {
        return false;
    }
    const bool grid_needed = ((out->n_t | out->n_q | out->n_s) != 0U) || (out->has_root_curve != 0U);
    if (grid_needed && (out->sample_count < 2U || out->duration <= 0.0F)) {
        return false;
    }
    const size_t rows = (size_t)out->n_t + out->n_q + out->n_s;
    const uint8_t *table = buf + size - (rows * sizeof(uint16_t));
    for (size_t k = 0; k < rows; ++k) {
        uint16_t joint = 0;
        memcpy(&joint, table + (k * sizeof(joint)), sizeof(joint));
        if (joint >= out->joint_count) {
            return false;
        }
    }
    return true;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static int run_real_bench(const char *pack_dir) {
    static const uint16_t joint_set[3] = {30U, 60U, 100U};
    static const uint32_t char_set[3] = {1U, 100U, 1000U};

    const size_t poses = (size_t)MAX_CHARS * MAX_JOINTS;
    real_bench_t rb = {0};
    rb.trk = (nt_skeletal_trs_t *)xmalloc((size_t)MAX_TRACKS * poses * sizeof(nt_skeletal_trs_t));
    rb.mixed = (nt_skeletal_trs_t *)xmalloc(poses * sizeof(nt_skeletal_trs_t));
    rb.model = (nt_skeletal_mat34_t *)xmalloc(poses * sizeof(nt_skeletal_mat34_t));
    rb.pal = (nt_skeletal_mat34_t *)xmalloc(poses * sizeof(nt_skeletal_mat34_t));
    for (uint32_t t = 0; t < MAX_TRACKS; ++t) {
        rb.gain[t] = 1.0F / (float)(t + 1U);
    }

    (void)printf("# Real-kernel benchmark (AoS 40 B, %d reps, fractional non-grid times)\n\n", REAL_REPS);
    (void)printf("## Dense synthetic spec matrix (T=1, 100%% animated T/Q/S, reversed remap)\n");
    (void)printf("| J | C | sample p50 [IQR] p95/max (ns/j) | FK p50 [IQR] p95/max (ns/j) | palette p50 [IQR] p95/max (ns/e) |\n");
    (void)printf("|--:|--:|:--------------------------------|:----------------------------|:---------------------------------|\n");

    double exact_grid_p50 = 0.0;
    pct_t exact_grid = {0};
    pct_t mix_s[3] = {0};
    pct_t mix_m[3] = {0};

    uint16_t remap[MAX_JOINTS];
    nt_skeletal_mat34_t inv_bind[MAX_JOINTS];
    for (int ji = 0; ji < 3; ++ji) {
        rig_t rig;
        rig_build(&rig, joint_set[ji], RIG_SEED);
        const uint16_t jn = rig.view.joint_count;
        uint64_t ib_seed = RIG_SEED ^ 0x55AA55AA55AA55AAULL;
        for (uint16_t p = 0; p < jn; ++p) {
            remap[p] = (uint16_t)(jn - 1U - p);
            nt_skeletal_trs_t trs;
            random_trs(&ib_seed, &trs);
            nt_skeletal_mat34_from_trs(&trs, &inv_bind[p]);
        }
        const nt_skin_binding_t skin = {.rig_compat_id = rig.view.rig_compat_id, .remap = remap, .inverse_bind = inv_bind, .palette_count = jn};
        synth_clip_t sclip[MAX_TRACKS];
        for (uint32_t t = 0; t < MAX_TRACKS; ++t) {
            synth_clip_build(&sclip[t], &rig, RIG_SEED ^ ((uint64_t)(t + 1U) * 0x9E3779B97F4A7C15ULL));
            rb.clips[t] = &sclip[t].view;
        }
        rb.skel = &rig.view;
        rb.skin = &skin;
        rb.force_grid = false;

        for (int ci = 0; ci < 3; ++ci) {
            const pct_t ps = real_time_stage(&rb, char_set[ci], 1U, 0);
            const pct_t pf = real_time_stage(&rb, char_set[ci], 1U, 2);
            const pct_t pp = real_time_stage(&rb, char_set[ci], 1U, 3);
            (void)printf("| %u | %u | %.2f [%.2f-%.2f] %.2f/%.2f | %.2f [%.2f-%.2f] %.2f/%.2f | %.2f [%.2f-%.2f] %.2f/%.2f |\n", (unsigned)jn, (unsigned)char_set[ci], ps.p50, ps.p25, ps.p75, ps.p95,
                         ps.max, pf.p50, pf.p25, pf.p75, pf.p95, pf.max, pp.p50, pp.p25, pp.p75, pp.p95, pp.max);
            (void)fflush(stdout);
        }

        if (jn == 60U) {
            rb.force_grid = true;
            exact_grid = real_time_stage(&rb, 100U, 1U, 0);
            exact_grid_p50 = exact_grid.p50;
            rb.force_grid = false;
            static const uint16_t tset[3] = {1U, 2U, 4U};
            for (int ti = 0; ti < 3; ++ti) {
                mix_s[ti] = real_time_stage(&rb, 1000U, tset[ti], 0);
                mix_m[ti] = real_time_stage(&rb, 1000U, tset[ti], 1);
            }
        }

        for (uint32_t t = 0; t < MAX_TRACKS; ++t) {
            synth_clip_free(&sclip[t]);
        }
    }

    (void)printf("\nExact-grid fast path check (J=60, C=100, u==0 memcpy): sample p50=%.2f [%.2f-%.2f] p95=%.2f ns/j\n", exact_grid_p50, exact_grid.p25, exact_grid.p75, exact_grid.p95);
    (void)printf("\n## Mix scaling (J=60, C=1000, real nt_skeletal_mix)\n");
    (void)printf("| T | sample p50 (ns/j) | mix p50 (ns/j) | mix/input p50 [IQR] p95/max (ns/(j*in)) |\n");
    (void)printf("|--:|------------------:|---------------:|:----------------------------------------|\n");
    {
        static const uint16_t tset[3] = {1U, 2U, 4U};
        for (int ti = 0; ti < 3; ++ti) {
            const uint16_t tn = tset[ti];
            (void)printf("| %u | %.2f | %.2f | %.2f [%.2f-%.2f] %.2f/%.2f |\n", (unsigned)tn, mix_s[ti].p50, mix_m[ti].p50, mix_m[ti].p50 / (double)tn, mix_m[ti].p25 / (double)tn,
                         mix_m[ti].p75 / (double)tn, mix_m[ti].p95 / (double)tn, mix_m[ti].max / (double)tn);
        }
    }
    (void)printf("\n");
    (void)fflush(stdout);

    int pack_errors = 0;
    if (pack_dir != NULL) {
        char rig_pack[512];
        char clip_pack[512];
        const int r1 = snprintf(rig_pack, sizeof rig_pack, "%s/skeletal_showcase.ntpack", pack_dir);
        const int r2 = snprintf(clip_pack, sizeof clip_pack, "%s/skeletal_showcase_clips.ntpack", pack_dir);
        if (r1 < 0 || (size_t)r1 >= sizeof rig_pack || r2 < 0 || (size_t)r2 >= sizeof clip_pack) {
            (void)fprintf(stderr, "skeletal_layout: --pack-dir path too long\n");
            free(rb.trk);
            free(rb.mixed);
            free(rb.model);
            free(rb.pal);
            return 1;
        }

        static const struct {
            const char *label;
            const char *skel_id;
            const char *skin_id;
            const char *clip_id;
        } k_imported[] = {
            {"Fox Walk", "skeletal_showcase/fox.nskl", "skeletal_showcase/fox.nskn", "skeletal_showcase/fox/walk.nanm"},
            {"CesiumMan", "skeletal_showcase/cesiumman.nskl", "skeletal_showcase/cesiumman.nskn", "skeletal_showcase/cesiumman.nanm"},
            {"Knight Run (body)", "skeletal_showcase/kaykit.nskl", "skeletal_showcase/kaykit.nskn", "skeletal_showcase/kaykit/run.nanm"},
            {"Knight Run (clothes)", "skeletal_showcase/kaykit.nskl", "skeletal_showcase/kaykit_clothes.nskn", "skeletal_showcase/kaykit/run.nanm"},
        };

        (void)printf("## Real imported sparse clips (decoded NANM, C=100, fractional non-grid times)\n");
        (void)printf("| Asset | J | P | n_t/n_q/n_s | decoded B | sample p50 [IQR] (ns/j) | FK p50 [IQR] (ns/j) | palette p50 [IQR] (ns/e) |\n");
        (void)printf("|:------|--:|--:|:------------|----------:|:------------------------|:--------------------|:-------------------------|\n");

        for (size_t i = 0; i < sizeof k_imported / sizeof k_imported[0]; ++i) {
            uint32_t sk_sz = 0;
            uint32_t sn_sz = 0;
            uint32_t cl_sz = 0;
            uint8_t *sk_buf = load_pack_entry(rig_pack, k_imported[i].skel_id, (uint8_t)NT_ASSET_SKELETON, &sk_sz);
            uint8_t *sn_buf = load_pack_entry(rig_pack, k_imported[i].skin_id, (uint8_t)NT_ASSET_SKIN_BINDING, &sn_sz);
            uint8_t *cl_buf = load_pack_entry(clip_pack, k_imported[i].clip_id, (uint8_t)NT_ASSET_CLIP, &cl_sz);
            if (sk_buf == NULL || sn_buf == NULL || cl_buf == NULL) {
                (void)fprintf(stderr, "skeletal_layout: missing pack entry for %s in %s\n", k_imported[i].label, pack_dir);
                ++pack_errors;
                free(sk_buf);
                free(sn_buf);
                free(cl_buf);
                continue;
            }
            nt_skeletal_skeleton_t skel;
            nt_skin_binding_t skin;
            NtAnmHeader ch;
            if (!unpack_nskl(sk_buf, sk_sz, &skel) || !unpack_nskn(sn_buf, sn_sz, skel.joint_count, &skin) || !validate_nanm(cl_buf, cl_sz, skel.joint_count, &ch)) {
                (void)fprintf(stderr, "skeletal_layout: invalid skeletal wire payload or joint count mismatch for %s\n", k_imported[i].label);
                ++pack_errors;
                free(sk_buf);
                free(sn_buf);
                free(cl_buf);
                continue;
            }
            if (skel.rig_compat_id.value != skin.rig_compat_id.value || skel.rig_compat_id.value != ch.rig_compat_id) {
                (void)fprintf(stderr, "skeletal_layout: rig_compat_id mismatch for %s (skel=0x%016llx skin=0x%016llx clip=0x%016llx)\n", k_imported[i].label,
                              (unsigned long long)skel.rig_compat_id.value, (unsigned long long)skin.rig_compat_id.value, (unsigned long long)ch.rig_compat_id);
                ++pack_errors;
                free(sk_buf);
                free(sn_buf);
                free(cl_buf);
                continue;
            }
            nt_skeletal_clip_t clip;
            const size_t dec_sz = (size_t)nt_anm_decoded_size(&ch);
            void *dec = xmalloc(dec_sz);
            nt_skeletal_clip_decode(cl_buf, dec, dec_sz, &clip);

            rb.skel = &skel;
            rb.skin = &skin;
            rb.clips[0] = &clip;
            rb.force_grid = false;
            const pct_t ps = real_time_stage(&rb, 100U, 1U, 0);
            const pct_t pf = real_time_stage(&rb, 100U, 1U, 2);
            const pct_t pp = real_time_stage(&rb, 100U, 1U, 3);
            (void)printf("| %s | %u | %u | %u/%u/%u | %zu | %.2f [%.2f-%.2f] | %.2f [%.2f-%.2f] | %.2f [%.2f-%.2f] |\n", k_imported[i].label, (unsigned)skel.joint_count, (unsigned)skin.palette_count,
                         (unsigned)clip.n_t, (unsigned)clip.n_q, (unsigned)clip.n_s, dec_sz, ps.p50, ps.p25, ps.p75, pf.p50, pf.p25, pf.p75, pp.p50, pp.p25, pp.p75);
            (void)fflush(stdout);
            free(dec);
            free(sk_buf);
            free(sn_buf);
            free(cl_buf);
        }
    }

    free(rb.trk);
    free(rb.mixed);
    free(rb.model);
    free(rb.pal);
    return pack_errors != 0 ? 1 : 0;
}
// #endregion

int main(int argc, char **argv) {
    int quick = 0;
    int real_mode = 0;
    const char *pack_dir = NULL;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--quick") == 0) {
            quick = 1;
        } else if (strcmp(argv[i], "--real") == 0) {
            real_mode = 1;
        } else if (strcmp(argv[i], "--pack-dir") == 0 && i + 1 < argc) {
            pack_dir = argv[++i];
        } else {
            (void)fprintf(stderr, "usage: skeletal_layout [--quick] [--real [--pack-dir <dir>]]\n");
            return 1;
        }
    }
    if ((pack_dir != NULL && !real_mode) || (quick && real_mode)) {
        (void)fprintf(stderr, "usage: skeletal_layout [--quick | --real [--pack-dir <dir>]]\n");
        return 1;
    }
    if (real_mode) {
        return run_real_bench(pack_dir);
    }

    static const uint16_t joint_set[3] = {30U, 60U, 100U};
    static const uint32_t char_set[3] = {1U, 100U, 1000U};
    static const uint16_t track_set[3] = {1U, 2U, 4U};

    bench_t b;
    bench_alloc(&b);
    rig_t rig;

    rig_build(&rig, (uint16_t)MAX_JOINTS, RIG_SEED);
    keys_init(&b, (uint16_t)MAX_JOINTS, (uint16_t)MAX_TRACKS, RIG_SEED ^ 0xD1B54A32D192ED03ULL);
    if (verify_layouts(&b, &rig.view, (uint16_t)MAX_TRACKS) == 0) {
        bench_free(&b);
        return 1;
    }
    (void)printf("FK cross-layout check: identical within 1e-5 (J=%u, T=%u)\n\n", MAX_JOINTS, MAX_TRACKS);

    (void)printf("ns per skeleton joint per frame (C*J joints), median of %d repetitions\n\n", BENCH_REPS);
    (void)printf("| J | C | T | Layout | sample | mix | mix/input | FK | total |\n");
    (void)printf("|--:|--:|--:|:-------|-------:|----:|----------:|---:|------:|\n");

    const int j_lo = quick ? 1 : 0;
    const int j_hi = quick ? 2 : 3;
    const int c_lo = quick ? 1 : 0;
    const int c_hi = quick ? 2 : 3;
    const int t_lo = quick ? 1 : 0;
    const int t_hi = quick ? 2 : 3;

    for (int ji = j_lo; ji < j_hi; ++ji) {
        rig_build(&rig, joint_set[ji], RIG_SEED);
        for (int ti = t_lo; ti < t_hi; ++ti) {
            keys_init(&b, joint_set[ji], track_set[ti], RIG_SEED ^ 0xD1B54A32D192ED03ULL);
            for (int ci = c_lo; ci < c_hi; ++ci) {
                run_config(&b, &rig, char_set[ci], track_set[ti]);
            }
        }
    }

    bench_free(&b);
    return 0;
}
