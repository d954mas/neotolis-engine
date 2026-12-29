/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <stdio.h>
#include <stdlib.h>

/* clang-format off */
#include "fs/nt_fs.h"
#include "unity.h"
/* clang-format on */

#define FILE_PATH "build/test_fs.bin"

void setUp(void) {}
void tearDown(void) { (void)remove(FILE_PATH); }

static void write_file(const uint8_t *data, size_t size) {
    FILE *file = fopen(FILE_PATH, "wb");
    TEST_ASSERT_NOT_NULL(file);
    const size_t written = fwrite(data, 1, size, file);
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    TEST_ASSERT_EQUAL_UINT64(size, written);
}

/* Text mode would stop at 0x1A and join the line break on Windows. */
static void test_reads_every_byte(void) {
    const uint8_t bytes[] = {'a', 0x00, 0x1A, '\r', '\n', 0xFF};
    write_file(bytes, sizeof bytes);
    uint32_t size = 0;
    uint8_t *data = nt_fs_read_file(FILE_PATH, &size);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL_UINT32(sizeof bytes, size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(bytes, data, sizeof bytes);
    free(data);
}

static void test_missing_file_is_null(void) {
    uint32_t size = 1;
    TEST_ASSERT_NULL(nt_fs_read_file(FILE_PATH, &size));
    TEST_ASSERT_EQUAL_UINT32(0, size);
}

static void test_empty_file_is_null(void) {
    write_file((const uint8_t *)"", 0);
    uint32_t size = 1;
    TEST_ASSERT_NULL(nt_fs_read_file(FILE_PATH, &size));
    TEST_ASSERT_EQUAL_UINT32(0, size);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_reads_every_byte);
    RUN_TEST(test_missing_file_is_null);
    RUN_TEST(test_empty_file_is_null);
    return UNITY_END();
}
