/* clang-format off */
#include "nt_builder_internal.h"
#include "nt_skeletal_format.h"
/* clang-format on */

#include <math.h>

/*
 * Encoders from the runtime views to the NSKL / NSKN / NANM payloads. The wire
 * headers go out as packed structs. NANM sampled rows are quantized
 * (nt_skeletal_format.h); base poses remain FP32. The encoders assert
 * structure; values are the importer's contract, except the clip codec's
 * one limit (a T/S range that decodes to finite floats).
 */

/* Every field of these payloads is little-endian and every array is copied as
 * bytes, so a big-endian builder would silently ship swapped packs. */
#if defined(__BYTE_ORDER__)
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "the skeletal encoders write little-endian payloads by memcpy");
#endif

// #region NSKL skeleton
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_BUILD_ASSERT expansions dominate the count
void nt_builder_encode_skeleton(const nt_skeletal_skeleton_t *skel, uint8_t **out, uint32_t *out_size) {
    NT_BUILD_ASSERT(skel && out && out_size && "invalid encode_skeleton args");
    NT_BUILD_ASSERT(skel->parent && skel->subtree_end && skel->joint_id && skel->rest && "skeleton view has a NULL array");
    NT_BUILD_ASSERT(skel->joint_count >= 1 && "skeleton has no joints");

    /* Exact preorder, mirroring the activator: the parent of joint j is the
     * nearest earlier joint whose subtree range is still open at j, which
     * carries preorder, sibling contiguity, root chaining and the last root
     * closing at joint_count. */
    const uint32_t joint_count = skel->joint_count;
    uint32_t top = NT_SKELETAL_NO_PARENT;
    for (uint32_t j = 0; j < joint_count; j++) {
        NT_BUILD_ASSERT(j < skel->subtree_end[j] && skel->subtree_end[j] <= joint_count && "subtree_end outside [j+1, joint_count]");
        while (top != NT_SKELETAL_NO_PARENT && skel->subtree_end[top] <= j) {
            top = skel->parent[top];
        }
        NT_BUILD_ASSERT((uint32_t)skel->parent[j] == top && "a joint's parent must be the innermost joint whose subtree range is still open");
        NT_BUILD_ASSERT((skel->parent[j] == NT_SKELETAL_NO_PARENT || skel->subtree_end[j] <= skel->subtree_end[skel->parent[j]]) && "child lies outside its parent's subtree range");
        top = j;
    }

    const uint32_t size = (uint32_t)NT_SKL_SIZE(joint_count); /* fits: joint_count is u16 */
    uint8_t *payload = (uint8_t *)malloc(size);
    NT_BUILD_ASSERT(payload && "encode_skeleton: alloc failed (OOM)");

    const NtSklHeader header = {
        .magic = NT_SKL_MAGIC,
        .version = NT_SKELETAL_FORMAT_VERSION,
        .joint_count = (uint16_t)joint_count,
        .rig_compat_id = skel->rig_compat_id.value,
    };
    uint8_t *w = payload;
    memcpy(w, &header, sizeof(header));
    w += sizeof(header);
    memcpy(w, skel->parent, (size_t)2U * joint_count);
    w += (size_t)2U * joint_count;
    memcpy(w, skel->subtree_end, (size_t)2U * joint_count);
    w += (size_t)2U * joint_count;
    memcpy(w, skel->joint_id, (size_t)4U * joint_count);
    w += (size_t)4U * joint_count;
    memcpy(w, skel->rest, (size_t)sizeof(nt_skeletal_trs_t) * joint_count);
    w += (size_t)sizeof(nt_skeletal_trs_t) * joint_count;
    NT_BUILD_ASSERT((uint32_t)(w - payload) == size && "encode_skeleton wrote a different number of bytes than NT_SKL_SIZE");

    *out = payload;
    *out_size = size;
}

