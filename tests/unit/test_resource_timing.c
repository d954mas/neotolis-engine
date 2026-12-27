#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fs/nt_fs.h"
#include "http/nt_http.h"
#include "nt_pack_format.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_test_pack.h"
#include "time/nt_time.h"
#include "unity.h"

static double s_seconds;
static double s_tick;
static uint32_t s_reads;
static NtPackHeader s_pack;
static const nt_hash32_t s_id = {1};
static uint8_t s_blob[104];
static uint8_t s_other_blob[104];
static uint32_t s_activations;
static uint8_t s_activation_order[8];
static double s_activation_seconds;
static const char *const s_path_a = "test_resource_timing_a.ntpack";
static const char *const s_path_b = "test_resource_timing_b.ntpack";
static const nt_hash32_t s_other_id = {2};

static void make_blob(void) {
    memset(s_blob, 0, sizeof s_blob);
    NtPackHeader *h = (NtPackHeader *)s_blob;
    *h = (NtPackHeader){.magic = NT_PACK_MAGIC, .version = NT_PACK_VERSION, .asset_count = 3};
    NtAssetEntry *entries = (NtAssetEntry *)(s_blob + sizeof *h);
    for (uint32_t i = 0; i < 3; ++i) {
        entries[i] = (NtAssetEntry){.resource_id = 101U + i, .offset = i == 2 ? 88U : 72U, .size = 16, .owner_entry = i == 2 ? 2 : 0, .asset_type = NT_ASSET_SHADER_CODE};
    }
    s_blob[72 + sizeof(NtShaderCodeHeader)] = 1;
    s_blob[88 + sizeof(NtShaderCodeHeader)] = 2;
    nt_test_seal_pack(s_blob, sizeof s_blob);
}

static void write_pack(const char *path, const void *data, uint32_t size) {
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    size_t written = fwrite(data, 1, size, file);
    int closed = fclose(file);
    TEST_ASSERT_EQUAL_UINT32(size, (uint32_t)written);
    TEST_ASSERT_EQUAL_INT(0, closed);
}

static void make_other_blob(void) {
    memcpy(s_other_blob, s_blob, sizeof s_other_blob);
    NtPackHeader *header = (NtPackHeader *)s_other_blob;
    NtAssetEntry *entries = (NtAssetEntry *)(s_other_blob + sizeof *header);
    for (uint32_t i = 0; i < header->asset_count; ++i) {
        entries[i].resource_id += 100;
    }
    s_other_blob[72 + sizeof(NtShaderCodeHeader)] = 3;
    s_other_blob[88 + sizeof(NtShaderCodeHeader)] = 4;
    nt_test_seal_pack(s_other_blob, sizeof s_other_blob);
}

static void deactivate(uint32_t handle) { (void)handle; }

static uint32_t activate(const uint8_t *data, uint32_t size) {
    TEST_ASSERT_EQUAL_UINT32(16, size);
    TEST_ASSERT_LESS_THAN_UINT32(sizeof s_activation_order, s_activations);
    s_activation_order[s_activations] = data[sizeof(NtShaderCodeHeader)];
    ++s_activations;
    s_seconds += s_activation_seconds;
    return 100U + data[sizeof(NtShaderCodeHeader)];
}

static void register_shader(nt_activate_fn fn) { nt_resource_register_type(NT_ASSET_SHADER_CODE, &(nt_resource_type_desc_t){.activate = fn, .deactivate = deactivate}); }

/* Declares the name `name` and assigns the entry of the same id to it. */
static nt_resource_t assign(nt_hash32_t pack, uint64_t name) {
    const nt_resource_t res = nt_resource_declare((nt_hash64_t){name}, NT_ASSET_SHADER_CODE);
    nt_resource_assign(res, pack, (nt_hash64_t){name});
    return res;
}

double nt_time_now(void) {
    ++s_reads;
    s_seconds += s_tick;
    return s_seconds;
}

void setUp(void) {
    s_seconds = 0.0;
    s_tick = 0.125;
    s_reads = 0;
    s_activations = 0;
    memset(s_activation_order, 0, sizeof s_activation_order);
    s_activation_seconds = 0.0;
    (void)remove(s_path_a);
    (void)remove(s_path_b);
    nt_http_init();
    nt_fs_init();
    make_blob();
    const nt_resource_desc_t desc = {0};
    TEST_ASSERT_EQUAL(NT_OK, nt_resource_init(&desc));
    s_pack = (NtPackHeader){.magic = NT_PACK_MAGIC, .version = NT_PACK_VERSION};
    s_pack.checksum = nt_test_pack_checksum((const uint8_t *)&s_pack, sizeof s_pack);
}

