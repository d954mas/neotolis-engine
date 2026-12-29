/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* clang-format off */
#include "blob/nt_blob.h"
#include "resource/nt_resource.h"
#include "hash/nt_hash.h"
#include "http/nt_http_internal.h"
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
static double s_now;
static bool s_dead[MAX_HANDLES];

/* Replaces the clock of nt_time: only the test and its slow activator move it. */
double nt_time_now(void) { return s_now; }

/* Every object gets its own handle, so a test can tell which one a name shows. */
static uint32_t counting_activate(const uint8_t *data, uint32_t size) {
    (void)data;
    (void)size;
    s_attempts++;
    s_now += s_activate_seconds;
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

#define DISK_FILE "build/test_resource_disk.ntpack"
#define MAX_FILES (NT_RESOURCE_MAX_PACKS + 1U)

typedef struct {
    char url[96];
    uint8_t *data;
    uint32_t size;
    bool hidden; /* the server answers s_hidden_status */
} file_t;

static file_t s_files[MAX_FILES]; /* what the server behind nt_http holds */
static uint32_t s_file_count;
static uint16_t s_hidden_status; /* 0: the server never answers */

static file_t *find_file(const char *url) {
    for (uint32_t i = 0; i < s_file_count; i++) {
        if (strcmp(s_files[i].url, url) == 0) {
            return &s_files[i];
        }
    }
    return NULL;
}

/* The backend of nt_http. A request ends at once, but its slot stays taken until the registry reads the result. */
bool nt_http_backend_init(void) { return true; }
void nt_http_backend_shutdown(void) {}
void nt_http_backend_update(void) {}
void nt_http_backend_cancel(uint16_t slot_index) { (void)slot_index; }
void nt_http_backend_request(uint16_t slot_index) {
    NtHttpSlot *slot = nt_http_get_slot(slot_index);
    const file_t *file = find_file(slot->url);
    if (file == NULL) {
        slot->state = (uint8_t)NT_HTTP_STATE_FAILED; /* no such server */
        return;
    }
    if (file->hidden && s_hidden_status == 0) {
        slot->received = slot->total = 7;
        return;
    }
    slot->state = (uint8_t)NT_HTTP_STATE_DONE;
    slot->status = file->hidden ? s_hidden_status : 200;
    if (file->size > 0) { /* a hidden file is sent too: only the status rejects it */
        slot->data = (uint8_t *)malloc(file->size);
        TEST_ASSERT_NOT_NULL(slot->data);
        memcpy(slot->data, file->data, file->size);
        slot->size = file->size;
    }
}

static nt_hash64_t eid(const char *name) { return nt_hash64_str(name); }

/* The handle of the pack whose file write_pack(name) makes. */
static nt_pack_t fid(const char *name) {
    char path[96];
    (void)snprintf(path, sizeof path, "build/test_resource_%s.ntpack", name);
    return (nt_pack_t){nt_hash32_str(path).value};
}

static nt_resource_url_options_t s_url_options; /* of the packs opened from now on */

static nt_pack_t open_url(const char *url) { return nt_resource_open_url(url, &s_url_options); }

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

/* Puts a copy on the server, over the file of the same URL. */
static void write_bytes(const char *url, const uint8_t *data, uint32_t size) {
    file_t *file = find_file(url);
    if (file == NULL) {
        TEST_ASSERT_LESS_THAN_UINT32(MAX_FILES, s_file_count);
        file = &s_files[s_file_count++];
        (void)snprintf(file->url, sizeof file->url, "%s", url);
    }
    free(file->data);
    file->data = (uint8_t *)malloc(size + 1U);
    TEST_ASSERT_NOT_NULL(file->data);
    memcpy(file->data, data, size);
    file->size = size;
}

/* The returned URL lives until tearDown. Frees blob. */
static const char *write_blob(const char *pack, uint8_t *blob, uint32_t size) {
    char url[96];
    (void)snprintf(url, sizeof url, "build/test_resource_%s.ntpack", pack);
    write_bytes(url, blob, size);
    free(blob);
    return find_file(url)->url;
}

static const char *write_pack(const char *pack, const entry_t *specs, uint32_t count) {
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, count, &size);
    return write_blob(pack, blob, size);
}

/* Writes the file, opens it and takes the one step that reads it. */
static const char *load_file(const char *pack, const entry_t *specs, uint32_t count) {
    const char *path = write_pack(pack, specs, count);
    char passed[96];
    memcpy(passed, path, sizeof passed);
    TEST_ASSERT_EQUAL_UINT32(fid(pack).id, open_url(passed).id);
    memset(passed, 0, sizeof passed); /* later reads must not need the caller's string */
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid(pack)));
    return path;
}

static nt_pack_t open_pack(const char *pack, const entry_t *specs, uint32_t count) {
    (void)load_file(pack, specs, count);
    return fid(pack);
}

/* The same for bytes the test built itself, a pack or not. */
static nt_pack_t open_blob(const char *pack, uint8_t *blob, uint32_t size) {
    const nt_pack_t opened = open_url(write_blob(pack, blob, size));
    nt_resource_step();
    return opened;
}

static void set_file_hidden(const char *url, bool hidden) { find_file(url)->hidden = hidden; }
// #endregion

// #region observation
static void steps(uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        s_now += 8.0; /* the longest wait between two attempts */
        nt_resource_step();
    }
}

/* A request holds its I/O slot until the result is taken, so the free ones tell how many are out. */
static uint32_t free_io_slots(void) {
    nt_http_request_t held[NT_HTTP_MAX_REQUESTS];
    uint32_t count = 0;
    while (count < NT_HTTP_MAX_REQUESTS) {
        held[count] = nt_http_request("build/test_resource_no_such_file");
        if (held[count].id == 0) {
            break;
        }
        count++;
    }
    for (uint32_t i = 0; i < count; i++) {
        nt_http_free(held[i]);
    }
    return count;
}

static nt_resource_pack_info_t info_of(nt_pack_t pack) {
    nt_resource_pack_info_t info = {0};
    for (uint32_t cursor = 0; nt_resource_next_pack(&cursor, &info);) {
        if (info.pack.id == pack.id) {
            return info;
        }
    }
    TEST_FAIL_MESSAGE("pack is not registered");
    return info;
}

typedef struct {
    uint32_t packs;
    uint32_t entries;
    uint32_t bytes;
} totals_t;

/* Over every pack the registry remembers. */
static totals_t totals(void) {
    totals_t sum = {0};
    nt_resource_pack_info_t info;
    for (uint32_t cursor = 0; nt_resource_next_pack(&cursor, &info);) {
        sum.packs++;
        sum.entries += info.entry_count;
        sum.bytes += info.resident_bytes;
    }
    return sum;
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
    s_now = 0.0;
    s_url_options = (nt_resource_url_options_t){.retry_delay_ms = 500, .max_retry_delay_ms = 8000, .idle_timeout_ms = 30000};
    s_hidden_status = 503;
    memset(s_dead, 0, sizeof s_dead);
    nt_blob_init(8);
    nt_http_init();
    nt_resource_init();
    register_counting(NT_ASSET_MESH);
    register_counting(NT_ASSET_TEXTURE);
    nt_resource_register_type(NT_ASSET_BLOB, nt_blob_activate, nt_blob_deactivate);
}

void tearDown(void) {
    nt_resource_shutdown();
    nt_blob_shutdown();
    nt_http_shutdown();
    for (uint32_t i = 0; i < s_file_count; i++) {
        free(s_files[i].data);
        s_files[i] = (file_t){0};
    }
    s_file_count = 0;
    (void)remove(DISK_FILE);
}

static const entry_t s_one_tex[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}};
static const entry_t s_one_mesh[] = {{"hull", NT_ASSET_MESH, NULL, 0}};
static const entry_t s_sd_hd[] = {{"sd", NT_ASSET_TEXTURE, NULL, 0}, {"hd", NT_ASSET_TEXTURE, NULL, 0}, {"face", NT_ASSET_TEXTURE, NULL, 0}};
static const entry_t s_three_tex[] = {{"a", NT_ASSET_TEXTURE, NULL, 0}, {"b", NT_ASSET_TEXTURE, NULL, 0}, {"c", NT_ASSET_TEXTURE, NULL, 0}};

// #region lifecycle and names
static void test_init_shutdown(void) {
    nt_resource_assign_all(open_pack("m", s_three_tex, 3));
    nt_resource_bind(tex("own"), 7);
    nt_resource_step();
    nt_resource_shutdown();
    assert_counts(3, 3);
}

static void test_second_init_asserts(void) { EXPECT_ASSERT_WITH(nt_resource_init(), "already initialized"); }

static void test_settings_before_init_assert(void) {
    nt_resource_shutdown();
    EXPECT_ASSERT_WITH(nt_resource_set_activate_time_budget(1.0F), "not initialized");
}

