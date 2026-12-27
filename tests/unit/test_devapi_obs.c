/* L2 devapi obs group (log.* / perf.* / entity.* / resource.*) via submit() (no socket): each
   command is an IMMEDIATE read of the L1 capabilities. Asserts the serialized
   shapes (log.tail entries, perf.snapshot keys + gpu_ms null, perf.stats per-channel aggregates,
   entity.list pagination + total, resource.list packs/assets) and every bad_params path. */

/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* clang-format off */
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "material/nt_material.h"
#include "material_comp/nt_material_comp.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "log/nt_log_ring.h"
#include "metrics/nt_metrics.h"
#include "nt_pack_format.h"
#include "resource/nt_resource.h"
#include "transform_comp/nt_transform_comp.h"
#include "devapi/nt_devapi_internal.h"
#include "test_helpers/nt_test_pack.h"
#include "unity.h"
/* clang-format on */

/* resource.list packs are real memory packs; their bytes live until resource shutdown. */
#define OBS_MAX_PACK_BLOBS 4
#define OBS_NO_FAILING_ASSET UINT32_MAX
static uint8_t *s_pack_blobs[OBS_MAX_PACK_BLOBS];
static uint32_t s_pack_blob_count;

/* A marked last payload byte refuses the asset. */
static uint32_t obs_blob_activate(const uint8_t *data, uint32_t size) { return data[size - 1U] == 0xFF ? 0U : 1U; }

static void obs_blob_deactivate(uint32_t runtime_handle) { (void)runtime_handle; }

void setUp(void) {
    /* L1 modules the obs handlers read. nt_metrics + log ring are dev-only sources; entity +
       components + resource back entity.list / resource.list. perf.* reads nt_metrics directly. */
    nt_metrics_init();
    nt_log_ring_init();
    /* nt_log_add_sink is idempotent: re-attaching the same (fn,user) across tests is a no-op,
       so this stays a single live sink with no static-flag workaround. */
    nt_log_add_sink(nt_log_ring_sink, NULL);

    nt_entity_desc_t edesc = nt_entity_desc_defaults();
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_entity_init(&edesc));
    nt_transform_comp_desc_t tdesc = nt_transform_comp_desc_defaults();
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_transform_comp_init(&tdesc));
    nt_drawable_comp_desc_t ddesc = nt_drawable_comp_desc_defaults();
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_drawable_comp_init(&ddesc));
    nt_mesh_comp_desc_t mdesc = nt_mesh_comp_desc_defaults();
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_mesh_comp_init(&mdesc));
    nt_resource_desc_t rdesc = {0};
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_resource_init(&rdesc));
    nt_resource_register_type(NT_ASSET_BLOB, &(nt_resource_type_desc_t){.activate = obs_blob_activate, .deactivate = obs_blob_deactivate});
    /* material runtime + component, for the NT_REF_MATERIAL label-resolution test. */
    nt_material_desc_t matdesc = nt_material_desc_defaults();
    nt_material_init(&matdesc);
    nt_material_comp_desc_t mcdesc = nt_material_comp_desc_defaults();
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_material_comp_init(&mcdesc));

    TEST_ASSERT_EQUAL(NT_OK, nt_devapi_init());
    nt_devapi_register_obs();
}

void tearDown(void) {
    nt_devapi_shutdown();
    nt_material_comp_shutdown();
    nt_material_shutdown();
    nt_resource_shutdown();
    for (uint32_t i = 0; i < s_pack_blob_count; i++) {
        free(s_pack_blobs[i]);
    }
    s_pack_blob_count = 0;
    nt_mesh_comp_shutdown();
    nt_drawable_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_log_ring_clear();
}

/* Push one frame into nt_metrics with the given scalars (gpu < 0 => snapshot null / empty window). */
static void push_metrics_frame(float frame_ms, float cpu_ms, float gpu_ms, uint32_t draws) {
    nt_metrics_frame_t f = {.frame_ms = frame_ms, .cpu_ms = cpu_ms, .gpu_ms = gpu_ms, .draw_calls = draws};
    nt_metrics_sample(&f);
}

/* ---- helpers ---- */

static void assert_bad_params(const char *resp) {
    TEST_ASSERT_NOT_NULL(resp);
    cJSON *root = cJSON_Parse(resp);
    TEST_ASSERT_NOT_NULL(root);
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root, "ok")));
    cJSON *err = cJSON_GetObjectItemCaseSensitive(root, "error");
    TEST_ASSERT_EQUAL_STRING("bad_params", cJSON_GetObjectItemCaseSensitive(err, "code")->valuestring);
    cJSON_Delete(root);
}

static cJSON *parse_ok(const char *resp) {
    TEST_ASSERT_NOT_NULL(resp);
    cJSON *root = cJSON_Parse(resp);
    TEST_ASSERT_NOT_NULL(root);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "ok")));
    return root;
}

static cJSON *result_of(cJSON *root) { return cJSON_GetObjectItemCaseSensitive(root, "result"); }

/* ---- discovery: the obs commands are listed ---- */

static bool endpoints_has_method(const char *method) {
    const char *resp = nt_devapi_submit("{\"method\":\"endpoints\"}");
    cJSON *root = parse_ok(resp);
    cJSON *commands = cJSON_GetObjectItemCaseSensitive(result_of(root), "commands");
    bool found = false;
    cJSON *cmd = NULL;
    cJSON_ArrayForEach(cmd, commands) {
        const cJSON *m = cJSON_GetObjectItemCaseSensitive(cmd, "method");
        if (cJSON_IsString(m) && strcmp(m->valuestring, method) == 0) {
            const cJSON *ps = cJSON_GetObjectItemCaseSensitive(cmd, "params_shape");
            const cJSON *rs = cJSON_GetObjectItemCaseSensitive(cmd, "result_shape");
            found = cJSON_IsString(ps) && strlen(ps->valuestring) > 0 && cJSON_IsString(rs) && strlen(rs->valuestring) > 0;
            break;
        }
    }
    cJSON_Delete(root);
    return found;
}

