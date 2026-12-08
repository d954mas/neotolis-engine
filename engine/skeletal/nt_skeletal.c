#include "skeletal/nt_skeletal.h"

#include <string.h>

#include "core/nt_builtins.h"
#include "nt_skeletal_format.h"

void nt_skeletal_mat34_from_mat4(const float m[16], nt_skeletal_mat34_t *out) {
    NT_ASSERT(m != NULL);
    NT_ASSERT(out != NULL);

    for (int r = 0; r < 3; ++r) {
        out->r[r][0] = m[r];
        out->r[r][1] = m[4 + r];
        out->r[r][2] = m[8 + r];
        out->r[r][3] = m[12 + r];
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_skeletal_fk(const nt_skeletal_skeleton_t *skel, const nt_skeletal_trs_t *restrict local, nt_skeletal_mat34_t *restrict model, uint16_t first, uint16_t count) {
    NT_ASSERT(skel != NULL);
    NT_ASSERT(skel->parent != NULL);
    NT_ASSERT(skel->subtree_end != NULL);
    NT_ASSERT(local != NULL);
    NT_ASSERT(model != NULL);
    NT_ASSERT(count >= 1U);
    NT_ASSERT((uint32_t)first + (uint32_t)count <= (uint32_t)skel->joint_count);
    NT_ASSERT(skel->parent[first] == NT_SKELETAL_NO_PARENT || (uint32_t)first + (uint32_t)count <= (uint32_t)skel->subtree_end[first]);
    /* A model buffer overlapping the locals would feed later joints matrices
     * built from their own output. */
    NT_ASSERT((uintptr_t)(local + skel->joint_count) <= (uintptr_t)model || (uintptr_t)(model + skel->joint_count) <= (uintptr_t)local);

    const uint16_t end = (uint16_t)(first + count);
    for (uint16_t j = first; j < end; ++j) {
        const uint16_t p = skel->parent[j];
        NT_ASSERT(p == NT_SKELETAL_NO_PARENT || p < j);
        nt_skeletal_mat34_t l;
        nt_skeletal_mat34_from_trs(&local[j], &l);
        if (p == NT_SKELETAL_NO_PARENT) {
            model[j] = l;
        } else {
            /* parent[j] < j in preorder, so model[j] never aliases model[p]. */
            nt_skeletal_mat34_mul(&model[p], &l, &model[j]);
        }
    }
}

// #region skin
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_skin_palette_build(const nt_skin_binding_t *binding, const nt_skeletal_mat34_t *restrict model, uint16_t model_count, nt_skeletal_mat34_t *restrict out, uint16_t capacity) {
    NT_ASSERT(binding != NULL);
    NT_ASSERT(binding->remap != NULL);
    NT_ASSERT(binding->inverse_bind != NULL);
    NT_ASSERT(model != NULL);
    NT_ASSERT(out != NULL);
    NT_ASSERT(binding->palette_count <= capacity);
    NT_ASSERT((uintptr_t)(out + binding->palette_count) <= (uintptr_t)model || (uintptr_t)(model + model_count) <= (uintptr_t)out);

    for (uint16_t p = 0; p < binding->palette_count; ++p) {
        NT_ASSERT(binding->remap[p] < model_count);
        nt_skeletal_mat34_mul(&model[binding->remap[p]], &binding->inverse_bind[p], &out[p]);
    }
}
// #endregion

// #region clip sampling
/* q and -q are the same rotation: the sign that makes the largest component
 * positive, ties broken by the first maximum in x,y,z,w order. */
static float nt_skeletal_canonical_sign(const float q[4]) {
    int best = 0;
    float best_abs = (q[0] < 0.0F) ? -q[0] : q[0];
    for (int c = 1; c < 4; ++c) {
        const float a = (q[c] < 0.0F) ? -q[c] : q[c];
        if (a > best_abs) {
            best_abs = a;
            best = c;
        }
    }
    return (q[best] < 0.0F) ? -1.0F : 1.0F;
}

static void nt_skeletal_lerp3(const float *a, const float *b, float u, float *out) {
    for (int c = 0; c < 3; ++c) {
        out[c] = (a[c] * (1.0F - u)) + (b[c] * u);
    }
}

/* Shortest-path normalized lerp: q and -q are the same rotation, so a pair
 * pointing into opposite hemispheres takes the near way round. The sign of d
 * is data, not control flow: a branch on it mispredicts on mixed hemispheres. */
static void nt_skeletal_nlerp(const float *a, const float *b, float u, float *out) {
    const float d = (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]) + (a[3] * b[3]);
    const float bu = copysignf(u, d);

    float q[4];
    float len2 = 0.0F;
    for (int c = 0; c < 4; ++c) {
        q[c] = (a[c] * (1.0F - u)) + (b[c] * bu);
        len2 += q[c] * q[c];
    }

    const float inv = 1.0F / sqrtf(len2);
    for (int c = 0; c < 4; ++c) {
        out[c] = q[c] * inv;
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_skeletal_sample(const nt_skeletal_clip_t *clip, double time, nt_skeletal_trs_t *out) {
    NT_ASSERT(clip != NULL);
    NT_ASSERT(clip->base != NULL);
    NT_ASSERT(out != NULL);
    NT_ASSERT(clip->joint_count >= 1U);
    NT_ASSERT(clip->sample_count >= 1U);
    NT_ASSERT(time >= 0.0 && time <= clip->duration);
    /* memcpy requires disjoint buffers. */
    NT_ASSERT((uintptr_t)(clip->base + clip->joint_count) <= (uintptr_t)out || (uintptr_t)(out + clip->joint_count) <= (uintptr_t)clip->base);

    memcpy(out, clip->base, (size_t)clip->joint_count * sizeof(nt_skeletal_trs_t));

    const size_t stride = ((size_t)3U * clip->n_t) + ((size_t)4U * clip->n_q) + ((size_t)3U * clip->n_s);
    if (stride == 0U) {
        return;
    }
    NT_ASSERT(clip->blocks != NULL);
    NT_ASSERT(clip->t_joint != NULL || clip->n_t == 0U);
    NT_ASSERT(clip->q_joint != NULL || clip->n_q == 0U);
    NT_ASSERT(clip->s_joint != NULL || clip->n_s == 0U);
    /* Interpolation reads two adjacent grid entries. */
    NT_ASSERT(clip->sample_count >= 2U && clip->duration > 0.0);

    /* The step stays in double: a float quotient drifts grid times off their samples. */
    const double inv_step = (double)(clip->sample_count - 1U) / clip->duration;
    float u = 0.0F;
    const uint32_t i = nt_skeletal_grid_index(time, inv_step, clip->sample_count, &u);
    const float *a = clip->blocks + ((size_t)i * stride);
    const float *b = a + stride;
    const size_t q_off = (size_t)3U * clip->n_t;
    const size_t s_off = q_off + ((size_t)4U * clip->n_q);

    // #region exact grid sample
    /* A grid time must reproduce its stored block bit for bit, which neither
     * the lerp's rounding nor the nlerp's normalization would guarantee. */
    if (u == 0.0F || u == 1.0F) {
        const float *blk = (u == 0.0F) ? a : b;
        for (uint16_t k = 0; k < clip->n_t; ++k) {
            NT_ASSERT(clip->t_joint[k] < clip->joint_count);
            memcpy(out[clip->t_joint[k]].t, blk + ((size_t)3U * k), 3U * sizeof(float));
        }
        for (uint16_t k = 0; k < clip->n_q; ++k) {
            NT_ASSERT(clip->q_joint[k] < clip->joint_count);
            memcpy(out[clip->q_joint[k]].q, blk + q_off + ((size_t)4U * k), 4U * sizeof(float));
        }
        for (uint16_t k = 0; k < clip->n_s; ++k) {
            NT_ASSERT(clip->s_joint[k] < clip->joint_count);
            memcpy(out[clip->s_joint[k]].s, blk + s_off + ((size_t)3U * k), 3U * sizeof(float));
        }
        return;
    }
    // #endregion

    for (uint16_t k = 0; k < clip->n_t; ++k) {
        NT_ASSERT(clip->t_joint[k] < clip->joint_count);
        nt_skeletal_lerp3(a + ((size_t)3U * k), b + ((size_t)3U * k), u, out[clip->t_joint[k]].t);
    }
    for (uint16_t k = 0; k < clip->n_q; ++k) {
        NT_ASSERT(clip->q_joint[k] < clip->joint_count);
        nt_skeletal_nlerp(a + q_off + ((size_t)4U * k), b + q_off + ((size_t)4U * k), u, out[clip->q_joint[k]].q);
    }
    for (uint16_t k = 0; k < clip->n_s; ++k) {
        NT_ASSERT(clip->s_joint[k] < clip->joint_count);
        nt_skeletal_lerp3(a + s_off + ((size_t)3U * k), b + s_off + ((size_t)3U * k), u, out[clip->s_joint[k]].s);
    }
}
// #endregion

// #region composition
static bool nt_skeletal_poses_disjoint(const nt_skeletal_trs_t *a, const nt_skeletal_trs_t *b, uint16_t joint_count) {
    return (uintptr_t)(a + joint_count) <= (uintptr_t)b || (uintptr_t)(b + joint_count) <= (uintptr_t)a;
}

#if NT_SKELETAL_CHECKS
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void nt_skeletal_check_trs(const nt_skeletal_trs_t *v) {
    for (int c = 0; c < 3; ++c) {
        NT_ASSERT(nt_skeletal_finite((double)v->t[c]));
        NT_ASSERT(nt_skeletal_finite((double)v->s[c]));
    }
    NT_ASSERT(fabsf((v->q[0] * v->q[0]) + (v->q[1] * v->q[1]) + (v->q[2] * v->q[2]) + (v->q[3] * v->q[3]) - 1.0F) < 1e-3F);
}
#endif

/* The sign that makes w positive. Any fixed rule keeps q and -q equivalent;
 * this one costs a compare instead of a search, and only w == 0 exactly falls
 * back to the largest-component rule of rig identity. */
static float nt_skeletal_mix_seed_sign(const float q[4]) {
    if (q[3] != 0.0F) {
        return copysignf(1.0F, q[3]);
    }
    return nt_skeletal_canonical_sign(q);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_skeletal_mix(const nt_skeletal_mix_input_t *inputs, uint32_t input_count, const nt_skeletal_trs_t *defaults, uint16_t joint_count, nt_skeletal_trs_t *restrict out) {
    NT_ASSERT(inputs != NULL || input_count == 0U);
    NT_ASSERT(defaults != NULL);
    NT_ASSERT(out != NULL);
    NT_ASSERT(nt_skeletal_poses_disjoint(out, defaults, joint_count));
    for (uint32_t i = 0; i < input_count; ++i) {
        NT_ASSERT(inputs[i].pose != NULL);
        /* Also rejects NaN and infinity. A fade that never reaches 0 sticks
         * at a subnormal, where w * x quantizes and 1/W overflows. */
        NT_ASSERT(inputs[i].gain == 0.0F || (inputs[i].gain >= 0x1p-60F && inputs[i].gain <= 0x1p60F));
        NT_ASSERT(nt_skeletal_poses_disjoint(out, inputs[i].pose, joint_count));
    }

    for (uint16_t j = 0; j < joint_count; ++j) {
        float t[3] = {0.0F, 0.0F, 0.0F};
        float q[4] = {0.0F, 0.0F, 0.0F, 0.0F};
        float s[3] = {0.0F, 0.0F, 0.0F};
        float w_sum = 0.0F;
        for (uint32_t i = 0; i < input_count; ++i) {
            const nt_skeletal_mix_input_t *in = &inputs[i];
            float w = in->gain;
            if (in->weights != NULL) {
                NT_ASSERT(in->weights[j] >= 0.0F);
#if NT_SKELETAL_CHECKS
                NT_ASSERT(nt_skeletal_finite((double)in->weights[j]));
#endif
                w *= in->weights[j];
            }
            if (w == 0.0F) {
                continue;
            }
            const nt_skeletal_trs_t *v = &in->pose[j];
#if NT_SKELETAL_CHECKS
            nt_skeletal_check_trs(v);
#endif
            /* Align against the running sum, not a fixed reference: a
             * dominant-input or rest reference flips sign as gains change.
             * The empty sum is orthogonal to everything, so the first
             * contributor takes the seed sign like any exact tie. */
            const float d = (w_sum == 0.0F) ? 0.0F : (q[0] * v->q[0]) + (q[1] * v->q[1]) + (q[2] * v->q[2]) + (q[3] * v->q[3]);
            /* The sign of d is data, not control flow: a branch on it
             * mispredicts on inputs from both hemispheres. */
            float wq = copysignf(w, d);
            if (d == 0.0F) {
                wq = w * nt_skeletal_mix_seed_sign(v->q);
            }
            for (int c = 0; c < 3; ++c) {
                t[c] += w * v->t[c];
                s[c] += w * v->s[c];
            }
            for (int c = 0; c < 4; ++c) {
                q[c] += wq * v->q[c];
            }
            w_sum += w;
        }

        if (w_sum == 0.0F) {
            out[j] = defaults[j];
            continue;
        }
        const float inv_w = 1.0F / w_sum;
        for (int c = 0; c < 3; ++c) {
            out[j].t[c] = t[c] * inv_w;
            out[j].s[c] = s[c] * inv_w;
        }
        float len2 = (q[0] * q[0]) + (q[1] * q[1]) + (q[2] * q[2]) + (q[3] * q[3]);
        /* Every aligned addend has dot >= 0 with the sum, so |sum| / W lies in
         * [1/sqrt(T), 1]. A tiny or huge total squares out of float range;
         * rescaling only then keeps the 1/W off the common path's latency. */
        if (!(len2 > 1e-30F && len2 < 1e30F)) {
            for (int c = 0; c < 4; ++c) {
                q[c] *= inv_w;
            }
            len2 = (q[0] * q[0]) + (q[1] * q[1]) + (q[2] * q[2]) + (q[3] * q[3]);
        }
        const float inv_len = 1.0F / sqrtf(len2);
        for (int c = 0; c < 4; ++c) {
            out[j].q[c] = q[c] * inv_len;
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_skeletal_override(const nt_skeletal_trs_t *base, const nt_skeletal_trs_t *top, const float *mask, float alpha, uint16_t joint_count, nt_skeletal_trs_t *out) {
    NT_ASSERT(base != NULL);
    NT_ASSERT(top != NULL);
    NT_ASSERT(out != NULL);
    NT_ASSERT(alpha >= 0.0F && alpha <= 1.0F);
    NT_ASSERT(out == base || nt_skeletal_poses_disjoint(out, base, joint_count));
    NT_ASSERT(nt_skeletal_poses_disjoint(out, top, joint_count));

    for (uint16_t j = 0; j < joint_count; ++j) {
        float a = alpha;
        if (mask != NULL) {
            NT_ASSERT(mask[j] >= 0.0F && mask[j] <= 1.0F);
            a *= mask[j];
        }
        if (a == 0.0F) {
            out[j] = base[j];
            continue;
        }
        if (a == 1.0F) {
            out[j] = top[j];
            continue;
        }
#if NT_SKELETAL_CHECKS
        nt_skeletal_check_trs(&base[j]);
        nt_skeletal_check_trs(&top[j]);
#endif
        nt_skeletal_lerp3(base[j].t, top[j].t, a, out[j].t);
        nt_skeletal_nlerp(base[j].q, top[j].q, a, out[j].q);
        nt_skeletal_lerp3(base[j].s, top[j].s, a, out[j].s);
    }
}
// #endregion

// #region clip decode
/* Expands one delta-coded u16 stream: dst[i * stride] = lo + v * step, with v
 * the running wrapping sum, sign-extended from int16 for Q components
 * ((u ^ 0x8000) - 0x8000). Out of line to stay small: it runs at activation. */
NT_NOINLINE static const uint8_t *clip_decode_stream(const uint8_t *rows, uint32_t samples, float *dst, size_t stride, float lo, float step, uint32_t bias) {
    uint16_t u = 0;
    for (uint32_t i = 0; i < samples; ++i) {
        uint16_t delta;
        memcpy(&delta, rows + ((size_t)i * sizeof(delta)), sizeof(delta));
        u = (uint16_t)(u + delta);
        dst[(size_t)i * stride] = lo + ((float)((int32_t)(u ^ bias) - (int32_t)bias) * step);
    }
    return rows + ((size_t)samples * sizeof(uint16_t));
}

/* Expands n range tracks ({lo, step} per component) into the 3n lanes at dst
 * of every frame block; returns the end of their rows. */
NT_NOINLINE static const uint8_t *clip_decode_ranges(const uint8_t *ranges, const uint8_t *rows, uint32_t n, uint32_t samples, float *dst, size_t stride) {
    for (size_t c = 0; c < (size_t)n * 3U; ++c) {
        float lo_step[2];
        memcpy(lo_step, ranges + (c * sizeof(lo_step)), sizeof(lo_step));
        rows = clip_decode_stream(rows, samples, dst + c, stride, lo_step[0], lo_step[1], 0);
    }
    return rows;
}

/* Expands n smallest-three Q tracks into the quaternion lanes at q_blocks and
 * returns the end of their index bytes. The three squares stay below 0.85 even
 * at q_bits 4, so the root for lane k needs no clamp. */
static const uint8_t *clip_decode_quats(const uint8_t *rows, uint32_t n, uint32_t samples, float *q_blocks, size_t stride) {
    for (size_t c = 0; c < (size_t)n * 3U; ++c) {
        rows = clip_decode_stream(rows, samples, q_blocks + ((c / 3U) * 4U) + (c % 3U), stride, 0.0F, 1.0F / (1.41421356237F * (float)NT_ANM_Q_MAX), 0x8000U);
    }
    for (size_t at = 0; at < (size_t)n * samples; ++at) {
        float *q = q_blocks + ((at % samples) * stride) + ((at / samples) * 4U);
        const uint32_t k = rows[at] & 3U;
        const float s[4] = {q[0], q[1], q[2], 0.0F};
        const float w = sqrtf(1.0F - (s[0] * s[0]) - (s[1] * s[1]) - (s[2] * s[2]));
        for (uint32_t lane = 0; lane < 4U; ++lane) {
            q[lane] = (lane == k) ? w : s[lane - (lane > k ? 1U : 0U)];
        }
    }
    return rows + ((size_t)n * samples);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_skeletal_clip_decode(const uint8_t *payload, void *storage, size_t storage_size, nt_skeletal_clip_t *out) {
    NT_ASSERT(payload != NULL && storage != NULL && out != NULL);
    NT_ASSERT(((uintptr_t)storage & 3U) == 0U && "decoded clip storage must be 4-aligned");

    NtAnmHeader header;
    memcpy(&header, payload, sizeof(header));
    NT_ASSERT((uint64_t)storage_size >= nt_anm_decoded_size(&header) && "clip decode storage too small");

    const uint32_t samples = header.sample_count;
    const size_t stride = ((size_t)3U * header.n_t) + ((size_t)4U * header.n_q) + ((size_t)3U * header.n_s);
    const size_t base_size = (size_t)header.joint_count * sizeof(nt_skeletal_trs_t);
    const size_t root_size = (header.has_root_curve != 0U) ? ((size_t)samples * sizeof(nt_skeletal_rigid_t)) : 0U;
    const size_t event_size = (size_t)header.event_count * sizeof(nt_skeletal_event_t);
    uint8_t *base = (uint8_t *)storage;
    float *blocks = (float *)(base + base_size);
    uint8_t *root_dst = (uint8_t *)(blocks + ((size_t)samples * stride));
    uint8_t *event_dst = root_dst + root_size;
    uint8_t *tables = event_dst + event_size;

    const uint8_t *src = payload + sizeof(NtAnmHeader);
    memcpy(base, src, base_size);
    src += base_size;
    const uint8_t *t_range = src;
    const uint8_t *s_range = t_range + ((size_t)header.n_t * 6U * sizeof(float));
    const uint8_t *rows = s_range + ((size_t)header.n_s * 6U * sizeof(float));
    rows = clip_decode_ranges(t_range, rows, header.n_t, samples, blocks, stride);
    rows = clip_decode_ranges(s_range, rows, header.n_s, samples, blocks + ((size_t)3U * header.n_t) + ((size_t)4U * header.n_q), stride);
    rows = clip_decode_quats(rows, header.n_q, samples, blocks + ((size_t)3U * header.n_t), stride);
    if (root_size != 0U) {
        memcpy(root_dst, rows, root_size);
        rows += root_size;
    }
    if (event_size != 0U) {
        memcpy(event_dst, rows, event_size);
        rows += event_size;
    }
    memcpy(tables, rows, ((size_t)header.n_t + header.n_q + header.n_s) * sizeof(uint16_t));

    *out = (nt_skeletal_clip_t){
        .rig_compat_id = (nt_hash64_t){.value = header.rig_compat_id},
        .duration = (double)header.duration,
        .base = (const nt_skeletal_trs_t *)base,
        .blocks = (stride != 0U) ? blocks : NULL,
        .t_joint = (const uint16_t *)tables,
        .q_joint = (const uint16_t *)tables + header.n_t,
        .s_joint = (const uint16_t *)tables + header.n_t + header.n_q,
        .root_samples = (root_size != 0U) ? (const nt_skeletal_rigid_t *)(void *)root_dst : NULL,
        .events = (event_size != 0U) ? (const nt_skeletal_event_t *)(void *)event_dst : NULL,
        .r_joints = header.r_joints,
        .r_root = header.r_root,
        .s_max = header.s_max,
        .sample_count = header.sample_count,
        .joint_count = header.joint_count,
        .n_t = header.n_t,
        .n_q = header.n_q,
        .n_s = header.n_s,
        .event_count = header.event_count,
    };
}
// #endregion

// #region rig identity
/* Version of the rig identity byte schema; a new value is a new rig identity. */
#define NT_SKELETAL_RIG_SCHEMA_VERSION 1
/* Reserved: every rig this engine hashes is glTF metres, Y-up, right-handed, so
 * the byte is always 1. */
#define NT_SKELETAL_RIG_CONVENTION_GLTF 1

static uint32_t nt_skeletal_put_u8(uint8_t *bytes, uint32_t offset, uint8_t v) {
    bytes[offset] = v;
    return offset + 1U;
}

static uint32_t nt_skeletal_put_u16(uint8_t *bytes, uint32_t offset, uint16_t v) {
    bytes[offset] = (uint8_t)(v & 0xFFU);
    bytes[offset + 1U] = (uint8_t)((v >> 8U) & 0xFFU);
    return offset + 2U;
}

static uint32_t nt_skeletal_put_u32(uint8_t *bytes, uint32_t offset, uint32_t v) {
    bytes[offset] = (uint8_t)(v & 0xFFU);
    bytes[offset + 1U] = (uint8_t)((v >> 8U) & 0xFFU);
    bytes[offset + 2U] = (uint8_t)((v >> 16U) & 0xFFU);
    bytes[offset + 3U] = (uint8_t)((v >> 24U) & 0xFFU);
    return offset + 4U;
}

static uint32_t nt_skeletal_put_f32(uint8_t *bytes, uint32_t offset, float v) {
    NT_ASSERT(nt_skeletal_finite((double)v));

    /* -0 and +0 describe the same rest pose, so only +0 is ever hashed. */
    const float canonical = (v == 0.0F) ? 0.0F : v;
    uint32_t bits = 0;
    memcpy(&bits, &canonical, sizeof(bits));
    return nt_skeletal_put_u32(bytes, offset, bits);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_hash64_t nt_skeletal_rig_compat_id(const nt_skeletal_skeleton_t *skel) {
    NT_ASSERT(skel != NULL);
    NT_ASSERT(skel->parent != NULL);
    NT_ASSERT(skel->joint_id != NULL);
    NT_ASSERT(skel->rest != NULL);

    nt_hash64_state_t hash;
    nt_hash64_init(&hash);

    uint8_t header[8];
    uint32_t offset = 0;
    offset = nt_skeletal_put_u8(header, offset, (uint8_t)'N');
    offset = nt_skeletal_put_u8(header, offset, (uint8_t)'R');
    offset = nt_skeletal_put_u8(header, offset, (uint8_t)'I');
    offset = nt_skeletal_put_u8(header, offset, (uint8_t)'G');
    offset = nt_skeletal_put_u8(header, offset, (uint8_t)NT_SKELETAL_RIG_SCHEMA_VERSION);
    offset = nt_skeletal_put_u8(header, offset, (uint8_t)NT_SKELETAL_RIG_CONVENTION_GLTF);
    offset = nt_skeletal_put_u16(header, offset, skel->joint_count);
    NT_ASSERT(offset == sizeof(header));
    nt_hash64_update(&hash, header, (uint32_t)sizeof(header));

    uint8_t entry[46];
    for (uint16_t j = 0; j < skel->joint_count; ++j) {
        const nt_skeletal_trs_t *rest = &skel->rest[j];
        offset = 0;
        offset = nt_skeletal_put_u32(entry, offset, skel->joint_id[j]);
        offset = nt_skeletal_put_u16(entry, offset, skel->parent[j]);
        for (int c = 0; c < 3; ++c) {
            offset = nt_skeletal_put_f32(entry, offset, rest->t[c]);
        }
        const float sign = nt_skeletal_canonical_sign(rest->q);
        for (int c = 0; c < 4; ++c) {
            offset = nt_skeletal_put_f32(entry, offset, rest->q[c] * sign);
        }
        for (int c = 0; c < 3; ++c) {
            offset = nt_skeletal_put_f32(entry, offset, rest->s[c]);
        }
        NT_ASSERT(offset == sizeof(entry));
        nt_hash64_update(&hash, entry, (uint32_t)sizeof(entry));
    }

    return nt_hash64_finish(&hash);
}
// #endregion

// #region clock
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_skeletal_time_span_t nt_skeletal_advance_span(double time, double duration, double delta, bool looping) {
    NT_ASSERT(nt_skeletal_finite(time));
    NT_ASSERT(nt_skeletal_finite(duration) && duration >= 0.0);
    NT_ASSERT(nt_skeletal_finite(delta));

    nt_skeletal_time_span_t out;
    if (duration == 0.0) {
        out.prev = 0.0;
        out.cur = 0.0;
        out.duration = 0.0;
        out.cycles = 0;
        out.looping = looping;
        return out;
    }

    NT_ASSERT(time >= 0.0 && time <= duration);
    const double prev = (time == 0.0 || (looping && time == duration)) ? 0.0 : time;

    if (looping) {
        const double next = prev + delta;
        double cur = 0.0;
        int32_t k = 0;
        if (next >= 0.0 && next < duration) {
            cur = (next == 0.0) ? 0.0 : next;
            k = 0;
        } else if (next >= duration && (next - duration) < duration) {
            /* Sterbenz's lemma: exact single forward wrap with zero division. */
            cur = next - duration;
            k = 1;
        } else if (next < 0.0 && (next + duration) >= 0.0) {
            cur = next + duration;
            if (cur >= duration) {
                /* Sub-ulp negative step from 0 resolves to a stationary empty span. */
                cur = 0.0;
                k = 0;
            } else {
                k = -1;
            }
        } else {
            /* Scale by 2^-32 for extreme durations so 134217729.0 * d and k * d never overflow. */
            const double scale = (duration > 1e299) ? 0x1p-32 : 1.0;
            const double inv_scale = (duration > 1e299) ? 0x1p32 : 1.0;
            const double d_s = duration * scale;
            const double next_s = nt_skeletal_finite(next) ? (next * scale) : ((prev * scale) + (delta * scale));
            const double cycles_d = next_s / d_s;
            /* |cycles| < 2^26 guarantees k fits in 26 bits so the Veltkamp split
             * computes k * d_s exactly without libm floor/fmod. */
            NT_ASSERT(cycles_d > -67108864.0 && cycles_d < 67108864.0);
            k = (int32_t)cycles_d;
            if ((double)k > cycles_d) {
                k -= 1;
            }
            const double k_d = (double)k;
            const double split = 134217729.0 * d_s;
            const double d_hi = split - (split - d_s);
            const double d_lo = d_s - d_hi;
            cur = ((next_s - (k_d * d_hi)) - (k_d * d_lo)) * inv_scale;
            if (cur < 0.0) {
                cur += duration;
                k -= 1;
                if (cur >= duration) {
                    cur = 0.0;
                    k += 1;
                }
            } else if (cur >= duration) {
                cur -= duration;
                k += 1;
            }
            NT_ASSERT(k > -67108864 && k < 67108864);
            if (cur == 0.0) {
                cur = 0.0;
            }
        }
        out.prev = prev;
        out.cur = cur;
        out.duration = duration;
        out.cycles = k;
        out.looping = true;
        return out;
    }

    double cur = prev + delta;
    if (cur <= 0.0) {
        cur = 0.0;
    } else if (cur > duration) {
        cur = duration;
    }
    out.prev = prev;
    out.cur = cur;
    out.duration = duration;
    out.cycles = 0;
    out.looping = false;
    return out;
}
// #endregion