static void test_declare_returns_stable_handles(void) {
    const nt_resource_t first = mesh("stable");
    TEST_ASSERT_EQUAL_UINT32(1, first.id);
    TEST_ASSERT_EQUAL_UINT32(first.id, mesh("stable").id);
    TEST_ASSERT_EQUAL_UINT32(2, mesh("other").id);
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_MESH, nt_resource_get_asset_type(first));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_NONE, nt_resource_get_state(first));
}

static void test_invalid_handle_reads_as_empty_and_undeclared_asserts(void) {
    TEST_ASSERT_EQUAL_UINT32(0, NT_RESOURCE_INVALID.id);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(NT_RESOURCE_INVALID));
    TEST_ASSERT_FALSE(nt_resource_is_ready(NT_RESOURCE_INVALID));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_NONE, nt_resource_get_state(NT_RESOURCE_INVALID));
    TEST_ASSERT_EQUAL_UINT8(0, nt_resource_get_asset_type(NT_RESOURCE_INVALID));
    NT_TEST_EXPECT_ASSERT(nt_resource_bind(NT_RESOURCE_INVALID, 1));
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
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), NT_ASSET_LAST + 1));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), UINT8_MAX));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), 0));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), NT_ASSET_FONT));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare(eid("bad"), NT_ASSET_ATLAS_PAGE));
    NT_TEST_EXPECT_ASSERT((void)nt_resource_declare((nt_hash64_t){0}, NT_ASSET_MESH));
    TEST_ASSERT_EQUAL_UINT32(1, mesh("good").id);
    NT_TEST_EXPECT_ASSERT((void)tex("good"));
}

static void test_bind_shows_at_once(void) {
    const nt_resource_t res = mesh("own");
    nt_resource_bind(res, 7);
    TEST_ASSERT_TRUE(nt_resource_is_ready(res));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(res));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(res));
    nt_resource_bind(res, 70);
    TEST_ASSERT_EQUAL_UINT32(70, nt_resource_get(res));
    nt_resource_clear(res);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(res));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_NONE, nt_resource_get_state(res));
    nt_resource_step();
    assert_counts(0, 0);
}
// #endregion

// #region pack bytes
static void open_rejected(const char *pack, const uint8_t *bytes, uint32_t size) {
    uint8_t *blob = (uint8_t *)malloc(size);
    TEST_ASSERT_NOT_NULL(blob);
    memcpy(blob, bytes, size);
    const nt_pack_t opened = open_blob(pack, blob, size);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(opened));
    TEST_ASSERT_EQUAL_UINT32(0, totals().entries);
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
    nt_resource_close(opened);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(opened));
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
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(open_blob("sum", blob, size)));
}

static void test_bad_version_asserts(void) {
    uint32_t size = 0;
    uint8_t *blob = build_pack(NULL, 0, &size);
    ((NtPackHeader *)blob)->version = 99;
    nt_test_seal_pack(blob, size);
    open_url(write_blob("ver", blob, size));
    EXPECT_ASSERT_WITH(nt_resource_step(), "pack version mismatch");
}

static void test_valid_empty_and_two_asset_packs(void) {
    (void)open_pack("empty", NULL, 0);
    TEST_ASSERT_EQUAL_UINT32(0, totals().entries);
    const entry_t two[] = {{"m", NT_ASSET_MESH, NULL, 0}, {"t", NT_ASSET_TEXTURE, NULL, 0}};
    (void)open_pack("two", two, 2);
    TEST_ASSERT_EQUAL_UINT32(2, totals().entries);
    const nt_resource_t declared = mesh("m"); /* the entry of the same name is not assigned by that */
    steps(2);
    assert_counts(0, 0);
    TEST_ASSERT_FALSE(nt_resource_is_ready(declared));
}

/* A manifest behind a matching checksum is builder output, so every violation asserts. */
static void test_manifest_violations_assert(void) {
    static const char *const expected[] = {
        "invalid asset identity or owner", "invalid asset identity or owner", "invalid alias owner",    "invalid alias owner",     "invalid alias owner",     "invalid alias owner",
        "invalid asset identity or owner", "unsupported asset type",          "unsupported asset type", "entry data outside pack", "entry data outside pack", "entry data outside pack",
        "manifest outside pack",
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
        case 11:
            entries[0].size = size + 1U;
            break;
        default:
            ((NtPackHeader *)blob)->asset_count = 9999;
            break;
        }
        nt_test_seal_pack(blob, size);
        open_url(write_blob("violation", blob, size));
        EXPECT_ASSERT_WITH(nt_resource_step(), expected[violation]);
        tearDown();
        setUp();
    }
}

/* A stale payload asserts before the activator or a reader of raw bytes. Cases corrupt magic, version or length. */
static void expect_header_assert(uint32_t which) {
    const entry_t one[] = {{"stale", NT_ASSET_MESH, NULL, 0}};
    uint32_t size = 0;
    uint8_t *blob = build_pack(one, 1, &size);
    NtAssetEntry *entry = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    if (which < 2) {
        blob[entry->offset + (which * 4U)] ^= 1U;
    } else {
        entry->size = (uint32_t)sizeof(NtMeshAssetHeader) - 1U;
    }
    ((NtPackHeader *)blob)->checksum = nt_test_pack_checksum(blob, size);
    const nt_pack_t pack = open_blob("stale_pack", blob, size);
    const char *want = which == 2 ? "shorter than its header" : "magic or version mismatch";
    EXPECT_ASSERT_WITH(nt_resource_entry_bytes(pack, eid("stale"), NULL), want);
    nt_resource_assign_all(pack);
    EXPECT_ASSERT_WITH(nt_resource_step(), want);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, s_attempts, "the activator never sees a mismatched header");
}

static void test_asset_magic_mismatch_asserts(void) { expect_header_assert(0); }
static void test_asset_version_mismatch_asserts(void) { expect_header_assert(1); }
static void test_asset_shorter_than_header_asserts(void) { expect_header_assert(2); }

/* Only the owner index makes entries share an object, whatever their byte ranges. */
static void test_alias_ranges_share_by_owner_only(void) {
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
    nt_resource_assign_all(open_blob("alias_ranges", blob, size));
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
static void expect_progress(nt_pack_t pack, uint64_t bytes) {
    uint32_t received = 1;
    uint32_t total = 1;
    nt_resource_pack_progress(pack, &received, &total);
    TEST_ASSERT_EQUAL_UINT64(bytes, received);
    TEST_ASSERT_EQUAL_UINT64(bytes, total);
}

static void test_one_step_takes_every_pack_that_arrived(void) {
    uint8_t *garbage = (uint8_t *)calloc(1, 64);
    TEST_ASSERT_NOT_NULL(garbage);
    open_url(write_pack("first", s_one_tex, 1));
    open_url(write_blob("damaged", garbage, 64));
    open_url(write_pack("last", s_one_tex, 1));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("first")));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("damaged")));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("last")));
}

static void test_open_reads_the_file_in_the_next_step(void) {
    const char *path = write_pack("plain", s_one_mesh, 1);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(fid("plain")));
    open_url(path);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("plain")));
    TEST_ASSERT_EQUAL_UINT32(0, totals().entries);
    expect_progress(fid("plain"), 0);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("plain")));
    TEST_ASSERT_EQUAL_UINT32(1, totals().entries);
    steps(10);
    expect_progress(fid("plain"), totals().bytes); /* an open pack keeps its bytes */
    assert_counts(0, 0);                           /* nothing assigned, nothing created */
    set_file_hidden(path, true);                   /* another read would leave the pack LOADING */
    nt_resource_assign_all(fid("plain"));
    steps(2);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("plain")));
    assert_counts(1, 0);
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("plain")));
    assert_counts(2, 1); /* from the resident bytes */
    nt_resource_close(fid("plain"));
    nt_resource_step();
    expect_progress(fid("plain"), 0);
}

static void expect_load_fails(const char *path) {
    s_url_options.max_attempts = 3;
    const nt_pack_t pack = open_url(path);
    steps(4); /* three attempts, each a read and a poll; the last poll is still ahead */
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(pack));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pack));
}

static void test_broken_transfer_fails_after_the_attempt_limit(void) { expect_load_fails("build/test_resource_no_such_file"); }

/* The step took a failed attempt: the next request starts `seconds` later, not before. */
static void expect_retry_after(double seconds) {
    s_now += seconds - 0.125;
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
    s_now += 0.125;
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS - 1, free_io_slots());
}

static void test_retry_delay_grows_to_the_limit(void) {
    const char *path = write_pack("late", s_one_tex, 1);
    set_file_hidden(path, true);
    s_url_options.max_attempts = 7;
    s_url_options.max_retry_delay_ms = 5000;
    open_url(path);
    static const double delays[] = {0.5, 1.0, 2.0, 4.0, 5.0, 5.0};
    for (uint32_t i = 0; i < 6; i++) {
        nt_resource_step();
        if (i == 5) {
            set_file_hidden(path, false);
        }
        expect_retry_after(delays[i]);
    }
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("late")));
}

