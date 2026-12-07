#ifndef NT_SKELETAL_FORMAT_H
#define NT_SKELETAL_FORMAT_H

#include <stddef.h>
#include <stdint.h>

/*
 * Skeletal wire formats (NSKL skeleton, NSKN skin binding, NANM clip) --
 * shared between builder (native) and runtime (WASM).
 *
 * NANM sampled rows are quantized and decode once into FP32 at activation;
 * NSKL and NSKN arrays are copied without conversion. Only the three
 * headers below travel as structs; every array after a header is bytes the two
 * sides agree on. All fields are little-endian, which every target of this
 * engine is, so headers and arrays are memcpy'd rather than composed byte by
 * byte. See docs/spec/skeletal/skeletal-animation.md, Builder, codec, wire formats.
 */

/* FourCC read as a little-endian uint32_t, like NT_PACK_MAGIC. */
#define NT_SKELETAL_FOURCC(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

#define NT_SKL_MAGIC NT_SKELETAL_FOURCC('N', 'S', 'K', 'L')
#define NT_SKN_MAGIC NT_SKELETAL_FOURCC('N', 'S', 'K', 'N')
#define NT_ANM_MAGIC NT_SKELETAL_FOURCC('N', 'A', 'N', 'M')

/* One exact version for all three payloads; a change requires rebuilt packs. */
#define NT_SKELETAL_FORMAT_VERSION 8

/* Root-motion extraction flags shared between builder options, NANM header,
 * and runtime views. YAW and ROT are mutually exclusive. */
enum {
    NT_SKELETAL_ROOT_NONE = 0U,
    NT_SKELETAL_ROOT_TX = 1U << 0,
    NT_SKELETAL_ROOT_TY = 1U << 1,
    NT_SKELETAL_ROOT_TZ = 1U << 2,
    NT_SKELETAL_ROOT_YAW = 1U << 3,
    NT_SKELETAL_ROOT_ROT = 1U << 4,
    NT_SKELETAL_ROOT_XZ = NT_SKELETAL_ROOT_TX | NT_SKELETAL_ROOT_TZ,
    NT_SKELETAL_ROOT_XYZ = NT_SKELETAL_ROOT_TX | NT_SKELETAL_ROOT_TY | NT_SKELETAL_ROOT_TZ,
    NT_SKELETAL_ROOT_VALID_MASK = NT_SKELETAL_ROOT_XYZ | NT_SKELETAL_ROOT_YAW | NT_SKELETAL_ROOT_ROT,
};

// #region NSKL skeleton
/*
 * NtSklHeader (16 bytes), then in joint index order (J = joint_count):
 *   uint16_t parent[J]       NT_SKELETAL_NO_PARENT (0xFFFF) = root, else < j
 *   uint16_t subtree_end[J]  subtree of j = [j, subtree_end[j])
 *   uint32_t joint_id[J]     stable id, nt_hash32_str(node name)
 *   float    rest[J][10]     local rest pose AoS: t[3] q[4] s[3], q unit xyzw
 *
 * Payload size is exactly NT_SKL_SIZE(joint_count). rig_compat_id is
 * nt_skeletal_rig_compat_id of this rig, filled by the producer; the encoder
 * writes it as given.
 */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;         /* 0:  NT_SKL_MAGIC */
    uint16_t version;       /* 4:  NT_SKELETAL_FORMAT_VERSION */
    uint16_t joint_count;   /* 6:  >= 1 */
    uint64_t rig_compat_id; /* 8:  nt_skeletal_rig_compat_id of this rig */
} NtSklHeader;
#pragma pack(pop)

/* 16 header bytes + 2 + 2 + 4 + 40 per joint; 64-bit like nt_anm_size so all
 * three sizes compare the same way. */
