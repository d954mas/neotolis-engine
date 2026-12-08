/* Clip import from glTF: what nt_builder_add_scene_clip ships for the animated
 * fixture of rigged_glb.c -- grid samples and base-pose constants -- and
 * what its report and bounds measure, each checked against an evaluation of
 * the fixture's curves written here from their closed forms, never through the
 * builder's own evaluator. The Khronos assets pin the importer on real data. */

/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Windows SDK must be included early (before stdnoreturn.h from C17 headers) */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

/* clang-format off */
#include "nt_builder.h"
#include "nt_builder_internal.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_skeletal_format.h"
#include "nt_vertex_locations.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "meshwire/nt_meshwire.h"
#include "skeletal/nt_skeletal.h"
#include "test_helpers/build_assert_trap.h"
#include "test_helpers/rigged_glb.h"
#include "unity.h"
/* clang-format on */

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0755)
#endif

#define TMP_DIR "build/tests/tmp"
#define RIG_GLB TMP_DIR "/clip_rig.glb"
#define OTHER_GLB TMP_DIR "/clip_other.glb"
#define PACK_PATH TMP_DIR "/builder_clip.ntpack"
#define CLIP_ID "clips/fixture"
#define FPS 24.0F
#define GRID 25U /* round(1.0 * 24) + 1 */
#define FPS_COARSE 10.0F
#define GRID_COARSE 11U /* the 0.25 / 0.75 keys fall between grid samples (they are still quarter points) */
#define SUBSAMPLES 3U
#define QUARTER_PI 0.78539816339744830962 /* pi / 4: the half-angle of one 90 degree key step */
#define Q_BITS 16U                        /* precision of the fixture export */
/* Quantization bounds at 16 bits: half the step of the widest extent (Joint2
 * T stays inside [0, 5), the Joint3 S row spans [1, 2]) plus a float ulp, and
 * |dq| = 2 sin(angle / 4) for the 141 deg / 32767 Q bound. */
#define T_TOLERANCE ((5.0 / 65535.0 / 2.0) + 1e-6)
#define S_TOLERANCE ((1.0 / 65535.0 / 2.0) + 1e-6)
#define Q_TOLERANCE 4e-5

// #region log sink
static uint32_t s_log_warnings;
static char s_log_last[NT_LOG_BUF_SIZE];

static void log_sink(nt_log_level_t level, const char *domain, const char *msg, void *user) {
    (void)domain;
    (void)user;
    if (level >= NT_LOG_LEVEL_WARN) {
        s_log_warnings++;
        (void)snprintf(s_log_last, sizeof(s_log_last), "%s", msg);
    }
}

void setUp(void) {
    (void)MKDIR("build");
    (void)MKDIR("build/tests");
    (void)MKDIR(TMP_DIR);
    s_log_warnings = 0;
    s_log_last[0] = '\0';
    nt_log_add_sink(log_sink, NULL);
}
/* A Unity failure inside a trapped call leaves the trap installed; the next
 * NT_BUILD_ASSERT must abort, not jump into a dead frame. */
void tearDown(void) {
    nt_log_remove_sink(log_sink, NULL);
    nt_build_assert_handler = NULL;
}
// #endregion

// #region helpers
static uint32_t f32_bits(float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}
#define ASSERT_F32(expected, actual) TEST_ASSERT_EQUAL_HEX32(f32_bits(expected), f32_bits(actual))

static void assert_close(double expected, double actual, double tolerance) {
    if (!(fabs(expected - actual) <= tolerance)) { /* NaN fails too */
        char msg[128];
        (void)snprintf(msg, sizeof(msg), "expected %.9g, got %.9g", expected, actual);
        TEST_FAIL_MESSAGE(msg);
    }
}

/* The payload of the pack's asset with this resource id, so a test reads the
 * bytes the build shipped. Caller frees. */
static uint8_t *read_pack_asset(const char *pack_path, const char *resource_id, uint8_t asset_type, uint32_t *out_size) {
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL(0, fseek(f, 0, SEEK_END));
    const long file_size = ftell(f);
    TEST_ASSERT_TRUE(file_size > (long)sizeof(NtPackHeader));
    TEST_ASSERT_EQUAL(0, fseek(f, 0, SEEK_SET));
    uint8_t *file = (uint8_t *)malloc((size_t)file_size);
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL((size_t)file_size, fread(file, 1, (size_t)file_size, f));
    (void)fclose(f);

    const uint64_t want = nt_hash64_str(resource_id).value;
    NtPackHeader hdr;
    memcpy(&hdr, file, sizeof(hdr));
    for (uint16_t i = 0; i < hdr.asset_count; i++) {
        NtAssetEntry entry;
        memcpy(&entry, file + sizeof(NtPackHeader) + ((size_t)i * sizeof(NtAssetEntry)), sizeof(entry));
        if (entry.resource_id != want || entry.asset_type != asset_type) {
            continue;
        }
        TEST_ASSERT_TRUE((size_t)entry.offset + entry.size <= (size_t)file_size);
        /* The view reads the arrays in place, so the copy is 4-aligned like a
         * pack asset. */
        uint8_t *payload = (uint8_t *)malloc(entry.size);
        TEST_ASSERT_NOT_NULL(payload);
        memcpy(payload, file + entry.offset, entry.size);
        free(file);
        *out_size = entry.size;
        return payload;
    }
    free(file);
    TEST_FAIL_MESSAGE("the pack holds no asset with the requested id");
    return NULL;
}

static uint8_t *read_pack_clip(const char *pack_path, const char *resource_id, uint32_t *out_size) {
    uint8_t *payload = read_pack_asset(pack_path, resource_id, (uint8_t)NT_ASSET_CLIP, out_size);
    NtAnmHeader h;
    memcpy(&h, payload, sizeof(h));
    TEST_ASSERT_EQUAL_UINT64(*out_size, nt_anm_size(&h));
    return payload;
}

/* One fixture export: writes the glb with opts (rig and clip from the same
 * file unless clip_opts differs), imports the rig, exports the clip "Clip" and
 * reads it back. The scene and rig stay alive for the caller. */
typedef struct {
    nt_glb_scene_t scene;
    nt_glb_scene_t clip_scene;
    nt_builder_rig_t rig;
    nt_builder_clip_report_t report;
    uint8_t *payload;
    void *decoded;
    uint32_t payload_size;
    nt_skeletal_clip_t view;
} fixture_export_t;

static void fixture_export_bits(fixture_export_t *fx, const rigged_glb_opts_t *rig_opts, const rigged_glb_opts_t *clip_opts, float fps, uint32_t q_bits) {
    memset(fx, 0, sizeof(*fx));
    rigged_glb_write(RIG_GLB, rig_opts);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&fx->scene, RIG_GLB));
    nt_builder_import_rig(&fx->scene, 0, &fx->rig);
    const nt_glb_scene_t *clip_scene = &fx->scene;
    if (clip_opts != rig_opts) {
        rigged_glb_write(OTHER_GLB, clip_opts);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&fx->clip_scene, OTHER_GLB));
        clip_scene = &fx->clip_scene;
    }

    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    TEST_ASSERT_NOT_NULL(ctx);
    const nt_builder_clip_opts_t c_opts = {.sample_fps = fps, .q_bits = q_bits};
    nt_builder_add_scene_clip(ctx, clip_scene, "Clip", &fx->rig, CLIP_ID, &c_opts, &fx->report);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    fx->payload = read_pack_clip(PACK_PATH, CLIP_ID, &fx->payload_size);
    NtAnmHeader header;
    memcpy(&header, fx->payload, sizeof(header));
    const size_t decoded_size = (size_t)nt_anm_decoded_size(&header);
    fx->decoded = malloc(decoded_size);
    TEST_ASSERT_NOT_NULL(fx->decoded);
    nt_skeletal_clip_decode(fx->payload, fx->decoded, decoded_size, &fx->view);
}

static void fixture_export(fixture_export_t *fx, const rigged_glb_opts_t *rig_opts, const rigged_glb_opts_t *clip_opts) { fixture_export_bits(fx, rig_opts, clip_opts, FPS, Q_BITS); }

static void fixture_free(fixture_export_t *fx) {
    free(fx->decoded);
    free(fx->payload);
    nt_builder_free_rig(&fx->rig);
    nt_builder_free_glb_scene(&fx->clip_scene);
    nt_builder_free_glb_scene(&fx->scene);
}

static uint16_t joint_named(const nt_skeletal_skeleton_t *skel, const char *name) {
    const uint32_t id = nt_hash32_str(name).value;
    for (uint16_t j = 0; j < skel->joint_count; j++) {
        if (skel->joint_id[j] == id) {
            return j;
        }
    }
    TEST_FAIL_MESSAGE("no joint carries that name");
    return 0;
}

/* Row k of a sampled table whose joint is j, or UINT32_MAX. */
static uint32_t sampled_row(const uint16_t *table, uint16_t count, uint16_t j) {
    for (uint16_t k = 0; k < count; k++) {
        if (table[k] == j) {
            return k;
        }
    }
    return UINT32_MAX;
}

static void assert_rounded_up(double expected, float actual);

static size_t stride_of(const nt_skeletal_clip_t *view) { return ((size_t)3U * view->n_t) + ((size_t)4U * view->n_q) + ((size_t)3U * view->n_s); }

static double grid_time(uint32_t i, uint32_t n) { return ((double)i * (double)RIGGED_GLB_ANIM_DURATION) / (double)(n - 1U); }
// #endregion

// #region reference curves
/* The fixture's curves from their closed forms (rigged_glb.h). Rotations about
 * Z by an angle a are (0, 0, sin(a/2), cos(a/2)). */
/* q and -q are one rotation: the importer keeps whichever hemisphere the
 * shortest path or the held key lands in, so rotations compare up to sign. */
static void assert_rotation_close(const double *ref, const float *actual, double tolerance) {
    double dot = 0.0;
    for (int c = 0; c < 4; c++) {
        dot += ref[c] * (double)actual[c];
    }
    const double sign = (dot < 0.0) ? -1.0 : 1.0;
    for (int c = 0; c < 4; c++) {
        assert_close(sign * ref[c], (double)actual[c], tolerance);
    }
}

/* Joint1 rotation: a spherical interpolation of rotations about one axis is a
 * linear interpolation of the angle, so the reference is the angle itself. */
static void ref_j1_q(double t, double *out) {
    double half_angle = 0.0;
    if (t >= 0.5) {
        half_angle = QUARTER_PI + ((fmin(t, 1.0) - 0.5) / 0.5 * QUARTER_PI);
    } else if (t >= 0.25) {
        half_angle = ((t - 0.25) / 0.25) * QUARTER_PI;
    }
    out[0] = 0.0;
    out[1] = 0.0;
    out[2] = sin(half_angle);
    out[3] = cos(half_angle);
}

/* Joint2 translation: the glTF cubic in its Bezier form, p0, p0 + m0/3,
 * p1 - m1/3, p1 with m the interval-scaled tangents, evaluated by de
 * Casteljau -- a different arithmetic route to the same curve. */
static void ref_j2_t(double t, double *out) {
    static const double p0[3] = {0.0, 0.0, 0.0};
    static const double p1[3] = {1.0, 2.0, 4.0};
    static const double out_tangent[3] = {8.0, 0.0, 0.0};
    static const double in_tangent[3] = {-8.0, -8.0, -8.0};
    if (t <= 0.25) {
        memcpy(out, p0, sizeof(p0));
        return;
    }
    if (t >= 0.75) {
        memcpy(out, p1, sizeof(p1));
        return;
    }
    const double dt = 0.5;
    const double u = (t - 0.25) / dt;
    for (int c = 0; c < 3; c++) {
        double b[4] = {p0[c], p0[c] + (dt * out_tangent[c] / 3.0), p1[c] - (dt * in_tangent[c] / 3.0), p1[c]};
        for (int level = 3; level > 0; level--) {
            for (int i = 0; i < level; i++) {
                b[i] = ((1.0 - u) * b[i]) + (u * b[i + 1]);
            }
        }
        out[c] = b[0];
    }
}

/* Joint2 rotation: the same Bezier route on the quaternion components, then
 * normalized, as the glTF rules require of a cubic rotation. */
static void ref_j2_q(double t, double *out) {
    static const double q0[4] = {0.0, 0.0, 0.0, 1.0};
    static const double q1[4] = {0.0, 0.0, 1.0, 0.0};
    static const double m[4] = {0.0, 0.0, 2.0, 0.0};
    const double u = fmin(fmax(t, 0.0), 1.0);
    double len2 = 0.0;
    for (int c = 0; c < 4; c++) {
        double b[4] = {q0[c], q0[c] + (m[c] / 3.0), q1[c] - (m[c] / 3.0), q1[c]};
        for (int level = 3; level > 0; level--) {
            for (int i = 0; i < level; i++) {
                b[i] = ((1.0 - u) * b[i]) + (u * b[i + 1]);
            }
        }
        out[c] = b[0];
        len2 += b[0] * b[0];
    }
    for (int c = 0; c < 4; c++) {
        out[c] /= sqrt(len2);
    }
}