static void test_discovery_lists_obs_commands(void) {
    TEST_ASSERT_TRUE(endpoints_has_method("log.tail"));
    TEST_ASSERT_TRUE(endpoints_has_method("perf.snapshot"));
    TEST_ASSERT_TRUE(endpoints_has_method("perf.stats"));
    TEST_ASSERT_TRUE(endpoints_has_method("perf.reset"));
    TEST_ASSERT_TRUE(endpoints_has_method("entity.list"));
    TEST_ASSERT_TRUE(endpoints_has_method("resource.list"));
}

/* ---- log.tail ---- */

/* Content assertions need the real ring; the OFF mirror (NT_LOG_RING_ENABLED=0) compiles a no-op
   ring that always tails empty, so guard the populated-data checks (shape + bad_params stay live). */
#if NT_LOG_RING_ENABLED
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_log_tail_shape_and_n_cap(void) {
    nt_log_ring_sink(NT_LOG_LEVEL_INFO, "obs", "first", NULL);
    nt_log_ring_sink(NT_LOG_LEVEL_WARN, "obs", "second", NULL);
    nt_log_ring_sink(NT_LOG_LEVEL_ERROR, "obs", "third", NULL);

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"n\":2}}"));
    cJSON *entries = cJSON_GetObjectItemCaseSensitive(result_of(root), "entries");
    TEST_ASSERT_TRUE(cJSON_IsArray(entries));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(entries));
    cJSON *e0 = cJSON_GetArrayItem(entries, 0);
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(e0, "level")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(e0, "domain")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(e0, "msg")));
    /* newest-first: the most recent write ("third") is entry 0. */
    TEST_ASSERT_EQUAL_STRING("third", cJSON_GetObjectItemCaseSensitive(e0, "msg")->valuestring);
    cJSON_Delete(root);
}

static void test_log_tail_level_filter(void) {
    nt_log_ring_sink(NT_LOG_LEVEL_INFO, "obs", "info-line", NULL);
    nt_log_ring_sink(NT_LOG_LEVEL_ERROR, "obs", "err-line", NULL);

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"level\":\"error\"}}"));
    cJSON *entries = cJSON_GetObjectItemCaseSensitive(result_of(root), "entries");
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(entries));
    cJSON *e = NULL;
    cJSON_ArrayForEach(e, entries) {
        /* every returned entry is >= error (only the error token survives the filter). */
        TEST_ASSERT_EQUAL_STRING("error", cJSON_GetObjectItemCaseSensitive(e, "level")->valuestring);
    }
    cJSON_Delete(root);
}
#endif /* NT_LOG_RING_ENABLED */

static void test_log_tail_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"n\":-1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"n\":\"x\"}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"level\":\"bogus\"}}"));
    /* strict numeric parse: fractional and non-finite are rejected, not truncated. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"n\":2.5}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"n\":1e400}}"));
}

/* ---- perf.snapshot ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_perf_snapshot_keys_and_gpu_null(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.snapshot\"}"));
    cJSON *r = result_of(root);
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(r, "fps")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(r, "cpu_ms")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(r, "draw_calls")));
    TEST_ASSERT_NOT_NULL(cJSON_GetObjectItemCaseSensitive(r, "user_counters"));
    /* frame_ms: present, and null until the first valid frame (no frame pushed in this test). */
    cJSON *fm = cJSON_GetObjectItemCaseSensitive(r, "frame_ms");
    TEST_ASSERT_NOT_NULL(fm);
    TEST_ASSERT_TRUE(cJSON_IsNull(fm) || cJSON_IsNumber(fm));
    /* gpu_ms: present, and null when the GPU timer is unsupported (nt_metrics' -1.0 sentinel). */
    cJSON *gpu = cJSON_GetObjectItemCaseSensitive(r, "gpu_ms");
    TEST_ASSERT_NOT_NULL(gpu);
    TEST_ASSERT_TRUE(cJSON_IsNull(gpu) || cJSON_IsNumber(gpu));
    cJSON_Delete(root);
}

static void test_perf_snapshot_user_counters(void) {
    nt_metrics_count("enemies", 7U);
    nt_metrics_count_f("frame_avg", 16.5);

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.snapshot\"}"));
    cJSON *uc = cJSON_GetObjectItemCaseSensitive(result_of(root), "user_counters");
    cJSON *enemies = cJSON_GetObjectItemCaseSensitive(uc, "enemies");
    cJSON *frame_avg = cJSON_GetObjectItemCaseSensitive(uc, "frame_avg");
    TEST_ASSERT_TRUE(cJSON_IsNumber(enemies));
    TEST_ASSERT_TRUE(cJSON_IsNumber(frame_avg));
    /* exact values survive serialization, not just the type (catches a value/tag regression). */
    TEST_ASSERT_EQUAL_INT(7, enemies->valueint);
    TEST_ASSERT_TRUE((frame_avg->valuedouble - 16.5) < 1e-6 && (16.5 - frame_avg->valuedouble) < 1e-6);
    cJSON_Delete(root);
}

/* A user counter above 2^53 set via the host path (nt_metrics_count) is serialized by perf.snapshot
   as a JSON IEEE-754 double, so its low bits are lost on the wire — a documented number-format limit,
   not a store defect. Pin that contract: the emitted value must equal the double-ROUNDED value (what a
   double can represent), not the exact uint64 and not some other squash. The OFF mirror has a no-op
   nt_metrics_count (the counter never registers), so guard on the real collector. */