void tearDown(void) {
    nt_resource_shutdown();
    nt_fs_shutdown();
    nt_http_shutdown();
    (void)remove(s_path_a);
    (void)remove(s_path_b);
}

static void assert_parse(int32_t parse_ms) {
#if !NT_RESOURCE_TIMING_ENABLED
    parse_ms = 0;
#endif
    TEST_ASSERT_TRUE(nt_resource_get_last_parse_ms() == (float)parse_ms);
}

static void test_direct_parse_and_rejection_replace_last_result(void) {
    assert_parse(0);
    TEST_ASSERT_TRUE(nt_resource_get_last_step_ms() == 0.0F);
    TEST_ASSERT_TRUE(nt_resource_get_last_activate_ms() == 0.0F);
    s_pack.checksum ^= 1U;
    nt_resource_open_memory(s_id, (const uint8_t *)&s_pack, sizeof s_pack);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(s_id));
    assert_parse(125);
    nt_resource_close(s_id);
    s_pack.checksum ^= 1U;
    s_tick = 0.25;
    nt_resource_open_memory(s_id, (const uint8_t *)&s_pack, sizeof s_pack);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(s_id));
    assert_parse(250);
#if NT_RESOURCE_TIMING_ENABLED
    TEST_ASSERT_EQUAL_UINT32(4, s_reads);
#else
    TEST_ASSERT_EQUAL_UINT32(0, s_reads);
#endif
}

static void assert_step(int32_t activate_ms, int32_t step_ms) {
#if !NT_RESOURCE_TIMING_ENABLED
    activate_ms = 0;
    step_ms = 0;
#endif
    TEST_ASSERT_TRUE(nt_resource_get_last_activate_ms() == (float)activate_ms);
    TEST_ASSERT_TRUE(nt_resource_get_last_step_ms() == (float)step_ms);
}

static void assert_bytes(uint64_t expected) {
    uint32_t reads = s_reads;
    TEST_ASSERT_EQUAL_UINT64(expected, nt_resource_get_resident_blob_bytes());
    TEST_ASSERT_EQUAL_UINT32(reads, s_reads);
}

static void test_steps_refresh_step_and_preserve_parse(void) {
    nt_resource_open_memory(s_id, (const uint8_t *)&s_pack, sizeof s_pack);
    const nt_resource_t bound = nt_resource_declare((nt_hash64_t){1}, NT_ASSET_SHADER_CODE);
    nt_resource_bind(bound, 1);
    s_reads = 0;
    nt_resource_step();
    assert_parse(125);
    assert_step(125, 375);
#if NT_RESOURCE_TIMING_ENABLED
    TEST_ASSERT_EQUAL_UINT32(4, s_reads);
#else
    TEST_ASSERT_EQUAL_UINT32(1, s_reads);
#endif
    s_tick = 0.25;
    nt_resource_step(); /* nothing to walk: no activation phase */
    assert_parse(125);
    assert_step(0, 250);
    nt_resource_shutdown();
    assert_parse(0);
    assert_step(0, 0);
    assert_bytes(0);
}

static void test_budget_stops_after_one_slow_activation(void) {
    s_tick = 0.0;
    s_activation_seconds = 0.25;
    nt_resource_set_activate_time_budget(125.0F);
    register_shader(activate);
    nt_resource_open_memory(s_id, s_blob, sizeof s_blob);
    const nt_resource_t first = assign(s_id, 101);
    const nt_resource_t last = assign(s_id, 103);
    s_reads = 0;
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(1, s_activations);
    TEST_ASSERT_EQUAL_UINT32(101, nt_resource_get(first));
    TEST_ASSERT_FALSE(nt_resource_is_ready(last));
    assert_step(250, 250);
#if NT_RESOURCE_TIMING_ENABLED
    TEST_ASSERT_EQUAL_UINT32(5, s_reads);
#else
    TEST_ASSERT_EQUAL_UINT32(2, s_reads);
#endif
    nt_resource_set_activate_time_budget(0.0F);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    TEST_ASSERT_EQUAL_UINT32(102, nt_resource_get(last));
    assert_step(250, 250);
    const nt_resource_t duplicate = assign(s_id, 102); /* alias of 101: no activation */
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(nt_resource_get(first), nt_resource_get(duplicate));
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    assert_step(0, 0);
}