#define NT_SKL_SIZE(joint_count) (16ULL + (48ULL * (uint64_t)(joint_count)))
#define NT_SKL_PARENT_OFFSET 16U
#define NT_SKL_SUBTREE_END_OFFSET(joint_count) (16U + (2U * (size_t)(joint_count)))
#define NT_SKL_JOINT_ID_OFFSET(joint_count) (16U + (4U * (size_t)(joint_count)))
#define NT_SKL_REST_OFFSET(joint_count) (16U + (8U * (size_t)(joint_count)))
// #endregion

// #region NSKN skin binding
/*
 * NtSknHeader (24 bytes), then in palette index order (P = palette_count):
 *   float    inverse_bind[P][12]   nt_skeletal_mat34_t row order r[3][4]
 *   uint16_t remap[P]              palette entry p -> skeleton joint
 *
 * Payload size is exactly NT_SKN_SIZE(palette_count). remap[p] is not bounded
 * against a skeleton here -- no skeleton is available at activation;
 * nt_skin_palette_build asserts remap[p] < model_count where both exist.
 */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;         /* 0:  NT_SKN_MAGIC */
    uint16_t version;       /* 4:  NT_SKELETAL_FORMAT_VERSION */
    uint16_t palette_count; /* 6:  >= 1 */
    uint64_t rig_compat_id; /* 8:  rig this binding is valid with */
    float reach;            /* 16: joint space; a skeleton-space radius needs the chain stretch */
    float any_pose_radius;  /* 20: skeleton space */
} NtSknHeader;
#pragma pack(pop)

/* 24 header bytes + 48 + 2 per palette entry. */
#define NT_SKN_SIZE(palette_count) (24ULL + (50ULL * (uint64_t)(palette_count)))
#define NT_SKN_INVERSE_BIND_OFFSET 24U
#define NT_SKN_REMAP_OFFSET(palette_count) (24U + (48U * (size_t)(palette_count)))
// #endregion

// #region NANM clip
/*
 * NtAnmHeader (48 bytes), then without padding (S = sample_count; every read is
 * a memcpy, so no array needs alignment):
 *
 *   float      base[joint_count][10]                 local pose AoS t[3] q[4] s[3]
 *   float      t_range[n_t][3][2]                    {lo, step} per component
 *   float      s_range[n_s][3][2]
 *   uint16_t   t_rows[n_t][3][S]                     u, delta-coded over time
 *   uint16_t   s_rows[n_s][3][S]
 *   uint16_t   q_rows[n_q][3][S]                     int16 two's complement, delta-coded
 *   uint8_t    q_index[n_q][S]                       dropped component k in the low 2 bits
 *   float      root_samples[has_root_curve ? S : 0][7]  raw FP32 rigid R(t) = {t[3], q[4]}, R(0)=I, R(D)=C
 *   NtAnmEvent events[event_count]                   sorted ascending by time ({float time; uint32_t id;})
 *   uint16_t   t_joint[n_t], q_joint[n_q], s_joint[n_s]
 *
 * Placing root_samples and events before the u16 joint tables matches the
 * 4-aligned decoded storage layout and keeps the joint tables at the end of
 * the payload (data + size - 2 * rows).
 *
 * Every row stream holds the wrapping uint16 difference from the previous
 * sample of its track (the first from 0). A T/S component is lo + u * step.
 * A Q sample is smallest-three: the three components other than k, in
 * ascending index order, are i / (sqrt2 * NT_ANM_Q_MAX), and q[k] is the
 * non-negative root that makes q unit.
 *
 * Payload size is exactly nt_anm_size(header). base is the rig's rest pose
 * with every constant channel written in: a sample starts as a copy of it and
 * the sampled rows overwrite their joint components. Sampled rows and
 * root_samples share one uniform grid of sample_count samples over
 * [0, duration]; the runtime holds no authored keys, so a stepped source is
 * evaluated onto the grid by the builder. A clip with neither sampled rows nor
 * a root curve ships sample_count 1 and may still carry a duration and events.
 *
 * The three bounds are the builder's measurements over the clip's own poses
 * (skeletal spec, Bounds and culling); the encoder writes what it is given.
 */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;         /* 0:   NT_ANM_MAGIC */
    uint16_t version;       /* 4:   NT_SKELETAL_FORMAT_VERSION */
    uint16_t joint_count;   /* 6:   >= 1, must match the skeleton at bind time */
    uint32_t sample_count;  /* 8:   samples on the uniform grid, >= 1; >= 2 when any row or root curve exists */
    float duration;         /* 12:  seconds, finite and >= 0; > 0 when any row or root curve exists */
    uint64_t rig_compat_id; /* 16:  rig this clip plays on */
    float r_joints;         /* 24:  skeleton space, finite and >= 0 */
    float r_root;           /* 28:  skeleton space, finite and >= 0 */
    float s_max;            /* 32:  unitless, finite and >= 0 */
    uint16_t n_t;           /* 36:  sampled joint rows per component kind */
    uint16_t n_q;           /* 38 */
    uint16_t n_s;           /* 40 */
    uint16_t event_count;   /* 42:  sorted clip events (0 = none) */
    uint8_t root_flags;     /* 44:  NT_SKELETAL_ROOT_* policy applied by builder (0 = retained) */
    uint8_t has_root_curve; /* 45:  0 = none, 1 = root_samples[sample_count] present */
    uint16_t _pad;          /* 46:  zero */
} NtAnmHeader;