#if NT_METRICS_ENABLED
static void test_perf_snapshot_user_counter_big_double_rounding(void) {
    const uint64_t big = (1ULL << 53) + 1ULL; /* not representable as a double; rounds to 2^53 */
    nt_metrics_count("big_counter", big);

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.snapshot\"}"));
    cJSON *uc = cJSON_GetObjectItemCaseSensitive(result_of(root), "user_counters");
    cJSON *bc = cJSON_GetObjectItemCaseSensitive(uc, "big_counter");
    TEST_ASSERT_TRUE(cJSON_IsNumber(bc));
    /* Documented contract: the counter is serialized as a double, so above 2^53 its low bits are LOST
       on the wire (the store keeps the exact uint64; the JSON number is double-precision). Assert the
       wire value equals the double-ROUNDED uint64 within a few ULPs near 2^53 (ULP ~= 2; cJSON's %g
       printer can add up to one more ULP), NOT the exact 2^53+1. Compare with a tolerance: Unity's
       float/double asserts are compiled out in this config. */
    const double want = (double)big; /* (double)(2^53+1) rounds to 2^53 */
    const double got = bc->valuedouble;
    TEST_ASSERT_TRUE((got - want) < 4.0 && (want - got) < 4.0); /* double + print loss, a few ULPs */
    cJSON_Delete(root);
}
#endif /* NT_METRICS_ENABLED */

/* ---- perf.stats ---- */

/* test_perf_stats_channel_shape + test_perf_reset_ok feed a known sample set via nt_metrics_sample,
   which only does real work when the collector is compiled in. The OFF mirror (NT_METRICS_ENABLED=0)
   has no-op metrics, so guard those two; perf.stats empty-window/bad_params + perf.snapshot stay live
   in both configs. */
#if NT_METRICS_ENABLED
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_perf_stats_channel_shape(void) {
    /* Feed a known set through the real sample path: frame_ms 1..10ms, plus non-zero mem_used + scratch
       so those channels populate too (a regression dropping them would otherwise pass green). */
    for (int i = 1; i <= 10; i++) {
        nt_metrics_frame_t f = {.frame_ms = (float)i, .cpu_ms = 0.0F, .gpu_ms = -1.0F, .draw_calls = 0U, .mem_used = 1000000ULL + (uint64_t)i, .scratch_hwm = 4096U, .scratch_used = 2048U};
        nt_metrics_sample(&f);
    }
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"channels\":[\"frame_ms\",\"mem_used\",\"scratch_hwm\",\"scratch_used\"]}}"));
    cJSON *r = result_of(root);
    cJSON *channels = cJSON_GetObjectItemCaseSensitive(r, "channels");
    cJSON *fm = cJSON_GetObjectItemCaseSensitive(channels, "frame_ms");
    TEST_ASSERT_NOT_NULL(fm);
    TEST_ASSERT_EQUAL_INT(10, cJSON_GetObjectItemCaseSensitive(fm, "samples")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(fm, "avg")));
    /* min/max are emitted per channel; assert them so a dropped aggregate is caught. */
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(fm, "min")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(fm, "max")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(fm, "median")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(fm, "p95")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(fm, "p99")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(fm, "p99_9")));
    /* mem_used + scratch channels are pushed every frame; assert they populated with real data. */
    cJSON *mu = cJSON_GetObjectItemCaseSensitive(channels, "mem_used");
    TEST_ASSERT_EQUAL_INT(10, cJSON_GetObjectItemCaseSensitive(mu, "samples")->valueint);
    TEST_ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(mu, "max")->valuedouble > 0.0);
    cJSON *sh = cJSON_GetObjectItemCaseSensitive(channels, "scratch_hwm");
    TEST_ASSERT_EQUAL_INT(10, cJSON_GetObjectItemCaseSensitive(sh, "samples")->valueint);
    cJSON *su = cJSON_GetObjectItemCaseSensitive(channels, "scratch_used");
    TEST_ASSERT_EQUAL_INT(10, cJSON_GetObjectItemCaseSensitive(su, "samples")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(r, "fps_low_1pct")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(r, "over_budget_pct")));
    cJSON_Delete(root);
}

/* After per-frame sampling on a host with no GPU timer (the host pushes gpu_ms < 0), perf.stats
   gpu_ms must be samples:0 + null aggregates — matching perf.snapshot's gpu_ms:null, not a confident
   avg:-1. cpu_ms still samples, proving the frames ran. */
static void test_perf_stats_gpu_sentinel_null(void) {
    for (int i = 0; i < 5; i++) {
        push_metrics_frame(16.0F, 8.0F, -1.0F, 0U);
    }
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"channels\":[\"gpu_ms\",\"cpu_ms\"]}}"));
    cJSON *channels = cJSON_GetObjectItemCaseSensitive(result_of(root), "channels");
    cJSON *gpu = cJSON_GetObjectItemCaseSensitive(channels, "gpu_ms");
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItemCaseSensitive(gpu, "samples")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(gpu, "avg")));
    /* cpu_ms DID sample, proving the frames ran (gpu was filtered, not the whole loop). */
    cJSON *cpu = cJSON_GetObjectItemCaseSensitive(channels, "cpu_ms");
    TEST_ASSERT_EQUAL_INT(5, cJSON_GetObjectItemCaseSensitive(cpu, "samples")->valueint);
    cJSON_Delete(root);
}
#endif /* NT_METRICS_ENABLED */

static void test_perf_stats_empty_window_null_aggregates(void) {
    /* No samples pushed -> samples:0 + null aggregates. */
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"channels\":[\"cpu_ms\"]}}"));
    cJSON *cm = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(result_of(root), "channels"), "cpu_ms");
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItemCaseSensitive(cm, "samples")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(cm, "avg")));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(cm, "p99")));
    cJSON_Delete(root);
}

static void test_perf_stats_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"budget_ms\":-1}}"));
    /* non-finite budget_ms hits the isfinite reject branch (cJSON parses 1e400 as +Inf). */
    assert_bad_params(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"budget_ms\":1e400}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"channels\":[\"nope\"]}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"channels\":\"frame_ms\"}}"));
}

