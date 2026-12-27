/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* clang-format off */
#include "blob/nt_blob.h"
#include "resource/nt_resource.h"
#include "hash/nt_hash.h"
#include "http/nt_http.h"
#include "fs/nt_fs.h"
#include "time/nt_time.h"
#include "nt_blob_format.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "core/nt_assert.h"
#include "unity.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_test_pack.h"
/* clang-format on */

#define EXPECT_ASSERT_WITH(stmt, text)                                                                                                                                                                 \
    do {                                                                                                                                                                                               \
        NT_TEST_EXPECT_ASSERT(stmt);                                                                                                                                                                   \
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(nt_test_assert_last_expr, (text)), nt_test_assert_last_expr);                                                                                              \
    } while (0)

// #region counting activator
#define FIRST_HANDLE 100U
#define MAX_HANDLES 4096U

static uint32_t s_attempts;
static uint32_t s_created;
static uint32_t s_destroyed;
static uint32_t s_alive_limit;
static uint32_t s_fail_next;
static double s_activate_seconds;
static bool s_dead[MAX_HANDLES];

/* Every object gets its own handle, so a test can tell which one a name shows. */
static uint32_t counting_activate(const uint8_t *data, uint32_t size) {
    (void)data;
    (void)size;
    s_attempts++;
    if (s_activate_seconds > 0.0) {
        nt_time_sleep(s_activate_seconds);
    }
    if (s_fail_next > 0) {
        s_fail_next--;
        return 0;
    }
    s_created++;
    TEST_ASSERT_TRUE_MESSAGE(s_created - s_destroyed <= s_alive_limit, "more objects alive than the pool holds");
    TEST_ASSERT_LESS_THAN_UINT32(MAX_HANDLES, s_created);
    return FIRST_HANDLE + s_created - 1U;
}

static void counting_deactivate(uint32_t handle) {
    TEST_ASSERT_TRUE_MESSAGE(handle >= FIRST_HANDLE && handle < FIRST_HANDLE + s_created, "destroying a handle never created");
    TEST_ASSERT_FALSE_MESSAGE(s_dead[handle - FIRST_HANDLE], "object destroyed twice");
    s_dead[handle - FIRST_HANDLE] = true;
    s_destroyed++;
}

static void register_counting(uint8_t type) { nt_resource_register_type(type, counting_activate, counting_deactivate); }

static void assert_counts(uint32_t created, uint32_t destroyed) {
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(created, s_created, "created");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(destroyed, s_destroyed, "destroyed");
}
// #endregion

// #region pack builder and files
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding) -- field order follows the initializers
typedef struct {
    const char *name;
    uint8_t type;
    const char *alias_of; /* earlier owner entry, NULL = own bytes */
    uint8_t tag;          /* first payload byte after a blob header */
} entry_t;                // NOLINT(clang-analyzer-optin.performance.Padding) -- field order follows the initializers

#define MAX_FILES 8U

static char s_files[MAX_FILES][96];
static uint32_t s_file_count;

static nt_hash64_t eid(const char *name) { return nt_hash64_str(name); }
/* Memory packs use the hash of their name as the id; a file pack's id is the hash of its path. */
static nt_hash32_t pid(const char *name) { return nt_hash32_str(name); }

static nt_hash32_t fid(const char *name) {
    char path[96];
    (void)snprintf(path, sizeof path, "build/test_resource_%s.ntpack", name);
    return nt_hash32_str(path);
}

/* Returns malloc'd sealed bytes. */
static uint8_t *build_pack(const entry_t *specs, uint32_t count, uint32_t *out_size) {
    const uint32_t header = (uint32_t)(sizeof(NtPackHeader) + (count * sizeof(NtAssetEntry)));
    const uint32_t stride = (NT_TEST_ASSET_PAYLOAD + NT_PACK_ASSET_ALIGN - 1U) & ~(NT_PACK_ASSET_ALIGN - 1U);
    const uint32_t total = header + (count * stride);
    uint8_t *blob = (uint8_t *)calloc(1, total);
    TEST_ASSERT_NOT_NULL(blob);
    *(NtPackHeader *)blob = (NtPackHeader){.magic = NT_PACK_MAGIC, .version = NT_PACK_VERSION, .asset_count = (uint16_t)count};
    NtAssetEntry *entries = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    for (uint32_t i = 0; i < count; i++) {
        uint32_t owner = i;
        for (uint32_t k = 0; specs[i].alias_of != NULL && k < i; k++) {
            if (strcmp(specs[k].name, specs[i].alias_of) == 0) {
                owner = k;
            }
        }
        entries[i] = (NtAssetEntry){
            .resource_id = eid(specs[i].name).value,
            .owner_entry = (uint16_t)owner,
            .asset_type = specs[i].type,
            .offset = header + (owner * stride),
            .size = NT_TEST_ASSET_PAYLOAD,
        };
        if (owner == i) {
            blob[header + (i * stride) + sizeof(NtBlobAssetHeader)] = specs[i].tag;
        }
    }
    nt_test_seal_pack(blob, total);
    *out_size = total;
    return blob;
}

static nt_hash32_t open_memory(const char *pack, const entry_t *specs, uint32_t count) {
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, count, &size);
    nt_resource_open_memory(pid(pack), blob, size);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(pid(pack)));
    return pid(pack);
}

static void write_bytes(const char *path, const uint8_t *data, uint32_t size) {
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    const size_t written = fwrite(data, 1, size, file);
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    TEST_ASSERT_EQUAL_UINT32(size, (uint32_t)written);
}

/* The returned path lives until tearDown, which removes the file. */
static const char *write_pack(const char *pack, const entry_t *specs, uint32_t count) {
    TEST_ASSERT_LESS_THAN_UINT32(MAX_FILES, s_file_count);
    char *path = s_files[s_file_count++];
    (void)snprintf(path, sizeof s_files[0], "build/test_resource_%s.ntpack", pack);
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, count, &size);
    write_bytes(path, blob, size);
    free(blob);
    return path;
}

/* Writes the file, opens it and takes the one step that reads it. */
static const char *load_file(const char *pack, const entry_t *specs, uint32_t count) {
    const char *path = write_pack(pack, specs, count);
    char passed[96];
    memcpy(passed, path, sizeof passed);
    TEST_ASSERT_EQUAL_UINT32(fid(pack).value, nt_resource_open(passed).value);
    memset(passed, 0, sizeof passed); /* later reads must not need the caller's string */
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid(pack)));
    return path;
}

static void set_file_hidden(const char *path, bool hidden) {
    char away[128];
    (void)snprintf(away, sizeof away, "%s.hidden", path);
    TEST_ASSERT_EQUAL_INT(0, rename(hidden ? path : away, hidden ? away : path));
}
// #endregion

// #region observation
static void steps(uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        nt_resource_step();
    }
}

/* A request holds its I/O slot until the result is taken, so the free ones tell how many are out. */
static uint32_t free_io_slots(void) {
    nt_fs_request_t held[NT_FS_MAX_REQUESTS];
    uint32_t count = 0;
    while (count < NT_FS_MAX_REQUESTS) {
        held[count] = nt_fs_read_file("build/test_resource_no_such_file");
        if (held[count].id == 0) {
            break;
        }
        count++;
    }
    for (uint32_t i = 0; i < count; i++) {
        nt_fs_free(held[i]);
    }
    return count;
}

static nt_resource_pack_info_t info_of(nt_hash32_t pack) {
    nt_resource_pack_info_t info = {0};
    for (uint16_t i = 0; i < nt_resource_pack_count(); i++) {
        TEST_ASSERT_TRUE(nt_resource_pack_info(i, &info));
        if (info.id == pack.value) {
            return info;
        }
    }
    TEST_FAIL_MESSAGE("pack is not registered");
    return info;
}

static uint8_t entry_state(const char *entry) {
    nt_resource_asset_info_t info = {0};
    for (uint32_t i = 0; i < nt_resource_asset_count(); i++) {
        TEST_ASSERT_TRUE(nt_resource_asset_info(i, &info));
        if (info.resource_id == eid(entry).value) {
            return info.state;
        }
    }
    TEST_FAIL_MESSAGE("entry is not registered");
    return 0;
}

static nt_resource_t tex(const char *name) { return nt_resource_declare(eid(name), NT_ASSET_TEXTURE); }
static nt_resource_t mesh(const char *name) { return nt_resource_declare(eid(name), NT_ASSET_MESH); }
static nt_resource_t blob_name(const char *name) { return nt_resource_declare(eid(name), NT_ASSET_BLOB); }

static const uint8_t *read_blob(nt_resource_t res, uint32_t *size) {
    const nt_blob_view_t view = nt_blob_read((nt_blob_t){nt_resource_get(res)});
    if (size != NULL) {
        *size = view.size;
    }
    return view.data;
}
// #endregion

void setUp(void) {
    s_attempts = 0;
    s_created = 0;
    s_destroyed = 0;
    s_alive_limit = UINT32_MAX;
    s_fail_next = 0;
    s_activate_seconds = 0.0;
    memset(s_dead, 0, sizeof s_dead);
    nt_blob_init(8);
    nt_http_init();
    nt_fs_init();
    nt_resource_init();
    register_counting(NT_ASSET_MESH);
    register_counting(NT_ASSET_TEXTURE);
    nt_resource_register_type(NT_ASSET_BLOB, nt_blob_activate, nt_blob_deactivate);
}

void tearDown(void) {
    nt_resource_shutdown();
    nt_blob_shutdown();
    nt_fs_shutdown();
    nt_http_shutdown();
    for (uint32_t i = 0; i < s_file_count; i++) {
        char away[128];
        (void)snprintf(away, sizeof away, "%s.hidden", s_files[i]);
        (void)remove(s_files[i]);
        (void)remove(away);
    }
    s_file_count = 0;
}

static const entry_t s_one_tex[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}};
static const entry_t s_one_mesh[] = {{"hull", NT_ASSET_MESH, NULL, 0}};
static const entry_t s_sd_hd[] = {{"sd", NT_ASSET_TEXTURE, NULL, 0}, {"hd", NT_ASSET_TEXTURE, NULL, 0}, {"face", NT_ASSET_TEXTURE, NULL, 0}};
static const entry_t s_three_tex[] = {{"a", NT_ASSET_TEXTURE, NULL, 0}, {"b", NT_ASSET_TEXTURE, NULL, 0}, {"c", NT_ASSET_TEXTURE, NULL, 0}};