static void test_each_url_keeps_its_own_options(void) {
    const char *slow = write_pack("slow", s_one_tex, 1);
    set_file_hidden(slow, true);
    s_url_options = (nt_resource_url_options_t){.max_attempts = 2, .retry_delay_ms = 2000, .max_retry_delay_ms = 2000};
    open_url(slow);
    const char *fast = write_pack("fast", s_one_tex, 1);
    set_file_hidden(fast, true);
    s_url_options = (nt_resource_url_options_t){.retry_delay_ms = 250, .max_retry_delay_ms = 250};
    open_url(fast);
    nt_resource_step();
    set_file_hidden(fast, false);
    expect_retry_after(0.25);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("fast")));
    expect_retry_after(1.75);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("slow")));
}

static void test_url_options_need_delays(void) {
    EXPECT_ASSERT_WITH(nt_resource_open_url("a.ntpack", NULL), "retry delays");
    EXPECT_ASSERT_WITH(nt_resource_open_url("a.ntpack", &(nt_resource_url_options_t){.max_retry_delay_ms = 1}), "retry delays");
    EXPECT_ASSERT_WITH(nt_resource_open_url("a.ntpack", &(nt_resource_url_options_t){.retry_delay_ms = 2, .max_retry_delay_ms = 1}), "retry delays");
}

static void test_load_without_a_limit_never_gives_up(void) {
    const char *path = write_pack("late", s_one_tex, 1);
    set_file_hidden(path, true);
    open_url(path);
    steps(200);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("late")));
    set_file_hidden(path, false);
    steps(3); /* the request on its way fails, the next one brings the pack */
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("late")));
}

static void test_client_error_fails_the_pack_at_once(void) {
    static const struct {
        uint16_t status;
        nt_pack_state_t state;
    } cases[] = {
        {403, NT_PACK_STATE_FAILED},  {404, NT_PACK_STATE_FAILED},  {410, NT_PACK_STATE_FAILED},  {408, NT_PACK_STATE_LOADING},
        {429, NT_PACK_STATE_LOADING}, {500, NT_PACK_STATE_LOADING}, {503, NT_PACK_STATE_LOADING},
    };
    const char *path = write_pack("status", s_one_tex, 1);
    set_file_hidden(path, true);
    for (uint32_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        s_hidden_status = cases[i].status;
        open_url(path);
        nt_resource_step();
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].state, nt_resource_pack_state(fid("status")), "status");
        TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
        nt_resource_unload(fid("status"));
        nt_resource_step();
    }
}

static void test_stalled_request_is_a_failed_attempt(void) {
    const char *path = write_pack("stall", s_one_tex, 1);
    set_file_hidden(path, true);
    s_hidden_status = 0;
    s_url_options.idle_timeout_ms = 10000;
    open_url(path);
    nt_http_update(); /* starts the idle clock */
    s_now += 9.0;
    nt_http_update();
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS - 1, free_io_slots());
    s_now += 1.0;
    nt_http_update();
    nt_resource_step();
    set_file_hidden(path, false);
    expect_retry_after(0.5);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("stall")));
}

static void test_request_without_an_idle_timeout_waits_for_the_server(void) {
    const char *path = write_pack("stall", s_one_tex, 1);
    set_file_hidden(path, true);
    s_hidden_status = 0;
    s_url_options.idle_timeout_ms = 0;
    open_url(path);
    for (uint32_t i = 0; i < 3; i++) {
        nt_http_update();
        nt_resource_step();
        TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS - 1, free_io_slots());
        s_now += 1000.0;
    }
    expect_progress(fid("stall"), 7);
    nt_resource_shutdown();
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
}

static void test_pack_asks_for_a_busy_slot_after_its_own_delay(void) {
    nt_http_request_t busy[NT_HTTP_MAX_REQUESTS];
    for (uint32_t i = 0; i < NT_HTTP_MAX_REQUESTS; i++) {
        busy[i] = nt_http_request("other");
    }
    s_url_options.retry_delay_ms = 2000;
    open_url(write_pack("queued", s_one_tex, 1));
    for (uint32_t i = 0; i < NT_HTTP_MAX_REQUESTS; i++) {
        nt_http_free(busy[i]);
    }
    expect_retry_after(2.0);
}

/* Waiting for a slot is not an attempt: a pack that waited still has its only one. */
static void test_packs_beyond_the_http_slots_keep_their_attempts(void) {
    enum { PACKS = NT_HTTP_MAX_REQUESTS + 4 };
    nt_pack_t packs[PACKS];
    s_url_options.max_attempts = 1;
    for (uint32_t i = 0; i < PACKS; i++) {
        char name[16];
        (void)snprintf(name, sizeof name, "many%u", i);
        const char *path = write_pack(name, s_one_tex, 1);
        set_file_hidden(path, i == PACKS - 1);
        packs[i] = open_url(path);
    }
    steps(3);
    for (uint32_t i = 0; i < PACKS; i++) {
        TEST_ASSERT_EQUAL(i < PACKS - 1 ? NT_PACK_STATE_READY : NT_PACK_STATE_FAILED, nt_resource_pack_state(packs[i]));
    }
}

/* An answer without bytes is a failed attempt, not a request stuck in flight. */
static void test_empty_body_fails_after_the_attempt_limit(void) {
    const char *path = write_pack("zero", NULL, 0);
    write_bytes(path, (const uint8_t *)"", 0);
    expect_load_fails(path);
}
// #endregion

// #region files

static void write_disk(const entry_t *specs, uint32_t count) {
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, count, &size);
    FILE *file = fopen(DISK_FILE, "wb");
    TEST_ASSERT_NOT_NULL(file);
    const size_t written = fwrite(blob, 1, size, file);
    free(blob);
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    TEST_ASSERT_EQUAL_UINT32(size, (uint32_t)written);
}

/* No second read: the file that appears later is not noticed. */
static void test_missing_file_fails_at_once(void) {
    const nt_pack_t pack = nt_resource_open_file(DISK_FILE);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(pack));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pack));
    write_disk(s_one_tex, 1);
    steps(3);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pack));
    nt_resource_unload(pack);
    (void)nt_resource_open_file(DISK_FILE);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(pack));
}

/* A server that holds other bytes under the same path proves where the reread went. */
static void test_pack_is_reread_from_where_it_was_opened(void) {
    write_disk(s_one_tex, 1);
    write_bytes(DISK_FILE, (const uint8_t *)"not a pack at all", 17);
    const nt_pack_t pack = nt_resource_open_file(DISK_FILE);
    nt_resource_step();
    nt_resource_assign_all(pack);
    nt_resource_close(pack);
    steps(2);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, info_of(pack).state);
    nt_resource_restore_gpu();
    steps(3);
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("rock")));
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());

    TEST_ASSERT_EQUAL_INT(0, remove(DISK_FILE));
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, info_of(pack).state);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("rock")));
    write_disk(s_one_tex, 1);
    nt_resource_restore_gpu();
    steps(3);
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("rock")));

    TEST_ASSERT_EQUAL_UINT32(pack.id, open_url(DISK_FILE).id); /* the last open decides */
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pack));
}

static void test_changed_disk_file_is_taken_in_one_frame(void) {
    write_disk(s_one_tex, 1);
    const nt_pack_t pack = nt_resource_open_file(DISK_FILE);
    nt_resource_step();
    nt_resource_assign_all(pack);
    nt_resource_step();
    write_disk(s_one_mesh, 1);
    nt_resource_unload(pack);
    (void)nt_resource_open_file(DISK_FILE);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(pack));
    nt_resource_assign_all(pack);
    nt_resource_step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(mesh("hull")));
}
// #endregion

// #region type registration
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_register_type_misuse_asserts(void) {
    NT_TEST_EXPECT_ASSERT(nt_resource_register_type(NT_ASSET_LAST + 1, counting_activate, counting_deactivate));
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
    const nt_pack_t pack = open_pack("noact", one, 1); /* parsing asks for no activator */
    const nt_resource_t res = nt_resource_declare(eid("code"), NT_ASSET_SHADER_CODE);
    EXPECT_ASSERT_WITH(nt_resource_assign(res, pack, eid("code")), "no activator registered");
    EXPECT_ASSERT_WITH(nt_resource_assign_all(pack), "no activator registered");
}
// #endregion

// #region assign and pack misuse
static void test_assign_from_a_pack_that_is_not_ready_asserts(void) {
    const nt_resource_t res = tex("rock");
    NT_TEST_EXPECT_ASSERT(nt_resource_assign(res, fid("unknown"), eid("rock")));
    NT_TEST_EXPECT_ASSERT(nt_resource_assign_all(fid("unknown")));
    const char *path = write_pack("late", s_one_tex, 1);
    open_url(path);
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
    const nt_pack_t pack = open_pack("m", s_one_mesh, 1);
    NT_TEST_EXPECT_ASSERT(nt_resource_assign(mesh("other"), pack, eid("absent")));
    EXPECT_ASSERT_WITH(nt_resource_assign(tex("skin"), pack, eid("hull")), "different types");
    (void)tex("hull");
    NT_TEST_EXPECT_ASSERT(nt_resource_assign_all(pack));
}