void nt_builder_add_skeleton(NtBuilderContext *ctx, const nt_skeletal_skeleton_t *skel, const char *resource_id) {
    NT_BUILD_ASSERT(ctx && resource_id && "invalid add_skeleton args");
    uint8_t *payload = NULL;
    uint32_t size = 0;
    nt_builder_encode_skeleton(skel, &payload, &size);
    uint64_t hash = nt_hash64(payload, size).value;
    nt_builder_add_entry(ctx, resource_id, NT_BUILD_ASSET_SKELETON, NULL, payload, size, hash);
}
// #endregion

// #region NSKN skin binding
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_BUILD_ASSERT expansions dominate the count
void nt_builder_encode_skin_binding(const nt_skin_binding_t *binding, uint8_t **out, uint32_t *out_size) {
    NT_BUILD_ASSERT(binding && out && out_size && "invalid encode_skin_binding args");
    NT_BUILD_ASSERT(binding->remap && binding->inverse_bind && "binding view has a NULL array");
    NT_BUILD_ASSERT(binding->palette_count >= 1 && "binding has no palette entries");

    const uint32_t palette_count = binding->palette_count;
    /* Both radii bound a sphere; a NaN or a negative one would cull the
     * character away instead of drawing it. */
    NT_BUILD_ASSERT(nt_builder_finite(binding->reach) && binding->reach >= 0.0F && "binding reach must be finite and non-negative");
    NT_BUILD_ASSERT(nt_builder_finite(binding->any_pose_radius) && binding->any_pose_radius >= 0.0F && "binding any_pose_radius must be finite and non-negative");

    const uint32_t size = (uint32_t)NT_SKN_SIZE(palette_count); /* fits: palette_count is u16 */
    uint8_t *payload = (uint8_t *)malloc(size);
    NT_BUILD_ASSERT(payload && "encode_skin_binding: alloc failed (OOM)");

    const NtSknHeader header = {
        .magic = NT_SKN_MAGIC,
        .version = NT_SKELETAL_FORMAT_VERSION,
        .palette_count = (uint16_t)palette_count,
        .rig_compat_id = binding->rig_compat_id.value,
        .reach = binding->reach,
        .any_pose_radius = binding->any_pose_radius,
    };
    uint8_t *w = payload;
    memcpy(w, &header, sizeof(header));
    w += sizeof(header);
    memcpy(w, binding->inverse_bind, (size_t)sizeof(nt_skeletal_mat34_t) * palette_count);
    w += (size_t)sizeof(nt_skeletal_mat34_t) * palette_count;
    memcpy(w, binding->remap, (size_t)2U * palette_count);
    w += (size_t)2U * palette_count;
    NT_BUILD_ASSERT((uint32_t)(w - payload) == size && "encode_skin_binding wrote a different number of bytes than NT_SKN_SIZE");

    *out = payload;
    *out_size = size;
}

void nt_builder_add_skin_binding(NtBuilderContext *ctx, const nt_skin_binding_t *binding, const char *resource_id) {
    NT_BUILD_ASSERT(ctx && resource_id && "invalid add_skin_binding args");
    uint8_t *payload = NULL;
    uint32_t size = 0;
    nt_builder_encode_skin_binding(binding, &payload, &size);
    uint64_t hash = nt_hash64(payload, size).value;
    nt_builder_add_entry(ctx, resource_id, NT_BUILD_ASSET_SKIN_BINDING, NULL, payload, size, hash);
}
// #endregion

// #region NANM clip
/* u of v on a component range, rounded against the stored float lo/step (the
 * values the decoder reads) and clamped to u16; 0 for a constant component. */
static uint16_t clip_range_u(float v, float lo, float step) {
    if (!(step > 0.0F)) {
        return 0;
    }
    long u = lround(((double)v - (double)lo) / (double)step);
    if (u < 0) {
        u = 0;
    }
    if (u > 65535) {
        u = 65535;
    }
    return (uint16_t)u;
}

/* Writes n range tracks starting at lane of every frame block: {lo, step} per
 * component into ranges, the wrapping u16 deltas of u into rows. step comes
 * from a double extent; the assert is the codec's limit, a range whose top
 * would decode past float (e.g. -3e38..3e38). */