// #region lifecycle and names
static void test_init_shutdown(void) {
    nt_resource_assign_all(open_memory("m", s_three_tex, 3));
    nt_resource_bind(tex("own"), 7);
    nt_resource_step();
    nt_resource_shutdown();
    assert_counts(3, 3);
}

static void test_second_init_asserts(void) { EXPECT_ASSERT_WITH(nt_resource_init(), "already initialized"); }

static void test_settings_before_init_assert(void) {
    nt_resource_shutdown();
    EXPECT_ASSERT_WITH(nt_resource_set_activate_time_budget(1.0F), "not initialized");
    EXPECT_ASSERT_WITH(nt_resource_set_retry_policy(1, 1, 1), "not initialized");
    EXPECT_ASSERT_WITH(nt_resource_set_http_idle_timeout(1), "not initialized");
}

static void test_declare_returns_stable_handles(void) {
    const nt_resource_t first = mesh("stable");
    TEST_ASSERT_EQUAL_UINT32(1, first.id);
    TEST_ASSERT_EQUAL_UINT32(first.id, mesh("stable").id);
    TEST_ASSERT_EQUAL_UINT32(2, mesh("other").id);
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_MESH, nt_resource_get_asset_type(first));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(first));
}

static void test_invalid_handle_reads_as_empty_and_undeclared_asserts(void) {
    TEST_ASSERT_EQUAL_UINT32(0, NT_RESOURCE_INVALID.id);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(NT_RESOURCE_INVALID));
    TEST_ASSERT_FALSE(nt_resource_is_ready(NT_RESOURCE_INVALID));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(NT_RESOURCE_INVALID));
    TEST_ASSERT_EQUAL_UINT8(0, nt_resource_get_asset_type(NT_RESOURCE_INVALID));
    const nt_resource_t valid = mesh("declared");
    const nt_resource_t undeclared[] = {{.id = valid.id + 1U}, {.id = UINT32_MAX}};
    for (uint32_t i = 0; i < 2; i++) {
        NT_TEST_EXPECT_ASSERT((void)nt_resource_get(undeclared[i]));
        NT_TEST_EXPECT_ASSERT((void)nt_resource_is_ready(undeclared[i]));
        NT_TEST_EXPECT_ASSERT((void)nt_resource_get_state(undeclared[i]));
        NT_TEST_EXPECT_ASSERT((void)nt_resource_get_asset_type(undeclared[i]));
        NT_TEST_EXPECT_ASSERT(nt_resource_bind(undeclared[i], 1));
    }
}

static void test_declare_misuse_asserts_before_a_name_exists(void) {
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), NT_RESOURCE_MAX_ASSET_TYPES));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), UINT8_MAX));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), 0));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), NT_ASSET_FONT));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), NT_ASSET_ATLAS_PAGE));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare((nt_hash64_t){0}, NT_ASSET_MESH));
    TEST_ASSERT_EQUAL_UINT32(1, mesh("good").id);
    NT_TEST_EXPECT_ASSERT((void)tex("good"));
}

static void test_bind_shows_at_once_and_carries_game_types(void) {
    const uint8_t types[] = {NT_ASSET_MESH, NT_ASSET_LAST + 1U, NT_RESOURCE_MAX_ASSET_TYPES - 1U};
    const char *names[] = {"own_mesh", "own_low", "own_high"};
    for (uint32_t i = 0; i < 3; i++) {
        const nt_resource_t res = nt_resource_declare(eid(names[i]), types[i]);
        nt_resource_bind(res, 7U + i);
        TEST_ASSERT_TRUE(nt_resource_is_ready(res));
        TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(res));
        TEST_ASSERT_EQUAL_UINT32(7U + i, nt_resource_get(res));
        nt_resource_bind(res, 70U + i);
        TEST_ASSERT_EQUAL_UINT32(70U + i, nt_resource_get(res));
        nt_resource_clear(res);
        TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(res));
    }
    nt_resource_step();
    assert_counts(0, 0);
}
// #endregion

// #region pack bytes
static void open_rejected(const char *pack, const uint8_t *bytes, uint32_t size) {
    uint8_t *blob = (uint8_t *)malloc(size);
    TEST_ASSERT_NOT_NULL(blob);
    memcpy(blob, bytes, size);
    nt_resource_open_memory(pid(pack), blob, size);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pid(pack)));
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    nt_resource_close(pid(pack));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(pid(pack)));
}

static void test_too_small_and_bad_magic_fail_the_pack(void) {
    /* One byte short of a header, with a valid magic and checksum: only the size check rejects it. */
    NtPackHeader h = {.magic = NT_PACK_MAGIC, .version = NT_PACK_VERSION};
    h.checksum = nt_test_pack_checksum((const uint8_t *)&h, sizeof h - 1U);
    open_rejected("small", (const uint8_t *)&h, sizeof h - 1U);

    h.magic = 0xDEADBEEF;
    h.checksum = nt_test_pack_checksum((const uint8_t *)&h, sizeof h);
    open_rejected("magic", (const uint8_t *)&h, sizeof h);
}

/* The checksum covers every byte after its field: the version, the asset count, the manifest, the payloads and the length. */
static void test_bad_checksum_fails_the_pack(void) {
    uint32_t size = 0;
    uint8_t *blob = build_pack(s_one_mesh, 1, &size);
    const NtAssetEntry *entry = (const NtAssetEntry *)(blob + sizeof(NtPackHeader));
    const uint32_t damaged[] = {offsetof(NtPackHeader, checksum),
                                offsetof(NtPackHeader, version),
                                offsetof(NtPackHeader, asset_count),
                                (uint32_t)sizeof(NtPackHeader) + offsetof(NtAssetEntry, size),
                                entry->offset,
                                size - 1U};
    for (uint32_t i = 0; i < sizeof(damaged) / sizeof(damaged[0]); i++) {
        blob[damaged[i]] ^= 1U;
        open_rejected("sum", blob, size);
        blob[damaged[i]] ^= 1U;
    }
    open_rejected("sum", blob, size - 1U);
    nt_resource_open_memory(pid("sum"), blob, size);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(pid("sum")));
}

static void test_bad_version_asserts(void) {
    uint32_t size = 0;
    uint8_t *blob = build_pack(NULL, 0, &size);
    ((NtPackHeader *)blob)->version = 99;
    nt_test_seal_pack(blob, size);
    EXPECT_ASSERT_WITH(nt_resource_open_memory(pid("ver"), blob, size), "pack version mismatch");
    free(blob); /* the assert comes before the registry owns the bytes */
}

static void test_valid_empty_and_two_asset_packs(void) {
    (void)open_memory("empty", NULL, 0);
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    const entry_t two[] = {{"m", NT_ASSET_MESH, NULL, 0}, {"t", NT_ASSET_TEXTURE, NULL, 0}};
    (void)open_memory("two", two, 2);
    TEST_ASSERT_EQUAL_UINT16(2, nt_resource_asset_count());
    const nt_resource_t declared = mesh("m"); /* the entry of the same name is not assigned by that */
    steps(2);
    assert_counts(0, 0);
    TEST_ASSERT_FALSE(nt_resource_is_ready(declared));
}

/* A manifest behind a matching checksum is builder output, so every violation asserts. */
static void test_manifest_violations_assert(void) {
    static const char *const expected[] = {
        "invalid asset identity or owner", "invalid asset identity or owner", "invalid alias owner",    "invalid alias owner",     "invalid alias owner",     "invalid alias owner",
        "invalid asset identity or owner", "unsupported asset type",          "unsupported asset type", "entry data outside pack", "entry data outside pack", "manifest outside pack",
    };
    const entry_t aliases[] = {{"o", NT_ASSET_MESH, NULL, 0}, {"p", NT_ASSET_MESH, "o", 0}, {"q", NT_ASSET_MESH, "o", 0}};
    for (uint32_t violation = 0; violation < sizeof(expected) / sizeof(expected[0]); violation++) {
        uint32_t size = 0;
        uint8_t *blob = build_pack(aliases, 3, &size);
        NtAssetEntry *entries = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
        switch (violation) {
        case 0:
            entries[1].owner_entry = 3;
            break;
        case 1:
            entries[0].owner_entry = 1;
            break;
        case 2:
            entries[2].owner_entry = 1;
            break;
        case 3:
            entries[2].asset_type = NT_ASSET_TEXTURE;
            break;
        case 4:
            entries[2].offset += NT_PACK_ASSET_ALIGN;
            break;
        case 5:
            entries[2].size--;
            break;
        case 6:
            entries[2].resource_id = 0;
            break;
        case 7:
            entries[1].asset_type = 0;
            break;
        case 8:
            entries[1].asset_type = NT_ASSET_LAST + 1;
            break;
        case 9:
            entries[0].offset = size;
            break;
        case 10:
            entries[0].offset = sizeof(NtPackHeader);
            break;
        default:
            ((NtPackHeader *)blob)->asset_count = 9999;
            break;
        }
        nt_test_seal_pack(blob, size);
        EXPECT_ASSERT_WITH(nt_resource_open_memory(pid("violation"), blob, size), expected[violation]);
        free(blob);
        tearDown();
        setUp();
    }
}

/* A stale payload asserts before the activator. Cases corrupt magic, version or length. */
static void expect_header_assert(uint8_t type, uint32_t which) {
    const entry_t one[] = {{"stale", type, NULL, 0}};
    if (type == NT_ASSET_SKELETON) {
        register_counting(type);
    }
    uint32_t size = 0;
    uint8_t *blob = build_pack(one, 1, &size);
    NtAssetEntry *entry = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    if (which < 2) {
        blob[entry->offset + (which * 4U)] ^= 1U;
    } else {
        entry->size = (uint32_t)sizeof(NtMeshAssetHeader) - 1U;
    }
    ((NtPackHeader *)blob)->checksum = nt_test_pack_checksum(blob, size);
    nt_resource_open_memory(pid("stale_pack"), blob, size);
    nt_resource_assign_all(pid("stale_pack"));
    EXPECT_ASSERT_WITH(nt_resource_step(), which == 2 ? "shorter than its header" : "magic or version mismatch");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, s_attempts, "the activator never sees a mismatched header");
}