static void test_opening_an_open_pack_asserts(void) {
    const char *path = write_pack("twice", s_one_tex, 1);
    open_url(path);
    EXPECT_ASSERT_WITH(open_url(path), "already open");
}

static void test_zero_id_is_a_pack_never_opened(void) {
    const nt_pack_t zero = {0};
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(zero));
    TEST_ASSERT_NULL(nt_resource_entry_bytes(zero, eid("rock"), NULL));
    EXPECT_ASSERT_WITH(nt_resource_close(zero), "not open");
}

/* A pack closed in this frame holds its record until the step. */
static void test_pack_records_run_out(void) {
    char name[16];
    for (uint32_t i = 0; i < NT_RESOURCE_MAX_PACKS; i++) {
        (void)snprintf(name, sizeof name, "full%u", i);
        (void)open_pack(name, s_one_tex, 1);
    }
    TEST_ASSERT_EQUAL_UINT32(NT_RESOURCE_MAX_PACKS, totals().packs);
    nt_resource_close(fid("full0"));
    const char *extra = write_pack("extra", s_one_tex, 1);
    EXPECT_ASSERT_WITH(open_url(extra), "NT_RESOURCE_MAX_PACKS");
    nt_resource_step();
    open_url(extra);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("extra")));
}

static void test_closing_a_pack_that_is_not_open_asserts(void) {
    EXPECT_ASSERT_WITH(nt_resource_close(fid("unknown")), "not open");
    nt_resource_assign_all(open_pack("m", s_one_tex, 1));
    nt_resource_step();
    nt_resource_close(fid("m"));
    EXPECT_ASSERT_WITH(nt_resource_close(fid("m")), "not open");
}

static void test_assign_all_twice_changes_nothing(void) {
    const nt_pack_t pack = open_pack("m", s_three_tex, 3);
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
    const nt_pack_t pack = open_pack("big", big, 5);
    nt_resource_assign(tex("a"), pack, eid("a_sd"));
    nt_resource_assign(tex("b"), pack, eid("b_sd"));
    steps(3);
    assert_counts(2, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(tex("b")));
    const nt_resource_t late = tex("late");
    nt_resource_assign(late, pack, eid("a_sd"));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(late)); /* the object exists, the name is still empty */
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(late));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(late));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(late));
    assert_counts(2, 0);
}

static void test_reassigning_before_the_step_leaves_one_pending(void) {
    const nt_pack_t pack = open_pack("v", s_sd_hd, 3);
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
    const nt_pack_t pack = open_pack("v", s_sd_hd, 3);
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
    assert_counts(1, 0);
    nt_resource_assign(env, pack, eid("hd"));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(env));
    steps(3);
    assert_counts(2, 1);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(env));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(env));
}

static void test_budget_creates_in_the_order_names_were_declared(void) {
    const nt_pack_t a = open_pack("a", s_three_tex, 3);
    const nt_pack_t b = open_pack("b", s_sd_hd, 3);
    const nt_resource_t names[] = {tex("n0"), tex("n1"), tex("n2"), tex("n3")};
    nt_resource_assign(names[3], a, eid("a"));
    nt_resource_assign(names[2], b, eid("sd"));
    nt_resource_assign(names[1], a, eid("c"));
    nt_resource_assign(names[0], b, eid("face"));
    nt_resource_set_activate_time_budget(1.0F);
    s_activate_seconds = 0.002;
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_FALSE(nt_resource_is_ready(names[i]));
        nt_resource_step();
        assert_counts(i + 1U, 0);
        TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + i, nt_resource_get(names[i]));
    }
}

static void test_replacing_a_level_is_over_when_its_names_report_ready(void) {
    const nt_pack_t a = open_pack("level_a", s_three_tex, 3);
    const nt_pack_t b = open_pack("level_b", s_three_tex, 3);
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
    nt_resource_unload(a);
    TEST_ASSERT_EQUAL_UINT32(6, s_created);
    TEST_ASSERT_TRUE(nt_resource_is_ready(last));
}

static void test_level_change_in_one_frame_fits_one_level_of_objects(void) {
    s_alive_limit = 3;
    const nt_pack_t a = open_pack("level_a", s_three_tex, 3);
    const nt_pack_t b = open_pack("level_b", s_three_tex, 3);
    nt_resource_assign_all(a);
    nt_resource_step();
    assert_counts(3, 0);
    nt_resource_unload(a);
    nt_resource_assign_all(b);
    nt_resource_step();
    assert_counts(6, 3);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 3U, nt_resource_get(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(1, totals().packs);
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
    TEST_ASSERT_EQUAL_UINT32(1, totals().packs);
    TEST_ASSERT_EQUAL_UINT32(2, totals().entries);
}

/* One record under two names and under two aliases is one object, which leaves with its last name. */
static void test_one_record_under_many_names_is_one_object(void) {
    const entry_t aliases[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}, {"stone", NT_ASSET_TEXTURE, "rock", 0}, {"pebble", NT_ASSET_TEXTURE, "rock", 0}};
    const nt_pack_t pack = open_pack("al", aliases, 3);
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
    nt_resource_assign(names[0], open_pack("m", s_one_tex, 1), eid("rock"));
    nt_resource_step();
    nt_resource_assign(names[3], fid("m"), eid("rock")); /* created already: the step only switches */
    steps(2);
    assert_counts(2, 1);
}

static void test_unload_drops_only_the_references_into_that_pack(void) {
    const nt_pack_t a = open_pack("a", s_sd_hd, 3);
    const nt_pack_t b = open_pack("b", s_sd_hd, 3);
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

    nt_resource_unload(a);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(a));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(b));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(current_a));
    TEST_ASSERT_EQUAL_UINT32(b_handle, nt_resource_get(pending_a));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(bound));
    steps(3);
    assert_counts(3, 1); /* A's HD is never created */
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 2U, nt_resource_get(current_a));
    TEST_ASSERT_EQUAL_UINT32(b_handle, nt_resource_get(pending_a));
    nt_resource_unload(fid("unknown"));
    nt_resource_unload((nt_pack_t){0});
}

static void test_leaving_a_level_empties_names_at_once(void) {
    (void)load_file("level", s_three_tex, 3);
    nt_resource_assign_all(fid("level"));
    nt_resource_step();
    nt_resource_unload(fid("level"));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(tex("c")));
    assert_counts(3, 0);
    nt_resource_step();
    assert_counts(3, 3);
    TEST_ASSERT_EQUAL_UINT32(0, totals().packs);
    TEST_ASSERT_EQUAL_UINT32(0, totals().entries);
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
    nt_resource_unload(fid("level")); /* forgotten: no-op */
}

/* The old object lives until the next step, so what was synced this frame still draws. */
static void test_clear_and_bind_defer_destruction_and_epoch_to_the_step(void) {
    nt_resource_assign_all(open_pack("m", s_three_tex, 3));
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
    nt_resource_assign(tex("a"), fid("m"), eid("a"));
    nt_resource_clear(tex("a"));
    nt_resource_assign(tex("b"), fid("m"), eid("b"));
    nt_resource_bind(tex("b"), 8);
    steps(2);
    assert_counts(3, 2);
    TEST_ASSERT_EQUAL_UINT32(8, nt_resource_get(tex("b")));
}

// #endregion

// #region failures
static void test_failed_owner_is_attempted_once_for_all_its_aliases(void) {
    const entry_t aliases[] = {{"owner", NT_ASSET_MESH, NULL, 0}, {"alias", NT_ASSET_MESH, "owner", 0}};
    const nt_pack_t pack = open_pack("al", aliases, 2);
    s_fail_next = 1;
    nt_resource_assign_all(pack);
    steps(5);
    TEST_ASSERT_EQUAL_UINT32(1, s_attempts);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(mesh("owner")));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(mesh("alias")));
    nt_resource_close(pack);
    (void)open_pack("al", aliases, 2);
    steps(2);
    TEST_ASSERT_EQUAL_UINT32(1, s_attempts); /* new bytes are no reason to try again */

    nt_resource_restore_gpu(); /* the loss may be why it failed */
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(2, s_attempts);
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(mesh("owner")));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(mesh("alias")));
}
// #endregion