#if NT_METRICS_ENABLED
static void test_perf_reset_ok(void) {
    push_metrics_frame(5.0F, 0.0F, -1.0F, 0U);
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.reset\"}"));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result_of(root), "reset")));
    cJSON_Delete(root);

    /* the window is now empty -> samples:0. */
    cJSON *r2 = parse_ok(nt_devapi_submit("{\"method\":\"perf.stats\",\"params\":{\"channels\":[\"frame_ms\"]}}"));
    cJSON *fm = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(result_of(r2), "channels"), "frame_ms");
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItemCaseSensitive(fm, "samples")->valueint);
    cJSON_Delete(r2);
}
#endif /* NT_METRICS_ENABLED */

/* ---- entity.list ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_entity_list_total_and_fields(void) {
    nt_entity_t a = nt_entity_create();
    nt_entity_t b = nt_entity_create();
    TEST_ASSERT_TRUE(nt_transform_comp_add(a));
    float *pa = nt_transform_comp_position(a);
    pa[0] = 1.0F;
    pa[1] = 2.0F;
    pa[2] = 3.0F;
    TEST_ASSERT_TRUE(nt_drawable_comp_add(b));
    nt_drawable_comp_set_color(b, 0xFF80401AU);

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\"}"));
    cJSON *r = result_of(root);
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetObjectItemCaseSensitive(r, "total")->valueint);
    /* entity.list is fully paginated against the honest total. */
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(r, "truncated"));
    cJSON *entities = cJSON_GetObjectItemCaseSensitive(r, "entities");
    TEST_ASSERT_TRUE(cJSON_IsArray(entities));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(entities));

    /* Entity a (created first -> enumerated first) carries transform, serialized as a NAMED GROUP with
       the position we set; it has no drawable, so that key is ABSENT (not null) — sparse by omission. */
    cJSON *e0 = cJSON_GetArrayItem(entities, 0);
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(e0, "id")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(e0, "generation")));
    cJSON *tr = cJSON_GetObjectItemCaseSensitive(e0, "transform");
    TEST_ASSERT_TRUE(cJSON_IsObject(tr));
    cJSON *pos = cJSON_GetObjectItemCaseSensitive(tr, "position");
    TEST_ASSERT_TRUE(cJSON_IsArray(pos));
    TEST_ASSERT_EQUAL_INT(3, cJSON_GetArraySize(pos));
    /* valueint is cJSON's integer projection of the stored double (1.0/2.0/3.0) — avoids Unity's
       float-assert path, which this target compiles out. */
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArrayItem(pos, 0)->valueint);
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArrayItem(pos, 1)->valueint);
    TEST_ASSERT_EQUAL_INT(3, cJSON_GetArrayItem(pos, 2)->valueint);
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(e0, "drawable"));
    /* `alive` was dropped: pass-2 only serializes proven-live slots, so every entry is live by
       construction. Assert it is absent so a re-introduced always-true field is caught. */
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(e0, "alive"));

    /* Entity b carries drawable, serialized as a named group with visible + color; no transform key. */
    cJSON *e1 = cJSON_GetArrayItem(entities, 1);
    cJSON *dr = cJSON_GetObjectItemCaseSensitive(e1, "drawable");
    TEST_ASSERT_TRUE(cJSON_IsObject(dr));
    TEST_ASSERT_TRUE(cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(dr, "visible")));
    /* The packed color reads back as [0,1] channels in R,G,B,A order. */
    const cJSON *color = cJSON_GetObjectItemCaseSensitive(dr, "color");
    TEST_ASSERT_TRUE(cJSON_IsArray(color));
    const uint32_t bytes[4] = {0x1AU, 0x40U, 0x80U, 0xFFU};
    for (int k = 0; k < 4; k++) {
        TEST_ASSERT_TRUE(fabs(cJSON_GetArrayItem(color, k)->valuedouble - ((double)bytes[k] / 255.0)) < 1e-6);
    }
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(e1, "transform"));
    cJSON_Delete(root);
}

static void test_entity_list_component_filter(void) {
    nt_entity_t a = nt_entity_create();
    nt_entity_t b = nt_entity_create();
    (void)a;
    TEST_ASSERT_TRUE(nt_drawable_comp_add(b));

    /* Filter by component name -> only entities carrying it (resolved once to a stable id). */
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"component\":\"drawable\"}}"));
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItemCaseSensitive(result_of(root), "total")->valueint);
    cJSON_Delete(root);

    /* Unknown component -> explicit bad_params, not a silent empty list. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"component\":\"nope\"}}"));
    /* Non-string component -> bad_params. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"component\":123}}"));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_entity_query_all_any_none(void) {
    nt_entity_t a = nt_entity_create(); /* transform + mesh */
    nt_transform_comp_add(a);
    nt_mesh_comp_add(a);
    *nt_mesh_comp_handle(a) = (nt_mesh_t){.id = 42};
    nt_entity_t b = nt_entity_create(); /* drawable only */
    nt_drawable_comp_add(b);
    nt_entity_t c = nt_entity_create(); /* transform only */
    nt_transform_comp_add(c);

    /* all:[transform,mesh] -> only `a`; its mesh group exposes the runtime handle (no resource published
       it in this test, so no name) — proves field_asset + the empty-group-on-describe-less path. */
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"all\":[\"transform\",\"mesh\"]}}"));
    cJSON *r = result_of(root);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItemCaseSensitive(r, "total")->valueint);
    cJSON *ent = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(r, "entities"), 0);
    cJSON *mesh = cJSON_GetObjectItemCaseSensitive(ent, "mesh");
    TEST_ASSERT_TRUE(cJSON_IsObject(mesh));
    TEST_ASSERT_EQUAL_INT(42, cJSON_GetObjectItemCaseSensitive(mesh, "handle")->valueint);
    cJSON_Delete(root);

    /* any:[mesh,drawable] -> a (mesh) + b (drawable). */
    root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"any\":[\"mesh\",\"drawable\"]}}"));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetObjectItemCaseSensitive(result_of(root), "total")->valueint);
    cJSON_Delete(root);

    /* all:[transform] none:[mesh] -> only c (transform without mesh). */
    root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"all\":[\"transform\"],\"none\":[\"mesh\"]}}"));
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItemCaseSensitive(result_of(root), "total")->valueint);
    cJSON_Delete(root);

    /* unknown component in a filter -> bad_params; a non-array clause -> bad_params. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"all\":[\"nope\"]}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"all\":\"transform\"}}"));
}

/* Material's name is its create-time label (not a resource reverse-resolve like mesh) — the JSON sink
   adds it for NT_REF_MATERIAL. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_entity_list_material_label(void) {
    nt_material_create_desc_t md = {0};
    md.program = (nt_program_t){.id = 1};
    md.label = "hero_mat";
    nt_material_t mat = nt_material_create(&md);
    TEST_ASSERT_TRUE(nt_material_valid(mat));

    nt_entity_t e = nt_entity_create();
    TEST_ASSERT_TRUE(nt_material_comp_add(e));
    *nt_material_comp_handle(e) = mat;

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"component\":\"material\"}}"));
    cJSON *r = result_of(root);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItemCaseSensitive(r, "total")->valueint);
    cJSON *ent = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(r, "entities"), 0);
    cJSON *material = cJSON_GetObjectItemCaseSensitive(ent, "material");
    TEST_ASSERT_TRUE(cJSON_IsObject(material));
    /* handle is an NT_REF_MATERIAL ref: {ref:"material", id:"0x..", label:"hero_mat"}. */
    cJSON *handle = cJSON_GetObjectItemCaseSensitive(material, "handle");
    TEST_ASSERT_TRUE(cJSON_IsObject(handle));
    TEST_ASSERT_EQUAL_STRING("material", cJSON_GetObjectItemCaseSensitive(handle, "ref")->valuestring);
    TEST_ASSERT_EQUAL_STRING("hero_mat", cJSON_GetObjectItemCaseSensitive(handle, "label")->valuestring);
    cJSON_Delete(root);
}

