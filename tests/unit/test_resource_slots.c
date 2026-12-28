#include <stdint.h>

#include "nt_pack_format.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_assert_trap.h"
#include "unity.h"

void setUp(void) { nt_resource_init(); }

void tearDown(void) { nt_resource_shutdown(); }

static nt_resource_t declare(uint64_t id) { return nt_resource_declare((nt_hash64_t){id}, NT_ASSET_MESH); }

static void test_names_cross_16_bit_boundary_until_exhausted(void) {
    for (uint32_t i = 1; i <= NT_RESOURCE_MAX_SLOTS; i++) {
        TEST_ASSERT_EQUAL_UINT32(i, declare(i).id);
    }
    const nt_resource_t low = declare(1);
    const nt_resource_t high = declare(NT_RESOURCE_MAX_SLOTS);
    TEST_ASSERT_EQUAL_UINT32(65535, declare(65535).id);
    TEST_ASSERT_EQUAL_UINT32(65536, declare(65536).id);
    TEST_ASSERT_EQUAL_UINT32(NT_RESOURCE_MAX_SLOTS, high.id);
    nt_resource_bind(low, 101);
    nt_resource_bind(high, 202);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(101, nt_resource_get(low));
    TEST_ASSERT_EQUAL_UINT32(202, nt_resource_get(high));
    uint32_t count = 0;
    nt_resource_name_info_t last = {0};
    while (nt_resource_next_name(&count, &last)) {
    }
    TEST_ASSERT_EQUAL_UINT32(NT_RESOURCE_MAX_SLOTS, count);
    TEST_ASSERT_EQUAL_UINT64(NT_RESOURCE_MAX_SLOTS, last.name.value);
    TEST_ASSERT_EQUAL_UINT32(202, last.runtime_handle);
    NT_TEST_EXPECT_ASSERT((void)declare(NT_RESOURCE_MAX_SLOTS + 1U));

    nt_resource_clear(low);
    nt_resource_clear(high);
    nt_resource_step();
    TEST_ASSERT_FALSE(nt_resource_is_ready(low));
    TEST_ASSERT_FALSE(nt_resource_is_ready(high));
    TEST_ASSERT_EQUAL_UINT32(high.id, declare(NT_RESOURCE_MAX_SLOTS).id);
    NT_TEST_EXPECT_ASSERT((void)declare(NT_RESOURCE_MAX_SLOTS + 1U)); /* a cleared name keeps its place */
}

static void test_slot_map_collision_wraps_without_aliasing_names(void) {
    const uint64_t buckets = (uint64_t)NT_RESOURCE_MAX_SLOTS * 2U;
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_UINT32(i + 1U, declare(buckets - 1U + (i * buckets)).id);
    }
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_UINT32(i + 1U, declare(buckets - 1U + (i * buckets)).id);
    }
    TEST_ASSERT_EQUAL_UINT32(4, declare(buckets - 1U + (3U * buckets)).id);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_names_cross_16_bit_boundary_until_exhausted);
    RUN_TEST(test_slot_map_collision_wraps_without_aliasing_names);
    return UNITY_END();
}