static uint8_t *clip_encode_ranges(const nt_skeletal_clip_t *clip, uint32_t n, size_t stride, size_t lane, uint8_t *ranges, uint8_t *rows) {
    for (uint32_t r = 0; r < n; ++r) {
        for (uint32_t c = 0; c < 3U; ++c) {
            const float *v = clip->blocks + lane + ((size_t)r * 3U) + c;
            float lo = v[0];
            float hi = v[0];
            for (uint32_t i = 1; i < clip->sample_count; ++i) {
                lo = fminf(lo, v[(size_t)i * stride]);
                hi = fmaxf(hi, v[(size_t)i * stride]);
            }
            const float lo_step[2] = {lo, (float)(((double)hi - (double)lo) / 65535.0)};
            const float step = lo_step[1];
            /* Two statements, so no FMA contraction hides the product's overflow that the wasm decoder hits. */
            const float span = 65535.0F * step;
            NT_BUILD_ASSERT(nt_builder_finite(span) && nt_builder_finite(lo + span) && "clip T/S row range does not decode to finite floats");
            memcpy(ranges + (((size_t)r * 3U) + c) * sizeof(lo_step), lo_step, sizeof(lo_step));
            uint16_t prev = 0;
            for (uint32_t i = 0; i < clip->sample_count; ++i) {
                const uint16_t u = clip_range_u(v[(size_t)i * stride], lo, step);
                const uint16_t delta = (uint16_t)(u - prev);
                memcpy(rows, &delta, sizeof(delta));
                rows += sizeof(delta);
                prev = u;
            }
        }
    }
    return rows;
}

/* Smallest-three of one sample; returns k. The tie rule, double normalization,
 * half-away rounding and +-top clamp are the format's (skeletal spec, Builder,
 * codec, wire formats): they keep the payload hash deterministic. */
static uint32_t clip_smallest_three(const float *qf, long grid, long top, uint16_t out[3]) {
    uint32_t k = 0;
    for (uint32_t c = 1; c < 4U; ++c) {
        if (fabsf(qf[c]) > fabsf(qf[k])) {
            k = c;
        }
    }
    const double len = sqrt(((double)qf[0] * (double)qf[0]) + ((double)qf[1] * (double)qf[1]) + ((double)qf[2] * (double)qf[2]) + ((double)qf[3] * (double)qf[3]));
    const double scale = 1.4142135623730951 * (double)NT_ANM_Q_MAX / (double)grid / (qf[k] < 0.0F ? -len : len);
    for (uint32_t j = 0; j < 3U; ++j) {
        long v = lround((double)qf[j + (j >= k ? 1U : 0U)] * scale) * grid;
        if (v < -top) {
            v = -top;
        }
        if (v > top) {
            v = top;
        }
        out[j] = (uint16_t)((unsigned long)v & 0xFFFFUL);
    }
    return k;
}

/* Writes the Q rows (three delta-coded component streams per track), then one
 * index byte per sample of each track; returns the end of the index bytes. */