/* entity.list `limit` is DoS-capped at NT_DEVAPI_OBS_LIMIT_MAX: a request for limit > cap clamps to
   the cap (at most cap entries emitted) while `total` stays the honest count. Needs > cap live
   entities, so this re-inits the entity system (and its dependent comp storages, in dep order) with a
   larger max — the fixture default is 256. The re-inited stack matches what tearDown shuts down. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_entity_list_limit_clamps_to_cap(void) {
    enum { OBS_LIMIT_MAX = 512 }; /* mirrors nt_devapi_obs.c NT_DEVAPI_OBS_LIMIT_MAX default */
    const int n = OBS_LIMIT_MAX + 1;
    /* Tear the comp storages down first (they hold entity-sized sparse arrays), then re-init entity
       with room for > cap live entities, then re-init the comps against the new entity instance. */
    nt_drawable_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
    nt_entity_desc_t big = nt_entity_desc_defaults();
    big.max_entities = (uint16_t)(n + 16);
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_entity_init(&big));
    nt_transform_comp_desc_t tdesc = nt_transform_comp_desc_defaults();
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_transform_comp_init(&tdesc));
    nt_drawable_comp_desc_t ddesc = nt_drawable_comp_desc_defaults();
    TEST_ASSERT_EQUAL_INT(NT_OK, nt_drawable_comp_init(&ddesc));
    for (int i = 0; i < n; i++) {
        (void)nt_entity_create();
    }

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"limit\":1000}}"));
    cJSON *r = result_of(root);
    TEST_ASSERT_EQUAL_INT(n, cJSON_GetObjectItemCaseSensitive(r, "total")->valueint); /* honest total */
    cJSON *entities = cJSON_GetObjectItemCaseSensitive(r, "entities");
    TEST_ASSERT_TRUE(cJSON_IsArray(entities));
    TEST_ASSERT_EQUAL_INT(OBS_LIMIT_MAX, cJSON_GetArraySize(entities)); /* clamped to cap, not 1000 */
    cJSON_Delete(root);
}

static void test_entity_list_pagination_and_bad_params(void) {
    for (int i = 0; i < 5; i++) {
        (void)nt_entity_create();
    }
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"offset\":1,\"limit\":2}}"));
    cJSON *r = result_of(root);
    TEST_ASSERT_EQUAL_INT(5, cJSON_GetObjectItemCaseSensitive(r, "total")->valueint);
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(r, "entities")));
    cJSON_Delete(root);

    assert_bad_params(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"offset\":-1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"limit\":-3}}"));
    /* strict numeric parse: fractional offset/limit rejected, not truncated. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"entity.list\",\"params\":{\"offset\":1.5}}"));
}

/* ---- resource.list ---- */

/* A memory pack of `count` BLOB assets named first_id, first_id + 1, ... */
static void open_blob_pack(nt_hash32_t pid, uint64_t first_id, uint32_t count, uint32_t failing_index) {
    const uint32_t data_start = (uint32_t)sizeof(NtPackHeader) + (count * (uint32_t)sizeof(NtAssetEntry));
    const uint32_t size = data_start + (count * NT_TEST_ASSET_PAYLOAD);
    uint8_t *blob = (uint8_t *)calloc(1, size);
    TEST_ASSERT_NOT_NULL(blob);
    TEST_ASSERT_TRUE(s_pack_blob_count < OBS_MAX_PACK_BLOBS);
    s_pack_blobs[s_pack_blob_count++] = blob;

    *(NtPackHeader *)blob = (NtPackHeader){.magic = NT_PACK_MAGIC, .version = NT_PACK_VERSION, .asset_count = (uint16_t)count};
    NtAssetEntry *entries = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t offset = data_start + (i * NT_TEST_ASSET_PAYLOAD);
        entries[i] = (NtAssetEntry){.resource_id = first_id + i, .offset = offset, .size = NT_TEST_ASSET_PAYLOAD, .owner_entry = (uint16_t)i, .asset_type = NT_ASSET_BLOB};
        if (i == failing_index) {
            blob[offset + NT_TEST_ASSET_PAYLOAD - 1U] = 0xFF;
        }
    }
    nt_test_seal_pack(blob, size);
    nt_resource_open_memory(pid, blob, size);
}