// #region scenarios: close and reopen
static void test_close_before_creation_keeps_bytes_until_the_budget_is_done(void) {
    (void)load_file("slow", s_three_tex, 3);
    const nt_pack_t pack = fid("slow");
    nt_resource_assign_all(pack);
    nt_resource_close(pack);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(pack));
    s_activate_seconds = 0.003;
    nt_resource_set_activate_time_budget(1.0F);
    for (uint32_t i = 1; i <= 3; i++) {
        nt_resource_step();
        assert_counts(i, 0);
        TEST_ASSERT_TRUE(totals().bytes > 0);
    }
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, info_of(pack).state);
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("c")));
    TEST_ASSERT_TRUE(info_of(pack).closed);
    assert_counts(3, 0);
}

static void test_close_before_the_list_is_read_forgets_the_pack(void) {
    const char *path = write_pack("early", s_one_tex, 1);
    open_url(path);
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS - 1, free_io_slots());
    nt_resource_close(fid("early"));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(fid("early")));
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
    TEST_ASSERT_EQUAL_UINT32(0, totals().packs);
    open_url(path);
    nt_resource_unload(fid("early")); /* the same without a close */
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
    TEST_ASSERT_EQUAL_UINT32(0, totals().packs);
}

static void test_close_and_open_in_one_frame_reads_again_and_keeps_the_objects(void) {
    const char *path = load_file("same", s_one_tex, 1);
    nt_resource_assign_all(fid("same"));
    nt_resource_step();
    nt_resource_close(fid("same"));
    open_url(path);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("same")));
    TEST_ASSERT_NULL(nt_resource_entry_bytes(fid("same"), eid("rock"), NULL)); /* the old bytes go before the read ends */
    expect_progress(fid("same"), 0);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("same")));
    nt_resource_assign_all(fid("same"));
    steps(3);
    assert_counts(1, 0);
}

static void test_open_during_a_read_reads_the_file_again(void) {
    const char *path = write_pack("again", s_one_tex, 1);
    open_url(path);
    nt_resource_close(fid("again"));
    (void)write_pack("again", s_three_tex, 3); /* the first read has the old bytes */
    open_url(path);
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS - 1, free_io_slots());
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("again")));
    TEST_ASSERT_EQUAL_UINT16(3, info_of(fid("again")).entry_count);
}

static void test_reopened_pack_no_name_uses_drops_its_old_list_before_the_read_ends(void) {
    const char *path = load_file("gone", s_one_tex, 1);
    set_file_hidden(path, true);
    nt_resource_close(fid("gone"));
    open_url(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("gone")));
    TEST_ASSERT_EQUAL_UINT32(0, totals().entries);
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
}

static void test_open_and_losses_before_the_step_start_one_read(void) {
    const char *path = load_file("re", s_one_tex, 1);
    nt_resource_assign_all(fid("re"));
    nt_resource_step();
    nt_resource_close(fid("re"));
    nt_resource_step();
    nt_resource_restore_gpu();
    open_url(path); /* starts the only read: a loss alone waits for the step */
    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS - 1, free_io_slots());
    steps(3); /* a second request would keep a slot */
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
    assert_counts(2, 1);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 1U, nt_resource_get(tex("rock")));
}

static void test_open_during_a_retry_wait_reads_at_once(void) {
    const char *path = load_file("wait", s_one_tex, 1);
    nt_resource_assign_all(fid("wait"));
    nt_resource_step();
    nt_resource_close(fid("wait"));
    nt_resource_step();
    set_file_hidden(path, true);
    nt_resource_restore_gpu();
    nt_resource_step(); /* asks, fails, waits */
    set_file_hidden(path, false);
    nt_resource_restore_gpu(); /* a second loss does not cut the wait short */
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, info_of(fid("wait")).state);
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
    open_url(path);
    steps(2);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("wait")));
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("rock")));
    assert_counts(2, 1);
}
// #endregion

// #region scenarios: context loss
static void test_loss_rereads_a_closed_pack_and_keeps_handles(void) {
    (void)load_file("lost", s_three_tex, 3);
    nt_resource_assign_all(fid("lost"));
    nt_resource_step();
    nt_resource_close(fid("lost"));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
    const nt_resource_t a = tex("a");
    const uint32_t epoch = nt_resource_publication_epoch();

    nt_resource_restore_gpu();
    assert_counts(3, 0); /* the step destroys them and moves the epoch, as after clear */
    TEST_ASSERT_FALSE(nt_resource_is_ready(a));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(a));
    TEST_ASSERT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    nt_resource_step();
    assert_counts(3, 3);
    TEST_ASSERT_NOT_EQUAL_UINT32(epoch, nt_resource_publication_epoch());
    steps(2);
    assert_counts(6, 3);
    TEST_ASSERT_EQUAL_UINT32(a.id, tex("a").id);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 3U, nt_resource_get(a));
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
    TEST_ASSERT_TRUE(info_of(fid("lost")).closed);
}

static void test_loss_keeps_cpu_objects_and_bound_objects(void) {
    register_counting(NT_ASSET_SHADER_CODE);
    register_counting(NT_ASSET_ATLAS);
    const nt_resource_t code = nt_resource_declare(eid("code"), NT_ASSET_SHADER_CODE);
    const nt_resource_t sheet = nt_resource_declare(eid("sheet"), NT_ASSET_ATLAS);
    const entry_t mixed[] = {
        {"code", NT_ASSET_SHADER_CODE, NULL, 0}, {"sheet", NT_ASSET_ATLAS, NULL, 0}, {"hull", NT_ASSET_MESH, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 5}, {"data2", NT_ASSET_BLOB, "data", 0}};
    (void)load_file("mixed", mixed, 5);
    nt_resource_assign_all(fid("mixed"));
    nt_resource_bind(tex("own"), 7);
    nt_resource_step();
    nt_resource_close(fid("mixed"));
    nt_resource_step();
    const uint32_t cpu = nt_resource_get(blob_name("data"));
    const uint8_t *payload = read_blob(blob_name("data"), NULL);

    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL_UINT32(cpu, nt_resource_get(blob_name("data")));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(tex("own")));
    steps(3);
    assert_counts(6, 3);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 3U, nt_resource_get(code));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 4U, nt_resource_get(sheet));
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE + 5U, nt_resource_get(mesh("hull")));
    TEST_ASSERT_EQUAL_UINT32(cpu, nt_resource_get(blob_name("data2")));
    TEST_ASSERT_EQUAL_PTR(payload, read_blob(blob_name("data2"), NULL));
}

/* A closed pack whose names hold CPU objects only has nothing to create again. */
static void test_loss_rereads_no_cpu_only_pack(void) {
    register_counting(NT_ASSET_SKELETON);
    register_counting(NT_ASSET_SKIN_BINDING);
    register_counting(NT_ASSET_CLIP);
    const entry_t cpu[] = {{"rig", NT_ASSET_SKELETON, NULL, 0}, {"skin", NT_ASSET_SKIN_BINDING, NULL, 0}, {"clip", NT_ASSET_CLIP, NULL, 0}};
    const nt_resource_t rig = nt_resource_declare(eid("rig"), NT_ASSET_SKELETON);
    const char *path = load_file("cpu", cpu, 3);
    nt_resource_assign_all(fid("cpu"));
    nt_resource_step();
    nt_resource_close(fid("cpu"));
    nt_resource_step();
    set_file_hidden(path, true); /* a reread would leave the pack LOADING */
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, info_of(fid("cpu")).state);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(rig));
    assert_counts(3, 0);
    nt_resource_clear(rig);
    nt_resource_restore_gpu(); /* a loss in the same frame does not keep it */
    nt_resource_step();
    assert_counts(3, 1);
}

/* The loss comes while a replaced and a cleared object still wait for the step that destroys them. */
static void test_loss_retires_objects_that_names_take_back(void) {
    const nt_pack_t pack = open_pack("v", s_sd_hd, 3);
    const nt_resource_t env = tex("env");
    const nt_resource_t face = tex("face");
    nt_resource_assign(env, pack, eid("sd"));
    nt_resource_assign(face, pack, eid("face"));
    nt_resource_step();
    nt_resource_assign(env, pack, eid("hd"));
    nt_resource_step();
    nt_resource_clear(face);
    nt_resource_restore_gpu();
    nt_resource_assign(env, pack, eid("sd"));
    nt_resource_assign(face, pack, eid("face"));
    nt_resource_step();
    assert_counts(6, 3); /* HD, still shown when SD was assigned, comes back too */
    TEST_ASSERT_FALSE(s_dead[nt_resource_get(env) - FIRST_HANDLE]);
    TEST_ASSERT_FALSE(s_dead[nt_resource_get(face) - FIRST_HANDLE]);
    nt_resource_step();
    assert_counts(6, 4);
}

/* The blob keeps the pack remembered, but only the texture waits for its bytes. */
static void test_reread_stops_once_no_name_waits_for_it(void) {
    const entry_t mixed[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 5}};
    const char *path = load_file("off", mixed, 2);
    nt_resource_assign_all(fid("off"));
    nt_resource_step();
    nt_resource_close(fid("off"));
    nt_resource_step();
    set_file_hidden(path, true);
    nt_resource_restore_gpu();
    steps(2); /* the first attempt failed, the second is out */
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, info_of(fid("off")).state);
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS - 1, free_io_slots());
    nt_resource_clear(tex("rock"));
    for (uint32_t i = 0; i < 3; i++) {
        nt_resource_step();
        TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, info_of(fid("off")).state);
        TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
    }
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
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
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
    TEST_ASSERT_EQUAL_UINT32(1, totals().packs);
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
}