static void test_asset_magic_mismatch_asserts(void) { expect_header_assert(NT_ASSET_MESH, 0); }
static void test_asset_version_mismatch_asserts(void) { expect_header_assert(NT_ASSET_MESH, 1); }
static void test_asset_shorter_than_header_asserts(void) { expect_header_assert(NT_ASSET_MESH, 2); }
static void test_cpu_asset_magic_mismatch_asserts(void) { expect_header_assert(NT_ASSET_SKELETON, 0); }

/* Only the owner index makes entries share an object, whatever their byte ranges. */
static void test_alias_ranges_share_by_owner_only(void) {
    if (NT_RESOURCE_MAX_SLOTS < 8) {
        TEST_IGNORE_MESSAGE("requires eight names");
    }
    entry_t specs[8];
    char names[8][8];
    for (uint32_t i = 0; i < 8; i++) {
        (void)snprintf(names[i], sizeof names[i], "r%u", i);
        specs[i] = (entry_t){names[i], NT_ASSET_TEXTURE, NULL, 0};
    }
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, 8, &size);
    NtAssetEntry *entries = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    const uint32_t offsets[] = {192, 0, 192, 192, 64, 0, 320, 320};
    const uint32_t sizes[] = {64, 64, 32, 64, 64, 64, 32, 32};
    const uint16_t owners[] = {0, 1, 2, 0, 4, 1, 6, 7}; /* 6 and 7: equal ranges, own objects */
    const uint32_t objects[] = {0, 1, 2, 0, 3, 1, 4, 5};
    const uint32_t data_start = (uint32_t)(sizeof(NtPackHeader) + (8U * sizeof(NtAssetEntry)));
    for (uint32_t i = 0; i < 8; i++) {
        entries[i].offset = data_start + offsets[i];
        entries[i].size = sizes[i];
        entries[i].owner_entry = owners[i];
    }
    nt_test_seal_pack(blob, size);
    nt_resource_open_memory(pid("alias_ranges"), blob, size);
    nt_resource_assign_all(pid("alias_ranges"));
    nt_resource_step();
    assert_counts(6, 0);
    for (uint32_t i = 0; i < 8; i++) {
        TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + objects[i], nt_resource_get(tex(names[i])));
    }
    nt_resource_restore_gpu();
    nt_resource_step();
    assert_counts(12, 6);
    for (uint32_t i = 0; i < 8; i++) {
        TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 6U + objects[i], nt_resource_get(tex(names[i])));
    }
}
// #endregion

// #region loading
static void test_open_reads_the_file_in_the_next_step(void) {
    const char *path = write_pack("plain", s_one_mesh, 1);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(fid("plain")));
    nt_resource_open(path);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("plain")));
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("plain")));
    TEST_ASSERT_EQUAL_UINT16(1, nt_resource_asset_count());
    steps(10);
    TEST_ASSERT_TRUE(nt_resource_get_resident_blob_bytes() > 0); /* an open pack keeps its bytes */
    assert_counts(0, 0);                                         /* nothing assigned, nothing created */
}

static void expect_load_fails(const char *path) {
    nt_resource_set_retry_policy(3, 0, 0);
    const nt_hash32_t pack = nt_resource_open(path);
    steps(4); /* three attempts, each a read and a poll; the last poll is still ahead */
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(pack));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pack));
}

static void test_missing_file_fails_after_the_attempt_limit(void) { expect_load_fails("build/test_resource_no_such_file"); }

/* A completed read with no bytes is a failed attempt, not a request stuck in flight. */
static void test_empty_file_fails_after_the_attempt_limit(void) {
    const char *path = write_pack("zero", NULL, 0);
    write_bytes(path, (const uint8_t *)"", 0);
    expect_load_fails(path);
}

static void test_damaged_file_fails_and_close_open_reads_the_fixed_one(void) {
    uint32_t size = 0;
    uint8_t *blob = build_pack(s_one_mesh, 1, &size);
    const char *path = write_pack("fixed", s_one_mesh, 1);
    blob[size - 1U] ^= 1U;
    write_bytes(path, blob, size);
    nt_resource_open(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("fixed")));
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    blob[size - 1U] ^= 1U;
    write_bytes(path, blob, size);
    free(blob);
    nt_resource_close(fid("fixed"));
    nt_resource_open(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("fixed")));
    nt_resource_assign_all(fid("fixed"));
    nt_resource_step();
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(mesh("hull")));
}
// #endregion

// #region type registration
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_register_type_misuse_asserts(void) {
    NT_TEST_EXPECT_ASSERT(nt_resource_register_type(NT_RESOURCE_MAX_ASSET_TYPES, counting_activate, counting_deactivate));
    NT_TEST_EXPECT_ASSERT(nt_resource_register_type(0, counting_activate, counting_deactivate));
    NT_TEST_EXPECT_ASSERT(nt_resource_register_type(NT_ASSET_FONT, counting_activate, counting_deactivate));
    NT_TEST_EXPECT_ASSERT(nt_resource_register_type(NT_ASSET_ATLAS_PAGE, counting_activate, counting_deactivate));
    NT_TEST_EXPECT_ASSERT(nt_resource_register_type(NT_ASSET_SKELETON, NULL, NULL));
    EXPECT_ASSERT_WITH(nt_resource_register_type(NT_ASSET_SKELETON, counting_activate, NULL), "both callbacks");
    EXPECT_ASSERT_WITH(nt_resource_register_type(NT_ASSET_SKELETON, NULL, counting_deactivate), "both callbacks");
    EXPECT_ASSERT_WITH(nt_resource_register_type(NT_ASSET_MESH, counting_activate, counting_deactivate), "already registered");
}

static void test_assign_without_activator_asserts(void) {
    const entry_t one[] = {{"code", NT_ASSET_SHADER_CODE, NULL, 0}};
    const nt_hash32_t pack = open_memory("noact", one, 1); /* parsing asks for no activator */
    const nt_resource_t res = nt_resource_declare(eid("code"), NT_ASSET_SHADER_CODE);
    EXPECT_ASSERT_WITH(nt_resource_assign(res, pack, eid("code")), "no activator registered");
    EXPECT_ASSERT_WITH(nt_resource_assign_all(pack), "no activator registered");
}
// #endregion

// #region assign and pack misuse
static void test_assign_from_a_pack_that_is_not_ready_asserts(void) {
    const nt_resource_t res = tex("rock");
    NT_TEST_EXPECT_ASSERT(nt_resource_assign(res, pid("unknown"), eid("rock")));
    NT_TEST_EXPECT_ASSERT(nt_resource_assign_all(pid("unknown")));
    const char *path = write_pack("late", s_one_tex, 1);
    nt_resource_open(path);
    NT_TEST_EXPECT_ASSERT(nt_resource_assign(res, fid("late"), eid("rock")));
    NT_TEST_EXPECT_ASSERT(nt_resource_assign_all(fid("late")));
    nt_resource_step();
    nt_resource_assign(res, fid("late"), eid("rock"));
    nt_resource_step();
    nt_resource_close(fid("late"));
    NT_TEST_EXPECT_ASSERT(nt_resource_assign(res, fid("late"), eid("rock")));
    NT_TEST_EXPECT_ASSERT(nt_resource_assign_all(fid("late")));
}

static void test_assign_missing_entry_or_wrong_type_asserts(void) {
    const nt_hash32_t pack = open_memory("m", s_one_mesh, 1);
    NT_TEST_EXPECT_ASSERT(nt_resource_assign(mesh("other"), pack, eid("absent")));
    EXPECT_ASSERT_WITH(nt_resource_assign(tex("skin"), pack, eid("hull")), "different types");
    (void)tex("hull");
    NT_TEST_EXPECT_ASSERT(nt_resource_assign_all(pack));
}

static void test_opening_an_open_pack_asserts(void) {
    const char *path = write_pack("twice", s_one_tex, 1);
    nt_resource_open(path);
    EXPECT_ASSERT_WITH(nt_resource_open(path), "already open");
    uint32_t size = 0;
    uint8_t *blob = build_pack(s_one_tex, 1, &size);
    EXPECT_ASSERT_WITH(nt_resource_open_memory(fid("twice"), blob, size), "already open");
    nt_resource_open_memory(pid("mem"), blob, size);
    EXPECT_ASSERT_WITH(nt_resource_open_memory(pid("mem"), blob, size), "already open");
}

static void test_zero_id_is_a_pack_never_opened(void) {
    const nt_hash32_t zero = {0};
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(zero));
    TEST_ASSERT_NULL(nt_resource_entry_bytes(zero, eid("rock"), NULL));
    EXPECT_ASSERT_WITH(nt_resource_close(zero), "not open");
    uint32_t size = 0;
    uint8_t *blob = build_pack(s_one_tex, 1, &size);
    EXPECT_ASSERT_WITH(nt_resource_open_memory(zero, blob, size), "zero pack id");
    free(blob);
}

/* A pack closed in this frame holds its record until the step. */
static void test_pack_records_run_out(void) {
    char name[16];
    for (uint32_t i = 0; i < NT_RESOURCE_MAX_PACKS; i++) {
        (void)snprintf(name, sizeof name, "full%u", i);
        (void)open_memory(name, s_one_tex, 1);
    }
    nt_resource_close(pid("full0"));
    uint32_t size = 0;
    uint8_t *blob = build_pack(s_one_tex, 1, &size);
    EXPECT_ASSERT_WITH(nt_resource_open_memory(pid("extra"), blob, size), "NT_RESOURCE_MAX_PACKS");
    nt_resource_step();
    nt_resource_open_memory(pid("extra"), blob, size);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(pid("extra")));
}

static void test_closing_a_pack_that_is_not_open_asserts(void) {
    EXPECT_ASSERT_WITH(nt_resource_close(pid("unknown")), "not open");
    nt_resource_assign_all(open_memory("m", s_one_tex, 1));
    nt_resource_step();
    nt_resource_close(pid("m"));
    EXPECT_ASSERT_WITH(nt_resource_close(pid("m")), "not open");
}