static void test_multiple_parses_do_not_sum(void) {
    write_pack(s_path_a, s_blob, sizeof s_blob);
    s_pack.magic = 0;
    write_pack(s_path_b, &s_pack, sizeof s_pack);
    nt_resource_open(s_id, s_path_a);
    nt_resource_open(s_other_id, s_path_b);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(s_id));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(s_other_id));
    TEST_ASSERT_EQUAL_UINT16(3, nt_resource_asset_count());
    assert_parse(125);
    nt_resource_step();
    assert_parse(125);
}

static void test_budget_resumes_in_name_order(void) {
    s_tick = 0.0;
    s_activation_seconds = 0.25;
    nt_resource_set_activate_time_budget(125.0F);
    register_shader(activate);
    nt_resource_open_memory(s_id, s_blob, sizeof s_blob);
    make_other_blob();
    nt_resource_open_memory(s_other_id, s_other_blob, sizeof s_other_blob);
    const nt_resource_t first = assign(s_other_id, 203);
    (void)assign(s_id, 103);
    (void)assign(s_other_id, 201);
    const nt_resource_t last = assign(s_id, 101);
    for (uint32_t step = 1; step <= 4; ++step) {
        nt_resource_step();
        TEST_ASSERT_EQUAL_UINT32(step, s_activations);
        TEST_ASSERT_TRUE(nt_resource_is_ready(first));
        TEST_ASSERT_EQUAL(step == 4, nt_resource_is_ready(last));
    }
    const uint8_t expected[] = {4, 2, 3, 1};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, s_activation_order, sizeof expected);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(4, s_activations);
}

static void test_restore_gpu_restarts_from_the_first_name(void) {
    s_tick = 0.0;
    s_activation_seconds = 0.25;
    nt_resource_set_activate_time_budget(125.0F);
    register_shader(activate);
    nt_resource_open_memory(s_id, s_blob, sizeof s_blob);
    const nt_resource_t alias = assign(s_id, 102);
    const nt_resource_t last = assign(s_id, 103);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(1, s_activations);
    TEST_ASSERT_TRUE(nt_resource_is_ready(alias));
    TEST_ASSERT_FALSE(nt_resource_is_ready(last));
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    TEST_ASSERT_TRUE(nt_resource_is_ready(alias));
    TEST_ASSERT_FALSE(nt_resource_is_ready(last));
    nt_resource_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(last));
    TEST_ASSERT_EQUAL_UINT32(3, s_activations);
    const uint8_t expected[] = {1, 1, 2};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, s_activation_order, sizeof expected);
}

static void test_resident_bytes_across_close_reread_and_forget(void) {
    register_shader(activate);
    nt_resource_set_activate_time_budget(0.0F);
    assert_bytes(0);
    nt_resource_open_memory(s_other_id, (const uint8_t *)&s_pack, sizeof s_pack);
    write_pack(s_path_a, s_blob, sizeof s_blob);
    nt_resource_open(s_id, s_path_a);
    nt_resource_step();
    const nt_resource_t first = assign(s_id, 101);
    (void)assign(s_id, 103);
    nt_resource_step();
    assert_bytes(sizeof s_blob + sizeof s_pack);
    assert_parse(125);
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    nt_resource_close(s_id);
    nt_resource_step();
    assert_bytes(sizeof s_pack);
    nt_resource_restore_gpu();
    nt_resource_step(); /* issues the reread */
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(4, s_activations);
    TEST_ASSERT_TRUE(nt_resource_is_ready(first));
    nt_resource_step();
    assert_bytes(sizeof s_pack);
    assert_parse(125); /* a reread parses no list */
    nt_resource_clear_all(s_id);
    nt_resource_step();
    assert_bytes(sizeof s_pack);
    nt_resource_close(s_other_id);
    assert_bytes(0);
}

static void test_borrowed_blob_survives_restore_gpu(void) {
    s_tick = 0.0;
    nt_resource_set_activate_time_budget(0.0F);
    register_shader(activate);
    nt_resource_open_memory(s_id, s_blob, sizeof s_blob);
    const nt_resource_t alias = assign(s_id, 102);
    (void)assign(s_id, 103);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    nt_resource_step();
    assert_bytes(sizeof s_blob);
    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(s_id));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(4, s_activations);
    TEST_ASSERT_EQUAL_UINT32(101, nt_resource_get(alias));
    assert_bytes(sizeof s_blob);
    nt_resource_close(s_id);
    assert_bytes(0);
    TEST_ASSERT_EQUAL_UINT8(1, s_blob[72 + sizeof(NtShaderCodeHeader)]);
}