static void test_loss_with_pending_hd_arriving_first(void) { check_loss_with_pending_hd(true); }
static void test_loss_with_pending_hd_arriving_second(void) { check_loss_with_pending_hd(false); }

static void test_loss_with_a_visible_stub_while_the_pack_loads(void) {
    open_url(write_pack("ground_pack", s_one_tex, 1));
    const nt_resource_t ground = tex("rock");
    nt_resource_bind(ground, 7);
    nt_resource_restore_gpu();
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(ground));
    nt_resource_bind(ground, 8);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("ground_pack")));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(8, nt_resource_get(ground));
    s_fail_next = 1;
    nt_resource_assign(ground, fid("ground_pack"), eid("rock"));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(ground));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(8, nt_resource_get(ground)); /* the stub stays when the asset is refused */
    nt_resource_assign(ground, fid("ground_pack"), eid("rock"));
    steps(2);
    assert_counts(1, 0);
    TEST_ASSERT_EQUAL_UINT32(FIRST_HANDLE, nt_resource_get(ground));
}

static void test_waits_start_again_for_each_reread(void) {
    const char *path = load_file("series", s_one_tex, 1);
    nt_resource_assign_all(fid("series"));
    nt_resource_step();
    nt_resource_close(fid("series"));
    nt_resource_step();
    for (uint32_t i = 0; i < 2; i++) {
        set_file_hidden(path, true);
        nt_resource_restore_gpu();
        nt_resource_step();
        expect_retry_after(0.5);
        nt_resource_step();
        set_file_hidden(path, false);
        expect_retry_after(1.0);
        steps(3); /* the bytes arrive, the texture is created, the bytes go */
        TEST_ASSERT_TRUE(nt_resource_is_ready(tex("rock")));
        TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
    }
}

/* The numbers of the URL hold for a reread and for a load under way at the loss. */
static void check_attempts_after_a_loss(uint32_t max_attempts, bool under_way) {
    s_url_options.max_attempts = max_attempts;
    const char *path = load_file("limit", s_one_tex, 1);
    nt_resource_assign_all(fid("limit"));
    nt_resource_close(fid("limit"));
    steps(2);
    set_file_hidden(path, true);
    if (under_way) {
        open_url(path);
    }
    nt_resource_restore_gpu();
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("limit")));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(tex("rock")));
    steps(20);
    TEST_ASSERT_EQUAL(max_attempts == 0 ? NT_PACK_STATE_LOADING : NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("limit")));
    TEST_ASSERT_EQUAL(max_attempts == 0 ? NT_ASSET_STATE_REGISTERED : NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("rock")));
    set_file_hidden(path, false);
    steps(4);
    TEST_ASSERT_EQUAL(max_attempts == 0, nt_resource_is_ready(tex("rock")));
}

static void test_reread_stops_at_the_attempt_limit(void) { check_attempts_after_a_loss(3, false); }
static void test_reread_without_a_limit_never_gives_up(void) { check_attempts_after_a_loss(0, false); }
static void test_loss_keeps_the_limit_of_a_load_under_way(void) { check_attempts_after_a_loss(3, true); }

static void test_retry_serves_the_first_load_and_the_reread(void) {
    const char *path = write_pack("retry", s_one_tex, 1);
    s_url_options.max_attempts = 1;
    set_file_hidden(path, true);
    const nt_pack_t pack = open_url(path);
    for (uint32_t round = 0; round < 2; round++) {
        nt_resource_step();
        TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pack));
        set_file_hidden(path, false);
        nt_resource_retry(pack);
        nt_resource_step();
        if (round == 0) {
            nt_resource_assign_all(pack);
            nt_resource_close(pack);
        }
        steps(2);
        TEST_ASSERT_TRUE(nt_resource_is_ready(tex("rock")));
        TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, nt_resource_pack_state(pack)); /* still closed */
        EXPECT_ASSERT_WITH(nt_resource_retry(pack), "not FAILED");
        set_file_hidden(path, true);
        nt_resource_restore_gpu();
    }
}

static void test_retry_takes_a_changed_file_no_name_uses(void) {
    const char *path = load_file("retry", s_one_tex, 1);
    const nt_pack_t pack = fid("retry");
    nt_resource_assign_all(pack);
    nt_resource_close(pack);
    steps(2);
    s_url_options.max_attempts = 1;
    set_file_hidden(path, true);
    open_url(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(pack));
    nt_resource_clear(tex("rock"));
    nt_resource_step();
    (void)write_pack("retry", s_three_tex, 3);
    set_file_hidden(path, false);
    nt_resource_retry(pack);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(pack));
}

static void test_reopened_url_takes_its_new_options_and_counts_again(void) {
    const char *path = load_file("again", s_one_tex, 1); /* one attempt, no limit */
    nt_resource_assign_all(fid("again"));
    nt_resource_close(fid("again"));
    steps(2);
    set_file_hidden(path, true);
    s_url_options.max_attempts = 2;
    open_url(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_LOADING, nt_resource_pack_state(fid("again")));
    steps(2);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("again")));
}

static void test_reopening_after_a_failed_reread_fills_the_names(void) {
    const char *path = load_file("back", s_three_tex, 3);
    nt_resource_assign_all(fid("back"));
    nt_resource_step();
    nt_resource_close(fid("back"));
    nt_resource_bind(tex("b"), 7); /* a later choice stays */
    nt_resource_step();
    set_file_hidden(path, true);
    s_hidden_status = 404;
    nt_resource_restore_gpu();
    steps(2);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("a")));
    set_file_hidden(path, false);

    (void)open_url(path);
    nt_resource_close(fid("back"));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_REGISTERED, nt_resource_get_state(tex("a"))); /* waiting again */
    steps(3);
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("a")));
    TEST_ASSERT_EQUAL_UINT32(7, nt_resource_get(tex("b")));
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("c")));
    TEST_ASSERT_EQUAL_UINT32(0, totals().bytes);
    assert_counts(5, 3);
}

static void check_next_loss_rereads_a_failed_pack(const char *pack, bool open) {
    const char *path = load_file(pack, s_one_tex, 1);
    nt_resource_assign_all(fid(pack));
    nt_resource_step();
    nt_resource_close(fid(pack));
    nt_resource_step();
    set_file_hidden(path, true);
    s_hidden_status = 404;
    nt_resource_restore_gpu();
    steps(2);
    if (open) {
        open_url(path);
        nt_resource_step();
    }
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, info_of(fid(pack)).state);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("rock")));
    set_file_hidden(path, false);
    nt_resource_bind(tex("other"), 7);
    nt_resource_step(); /* unrelated work starts no new load */
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, info_of(fid(pack)).state);
    nt_resource_restore_gpu();
    steps(2);
    TEST_ASSERT_TRUE(nt_resource_is_ready(tex("rock")));
}

/* The blob keeps the FAILED pack remembered; the texture that needed its file has left. */
static void test_next_loss_leaves_a_failed_pack_no_name_waits_for(void) {
    const entry_t mixed[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 5}};
    const char *path = load_file("idle", mixed, 2);
    nt_resource_assign_all(fid("idle"));
    nt_resource_close(fid("idle"));
    steps(2);
    set_file_hidden(path, true);
    s_hidden_status = 404;
    nt_resource_restore_gpu();
    steps(2);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, info_of(fid("idle")).state);
    nt_resource_clear(tex("rock"));
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_NONE, info_of(fid("idle")).state);
    open_url(path);
    nt_resource_step();
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("idle")));
    set_file_hidden(path, false); /* a reread would succeed */
    nt_resource_restore_gpu();
    steps(3);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("idle")));
}

static void test_next_loss_rereads_a_failed_closed_pack(void) { check_next_loss_rereads_a_failed_pack("again", false); }
static void test_next_loss_rereads_a_failed_open_pack(void) { check_next_loss_rereads_a_failed_pack("again", true); }