static void test_assign_all_twice_changes_nothing(void) {
    const nt_hash32_t pack = open_memory("m", s_three_tex, 3);
    nt_resource_assign_all(pack);
    nt_resource_assign_all(pack);
    steps(3);
    assert_counts(3, 0);
    TEST_ASSERT_EQUAL_UINT32(4, tex("d").id); /* one name per entry */
    const uint32_t epoch = nt_resource_publication_epoch();
    nt_resource_assign_all(pack);
    steps(2);
    TEST_ASSERT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    assert_counts(3, 0);
}
// #endregion

// #region scenarios: assignment
static void test_only_assigned_variants_are_created(void) {
    const entry_t big[] = {
        {"a_sd", NT_ASSET_TEXTURE, NULL, 0}, {"a_hd", NT_ASSET_TEXTURE, NULL, 0}, {"b_sd", NT_ASSET_TEXTURE, NULL, 0}, {"b_hd", NT_ASSET_TEXTURE, NULL, 0}, {"c_hd", NT_ASSET_MESH, NULL, 0}};
    const nt_hash32_t pack = open_memory("big", big, 5);
    nt_resource_assign(tex("a"), pack, eid("a_sd"));
    nt_resource_assign(tex("b"), pack, eid("b_sd"));
    steps(3);
    assert_counts(2, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(tex("b")));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_REGISTERED, entry_state("a_hd"));
    const nt_resource_t late = tex("late");
    nt_resource_assign(late, pack, eid("a_sd"));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(late)); /* the object exists, the name is still empty */
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(late));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(late));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(late));
    assert_counts(2, 0);
}

static void test_upgrade_keeps_sd_until_hd_is_ready(void) {
    const nt_hash32_t pack = open_memory("v", s_sd_hd, 3);
    const entry_t extra[] = {{"extra", NT_ASSET_TEXTURE, NULL, 0}};
    const nt_resource_t filler = tex("filler"); /* declared first, so it takes the first budget slice */
    const nt_resource_t env = tex("env");
    const nt_resource_t face = tex("face");
    nt_resource_assign(env, pack, eid("sd"));
    nt_resource_assign(face, pack, eid("face"));
    nt_resource_step();
    assert_counts(2, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(env));

    s_activate_seconds = 0.003;
    nt_resource_set_activate_time_budget(1.0F);
    nt_resource_assign(filler, open_memory("x", extra, 1), eid("extra"));
    nt_resource_assign(env, pack, eid("hd"));
    nt_resource_step();
    assert_counts(3, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(env));
    TEST_ASSERT_TRUE(nt_resource_is_ready(env));
    nt_resource_step();
    assert_counts(4, 0); /* SD outlives the switch by one step */
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 3U, nt_resource_get(env));
    nt_resource_step();
    assert_counts(4, 1);
    TEST_ASSERT_TRUE(s_dead[0]);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(face));
}

static void test_reassigning_before_the_step_leaves_one_pending(void) {
    const nt_hash32_t pack = open_memory("v", s_sd_hd, 3);
    const nt_resource_t env = tex("env");
    nt_resource_assign(env, pack, eid("sd"));
    nt_resource_step();
    nt_resource_assign(env, pack, eid("hd"));
    nt_resource_assign(env, pack, eid("sd"));
    steps(3);
    assert_counts(1, 0); /* back to the shown one: HD is never created */
    nt_resource_assign(env, pack, eid("hd"));
    steps(3);
    assert_counts(2, 1);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(env));
}

static void test_failed_hd_keeps_sd_and_a_new_assign_tries_again(void) {
    const nt_hash32_t pack = open_memory("v", s_sd_hd, 3);
    const nt_resource_t env = tex("env");
    nt_resource_assign(env, pack, eid("sd"));
    nt_resource_step();
    s_fail_next = 1;
    nt_resource_assign(env, pack, eid("hd"));
    steps(5);
    TEST_ASSERT_EQUAL_UINT32(2, s_attempts); /* no retry on its own */
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(env));
    TEST_ASSERT_TRUE(nt_resource_is_ready(env));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(env));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_FAILED, entry_state("hd"));
    assert_counts(1, 0);
    nt_resource_assign(env, pack, eid("hd"));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(env));
    steps(3);
    assert_counts(2, 1);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(env));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(env));
}

static void test_replacing_a_level_is_over_when_its_names_report_ready(void) {
    const nt_hash32_t a = open_memory("level_a", s_three_tex, 3);
    const nt_hash32_t b = open_memory("level_b", s_three_tex, 3);
    nt_resource_assign_all(a);
    nt_resource_step();
    const nt_resource_t last = tex("c");
    nt_resource_set_activate_time_budget(0.5F); /* one object per step */
    s_activate_seconds = 0.002;
    nt_resource_assign_all(b);
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_TRUE(nt_resource_is_ready(last));
        TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(last));
        nt_resource_step();
    }
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(last));
    nt_resource_clear_all(a);
    TEST_ASSERT_EQUAL_UINT32(6, s_created);
    TEST_ASSERT_TRUE(nt_resource_is_ready(last));
}

static void test_level_change_in_one_frame_fits_one_level_of_objects(void) {
    s_alive_limit = 3;
    const nt_hash32_t a = open_memory("level_a", s_three_tex, 3);
    const nt_hash32_t b = open_memory("level_b", s_three_tex, 3);
    nt_resource_assign_all(a);
    nt_resource_step();
    assert_counts(3, 0);
    nt_resource_clear_all(a);
    nt_resource_close(a);
    nt_resource_assign_all(b);
    nt_resource_step();
    assert_counts(6, 3);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 3U, nt_resource_get(tex("a")));
    TEST_ASSERT_EQUAL_UINT16(1, nt_resource_pack_count());
}

static void check_last_assign_all_wins(const char *first, const char *last) {
    nt_resource_assign_all(pid(first));
    nt_resource_assign_all(pid(last));
    nt_resource_step();
    nt_resource_clear_all(pid(last));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(tex("rock"))); /* no fallback to the first pack */
}

static void test_last_assign_all_wins_in_either_order(void) {
    (void)open_memory("one", s_one_tex, 1);
    (void)open_memory("two", s_one_tex, 1);
    check_last_assign_all_wins("one", "two");
    check_last_assign_all_wins("two", "one");
    assert_counts(2, 2);
}

static void test_close_after_assigning_hd_keeps_sd_until_hd_is_ready(void) {
    const entry_t sd[] = {{"sd", NT_ASSET_TEXTURE, NULL, 0}};
    const entry_t hd[] = {{"first", NT_ASSET_TEXTURE, NULL, 0}, {"hd", NT_ASSET_TEXTURE, NULL, 0}};
    (void)load_file("sd_pack", sd, 1);
    (void)load_file("hd_pack", hd, 2);
    const nt_resource_t filler = tex("filler");
    const nt_resource_t env = tex("env");
    nt_resource_assign(env, fid("sd_pack"), eid("sd"));
    nt_resource_step();
    s_activate_seconds = 0.003;
    nt_resource_set_activate_time_budget(1.0F);
    nt_resource_assign(filler, fid("hd_pack"), eid("first"));
    nt_resource_assign(env, fid("hd_pack"), eid("hd"));
    nt_resource_close(fid("sd_pack"));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(env));
    TEST_ASSERT_TRUE(info_of(fid("sd_pack")).closed);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 2U, nt_resource_get(env));
    assert_counts(3, 0);
    nt_resource_step();
    assert_counts(3, 1);
    TEST_ASSERT_TRUE(s_dead[0]);
    TEST_ASSERT_EQUAL_UINT16(1, nt_resource_pack_count());
    TEST_ASSERT_EQUAL_UINT16(2, nt_resource_asset_count());
}

/* One record under two names and under two aliases is one object, which leaves with its last name. */
static void test_one_record_under_many_names_is_one_object(void) {
    const entry_t aliases[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}, {"stone", NT_ASSET_TEXTURE, "rock", 0}, {"pebble", NT_ASSET_TEXTURE, "rock", 0}};
    const nt_hash32_t pack = open_memory("al", aliases, 3);
    const nt_resource_t names[] = {tex("n0"), tex("n1"), tex("stone"), tex("pebble")};
    const char *const entries[] = {"rock", "rock", "stone", "pebble"};
    for (uint32_t i = 0; i < 4; i++) {
        nt_resource_assign(names[i], pack, eid(entries[i]));
    }
    nt_resource_step();
    assert_counts(1, 0);
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(names[i]));
    }
    for (uint32_t i = 0; i < 3; i++) {
        nt_resource_clear(names[i]);
        steps(2);
        assert_counts(1, 0);
    }
    nt_resource_assign(names[0], open_memory("m", s_one_tex, 1), eid("rock"));
    nt_resource_step();
    nt_resource_assign(names[3], pid("m"), eid("rock")); /* created already: the step only switches */
    steps(2);
    assert_counts(2, 1);
}

/* Assigning an alias creates the owner record's object, on records reused out of order. */
static void test_alias_alone_creates_the_owner_on_reused_records(void) {
    (void)open_memory("first", s_three_tex, 3);
    nt_resource_close(pid("first"));
    nt_resource_step();
    const entry_t aliases[] = {{"owner", NT_ASSET_MESH, NULL, 0}, {"alias", NT_ASSET_MESH, "owner", 0}};
    nt_resource_assign(mesh("alias"), open_memory("al", aliases, 2), eid("alias"));
    steps(2);
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(mesh("alias")));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_READY, entry_state("owner"));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_READY, entry_state("alias"));
}