static void ref_j3_s(double t, double *out) {
    const double v = (t >= 0.75) ? 2.0 : 1.0;
    out[0] = v;
    out[1] = v;
    out[2] = v;
}

/* The exact local pose of every joint at t: rest, with the animated channels
 * replaced by the reference curves cast to float, as the builder does. */
static void ref_local_pose(const nt_skeletal_skeleton_t *skel, double t, bool step_only, nt_skeletal_trs_t *out) {
    memcpy(out, skel->rest, (size_t)skel->joint_count * sizeof(nt_skeletal_trs_t));
    double v[4];
    if (!step_only) {
        ref_j1_q(t, v);
        for (int c = 0; c < 4; c++) {
            out[joint_named(skel, "Joint1")].q[c] = (float)v[c];
        }
        ref_j2_t(t, v);
        for (int c = 0; c < 3; c++) {
            out[joint_named(skel, "Joint2")].t[c] = (float)v[c];
        }
        ref_j2_q(t, v);
        for (int c = 0; c < 4; c++) {
            out[joint_named(skel, "Joint2")].q[c] = (float)v[c];
        }
    }
    ref_j3_s(t, v);
    for (int c = 0; c < 3; c++) {
        out[joint_named(skel, "Joint3")].s[c] = (float)v[c];
    }
    out[joint_named(skel, "Joint4")].t[1] = 0.5F;
}

/* The dense set the importer measures over, built from the formula the spec
 * pins: grid times, three interior sub-samples per interval at (4i + k) / 4
 * of the grid, and every authored key time. Sorted, unique; returns the count. */
static uint32_t ref_dense_times(bool step_only, uint32_t grid, double *out) {
    static const double k_keys[] = {0.0, 0.25, 0.5, 1.0, 0.25, 0.75, 0.0, 1.0, 0.25, 0.75, 0.0, 1.0};
    uint32_t n = 0;
    for (uint32_t i = 0; i < grid; i++) {
        out[n++] = grid_time(i, grid);
        if (i + 1U < grid) {
            for (uint32_t k = 1; k <= SUBSAMPLES; k++) {
                out[n++] = (((4.0 * (double)i) + (double)k) * (double)RIGGED_GLB_ANIM_DURATION) / (4.0 * (double)(grid - 1U));
            }
        }
    }
    const uint32_t key_count = step_only ? 4U : 12U;
    for (uint32_t k = 0; k < key_count; k++) {
        out[n++] = step_only ? k_keys[8 + k] : k_keys[k];
    }
    /* Insertion sort and dedupe; the set is about a hundred entries. */
    for (uint32_t i = 1; i < n; i++) {
        const double v = out[i];
        uint32_t j = i;
        while (j > 0 && out[j - 1U] > v) {
            out[j] = out[j - 1U];
            j--;
        }
        out[j] = v;
    }
    uint32_t m = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (i == 0 || out[i] != out[m - 1U]) {
            out[m++] = out[i];
        }
    }
    return m;
}
// #endregion

// #region grid and modes
/* Every grid time reproduces its decoded block bit for bit through the runtime
 * sampler, and the decoded blocks are the reference curves within the 16-bit
 * quantization bound. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_grid_samples_reproduce_the_source(void) {
    const rigged_glb_opts_t opts = {.animation = true};
    fixture_export_t fx;
    fixture_export(&fx, &opts, &opts);
    const nt_skeletal_clip_t *view = &fx.view;
    const nt_skeletal_skeleton_t *skel = &fx.rig.skeleton;
    TEST_ASSERT_EQUAL_UINT32(0, s_log_warnings);
    TEST_ASSERT_EQUAL_UINT32(GRID, view->sample_count);
    TEST_ASSERT_TRUE(view->duration == (double)RIGGED_GLB_ANIM_DURATION);
    TEST_ASSERT_EQUAL_HEX64(skel->rig_compat_id.value, view->rig_compat_id.value);
    TEST_ASSERT_EQUAL_UINT16(skel->joint_count, view->joint_count);

    const uint16_t j1 = joint_named(skel, "Joint1");
    const uint16_t j2 = joint_named(skel, "Joint2");
    const uint32_t q1_row = sampled_row(view->q_joint, view->n_q, j1);
    const uint32_t t2_row = sampled_row(view->t_joint, view->n_t, j2);
    const uint32_t q2_row = sampled_row(view->q_joint, view->n_q, j2);
    TEST_ASSERT_TRUE(q1_row != UINT32_MAX && t2_row != UINT32_MAX && q2_row != UINT32_MAX);
    TEST_ASSERT_EQUAL_UINT16(1, view->n_t);
    TEST_ASSERT_EQUAL_UINT16(2, view->n_q);
    TEST_ASSERT_EQUAL_UINT16(1, view->n_s); /* the Joint3 STEP scale, on the grid */

    nt_skeletal_trs_t *pose = (nt_skeletal_trs_t *)calloc(skel->joint_count, sizeof(nt_skeletal_trs_t));
    TEST_ASSERT_NOT_NULL(pose);
    for (uint32_t i = 0; i < GRID; i++) {
        const double t = grid_time(i, GRID);
        nt_skeletal_sample(view, t, pose);
        const float *block = view->blocks + ((size_t)i * stride_of(view));
        const float *t2 = block + ((size_t)3U * t2_row);
        const float *q1 = block + ((size_t)3U * view->n_t) + ((size_t)4U * q1_row);
        const float *q2 = block + ((size_t)3U * view->n_t) + ((size_t)4U * q2_row);
        for (int c = 0; c < 3; c++) {
            ASSERT_F32(t2[c], pose[j2].t[c]);
        }
        for (int c = 0; c < 4; c++) {
            ASSERT_F32(q1[c], pose[j1].q[c]);
            ASSERT_F32(q2[c], pose[j2].q[c]);
        }

        double ref[4];
        ref_j2_t(t, ref);
        for (int c = 0; c < 3; c++) {
            assert_close(ref[c], (double)t2[c], T_TOLERANCE);
        }

        ref_j1_q(t, ref);
        assert_rotation_close(ref, q1, Q_TOLERANCE);
        ref_j2_q(t, ref);
        assert_rotation_close(ref, q2, Q_TOLERANCE);
    }
    /* Grid 8, a third of the way to 90 degrees: slerp sin 15 = 0.2588, nlerp
     * 0.2527. Grid 16, a third of the way from 90 to the (0, 0, -1, 0) key:
     * the short way is 120 degrees, (sin 60, cos 60); the long way lands elsewhere. */
    const float *q1_8 = view->blocks + ((size_t)8U * stride_of(view)) + ((size_t)3U * view->n_t) + ((size_t)4U * q1_row);
    assert_close(0.25881905, (double)q1_8[2], Q_TOLERANCE);
    const float *q1_16 = view->blocks + ((size_t)16U * stride_of(view)) + ((size_t)3U * view->n_t) + ((size_t)4U * q1_row);
    assert_close(0.8660254, fabs((double)q1_16[2]), Q_TOLERANCE);
    assert_close(0.5, fabs((double)q1_16[3]), Q_TOLERANCE);
    free(pose);
    fixture_free(&fx);
}

/* The base pose read from the shipped view: the rig's rest, with the still
 * Joint4 translation written in and nothing else; the Joint3 STEP scale is a
 * row on the grid, held between its grid samples. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_still_channels_land_in_the_base_and_steps_on_the_grid(void) {
    const rigged_glb_opts_t opts = {.animation = true};
    fixture_export_t fx;
    fixture_export(&fx, &opts, &opts);
    const nt_skeletal_clip_t *view = &fx.view;
    const nt_skeletal_skeleton_t *skel = &fx.rig.skeleton;
    const uint16_t j3 = joint_named(skel, "Joint3");
    const uint16_t j4 = joint_named(skel, "Joint4");

    for (uint16_t j = 0; j < skel->joint_count; j++) {
        if (j == j4) {
            ASSERT_F32(0.0F, view->base[j].t[0]);
            ASSERT_F32(0.5F, view->base[j].t[1]);
            ASSERT_F32(0.0F, view->base[j].t[2]);
            TEST_ASSERT_EQUAL_MEMORY(skel->rest[j].q, view->base[j].q, sizeof(view->base[j].q));
            TEST_ASSERT_EQUAL_MEMORY(skel->rest[j].s, view->base[j].s, sizeof(view->base[j].s));
            continue;
        }
        TEST_ASSERT_EQUAL_MEMORY(&skel->rest[j], &view->base[j], sizeof(view->base[j]));
    }
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, sampled_row(view->t_joint, view->n_t, j4));
    const uint32_t s3_row = sampled_row(view->s_joint, view->n_s, j3);
    TEST_ASSERT_TRUE(s3_row != UINT32_MAX);

    /* Grid times 12, 18 and 24 of the 24 fps grid: before the 0.75 key, on it,
     * and at the end; a sub-sample inside the interval before the key lerps. */
    nt_skeletal_trs_t pose[RIGGED_GLB_NODE_COUNT];
    TEST_ASSERT_TRUE(skel->joint_count <= RIGGED_GLB_NODE_COUNT);
    nt_skeletal_sample(view, 0.5, pose);
    for (int c = 0; c < 3; c++) {
        ASSERT_F32(1.0F, pose[j3].s[c]);
        ASSERT_F32(skel->rest[joint_named(skel, "Joint0")].t[c], pose[joint_named(skel, "Joint0")].t[c]);
    }
    nt_skeletal_sample(view, 0.75, pose);
    for (int c = 0; c < 3; c++) {
        assert_close(2.0, (double)pose[j3].s[c], S_TOLERANCE);
    }
    nt_skeletal_sample(view, 1.0, pose);
    for (int c = 0; c < 3; c++) {
        assert_close(2.0, (double)pose[j3].s[c], S_TOLERANCE);
    }
    nt_skeletal_sample(view, grid_time(17, GRID) + (0.5 / 24.0), pose);
    TEST_ASSERT_TRUE(pose[j3].s[0] > 1.0F && pose[j3].s[0] < 2.0F);
    fixture_free(&fx);
}

/* q and -q are one rotation: a channel whose grid samples are identity up to
 * the held tail of -identity is still, so it folds into the base as its first
 * sample instead of shipping a row. */
void test_a_rotation_held_as_its_own_negation_folds_into_the_base(void) {
    const rigged_glb_opts_t opts = {.animation_negated_last_key = true};
    fixture_export_t fx;
    fixture_export(&fx, &opts, &opts);
    const nt_skeletal_skeleton_t *skel = &fx.rig.skeleton;
    const uint16_t j1 = joint_named(skel, "Joint1");
    TEST_ASSERT_EQUAL_UINT32(0, s_log_warnings);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, sampled_row(fx.view.q_joint, fx.view.n_q, j1));
    TEST_ASSERT_EQUAL_UINT16(1, fx.view.n_q); /* the Joint2 cubic rotation still moves */
    ASSERT_F32(0.0F, fx.view.base[j1].q[0]);
    ASSERT_F32(0.0F, fx.view.base[j1].q[1]);
    ASSERT_F32(0.0F, fx.view.base[j1].q[2]);
    ASSERT_F32(1.0F, fx.view.base[j1].q[3]);
    fixture_free(&fx);
}
// #endregion

// #region report and bounds
/* The report's maxima and the header bounds, recomputed here over the same
 * dense set with the reference curves, the runtime sampler and FK. */
