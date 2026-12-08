#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "hash/nt_hash.h"
#include "nt_pack_format.h"
#include "nt_skeletal_format.h"
#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_assets.h"
#include "test_helpers/nt_assert_trap.h"
#include "unity.h"

/* Two T rows, three Q rows, one S row over three samples. Three Q rows make
 * S * n_q odd, so the joint tables start at an odd offset. */
enum { JOINTS = 4, SAMPLES = 3, N_T = 2, N_Q = 3, N_S = 1, STRIDE = 21, STORAGE_BYTES = 424, WIRE_BYTES = 409 };

static const nt_skeletal_trs_t k_base[JOINTS] = {
    {{1.25F, -2.5F, 3.75F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{-0.0F, 7.25F, 0.125F}, {0.0F, 0.0F, 0.0F, 1.0F}, {2.0F, 3.0F, 4.0F}},
    {{9.0F, 0.25F, -4.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {0.5F, 1.5F, 2.5F}},
    {{-3.0F, 2.0F, 1.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
};

// #region literal wire
/* {lo, step} per component of each track. T0 z has step 0, so its value is lo
 * whatever u. */
static const float k_t_range[N_T][3][2] = {{{1.0F, 0.5F}, {-2.0F, 0.25F}, {5.0F, 0.0F}}, {{-0.5F, 0.125F}, {100.0F, 2.0F}, {0.0F, 1.0F}}};
static const float k_s_range[N_S][3][2] = {{{1.0F, 0.0625F}, {0.5F, 0.5F}, {2.0F, 0.25F}}};

/* Delta rows, [track][component][sample]. T0 x is u 65535, 0, 2 (up through
 * the wrap, then +2); T0 y is 4, 1, 3 (a wrapping -3); T0 z walks u 0x1234,
 * 0x9234, 0x9233 under its zero step; T1 y ends at u 65535. */
static const uint16_t k_t_rows[N_T][3][SAMPLES] = {
    {{0xFFFF, 0x0001, 0x0002}, {0x0004, 0xFFFD, 0x0002}, {0x1234, 0x8000, 0xFFFF}},
    {{0x0000, 0x0008, 0x0008}, {0x0001, 0xFFFF, 0xFFFF}, {0x0003, 0x0000, 0x0000}},
};

/* S x is u 16, 32, 0: the last delta wraps down. */
static const uint16_t k_s_rows[N_S][3][SAMPLES] = {{{0x0010, 0x0010, 0xFFE0}, {0x0000, 0x0001, 0x0001}, {0x0004, 0x0000, 0x0000}}};

/* Stored int16 components 27804 = 0.6 and 23170 = 0.5 of sqrt2 * 32767.
 * Q0 stream 0 holds 0, -27804, +27804 (+55608 wraps); Q1 streams cross zero
 * both ways and return to 0 through 65536 exactly. */
static const uint16_t k_q_rows[N_Q][3][SAMPLES] = {
    {{0x0000, 0x9364, 0xD938}, {0x0000, 0x0000, 0x0000}, {0x0000, 0x0000, 0x0000}},
    {{0x5A82, 0x4AFC, 0x5A82}, {0xA57E, 0xB504, 0xA57E}, {0x5A82, 0x4AFC, 0x5A82}},
    {{0x0000, 0x0000, 0x0000}, {0x0000, 0x0000, 0x0000}, {0x0000, 0x0000, 0x0000}},
};

/* k changes inside Q0 (3, 2, 0) and Q1 (1, 1, 3); Q2 is e_0, e_1, e_2. Q1's
 * first byte sets the high bits, which the decoder ignores. */
static const uint8_t k_q_index[N_Q][SAMPLES] = {{3, 2, 0}, {0xFD, 1, 3}, {0, 1, 2}};

static const uint16_t k_tables[N_T + N_Q + N_S] = {3, 1, 2, 0, 3, 1};
// #endregion

/* Decoded frame blocks: T0, T1, Q0, Q1, Q2, S. T/S values are exact; a stored
 * Q component is within half a step (1.1e-5) of 0.6 / 0.5, and the rebuilt
 * q[k] errs up to 1.5e-5. */
static const float k_expected[SAMPLES][STRIDE] = {
    {32768.5F, -1.0F, 5.0F, -0.5F, 102.0F, 3.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.5F, 0.5F, -0.5F, 0.5F, 1.0F, 0.0F, 0.0F, 0.0F, 2.0F, 0.5F, 3.0F},
    {1.0F, -1.75F, 5.0F, 0.5F, 100.0F, 3.0F, -0.6F, 0.0F, 0.8F, 0.0F, -0.5F, 0.5F, 0.5F, -0.5F, 0.0F, 1.0F, 0.0F, 0.0F, 3.0F, 1.0F, 3.0F},
    {2.0F, -1.25F, 5.0F, 1.5F, 131170.0F, 3.0F, 0.8F, 0.6F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 1.0F, 1.5F, 3.0F},
};

#define Q_LANE_FIRST 6U
#define Q_LANE_END 18U
#define Q_TOLERANCE 2e-5F

static NtAnmHeader fixture_header(void) {
    return (NtAnmHeader){
        .magic = NT_ANM_MAGIC,
        .version = NT_SKELETAL_FORMAT_VERSION,
        .joint_count = JOINTS,
        .sample_count = SAMPLES,
        .duration = 0.7F,
        .rig_compat_id = UINT64_C(0x0123456789ABCDEF),
        .r_joints = 16.0F,
        .r_root = 8.0F,
        .s_max = 4.0F,
        .n_t = N_T,
        .n_q = N_Q,
        .n_s = N_S,
    };
}

static uint8_t *put(uint8_t *at, const void *src, size_t size) {
    memcpy(at, src, size);
    return at + size;
}

/* The arrays are little-endian in memory, so each copies as wire bytes. */
static uint32_t fixture_wire(uint8_t *payload) {
    const NtAnmHeader header = fixture_header();
    uint8_t *at = put(payload, &header, sizeof(header));
    at = put(at, k_base, sizeof(k_base));
    at = put(at, k_t_range, sizeof(k_t_range));
    at = put(at, k_s_range, sizeof(k_s_range));
    at = put(at, k_t_rows, sizeof(k_t_rows));
    at = put(at, k_s_rows, sizeof(k_s_rows));
    at = put(at, k_q_rows, sizeof(k_q_rows));
    at = put(at, k_q_index, sizeof(k_q_index));
    at = put(at, k_tables, sizeof(k_tables));
    return (uint32_t)(at - payload);
}

static nt_resource_t publish_clip(uint32_t runtime_handle) {
    const nt_hash32_t pack_id = nt_hash32_str("decode/virtual");
    const nt_hash64_t resource_id = nt_hash64_str("decode/clip");
    const nt_resource_t handle = nt_resource_request(resource_id, NT_ASSET_CLIP);
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_register(pack_id, resource_id, NT_ASSET_CLIP, runtime_handle));
    nt_resource_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(handle));
    return handle;
}

void setUp(void) {
    nt_resource_init(NULL);
    nt_skeletal_assets_init(1);
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_create_pack(nt_hash32_str("decode/virtual"), 0));
}

void tearDown(void) {
    nt_resource_shutdown();
    nt_skeletal_assets_shutdown();
    nt_assert_handler = NULL;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void check_blocks(const nt_skeletal_clip_t *clip) {
    TEST_ASSERT_EQUAL_MEMORY(k_base, clip->base, sizeof(k_base));
    TEST_ASSERT_EQUAL_UINT16(N_T, clip->n_t);
    TEST_ASSERT_EQUAL_UINT16(N_Q, clip->n_q);
    TEST_ASSERT_EQUAL_UINT16(N_S, clip->n_s);
    TEST_ASSERT_EQUAL_UINT16(JOINTS, clip->joint_count);
    TEST_ASSERT_EQUAL_UINT32(SAMPLES, clip->sample_count);
    TEST_ASSERT_TRUE(clip->duration == (double)0.7F);
    TEST_ASSERT_TRUE(clip->rig_compat_id.value == UINT64_C(0x0123456789ABCDEF));
    TEST_ASSERT_TRUE(clip->r_joints == 16.0F && clip->r_root == 8.0F && clip->s_max == 4.0F);
    TEST_ASSERT_EQUAL_MEMORY(k_tables, clip->t_joint, N_T * sizeof(uint16_t));
    TEST_ASSERT_EQUAL_MEMORY(k_tables + N_T, clip->q_joint, N_Q * sizeof(uint16_t));
    TEST_ASSERT_EQUAL_MEMORY(k_tables + N_T + N_Q, clip->s_joint, N_S * sizeof(uint16_t));
    for (uint32_t frame = 0; frame < SAMPLES; ++frame) {
        const float *block = clip->blocks + ((size_t)frame * STRIDE);
        for (uint32_t lane = 0; lane < STRIDE; ++lane) {
            if (lane >= Q_LANE_FIRST && lane < Q_LANE_END) {
                TEST_ASSERT_TRUE_MESSAGE(fabsf(block[lane] - k_expected[frame][lane]) <= Q_TOLERANCE, "decoded Q component off");
            } else {
                TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&k_expected[frame][lane], &block[lane], sizeof(float), "decoded T/S value is not exact");
            }
        }
    }
}

void test_literal_wire_decodes_and_activates(void) {
    _Alignas(4) uint8_t payload[WIRE_BYTES];
    const uint32_t size = fixture_wire(payload);
    const NtAnmHeader header = fixture_header();
    TEST_ASSERT_EQUAL_UINT32(WIRE_BYTES, size);
    TEST_ASSERT_TRUE(nt_anm_size(&header) == WIRE_BYTES);
    TEST_ASSERT_TRUE(nt_anm_decoded_size(&header) == STORAGE_BYTES);
    uint8_t *storage = (uint8_t *)malloc(STORAGE_BYTES + 4U);
    TEST_ASSERT_NOT_NULL(storage);
    memset(storage, 0xCD, STORAGE_BYTES + 4U);
    nt_skeletal_clip_t direct;
    nt_skeletal_clip_decode(payload, storage, STORAGE_BYTES + 4U, &direct);
    check_blocks(&direct);
    const uint8_t canary[4] = {0xCD, 0xCD, 0xCD, 0xCD};
    TEST_ASSERT_EQUAL_MEMORY(canary, storage + STORAGE_BYTES, sizeof(canary));

    const uint32_t id = nt_skeletal_assets_activate_clip(payload, size);
    TEST_ASSERT_NOT_EQUAL_UINT32(0, id);
    const nt_skeletal_clip_t *activated = nt_skeletal_assets_clip(publish_clip(id));
    memset(payload, 0xA5, sizeof(payload));
    check_blocks(activated);
    nt_skeletal_assets_deactivate(id);
    free(storage);
}

void test_static_clip_preserves_base_and_has_no_blocks(void) {
    _Alignas(4) uint8_t payload[sizeof(NtAnmHeader) + sizeof(k_base)];
    NtAnmHeader header = fixture_header();
    header.sample_count = 1;
    header.n_t = 0;
    header.n_q = 0;
    header.n_s = 0;
    memcpy(payload, &header, sizeof(header));
    memcpy(payload + sizeof(header), k_base, sizeof(k_base));
    void *storage = malloc(sizeof(k_base));
    TEST_ASSERT_NOT_NULL(storage);
    nt_skeletal_clip_t clip;
    nt_skeletal_clip_decode(payload, storage, sizeof(k_base), &clip);
    TEST_ASSERT_NULL(clip.blocks);
    TEST_ASSERT_TRUE(nt_anm_size(&header) == sizeof(payload));
    TEST_ASSERT_TRUE(nt_anm_decoded_size(&header) == sizeof(k_base));
    nt_skeletal_trs_t pose[JOINTS];
    nt_skeletal_sample(&clip, clip.duration, pose);
    TEST_ASSERT_EQUAL_MEMORY(k_base, pose, sizeof(pose));
    free(storage);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_clip_with_root_motion_and_events_decodes_and_activates(void) {
    static const nt_skeletal_rigid_t k_rm[SAMPLES] = {
        {.t = {0.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        {.t = {0.5F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
        {.t = {1.0F, 0.0F, 0.0F}, .q = {0.0F, 0.0F, 0.0F, 1.0F}},
    };
    static const NtAnmEvent k_ev[2] = {
        {.time = 0.0F, .id = 0x11111111U},
        {.time = 0.5F, .id = 0x22222222U},
    };
    NtAnmHeader header = fixture_header();
    header.n_t = 0;
    header.n_q = 0;
    header.n_s = 0;
    header.has_root_curve = 1;
    header.event_count = 2;

    const uint64_t wire_u64 = nt_anm_size(&header);
    const uint64_t dec_u64 = nt_anm_decoded_size(&header);
    TEST_ASSERT_TRUE(wire_u64 == sizeof(NtAnmHeader) + sizeof(k_base) + sizeof(k_rm) + sizeof(k_ev));
    TEST_ASSERT_TRUE(dec_u64 == sizeof(k_base) + sizeof(k_rm) + sizeof(k_ev));

    uint8_t *payload = (uint8_t *)malloc((size_t)wire_u64);
    uint8_t *storage = (uint8_t *)malloc((size_t)dec_u64);
    TEST_ASSERT_NOT_NULL(payload);
    TEST_ASSERT_NOT_NULL(storage);
    uint8_t *w = payload;
    memcpy(w, &header, sizeof(header));
    w += sizeof(header);
    memcpy(w, k_base, sizeof(k_base));
    w += sizeof(k_base);
    memcpy(w, k_rm, sizeof(k_rm));
    w += sizeof(k_rm);
    memcpy(w, k_ev, sizeof(k_ev));

    nt_skeletal_clip_t direct;
    nt_skeletal_clip_decode(payload, storage, (size_t)dec_u64, &direct);
    TEST_ASSERT_NULL(direct.blocks);
    TEST_ASSERT_NOT_NULL(direct.root_samples);
    TEST_ASSERT_EQUAL_UINT32(SAMPLES, direct.sample_count);
    TEST_ASSERT_EQUAL_MEMORY(k_rm, direct.root_samples, sizeof(k_rm));
    TEST_ASSERT_EQUAL_UINT16(2U, direct.event_count);
    TEST_ASSERT_NOT_NULL(direct.events);
    TEST_ASSERT_TRUE(direct.events[0].time == 0.0F);
    TEST_ASSERT_EQUAL_HEX32(0x11111111U, direct.events[0].id);
    TEST_ASSERT_TRUE(direct.events[1].time == 0.5F);
    TEST_ASSERT_EQUAL_HEX32(0x22222222U, direct.events[1].id);

    const uint32_t id = nt_skeletal_assets_activate_clip(payload, (uint32_t)wire_u64);
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, id);
    const nt_skeletal_clip_t *act = nt_skeletal_assets_clip(publish_clip(id));
    memset(payload, 0xA5, (size_t)wire_u64); /* copy-out proof */
    TEST_ASSERT_NOT_NULL(act->root_samples);
    TEST_ASSERT_EQUAL_MEMORY(k_rm, act->root_samples, sizeof(k_rm));
    TEST_ASSERT_EQUAL_UINT16(2U, act->event_count);
    TEST_ASSERT_EQUAL_HEX32(0x22222222U, act->events[1].id);

    nt_skeletal_assets_deactivate(id);
    free(storage);
    free(payload);

    /* Combined clip: sampled T + Q row (odd q_index = 3 bytes puts wire root_samples
     * and events at odd byte offsets) + trailing 4-byte storage canary after u16 joint tables. */
    NtAnmHeader comb = fixture_header();
    comb.n_t = 1;
    comb.n_q = 1;
    comb.n_s = 0;
    comb.has_root_curve = 1;
    comb.event_count = 2;
    const uint64_t comb_wire = nt_anm_size(&comb);
    const uint64_t comb_dec = nt_anm_decoded_size(&comb);
    uint8_t *cpay = (uint8_t *)calloc((size_t)comb_wire, 1U);
    uint8_t *csto = (uint8_t *)malloc((size_t)comb_dec + 4U);
    TEST_ASSERT_TRUE(cpay && csto);
    memset(csto, 0xCD, (size_t)comb_dec + 4U);
    uint8_t *cw = cpay;
    memcpy(cw, &comb, sizeof(comb));
    cw += sizeof(comb);
    memcpy(cw, k_base, sizeof(k_base));
    cw += sizeof(k_base);
    cw += 24U;                  /* t_range (lo=0, step=0) */
    cw += (size_t)SAMPLES * 6U; /* t_rows (zeros) */
    cw += (size_t)SAMPLES * 6U; /* q_rows (zeros -> identity with k=3) */
    memset(cw, 3, SAMPLES);     /* q_index: 3 bytes (odd offset!) */
    cw += SAMPLES;
    memcpy(cw, k_rm, sizeof(k_rm));
    cw += sizeof(k_rm);
    memcpy(cw, k_ev, sizeof(k_ev));
    cw += sizeof(k_ev);
    const uint16_t j_tables[2] = {1U, 0U}; /* t_joint[0]=1, q_joint[0]=0 */
    memcpy(cw, j_tables, sizeof(j_tables));

    nt_skeletal_clip_t cdirect;
    nt_skeletal_clip_decode(cpay, csto, (size_t)comb_dec, &cdirect);
    TEST_ASSERT_NOT_NULL(cdirect.blocks);
    TEST_ASSERT_NOT_NULL(cdirect.t_joint);
    TEST_ASSERT_NOT_NULL(cdirect.q_joint);
    TEST_ASSERT_EQUAL_UINT16(1U, cdirect.t_joint[0]);
    TEST_ASSERT_EQUAL_UINT16(0U, cdirect.q_joint[0]);
    TEST_ASSERT_EQUAL_MEMORY(k_rm, cdirect.root_samples, sizeof(k_rm));
    TEST_ASSERT_EQUAL_HEX32(0x22222222U, cdirect.events[1].id);
    for (uint32_t k = 0; k < 4U; ++k) {
        TEST_ASSERT_EQUAL_UINT8(0xCDU, csto[(size_t)comb_dec + k]);
    }
    const uint32_t cid = nt_skeletal_assets_activate_clip(cpay, (uint32_t)comb_wire);
    TEST_ASSERT_NOT_EQUAL_UINT32(0U, cid);
    nt_skeletal_assets_deactivate(cid);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    /* Corrupt trailing q_joint past joint_count: activator reads data + size - 2*rows. */
    const uint16_t bad_j = JOINTS;
    memcpy(cpay + comb_wire - sizeof(bad_j), &bad_j, sizeof(bad_j));
    NT_TEST_EXPECT_ASSERT((void)nt_skeletal_assets_activate_clip(cpay, (uint32_t)comb_wire));
#endif
    free(csto);
    free(cpay);
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
/* The decoded storage must hold the whole clip and be 4-aligned. */
void test_decoder_rejects_small_or_misaligned_storage(void) {
    _Alignas(4) uint8_t payload[WIRE_BYTES];
    (void)fixture_wire(payload);
    uint8_t *storage = (uint8_t *)malloc(STORAGE_BYTES + 1U);
    TEST_ASSERT_NOT_NULL(storage);
    nt_skeletal_clip_t clip;
    NT_TEST_EXPECT_ASSERT(nt_skeletal_clip_decode(payload, storage, STORAGE_BYTES - 1U, &clip));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "storage_size"));
    NT_TEST_EXPECT_ASSERT(nt_skeletal_clip_decode(payload, storage + 1, STORAGE_BYTES, &clip));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "4-aligned"));
    free(storage);
}

void test_expanded_size_limit_precedes_array_access(void) {
    _Alignas(4) NtAnmHeader header = fixture_header();
    header.joint_count = 1;
    header.sample_count = 400000000U;
    header.duration = 1.0F;
    header.n_t = 1;
    header.n_q = 0;
    header.n_s = 0;
    TEST_ASSERT_TRUE(nt_anm_size(&header) == UINT64_C(2400000114));
    TEST_ASSERT_TRUE(nt_anm_decoded_size(&header) == UINT64_C(4800000042));
    /* Only the header is backed: the limit check must precede any array
     * access even when the declared wire size itself fits uint32. */
    NT_TEST_EXPECT_ASSERT(nt_skeletal_assets_activate_clip((const uint8_t *)&header, UINT32_C(2400000114)));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "UINT32_MAX"));
}
#endif

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_literal_wire_decodes_and_activates);
    RUN_TEST(test_static_clip_preserves_base_and_has_no_blocks);
    RUN_TEST(test_clip_with_root_motion_and_events_decodes_and_activates);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_decoder_rejects_small_or_misaligned_storage);
    RUN_TEST(test_expanded_size_limit_precedes_array_access);
#endif
    return UNITY_END();
}