static cJSON *find_pack(cJSON *packs, nt_hash32_t pid) {
    cJSON *p = NULL;
    cJSON_ArrayForEach(p, packs) {
        if ((uint32_t)cJSON_GetObjectItemCaseSensitive(p, "id")->valuedouble == pid.value) {
            return p;
        }
    }
    TEST_FAIL_MESSAGE("pack missing from resource.list");
    return NULL;
}

static void assert_pack(cJSON *packs, nt_hash32_t pid, const char *state, bool closed, int asset_count) {
    cJSON *p = find_pack(packs, pid);
    TEST_ASSERT_EQUAL_STRING(state, cJSON_GetObjectItemCaseSensitive(p, "state")->valuestring);
    cJSON *closed_j = cJSON_GetObjectItemCaseSensitive(p, "closed");
    TEST_ASSERT_TRUE(cJSON_IsBool(closed_j));
    TEST_ASSERT_EQUAL(closed, cJSON_IsTrue(closed_j));
    TEST_ASSERT_EQUAL_INT(asset_count, cJSON_GetObjectItemCaseSensitive(p, "asset_count")->valueint);
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(p, "priority"));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_resource_list_packs(void) {
    static const uint8_t garbage[64] = {0};
    const nt_hash32_t ready = nt_hash32_str("list_ready");
    const nt_hash32_t closed = nt_hash32_str("list_closed");
    const nt_hash32_t failed = nt_hash32_str("list_failed");
    const nt_hash32_t loading = nt_hash32_str("list_loading");
    open_blob_pack(ready, 0x100U, 2, OBS_NO_FAILING_ASSET);
    open_blob_pack(closed, 0x200U, 1, OBS_NO_FAILING_ASSET);
    nt_resource_assign_all(closed);
    nt_resource_step();
    nt_resource_close(closed); /* listed while a name uses its asset */
    nt_resource_open_memory(failed, garbage, sizeof(garbage));
    nt_resource_open(loading, "never/arrives.ntpack"); /* the I/O stubs leave it between attempts */

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"resource.list\"}"));
    cJSON *r = result_of(root);
    TEST_ASSERT_EQUAL_INT(4, cJSON_GetObjectItemCaseSensitive(r, "total")->valueint);
    cJSON *packs = cJSON_GetObjectItemCaseSensitive(r, "packs");
    TEST_ASSERT_EQUAL_INT(4, cJSON_GetArraySize(packs));
    assert_pack(packs, ready, "ready", false, 2);
    assert_pack(packs, closed, "ready", true, 1);
    assert_pack(packs, failed, "failed", false, 0);
    assert_pack(packs, loading, "loading", false, 0);
    /* without include_assets there is no assets array. */
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(r, "assets"));

    cJSON *page_root = parse_ok(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"offset\":1,\"limit\":2}}"));
    cJSON *page = result_of(page_root);
    TEST_ASSERT_EQUAL_INT(4, cJSON_GetObjectItemCaseSensitive(page, "total")->valueint);
    cJSON *page_packs = cJSON_GetObjectItemCaseSensitive(page, "packs");
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(page_packs));
    for (int i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_HEX32((uint32_t)cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(packs, i + 1), "id")->valuedouble,
                                (uint32_t)cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(page_packs, i), "id")->valuedouble);
    }
    cJSON_Delete(page_root);
    cJSON_Delete(root);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_resource_list_include_assets_flat(void) {
    const nt_hash32_t pid = nt_hash32_str("flat_pack");
    open_blob_pack(pid, 0x300U, 3, 1);
    nt_resource_assign(nt_resource_declare((nt_hash64_t){0x300U}, NT_ASSET_BLOB), pid, (nt_hash64_t){0x300U});
    nt_resource_assign(nt_resource_declare((nt_hash64_t){0x301U}, NT_ASSET_BLOB), pid, (nt_hash64_t){0x301U});
    nt_resource_step();

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"include_assets\":true}}"));
    cJSON *r = result_of(root);
    cJSON *assets = cJSON_GetObjectItemCaseSensitive(r, "assets");
    TEST_ASSERT_TRUE(cJSON_IsArray(assets));
    TEST_ASSERT_EQUAL_INT(3, cJSON_GetArraySize(assets));
    static const char *const ids[3] = {"0x0000000000000300", "0x0000000000000301", "0x0000000000000302"};
    static const char *const states[3] = {"ready", "failed", "registered"};
    for (int i = 0; i < 3; i++) {
        cJSON *a = cJSON_GetArrayItem(assets, i);
        TEST_ASSERT_EQUAL_STRING(ids[i], cJSON_GetObjectItemCaseSensitive(a, "resource_id")->valuestring);
        TEST_ASSERT_EQUAL_STRING(states[i], cJSON_GetObjectItemCaseSensitive(a, "state")->valuestring);
        TEST_ASSERT_EQUAL_INT(NT_ASSET_BLOB, cJSON_GetObjectItemCaseSensitive(a, "type")->valueint);
    }
    /* The flat assets[] is bounded (DoS cap); asset_total + assets_truncated report the cap. */
    TEST_ASSERT_EQUAL_INT(3, cJSON_GetObjectItemCaseSensitive(r, "asset_total")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(r, "assets_truncated")));
    cJSON_Delete(root);
}