typedef struct {
    double lin, lin_time;
    uint16_t lin_joint;
    double t, t_time;
    uint16_t t_joint;
    double r_joints, r_root, s_max;
} ref_measure_t;

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void ref_measure(const fixture_export_t *fx, bool step_only, uint32_t grid, ref_measure_t *m) {
    const nt_skeletal_skeleton_t *skel = &fx->rig.skeleton;
    const uint16_t joints = skel->joint_count;
    memset(m, 0, sizeof(*m));
    double *times = (double *)malloc((((size_t)grid * 4U) + 16U) * sizeof(double));
    nt_skeletal_trs_t *local_rt = (nt_skeletal_trs_t *)calloc(joints, sizeof(nt_skeletal_trs_t));
    nt_skeletal_trs_t *local_ex = (nt_skeletal_trs_t *)calloc(joints, sizeof(nt_skeletal_trs_t));
    nt_skeletal_mat34_t *g_rt = (nt_skeletal_mat34_t *)calloc(joints, sizeof(nt_skeletal_mat34_t));
    nt_skeletal_mat34_t *g_ex = (nt_skeletal_mat34_t *)calloc(joints, sizeof(nt_skeletal_mat34_t));
    double *stretch = (double *)calloc(joints, sizeof(double));
    TEST_ASSERT_TRUE(times && local_rt && local_ex && g_rt && g_ex && stretch);
    const uint32_t n = ref_dense_times(step_only, grid, times);
    for (uint32_t i = 0; i < n; i++) {
        const double time = times[i];
        nt_skeletal_sample(&fx->view, time, local_rt);
        ref_local_pose(skel, time, step_only, local_ex);
        nt_skeletal_fk(skel, local_rt, g_rt, 0, joints);
        nt_skeletal_fk(skel, local_ex, g_ex, 0, joints);
        for (uint16_t j = 0; j < joints; j++) {
            double lin2 = 0.0;
            double dt2 = 0.0;
            double origin2 = 0.0;
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++) {
                    const double d = (double)g_rt[j].r[r][c] - (double)g_ex[j].r[r][c];
                    lin2 += d * d;
                }
                const double d = (double)g_rt[j].r[r][3] - (double)g_ex[j].r[r][3];
                dt2 += d * d;
                origin2 += (double)g_rt[j].r[r][3] * (double)g_rt[j].r[r][3];
            }
            if (sqrt(lin2) > m->lin) {
                m->lin = sqrt(lin2);
                m->lin_time = time;
                m->lin_joint = j;
            }
            if (sqrt(dt2) > m->t) {
                m->t = sqrt(dt2);
                m->t_time = time;
                m->t_joint = j;
            }
            if (sqrt(origin2) > m->r_joints) {
                m->r_joints = sqrt(origin2);
            }
            const uint16_t parent = skel->parent[j];
            const float *s = local_rt[j].s;
            const double smax = fmax(fabs((double)s[0]), fmax(fabs((double)s[1]), fabs((double)s[2])));
            stretch[j] = ((parent == NT_SKELETAL_NO_PARENT) ? 1.0 : stretch[parent]) * smax;
            if (stretch[j] > m->s_max) {
                m->s_max = stretch[j];
            }
            if (parent == NT_SKELETAL_NO_PARENT) {
                const float *t = local_rt[j].t;
                const double root = sqrt(((double)t[0] * (double)t[0]) + ((double)t[1] * (double)t[1]) + ((double)t[2] * (double)t[2]));
                if (root > m->r_root) {
                    m->r_root = root;
                }
            }
        }
    }
    free(stretch);
    free(g_ex);
    free(g_rt);
    free(local_ex);
    free(local_rt);
    free(times);
}

/* A double bound stored as float rounds towards +infinity. */
static void assert_rounded_up(double expected, float actual) {
    float f = (float)expected;
    if ((double)f < expected) {
        f = nextafterf(f, INFINITY);
    }
    ASSERT_F32(f, actual);
}

/* The largest joint-origin distance over the authored key times alone: the
 * curves' extremes between keys are what the dense set must add to it. */
static double ref_r_joints_at_keys(const fixture_export_t *fx) {
    static const double k_key_times[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
    const nt_skeletal_skeleton_t *skel = &fx->rig.skeleton;
    nt_skeletal_trs_t local[RIGGED_GLB_NODE_COUNT];
    nt_skeletal_mat34_t global[RIGGED_GLB_NODE_COUNT];
    TEST_ASSERT_TRUE(skel->joint_count <= RIGGED_GLB_NODE_COUNT);
    double r = 0.0;
    for (uint32_t k = 0; k < 5; k++) {
        ref_local_pose(skel, k_key_times[k], false, local);
        nt_skeletal_fk(skel, local, global, 0, skel->joint_count);
        for (uint16_t j = 0; j < skel->joint_count; j++) {
            double origin2 = 0.0;
            for (int row = 0; row < 3; row++) {
                origin2 += (double)global[j].r[row][3] * (double)global[j].r[row][3];
            }
            r = fmax(r, sqrt(origin2));
        }
    }
    return r;
}

static void check_report(float fps, uint32_t grid, uint32_t q_bits) {
    const rigged_glb_opts_t opts = {.animation = true};
    fixture_export_t fx;
    fixture_export_bits(&fx, &opts, &opts, fps, q_bits);
    ref_measure_t m;
    ref_measure(&fx, false, grid, &m);

    TEST_ASSERT_EQUAL_UINT32(grid, fx.report.sample_count);
    ASSERT_F32(RIGGED_GLB_ANIM_DURATION, fx.report.duration);
    /* The grid misses the Hermite bulge and the slerp arc between samples, so
     * both errors are real numbers, not zeros that any report would match. */
    TEST_ASSERT_TRUE(m.lin > 1e-4 && m.t > 1e-4);
    assert_close(m.lin, (double)fx.report.cpu_error_lin, 1e-6 * m.lin);
    assert_close(m.t, (double)fx.report.cpu_error_t, 1e-6 * m.t);
    TEST_ASSERT_TRUE(m.lin_time == fx.report.worst_time_lin);
    TEST_ASSERT_TRUE(m.t_time == fx.report.worst_time_t);
    TEST_ASSERT_EQUAL_UINT16(m.lin_joint, fx.report.worst_joint_lin);
    TEST_ASSERT_EQUAL_UINT16(m.t_joint, fx.report.worst_joint_t);
    fixture_free(&fx);
}

/* At 10 fps the 0.25 / 0.75 keys fall between grid samples, but still on
 * quarter points; the Khronos Run worst times pin the authored-key insertion. */
void test_report_matches_an_independent_measurement(void) {
    check_report(FPS, GRID, Q_BITS);
    check_report(FPS_COARSE, GRID_COARSE, Q_BITS);
}

/* The report and the bounds measure the decoded clip at any precision: at 8
 * bits the quantization error is part of what both see. */
void test_report_and_bounds_measure_a_coarse_clip(void) {
    check_report(FPS, GRID, 8U);
    const rigged_glb_opts_t opts = {.animation = true, .root_translation = true};
    fixture_export_t fx;
    fixture_export_bits(&fx, &opts, &opts, FPS, 8U);
    ref_measure_t m;
    ref_measure(&fx, false, GRID, &m);
    assert_rounded_up(m.r_joints, fx.view.r_joints);
    assert_rounded_up(m.r_root, fx.view.r_root);
    assert_rounded_up(m.s_max, fx.view.s_max);
    fixture_free(&fx);
}

/* A STEP source is evaluated onto the grid like every other one, so the hold
 * between its last grid sample before a key and the key shows in the report:
 * the worst error sits at the last sub-sample of that interval. */
void test_a_step_source_samples_on_the_grid(void) {
    const rigged_glb_opts_t opts = {.animation_step_only = true};
    fixture_export_t fx;
    fixture_export(&fx, &opts, &opts);
    TEST_ASSERT_EQUAL_UINT32(GRID, fx.view.sample_count);
    TEST_ASSERT_NOT_NULL(fx.view.blocks);
    TEST_ASSERT_TRUE(fx.view.n_t == 0 && fx.view.n_q == 0 && fx.view.n_s == 1);
    TEST_ASSERT_TRUE(fx.view.duration == (double)RIGGED_GLB_ANIM_DURATION);
    TEST_ASSERT_EQUAL_UINT32(GRID, fx.report.sample_count);
    ASSERT_F32(RIGGED_GLB_ANIM_DURATION, fx.report.duration);
    TEST_ASSERT_EQUAL_UINT32(0, s_log_warnings);

    ref_measure_t m;
    ref_measure(&fx, true, GRID, &m);
    TEST_ASSERT_TRUE(m.lin > 1e-4 && m.t > 1e-4);
    assert_close(m.lin, (double)fx.report.cpu_error_lin, 1e-6 * m.lin);
    assert_close(m.t, (double)fx.report.cpu_error_t, 1e-6 * m.t);
    TEST_ASSERT_TRUE(m.lin_time == fx.report.worst_time_lin);
    TEST_ASSERT_TRUE(m.t_time == fx.report.worst_time_t);
    /* The 0.75 key is grid sample 18; the runtime lerps 1 -> 2 across the
     * interval before it, so the worst sub-sample is (4 * 17 + 3) / 96 s. */
    TEST_ASSERT_TRUE(fx.report.worst_time_lin == ((4.0 * 17.0) + 3.0) * (double)RIGGED_GLB_ANIM_DURATION / (4.0 * (double)(GRID - 1U)));
    TEST_ASSERT_EQUAL_UINT16(m.lin_joint, fx.report.worst_joint_lin);
    /* Helper's scale 2 times the STEP scale 2 from 0.75 on. */
    assert_close(4.0, (double)fx.view.s_max, 2.0 * S_TOLERANCE);
    ASSERT_F32(0.0F, fx.view.r_root);
    assert_rounded_up(m.r_joints, fx.view.r_joints);
    assert_rounded_up(m.s_max, fx.view.s_max);
    fixture_free(&fx);
}

/* Bounds of the whole rig: Root and Helper are joints, so Helper's scale 2
 * doubles the STEP scale, and Root's (1, -2, 2) translation is the one root
 * translation, 3 from the origin at every time. The Joint2 cubic overshoots
 * its end value between the keys, so r_joints exceeds the key-time maximum. */
void test_bounds_match_the_measurement(void) {
    const rigged_glb_opts_t opts = {.animation = true, .root_translation = true};
    fixture_export_t fx;
    ref_measure_t m;

    fixture_export(&fx, &opts, &opts);
    ref_measure(&fx, false, GRID, &m);
    /* The rounding direction, pinned once on a value a plain cast rounds down. */
    ASSERT_F32(nextafterf(1.0F, 2.0F), nt_builder_round_up(1.0 + 1e-9));
    assert_rounded_up(m.r_joints, fx.view.r_joints);
    assert_rounded_up(m.r_root, fx.view.r_root);
    assert_rounded_up(m.s_max, fx.view.s_max);
    assert_close(4.0, (double)fx.view.s_max, 2.0 * S_TOLERANCE);
    ASSERT_F32(3.0F, fx.view.r_root);
    TEST_ASSERT_TRUE(fx.view.r_joints > 3.0F);
    TEST_ASSERT_TRUE(m.lin > 1e-4 && m.t > 1e-4);
    TEST_ASSERT_TRUE((double)fx.view.r_joints > ref_r_joints_at_keys(&fx)); /* 9.29 against 8.05 */
    fixture_free(&fx);
}
// #endregion

// #region content errors
/* Each knob fires the rule it names, after a diagnostic that names the node. */
#define EXPECT_CLIP_REJECTED(knob_opts, expected, node)                                                                                                                                                \
    do {                                                                                                                                                                                               \
        fixture_export_t fx;                                                                                                                                                                           \
        EXPECT_BUILD_ASSERT_MATCH(fixture_export(&fx, &(knob_opts), &(knob_opts)), expected);                                                                                                          \
        TEST_ASSERT_TRUE_MESSAGE(s_log_warnings > 0, "no diagnostic before the assert");                                                                                                               \
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(s_log_last, node), "the diagnostic does not name the node");                                                                                               \
    } while (0)

void test_channel_outside_the_rig_is_rejected(void) {
    const rigged_glb_opts_t opts = {.animation_outside_rig = true};
    EXPECT_CLIP_REJECTED(opts, "targets a node outside the rig", "MeshNode");
}

void test_morph_weights_channel_is_rejected(void) {
    const rigged_glb_opts_t opts = {.animation_weights = true};
    EXPECT_CLIP_REJECTED(opts, "neither translation, rotation nor scale", "MeshNode");
}

void test_duplicate_channel_is_rejected(void) {
    const rigged_glb_opts_t opts = {.animation_duplicate = true};
    EXPECT_CLIP_REJECTED(opts, "two channels animate one node property", "Joint1");
}

void test_matrix_node_channel_is_rejected(void) {
    const rigged_glb_opts_t opts = {.animation_matrix_node = true};
    EXPECT_CLIP_REJECTED(opts, "animated node carries a matrix", "Helper");
}

/* 1.05 s is 25.2 frames: the clip ships 25 over 1.0417 s, and the key at
 * 1.05 s lies past every grid time, so the scale never reaches it. Only the
 * fraction is logged. */
void test_a_step_key_past_the_snapped_end_is_not_on_the_grid(void) {
    const rigged_glb_opts_t opts = {.animation_step_past_end = true};
    fixture_export_t fx;
    fixture_export(&fx, &opts, &opts);
    TEST_ASSERT_EQUAL_UINT32(26, fx.view.sample_count);
    ASSERT_F32((float)(25.0 / 24.0), fx.report.duration);
    TEST_ASSERT_TRUE(fx.view.duration == (double)fx.report.duration);
    TEST_ASSERT_EQUAL_UINT16(1, fx.view.n_s);
    nt_skeletal_trs_t *pose = (nt_skeletal_trs_t *)calloc(fx.rig.skeleton.joint_count, sizeof(nt_skeletal_trs_t));
    TEST_ASSERT_NOT_NULL(pose);
    nt_skeletal_sample(&fx.view, fx.view.duration, pose);
    for (int c = 0; c < 3; c++) {
        ASSERT_F32(2.0F, pose[joint_named(&fx.rig.skeleton, "Joint3")].s[c]);
    }
    free(pose);
    TEST_ASSERT_EQUAL_UINT32(1, s_log_warnings);
    TEST_ASSERT_NOT_NULL(strstr(s_log_last, "not a whole number"));
    fixture_free(&fx);
}