static void check_changed_file_fails_the_reread(bool damaged) {
    const entry_t first[] = {{"hull", NT_ASSET_MESH, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 5}};
    const entry_t other[] = {{"hull", NT_ASSET_MESH, NULL, 0}, {"data", NT_ASSET_BLOB, NULL, 6}};
    const char *path = load_file("changed", first, 2);
    nt_resource_assign_all(fid("changed"));
    nt_resource_step();
    nt_resource_close(fid("changed"));
    nt_resource_step();
    const uint32_t cpu = nt_resource_get(blob_name("data"));
    uint32_t size = 0;
    uint8_t *blob = build_pack(damaged ? first : other, 2, &size);
    if (damaged) {
        blob[size - 1U] ^= 1U; /* the stored checksum still matches the first read */
    }
    write_bytes(path, blob, size);
    free(blob);
    (void)open_pack("bystander", s_one_tex, 1);

    nt_resource_restore_gpu();
    steps(4);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, info_of(fid("changed")).state);
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(mesh("hull")));
    TEST_ASSERT_TRUE(nt_resource_is_ready(blob_name("data")));
    TEST_ASSERT_EQUAL_UINT32(cpu, nt_resource_get(blob_name("data")));
    TEST_ASSERT_EQUAL(NT_PACK_STATE_READY, nt_resource_pack_state(fid("bystander")));
    TEST_ASSERT_EQUAL_UINT32(NT_HTTP_MAX_REQUESTS, free_io_slots());
    assert_counts(1, 1);
}

static void test_damaged_file_fails_the_reread(void) { check_changed_file_fails_the_reread(true); }
static void test_other_file_fails_the_reread_while_names_use_the_old(void) {
    check_changed_file_fails_the_reread(false);
    nt_resource_unload(fid("changed")); /* closed already */
    open_url("build/test_resource_changed.ntpack");
    nt_resource_step();
    nt_resource_assign_all(fid("changed"));
    nt_resource_step();
    assert_counts(2, 1);
    TEST_ASSERT_TRUE(nt_resource_is_ready(mesh("hull")));
}

static void test_opening_a_changed_file_fails_while_names_use_the_old(void) {
    const char *path = load_file("swap", s_one_mesh, 1);
    nt_resource_assign_all(fid("swap"));
    nt_resource_step();
    (void)write_pack("swap", s_one_tex, 1);
    nt_resource_close(fid("swap"));
    open_url(path);
    steps(2);
    TEST_ASSERT_EQUAL(NT_PACK_STATE_FAILED, nt_resource_pack_state(fid("swap")));
    TEST_ASSERT_NULL(nt_resource_entry_bytes(fid("swap"), eid("hull"), NULL));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_READY, nt_resource_get_state(mesh("hull")));
}

static void test_changed_file_is_taken_in_one_frame(void) {
    const char *path = load_file("live", s_one_tex, 1);
    nt_resource_assign_all(fid("live"));
    nt_resource_step();
    (void)write_pack("live", s_one_mesh, 1);
    nt_resource_unload(fid("live"));
    open_url(path);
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
    nt_resource_assign(tex("rock"), open_pack("m", s_one_tex, 1), eid("rock"));
    nt_resource_step();
    TEST_ASSERT_EQUAL_UINT32(999, nt_resource_get(empty));
    TEST_ASSERT_EQUAL_UINT32(999, nt_resource_get(tex("rock"))); /* failed */
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_FAILED, nt_resource_get_state(tex("rock")));
    TEST_ASSERT_FALSE(nt_resource_is_ready(empty));
    TEST_ASSERT_EQUAL(NT_ASSET_STATE_NONE, nt_resource_get_state(empty));
    TEST_ASSERT_EQUAL_UINT32(42, nt_resource_get(shown));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(no_mesh));
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(NT_RESOURCE_INVALID));
    nt_resource_set_placeholder_texture(NT_RESOURCE_INVALID);
    TEST_ASSERT_EQUAL_UINT32(0, nt_resource_get(empty));
    NT_TEST_EXPECT_ASSERT(nt_resource_set_placeholder_texture(no_mesh));
}

static void test_placeholder_follows_its_name(void) {
    nt_resource_assign_all(open_pack("m", s_one_tex, 1));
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
    const nt_pack_t pack = open_pack("m", s_sd_hd, 3);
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
    open_url(path);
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
    open_url(path);
    nt_resource_step();
    TEST_ASSERT_NOT_NULL(nt_resource_entry_bytes(fid("font"), eid("font"), &size));
}

static void test_input_entries_are_never_created_or_named(void) {
    const entry_t pages[] = {{"data", NT_ASSET_BLOB, NULL, 0}, {"page", NT_ASSET_ATLAS_PAGE, NULL, 0}, {"font", NT_ASSET_FONT, NULL, 0}};
    const nt_pack_t pack = open_pack("p", pages, 3);
    nt_resource_assign_all(pack);
    steps(2);
    TEST_ASSERT_TRUE(nt_resource_is_ready(blob_name("data")));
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

static void probe_sibling(nt_pack_t pack, const char *entry, nt_hash64_t sibling) {
    s_sibling_id = sibling;
    nt_resource_assign(nt_resource_declare(eid("probe"), NT_ASSET_SHADER_CODE), pack, eid(entry));
    nt_resource_step();
}

static void test_sibling_bytes_reads_an_input_entry_of_the_activating_pack(void) {
    nt_resource_register_type(NT_ASSET_SHADER_CODE, sibling_probe_activate, sibling_probe_deactivate);
    const entry_t specs[] = {{"first", NT_ASSET_SHADER_CODE, NULL, 0}, {"page", NT_ASSET_ATLAS_PAGE, NULL, 0}, {"second", NT_ASSET_SHADER_CODE, NULL, 0}, {"third", NT_ASSET_SHADER_CODE, NULL, 0}};
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, 4, &size);
    const nt_pack_t pack = open_blob("s", blob, size);

    probe_sibling(pack, "first", eid("page"));
    uint32_t page_size = 0;
    TEST_ASSERT_EQUAL_PTR(nt_resource_entry_bytes(pack, eid("page"), &page_size), s_sibling_bytes);
    TEST_ASSERT_EQUAL_UINT32(page_size, s_sibling_size);
    EXPECT_ASSERT_WITH((void)nt_resource_sibling_bytes(eid("page"), &page_size), "only inside an activator");
    EXPECT_ASSERT_WITH(probe_sibling(pack, "second", eid("first")), "not an input type");
    EXPECT_ASSERT_WITH(probe_sibling(pack, "third", eid("not_in_pack")), "missing from the pack");
}

static void test_sibling_bytes_of_a_stale_page_assert(void) {
    nt_resource_register_type(NT_ASSET_SHADER_CODE, sibling_probe_activate, sibling_probe_deactivate);
    const entry_t specs[] = {{"first", NT_ASSET_SHADER_CODE, NULL, 0}, {"page", NT_ASSET_ATLAS_PAGE, NULL, 0}};
    uint32_t size = 0;
    uint8_t *blob = build_pack(specs, 2, &size);
    const NtAssetEntry *entries = (const NtAssetEntry *)(blob + sizeof(NtPackHeader));
    blob[entries[1].offset] ^= 1U;
    ((NtPackHeader *)blob)->checksum = nt_test_pack_checksum(blob, size);
    const nt_pack_t pack = open_blob("s", blob, size);
    EXPECT_ASSERT_WITH(probe_sibling(pack, "first", eid("page")), "magic or version mismatch");
}
// #endregion

// #region walks
static void check_pack_info(nt_pack_t pack, const char *path, nt_pack_state_t state, bool closed, uint16_t entries) {
    const nt_resource_pack_info_t info = info_of(pack);
    TEST_ASSERT_EQUAL_STRING(path, info.path);
    TEST_ASSERT_EQUAL(state, info.state);
    TEST_ASSERT_EQUAL(closed, info.closed);
    TEST_ASSERT_EQUAL_UINT16(entries, info.entry_count);
    TEST_ASSERT_EQUAL(state == NT_PACK_STATE_READY, info.resident_bytes > 0);
}

static void test_next_pack_lists_open_packs_and_closed_ones_in_use(void) {
    const char *gone = load_file("gone", s_one_mesh, 1);
    const char *used = load_file("used", s_three_tex, 3);
    const char *open = load_file("open", s_one_tex, 1);
    const char *missing = "build/test_resource_no_such_file";
    const nt_pack_t loading = open_url(missing);
    nt_resource_assign(tex("a"), fid("used"), eid("a"));
    nt_resource_close(fid("used"));
    nt_resource_close(fid("gone"));
    TEST_ASSERT_EQUAL_UINT32(4, totals().packs);
    check_pack_info(fid("gone"), gone, NT_PACK_STATE_READY, true, 1);
    steps(2);
    TEST_ASSERT_EQUAL_UINT32(3, totals().packs);
    check_pack_info(fid("used"), used, NT_PACK_STATE_NONE, true, 3);
    check_pack_info(fid("open"), open, NT_PACK_STATE_READY, false, 1);
    check_pack_info(loading, missing, NT_PACK_STATE_LOADING, false, 0);
}

