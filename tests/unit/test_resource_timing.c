#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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
static nt_pack_t s_memory;
static uint8_t s_blob[104];
static uint8_t s_other_blob[104];
static uint32_t s_activations;
static uint8_t s_activation_order[8];
static double s_activation_seconds;
static const char *const s_path_a = "test_resource_timing_a.ntpack";
static const char *const s_path_b = "test_resource_timing_b.ntpack";
static nt_pack_t s_other_memory;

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

static void register_shader(nt_activate_fn fn) { nt_resource_register_type(NT_ASSET_SHADER_CODE, fn, deactivate); }

/* The registry takes its own heap copy of the static bytes. */
static nt_pack_t open_copy(const char *path, const void *data, uint32_t size) {
    uint8_t *blob = (uint8_t *)malloc(size);
    TEST_ASSERT_NOT_NULL(blob);
    memcpy(blob, data, size);
    return nt_resource_open_memory(path, blob, size);
}

/* Declares the name `name` and assigns the entry of the same id to it. */
static nt_resource_t assign(nt_pack_t pack, uint64_t name) {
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
    nt_resource_init();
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
    s_memory = open_copy("memory", &s_pack, sizeof s_pack);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(s_memory));
    assert_parse(125);
    nt_resource_close(s_memory);
    s_pack.checksum ^= 1U;
    s_tick = 0.25;
    s_memory = open_copy("memory", &s_pack, sizeof s_pack);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(s_memory));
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
    s_memory = open_copy("memory", &s_pack, sizeof s_pack);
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
    s_memory = open_copy("memory", s_blob, sizeof s_blob);
    const nt_resource_t first = assign(s_memory, 101);
    const nt_resource_t last = assign(s_memory, 103);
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
    const nt_resource_t duplicate = assign(s_memory, 102); /* alias of 101: no activation */
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(nt_resource_get(first), nt_resource_get(duplicate));
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    assert_step(0, 0);
}

static void test_multiple_parses_do_not_sum(void) {
    write_pack(s_path_a, s_blob, sizeof s_blob);
    s_pack.magic = 0;
    write_pack(s_path_b, &s_pack, sizeof s_pack);
    const nt_pack_t good = nt_resource_open(s_path_a);
    const nt_pack_t bad = nt_resource_open(s_path_b);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(good));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(bad));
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
    s_memory = open_copy("memory", s_blob, sizeof s_blob);
    make_other_blob();
    s_other_memory = open_copy("other", s_other_blob, sizeof s_other_blob);
    const nt_resource_t first = assign(s_other_memory, 203);
    (void)assign(s_memory, 103);
    (void)assign(s_other_memory, 201);
    const nt_resource_t last = assign(s_memory, 101);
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

static void test_resident_bytes_across_close_reread_and_forget(void) {
    register_shader(activate);
    assert_bytes(0);
    s_other_memory = open_copy("other", &s_pack, sizeof s_pack);
    write_pack(s_path_a, s_blob, sizeof s_blob);
    const nt_pack_t file = nt_resource_open(s_path_a);
    nt_resource_step();
    const nt_resource_t first = assign(file, 101);
    (void)assign(file, 103);
    nt_resource_step();
    assert_bytes(sizeof s_blob + sizeof s_pack);
    assert_parse(125);
    TEST_ASSERT_EQUAL_UINT32(2, s_activations);
    nt_resource_close(file);
    nt_resource_step();
    assert_bytes(sizeof s_pack);
    s_tick = 0.25;
    nt_resource_restore_gpu();
    nt_resource_step(); /* issues the reread */
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(4, s_activations);
    TEST_ASSERT_TRUE(nt_resource_is_ready(first));
    nt_resource_step();
    assert_bytes(sizeof s_pack);
    assert_parse(250); /* the reread checked the bytes */
    nt_resource_unload(file);
    nt_resource_step();
    assert_bytes(sizeof s_pack);
    nt_resource_close(s_other_memory);
    nt_resource_step();
    assert_bytes(0);
}

/* A request holds its I/O slot until a step takes the result. */
static void step_issues_no_read(void) {
    nt_resource_step();
    nt_fs_request_t held[NT_FS_MAX_REQUESTS];
    for (uint32_t i = 0; i < NT_FS_MAX_REQUESTS; i++) {
        held[i] = nt_fs_read_file(s_path_b);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, held[i].id);
    }
    for (uint32_t i = 0; i < NT_FS_MAX_REQUESTS; i++) {
        nt_fs_free(held[i]);
    }
}

static void test_retry_waits_until_deadline(void) {
    s_tick = 0.0;
    s_seconds = 1.0;
    nt_resource_set_retry_policy(4, 1000, 2000);
    const nt_pack_t file = nt_resource_open(s_path_a);
    static const double waits[] = {1.0, 1.5, 2.0}; /* seconds; the third is clamped */
    for (uint32_t i = 0; i < 3; i++) {
        nt_resource_step(); /* takes the failure */
        s_seconds += waits[i] - 0.1;
        step_issues_no_read();
        s_seconds += 0.1;
        if (i == 2) {
            write_pack(s_path_a, &s_pack, sizeof s_pack);
        }
        nt_resource_step(); /* issues the read */
    }
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(file));
}

static void test_default_first_retry_waits_500_ms(void) {
    s_tick = 0.0;
    s_seconds = 1.0;
    const nt_pack_t file = nt_resource_open(s_path_a);
    nt_resource_step(); /* takes the failure */
    write_pack(s_path_a, &s_pack, sizeof s_pack);
    s_seconds += 0.4;
    step_issues_no_read();
    s_seconds += 0.1;
    nt_resource_step(); /* issues the read */
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(file));
}

/* The delay grows to 10 s; the attempts never run out. */
static void test_default_retry_never_gives_up(void) {
    s_tick = 0.0;
    s_seconds = 1.0;
    const nt_pack_t file = nt_resource_open(s_path_a);
    nt_resource_step(); /* takes the failure */
    for (uint32_t i = 0; i < 100; i++) {
        s_seconds += 10.0;
        nt_resource_step(); /* issues the read */
        nt_resource_step(); /* takes the failure */
    }
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(file));
    s_seconds += 9.9;
    step_issues_no_read();
    write_pack(s_path_a, &s_pack, sizeof s_pack);
    s_seconds += 0.1;
    nt_resource_step();
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(file));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_direct_parse_and_rejection_replace_last_result);
    RUN_TEST(test_steps_refresh_step_and_preserve_parse);
    RUN_TEST(test_budget_stops_after_one_slow_activation);
    RUN_TEST(test_budget_resumes_in_name_order);
    RUN_TEST(test_multiple_parses_do_not_sum);
    RUN_TEST(test_resident_bytes_across_close_reread_and_forget);
    RUN_TEST(test_retry_waits_until_deadline);
    RUN_TEST(test_default_first_retry_waits_500_ms);
    RUN_TEST(test_default_retry_never_gives_up);
    return UNITY_END();
}