static uint8_t *clip_encode_quats(const nt_skeletal_clip_t *clip, uint32_t q_bits, size_t stride, uint8_t *rows) {
    uint8_t *q_index = rows + ((size_t)clip->n_q * 3U * clip->sample_count * sizeof(uint16_t));
    const uint32_t samples = clip->sample_count;
    const long grid = 1L << (16U - q_bits);
    const long top = (NT_ANM_Q_MAX / grid) * grid;
    for (uint32_t r = 0; r < clip->n_q; ++r) {
        uint16_t prev[3] = {0, 0, 0};
        for (uint32_t i = 0; i < samples; ++i) {
            uint16_t u[3];
            const float *qf = clip->blocks + ((size_t)i * stride) + ((size_t)3U * clip->n_t) + ((size_t)r * 4U);
            q_index[((size_t)r * samples) + i] = (uint8_t)clip_smallest_three(qf, grid, top, u);
            for (uint32_t j = 0; j < 3U; ++j) {
                const uint16_t delta = (uint16_t)(u[j] - prev[j]);
                memcpy(rows + (((((size_t)r * 3U) + j) * samples) + i) * sizeof(uint16_t), &delta, sizeof(delta));
                prev[j] = u[j];
            }
        }
    }
    return q_index + ((size_t)clip->n_q * clip->sample_count);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_BUILD_ASSERT expansions dominate the count
void nt_builder_encode_clip(const nt_skeletal_clip_t *clip, uint32_t q_bits, uint8_t **out, uint32_t *out_size) {
    NT_BUILD_ASSERT(clip && out && out_size && "invalid encode_clip args");
    NT_BUILD_ASSERT(q_bits >= 4U && q_bits <= 16U && "clip q_bits must be 4..16");
    // #region structure asserts
    NT_BUILD_ASSERT(clip->base && "clip has no base pose");
    NT_BUILD_ASSERT(clip->joint_count >= 1 && "clip has no joints");
    NT_BUILD_ASSERT(clip->sample_count >= 1 && "clip needs at least one sample");
    /* The header stores a float; a duration the float cannot hold would move
     * the grid the samples were taken on. */
    const float duration = (float)clip->duration;
    NT_BUILD_ASSERT(nt_builder_finite(duration) && duration >= 0.0F && (double)duration == clip->duration && "duration must be finite, non-negative and exactly representable as float");
    NT_BUILD_ASSERT(nt_builder_finite(clip->r_joints) && clip->r_joints >= 0.0F && nt_builder_finite(clip->r_root) && clip->r_root >= 0.0F && nt_builder_finite(clip->s_max) && clip->s_max >= 0.0F &&
                    "clip bounds must be finite and non-negative");
    NT_BUILD_ASSERT((clip->n_t == 0 || clip->t_joint) && (clip->n_q == 0 || clip->q_joint) && (clip->n_s == 0 || clip->s_joint) && "a joint table is NULL while its row count is not");

    const uint32_t joint_count = clip->joint_count;
    const size_t stride = ((size_t)3U * clip->n_t) + ((size_t)4U * clip->n_q) + ((size_t)3U * clip->n_s);
    NT_BUILD_ASSERT((stride == 0 || (clip->blocks && clip->sample_count >= 2 && clip->duration > 0.0)) && "sampled rows need frame blocks, at least two samples and a positive duration");

    const uint8_t root_flags = clip->root_motion.flags;
    NT_BUILD_ASSERT(((uint32_t)root_flags & ~(uint32_t)NT_SKELETAL_ROOT_VALID_MASK) == 0U && "clip root_motion flags contain unknown bits");
    NT_BUILD_ASSERT(!((root_flags & NT_SKELETAL_ROOT_YAW) && (root_flags & NT_SKELETAL_ROOT_ROT)) && "clip root_motion YAW and ROT are mutually exclusive");
    const bool has_root = clip->root_motion.samples != NULL;
    NT_BUILD_ASSERT((!has_root || (clip->root_motion.sample_count == clip->sample_count && clip->sample_count >= 2 && clip->duration > 0.0 && clip->root_motion.duration == clip->duration)) &&
                    "clip root_motion curve requires sample_count >= 2 matching clip over positive duration");
    NT_BUILD_ASSERT((has_root || clip->root_motion.sample_count == 0U) && "clip root_motion sample_count without samples");
    NT_BUILD_ASSERT((clip->event_count == 0 || clip->events != NULL) && "clip event_count without events");
    // #endregion

    // #region header and payload
    const NtAnmHeader header = {
        .magic = NT_ANM_MAGIC,
        .version = NT_SKELETAL_FORMAT_VERSION,
        .joint_count = (uint16_t)joint_count,
        .sample_count = clip->sample_count,
        .duration = duration,
        .rig_compat_id = clip->rig_compat_id.value,
        .r_joints = clip->r_joints,
        .r_root = clip->r_root,
        .s_max = clip->s_max,
        .n_t = clip->n_t,
        .n_q = clip->n_q,
        .n_s = clip->n_s,
        .event_count = clip->event_count,
        .root_flags = root_flags,
        .has_root_curve = has_root ? 1U : 0U,
        ._pad = 0,
    };
    /* Both limits are checked before any row, root sample, or event is read. */
    const uint64_t size64 = nt_anm_size(&header);
    NT_BUILD_ASSERT(size64 <= UINT32_MAX && "clip payload exceeds 4 GB");
    NT_BUILD_ASSERT(nt_anm_decoded_size(&header) <= UINT32_MAX && "decoded clip exceeds 4 GB");
    if (has_root) {
        const nt_skeletal_rigid_t *r0 = &clip->root_motion.samples[0];
        NT_BUILD_ASSERT(r0->t[0] == 0.0F && r0->t[1] == 0.0F && r0->t[2] == 0.0F && r0->q[0] == 0.0F && r0->q[1] == 0.0F && r0->q[2] == 0.0F && r0->q[3] == 1.0F &&
                        "clip root_motion R(0) must be exact identity");
        for (uint32_t i = 0; i < clip->sample_count; ++i) {
            NT_BUILD_ASSERT(nt_builder_finite_n(clip->root_motion.samples[i].t, 3U) && nt_builder_finite_n(clip->root_motion.samples[i].q, 4U) &&
                            nt_builder_unit_quat(clip->root_motion.samples[i].q) && "clip root_motion sample must be finite rigid transform");
        }
    }
    for (uint32_t i = 0; i < clip->event_count; ++i) {
        const float t = clip->events[i].time;
        NT_BUILD_ASSERT(nt_builder_finite(t) && t >= 0.0F && t <= duration && "clip event time must be finite and in [0, duration]");
        NT_BUILD_ASSERT((i == 0 || clip->events[i - 1U].time <= t) && "clip events must be sorted ascending by time");
    }
    const uint32_t size = (uint32_t)size64;
    uint8_t *payload = (uint8_t *)malloc(size);
    NT_BUILD_ASSERT(payload && "encode_clip: alloc failed (OOM)");

    /* Every byte is written below, so the payload hash is the clip's identity. */
    uint8_t *w = payload;
    memcpy(w, &header, sizeof(header));
    w += sizeof(header);
    memcpy(w, clip->base, (size_t)joint_count * sizeof(nt_skeletal_trs_t));
    w += (size_t)joint_count * sizeof(nt_skeletal_trs_t);
    uint8_t *t_range = w;
    uint8_t *s_range = t_range + ((size_t)clip->n_t * 6U * sizeof(float));
    w = s_range + ((size_t)clip->n_s * 6U * sizeof(float));
    w = clip_encode_ranges(clip, clip->n_t, stride, 0, t_range, w);
    w = clip_encode_ranges(clip, clip->n_s, stride, ((size_t)3U * clip->n_t) + ((size_t)4U * clip->n_q), s_range, w);
    w = clip_encode_quats(clip, q_bits, stride, w);
    if (has_root) {
        const size_t root_bytes = (size_t)clip->sample_count * sizeof(nt_skeletal_rigid_t);
        memcpy(w, clip->root_motion.samples, root_bytes);
        w += root_bytes;
    }
    if (clip->event_count != 0) {
        const size_t event_bytes = (size_t)clip->event_count * sizeof(nt_skeletal_event_t);
        memcpy(w, clip->events, event_bytes);
        w += event_bytes;
    }
    if (clip->n_t != 0) {
        memcpy(w, clip->t_joint, (size_t)clip->n_t * sizeof(uint16_t));
        w += (size_t)clip->n_t * sizeof(uint16_t);
    }
    if (clip->n_q != 0) {
        memcpy(w, clip->q_joint, (size_t)clip->n_q * sizeof(uint16_t));
        w += (size_t)clip->n_q * sizeof(uint16_t);
    }
    if (clip->n_s != 0) {
        memcpy(w, clip->s_joint, (size_t)clip->n_s * sizeof(uint16_t));
        w += (size_t)clip->n_s * sizeof(uint16_t);
    }
    NT_BUILD_ASSERT((uint32_t)(w - payload) == size && "encode_clip wrote a different number of bytes than its header declares");
    // #endregion

    *out = payload;
    *out_size = size;
}
// #endregion