static void test_resource_list_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"pack_id\":-1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"offset\":-1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"include_assets\":\"yes\"}}"));
    /* strict numeric parse: fractional pack_id rejected, not truncated. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"pack_id\":1.5}}"));
}

/* resource_id is a 64-bit hash; a JSON double drops the low bits above 2^53, so it can't
   round-trip. It must serialize as a 0x-hex string. Load an asset whose id sets bits above 2^53
   and that would alias a neighbouring value when squashed through a double, then assert the exact hex. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_resource_list_resource_id_hex_string(void) {
    nt_hash32_t pid = nt_hash32_str("ser2_pack");
    /* 0xFEEDFACECAFEBEEF: > 2^53, low bits would be lost as a JSON double. */
    open_blob_pack(pid, 0xFEEDFACECAFEBEEFULL, 1, OBS_NO_FAILING_ASSET);
    nt_resource_assign_all(pid);
    nt_resource_step();

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"include_assets\":true}}"));
    cJSON *assets = cJSON_GetObjectItemCaseSensitive(result_of(root), "assets");
    TEST_ASSERT_TRUE(cJSON_IsArray(assets));
    bool found = false;
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, assets) {
        cJSON *rid_j = cJSON_GetObjectItemCaseSensitive(a, "resource_id");
        TEST_ASSERT_TRUE(cJSON_IsString(rid_j)); /* string, never a number */
        if (strcmp(rid_j->valuestring, "0xfeedfacecafebeef") == 0) {
            found = true;
            TEST_ASSERT_EQUAL_STRING("ready", cJSON_GetObjectItemCaseSensitive(a, "state")->valuestring);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found, "resource_id not serialized as the exact 0x-hex string (low bits lost?)");
    cJSON_Delete(root);
}

/* The flat assets[] is DoS-capped at NT_DEVAPI_OBS_LIMIT_MAX. Load more than the
   cap, then assert the returned array length == cap, assets_truncated == true, and asset_total is the
   HONEST real count (not clamped). The entity-cap true-branch needs a 4096-entity working set or a
   per-lib -D override (cap is PRIVATE to nt_devapi), so it is left to the override path; the assets
   cap is exercised here directly since NT_RESOURCE_MAX_ASSETS (2048) > the 512 cap. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_resource_list_assets_cap_trips(void) {
    enum { OBS_LIMIT_MAX = 512 }; /* mirrors nt_devapi_obs.c NT_DEVAPI_OBS_LIMIT_MAX default */
    const int n = OBS_LIMIT_MAX + 1;
    nt_hash32_t pid = nt_hash32_str("cap_pack");
    open_blob_pack(pid, 0x1000000000000000ULL, (uint32_t)n, OBS_NO_FAILING_ASSET); /* distinct, non-zero, hi-bit */

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"resource.list\",\"params\":{\"include_assets\":true}}"));
    cJSON *r = result_of(root);
    cJSON *assets = cJSON_GetObjectItemCaseSensitive(r, "assets");
    TEST_ASSERT_TRUE(cJSON_IsArray(assets));
    TEST_ASSERT_EQUAL_INT(OBS_LIMIT_MAX, cJSON_GetArraySize(assets)); /* emitted prefix == cap */
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "assets_truncated")));
    TEST_ASSERT_EQUAL_INT(n, cJSON_GetObjectItemCaseSensitive(r, "asset_total")->valueint); /* honest total */
    cJSON_Delete(root);
}

/* resource.list{pack_id} must filter the flat assets[] to that pack, not emit assets for ALL
   packs. Open two packs with distinct asset counts, then assert a pack_id-filtered
   include_assets request returns only pack A's assets and asset_total == pack A's count. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_resource_list_pack_id_filters_assets(void) {
    nt_hash32_t pid_a = nt_hash32_str("filter_pack_a");
    nt_hash32_t pid_b = nt_hash32_str("filter_pack_b");
    const int count_a = 3;
    const int count_b = 5;
    open_blob_pack(pid_a, 0xA000000000000000ULL, (uint32_t)count_a, OBS_NO_FAILING_ASSET);
    open_blob_pack(pid_b, 0xB000000000000000ULL, (uint32_t)count_b, OBS_NO_FAILING_ASSET);

    /* Resolve pack A's raw slot index so we can assert each returned asset's "pack_index" matches it. */
    uint16_t slot_a = UINT16_MAX;
    uint16_t pack_count = nt_resource_pack_count();
    for (uint16_t i = 0; i < pack_count; i++) {
        nt_resource_pack_info_t info;
        if (nt_resource_pack_info(i, &info) && info.id == pid_a.value) {
            slot_a = info.pack_index;
        }
    }
    TEST_ASSERT_NOT_EQUAL(UINT16_MAX, slot_a);

    char req[128];
    (void)snprintf(req, sizeof(req), "{\"method\":\"resource.list\",\"params\":{\"pack_id\":%u,\"include_assets\":true}}", pid_a.value);
    cJSON *root = parse_ok(nt_devapi_submit(req));
    cJSON *r = result_of(root);
    cJSON *assets = cJSON_GetObjectItemCaseSensitive(r, "assets");
    TEST_ASSERT_TRUE(cJSON_IsArray(assets));
    TEST_ASSERT_EQUAL_INT(count_a, cJSON_GetArraySize(assets));
    TEST_ASSERT_EQUAL_INT(count_a, cJSON_GetObjectItemCaseSensitive(r, "asset_total")->valueint);
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, assets) { TEST_ASSERT_EQUAL_INT(slot_a, cJSON_GetObjectItemCaseSensitive(a, "pack_index")->valueint); }
    cJSON_Delete(root);
}

/* nt_log_add_sink is idempotent and nt_log_remove_sink unregisters. Double-add yields one live
   sink (one fan-out per write); after remove the sink stops receiving. Uses the log ring as the
   observable sink so a single nt_log_write that lands once == one ring entry. */