static void test_clear_all_drops_only_the_references_into_that_pack(void) {
    const nt_hash32_t a = open_memory("a", s_sd_hd, 3);
    const nt_hash32_t b = open_memory("b", s_sd_hd, 3);
    const nt_resource_t current_a = tex("current_a");
    const nt_resource_t pending_a = tex("pending_a");
    const nt_resource_t bound = tex("bound");
    nt_resource_assign(current_a, a, eid("sd"));
    nt_resource_assign(pending_a, b, eid("sd"));
    nt_resource_bind(bound, 7);
    nt_resource_step();
    assert_counts(2, 0);
    const uint32_t b_handle = nt_resource_get(pending_a);
    nt_resource_assign(current_a, b, eid("hd"));
    nt_resource_assign(pending_a, a, eid("hd"));

    nt_resource_clear_all(a);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(current_a));
    TEST_ASSERT_EQUAL_UINT32(b_handle, nt_resource_get(pending_a));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(bound));
    steps(3);
    assert_counts(3, 1); /* A's HD is never created */
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 2U, nt_resource_get(current_a));
    TEST_ASSERT_EQUAL_UINT32(b_handle, nt_resource_get(pending_a));
    nt_resource_clear_all(pid("unknown"));
    nt_resource_clear_all((nt_hash32_t){0});
}

static void test_leaving_a_level_empties_names_at_once(void) {
    (void)load_file("level", s_three_tex, 3);
    nt_resource_assign_all(fid("level"));
    nt_resource_step();
    nt_resource_clear_all(fid("level"));
    nt_resource_close(fid("level"));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(tex("c")));
    assert_counts(3, 0);
    nt_resource_step();
    assert_counts(3, 3);
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_pack_count());
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    nt_resource_clear_all(fid("level")); /* forgotten: no-op */
}

/* The old object lives until the next step, so what was synced this frame still draws. */
static void test_clear_and_bind_defer_destruction_and_epoch_to_the_step(void) {
    nt_resource_assign_all(open_memory("m", s_three_tex, 3));
    steps(2);
    const uint32_t epoch = nt_resource_publication_epoch();
    nt_resource_clear(tex("a"));
    nt_resource_bind(tex("b"), 7);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(tex("b")));
    TEST_ASSERT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    assert_counts(3, 0);
    nt_resource_step();
    assert_counts(3, 2);
    TEST_ASSERT_NOT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    nt_resource_assign(tex("a"), pid("m"), eid("a"));
    nt_resource_clear(tex("a"));
    nt_resource_assign(tex("b"), pid("m"), eid("b"));
    nt_resource_bind(tex("b"), 8);
    steps(2);
    assert_counts(3, 2);
    TEST_ASSERT_EQUAL_UINT32(8, nt_resource_get(tex("b")));
}

static void test_pack_records_are_reused(void) {
    const nt_resource_t old = tex("rock");
    nt_resource_assign(old, open_memory("first", s_one_tex, 1), eid("rock"));
    nt_resource_step();
    nt_resource_clear_all(pid("first"));
    nt_resource_close(pid("first"));
    nt_resource_step();
    for (uint32_t i = 0; i < 3U * NT_RESOURCE_MAX_PACKS; i++) {
        char pack[16];
        (void)snprintf(pack, sizeof pack, "cycle%u", i);
        const nt_hash32_t id = open_memory(pack, s_three_tex, 3);
        nt_resource_assign(tex("slot"), id, eid("a"));
        nt_resource_step();
        TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(old));
        TEST_ASSERT_NULL(nt_resource_entry_bytes(id, eid("rock"), NULL));
        nt_resource_clear_all(id);
        nt_resource_close(id);
        nt_resource_step();
        TEST_ASSERT_EQUAL_UINT16(0, nt_resource_pack_count());
        TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    }
    assert_counts(1U + (3U * NT_RESOURCE_MAX_PACKS), 1U + (3U * NT_RESOURCE_MAX_PACKS));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(old));
}

// #endregion

// #region failures
static void test_failed_owner_is_attempted_once_for_all_its_aliases(void) {
    const entry_t aliases[] = {{"owner", NT_ASSET_MESH, NULL, 0}, {"alias", NT_ASSET_MESH, "owner", 0}};
    const nt_hash32_t pack = open_memory("al", aliases, 2);
    s_fail_next = 1;
    nt_resource_assign_all(pack);
    steps(5);
    TEST_ASSERT_EQUAL_UINT32(1, s_attempts);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(mesh("owner")));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(mesh("alias")));

    nt_resource_restore_gpu(); /* the loss may be why it failed */
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(2, s_attempts);
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(mesh("owner")));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(mesh("alias")));
}
// #endregion

// #region scenarios: close and reopen
static void check_close_before_creation_keeps_bytes_until_the_budget_is_done(nt_hash32_t pack) {
    nt_resource_assign_all(pack);
    nt_resource_close(pack);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(pack));
    s_activate_seconds = 0.003;
    nt_resource_set_activate_time_budget(1.0F);
    for (uint32_t i = 1; i <= 3; i++) {
        nt_resource_step();
        assert_counts(i, 0);
        TEST_ASSERT_TRUE(nt_resource_get_resident_blob_bytes() > 0);
    }
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("c")));
    TEST_ASSERT_TRUE(info_of(pack).closed);
    assert_counts(3, 0);
}

static void test_close_of_a_file_pack_before_creation(void) {
    (void)load_file("slow", s_three_tex, 3);
    check_close_before_creation_keeps_bytes_until_the_budget_is_done(fid("slow"));
}

static void test_close_of_a_memory_pack_before_creation(void) { check_close_before_creation_keeps_bytes_until_the_budget_is_done(open_memory("slow", s_three_tex, 3)); }

static void test_close_before_the_list_is_read_forgets_the_pack(void) {
    const char *path = write_pack("early", s_one_tex, 1);
    nt_resource_open(path);
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS - 1, free_io_slots());
    nt_resource_close(fid("early"));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(fid("early")));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_pack_count());
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
}

static void test_close_and_open_in_one_frame_reads_again_and_keeps_the_objects(void) {
    const char *path = load_file("same", s_one_tex, 1);
    nt_resource_assign_all(fid("same"));
    nt_resource_step();
    nt_resource_close(fid("same"));
    nt_resource_open(path);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("same")));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("same")));
    nt_resource_assign_all(fid("same"));
    steps(3);
    assert_counts(1, 0);
}

static void test_open_joins_the_request_in_flight(void) {
    const char *path = write_pack("join", s_one_tex, 1);
    nt_resource_open(path);
    nt_resource_close(fid("join"));
    nt_resource_open(path);
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS - 1, free_io_slots());
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("join")));
}

static void test_reopened_pack_no_name_uses_drops_its_old_list_before_the_read_ends(void) {
    const char *path = load_file("gone", s_one_tex, 1);
    set_file_hidden(path, true);
    nt_resource_close(fid("gone"));
    nt_resource_open(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("gone")));
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_asset_count());
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
}

static void test_another_path_after_a_failed_load_is_another_pack(void) {
    nt_resource_set_retry_policy(1, 0, 0);
    const nt_hash32_t missing = nt_resource_open("build/test_resource_no_such_file");
    steps(2);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(missing));
    const char *path = write_pack("mirror", s_one_tex, 1);
    nt_resource_close(missing);
    nt_resource_assign_all(open_memory("m", s_one_mesh, 1));
    const nt_hash32_t mirror = nt_resource_open(path);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(mirror));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(mirror));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(missing));
    TEST_ASSERT_EQUAL_UINT16(2, nt_resource_pack_count());
}

static void test_memory_bytes_under_the_id_of_a_used_file_pack_assert(void) {
    (void)load_file("one", s_one_tex, 1);
    nt_resource_assign_all(fid("one"));
    nt_resource_step();
    nt_resource_close(fid("one"));
    nt_resource_step();
    uint32_t size = 0;
    uint8_t *blob = build_pack(s_one_tex, 1, &size);
    EXPECT_ASSERT_WITH(nt_resource_open_memory(fid("one"), blob, size), "file pack");
    free(blob);
}

static void test_open_and_second_loss_during_a_reread_add_no_request(void) {
    const char *path = load_file("re", s_one_tex, 1);
    nt_resource_assign_all(fid("re"));
    nt_resource_step();
    nt_resource_close(fid("re"));
    nt_resource_step();
    nt_resource_restore_gpu();
    nt_resource_open(path); /* the reread is in flight */
    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS - 1, free_io_slots());
    steps(3); /* a second request would keep a slot */
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
    assert_counts(2, 1);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(tex("rock")));
}

static void test_open_and_loss_during_a_retry_wait_add_no_request(void) {
    const char *path = load_file("wait", s_one_tex, 1);
    nt_resource_assign_all(fid("wait"));
    nt_resource_step();
    nt_resource_close(fid("wait"));
    nt_resource_step();
    set_file_hidden(path, true);
    nt_resource_set_retry_policy(0, 1000000, 1000000);
    nt_resource_restore_gpu();
    steps(2);                     /* reads, fails, waits */
    set_file_hidden(path, false); /* another read would succeed */
    nt_resource_open(path);
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("wait")));
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
    assert_counts(1, 1);
}
// #endregion

// #region scenarios: context loss
static void test_loss_rereads_a_closed_pack_and_keeps_handles(void) {
    (void)load_file("lost", s_three_tex, 3);
    nt_resource_assign_all(fid("lost"));
    nt_resource_step();
    nt_resource_close(fid("lost"));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    const nt_resource_t a = tex("a");
    const uint32_t epoch = nt_resource_publication_epoch();

    nt_resource_restore_gpu();
    assert_counts(3, 3);
    TEST_ASSERT_FALSE(nt_resource_is_ready(a));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(a));
    TEST_ASSERT_NOT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    steps(3);
    assert_counts(6, 3);
    TEST_ASSERT_EQUAL_UINT32(a.id, tex("a").id);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 3U, nt_resource_get(a));
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    TEST_ASSERT_TRUE(info_of(fid("lost")).closed);
}

static void test_loss_keeps_cpu_objects_and_bound_objects(void) {
    const entry_t mixed[] = {{"hull", NT_ASSET_MESH, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 5}, {"data2", NT_ASSET_BLOB, "data", 0}};
    (void)load_file("mixed", mixed, 3);
    nt_resource_assign_all(fid("mixed"));
    nt_resource_bind(tex("own"), 7);
    nt_resource_step();
    nt_resource_close(fid("mixed"));
    nt_resource_step();
    const uint32_t cpu = nt_resource_get(blob_name("data"));
    const uint8_t *payload = read_blob(blob_name("data"), NULL);

    nt_resource_restore_gpu();
    assert_counts(1, 1);
    TEST_ASSERT_EQUAL_UINT32(cpu, nt_resource_get(blob_name("data")));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(tex("own")));
    steps(3);
    assert_counts(2, 1);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(mesh("hull")));
    TEST_ASSERT_EQUAL_UINT32(cpu, nt_resource_get(blob_name("data2")));
    TEST_ASSERT_EQUAL_PTR(payload, read_blob(blob_name("data2"), NULL));
}