typedef struct {
    float time;  /* seconds in [0, duration], sorted ascending */
    uint32_t id; /* nt_hash32_str(name) */
} NtAnmEvent;
#pragma pack(pop)

/* Largest stored Q component magnitude: the fixed scale of every q_bits. */
#define NT_ANM_Q_MAX 32767

/* Exact payload size of a clip with these counts, in 64 bits: a corrupt header
 * must not wrap the size a consumer compares against. */
static inline uint64_t nt_anm_size(const NtAnmHeader *header) {
    const uint64_t rows = (uint64_t)header->n_t + header->n_q + header->n_s;
    const uint64_t samples = header->sample_count;
    const uint64_t root_bytes = (header->has_root_curve != 0U) ? (28ULL * samples) : 0ULL;
    const uint64_t event_bytes = 8ULL * (uint64_t)header->event_count;
    uint64_t size = sizeof(NtAnmHeader);
    size += 40ULL * header->joint_count;
    size += 24ULL * ((uint64_t)header->n_t + header->n_s);
    size += 6ULL * samples * rows;
    size += samples * header->n_q;
    size += root_bytes;
    size += event_bytes;
    size += 2ULL * rows;
    return size;
}

/* Headerless caller storage: FP32 base, blocks, optional root_samples and
 * events (all 4-aligned), then the u16 joint tables at the end. */
static inline uint64_t nt_anm_decoded_size(const NtAnmHeader *header) {
    const uint64_t samples = header->sample_count;
    const uint64_t stride = (3ULL * header->n_t) + (4ULL * header->n_q) + (3ULL * header->n_s);
    const uint64_t root_bytes = (header->has_root_curve != 0U) ? (28ULL * samples) : 0ULL;
    const uint64_t event_bytes = 8ULL * (uint64_t)header->event_count;
    return (40ULL * header->joint_count) + (4ULL * samples * stride) + root_bytes + event_bytes + (2ULL * ((uint64_t)header->n_t + header->n_q + header->n_s));
}
// #endregion

/* C++ spells these differently and GCC rejects the C keyword there; the wire
 * layout is pinned by the C build every consumer shares. */
#ifndef __cplusplus
_Static_assert(sizeof(NtSklHeader) == 16, "NtSklHeader must be 16 bytes");
_Static_assert(sizeof(NtSknHeader) == 24, "NtSknHeader must be 24 bytes");
_Static_assert(sizeof(NtAnmHeader) == 48, "NtAnmHeader must be 48 bytes");
_Static_assert(sizeof(NtAnmEvent) == 8, "NtAnmEvent must be 8 bytes");
#endif

#endif /* NT_SKELETAL_FORMAT_H */