#if NT_LOG_RING_ENABLED
static void test_log_sink_idempotent_add_and_remove(void) {
    /* setUp already attached nt_log_ring_sink once; a redundant add must NOT create a second slot. */
    nt_log_add_sink(nt_log_ring_sink, NULL);
    nt_log_ring_clear();
    nt_log_write(NT_LOG_LEVEL_ERROR, "obs", "dedup-line");
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"n\":16}}"));
    cJSON *entries = cJSON_GetObjectItemCaseSensitive(result_of(root), "entries");
    /* one sink -> exactly one ring entry for the single write (a duplicate slot would double it). */
    TEST_ASSERT_EQUAL_INT(NT_LOG_MIN_LEVEL < 3 ? 1 : 0, cJSON_GetArraySize(entries));
    cJSON_Delete(root);

    /* remove -> the sink stops capturing; re-add for the next test (tearDown doesn't touch sinks). */
    nt_log_remove_sink(nt_log_ring_sink, NULL);
    nt_log_ring_clear();
    nt_log_write(NT_LOG_LEVEL_ERROR, "obs", "after-remove");
    cJSON *root2 = parse_ok(nt_devapi_submit("{\"method\":\"log.tail\",\"params\":{\"n\":16}}"));
    cJSON *entries2 = cJSON_GetObjectItemCaseSensitive(result_of(root2), "entries");
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(entries2));
    cJSON_Delete(root2);
    nt_log_add_sink(nt_log_ring_sink, NULL);
}
#endif /* NT_LOG_RING_ENABLED */

/* perf.snapshot frame_ms is the real last frame time from nt_metrics_last(), distinct from cpu_ms.
   Push frames where frame_ms != cpu_ms so a re-introduced frame_ms==cpu_ms alias is caught; fps is the
   rolling avg (> 0 once the window has a sample). */
#if NT_METRICS_ENABLED
static void test_perf_snapshot_frame_ms_distinct_from_cpu(void) {
    push_metrics_frame(16.0F, 5.0F, -1.0F, 0U);  /* frame_ms 16, cpu 5 */
    push_metrics_frame(20.0F, 12.0F, -1.0F, 0U); /* last: frame_ms 20, cpu 12 */

    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.snapshot\"}"));
    cJSON *r = result_of(root);
    double fps = cJSON_GetObjectItemCaseSensitive(r, "fps")->valuedouble;
    double frame_ms = cJSON_GetObjectItemCaseSensitive(r, "frame_ms")->valuedouble;
    double cpu_ms = cJSON_GetObjectItemCaseSensitive(r, "cpu_ms")->valuedouble;
    TEST_ASSERT_TRUE(fps > 0.0);
    /* frame_ms is the LAST pushed frame_ms (20), not the cpu_ms (12). */
    TEST_ASSERT_TRUE((frame_ms - 20.0) < 1e-4 && (20.0 - frame_ms) < 1e-4);
    TEST_ASSERT_TRUE((cpu_ms - 12.0) < 1e-4 && (12.0 - cpu_ms) < 1e-4);
    /* distinct: frame_ms (20) != cpu_ms (12). */
    TEST_ASSERT_TRUE((frame_ms - cpu_ms) > 1e-6 || (cpu_ms - frame_ms) > 1e-6);
    cJSON_Delete(root);
}

/* frame_ms is null until the first valid frame (host pushes <= 0 before any dt), then the real
   number once a valid frame lands — mirroring gpu_ms' first-frame null. */
static void test_perf_snapshot_frame_ms_null_until_valid(void) {
    push_metrics_frame(-1.0F, 5.0F, -1.0F, 0U); /* first frame: no dt yet */
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"perf.snapshot\"}"));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(result_of(root), "frame_ms")));
    cJSON_Delete(root);

    push_metrics_frame(16.0F, 5.0F, -1.0F, 0U); /* a valid frame */
    cJSON *root2 = parse_ok(nt_devapi_submit("{\"method\":\"perf.snapshot\"}"));
    cJSON *fm = cJSON_GetObjectItemCaseSensitive(result_of(root2), "frame_ms");
    TEST_ASSERT_TRUE(cJSON_IsNumber(fm));
    TEST_ASSERT_TRUE((fm->valuedouble - 16.0) < 1e-4 && (16.0 - fm->valuedouble) < 1e-4);
    cJSON_Delete(root2);
}
#endif /* NT_METRICS_ENABLED */

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_discovery_lists_obs_commands);
#if NT_LOG_RING_ENABLED
    RUN_TEST(test_log_tail_shape_and_n_cap);
    RUN_TEST(test_log_tail_level_filter);
#endif
    RUN_TEST(test_log_tail_bad_params);
    RUN_TEST(test_perf_snapshot_keys_and_gpu_null);
    RUN_TEST(test_perf_snapshot_user_counters);
#if NT_METRICS_ENABLED
    RUN_TEST(test_perf_snapshot_user_counter_big_double_rounding);
    RUN_TEST(test_perf_stats_channel_shape);
    RUN_TEST(test_perf_stats_gpu_sentinel_null);
#endif
    RUN_TEST(test_perf_stats_empty_window_null_aggregates);
    RUN_TEST(test_perf_stats_bad_params);
#if NT_METRICS_ENABLED
    RUN_TEST(test_perf_reset_ok);
#endif
    RUN_TEST(test_entity_list_total_and_fields);
    RUN_TEST(test_entity_list_component_filter);
    RUN_TEST(test_entity_query_all_any_none);
    RUN_TEST(test_entity_list_material_label);
    RUN_TEST(test_entity_list_limit_clamps_to_cap);
    RUN_TEST(test_entity_list_pagination_and_bad_params);
    RUN_TEST(test_resource_list_packs);
    RUN_TEST(test_resource_list_include_assets_flat);
    RUN_TEST(test_resource_list_bad_params);
    RUN_TEST(test_resource_list_resource_id_hex_string);
    RUN_TEST(test_resource_list_assets_cap_trips);
    RUN_TEST(test_resource_list_pack_id_filters_assets);
#if NT_LOG_RING_ENABLED
    RUN_TEST(test_log_sink_idempotent_add_and_remove);
#endif
#if NT_METRICS_ENABLED
    RUN_TEST(test_perf_snapshot_frame_ms_distinct_from_cpu);
    RUN_TEST(test_perf_snapshot_frame_ms_null_until_valid);
#endif
    return UNITY_END();
}