/* A closed pack whose names hold CPU objects only has nothing to create again. */
static void test_loss_rereads_no_cpu_only_pack(void) {
    register_counting(NT_ASSET_SKELETON);
    const entry_t cpu[] = {{"rig", NT_ASSET_SKELETON, NULL, 0}};
    const nt_resource_t rig = nt_resource_declare(eid("rig"), NT_ASSET_SKELETON);
    (void)load_file("cpu", cpu, 1);
    nt_resource_assign_all(fid("cpu"));
    nt_resource_step();
    nt_resource_close(fid("cpu"));
    nt_resource_step();
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_READY, info_of(fid("cpu")).state);
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(rig));
    assert_counts(1, 0);
    nt_resource_clear(rig);
    nt_resource_step();
    assert_counts(1, 1);
}

/* The loss comes while a replaced and a cleared object still wait for the step that destroys them. */
static void test_loss_retires_objects_that_names_take_back(void) {
    const nt_hash32_t pack = open_memory("v", s_sd_hd, 3);
    const nt_resource_t env = tex("env");
    const nt_resource_t face = tex("face");
    nt_resource_assign(env, pack, eid("sd"));
    nt_resource_assign(face, pack, eid("face"));
    nt_resource_step();
    nt_resource_assign(env, pack, eid("hd"));
    nt_resource_step();
    nt_resource_clear(face);
    nt_resource_restore_gpu();
    assert_counts(3, 3);
    nt_resource_assign(env, pack, eid("sd"));
    nt_resource_assign(face, pack, eid("face"));
    nt_resource_step();
    assert_counts(6, 3); /* HD, still shown when SD was assigned, comes back too */
    TEST_ASSERT_FALSE(s_dead[nt_resource_get(env) - FIRST_HANDLE]);
    TEST_ASSERT_FALSE(s_dead[nt_resource_get(face) - FIRST_HANDLE]);
    nt_resource_step();
    assert_counts(6, 4);
}

static void test_loss_after_the_last_name_left_rereads_nothing(void) {
    (void)load_file("gone", s_one_tex, 1);
    nt_resource_assign_all(fid("gone"));
    nt_resource_step();
    nt_resource_close(fid("gone"));
    nt_resource_step();
    nt_resource_clear(tex("rock"));
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
    TEST_ASSERT_EQUAL_UINT16(0, nt_resource_pack_count());
    assert_counts(1, 1);
}

/* The blob keeps the pack remembered while the reread that no name needs any more finishes. */
static void test_reread_no_name_waits_for_frees_its_bytes(void) {
    const entry_t mixed[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 5}};
    (void)load_file("off", mixed, 2);
    nt_resource_assign_all(fid("off"));
    nt_resource_step();
    nt_resource_close(fid("off"));
    nt_resource_step();
    nt_resource_restore_gpu();
    nt_resource_step(); /* issues the reread */
    nt_resource_clear(tex("rock"));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_READY, info_of(fid("off")).state);
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
    assert_counts(1, 1);
    TEST_ASSERT_TRUE(nt_resource_is_ready(blob_name("data")));
}

/* SD shown, HD to be tried again and both closed: whichever file arrives first, HD ends up shown. */
static void check_loss_with_pending_hd(bool hd_first) {
    const entry_t sd[] = {{"sd", NT_ASSET_TEXTURE, NULL, 0}};
    const entry_t hd[] = {{"hd", NT_ASSET_TEXTURE, NULL, 0}};
    const char *sd_path = load_file("sd_pack", sd, 1);
    const char *hd_path = load_file("hd_pack", hd, 1);
    const nt_resource_t env = tex("env");
    nt_resource_assign(env, fid("sd_pack"), eid("sd"));
    nt_resource_step();
    s_fail_next = 1;
    nt_resource_assign(env, fid("hd_pack"), eid("hd"));
    nt_resource_step();
    nt_resource_close(fid("sd_pack"));
    nt_resource_close(fid("hd_pack"));
    steps(2);
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    nt_resource_set_retry_policy(0, 0, 0);
    const char *late = hd_first ? sd_path : hd_path;
    set_file_hidden(late, true);

    nt_resource_restore_gpu();
    steps(2);
    assert_counts(2, 1);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(env));
    set_file_hidden(late, false);
    steps(5);
    if (hd_first) {
        assert_counts(2, 1); /* SD is not needed any more: its pack is forgotten */
        TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(env));
    } else {
        assert_counts(3, 2);
        TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 2U, nt_resource_get(env));
    }
    TEST_ASSERT_EQUAL_UINT16(1, nt_resource_pack_count());
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
}

static void test_loss_with_pending_hd_arriving_first(void) { check_loss_with_pending_hd(true); }
static void test_loss_with_pending_hd_arriving_second(void) { check_loss_with_pending_hd(false); }

static void test_loss_with_a_visible_stub_while_the_pack_loads(void) {
    nt_resource_open(write_pack("ground_pack", s_one_tex, 1));
    const nt_resource_t ground = tex("rock");
    nt_resource_bind(ground, 7);
    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(ground));
    nt_resource_bind(ground, 8);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("ground_pack")));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(8, nt_resource_get(ground));
    nt_resource_assign(ground, fid("ground_pack"), eid("rock"));
    TEST_ASSERT_EQUAL_UINT32(8, nt_resource_get(ground));
    steps(2);
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(ground));
}

static void test_retry_series_restarts_for_each_reread(void) {
    const char *path = load_file("series", s_one_tex, 1);
    nt_resource_assign_all(fid("series"));
    nt_resource_step();
    nt_resource_close(fid("series"));
    nt_resource_step();
    nt_resource_set_retry_policy(3, 0, 0);
    for (uint32_t i = 0; i < 3; i++) {
        set_file_hidden(path, true);
        nt_resource_restore_gpu();
        steps(2); /* one failed attempt */
        set_file_hidden(path, false);
        steps(5); /* created, then the bytes are freed */
        TEST_ASSERT_TRUE(nt_resource_is_ready(tex("rock")));
    }
    set_file_hidden(path, true);
    nt_resource_restore_gpu();
    steps(4);
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_LOADING, info_of(fid("series")).state);
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_FAILED, info_of(fid("series")).state);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("rock")));
}

static void test_reopening_after_a_failed_reread_fills_the_names(void) {
    const char *path = load_file("back", s_three_tex, 3);
    nt_resource_assign_all(fid("back"));
    nt_resource_step();
    nt_resource_close(fid("back"));
    nt_resource_bind(tex("b"), 7); /* a later choice stays */
    nt_resource_step();
    set_file_hidden(path, true);
    nt_resource_set_retry_policy(1, 0, 0);
    nt_resource_restore_gpu();
    steps(2);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("a")));
    set_file_hidden(path, false);

    (void)nt_resource_open(path);
    nt_resource_close(fid("back"));
    steps(3);
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(tex("b")));
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("c")));
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    assert_counts(5, 3);
}

/* One restore can reread more closed packs than there are I/O slots: finding none is a failed attempt, not a failed pack. */
static void test_reread_without_io_slot_follows_retry_policy(void) {
    (void)load_file("busy", s_one_tex, 1);
    nt_resource_assign_all(fid("busy"));
    nt_resource_step();
    nt_resource_close(fid("busy"));
    nt_resource_step();
    nt_resource_set_retry_policy(0, 0, 0);
    nt_fs_request_t held[NT_FS_MAX_REQUESTS];
    for (uint32_t i = 0; i < NT_FS_MAX_REQUESTS; i++) {
        held[i] = nt_fs_read_file("build/test_resource_no_such_file");
    }
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_LOADING, info_of(fid("busy")).state);
    for (uint32_t i = 0; i < NT_FS_MAX_REQUESTS; i++) {
        nt_fs_free(held[i]);
    }
    steps(3);
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_READY, info_of(fid("busy")).state);
    assert_counts(2, 1);
}

typedef enum { OTHER_BYTES, DAMAGED_BYTE, CUT_SHORT } change_t;

static void check_changed_file_fails_the_reread(change_t change) {
    const entry_t first[] = {{"hull", NT_ASSET_MESH, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 5}};
    const entry_t other[] = {{"hull", NT_ASSET_MESH, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 6}};
    const char *path = load_file("changed", first, 2);
    nt_resource_assign_all(fid("changed"));
    nt_resource_step();
    nt_resource_close(fid("changed"));
    nt_resource_step();
    const uint32_t cpu = nt_resource_get(blob_name("data"));
    uint32_t size = 0;
    uint8_t *blob = build_pack(change == OTHER_BYTES ? other : first, 2, &size);
    if (change == DAMAGED_BYTE) {
        blob[size - 1U] ^= 1U; /* the stored checksum still matches the first read */
    }
    write_bytes(path, blob, change == CUT_SHORT ? 3U : size);
    free(blob);
    (void)open_memory("bystander", s_one_tex, 1);

    nt_resource_restore_gpu();
    steps(4);
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_FAILED, info_of(fid("changed")).state);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(mesh("hull")));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_READY, entry_state("data"));
    TEST_ASSERT_EQUAL_UINT32(cpu, nt_resource_get(blob_name("data")));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_REGISTERED, entry_state("rock"));
    TEST_ASSERT_EQUAL_UINT32(NT_FS_MAX_REQUESTS, free_io_slots());
    assert_counts(1, 1);
}

static void test_damaged_file_fails_the_reread(void) { check_changed_file_fails_the_reread(DAMAGED_BYTE); }
static void test_cut_file_fails_the_reread(void) { check_changed_file_fails_the_reread(CUT_SHORT); }
static void test_other_file_fails_the_reread_while_names_use_the_old(void) {
    check_changed_file_fails_the_reread(OTHER_BYTES);
    nt_resource_clear_all(fid("changed"));
    nt_resource_open("build/test_resource_changed.ntpack");
    nt_resource_step();
    nt_resource_assign_all(fid("changed"));
    nt_resource_step();
    assert_counts(2, 1);
    TEST_ASSERT_TRUE(nt_resource_is_ready(mesh("hull")));
}