/* The same names under another parent are a different rig, whatever file
 * they come from; a node's own rest is not compared (the rig supplies it). */
void test_reparented_joint_is_rejected(void) {
    const rigged_glb_opts_t rig_opts = {0};
    const rigged_glb_opts_t clip_opts = {.animation = true, .reparent_joint2 = true};
    fixture_export_t fx;
    EXPECT_BUILD_ASSERT_MATCH(fixture_export(&fx, &rig_opts, &clip_opts), "different parent than the rig");
    TEST_ASSERT_NOT_NULL(strstr(s_log_last, "Joint2"));
}

void test_backwards_key_times_are_rejected(void) {
    const rigged_glb_opts_t opts = {.animation_bad_times = true};
    EXPECT_CLIP_REJECTED(opts, "strictly increasing", "Joint3");
}

void test_cubic_through_the_origin_is_rejected(void) {
    const rigged_glb_opts_t opts = {.animation_cubic_origin = true};
    EXPECT_CLIP_REJECTED(opts, "evaluates outside the float range", "Joint2");
}

void test_bounds_past_float_are_rejected(void) {
    const rigged_glb_opts_t opts = {.animation = true, .root_far_translation = true};
    fixture_export_t fx;
    EXPECT_BUILD_ASSERT_MATCH(fixture_export(&fx, &opts, &opts), "clip bounds overflow float");
}

void test_animation_without_channels_is_rejected(void) {
    const rigged_glb_opts_t opts = {.animation_no_channels = true};
    fixture_export_t fx;
    EXPECT_BUILD_ASSERT_MATCH(fixture_export(&fx, &opts, &opts), "animation has no channels");
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_bad_arguments_are_rejected(void) {
    const rigged_glb_opts_t opts = {.animation = true};
    rigged_glb_write(RIG_GLB, &opts);
    nt_glb_scene_t scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, RIG_GLB));
    nt_builder_rig_t rig;
    nt_builder_import_rig(&scene, 0, &rig);
    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    nt_builder_clip_report_t report;
    const nt_builder_clip_opts_t o_zero = {.sample_fps = 0.0F, .q_bits = Q_BITS};
    const nt_builder_clip_opts_t o_nan = {.sample_fps = NAN, .q_bits = Q_BITS};
    const nt_builder_clip_opts_t o_huge = {.sample_fps = 1e30F, .q_bits = Q_BITS};
    const nt_builder_clip_opts_t o_tiny = {.sample_fps = 1e-40F, .q_bits = Q_BITS};
    const nt_builder_clip_opts_t o_ok = {.sample_fps = FPS, .q_bits = Q_BITS};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_zero, &report), "sample_fps must be finite and positive");
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_nan, &report), "sample_fps must be finite and positive");
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_huge, &report), "overflows the sample grid");
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_tiny, &report), "sample_fps gives no finite grid");
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_ok, NULL), "invalid add_scene_clip args");
    nt_builder_free_pack(ctx);
    nt_builder_free_rig(&rig);
    nt_builder_free_glb_scene(&scene);
}

/* A name no animation carries, and the unnamed animation of a file whose
 * animations all have names: the diagnostic lists the file's animations and
 * ends on the count. */
void test_an_unmatched_name_is_rejected(void) {
    const rigged_glb_opts_t opts = {.animation = true};
    rigged_glb_write(RIG_GLB, &opts);
    nt_glb_scene_t scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, RIG_GLB));
    nt_builder_rig_t rig;
    nt_builder_import_rig(&scene, 0, &rig);
    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    nt_builder_clip_report_t report;
    const nt_builder_clip_opts_t c_opts = {.sample_fps = FPS, .q_bits = Q_BITS};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Nope", &rig, CLIP_ID, &c_opts, &report), "exactly one animation must carry the requested name");
    TEST_ASSERT_EQUAL_UINT32(2, s_log_warnings); /* the one animation, then the verdict */
    TEST_ASSERT_NOT_NULL(strstr(s_log_last, "0 of the scene's 1 animations are named Nope"));
    nt_builder_free_rig(&rig);
    nt_builder_free_glb_scene(&scene);

    s_log_warnings = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, "examples/skeletal_showcase/raw/Fox.glb"));
    nt_builder_import_rig(&scene, 0, &rig);
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, NULL, &rig, CLIP_ID, &c_opts, &report), "exactly one animation must carry the requested name");
    TEST_ASSERT_EQUAL_UINT32(4, s_log_warnings); /* Survey, Walk, Run, then the verdict */
    TEST_ASSERT_NOT_NULL(strstr(s_log_last, "0 of the scene's 3 animations are named (unnamed)"));
    nt_builder_free_pack(ctx);
    nt_builder_free_rig(&rig);
    nt_builder_free_glb_scene(&scene);
}

/* A clip from a second file with the same names and parents maps onto the
 * rig and carries its identity; the second file's rest is never read, so the
 * base pose is the rig's rest even where the clip file's Root differs. */
void test_clip_from_another_glb_maps_by_name_and_parent(void) {
    const rigged_glb_opts_t rig_opts = {0};
    const rigged_glb_opts_t clip_opts = {.animation = true, .root_translation = true};
    fixture_export_t fx;
    fixture_export(&fx, &rig_opts, &clip_opts);
    TEST_ASSERT_EQUAL_UINT32(0, s_log_warnings);
    TEST_ASSERT_EQUAL_HEX64(fx.rig.skeleton.rig_compat_id.value, fx.view.rig_compat_id.value);
    TEST_ASSERT_EQUAL_UINT32(GRID, fx.view.sample_count);
    TEST_ASSERT_TRUE(sampled_row(fx.view.s_joint, fx.view.n_s, joint_named(&fx.rig.skeleton, "Joint3")) != UINT32_MAX);
    const uint16_t root = joint_named(&fx.rig.skeleton, "Root");
    TEST_ASSERT_EQUAL_MEMORY(fx.rig.skeleton.rest[root].t, fx.view.base[root].t, sizeof(fx.view.base[root].t));
    ASSERT_F32(0.0F, fx.view.base[root].t[0]);
    ASSERT_F32(0.0F, fx.view.r_root);
    fixture_free(&fx);
}
// #endregion

// #region khronos assets
typedef struct {
    const char *path;
    const char *name; /* the animation, NULL for the unnamed one */
    uint32_t sample_count;
    float sample_fps;
    bool snapped;         /* the source is not a whole number of frames at sample_fps */
    bool expect_sparse_q; /* the source leaves at least one joint rotation in base */
    bool composed_bound_compatible;
    float max_lin, max_t; /* ceilings above the measured errors */
    float min_lin, min_t; /* floors below them, non-zero where the grid visibly misses the source */
} khronos_clip_t;

/* Frame counts from the input accessors; the ceilings sit above the measured
 * errors (Frobenius distance 2 sqrt(2) sin(theta / 2)) at the showcase's
 * q_bits. Survey's grid error is near zero, so its ceilings are golden values
 * just above the measured q_bits 12 output: the quantization regression check. */
#define KHRONOS_Q_BITS 12U
static const khronos_clip_t k_khronos[] = {
    {"examples/skeletal_showcase/raw/Fox.glb", "Survey", 83, 24, false, true, false, 0.002F, 0.045F, 0.0F, 0.0F}, /* 82 frames, 0.0019 / 0.044 cm */
    {"examples/skeletal_showcase/raw/Fox.glb", "Walk", 18, 24, false, true, false, 0.02F, 0.5F, 0.0F, 0.0F},      /* 17 frames, 0.0067 (0.27 deg) / 0.079 cm */
    /* Run: 27.8 frames, snaps to 28 with a warning; keys 20.8..27.8 sit 0.2 frames
     * from the nearest grid sample, off every sub-sample: 0.117 (4.7 deg) / 1.78 cm.
     * Both worst times land on a key (frame n + 0.8), which only the authored
     * key times of the dense set reach: the quarter sub-samples would stop at n + 0.75. */
    {"examples/skeletal_showcase/raw/Fox.glb", "Run", 29, 24, true, true, false, 0.2F, 2.5F, 0.1F, 1.5F},
    {"examples/skeletal_showcase/raw/CesiumMan.glb", NULL, 49, 24, false, true, false, 0.02F, 0.5F, 0.0F, 0.0F}, /* unnamed, 48 frames, first key at 1/24 s (holds before it) */
    {"examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb", "Idle", 33, 30, false, false, true, 0.02F, 0.5F, -1.0F, -1.0F},
    {"examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb", "Walking_A", 33, 30, false, false, true, 0.02F, 0.5F, 0.0F, 0.0F},
    {"examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb", "Running_A", 25, 30, false, false, true, 0.02F, 0.5F, 0.0F, 0.0F},
    {"examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb", "Jump_Full_Short", 36, 30, false, false, true, 0.02F, 0.5F, 0.0F, 0.0F},
    {"examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb", "Unarmed_Melee_Attack_Punch_A", 45, 30, false, false, true, 0.02F, 0.5F, 0.0F, 0.0F},
    {"examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb", "Death_A", 25, 30, false, false, true, 0.02F, 0.5F, 0.0F, 0.0F},
    {"examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb", "Lie_StandUp", 71, 30, false, false, true, 0.02F, 0.5F, 0.0F, 0.0F},
};

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_showcase_clips_export_at_authored_fps(void) {
    for (uint32_t i = 0; i < (uint32_t)(sizeof k_khronos / sizeof k_khronos[0]); i++) {
        const khronos_clip_t *asset = &k_khronos[i];
        nt_glb_scene_t scene;
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, asset->path));
        nt_builder_rig_t rig;
        nt_builder_import_rig(&scene, 0, &rig);
        (void)remove(PACK_PATH);
        NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
        nt_builder_clip_report_t report;
        const nt_builder_clip_opts_t c_opts = {.sample_fps = asset->sample_fps, .q_bits = KHRONOS_Q_BITS};
        nt_builder_add_scene_clip(ctx, &scene, asset->name, &rig, CLIP_ID, &c_opts, &report);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
        nt_builder_free_pack(ctx);
        TEST_ASSERT_EQUAL_UINT32(asset->snapped ? 1U : 0U, s_log_warnings);
        if (asset->snapped) {
            TEST_ASSERT_NOT_NULL(strstr(s_log_last, "not a whole number"));
        }
        s_log_warnings = 0;

        uint32_t size = 0;
        uint8_t *payload = read_pack_clip(PACK_PATH, CLIP_ID, &size);
        nt_skeletal_clip_t view;
        NtAnmHeader header;
        memcpy(&header, payload, sizeof(header));
        const size_t decoded_size = (size_t)nt_anm_decoded_size(&header);
        void *decoded = malloc(decoded_size);
        TEST_ASSERT_NOT_NULL(decoded);
        nt_skeletal_clip_decode(payload, decoded, decoded_size, &view);
        (void)printf("%s %s: samples %u, cpu_error_lin %.3g at t=%.4f joint %u, cpu_error_t %.3g at t=%.4f joint %u, r_joints %.4g r_root %.4g s_max %.4g\n", asset->path,
                     asset->name ? asset->name : "(unnamed)", report.sample_count, (double)report.cpu_error_lin, report.worst_time_lin, report.worst_joint_lin, (double)report.cpu_error_t,
                     report.worst_time_t, report.worst_joint_t, (double)view.r_joints, (double)view.r_root, (double)view.s_max);

        TEST_ASSERT_EQUAL_UINT32(asset->sample_count, report.sample_count);
        TEST_ASSERT_EQUAL_UINT32(asset->sample_count, view.sample_count);
        /* The grid step is one frame up to float rounding: the shipped duration
         * is the frame count over 24, whatever the source length was. */
        ASSERT_F32((float)((double)(asset->sample_count - 1U) / (double)asset->sample_fps), report.duration);
        TEST_ASSERT_TRUE(view.duration == (double)report.duration);
        TEST_ASSERT_TRUE(report.cpu_error_lin > asset->min_lin && report.cpu_error_lin <= asset->max_lin);
        TEST_ASSERT_TRUE(report.cpu_error_t > asset->min_t && report.cpu_error_t <= asset->max_t);
        if (asset->snapped) {
            TEST_ASSERT_TRUE(fabs(fmod(report.worst_time_lin * (double)asset->sample_fps, 1.0) - 0.8) < 1e-3);
            TEST_ASSERT_TRUE(fabs(fmod(report.worst_time_t * (double)asset->sample_fps, 1.0) - 0.8) < 1e-3);
        }
        TEST_ASSERT_TRUE(view.r_joints > 0.0F && view.s_max >= 1.0F);
        TEST_ASSERT_EQUAL_HEX64(rig.skeleton.rig_compat_id.value, view.rig_compat_id.value);
        /* The imported clips all rotate; the original fixtures also retain sparse rows. */
        TEST_ASSERT_TRUE(view.n_q > 0);
        if (asset->expect_sparse_q) {
            TEST_ASSERT_TRUE(view.n_q < view.joint_count);
        }
        if (asset->composed_bound_compatible) {
            TEST_ASSERT_TRUE(view.n_t <= 1U);
            if (view.n_t == 1U) {
                TEST_ASSERT_EQUAL_UINT16(0U, view.t_joint[0]);
            }
            TEST_ASSERT_EQUAL_UINT16(0U, view.n_s);
            for (uint16_t j = 0; j < view.joint_count; ++j) {
                for (uint32_t c = 0; c < 3U; ++c) {
                    if (j != 0U) {
                        ASSERT_F32(rig.skeleton.rest[j].t[c], view.base[j].t[c]);
                    }
                    ASSERT_F32(rig.skeleton.rest[j].s[c], view.base[j].s[c]);
                }
            }
        }
        free(decoded);
        free(payload);
        nt_builder_free_rig(&rig);
        nt_builder_free_glb_scene(&scene);
    }
}
/* Two bindings (body skin 0 + clothes skin 1) on one imported skeleton: verify
 * equal rig_compat_id, distinct remap/inverse_bind, non-interchangeability of
 * bindings, and single-clip radius culling soundness across all packed vertices
 * (after UINT8 weight quantization) with selective 1/8-interval time sampling. */