static void test_retry_waits_until_deadline(void) {
    s_tick = 0.0;
    s_seconds = 1.0;
    nt_resource_set_retry_policy(3, 1000, 1000);
    nt_resource_open(s_id, s_path_a);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(s_id));
    write_pack(s_path_a, &s_pack, sizeof s_pack);
    s_seconds = 1.5;
    nt_resource_step();
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(s_id));
    s_seconds = 2.0;
    nt_resource_step(); /* issues the read */
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(s_id));
    assert_bytes(sizeof s_pack);
}

/* Each pack keeps its bytes until its last assigned asset is created; a closed one then frees them. */
static void check_bytes_during_budget(bool close, float budget) {
    s_tick = 0.0;
    s_activation_seconds = 0.01;
    make_other_blob();
    write_pack(s_path_a, s_blob, sizeof s_blob);
    write_pack(s_path_b, s_other_blob, sizeof s_other_blob);
    register_shader(activate);
    nt_resource_set_activate_time_budget(budget);
    nt_resource_open(s_id, s_path_a);
    nt_resource_open(s_other_id, s_path_b);
    nt_resource_step();
    nt_resource_t handles[6];
    for (uint32_t i = 0; i < 6; i++) {
        handles[i] = assign(i < 3 ? s_id : s_other_id, 101U + (i % 3U) + (100U * (i / 3U)));
    }
    if (close) {
        nt_resource_close(s_id);
        nt_resource_close(s_other_id);
    }
    const uint32_t steps = budget == 0.0F ? 1U : 4U;
    for (uint32_t i = 0; i < steps; i++) {
        nt_resource_step();
        TEST_ASSERT_EQUAL_UINT32(budget == 0.0F ? 4U : i + 1U, s_activations);
        assert_bytes(close && i >= 2 ? sizeof s_blob : 2U * sizeof s_blob);
    }
    nt_resource_step();
    assert_bytes(close ? 0U : 2U * sizeof s_blob);
    const uint8_t expected[] = {1, 2, 3, 4};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, s_activation_order, sizeof expected);
    for (uint32_t i = 0; i < 6; i++) {
        TEST_ASSERT_TRUE(nt_resource_is_ready(handles[i]));
    }
    TEST_ASSERT_EQUAL_UINT32(nt_resource_get(handles[0]), nt_resource_get(handles[1]));
    TEST_ASSERT_EQUAL_UINT32(nt_resource_get(handles[3]), nt_resource_get(handles[4]));
    TEST_ASSERT_EQUAL_UINT32(4, s_activations);
}

static void test_closed_packs_keep_bytes_for_budget_delayed_owners(void) { check_bytes_during_budget(true, 1.0F); }
static void test_open_packs_keep_bytes_with_small_budget(void) { check_bytes_during_budget(false, 1.0F); }
static void test_unlimited_budget_frees_closed_packs_after_one_step(void) { check_bytes_during_budget(true, 0.0F); }

static uint32_t activate_failed(const uint8_t *data, uint32_t size) {
    (void)activate(data, size);
    return 0;
}

static void test_failed_owners_do_not_retain_bytes(void) {
    s_tick = 0.0;
    register_shader(activate_failed);
    write_pack(s_path_a, s_blob, sizeof s_blob);
    nt_resource_open(s_id, s_path_a);
    nt_resource_step();
    const nt_resource_t alias = assign(s_id, 102);
    (void)assign(s_id, 103);
    nt_resource_close(s_id);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    nt_resource_step();
    assert_bytes(0);
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_FAILED, nt_resource_get_state(alias));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_direct_parse_and_rejection_replace_last_result);
    RUN_TEST(test_steps_refresh_step_and_preserve_parse);
    RUN_TEST(test_budget_stops_after_one_slow_activation);
    RUN_TEST(test_budget_resumes_in_name_order);
    RUN_TEST(test_restore_gpu_restarts_from_the_first_name);
    RUN_TEST(test_multiple_parses_do_not_sum);
    RUN_TEST(test_resident_bytes_across_close_reread_and_forget);
    RUN_TEST(test_borrowed_blob_survives_restore_gpu);
    RUN_TEST(test_retry_waits_until_deadline);
    RUN_TEST(test_closed_packs_keep_bytes_for_budget_delayed_owners);
    RUN_TEST(test_open_packs_keep_bytes_with_small_budget);
    RUN_TEST(test_unlimited_budget_frees_closed_packs_after_one_step);
    RUN_TEST(test_failed_owners_do_not_retain_bytes);
    return UNITY_END();
}