static void check_name_info(nt_resource_t res, nt_resource_source_t current, nt_resource_source_t pending, uint32_t handle, nt_asset_state_t state) {
    const nt_resource_name_info_t info = nt_resource_name_info(res);
    TEST_ASSERT_EQUAL_UINT32(current.pack.id, info.current.pack.id);
    TEST_ASSERT_EQUAL_UINT64(current.entry.value, info.current.entry.value);
    TEST_ASSERT_EQUAL_UINT32(pending.pack.id, info.pending.pack.id);
    TEST_ASSERT_EQUAL_UINT64(pending.entry.value, info.pending.entry.value);
    TEST_ASSERT_EQUAL_UINT32(handle, info.runtime_handle);
    TEST_ASSERT_EQUAL(state, nt_resource_get_state(res));
}

static void test_name_info_tells_what_a_name_shows_from_what_it_waits_for(void) {
    const nt_resource_source_t none = {0};
    const nt_resource_source_t sd = {open_pack("sd_pack", s_sd_hd, 3), eid("sd")};
    const nt_resource_source_t hd = {open_pack("hd_pack", s_sd_hd, 3), eid("hd")};
    nt_resource_bind(tex("stand_in"), 9);
    nt_resource_set_placeholder_texture(tex("stand_in")); /* never reported as the handle of an empty name */
    const nt_resource_t env = tex("env");
    check_name_info(env, none, none, 0, NT_ASSET_STATE_NONE);
    nt_resource_bind(env, 7);
    check_name_info(env, none, none, 7, NT_ASSET_STATE_READY);
    nt_resource_assign(env, sd.pack, sd.entry);
    check_name_info(env, none, sd, 7, NT_ASSET_STATE_REGISTERED);
    nt_resource_step();
    check_name_info(env, sd, none, FIRST_HANDLE, NT_ASSET_STATE_READY);
    nt_resource_assign(env, hd.pack, hd.entry);
    nt_resource_close(sd.pack);
    nt_resource_close(hd.pack);
    check_name_info(env, sd, hd, FIRST_HANDLE, NT_ASSET_STATE_REGISTERED);
    steps(2);
    check_name_info(env, hd, none, FIRST_HANDLE + 1U, NT_ASSET_STATE_READY);
    nt_resource_restore_gpu();
    check_name_info(env, hd, none, 0, NT_ASSET_STATE_REGISTERED);
    nt_resource_step(); /* rereads the pack */
    check_name_info(env, hd, none, 0, NT_ASSET_STATE_REGISTERED);
}

static void test_names_are_counted_in_declaration_order(void) {
    const entry_t aliases[] = {{"rock", NT_ASSET_TEXTURE, NULL, 0}, {"stone", NT_ASSET_TEXTURE, "rock", 0}};
    (void)mesh("first");
    nt_resource_assign_all(open_pack("m", aliases, 2));
    const char *const names[] = {"first", "rock", "stone"};
    TEST_ASSERT_EQUAL_UINT32(3, nt_resource_name_count());
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_UINT64(eid(names[i]).value, nt_resource_name_info((nt_resource_t){i + 1U}).name.value);
    }
    TEST_ASSERT_EQUAL_UINT64(eid("rock").value, nt_resource_name_info(tex("stone")).pending.entry.value); /* the owner of the alias */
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
    RUN_TEST(test_bind_shows_at_once);

    RUN_TEST(test_too_small_and_bad_magic_fail_the_pack);
    RUN_TEST(test_bad_checksum_fails_the_pack);
    RUN_TEST(test_bad_version_asserts);
    RUN_TEST(test_valid_empty_and_two_asset_packs);
    RUN_TEST(test_manifest_violations_assert);
    RUN_TEST(test_asset_magic_mismatch_asserts);
    RUN_TEST(test_asset_version_mismatch_asserts);
    RUN_TEST(test_asset_shorter_than_header_asserts);
    RUN_TEST(test_alias_ranges_share_by_owner_only);

    RUN_TEST(test_open_reads_the_file_in_the_next_step);
    RUN_TEST(test_one_step_takes_every_pack_that_arrived);
    RUN_TEST(test_broken_transfer_fails_after_the_attempt_limit);
    RUN_TEST(test_empty_body_fails_after_the_attempt_limit);
    RUN_TEST(test_client_error_fails_the_pack_at_once);
    RUN_TEST(test_each_url_keeps_its_own_options);
    RUN_TEST(test_url_options_need_delays);
    RUN_TEST(test_stalled_request_is_a_failed_attempt);
    RUN_TEST(test_request_without_an_idle_timeout_waits_for_the_server);
    RUN_TEST(test_pack_asks_for_a_busy_slot_after_its_own_delay);
    RUN_TEST(test_packs_beyond_the_http_slots_keep_their_attempts);
    RUN_TEST(test_missing_file_fails_at_once);
    RUN_TEST(test_pack_is_reread_from_where_it_was_opened);
    RUN_TEST(test_changed_disk_file_is_taken_in_one_frame);
    RUN_TEST(test_retry_delay_grows_to_the_limit);
    RUN_TEST(test_load_without_a_limit_never_gives_up);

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
    RUN_TEST(test_reassigning_before_the_step_leaves_one_pending);
    RUN_TEST(test_failed_hd_keeps_sd_and_a_new_assign_tries_again);
    RUN_TEST(test_budget_creates_in_the_order_names_were_declared);
    RUN_TEST(test_replacing_a_level_is_over_when_its_names_report_ready);
    RUN_TEST(test_level_change_in_one_frame_fits_one_level_of_objects);
    RUN_TEST(test_close_after_assigning_hd_keeps_sd_until_hd_is_ready);
    RUN_TEST(test_one_record_under_many_names_is_one_object);
    RUN_TEST(test_unload_drops_only_the_references_into_that_pack);
    RUN_TEST(test_leaving_a_level_empties_names_at_once);
    RUN_TEST(test_clear_and_bind_defer_destruction_and_epoch_to_the_step);

    RUN_TEST(test_failed_owner_is_attempted_once_for_all_its_aliases);

    RUN_TEST(test_close_before_creation_keeps_bytes_until_the_budget_is_done);
    RUN_TEST(test_close_before_the_list_is_read_forgets_the_pack);
    RUN_TEST(test_close_and_open_in_one_frame_reads_again_and_keeps_the_objects);
    RUN_TEST(test_open_during_a_read_reads_the_file_again);
    RUN_TEST(test_reopened_pack_no_name_uses_drops_its_old_list_before_the_read_ends);
    RUN_TEST(test_open_and_losses_before_the_step_start_one_read);
    RUN_TEST(test_open_during_a_retry_wait_reads_at_once);

    RUN_TEST(test_loss_rereads_a_closed_pack_and_keeps_handles);
    RUN_TEST(test_loss_keeps_cpu_objects_and_bound_objects);
    RUN_TEST(test_loss_rereads_no_cpu_only_pack);
    RUN_TEST(test_loss_retires_objects_that_names_take_back);
    RUN_TEST(test_reread_stops_once_no_name_waits_for_it);
    RUN_TEST(test_loss_with_pending_hd_arriving_first);
    RUN_TEST(test_loss_with_pending_hd_arriving_second);
    RUN_TEST(test_loss_with_a_visible_stub_while_the_pack_loads);
    RUN_TEST(test_waits_start_again_for_each_reread);
    RUN_TEST(test_reread_stops_at_the_attempt_limit);
    RUN_TEST(test_reread_without_a_limit_never_gives_up);
    RUN_TEST(test_loss_keeps_the_limit_of_a_load_under_way);
    RUN_TEST(test_retry_serves_the_first_load_and_the_reread);
    RUN_TEST(test_retry_takes_a_changed_file_no_name_uses);
    RUN_TEST(test_reopened_url_takes_its_new_options_and_counts_again);
    RUN_TEST(test_reopening_after_a_failed_reread_fills_the_names);
    RUN_TEST(test_next_loss_leaves_a_failed_pack_no_name_waits_for);
    RUN_TEST(test_next_loss_rereads_a_failed_closed_pack);
    RUN_TEST(test_next_loss_rereads_a_failed_open_pack);
    RUN_TEST(test_damaged_file_fails_the_reread);
    RUN_TEST(test_other_file_fails_the_reread_while_names_use_the_old);
    RUN_TEST(test_opening_a_changed_file_fails_while_names_use_the_old);
    RUN_TEST(test_changed_file_is_taken_in_one_frame);

    RUN_TEST(test_placeholder_fills_empty_texture_names_only);
    RUN_TEST(test_placeholder_follows_its_name);
    RUN_TEST(test_epoch_moves_only_after_a_change);

    RUN_TEST(test_entry_bytes_need_an_open_resident_pack);
    RUN_TEST(test_input_entries_are_never_created_or_named);
    RUN_TEST(test_sibling_bytes_reads_an_input_entry_of_the_activating_pack);
    RUN_TEST(test_sibling_bytes_of_a_stale_page_assert);

    RUN_TEST(test_next_pack_lists_open_packs_and_closed_ones_in_use);
    RUN_TEST(test_name_info_tells_what_a_name_shows_from_what_it_waits_for);
    RUN_TEST(test_names_are_counted_in_declaration_order);
    return UNITY_END();
}