typedef struct {
    uint8_t *verts;
    uint32_t vertex_count;
    uint32_t stride;
    uint32_t pos_off;
    uint32_t j_off;
    uint32_t w_off;
    uint32_t skin_slot;
} unpacked_mesh_t;

static void unpack_packed_mesh(const uint8_t *wire, unpacked_mesh_t *out) {
    NtMeshAssetHeader hdr;
    memcpy(&hdr, wire, sizeof(hdr));
    const NtStreamDesc *streams = (const NtStreamDesc *)(wire + sizeof(hdr));
    const uint32_t prefix = (uint32_t)sizeof(hdr) + (hdr.stream_count * (uint32_t)sizeof(*streams));
    uint32_t elem_sizes[NT_MESH_MAX_STREAMS];
    uint32_t stride = 0;
    out->pos_off = out->j_off = out->w_off = UINT32_MAX;
    for (uint32_t i = 0; i < hdr.stream_count; ++i) {
        elem_sizes[i] = nt_stream_type_size(streams[i].type) * streams[i].count;
        if (streams[i].location == NT_LOC_POSITION) {
            out->pos_off = stride;
        } else if (streams[i].location == NT_LOC_JOINTS) {
            out->j_off = stride;
        } else if (streams[i].location == NT_LOC_WEIGHTS) {
            out->w_off = stride;
        }
        stride += elem_sizes[i];
    }
    TEST_ASSERT_TRUE(out->pos_off != UINT32_MAX && out->j_off != UINT32_MAX && out->w_off != UINT32_MAX);
    out->verts = (uint8_t *)malloc(hdr.vertex_data_size);
    TEST_ASSERT_NOT_NULL(out->verts);
    if (hdr.vertex_wire == NT_MESH_WIRE_VTX_SOA) {
        TEST_ASSERT_TRUE(nt_meshwire_reinterleave(out->verts, wire + prefix, hdr.vertex_count, elem_sizes, hdr.stream_count));
    } else {
        memcpy(out->verts, wire + prefix, hdr.vertex_data_size);
    }
    out->vertex_count = hdr.vertex_count;
    out->stride = stride;
}

static void unpack_packed_skin(const uint8_t *payload, uint32_t size, nt_skin_binding_t *out) {
    NtSknHeader hdr;
    memcpy(&hdr, payload, sizeof(hdr));
    TEST_ASSERT_EQUAL_UINT64(size, NT_SKN_SIZE(hdr.palette_count));
    out->rig_compat_id = (nt_hash64_t){hdr.rig_compat_id};
    out->palette_count = hdr.palette_count;
    out->reach = hdr.reach;
    out->any_pose_radius = hdr.any_pose_radius;
    out->inverse_bind = (const nt_skeletal_mat34_t *)(const void *)(payload + NT_SKN_INVERSE_BIND_OFFSET);
    out->remap = (const uint16_t *)(const void *)(payload + NT_SKN_REMAP_OFFSET(hdr.palette_count));
}

static float skin_vertex_dist(const unpacked_mesh_t *m, uint32_t v, const nt_skeletal_mat34_t *palette, float out_pos[3]) {
    const uint8_t *row = m->verts + ((size_t)v * m->stride);
    float pos[3];
    memcpy(pos, row + m->pos_off, sizeof(pos));
    out_pos[0] = out_pos[1] = out_pos[2] = 0.0F;
    for (uint32_t lane = 0; lane < 4U; ++lane) {
        const float w = (float)row[m->w_off + lane] / 255.0F;
        const nt_skeletal_mat34_t *mat = &palette[row[m->j_off + lane]];
        for (uint32_t r = 0; r < 3U; ++r) {
            out_pos[r] += w * ((mat->r[r][0] * pos[0]) + (mat->r[r][1] * pos[1]) + (mat->r[r][2] * pos[2]) + mat->r[r][3]);
        }
    }
    return sqrtf((out_pos[0] * out_pos[0]) + (out_pos[1] * out_pos[1]) + (out_pos[2] * out_pos[2]));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_kaykit_two_bindings_and_culling_soundness(void) {
    static const char *const k_body_nodes[6] = {"Knight_ArmLeft", "Knight_ArmRight", "Knight_Body", "Knight_Head", "Knight_LegLeft", "Knight_LegRight"};
    static const char *const k_clothes_nodes[2] = {"Knight_Helmet", "Knight_Cape"};
    static const char *const k_clips[2] = {"Running_A", "Jump_Full_Short"};

    nt_glb_scene_t scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, "examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb"));
    nt_builder_rig_t body_rig;
    nt_builder_rig_t clothes_rig;
    nt_builder_import_rig(&scene, 0, &body_rig);
    nt_builder_import_rig(&scene, 1, &clothes_rig);

    TEST_ASSERT_EQUAL_HEX64(body_rig.skeleton.rig_compat_id.value, clothes_rig.skeleton.rig_compat_id.value);
    TEST_ASSERT_EQUAL_UINT16(41U, body_rig.skeleton.joint_count);
    TEST_ASSERT_EQUAL_UINT16(41U, clothes_rig.skeleton.joint_count);
    TEST_ASSERT_EQUAL_UINT16(41U, body_rig.palette_count);
    TEST_ASSERT_EQUAL_UINT16(41U, clothes_rig.palette_count);
    for (uint16_t p = 0; p < 41U; ++p) {
        TEST_ASSERT_EQUAL_UINT16(body_rig.palette_joint[40U - p], clothes_rig.palette_joint[p]);
    }

    NtStreamLayout layout[5] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}, {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL}, {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
        {"JOINTS", NT_STREAM_UINT8, 4, false, 0, NT_LOC_JOINTS},       {"WEIGHTS", NT_STREAM_UINT8, 4, true, 0, NT_LOC_WEIGHTS},
    };
    const nt_mesh_opts_t mesh_opts = {.layout = layout, .stream_count = 5, .tangent_mode = NT_TANGENT_AUTO};

    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_scene_skin_binding(ctx, &body_rig, "kaykit/body.nskn");
    nt_builder_add_scene_skin_binding(ctx, &clothes_rig, "kaykit/clothes.nskn");
    char rid[64];
    for (uint32_t m = 0; m < 8U; ++m) {
        const char *name = (m < 6U) ? k_body_nodes[m] : k_clothes_nodes[m - 6U];
        const nt_builder_rig_t *rig = (m < 6U) ? &body_rig : &clothes_rig;
        uint32_t mesh_idx = UINT32_MAX;
        for (uint32_t n = 0; n < scene.node_count; ++n) {
            if (scene.nodes[n].skin_index == rig->skin_index && scene.nodes[n].name != NULL && strcmp(scene.nodes[n].name, name) == 0) {
                mesh_idx = scene.nodes[n].mesh_index;
                break;
            }
        }
        TEST_ASSERT_TRUE(mesh_idx != UINT32_MAX);
        (void)snprintf(rid, sizeof(rid), "kaykit/m%u.mesh", m);
        nt_builder_add_scene_skinned_mesh(ctx, rig, mesh_idx, 0, NT_BUILDER_SKIN_DROP_TOLERANCE, rid, &mesh_opts);
    }
    for (uint32_t c = 0; c < 2U; ++c) {
        nt_builder_clip_report_t rep;
        (void)snprintf(rid, sizeof(rid), "kaykit/c%u.nanm", c);
        nt_builder_add_scene_clip(ctx, &scene, k_clips[c], &body_rig, rid, NULL, &rep);
    }
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    uint32_t skin_sz[2];
    uint8_t *skin_buf[2] = {
        read_pack_asset(PACK_PATH, "kaykit/body.nskn", (uint8_t)NT_ASSET_SKIN_BINDING, &skin_sz[0]),
        read_pack_asset(PACK_PATH, "kaykit/clothes.nskn", (uint8_t)NT_ASSET_SKIN_BINDING, &skin_sz[1]),
    };
    nt_skin_binding_t skins[2];
    unpack_packed_skin(skin_buf[0], skin_sz[0], &skins[0]);
    unpack_packed_skin(skin_buf[1], skin_sz[1], &skins[1]);
    TEST_ASSERT_EQUAL_HEX64(body_rig.skeleton.rig_compat_id.value, skins[0].rig_compat_id.value);
    TEST_ASSERT_EQUAL_HEX64(body_rig.skeleton.rig_compat_id.value, skins[1].rig_compat_id.value);
    TEST_ASSERT_TRUE(skins[0].any_pose_radius > 0.0F && skins[1].any_pose_radius > 0.0F);
    TEST_ASSERT_TRUE(skins[0].reach > 0.0F && skins[1].reach > 0.0F);
    TEST_ASSERT_TRUE(fabsf(skins[0].reach - skins[1].reach) > 0.05F);

    unpacked_mesh_t meshes[8];
    for (uint32_t m = 0; m < 8U; ++m) {
        (void)snprintf(rid, sizeof(rid), "kaykit/m%u.mesh", m);
        uint32_t msz = 0;
        uint8_t *mbuf = read_pack_asset(PACK_PATH, rid, (uint8_t)NT_ASSET_MESH, &msz);
        unpack_packed_mesh(mbuf, &meshes[m]);
        meshes[m].skin_slot = (m < 6U) ? 0U : 1U;
        free(mbuf);
    }

    /* Adversarial non-interchangeability & exact rest-pose identity on both clothes meshes
     * (1-bone helmet + multi-bone cape): at rest, G_rest * IB_1 = C (scale 1.25, rotY 20 deg,
     * t=(0.3, 0.25, -0.2)), so pal[1] * pos_mesh must equal C * pos_mesh for every vertex,
     * while skinning with body binding pal[0] diverges > 0.5 m on both helmet and cape. */
    const float c_theta = 20.0F * (3.14159265358979323846F / 180.0F);
    const nt_skeletal_trs_t c_trs = {
        .t = {0.3F, 0.25F, -0.2F},
        .q = {0.0F, sinf(c_theta * 0.5F), 0.0F, cosf(c_theta * 0.5F)},
        .s = {1.25F, 1.25F, 1.25F},
    };
    nt_skeletal_mat34_t mat_c;
    nt_skeletal_mat34_from_trs(&c_trs, &mat_c);
    nt_skeletal_mat34_t rest_model[41];
    nt_skeletal_mat34_t pal[2][41];
    nt_skeletal_fk(&body_rig.skeleton, body_rig.skeleton.rest, rest_model, 0U, 41U);
    nt_skin_palette_build(&skins[0], rest_model, 41U, pal[0], 41U);
    nt_skin_palette_build(&skins[1], rest_model, 41U, pal[1], 41U);
    float max_wrong_delta[2] = {0.0F, 0.0F};
    for (uint32_t cm = 0; cm < 2U; ++cm) {
        const unpacked_mesh_t *mesh = &meshes[6U + cm];
        for (uint32_t v = 0; v < mesh->vertex_count; ++v) {
            float good_p[3];
            float bad_p[3];
            (void)skin_vertex_dist(mesh, v, pal[1], good_p);
            (void)skin_vertex_dist(mesh, v, pal[0], bad_p);
            float pm[3];
            memcpy(pm, mesh->verts + ((size_t)v * mesh->stride) + mesh->pos_off, sizeof(pm));
            for (uint32_t r = 0; r < 3U; ++r) {
                const float expect = (mat_c.r[r][0] * pm[0]) + (mat_c.r[r][1] * pm[1]) + (mat_c.r[r][2] * pm[2]) + mat_c.r[r][3];
                TEST_ASSERT_TRUE(fabsf(good_p[r] - expect) < 0.015F);
            }
            const float dx = good_p[0] - bad_p[0];
            const float dy = good_p[1] - bad_p[1];
            const float dz = good_p[2] - bad_p[2];
            const float d = sqrtf((dx * dx) + (dy * dy) + (dz * dz));
            if (d > max_wrong_delta[cm]) {
                max_wrong_delta[cm] = d;
            }
        }
        TEST_ASSERT_TRUE_MESSAGE(max_wrong_delta[cm] > 0.5F, "clothes binding must diverge strongly from body binding");
    }

    /* Selective time sampling (1/8-interval sub-samples, including mid-quarters between the importer's 1/4 grid)
     * across all 8 packed meshes (4,276 verts) checks single-clip culling soundness and tightness. */
    const float max_reach = (skins[0].reach > skins[1].reach) ? skins[0].reach : skins[1].reach;
    for (uint32_t c = 0; c < 2U; ++c) {
        (void)snprintf(rid, sizeof(rid), "kaykit/c%u.nanm", c);
        uint32_t csz = 0;
        uint8_t *cbuf = read_pack_clip(PACK_PATH, rid, &csz);
        NtAnmHeader chdr;
        memcpy(&chdr, cbuf, sizeof(chdr));
        const size_t dsz = (size_t)nt_anm_decoded_size(&chdr);
        void *decoded = malloc(dsz);
        TEST_ASSERT_NOT_NULL(decoded);
        nt_skeletal_clip_t clip;
        nt_skeletal_clip_decode(cbuf, decoded, dsz, &clip);

        const float base_r = clip.r_joints + (max_reach * clip.s_max);
        /* Full-radius 4/255 margin covers interpolation arc between sub-samples and weight rounding. */
        const float padded_r = base_r * (1.0F + (4.0F / 255.0F));
        const float slot_padded[2] = {
            (clip.r_joints + (skins[0].reach * clip.s_max)) * (1.0F + (4.0F / 255.0F)),
            (clip.r_joints + (skins[1].reach * clip.s_max)) * (1.0F + (4.0F / 255.0F)),
        };
        const uint32_t steps = ((clip.sample_count - 1U) * 8U) + 1U;
        float actual_max = 0.0F;
        float slot_max[2] = {0.0F, 0.0F};
        nt_skeletal_trs_t local[41];
        nt_skeletal_mat34_t model[41];
        for (uint32_t s = 0; s < steps; ++s) {
            const double t = (s + 1U == steps) ? clip.duration : (((double)s / (double)(steps - 1U)) * clip.duration);
            nt_skeletal_sample(&clip, t, local);
            nt_skeletal_fk(&body_rig.skeleton, local, model, 0U, 41U);
            nt_skin_palette_build(&skins[0], model, 41U, pal[0], 41U);
            nt_skin_palette_build(&skins[1], model, 41U, pal[1], 41U);
            for (uint32_t m = 0; m < 8U; ++m) {
                const uint32_t sl = meshes[m].skin_slot;
                for (uint32_t v = 0; v < meshes[m].vertex_count; ++v) {
                    float p3[3];
                    const float dist = skin_vertex_dist(&meshes[m], v, pal[sl], p3);
                    if (dist > slot_max[sl]) {
                        slot_max[sl] = dist;
                    }
                    if (dist > actual_max) {
                        actual_max = dist;
                    }
                }
            }
        }
        (void)printf("kaykit 2-skin culling [%s]: actual_max=%.4f base_r=%.4f padded_r=%.4f tightness=%.3fx (body=%.4f/%.4f clothes=%.4f/%.4f wrong_delta=%.3f/%.3f)\n", k_clips[c], (double)actual_max,
                     (double)base_r, (double)padded_r, (double)(padded_r / actual_max), (double)slot_max[0], (double)slot_padded[0], (double)slot_max[1], (double)slot_padded[1],
                     (double)max_wrong_delta[0], (double)max_wrong_delta[1]);
        TEST_ASSERT_TRUE_MESSAGE(slot_max[0] <= slot_padded[0], "body binding single-clip culling radius violated");
        TEST_ASSERT_TRUE_MESSAGE(slot_max[1] <= slot_padded[1], "clothes binding single-clip culling radius violated");
        TEST_ASSERT_TRUE_MESSAGE(actual_max <= padded_r, "single-clip culling radius violated by a packed vertex");
        TEST_ASSERT_TRUE_MESSAGE((padded_r / actual_max) < 2.0F, "culling bound unexpectedly loose (>2x)");
        free(decoded);
        free(cbuf);
    }

    for (uint32_t m = 0; m < 8U; ++m) {
        free(meshes[m].verts);
    }
    free(skin_buf[0]);
    free(skin_buf[1]);
    nt_builder_free_rig(&clothes_rig);
    nt_builder_free_rig(&body_rig);
    nt_builder_free_glb_scene(&scene);
}

