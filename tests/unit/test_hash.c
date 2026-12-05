#include "unity.h"

#include "hash/nt_hash.h"

#include <stdio.h>
#include <string.h>

void setUp(void) {}

void tearDown(void) { nt_hash_shutdown(); }

/* ---- Known vector tests ---- */

void test_hash32_known_vector(void) {
    nt_hash32_t h = nt_hash32("hello", 5);
    TEST_ASSERT_EQUAL_HEX32(0xFB0077F9, h.value);
}

void test_hash64_known_vector(void) {
    nt_hash64_t h = nt_hash64("hello", 5);
    TEST_ASSERT_EQUAL_HEX64(0x26C7827D889F6DA3ULL, h.value);
}

/* ---- String wrapper tests ---- */

void test_hash32_str_wrapper(void) {
    nt_hash32_t h_str = nt_hash32_str("test");
    nt_hash32_t h_bin = nt_hash32("test", 4);
    TEST_ASSERT_EQUAL_HEX32(h_bin.value, h_str.value);
}

void test_hash64_str_wrapper(void) {
    nt_hash64_t h_str = nt_hash64_str("test");
    nt_hash64_t h_bin = nt_hash64("test", 4);
    TEST_ASSERT_EQUAL_HEX64(h_bin.value, h_str.value);
}

/* ---- Empty string tests ---- */

void test_hash32_empty(void) {
    nt_hash32_t h = nt_hash32_str("");
    TEST_ASSERT_EQUAL_HEX32(0x02CC5D05U, h.value);
}

void test_hash64_empty(void) {
    nt_hash64_t h = nt_hash64_str("");
    TEST_ASSERT_EQUAL_HEX64(0xEF46DB3751D8E999ULL, h.value);
}

/* ---- Determinism tests ---- */

void test_hash32_deterministic(void) {
    nt_hash32_t a = nt_hash32_str("determinism");
    nt_hash32_t b = nt_hash32_str("determinism");
    TEST_ASSERT_EQUAL_HEX32(a.value, b.value);
}

void test_hash64_deterministic(void) {
    nt_hash64_t a = nt_hash64_str("determinism");
    nt_hash64_t b = nt_hash64_str("determinism");
    TEST_ASSERT_EQUAL_HEX64(a.value, b.value);
}

/* ---- Distribution tests ---- */

void test_hash32_distribution(void) {
    nt_hash32_t ha = nt_hash32_str("a");
    nt_hash32_t hb = nt_hash32_str("b");
    nt_hash32_t hc = nt_hash32_str("c");
    TEST_ASSERT_NOT_EQUAL(ha.value, hb.value);
    TEST_ASSERT_NOT_EQUAL(hb.value, hc.value);
    TEST_ASSERT_NOT_EQUAL(ha.value, hc.value);
}

void test_hash64_distribution(void) {
    nt_hash64_t ha = nt_hash64_str("a");
    nt_hash64_t hb = nt_hash64_str("b");
    nt_hash64_t hc = nt_hash64_str("c");
    TEST_ASSERT(ha.value != hb.value);
    TEST_ASSERT(hb.value != hc.value);
    TEST_ASSERT(ha.value != hc.value);
}

/* ---- Binary data test ---- */

void test_hash_binary_data(void) {
    uint8_t data[] = {0x00, 0xFF, 0x80, 0x01, 0xFE};
    nt_hash32_t h = nt_hash32(data, sizeof(data));
    /* Just verify it does not crash and produces a non-zero-basis value */
    TEST_ASSERT_NOT_EQUAL(0x02CC5D05U, h.value);
}

/* ---- Label tests (NT_HASH_LABELS from the preset) ---- */

void test_label_register_and_lookup(void) {
#if NT_HASH_LABELS
    nt_hash32_t h32 = nt_hash32_str("label_test_32");
    const char *label32 = nt_hash32_label(h32);
    TEST_ASSERT_NOT_NULL(label32);
    TEST_ASSERT_EQUAL_STRING("label_test_32", label32);

    nt_hash64_t h64 = nt_hash64_str("label_test_64");
    const char *label64 = nt_hash64_label(h64);
    TEST_ASSERT_NOT_NULL(label64);
    TEST_ASSERT_EQUAL_STRING("label_test_64", label64);

    /* exact at any length, and "" is a label like any other */
    char long_label[300];
    memset(long_label, 'x', sizeof(long_label) - 1U);
    long_label[sizeof(long_label) - 1U] = '\0';
    TEST_ASSERT_EQUAL_STRING(long_label, nt_hash32_label(nt_hash32_str(long_label)));
    TEST_ASSERT_EQUAL_STRING(long_label, nt_hash64_label(nt_hash64_str(long_label)));
    TEST_ASSERT_EQUAL_STRING("", nt_hash32_label(nt_hash32_str("")));
#else
    TEST_IGNORE_MESSAGE("NT_HASH_LABELS not enabled");
#endif
}