static void test_changed_file_is_taken_in_one_frame(void) {
    const char *path = load_file("live", s_one_tex, 1);
    nt_resource_assign_all(fid("live"));
    nt_resource_step();
    (void)write_pack("live", s_one_mesh, 1);
    nt_resource_clear_all(fid("live"));
    nt_resource_close(fid("live"));
    nt_resource_open(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("live")));
    assert_counts(1, 1);
    nt_resource_assign_all(fid("live"));
    nt_resource_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(mesh("hull")));
    TEST_ASSERT_FALSE(nt_resource_is_ready(tex("rock")));
    assert_counts(2, 1);
}
// #endregion

// #region scenarios: memory packs
static void test_memory_pack_assets_outlive_its_bytes(void) {
    const entry_t mixed[] = {{"hull", NT_ASSET_MESH, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 0xAB}, {"data2", NT_ASSET_BLOB, "data", 0}};
    nt_resource_assign_all(open_memory("mem", mixed, 3));
    nt_resource_close(pid("mem"));
    steps(3);
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(mesh("hull")));
    uint32_t payload_size = 0;
    const uint8_t *payload = read_blob(blob_name("data2"), &payload_size);
    TEST_ASSERT_EQUAL_PTR(payload, read_blob(blob_name("data"), NULL));
    TEST_ASSERT_EQUAL_UINT32(NT_TEST_ASSET_PAYLOAD - sizeof(NtBlobAssetHeader), payload_size);
    TEST_ASSERT_EQUAL_HEX8(0xAB, payload[0]);
}

static void test_loss_waits_for_a_closed_memory_pack_to_be_opened_again(void) {
    nt_resource_assign_all(open_memory("mem", s_three_tex, 3));
    nt_resource_assign(tex("b"), open_memory("other", s_one_tex, 1), eid("rock")); /* a later choice */
    nt_resource_close(pid("mem"));
    steps(2);
    assert_counts(3, 0);

    nt_resource_restore_gpu();
    steps(3);
    assert_counts(4, 3);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(tex("a")));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, info_of(pid("mem")).state); /* no file to reread */

    (void)open_memory("mem", s_three_tex, 3);
    nt_resource_close(pid("mem"));
    steps(2);
    assert_counts(6, 3);
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 3U, nt_resource_get(tex("b")));
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("c")));
}

static void test_reopening_a_memory_pack_with_other_bytes_fails(void) {
    nt_resource_assign_all(open_memory("mem", s_one_mesh, 1));
    nt_resource_step();
    nt_resource_close(pid("mem"));
    nt_resource_restore_gpu();
    uint32_t size = 0;
    uint8_t *other = build_pack(s_one_tex, 1, &size);
    nt_resource_open_memory(pid("mem"), other, size);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pid("mem")));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(mesh("hull")));
    TEST_ASSERT_EQUAL_UINT64(0, nt_resource_get_resident_blob_bytes());
    steps(2);
    assert_counts(1, 1);

    nt_resource_close(pid("mem"));
    (void)open_memory("mem", s_one_mesh, 1);
    nt_resource_step();
    assert_counts(2, 1);
    TEST_ASSERT_TRUE(nt_resource_is_ready(mesh("hull")));
}

static void test_reopening_a_memory_pack_before_its_bytes_go_replaces_them(void) {
    nt_resource_assign_all(open_memory("mem", s_one_mesh, 1));
    const uint64_t bytes = nt_resource_get_resident_blob_bytes();
    nt_resource_close(pid("mem"));
    (void)open_memory("mem", s_one_mesh, 1);
    TEST_ASSERT_EQUAL_UINT64(bytes, nt_resource_get_resident_blob_bytes());
    steps(2);
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT64(bytes, nt_resource_get_resident_blob_bytes());
}
// #endregion

// #region placeholder
static void test_placeholder_fills_empty_texture_names_only(void) {
    const nt_resource_t stand_in = tex("stand_in");
    const nt_resource_t empty = tex("empty");
    const nt_resource_t shown = tex("shown");
    const nt_resource_t no_mesh = mesh("no_mesh");
    nt_resource_bind(stand_in, 999);
    nt_resource_set_placeholder_texture(stand_in);
    nt_resource_bind(shown, 42);
    s_fail_next = 1;
    nt_resource_assign(tex("rock"), open_memory("m", s_one_tex, 1), eid("rock"));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(999, nt_resource_get(empty));
    TEST_ASSERT_EQUAL_UINT32(999, nt_resource_get(tex("rock"))); /* failed */
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("rock")));
    TEST_ASSERT_FALSE(nt_resource_is_ready(empty));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(empty));
    TEST_ASSERT_EQUAL_UINT32(42, nt_resource_get(shown));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(no_mesh));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(NT_RESOURCE_INVALID));
    nt_resource_set_placeholder_texture(NT_RESOURCE_INVALID);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(empty));
    NT_TEST_EXPECT_ASSERT(nt_resource_set_placeholder_texture(no_mesh));
}

static void test_placeholder_follows_its_name(void) {
    nt_resource_assign_all(open_memory("m", s_one_tex, 1));
    const nt_resource_t empty = tex("empty");
    nt_resource_set_placeholder_texture(tex("rock"));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(empty));
    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(empty));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(empty));
    nt_resource_clear(tex("rock"));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(empty));
}
// #endregion

// #region publication epoch
static void expect_epoch_moves(uint32_t *epoch) {
    TEST_ASSERT_EQUAL_UINT32(*epoch, nt_resource_publication_epoch()); /* only the step reports it */
    nt_resource_step();
    TEST_ASSERT_NOT_EQUAL_UINT32(*epoch, nt_resource_publication_epoch());
    steps(3); /* settle */
    *epoch = nt_resource_publication_epoch();
    steps(3);
    TEST_ASSERT_EQUAL_UINT32(*epoch, nt_resource_publication_epoch());
}

static void test_epoch_moves_only_after_a_change(void) {
    const nt_hash32_t pack = open_memory("m", s_sd_hd, 3);
    const nt_resource_t env = tex("env");
    steps(2);
    uint32_t epoch = nt_resource_publication_epoch();
    steps(2);
    TEST_ASSERT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    nt_resource_bind(env, 7);
    expect_epoch_moves(&epoch);
    nt_resource_bind(env, 7); /* already so */
    steps(2);
    TEST_ASSERT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    nt_resource_clear(env);
    expect_epoch_moves(&epoch);
    nt_resource_assign(env, pack, eid("sd"));
    expect_epoch_moves(&epoch);
    s_fail_next = 1;
    nt_resource_assign(env, pack, eid("hd"));
    expect_epoch_moves(&epoch);
}
// #endregion

// #region input entries and siblings
static void test_entry_bytes_need_an_open_resident_pack(void) {
    const entry_t fonts[] = {{"font", NT_ASSET_FONT, NULL, 0}, {"hull", NT_ASSET_MESH, NULL, 0}};
    const char *path = write_pack("font", fonts, 2);
    uint32_t size = 99;
    TEST_ASSERT_NULL(nt_resource_entry_bytes(fid("font"), eid("font"), &size));
    TEST_ASSERT_EQUAL_UINT32(0, size);
    nt_resource_open(path);
    TEST_ASSERT_NULL(nt_resource_entry_bytes(fid("font"), eid("font"), &size));
    nt_resource_step();
    const uint8_t *bytes = nt_resource_entry_bytes(fid("font"), eid("font"), &size);
    TEST_ASSERT_NOT_NULL(bytes);
    TEST_ASSERT_EQUAL_UINT32(NT_TEST_ASSET_PAYLOAD, size);
    uint32_t magic = 0;
    memcpy(&magic, bytes, sizeof magic);
    TEST_ASSERT_EQUAL_UINT32(NT_FONT_MAGIC, magic);
    TEST_ASSERT_NULL(nt_resource_entry_bytes(fid("font"), eid("absent"), &size));

    nt_resource_assign(mesh("hull"), fid("font"), eid("hull"));
    nt_resource_step();
    nt_resource_close(fid("font"));
    TEST_ASSERT_NULL(nt_resource_entry_bytes(fid("font"), eid("font"), &size));
    nt_resource_step();
    nt_resource_restore_gpu();
    steps(3);
    assert_counts(2, 1);
    TEST_ASSERT_NULL(nt_resource_entry_bytes(fid("font"), eid("font"), &size));
    nt_resource_open(path);
    nt_resource_step();
    TEST_ASSERT_NOT_NULL(nt_resource_entry_bytes(fid("font"), eid("font"), &size));
}

static void test_input_entries_are_never_created_or_named(void) {
    const entry_t pages[] = {{"data", NT_ASSET_BLOB, NULL, 0}, {"page", NT_ASSET_ATLAS_PAGE, NULL, 0}, {"font", NT_ASSET_FONT, NULL, 0}};
    const nt_hash32_t pack = open_memory("p", pages, 3);
    nt_resource_assign_all(pack);
    steps(2);
    TEST_ASSERT_TRUE(nt_resource_is_ready(blob_name("data")));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_REGISTERED, entry_state("page"));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_STATE_REGISTERED, entry_state("font"));
    TEST_ASSERT_EQUAL_UINT32(2, mesh("next_name").id); /* assign_all declared the blob alone */
    EXPECT_ASSERT_WITH(nt_resource_assign(blob_name("data"), pack, eid("page")), "different types");
}

static nt_hash64_t s_sibling_id;
static const uint8_t *s_sibling_bytes;
static uint32_t s_sibling_size;

static uint32_t sibling_probe_activate(const uint8_t *data, uint32_t size) {
    (void)data;
    (void)size;
    s_sibling_bytes = nt_resource_sibling_bytes(s_sibling_id, &s_sibling_size);
    return 1;
}

static void sibling_probe_deactivate(uint32_t handle) { (void)handle; }

static void probe_sibling(nt_hash32_t pack, const char *entry, nt_hash64_t sibling) {
    s_sibling_id = sibling;
    nt_resource_assign(nt_resource_declare(eid("probe"), NT_ASSET_SHADER_CODE), pack, eid(entry));
    nt_resource_step();
}