// #region root motion and events
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_root_extraction_kaykit_dodge_aim_and_events(void) {
    nt_glb_scene_t scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, "examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb"));
    nt_builder_rig_t rig;
    nt_builder_import_rig(&scene, 0, &rig);

    /* Pick two simultaneous event names where hash(first) > hash(second) so a
     * buggy hash-keyed sort would flip author order. */
    const char *tie_a = "ev_alpha";
    const char *tie_b = "ev_beta";
    if (nt_hash32_str(tie_a).value < nt_hash32_str(tie_b).value) {
        const char *tmp = tie_a;
        tie_a = tie_b;
        tie_b = tmp;
    }
    TEST_ASSERT_TRUE(nt_hash32_str(tie_a).value > nt_hash32_str(tie_b).value);

    const nt_builder_clip_event_t dodge_events[4] = {
        {.time = 0.20F, .name = tie_a},
        {.time = 0.40F, .name = "land"},
        {.time = 0.0F, .name = "seam"},
        {.time = 0.20F, .name = tie_b},
    };
    const nt_builder_clip_opts_t dodge_opts = {
        .sample_fps = 30.0F,
        .q_bits = KHRONOS_Q_BITS,
        .root_extract = NT_BUILDER_ROOT_XZ,
        .events = dodge_events,
        .event_count = 4U,
    };
    const nt_builder_clip_opts_t aim_opts = {.sample_fps = 30.0F, .q_bits = KHRONOS_Q_BITS, .root_extract = NT_BUILDER_ROOT_YAW};
    const nt_builder_clip_opts_t aim_rot_opts = {.sample_fps = 30.0F, .q_bits = KHRONOS_Q_BITS, .root_extract = NT_BUILDER_ROOT_XYZ | NT_BUILDER_ROOT_ROT};
    const nt_builder_clip_opts_t run_opts = {.sample_fps = 30.0F, .q_bits = KHRONOS_Q_BITS, .root_extract = NT_BUILDER_ROOT_XZ};

    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_clip_report_t rep_ret = {0};
    nt_builder_clip_report_t rep_ext = {0};
    nt_builder_clip_report_t rep_aim = {0};
    nt_builder_clip_report_t rep_aim_rot = {0};
    nt_builder_clip_report_t rep_run = {0};
    nt_builder_add_scene_clip(ctx, &scene, "Dodge_Backward", &rig, "rm/dodge_ret", NULL, &rep_ret);
    nt_builder_add_scene_clip(ctx, &scene, "Dodge_Backward", &rig, "rm/dodge_ext", &dodge_opts, &rep_ext);
    nt_builder_add_scene_clip(ctx, &scene, "2H_Ranged_Aiming", &rig, "rm/aim_yaw", &aim_opts, &rep_aim);
    nt_builder_add_scene_clip(ctx, &scene, "2H_Ranged_Aiming", &rig, "rm/aim_rot", &aim_rot_opts, &rep_aim_rot);
    nt_builder_add_scene_clip(ctx, &scene, "Running_A", &rig, "rm/run_xz", &run_opts, &rep_run);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    TEST_ASSERT_TRUE(rep_aim_rot.cpu_error_lin < 0.01F && rep_aim_rot.cpu_error_t < 0.005F);

    uint32_t sz_ret = 0;
    uint32_t sz_ext = 0;
    uint32_t sz_aim = 0;
    uint32_t sz_run = 0;
    uint8_t *buf_ret = read_pack_clip(PACK_PATH, "rm/dodge_ret", &sz_ret);
    uint8_t *buf_ext = read_pack_clip(PACK_PATH, "rm/dodge_ext", &sz_ext);
    uint8_t *buf_aim = read_pack_clip(PACK_PATH, "rm/aim_yaw", &sz_aim);
    uint8_t *buf_run = read_pack_clip(PACK_PATH, "rm/run_xz", &sz_run);

    NtAnmHeader h_ret;
    NtAnmHeader h_ext;
    NtAnmHeader h_aim;
    NtAnmHeader h_run;
    memcpy(&h_ret, buf_ret, sizeof(h_ret));
    memcpy(&h_ext, buf_ext, sizeof(h_ext));
    memcpy(&h_aim, buf_aim, sizeof(h_aim));
    memcpy(&h_run, buf_run, sizeof(h_run));

    void *dec_ret = malloc((size_t)nt_anm_decoded_size(&h_ret));
    void *dec_ext = malloc((size_t)nt_anm_decoded_size(&h_ext));
    void *dec_aim = malloc((size_t)nt_anm_decoded_size(&h_aim));
    void *dec_run = malloc((size_t)nt_anm_decoded_size(&h_run));
    TEST_ASSERT_TRUE(dec_ret && dec_ext && dec_aim && dec_run);

    nt_skeletal_clip_t v_ret;
    nt_skeletal_clip_t v_ext;
    nt_skeletal_clip_t v_aim;
    nt_skeletal_clip_t v_run;
    nt_skeletal_clip_decode(buf_ret, dec_ret, (size_t)nt_anm_decoded_size(&h_ret), &v_ret);
    nt_skeletal_clip_decode(buf_ext, dec_ext, (size_t)nt_anm_decoded_size(&h_ext), &v_ext);
    nt_skeletal_clip_decode(buf_aim, dec_aim, (size_t)nt_anm_decoded_size(&h_aim), &v_aim);
    nt_skeletal_clip_decode(buf_run, dec_run, (size_t)nt_anm_decoded_size(&h_run), &v_run);

    /* Dodge_Backward extracted XZ: R(0)=I, R(D).z ~= -0.65, r_root drops near 0. */
    TEST_ASSERT_NULL(v_ret.root_samples);
    TEST_ASSERT_NOT_NULL(v_ext.root_samples);
    const nt_skeletal_rigid_t r0 = v_ext.root_samples[0];
    const nt_skeletal_rigid_t r_end = v_ext.root_samples[v_ext.sample_count - 1U];
    TEST_ASSERT_TRUE(r0.t[0] == 0.0F && r0.t[1] == 0.0F && r0.t[2] == 0.0F && r0.q[0] == 0.0F && r0.q[1] == 0.0F && r0.q[2] == 0.0F && r0.q[3] == 1.0F);
    assert_close(-0.65, (double)r_end.t[2], 1e-3);
    TEST_ASSERT_TRUE(v_ret.r_root > 0.60F);
    TEST_ASSERT_TRUE(v_ext.r_root < 0.05F);
    TEST_ASSERT_TRUE(rep_ext.cpu_error_t < 0.02F && rep_ext.cpu_error_lin < 0.05F);

    /* Verify end-to-end model pose equivalence R(t) * G_ext(t) == G_ret(t) across interior times. */
    const uint16_t jcount = rig.skeleton.joint_count;
    nt_skeletal_trs_t *loc_ret = (nt_skeletal_trs_t *)malloc((size_t)jcount * sizeof(*loc_ret));
    nt_skeletal_trs_t *loc_ext = (nt_skeletal_trs_t *)malloc((size_t)jcount * sizeof(*loc_ext));
    nt_skeletal_mat34_t *g_ret = (nt_skeletal_mat34_t *)malloc((size_t)jcount * sizeof(*g_ret));
    nt_skeletal_mat34_t *g_ext = (nt_skeletal_mat34_t *)malloc((size_t)jcount * sizeof(*g_ext));
    TEST_ASSERT_TRUE(loc_ret && loc_ext && g_ret && g_ext);
    for (uint32_t s = 0; s <= 10U; ++s) {
        const double t = ((double)s / 10.0) * v_ext.duration;
        nt_skeletal_sample(&v_ret, t, loc_ret);
        nt_skeletal_sample(&v_ext, t, loc_ext);
        nt_skeletal_fk(&rig.skeleton, loc_ret, g_ret, 0U, jcount);
        nt_skeletal_fk(&rig.skeleton, loc_ext, g_ext, 0U, jcount);
        const nt_skeletal_rigid_t rm = nt_skeletal_root_motion_sample(v_ext.root_samples, v_ext.sample_count, v_ext.duration, t);
        const nt_skeletal_trs_t rm_trs = {.t = {rm.t[0], rm.t[1], rm.t[2]}, .q = {rm.q[0], rm.q[1], rm.q[2], rm.q[3]}, .s = {1.0F, 1.0F, 1.0F}};
        nt_skeletal_mat34_t rm_m;
        nt_skeletal_mat34_from_trs(&rm_trs, &rm_m);
        for (uint16_t j = 0; j < jcount; ++j) {
            nt_skeletal_mat34_t recon;
            nt_skeletal_mat34_mul(&rm_m, &g_ext[j], &recon);
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    assert_close((double)g_ret[j].r[r][c], (double)recon.r[r][c], 1e-3);
                }
            }
        }
    }
    free(g_ext);
    free(g_ret);
    free(loc_ext);
    free(loc_ret);

    /* Events sorted ascending by time with author order preserved on equal time. */
    TEST_ASSERT_EQUAL_UINT16(4U, v_ext.event_count);
    TEST_ASSERT_NOT_NULL(v_ext.events);
    TEST_ASSERT_EQUAL_UINT32(nt_hash32_str("seam").value, v_ext.events[0].id);
    TEST_ASSERT_EQUAL_UINT32(nt_hash32_str(tie_a).value, v_ext.events[1].id);
    TEST_ASSERT_EQUAL_UINT32(nt_hash32_str(tie_b).value, v_ext.events[2].id);
    TEST_ASSERT_EQUAL_UINT32(nt_hash32_str("land").value, v_ext.events[3].id);
    ASSERT_F32(0.0F, v_ext.events[0].time);
    ASSERT_F32(0.20F, v_ext.events[1].time);
    ASSERT_F32(0.20F, v_ext.events[2].time);
    ASSERT_F32(0.40F, v_ext.events[3].time);

    /* 2H_Ranged_Aiming extracted YAW: non-identity cycle yaw C.q. */
    TEST_ASSERT_NOT_NULL(v_aim.root_samples);
    const nt_skeletal_rigid_t aim_c = v_aim.root_samples[v_aim.sample_count - 1U];
    TEST_ASSERT_TRUE(fabsf(aim_c.q[1]) > 0.20F);
    TEST_ASSERT_TRUE(fabsf(aim_c.q[0]) < 1e-6F && fabsf(aim_c.q[2]) < 1e-6F);
    TEST_ASSERT_TRUE(rep_aim.cpu_error_lin < 0.05F && rep_aim.cpu_error_t < 0.02F);

    /* Running_A has zero XZ travel -> folds to has_root_curve == 0 while keeping Y bob in pose. */
    TEST_ASSERT_NULL(v_run.root_samples);
    TEST_ASSERT_TRUE(v_run.r_root >= 0.049F);

    free(dec_run);
    free(dec_aim);
    free(dec_ext);
    free(dec_ret);
    free(buf_run);
    free(buf_aim);
    free(buf_ext);
    free(buf_ret);
    nt_builder_free_rig(&rig);
    nt_builder_free_glb_scene(&scene);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_root_extraction_cesiumman_z_up_and_offset_origin(void) {
    /* CesiumMan has Z_UP non-identity root rest rotation; YAW and ROT extraction preserve it. */
    nt_glb_scene_t cm_scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&cm_scene, "examples/skeletal_showcase/raw/CesiumMan.glb"));
    nt_builder_rig_t cm_rig;
    nt_builder_import_rig(&cm_scene, 0, &cm_rig);
    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    const nt_builder_clip_opts_t yaw_opts = {.sample_fps = 24.0F, .q_bits = KHRONOS_Q_BITS, .root_extract = NT_BUILDER_ROOT_XZ | NT_BUILDER_ROOT_YAW};
    const nt_builder_clip_opts_t rot_opts = {.sample_fps = 24.0F, .q_bits = KHRONOS_Q_BITS, .root_extract = NT_BUILDER_ROOT_XYZ | NT_BUILDER_ROOT_ROT};
    nt_builder_clip_report_t rep_yaw = {0};
    nt_builder_clip_report_t rep_rot = {0};
    nt_builder_add_scene_clip(ctx, &cm_scene, NULL, &cm_rig, "cm/yaw", &yaw_opts, &rep_yaw);
    nt_builder_add_scene_clip(ctx, &cm_scene, NULL, &cm_rig, "cm/rot", &rot_opts, &rep_rot);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    TEST_ASSERT_TRUE(rep_yaw.cpu_error_lin < 0.02F && rep_yaw.cpu_error_t < 0.01F);
    TEST_ASSERT_TRUE(rep_rot.cpu_error_lin < 0.02F && rep_rot.cpu_error_t < 0.01F);
    nt_builder_free_rig(&cm_rig);
    nt_builder_free_glb_scene(&cm_scene);

    /* Offset root translation (fixture with root_translation=true) reports root_origin_t and
     * reconstructs G_ex via Translate(root_origin_t) * R(t) * G_rt. */
    const rigged_glb_opts_t glb_opts = {.animation = true, .root_translation = true};
    rigged_glb_write(RIG_GLB, &glb_opts);
    nt_glb_scene_t fx_scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&fx_scene, RIG_GLB));
    nt_builder_rig_t fx_rig;
    nt_builder_import_rig(&fx_scene, 0, &fx_rig);
    (void)remove(PACK_PATH);
    ctx = nt_builder_start_pack(PACK_PATH);
    const nt_builder_clip_opts_t ret_opts = {.sample_fps = FPS, .q_bits = Q_BITS};
    const nt_builder_clip_opts_t xyz_opts = {.sample_fps = FPS, .q_bits = Q_BITS, .root_extract = NT_BUILDER_ROOT_XYZ};
    nt_builder_clip_report_t rep_ret = {0};
    nt_builder_clip_report_t rep_xyz = {0};
    nt_builder_add_scene_clip(ctx, &fx_scene, "Clip", &fx_rig, "fx/ret", &ret_opts, &rep_ret);
    nt_builder_add_scene_clip(ctx, &fx_scene, "Clip", &fx_rig, CLIP_ID, &xyz_opts, &rep_xyz);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    TEST_ASSERT_TRUE(fabsf(rep_xyz.cpu_error_lin - rep_ret.cpu_error_lin) < 1e-3F);
    TEST_ASSERT_TRUE(fabsf(rep_xyz.cpu_error_t - rep_ret.cpu_error_t) < 1e-3F);
    TEST_ASSERT_TRUE(rep_ret.root_origin_t[0] == 0.0F && rep_ret.root_origin_t[1] == 0.0F && rep_ret.root_origin_t[2] == 0.0F);
    assert_close(1.0, (double)rep_xyz.root_origin_t[0], 1e-6);
    assert_close(-2.0, (double)rep_xyz.root_origin_t[1], 1e-6);
    assert_close(2.0, (double)rep_xyz.root_origin_t[2], 1e-6);
    nt_builder_free_rig(&fx_rig);
    nt_builder_free_glb_scene(&fx_scene);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_root_extraction_and_events_reject_invalid_opts(void) {
    const rigged_glb_opts_t glb_opts = {.animation = true};
    rigged_glb_write(RIG_GLB, &glb_opts);
    nt_glb_scene_t scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, RIG_GLB));
    nt_builder_rig_t rig;
    nt_builder_import_rig(&scene, 0, &rig);
    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    nt_builder_clip_report_t report;

    const nt_builder_clip_opts_t bad_bits = {.sample_fps = FPS, .q_bits = Q_BITS, .root_extract = 1U << 7};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &bad_bits, &report), "unknown flags");
    const nt_builder_clip_opts_t both_rot = {.sample_fps = FPS, .q_bits = Q_BITS, .root_extract = NT_BUILDER_ROOT_YAW | NT_BUILDER_ROOT_ROT};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &both_rot, &report), "mutually exclusive");
    const nt_builder_clip_opts_t null_ev = {.sample_fps = FPS, .q_bits = Q_BITS, .events = NULL, .event_count = 1U};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &null_ev, &report), "events array is NULL");
    const nt_builder_clip_opts_t too_many = {.sample_fps = FPS, .q_bits = Q_BITS, .events = NULL, .event_count = (uint32_t)UINT16_MAX + 1U};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &too_many, &report), "UINT16_MAX");

    const nt_builder_clip_event_t ev_null_name = {.time = 0.1F, .name = NULL};
    const nt_builder_clip_opts_t o_null_name = {.sample_fps = FPS, .q_bits = Q_BITS, .events = &ev_null_name, .event_count = 1U};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_null_name, &report), "NULL or empty name");
    const nt_builder_clip_event_t ev_empty_name = {.time = 0.1F, .name = ""};
    const nt_builder_clip_opts_t o_empty_name = {.sample_fps = FPS, .q_bits = Q_BITS, .events = &ev_empty_name, .event_count = 1U};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_empty_name, &report), "NULL or empty name");
    const nt_builder_clip_event_t ev_neg = {.time = -0.01F, .name = "neg"};
    const nt_builder_clip_opts_t o_neg = {.sample_fps = FPS, .q_bits = Q_BITS, .events = &ev_neg, .event_count = 1U};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_neg, &report), "outside [0, duration]");
    const nt_builder_clip_event_t ev_past = {.time = 1.5F, .name = "past"};
    const nt_builder_clip_opts_t o_past = {.sample_fps = FPS, .q_bits = Q_BITS, .events = &ev_past, .event_count = 1U};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_past, &report), "outside [0, duration]");
    const nt_builder_clip_event_t ev_nan = {.time = NAN, .name = "nan"};
    const nt_builder_clip_opts_t o_nan = {.sample_fps = FPS, .q_bits = Q_BITS, .events = &ev_nan, .event_count = 1U};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &rig, CLIP_ID, &o_nan, &report), "outside [0, duration]");

    /* Multi-root rig rejected when root_extract != 0. */
    uint16_t multi_sub[4] = {1U, 2U, 3U, 4U};
    nt_builder_rig_t multi_rig = rig;
    multi_rig.skeleton.subtree_end = multi_sub;
    const nt_builder_clip_opts_t xz = {.sample_fps = FPS, .q_bits = Q_BITS, .root_extract = NT_BUILDER_ROOT_XZ};
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(ctx, &scene, "Clip", &multi_rig, CLIP_ID, &xz, &report), "single-root rig");

    nt_builder_free_pack(ctx);
    nt_builder_free_rig(&rig);
    nt_builder_free_glb_scene(&scene);
}