void test_label_disabled_returns_null(void) {
#if !NT_HASH_LABELS
    nt_hash32_t h32 = nt_hash32_str("disabled_label");
    TEST_ASSERT_NULL(nt_hash32_label(h32));

    nt_hash64_t h64 = nt_hash64_str("disabled_label");
    TEST_ASSERT_NULL(nt_hash64_label(h64));
#else
    /* Two strings with one XXH32: the first registered stays. */
    const nt_hash32_t h32 = nt_hash32_str("u_3ce60");
    TEST_ASSERT_EQUAL_UINT32(h32.value, nt_hash32_str("u_a21b6").value);
    TEST_ASSERT_EQUAL_STRING("u_3ce60", nt_hash32_label(h32));
    /* Hashing without _str registers nothing. */
    TEST_ASSERT_NULL(nt_hash32_label(nt_hash32("unregistered", 12)));
#endif
}

void test_label_table_fills(void) {
#if NT_HASH_LABELS
    enum { LABEL_COUNT = 5000 }; /* past several table growths */
    nt_hash32_t first32 = {0};
    nt_hash32_t last32 = {0};
    nt_hash64_t first64 = {0};
    nt_hash64_t last64 = {0};
    char last_label[32] = {0};
    const char *kept = nt_hash32_label(nt_hash32_str("kept_across_growth")); /* stays valid as the table grows */

    for (uint32_t i = 0; i < LABEL_COUNT; i++) {
        char label[32];
        (void)snprintf(label, sizeof(label), "grow_label_%u", i);

        nt_hash32_t h32 = nt_hash32_str(label);
        nt_hash64_t h64 = nt_hash64_str(label);
        if (i == 0) {
            first32 = h32;
            first64 = h64;
        }
        if (i == LABEL_COUNT - 1U) {
            last32 = h32;
            last64 = h64;
            (void)snprintf(last_label, sizeof(last_label), "%s", label);
        }
    }

    TEST_ASSERT_EQUAL_STRING("grow_label_0", nt_hash32_label(first32));
    TEST_ASSERT_EQUAL_STRING("grow_label_0", nt_hash64_label(first64));
    TEST_ASSERT_EQUAL_STRING(last_label, nt_hash32_label(last32));
    TEST_ASSERT_EQUAL_STRING(last_label, nt_hash64_label(last64));
    TEST_ASSERT_EQUAL_STRING("kept_across_growth", kept);
#else
    TEST_IGNORE_MESSAGE("NT_HASH_LABELS not enabled");
#endif
}

/* ---- Lifecycle test ---- */

/* Shutdown forgets every label; the registry starts again on the next one. */
void test_shutdown_forgets_labels(void) {
    const nt_hash32_t h = nt_hash32_str("before_shutdown");
    nt_hash_shutdown();
    TEST_ASSERT_NULL(nt_hash32_label(h));
    TEST_ASSERT_EQUAL_STRING(NT_HASH_LABELS ? "before_shutdown" : NULL, nt_hash32_label(nt_hash32_str("before_shutdown")));
}

void test_hash64_streaming_matches_oneshot(void) {
    static const uint8_t data[] = "The quick brown fox jumps over the lazy dog! 0123456789abcdef";
    const uint32_t len = (uint32_t)(sizeof(data) - 1U);
    const nt_hash64_t expected = nt_hash64(data, len);

    nt_hash64_state_t st;
    nt_hash64_init(&st);
    nt_hash64_update(&st, NULL, 0U);
    nt_hash64_update(&st, data, 1U);
    nt_hash64_update(&st, data + 1U, 17U);
    nt_hash64_update(&st, data + 18U, 32U);
    nt_hash64_update(&st, data + 50U, len - 50U);
    TEST_ASSERT_EQUAL_HEX64(expected.value, nt_hash64_finish(&st).value);

    nt_hash64_state_t empty;
    nt_hash64_init(&empty);
    TEST_ASSERT_EQUAL_HEX64(nt_hash64_str("").value, nt_hash64_finish(&empty).value);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_hash32_known_vector);
    RUN_TEST(test_hash64_known_vector);
    RUN_TEST(test_hash64_streaming_matches_oneshot);
    RUN_TEST(test_hash32_str_wrapper);
    RUN_TEST(test_hash64_str_wrapper);
    RUN_TEST(test_hash32_empty);
    RUN_TEST(test_hash64_empty);
    RUN_TEST(test_hash32_deterministic);
    RUN_TEST(test_hash64_deterministic);
    RUN_TEST(test_hash32_distribution);
    RUN_TEST(test_hash64_distribution);
    RUN_TEST(test_hash_binary_data);
    RUN_TEST(test_label_register_and_lookup);
    RUN_TEST(test_label_table_fills);
    RUN_TEST(test_label_disabled_returns_null);
    RUN_TEST(test_shutdown_forgets_labels);
    return UNITY_END();
}