static void test_sibling_bytes_reads_an_input_entry_of_the_activating_pack(void) {
    nt_resource_register_type(NT_ASSET_SHADER_CODE, sibling_probe_activate, sibling_probe_deactivate);
    const entry_t specs[] = {{"first", NT_ASSET_SHADER_CODE, NULL, 0}, {"page", NT_ASSET_ATLAS_PAGE, NULL, 0}, {"second", NT_ASSET_SHADER_CODE, NULL, 0}, {"third", NT_ASSET_SHADER_CODE, NULL, 0}};
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, 4, &size);
    const NtAssetEntry *entries = (const NtAssetEntry *)(blob + sizeof(NtPackHeader));
    nt_resource_open_memory(pid("s"), blob, size);

    probe_sibling(pid("s"), "first", eid("page"));
    TEST_ASSERT_EQUAL_PTR(blob + entries[1].offset, s_sibling_bytes);
    TEST_ASSERT_EQUAL_UINT32(entries[1].size, s_sibling_size);
    uint32_t page_size = 0;
    EXPECT_ASSERT_WITH((void)nt_resource_sibling_bytes(eid("page"), &page_size), "only inside an activator");
    EXPECT_ASSERT_WITH(probe_sibling(pid("s"), "second", eid("first")), "not an input type");
    EXPECT_ASSERT_WITH(probe_sibling(pid("s"), "third", eid("not_in_pack")), "missing from the pack");
}
// #endregion

// #region enumeration
static void test_pack_and_asset_info_fields(void) {
    const nt_hash32_t loading_id = nt_resource_open("build/test_resource_no_such_file");
    (void)open_memory("first", s_one_tex, 1);
    TEST_ASSERT_EQUAL_UINT16(2, nt_resource_pack_count());
    nt_resource_pack_info_t out;
    TEST_ASSERT_FALSE(nt_resource_pack_info(2, &out));
    const nt_resource_pack_info_t first = info_of(pid("first"));
    TEST_ASSERT_EQUAL_UINT16(1, first.asset_count);
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_READY, first.state);
    TEST_ASSERT_FALSE(first.closed);
    const nt_resource_pack_info_t loading = info_of(loading_id);
    TEST_ASSERT_EQUAL_UINT16(0, loading.asset_count);
    TEST_ASSERT_EQUAL_UINT8(NT_PACK_STATE_LOADING, loading.state);

    nt_resource_asset_info_t asset;
    TEST_ASSERT_TRUE(nt_resource_asset_info(0, &asset));
    TEST_ASSERT_FALSE(nt_resource_asset_info(1, &asset));
    TEST_ASSERT_EQUAL_UINT64(eid("rock").value, asset.resource_id);
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_TEXTURE, asset.type);
    TEST_ASSERT_EQUAL_UINT16(first.pack_index, asset.pack_index);
}

static void test_next_asset_lists_one_ready_pack(void) {
    (void)open_memory("other", s_sd_hd, 3);
    const entry_t mixed[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}, {"font", NT_ASSET_FONT, NULL, 0}, {"stone", NT_ASSET_TEXTURE, "rock", 0}};
    const nt_hash32_t pack = open_memory("m", mixed, 3);
    uint32_t cursor = 0;
    nt_resource_asset_info_t info;
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_TRUE(nt_resource_next_asset(pack, &cursor, &info));
        TEST_ASSERT_EQUAL_UINT64(eid(mixed[i].name).value, info.resource_id);
        TEST_ASSERT_EQUAL_UINT8(mixed[i].type, info.type);
    }
    TEST_ASSERT_FALSE(nt_resource_next_asset(pack, &cursor, &info));
    nt_resource_close(pack);
    cursor = 0;
    NT_TEST_EXPECT_ASSERT((void)nt_resource_next_asset(pack, &cursor, &info));
}
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_init_shutdown);
    RUN_TEST(test_second_init_asserts);
    RUN_TEST(test_settings_before_init_assert);
    RUN_TEST(test_declare_returns_stable_handles);
    RUN_TEST(test_invalid_handle_reads_as_empty_and_undeclared_asserts);
    RUN_TEST(test_declare_misuse_asserts_before_a_name_exists);
    RUN_TEST(test_bind_shows_at_once_and_carries_game_types);

    RUN_TEST(test_too_small_and_bad_magic_fail_the_pack);
    RUN_TEST(test_bad_checksum_fails_the_pack);
    RUN_TEST(test_bad_version_asserts);
    RUN_TEST(test_valid_empty_and_two_asset_packs);
    RUN_TEST(test_manifest_violations_assert);
    RUN_TEST(test_asset_magic_mismatch_asserts);
    RUN_TEST(test_asset_version_mismatch_asserts);
    RUN_TEST(test_asset_shorter_than_header_asserts);
    RUN_TEST(test_cpu_asset_magic_mismatch_asserts);
    RUN_TEST(test_alias_ranges_share_by_owner_only);

    RUN_TEST(test_open_reads_the_file_in_the_next_step);
    RUN_TEST(test_missing_file_fails_after_the_attempt_limit);
    RUN_TEST(test_empty_file_fails_after_the_attempt_limit);
    RUN_TEST(test_damaged_file_fails_and_close_open_reads_the_fixed_one);

    RUN_TEST(test_register_type_misuse_asserts);
    RUN_TEST(test_assign_without_activator_asserts);

    RUN_TEST(test_assign_from_a_pack_that_is_not_ready_asserts);
    RUN_TEST(test_assign_missing_entry_or_wrong_type_asserts);
    RUN_TEST(test_opening_an_open_pack_asserts);
    RUN_TEST(test_zero_id_is_a_pack_never_opened);
    RUN_TEST(test_pack_records_run_out);
    RUN_TEST(test_closing_a_pack_that_is_not_open_asserts);
    RUN_TEST(test_assign_all_twice_changes_nothing);

    RUN_TEST(test_only_assigned_variants_are_created);
    RUN_TEST(test_upgrade_keeps_sd_until_hd_is_ready);
    RUN_TEST(test_reassigning_before_the_step_leaves_one_pending);
    RUN_TEST(test_failed_hd_keeps_sd_and_a_new_assign_tries_again);
    RUN_TEST(test_replacing_a_level_is_over_when_its_names_report_ready);
    RUN_TEST(test_level_change_in_one_frame_fits_one_level_of_objects);
    RUN_TEST(test_last_assign_all_wins_in_either_order);
    RUN_TEST(test_close_after_assigning_hd_keeps_sd_until_hd_is_ready);
    RUN_TEST(test_one_record_under_many_names_is_one_object);
    RUN_TEST(test_alias_alone_creates_the_owner_on_reused_records);
    RUN_TEST(test_clear_all_drops_only_the_references_into_that_pack);
    RUN_TEST(test_leaving_a_level_empties_names_at_once);
    RUN_TEST(test_clear_and_bind_defer_destruction_and_epoch_to_the_step);
    RUN_TEST(test_pack_records_are_reused);

    RUN_TEST(test_failed_owner_is_attempted_once_for_all_its_aliases);

    RUN_TEST(test_close_of_a_file_pack_before_creation);
    RUN_TEST(test_close_of_a_memory_pack_before_creation);
    RUN_TEST(test_close_before_the_list_is_read_forgets_the_pack);
    RUN_TEST(test_close_and_open_in_one_frame_reads_again_and_keeps_the_objects);
    RUN_TEST(test_open_joins_the_request_in_flight);
    RUN_TEST(test_reopened_pack_no_name_uses_drops_its_old_list_before_the_read_ends);
    RUN_TEST(test_another_path_after_a_failed_load_is_another_pack);
    RUN_TEST(test_memory_bytes_under_the_id_of_a_used_file_pack_assert);
    RUN_TEST(test_open_and_second_loss_during_a_reread_add_no_request);
    RUN_TEST(test_open_and_loss_during_a_retry_wait_add_no_request);

    RUN_TEST(test_loss_rereads_a_closed_pack_and_keeps_handles);
    RUN_TEST(test_loss_keeps_cpu_objects_and_bound_objects);
    RUN_TEST(test_loss_rereads_no_cpu_only_pack);
    RUN_TEST(test_loss_retires_objects_that_names_take_back);
    RUN_TEST(test_loss_after_the_last_name_left_rereads_nothing);
    RUN_TEST(test_reread_no_name_waits_for_frees_its_bytes);
    RUN_TEST(test_loss_with_pending_hd_arriving_first);
    RUN_TEST(test_loss_with_pending_hd_arriving_second);
    RUN_TEST(test_loss_with_a_visible_stub_while_the_pack_loads);
    RUN_TEST(test_retry_series_restarts_for_each_reread);
    RUN_TEST(test_reopening_after_a_failed_reread_fills_the_names);
    RUN_TEST(test_reread_without_io_slot_follows_retry_policy);
    RUN_TEST(test_damaged_file_fails_the_reread);
    RUN_TEST(test_cut_file_fails_the_reread);
    RUN_TEST(test_other_file_fails_the_reread_while_names_use_the_old);
    RUN_TEST(test_changed_file_is_taken_in_one_frame);

    RUN_TEST(test_memory_pack_assets_outlive_its_bytes);
    RUN_TEST(test_loss_waits_for_a_closed_memory_pack_to_be_opened_again);
    RUN_TEST(test_reopening_a_memory_pack_with_other_bytes_fails);
    RUN_TEST(test_reopening_a_memory_pack_before_its_bytes_go_replaces_them);

    RUN_TEST(test_placeholder_fills_empty_texture_names_only);
    RUN_TEST(test_placeholder_follows_its_name);
    RUN_TEST(test_epoch_moves_only_after_a_change);

    RUN_TEST(test_entry_bytes_need_an_open_resident_pack);
    RUN_TEST(test_input_entries_are_never_created_or_named);
    RUN_TEST(test_sibling_bytes_reads_an_input_entry_of_the_activating_pack);

    RUN_TEST(test_pack_and_asset_info_fields);
    RUN_TEST(test_next_asset_lists_one_ready_pack);
    return UNITY_END();
}