static void write_const_root_glb(const char *path) {
    /* Minimal 1-node GLB with constant, yaw, and 180-deg flip root animations. */
    const float bin_floats[] = {
        0.0F,  1.0F,                                              /* times (offset 0, 8 B) */
        10.0F, 0.0F,        0.0F, 10.0F,       0.0F, 0.0F,        /* ConstTX (offset 8, 24 B) */
        0.0F,  0.5F,        0.0F, 0.8660254F,                     /* ConstRot key 0 (offset 32, 32 B) */
        0.0F,  -0.5F,       0.0F, -0.8660254F,                    /* ConstRot key 1 */
        0.0F,  0.0F,        0.0F, 1.0F,                           /* PureYaw key 0 (offset 64, 32 B) */
        0.0F,  0.70710678F, 0.0F, 0.70710678F,                    /* PureYaw key 1 (90 deg Y) */
        0.0F,  0.0F,        0.0F, 1.0F,                           /* FlipX180 key 0 (offset 96, 32 B) */
        1.0F,  0.0F,        0.0F, 0.0F,                           /* FlipX180 key 1 (180 deg X -> y=w=0) */
        0.0F,  0.0F,        0.0F, 10.0F,       0.0F, 0.0F,  0.0F, /* ConstCubicTX key 0 (offset 128, 72 B) */
        0.0F,  0.0F,        0.0F, 0.0F,        0.0F, 10.0F, 0.0F, /* ConstCubicTX key 1 */
        0.0F,  0.0F,        0.0F, 0.0F,
    };
    static const char k_json[] = "{\"asset\":{\"version\":\"2.0\"},"
                                 "\"nodes\":[{\"name\":\"Root\"}],"
                                 "\"buffers\":[{\"byteLength\":200}],"
                                 "\"bufferViews\":["
                                 "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":8},"
                                 "{\"buffer\":0,\"byteOffset\":8,\"byteLength\":24},"
                                 "{\"buffer\":0,\"byteOffset\":32,\"byteLength\":32},"
                                 "{\"buffer\":0,\"byteOffset\":64,\"byteLength\":32},"
                                 "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":32},"
                                 "{\"buffer\":0,\"byteOffset\":128,\"byteLength\":72}],"
                                 "\"accessors\":["
                                 "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[1]},"
                                 "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"},"
                                 "{\"bufferView\":2,\"componentType\":5126,\"count\":2,\"type\":\"VEC4\"},"
                                 "{\"bufferView\":3,\"componentType\":5126,\"count\":2,\"type\":\"VEC4\"},"
                                 "{\"bufferView\":4,\"componentType\":5126,\"count\":2,\"type\":\"VEC4\"},"
                                 "{\"bufferView\":5,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\"}],"
                                 "\"animations\":["
                                 "{\"name\":\"ConstTX\",\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}}],"
                                 "\"samplers\":[{\"input\":0,\"interpolation\":\"LINEAR\",\"output\":1}]},"
                                 "{\"name\":\"ConstRot\",\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"rotation\"}}],"
                                 "\"samplers\":[{\"input\":0,\"interpolation\":\"LINEAR\",\"output\":2}]},"
                                 "{\"name\":\"PureYaw\",\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"rotation\"}}],"
                                 "\"samplers\":[{\"input\":0,\"interpolation\":\"LINEAR\",\"output\":3}]},"
                                 "{\"name\":\"FlipX180\",\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"rotation\"}}],"
                                 "\"samplers\":[{\"input\":0,\"interpolation\":\"LINEAR\",\"output\":4}]},"
                                 "{\"name\":\"ConstCubicTX\",\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}}],"
                                 "\"samplers\":[{\"input\":0,\"interpolation\":\"CUBICSPLINE\",\"output\":5}]}]}";
    const uint32_t json_raw = (uint32_t)strlen(k_json);
    const uint32_t json_pad = (json_raw + 3U) & ~3U;
    const uint32_t bin_len = (uint32_t)sizeof(bin_floats);
    const uint32_t total_len = 12U + 8U + json_pad + 8U + bin_len;

    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    const uint32_t hdr[3] = {0x46546C67U, 2U, total_len};
    const uint32_t jhdr[2] = {json_pad, 0x4E4F534AU};
    const uint32_t bhdr[2] = {bin_len, 0x004E4942U};
    TEST_ASSERT_EQUAL_UINT64(3U, fwrite(hdr, sizeof(uint32_t), 3U, f));
    TEST_ASSERT_EQUAL_UINT64(2U, fwrite(jhdr, sizeof(uint32_t), 2U, f));
    TEST_ASSERT_EQUAL_UINT64(json_raw, fwrite(k_json, 1U, json_raw, f));
    for (uint32_t i = json_raw; i < json_pad; ++i) {
        TEST_ASSERT_NOT_EQUAL(EOF, fputc(' ', f));
    }
    TEST_ASSERT_EQUAL_UINT64(2U, fwrite(bhdr, sizeof(uint32_t), 2U, f));
    TEST_ASSERT_EQUAL_UINT64(bin_len, fwrite(bin_floats, 1U, bin_len, f));
    TEST_ASSERT_EQUAL(0, fclose(f));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_root_extraction_constant_linear_folds_and_tx_preserves_rest_q(void) {
    const rigged_glb_opts_t rig_opts = {0};
    rigged_glb_write(RIG_GLB, &rig_opts);
    const char *const const_glb = TMP_DIR "/test_builder_clip_const_root.glb";
    write_const_root_glb(const_glb);

    nt_glb_scene_t rig_scene;
    nt_glb_scene_t clip_scene;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&rig_scene, RIG_GLB));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&clip_scene, const_glb));
    nt_builder_rig_t rig;
    nt_builder_import_rig(&rig_scene, 0, &rig);

    /* Perturb rest[0].q slightly within rig-import tolerance (|q|^2 - 1 = 4e-4 < 1e-3):
     * translation-only root extraction must preserve rest[0].q bits untouched. */
    nt_skeletal_trs_t *rest_copy = (nt_skeletal_trs_t *)malloc((size_t)rig.skeleton.joint_count * sizeof(*rest_copy));
    TEST_ASSERT_NOT_NULL(rest_copy);
    memcpy(rest_copy, rig.skeleton.rest, (size_t)rig.skeleton.joint_count * sizeof(*rest_copy));
    rest_copy[0].q[0] = 0.0F;
    rest_copy[0].q[1] = 0.0F;
    rest_copy[0].q[2] = 0.0F;
    rest_copy[0].q[3] = 1.0002F;
    nt_builder_rig_t perturbed_rig = rig;
    perturbed_rig.skeleton.rest = rest_copy;

    (void)remove(PACK_PATH);
    NtBuilderContext *ctx = nt_builder_start_pack(PACK_PATH);
    const nt_builder_clip_opts_t tx_opts = {.sample_fps = 30.0F, .q_bits = Q_BITS, .root_extract = NT_BUILDER_ROOT_TX};
    const nt_builder_clip_opts_t rot_opts = {.sample_fps = 30.0F, .q_bits = Q_BITS, .root_extract = NT_BUILDER_ROOT_ROT};
    const nt_builder_clip_opts_t yaw_opts = {.sample_fps = 30.0F, .q_bits = Q_BITS, .root_extract = NT_BUILDER_ROOT_YAW};
    nt_builder_clip_report_t rep_tx = {0};
    nt_builder_clip_report_t rep_rot = {0};
    nt_builder_clip_report_t rep_yaw = {0};
    nt_builder_clip_report_t rep_cubic = {0};
    nt_builder_add_scene_clip(ctx, &clip_scene, "ConstTX", &perturbed_rig, "const/tx", &tx_opts, &rep_tx);
    nt_builder_add_scene_clip(ctx, &clip_scene, "ConstRot", &rig, "const/rot", &rot_opts, &rep_rot);
    nt_builder_add_scene_clip(ctx, &clip_scene, "PureYaw", &rig, "const/yaw", &yaw_opts, &rep_yaw);
    nt_builder_add_scene_clip(ctx, &clip_scene, "ConstCubicTX", &rig, "const/cubic_tx", &tx_opts, &rep_cubic);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    /* 180-deg X flip has y^2 + w^2 == 0 -> YAW extraction rejects as singular on a fresh ctx. */
    const char *const bad_pack = TMP_DIR "/test_builder_clip_flip_bad.ntpack";
    (void)remove(bad_pack);
    NtBuilderContext *bad_ctx = nt_builder_start_pack(bad_pack);
    EXPECT_BUILD_ASSERT_MATCH(nt_builder_add_scene_clip(bad_ctx, &clip_scene, "FlipX180", &rig, "const/flip", &yaw_opts, &rep_yaw), "singular");
    nt_builder_free_pack(bad_ctx);
    (void)remove(bad_pack);

    uint32_t sz_tx = 0;
    uint32_t sz_rot = 0;
    uint32_t sz_yaw = 0;
    uint32_t sz_cubic = 0;
    uint8_t *buf_tx = read_pack_clip(PACK_PATH, "const/tx", &sz_tx);
    uint8_t *buf_rot = read_pack_clip(PACK_PATH, "const/rot", &sz_rot);
    uint8_t *buf_yaw = read_pack_clip(PACK_PATH, "const/yaw", &sz_yaw);
    uint8_t *buf_cubic = read_pack_clip(PACK_PATH, "const/cubic_tx", &sz_cubic);
    NtAnmHeader h_tx;
    NtAnmHeader h_rot;
    NtAnmHeader h_yaw;
    NtAnmHeader h_cubic;
    memcpy(&h_tx, buf_tx, sizeof(h_tx));
    memcpy(&h_rot, buf_rot, sizeof(h_rot));
    memcpy(&h_yaw, buf_yaw, sizeof(h_yaw));
    memcpy(&h_cubic, buf_cubic, sizeof(h_cubic));
    void *dec_tx = malloc((size_t)nt_anm_decoded_size(&h_tx));
    void *dec_rot = malloc((size_t)nt_anm_decoded_size(&h_rot));
    void *dec_yaw = malloc((size_t)nt_anm_decoded_size(&h_yaw));
    void *dec_cubic = malloc((size_t)nt_anm_decoded_size(&h_cubic));
    TEST_ASSERT_TRUE(dec_tx && dec_rot && dec_yaw && dec_cubic);
    nt_skeletal_clip_t v_tx;
    nt_skeletal_clip_t v_rot;
    nt_skeletal_clip_t v_yaw;
    nt_skeletal_clip_t v_cubic;
    nt_skeletal_clip_decode(buf_tx, dec_tx, (size_t)nt_anm_decoded_size(&h_tx), &v_tx);
    nt_skeletal_clip_decode(buf_rot, dec_rot, (size_t)nt_anm_decoded_size(&h_rot), &v_rot);
    nt_skeletal_clip_decode(buf_yaw, dec_yaw, (size_t)nt_anm_decoded_size(&h_yaw), &v_yaw);
    nt_skeletal_clip_decode(buf_cubic, dec_cubic, (size_t)nt_anm_decoded_size(&h_cubic), &v_cubic);

    /* Constant LINEAR translation (x=10 at 0 and 1 s, 30 fps) folds completely: no root curve, re-origined at P_0=(10,0,0). */
    TEST_ASSERT_NULL(v_tx.root_samples);
    TEST_ASSERT_EQUAL_UINT32(1U, v_tx.sample_count);
    ASSERT_F32(10.0F, rep_tx.root_origin_t[0]);
    ASSERT_F32(0.0F, v_tx.base[0].t[0]);
    TEST_ASSERT_EQUAL_MEMORY(rest_copy[0].q, v_tx.base[0].q, 4U * sizeof(float));

    /* Constant CUBICSPLINE translation (x=10, zero tangents, 30 fps) folds completely: no root curve. */
    TEST_ASSERT_NULL(v_cubic.root_samples);
    TEST_ASSERT_EQUAL_UINT32(1U, v_cubic.sample_count);
    ASSERT_F32(10.0F, rep_cubic.root_origin_t[0]);

    /* Constant antipodal LINEAR rotation (q and -q at 0 and 1 s, 30 fps) folds completely. */
    TEST_ASSERT_NULL(v_rot.root_samples);
    TEST_ASSERT_EQUAL_UINT32(1U, v_rot.sample_count);

    /* Pure Y-axis rotation under NT_BUILDER_ROOT_YAW extracts into root_samples and folds residual Q completely (n_q == 0). */
    TEST_ASSERT_NOT_NULL(v_yaw.root_samples);
    TEST_ASSERT_EQUAL_UINT32(31U, v_yaw.sample_count);
    TEST_ASSERT_EQUAL_UINT16(0U, v_yaw.n_q);
    TEST_ASSERT_NULL(v_yaw.blocks);

    free(dec_cubic);
    free(dec_yaw);
    free(dec_rot);
    free(dec_tx);
    free(buf_cubic);
    free(buf_yaw);
    free(buf_rot);
    free(buf_tx);
    free(rest_copy);
    nt_builder_free_rig(&rig);
    nt_builder_free_glb_scene(&clip_scene);
    nt_builder_free_glb_scene(&rig_scene);
    (void)remove(const_glb);
}
// #endregion
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_grid_samples_reproduce_the_source);
    RUN_TEST(test_still_channels_land_in_the_base_and_steps_on_the_grid);
    RUN_TEST(test_a_rotation_held_as_its_own_negation_folds_into_the_base);
    RUN_TEST(test_a_step_source_samples_on_the_grid);
    RUN_TEST(test_report_matches_an_independent_measurement);
    RUN_TEST(test_bounds_match_the_measurement);
    RUN_TEST(test_report_and_bounds_measure_a_coarse_clip);
    RUN_TEST(test_channel_outside_the_rig_is_rejected);
    RUN_TEST(test_morph_weights_channel_is_rejected);
    RUN_TEST(test_duplicate_channel_is_rejected);
    RUN_TEST(test_matrix_node_channel_is_rejected);
    RUN_TEST(test_a_step_key_past_the_snapped_end_is_not_on_the_grid);
    RUN_TEST(test_reparented_joint_is_rejected);
    RUN_TEST(test_backwards_key_times_are_rejected);
    RUN_TEST(test_cubic_through_the_origin_is_rejected);
    RUN_TEST(test_bounds_past_float_are_rejected);
    RUN_TEST(test_animation_without_channels_is_rejected);
    RUN_TEST(test_bad_arguments_are_rejected);
    RUN_TEST(test_an_unmatched_name_is_rejected);
    RUN_TEST(test_clip_from_another_glb_maps_by_name_and_parent);
    RUN_TEST(test_showcase_clips_export_at_authored_fps);
    RUN_TEST(test_kaykit_two_bindings_and_culling_soundness);
    RUN_TEST(test_root_extraction_kaykit_dodge_aim_and_events);
    RUN_TEST(test_root_extraction_cesiumman_z_up_and_offset_origin);
    RUN_TEST(test_root_extraction_and_events_reject_invalid_opts);
    RUN_TEST(test_root_extraction_constant_linear_folds_and_tx_preserves_rest_q);
    return UNITY_END();
}
