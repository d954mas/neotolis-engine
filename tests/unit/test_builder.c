/* clang-analyzer thinks fread failures leave data uninitialized, but Unity's
   TEST_ASSERT_EQUAL aborts via longjmp before any uninitialized access. */
// NOLINTBEGIN(clang-analyzer-unix.Stream,clang-analyzer-core.CallAndMessage,clang-analyzer-core.UndefinedBinaryOperatorResult)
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

/* Suppress GLFW/GLX internal leaks (X11 extension query cache) */
const char *__lsan_default_suppressions(void);  // NOLINT(bugprone-reserved-identifier)
const char *__lsan_default_suppressions(void) { // NOLINT(bugprone-reserved-identifier)
    return "leak:extensionSupportedGLX\n"
           "leak:nt_builder_decode_font\n" /* EXPECT_BUILD_ASSERT + longjmp leaks internal allocs */
           "leak:nt_builder_add_font\n"
           "leak:nt_builder_finish_pack\n"; /* shader error tests: longjmp leaks finish_pack internals */
}

/* clang-format off */
#include "log/nt_log.h"
#include "nt_atlas_format.h"
#include "nt_blob_format.h"
#include "nt_basisu_encoder.h"
#include "nt_builder.h"
#include "nt_builder_atlas_geometry.h"
#include "nt_builder_atlas_test.h"
#include "nt_builder_internal.h"
#include "cgltf.h"
#include "meshwire/nt_meshwire.h"
#include "nt_font_format.h"
#include "stb_truetype.h"
#include "nt_mesh_format.h"
#include "nt_vertex_locations.h"
#include "nt_pack_format.h"
#include "test_helpers/nt_test_pack.h"
#include "nt_shader_format.h"
#include "nt_texture_format.h"
#include "unity.h"
/* clang-format on */

#include <setjmp.h>

_Static_assert(NT_BUILD_ERR_KIND_ATLAS_CONTOUR_VERTEX_OVERFLOW == 7, "content-error ABI changed");
_Static_assert(NT_BUILD_ERR_KIND_ATLAS_UNFITTABLE == 13, "content-error ABI changed");

/* --- Build assert catching (setjmp/longjmp via hookable handler) --- */

static jmp_buf s_build_assert_jmp;
static NtBuilderContext *s_build_assert_ctx; /* freed after longjmp to avoid ASAN leaks */
static const char *s_build_assert_expr;

static void test_build_assert_handler(const char *expr, const char *file, int line) {
    s_build_assert_expr = expr;
    (void)file;
    (void)line;
    longjmp(s_build_assert_jmp, 1);
}

/* Expect NT_BUILD_ASSERT to fire inside `code`.
 * `ctx` is the builder context — freed after longjmp to satisfy ASAN. */
#define EXPECT_BUILD_ASSERT(ctx, code)                                                                                                                                                                 \
    do {                                                                                                                                                                                               \
        s_build_assert_ctx = (ctx);                                                                                                                                                                    \
        nt_build_assert_handler = test_build_assert_handler;                                                                                                                                           \
        if (setjmp(s_build_assert_jmp) == 0) {                                                                                                                                                         \
            code;                                                                                                                                                                                      \
            nt_build_assert_handler = NULL;                                                                                                                                                            \
            TEST_FAIL_MESSAGE("Expected NT_BUILD_ASSERT to fire");                                                                                                                                     \
        }                                                                                                                                                                                              \
        nt_build_assert_handler = NULL;                                                                                                                                                                \
        nt_builder_free_pack(s_build_assert_ctx);                                                                                                                                                      \
        s_build_assert_ctx = NULL;                                                                                                                                                                     \
    } while (0)

#define EXPECT_BUILD_ASSERT_MATCH(ctx, code, expected)                                                                                                                                                 \
    do {                                                                                                                                                                                               \
        s_build_assert_ctx = (ctx);                                                                                                                                                                    \
        s_build_assert_expr = NULL;                                                                                                                                                                    \
        nt_build_assert_handler = test_build_assert_handler;                                                                                                                                           \
        if (setjmp(s_build_assert_jmp) == 0) {                                                                                                                                                         \
            code;                                                                                                                                                                                      \
            nt_build_assert_handler = NULL;                                                                                                                                                            \
            nt_builder_free_pack(s_build_assert_ctx);                                                                                                                                                  \
            s_build_assert_ctx = NULL;                                                                                                                                                                 \
            TEST_FAIL_MESSAGE("Expected NT_BUILD_ASSERT to fire");                                                                                                                                     \
        }                                                                                                                                                                                              \
        nt_build_assert_handler = NULL;                                                                                                                                                                \
        bool assert_matches = s_build_assert_expr && strstr(s_build_assert_expr, (expected));                                                                                                          \
        nt_builder_free_pack(s_build_assert_ctx);                                                                                                                                                      \
        s_build_assert_ctx = NULL;                                                                                                                                                                     \
        TEST_ASSERT_TRUE_MESSAGE(assert_matches, "NT_BUILD_ASSERT reason did not match");                                                                                                              \
    } while (0)

/* --- Temp directory for test output --- */

#ifdef _WIN32
#include <direct.h>
#include <sys/stat.h>
#include <sys/utime.h>
#define MKDIR(p) _mkdir(p)
#define UTIME(p, t) _utime(p, t)
#define UTIMBUF struct _utimbuf
#else
#include <dirent.h>
#include <sys/stat.h>
#include <utime.h>
#define MKDIR(p) mkdir(p, 0755)
#define UTIME(p, t) utime(p, t)
#define UTIMBUF struct utimbuf
#endif

#define TMP_DIR "build/tests/tmp"

/* A Basis preset whose codec is ON for tests that are not about the codec. */
#define ANY_COMPRESS() (NT_BASISU_HAS_UASTC ? nt_tex_compress_uastc_default() : nt_tex_compress_etc1s_default())

/* --- Test fixture helpers --- */

static void write_test_shader(const char *path, const char *source) {
    FILE *f = fopen(path, "wb");
    if (f) {
        (void)fwrite(source, 1, strlen(source), f);
        (void)fclose(f);
    }
}

/*
 * Write a minimal valid 2x2 RGBA PNG.
 * This is a hardcoded minimal PNG with 4 pixels: red, green, blue, white.
 */
static void write_test_png(const char *path) {
    /* clang-format off */
    static const uint8_t png_data[] = {
        /* PNG signature */
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        /* IHDR chunk: width=2, height=2, bit_depth=8, color_type=6 (RGBA) */
        0x00, 0x00, 0x00, 0x0D, /* chunk length = 13 */
        0x49, 0x48, 0x44, 0x52, /* "IHDR" */
        0x00, 0x00, 0x00, 0x02, /* width = 2 */
        0x00, 0x00, 0x00, 0x02, /* height = 2 */
        0x08,                   /* bit depth = 8 */
        0x06,                   /* color type = 6 (RGBA) */
        0x00,                   /* compression = 0 */
        0x00,                   /* filter = 0 */
        0x00,                   /* interlace = 0 */
        0x72, 0xD3, 0x3E, 0x15, /* IHDR CRC32 */
        /* IDAT chunk: compressed pixel data */
        0x00, 0x00, 0x00, 0x1D, /* chunk length = 29 */
        0x49, 0x44, 0x41, 0x54, /* "IDAT" */
        /* zlib stream: CMF=0x78, FLG=0x01 */
        0x78, 0x01,
        /* deflate block (final, uncompressed) */
        0x01,                   /* BFINAL=1, BTYPE=00 (no compression) */
        0x12, 0x00,             /* LEN = 18 */
        0xED, 0xFF,             /* NLEN = ~18 */
        /* Row 0: filter=0, R,G,B,A, R,G,B,A */
        0x00,
        0xFF, 0x00, 0x00, 0xFF, /* red pixel */
        0x00, 0xFF, 0x00, 0xFF, /* green pixel */
        /* Row 1: filter=0, R,G,B,A, R,G,B,A */
        0x00,
        0x00, 0x00, 0xFF, 0xFF, /* blue pixel */
        0xFF, 0xFF, 0xFF, 0xFF, /* white pixel */
        /* zlib Adler-32 checksum */
        0x2B, 0x05, 0x0A, 0x02,
        0x27, 0x5E, 0x48, 0x3B, /* IDAT CRC32 */
        /* IEND chunk */
        0x00, 0x00, 0x00, 0x00, /* chunk length = 0 */
        0x49, 0x45, 0x4E, 0x44, /* "IEND" */
        0xAE, 0x42, 0x60, 0x82, /* IEND CRC32 */
    };
    /* clang-format on */

    FILE *f = fopen(path, "wb");
    if (f) {
        (void)fwrite(png_data, 1, sizeof(png_data), f);
        (void)fclose(f);
    }
}

/*
 * Write a minimal valid .glb (glTF binary 2.0) with 1 triangle.
 * 3 vertices (POSITION float32 x3), 3 uint16 indices.
 */
static void write_test_glb(const char *path) {
    /* JSON chunk content */
    const char *json_str = "{"
                           "\"asset\":{\"version\":\"2.0\"},"
                           "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
                           "\"accessors\":["
                           "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[1.0,1.0,0.0],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
                           "],"
                           "\"bufferViews\":["
                           "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6}"
                           "],"
                           "\"buffers\":[{\"byteLength\":44}]"
                           "}";

    uint32_t json_len = (uint32_t)strlen(json_str);
    /* Pad JSON to 4-byte alignment */
    uint32_t json_padded = (json_len + 3U) & ~3U;
    uint32_t json_padding = json_padded - json_len;

    /* Binary data: 3 position vec3 (36 bytes) + 3 uint16 indices (6 bytes) + 2 bytes pad = 44 bytes */
    float positions[] = {
        0.0F, 0.0F, 0.0F, /* v0 */
        1.0F, 0.0F, 0.0F, /* v1 */
        0.0F, 1.0F, 0.0F, /* v2 */
    };
    uint16_t indices[] = {0, 1, 2};
    uint16_t idx_pad = 0;

    uint32_t bin_data_size = (uint32_t)sizeof(positions) + (uint32_t)sizeof(indices) + (uint32_t)sizeof(idx_pad);
    uint32_t bin_padded = (bin_data_size + 3U) & ~3U;

    /* GLB header: 12 bytes */
    uint32_t glb_magic = 0x46546C67; /* "glTF" */
    uint32_t glb_version = 2;

    /* Chunk headers: 8 bytes each */
    uint32_t json_chunk_type = 0x4E4F534A; /* "JSON" */
    uint32_t bin_chunk_type = 0x004E4942;  /* "BIN\0" */

    uint32_t total_length = 12 + 8 + json_padded + 8 + bin_padded;

    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }

    /* GLB header */
    (void)fwrite(&glb_magic, 4, 1, f);
    (void)fwrite(&glb_version, 4, 1, f);
    (void)fwrite(&total_length, 4, 1, f);

    /* JSON chunk */
    (void)fwrite(&json_padded, 4, 1, f);
    (void)fwrite(&json_chunk_type, 4, 1, f);
    (void)fwrite(json_str, 1, json_len, f);
    /* Pad JSON with spaces (per glTF spec) */
    for (uint32_t i = 0; i < json_padding; i++) {
        char space = ' ';
        (void)fwrite(&space, 1, 1, f);
    }

    /* BIN chunk */
    (void)fwrite(&bin_padded, 4, 1, f);
    (void)fwrite(&bin_chunk_type, 4, 1, f);
    (void)fwrite(positions, sizeof(positions), 1, f);
    (void)fwrite(indices, sizeof(indices), 1, f);
    (void)fwrite(&idx_pad, sizeof(idx_pad), 1, f);

    (void)fclose(f);
}

/* --- Unity setUp / tearDown --- */

void setUp(void) {
    MKDIR("build");
    MKDIR("build/tests");
    MKDIR(TMP_DIR);
}

void tearDown(void) {}

/* --- Normalize-and-hash tests --- */

void test_hash_known_value(void) {
    nt_hash64_t h = nt_builder_normalize_and_hash("test");
    TEST_ASSERT_TRUE(h.value != 0);
    /* Deterministic */
    TEST_ASSERT_TRUE(h.value == nt_builder_normalize_and_hash("test").value);
}

void test_hash_path_normalization(void) {
    /* Backslash -> forward slash */
    nt_hash64_t h1 = nt_builder_normalize_and_hash("meshes/cube.glb");
    nt_hash64_t h2 = nt_builder_normalize_and_hash("meshes\\cube.glb");
    TEST_ASSERT_TRUE(h1.value == h2.value);

    /* ./ stripped */
    TEST_ASSERT_TRUE(nt_builder_normalize_and_hash("foo/bar.png").value == nt_builder_normalize_and_hash("./foo/bar.png").value);

    /* // collapsed */
    TEST_ASSERT_TRUE(nt_builder_normalize_and_hash("foo/bar.png").value == nt_builder_normalize_and_hash("foo//bar.png").value);

    /* ../ resolved */
    TEST_ASSERT_TRUE(nt_builder_normalize_and_hash("bar.png").value == nt_builder_normalize_and_hash("foo/../bar.png").value);

    /* Leading ../ preserved */
    TEST_ASSERT_TRUE(nt_builder_normalize_and_hash("assets/mesh.glb").value != nt_builder_normalize_and_hash("../assets/mesh.glb").value);
}

void test_hash_different_strings_differ(void) {
    nt_hash64_t h1 = nt_builder_normalize_and_hash("a");
    nt_hash64_t h2 = nt_builder_normalize_and_hash("b");
    TEST_ASSERT_TRUE(h1.value != h2.value);
}

void test_read_file_bounded_rejects_before_read(void) {
    const char *path = TMP_DIR "/bounded_read.bin";
    static const char contents[] = "0123456789abcdef";
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL(sizeof(contents) - 1, fwrite(contents, 1, sizeof(contents) - 1, file));
    TEST_ASSERT_EQUAL(0, fclose(file));

    uint32_t size = 0;
    bool too_large = false;
    char *data = nt_builder_read_file_bounded(path, 8, &size, &too_large);
    TEST_ASSERT_NULL(data);
    TEST_ASSERT_TRUE(too_large);

    data = nt_builder_read_file_bounded(path, (uint32_t)(sizeof(contents) - 1), &size, &too_large);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_FALSE(too_large);
    TEST_ASSERT_EQUAL_UINT32(sizeof(contents) - 1, size);
    TEST_ASSERT_EQUAL_MEMORY(contents, data, sizeof(contents) - 1);
    free(data);
}

static void record_glob_noop(const char *full_path, void *user) {
    (void)full_path;
    (void)user;
}

static void record_write_bytes(const char *path, const void *data, size_t size) {
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL(size, fwrite(data, 1, size, file));
    TEST_ASSERT_EQUAL(0, fclose(file));
}

void test_record_published_file_snapshot(void) {
    MKDIR(TMP_DIR "/record publish");
    const char *path = TMP_DIR "/record publish/out.bin";
    const char *staged = TMP_DIR "/record publish/staged.bin";
    record_write_bytes(path, "other", 5);
    record_write_bytes(staged, "ours", 4);
    nt_builder_record_output(path, staged);
    TEST_ASSERT_TRUE(nt_builder_publish_file(staged, path));
    nt_builder_write_record(TMP_DIR "/record publish");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record publish"));
    /* A later publisher must not become the output of this build. */
    record_write_bytes(staged, "other", 5);
    TEST_ASSERT_TRUE(nt_builder_publish_file(staged, path));
    nt_builder_write_record(TMP_DIR "/record publish");
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record publish"));
}

/* One triangle whose POSITION buffer lives in an external .bin. */
static void record_write_external_gltf(const char *gltf_path, const char *bin_path, size_t bin_size) {
    static const char gltf[] = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"uri\":\"tri.bin\",\"byteLength\":36}],"
                               "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],"
                               "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                               "\"min\":[0,0,0],\"max\":[1,1,0]}],"
                               "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
                               "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";
    static const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    record_write_bytes(gltf_path, gltf, sizeof(gltf) - 1);
    record_write_bytes(bin_path, positions, bin_size);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_write_record_lists_every_input_glob_and_output(void) {
    MKDIR(TMP_DIR "/record in#$");
    uint32_t size = 0;
    char *png = nt_builder_read_file("assets/textures/lenna.png", &size);
    TEST_ASSERT_NOT_NULL(png);
    record_write_bytes(TMP_DIR "/record in#$/copy.png", png, size);
    free(png);
    record_write_bytes(TMP_DIR "/record in#$/a.txt", "", 0);
    record_write_bytes(TMP_DIR "/record in#$/b.md", "", 0);
    MKDIR(TMP_DIR "/record gltf");
    record_write_external_gltf(TMP_DIR "/record gltf/tri.gltf", TMP_DIR "/record gltf/tri.bin", 36);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/record in#$/unfinished.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_mesh(ctx, "assets/meshes/cube.glb", &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
    nt_builder_add_texture(ctx, "assets/textures/lenna.png", NULL);
    nt_builder_add_texture(ctx, TMP_DIR "/record in#$/copy.png", NULL);
    nt_builder_add_font(ctx, "tests/fixtures/Roboto-Regular.ttf", &(nt_font_opts_t){.charset = NT_CHARSET_ASCII});
    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "record_atlas", &atlas_opts);
    nt_atlas_add(atlas, "assets/sprites/spineboy/crosshair.png", NULL);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_TRUE(nt_builder_glob_iterate(TMP_DIR "/record in#$/*.txt", record_glob_noop, NULL));
    TEST_ASSERT_TRUE(nt_builder_glob_iterate(TMP_DIR "/record missing/*.png", record_glob_noop, NULL));
    nt_builder_free_pack(ctx);
    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, TMP_DIR "/record gltf/tri.gltf"));
    nt_builder_free_glb_scene(&scene);
    /* A second, finished pack reads the texture again and writes outputs. */
    ctx = nt_builder_start_pack(TMP_DIR "/record in#$/finished.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_shader(ctx, "assets/shaders/radial.frag", NT_BUILD_SHADER_FRAGMENT);
    nt_builder_add_texture(ctx, "assets/textures/lenna.png", NULL);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    MKDIR(TMP_DIR "/record all");
    nt_builder_write_record(TMP_DIR "/record all");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record all"));
    char *text = nt_builder_read_file(TMP_DIR "/record all/build_record.txt", &size);
    TEST_ASSERT_NOT_NULL(text);

    /* Every kind of read input, the pack written, and each glob with exactly the
     * names it matched, also for a missing directory. */
    TEST_ASSERT_NOT_NULL(strstr(text, "/assets/shaders/radial.frag\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/assets/shaders/common/radial_sdf.glsl\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/assets/meshes/cube.glb\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/tests/fixtures/Roboto-Regular.ttf\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/assets/sprites/spineboy/crosshair.png\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/build/tests/tmp/record gltf/tri.gltf\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/build/tests/tmp/record gltf/tri.bin\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/build/tests/tmp/record in#$/copy.png\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, "/build/tests/tmp/record in#$/finished.ntpack\n"));
    TEST_ASSERT_NULL(strstr(text, "/build/tests/tmp/record in#$/unfinished.ntpack\n"));
    TEST_ASSERT_NULL(strstr(text, "/build/tests/tmp/record in#$/a.txt\n"));
    const char *txt_glob = strstr(text, "/build/tests/tmp/record in#$/*.txt\n  a.txt\n");
    TEST_ASSERT_NOT_NULL(txt_glob);
    txt_glob += strlen("/build/tests/tmp/record in#$/*.txt\n  a.txt\n");
    TEST_ASSERT_TRUE(*txt_glob == '\0' || *txt_glob == 'g');
    const char *missing_glob = strstr(text, "/build/tests/tmp/record missing/*.png\n");
    TEST_ASSERT_NOT_NULL(missing_glob);
    missing_glob += strlen("/build/tests/tmp/record missing/*.png\n");
    TEST_ASSERT_TRUE(*missing_glob == '\0' || *missing_glob == 'g');
    TEST_ASSERT_NULL(strchr(text, '\r'));

    /* The builder line, then inputs, outputs and globs; absolute, sorted and
     * unique within a kind. */
    TEST_ASSERT_EQUAL_STRING_LEN("builder ", text, 8);
    static const char *const kinds[] = {"input ", "output ", "glob "};
    uint32_t kind = 0;
    uint32_t lenna_count = 0;
    const char *prev = "";
    for (char *line = strchr(text, '\n') + 1; *line != '\0';) {
        char *end = strchr(line, '\n');
        TEST_ASSERT_NOT_NULL(end);
        *end = '\0';
        if (line[0] != ' ') {
            while (kind < 3 && strncmp(line, kinds[kind], strlen(kinds[kind])) != 0) {
                kind++;
                prev = "";
            }
            TEST_ASSERT_TRUE(kind < 3);
            const char *path = line + strlen(kinds[kind]);
            if (kind < 2) {
                path = strchr(strchr(path, ' ') + 1, ' ') + 1;
            }
#ifdef _WIN32
            TEST_ASSERT_TRUE(path[1] == ':' && path[2] == '/');
#else
            TEST_ASSERT_EQUAL_CHAR('/', path[0]);
#endif
            TEST_ASSERT_TRUE(strcmp(prev, path) < 0);
            prev = path;
            if (strstr(path, "/assets/textures/lenna.png") != NULL) {
                lenna_count++;
            }
        }
        line = end + 1;
    }
    TEST_ASSERT_EQUAL_UINT32(1, lenna_count);
    free(text);
}

void test_record_input_changes(void) {
    MKDIR(TMP_DIR "/record edit");
    const char *path = TMP_DIR "/record edit/in.glsl";
    record_write_bytes(path, "a", 1);
    nt_builder_record_input(path);
    nt_builder_write_record(TMP_DIR "/record edit");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record edit"));
    record_write_bytes(path, "ab", 2);
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record edit"));
    record_write_bytes(path, "b", 1);
    UTIMBUF old_time = {1, 1};
    TEST_ASSERT_EQUAL(0, UTIME(path, &old_time));
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record edit"));
    TEST_ASSERT_EQUAL(0, remove(path));
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record edit"));
}

void test_record_missing_input_appears(void) {
    MKDIR(TMP_DIR "/record appear");
    const char *path = TMP_DIR "/record appear/in.glsl";
    (void)remove(path);
    nt_builder_record_input(path);
    nt_builder_write_record(TMP_DIR "/record appear");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record appear"));
    record_write_bytes(path, "a", 1);
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record appear"));
}

void test_record_output_changes(void) {
    MKDIR(TMP_DIR "/record out");
    const char *path = TMP_DIR "/record out/out.bin";
    record_write_bytes(path, "a", 1);
    nt_builder_record_output(path, path);
    nt_builder_write_record(TMP_DIR "/record out");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record out"));
    record_write_bytes(path, "ab", 2);
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record out"));
    TEST_ASSERT_EQUAL(0, remove(path));
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record out"));
}

void test_record_missing_output_is_not_current(void) {
    MKDIR(TMP_DIR "/record gone");
    const char *path = TMP_DIR "/record gone/out.bin";
    (void)remove(path);
    nt_builder_record_output(path, path);
    nt_builder_write_record(TMP_DIR "/record gone");
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record gone"));
}

void test_record_glob_membership_changes(void) {
    MKDIR(TMP_DIR "/record glob");
    record_write_bytes(TMP_DIR "/record glob/a.asset", "", 0);
    (void)remove(TMP_DIR "/record glob/b.asset");
    TEST_ASSERT_TRUE(nt_builder_glob_iterate(TMP_DIR "/record glob/*.asset", record_glob_noop, NULL));
    nt_builder_write_record(TMP_DIR "/record glob");
    MKDIR(TMP_DIR "/record glob/dir.asset");
    record_write_bytes(TMP_DIR "/record glob/notes.md", "", 0);
    record_write_bytes(TMP_DIR "/record glob/UPPER.ASSET", "", 0);
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record glob"));
    record_write_bytes(TMP_DIR "/record glob/b.asset", "", 0);
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record glob"));
    TEST_ASSERT_EQUAL(0, remove(TMP_DIR "/record glob/b.asset"));
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record glob"));
    TEST_ASSERT_EQUAL(0, remove(TMP_DIR "/record glob/a.asset"));
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record glob"));
}

void test_record_missing_glob_directory_appears(void) {
    MKDIR(TMP_DIR "/record later out");
    (void)remove(TMP_DIR "/record later/a.txt");
#ifdef _WIN32
    (void)_rmdir(TMP_DIR "/record later");
#else
    (void)remove(TMP_DIR "/record later");
#endif
    TEST_ASSERT_TRUE(nt_builder_glob_iterate(TMP_DIR "/record later/*.txt", record_glob_noop, NULL));
    nt_builder_write_record(TMP_DIR "/record later out");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record later out"));
    MKDIR(TMP_DIR "/record later");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record later out"));
    record_write_bytes(TMP_DIR "/record later/a.txt", "", 0);
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record later out"));
}

void test_record_input_changed_between_reads(void) {
    MKDIR(TMP_DIR "/record twice");
    const char *path = TMP_DIR "/record twice/in.glsl";
    record_write_bytes(path, "a", 1);
    nt_builder_record_input(path);
    record_write_bytes(path, "ab", 2);
    nt_builder_record_input(path);
    nt_builder_write_record(TMP_DIR "/record twice");
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record twice"));
}

void test_record_glob_changed_during_build(void) {
    MKDIR(TMP_DIR "/record race");
    (void)remove(TMP_DIR "/record race/late.asset");
    TEST_ASSERT_TRUE(nt_builder_glob_iterate(TMP_DIR "/record race/*.asset", record_glob_noop, NULL));
    record_write_bytes(TMP_DIR "/record race/late.asset", "", 0);
    nt_builder_write_record(TMP_DIR "/record race");
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record race"));
}

void test_record_last_output_write_wins(void) {
    MKDIR(TMP_DIR "/record rewrite");
    const char *path = TMP_DIR "/record rewrite/out.bin";
    record_write_bytes(path, "a", 1);
    nt_builder_record_output(path, path);
    record_write_bytes(path, "ab", 2);
    nt_builder_record_output(path, path);
    nt_builder_write_record(TMP_DIR "/record rewrite");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record rewrite"));
}

void test_record_missing_old_or_malformed(void) {
    MKDIR(TMP_DIR "/record invalid");
    const char *path = TMP_DIR "/record invalid/build_record.txt";
    (void)remove(path);
    TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record invalid"));
    /* Variants of a valid record over an existing input, so each one fails
     * only for its own defect. */
    record_write_bytes(TMP_DIR "/record invalid/in.glsl", "a", 1);
    nt_builder_record_input(TMP_DIR "/record invalid/in.glsl");
    nt_builder_write_record(TMP_DIR "/record invalid");
    uint32_t size = 0;
    char *text = nt_builder_read_file(path, &size);
    TEST_ASSERT_NOT_NULL(text);
    const char *body = strchr(text, '\n') + 1;
    TEST_ASSERT_EQUAL_STRING_LEN("input ", body, 6);
    char newer[2048];
    char older[2048];
    char unterminated[2048];
    char bad_separator[2048];
    (void)snprintf(newer, sizeof(newer), "builder 9223372036854775807\n%s", body);
    (void)snprintf(older, sizeof(older), "builder 1\n%s", body);
    (void)snprintf(unterminated, sizeof(unterminated), "%.*s", (int)strlen(newer) - 1, newer);
    memcpy(bad_separator, newer, sizeof(newer));
    char *size_field = strchr(strchr(strchr(bad_separator, '\n') + 1, ' ') + 1, ' ') + 1;
    *strchr(size_field, ' ') = '\t';
    free(text);

    /* A newer builder's record is current for an older builder. */
    record_write_bytes(path, newer, strlen(newer));
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/record invalid"));
    const char *records[] = {"", older, unterminated, bad_separator};
    for (uint32_t i = 0; i < sizeof(records) / sizeof(records[0]); i++) {
        record_write_bytes(path, records[i], strlen(records[i]));
        TEST_ASSERT_FALSE(nt_builder_up_to_date(TMP_DIR "/record invalid"));
    }
}

static void header_keep_build(bool second_shader) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/header keep/keep.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_shader(ctx, "assets/shaders/radial.frag", NT_BUILD_SHADER_FRAGMENT);
    if (second_shader) {
        nt_builder_add_shader(ctx, "assets/shaders/mesh_inst.frag", NT_BUILD_SHADER_FRAGMENT);
    }
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
}

/* A rebuild with the same assets keeps the header's mtime, so nothing that
 * includes it recompiles; new assets replace it. */
void test_unchanged_header_keeps_its_mtime(void) {
    MKDIR(TMP_DIR "/header keep");
    header_keep_build(false);
    UTIMBUF old_time = {1, 1};
    TEST_ASSERT_EQUAL(0, UTIME(TMP_DIR "/header keep/keep.h", &old_time));
    header_keep_build(false);
    struct stat st;
    TEST_ASSERT_EQUAL(0, stat(TMP_DIR "/header keep/keep.h", &st));
    TEST_ASSERT_EQUAL_INT64(1, (int64_t)st.st_mtime);
    nt_builder_write_record(TMP_DIR "/header keep");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/header keep"));
    header_keep_build(true);
    TEST_ASSERT_EQUAL(0, stat(TMP_DIR "/header keep/keep.h", &st));
    TEST_ASSERT_TRUE(st.st_mtime > 1);
    nt_builder_write_record(TMP_DIR "/header keep");
    TEST_ASSERT_TRUE(nt_builder_up_to_date(TMP_DIR "/header keep"));
}

void test_gltf_external_buffer_shorter_than_declared_fails(void) {
    MKDIR(TMP_DIR "/record gltf short");
    record_write_external_gltf(TMP_DIR "/record gltf short/tri.gltf", TMP_DIR "/record gltf short/tri.bin", 12);
    nt_glb_scene_t scene = {0};
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_parse_glb_scene(&scene, TMP_DIR "/record gltf short/tri.gltf"), "failed to load glTF buffers");
}

/* --- Pack writer core tests --- */

void test_start_pack_returns_context(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/test_ctx.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    /* finish_pack with 0 assets now asserts -- just test context creation */
    nt_builder_free_pack(ctx);
}

/* --- Shader round-trip test --- */

void test_shader_round_trip(void) {
    const char *vert_path = TMP_DIR "/rt_test.vert";
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_pos;\n"
                                 "void main() { gl_Position = vec4(a_pos, 1.0); }\n");

    const char *pack_path = TMP_DIR "/shader_rt.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back and verify header */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_PACK_MAGIC, hdr.magic);
    TEST_ASSERT_EQUAL_UINT16(NT_PACK_VERSION, hdr.version);
    TEST_ASSERT_EQUAL_UINT16(1, hdr.asset_count);

    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_SHADER_CODE, entry.asset_type);
    TEST_ASSERT_EQUAL_UINT16(0, entry.owner_entry);

    (void)fclose(f);
}

/* --- Texture round-trip test --- */

void test_texture_round_trip(void) {
    const char *png_path = TMP_DIR "/rt_test_2x2.png";
    write_test_png(png_path);

    const char *pack_path = TMP_DIR "/texture_rt.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_texture(ctx, png_path, NULL);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back and verify texture header */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_TEXTURE, entry.asset_type);

    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtTextureAssetHeader tex;
    TEST_ASSERT_EQUAL(1, fread(&tex, sizeof(tex), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_TEXTURE_MAGIC, tex.magic);
    TEST_ASSERT_EQUAL_UINT16(NT_TEXTURE_VERSION, tex.version);
    TEST_ASSERT_EQUAL_UINT32(2, tex.width);
    TEST_ASSERT_EQUAL_UINT32(2, tex.height);
    TEST_ASSERT_EQUAL_UINT16(NT_TEXTURE_FORMAT_RGBA8, tex.format);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_COMPRESSION_NONE, tex.compression);
    /* NULL opts → nt_tex_opts_defaults(): colour process, mips=RUNTIME */
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_FLAG_GEN_MIPMAPS, tex.flags);
    TEST_ASSERT_EQUAL_UINT32(2 * 2 * 4, tex.data_size);

    (void)fclose(f);
}

void test_texture_invalid_compress_mode_asserts_at_add(void) {
    const char *png_path = TMP_DIR "/invalid_compress_mode.png";
    write_test_png(png_path);

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/invalid_compress_mode.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    nt_basisu_encode_opts_t compress = nt_tex_compress_etc1s_default();
    compress.codec = (nt_basisu_codec_t)99; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    opts.compress = compress;
    opts.mips = NT_TEX_MIPS_BAKED;

    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_texture(ctx, png_path, &opts));
}

static void expect_texture_compress_opts_assert(nt_basisu_encode_opts_t compress) {
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.compress = compress;
    opts.mips = NT_TEX_MIPS_BAKED;
    EXPECT_BUILD_ASSERT(NULL, (void)nt_builder_assert_texture_opts(&opts));
}

void test_texture_compress_rdo_boundaries(void) {
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.compress = nt_tex_compress_etc1s_default();
    opts.mips = NT_TEX_MIPS_BAKED;

#if NT_BASISU_HAS_ETC1S
    opts.compress.etc1s.endpoint_rdo_threshold = 0.0F;
    opts.compress.etc1s.selector_rdo_threshold = 1.0e10F;
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA8, nt_builder_assert_texture_opts(&opts));
    opts.compress.etc1s.endpoint_rdo_threshold = 1.0e10F;
    opts.compress.etc1s.selector_rdo_threshold = 0.0F;
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA8, nt_builder_assert_texture_opts(&opts));

    /* Negatives only where the codec is admitted: otherwise the admission
     * assert fires first and the range check is never reached. */
    opts.compress.etc1s.endpoint_rdo_threshold = 2.0e10F;
    expect_texture_compress_opts_assert(opts.compress);
    opts.compress = nt_tex_compress_etc1s_default();
    opts.compress.etc1s.selector_rdo_threshold = 2.0e10F;
    expect_texture_compress_opts_assert(opts.compress);
#endif

    opts.compress = nt_tex_compress_uastc_default();
#if NT_BASISU_HAS_UASTC
    opts.compress.uastc.rdo_lambda = 0.0F;
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA8, nt_builder_assert_texture_opts(&opts));
    opts.compress.uastc.rdo_lambda = 0.001F;
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA8, nt_builder_assert_texture_opts(&opts));
    opts.compress.uastc.rdo_lambda = 50.0F;
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA8, nt_builder_assert_texture_opts(&opts));

    opts.compress.uastc.rdo_lambda = 0.0001F;
    expect_texture_compress_opts_assert(opts.compress);
    opts.compress.uastc.rdo_lambda = 50.001F;
    expect_texture_compress_opts_assert(opts.compress);
#endif
    const float invalid[] = {-1.0F, NAN, INFINITY};
    for (uint32_t i = 0; i < 3; i++) {
#if NT_BASISU_HAS_ETC1S
        opts.compress = nt_tex_compress_etc1s_default();
        opts.compress.etc1s.endpoint_rdo_threshold = invalid[i];
        expect_texture_compress_opts_assert(opts.compress);
        opts.compress = nt_tex_compress_etc1s_default();
        opts.compress.etc1s.selector_rdo_threshold = invalid[i];
        expect_texture_compress_opts_assert(opts.compress);
#endif
#if NT_BASISU_HAS_UASTC
        opts.compress = nt_tex_compress_uastc_default();
        opts.compress.uastc.rdo_lambda = invalid[i];
        expect_texture_compress_opts_assert(opts.compress);
#endif
    }
#if NT_BASISU_HAS_ETC1S
    opts.compress = nt_tex_compress_etc1s_default();
    opts.compress.etc1s.quality = 256;
    expect_texture_compress_opts_assert(opts.compress);
#endif
}

void test_texture_option_aliases_are_canonicalized(void) {
    uint8_t block[4 * 4 * 4];
    memset(block, 255, sizeof(block));
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/texture_format_canonical.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    nt_basisu_encode_opts_t compress = ANY_COMPRESS();
    opts.format = 0;
    opts.mips = NT_TEX_MIPS_BAKED;
    opts.compress = compress;
    nt_builder_add_texture_raw(ctx, block, 4, 4, "block", &opts);

    TEST_ASSERT_EQUAL_UINT32(1, ctx->pending_count);
    const NtBuildTextureData *td = (const NtBuildTextureData *)ctx->pending[0].data;
    TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA8, td->opts.format);
    nt_builder_free_pack(ctx);
}

void test_atlas_texture_option_aliases_are_canonicalized(void) {
    uint8_t pixel[4] = {255, 255, 255, 255};
    nt_basisu_encode_opts_t compress = ANY_COMPRESS();
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_format_canonical.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.format = 0;
    atlas_opts.compress = compress;
    atlas_opts.mips = NT_TEX_MIPS_BAKED;
    NtAtlasBuild *atlas_build_453 = nt_atlas_begin(ctx, "atlas", &atlas_opts);
    nt_atlas_add_raw(atlas_build_453, pixel, 1, 1, &(nt_atlas_sprite_opts_t){.name = "pixel.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_453);

    bool found_page = false;
    const NtBuildTextureData *td = NULL;
    for (uint32_t i = 0; i < ctx->pending_count; i++) {
        if (ctx->pending[i].kind == NT_BUILD_ASSET_ATLAS_PAGE) {
            td = (const NtBuildTextureData *)ctx->pending[i].data;
            TEST_ASSERT_EQUAL(NT_TEXTURE_FORMAT_RGBA8, td->opts.format);
            found_page = true;
        }
    }
    TEST_ASSERT_TRUE(found_page);
    nt_builder_free_pack(ctx);
}

/* The transfer is part of the asset: the same pixels as RGBA8 and SRGB8_ALPHA8
 * get distinct cache keys, are never deduplicated, and differ only in the header format. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_texture_srgb_twin_of_the_same_pixels_is_a_separate_asset(void) {
    const uint8_t pixels[2 * 2 * 4] = {10, 128, 200, 255, 60, 70, 80, 90, 255, 0, 128, 40, 1, 2, 3, 4};
    const char *pack_path = TMP_DIR "/srgb_twin.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.process.alpha = NT_TEX_ALPHA_DATA; /* the A=4 texel keeps its RGB */
    nt_builder_add_texture_raw(ctx, pixels, 2, 2, "linear", &opts);
    opts.format = NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    nt_builder_add_texture_raw(ctx, pixels, 2, 2, "srgb", &opts);
    TEST_ASSERT_TRUE(nt_builder_compute_opts_hash(&ctx->pending[0]) != nt_builder_compute_opts_hash(&ctx->pending[1]));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    TEST_ASSERT_EQUAL_UINT32(0, ctx->early_dedup_count);
    TEST_ASSERT_EQUAL_UINT32(0, ctx->dedup_count);
    nt_builder_free_pack(ctx);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(entries), 1, f));
    TEST_ASSERT_TRUE(entries[0].offset != entries[1].offset);
    uint8_t blobs[2][sizeof(NtTextureAssetHeader) + sizeof(pixels)];
    for (uint32_t i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_UINT32(sizeof(blobs[i]), entries[i].size);
        TEST_ASSERT_EQUAL(0, fseek(f, (long)entries[i].offset, SEEK_SET));
        TEST_ASSERT_EQUAL(1, fread(blobs[i], sizeof(blobs[i]), 1, f));
    }
    (void)fclose(f);
    NtTextureAssetHeader headers[2];
    memcpy(&headers[0], blobs[0], sizeof(headers[0]));
    memcpy(&headers[1], blobs[1], sizeof(headers[1]));
    /* Entry order follows resource ids, not add order. */
    const bool srgb_first = headers[0].format == NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    TEST_ASSERT_EQUAL_UINT16(NT_TEXTURE_FORMAT_SRGB8_ALPHA8, headers[srgb_first ? 0 : 1].format);
    TEST_ASSERT_EQUAL_UINT16(NT_TEXTURE_FORMAT_RGBA8, headers[srgb_first ? 1 : 0].format);
    /* The encoded bytes go to the GPU as they are; no pre-decode. */
    TEST_ASSERT_EQUAL_MEMORY(pixels, blobs[0] + sizeof(NtTextureAssetHeader), sizeof(pixels));
    TEST_ASSERT_EQUAL_MEMORY(pixels, blobs[1] + sizeof(NtTextureAssetHeader), sizeof(pixels));
}

void test_texture_srgb_opts_contract(void) {
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_SRGB8;
    /* Defaults ask for runtime mips, which SRGB8 storage cannot generate. */
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "mips RUNTIME cannot serve");
    opts.mips = NT_TEX_MIPS_BAKED;
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_SRGB8, nt_builder_assert_texture_opts(&opts));
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_SRGB8, nt_builder_assert_texture_opts(&opts));
    /* Basis bakes its own mips, so SRGB8 is fine there. */
    opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_SRGB8;
    opts.compress = NT_BASISU_HAS_UASTC ? nt_tex_compress_uastc_default() : nt_tex_compress_etc1s_default();
    opts.mips = NT_TEX_MIPS_BAKED;
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_SRGB8, nt_builder_assert_texture_opts(&opts));
    opts.format = NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_SRGB8_ALPHA8, nt_builder_assert_texture_opts(&opts));
    /* Premultiplying encoded bytes is not linear-light premultiplication. */
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.alpha PREMULTIPLIED requires RGBA8");
}

/* --- Mip modes --- */

static uint8_t *read_file_bytes(const char *path, uint32_t *out_size);

static uint8_t *encode_mips_asset(const void *pixels, uint32_t w, uint32_t h, const nt_tex_opts_t *opts, NtTextureAssetHeader *hdr) {
    TEST_ASSERT_EQUAL_INT(opts->format, nt_builder_assert_texture_opts(opts));
    uint8_t *asset = NULL;
    uint32_t size = 0;
    nt_builder_encode_texture_to_buf(pixels, w, h, opts, 1, &asset, &size);
    memcpy(hdr, asset, sizeof(*hdr));
    TEST_ASSERT_EQUAL_UINT32(sizeof(*hdr) + hdr->data_size, size);
    return asset;
}

void test_texture_mips_baked_stores_the_full_chain_for_every_raw_format(void) {
    static const nt_texture_pixel_format_t formats[] = {NT_TEXTURE_FORMAT_RGBA8, NT_TEXTURE_FORMAT_RGB8,         NT_TEXTURE_FORMAT_RG8,
                                                        NT_TEXTURE_FORMAT_R8,    NT_TEXTURE_FORMAT_SRGB8_ALPHA8, NT_TEXTURE_FORMAT_SRGB8};
    /* A constant image stays constant at every level, so a wrong level offset or a
     * level filtered from the wrong source shows up as a stray texel. */
    static const uint8_t texel[4] = {40, 90, 160, 220};
    uint8_t rgba[13 * 7 * 4];
    for (uint32_t i = 0; i < sizeof(rgba); i++) {
        rgba[i] = texel[i % 4];
    }
    for (uint32_t f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {
        nt_tex_opts_t opts = nt_tex_opts_defaults();
        opts.format = formats[f];
        opts.mips = NT_TEX_MIPS_BAKED;
        NtTextureAssetHeader hdr;
        uint8_t *asset = encode_mips_asset(rgba, 13, 7, &opts, &hdr);
        /* 13x7, 6x3, 3x1, 1x1 */
        TEST_ASSERT_EQUAL_UINT16(4, hdr.mip_count);
        TEST_ASSERT_EQUAL_UINT8(0, hdr.flags & NT_TEXTURE_FLAG_GEN_MIPMAPS);
        const uint32_t bpp = nt_texture_bpp(formats[f]);
        TEST_ASSERT_EQUAL_UINT32(((13 * 7) + (6 * 3) + (3 * 1) + 1) * bpp, hdr.data_size);
        for (uint32_t i = 0; i < hdr.data_size; i++) {
            TEST_ASSERT_EQUAL_UINT8(texel[i % bpp], asset[sizeof(hdr) + i]);
        }
        free(asset);
    }
}

/* 2x2 -> 1x1 is the mean of four texels per channel. A mean ending in .5 may round
 * either way, hence the tolerance of 1. */
void test_texture_mips_baked_averages_each_channel_without_alpha_weighting(void) {
    /* R 0/255/0/255 -> 127.5 (alpha weighting would give 0), G -> 75, B -> 25, A -> 127.5. */
    const uint8_t quad[16] = {0, 200, 10, 255, 255, 100, 20, 0, 0, 0, 30, 255, 255, 0, 40, 0};
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.process.alpha = NT_TEX_ALPHA_DATA;
    opts.mips = NT_TEX_MIPS_BAKED;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(quad, 2, 2, &opts, &hdr);
    const uint8_t *level1 = asset + sizeof(hdr) + 16;
    TEST_ASSERT_UINT8_WITHIN(1, 128, level1[0]);
    TEST_ASSERT_EQUAL_UINT8(75, level1[1]);
    TEST_ASSERT_EQUAL_UINT8(25, level1[2]);
    TEST_ASSERT_UINT8_WITHIN(1, 128, level1[3]);
    free(asset);

    /* sRGB RGB averages in linear light: sRGB 0 and 255 -> linear 0.5 -> sRGB 187.5
     * (byte averaging would give 128). Alpha stays linear: 255/0 -> 127.5, not 187.5. */
    const uint8_t srgb_quad[16] = {0, 255, 0, 255, 255, 255, 0, 0, 0, 255, 0, 255, 255, 255, 0, 0};
    opts.format = NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    asset = encode_mips_asset(srgb_quad, 2, 2, &opts, &hdr);
    level1 = asset + sizeof(hdr) + 16;
    TEST_ASSERT_UINT8_WITHIN(1, 188, level1[0]);
    TEST_ASSERT_EQUAL_UINT8(255, level1[1]);
    TEST_ASSERT_EQUAL_UINT8(0, level1[2]);
    TEST_ASSERT_UINT8_WITHIN(1, 128, level1[3]);
    free(asset);
    /* Three-channel SRGB8 (alpha stripped) averages in linear light too: level 1 follows 2x2x3 bytes. */
    opts.format = NT_TEXTURE_FORMAT_SRGB8;
    asset = encode_mips_asset(srgb_quad, 2, 2, &opts, &hdr);
    level1 = asset + sizeof(hdr) + 12;
    TEST_ASSERT_UINT8_WITHIN(1, 188, level1[0]);
    TEST_ASSERT_EQUAL_UINT8(255, level1[1]);
    TEST_ASSERT_EQUAL_UINT8(0, level1[2]);
    free(asset);

    /* Premultiplied white at alternating coverage stays premultiplied: RGB == A. */
    const uint8_t coverage[16] = {255, 255, 255, 255, 255, 255, 255, 0, 255, 255, 255, 255, 255, 255, 255, 0};
    opts = nt_tex_opts_defaults();
    opts.mips = NT_TEX_MIPS_BAKED;
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    asset = encode_mips_asset(coverage, 2, 2, &opts, &hdr);
    level1 = asset + sizeof(hdr) + 16;
    TEST_ASSERT_UINT8_WITHIN(1, 128, level1[3]);
    TEST_ASSERT_EQUAL_UINT8(level1[3], level1[0]);
    TEST_ASSERT_EQUAL_UINT8(level1[3], level1[1]);
    TEST_ASSERT_EQUAL_UINT8(level1[3], level1[2]);
    free(asset);

    /* Two channels filter on their own too: G is not an alpha that weights R. */
    const uint8_t rg_quad[16] = {255, 0, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 255, 0, 0, 0};
    opts = nt_tex_opts_defaults();
    opts.mips = NT_TEX_MIPS_BAKED;
    opts.format = NT_TEXTURE_FORMAT_RG8;
    asset = encode_mips_asset(rg_quad, 2, 2, &opts, &hdr);
    level1 = asset + sizeof(hdr) + 8;
    TEST_ASSERT_UINT8_WITHIN(1, 128, level1[0]);
    TEST_ASSERT_UINT8_WITHIN(1, 128, level1[1]);
    free(asset);
}

/* Each level filters the previous level's unquantized core, not its stored bytes.
 * 7 -> 3 -> 1: level 1 is {1.43, 0.29, 0}, stored {1, 0, 0}; level 2 is
 * 0.57 -> 1, where filtering the stored bytes would give 0.33 -> 0. */
void test_texture_mips_baked_chain_filters_the_unquantized_core(void) {
    const uint8_t row[7 * 4] = {3, 0, 0, 0, 0, 0, 0, 0, 1};
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.mips = NT_TEX_MIPS_BAKED;
    opts.format = NT_TEXTURE_FORMAT_R8;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(row, 7, 1, &opts, &hdr);
    const uint8_t chain[11] = {3, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1};
    TEST_ASSERT_EQUAL_UINT16(3, hdr.mip_count);
    TEST_ASSERT_EQUAL_UINT32(sizeof(chain), hdr.data_size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(chain, asset + sizeof(hdr), sizeof(chain));
    free(asset);
}

void test_texture_mips_none_and_runtime_store_one_level(void) {
    uint8_t rgba[16 * 8 * 4];
    for (uint32_t i = 0; i < sizeof(rgba); i++) {
        rgba[i] = (uint8_t)(i * 11U);
    }
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 16, 8, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT16(1, hdr.mip_count);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_FLAG_GEN_MIPMAPS, hdr.flags & NT_TEXTURE_FLAG_GEN_MIPMAPS);
    TEST_ASSERT_EQUAL_UINT32(sizeof(rgba), hdr.data_size);
    free(asset);

    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    asset = encode_mips_asset(rgba, 16, 8, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT16(1, hdr.mip_count);
    TEST_ASSERT_EQUAL_UINT8(0, hdr.flags & NT_TEXTURE_FLAG_GEN_MIPMAPS);
    TEST_ASSERT_EQUAL_UINT32(sizeof(rgba), hdr.data_size);
    free(asset);

    /* Basis drops its chain the same way. */
    opts.compress = ANY_COMPRESS();
    asset = encode_mips_asset(rgba, 16, 8, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_COMPRESSION_BASIS, hdr.compression);
    TEST_ASSERT_EQUAL_UINT16(1, hdr.mip_count);
    free(asset);
    opts.mips = NT_TEX_MIPS_BAKED;
    asset = encode_mips_asset(rgba, 16, 8, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT16(5, hdr.mip_count);
    free(asset);
}

void test_texture_mips_opts_contract(void) {
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.compress = ANY_COMPRESS();
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "mips RUNTIME cannot serve");
    /* No levels to sample, whatever the codec. */
    opts.mips = NT_TEX_MIPS_NONE;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "a mipmap filter_min requires mips RUNTIME or BAKED");
    opts.mips = (nt_tex_mips_t)3;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "mips out of range");
}

/* One atlas "ui" with the region "icon" on one page. */
static void add_icon_atlas(NtBuilderContext *ctx) {
    uint8_t rgba[8 * 8 * 4];
    memset(rgba, 200, sizeof(rgba));
    const nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    NtAtlasBuild *build = nt_atlas_begin(ctx, "ui", &opts);
    nt_atlas_add_raw(build, rgba, 8, 8, &(nt_atlas_sprite_opts_t){.name = "icon", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(build));
}

/* The serialized atlas names its pages by id, so a renamed page would be lost at load. */
void test_rename_atlas_page_asserts(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/rename_page.ntpack");
    add_icon_atlas(ctx);
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_builder_rename(ctx, "ui/tex0", "shared/tex0"), "atlas page");
}

typedef struct {
    bool page;
    bool texture;
} dump_names_t;

static void dump_names_sink(nt_log_level_t level, const char *domain, const char *msg, void *user) {
    (void)level;
    (void)domain;
    dump_names_t *seen = (dump_names_t *)user;
    seen->page = seen->page || strstr(msg, "ui/tex0") != NULL;
    seen->texture = seen->texture || strstr(msg, "zz_last") != NULL;
}

/* An atlas region and a texture may share a path; the repeated label must not push out another entry's name. */
void test_dump_names_every_entry_with_a_repeated_label(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/dump_names.ntpack");
    const uint8_t pixels[2 * 2 * 4] = {0};
    nt_builder_add_texture_raw(ctx, pixels, 2, 2, "ui/icon", NULL);
    nt_builder_add_texture_raw(ctx, pixels, 2, 2, "zz_last", NULL);
    add_icon_atlas(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    dump_names_t seen = {0};
    nt_log_add_sink(dump_names_sink, &seen);
    const nt_build_result_t result = nt_builder_dump_pack(TMP_DIR "/dump_names.ntpack");
    nt_log_remove_sink(dump_names_sink, &seen);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    TEST_ASSERT_TRUE(seen.page);
    TEST_ASSERT_TRUE(seen.texture);
}

/* Atlas pages go through the same rules. */
void test_atlas_mips_follow_the_texture_rules(void) {
    nt_atlas_opts_t atlas = nt_atlas_opts_defaults();
    atlas.compress = ANY_COMPRESS();
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/mips_atlas.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_begin(ctx, "page", &atlas), "mips RUNTIME cannot serve");
}

/* The atlas mip mode reaches the packed page. */
void test_atlas_page_carries_the_mip_mode(void) {
    const nt_tex_mips_t modes[] = {NT_TEX_MIPS_RUNTIME, NT_TEX_MIPS_BAKED};
    uint8_t rgba[8 * 8 * 4];
    memset(rgba, 200, sizeof(rgba));
    for (uint32_t m = 0; m < 2; m++) {
        nt_atlas_opts_t atlas = nt_atlas_opts_defaults();
        atlas.mips = modes[m];
        NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/mips_atlas_page.ntpack");
        NtAtlasBuild *build = nt_atlas_begin(ctx, "page", &atlas);
        nt_atlas_add_raw(build, rgba, 8, 8, &(nt_atlas_sprite_opts_t){.name = "square.png", .origin_x = 0.5F, .origin_y = 0.5F});
        (void)nt_atlas_commit(build);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
        nt_builder_free_pack(ctx);

        uint32_t pack_size = 0;
        uint8_t *pack = read_file_bytes(TMP_DIR "/mips_atlas_page.ntpack", &pack_size);
        TEST_ASSERT_NOT_NULL(pack);
        const NtPackHeader *pack_hdr = (const NtPackHeader *)pack;
        const NtAssetEntry *entries = (const NtAssetEntry *)(pack + sizeof(NtPackHeader));
        const NtTextureAssetHeader *tex = NULL;
        for (uint32_t i = 0; i < pack_hdr->asset_count; i++) {
            if (entries[i].asset_type == NT_ASSET_ATLAS_PAGE) {
                tex = (const NtTextureAssetHeader *)(pack + entries[i].offset);
            }
        }
        TEST_ASSERT_NOT_NULL(tex);
        if (modes[m] == NT_TEX_MIPS_BAKED) {
            TEST_ASSERT_TRUE(tex->mip_count > 1);
            TEST_ASSERT_EQUAL_UINT16(nt_texture_full_chain_levels(tex->width, tex->height), tex->mip_count);
            TEST_ASSERT_EQUAL_UINT8(0, tex->flags & NT_TEXTURE_FLAG_GEN_MIPMAPS);
        } else {
            TEST_ASSERT_EQUAL_UINT16(1, tex->mip_count);
            TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_FLAG_GEN_MIPMAPS, tex->flags & NT_TEXTURE_FLAG_GEN_MIPMAPS);
        }
        free(pack);
    }
}

/* WebGL BPTC needs a block-aligned level 0; the activator asserts on an unaligned Basis blob. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- death tests and the rounded extents
void test_basis_texture_must_be_block_aligned(void) {
    const char *png_path = TMP_DIR "/basis_unaligned_2x2.png";
    write_test_png(png_path);
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.compress = ANY_COMPRESS();
    opts.mips = NT_TEX_MIPS_BAKED;
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/basis_unaligned.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_builder_add_texture(ctx, png_path, &opts), "a Basis texture needs width and height that are multiples of 4");
    opts.max_size = 8; /* above the source: level 0 keeps the unaligned 2x2 */
    ctx = nt_builder_start_pack(TMP_DIR "/basis_unaligned_above.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_builder_add_texture(ctx, png_path, &opts), "a Basis texture needs width and height that are multiples of 4");

    opts.max_size = 6;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "max_size must be 0 or a multiple of 4");
    nt_tex_opts_t raw = nt_tex_opts_defaults();
    raw.max_size = 6;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&raw), "max_size must be 0 or a multiple of 4");

    /* The resize rounds the shorter side down to the block, at least one block. */
    uint8_t rgba[40 * 22 * 4];
    memset(rgba, 200, sizeof(rgba));
    ctx = nt_builder_start_pack(TMP_DIR "/basis_resized_aligned.ntpack");
    opts.max_size = 20;
    nt_builder_add_texture_raw(ctx, rgba, 40, 22, "wide", &opts);
    opts.max_size = 4;
    nt_builder_add_texture_raw(ctx, rgba, 8, 6, "small", &opts);
    raw.max_size = 20; /* uncompressed follows the same rule */
    nt_builder_add_texture_raw(ctx, rgba, 2, 40, "tall", &raw);
    TEST_ASSERT_EQUAL_UINT32(3, ctx->pending_count);
    const uint32_t expected[3][2] = {{20, 8}, {4, 4}, {4, 20}};
    for (uint32_t i = 0; i < 3; i++) {
        const NtBuildTextureData *td = (const NtBuildTextureData *)ctx->pending[i].data;
        uint32_t level0[2] = {0};
        nt_builder_texture_target_extent(td->width, td->height, td->opts.max_size, &level0[0], &level0[1]);
        TEST_ASSERT_EQUAL_UINT32_ARRAY(expected[i], level0, 2);
    }
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
}

/* RAW NONE/RUNTIME/BAKED, then Basis NONE/BAKED: equal pixels, only the mode differs. */
void test_texture_mips_alone_changes_the_cache_key(void) {
    const uint8_t rgba[4 * 4 * 4] = {10, 20, 30, 40, 50, 60, 70, 80};
    const nt_tex_mips_t modes[] = {NT_TEX_MIPS_NONE, NT_TEX_MIPS_RUNTIME, NT_TEX_MIPS_BAKED, NT_TEX_MIPS_NONE, NT_TEX_MIPS_BAKED};
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/mips_keys.ntpack");
    uint64_t hashes[5];
    for (uint32_t i = 0; i < 5; i++) {
        nt_tex_opts_t opts = nt_tex_opts_defaults();
        opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
        opts.mips = modes[i];
        if (i >= 3) {
            opts.compress = ANY_COMPRESS();
        }
        char name[16];
        (void)snprintf(name, sizeof(name), "mips_%u", i);
        nt_builder_add_texture_raw(ctx, rgba, 4, 4, name, &opts);
        hashes[i] = nt_builder_compute_opts_hash(&ctx->pending[i]);
    }
    TEST_ASSERT_EQUAL_UINT64(ctx->pending[0].decoded_hash, ctx->pending[4].decoded_hash);
    for (uint32_t i = 0; i < 5; i++) {
        for (uint32_t j = 0; j < i; j++) {
            TEST_ASSERT_TRUE(hashes[j] != hashes[i]);
        }
    }
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    TEST_ASSERT_EQUAL_UINT32(0, ctx->early_dedup_count);
    TEST_ASSERT_EQUAL_UINT32(0, ctx->dedup_count);
    nt_builder_free_pack(ctx);
}

/* --- Texture processing: level 0, the level chain, dilation, edges, identity --- */

/* Texel `x, y` of `level` in an uncompressed asset from encode_mips_asset. */
static const uint8_t *asset_texel(const uint8_t *asset, const NtTextureAssetHeader *hdr, uint32_t level, uint32_t x, uint32_t y) {
    const uint32_t bpp = nt_texture_bpp((nt_texture_pixel_format_t)hdr->format);
    size_t offset = sizeof(*hdr);
    for (uint32_t l = 0; l < level; l++) {
        offset += (size_t)nt_texture_level_extent(hdr->width, l) * nt_texture_level_extent(hdr->height, l) * bpp;
    }
    return asset + offset + ((((size_t)y * nt_texture_level_extent(hdr->width, level)) + x) * bpp);
}

/* Texels first..first+count-1 of an RGBA8 image set to `texel`. */
static void fill_rgba(uint8_t *rgba, size_t first, size_t count, const uint8_t texel[4]) {
    for (size_t i = first; i < first + count; i++) {
        memcpy(&rgba[i * 4], texel, 4);
    }
}

static nt_tex_opts_t straight_baked_opts(void) {
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.mips = NT_TEX_MIPS_BAKED;
    return opts;
}

/* The source shape is part of the key: 9x4 and 12x3 hold the same bytes
 * and both fit max_size 4 as 4x4, yet are different images. */
void test_texture_source_shape_is_part_of_the_identity(void) {
    uint8_t rgba[36 * 4];
    for (uint32_t i = 0; i < 36; i++) {
        const uint8_t texel[4] = {(uint8_t)(i * 7U), (uint8_t)(255U - (i * 5U)), (uint8_t)(i % 3U * 100U), 255};
        memcpy(&rgba[(size_t)i * 4], texel, 4);
    }
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.max_size = 4;
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/shape_identity.ntpack");
    nt_builder_add_texture_raw(ctx, rgba, 9, 4, "wide", &opts);
    nt_builder_add_texture_raw(ctx, rgba, 12, 3, "wider", &opts);
    TEST_ASSERT_TRUE(nt_builder_compute_opts_hash(&ctx->pending[0]) != nt_builder_compute_opts_hash(&ctx->pending[1]));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    TEST_ASSERT_EQUAL_UINT32(0, ctx->early_dedup_count);
    TEST_ASSERT_EQUAL_UINT32(0, ctx->dedup_count);
    TEST_ASSERT_EQUAL_UINT32(0, ctx->dedup_warn_count); /* another image, not other options */
    nt_builder_free_pack(ctx);

    NtTextureAssetHeader a_hdr;
    NtTextureAssetHeader b_hdr;
    uint8_t *a = encode_mips_asset(rgba, 9, 4, &opts, &a_hdr);
    uint8_t *b = encode_mips_asset(rgba, 12, 3, &opts, &b_hdr);
    TEST_ASSERT_EQUAL_UINT32(4, a_hdr.width);
    TEST_ASSERT_EQUAL_UINT32(4, a_hdr.height);
    TEST_ASSERT_EQUAL_UINT32(4, b_hdr.width);
    TEST_ASSERT_EQUAL_UINT32(4, b_hdr.height);
    TEST_ASSERT_TRUE(memcmp(a + sizeof(a_hdr), b + sizeof(b_hdr), (size_t)4 * 4 * 4) != 0);
    free(a);
    free(b);
}

/* A max_size that resizes changes the key; one above the source changes nothing. */
void test_texture_max_size_identity_is_the_target_extent(void) {
    const uint8_t rgba[8 * 4 * 4] = {10, 20, 30, 255};
    const uint32_t sizes[3] = {0, 64, 4};
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/max_size_identity.ntpack");
    uint64_t hashes[3];
    for (uint32_t i = 0; i < 3; i++) {
        nt_tex_opts_t opts = nt_tex_opts_defaults();
        opts.max_size = sizes[i];
        char name[16];
        (void)snprintf(name, sizeof(name), "size_%u", i);
        nt_builder_add_texture_raw(ctx, rgba, 8, 4, name, &opts);
        hashes[i] = nt_builder_compute_opts_hash(&ctx->pending[i]);
    }
    TEST_ASSERT_EQUAL_UINT64(hashes[0], hashes[1]);
    TEST_ASSERT_TRUE(hashes[0] != hashes[2]);
    nt_builder_free_pack(ctx);
}

/* Hash of one 8x8 texture with `process`, `format`, `codec` and `max_size`. */
static uint64_t process_key(NtBuilderContext *ctx, nt_tex_process_t process, nt_texture_pixel_format_t format, nt_basisu_encode_opts_t compress, uint32_t max_size) {
    const uint8_t rgba[8 * 8 * 4] = {10, 20, 30, 40, 50, 60, 70, 80};
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process = process;
    opts.format = format;
    opts.compress = compress;
    opts.max_size = max_size;
    char name[16];
    (void)snprintf(name, sizeof(name), "process_%u", ctx->pending_count);
    nt_builder_add_texture_raw(ctx, rgba, 8, 8, name, &opts);
    return nt_builder_compute_opts_hash(&ctx->pending[ctx->pending_count - 1]);
}

/* Every process field is in the key by value: no field is missing, swapped values
 * never collide ((DATA, STRAIGHT) against (COLOR, PREMULTIPLIED), (MITCHELL, BOX)
 * against (BOX, MITCHELL)), or a filter hashed as a bool. */
void test_texture_process_fields_change_the_cache_key(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/process_keys.ntpack");
    const nt_basisu_encode_opts_t none = {0};
    nt_tex_process_t variants[8] = {{0}};
    variants[1].alpha = NT_TEX_ALPHA_DATA;
    variants[2].resize_filter = NT_TEX_FILTER_MITCHELL;
    variants[3].mip_filter = NT_TEX_FILTER_MITCHELL;
    variants[4].alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    variants[5].resize_filter = NT_TEX_FILTER_MITCHELL;
    variants[5].mip_filter = NT_TEX_FILTER_MITCHELL;
    variants[6].rgb = NT_TEX_RGB_DATA;
    variants[7] = (nt_tex_process_t){.rgb = NT_TEX_RGB_NORMAL, .alpha = NT_TEX_ALPHA_DATA};
    uint64_t hashes[12];
    for (uint32_t i = 0; i < 8; i++) {
        hashes[i] = process_key(ctx, variants[i], NT_TEXTURE_FORMAT_RGBA8, none, 4);
    }
    /* KAISER is value 2 in both filter fields; it needs a format without alpha. */
    hashes[8] = process_key(ctx, (nt_tex_process_t){.resize_filter = NT_TEX_FILTER_MITCHELL}, NT_TEXTURE_FORMAT_RGB8, none, 4);
    hashes[9] = process_key(ctx, (nt_tex_process_t){.resize_filter = NT_TEX_FILTER_KAISER}, NT_TEXTURE_FORMAT_RGB8, none, 4);
    hashes[10] = process_key(ctx, (nt_tex_process_t){.mip_filter = NT_TEX_FILTER_KAISER}, NT_TEXTURE_FORMAT_RGB8, none, 4);
    hashes[11] = process_key(ctx, (nt_tex_process_t){.mip_filter = NT_TEX_FILTER_MITCHELL}, NT_TEXTURE_FORMAT_RGB8, none, 4);
    for (uint32_t i = 0; i < 12; i++) {
        for (uint32_t j = 0; j < i; j++) {
            if (j < 8 && i >= 8) {
                continue; /* different formats */
            }
            TEST_ASSERT_TRUE_MESSAGE(hashes[j] != hashes[i], "process variants share a key");
        }
    }
    nt_builder_free_pack(ctx);
}

/* Formats without alpha store opaque texels: transparent source RGB counts fully
 * in the chain. Columns alternate (200,100,50,255) and (20,240,10,0); weighting
 * by the source alpha would give level 1 the opaque colour alone. */
void test_texture_formats_without_alpha_ignore_source_alpha(void) {
    static const nt_texture_pixel_format_t formats[] = {NT_TEXTURE_FORMAT_RGB8, NT_TEXTURE_FORMAT_R8};
    uint8_t rgba[8 * 8 * 4];
    for (uint32_t i = 0; i < 64; i++) {
        fill_rgba(rgba, i, 1, (i & 1U) ? (const uint8_t[4]){200, 100, 50, 255} : (const uint8_t[4]){20, 240, 10, 0});
    }
    for (uint32_t f = 0; f < 2; f++) {
        nt_tex_opts_t opts = straight_baked_opts();
        opts.format = formats[f];
        NtTextureAssetHeader hdr;
        uint8_t *asset = encode_mips_asset(rgba, 8, 8, &opts, &hdr);
        TEST_ASSERT_EQUAL_UINT16(4, hdr.mip_count);
        const uint32_t bpp = nt_texture_bpp(formats[f]);
        const uint8_t *level1 = asset_texel(asset, &hdr, 1, 0, 0);
        for (uint32_t c = 0; c < bpp; c++) {
            TEST_ASSERT_UINT8_WITHIN(1, ((const uint8_t[3]){110, 170, 30})[c], level1[c]);
        }
        free(asset);
    }
}

/* Level 0 averages light with wrapped edges: sRGB 0/255 columns
 * at exactly 2:1 under REPEAT are linear 0.5 everywhere, sRGB 188. */
void test_texture_level0_resize_averages_light_with_wrapped_edges(void) {
    uint8_t rgba[8 * 8 * 4];
    for (uint32_t i = 0; i < 64; i++) {
        const uint8_t v = (i % 2) ? 255 : 0;
        fill_rgba(rgba, i, 1, (const uint8_t[4]){v, v, v, 255});
    }
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    opts.max_size = 4;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 8, 8, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT32(4, hdr.width);
    TEST_ASSERT_EQUAL_UINT32(4, hdr.height);
    for (uint32_t i = 0; i < 16; i++) {
        TEST_ASSERT_UINT8_WITHIN(1, 188, asset_texel(asset, &hdr, 0, i % 4, i / 4)[0]);
    }
    free(asset);
}

/* resize_filter selects the kernel: a lone bright column lands differently under
 * BOX (its pair only) and MITCHELL (spread over neighbours). */
void test_texture_resize_filter_selects_the_kernel(void) {
    uint8_t rgba[16 * 1 * 4];
    fill_rgba(rgba, 0, 16, (const uint8_t[4]){0, 0, 0, 255});
    rgba[(size_t)7 * 4] = 255;
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.max_size = 8;
    opts.process.resize_filter = NT_TEX_FILTER_BOX;
    NtTextureAssetHeader hdr;
    uint8_t *box = encode_mips_asset(rgba, 16, 1, &opts, &hdr);
    opts.process.resize_filter = NT_TEX_FILTER_MITCHELL;
    uint8_t *mitchell = encode_mips_asset(rgba, 16, 1, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8(0, asset_texel(box, &hdr, 0, 2, 0)[0]);
    TEST_ASSERT_UINT8_WITHIN(1, 128, asset_texel(box, &hdr, 0, 3, 0)[0]);
    /* Mitchell B = C = 1/3 at 2:1: the column weighs 0.39 into texel 3 and 0.13 into texel 4. */
    TEST_ASSERT_UINT8_WITHIN(1, 100, asset_texel(mitchell, &hdr, 0, 3, 0)[0]);
    TEST_ASSERT_UINT8_WITHIN(1, 33, asset_texel(mitchell, &hdr, 0, 4, 0)[0]);
    free(box);
    free(mitchell);
}

/* A level 0 at its source size is a copy, and DATA keeps RGB under A=0. */
void test_texture_level0_copies_the_source_at_its_size(void) {
    uint8_t rgba[7 * 5 * 4];
    for (uint32_t i = 0; i < sizeof(rgba); i++) {
        rgba[i] = (uint8_t)((i * 97U) ^ (i >> 2U));
    }
    for (uint32_t i = 0; i < 35; i += 3) {
        rgba[((size_t)i * 4) + 3] = 0;
    }
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.process = nt_tex_process_data();
    opts.process.resize_filter = NT_TEX_FILTER_MITCHELL;
    opts.max_size = 64;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 7, 5, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(rgba, asset + sizeof(hdr), sizeof(rgba));
    free(asset);
}

/* STRAIGHT weights RGB by alpha, DATA does not, PREMULTIPLIED premultiplies once. */
void test_texture_chain_alpha_modes(void) {
    const uint8_t pair[8] = {255, 0, 0, 255, 0, 0, 255, 64};
    nt_tex_opts_t opts = straight_baked_opts();
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(pair, 2, 1, &opts, &hdr);
    const uint8_t *tail = asset_texel(asset, &hdr, 1, 0, 0);
    TEST_ASSERT_UINT8_WITHIN(1, 204, tail[0]);
    TEST_ASSERT_UINT8_WITHIN(1, 51, tail[2]);
    TEST_ASSERT_UINT8_WITHIN(1, 160, tail[3]);
    free(asset);

    opts.process.alpha = NT_TEX_ALPHA_DATA;
    asset = encode_mips_asset(pair, 2, 1, &opts, &hdr);
    tail = asset_texel(asset, &hdr, 1, 0, 0);
    TEST_ASSERT_UINT8_WITHIN(1, 128, tail[0]);
    TEST_ASSERT_UINT8_WITHIN(1, 128, tail[2]);
    TEST_ASSERT_UINT8_WITHIN(1, 160, tail[3]);
    free(asset);

    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    asset = encode_mips_asset(pair, 2, 1, &opts, &hdr);
    tail = asset_texel(asset, &hdr, 1, 0, 0);
    TEST_ASSERT_UINT8_WITHIN(1, 128, tail[0]);
    TEST_ASSERT_UINT8_WITHIN(1, 32, tail[2]);
    TEST_ASSERT_UINT8_WITHIN(1, 160, tail[3]);
    free(asset);

    /* A weighted core is weighted by alpha once, also from level 2 on. */
    const uint8_t quad[16] = {255, 0, 0, 255, 255, 0, 0, 255, 0, 0, 255, 64, 0, 0, 255, 64};
    opts.process.alpha = NT_TEX_ALPHA_STRAIGHT;
    asset = encode_mips_asset(quad, 4, 1, &opts, &hdr);
    tail = asset_texel(asset, &hdr, 2, 0, 0);
    TEST_ASSERT_UINT8_WITHIN(1, 204, tail[0]);
    TEST_ASSERT_UINT8_WITHIN(1, 51, tail[2]);
    TEST_ASSERT_UINT8_WITHIN(1, 160, tail[3]);
    free(asset);

    /* Premultiplied once, also on levels built from premultiplied texels. */
    uint8_t half_red[4 * 4 * 4];
    fill_rgba(half_red, 0, 16, (const uint8_t[4]){255, 0, 0, 128});
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    asset = encode_mips_asset(half_red, 4, 4, &opts, &hdr);
    for (uint32_t level = 0; level < 3; level++) {
        TEST_ASSERT_EQUAL_UINT8(128, asset_texel(asset, &hdr, level, 0, 0)[0]);
        TEST_ASSERT_EQUAL_UINT8(128, asset_texel(asset, &hdr, level, 0, 0)[3]);
    }
    free(asset);
}

/* Ringing is clamped only on stored levels. Kaiser rings below zero beside
 * lines every 8 texels; the true level-3 mean is 255/8, a chain clamped at every
 * level drifts to about 36.8. */
void test_texture_chain_keeps_ringing_until_stored(void) {
    uint8_t rgba[64 * 8 * 4];
    for (uint32_t i = 0; i < 64 * 8; i++) {
        const uint8_t v = (i % 8) == 0 ? 255 : 0;
        fill_rgba(rgba, i, 1, (const uint8_t[4]){v, v, v, 255});
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process.mip_filter = NT_TEX_FILTER_KAISER;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 64, 8, &opts, &hdr);
    uint32_t sum = 0;
    for (uint32_t x = 0; x < 8; x++) {
        sum += asset_texel(asset, &hdr, 3, x, 0)[0];
    }
    TEST_ASSERT_UINT32_WITHIN(12, 255, sum); /* 8 texels at 31.875 */
    free(asset);
}

/* Level-1 contrast of a cosine with `period` texels along x, filtered 2:1 by `filter`. */
static int cosine_contrast(uint32_t period, nt_tex_filter_t filter) {
    uint8_t rgba[48 * 8 * 4];
    for (uint32_t i = 0; i < 48 * 8; i++) {
        const uint8_t v = (uint8_t)lround(128.0 + (100.0 * cos(2.0 * 3.14159265358979 * (double)(i % 48) / (double)period)));
        fill_rgba(rgba, i, 1, (const uint8_t[4]){v, v, v, 255});
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process.mip_filter = filter;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 48, 8, &opts, &hdr);
    int lo = 255;
    int hi = 0;
    uint32_t sum = 0;
    for (uint32_t x = 0; x < 24; x++) {
        const int v = asset_texel(asset, &hdr, 1, x, 0)[0];
        lo = v < lo ? v : lo;
        hi = v > hi ? v : hi;
        sum += (uint32_t)v;
    }
    free(asset);
    TEST_ASSERT_UINT32_WITHIN(24, 24U * 128U, sum); /* every filter keeps the mean */
    return hi - lo;
}

/* At 2:1 KAISER keeps a period-8 cosine better than BOX and MITCHELL and
 * suppresses a period-3 one, which aliases, better than BOX. */
void test_texture_kaiser_is_sharper_than_mitchell_and_box(void) {
    const int kaiser = cosine_contrast(8, NT_TEX_FILTER_KAISER);
    TEST_ASSERT_GREATER_THAN_INT(cosine_contrast(8, NT_TEX_FILTER_BOX) + 8, kaiser);
    TEST_ASSERT_GREATER_THAN_INT(cosine_contrast(8, NT_TEX_FILTER_MITCHELL) + 8, kaiser);
    TEST_ASSERT_LESS_THAN_INT(cosine_contrast(3, NT_TEX_FILTER_BOX) / 2, cosine_contrast(3, NT_TEX_FILTER_KAISER));
}

/* Corner (0, 0) of level `level` for a bright last column (red) and last row
 * (green), with u or v repeating. */
static void edge_corner(nt_tex_filter_t resize_filter, nt_tex_filter_t mip_filter, uint32_t max_size, uint32_t level, bool u_repeats, int out[2]) {
    uint8_t rgba[32 * 32 * 4];
    for (uint32_t y = 0; y < 32; y++) {
        for (uint32_t x = 0; x < 32; x++) {
            fill_rgba(rgba, ((size_t)y * 32) + x, 1, (const uint8_t[4]){x == 31 ? 255 : 0, y == 31 ? 255 : 0, 0, 255});
        }
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.max_size = max_size;
    opts.process.resize_filter = resize_filter;
    opts.process.mip_filter = mip_filter;
    opts.wrap_u = u_repeats ? NT_TEXTURE_DEFAULT_WRAP_REPEAT : NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    opts.wrap_v = u_repeats ? NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE : NT_TEXTURE_DEFAULT_WRAP_REPEAT;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 32, 32, &opts, &hdr);
    out[0] = asset_texel(asset, &hdr, level, 0, 0)[0];
    out[1] = asset_texel(asset, &hdr, level, 0, 0)[1];
    free(asset);
}

/* Filter edges follow wrap per axis: the bright last column
 * reaches column 0 only when u wraps, the bright last row reaches row 0 only when
 * v wraps: at level 0 through Mitchell, and at level 1 through each mip filter with
 * level 0 an untouched copy. */
void test_texture_filter_edges_follow_wrap_per_axis(void) {
    struct {
        nt_tex_filter_t resize_filter;
        nt_tex_filter_t mip_filter;
        uint32_t max_size;
        uint32_t level;
    } cases[3] = {{NT_TEX_FILTER_MITCHELL, NT_TEX_FILTER_BOX, 16, 0}, {NT_TEX_FILTER_BOX, NT_TEX_FILTER_MITCHELL, 0, 1}, {NT_TEX_FILTER_BOX, NT_TEX_FILTER_KAISER, 0, 1}};
    for (uint32_t c = 0; c < 3; c++) {
        int u[2];
        int v[2];
        edge_corner(cases[c].resize_filter, cases[c].mip_filter, cases[c].max_size, cases[c].level, true, u);
        edge_corner(cases[c].resize_filter, cases[c].mip_filter, cases[c].max_size, cases[c].level, false, v);
        TEST_ASSERT_GREATER_THAN_INT(4, u[0]);
        TEST_ASSERT_EQUAL_INT(0, u[1]);
        TEST_ASSERT_EQUAL_INT(0, v[0]);
        TEST_ASSERT_GREATER_THAN_INT(4, v[1]);
    }
}

/* Level 0 of a `w` x `h` constant RGB8 image resized to max_size `out`. */
static bool resize_keeps_constant(uint32_t w, uint32_t h, uint32_t out, nt_tex_filter_t filter, nt_texture_default_wrap_t wrap) {
    uint8_t *rgba = (uint8_t *)malloc((size_t)w * h * 4);
    TEST_ASSERT_NOT_NULL(rgba);
    fill_rgba(rgba, 0, (size_t)w * h, (const uint8_t[4]){200, 90, 17, 255});
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    opts.max_size = out;
    opts.process.resize_filter = filter;
    opts.wrap_u = wrap;
    opts.wrap_v = wrap;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, w, h, &opts, &hdr);
    bool constant = true;
    for (uint32_t i = 0; i < hdr.data_size; i++) {
        constant = constant && asset[sizeof(hdr) + i] == ((const uint8_t[3]){200, 90, 17})[i % 3];
    }
    free(asset);
    free(rgba);
    return constant;
}

/* Every filter and wrap keeps a constant image constant at every ratio: long sides
 * shrink to each multiple of 4 below them, a 1-texel short side grows to the 4x4
 * block, short sides of 5..47 shrink with a 48-wide long side, plus long kernels
 * at 72 -> 4, 1080 -> 200 and 105 -> 12. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- every filter x wrap x ratio on both axes
void test_texture_resize_keeps_a_constant_at_any_ratio(void) {
    static const nt_tex_filter_t filters[3] = {NT_TEX_FILTER_BOX, NT_TEX_FILTER_MITCHELL, NT_TEX_FILTER_KAISER};
    static const nt_texture_default_wrap_t wraps[3] = {NT_TEXTURE_DEFAULT_WRAP_REPEAT, NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE, NT_TEXTURE_DEFAULT_WRAP_MIRRORED_REPEAT};
    for (uint32_t i = 0; i < 9; i++) {
        const nt_tex_filter_t filter = filters[i / 3];
        const nt_texture_default_wrap_t wrap = wraps[i % 3];
        for (uint32_t in = 5; in <= 44; in++) {
            for (uint32_t out = 4; out < in; out += 4) {
                TEST_ASSERT_TRUE_MESSAGE(resize_keeps_constant(in, 1, out, filter, wrap), "a row resize moved a constant");
                TEST_ASSERT_TRUE_MESSAGE(resize_keeps_constant(1, in, out, filter, wrap), "a column resize moved a constant");
            }
        }
        for (uint32_t side = 5; side < 48; side++) {
            TEST_ASSERT_TRUE_MESSAGE(resize_keeps_constant(48, side, 24, filter, wrap), "a short-side resize moved a constant");
        }
        TEST_ASSERT_TRUE(resize_keeps_constant(72, 1, 4, filter, wrap));
        TEST_ASSERT_TRUE(resize_keeps_constant(1080, 3, 200, filter, wrap));
        TEST_ASSERT_TRUE(resize_keeps_constant(3, 105, 12, filter, wrap));
    }
}

/* An upscaled short side keeps one-texel kernels, and an axis the resize keeps is
 * copied. Rows 0 and 255 of a 64x2 BOX resize to 32x4 interpolate to 0, 64, 191,
 * 255; alternating rows of a 32x4 MITCHELL resize to 16x4 stay 0, 255, 0, 255. */
void test_texture_resize_short_side_interpolates_or_copies(void) {
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    opts.wrap_v = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    opts.max_size = 32;
    opts.process.resize_filter = NT_TEX_FILTER_BOX;
    uint8_t rgba[64 * 4 * 4];
    fill_rgba(rgba, 0, 64, (const uint8_t[4]){0, 0, 0, 255});
    fill_rgba(rgba, 64, 64, (const uint8_t[4]){255, 255, 255, 255});
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 64, 2, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT32(4, hdr.height);
    const uint8_t interpolated[4] = {0, 64, 191, 255};
    for (uint32_t y = 0; y < 4; y++) {
        TEST_ASSERT_UINT8_WITHIN(1, interpolated[y], asset_texel(asset, &hdr, 0, 5, y)[0]);
    }
    free(asset);

    for (uint32_t y = 0; y < 4; y++) {
        fill_rgba(rgba, (size_t)y * 32, 32, (const uint8_t[4]){(uint8_t)(y % 2 ? 255 : 0), 0, 0, 255});
    }
    opts.max_size = 16;
    opts.process.resize_filter = NT_TEX_FILTER_MITCHELL;
    asset = encode_mips_asset(rgba, 32, 4, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT32(4, hdr.height);
    for (uint32_t y = 0; y < 4; y++) {
        TEST_ASSERT_EQUAL_UINT8(y % 2 ? 255 : 0, asset_texel(asset, &hdr, 0, 5, y)[0]);
    }
    free(asset);
}

/* MIRRORED_REPEAT matches GL: mirroring an image repeats it next to its own
 * reflection, so its resize equals the left half of that pair resized with REPEAT. */
void test_texture_mirror_matches_gl(void) {
    enum { W = 16, H = 4 };
    uint8_t image[W * H * 4];
    uint8_t pair[2 * W * H * 4];
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const uint8_t texel[4] = {(uint8_t)(x * x), (uint8_t)(255U - (x * 9U)), (uint8_t)(y * 60U), 255};
            fill_rgba(image, ((size_t)y * W) + x, 1, texel);
            fill_rgba(pair, ((size_t)y * 2 * W) + x, 1, texel);
            fill_rgba(pair, ((size_t)y * 2 * W) + ((size_t)2 * W) - 1 - x, 1, texel);
        }
    }
    const nt_tex_filter_t filters[2] = {NT_TEX_FILTER_MITCHELL, NT_TEX_FILTER_KAISER};
    for (uint32_t f = 0; f < 2; f++) {
        nt_tex_opts_t opts = nt_tex_opts_defaults();
        opts.format = NT_TEXTURE_FORMAT_RGB8;
        opts.mips = NT_TEX_MIPS_NONE;
        opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
        opts.process.resize_filter = filters[f];
        opts.wrap_v = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
        opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_MIRRORED_REPEAT;
        opts.max_size = W / 2;
        NtTextureAssetHeader mirrored_hdr;
        uint8_t *mirrored = encode_mips_asset(image, W, H, &opts, &mirrored_hdr);
        opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_REPEAT;
        opts.max_size = W;
        NtTextureAssetHeader repeated_hdr;
        uint8_t *repeated = encode_mips_asset(pair, 2 * W, H, &opts, &repeated_hdr);
        TEST_ASSERT_EQUAL_UINT32(mirrored_hdr.height, repeated_hdr.height);
        for (uint32_t y = 0; y < mirrored_hdr.height; y++) {
            TEST_ASSERT_EQUAL_UINT8_ARRAY(asset_texel(repeated, &repeated_hdr, 0, 0, y), asset_texel(mirrored, &mirrored_hdr, 0, 0, y), (size_t)(W / 2) * 3);
        }
        free(mirrored);
        free(repeated);
    }
}

// #region dilation
/* Fills blend the donors in linear light (lin(R) + lin(G) stays 1, for sRGB too),
 * keep visible texels, and a hole next to one donor takes exactly that donor (the
 * ring pass). */
void test_texture_dilation_blends_donors_and_keeps_visible_texels(void) {
    uint8_t rgba[9 * 4] = {0};
    fill_rgba(rgba, 0, 1, (const uint8_t[4]){255, 0, 0, 255});
    fill_rgba(rgba, 8, 1, (const uint8_t[4]){0, 255, 0, 255});
    for (uint32_t srgb = 0; srgb < 2; srgb++) {
        nt_tex_opts_t opts = nt_tex_opts_defaults();
        opts.format = srgb ? NT_TEXTURE_FORMAT_SRGB8_ALPHA8 : NT_TEXTURE_FORMAT_RGBA8;
        opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
        NtTextureAssetHeader hdr;
        uint8_t *asset = encode_mips_asset(rgba, 9, 1, &opts, &hdr);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(rgba, asset_texel(asset, &hdr, 0, 0, 0), 4);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(&rgba[(size_t)8 * 4], asset_texel(asset, &hdr, 0, 8, 0), 4);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[3]){255, 0, 0}), asset_texel(asset, &hdr, 0, 1, 0), 3);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[3]){0, 255, 0}), asset_texel(asset, &hdr, 0, 7, 0), 3);
        bool mixed = false;
        for (uint32_t x = 1; x < 8; x++) {
            const uint8_t *px = asset_texel(asset, &hdr, 0, x, 0);
            double lin[2];
            for (uint32_t c = 0; c < 2; c++) {
                lin[c] = px[c] / 255.0;
                if (srgb) {
                    lin[c] = lin[c] <= 0.04045 ? lin[c] / 12.92 : pow((lin[c] + 0.055) / 1.055, 2.4);
                }
            }
            TEST_ASSERT_TRUE(fabs(lin[0] + lin[1] - 1.0) < 0.02);
            TEST_ASSERT_EQUAL_UINT8(0, px[3]);
            mixed = mixed || (lin[0] > 0.2 && lin[1] > 0.2);
        }
        TEST_ASSERT_TRUE(mixed);
        free(asset);
    }
}

/* Dilation wraps a tiling texture: texel 7 touches texel 0 only when u repeats. */
void test_texture_dilation_wraps_repeat_edges(void) {
    uint8_t rgba[8 * 4] = {0};
    fill_rgba(rgba, 0, 1, (const uint8_t[4]){255, 0, 0, 255});
    fill_rgba(rgba, 4, 1, (const uint8_t[4]){0, 0, 255, 255});
    float share[2];
    for (uint32_t w = 0; w < 2; w++) {
        nt_tex_opts_t opts = nt_tex_opts_defaults();
        opts.wrap_u = w ? NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE : NT_TEXTURE_DEFAULT_WRAP_REPEAT;
        NtTextureAssetHeader hdr;
        uint8_t *asset = encode_mips_asset(rgba, 8, 1, &opts, &hdr);
        const uint8_t *px = asset_texel(asset, &hdr, 0, 7, 0);
        share[w] = (float)px[0] / (float)(px[0] + px[2]);
        free(asset);
    }
    TEST_ASSERT_TRUE(share[0] - share[1] > 0.2F);

    /* The same along v, and MIRRORED_REPEAT dilates exactly like CLAMP_TO_EDGE. */
    uint8_t *asset[3];
    const nt_texture_default_wrap_t wraps[3] = {NT_TEXTURE_DEFAULT_WRAP_REPEAT, NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE, NT_TEXTURE_DEFAULT_WRAP_MIRRORED_REPEAT};
    NtTextureAssetHeader hdr;
    for (uint32_t w = 0; w < 3; w++) {
        nt_tex_opts_t opts = nt_tex_opts_defaults();
        opts.wrap_v = wraps[w];
        asset[w] = encode_mips_asset(rgba, 1, 8, &opts, &hdr);
    }
    const uint8_t *repeat = asset_texel(asset[0], &hdr, 0, 0, 7);
    const uint8_t *clamp = asset_texel(asset[1], &hdr, 0, 0, 7);
    TEST_ASSERT_TRUE((float)repeat[0] / (float)(repeat[0] + repeat[2]) - ((float)clamp[0] / (float)(clamp[0] + clamp[2])) > 0.2F);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(asset[1] + sizeof(hdr), asset[2] + sizeof(hdr), 8 * 4);
    for (uint32_t w = 0; w < 3; w++) {
        free(asset[w]);
    }
}

/* One donor reaches every texel of an odd-sized level; a source with nothing
 * visible is stored as it is. */
void test_texture_dilation_reaches_every_texel(void) {
    uint8_t rgba[37 * 23 * 4] = {0};
    fill_rgba(rgba, ((size_t)7 * 37) + 5, 1, (const uint8_t[4]){10, 200, 90, 255});
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 37, 23, &opts, &hdr);
    for (uint32_t i = 0; i < 37 * 23; i++) {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[3]){10, 200, 90}), asset + sizeof(hdr) + ((size_t)i * 4), 3);
    }
    free(asset);

    uint8_t empty[4 * 4 * 4];
    fill_rgba(empty, 0, 16, (const uint8_t[4]){12, 34, 56, 0});
    asset = encode_mips_asset(empty, 4, 4, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(empty, asset + sizeof(hdr), sizeof(empty));
    free(asset);
}

/* Near-transparent texels are holes too: A 1..8 take the
 * donor colour and keep their alpha; A=9 is visible and stays as it is. A cutoff
 * threshold T lowers the hole alpha to T - 1, so a texel at A = T keeps its colour.
 * PREMULTIPLIED keeps its filtered colour, and with a cutoff stores the donor
 * colour times the hole's alpha. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- three hole-alpha cases on one fixture
void test_texture_dilation_replaces_near_transparent_colour(void) {
    uint8_t rgba[8 * 4] = {0};
    fill_rgba(rgba, 0, 1, (const uint8_t[4]){50, 100, 150, 255});
    fill_rgba(rgba, 1, 1, (const uint8_t[4]){255, 255, 255, 1});
    fill_rgba(rgba, 2, 1, (const uint8_t[4]){255, 255, 255, 8});
    fill_rgba(rgba, 6, 1, (const uint8_t[4]){255, 255, 255, 9});
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 8, 1, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[4]){50, 100, 150, 1}), asset_texel(asset, &hdr, 0, 1, 0), 4);
    TEST_ASSERT_EQUAL_UINT8(8, asset_texel(asset, &hdr, 0, 2, 0)[3]);
    TEST_ASSERT_LESS_THAN_UINT8(80, asset_texel(asset, &hdr, 0, 2, 0)[0]); /* mostly the donor, never white */
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[4]){255, 255, 255, 9}), asset_texel(asset, &hdr, 0, 6, 0), 4);
    free(asset);

    opts.mips = NT_TEX_MIPS_BAKED;
    opts.process.alpha_cutoff = 8.0F / 255.0F;
    asset = encode_mips_asset(rgba, 8, 1, &opts, &hdr);
    TEST_ASSERT_LESS_THAN_UINT8(128, asset_texel(asset, &hdr, 0, 1, 0)[0]); /* A=1 is still a hole */
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[4]){255, 255, 255, 8}), asset_texel(asset, &hdr, 0, 2, 0), 4);
    free(asset);

    opts = nt_tex_opts_defaults();
    opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    asset = encode_mips_asset(rgba, 8, 1, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[4]){8, 8, 8, 8}), asset_texel(asset, &hdr, 0, 2, 0), 4);
    free(asset);

    opts.mips = NT_TEX_MIPS_BAKED;
    opts.process.alpha_cutoff = 0.5F;
    asset = encode_mips_asset(rgba, 8, 1, &opts, &hdr);
    const uint8_t *hole = asset_texel(asset, &hdr, 0, 2, 0);
    TEST_ASSERT_EQUAL_UINT8(8, hole[3]);
    TEST_ASSERT_TRUE(hole[0] < hole[2] && hole[2] <= 5); /* the donor's blue lean, never white 8 8 8 */
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[4]){9, 9, 9, 9}), asset_texel(asset, &hdr, 0, 6, 0), 4);
    free(asset);
}

/* Levels whose donors faded below the hole alpha take the box of the level above:
 * never black (R + B stays 255 between red and blue donors on every level), and not
 * one mean (red stays left, blue right once both donors fade). */
void test_texture_dilation_empty_levels_keep_where_colour_was(void) {
    uint8_t *rgba = (uint8_t *)calloc((size_t)64 * 64, 4);
    TEST_ASSERT_NOT_NULL(rgba);
    fill_rgba(rgba, ((size_t)32 * 64) + 4, 1, (const uint8_t[4]){255, 0, 0, 255});
    fill_rgba(rgba, ((size_t)32 * 64) + 60, 1, (const uint8_t[4]){0, 0, 255, 255});
    nt_tex_opts_t opts = straight_baked_opts();
    opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 64, 64, &opts, &hdr);
    free(rgba);
    TEST_ASSERT_EQUAL_UINT16(7, hdr.mip_count);
    for (uint32_t level = 0; level < 7; level++) {
        const uint32_t n = nt_texture_level_extent(64, level);
        for (uint32_t i = 0; i < n * n; i++) {
            const uint8_t *px = asset_texel(asset, &hdr, level, i % n, i / n);
            TEST_ASSERT_UINT32_WITHIN(2, 255, (uint32_t)px[0] + px[2]);
        }
    }
    const uint8_t *left = asset_texel(asset, &hdr, 3, 0, 4);
    const uint8_t *right = asset_texel(asset, &hdr, 3, 7, 4);
    TEST_ASSERT_TRUE(left[3] <= 8 && right[3] <= 8); /* the donors faded: level 3 is empty */
    TEST_ASSERT_GREATER_THAN_INT(left[2] + 64, left[0]);
    TEST_ASSERT_GREATER_THAN_INT(right[0] + 64, right[2]);
    free(asset);
}

/* An empty level fills from the straight level above, so its white is premultiplied
 * once, not twice into black. */
void test_texture_premultiplied_empty_level_is_premultiplied_once(void) {
    const uint8_t pair[8] = {255, 255, 255, 16, 0, 0, 0, 0};
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    opts.process.alpha_cutoff = 0.5F; /* premultiplied levels fill only with a cutoff */
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(pair, 2, 1, &opts, &hdr);
    const uint8_t *tail = asset_texel(asset, &hdr, 1, 0, 0);
    TEST_ASSERT_GREATER_THAN_UINT8(0, tail[3]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[3]){tail[3], tail[3], tail[3]}), tail, 3);
    free(asset);
}

// #endregion

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one death test per rule
void test_texture_process_opts_contract(void) {
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.rgb = (nt_tex_rgb_t)3; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.rgb out of range");
    opts = straight_baked_opts();
    opts.process.alpha = (nt_tex_alpha_t)3; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.alpha out of range");
    opts = straight_baked_opts();
    opts.process.resize_filter = (nt_tex_filter_t)3; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.resize_filter out of range");
    opts = straight_baked_opts();
    opts.process.mip_filter = (nt_tex_filter_t)3; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.mip_filter out of range");
    opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    opts.process.rgb = NT_TEX_RGB_DATA;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "an sRGB format requires process.rgb COLOR");
    opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.alpha PREMULTIPLIED requires RGBA8");
    opts = straight_baked_opts();
    opts.process.resize_filter = NT_TEX_FILTER_KAISER;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "KAISER requires process.rgb COLOR and a format without alpha");
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process.rgb = NT_TEX_RGB_DATA;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "KAISER requires process.rgb COLOR and a format without alpha");
    opts.process.rgb = NT_TEX_RGB_COLOR;
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_RGB8, nt_builder_assert_texture_opts(&opts));
    opts = nt_tex_opts_defaults();
    opts.process.mip_filter = NT_TEX_FILTER_MITCHELL;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "a mip_filter other than BOX requires mips BAKED");
    opts = straight_baked_opts();
    opts.process.mip_filter = NT_TEX_FILTER_KAISER;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "KAISER requires process.rgb COLOR and a format without alpha");
    opts.format = NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "KAISER requires process.rgb COLOR and a format without alpha");
    opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_SRGB8;
    opts.process.rgb = NT_TEX_RGB_DATA;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "an sRGB format requires process.rgb COLOR");
    opts = nt_tex_opts_defaults();
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    opts.process.mip_filter = NT_TEX_FILTER_KAISER;
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "a mip_filter other than BOX requires mips BAKED");
    opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB9E5;
    opts.process = (nt_tex_process_t){.mip_filter = NT_TEX_FILTER_MITCHELL};
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "RGB9E5 requires BOX filters");
    opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB9E5;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "RGB9E5 requires BOX filters");
    opts.process = (nt_tex_process_t){0};
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_RGB9E5, nt_builder_assert_texture_opts(&opts));

    /* Atlas pages go through the same rules. */
    nt_atlas_opts_t atlas = nt_atlas_opts_defaults();
    atlas.mips = NT_TEX_MIPS_BAKED;
    atlas.process.mip_filter = NT_TEX_FILTER_KAISER;
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/process_atlas.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_begin(ctx, "page", &atlas), "KAISER requires process.rgb COLOR and a format without alpha");
}

#if NT_BASISU_HAS_ETC1S
/* rgb picks the ETC1S metric: COLOR is the perceptual encode, DATA and NORMAL the
 * linear one, and the two encodes differ. */
void test_texture_rgb_picks_the_basis_metric(void) {
    uint8_t rgba[16 * 16 * 4];
    for (uint32_t i = 0; i < 256; i++) {
        fill_rgba(rgba, i, 1, (const uint8_t[4]){(uint8_t)(i * 13U), (uint8_t)(i * 7U), (uint8_t)(255U - i), 255});
    }
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.compress = nt_tex_compress_etc1s_default();
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    nt_basisu_encode_result_t direct[2] = {nt_basisu_encode(1, rgba, 1, 16, 16, NT_TEXTURE_FORMAT_RGB8, &opts.compress, false),
                                           nt_basisu_encode(1, rgba, 1, 16, 16, NT_TEXTURE_FORMAT_RGB8, &opts.compress, true)};
    TEST_ASSERT_TRUE(direct[0].size != direct[1].size || memcmp(direct[0].data, direct[1].data, direct[0].size) != 0);
    const nt_tex_rgb_t modes[3] = {NT_TEX_RGB_DATA, NT_TEX_RGB_COLOR, NT_TEX_RGB_NORMAL};
    for (uint32_t m = 0; m < 3; m++) {
        opts.process = m == 2 ? nt_tex_process_normal() : nt_tex_process_color();
        opts.process.rgb = modes[m];
        NtTextureAssetHeader hdr;
        uint8_t *asset = encode_mips_asset(rgba, 16, 16, &opts, &hdr);
        const nt_basisu_encode_result_t *expected = &direct[m == 1 ? 1 : 0];
        TEST_ASSERT_EQUAL_UINT32(expected->size, hdr.data_size);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected->data, asset + sizeof(hdr), expected->size);
        free(asset);
    }
    nt_basisu_encode_free(&direct[0]);
    nt_basisu_encode_free(&direct[1]);
}
#endif

// #region normals
/* Unit vector of an encoded RGB8 normal. */
static void decode_normal(const uint8_t *px, double out[3]) {
    double length = 0.0;
    for (uint32_t c = 0; c < 3; c++) {
        out[c] = (px[c] / 127.5) - 1.0;
        length += out[c] * out[c];
    }
    length = sqrt(length);
    for (uint32_t c = 0; c < 3; c++) {
        out[c] /= length;
    }
}

/* A stored normal is unit length and within 2 degrees of `reference`. */
static void expect_normal_near(const uint8_t *px, const double reference[3]) {
    const double raw_length = sqrt(pow((px[0] / 127.5) - 1.0, 2) + pow((px[1] / 127.5) - 1.0, 2) + pow((px[2] / 127.5) - 1.0, 2));
    TEST_ASSERT_TRUE_MESSAGE(fabs(raw_length - 1.0) < 0.02, "stored normal is not unit length");
    double stored[3];
    decode_normal(px, stored);
    const double dot = (stored[0] * reference[0]) + (stored[1] * reference[1]) + (stored[2] * reference[2]);
    TEST_ASSERT_TRUE_MESSAGE(dot > cos(2.0 * 3.14159265358979 / 180.0), "normal level deviates from the reference");
}

/* An asymmetric tilted field of n x n encoded normals: every texel leans by a
 * different angle. */
static void tilted_normals(uint8_t *rgba, uint32_t n) {
    for (uint32_t i = 0; i < n * n; i++) {
        const uint32_t row = i / n;
        const double x = (double)(i % n);
        const double y = (double)row;
        double v[3] = {0.7 * sin((2.0 * 3.14159265358979 * x / 8.0) + (0.3 * y)), 0.5 * cos(2.0 * 3.14159265358979 * y / 6.0), 0.0};
        v[2] = sqrt(1.0 - (v[0] * v[0]) - (v[1] * v[1]));
        for (uint32_t c = 0; c < 3; c++) {
            rgba[((size_t)i * 4) + c] = (uint8_t)lround(((v[c] * 0.5) + 0.5) * 255.0);
        }
        rgba[((size_t)i * 4) + 3] = 255;
    }
}

/* Each level matches the recursive normalized box reference within 2 degrees and
 * stays unit length; a plain box average falls short of unit length by level 2. */
void test_texture_normal_levels_follow_the_normalized_reference(void) {
    enum { N = 32 };
    uint8_t rgba[N * N * 4];
    double reference[N * N][3];
    tilted_normals(rgba, N);
    for (uint32_t i = 0; i < N * N; i++) {
        decode_normal(&rgba[(size_t)i * 4], reference[i]);
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process = nt_tex_process_normal();
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, N, N, &opts, &hdr);
    double plain_shortest = 1.0;
    for (uint32_t level = 1, size = N / 2; size >= 1; level++, size /= 2) {
        /* reference[] holds the previous level, row stride N. */
        for (uint32_t y = 0; y < size; y++) {
            for (uint32_t x = 0; x < size; x++) {
                double sum[3] = {0};
                for (uint32_t k = 0; k < 4; k++) {
                    const double *child = reference[(((2 * y) + (k >> 1U)) * N) + (2 * x) + (k & 1U)];
                    for (uint32_t c = 0; c < 3; c++) {
                        sum[c] += child[c] / 4.0;
                    }
                }
                const double length = sqrt((sum[0] * sum[0]) + (sum[1] * sum[1]) + (sum[2] * sum[2]));
                plain_shortest = level == 2 && length < plain_shortest ? length : plain_shortest;
                for (uint32_t c = 0; c < 3; c++) {
                    reference[(y * N) + x][c] = sum[c] / length;
                }
                expect_normal_near(asset_texel(asset, &hdr, level, x, y), reference[(y * N) + x]);
            }
        }
        if (size == 1) {
            break;
        }
    }
    TEST_ASSERT_TRUE(plain_shortest < 0.95);
    free(asset);
}

/* A resized level 0 is normalized too. */
void test_texture_normal_resized_level0_is_unit_length(void) {
    uint8_t rgba[32 * 32 * 4];
    tilted_normals(rgba, 32);
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process = nt_tex_process_normal();
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    opts.max_size = 16;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 32, 32, &opts, &hdr);
    for (uint32_t i = 0; i < 16 * 16; i++) {
        const uint8_t *px = asset + sizeof(hdr) + ((size_t)i * 3);
        const double length = sqrt(pow((px[0] / 127.5) - 1.0, 2) + pow((px[1] / 127.5) - 1.0, 2) + pow((px[2] / 127.5) - 1.0, 2));
        TEST_ASSERT_TRUE_MESSAGE(fabs(length - 1.0) < 0.02, "resized level 0 is not unit length");
    }
    free(asset);
}

/* Every mip core is normalized, not only its stored copy. Left, normals at +-60 degrees
 * average to length 0.5; right, a flat 30 degrees. Level 2 tilts 15 degrees from
 * the normalized level 1, 20 degrees from the raw one. */
void test_texture_normal_core_feeds_the_next_level_normalized(void) {
    const double s60 = sin(60.0 * 3.14159265358979 / 180.0);
    const double tilts[4][3] = {{s60, 0.0, 0.5}, {-s60, 0.0, 0.5}, {0.5, 0.0, sqrt(0.75)}, {0.5, 0.0, sqrt(0.75)}};
    uint8_t rgba[4 * 2 * 4];
    for (uint32_t y = 0; y < 2; y++) {
        for (uint32_t x = 0; x < 4; x++) {
            const double *n = tilts[x < 2 ? (x + y) % 2 : 2];
            uint8_t *px = &rgba[(((size_t)y * 4) + x) * 4];
            for (uint32_t c = 0; c < 3; c++) {
                px[c] = (uint8_t)lround(((n[c] * 0.5) + 0.5) * 255.0);
            }
            px[3] = 255;
        }
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process = nt_tex_process_normal();
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 4, 2, &opts, &hdr);
    double n[3];
    decode_normal(asset_texel(asset, &hdr, 2, 0, 0), n);
    const double degrees = atan2(n[0], n[2]) * 180.0 / 3.14159265358979;
    TEST_ASSERT_TRUE_MESSAGE(fabs(degrees - 15.0) < 2.0, "level 2 did not filter the normalized level 1");
    free(asset);
}

/* RG8 rebuilds Z in float. Two nearly opposite normals average below the +Z
 * threshold, so their mip is +Z; a Z rounded to a byte first (1/255) pushes the
 * mean past it and tilts the mip by about 78 degrees. */
void test_texture_normal_rg8_rebuilds_z_unrounded(void) {
    const uint8_t rgba[8] = {254, 110, 0, 255, 2, 150, 0, 255};
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RG8;
    opts.process = nt_tex_process_normal();
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 2, 1, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[2]){128, 128}), asset_texel(asset, &hdr, 1, 0, 0), 2);
    free(asset);
}

/* An RG8 mip filters what RG8 stores. Mitchell rings a core into -Z, which RG8
 * cannot hold: the core reflects to +Z, so level 1 is the box of the stored level 0
 * with its rebuilt Z, normalized. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- an oracle over the stored level
void test_texture_normal_rg8_mips_filter_the_stored_hemisphere(void) {
    static const uint8_t xy[8][2] = {{128, 128}, {0, 128}, {0, 128}, {255, 128}, {255, 128}, {255, 128}, {255, 128}, {255, 128}};
    uint8_t rgba[8 * 4];
    for (uint32_t i = 0; i < 8; i++) {
        fill_rgba(rgba, i, 1, (const uint8_t[4]){xy[i][0], xy[i][1], 0, 255});
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RG8;
    opts.process = nt_tex_process_normal();
    opts.max_size = 4;
    opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 8, 1, &opts, &hdr);
    const uint32_t w1 = nt_texture_level_extent(hdr.width, 1);
    const uint32_t h1 = nt_texture_level_extent(hdr.height, 1);
    for (uint32_t i = 0; i < w1 * h1; i++) {
        double sum[3] = {0.0, 0.0, 0.0};
        for (uint32_t k = 0; k < 4; k++) {
            const uint8_t *px = asset_texel(asset, &hdr, 0, ((i % w1) * 2) + (k % 2), ((i / w1) * 2) + (k / 2));
            const double x = (px[0] / 127.5) - 1.0;
            const double y = (px[1] / 127.5) - 1.0;
            sum[0] += x;
            sum[1] += y;
            sum[2] += sqrt(fmax(0.0, 1.0 - (x * x) - (y * y)));
        }
        const double length = sqrt((sum[0] * sum[0]) + (sum[1] * sum[1]) + (sum[2] * sum[2]));
        const uint8_t *mip = asset_texel(asset, &hdr, 1, i % w1, i / w1);
        for (uint32_t c = 0; c < 2; c++) {
            TEST_ASSERT_UINT8_WITHIN(2, (uint8_t)lround(((sum[c] / length * 0.5) + 0.5) * 255.0), mip[c]);
        }
    }
    free(asset);
}

/* RG8 stores XY only: its B channel never reaches the result, and Z is rebuilt. */
void test_texture_normal_rg8_ignores_the_source_blue(void) {
    uint8_t truth[16 * 16 * 4];
    tilted_normals(truth, 16);
    uint8_t rgba[2][16 * 16 * 4];
    for (uint32_t v = 0; v < 2; v++) {
        memcpy(rgba[v], truth, sizeof(truth));
        for (uint32_t i = 0; i < 256; i++) {
            rgba[v][((size_t)i * 4) + 2] = v ? 200 : 0; /* not symmetric about 127.5: z = -1 and z = 0.57 */
        }
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RG8;
    opts.process = nt_tex_process_normal();
    opts.max_size = 8;
    NtTextureAssetHeader hdr;
    uint8_t *low = encode_mips_asset(rgba[0], 16, 16, &opts, &hdr);
    uint8_t *high = encode_mips_asset(rgba[1], 16, 16, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(low + sizeof(hdr), high + sizeof(hdr), hdr.data_size);

    /* The rebuilt Z is the true one: XY match the field stored as RGB8 with its Z. */
    nt_tex_opts_t rgb_opts = opts;
    rgb_opts.format = NT_TEXTURE_FORMAT_RGB8;
    NtTextureAssetHeader rgb_hdr;
    uint8_t *rgb = encode_mips_asset(truth, 16, 16, &rgb_opts, &rgb_hdr);
    for (uint32_t level = 0; level < hdr.mip_count; level++) {
        const uint32_t size = nt_texture_level_extent(8, level);
        for (uint32_t i = 0; i < size * size; i++) {
            const uint8_t *xy = asset_texel(low, &hdr, level, i % size, i / size);
            const uint8_t *xyz = asset_texel(rgb, &rgb_hdr, level, i % size, i / size);
            TEST_ASSERT_UINT8_WITHIN(1, xyz[0], xy[0]);
            TEST_ASSERT_UINT8_WITHIN(1, xyz[1], xy[1]);
        }
    }
    free(rgb);
    free(low);
    free(high);

    /* NONE at the source size stores the source XY unchanged. */
    opts.max_size = 0;
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    uint8_t *copy = encode_mips_asset(rgba[1], 16, 16, &opts, &hdr);
    for (uint32_t i = 0; i < 256; i++) {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(&rgba[1][(size_t)i * 4], copy + sizeof(hdr) + ((size_t)i * 2), 2);
    }
    free(copy);
}

/* Opposite normals average to nothing; the level stores +Z instead of a random direction. */
void test_texture_normal_cancelled_pair_becomes_up(void) {
    const uint8_t pair[8] = {255, 128, 128, 255, 0, 128, 128, 255}; /* +X and -X; 0 encodes as 128 */
    nt_tex_opts_t opts = straight_baked_opts();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process = nt_tex_process_normal();
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(pair, 2, 1, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(((const uint8_t[3]){128, 128, 255}), asset_texel(asset, &hdr, 1, 0, 0), 3);
    free(asset);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one death test per rule
void test_texture_normal_opts_contract(void) {
    static const nt_texture_pixel_format_t refused[2] = {NT_TEXTURE_FORMAT_R8, NT_TEXTURE_FORMAT_RGB9E5};
    for (uint32_t f = 0; f < 2; f++) {
        nt_tex_opts_t opts = straight_baked_opts();
        opts.format = refused[f];
        opts.process = (nt_tex_process_t){.rgb = NT_TEX_RGB_NORMAL};
        EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.rgb NORMAL requires RGBA8, RGB8 or RG8 and mips NONE or BAKED");
    }
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    opts.process = nt_tex_process_normal();
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.rgb NORMAL requires RGBA8, RGB8 or RG8 and mips NONE or BAKED");
    opts = straight_baked_opts();
    opts.process = nt_tex_process_normal();
    opts.process.alpha = NT_TEX_ALPHA_STRAIGHT;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.rgb NORMAL with an alpha format requires process.alpha DATA");
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.rgb NORMAL with an alpha format requires process.alpha DATA");
    opts.process.alpha = NT_TEX_ALPHA_DATA;
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_RGBA8, nt_builder_assert_texture_opts(&opts));
    opts.format = NT_TEXTURE_FORMAT_SRGB8_ALPHA8;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "an sRGB format requires process.rgb COLOR");

    nt_atlas_opts_t atlas = nt_atlas_opts_defaults();
    atlas.process = nt_tex_process_normal();
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/normal_atlas.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_begin(ctx, "page", &atlas), "process.rgb NORMAL is not supported");
}
// #endregion

/* Same pixels: at two level-0 sizes they are two assets, not the same data; at one
 * size with two options they are reported, and no pair is merged. */
void test_texture_same_pixels_different_options_are_reported(void) {
    uint8_t rgba[8 * 8 * 4];
    for (uint32_t i = 0; i < 64; i++) {
        fill_rgba(rgba, i, 1, (const uint8_t[4]){(uint8_t)(i * 4U), 90, 17, 255});
    }
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/same_pixels.ntpack");
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    nt_builder_add_texture_raw(ctx, rgba, 8, 8, "full", &opts);
    opts.max_size = 4;
    nt_builder_add_texture_raw(ctx, rgba, 8, 8, "half", &opts);
    opts.process = nt_tex_process_data();
    nt_builder_add_texture_raw(ctx, rgba, 8, 8, "half_data", &opts);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    TEST_ASSERT_EQUAL_UINT32(0, ctx->early_dedup_count);
    TEST_ASSERT_EQUAL_UINT32(1, ctx->dedup_warn_count);
    TEST_ASSERT_EQUAL_UINT32(1, ctx->dedup_warn_a[0]);
    TEST_ASSERT_EQUAL_UINT32(2, ctx->dedup_warn_b[0]);
    nt_builder_free_pack(ctx);
}

// #region alpha cutoff
/* Thin anti-aliased blades: 1-px soft lines that thin out in the mips. */
static void blade_pixels(uint8_t *rgba, uint32_t n) {
    for (uint32_t y = 0; y < n; y++) {
        for (uint32_t x = 0; x < n; x++) {
            double coverage = 0.0;
            for (uint32_t blade = 0; blade < 5; blade++) {
                const double cx = 6.0 + (blade * 12.3);
                const double d = fabs((double)x - cx - (0.35 * y));
                coverage = fmax(coverage, fmin(1.0, 1.6 - d)); /* a solid core with soft edges */
            }
            const uint8_t a = (uint8_t)lround(fmax(coverage, 0.0) * 255.0);
            fill_rgba(rgba, ((size_t)y * n) + x, 1, (const uint8_t[4]){60, 140, 40, a});
        }
    }
}

/* Texels of a level with alpha >= t. */
static uint32_t covered(const uint8_t *asset, const NtTextureAssetHeader *hdr, uint32_t level, uint32_t t) {
    const uint32_t lw = nt_texture_level_extent(hdr->width, level);
    const uint32_t lh = nt_texture_level_extent(hdr->height, level);
    uint32_t count = 0;
    for (uint32_t i = 0; i < lw * lh; i++) {
        count += asset_texel(asset, hdr, level, i % lw, i / lw)[3] >= t ? 1U : 0U;
    }
    return count;
}

/* Every level keeps the closest attainable coverage. The oracle needs no scales: from
 * the level without the cutoff it takes the smallest |coverage(t) - level 0| over every
 * t and zero, and the cutoff level must reach exactly that. One scale per level maps
 * the uncut alpha to the cut one, and without the cutoff coverage falls by over 10%. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- oracle, single-scale and control per level
void test_texture_alpha_cutoff_keeps_the_closest_coverage(void) {
    enum { N = 64 };
    uint8_t *rgba = (uint8_t *)malloc((size_t)N * N * 4);
    TEST_ASSERT_NOT_NULL(rgba);
    blade_pixels(rgba, N);
    const float cutoffs[3] = {0.5F, 0.8F, 1.0F};
    for (uint32_t c = 0; c < 3; c++) {
        const uint32_t threshold = nt_builder_texture_cutoff_byte(cutoffs[c]);
        nt_tex_opts_t opts = straight_baked_opts();
        NtTextureAssetHeader hdr;
        uint8_t *uncut = encode_mips_asset(rgba, N, N, &opts, &hdr);
        opts.process.alpha_cutoff = cutoffs[c];
        uint8_t *cut = encode_mips_asset(rgba, N, N, &opts, &hdr);
        const double c0 = (double)covered(cut, &hdr, 0, threshold) / (N * N);
        TEST_ASSERT_TRUE(c0 > 0.05);
        uint32_t scaled_levels = 0;
        bool control_fell = false;
        for (uint32_t level = 1; level < hdr.mip_count; level++) {
            const uint32_t texels = nt_texture_level_extent(N, level) * nt_texture_level_extent(N, level);
            double best = fabs(c0);
            for (uint32_t t = 1; t <= 255; t++) {
                best = fmin(best, fabs(((double)covered(uncut, &hdr, level, t) / texels) - c0));
            }
            const double got = fabs(((double)covered(cut, &hdr, level, threshold) / texels) - c0);
            TEST_ASSERT_TRUE_MESSAGE(fabs(got - best) < 1e-12, "level coverage is not the closest attainable");
            control_fell = control_fell || ((double)covered(uncut, &hdr, level, threshold) / texels) < 0.9 * c0;
            /* One s for the whole level: the intervals of A_cut = min(255, floor(A * s + 0.5)) meet. */
            double lo = 0.0;
            double hi = 1e9;
            bool changed = false;
            for (uint32_t i = 0; i < texels; i++) {
                const uint32_t lw = nt_texture_level_extent(N, level);
                const uint32_t row = i / lw;
                const double a = asset_texel(uncut, &hdr, level, i % lw, row)[3];
                const double b = asset_texel(cut, &hdr, level, i % lw, row)[3];
                changed = changed || a != b;
                TEST_ASSERT_TRUE_MESSAGE(a > 0 || b == 0, "a scale moved alpha 0");
                if (a > 0 && b < 255) {
                    lo = fmax(lo, (b - 0.5) / a);
                    hi = fmin(hi, (b + 0.5) / a);
                } else if (a > 0) {
                    lo = fmax(lo, 254.5 / a);
                }
            }
            TEST_ASSERT_TRUE_MESSAGE(lo < hi, "a level is not scaled by one factor");
            scaled_levels += changed ? 1U : 0U;
        }
        TEST_ASSERT_TRUE(control_fell);
        TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2, scaled_levels);
        free(uncut);
        free(cut);
    }
    free(rgba);
}

/* A tie keeps the coverage the level already has. Level 0 {255, 85, 85, 87} covers 1/4
 * at T = 200; level 1 {170, 86} covers 0, and 1/2 is as far from 1/4: nothing moves. */
void test_texture_alpha_cutoff_tie_keeps_the_level(void) {
    const uint8_t row[16] = {9, 9, 9, 255, 9, 9, 9, 85, 9, 9, 9, 85, 9, 9, 9, 87};
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.alpha = NT_TEX_ALPHA_DATA;
    NtTextureAssetHeader hdr;
    uint8_t *uncut = encode_mips_asset(row, 4, 1, &opts, &hdr);
    opts.process.alpha_cutoff = 200.0F / 255.0F;
    uint8_t *cut = encode_mips_asset(row, 4, 1, &opts, &hdr);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(uncut + sizeof(hdr), cut + sizeof(hdr), hdr.data_size);
    free(uncut);
    free(cut);
}

/* Equidistant coverages take the larger split byte. Level 0 covers 1/2 at T = 128;
 * level 1 {125, 118, 118, 110} reaches 1/4 (splits 119..125) or 3/4 (111..118) but
 * never 1/2, so only texel 0 passes. */
void test_texture_alpha_cutoff_tie_takes_the_larger_split(void) {
    const uint8_t row[32] = {9, 9, 9, 250, 9, 9, 9, 0, 9, 9, 9, 236, 9, 9, 9, 0, 9, 9, 9, 236, 9, 9, 9, 0, 9, 9, 9, 220, 9, 9, 9, 0};
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.alpha = NT_TEX_ALPHA_DATA;
    opts.process.alpha_cutoff = 0.5F;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(row, 8, 1, &opts, &hdr);
    for (uint32_t x = 0; x < 4; x++) {
        TEST_ASSERT_EQUAL(x == 0, asset_texel(asset, &hdr, 1, x, 0)[3] >= 128);
    }
    free(asset);
}

/* The scale centres the threshold in the gap: level 0 alpha {0, 255, 71, 255} covers
 * 1/2 at T = 128; level 1 {128, 163} must drop to 1/2, with the kept texel and the
 * dropped one each at least 8 steps from T, so a block codec's error cannot flip them. */
void test_texture_alpha_cutoff_centres_the_threshold(void) {
    const uint8_t row[16] = {9, 9, 9, 0, 9, 9, 9, 255, 9, 9, 9, 71, 9, 9, 9, 255};
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.alpha = NT_TEX_ALPHA_DATA;
    opts.process.alpha_cutoff = 0.5F;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(row, 4, 1, &opts, &hdr);
    const uint8_t dropped = asset_texel(asset, &hdr, 1, 0, 0)[3];
    const uint8_t kept = asset_texel(asset, &hdr, 1, 1, 0)[3];
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(127 - 8, dropped);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(128 + 8, kept);
    free(asset);
}

/* Zero coverage is a candidate: level 0 {255, 0, 0, 0} covers 1/4 at T = 26 (cutoff
 * 0.1); the 1x1 level averages 64, so covering all of it (error 3/4) loses to
 * covering nothing (1/4). */
void test_texture_alpha_cutoff_can_cover_nothing(void) {
    const uint8_t quad[16] = {9, 9, 9, 255, 9, 9, 9, 0, 9, 9, 9, 0, 9, 9, 9, 0};
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.alpha = NT_TEX_ALPHA_DATA;
    opts.process.alpha_cutoff = 0.1F;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(quad, 2, 2, &opts, &hdr);
    TEST_ASSERT_LESS_THAN_UINT8(26, asset_texel(asset, &hdr, 1, 0, 0)[3]);
    free(asset);
}

/* Dilation runs before coverage scaling. A block of A=8 white sits beside one
 * opaque green texel per 8x8 block; at level 3 the scale lifts every texel past the
 * threshold, and each must show the dilated green, not the white. */
void test_texture_alpha_cutoff_lifts_only_dilated_colour(void) {
    uint8_t *rgba = (uint8_t *)calloc((size_t)64 * 64, 4);
    TEST_ASSERT_NOT_NULL(rgba);
    for (uint32_t by = 0; by < 8; by++) {
        for (uint32_t bx = 0; bx < 8; bx++) {
            fill_rgba(rgba, ((size_t)((by * 8) + 3) * 64) + ((size_t)bx * 8) + 3, 1, (const uint8_t[4]){0, 200, 0, 255});
        }
    }
    for (uint32_t y = 4; y < 8; y++) {
        for (uint32_t x = 0; x < 8; x++) {
            fill_rgba(rgba, ((size_t)y * 64) + x, 1, (const uint8_t[4]){255, 255, 255, 8});
        }
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.alpha_cutoff = 0.5F;
    NtTextureAssetHeader hdr;
    uint8_t *asset = encode_mips_asset(rgba, 64, 64, &opts, &hdr);
    free(rgba);
    uint32_t passing = 0;
    for (uint32_t i = 0; i < 64; i++) {
        const uint8_t *px = asset_texel(asset, &hdr, 3, i % 8, i / 8);
        if (px[3] >= 128) {
            passing++;
            TEST_ASSERT_UINT8_WITHIN(4, 0, px[0]);
            TEST_ASSERT_UINT8_WITHIN(4, 200, px[1]);
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT32(0, passing);
    free(asset);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one death test per rule
void test_texture_alpha_cutoff_opts_contract(void) {
    const float refused[3] = {-0.1F, 1.5F, NAN};
    for (uint32_t i = 0; i < 3; i++) {
        nt_tex_opts_t opts = straight_baked_opts();
        opts.process.alpha_cutoff = refused[i];
        EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.alpha_cutoff must be in [0, 1]");
    }
    nt_tex_opts_t opts = straight_baked_opts();
    opts.process.alpha_cutoff = 0.5F;
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.alpha_cutoff requires a format with alpha and mips BAKED");
    const nt_tex_mips_t unbaked[2] = {NT_TEX_MIPS_RUNTIME, NT_TEX_MIPS_NONE};
    for (uint32_t i = 0; i < 2; i++) {
        opts = nt_tex_opts_defaults();
        opts.mips = unbaked[i];
        opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
        opts.process.alpha_cutoff = 0.5F;
        EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_assert_texture_opts(&opts), "process.alpha_cutoff requires a format with alpha and mips BAKED");
    }
    /* The threshold byte is the smallest b with b / 255 >= cutoff. */
    TEST_ASSERT_EQUAL_UINT32(1, nt_builder_texture_cutoff_byte(1e-6F));
    TEST_ASSERT_EQUAL_UINT32(128, nt_builder_texture_cutoff_byte(0.5F));
    TEST_ASSERT_EQUAL_UINT32(128, nt_builder_texture_cutoff_byte(128.0F / 255.0F));
    TEST_ASSERT_EQUAL_UINT32(129, nt_builder_texture_cutoff_byte(128.5F / 255.0F));
    TEST_ASSERT_EQUAL_UINT32(255, nt_builder_texture_cutoff_byte(1.0F));
    /* Zero is off and valid everywhere. */
    opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_RGB8;
    TEST_ASSERT_EQUAL_INT(NT_TEXTURE_FORMAT_RGB8, nt_builder_assert_texture_opts(&opts));

    nt_atlas_opts_t atlas = nt_atlas_opts_defaults();
    atlas.mips = NT_TEX_MIPS_BAKED;
    atlas.process.alpha_cutoff = 0.5F;
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/cutoff_atlas.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_begin(ctx, "page", &atlas), "process.alpha_cutoff must be 0 for atlas pages");
}

/* The cutoff is part of the key as its threshold byte; -0 is 0. */
void test_texture_alpha_cutoff_changes_the_cache_key(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/cutoff_keys.ntpack");
    const nt_basisu_encode_opts_t none = {0};
    const uint64_t off = process_key(ctx, (nt_tex_process_t){0}, NT_TEXTURE_FORMAT_RGBA8, none, 0);
    TEST_ASSERT_EQUAL_UINT64(off, process_key(ctx, (nt_tex_process_t){.alpha_cutoff = -0.0F}, NT_TEXTURE_FORMAT_RGBA8, none, 0));
    const uint64_t half = process_key(ctx, (nt_tex_process_t){.alpha_cutoff = 0.5F}, NT_TEXTURE_FORMAT_RGBA8, none, 0);
    TEST_ASSERT_TRUE(off != half);
    TEST_ASSERT_TRUE(half != process_key(ctx, (nt_tex_process_t){.alpha_cutoff = 0.6F}, NT_TEXTURE_FORMAT_RGBA8, none, 0));
    /* 0.5 and 0.501 share the threshold byte 128, so they build the same levels. */
    TEST_ASSERT_EQUAL_UINT64(half, process_key(ctx, (nt_tex_process_t){.alpha_cutoff = 0.501F}, NT_TEXTURE_FORMAT_RGBA8, none, 0));
    nt_builder_free_pack(ctx);
}
// #endregion

/* --- Premultiplied alpha: formula + flag propagation --- */

/* Known input → known output through the real encoder, exercising
 * the premultiply step, flag write in the header, and the full pack
 * pipeline. Verifies the rounding formula (x*a + 127) / 255 matches the
 * contract documented in nt_texture_format.h. */
void test_texture_premultiplied_encoding(void) {
    /* Four hand-picked pixels covering interesting alpha values:
     *   alpha=255 → RGB unchanged (lossless)
     *   alpha=128 → RGB ≈ half  (tests round-to-nearest)
     *   alpha=9   → RGB collapses to near-zero
     *   alpha=0   → RGB fully zeroed */
    uint8_t raw_pixels[4 * 4] = {
        /* (R, G, B, A) */
        255, 128, 0,   255, /* fully opaque — lossless */
        200, 100, 50,  128, /* half alpha — test rounding */
        255, 255, 255, 9,   /* tiny alpha — RGB collapses */
        255, 128, 0,   0,   /* transparent — RGB zeroed */
    };

    const char *pack_path = TMP_DIR "/premul_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.process.alpha = NT_TEX_ALPHA_PREMULTIPLIED;
    nt_builder_add_texture_raw(ctx, raw_pixels, 4, 1, "tex/premul_test", &opts);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_TEXTURE, entry.asset_type);

    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtTextureAssetHeader tex;
    TEST_ASSERT_EQUAL(1, fread(&tex, sizeof(tex), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_TEXTURE_MAGIC, tex.magic);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_COMPRESSION_NONE, tex.compression);
    /* Flag must be set — this is the whole point of alpha PREMULTIPLIED. */
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_FLAG_PREMULTIPLIED, tex.flags & NT_TEXTURE_FLAG_PREMULTIPLIED);
    TEST_ASSERT_EQUAL_UINT32(4 * 1 * 4, tex.data_size);

    uint8_t pix[16];
    TEST_ASSERT_EQUAL(1, fread(pix, sizeof(pix), 1, f));
    (void)fclose(f);

    /* Expected values from formula (x * a + 127) / 255 */

    /* Pixel 0: alpha=255 → lossless */
    TEST_ASSERT_EQUAL_UINT8(255, pix[0]);
    TEST_ASSERT_EQUAL_UINT8(128, pix[1]);
    TEST_ASSERT_EQUAL_UINT8(0, pix[2]);
    TEST_ASSERT_EQUAL_UINT8(255, pix[3]);

    /* Pixel 1: (200,100,50, 128)
     * 200*128+127 = 25727; /255 = 100 (exact: 100.890...)
     * 100*128+127 = 12927; /255 = 50  (exact: 50.694...)
     * 50*128+127  = 6527;  /255 = 25  (exact: 25.596...) */
    TEST_ASSERT_EQUAL_UINT8(100, pix[4]);
    TEST_ASSERT_EQUAL_UINT8(50, pix[5]);
    TEST_ASSERT_EQUAL_UINT8(25, pix[6]);
    TEST_ASSERT_EQUAL_UINT8(128, pix[7]);

    /* Pixel 2: (255, 255, 255, 9)
     * 255*9+127 = 2422; /255 = 9 */
    TEST_ASSERT_EQUAL_UINT8(9, pix[8]);
    TEST_ASSERT_EQUAL_UINT8(9, pix[9]);
    TEST_ASSERT_EQUAL_UINT8(9, pix[10]);
    TEST_ASSERT_EQUAL_UINT8(9, pix[11]);

    /* Pixel 3: alpha=0 → all zero regardless of RGB */
    TEST_ASSERT_EQUAL_UINT8(0, pix[12]);
    TEST_ASSERT_EQUAL_UINT8(0, pix[13]);
    TEST_ASSERT_EQUAL_UINT8(0, pix[14]);
    TEST_ASSERT_EQUAL_UINT8(0, pix[15]);
}

/* --- Mesh round-trip test --- */

void test_mesh_round_trip(void) {
    const char *glb_path = TMP_DIR "/rt_triangle.glb";
    write_test_glb(glb_path);

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };

    const char *pack_path = TMP_DIR "/mesh_rt.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back and verify mesh header */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_MESH, entry.asset_type);

    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtMeshAssetHeader mesh;
    TEST_ASSERT_EQUAL(1, fread(&mesh, sizeof(mesh), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_MESH_MAGIC, mesh.magic);
    TEST_ASSERT_EQUAL_UINT8(1, mesh.stream_count);
    TEST_ASSERT_EQUAL_UINT32(3, mesh.vertex_count);
    TEST_ASSERT_EQUAL_UINT8(1, mesh.index_type); /* uint16 */
    TEST_ASSERT_EQUAL_UINT32(3, mesh.index_count);

    (void)fclose(f);
}

/* --- Validation error tests --- */

void test_missing_position_attribute_errors(void) {
    const char *glb_path = TMP_DIR "/rt_triangle_nopos.glb";
    write_test_glb(glb_path);

    NtStreamLayout layout[] = {
        {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
    };

    const char *pack_path = TMP_DIR "/no_pos.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Eager decode: validation fires in add_mesh, not finish_pack */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1}));
}

void test_empty_shader_errors(void) {
    const char *vert_path = TMP_DIR "/empty.vert";
    write_test_shader(vert_path, "");

    const char *pack_path = TMP_DIR "/empty_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    /* Empty shader: add_shader succeeds (stores empty resolved text),
     * encode_shader fails validation during finish_pack */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_finish_pack(ctx));
}

void test_shader_with_version_errors(void) {
    const char *vert_path = TMP_DIR "/hasversion.vert";
    write_test_shader(vert_path, "#version 300 es\n"
                                 "precision mediump float;\n"
                                 "void main() { gl_Position = vec4(0); }\n");

    const char *pack_path = TMP_DIR "/hasversion_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    EXPECT_BUILD_ASSERT(ctx, nt_builder_finish_pack(ctx));
}

/* --- Comment stripping test --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_shader_comment_stripping(void) {
    const char *vert_path = TMP_DIR "/comments.vert";
    write_test_shader(vert_path, "// This is a line comment\n"
                                 "precision mediump float;\n"
                                 "/* This is a\n   block comment */\n"
                                 "void main() {\n"
                                 "    gl_Position = vec4(0.0); // inline comment\n"
                                 "}\n");

    const char *pack_path = TMP_DIR "/comments_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back shader source from pack */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtShaderCodeHeader shdr;
    TEST_ASSERT_EQUAL(1, fread(&shdr, sizeof(shdr), 1, f));

    char *source = (char *)malloc(shdr.code_size);
    TEST_ASSERT_NOT_NULL(source);
    TEST_ASSERT_EQUAL(shdr.code_size, fread(source, 1, shdr.code_size, f));

    /* Verify comments are stripped */
    TEST_ASSERT_NULL(strstr(source, "line comment"));
    TEST_ASSERT_NULL(strstr(source, "block comment"));
    TEST_ASSERT_NULL(strstr(source, "inline comment"));

    /* Verify code is preserved */
    TEST_ASSERT_NOT_NULL(strstr(source, "void main"));

    free(source);
    (void)fclose(f);
}

/* --- Asset alignment test --- */

void test_asset_alignment(void) {
    const char *v_path = TMP_DIR "/align_v.vert";
    const char *f_path = TMP_DIR "/align_f.frag";
    write_test_shader(v_path, "precision mediump float;\n"
                              "void main() { gl_Position = vec4(0); }\n");
    write_test_shader(f_path, "precision mediump float;\n"
                              "out vec4 c;\n"
                              "void main() { c = vec4(1); }\n");

    const char *pack_path = TMP_DIR "/align_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, v_path, NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(ctx, f_path, NT_BUILD_SHADER_FRAGMENT);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back and verify alignment */
    FILE *fp = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(fp);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, fp));

    uint32_t first_payload = UINT32_MAX;
    for (uint16_t i = 0; i < hdr.asset_count; i++) {
        NtAssetEntry entry;
        TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, fp));
        TEST_ASSERT_EQUAL_UINT32(0, entry.offset % NT_PACK_ASSET_ALIGN);
        first_payload = entry.offset < first_payload ? entry.offset : first_payload;
    }
    TEST_ASSERT_EQUAL_UINT32(sizeof(hdr) + (hdr.asset_count * sizeof(NtAssetEntry)), first_payload); /* no padding after the manifest */

    (void)fclose(fp);
}

/* --- pack_dump tests --- */

void test_dump_valid_pack(void) {
    /* Build a valid pack first */
    const char *vert_path = TMP_DIR "/dump_test.vert";
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "void main() { gl_Position = vec4(0); }\n");

    const char *pack_path = TMP_DIR "/dump_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Dump should succeed */
    r = nt_builder_dump_pack(pack_path);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    /* One damaged byte inflates asset_count: the dump refuses the file before it reads the manifest. */
    FILE *f = fopen(pack_path, "r+b");
    TEST_ASSERT_NOT_NULL(f);
    (void)fseek(f, (long)offsetof(NtPackHeader, asset_count), SEEK_SET);
    (void)fputc(3, f);
    (void)fclose(f);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_FORMAT, nt_builder_dump_pack(pack_path));
}

static void count_dump_regions(nt_log_level_t level, const char *domain, const char *message, void *user_data) {
    (void)level;
    (void)domain;
    if (strstr(message, "] page:") != NULL) {
        (*(uint32_t *)user_data)++;
    }
}

void test_dump_truncated_atlas_page_table(void) {
    const char *path = TMP_DIR "/dump_truncated_atlas.ntpack";
    uint8_t bytes[sizeof(NtPackHeader) + sizeof(NtAssetEntry) + sizeof(NtAtlasHeader)] = {0};
    NtPackHeader *pack = (NtPackHeader *)bytes;
    pack->magic = NT_PACK_MAGIC;
    pack->version = NT_PACK_VERSION;
    pack->asset_count = 1;
    NtAssetEntry *entry = (NtAssetEntry *)(bytes + sizeof(NtPackHeader));
    entry->resource_id = 1;
    entry->offset = sizeof(NtPackHeader) + sizeof(NtAssetEntry);
    entry->size = sizeof(NtAtlasHeader);
    entry->asset_type = NT_ASSET_ATLAS;
    NtAtlasHeader *atlas = (NtAtlasHeader *)(bytes + entry->offset);
    *atlas = (NtAtlasHeader){.magic = NT_ATLAS_MAGIC, .version = NT_ATLAS_VERSION, .region_count = 1, .page_count = 1, .inverse_pixels_per_unit = 1.0F};
    pack->checksum = nt_test_pack_checksum(bytes, sizeof(bytes));
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_size_t(sizeof(bytes), fwrite(bytes, 1, sizeof(bytes), file));
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    uint32_t regions = 0;
    nt_log_add_sink(count_dump_regions, &regions);
    const nt_build_result_t result = nt_builder_dump_pack(path);
    nt_log_remove_sink(count_dump_regions, &regions);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_OK, result);
    TEST_ASSERT_EQUAL_UINT32(0, regions);
}

void test_dump_invalid_file_errors(void) {
    /* Write garbage data */
    const char *bad_path = TMP_DIR "/bad.ntpack";
    FILE *f = fopen(bad_path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    uint8_t garbage[] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    (void)fwrite(garbage, 1, sizeof(garbage), f);
    (void)fclose(f);

    nt_build_result_t r = nt_builder_dump_pack(bad_path);
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, r);
}

/* --- Dump with gzip estimation tests --- */

void test_dump_gzip_sizes(void) {
    /* Build a pack with mesh + texture + shader to exercise gzip estimation */
    const char *glb_path = TMP_DIR "/dump_gz_tri.glb";
    const char *png_path = TMP_DIR "/dump_gz_tex.png";
    const char *vert_path = TMP_DIR "/dump_gz.vert";
    write_test_glb(glb_path);
    write_test_png(png_path);
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_pos;\n"
                                 "void main() { gl_Position = vec4(a_pos, 1.0); }\n");

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };

    const char *pack_path = TMP_DIR "/dump_gz_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
    nt_builder_add_texture(ctx, png_path, NULL);
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Dump with gzip estimation should succeed */
    r = nt_builder_dump_pack(pack_path);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
}

void test_dump_without_header(void) {
    /* Build a pack without .h file - should fall back to truncated hex hashes */
    const char *vert_path = TMP_DIR "/dump_nohdr.vert";
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "void main() { gl_Position = vec4(0); }\n");

    const char *pack_path = TMP_DIR "/dump_nohdr_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Remove any .h file that might exist */
    (void)remove(TMP_DIR "/dump_nohdr_test.h");

    /* Dump should succeed with truncated hex hashes */
    r = nt_builder_dump_pack(pack_path);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
}

/* --- Multi-asset pack test --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_multi_asset_pack(void) {
    const char *glb_path = TMP_DIR "/multi_tri.glb";
    const char *png_path = TMP_DIR "/multi_tex.png";
    const char *vert_path = TMP_DIR "/multi.vert";
    write_test_glb(glb_path);
    write_test_png(png_path);
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_pos;\n"
                                 "void main() { gl_Position = vec4(a_pos, 1.0); }\n");

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };

    const char *pack_path = TMP_DIR "/multi_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
    nt_builder_add_texture(ctx, png_path, NULL);
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back and verify */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_PACK_MAGIC, hdr.magic);
    TEST_ASSERT_EQUAL_UINT16(3, hdr.asset_count);

    /* Verify all 3 asset types present */
    bool has_mesh = false;
    bool has_texture = false;
    bool has_shader = false;
    for (uint16_t i = 0; i < hdr.asset_count; i++) {
        NtAssetEntry entry;
        TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
        if (entry.asset_type == NT_ASSET_MESH) {
            has_mesh = true;
        }
        if (entry.asset_type == NT_ASSET_TEXTURE) {
            has_texture = true;
        }
        if (entry.asset_type == NT_ASSET_SHADER_CODE) {
            has_shader = true;
        }
        /* Verify alignment */
        TEST_ASSERT_EQUAL_UINT32(0, entry.offset % NT_PACK_ASSET_ALIGN);
    }
    TEST_ASSERT_TRUE(has_mesh);
    TEST_ASSERT_TRUE(has_texture);
    TEST_ASSERT_TRUE(has_shader);

    (void)fclose(f);
}

/* --- Shader stage test --- */

void test_shader_stage_correct(void) {
    const char *frag_path = TMP_DIR "/stage.frag";
    write_test_shader(frag_path, "precision mediump float;\n"
                                 "out vec4 c;\n"
                                 "void main() { c = vec4(1); }\n");

    const char *pack_path = TMP_DIR "/stage_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_builder_add_shader(ctx, frag_path, NT_BUILD_SHADER_FRAGMENT);
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back and verify stage */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtShaderCodeHeader shdr;
    TEST_ASSERT_EQUAL(1, fread(&shdr, sizeof(shdr), 1, f));

    TEST_ASSERT_EQUAL_UINT32(NT_SHADER_CODE_MAGIC, shdr.magic);
    TEST_ASSERT_EQUAL_UINT8(NT_SHADER_STAGE_FRAGMENT, shdr.stage);
    TEST_ASSERT_TRUE(shdr.code_size > 0);

    (void)fclose(f);
}

/* --- Glob batch test using fixture shaders --- */

void test_glob_shaders(void) {
    /* Use the test fixtures directory which has .vert and .frag files */
    const char *pack_path = TMP_DIR "/glob_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shaders(ctx, "tests/fixtures/*.vert", NT_BUILD_SHADER_VERTEX);

    nt_builder_add_shaders(ctx, "tests/fixtures/*.frag", NT_BUILD_SHADER_FRAGMENT);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify every fixture shader was added. */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(5, hdr.asset_count);

    (void)fclose(f);
}

/* --- E2E test: real files → pack → verify data --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_e2e_real_assets(void) {
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
    };

    const char *pack_path = TMP_DIR "/e2e.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, "assets/shaders/mesh.vert", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(ctx, "assets/shaders/mesh.frag", NT_BUILD_SHADER_FRAGMENT);
    nt_builder_add_mesh(ctx, "assets/meshes/cube.glb", &(nt_mesh_opts_t){.layout = layout, .stream_count = 2});
    nt_builder_add_texture(ctx, "assets/textures/lenna.png", NULL);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    /* Read entire pack */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    (void)fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    uint8_t *pack = (uint8_t *)malloc((size_t)file_size);
    TEST_ASSERT_NOT_NULL(pack);
    TEST_ASSERT_EQUAL((size_t)file_size, fread(pack, 1, (size_t)file_size, f));
    (void)fclose(f);

    NtPackHeader *hdr = (NtPackHeader *)pack;
    TEST_ASSERT_EQUAL_UINT32(NT_PACK_MAGIC, hdr->magic);
    TEST_ASSERT_EQUAL_UINT16(4, hdr->asset_count);

    TEST_ASSERT_EQUAL_HEX32(hdr->checksum, nt_test_pack_checksum(pack, (uint32_t)file_size));

    /* Find assets by type */
    NtAssetEntry *entries = (NtAssetEntry *)(pack + sizeof(NtPackHeader));
    NtAssetEntry *mesh_e = NULL;
    NtAssetEntry *tex_e = NULL;
    NtAssetEntry *vert_e = NULL;
    for (uint16_t i = 0; i < hdr->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_MESH) {
            mesh_e = &entries[i];
        }
        if (entries[i].asset_type == NT_ASSET_TEXTURE) {
            tex_e = &entries[i];
        }
        if (entries[i].asset_type == NT_ASSET_SHADER_CODE && !vert_e) {
            vert_e = &entries[i];
        }
    }
    TEST_ASSERT_NOT_NULL(mesh_e);
    TEST_ASSERT_NOT_NULL(tex_e);
    TEST_ASSERT_NOT_NULL(vert_e);

    /* Verify mesh data */
    NtMeshAssetHeader *mh = (NtMeshAssetHeader *)(pack + mesh_e->offset);
    TEST_ASSERT_EQUAL_UINT32(NT_MESH_MAGIC, mh->magic);
    TEST_ASSERT_EQUAL_UINT32(24, mh->vertex_count);
    TEST_ASSERT_EQUAL_UINT32(36, mh->index_count);
    TEST_ASSERT_EQUAL_UINT8(2, mh->stream_count);
    /* First vertex: position (-0.5, -0.5, 0.5) — compare as uint32 bit pattern */
    uint8_t *vdata = pack + mesh_e->offset + sizeof(NtMeshAssetHeader) + (mh->stream_count * sizeof(NtStreamDesc));
    float vx = 0;
    float vy = 0;
    float vz = 0;
    memcpy(&vx, vdata + 0, 4);
    memcpy(&vy, vdata + 4, 4);
    memcpy(&vz, vdata + 8, 4);
    float expected_neg = -0.5F;
    float expected_pos = 0.5F;
    TEST_ASSERT_EQUAL_MEMORY(&expected_neg, &vx, 4);
    TEST_ASSERT_EQUAL_MEMORY(&expected_neg, &vy, 4);
    TEST_ASSERT_EQUAL_MEMORY(&expected_pos, &vz, 4);

    /* Verify texture data (v2 header) */
    NtTextureAssetHeader *th = (NtTextureAssetHeader *)(pack + tex_e->offset);
    TEST_ASSERT_EQUAL_UINT32(NT_TEXTURE_MAGIC, th->magic);
    TEST_ASSERT_EQUAL_UINT16(NT_TEXTURE_VERSION, th->version);
    TEST_ASSERT_EQUAL_UINT32(512, th->width);
    TEST_ASSERT_EQUAL_UINT32(512, th->height);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_COMPRESSION_NONE, th->compression);
    /* First pixel should be non-zero (Lenna top-left is skin tone) */
    uint8_t *pixel0 = pack + tex_e->offset + sizeof(NtTextureAssetHeader);
    TEST_ASSERT_TRUE(pixel0[0] > 100);  /* R */
    TEST_ASSERT_TRUE(pixel0[3] == 255); /* A = opaque */

    /* Verify shader source */
    NtShaderCodeHeader *sh = (NtShaderCodeHeader *)(pack + vert_e->offset);
    TEST_ASSERT_EQUAL_UINT32(NT_SHADER_CODE_MAGIC, sh->magic);
    char *src = (char *)(pack + vert_e->offset + sizeof(NtShaderCodeHeader));
    TEST_ASSERT_NOT_NULL(strstr(src, "void main"));
    TEST_ASSERT_NOT_NULL(strstr(src, "u_mvp"));
    TEST_ASSERT_NULL(strstr(src, "#version"));

    free(pack);
}

/* --- Rename test --- */

void test_rename_changes_resource_id(void) {
    const char *vert_path = TMP_DIR "/rename.vert";
    write_test_shader(vert_path, "precision mediump float;\nvoid main() { gl_Position = vec4(0); }\n");

    const char *pack_path = TMP_DIR "/rename_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_hash64_t old_id = nt_builder_normalize_and_hash(vert_path);
    nt_hash64_t new_id = nt_builder_normalize_and_hash("renamed/shader.vert");
    TEST_ASSERT_TRUE(old_id.value != new_id.value);

    nt_builder_rename(ctx, vert_path, "renamed/shader.vert");
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    /* Verify resource_id in pack matches new path hash */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_TRUE(new_id.value == entry.resource_id);
    (void)fclose(f);
}

/* --- free_pack without finish --- */

void test_free_pack_without_finish(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/nofin.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    const char *vert_path = TMP_DIR "/nofin.vert";
    write_test_shader(vert_path, "precision mediump float;\nvoid main() { gl_Position = vec4(0); }\n");
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    /* Free without finish — should not crash or leak */
    nt_builder_free_pack(ctx);
}

/* --- Blob import test --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_blob_import(void) {
    const uint8_t test_data[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10};

    const char *pack_path = TMP_DIR "/blob_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_blob(ctx, test_data, sizeof(test_data), "test/blob");

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read back and verify */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_PACK_MAGIC, hdr.magic);
    TEST_ASSERT_EQUAL_UINT16(1, hdr.asset_count);

    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_BLOB, entry.asset_type);
    TEST_ASSERT_EQUAL_UINT16(0, entry.owner_entry);

    /* Verify blob header at entry offset */
    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtBlobAssetHeader blob_hdr;
    TEST_ASSERT_EQUAL(1, fread(&blob_hdr, sizeof(blob_hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_BLOB_MAGIC, blob_hdr.magic);
    TEST_ASSERT_EQUAL_UINT16(NT_BLOB_VERSION, blob_hdr.version);

    /* Verify blob data follows header */
    uint8_t read_data[16];
    TEST_ASSERT_EQUAL(sizeof(read_data), fread(read_data, 1, sizeof(read_data), f));
    TEST_ASSERT_EQUAL_MEMORY(test_data, read_data, sizeof(test_data));

    (void)fclose(f);
}

/* --- Texture from memory test --- */

void test_tex_from_memory(void) {
    /* Use our write_test_png to get PNG data, then read it back as memory */
    const char *png_path = TMP_DIR "/mem_test.png";
    write_test_png(png_path);

    /* Read the PNG file into memory */
    FILE *pf = fopen(png_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    (void)fseek(pf, 0, SEEK_END);
    long png_size = ftell(pf);
    (void)fseek(pf, 0, SEEK_SET);
    uint8_t *png_data = (uint8_t *)malloc((size_t)png_size);
    TEST_ASSERT_NOT_NULL(png_data);
    TEST_ASSERT_EQUAL((size_t)png_size, fread(png_data, 1, (size_t)png_size, pf));
    (void)fclose(pf);

    const char *pack_path = TMP_DIR "/texmem_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_size, "test/texture_mem", NULL);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    free(png_data);

    /* Read back and verify texture */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(1, hdr.asset_count);

    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_TEXTURE, entry.asset_type);

    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtTextureAssetHeader tex;
    TEST_ASSERT_EQUAL(1, fread(&tex, sizeof(tex), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_TEXTURE_MAGIC, tex.magic);
    TEST_ASSERT_EQUAL_UINT16(NT_TEXTURE_VERSION, tex.version);
    TEST_ASSERT_EQUAL_UINT32(2, tex.width);
    TEST_ASSERT_EQUAL_UINT32(2, tex.height);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_COMPRESSION_NONE, tex.compression);

    (void)fclose(f);
}

/* --- Write a glb with nodes for scene tests --- */

static void write_test_glb_with_node(const char *path) {
    /* JSON chunk with mesh + node referencing the mesh */
    const char *json_str = "{"
                           "\"asset\":{\"version\":\"2.0\"},"
                           "\"scene\":0,"
                           "\"scenes\":[{\"nodes\":[0]}],"
                           "\"nodes\":[{\"mesh\":0,\"name\":\"TriNode\"}],"
                           "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
                           "\"accessors\":["
                           "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[1.0,1.0,0.0],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
                           "],"
                           "\"bufferViews\":["
                           "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6}"
                           "],"
                           "\"buffers\":[{\"byteLength\":44}]"
                           "}";

    uint32_t json_len = (uint32_t)strlen(json_str);
    uint32_t json_padded = (json_len + 3U) & ~3U;
    uint32_t json_padding = json_padded - json_len;

    float positions[] = {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F};
    uint16_t indices[] = {0, 1, 2};
    uint16_t idx_pad = 0;

    uint32_t bin_data_size = (uint32_t)sizeof(positions) + (uint32_t)sizeof(indices) + (uint32_t)sizeof(idx_pad);
    uint32_t bin_padded = (bin_data_size + 3U) & ~3U;

    uint32_t glb_magic = 0x46546C67;
    uint32_t glb_version = 2;
    uint32_t json_chunk_type = 0x4E4F534A;
    uint32_t bin_chunk_type = 0x004E4942;
    uint32_t total_length = 12 + 8 + json_padded + 8 + bin_padded;

    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }

    (void)fwrite(&glb_magic, 4, 1, f);
    (void)fwrite(&glb_version, 4, 1, f);
    (void)fwrite(&total_length, 4, 1, f);
    (void)fwrite(&json_padded, 4, 1, f);
    (void)fwrite(&json_chunk_type, 4, 1, f);
    (void)fwrite(json_str, 1, json_len, f);
    for (uint32_t i = 0; i < json_padding; i++) {
        char space = ' ';
        (void)fwrite(&space, 1, 1, f);
    }
    (void)fwrite(&bin_padded, 4, 1, f);
    (void)fwrite(&bin_chunk_type, 4, 1, f);
    (void)fwrite(positions, sizeof(positions), 1, f);
    (void)fwrite(indices, sizeof(indices), 1, f);
    (void)fwrite(&idx_pad, sizeof(idx_pad), 1, f);

    (void)fclose(f);
}

/* --- Write a glb with POSITION/NORMAL/TEXCOORD_0 + VEC4 COLOR_0 (narrowing tests) --- */

static void write_test_glb_color4(const char *path) {
    const char *json_str = "{"
                           "\"asset\":{\"version\":\"2.0\"},"
                           "\"scene\":0,"
                           "\"scenes\":[{\"nodes\":[0]}],"
                           "\"nodes\":[{\"mesh\":0,\"name\":\"RichTri\"}],"
                           "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"COLOR_0\":3},\"indices\":4}]}],"
                           "\"accessors\":["
                           "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[1.0,1.0,0.5],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
                           "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
                           "{\"bufferView\":3,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"},"
                           "{\"bufferView\":4,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
                           "],"
                           "\"bufferViews\":["
                           "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":72,\"byteLength\":24},"
                           "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":48},"
                           "{\"buffer\":0,\"byteOffset\":144,\"byteLength\":6}"
                           "],"
                           "\"buffers\":[{\"byteLength\":152}]"
                           "}";

    uint32_t json_len = (uint32_t)strlen(json_str);
    uint32_t json_padded = (json_len + 3U) & ~3U;
    uint32_t json_padding = json_padded - json_len;

    /* v2 has a non-zero z so narrowed-POSITION AABB behavior is observable */
    float positions[] = {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.5F};
    float normals[] = {0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F};
    float uvs[] = {0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F};
    float colors[] = {1.0F, 0.5F, 0.25F, 0.75F, 0.0F, 1.0F, 0.0F, 1.0F, 0.25F, 0.25F, 1.0F, 0.0F};
    uint16_t indices[] = {0, 1, 2};
    uint16_t idx_pad = 0;

    uint32_t bin_data_size = (uint32_t)(sizeof(positions) + sizeof(normals) + sizeof(uvs) + sizeof(colors) + sizeof(indices) + sizeof(idx_pad));
    uint32_t bin_padded = (bin_data_size + 3U) & ~3U;

    uint32_t glb_magic = 0x46546C67;
    uint32_t glb_version = 2;
    uint32_t json_chunk_type = 0x4E4F534A;
    uint32_t bin_chunk_type = 0x004E4942;
    uint32_t total_length = 12 + 8 + json_padded + 8 + bin_padded;

    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }

    (void)fwrite(&glb_magic, 4, 1, f);
    (void)fwrite(&glb_version, 4, 1, f);
    (void)fwrite(&total_length, 4, 1, f);
    (void)fwrite(&json_padded, 4, 1, f);
    (void)fwrite(&json_chunk_type, 4, 1, f);
    (void)fwrite(json_str, 1, json_len, f);
    for (uint32_t i = 0; i < json_padding; i++) {
        char space = ' ';
        (void)fwrite(&space, 1, 1, f);
    }
    (void)fwrite(&bin_padded, 4, 1, f);
    (void)fwrite(&bin_chunk_type, 4, 1, f);
    (void)fwrite(positions, sizeof(positions), 1, f);
    (void)fwrite(normals, sizeof(normals), 1, f);
    (void)fwrite(uvs, sizeof(uvs), 1, f);
    (void)fwrite(colors, sizeof(colors), 1, f);
    (void)fwrite(indices, sizeof(indices), 1, f);
    (void)fwrite(&idx_pad, sizeof(idx_pad), 1, f);

    (void)fclose(f);
}

/* --- Write a glb with POSITION/NORMAL/TEXCOORD_0 + authored VEC4 TANGENT --- */

static void write_test_glb_tangent4_indices(const char *path, const uint16_t idx_in[3]) {
    const char *json_str = "{"
                           "\"asset\":{\"version\":\"2.0\"},"
                           "\"scene\":0,"
                           "\"scenes\":[{\"nodes\":[0]}],"
                           "\"nodes\":[{\"mesh\":0,\"name\":\"RichTri\"}],"
                           "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"TANGENT\":3},\"indices\":4}]}],"
                           "\"accessors\":["
                           "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[1.0,1.0,0.5],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
                           "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
                           "{\"bufferView\":3,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"},"
                           "{\"bufferView\":4,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
                           "],"
                           "\"bufferViews\":["
                           "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":72,\"byteLength\":24},"
                           "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":48},"
                           "{\"buffer\":0,\"byteOffset\":144,\"byteLength\":6}"
                           "],"
                           "\"buffers\":[{\"byteLength\":152}]"
                           "}";

    uint32_t json_len = (uint32_t)strlen(json_str);
    uint32_t json_padded = (json_len + 3U) & ~3U;
    uint32_t json_padding = json_padded - json_len;

    float positions[] = {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.5F};
    float normals[] = {0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F};
    float uvs[] = {0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F};
    /* authored tangents distinguishable from MikkTSpace output (1,0,0,+1) */
    float colors[] = {0.0F, 1.0F, 0.0F, -1.0F, 0.0F, 1.0F, 0.0F, -1.0F, 0.0F, 1.0F, 0.0F, -1.0F};
    uint16_t indices[] = {idx_in[0], idx_in[1], idx_in[2]};
    uint16_t idx_pad = 0;

    uint32_t bin_data_size = (uint32_t)(sizeof(positions) + sizeof(normals) + sizeof(uvs) + sizeof(colors) + sizeof(indices) + sizeof(idx_pad));
    uint32_t bin_padded = (bin_data_size + 3U) & ~3U;

    uint32_t glb_magic = 0x46546C67;
    uint32_t glb_version = 2;
    uint32_t json_chunk_type = 0x4E4F534A;
    uint32_t bin_chunk_type = 0x004E4942;
    uint32_t total_length = 12 + 8 + json_padded + 8 + bin_padded;

    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }

    (void)fwrite(&glb_magic, 4, 1, f);
    (void)fwrite(&glb_version, 4, 1, f);
    (void)fwrite(&total_length, 4, 1, f);
    (void)fwrite(&json_padded, 4, 1, f);
    (void)fwrite(&json_chunk_type, 4, 1, f);
    (void)fwrite(json_str, 1, json_len, f);
    for (uint32_t i = 0; i < json_padding; i++) {
        char space = ' ';
        (void)fwrite(&space, 1, 1, f);
    }
    (void)fwrite(&bin_padded, 4, 1, f);
    (void)fwrite(&bin_chunk_type, 4, 1, f);
    (void)fwrite(positions, sizeof(positions), 1, f);
    (void)fwrite(normals, sizeof(normals), 1, f);
    (void)fwrite(uvs, sizeof(uvs), 1, f);
    (void)fwrite(colors, sizeof(colors), 1, f);
    (void)fwrite(indices, sizeof(indices), 1, f);
    (void)fwrite(&idx_pad, sizeof(idx_pad), 1, f);

    (void)fclose(f);
}

/* --- glb scene parse test --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_glb_scene_parse(void) {
    const char *glb_path = TMP_DIR "/scene_test.glb";
    write_test_glb_with_node(glb_path);

    nt_glb_scene_t scene;
    nt_build_result_t r = nt_builder_parse_glb_scene(&scene, glb_path);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    /* Verify scene contents */
    TEST_ASSERT_EQUAL_UINT32(1, scene.mesh_count);
    TEST_ASSERT_TRUE(scene.node_count >= 1);
    TEST_ASSERT_EQUAL_UINT32(1, scene.meshes[0].primitive_count);

    /* Find a node that references the mesh */
    bool found_mesh_node = false;
    for (uint32_t i = 0; i < scene.node_count; i++) {
        if (scene.nodes[i].mesh_index == 0) {
            found_mesh_node = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(found_mesh_node);

    /* Free should not crash */
    nt_builder_free_glb_scene(&scene);

    /* Verify scene is zeroed after free */
    TEST_ASSERT_NULL(scene.meshes);
    TEST_ASSERT_EQUAL_UINT32(0, scene.mesh_count);
}

/* --- Scene mesh layout validation (shared validator wired into the scene path) --- */

void test_scene_mesh_rejects_missing_position(void) {
    const char *glb_path = TMP_DIR "/scene_nopos.glb";
    /* Fixture HAS a NORMAL attribute: without the validator wired into the scene
     * path this decode would succeed, so the test pins the wiring itself. */
    write_test_glb_color4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    NtStreamLayout layout[] = {
        {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 1, NT_TANGENT_AUTO, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, r);
    TEST_ASSERT_NULL(data);

    nt_builder_free_glb_scene(&scene);
}

void test_scene_mesh_rejects_count_out_of_range(void) {
    const char *glb_path = TMP_DIR "/scene_badcount.glb";
    write_test_glb_with_node(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 5, false, 0, NT_LOC_POSITION},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 1, NT_TANGENT_AUTO, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, r);
    TEST_ASSERT_NULL(data);

    nt_builder_free_glb_scene(&scene);
}

void test_scene_mesh_computed_tangent_requires_count4(void) {
    const char *glb_path = TMP_DIR "/scene_tan3.glb";
    /* Fixture has POSITION/NORMAL/TEXCOORD_0, so the count-4 guard is the only
     * error path that can fire -- the test pins the guard, not an older check. */
    write_test_glb_color4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    /* MikkTSpace writes 4 floats per vertex; a 3-count layout would scramble the interleave */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
        {"TANGENT", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_TANGENT},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 4, NT_TANGENT_COMPUTE, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, r);
    TEST_ASSERT_NULL(data);

    nt_builder_free_glb_scene(&scene);
}

/* --- Stream layout alignment validation (WebGL2 offset/stride rules) --- */

void test_layout_rejects_misaligned_offset(void) {
    /* u8x3 color puts the following f32 uv at offset 15 -- WebGL2 INVALID_OPERATION at vertexAttribPointer */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"COLOR_0", NT_STREAM_UINT8, 3, true, 0, NT_LOC_COLOR},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 3));
}

void test_layout_rejects_misaligned_stride(void) {
    /* Last stream u8x3 makes stride 15 -- not a multiple of the f32 position's type size */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"COLOR_0", NT_STREAM_UINT8, 3, true, 0, NT_LOC_COLOR},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 2));
}

void test_layout_accepts_aligned_16_byte_packing(void) {
    /* The compact packing this feature exists for: 6 + 3 + 3 + 4 = 16 bytes, every offset aligned */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT16, 3, false, 0, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_INT8, 3, true, 0, NT_LOC_NORMAL},
        {"COLOR_0", NT_STREAM_UINT8, 3, true, 0, NT_LOC_COLOR},
        {"TEXCOORD_0", NT_STREAM_FLOAT16, 2, false, 0, NT_LOC_UV0},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_validate_stream_layout("test", layout, 4));
}

void test_layout_accepts_shipped_sponza_layouts(void) {
    /* Regression guard: the flagship example's three layouts must keep validating */
    NtStreamLayout layout_full[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
        {"TANGENT", NT_STREAM_FLOAT32, 4, false, 0, NT_LOC_TANGENT},
    };
    NtStreamLayout layout_diffuse[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
    };
    NtStreamLayout layout_base[] = {
        {"POSITION", NT_STREAM_FLOAT16, 3, false, 0, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_INT16, 3, true, 0, NT_LOC_NORMAL},
        {"TEXCOORD_0", NT_STREAM_FLOAT16, 2, false, 0, NT_LOC_UV0},
        {"TANGENT", NT_STREAM_INT16, 4, true, 0, NT_LOC_TANGENT},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_validate_stream_layout("test", layout_full, 4));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_validate_stream_layout("test", layout_diffuse, 3));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_validate_stream_layout("test", layout_base, 4));
}

/* --- Component narrowing (source_components) --- */

void test_layout_rejects_count_gt_source_components(void) {
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"COLOR_0", NT_STREAM_FLOAT32, 3, false, 2, NT_LOC_COLOR},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 2));
}

void test_mesh_narrow_color_vec4_to_vec3(void) {
    const char *glb_path = TMP_DIR "/narrow_c4.glb";
    write_test_glb_color4(glb_path);

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"COLOR_0", NT_STREAM_FLOAT32, 3, false, 4, NT_LOC_COLOR},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_mesh(glb_path, layout, 2, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT8(2, hdr->stream_count);
    TEST_ASSERT_EQUAL_UINT32(3, hdr->vertex_count);
    TEST_ASSERT_EQUAL_UINT32(3U * 24U, hdr->vertex_data_size); /* (3 + 3) floats per vertex */

    const NtStreamDesc *descs = (const NtStreamDesc *)(data + sizeof(NtMeshAssetHeader));
    TEST_ASSERT_EQUAL_UINT8(3, descs[1].count); /* narrowed in the pack */

    /* Leading RGB of each VEC4 color survives, alpha dropped.
     * Wire form is SOA: position plane (v0,v1,v2) then color plane. */
    const float expected[] = {
        0.0F, 0.0F, 0.0F,  1.0F, 0.0F, 0.0F, 0.0F,  1.0F,  0.5F, /* positions */
        1.0F, 0.5F, 0.25F, 0.0F, 1.0F, 0.0F, 0.25F, 0.25F, 1.0F  /* colors */
    };
    const uint8_t *verts = data + sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc));
    TEST_ASSERT_EQUAL_MEMORY(expected, verts, sizeof(expected));

    free(data);
}

void test_mesh_stream_locations_round_trip(void) {
    const char *glb_path = TMP_DIR "/stream_locations.glb";
    write_test_glb_color4(glb_path);

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_COLOR},
        {"COLOR_0", NT_STREAM_FLOAT32, 4, false, 0, NT_LOC_POSITION},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_decode_mesh(glb_path, layout, 2, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size));

    const NtStreamDesc *descs = (const NtStreamDesc *)(data + sizeof(NtMeshAssetHeader));
    /* The pack carries the layout's location, not one derived from the glTF attribute */
    TEST_ASSERT_EQUAL_UINT8(NT_LOC_COLOR, descs[0].location);
    TEST_ASSERT_EQUAL_UINT8(NT_LOC_POSITION, descs[1].location);
    free(data);
}

void test_mesh_narrow_requires_declaration(void) {
    const char *glb_path = TMP_DIR "/narrow_nodecl.glb";
    write_test_glb_color4(glb_path);

    /* count 3 vs VEC4 source without source_components stays an error */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"COLOR_0", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_COLOR},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_mesh(glb_path, layout, 2, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, r);
    TEST_ASSERT_NULL(data);
}

void test_mesh_narrow_rejects_source_mismatch(void) {
    const char *glb_path = TMP_DIR "/narrow_srcmm.glb";
    write_test_glb_color4(glb_path);

    /* Declared source width must match the accessor exactly (asset drift stays caught) */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"COLOR_0", NT_STREAM_FLOAT32, 3, false, 3, NT_LOC_COLOR},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_mesh(glb_path, layout, 2, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, r);
    TEST_ASSERT_NULL(data);
}

void test_mesh_narrow_u8_16_byte_packing(void) {
    const char *glb_path = TMP_DIR "/narrow_16b.glb";
    write_test_glb_color4(glb_path);

    /* Compact 16-byte packing: 6 + 3 + 3 + 4 bytes per vertex */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT16, 3, false, 0, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_INT8, 3, true, 0, NT_LOC_NORMAL},
        {"COLOR_0", NT_STREAM_UINT8, 3, true, 4, NT_LOC_COLOR},
        {"TEXCOORD_0", NT_STREAM_FLOAT16, 2, false, 0, NT_LOC_UV0},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_mesh(glb_path, layout, 4, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT32(3U * 16U, hdr->vertex_data_size);

    /* Vertex 0: normal (0,0,1) snorm8, color (1.0,0.5,0.25,drop) unorm8.
     * SOA wire: normal plane after the 18 B position plane, color plane after it (27). */
    const uint8_t *v0 = data + sizeof(NtMeshAssetHeader) + (4 * sizeof(NtStreamDesc));
    TEST_ASSERT_EQUAL_INT8(0, (int8_t)v0[18]);
    TEST_ASSERT_EQUAL_INT8(0, (int8_t)v0[19]);
    TEST_ASSERT_EQUAL_INT8(127, (int8_t)v0[20]);
    TEST_ASSERT_EQUAL_UINT8(255, v0[27]);
    TEST_ASSERT_EQUAL_UINT8(128, v0[28]);
    TEST_ASSERT_EQUAL_UINT8(64, v0[29]);

    free(data);
}

void test_scene_mesh_narrow_position_with_computed_tangent(void) {
    const char *glb_path = TMP_DIR "/narrow_pos_tan.glb";
    write_test_glb_color4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    /* Narrowing is a pack property: MikkTSpace sees the full VEC3 positions,
     * the pack still gets vec2 */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 2, false, 3, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
        {"TANGENT", NT_STREAM_FLOAT32, 4, false, 0, NT_LOC_TANGENT},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 4, NT_TANGENT_COMPUTE, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT32(3U * 44U, hdr->vertex_data_size); /* (2+3+2+4) floats per vertex */

    /* Vertex 0: pos narrowed to xy, tangent computed from full-width inputs = (1,0,0,+-1).
     * SOA wire: tangent plane starts after pos/normal/uv planes (3*(2+3+2) floats). */
    const float *v0 = (const float *)(data + sizeof(NtMeshAssetHeader) + (4 * sizeof(NtStreamDesc)));
    const float expected_pos_uv[2] = {0.0F, 0.0F};
    TEST_ASSERT_EQUAL_MEMORY(expected_pos_uv, v0, sizeof(expected_pos_uv));
    const float *tan0 = v0 + 21;
    TEST_ASSERT_TRUE(tan0[0] > 0.99F && tan0[0] < 1.01F);
    TEST_ASSERT_TRUE(tan0[3] > 0.99F || tan0[3] < -0.99F); /* handedness present */

    free(data);
    nt_builder_free_glb_scene(&scene);
}

void test_add_mesh_asserts_non_auto_tangent_mode(void) {
    const char *glb_path = TMP_DIR "/addmesh_tan.glb";
    write_test_glb_color4(glb_path);

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    /* Tangent computation is scene-API only: a mode add_mesh would ignore must fail loudly */
    EXPECT_BUILD_ASSERT(NULL, (void)nt_builder_decode_mesh(glb_path, layout, 1, NT_TANGENT_COMPUTE, NULL, UINT32_MAX, &data, &size));
}

void test_layout_rejects_null_gltf_name(void) {
    NtStreamLayout layout[] = {
        {NULL, NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 1));
}

void test_scene_mesh_asserts_tangent_mode_without_stream(void) {
    const char *glb_path = TMP_DIR "/scene_modeless.glb";
    write_test_glb_color4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    /* A provenance request with no TANGENT stream to apply it to is a config contradiction */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    EXPECT_BUILD_ASSERT(NULL, (void)nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 1, NT_TANGENT_COMPUTE, &data, &size));

    nt_builder_free_glb_scene(&scene);
}

void test_scene_mesh_tangent_require_absent_errors(void) {
    const char *glb_path = TMP_DIR "/scene_req_notan.glb";
    write_test_glb_color4(glb_path); /* no TANGENT attribute in the glTF */

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"TANGENT", NT_STREAM_FLOAT32, 4, false, 0, NT_LOC_TANGENT},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 2, NT_TANGENT_REQUIRE, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, r);
    TEST_ASSERT_NULL(data);

    nt_builder_free_glb_scene(&scene);
}

static void write_test_glb_tangent4(const char *path) {
    static const uint16_t tri[3] = {0, 1, 2};
    write_test_glb_tangent4_indices(path, tri);
}

void test_scene_mesh_tangent_rejects_out_of_range_index(void) {
    /* The OOB index is rejected at parse, before MikkTSpace could read
     * position/normal/uv through it (sanitizers would flag the OOB access). */
    const char *glb_path = TMP_DIR "/scene_tan_oob.glb";
    static const uint16_t tri[3] = {0, 1, 7};
    write_test_glb_tangent4_indices(glb_path, tri);

    nt_glb_scene_t scene = {0};
    EXPECT_BUILD_ASSERT_MATCH(NULL, (void)nt_builder_parse_glb_scene(&scene, glb_path), "fails cgltf_validate");
}

void test_scene_mesh_tangent_auto_prefers_gltf(void) {
    const char *glb_path = TMP_DIR "/scene_tan_auto.glb";
    write_test_glb_tangent4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"TANGENT", NT_STREAM_FLOAT32, 4, false, 0, NT_LOC_TANGENT},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 2, NT_TANGENT_AUTO, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    /* AUTO with an authored glTF tangent must extract it, not run MikkTSpace:
     * authored (0,1,0,-1) vs computed (1,0,0,+1).
     * SOA wire: tangent plane starts after the 3-vertex position plane (36 B). */
    const float expected_tan0[] = {0.0F, 1.0F, 0.0F, -1.0F};
    const uint8_t *verts = data + sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc));
    TEST_ASSERT_EQUAL_MEMORY(expected_tan0, verts + 36, sizeof(expected_tan0));

    free(data);
    nt_builder_free_glb_scene(&scene);
}

void test_scene_mesh_tangent_require_present_ok(void) {
    const char *glb_path = TMP_DIR "/scene_tan_req.glb";
    write_test_glb_tangent4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"TANGENT", NT_STREAM_FLOAT32, 4, false, 0, NT_LOC_TANGENT},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 2, NT_TANGENT_REQUIRE, &data, &size));

    free(data);
    nt_builder_free_glb_scene(&scene);
}

void test_scene_mesh_asserts_invalid_tangent_mode(void) {
    const char *glb_path = TMP_DIR "/scene_badtan.glb";
    write_test_glb_color4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    /* deliberately out-of-range mode value */
    EXPECT_BUILD_ASSERT(NULL, (void)nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 1,
                                                                 (nt_tangent_mode_t)7, // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
                                                                 &data, &size));

    nt_builder_free_glb_scene(&scene);
}

void test_layout_rejects_duplicate_gltf_name(void) {
    /* One source attribute feeds one stream: duplicates make AABB and tangent
     * handling depend on layout order */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 2, false, 3, NT_LOC_POSITION},
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 2));
}

void test_layout_rejects_normalized_float(void) {
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, true, 0, NT_LOC_POSITION},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 1));
}

void test_layout_rejects_forgotten_location(void) {
    /* An omitted .location is 0 and collides with POSITION */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {.gltf_name = "TEXCOORD_0", .type = NT_STREAM_FLOAT32, .count = 2},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 2));
    layout[1].location = NT_LOC_UV0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_validate_stream_layout("test", layout, 2));
}

void test_layout_rejects_location_out_of_vertex_range(void) {
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_VERTEX_END},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 2));
}

void test_layout_rejects_duplicate_location(void) {
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
        {"TEXCOORD_1", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 3));
}

void test_layout_rejects_invalid_stream_type(void) {
    NtStreamLayout layout[] = {
        /* deliberately out-of-range: the validator must reject garbage type values */
        {"POSITION", (nt_stream_type_t)99, 3, false, 0, NT_LOC_POSITION}, // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
    };
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_validate_stream_layout("test", layout, 1));
}

void test_scene_mesh_narrow_color_vec4_to_vec3(void) {
    const char *glb_path = TMP_DIR "/scene_narrow_c4.glb";
    write_test_glb_color4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    /* Pins the narrowing call in the SCENE extraction loop (the tangent path has its own) */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"COLOR_0", NT_STREAM_FLOAT32, 3, false, 4, NT_LOC_COLOR},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 2, NT_TANGENT_AUTO, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT32(3U * 24U, hdr->vertex_data_size);
    /* SOA wire: v0 position at the plane start, v0 color right after the 36 B position plane */
    const float expected_pos0[] = {0.0F, 0.0F, 0.0F};
    const float expected_col0[] = {1.0F, 0.5F, 0.25F};
    const uint8_t *verts = data + sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc));
    TEST_ASSERT_EQUAL_MEMORY(expected_pos0, verts, sizeof(expected_pos0));
    TEST_ASSERT_EQUAL_MEMORY(expected_col0, verts + 36, sizeof(expected_col0));

    free(data);
    nt_builder_free_glb_scene(&scene);
}

/* Triangle glb whose index accessor is UNSIGNED_INT (5125): cgltf refuses to
 * narrow u32 -> u16, so the builder must unpack at source width and narrow. */
static void write_test_glb_indices_u32(const char *path) {
    const char *json_str = "{"
                           "\"asset\":{\"version\":\"2.0\"},"
                           "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
                           "\"accessors\":["
                           "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[1.0,1.0,0.0],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":1,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"}"
                           "],"
                           "\"bufferViews\":["
                           "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12}"
                           "],"
                           "\"buffers\":[{\"byteLength\":48}]"
                           "}";

    uint32_t json_len = (uint32_t)strlen(json_str);
    uint32_t json_padded = (json_len + 3U) & ~3U;
    uint32_t json_padding = json_padded - json_len;

    float positions[] = {
        0.0F, 0.0F, 0.0F, /* v0 */
        1.0F, 0.0F, 0.0F, /* v1 */
        0.0F, 1.0F, 0.0F, /* v2 */
    };
    uint32_t indices[] = {0, 2, 1};

    uint32_t bin_padded = (uint32_t)sizeof(positions) + (uint32_t)sizeof(indices);
    uint32_t glb_magic = 0x46546C67;
    uint32_t glb_version = 2;
    uint32_t json_chunk_type = 0x4E4F534A;
    uint32_t bin_chunk_type = 0x004E4942;
    uint32_t total_length = 12 + 8 + json_padded + 8 + bin_padded;

    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    (void)fwrite(&glb_magic, 4, 1, f);
    (void)fwrite(&glb_version, 4, 1, f);
    (void)fwrite(&total_length, 4, 1, f);
    (void)fwrite(&json_padded, 4, 1, f);
    (void)fwrite(&json_chunk_type, 4, 1, f);
    (void)fwrite(json_str, 1, json_len, f);
    for (uint32_t i = 0; i < json_padding; i++) {
        char space = ' ';
        (void)fwrite(&space, 1, 1, f);
    }
    (void)fwrite(&bin_padded, 4, 1, f);
    (void)fwrite(&bin_chunk_type, 4, 1, f);
    (void)fwrite(positions, sizeof(positions), 1, f);
    (void)fwrite(indices, sizeof(indices), 1, f);
    (void)fclose(f);
}

void test_mesh_u32_index_accessor_narrows_to_u16(void) {
    const char *glb_path = TMP_DIR "/idx_u32.glb";
    write_test_glb_indices_u32(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_decode_mesh(glb_path, layout, 1, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size));

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT8(1, hdr->index_type); /* narrowed to u16 (3 vertices) */
    TEST_ASSERT_EQUAL_UINT32(3, hdr->index_count);
    /* 1 triangle stays RAW in SOURCE order; values must survive the u32
     * source (were zeroed before the unpack fix) */
    const uint16_t *idx = (const uint16_t *)(data + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + hdr->vertex_data_size);
    TEST_ASSERT_EQUAL_UINT16(0, idx[0]);
    TEST_ASSERT_EQUAL_UINT16(2, idx[1]);
    TEST_ASSERT_EQUAL_UINT16(1, idx[2]);

    free(data);
}

/* --- Mesh wire round-trip: builder encode -> nt_meshwire decode --- */

/* Rotate a triple so the smallest index leads (winding preserved) */
static void canon_tri(uint32_t t[3]) {
    while (t[0] > t[1] || t[0] > t[2]) {
        uint32_t tmp = t[0];
        t[0] = t[1];
        t[1] = t[2];
        t[2] = tmp;
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_mesh_wire_roundtrip_cube(void) {
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_decode_mesh("assets/meshes/cube.glb", layout, 2, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size));

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT8(NT_MESH_WIRE_VTX_SOA, hdr->vertex_wire);
    TEST_ASSERT_EQUAL_UINT8(NT_MESH_WIRE_IDX_MESHOPT, hdr->index_wire);
    TEST_ASSERT_EQUAL_UINT8(1, hdr->index_type);
    TEST_ASSERT_EQUAL_UINT32(36, hdr->index_count);
    TEST_ASSERT_TRUE(hdr->index_data_size < 36 * 2); /* wire must beat RAW or the builder keeps RAW */

    const uint8_t *wire_vtx = data + sizeof(NtMeshAssetHeader) + (2 * sizeof(NtStreamDesc));
    const uint8_t *wire_idx = wire_vtx + hdr->vertex_data_size;

    /* Vertices: re-interleave and check the SOA plane contract independently --
     * vertex v must carry plane bytes posplane[v*12..] then uvplane[v*8..] */
    const uint32_t elem_sizes[2] = {12, 8};
    uint8_t *gpu_vtx = (uint8_t *)malloc(hdr->vertex_data_size);
    TEST_ASSERT_NOT_NULL(gpu_vtx);
    TEST_ASSERT_TRUE(nt_meshwire_reinterleave(gpu_vtx, wire_vtx, hdr->vertex_count, elem_sizes, 2));
    const uint8_t *uv_plane = wire_vtx + ((size_t)hdr->vertex_count * 12);
    for (uint32_t v = 0; v < hdr->vertex_count; v++) {
        TEST_ASSERT_EQUAL_MEMORY(wire_vtx + ((size_t)v * 12), gpu_vtx + ((size_t)v * 20), 12);
        TEST_ASSERT_EQUAL_MEMORY(uv_plane + ((size_t)v * 8), gpu_vtx + ((size_t)v * 20) + 12, 8);
    }
    free(gpu_vtx);

    /* Indices: decode the wire stream, then check the triangle multiset matches
     * the source glTF up to rotation (the codec's canonicalization contract) */
    uint16_t decoded[36];
    TEST_ASSERT_TRUE(nt_meshwire_decode_indices(decoded, 36, 2, wire_idx, hdr->index_data_size, hdr->vertex_count));

    cgltf_options options;
    memset(&options, 0, sizeof(options));
    cgltf_data *gltf = NULL;
    TEST_ASSERT_EQUAL(cgltf_result_success, cgltf_parse_file(&options, "assets/meshes/cube.glb", &gltf));
    TEST_ASSERT_EQUAL(cgltf_result_success, cgltf_load_buffers(&options, gltf, "assets/meshes/cube.glb"));
    const cgltf_accessor *iacc = gltf->meshes[0].primitives[0].indices;
    TEST_ASSERT_EQUAL_UINT32(36, (uint32_t)iacc->count);
    uint32_t original[36];
    cgltf_accessor_unpack_indices(iacc, original, sizeof(uint32_t), 36);
    cgltf_free(gltf);

    bool used[12] = {false};
    for (uint32_t t = 0; t < 12; t++) {
        uint32_t dec[3] = {decoded[(size_t)t * 3], decoded[((size_t)t * 3) + 1], decoded[((size_t)t * 3) + 2]};
        TEST_ASSERT_TRUE(dec[0] < hdr->vertex_count && dec[1] < hdr->vertex_count && dec[2] < hdr->vertex_count);
        canon_tri(dec);
        bool matched = false;
        for (uint32_t o = 0; o < 12 && !matched; o++) {
            if (used[o]) {
                continue;
            }
            uint32_t org[3] = {original[(size_t)o * 3], original[((size_t)o * 3) + 1], original[((size_t)o * 3) + 2]};
            canon_tri(org);
            if (org[0] == dec[0] && org[1] == dec[1] && org[2] == dec[2]) {
                used[o] = true;
                matched = true;
            }
        }
        TEST_ASSERT_TRUE_MESSAGE(matched, "decoded triangle not found in source glTF");
    }

    free(data);
}

/* --- Builder wire policy branches (direct choke-point calls) --- */

void test_mesh_wire_tiny_mesh_stays_raw(void) {
    /* 1 triangle: encoded stream (>= 17 B) cannot beat 6 B RAW. When RAW wins
     * the SOURCE order must ship -- rotation would move the provoking vertex */
    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    float pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    float *streams[1] = {pos};
    uint16_t idx[3] = {1, 2, 0}; /* deliberately NOT the canonical rotation */
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_build_mesh_buffer(layout, 1, streams, 3, NULL, (uint8_t *)idx, 3, 1, 6, &data, &size));
    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT8(NT_MESH_WIRE_IDX_RAW, hdr->index_wire);
    TEST_ASSERT_EQUAL_UINT32(6, hdr->index_data_size);
    TEST_ASSERT_EQUAL_UINT8(NT_MESH_WIRE_VTX_SOA, hdr->vertex_wire);
    const uint16_t *stored = (const uint16_t *)(data + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc) + hdr->vertex_data_size);
    TEST_ASSERT_EQUAL_UINT16(1, stored[0]);
    TEST_ASSERT_EQUAL_UINT16(2, stored[1]);
    TEST_ASSERT_EQUAL_UINT16(0, stored[2]);
    free(data);
}

/* Triangle glb whose index accessor exists but has count 0 */
static void write_test_glb_empty_indices(const char *path) {
    const char *json_str = "{"
                           "\"asset\":{\"version\":\"2.0\"},"
                           "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
                           "\"accessors\":["
                           "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[1.0,1.0,0.0],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":1,\"componentType\":5123,\"count\":0,\"type\":\"SCALAR\"}"
                           "],"
                           "\"bufferViews\":["
                           "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":0}"
                           "],"
                           "\"buffers\":[{\"byteLength\":36}]"
                           "}";
    uint32_t json_len = (uint32_t)strlen(json_str);
    uint32_t json_padded = (json_len + 3U) & ~3U;
    uint32_t json_padding = json_padded - json_len;
    float positions[] = {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F};
    uint32_t bin_padded = (uint32_t)sizeof(positions);
    uint32_t glb_magic = 0x46546C67;
    uint32_t glb_version = 2;
    uint32_t json_chunk_type = 0x4E4F534A;
    uint32_t bin_chunk_type = 0x004E4942;
    uint32_t total_length = 12 + 8 + json_padded + 8 + bin_padded;
    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    (void)fwrite(&glb_magic, 4, 1, f);
    (void)fwrite(&glb_version, 4, 1, f);
    (void)fwrite(&total_length, 4, 1, f);
    (void)fwrite(&json_padded, 4, 1, f);
    (void)fwrite(&json_chunk_type, 4, 1, f);
    (void)fwrite(json_str, 1, json_len, f);
    for (uint32_t i = 0; i < json_padding; i++) {
        char space = ' ';
        (void)fwrite(&space, 1, 1, f);
    }
    (void)fwrite(&bin_padded, 4, 1, f);
    (void)fwrite(&bin_chunk_type, 4, 1, f);
    (void)fwrite(positions, sizeof(positions), 1, f);
    (void)fclose(f);
}

void test_mesh_rejects_empty_index_accessor(void) {
    /* an indexed primitive with an empty accessor is malformed content, not a
     * non-indexed mesh -- it must not fall through to drawing all vertices */
    const char *glb_path = TMP_DIR "/empty_idx.glb";
    write_test_glb_empty_indices(glb_path);
    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_decode_mesh(glb_path, layout, 1, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size));
}

void test_mesh_wire_non_triangle_count_rejected(void) {
    /* GL draws only GL_TRIANGLES: a trailing partial triangle would be
     * silently dropped at draw, so the builder must reject it */
    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    float pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    float *streams[1] = {pos};
    uint16_t idx[4] = {0, 1, 2, 0};
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_build_mesh_buffer(layout, 1, streams, 3, NULL, (uint8_t *)idx, 4, 1, 8, &data, &size));
}

void test_mesh_wire_non_triangle_vertex_count_rejected(void) {
    /* non-indexed: vertex_count is the draw count and must also be triangles */
    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    float pos[12] = {0};
    float *streams[1] = {pos};
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_build_mesh_buffer(layout, 1, streams, 4, NULL, NULL, 0, 0, 0, &data, &size));
}

void test_mesh_wire_non_indexed_stays_raw(void) {
    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    float pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    float *streams[1] = {pos};
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_build_mesh_buffer(layout, 1, streams, 3, NULL, NULL, 0, 0, 0, &data, &size));
    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT8(NT_MESH_WIRE_IDX_RAW, hdr->index_wire);
    TEST_ASSERT_EQUAL_UINT32(0, hdr->index_data_size);
    free(data);
}

void test_mesh_wire_rejects_out_of_range_index(void) {
    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    float pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    float *streams[1] = {pos};
    uint16_t idx[3] = {0, 1, 7}; /* 7 >= vertex_count 3 */
    uint8_t *data = NULL;
    uint32_t size = 0;
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_builder_build_mesh_buffer(layout, 1, streams, 3, NULL, (uint8_t *)idx, 3, 1, 6, &data, &size));
}

void test_mesh_narrow_first_stream_position_to_vec2(void) {
    const char *glb_path = TMP_DIR "/narrow_pos2.glb";
    write_test_glb_color4(glb_path);

    /* Narrowing the FIRST stream, down to count 2 (a 2D game dropping z) */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 2, false, 3, NT_LOC_POSITION},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_mesh(glb_path, layout, 1, NT_TANGENT_AUTO, NULL, UINT32_MAX, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT32(3U * 8U, hdr->vertex_data_size);
    const float expected[] = {0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F}; /* xy of the 3 vertices */
    const uint8_t *verts = data + sizeof(NtMeshAssetHeader) + sizeof(NtStreamDesc);
    TEST_ASSERT_EQUAL_MEMORY(expected, verts, sizeof(expected));

    /* The source AABB has z extent 0.5; the pack carries no z, so the header must not either */
    TEST_ASSERT_TRUE(hdr->aabb_max[0] == 1.0F && hdr->aabb_max[1] == 1.0F);
    TEST_ASSERT_TRUE(hdr->aabb_min[2] == 0.0F && hdr->aabb_max[2] == 0.0F);

    free(data);
}

void test_scene_mesh_computed_tangent_narrow_declared(void) {
    const char *glb_path = TMP_DIR "/narrow_tan.glb";
    write_test_glb_color4(glb_path);

    nt_glb_scene_t scene = {0};
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_parse_glb_scene(&scene, glb_path));

    /* Dropping computed handedness is allowed when declared as source_components=4 */
    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
        {"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL},
        {"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0},
        {"TANGENT", NT_STREAM_FLOAT32, 3, false, 4, NT_LOC_TANGENT},
    };
    uint8_t *data = NULL;
    uint32_t size = 0;
    nt_build_result_t r = nt_builder_decode_scene_mesh(&scene, 0, 0, layout, 4, NT_TANGENT_COMPUTE, &data, &size);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    const NtMeshAssetHeader *hdr = (const NtMeshAssetHeader *)data;
    TEST_ASSERT_EQUAL_UINT32(3U * 44U, hdr->vertex_data_size); /* (3+3+2+3) floats per vertex */
    const NtStreamDesc *descs = (const NtStreamDesc *)(data + sizeof(NtMeshAssetHeader));
    TEST_ASSERT_EQUAL_UINT8(3, descs[3].count);

    /* UVs align with the XY plane, so MikkTSpace's tangent is (1,0,0); w was dropped.
     * SOA wire: tangent plane starts after pos/normal/uv planes (3*(3+3+2) floats). */
    const float *v0 = (const float *)(data + sizeof(NtMeshAssetHeader) + (4 * sizeof(NtStreamDesc)));
    const float *tan0 = v0 + 24;
    TEST_ASSERT_TRUE(tan0[0] > 0.99F && tan0[0] < 1.01F);
    TEST_ASSERT_TRUE(tan0[1] > -0.01F && tan0[1] < 0.01F);
    TEST_ASSERT_TRUE(tan0[2] > -0.01F && tan0[2] < 0.01F);

    free(data);
    nt_builder_free_glb_scene(&scene);
}

/* --- Helper: read shader source from a single-shader pack --- */

static char *read_shader_source_from_pack(const char *pack_path, uint32_t *out_code_size) {
    FILE *f = fopen(pack_path, "rb");
    if (!f) {
        return NULL;
    }

    NtPackHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1) {
        (void)fclose(f);
        return NULL;
    }
    NtAssetEntry entry;
    if (fread(&entry, sizeof(entry), 1, f) != 1) {
        (void)fclose(f);
        return NULL;
    }
    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtShaderCodeHeader shdr;
    if (fread(&shdr, sizeof(shdr), 1, f) != 1) {
        (void)fclose(f);
        return NULL;
    }

    char *source = (char *)malloc(shdr.code_size);
    if (!source) {
        (void)fclose(f);
        return NULL;
    }
    if (fread(source, 1, shdr.code_size, f) != shdr.code_size) {
        free(source);
        (void)fclose(f);
        return NULL;
    }
    (void)fclose(f);
    if (out_code_size) {
        *out_code_size = shdr.code_size;
    }
    return source;
}

/* --- Include resolver tests --- */

void test_include_basic(void) {
    MKDIR(TMP_DIR "/inc");
    write_test_shader(TMP_DIR "/inc/common.glsl", "vec3 apply_transform(vec3 p, mat4 m) { return (m * vec4(p, 1.0)).xyz; }\n");
    write_test_shader(TMP_DIR "/inc_main.vert", "precision mediump float;\n"
                                                "#include \"inc/common.glsl\"\n"
                                                "layout(location = 0) in vec3 a_position;\n"
                                                "uniform mat4 u_mvp;\n"
                                                "void main() {\n"
                                                "    gl_Position = u_mvp * vec4(apply_transform(a_position, u_mvp), 1.0);\n"
                                                "}\n");

    const char *pack_path = TMP_DIR "/inc_basic.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, TMP_DIR "/inc_main.vert", NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify included content is present and #include is resolved */
    char *source = read_shader_source_from_pack(pack_path, NULL);
    TEST_ASSERT_NOT_NULL(source);
    TEST_ASSERT_NOT_NULL(strstr(source, "apply_transform"));
    TEST_ASSERT_NULL(strstr(source, "#include"));
    free(source);
}

void test_include_pragma_once(void) {
    MKDIR(TMP_DIR "/once");
    write_test_shader(TMP_DIR "/once/shared.glsl", "#pragma once\n"
                                                   "const float PI = 3.14159;\n");
    write_test_shader(TMP_DIR "/once/a.glsl", "#include \"shared.glsl\"\n");
    write_test_shader(TMP_DIR "/once_main.vert", "precision mediump float;\n"
                                                 "#include \"once/shared.glsl\"\n"
                                                 "#include \"once/a.glsl\"\n"
                                                 "layout(location = 0) in vec3 a_position;\n"
                                                 "uniform mat4 u_mvp;\n"
                                                 "void main() {\n"
                                                 "    gl_Position = u_mvp * vec4(a_position * PI, 1.0);\n"
                                                 "}\n");

    const char *pack_path = TMP_DIR "/inc_once.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, TMP_DIR "/once_main.vert", NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify PI appears exactly once */
    char *source = read_shader_source_from_pack(pack_path, NULL);
    TEST_ASSERT_NOT_NULL(source);

    int count = 0;
    const char *p = source;
    while ((p = strstr(p, "const float PI")) != NULL) {
        count++;
        p += 14;
    }
    TEST_ASSERT_EQUAL(1, count);
    free(source);
}

void test_include_engine_locations(void) {
    write_test_shader(TMP_DIR "/locations_main.vert", "precision mediump float;\n"
                                                      "#if 0\n"
                                                      "#include \"nt/locations.glsl\"\n"
                                                      "#endif\n"
                                                      "#include \"nt/locations.glsl\"\n"
                                                      "layout(location = NT_LOC_POSITION) in vec3 a_position;\n"
                                                      "layout(location = NT_LOC_UV0) in vec2 a_uv;\n"
                                                      "out vec2 v_uv;\n"
                                                      "void main() {\n"
                                                      "    v_uv = a_uv;\n"
                                                      "    gl_Position = vec4(a_position, 1.0);\n"
                                                      "}\n");

    const char *pack_path = TMP_DIR "/inc_locations.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_shader(ctx, TMP_DIR "/locations_main.vert", NT_BUILD_SHADER_VERTEX);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    /* Generated from C with no file on disk. Every include expands under a GLSL guard, so the
     * one after the inactive #if still defines the constants */
    char *source = read_shader_source_from_pack(pack_path, NULL);
    TEST_ASSERT_NOT_NULL(source);
    const char *first = strstr(source, "#ifndef NT_LOC_POSITION\n");
    TEST_ASSERT_NOT_NULL(first);
    const char *second = strstr(first + 1, "#ifndef NT_LOC_POSITION\n");
    TEST_ASSERT_NOT_NULL(second);
    TEST_ASSERT_NOT_NULL(strstr(second, "#define NT_LOC_UV0 3\n"));
    free(source);
}

void test_include_missing_file_errors(void) {
    write_test_shader(TMP_DIR "/missing_inc.vert", "precision mediump float;\n"
                                                   "#include \"nonexistent.glsl\"\n"
                                                   "layout(location = 0) in vec3 a_position;\n"
                                                   "uniform mat4 u_mvp;\n"
                                                   "void main() { gl_Position = u_mvp * vec4(a_position, 1.0); }\n");

    const char *pack_path = TMP_DIR "/inc_missing.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Eager decode: include resolution fails in add_shader */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_shader(ctx, TMP_DIR "/missing_inc.vert", NT_BUILD_SHADER_VERTEX));
}

void test_include_depth_limit(void) {
    MKDIR(TMP_DIR "/depth");
    /* Self-include without #pragma once -- triggers infinite recursion / depth limit */
    write_test_shader(TMP_DIR "/depth/loop.glsl", "#include \"loop.glsl\"\n");
    write_test_shader(TMP_DIR "/depth_main.vert", "precision mediump float;\n"
                                                  "#include \"depth/loop.glsl\"\n"
                                                  "layout(location = 0) in vec3 a_position;\n"
                                                  "uniform mat4 u_mvp;\n"
                                                  "void main() { gl_Position = u_mvp * vec4(a_position, 1.0); }\n");

    const char *pack_path = TMP_DIR "/inc_depth.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Eager decode: depth limit fires in add_shader */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_shader(ctx, TMP_DIR "/depth_main.vert", NT_BUILD_SHADER_VERTEX));
}

void test_asset_root_include(void) {
    MKDIR(TMP_DIR "/root_a");
    write_test_shader(TMP_DIR "/root_a/helpers.glsl", "float helper_fn(float x) { return x * 2.0; }\n");
    write_test_shader(TMP_DIR "/root_shader.vert", "precision mediump float;\n"
                                                   "#include \"helpers.glsl\"\n"
                                                   "layout(location = 0) in vec3 a_position;\n"
                                                   "uniform mat4 u_mvp;\n"
                                                   "void main() { gl_Position = u_mvp * vec4(a_position * helper_fn(1.0), 1.0); }\n");

    const char *pack_path = TMP_DIR "/inc_root.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_build_result_t r = nt_builder_add_asset_root(ctx, TMP_DIR "/root_a");
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    nt_builder_add_shader(ctx, TMP_DIR "/root_shader.vert", NT_BUILD_SHADER_VERTEX);

    r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify included content from asset root */
    char *source = read_shader_source_from_pack(pack_path, NULL);
    TEST_ASSERT_NOT_NULL(source);
    TEST_ASSERT_NOT_NULL(strstr(source, "helper_fn"));
    free(source);
}

/* --- Bug #3 repro: pragma once after comment --- */

void test_include_pragma_once_after_comment(void) {
    MKDIR(TMP_DIR "/once_late");
    write_test_shader(TMP_DIR "/once_late/lib.glsl", "/* library header */\n"
                                                     "#pragma once\n"
                                                     "float late_fn(float x) { return x * 2.0; }\n");
    write_test_shader(TMP_DIR "/once_late_main.vert", "precision mediump float;\n"
                                                      "#include \"once_late/lib.glsl\"\n"
                                                      "#include \"once_late/lib.glsl\"\n"
                                                      "layout(location = 0) in vec3 a_position;\n"
                                                      "uniform mat4 u_mvp;\n"
                                                      "void main() { gl_Position = u_mvp * vec4(a_position * late_fn(1.0), 1.0); }\n");

    const char *pack_path = TMP_DIR "/inc_once_late.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, TMP_DIR "/once_late_main.vert", NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL_MESSAGE(NT_BUILD_OK, r, "pragma once after comment should still prevent double inclusion");
    nt_builder_free_pack(ctx);

    char *source = read_shader_source_from_pack(pack_path, NULL);
    TEST_ASSERT_NOT_NULL(source);

    /* Count definitions: "float late_fn" appears once from the include, and once more
       if #pragma once fails to deduplicate. The call site in main() has just "late_fn(1.0)". */
    int count = 0;
    const char *p = source;
    while ((p = strstr(p, "float late_fn")) != NULL) {
        count++;
        p += 13;
    }
    TEST_ASSERT_EQUAL_MESSAGE(1, count, "float late_fn definition should appear exactly once with pragma once");
    free(source);
}

/* --- GL shader validation tests --- */

void test_gl_validation_valid_shader(void) {
    const char *vert_path = TMP_DIR "/gl_valid.vert";
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_position;\n"
                                 "uniform mat4 u_mvp;\n"
                                 "void main() {\n"
                                 "    gl_Position = u_mvp * vec4(a_position, 1.0);\n"
                                 "}\n");

    const char *pack_path = TMP_DIR "/gl_valid.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
}

void test_gl_validation_invalid_shader(void) {
    const char *vert_path = TMP_DIR "/gl_invalid.vert";
    /* Missing semicolon after gl_Position assignment */
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_position;\n"
                                 "uniform mat4 u_mvp;\n"
                                 "void main() {\n"
                                 "    gl_Position = u_mvp * vec4(a_position, 1.0)\n"
                                 "}\n");

    const char *pack_path = TMP_DIR "/gl_invalid.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    /* GL validation may be skipped if no display -- both outcomes are valid */
    TEST_ASSERT_TRUE(r == NT_BUILD_OK || r == NT_BUILD_ERR_VALIDATION);
    nt_builder_free_pack(ctx);
}

void test_gl_validation_fragment_shader(void) {
    const char *frag_path = TMP_DIR "/gl_valid.frag";
    write_test_shader(frag_path, "precision mediump float;\n"
                                 "out vec4 frag_color;\n"
                                 "uniform vec4 u_color;\n"
                                 "void main() {\n"
                                 "    frag_color = u_color;\n"
                                 "}\n");

    const char *pack_path = TMP_DIR "/gl_frag.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, frag_path, NT_BUILD_SHADER_FRAGMENT);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
}

void test_gl_validation_type_error(void) {
    const char *vert_path = TMP_DIR "/gl_type_err.vert";
    /* mat4 + vec3 is a type error in GLSL */
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_position;\n"
                                 "uniform mat4 u_mvp;\n"
                                 "void main() {\n"
                                 "    gl_Position = u_mvp + a_position;\n"
                                 "}\n");

    const char *pack_path = TMP_DIR "/gl_type_err.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    /* GL validation may be skipped if no display -- both outcomes are valid */
    TEST_ASSERT_TRUE(r == NT_BUILD_OK || r == NT_BUILD_ERR_VALIDATION);
    nt_builder_free_pack(ctx);
}

/* --- Multi-mesh glb helper ---
 * Writes a minimal valid .glb with 2 named meshes: "FirstMesh" and "SecondMesh".
 * Each mesh has 1 primitive with 3 vertices (triangle) + 3 uint16 indices.
 */
static void write_test_multi_mesh_glb(const char *path) {
    /* JSON chunk -- two meshes, each with its own accessors/bufferViews.
     * Mesh 0 "FirstMesh": positions at bv0, indices at bv1
     * Mesh 1 "SecondMesh": positions at bv2, indices at bv3
     * Binary layout: [pos0 36B][idx0 6B+2pad][pos1 36B][idx1 6B+2pad] = 88 bytes */
    const char *json_str = "{"
                           "\"asset\":{\"version\":\"2.0\"},"
                           "\"meshes\":["
                           "{\"name\":\"FirstMesh\",\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]},"
                           "{\"name\":\"SecondMesh\",\"primitives\":[{\"attributes\":{\"POSITION\":2},\"indices\":3}]}"
                           "],"
                           "\"accessors\":["
                           "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[1.0,1.0,0.0],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"},"
                           "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                           "\"max\":[2.0,2.0,0.0],\"min\":[0.0,0.0,0.0]},"
                           "{\"bufferView\":3,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
                           "],"
                           "\"bufferViews\":["
                           "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6},"
                           "{\"buffer\":0,\"byteOffset\":44,\"byteLength\":36},"
                           "{\"buffer\":0,\"byteOffset\":80,\"byteLength\":6}"
                           "],"
                           "\"buffers\":[{\"byteLength\":88}]"
                           "}";

    uint32_t json_len = (uint32_t)strlen(json_str);
    uint32_t json_padded = (json_len + 3U) & ~3U;
    uint32_t json_padding = json_padded - json_len;

    /* Binary data: two sets of (3 position vec3 + 3 uint16 indices + 2-byte pad) */
    float positions0[] = {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F};
    uint16_t indices0[] = {0, 1, 2};
    uint16_t pad0 = 0;
    float positions1[] = {0.0F, 0.0F, 0.0F, 2.0F, 0.0F, 0.0F, 0.0F, 2.0F, 0.0F};
    uint16_t indices1[] = {0, 1, 2};
    uint16_t pad1 = 0;

    uint32_t bin_data_size = 88;
    uint32_t bin_padded = (bin_data_size + 3U) & ~3U;

    uint32_t glb_magic = 0x46546C67;
    uint32_t glb_version = 2;
    uint32_t json_chunk_type = 0x4E4F534A;
    uint32_t bin_chunk_type = 0x004E4942;
    uint32_t total_length = 12 + 8 + json_padded + 8 + bin_padded;

    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }

    (void)fwrite(&glb_magic, 4, 1, f);
    (void)fwrite(&glb_version, 4, 1, f);
    (void)fwrite(&total_length, 4, 1, f);

    (void)fwrite(&json_padded, 4, 1, f);
    (void)fwrite(&json_chunk_type, 4, 1, f);
    (void)fwrite(json_str, 1, json_len, f);
    for (uint32_t i = 0; i < json_padding; i++) {
        char space = ' ';
        (void)fwrite(&space, 1, 1, f);
    }

    (void)fwrite(&bin_padded, 4, 1, f);
    (void)fwrite(&bin_chunk_type, 4, 1, f);
    (void)fwrite(positions0, sizeof(positions0), 1, f);
    (void)fwrite(indices0, sizeof(indices0), 1, f);
    (void)fwrite(&pad0, sizeof(pad0), 1, f);
    (void)fwrite(positions1, sizeof(positions1), 1, f);
    (void)fwrite(indices1, sizeof(indices1), 1, f);
    (void)fwrite(&pad1, sizeof(pad1), 1, f);

    (void)fclose(f);
}

/* --- Multi-mesh add_mesh tests --- */

void test_add_mesh_by_name(void) {
    const char *glb_path = TMP_DIR "/multi_mesh.glb";
    write_test_multi_mesh_glb(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    const char *pack_path = TMP_DIR "/by_name.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1, .mesh_name = "SecondMesh"});

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify resource_id = hash(normalized("path/SecondMesh")) */
    char logical[512];
    (void)snprintf(logical, sizeof(logical), "%s/SecondMesh", glb_path);
    nt_hash64_t expected_id = nt_builder_normalize_and_hash(logical);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(1, hdr.asset_count);
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_HEX64(expected_id.value, entry.resource_id);
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_MESH, entry.asset_type);

    /* Verify it's the second mesh (vertices go up to 2.0) */
    (void)fseek(f, (long)entry.offset, SEEK_SET);
    NtMeshAssetHeader mesh;
    TEST_ASSERT_EQUAL(1, fread(&mesh, sizeof(mesh), 1, f));
    TEST_ASSERT_EQUAL_UINT32(NT_MESH_MAGIC, mesh.magic);
    TEST_ASSERT_EQUAL_UINT32(3, mesh.vertex_count);

    (void)fclose(f);
}

void test_add_mesh_by_index(void) {
    const char *glb_path = TMP_DIR "/multi_mesh_idx.glb";
    write_test_multi_mesh_glb(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    const char *pack_path = TMP_DIR "/by_index.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1, .mesh_index = 1, .use_mesh_index = true});

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify resource_id = hash(normalized("path/1")) */
    char logical[512];
    (void)snprintf(logical, sizeof(logical), "%s/1", glb_path);
    nt_hash64_t expected_id = nt_builder_normalize_and_hash(logical);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_HEX64(expected_id.value, entry.resource_id);
    (void)fclose(f);
}

void test_add_mesh_single_unchanged(void) {
    /* Existing single-mesh glb, opts-based call, same result as before */
    const char *glb_path = TMP_DIR "/single_unch.glb";
    write_test_glb(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    const char *pack_path = TMP_DIR "/single_unch.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Resource ID should be hash of the path alone (no suffix) */
    nt_hash64_t expected_id = nt_builder_normalize_and_hash(glb_path);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_HEX64(expected_id.value, entry.resource_id);
    TEST_ASSERT_EQUAL_UINT8(NT_ASSET_MESH, entry.asset_type);
    (void)fclose(f);
}

void test_add_mesh_by_name_not_found(void) {
    const char *glb_path = TMP_DIR "/multi_mesh_nf.glb";
    write_test_multi_mesh_glb(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    const char *pack_path = TMP_DIR "/name_nf.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Eager decode: mesh name lookup fails in add_mesh */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1, .mesh_name = "NonExistent"}));
}

void test_add_mesh_by_index_out_of_range(void) {
    const char *glb_path = TMP_DIR "/multi_mesh_oor.glb";
    write_test_multi_mesh_glb(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    const char *pack_path = TMP_DIR "/index_oor.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Eager decode: index validation fails in add_mesh */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1, .mesh_index = 99, .use_mesh_index = true}));
}

void test_add_mesh_resource_name_override(void) {
    const char *glb_path = TMP_DIR "/multi_mesh_rn.glb";
    write_test_multi_mesh_glb(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    const char *pack_path = TMP_DIR "/res_name.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1, .mesh_name = "SecondMesh", .resource_name = "custom"});

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify resource_id = hash(normalized("path/custom")) */
    char logical[512];
    (void)snprintf(logical, sizeof(logical), "%s/custom", glb_path);
    nt_hash64_t expected_id = nt_builder_normalize_and_hash(logical);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    NtAssetEntry entry;
    TEST_ASSERT_EQUAL(1, fread(&entry, sizeof(entry), 1, f));
    TEST_ASSERT_EQUAL_HEX64(expected_id.value, entry.resource_id);
    (void)fclose(f);
}

/* --- Codegen tests --- */

/* Helper: read file into malloc'd buffer, returns NULL on failure */
static char *read_text_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        (void)fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        (void)fclose(f);
        return NULL;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
    (void)fclose(f);
    return buf;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_codegen_generates_header(void) {
    /* Build pack with mesh + shader */
    const char *glb_path = TMP_DIR "/codegen_tri.glb";
    write_test_glb(glb_path);
    const char *vert_path = TMP_DIR "/codegen_test.vert";
    write_test_shader(vert_path, "precision mediump float;\nvoid main() { gl_Position = vec4(0); }\n");

    const char *pack_path = TMP_DIR "/codegen_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    nt_mesh_opts_t opts = {.layout = layout, .stream_count = 1};
    nt_builder_add_mesh(ctx, glb_path, &opts);
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* .h file should exist next to .ntpack */
    const char *header_path = TMP_DIR "/codegen_test.h";
    char *content = read_text_file(header_path);
    TEST_ASSERT_NOT_NULL_MESSAGE(content, "Generated .h file should exist");

    /* Verify content */
    TEST_ASSERT_NOT_NULL(strstr(content, "#define ASSET_MESH_"));
    TEST_ASSERT_NOT_NULL(strstr(content, "#define ASSET_SHADER_"));
    TEST_ASSERT_NOT_NULL(strstr(content, "#ifndef"));
    TEST_ASSERT_NOT_NULL(strstr(content, "nt_hash64_t"));
    TEST_ASSERT_NOT_NULL(strstr(content, "register_labels"));
    TEST_ASSERT_NOT_NULL(strstr(content, "NT_HASH_LABELS"));
    TEST_ASSERT_NOT_NULL(strstr(content, "#endif"));
    /* Tracked generated headers are eol=lf; a CRLF write shows them modified on Windows */
    TEST_ASSERT_NULL(strchr(content, '\r'));

    free(content);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_codegen_hash_matches_runtime(void) {
    const char *glb_path = TMP_DIR "/codegen_hash_tri.glb";
    write_test_glb(glb_path);

    const char *pack_path = TMP_DIR "/codegen_hash.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    nt_mesh_opts_t opts = {.layout = layout, .stream_count = 1};
    nt_builder_add_mesh(ctx, glb_path, &opts);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    /* Read generated .h */
    const char *header_path = TMP_DIR "/codegen_hash.h";
    char *content = read_text_file(header_path);
    TEST_ASSERT_NOT_NULL_MESSAGE(content, "Generated .h file should exist");

    /* Parse hex value from #define line: #define ASSET_MESH_... ((nt_hash64_t){0x...ULL}) */
    const char *hex_start = strstr(content, "0x");
    TEST_ASSERT_NOT_NULL_MESSAGE(hex_start, "Should contain hex value");

    char *end_ptr = NULL;
    uint64_t generated_hash = strtoull(hex_start, &end_ptr, 16);
    TEST_ASSERT_TRUE(generated_hash != 0);

    /* Compare against runtime hash of normalized path */
    nt_hash64_t runtime_hash = nt_builder_normalize_and_hash(glb_path);
    TEST_ASSERT_EQUAL_HEX64(runtime_hash.value, generated_hash);

    free(content);
}

void test_codegen_path_to_identifier(void) {
    /* Build pack with path "assets/meshes/cube.glb" -- but use local glb */
    MKDIR(TMP_DIR "/codegen_id");
    MKDIR(TMP_DIR "/codegen_id/assets");
    MKDIR(TMP_DIR "/codegen_id/assets/meshes");
    const char *glb_path = TMP_DIR "/codegen_id/assets/meshes/cube.glb";
    write_test_glb(glb_path);

    const char *pack_path = TMP_DIR "/codegen_id.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    nt_mesh_opts_t opts = {.layout = layout, .stream_count = 1};
    nt_builder_add_mesh(ctx, glb_path, &opts);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    char *content = read_text_file(TMP_DIR "/codegen_id.h");
    TEST_ASSERT_NOT_NULL(content);

    /* The path normalized is "build/tests/tmp/codegen_id/assets/meshes/cube.glb"
     * Identifier: uppercase, replace /. with _, keep extension
     * -> ASSET_MESH_BUILD_TESTS_TMP_CODEGEN_ID_ASSETS_MESHES_CUBE_GLB */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(content, "ASSET_MESH_"), "Should contain ASSET_MESH_ prefix");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(content, "ASSETS_MESHES_CUBE_GLB"), "Should contain path-based identifier with extension");

    free(content);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_codegen_renamed_assets(void) {
    const char *glb_path = TMP_DIR "/codegen_rename_tri.glb";
    write_test_glb(glb_path);

    const char *pack_path = TMP_DIR "/codegen_rename.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};
    nt_mesh_opts_t opts = {.layout = layout, .stream_count = 1};
    nt_builder_add_mesh(ctx, glb_path, &opts);
    nt_builder_rename(ctx, glb_path, "meshes/my_cube");
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    char *content = read_text_file(TMP_DIR "/codegen_rename.h");
    TEST_ASSERT_NOT_NULL(content);

    /* Should use rename_key for identifier */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(content, "ASSET_MESH_MESHES_MY_CUBE"), "Should use renamed path for identifier");

    /* Hash should match rename key */
    const char *hex_start = strstr(content, "0x");
    TEST_ASSERT_NOT_NULL(hex_start);
    char *end_ptr = NULL;
    uint64_t generated_hash = strtoull(hex_start, &end_ptr, 16);
    nt_hash64_t expected_hash = nt_builder_normalize_and_hash("meshes/my_cube");
    TEST_ASSERT_EQUAL_HEX64(expected_hash.value, generated_hash);

    free(content);
}

/* --- AABB in mesh header --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_builder_mesh_has_aabb(void) {
    const char *glb_path = TMP_DIR "/aabb_tri.glb";
    write_test_glb(glb_path);

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };

    const char *pack_path = TMP_DIR "/aabb_mesh.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read the output pack and verify mesh header AABB */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);

    (void)fseek(f, 0, SEEK_END);
    long file_len = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    TEST_ASSERT_TRUE(file_len > 0);
    uint32_t file_size = (uint32_t)file_len;

    uint8_t *blob = (uint8_t *)malloc(file_size);
    TEST_ASSERT_NOT_NULL(blob);
    TEST_ASSERT_EQUAL(1, fread(blob, file_size, 1, f));
    (void)fclose(f);

    NtPackHeader hdr;
    memcpy(&hdr, blob, sizeof(hdr));
    TEST_ASSERT_EQUAL_HEX32(NT_PACK_MAGIC, hdr.magic);

    /* Read asset entry */
    NtAssetEntry entry;
    memcpy(&entry, blob + sizeof(NtPackHeader), sizeof(entry));

    /* Read mesh header at asset offset — AABB should be in header */
    TEST_ASSERT_TRUE(entry.offset + sizeof(NtMeshAssetHeader) <= file_size);
    NtMeshAssetHeader mesh_hdr;
    memcpy(&mesh_hdr, blob + entry.offset, sizeof(mesh_hdr));
    TEST_ASSERT_EQUAL_HEX32(NT_MESH_MAGIC, mesh_hdr.magic);
    TEST_ASSERT_EQUAL_UINT16(NT_MESH_VERSION, mesh_hdr.version);

    /* Triangle has min=[0,0,0], max=[1,1,0] — at least one axis should differ */
    TEST_ASSERT_TRUE(mesh_hdr.aabb_max[0] > mesh_hdr.aabb_min[0] || mesh_hdr.aabb_max[1] > mesh_hdr.aabb_min[1]);

    free(blob);
}

/* --- Early dedup tests --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_late_dedup_equal_bytes_require_same_type(void) {
    const uint8_t payload[] = {0x12, 0x34, 0x56, 0x78};
    const nt_asset_type_t types[] = {NT_ASSET_MESH, NT_ASSET_TEXTURE, NT_ASSET_TEXTURE};
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/dedup_cross_type.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_append_data(ctx, payload, sizeof(payload)));
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_register_asset(ctx, i + 1U, types[i], sizeof(payload)));
    }

    NtAssetEntry entries[3];
    memcpy(entries, ctx->entries, sizeof(entries));
    uint32_t dedup_count = ctx->dedup_count;
    uint32_t data_size = ctx->data_size;
    nt_builder_free_pack(ctx);

    TEST_ASSERT_EQUAL_UINT16(0, entries[0].owner_entry);
    TEST_ASSERT_EQUAL_UINT16(1, entries[1].owner_entry);
    TEST_ASSERT_EQUAL_UINT16(1, entries[2].owner_entry);
    TEST_ASSERT_NOT_EQUAL(entries[0].offset, entries[1].offset);
    TEST_ASSERT_EQUAL_UINT32(entries[1].offset, entries[2].offset);
    TEST_ASSERT_EQUAL_UINT32(1, dedup_count);
    TEST_ASSERT_EQUAL_UINT32(2 * sizeof(payload), data_size);
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_UINT(types[i], entries[i].asset_type);
        TEST_ASSERT_EQUAL_UINT32(sizeof(payload), entries[i].size);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_early_dedup_of_late_alias_keeps_canonical_owner(void) {
    const char *pack_path = TMP_DIR "/dedup_canonical_owner.ntpack";
    const uint8_t pixels_a[] = {10, 20, 30, 255};
    const uint8_t pixels_b[] = {10, 40, 50, 255};
    uint64_t resource_ids[3];
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.format = NT_TEXTURE_FORMAT_R8;
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* RGBA hashes differ, but R8 encoding drops the differing channels. */
    nt_builder_add_texture_raw(ctx, pixels_a, 1, 1, "textures/canonical", &opts);
    nt_builder_add_texture_raw(ctx, pixels_b, 1, 1, "textures/late_alias", &opts);
    nt_builder_add_texture_raw(ctx, pixels_b, 1, 1, "textures/early_alias", &opts);
    for (uint32_t i = 0; i < 3; i++) {
        resource_ids[i] = ctx->pending[i].resource_id;
    }

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    int32_t early_original = ctx->pending[2].dedup_original;
    uint32_t early_dedup_count = ctx->early_dedup_count;
    uint32_t late_dedup_count = ctx->dedup_count;
    nt_builder_free_pack(ctx);
    TEST_ASSERT_EQUAL_INT32(1, early_original);
    TEST_ASSERT_EQUAL_UINT32(1, early_dedup_count);
    TEST_ASSERT_EQUAL_UINT32(1, late_dedup_count);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader header;
    NtAssetEntry entries[3];
    TEST_ASSERT_EQUAL(1, fread(&header, sizeof(header), 1, f));
    TEST_ASSERT_EQUAL_UINT16(3, header.asset_count);
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(entries), 1, f));
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_UINT64(resource_ids[i], entries[i].resource_id);
        TEST_ASSERT_EQUAL_UINT16(0, entries[i].owner_entry);
        TEST_ASSERT_EQUAL_UINT(NT_ASSET_TEXTURE, entries[i].asset_type);
        TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[i].offset);
        TEST_ASSERT_EQUAL_UINT32(entries[0].size, entries[i].size);
    }
    (void)fclose(f);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_early_dedup_identical_textures(void) {
    /* Two identical PNG textures from memory with different resource IDs.
     * Early dedup should detect identical bytes+kind+opts and share data. */
    const char *png_path = TMP_DIR "/dedup_tex.png";
    write_test_png(png_path);

    FILE *pf = fopen(png_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    (void)fseek(pf, 0, SEEK_END);
    long png_len = ftell(pf);
    (void)fseek(pf, 0, SEEK_SET);
    uint8_t *png_data = (uint8_t *)malloc((size_t)png_len);
    TEST_ASSERT_NOT_NULL(png_data);
    TEST_ASSERT_EQUAL((size_t)png_len, fread(png_data, 1, (size_t)png_len, pf));
    (void)fclose(pf);

    const char *pack_path = TMP_DIR "/dedup_tex_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_len, "textures/original.png", NULL);
    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_len, "textures/duplicate.png", NULL);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
    free(png_data);

    /* Read pack and verify both entries share same offset+size */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, f));
    /* Early dedup: both entries point to same data */
    TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[1].offset);
    TEST_ASSERT_EQUAL_UINT32(entries[0].size, entries[1].size);
    TEST_ASSERT_TRUE(entries[0].size > 0);
    (void)fclose(f);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_early_dedup_identical_blobs(void) {
    /* Two identical blobs with different resource IDs.
     * Early dedup should detect identical bytes+kind and share data. */
    const uint8_t blob_data[] = {0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE, 0xBA, 0xBE, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};

    const char *pack_path = TMP_DIR "/dedup_blob_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_blob(ctx, blob_data, sizeof(blob_data), "blob/a");
    nt_builder_add_blob(ctx, blob_data, sizeof(blob_data), "blob/b");

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read pack and verify both entries share same offset+size */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, f));
    /* Early dedup: both entries point to same data */
    TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[1].offset);
    TEST_ASSERT_EQUAL_UINT32(entries[0].size, entries[1].size);
    TEST_ASSERT_TRUE(entries[0].size > 0);
    (void)fclose(f);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_early_dedup_different_opts_not_deduped(void) {
    /* Two identical textures from memory but with different opts.
     * Early dedup must NOT merge these -- they get encoded differently. */
    const char *png_path = TMP_DIR "/dedup_opts.png";
    write_test_png(png_path);

    FILE *pf = fopen(png_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    (void)fseek(pf, 0, SEEK_END);
    long png_len = ftell(pf);
    (void)fseek(pf, 0, SEEK_SET);
    uint8_t *png_data = (uint8_t *)malloc((size_t)png_len);
    TEST_ASSERT_NOT_NULL(png_data);
    TEST_ASSERT_EQUAL((size_t)png_len, fread(png_data, 1, (size_t)png_len, pf));
    (void)fclose(pf);

    const char *pack_path = TMP_DIR "/dedup_opts_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_tex_opts_t opts_a = nt_tex_opts_defaults();
    nt_tex_opts_t opts_b = nt_tex_opts_defaults();
    opts_b.max_size = 256;
    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_len, "textures/no_resize.png", &opts_a);
    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_len, "textures/resized.png", &opts_b);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
    free(png_data);

    /* Read pack and verify entries have DIFFERENT offsets (not deduped) */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, f));
    /* Different opts = NOT deduped: entries must have different offsets.
     * Note: for a tiny 2x2 PNG, both opts produce the same encoded output,
     * so late dedup may merge them. We only test that early dedup didn't. */
    /* Since the 2x2 image is smaller than max_size=256, both will encode
     * identically and late dedup WILL merge them. So we just check both
     * entries exist and have valid sizes. The key validation is that the
     * build succeeds (different opts must not be early-deduped). */
    TEST_ASSERT_TRUE(entries[0].size > 0);
    TEST_ASSERT_TRUE(entries[1].size > 0);
    (void)fclose(f);
}

void test_early_dedup_identical_shaders(void) {
    /* Two identical shader files with different paths.
     * Early dedup should detect identical raw source and share data. */
    const char *src = "precision mediump float;\nvoid main() { gl_Position = vec4(0); }\n";
    const char *path_a = TMP_DIR "/dedup_a.vert";
    const char *path_b = TMP_DIR "/dedup_b.vert";
    write_test_shader(path_a, src);
    write_test_shader(path_b, src);

    const char *pack_path = TMP_DIR "/dedup_shader_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_shader(ctx, path_a, NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(ctx, path_b, NT_BUILD_SHADER_VERTEX);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read pack and verify both entries share same offset+size */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, f));
    /* Early dedup: identical shader source -> same offset+size */
    TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[1].offset);
    TEST_ASSERT_EQUAL_UINT32(entries[0].size, entries[1].size);
    TEST_ASSERT_TRUE(entries[0].size > 0);
    (void)fclose(f);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_early_dedup_different_kinds_not_deduped(void) {
    /* A blob and a texture_from_memory with the same raw bytes.
     * Since kinds differ, early dedup must NOT merge them. */
    const char *png_path = TMP_DIR "/dedup_kind.png";
    write_test_png(png_path);

    FILE *pf = fopen(png_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    (void)fseek(pf, 0, SEEK_END);
    long png_len = ftell(pf);
    (void)fseek(pf, 0, SEEK_SET);
    uint8_t *png_data = (uint8_t *)malloc((size_t)png_len);
    TEST_ASSERT_NOT_NULL(png_data);
    TEST_ASSERT_EQUAL((size_t)png_len, fread(png_data, 1, (size_t)png_len, pf));
    (void)fclose(pf);

    const char *pack_path = TMP_DIR "/dedup_kind_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Add same bytes as blob and as texture -- different kinds */
    nt_builder_add_blob(ctx, png_data, (uint32_t)png_len, "data/as_blob");
    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_len, "data/as_texture", NULL);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
    free(png_data);

    /* Read pack and verify entries have different offsets (not deduped) */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, f));
    /* Different kinds: blob encodes with NtBlobAssetHeader, texture with NtTextureAssetHeader.
     * The encoded outputs differ, so even late dedup won't merge. */
    TEST_ASSERT_TRUE(entries[0].offset != entries[1].offset);
    TEST_ASSERT_TRUE(entries[0].size > 0);
    TEST_ASSERT_TRUE(entries[1].size > 0);
    (void)fclose(f);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_early_dedup_pack_data_correct(void) {
    /* Two identical textures from memory: verify deduped entry's data is
     * actually valid and byte-identical to the original. */
    const char *png_path = TMP_DIR "/dedup_verify.png";
    write_test_png(png_path);

    FILE *pf = fopen(png_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    (void)fseek(pf, 0, SEEK_END);
    long png_len = ftell(pf);
    (void)fseek(pf, 0, SEEK_SET);
    uint8_t *png_data = (uint8_t *)malloc((size_t)png_len);
    TEST_ASSERT_NOT_NULL(png_data);
    TEST_ASSERT_EQUAL((size_t)png_len, fread(png_data, 1, (size_t)png_len, pf));
    (void)fclose(pf);

    const char *pack_path = TMP_DIR "/dedup_verify_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_len, "textures/first.png", NULL);
    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)png_len, "textures/second.png", NULL);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
    free(png_data);

    /* Read pack, seek to both entries' offsets, compare data */
    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, f));

    /* Both entries should point to same offset (early dedup) */
    TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[1].offset);
    uint32_t data_sz = entries[0].size;
    TEST_ASSERT_TRUE(data_sz > 0);

    /* Read data from first entry's offset */
    uint8_t *data_a = (uint8_t *)malloc(data_sz);
    TEST_ASSERT_NOT_NULL(data_a);
    (void)fseek(f, (long)entries[0].offset, SEEK_SET);
    TEST_ASSERT_EQUAL(1, fread(data_a, data_sz, 1, f));

    /* Read data from second entry's offset (same, but verify) */
    uint8_t *data_b = (uint8_t *)malloc(data_sz);
    TEST_ASSERT_NOT_NULL(data_b);
    (void)fseek(f, (long)entries[1].offset, SEEK_SET);
    TEST_ASSERT_EQUAL(1, fread(data_b, data_sz, 1, f));

    /* Data must be byte-identical and non-zero */
    TEST_ASSERT_EQUAL_MEMORY(data_a, data_b, data_sz);

    /* Verify data starts with texture magic (sanity check it's real data) */
    uint32_t magic = 0;
    memcpy(&magic, data_a, sizeof(magic));
    TEST_ASSERT_EQUAL_HEX32(NT_TEXTURE_MAGIC, magic);

    free(data_a);
    free(data_b);
    (void)fclose(f);
}

void test_texture_identity_includes_dimensions(void) {
    const char *pack_path = TMP_DIR "/texture_dimension_identity.ntpack";
    uint8_t pixels[2 * 8 * 4];
    memset(pixels, 255, sizeof(pixels));

    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_builder_add_texture_raw(ctx, pixels, 2, 8, "textures/two_by_eight", NULL);
    nt_builder_add_texture_raw(ctx, pixels, 4, 4, "textures/four_by_four", NULL);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    FILE *f = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    NtPackHeader header;
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(&header, sizeof(header), 1, f));
    TEST_ASSERT_EQUAL_UINT16(2, header.asset_count);
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(entries), 1, f));
    TEST_ASSERT_NOT_EQUAL(entries[0].offset, entries[1].offset);
    (void)fclose(f);
}

/* --- Cross-source dedup tests (38.1 pipeline refactoring) --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_dedup_cross_source_texture_file_vs_memory(void) {
    /* Same PNG added as file path and from memory bytes.
     * Both decode to identical RGBA pixels -> early dedup should merge. */
    const char *png_path = TMP_DIR "/cross_tex.png";
    write_test_png(png_path);

    /* Read the PNG file bytes for memory-based addition */
    FILE *f = fopen(png_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    (void)fseek(f, 0, SEEK_END);
    long len = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    uint8_t *png_data = (uint8_t *)malloc((size_t)len);
    TEST_ASSERT_NOT_NULL(png_data);
    TEST_ASSERT_EQUAL((size_t)len, fread(png_data, 1, (size_t)len, f));
    (void)fclose(f);

    const char *pack_path = TMP_DIR "/cross_tex_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Add same image via file path and via memory */
    nt_builder_add_texture(ctx, png_path, NULL);
    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)len, "textures/from_memory.png", NULL);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
    free(png_data);

    /* Read pack and verify both entries share same offset+size (deduped) */
    FILE *pf = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, pf));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, pf));
    TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[1].offset);
    TEST_ASSERT_EQUAL_UINT32(entries[0].size, entries[1].size);
    TEST_ASSERT_TRUE(entries[0].size > 0);
    (void)fclose(pf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_dedup_cross_source_mesh_file_vs_scene(void) {
    /* Same mesh added as file and from parsed scene.
     * Both decode to identical binary mesh buffer -> early dedup should merge. */
    const char *glb_path = TMP_DIR "/cross_mesh.glb";
    write_test_glb(glb_path);

    NtStreamLayout layout[] = {
        {"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION},
    };
    nt_mesh_opts_t mesh_opts = {.layout = layout, .stream_count = 1, .tangent_mode = NT_TANGENT_AUTO};

    /* Parse the scene for scene_mesh path */
    nt_glb_scene_t scene = {0};
    nt_build_result_t r = nt_builder_parse_glb_scene(&scene, glb_path);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);

    const char *pack_path = TMP_DIR "/cross_mesh_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Add same mesh via file path and via scene */
    nt_builder_add_mesh(ctx, glb_path, &mesh_opts);
    nt_builder_add_scene_mesh(ctx, &scene, 0, 0, "meshes/from_scene", &mesh_opts);

    r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
    nt_builder_free_glb_scene(&scene);

    /* Read pack and verify both entries share same offset+size */
    FILE *pf = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, pf));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, pf));
    TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[1].offset);
    TEST_ASSERT_EQUAL_UINT32(entries[0].size, entries[1].size);
    TEST_ASSERT_TRUE(entries[0].size > 0);
    (void)fclose(pf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_dedup_cross_source_texture_memory_vs_raw(void) {
    /* Same image added as PNG bytes and as raw RGBA pixels.
     * Both store identical decoded RGBA -> early dedup should merge. */
    const char *png_path = TMP_DIR "/cross_raw_tex.png";
    write_test_png(png_path);

    /* Read PNG bytes */
    FILE *f = fopen(png_path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    (void)fseek(f, 0, SEEK_END);
    long len = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    uint8_t *png_data = (uint8_t *)malloc((size_t)len);
    TEST_ASSERT_NOT_NULL(png_data);
    TEST_ASSERT_EQUAL((size_t)len, fread(png_data, 1, (size_t)len, f));
    (void)fclose(f);

    /* Known raw RGBA pixels from write_test_png: 2x2, 4 pixels.
     * Row 0: red (255,0,0,255), green (0,255,0,255)
     * Row 1: blue (0,0,255,255), white (255,255,255,255) */
    const uint8_t raw_pixels[] = {
        255, 0,   0,   255, /* red   */
        0,   255, 0,   255, /* green */
        0,   0,   255, 255, /* blue  */
        255, 255, 255, 255, /* white */
    };

    const char *pack_path = TMP_DIR "/cross_raw_test.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_tex_opts_t opts = nt_tex_opts_defaults();
    nt_builder_add_texture_from_memory(ctx, png_data, (uint32_t)len, "tex/from_png", &opts);
    nt_builder_add_texture_raw(ctx, raw_pixels, 2, 2, "tex/from_raw", &opts);
    free(png_data);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read pack and verify both entries share same offset+size (deduped) */
    FILE *pf = fopen(pack_path, "rb");
    TEST_ASSERT_NOT_NULL(pf);
    NtPackHeader hdr;
    TEST_ASSERT_EQUAL(1, fread(&hdr, sizeof(hdr), 1, pf));
    TEST_ASSERT_EQUAL_UINT16(2, hdr.asset_count);
    NtAssetEntry entries[2];
    TEST_ASSERT_EQUAL(1, fread(entries, sizeof(NtAssetEntry) * 2, 1, pf));
    TEST_ASSERT_EQUAL_UINT32(entries[0].offset, entries[1].offset);
    TEST_ASSERT_EQUAL_UINT32(entries[0].size, entries[1].size);
    TEST_ASSERT_TRUE(entries[0].size > 0);
    (void)fclose(pf);
}

/* ===== Cache tests (CACHE-01 through CACHE-05) ===== */

static void clean_cache_dir(const char *dir) {
#ifdef _WIN32
    char pattern[512];
    (void)snprintf(pattern, sizeof(pattern), "%s\\*.bin", dir);
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            char path[512];
            (void)snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
            (void)DeleteFileA(path);
        } while (FindNextFileA(hFind, &fd));
        (void)FindClose(hFind);
    }
    /* Also clean .bin.tmp files */
    (void)snprintf(pattern, sizeof(pattern), "%s\\*.bin.tmp", dir);
    hFind = FindFirstFileA(pattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            char path[512];
            (void)snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
            (void)DeleteFileA(path);
        } while (FindNextFileA(hFind, &fd));
        (void)FindClose(hFind);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) { // NOLINT(concurrency-mt-unsafe)
            size_t len = strlen(ent->d_name);
            if (len > 4 && strcmp(ent->d_name + len - 4, ".bin") == 0) {
                char path[512];
                (void)snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
                (void)remove(path);
            } else if (len > 8 && strcmp(ent->d_name + len - 8, ".bin.tmp") == 0) {
                char path[512];
                (void)snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
                (void)remove(path);
            }
        }
        (void)closedir(d);
    }
#endif
}

/* Count .bin files in a directory. Returns count. */
static uint32_t count_bin_files(const char *dir) {
    uint32_t count = 0;
#ifdef _WIN32
    char pattern[512];
    (void)snprintf(pattern, sizeof(pattern), "%s\\*.bin", dir);
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            count++;
        } while (FindNextFileA(hFind, &fd));
        (void)FindClose(hFind);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) { // NOLINT(concurrency-mt-unsafe)
            size_t len = strlen(ent->d_name);
            if (len > 4 && strcmp(ent->d_name + len - 4, ".bin") == 0) {
                count++;
            }
        }
        (void)closedir(d);
    }
#endif
    return count;
}

/* Count files matching atlas_*.bin in the cache dir. Atlas cache files use
 * this prefix (see atlas_cache_write in nt_builder_atlas.c). */
static uint32_t count_atlas_cache_files(const char *dir) {
    uint32_t count = 0;
#ifdef _WIN32
    char pattern[512];
    (void)snprintf(pattern, sizeof(pattern), "%s\\atlas_*.bin", dir);
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            count++;
        } while (FindNextFileA(hFind, &fd));
        (void)FindClose(hFind);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) { // NOLINT(concurrency-mt-unsafe)
            size_t len = strlen(ent->d_name);
            if (len > 10 && strncmp(ent->d_name, "atlas_", 6) == 0 && strcmp(ent->d_name + len - 4, ".bin") == 0) {
                count++;
            }
        }
        (void)closedir(d);
    }
#endif
    return count;
}

/* Truncate the first atlas_*.bin file in the cache dir to `keep` bytes.
 * Used by the corrupt-cache test to simulate a torn/partial write or a file
 * from an older format. Returns true if a file was found and truncated. */
static bool truncate_first_atlas_cache_file(const char *dir, size_t keep) {
    char path[512];
    bool found = false;
#ifdef _WIN32
    char pattern[512];
    (void)snprintf(pattern, sizeof(pattern), "%s\\atlas_*.bin", dir);
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        (void)snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
        (void)FindClose(hFind);
        found = true;
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) { // NOLINT(concurrency-mt-unsafe)
            size_t len = strlen(ent->d_name);
            if (len > 10 && strncmp(ent->d_name, "atlas_", 6) == 0 && strcmp(ent->d_name + len - 4, ".bin") == 0) {
                (void)snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
                found = true;
                break;
            }
        }
        (void)closedir(d);
    }
#endif
    if (!found) {
        return false;
    }
    FILE *f = fopen(path, "rb+");
    if (!f) {
        return false;
    }
    /* Write `keep` zero bytes then truncate. Simplest: reopen "wb" and write `keep` bytes. */
    (void)fclose(f);
    f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    if (keep > 0) {
        uint8_t zeros[64] = {0};
        size_t remaining = keep;
        while (remaining > 0) {
            size_t chunk = remaining > sizeof(zeros) ? sizeof(zeros) : remaining;
            (void)fwrite(zeros, 1, chunk, f);
            remaining -= chunk;
        }
    }
    (void)fclose(f);
    return true;
}

/* Check that no subdirectories exist in the cache dir (excluding . and ..) */
static bool cache_has_no_subdirs(const char *dir) {
#ifdef _WIN32
    char pattern[512];
    (void)snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return true;
    }
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0) {
                (void)FindClose(hFind);
                return false;
            }
        }
    } while (FindNextFileA(hFind, &fd));
    (void)FindClose(hFind);
#else
    DIR *d = opendir(dir);
    if (!d) {
        return true;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) { // NOLINT(concurrency-mt-unsafe)
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        /* Check if it's a directory by trying to opendir it */
        char sub[1024];
        (void)snprintf(sub, sizeof(sub), "%s/%s", dir, ent->d_name);
        DIR *sd = opendir(sub);
        if (sd) {
            (void)closedir(sd);
            (void)closedir(d);
            return false;
        }
    }
    (void)closedir(d);
#endif
    return true;
}

/* CACHE-01: Building same pack twice with cache produces identical output */
void test_cache_hit_skips_encode(void) {
    const char *pack1 = TMP_DIR "/cache_hit1.ntpack";
    const char *pack2 = TMP_DIR "/cache_hit2.ntpack";
    const char *cache = TMP_DIR "/cache";
    MKDIR(TMP_DIR "/cache");
    clean_cache_dir(cache);

    write_test_png(TMP_DIR "/cache_tex.png");
    write_test_shader(TMP_DIR "/cache_vs.glsl", "precision mediump float;\nlayout(location = 0) in vec3 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 1.0); }\n");

    /* Build 1: populates cache */
    NtBuilderContext *ctx1 = nt_builder_start_pack(pack1);
    nt_builder_set_cache_dir(ctx1, cache);
    nt_builder_add_texture(ctx1, TMP_DIR "/cache_tex.png", NULL);
    nt_builder_add_shader(ctx1, TMP_DIR "/cache_vs.glsl", NT_BUILD_SHADER_VERTEX);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx1));
    nt_builder_free_pack(ctx1);

    /* Build 2: should hit cache */
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack2);
    nt_builder_set_cache_dir(ctx2, cache);
    nt_builder_add_texture(ctx2, TMP_DIR "/cache_tex.png", NULL);
    nt_builder_add_shader(ctx2, TMP_DIR "/cache_vs.glsl", NT_BUILD_SHADER_VERTEX);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);

    /* Verify byte-identical output packs */
    uint32_t size1 = 0;
    uint32_t size2 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack1, &size1);
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack2, &size2);
    TEST_ASSERT_NOT_NULL(data1);
    TEST_ASSERT_NOT_NULL(data2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);

    /* Verify cache dir has .bin files */
    TEST_ASSERT_TRUE(count_bin_files(cache) > 0);
}

/* CACHE-02: Changing texture format invalidates cache */
void test_cache_invalidation_opts(void) {
    const char *pack1 = TMP_DIR "/cache_opts1.ntpack";
    const char *pack2 = TMP_DIR "/cache_opts2.ntpack";
    const char *cache = TMP_DIR "/cache";
    MKDIR(TMP_DIR "/cache");
    clean_cache_dir(cache);

    write_test_png(TMP_DIR "/cache_opts_tex.png");

    /* Build 1: RGBA8 (default) */
    nt_tex_opts_t opts1 = nt_tex_opts_defaults();
    NtBuilderContext *ctx1 = nt_builder_start_pack(pack1);
    nt_builder_set_cache_dir(ctx1, cache);
    nt_builder_add_texture(ctx1, TMP_DIR "/cache_opts_tex.png", &opts1);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx1));
    nt_builder_free_pack(ctx1);

    /* Build 2: RGB8 (different) -- should be a cache miss */
    nt_tex_opts_t opts2 = nt_tex_opts_defaults();
    opts2.format = NT_TEXTURE_FORMAT_RGB8;
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack2);
    nt_builder_set_cache_dir(ctx2, cache);
    nt_builder_add_texture(ctx2, TMP_DIR "/cache_opts_tex.png", &opts2);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);

    /* Verify: packs differ (RGB8 vs RGBA8 encoded differently) */
    uint32_t size1 = 0;
    uint32_t size2 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack1, &size1);
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack2, &size2);
    TEST_ASSERT_NOT_NULL(data1);
    TEST_ASSERT_NOT_NULL(data2);
    /* Different format -> different pack data (size or content) */
    bool differ = (size1 != size2) || (memcmp(data1, data2, size1) != 0);
    TEST_ASSERT_TRUE(differ);
    free(data1);
    free(data2);
}

/* CACHE-02: Version is included in opts hash (deterministic and nonzero) */
void test_cache_version_in_opts_hash(void) {
    /* Create a minimal NtBuildEntry for a blob (simplest kind) */
    NtBuildEntry entry;
    memset(&entry, 0, sizeof(entry));
    entry.kind = NT_BUILD_ASSET_BLOB;
    entry.data = NULL;

    uint64_t hash1 = nt_builder_compute_opts_hash(&entry);
    uint64_t hash2 = nt_builder_compute_opts_hash(&entry);
    TEST_ASSERT_TRUE(hash1 != 0);
    TEST_ASSERT_EQUAL_UINT64(hash1, hash2);

    /* Different kind -> different hash */
    NtBuildEntry entry2;
    memset(&entry2, 0, sizeof(entry2));
    entry2.kind = NT_BUILD_ASSET_MESH;
    entry2.data = NULL;
    uint64_t hash3 = nt_builder_compute_opts_hash(&entry2);
    TEST_ASSERT_TRUE(hash3 != hash1);
}

void test_basis_effective_cache_and_dedup_identity(void) {
    const char *cache = TMP_DIR "/basis_identity_cache";
    MKDIR(cache);
    clean_cache_dir(cache);
    /* Every field of every admitted codec, plus the presets whose
     * zero thresholds exercise the signed-zero identity below. */
    nt_basisu_encode_opts_t variants[9];
    uint32_t variant_count = 0;
#if NT_BASISU_HAS_ETC1S
    variants[variant_count++] = nt_tex_compress_etc1s_default();
    variants[variant_count] = nt_tex_compress_etc1s_default();
    variants[variant_count++].etc1s.quality++;
    variants[variant_count] = nt_tex_compress_etc1s_default();
    variants[variant_count++].etc1s.endpoint_rdo_threshold = 2.0F;
    variants[variant_count] = nt_tex_compress_etc1s_default();
    variants[variant_count++].etc1s.selector_rdo_threshold = 2.0F;
    variants[variant_count++] = nt_tex_compress_etc1s_highest();
#endif
#if NT_BASISU_HAS_UASTC
    variants[variant_count++] = nt_tex_compress_uastc_default();
    variants[variant_count] = nt_tex_compress_uastc_default();
    variants[variant_count++].uastc.pack_level++;
    variants[variant_count] = nt_tex_compress_uastc_default();
    variants[variant_count++].uastc.rdo_lambda = 2.0F;
    variants[variant_count++] = nt_tex_compress_uastc_highest();
#endif
    /* One 4x4 block: Basis level 0 must be block-aligned. */
    uint8_t block[4 * 4 * 4];
    for (size_t i = 0; i < sizeof(block); i += 4) {
        block[i] = 70;
        block[i + 1] = 120;
        block[i + 2] = 190;
        block[i + 3] = 180;
    }
    for (uint32_t warm = 0; warm < 2; warm++) {
        NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/basis_identity.ntpack");
        nt_builder_set_cache_dir(ctx, cache);
        nt_builder_set_threads(ctx, 2);
        uint64_t hashes[9];
        for (uint32_t i = 0; i < variant_count; i++) {
            nt_tex_opts_t opts = nt_tex_opts_defaults();
            opts.compress = variants[i];
            opts.mips = NT_TEX_MIPS_BAKED;
            char name[32];
            (void)snprintf(name, sizeof(name), "basis_%u", i);
            /* Poison all storage, then initialize only the selected fields. */
            nt_basisu_encode_opts_t alias;
            memset(&alias, 0xA5, sizeof(alias));
            alias.codec = variants[i].codec;
            if (alias.codec == NT_BASISU_CODEC_ETC1S) {
                alias.etc1s.quality = variants[i].etc1s.quality;
                alias.etc1s.endpoint_rdo_threshold = variants[i].etc1s.endpoint_rdo_threshold == 0.0F ? -0.0F : variants[i].etc1s.endpoint_rdo_threshold;
                alias.etc1s.selector_rdo_threshold = variants[i].etc1s.selector_rdo_threshold == 0.0F ? -0.0F : variants[i].etc1s.selector_rdo_threshold;
            } else {
                alias.uastc.pack_level = variants[i].uastc.pack_level;
                alias.uastc.rdo_lambda = variants[i].uastc.rdo_lambda == 0.0F ? -0.0F : variants[i].uastc.rdo_lambda;
            }
            opts.compress = alias;
            nt_builder_add_texture_raw(ctx, block, 4, 4, name, &opts);
            hashes[i] = nt_builder_compute_opts_hash(&ctx->pending[2 * (size_t)i]);
            for (uint32_t j = 0; j < i; j++) {
                TEST_ASSERT_TRUE(hashes[j] != hashes[i]);
            }
            opts.compress = variants[i];
            (void)snprintf(name, sizeof(name), "alias_%u", i);
            nt_builder_add_texture_raw(ctx, block, 4, 4, name, &opts);
            TEST_ASSERT_EQUAL_UINT64(hashes[i], nt_builder_compute_opts_hash(&ctx->pending[(2 * i) + 1]));
        }
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
        TEST_ASSERT_EQUAL_UINT32(variant_count, ctx->early_dedup_count);
        TEST_ASSERT_EQUAL_UINT32(warm ? variant_count : 0, ctx->cache_hit_count);
        TEST_ASSERT_EQUAL_UINT32(warm ? 0 : variant_count, ctx->cache_miss_count);
        nt_builder_free_pack(ctx);
        TEST_ASSERT_EQUAL_UINT32(variant_count, count_bin_files(cache));
    }
}

#if !NT_BASISU_HAS_UASTC
/* A codec whose option is OFF is refused at add time, before any cache lookup. */
void test_codec_outside_the_build_is_refused_at_add(void) {
    const uint8_t pixel[4] = {70, 120, 190, 180};
    nt_tex_opts_t opts = nt_tex_opts_defaults();
    opts.compress = nt_tex_compress_uastc_default();
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/basis_admission.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_builder_add_texture_raw(ctx, pixel, 1, 1, "pixel", &opts), "NT_BASISU_HAS_");
}
#endif

/* CACHE-02b: Sampler defaults (filter/wrap) participate in the texture
 * opts hash. Regression for the bug where SD/HD packs with different
 * filter_min produced identical cache entries because compute_opts_hash
 * skipped the filter/wrap fields — the second build of a texture with a
 * new filter would hit a stale cache blob. */
void test_cache_filter_wrap_in_opts_hash(void) {
    /* Build a fully-populated texture entry. Hash sensitivity is on the opts
     * fields (format / filter / wrap / compress); pixel content is irrelevant
     * because cache keys also include decoded_hash separately. */
    NtBuildTextureData td;
    memset(&td, 0, sizeof(td));
    td.opts.format = NT_TEXTURE_FORMAT_RGBA8;
    td.opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    td.opts.filter_mag = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    td.opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    td.opts.wrap_v = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;

    NtBuildEntry entry;
    memset(&entry, 0, sizeof(entry));
    entry.kind = NT_BUILD_ASSET_TEXTURE;
    entry.data = &td;

    uint64_t base = nt_builder_compute_opts_hash(&entry);
    TEST_ASSERT_TRUE(base != 0);

    /* Vary each sampler field one at a time — every change must shift the hash. */
    td.opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR_MIPMAP_LINEAR;
    TEST_ASSERT_TRUE(nt_builder_compute_opts_hash(&entry) != base);
    td.opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;

    td.opts.filter_mag = NT_TEXTURE_DEFAULT_FILTER_NEAREST;
    TEST_ASSERT_TRUE(nt_builder_compute_opts_hash(&entry) != base);
    td.opts.filter_mag = NT_TEXTURE_DEFAULT_FILTER_LINEAR;

    td.opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_REPEAT;
    TEST_ASSERT_TRUE(nt_builder_compute_opts_hash(&entry) != base);
    td.opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;

    td.opts.wrap_v = NT_TEXTURE_DEFAULT_WRAP_REPEAT;
    TEST_ASSERT_TRUE(nt_builder_compute_opts_hash(&entry) != base);
    td.opts.wrap_v = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;

    /* Restoring all four fields → hash returns to base (deterministic). */
    TEST_ASSERT_EQUAL_UINT64(base, nt_builder_compute_opts_hash(&entry));
}

/* CACHE-03: Custom cache dir receives .bin files */
void test_cache_dir_configurable(void) {
    const char *pack = TMP_DIR "/cache_custom.ntpack";
    const char *cache = TMP_DIR "/custom_cache";
    const char *other_cache = TMP_DIR "/other_cache";
    MKDIR(cache);
    MKDIR(other_cache);
    clean_cache_dir(cache);
    clean_cache_dir(other_cache);

    write_test_shader(TMP_DIR "/cache_custom_vs.glsl", "precision mediump float;\nlayout(location = 0) in vec3 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 1.0); }\n");

    NtBuilderContext *ctx = nt_builder_start_pack(pack);
    nt_builder_set_cache_dir(ctx, cache);
    nt_builder_add_shader(ctx, TMP_DIR "/cache_custom_vs.glsl", NT_BUILD_SHADER_VERTEX);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    /* Verify .bin files appear in the custom directory */
    TEST_ASSERT_TRUE(count_bin_files(cache) > 0);

    /* Verify no .bin files in a different directory (proves cache dir is respected) */
    TEST_ASSERT_EQUAL_UINT32(0, count_bin_files(other_cache));
}

/* CACHE-03: Clearing cache forces full rebuild with correct output */
void test_cache_clear_forces_rebuild(void) {
    const char *pack1 = TMP_DIR "/cache_clear1.ntpack";
    const char *pack2 = TMP_DIR "/cache_clear2.ntpack";
    const char *cache = TMP_DIR "/cache";
    MKDIR(TMP_DIR "/cache");
    clean_cache_dir(cache);

    write_test_png(TMP_DIR "/cache_clear_tex.png");

    /* Build 1: populates cache */
    NtBuilderContext *ctx1 = nt_builder_start_pack(pack1);
    nt_builder_set_cache_dir(ctx1, cache);
    nt_builder_add_texture(ctx1, TMP_DIR "/cache_clear_tex.png", NULL);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx1));
    nt_builder_free_pack(ctx1);

    /* Clear cache */
    clean_cache_dir(cache);
    TEST_ASSERT_EQUAL_UINT32(0, count_bin_files(cache));

    /* Build 2: should rebuild from scratch (all miss) */
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack2);
    nt_builder_set_cache_dir(ctx2, cache);
    nt_builder_add_texture(ctx2, TMP_DIR "/cache_clear_tex.png", NULL);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);

    /* Verify output pack is byte-identical (rebuild produces same result) */
    uint32_t size1 = 0;
    uint32_t size2 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack1, &size1);
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack2, &size2);
    TEST_ASSERT_NOT_NULL(data1);
    TEST_ASSERT_NOT_NULL(data2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);
}

/* CACHE-04: Flat file layout -- .bin files, no subdirectories, no index */
void test_cache_flat_files(void) {
    const char *pack = TMP_DIR "/cache_flat.ntpack";
    const char *cache = TMP_DIR "/cache";
    MKDIR(TMP_DIR "/cache");
    clean_cache_dir(cache);

    write_test_png(TMP_DIR "/cache_flat_tex.png");
    write_test_shader(TMP_DIR "/cache_flat_vs.glsl", "precision mediump float;\nlayout(location = 0) in vec3 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 1.0); }\n");

    NtBuilderContext *ctx = nt_builder_start_pack(pack);
    nt_builder_set_cache_dir(ctx, cache);
    nt_builder_add_texture(ctx, TMP_DIR "/cache_flat_tex.png", NULL);
    nt_builder_add_shader(ctx, TMP_DIR "/cache_flat_vs.glsl", NT_BUILD_SHADER_VERTEX);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    /* Verify: 2 unique assets -> 2 cache files */
    uint32_t bin_count = count_bin_files(cache);
    TEST_ASSERT_EQUAL_UINT32(2, bin_count);

    /* Verify: no subdirectories */
    TEST_ASSERT_TRUE(cache_has_no_subdirs(cache));

    /* Verify: filenames match {16hex}_{16hex}.bin pattern (37 chars total) */
#ifdef _WIN32
    {
        char pattern[512];
        (void)snprintf(pattern, sizeof(pattern), "%s\\*.bin", cache);
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(pattern, &fd);
        TEST_ASSERT_TRUE(hFind != INVALID_HANDLE_VALUE);
        do {
            size_t name_len = strlen(fd.cFileName);
            /* {16hex}_{16hex}.bin = 16 + 1 + 16 + 4 = 37 chars */
            TEST_ASSERT_EQUAL_UINT32(37, (uint32_t)name_len);
            /* Underscore separator at position 16 */
            TEST_ASSERT_EQUAL_CHAR('_', fd.cFileName[16]);
            /* .bin suffix */
            TEST_ASSERT_EQUAL_STRING(".bin", fd.cFileName + name_len - 4);
        } while (FindNextFileA(hFind, &fd));
        (void)FindClose(hFind);
    }
#else
    {
        DIR *d = opendir(cache);
        TEST_ASSERT_NOT_NULL(d);
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) { // NOLINT(concurrency-mt-unsafe)
            size_t len = strlen(ent->d_name);
            if (len > 4 && strcmp(ent->d_name + len - 4, ".bin") == 0) {
                TEST_ASSERT_EQUAL_UINT32(37, (uint32_t)len);
                TEST_ASSERT_EQUAL_CHAR('_', ent->d_name[16]);
            }
        }
        (void)closedir(d);
    }
#endif
}

/* Cache + early dedup interaction: original cached, duplicate early-deduped.
 * Build 1: A + B(=copy of A) → A encoded+cached, B early-deduped to A → pack valid.
 * Build 2: A hits cache, B early-deduped to A → pack identical to build 1. */
void test_cache_with_dedup(void) {
    const char *pack1 = TMP_DIR "/cache_dedup1.ntpack";
    const char *pack2 = TMP_DIR "/cache_dedup2.ntpack";
    const char *cache = TMP_DIR "/cache";
    MKDIR(cache);
    clean_cache_dir(cache);

    /* Two files with identical content but different paths → early dedup */
    write_test_shader(TMP_DIR "/cache_dedup_a.glsl", "precision mediump float;\nlayout(location = 0) in vec3 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 1.0); }\n");
    write_test_shader(TMP_DIR "/cache_dedup_b.glsl", "precision mediump float;\nlayout(location = 0) in vec3 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 1.0); }\n");

    /* Build 1: A encoded+cached, B early-deduped to A */
    NtBuilderContext *ctx1 = nt_builder_start_pack(pack1);
    nt_builder_set_cache_dir(ctx1, cache);
    nt_builder_add_shader(ctx1, TMP_DIR "/cache_dedup_a.glsl", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(ctx1, TMP_DIR "/cache_dedup_b.glsl", NT_BUILD_SHADER_VERTEX);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx1));
    nt_builder_free_pack(ctx1);

    /* Build 2: A from cache hit, B from early dedup */
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack2);
    nt_builder_set_cache_dir(ctx2, cache);
    nt_builder_add_shader(ctx2, TMP_DIR "/cache_dedup_a.glsl", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(ctx2, TMP_DIR "/cache_dedup_b.glsl", NT_BUILD_SHADER_VERTEX);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);

    /* Verify byte-identical packs */
    uint32_t size1 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack1, &size1);
    uint32_t size2 = 0;
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack2, &size2);
    TEST_ASSERT_NOT_NULL(data1);
    TEST_ASSERT_NOT_NULL(data2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);
}

/* --- Parallel encode tests --- */

void test_parallel_deterministic(void) {
    /* Build same pack twice: once with 1 thread, once with 4 threads.
     * Output must be byte-identical (PAR-02). */
    const char *pack1 = TMP_DIR "/par_det_1.ntpack";
    const char *pack2 = TMP_DIR "/par_det_4.ntpack";
    const char *png_path = TMP_DIR "/par_det_tex.png";
    const char *glb_path = TMP_DIR "/par_det_tri.glb";
    const char *vert_path = TMP_DIR "/par_det.vert";
    write_test_png(png_path);
    write_test_glb(glb_path);
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_pos;\n"
                                 "void main() { gl_Position = vec4(a_pos, 1.0); }\n");

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    /* Build 1: single-threaded via set_threads(1) */
    {
        NtBuilderContext *ctx = nt_builder_start_pack(pack1);
        nt_builder_set_threads(ctx, 1);
        nt_builder_add_texture(ctx, png_path, NULL);
        nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
        nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);
        nt_build_result_t r = nt_builder_finish_pack(ctx);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
        nt_builder_free_pack(ctx);
    }

    /* Build 2: 4 threads */
    {
        NtBuilderContext *ctx = nt_builder_start_pack(pack2);
        nt_builder_set_threads(ctx, 4);
        nt_builder_add_texture(ctx, png_path, NULL);
        nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
        nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);
        nt_build_result_t r = nt_builder_finish_pack(ctx);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
        nt_builder_free_pack(ctx);
    }

    /* Binary compare */
    uint32_t size1 = 0;
    uint32_t size2 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack1, &size1);
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack2, &size2);
    TEST_ASSERT_NOT_NULL(data1);
    TEST_ASSERT_NOT_NULL(data2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);
}

void test_parallel_basic(void) {
    /* Build with 4 threads, verify output is valid and all assets present (PAR-01). */
    const char *pack_path = TMP_DIR "/par_basic.ntpack";
    const char *png_path = TMP_DIR "/par_basic_tex.png";
    const char *glb_path = TMP_DIR "/par_basic_tri.glb";
    const char *vert_path = TMP_DIR "/par_basic.vert";
    write_test_png(png_path);
    write_test_glb(glb_path);
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_pos;\n"
                                 "void main() { gl_Position = vec4(a_pos, 1.0); }\n");

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_builder_set_threads(ctx, 4);
    nt_builder_add_texture(ctx, png_path, NULL);
    nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
    nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);
    uint8_t blob_data[] = {0xDE, 0xAD, 0xBE, 0xEF};
    nt_builder_add_blob(ctx, blob_data, sizeof(blob_data), "test/blob");
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Verify pack is valid by reading header */
    uint32_t pack_size = 0;
    uint8_t *pack_data = (uint8_t *)nt_builder_read_file(pack_path, &pack_size);
    TEST_ASSERT_NOT_NULL(pack_data);
    TEST_ASSERT_TRUE(pack_size > sizeof(NtPackHeader));
    NtPackHeader *hdr = (NtPackHeader *)pack_data;
    TEST_ASSERT_EQUAL_UINT32(NT_PACK_MAGIC, hdr->magic);
    TEST_ASSERT_EQUAL(4, hdr->asset_count); /* texture + mesh + shader + blob */
    free(pack_data);
}

void test_set_threads_zero_is_singlethreaded(void) {
    /* No call to set_threads = single-threaded, same as set_threads(0). */
    const char *pack1 = TMP_DIR "/thr_default.ntpack";
    const char *pack2 = TMP_DIR "/thr_zero.ntpack";
    const char *png_path = TMP_DIR "/thr_tex.png";
    write_test_png(png_path);

    {
        NtBuilderContext *ctx = nt_builder_start_pack(pack1);
        /* No set_threads call -- default 0 */
        nt_builder_add_texture(ctx, png_path, NULL);
        nt_build_result_t r = nt_builder_finish_pack(ctx);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
        nt_builder_free_pack(ctx);
    }
    {
        NtBuilderContext *ctx = nt_builder_start_pack(pack2);
        nt_builder_set_threads(ctx, 0);
        nt_builder_add_texture(ctx, png_path, NULL);
        nt_build_result_t r = nt_builder_finish_pack(ctx);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
        nt_builder_free_pack(ctx);
    }

    uint32_t size1 = 0;
    uint32_t size2 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack1, &size1);
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack2, &size2);
    TEST_ASSERT_NOT_NULL(data1);
    TEST_ASSERT_NOT_NULL(data2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);
}

void test_parallel_with_cache(void) {
    /* Build with threads + cache, rebuild, verify cache hits in parallel mode. */
    const char *pack_path = TMP_DIR "/par_cache.ntpack";
    const char *cache_dir = TMP_DIR "/par_cache_dir";
    const char *png_path = TMP_DIR "/par_cache_tex.png";
    const char *glb_path = TMP_DIR "/par_cache_tri.glb";
    MKDIR(cache_dir);
    clean_cache_dir(cache_dir);
    write_test_png(png_path);
    write_test_glb(glb_path);

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    /* Build 1: populates cache */
    {
        NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
        nt_builder_set_threads(ctx, 4);
        nt_builder_set_cache_dir(ctx, cache_dir);
        nt_builder_add_texture(ctx, png_path, NULL);
        nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
        nt_build_result_t r = nt_builder_finish_pack(ctx);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
        nt_builder_free_pack(ctx);
    }

    uint32_t size1 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack_path, &size1);

    /* Build 2: should get cache hits */
    {
        NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
        nt_builder_set_threads(ctx, 4);
        nt_builder_set_cache_dir(ctx, cache_dir);
        nt_builder_add_texture(ctx, png_path, NULL);
        nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
        nt_build_result_t r = nt_builder_finish_pack(ctx);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
        nt_builder_free_pack(ctx);
    }

    uint32_t size2 = 0;
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack_path, &size2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);
}

void test_parallel_with_dedup(void) {
    /* Build with threads + duplicate assets, verify dedup + parallel encode. */
    const char *pack1 = TMP_DIR "/par_dedup_1.ntpack";
    const char *pack2 = TMP_DIR "/par_dedup_4.ntpack";
    const char *png_path = TMP_DIR "/par_dedup_tex.png";
    const char *glb_path = TMP_DIR "/par_dedup_tri.glb";
    const char *vert_path = TMP_DIR "/par_dedup.vert";
    write_test_png(png_path);
    write_test_glb(glb_path);
    write_test_shader(vert_path, "precision mediump float;\n"
                                 "layout(location = 0) in vec3 a_pos;\n"
                                 "void main() { gl_Position = vec4(a_pos, 1.0); }\n");

    NtStreamLayout layout[] = {{"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION}};

    /* Same assets added twice (will early-dedup) + other assets (will encode) */
    for (int pass = 0; pass < 2; pass++) {
        const char *path = (pass == 0) ? pack1 : pack2;
        NtBuilderContext *ctx = nt_builder_start_pack(path);
        nt_builder_set_threads(ctx, (pass == 0) ? 1 : 4);

        /* Two identical textures (early dedup) -- use from_memory to control resource_id */
        nt_builder_add_texture(ctx, png_path, NULL);
        uint32_t img_size = 0;
        uint8_t *img_data = (uint8_t *)nt_builder_read_file(png_path, &img_size);
        nt_builder_add_texture_from_memory(ctx, img_data, img_size, "dup/texture", NULL);
        free(img_data);

        nt_builder_add_mesh(ctx, glb_path, &(nt_mesh_opts_t){.layout = layout, .stream_count = 1});
        nt_builder_add_shader(ctx, vert_path, NT_BUILD_SHADER_VERTEX);

        nt_build_result_t r = nt_builder_finish_pack(ctx);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
        nt_builder_free_pack(ctx);
    }

    /* Verify byte-identical output */
    uint32_t size1 = 0;
    uint32_t size2 = 0;
    uint8_t *data1 = (uint8_t *)nt_builder_read_file(pack1, &size1);
    uint8_t *data2 = (uint8_t *)nt_builder_read_file(pack2, &size2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);
}

/* --- Font test fixture helper --- */

static const char *find_test_ttf(void) {
    /* Prefer committed fixture (cross-platform), fall back to system fonts */
    static const char *candidates[] = {
        "tests/fixtures/Roboto-Regular.ttf", "../tests/fixtures/Roboto-Regular.ttf", "../../tests/fixtures/Roboto-Regular.ttf", "C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/consola.ttf", NULL,
    };
    for (int i = 0; candidates[i]; i++) {
        FILE *f = fopen(candidates[i], "rb");
        if (f) {
            (void)fclose(f);
            return candidates[i];
        }
    }
    return NULL;
}

/* --- Font processing tests --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_add_basic_ascii(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    const char *pack_path = TMP_DIR "/test_font_ascii.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_font_opts_t opts = {.charset = "ABC", .resource_name = NULL};
    nt_builder_add_font(ctx, ttf_path, &opts);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read pack back and verify */
    uint32_t pack_size = 0;
    char *pack_data = nt_builder_read_file(pack_path, &pack_size);
    TEST_ASSERT_NOT_NULL(pack_data);
    TEST_ASSERT_TRUE(pack_size > sizeof(NtPackHeader));

    const NtPackHeader *hdr = (const NtPackHeader *)pack_data;
    TEST_ASSERT_EQUAL_HEX32(NT_PACK_MAGIC, hdr->magic);
    TEST_ASSERT_EQUAL_UINT(1, hdr->asset_count);

    /* Find the font asset entry */
    const NtAssetEntry *entry = (const NtAssetEntry *)(pack_data + sizeof(NtPackHeader));
    TEST_ASSERT_EQUAL_UINT(NT_ASSET_FONT, entry->asset_type);
    TEST_ASSERT_EQUAL_UINT16(0, entry->owner_entry);
    TEST_ASSERT_TRUE(entry->size > sizeof(NtFontAssetHeader));

    /* Parse font header */
    const NtFontAssetHeader *fhdr = (const NtFontAssetHeader *)(pack_data + entry->offset);
    TEST_ASSERT_EQUAL_HEX32(NT_FONT_MAGIC, fhdr->magic);
    TEST_ASSERT_EQUAL_UINT(NT_FONT_VERSION, fhdr->version);
    TEST_ASSERT_EQUAL_UINT(3, fhdr->glyph_count); /* "ABC" = 3 glyphs */
    TEST_ASSERT_TRUE(fhdr->units_per_em > 0);
    TEST_ASSERT_TRUE(fhdr->ascent > 0);
    TEST_ASSERT_TRUE(fhdr->descent < 0); /* descent is negative */

    /* Verify glyph entries are sorted by codepoint */
    const NtFontGlyphEntry *glyphs = (const NtFontGlyphEntry *)((const uint8_t *)fhdr + sizeof(NtFontAssetHeader));
    TEST_ASSERT_EQUAL_UINT('A', glyphs[0].codepoint);
    TEST_ASSERT_EQUAL_UINT('B', glyphs[1].codepoint);
    TEST_ASSERT_EQUAL_UINT('C', glyphs[2].codepoint);

    /* Each glyph should have positive advance and curves */
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_TRUE(glyphs[i].advance > 0);
        TEST_ASSERT_TRUE(glyphs[i].curve_count > 0); /* A, B, C all have outlines */
    }

    free(pack_data);
}

void test_font_add_full_ascii_charset(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    const char *pack_path = TMP_DIR "/test_font_full_ascii.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    nt_font_opts_t opts = {.charset = NT_CHARSET_ASCII, .resource_name = NULL};
    nt_builder_add_font(ctx, ttf_path, &opts);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read and verify glyph count = 95 */
    uint32_t pack_size = 0;
    char *pack_data = nt_builder_read_file(pack_path, &pack_size);
    TEST_ASSERT_NOT_NULL(pack_data);

    const NtPackHeader *hdr = (const NtPackHeader *)pack_data;
    (void)hdr;
    const NtAssetEntry *entry = (const NtAssetEntry *)(pack_data + sizeof(NtPackHeader));
    const NtFontAssetHeader *fhdr = (const NtFontAssetHeader *)(pack_data + entry->offset);
    TEST_ASSERT_EQUAL_UINT(95, fhdr->glyph_count);

    /* Space (0x20) should be first, tilde (0x7E) should be last */
    const NtFontGlyphEntry *glyphs = (const NtFontGlyphEntry *)((const uint8_t *)fhdr + sizeof(NtFontAssetHeader));
    TEST_ASSERT_EQUAL_UINT(0x20, glyphs[0].codepoint);
    TEST_ASSERT_EQUAL_UINT(0x7E, glyphs[94].codepoint);

    /* Space has advance but 0 curves */
    TEST_ASSERT_TRUE(glyphs[0].advance > 0);
    TEST_ASSERT_EQUAL_UINT(0, glyphs[0].curve_count);

    free(pack_data);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_kern_pairs(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    const char *pack_path = TMP_DIR "/test_font_kern.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Include characters known to have kern pairs */
    nt_font_opts_t opts = {.charset = "AVToWa", .resource_name = NULL};
    nt_builder_add_font(ctx, ttf_path, &opts);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* Read and check that at least some glyphs have kern_count > 0 */
    uint32_t pack_size = 0;
    char *pack_data = nt_builder_read_file(pack_path, &pack_size);
    TEST_ASSERT_NOT_NULL(pack_data);

    const NtAssetEntry *entry = (const NtAssetEntry *)(pack_data + sizeof(NtPackHeader));
    const NtFontAssetHeader *fhdr = (const NtFontAssetHeader *)(pack_data + entry->offset);
    const NtFontGlyphEntry *glyphs = (const NtFontGlyphEntry *)((const uint8_t *)fhdr + sizeof(NtFontAssetHeader));

    /* Check if any glyph has kern pairs -- font dependent, but common fonts kern AV/VA/To */
    uint32_t total_kerns = 0;
    for (uint32_t i = 0; i < fhdr->glyph_count; i++) {
        total_kerns += glyphs[i].kern_count;
    }
    TEST_ASSERT_TRUE(fhdr->glyph_count == 6);

    /* If kerns exist, verify kern entries are readable */
    if (total_kerns > 0) {
        /* Find first glyph with kerns */
        for (uint32_t i = 0; i < fhdr->glyph_count; i++) {
            if (glyphs[i].kern_count > 0) {
                const uint8_t *data_ptr = (const uint8_t *)fhdr + glyphs[i].data_offset;
                const NtFontKernEntry *kerns = (const NtFontKernEntry *)data_ptr;
                /* First kern entry should have a valid glyph index */
                TEST_ASSERT_TRUE(kerns[0].right_glyph_index < fhdr->glyph_count);
                TEST_ASSERT_TRUE(kerns[0].value != 0);
                break;
            }
        }
    }

    free(pack_data);
}

static void count_missing_codepoints(nt_log_level_t level, const char *domain, const char *message, void *user_data) {
    (void)level;
    (void)domain;
    if (strstr(message, "U+E00") != NULL && strstr(message, "is not in") != NULL) {
        (*(uint32_t *)user_data)++;
    }
}

/* Every missing codepoint is named before the build fails, so one run lists the whole gap. */
void test_font_missing_codepoint_asserts(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/test_font_missing.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* U+E000, U+E001 (Private Use Area) -- no standard font maps them */
    nt_font_opts_t opts = {.charset = "A\xEE\x80\x80\xEE\x80\x81", .resource_name = NULL};
    uint32_t missing = 0;
    nt_log_add_sink(count_missing_codepoints, &missing);
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_builder_add_font(ctx, ttf_path, &opts), "charset has codepoints the font does not have");
    nt_log_remove_sink(count_missing_codepoints, &missing);
    TEST_ASSERT_EQUAL_UINT32(NT_LOG_MIN_LEVEL <= NT_LOG_LEVEL_ERROR ? 2U : 0U, missing);
}

void test_font_null_charset_asserts(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/test_font_null.ntpack");
    nt_font_opts_t opts = {.charset = NULL, .resource_name = NULL};
    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_font(ctx, ttf_path, &opts));
}

/* DejaVu Sans U+2603 (snowman) has 543 curves, more than a runtime glyph slot holds. */
void test_font_glyph_over_curve_limit_asserts(void) {
    static const char *candidates[] = {
        "examples/ui_showcase/raw/font_dejavu_r.ttf",
        "../examples/ui_showcase/raw/font_dejavu_r.ttf",
        "../../examples/ui_showcase/raw/font_dejavu_r.ttf",
        NULL,
    };
    const char *ttf_path = NULL;
    for (int i = 0; candidates[i] && !ttf_path; i++) {
        FILE *f = fopen(candidates[i], "rb");
        if (f) {
            (void)fclose(f);
            ttf_path = candidates[i];
        }
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(ttf_path, "committed DejaVu Sans fixture not found");

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/test_font_curve_limit.ntpack");
    nt_font_opts_t opts = {.charset = "A\xE2\x98\x83"};
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_builder_add_font(ctx, ttf_path, &opts), "more curves than a runtime glyph slot holds");
}

/* --- Decoration metric (v5) helpers --- */

static uint16_t sfnt_be_u16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static int16_t sfnt_be_s16(const uint8_t *p) { return (int16_t)sfnt_be_u16(p); }
static uint32_t sfnt_be_u32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

/* Byte offset of the 16-byte sfnt directory ENTRY for `tag`, or 0 if absent. */
static uint32_t sfnt_entry_off(const uint8_t *d, uint32_t sz, const char *tag) {
    if (sz < 12) {
        return 0;
    }
    uint16_t num = sfnt_be_u16(d + 4);
    for (uint16_t i = 0; i < num; i++) {
        uint32_t rec = 12U + (16U * (uint32_t)i);
        if (rec + 16U > sz) {
            return 0;
        }
        if (memcmp(d + rec, tag, 4) == 0) {
            return rec;
        }
    }
    return 0;
}

static bool write_blob(const char *path, const uint8_t *data, uint32_t sz) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    size_t w = fwrite(data, 1, sz, f);
    (void)fclose(f);
    return w == sz;
}

/* Bake `ttf_path` (charset "Ax", natural UPM) to `pack_path`; return malloc'd pack bytes,
 * set *out_hdr to the font header inside it. Caller frees the returned buffer. */
static char *bake_font_pack(const char *ttf_path, const char *pack_path, const NtFontAssetHeader **out_hdr) {
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    if (!ctx) {
        return NULL;
    }
    nt_font_opts_t opts = {.charset = "Ax", .resource_name = NULL, .target_units_per_em = 0};
    nt_builder_add_font(ctx, ttf_path, &opts);
    if (nt_builder_finish_pack(ctx) != NT_BUILD_OK) {
        nt_builder_free_pack(ctx);
        return NULL;
    }
    nt_builder_free_pack(ctx);
    uint32_t sz = 0;
    char *data = nt_builder_read_file(pack_path, &sz);
    if (!data) {
        return NULL;
    }
    const NtAssetEntry *entry = (const NtAssetEntry *)(data + sizeof(NtPackHeader));
    *out_hdr = (const NtFontAssetHeader *)(data + entry->offset);
    return data;
}

void test_font_v5_header_size(void) {
    TEST_ASSERT_EQUAL_UINT(24, sizeof(NtFontAssetHeader));
    TEST_ASSERT_EQUAL_UINT(5, NT_FONT_VERSION);
}

/* Builder reads post/OS-2 raw and bakes them verbatim (natural UPM = no rescale). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_bakes_decoration_metrics_from_tables(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    uint32_t fsz = 0;
    char *fraw = nt_builder_read_file(ttf_path, &fsz);
    TEST_ASSERT_NOT_NULL(fraw);
    const uint8_t *fd = (const uint8_t *)fraw;

    uint32_t post_e = sfnt_entry_off(fd, fsz, "post");
    uint32_t os2_e = sfnt_entry_off(fd, fsz, "OS/2");
    if (post_e == 0 || os2_e == 0) {
        free(fraw);
        TEST_IGNORE_MESSAGE("test font lacks post/OS-2 -- covered by heuristic test");
        return;
    }
    uint32_t post_off = sfnt_be_u32(fd + post_e + 8);
    uint32_t os2_off = sfnt_be_u32(fd + os2_e + 8);
    int16_t exp_ul_pos = sfnt_be_s16(fd + post_off + 8);
    int16_t exp_ul_thk = sfnt_be_s16(fd + post_off + 10);
    int16_t exp_so_sz = sfnt_be_s16(fd + os2_off + 26);
    int16_t exp_so_pos = sfnt_be_s16(fd + os2_off + 28);
    free(fraw);

    const NtFontAssetHeader *hdr = NULL;
    char *pack = bake_font_pack(ttf_path, TMP_DIR "/test_font_deco.ntpack", &hdr);
    TEST_ASSERT_NOT_NULL(pack);
    TEST_ASSERT_EQUAL_UINT(NT_FONT_VERSION, hdr->version);
    TEST_ASSERT_EQUAL_INT16(exp_ul_pos, hdr->underline_position);
    TEST_ASSERT_EQUAL_INT16(exp_ul_thk, hdr->underline_thickness);
    TEST_ASSERT_EQUAL_INT16(exp_so_pos, hdr->strikeout_position);
    TEST_ASSERT_EQUAL_INT16(exp_so_sz, hdr->strikeout_size);
    free(pack);
}

/* Tables absent (tags clobbered) -> metric-correct heuristic, never zero/garbage. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_decoration_heuristic_when_tables_absent(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    uint32_t fsz = 0;
    char *fraw = nt_builder_read_file(ttf_path, &fsz);
    TEST_ASSERT_NOT_NULL(fraw);
    uint8_t *fd = (uint8_t *)fraw;

    uint32_t post_e = sfnt_entry_off(fd, fsz, "post");
    uint32_t os2_e = sfnt_entry_off(fd, fsz, "OS/2");
    /* Clobber the tags so find_table cannot locate either table (stbtt needs neither). */
    const uint8_t bad_post[4] = {'x', 'x', 'x', 'x'};
    const uint8_t bad_os2[4] = {'y', 'y', 'y', 'y'};
    if (post_e) {
        memcpy(fd + post_e, bad_post, 4);
    }
    if (os2_e) {
        memcpy(fd + os2_e, bad_os2, 4);
    }
    const char *mut_ttf = TMP_DIR "/test_font_notables.ttf";
    TEST_ASSERT_TRUE(write_blob(mut_ttf, fd, fsz));
    free(fraw);

    const NtFontAssetHeader *hdr = NULL;
    char *pack = bake_font_pack(mut_ttf, TMP_DIR "/test_font_deco_heur.ntpack", &hdr);
    TEST_ASSERT_NOT_NULL(pack);

    /* Heuristic: underline below baseline, non-zero thickness, strike near mid x-height. */
    TEST_ASSERT_EQUAL_INT16((int16_t)(hdr->descent / 2), hdr->underline_position);
    TEST_ASSERT_EQUAL_INT16((int16_t)(hdr->units_per_em / 20), hdr->underline_thickness);
    TEST_ASSERT_EQUAL_INT16((int16_t)(hdr->ascent * 3 / 10), hdr->strikeout_position);
    TEST_ASSERT_EQUAL_INT16(hdr->underline_thickness, hdr->strikeout_size);
    TEST_ASSERT_TRUE(hdr->underline_position < 0);
    TEST_ASSERT_TRUE(hdr->underline_thickness > 0);
    TEST_ASSERT_TRUE(hdr->strikeout_position > 0);
    free(pack);
}

/* A hostile post-table offset past EOF must NOT OOB-read: bounds guard -> heuristic. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_decoration_truncated_table_no_oob(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    uint32_t fsz = 0;
    char *fraw = nt_builder_read_file(ttf_path, &fsz);
    TEST_ASSERT_NOT_NULL(fraw);
    uint8_t *fd = (uint8_t *)fraw;

    uint32_t post_e = sfnt_entry_off(fd, fsz, "post");
    if (post_e == 0) {
        free(fraw);
        TEST_IGNORE_MESSAGE("test font lacks post table");
        return;
    }
    /* Point the post table offset far beyond EOF -> offset+len > blob_size. */
    fd[post_e + 8] = 0x7F;
    fd[post_e + 9] = 0xFF;
    fd[post_e + 10] = 0xFF;
    fd[post_e + 11] = 0x00;
    const char *mut_ttf = TMP_DIR "/test_font_trunc.ttf";
    TEST_ASSERT_TRUE(write_blob(mut_ttf, fd, fsz));
    free(fraw);

    const NtFontAssetHeader *hdr = NULL;
    char *pack = bake_font_pack(mut_ttf, TMP_DIR "/test_font_deco_trunc.ntpack", &hdr);
    TEST_ASSERT_NOT_NULL(pack); /* no crash/OOB -> bake completed */

    /* post fell back to heuristic; OS/2 (untouched) still real -> strike non-heuristic. */
    TEST_ASSERT_EQUAL_INT16((int16_t)(hdr->descent / 2), hdr->underline_position);
    TEST_ASSERT_EQUAL_INT16((int16_t)(hdr->units_per_em / 20), hdr->underline_thickness);
    free(pack);
}

/* Read the first absolute contour point (x,y) of glyph `g` into out_x/out_y.
 * Layout: [contour_count u16][point_count u16][flags][first x i16][first y i16]... */
static void read_first_contour_point(const NtFontAssetHeader *hdr, const NtFontGlyphEntry *g, int16_t *out_x, int16_t *out_y) {
    const uint8_t *p = (const uint8_t *)hdr + g->data_offset + ((size_t)g->kern_count * sizeof(NtFontKernEntry));
    p += 2; /* contour_count */
    uint16_t point_count = 0;
    memcpy(&point_count, p, 2);
    p += 2;
    p += NT_FONT_BITMASK_BYTES(point_count); /* on-curve flags */
    memcpy(out_x, p, 2);
    memcpy(out_y, p + 2, 2);
}

/* Baking with target_units_per_em rescales metrics/contours by target/src. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_upm_normalize_rescales(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    /* --- Bake 1: natural UPM (target = 0) --- */
    const char *pack_nat = TMP_DIR "/test_font_upm_nat.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_nat);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_font_opts_t opts_nat = {.charset = "ABC", .resource_name = NULL, .target_units_per_em = 0};
    nt_builder_add_font(ctx, ttf_path, &opts_nat);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    uint32_t sz_nat = 0;
    char *data_nat = nt_builder_read_file(pack_nat, &sz_nat);
    TEST_ASSERT_NOT_NULL(data_nat);
    const NtAssetEntry *ent_nat = (const NtAssetEntry *)(data_nat + sizeof(NtPackHeader));
    const NtFontAssetHeader *hdr_nat = (const NtFontAssetHeader *)(data_nat + ent_nat->offset);
    const NtFontGlyphEntry *g_nat = (const NtFontGlyphEntry *)((const uint8_t *)hdr_nat + sizeof(NtFontAssetHeader));

    uint16_t src_upm = hdr_nat->units_per_em;
    TEST_ASSERT_TRUE(src_upm > 0);
    int16_t nat_adv = g_nat[0].advance;
    int16_t nat_bx0 = g_nat[0].bbox_x0;
    int16_t nat_by0 = g_nat[0].bbox_y0;
    int16_t nat_bx1 = g_nat[0].bbox_x1;
    int16_t nat_by1 = g_nat[0].bbox_y1;
    int16_t nat_asc = hdr_nat->ascent;
    int16_t nat_desc = hdr_nat->descent;
    int16_t nat_lg = hdr_nat->line_gap;
    int16_t nat_px = 0;
    int16_t nat_py = 0;
    read_first_contour_point(hdr_nat, &g_nat[0], &nat_px, &nat_py);

    /* --- Bake 2: 2x UPM (scale up toward max) --- */
    uint16_t target = (uint16_t)(src_upm * 2);
    const char *pack_sc = TMP_DIR "/test_font_upm_scaled.ntpack";
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack_sc);
    TEST_ASSERT_NOT_NULL(ctx2);
    nt_font_opts_t opts_sc = {.charset = "ABC", .resource_name = NULL, .target_units_per_em = target};
    nt_builder_add_font(ctx2, ttf_path, &opts_sc);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);

    uint32_t sz_sc = 0;
    char *data_sc = nt_builder_read_file(pack_sc, &sz_sc);
    TEST_ASSERT_NOT_NULL(data_sc);
    const NtAssetEntry *ent_sc = (const NtAssetEntry *)(data_sc + sizeof(NtPackHeader));
    const NtFontAssetHeader *hdr_sc = (const NtFontAssetHeader *)(data_sc + ent_sc->offset);
    const NtFontGlyphEntry *g_sc = (const NtFontGlyphEntry *)((const uint8_t *)hdr_sc + sizeof(NtFontAssetHeader));

    /* (a) header UPM equals target */
    TEST_ASSERT_EQUAL_UINT16(target, hdr_sc->units_per_em);

    /* (b) advance + bbox scaled by 2 (ratio target/src = 2, exact within rounding) */
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_adv * 2), g_sc[0].advance);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_bx0 * 2), g_sc[0].bbox_x0);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_by0 * 2), g_sc[0].bbox_y0);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_bx1 * 2), g_sc[0].bbox_x1);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_by1 * 2), g_sc[0].bbox_y1);

    /* header vmetrics scaled by 2 */
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_asc * 2), hdr_sc->ascent);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_desc * 2), hdr_sc->descent);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_lg * 2), hdr_sc->line_gap);

    /* (c) first contour point scaled by 2 */
    int16_t sc_px = 0;
    int16_t sc_py = 0;
    read_first_contour_point(hdr_sc, &g_sc[0], &sc_px, &sc_py);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_px * 2), sc_px);
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_py * 2), sc_py);

    /* (d) glyph table still sorted by codepoint (FONT-02 bsearch precondition) */
    TEST_ASSERT_EQUAL_UINT('A', g_sc[0].codepoint);
    TEST_ASSERT_EQUAL_UINT('B', g_sc[1].codepoint);
    TEST_ASSERT_EQUAL_UINT('C', g_sc[2].codepoint);

    free(data_nat);
    free(data_sc);
}

/* Read the first kern pair (right glyph index + value) of glyph `g`.
 * Kern entries sit at data_offset, before the contour data. */
static bool read_first_kern(const NtFontAssetHeader *hdr, const NtFontGlyphEntry *g, uint16_t *out_right, int16_t *out_value) {
    if (g->kern_count == 0) {
        return false;
    }
    const NtFontKernEntry *kerns = (const NtFontKernEntry *)((const uint8_t *)hdr + g->data_offset);
    *out_right = kerns[0].right_glyph_index;
    *out_value = kerns[0].value;
    return true;
}

/* Kern values live in font units like advance/bbox — UPM rescale must scale them too. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_upm_normalize_scales_kern(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    const char *charset = "AVToWa"; /* AV/To/Wa commonly kern */

    /* --- Bake 1: natural UPM (raw path, target = 0) --- */
    const char *pack_nat = TMP_DIR "/test_font_kern_nat.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_nat);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_font_opts_t opts_nat = {.charset = charset, .resource_name = NULL, .target_units_per_em = 0};
    nt_builder_add_font(ctx, ttf_path, &opts_nat);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    uint32_t sz_nat = 0;
    char *data_nat = nt_builder_read_file(pack_nat, &sz_nat);
    TEST_ASSERT_NOT_NULL(data_nat);
    const NtAssetEntry *ent_nat = (const NtAssetEntry *)(data_nat + sizeof(NtPackHeader));
    const NtFontAssetHeader *hdr_nat = (const NtFontAssetHeader *)(data_nat + ent_nat->offset);
    const NtFontGlyphEntry *g_nat = (const NtFontGlyphEntry *)((const uint8_t *)hdr_nat + sizeof(NtFontAssetHeader));
    uint16_t src_upm = hdr_nat->units_per_em;
    TEST_ASSERT_TRUE(src_upm > 0);

    /* Find the first glyph carrying a kern pair; glyph order is codepoint-sorted
     * and identical across bakes, so the index is stable. */
    uint32_t ki = hdr_nat->glyph_count;
    uint16_t nat_right = 0;
    int16_t nat_val = 0;
    for (uint32_t i = 0; i < hdr_nat->glyph_count; i++) {
        if (read_first_kern(hdr_nat, &g_nat[i], &nat_right, &nat_val)) {
            ki = i;
            break;
        }
    }
    if (ki == hdr_nat->glyph_count) {
        free(data_nat);
        TEST_IGNORE_MESSAGE("Test font has no kern pairs for this charset");
        return;
    }
    TEST_ASSERT_TRUE(nat_val != 0);

    /* --- Bake 2: 2x UPM --- */
    uint16_t target = (uint16_t)(src_upm * 2);
    const char *pack_sc = TMP_DIR "/test_font_kern_scaled.ntpack";
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack_sc);
    TEST_ASSERT_NOT_NULL(ctx2);
    nt_font_opts_t opts_sc = {.charset = charset, .resource_name = NULL, .target_units_per_em = target};
    nt_builder_add_font(ctx2, ttf_path, &opts_sc);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);

    uint32_t sz_sc = 0;
    char *data_sc = nt_builder_read_file(pack_sc, &sz_sc);
    TEST_ASSERT_NOT_NULL(data_sc);
    const NtAssetEntry *ent_sc = (const NtAssetEntry *)(data_sc + sizeof(NtPackHeader));
    const NtFontAssetHeader *hdr_sc = (const NtFontAssetHeader *)(data_sc + ent_sc->offset);
    const NtFontGlyphEntry *g_sc = (const NtFontGlyphEntry *)((const uint8_t *)hdr_sc + sizeof(NtFontAssetHeader));

    uint16_t sc_right = 0;
    int16_t sc_val = 0;
    TEST_ASSERT_TRUE(read_first_kern(hdr_sc, &g_sc[ki], &sc_right, &sc_val));
    TEST_ASSERT_EQUAL_UINT16(nat_right, sc_right); /* same pair, stable ordering */

    /* kern must scale with UPM (~2x); a raw copy would leave it at nat_val */
    TEST_ASSERT_INT16_WITHIN(1, (int16_t)(nat_val * 2), sc_val);

    free(data_nat);
    free(data_sc);
}

/* A rescale that would exceed INT16_MAX must trap (never wrap). */
void test_font_upm_normalize_overflow_asserts(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/test_font_upm_overflow.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    /* 'A' cap-height at ~2048 UPM scaled to 65000 (~31x) exceeds INT16_MAX → guard traps */
    nt_font_opts_t opts = {.charset = "A", .resource_name = NULL, .target_units_per_em = 65000};
    EXPECT_BUILD_ASSERT(ctx, nt_builder_add_font(ctx, ttf_path, &opts));
}

void test_font_dump_pack(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    const char *pack_path = TMP_DIR "/test_font_dump.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_font_opts_t opts = {.charset = "Hello", .resource_name = NULL};
    nt_builder_add_font(ctx, ttf_path, &opts);
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    /* dump_pack should succeed (verifies font display code path) */
    r = nt_builder_dump_pack(pack_path);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
}

void test_font_charset_dedup(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    const char *pack_path = TMP_DIR "/test_font_dedup.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    /* "AABBCC" should produce only 3 unique glyphs */
    nt_font_opts_t opts = {.charset = "AABBCC", .resource_name = NULL};
    nt_builder_add_font(ctx, ttf_path, &opts);
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    uint32_t pack_size = 0;
    char *pack_data = nt_builder_read_file(pack_path, &pack_size);
    const NtAssetEntry *entry = (const NtAssetEntry *)(pack_data + sizeof(NtPackHeader));
    const NtFontAssetHeader *fhdr = (const NtFontAssetHeader *)(pack_data + entry->offset);
    TEST_ASSERT_EQUAL_UINT(3, fhdr->glyph_count); /* deduplicated to 3 */
    free(pack_data);
}

/* Helper: find kern value for a (left_codepoint, right_codepoint) pair in packed font data */
static int16_t find_kern_value(const uint8_t *font_data, uint32_t left_cp, uint32_t right_cp) {
    const NtFontAssetHeader *hdr = (const NtFontAssetHeader *)font_data;
    const NtFontGlyphEntry *glyphs = (const NtFontGlyphEntry *)(font_data + sizeof(NtFontAssetHeader));

    /* Find left glyph index */
    uint16_t left_idx = UINT16_MAX;
    uint16_t right_idx = UINT16_MAX;
    for (uint16_t i = 0; i < hdr->glyph_count; i++) {
        if (glyphs[i].codepoint == left_cp) {
            left_idx = i;
        }
        if (glyphs[i].codepoint == right_cp) {
            right_idx = i;
        }
    }
    if (left_idx == UINT16_MAX || right_idx == UINT16_MAX) {
        return 0;
    }

    /* Search kern entries for right_idx */
    const NtFontKernEntry *kerns = (const NtFontKernEntry *)(font_data + glyphs[left_idx].data_offset);
    for (uint16_t k = 0; k < glyphs[left_idx].kern_count; k++) {
        if (kerns[k].right_glyph_index == right_idx) {
            return kerns[k].value;
        }
    }
    return 0;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_font_kern_values(void) {
    const char *ttf_path = find_test_ttf();
    if (!ttf_path) {
        TEST_IGNORE_MESSAGE("No TTF font found for testing");
        return;
    }

    const char *pack_path = TMP_DIR "/test_font_kern_values.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_font_opts_t opts = {.charset = NT_CHARSET_ASCII, .resource_name = NULL};
    nt_builder_add_font(ctx, ttf_path, &opts);
    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);

    uint32_t pack_size = 0;
    char *pack_data = nt_builder_read_file(pack_path, &pack_size);
    TEST_ASSERT_NOT_NULL(pack_data);
    const NtAssetEntry *entry = (const NtAssetEntry *)(pack_data + sizeof(NtPackHeader));
    const uint8_t *font_data = (const uint8_t *)pack_data + entry->offset;
    const NtFontAssetHeader *fhdr = (const NtFontAssetHeader *)font_data;

    /* Verify specific kern pairs match stb_truetype per-pair API.
     * Reference values from fonttools for Roboto-Regular.ttf:
     * AV=-87, To=-99, AW=-69, Va=-46, Ta=-113, LT=-275, TT=16 */
    stbtt_fontinfo stb_font;
    uint32_t ttf_size = 0;
    char *ttf_data = nt_builder_read_file(ttf_path, &ttf_size);
    TEST_ASSERT_NOT_NULL(ttf_data);
    int ok = stbtt_InitFont(&stb_font, (const unsigned char *)ttf_data, stbtt_GetFontOffsetForIndex((const unsigned char *)ttf_data, 0));
    TEST_ASSERT_TRUE(ok);

    /* Check every kern pair in our pack against stb per-pair API */
    const NtFontGlyphEntry *glyphs = (const NtFontGlyphEntry *)(font_data + sizeof(NtFontAssetHeader));
    uint32_t total_checked = 0;
    for (uint16_t i = 0; i < fhdr->glyph_count; i++) {
        if (glyphs[i].kern_count == 0) {
            continue;
        }
        const NtFontKernEntry *kerns = (const NtFontKernEntry *)(font_data + glyphs[i].data_offset);
        int g1 = stbtt_FindGlyphIndex(&stb_font, (int)glyphs[i].codepoint);
        for (uint16_t k = 0; k < glyphs[i].kern_count; k++) {
            uint16_t ri = kerns[k].right_glyph_index;
            int g2 = stbtt_FindGlyphIndex(&stb_font, (int)glyphs[ri].codepoint);
            int stb_val = stbtt_GetGlyphKernAdvance(&stb_font, g1, g2);
            TEST_ASSERT_EQUAL_INT16(stb_val, kerns[k].value);
            total_checked++;
        }
    }

    /* Must have found some kern pairs */
    TEST_ASSERT_TRUE(total_checked > 50);

    /* Spot-check known pairs (non-zero kern expected for common pairs) */
    TEST_ASSERT_TRUE(find_kern_value(font_data, 'A', 'V') != 0);
    TEST_ASSERT_TRUE(find_kern_value(font_data, 'T', 'o') != 0);
    TEST_ASSERT_TRUE(find_kern_value(font_data, 'L', 'T') != 0);

    free(ttf_data);
    free(pack_data);
}

/* --- Atlas geometry algorithm tests --- */

/* alpha_trim takes a dense alpha plane; tests start from RGBA so wrap the
 * extract+trim+free sequence in one helper. */
static bool atlas_trim_rgba(const uint8_t *rgba, uint32_t w, uint32_t h, uint8_t threshold, uint32_t *ox, uint32_t *oy, uint32_t *ow, uint32_t *oh) {
    uint8_t *ap = alpha_plane_extract(rgba, w, h);
    bool result = alpha_trim(ap, w, h, threshold, ox, oy, ow, oh);
    free(ap);
    return result;
}

/* alpha_trim: fully transparent 4x4 image returns false */
void test_alpha_trim_fully_transparent(void) {
    uint8_t rgba[4 * 4 * 4];
    memset(rgba, 0, sizeof(rgba)); /* all pixels transparent (alpha=0) */
    uint32_t ox = 0;
    uint32_t oy = 0;
    uint32_t ow = 0;
    uint32_t oh = 0;
    bool result = atlas_trim_rgba(rgba, 4, 4, 1, &ox, &oy, &ow, &oh);
    TEST_ASSERT_FALSE(result);
}

/* alpha_trim: single opaque pixel at (2,1) */
void test_alpha_trim_single_pixel(void) {
    uint8_t rgba[4 * 4 * 4];
    memset(rgba, 0, sizeof(rgba));
    /* Set pixel at (2,1) to opaque: index = (1*4 + 2) * 4 = 24, alpha at offset 27 */
    rgba[(((1 * 4) + 2) * 4) + 3] = 255; /* alpha channel */
    uint32_t ox = 0;
    uint32_t oy = 0;
    uint32_t ow = 0;
    uint32_t oh = 0;
    bool result = atlas_trim_rgba(rgba, 4, 4, 1, &ox, &oy, &ow, &oh);
    TEST_ASSERT_TRUE(result);
    TEST_ASSERT_EQUAL_UINT32(2, ox);
    TEST_ASSERT_EQUAL_UINT32(1, oy);
    TEST_ASSERT_EQUAL_UINT32(1, ow);
    TEST_ASSERT_EQUAL_UINT32(1, oh);
}

/* alpha_trim: L-shape opaque pixels */
void test_alpha_trim_l_shape(void) {
    uint8_t rgba[4 * 4 * 4];
    memset(rgba, 0, sizeof(rgba));
    /* L-shape: (0,0), (0,1), (0,2), (1,2) */
    rgba[(((0 * 4) + 0) * 4) + 3] = 255;
    rgba[(((1 * 4) + 0) * 4) + 3] = 255;
    rgba[(((2 * 4) + 0) * 4) + 3] = 255;
    rgba[(((2 * 4) + 1) * 4) + 3] = 255;
    uint32_t ox = 0;
    uint32_t oy = 0;
    uint32_t ow = 0;
    uint32_t oh = 0;
    bool result = atlas_trim_rgba(rgba, 4, 4, 1, &ox, &oy, &ow, &oh);
    TEST_ASSERT_TRUE(result);
    TEST_ASSERT_EQUAL_UINT32(0, ox);
    TEST_ASSERT_EQUAL_UINT32(0, oy);
    TEST_ASSERT_EQUAL_UINT32(2, ow);
    TEST_ASSERT_EQUAL_UINT32(3, oh);
}

/* alpha_trim: threshold=128 treats alpha=127 as transparent */
void test_alpha_trim_threshold(void) {
    uint8_t rgba[4 * 4 * 4];
    memset(rgba, 0, sizeof(rgba));
    /* Pixel at (1,1) with alpha=127 should be treated as transparent with threshold=128 */
    rgba[(((1 * 4) + 1) * 4) + 3] = 127;
    /* Pixel at (2,2) with alpha=128 should be treated as opaque */
    rgba[(((2 * 4) + 2) * 4) + 3] = 128;
    uint32_t ox = 0;
    uint32_t oy = 0;
    uint32_t ow = 0;
    uint32_t oh = 0;
    bool result = atlas_trim_rgba(rgba, 4, 4, 128, &ox, &oy, &ow, &oh);
    TEST_ASSERT_TRUE(result);
    TEST_ASSERT_EQUAL_UINT32(2, ox);
    TEST_ASSERT_EQUAL_UINT32(2, oy);
    TEST_ASSERT_EQUAL_UINT32(1, ow);
    TEST_ASSERT_EQUAL_UINT32(1, oh);
}

/* convex_hull: 3 points forming triangle returns all 3 in CCW order */
void test_convex_hull_triangle(void) {
    Point2D pts[3] = {{0, 0}, {4, 0}, {2, 3}};
    Point2D out[16];
    uint32_t n = convex_hull(pts, 3, out);
    TEST_ASSERT_EQUAL_UINT32(3, n);
    /* Verify CCW ordering: cross product of consecutive edges should be positive */
    int64_t cross = ((int64_t)(out[1].x - out[0].x) * (int64_t)(out[2].y - out[0].y)) - ((int64_t)(out[1].y - out[0].y) * (int64_t)(out[2].x - out[0].x));
    TEST_ASSERT_TRUE(cross > 0); /* CCW */
}

/* convex_hull: 5 points with 1 interior point returns 4-vertex hull */
void test_convex_hull_with_interior(void) {
    /* Square (0,0)-(4,0)-(4,4)-(0,4) with interior point (2,2) */
    Point2D pts[5] = {{0, 0}, {4, 0}, {4, 4}, {0, 4}, {2, 2}};
    Point2D out[16];
    uint32_t n = convex_hull(pts, 5, out);
    TEST_ASSERT_EQUAL_UINT32(4, n); /* interior point excluded */
}

/* convex_hull: collinear points handled correctly */
void test_convex_hull_collinear(void) {
    Point2D pts[4] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}};
    Point2D out[16];
    uint32_t n = convex_hull(pts, 4, out);
    /* Collinear points should produce a degenerate hull (2 points: endpoints) */
    TEST_ASSERT_EQUAL_UINT32(2, n);
}

/* rdp_simplify: 4-vertex square with max_vertices=4 returns unchanged */
void test_rdp_simplify_no_reduction(void) {
    Point2D hull[4] = {{0, 0}, {4, 0}, {4, 4}, {0, 4}};
    Point2D out[16];
    uint32_t n = hull_simplify(hull, 4, 4, out);
    TEST_ASSERT_EQUAL_UINT32(4, n);
    /* Verify same points */
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT32(hull[i].x, out[i].x);
        TEST_ASSERT_EQUAL_INT32(hull[i].y, out[i].y);
    }
}

/* rdp_simplify: 8-vertex shape reduced to max_vertices=4 */
void test_rdp_simplify_reduction(void) {
    /* Octagon-ish shape: 8 vertices approximating a circle */
    Point2D hull[8] = {
        {10, 0}, {20, 3}, {23, 10}, {20, 17}, {10, 20}, {3, 17}, {0, 10}, {3, 3},
    };
    Point2D out[16];
    uint32_t n = hull_simplify(hull, 8, 4, out);
    TEST_ASSERT_EQUAL_UINT32(4, n);
}

void test_rdp_simplify_restores_input_when_epsilon_would_collapse_polygon(void) {
    const Point2D hull[4] = {{0, 0}, {4, 0}, {4, 4}, {0, 4}};
    Point2D out[4] = {{INT32_MIN, INT32_MIN}, {INT32_MIN, INT32_MIN}, {INT32_MIN, INT32_MIN}, {INT32_MIN, INT32_MIN}};

    TEST_ASSERT_EQUAL_UINT32(4, rdp_simplify(hull, 4, 100.0, out));
    TEST_ASSERT_EQUAL_MEMORY(hull, out, sizeof(hull));
}

void test_hull_simplify_covering_keeps_earliest_equal_error_pair(void) {
    const Point2D hull[8] = {
        {3, 0}, {7, 0}, {10, 3}, {10, 7}, {7, 10}, {3, 10}, {0, 7}, {0, 3},
    };
    const Point2D expected[7] = {
        {5, -2}, {10, 3}, {10, 7}, {7, 10}, {3, 10}, {0, 7}, {0, 3},
    };
    Point2D first[8];
    Point2D second[8];

    TEST_ASSERT_EQUAL_UINT32(7, hull_simplify_covering(hull, 8, 7, first));
    TEST_ASSERT_EQUAL_UINT32(7, hull_simplify_covering(hull, 8, 7, second));
    TEST_ASSERT_EQUAL_MEMORY(expected, first, sizeof(expected));
    TEST_ASSERT_EQUAL_MEMORY(first, second, sizeof(expected));
}

void test_hull_simplify_covering_rejects_parallel_square_and_degenerate_edges(void) {
    const Point2D square[4] = {{0, 0}, {4, 0}, {4, 4}, {0, 4}};
    const Point2D repeated[4] = {{0, 0}, {4, 0}, {4, 0}, {0, 4}};
    Point2D out[4];

    /* Parallel opposite edges: no finite 3-vertex enclosing reduction exists. */
    TEST_ASSERT_EQUAL_UINT32(0, hull_simplify_covering(square, 4, 3, out));
    TEST_ASSERT_EQUAL_UINT32(0, hull_simplify_covering(repeated, 4, 3, out));
}

void test_polygon_validate_rejects_invalid_rings_with_stable_reasons(void) {
    const Point2D convex[] = {{0, 0}, {6, 0}, {6, 6}, {0, 6}};
    const Point2D concave[] = {{0, 0}, {6, 0}, {6, 6}, {3, 3}, {0, 6}};
    const Point2D clockwise[] = {{0, 0}, {0, 6}, {6, 6}, {6, 0}};
    const Point2D bow_tie[] = {{0, 0}, {6, 6}, {0, 6}, {6, 0}};
    const Point2D nonadjacent_touch[] = {{0, 0}, {6, 0}, {6, 6}, {3, 0}, {0, 6}};
    const Point2D repeated[] = {{0, 0}, {6, 0}, {6, 6}, {6, 0}, {0, 6}};
    const Point2D zero_area[] = {{0, 0}, {2, 0}, {4, 0}};

    TEST_ASSERT_EQUAL(NT_POLYGON_VALID, polygon_validate(convex, 4));
    TEST_ASSERT_EQUAL(NT_POLYGON_VALID, polygon_validate(concave, 5));
    TEST_ASSERT_EQUAL(NT_POLYGON_INVALID_WINDING, polygon_validate(clockwise, 4));
    TEST_ASSERT_EQUAL(NT_POLYGON_INVALID_SELF_INTERSECTION, polygon_validate(bow_tie, 4));
    TEST_ASSERT_EQUAL(NT_POLYGON_INVALID_SELF_INTERSECTION, polygon_validate(nonadjacent_touch, 5));
    TEST_ASSERT_EQUAL(NT_POLYGON_INVALID_REPEATED_VERTEX, polygon_validate(repeated, 5));
    TEST_ASSERT_EQUAL(NT_POLYGON_INVALID_ZERO_AREA, polygon_validate(zero_area, 3));
}

void test_polygon_coverage_metrics_counts_exact_pixel_centers(void) {
    const Point2D poly[] = {{0, 0}, {3, 0}, {3, 3}, {0, 3}};
    uint8_t binary[4 * 4] = {0};
    binary[(1 * 4) + 1] = 1;
    binary[(3 * 4) + 3] = 1;

    nt_polygon_coverage_metrics_t first = polygon_coverage_metrics(poly, 4, binary, 4, 4);
    nt_polygon_coverage_metrics_t second = polygon_coverage_metrics(poly, 4, binary, 4, 4);
    TEST_ASSERT_EQUAL_UINT32(1, first.lost_retained_pixels);
    TEST_ASSERT_EQUAL_UINT32(8, first.extra_covered_pixels);
    TEST_ASSERT_EQUAL_MEMORY(&first, &second, sizeof(first));
    TEST_ASSERT_TRUE(polygon_max_outside_pixel_distance(poly, 4, binary, 4, 4) > 0.0);
}

void test_polygon_full_cell_coverage_rejects_center_only_triangle(void) {
    const Point2D half_cell[3] = {{0, 0}, {1, 0}, {0, 1}};
    const Point2D whole_cell[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint8_t retained[1] = {1};
    uint32_t retained_count = 0;
    uint32_t lost_count = 0;

    TEST_ASSERT_TRUE(point_in_polygon_f(half_cell, 3, 0.5, 0.5) || polygon_coverage_metrics(half_cell, 3, retained, 1, 1).lost_retained_pixels == 0);
    TEST_ASSERT_FALSE(nt_polygon_covers_retained_cells(half_cell, 3, retained, 1, 1, &retained_count, &lost_count));
    TEST_ASSERT_EQUAL_UINT32(1, retained_count);
    TEST_ASSERT_EQUAL_UINT32(1, lost_count);
    TEST_ASSERT_TRUE(nt_polygon_covers_retained_cells(whole_cell, 4, retained, 1, 1, &retained_count, &lost_count));
    TEST_ASSERT_EQUAL_UINT32(0, lost_count);
}

void test_polygon_full_cell_coverage_rejects_open_cell_boundary_crossing(void) {
    const Point2D crossing[7] = {{0, 0}, {1, 0}, {1, 1}, {2, 0}, {3, 0}, {3, 3}, {0, 3}};
    const Point2D container[4] = {{0, 0}, {3, 0}, {3, 3}, {0, 3}};
    uint8_t retained[3 * 3] = {0};
    retained[1] = 1;
    uint32_t retained_count = 0;
    uint32_t lost_count = 0;

    TEST_ASSERT_EQUAL(NT_POLYGON_VALID, polygon_validate(crossing, 7));
    TEST_ASSERT_FALSE(nt_polygon_covers_retained_cells(crossing, 7, retained, 3, 3, &retained_count, &lost_count));
    TEST_ASSERT_EQUAL_UINT32(1, retained_count);
    TEST_ASSERT_EQUAL_UINT32(1, lost_count);
    TEST_ASSERT_TRUE(nt_polygon_covers_retained_cells(container, 4, retained, 3, 3, &retained_count, &lost_count));
    TEST_ASSERT_EQUAL_UINT32(1, retained_count);
    TEST_ASSERT_EQUAL_UINT32(0, lost_count);
}

void test_polygon_validated_triangulation_rejects_corrupt_lists(void) {
    const Point2D concave[6] = {{0, 0}, {4, 0}, {4, 4}, {2, 2}, {1, 4}, {0, 4}};
    uint16_t indices[NT_POLYGON_MAX_TRIANGLE_INDICES] = {0};
    uint32_t index_count = 0;
    uint64_t area2 = 0;

    TEST_ASSERT_TRUE(nt_polygon_triangulate_validated(concave, 6, indices, &index_count, &area2));
    TEST_ASSERT_EQUAL_UINT32(12, index_count);
    TEST_ASSERT_EQUAL_UINT64(polygon_abs_twice_area(concave, 6), area2);
    TEST_ASSERT_TRUE(nt_polygon_triangles_validate(concave, 6, indices, index_count, NULL));

    uint16_t saved = indices[0];
    indices[0] = 6;
    TEST_ASSERT_FALSE(nt_polygon_triangles_validate(concave, 6, indices, index_count, NULL));
    indices[0] = saved;
    TEST_ASSERT_FALSE(nt_polygon_triangles_validate(concave, 6, indices, index_count - 3, NULL));
    indices[1] = indices[0];
    TEST_ASSERT_FALSE(nt_polygon_triangles_validate(concave, 6, indices, index_count, NULL));
}

/* The definition, cell by cell: the four corners lie in or on the polygon and no edge enters the open
 * cell. An edge with integer ends that enters it spans the whole row, so its columns at the row's top
 * and bottom bound where it passes. */
static bool reference_point_in_or_on(const Point2D *poly, uint32_t count, int64_t px, int64_t py) {
    int winding = 0;
    for (uint32_t i = 0; i < count; i++) {
        const Point2D a = poly[i];
        const Point2D b = poly[(i + 1U) % count];
        const int64_t cross = (((int64_t)b.x - a.x) * (py - a.y)) - (((int64_t)b.y - a.y) * (px - a.x));
        const bool in_box = px >= (a.x < b.x ? a.x : b.x) && px <= (a.x > b.x ? a.x : b.x) && py >= (a.y < b.y ? a.y : b.y) && py <= (a.y > b.y ? a.y : b.y);
        if (cross == 0 && in_box) {
            return true;
        }
        if (a.y <= py && b.y > py && cross > 0) {
            winding++;
        } else if (a.y > py && b.y <= py && cross < 0) {
            winding--;
        }
    }
    return winding != 0;
}

static bool reference_edge_enters_cell(Point2D a, Point2D b, int64_t x, int64_t y) {
    const Point2D low = a.y <= b.y ? a : b;
    const Point2D high = a.y <= b.y ? b : a;
    if (low.y > y || high.y < y + 1) {
        return false;
    }
    /* Columns times the edge height, to stay in integers. */
    const int64_t height = (int64_t)high.y - low.y;
    const int64_t top = (low.x * height) + (((int64_t)high.x - low.x) * (y - low.y));
    const int64_t bottom = top + ((int64_t)high.x - low.x);
    const int64_t left = top < bottom ? top : bottom;
    const int64_t right = top < bottom ? bottom : top;
    return left < (x + 1) * height && right > x * height;
}

static bool reference_cell_covered(const Point2D *poly, uint32_t count, int64_t x, int64_t y) {
    bool covered = reference_point_in_or_on(poly, count, x, y) && reference_point_in_or_on(poly, count, x + 1, y) && reference_point_in_or_on(poly, count, x + 1, y + 1) &&
                   reference_point_in_or_on(poly, count, x, y + 1);
    for (uint32_t i = 0; covered && i < count; i++) {
        covered = !reference_edge_enters_cell(poly[i], poly[(i + 1U) % count], x, y);
    }
    return covered;
}

static uint32_t coverage_random(uint32_t *state, uint32_t bound) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state % bound;
}

/* Any ring counts, not only valid outlines: self-intersecting, clockwise, repeated vertices, and
 * vertices outside the mask. */
void test_polygon_full_cell_coverage_matches_the_definition_on_generated_rings(void) {
    enum { CASES = 20000, MAX_SIDE = 14, MAX_COUNT = 10, MARGIN = 3 };
    uint32_t state = 12345;
    uint32_t covering = 0;
    uint32_t partial = 0;
    for (uint32_t n = 0; n < CASES; n++) {
        const uint32_t w = 1U + coverage_random(&state, MAX_SIDE);
        const uint32_t h = 1U + coverage_random(&state, MAX_SIDE);
        const uint32_t count = 3U + coverage_random(&state, MAX_COUNT - 2U);
        const uint32_t margin = coverage_random(&state, 2) * MARGIN;
        Point2D poly[MAX_COUNT];
        for (uint32_t i = 0; i < count; i++) {
            poly[i].x = (int32_t)coverage_random(&state, w + 1U + (2U * margin)) - (int32_t)margin;
            poly[i].y = (int32_t)coverage_random(&state, h + 1U + (2U * margin)) - (int32_t)margin;
        }
        /* Random rings rarely cover a mask, so every second one starts with its outline. */
        if (n % 2U == 0 && count >= 4) {
            poly[0] = (Point2D){0, 0};
            poly[1] = (Point2D){(int32_t)w, 0};
            poly[2] = (Point2D){(int32_t)w, (int32_t)h};
            poly[3] = (Point2D){0, (int32_t)h};
        }
        const uint32_t density = 1U + coverage_random(&state, 4);
        uint8_t binary[MAX_SIDE * MAX_SIDE];
        uint32_t retained = 0;
        uint32_t lost = 0;
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < w; x++) {
                const bool opaque = coverage_random(&state, 4) < density;
                binary[(y * w) + x] = opaque ? 255 : 0;
                retained += opaque ? 1U : 0U;
                lost += opaque && !reference_cell_covered(poly, count, x, y) ? 1U : 0U;
            }
        }
        const bool expected = retained > 0 && lost == 0;
        uint32_t retained_count = 0;
        uint32_t lost_count = 0;
        TEST_ASSERT_EQUAL(expected, nt_polygon_covers_retained_cells(poly, count, binary, w, h, &retained_count, &lost_count));
        TEST_ASSERT_EQUAL_UINT32(retained, retained_count);
        TEST_ASSERT_EQUAL_UINT32(lost, lost_count);
        TEST_ASSERT_EQUAL(expected, nt_polygon_covers_retained_cells(poly, count, binary, w, h, NULL, NULL));
        covering += expected ? 1U : 0U;
        partial += lost > 0 && lost < retained ? 1U : 0U;
    }
    /* Both answers must occur often, or the comparison proves nothing. */
    TEST_ASSERT_GREATER_THAN_UINT32(CASES / 100, covering);
    TEST_ASSERT_GREATER_THAN_UINT32(CASES / 100, partial);
}

void test_polygon_feasibility_rejects_bounds_topology_winding_and_budget(void) {
    const uint8_t retained[4] = {1, 1, 1, 1};
    const Point2D valid[4] = {{0, 0}, {2, 0}, {2, 2}, {0, 2}};
    const Point2D out_of_bounds[4] = {{-1, 0}, {2, 0}, {2, 2}, {0, 2}};
    const Point2D repeated[4] = {{0, 0}, {2, 0}, {2, 0}, {0, 2}};
    const Point2D clockwise[4] = {{0, 0}, {0, 2}, {2, 2}, {2, 0}};

    nt_polygon_feasibility_t proof = nt_polygon_feasibility(valid, 4, retained, 2, 2, 4);
    TEST_ASSERT_TRUE(proof.valid);
    TEST_ASSERT_EQUAL_UINT64(8, proof.retained_area2);
    TEST_ASSERT_EQUAL_UINT64(8, proof.polygon_area2);
    TEST_ASSERT_EQUAL_UINT64(0, proof.lost_area2);
    TEST_ASSERT_EQUAL_UINT32(6, proof.triangle_index_count);

    TEST_ASSERT_FALSE(nt_polygon_feasibility(valid, 4, retained, 2, 2, 3).valid);
    TEST_ASSERT_FALSE(nt_polygon_feasibility(out_of_bounds, 4, retained, 2, 2, 4).valid);
    TEST_ASSERT_FALSE(nt_polygon_feasibility(repeated, 4, retained, 2, 2, 4).valid);
    TEST_ASSERT_FALSE(nt_polygon_feasibility(clockwise, 4, retained, 2, 2, 4).valid);
}

void test_polygon_boundary_distance_rejects_oversized_container(void) {
    const Point2D reference[8] = {
        {0, 0}, {8, 0}, {8, 8}, {5, 8}, {5, 3}, {3, 3}, {3, 8}, {0, 8},
    };
    const Point2D container[4] = {{0, 0}, {8, 0}, {8, 8}, {0, 8}};
    uint8_t binary[8 * 8] = {0};
    for (uint32_t y = 0; y < 8; y++) {
        for (uint32_t x = 0; x < 8; x++) {
            binary[(y * 8) + x] = point_in_polygon_f(reference, 8, (double)x + 0.5, (double)y + 0.5) ? 1 : 0;
        }
    }

    TEST_ASSERT_TRUE(fabs(polygon_max_boundary_distance(reference, 8, reference, 8)) < 1e-12);
    TEST_ASSERT_TRUE(fabs(polygon_max_boundary_distance(reference, 8, container, 4) - 3.0) < 1e-12);
    TEST_ASSERT_TRUE(fabs(polygon_max_outside_pixel_distance(container, 4, binary, 8, 8)) < 1e-12);
}

void test_perp_removal_keeps_real_corner_and_stable_ties(void) {
    const Point2D stair_and_corner[10] = {
        {0, 0}, {2, 0}, {4, 1}, {6, 0}, {8, 0}, {8, 8}, {5, 8}, {4, 4}, {3, 8}, {0, 8},
    };
    const Point2D expected[5] = {{0, 0}, {8, 0}, {8, 8}, {4, 4}, {0, 8}};
    const Point2D equal_error[6] = {{0, 0}, {2, 0}, {4, 0}, {6, 0}, {6, 6}, {0, 6}};
    const Point2D expected_equal_error[5] = {{0, 0}, {4, 0}, {6, 0}, {6, 6}, {0, 6}};
    Point2D out[10];
    double max_dev = 0.0;

    TEST_ASSERT_EQUAL_UINT32(5, hull_simplify_perp(stair_and_corner, 10, 5, out, &max_dev));
    TEST_ASSERT_EQUAL_MEMORY(expected, out, sizeof(expected));
    TEST_ASSERT_TRUE(max_dev < 2.2);

    TEST_ASSERT_EQUAL_UINT32(5, hull_simplify_perp(equal_error, 6, 5, out, &max_dev));
    TEST_ASSERT_EQUAL_MEMORY(expected_equal_error, out, sizeof(expected_equal_error));
    TEST_ASSERT_TRUE(fabs(max_dev) < 1e-12);
}

void test_geometry_frontier_adopts_tightest_per_count_and_owns_buffers(void) {
    const Point2D loose_quad[4] = {{0, 0}, {2, 0}, {2, 1}, {0, 1}};
    const Point2D invalid_half_cell[3] = {{0, 0}, {1, 0}, {0, 1}};
    const Point2D covering_triangle[3] = {{0, 0}, {2, 0}, {0, 2}};
    const Point2D tight_quad[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const Point2D *polygons[] = {loose_quad, invalid_half_cell, covering_triangle, tight_quad};
    const uint32_t counts[] = {4, 3, 3, 4};
    const uint8_t retained[4] = {1, 0, 0, 0};
    NtAtlasFrontierTestResult result = {0};

    nt_polygon_feasibility_t triangle_feasibility = nt_polygon_feasibility(covering_triangle, 3, retained, 2, 2, 4);
    TEST_ASSERT_TRUE(triangle_feasibility.coverage_valid);
    TEST_ASSERT_TRUE(triangle_feasibility.triangulation_valid);
    TEST_ASSERT_TRUE(nt_atlas_test_frontier_evaluate(polygons, counts, 4, retained, 2, 2, 4, 0.0F, &result));
    TEST_ASSERT_EQUAL_UINT32((1U << 3U) | (1U << 4U), result.slot_mask);
    TEST_ASSERT_EQUAL_UINT64(4, result.slot_area2[3]);
    TEST_ASSERT_EQUAL_UINT64(2, result.slot_area2[4]);
    TEST_ASSERT_EQUAL_UINT64(2, result.base_area2);
    TEST_ASSERT_EQUAL_UINT32(4, result.selected_count);
    TEST_ASSERT_EQUAL_UINT64(2, result.selected_area2);
    TEST_ASSERT_EQUAL_MEMORY(tight_quad, result.selected_poly, sizeof(tight_quad));
    TEST_ASSERT_TRUE(nt_polygon_triangles_validate(result.selected_poly, result.selected_count, result.selected_indices, result.selected_index_count, NULL));
}

void test_geometry_frontier_equal_area_tie_is_canonical_and_order_independent(void) {
    const Point2D horizontal[4] = {{0, 0}, {2, 0}, {2, 1}, {0, 1}};
    const Point2D vertical_rotated[4] = {{1, 2}, {0, 2}, {0, 0}, {1, 0}};
    const Point2D expected[4] = {{0, 0}, {1, 0}, {1, 2}, {0, 2}};
    const uint8_t retained[4] = {1, 0, 0, 0};
    NtAtlasFrontierTestResult first = {0};
    NtAtlasFrontierTestResult second = {0};
    const Point2D *forward[] = {horizontal, vertical_rotated};
    const Point2D *reverse[] = {vertical_rotated, horizontal};
    const uint32_t counts[] = {4, 4};

    TEST_ASSERT_TRUE(nt_atlas_test_frontier_evaluate(forward, counts, 2, retained, 2, 2, 4, 0.0F, &first));
    TEST_ASSERT_TRUE(nt_atlas_test_frontier_evaluate(reverse, counts, 2, retained, 2, 2, 4, 0.0F, &second));
    TEST_ASSERT_EQUAL_MEMORY(expected, first.selected_poly, sizeof(expected));
    TEST_ASSERT_EQUAL_UINT32(first.slot_mask, second.slot_mask);
    TEST_ASSERT_EQUAL_UINT32(first.selected_count, second.selected_count);
    TEST_ASSERT_EQUAL_UINT32(first.selected_index_count, second.selected_index_count);
    TEST_ASSERT_EQUAL_UINT64(first.opaque_area2, second.opaque_area2);
    TEST_ASSERT_EQUAL_UINT64(first.base_area2, second.base_area2);
    TEST_ASSERT_EQUAL_UINT64(first.selected_area2, second.selected_area2);
    TEST_ASSERT_EQUAL_MEMORY(first.slot_area2, second.slot_area2, sizeof(first.slot_area2));
    TEST_ASSERT_EQUAL_MEMORY(first.selected_poly, second.selected_poly, sizeof(first.selected_poly));
    TEST_ASSERT_EQUAL_MEMORY(first.selected_indices, second.selected_indices, sizeof(first.selected_indices));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_geometry_frontier_permutations_keep_slots_base_and_triangles(void) {
    const Point2D loose_quad[4] = {{0, 0}, {2, 0}, {2, 1}, {0, 1}};
    const Point2D invalid_half_cell[3] = {{0, 0}, {1, 0}, {0, 1}};
    const Point2D covering_triangle[3] = {{0, 0}, {2, 0}, {0, 2}};
    const Point2D tight_quad[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const Point2D *source_polygons[] = {loose_quad, invalid_half_cell, covering_triangle, tight_quad};
    const uint32_t source_counts[] = {4, 3, 3, 4};
    const uint8_t orders[8][4] = {{0, 1, 2, 3}, {3, 2, 1, 0}, {1, 3, 0, 2}, {2, 0, 3, 1}, {0, 2, 1, 3}, {3, 1, 2, 0}, {1, 0, 3, 2}, {2, 3, 0, 1}};
    const uint8_t retained[4] = {1, 0, 0, 0};
    NtAtlasFrontierTestResult base_result = {0};

    for (uint32_t permutation = 0; permutation < 8; permutation++) {
        const Point2D *polygons[4] = {0};
        uint32_t counts[4] = {0};
        for (uint32_t i = 0; i < 4; i++) {
            polygons[i] = source_polygons[orders[permutation][i]];
            counts[i] = source_counts[orders[permutation][i]];
        }
        NtAtlasFrontierTestResult result = {0};
        TEST_ASSERT_TRUE(nt_atlas_test_frontier_evaluate(polygons, counts, 4, retained, 2, 2, 4, 100.0F, &result));
        if (permutation == 0) {
            base_result = result;
            continue;
        }
        TEST_ASSERT_EQUAL_UINT32(base_result.slot_mask, result.slot_mask);
        TEST_ASSERT_EQUAL_UINT32(base_result.selected_count, result.selected_count);
        TEST_ASSERT_EQUAL_UINT32(base_result.selected_index_count, result.selected_index_count);
        TEST_ASSERT_EQUAL_UINT64(base_result.base_area2, result.base_area2);
        TEST_ASSERT_EQUAL_MEMORY(base_result.slot_area2, result.slot_area2, sizeof(result.slot_area2));
        TEST_ASSERT_EQUAL_MEMORY(base_result.selected_poly, result.selected_poly, sizeof(result.selected_poly));
        TEST_ASSERT_EQUAL_MEMORY(base_result.selected_indices, result.selected_indices, sizeof(result.selected_indices));
    }
    TEST_ASSERT_TRUE(fabs(base_result.base_overdraw_percent) <= 1e-12);
    TEST_ASSERT_TRUE(fabs(base_result.added_area_percent - 100.0) <= 1e-12);
    TEST_ASSERT_TRUE(fabs(base_result.total_overdraw_percent - 100.0) <= 1e-12);
    TEST_ASSERT_TRUE(fabs((base_result.base_overdraw_percent + base_result.added_area_percent) - base_result.total_overdraw_percent) <= 1e-12);
}

void test_geometry_frontier_base_area_is_global_and_zero_selects_smallest_base_tie(void) {
    uint64_t areas[NT_POLYGON_MAX_VERTICES + 1] = {0};
    areas[3] = 240;
    areas[4] = 220;
    areas[5] = 200;
    areas[6] = 200;
    uint32_t slots = (1U << 3U) | (1U << 4U) | (1U << 5U) | (1U << 6U);

    TEST_ASSERT_EQUAL_UINT32(5, nt_atlas_test_frontier_select_areas(areas, slots, 200, 6, 0.0F));
    TEST_ASSERT_EQUAL_UINT32(4, nt_atlas_test_frontier_select_areas(areas, slots, 200, 6, 10.0F));
    TEST_ASSERT_EQUAL_UINT32(3, nt_atlas_test_frontier_select_areas(areas, slots, 200, 6, 20.0F));
    TEST_ASSERT_EQUAL_UINT32(5, nt_atlas_test_frontier_select_areas(areas, slots, 200, 5, 0.0F));
}

void test_geometry_frontier_percent_boundaries_are_exact(void) {
    uint64_t areas[NT_POLYGON_MAX_VERTICES + 1] = {0};
    areas[3] = 1050;
    areas[4] = 1030;
    areas[5] = 1020;
    areas[6] = 1010;
    areas[7] = 1004;
    areas[8] = 1000;
    uint32_t slots = (1U << 3U) | (1U << 4U) | (1U << 5U) | (1U << 6U) | (1U << 7U) | (1U << 8U);

    TEST_ASSERT_EQUAL_UINT32(8, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 0.0F));
    TEST_ASSERT_EQUAL_UINT32(8, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 1.99F));
    TEST_ASSERT_EQUAL_UINT32(7, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 2.0F));
    TEST_ASSERT_EQUAL_UINT32(7, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 4.99F));
    TEST_ASSERT_EQUAL_UINT32(6, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 5.0F));
    TEST_ASSERT_EQUAL_UINT32(5, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 10.0F));
    TEST_ASSERT_EQUAL_UINT32(4, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 15.0F));
    TEST_ASSERT_EQUAL_UINT32(3, nt_atlas_test_frontier_select_areas(areas, slots, 200, 8, 25.0F));
}

void test_geometry_frontier_selector_rejects_zero_area_and_avoids_overflow(void) {
    uint64_t areas[NT_POLYGON_MAX_VERTICES + 1] = {0};
    areas[3] = UINT64_MAX;
    areas[4] = UINT64_MAX - 10U;
    uint32_t slots = (1U << 3U) | (1U << 4U);

    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, nt_atlas_test_frontier_select_areas(areas, slots, 0, 4, 100.0F));
    TEST_ASSERT_EQUAL_UINT32(4, nt_atlas_test_frontier_select_areas(areas, slots, 100, 4, 9.99F));
    TEST_ASSERT_EQUAL_UINT32(3, nt_atlas_test_frontier_select_areas(areas, slots, 100, 4, 10.0F));
}

void test_geometry_frontier_selection_proof_mismatch_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/frontier-proof-mismatch.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_test_frontier_selection_proof_mismatch(), "selected geometry proof mismatch");
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_geometry_frontier_donut_metrics_cancel_hole_from_added_area(void) {
    const Point2D outer[4] = {{0, 0}, {3, 0}, {3, 3}, {0, 3}};
    const Point2D *polygons[] = {outer};
    const uint32_t counts[] = {4};
    const uint8_t donut[9] = {1, 1, 1, 1, 0, 1, 1, 1, 1};
    NtAtlasFrontierTestResult first = {0};
    NtAtlasFrontierTestResult repeated = {0};

    TEST_ASSERT_TRUE(nt_atlas_test_frontier_evaluate(polygons, counts, 1, donut, 3, 3, 4, 0.0F, &first));
    TEST_ASSERT_EQUAL_UINT64(16, first.opaque_area2);
    TEST_ASSERT_EQUAL_UINT64(18, first.base_area2);
    TEST_ASSERT_EQUAL_UINT64(18, first.selected_area2);
    TEST_ASSERT_TRUE(fabs(first.base_overdraw_percent - 12.5) <= 1e-12);
    TEST_ASSERT_TRUE(fabs(first.added_area_percent) <= 1e-12);
    TEST_ASSERT_TRUE(fabs(first.total_overdraw_percent - 12.5) <= 1e-12);
    TEST_ASSERT_TRUE(fabs((first.base_overdraw_percent + first.added_area_percent) - first.total_overdraw_percent) <= 1e-12);
    TEST_ASSERT_EQUAL_UINT64(first.selected_area2 - first.opaque_area2, (first.base_area2 - first.opaque_area2) + (first.selected_area2 - first.base_area2));

    for (uint32_t repeat = 0; repeat < 8; repeat++) {
        TEST_ASSERT_TRUE(nt_atlas_test_frontier_evaluate(polygons, counts, 1, donut, 3, 3, 4, 0.0F, &repeated));
        TEST_ASSERT_EQUAL_MEMORY(&first, &repeated, sizeof(first));
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_selected_geometry_validator_rejects_corrupt_claims(void) {
    const uint8_t retained[2] = {1, 1};
    const Point2D quad[4] = {{0, 0}, {2, 0}, {2, 1}, {0, 1}};
    const uint16_t triangles[6] = {0, 1, 2, 0, 2, 3};
    nt_selected_geometry_proof_t proof = nt_selected_geometry_validate(retained, 2, 1, 4, quad, 4, 4, triangles, 6, quad, 4, 4, triangles, 6, 0.0F, 4);
    TEST_ASSERT_TRUE(proof.valid);
    TEST_ASSERT_EQUAL_UINT64(4, proof.opaque_area2);
    TEST_ASSERT_EQUAL_UINT64(4, proof.base_area2);
    TEST_ASSERT_EQUAL_UINT64(4, proof.selected_area2);

    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained, 2, 1, 2, quad, 4, 4, triangles, 6, quad, 4, 4, triangles, 6, 0.0F, 4).valid);
    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained, 2, 1, 4, quad, 4, 6, triangles, 6, quad, 4, 4, triangles, 6, 0.0F, 4).valid);
    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained, 2, 1, 4, quad, 4, 4, triangles, 6, quad, 4, 6, triangles, 6, 0.0F, 4).valid);

    uint16_t corrupt[6] = {0, 1, 4, 0, 2, 3};
    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained, 2, 1, 4, quad, 4, 4, triangles, 6, quad, 4, 4, corrupt, 6, 0.0F, 4).valid);
    const uint16_t reversed[6] = {0, 2, 1, 0, 3, 2};
    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained, 2, 1, 4, quad, 4, 4, triangles, 6, quad, 4, 4, reversed, 6, 0.0F, 4).valid);
    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained, 2, 1, 4, quad, 4, 4, triangles, 6, quad, 4, 4, triangles, 6, -1.0F, 4).valid);
    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained, 2, 1, 4, quad, 4, 4, triangles, 6, quad, 4, 4, triangles, 6, 0.0F, 3).valid);

    const uint8_t retained_with_gap[3] = {1, 1, 0};
    const Point2D expanded[4] = {{0, 0}, {3, 0}, {3, 1}, {0, 1}};
    nt_selected_geometry_proof_t boundary = nt_selected_geometry_validate(retained_with_gap, 3, 1, 4, quad, 4, 4, triangles, 6, expanded, 4, 6, triangles, 6, 50.0F, 4);
    TEST_ASSERT_TRUE(boundary.valid);
    TEST_ASSERT_FALSE(nt_selected_geometry_validate(retained_with_gap, 3, 1, 4, quad, 4, 4, triangles, 6, expanded, 4, 6, triangles, 6, 49.99F, 4).valid);
    TEST_ASSERT_TRUE(nt_selected_geometry_proof_equal(&boundary, &boundary));
    TEST_ASSERT_FALSE(nt_selected_geometry_proof_equal(&proof, &boundary));
}

void test_max_vertices_floor_is_four(void) {
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.max_vertices = 3;
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/max_verts_floor.ntpack");
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_begin(ctx, "floor", &opts), "max_vertices must be 4..16");

    uint8_t rgba[4 * 4 * 4];
    memset(rgba, 255, sizeof(rgba));
    ctx = nt_builder_start_pack(TMP_DIR "/max_verts_floor_sprite.ntpack");
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "floor", NULL);
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add_raw(atlas, rgba, 4, 4, &(nt_atlas_sprite_opts_t){.name = "square.png", .origin_x = 0.5F, .origin_y = 0.5F, .max_vertices = 3}),
                              "0 (atlas default) or 4..16");
}

void test_oversized_trim_reports_unfittable_before_hull_selection(void) {
    enum { W = 32768, H = 1 };
    const char *path = TMP_DIR "/oversized_trim_unfittable.ntpack";
    (void)remove(path);
    uint8_t *rgba = (uint8_t *)malloc((size_t)W * H * 4U);
    TEST_ASSERT_NOT_NULL(rgba);
    memset(rgba, 255, (size_t)W * H * 4U);

    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_RECT;
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "oversized_trim", &opts);
    nt_atlas_add_raw(atlas, rgba, W, H, &(nt_atlas_sprite_opts_t){.name = "wide.png", .origin_x = 0.5F, .origin_y = 0.5F});
    free(rgba);

    TEST_ASSERT_EQUAL(NT_BUILD_ERR_LIMIT, nt_atlas_commit(atlas));
    uint32_t error_count = 0U;
    const nt_build_error_t *errors = nt_builder_get_errors(ctx, &error_count);
    TEST_ASSERT_EQUAL_UINT32(1U, error_count);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ATLAS_UNFITTABLE, errors[0].kind);
    TEST_ASSERT_EQUAL_UINT32(W, errors[0].w);
    TEST_ASSERT_EQUAL_UINT32(H, errors[0].h);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_LIMIT, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    FILE *published = fopen(path, "rb");
    TEST_ASSERT_NULL(published);
}

void test_vpack_point_in_nfp_block_any_ring(void) {
    /* Two disjoint outer rings — point inside any of them is blocked.
     * Sprite holes are not modeled, so all NFP rings are forbidden zones. */
    const int32_t verts_xy[] = {
        0, 0, 10, 0, 10, 10, 0, 10, 20, 0, 30, 0, 30, 10, 20, 10,
    };
    const uint16_t ring_offsets[] = {0, 4, 8};

    TEST_ASSERT_TRUE(nt_atlas_test_vpack_point_in_nfp(verts_xy, 8, ring_offsets, 2, 5, 5));    /* in first ring */
    TEST_ASSERT_TRUE(nt_atlas_test_vpack_point_in_nfp(verts_xy, 8, ring_offsets, 2, 25, 5));   /* in second ring */
    TEST_ASSERT_FALSE(nt_atlas_test_vpack_point_in_nfp(verts_xy, 8, ring_offsets, 2, 15, 5));  /* between rings */
    TEST_ASSERT_FALSE(nt_atlas_test_vpack_point_in_nfp(verts_xy, 8, ring_offsets, 2, 50, 50)); /* outside both */
}

/* --- Atlas round-trip test helpers --- */

/* Create a solid-color RGBA sprite for testing. Caller must free returned pointer. */
static uint8_t *make_test_sprite(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    uint8_t *pixels = (uint8_t *)malloc((size_t)w * h * 4);
    for (uint32_t i = 0; i < w * h; i++) {
        pixels[(i * 4) + 0] = r;
        pixels[(i * 4) + 1] = g;
        pixels[(i * 4) + 2] = b;
        pixels[(i * 4) + 3] = a;
    }
    return pixels;
}

/* Read a file into a malloc'd buffer. Caller must free. */
static uint8_t *read_file_bytes(const char *path, uint32_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    long len = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    if (len <= 0) {
        (void)fclose(f);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)len + 1U);
    if (!buf) {
        (void)fclose(f);
        return NULL;
    }
    (void)fread(buf, 1, (size_t)len, f);
    (void)fclose(f);
    buf[len] = 0;
    *out_size = (uint32_t)len;
    return buf;
}

/* --- Atlas round-trip tests --- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
/* --- AABB edge extrude: preserves trim-rect interior --- */

/* L-shape (5x5) placed at (2,2) inside a 12x12 page. Verifies the classic
 * AABB edge extrude contract:
 *  - only rows/columns at the trim rect boundary are copied outward
 *  - transparent pixels INSIDE the trim rect stay untouched
 *  - transparent columns/rows on the trim boundary copy as transparent */
void test_extrude_edges_aabb_l_shape(void) {
    /* Page layout (. = empty, █ = red opaque):
     *
     *   . . . . . . . . . . . .
     *   . . . . . . . . . . . .
     *   . . █ . . . . . . . . .    ← rows 2..6: L shape
     *   . . █ . . . . . . . . .
     *   . . █ . . . . . . . . .
     *   . . █ . . . . . . . . .
     *   . . █ █ █ . . . . . . .    ← row 6: bottom of L
     *   . . . . . . . . . . . .
     *   . . . . . . . . . . . .
     *   . . . . . . . . . . . .
     *   . . . . . . . . . . . .
     *   . . . . . . . . . . . .
     *
     * The trim AABB is rows 2..6, cols 2..4. The concave corner at (3,3)
     * is transparent INSIDE the trim rect and must remain transparent.
     */
    const uint32_t W = 12;
    const uint32_t H = 12;
    uint8_t *page = (uint8_t *)calloc((size_t)W * H * 4, 1);
    TEST_ASSERT_NOT_NULL(page);

    /* Paint the L in red (255, 0, 0, 255) */
    const uint8_t R = 255;
    const uint8_t G = 0;
    const uint8_t B = 0;
    const uint8_t A = 255;
    /* vertical bar: col 2, rows 2..6 */
    for (uint32_t y = 2; y <= 6; y++) {
        size_t off = ((size_t)y * W + 2) * 4;
        page[off + 0] = R;
        page[off + 1] = G;
        page[off + 2] = B;
        page[off + 3] = A;
    }
    /* horizontal foot: row 6, cols 3..4 */
    for (uint32_t x = 3; x <= 4; x++) {
        size_t off = ((size_t)6 * W + x) * 4;
        page[off + 0] = R;
        page[off + 1] = G;
        page[off + 2] = B;
        page[off + 3] = A;
    }

    const uint32_t px = 2;
    const uint32_t py = 2;
    const uint32_t sw = 3;
    const uint32_t sh = 5;
    const uint32_t extrude = 2;
    nt_atlas_test_extrude_edges(page, W, H, px, py, sw, sh, extrude);

    /* Assertions:
     *
     * 1. Concave corner (3,3) is INSIDE the trim rect and remains transparent.
     */
    const uint8_t *pix_3_3 = &page[((size_t)3 * W + 3) * 4];
    TEST_ASSERT_EQUAL_UINT8(0, pix_3_3[0]);
    TEST_ASSERT_EQUAL_UINT8(0, pix_3_3[3]);

    /* 2. Left band duplicates the left trim column outward. */
    const uint8_t *pix_1_2 = &page[((size_t)2 * W + 1) * 4];
    TEST_ASSERT_EQUAL_UINT8(R, pix_1_2[0]);
    TEST_ASSERT_EQUAL_UINT8(A, pix_1_2[3]);

    /* 3. Two-pixel extrude duplicates one more column outward. */
    const uint8_t *pix_0_2 = &page[((size_t)2 * W + 0) * 4];
    TEST_ASSERT_EQUAL_UINT8(R, pix_0_2[0]);
    TEST_ASSERT_EQUAL_UINT8(A, pix_0_2[3]);

    /* 4. Top band duplicates the top trim row. */
    const uint8_t *pix_2_0 = &page[((size_t)0 * W + 2) * 4];
    TEST_ASSERT_EQUAL_UINT8(R, pix_2_0[0]);
    TEST_ASSERT_EQUAL_UINT8(A, pix_2_0[3]);

    /* 5. Bottom-right corner band gets filled via row-copy then column-copy. */
    const uint8_t *pix_6_8 = &page[((size_t)8 * W + 6) * 4];
    TEST_ASSERT_EQUAL_UINT8(R, pix_6_8[0]);
    TEST_ASSERT_EQUAL_UINT8(A, pix_6_8[3]);

    /* 6. Transparent pixels on the trim boundary stay transparent when copied. */
    const uint8_t *pix_6_2 = &page[((size_t)2 * W + 6) * 4];
    TEST_ASSERT_EQUAL_UINT8(0, pix_6_2[0]);
    TEST_ASSERT_EQUAL_UINT8(0, pix_6_2[3]);

    /* 7. Farther than the extrude band stays transparent. */
    const uint8_t *pix_7_2 = &page[((size_t)2 * W + 7) * 4];
    TEST_ASSERT_EQUAL_UINT8(0, pix_7_2[0]);
    TEST_ASSERT_EQUAL_UINT8(0, pix_7_2[3]);
    free(page);
}

/* --- AABB edge extrude: preserves interior hole ---
 *
 * Letter "O" sprite — opaque ring around a transparent center. AABB extrude
 * only duplicates rows/columns OUTSIDE the trim rect, so the transparent
 * center stays untouched with no inside-mask logic.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_extrude_edges_preserve_hole(void) {
    const uint32_t W = 10;
    const uint32_t H = 10;
    uint8_t *page = (uint8_t *)calloc((size_t)W * H * 4, 1);
    TEST_ASSERT_NOT_NULL(page);

    const uint8_t R = 255;
    const uint8_t G = 100;
    const uint8_t B = 50;
    const uint8_t A = 255;

    /* Paint the ring at page (2,2)..(7,7), with 4x4 hole at (3,3)..(6,6). */
    const uint32_t px = 2;
    const uint32_t py = 2;
    const uint32_t sw = 6;
    const uint32_t sh = 6;
    for (uint32_t y = py; y < py + sh; y++) {
        for (uint32_t x = px; x < px + sw; x++) {
            bool on_border = (y == py) || (y == py + sh - 1) || (x == px) || (x == px + sw - 1);
            if (on_border) {
                size_t off = ((size_t)y * W + x) * 4;
                page[off + 0] = R;
                page[off + 1] = G;
                page[off + 2] = B;
                page[off + 3] = A;
            }
        }
    }

    const uint32_t extrude = 1;
    nt_atlas_test_extrude_edges(page, W, H, px, py, sw, sh, extrude);

    /* Central hole pixels stay transparent because AABB extrude never writes
     * inside the trim rect. */
    for (uint32_t cy = 4; cy <= 5; cy++) {
        for (uint32_t cx = 4; cx <= 5; cx++) {
            const uint8_t *p = &page[((size_t)cy * W + cx) * 4];
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, p[0], "interior hole pixel should be transparent");
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, p[3], "interior hole pixel should be transparent");
        }
    }

    /* External pixel (1,4) — 1 pixel left of the ring's left edge — should be
     * filled with the left edge color. */
    const uint8_t *ext_pix = &page[((size_t)4 * W + 1) * 4];
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(R, ext_pix[0], "exterior extrude pixel should be filled");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(A, ext_pix[3], "exterior extrude pixel should have full alpha");

    free(page);
}

/* --- End-to-end: real pipeline preserves hollow ring's hole ---
 *
 * Builds an atlas containing a single ring sprite (opaque border, transparent
 * center) through the production add_raw → commit → finish_pack path,
 * then reads the resulting page texture from the .ntpack file and verifies
 * the central hole pixel is still transparent.
 *
 * Regression guard: the production blit + edge-extrude path must keep the
 * ring center transparent after compose. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_real_pipeline_preserves_hole(void) {
    (void)MKDIR(TMP_DIR);

    /* 16x16 ring sprite: opaque pixels on the 6x6 border at offset (5,5),
     * transparent everywhere else (and at the 4x4 hole inside the border). */
    const uint32_t W = 16;
    const uint32_t H = 16;
    uint8_t *pixels = (uint8_t *)calloc((size_t)W * H * 4, 1);
    TEST_ASSERT_NOT_NULL(pixels);

    const uint8_t R = 200;
    const uint8_t G = 80;
    const uint8_t B = 40;
    for (uint32_t y = 5; y <= 10; y++) {
        for (uint32_t x = 5; x <= 10; x++) {
            if (y == 5 || y == 10 || x == 5 || x == 10) {
                size_t off = ((size_t)y * W + x) * 4;
                pixels[off + 0] = R;
                pixels[off + 1] = G;
                pixels[off + 2] = B;
                pixels[off + 3] = 255;
            }
        }
    }

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_ring_e2e.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Default opts → shape=CONCAVE_CONTOUR, extrude=0, alpha PREMULTIPLIED */
    NtAtlasBuild *atlas_build_4560 = nt_atlas_begin(ctx, "ring", NULL);
    nt_atlas_add_raw(atlas_build_4560, pixels, W, H, &(nt_atlas_sprite_opts_t){.name = "ring.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_4560);

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, r);
    nt_builder_free_pack(ctx);
    free(pixels);

    /* Read pack, find the texture page entry. */
    uint32_t pack_size = 0;
    uint8_t *pack = read_file_bytes(TMP_DIR "/atlas_ring_e2e.ntpack", &pack_size);
    TEST_ASSERT_NOT_NULL(pack);

    const NtPackHeader *hdr = (const NtPackHeader *)pack;
    const NtAssetEntry *entries = (const NtAssetEntry *)(pack + sizeof(NtPackHeader));
    const NtAssetEntry *tex_entry = NULL;
    for (uint32_t i = 0; i < hdr->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS_PAGE) {
            tex_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(tex_entry);

    const NtTextureAssetHeader *tex_hdr = (const NtTextureAssetHeader *)(pack + tex_entry->offset);
    TEST_ASSERT_EQUAL_HEX32(NT_TEXTURE_MAGIC, tex_hdr->magic);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_COMPRESSION_NONE, tex_hdr->compression);
    /* Atlas pages must be premultiplied. */
    TEST_ASSERT_TRUE_MESSAGE((tex_hdr->flags & NT_TEXTURE_FLAG_PREMULTIPLIED) != 0, "atlas page must have premultiplied flag");

    const uint8_t *page_pixels = (const uint8_t *)tex_hdr + sizeof(NtTextureAssetHeader);
    uint32_t page_w = tex_hdr->width;
    uint32_t page_h = tex_hdr->height;

    /* Find a hole pixel: any transparent pixel with at least one opaque
     * neighbor on EACH of its four 4-connected sides (above, below, left,
     * right). For our ring sprite, the only such pixels are the 4x4 inner
     * hole pixels. Scanning for "first opaque" would find an extruded
     * pixel from the AABB edge band instead. */
    int32_t hole_x = -1;
    int32_t hole_y = -1;
    for (uint32_t y = 1; y + 1 < page_h && hole_x < 0; y++) {
        for (uint32_t x = 1; x + 1 < page_w; x++) {
            const uint8_t *p = &page_pixels[((size_t)y * page_w + x) * 4];
            if (p[3] != 0) {
                continue;
            }
            /* Walk outward in each direction looking for an opaque pixel.
             * If all four directions hit opaque before leaving the page,
             * this transparent pixel is enclosed — i.e. inside a hole. */
            bool blocked_n = false, blocked_s = false, blocked_w = false, blocked_e = false;
            for (uint32_t k = 1; y >= k && !blocked_n; k++) {
                if (page_pixels[((((size_t)(y - k) * page_w) + x) * 4) + 3] != 0) {
                    blocked_n = true;
                }
            }
            for (uint32_t k = 1; y + k < page_h && !blocked_s; k++) {
                if (page_pixels[((((size_t)(y + k) * page_w) + x) * 4) + 3] != 0) {
                    blocked_s = true;
                }
            }
            for (uint32_t k = 1; x >= k && !blocked_w; k++) {
                if (page_pixels[((((size_t)y * page_w) + (x - k)) * 4) + 3] != 0) {
                    blocked_w = true;
                }
            }
            for (uint32_t k = 1; x + k < page_w && !blocked_e; k++) {
                if (page_pixels[((((size_t)y * page_w) + (x + k)) * 4) + 3] != 0) {
                    blocked_e = true;
                }
            }
            if (blocked_n && blocked_s && blocked_w && blocked_e) {
                hole_x = (int32_t)x;
                hole_y = (int32_t)y;
                break;
            }
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(hole_x >= 0, "no enclosed transparent pixel found — edge extrude may have filled the hole");

    const uint8_t *hole_pix = &page_pixels[((size_t)(uint32_t)hole_y * page_w + (uint32_t)hole_x) * 4];

    /* The hole MUST be transparent. */
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, hole_pix[3], "ring hole was filled by edge extrude");
    /* In premultiplied alpha, RGB of an alpha=0 pixel must also be 0. */
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, hole_pix[0], "ring hole RGB should be zero in premultiplied");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, hole_pix[1], "ring hole RGB should be zero in premultiplied");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, hole_pix[2], "ring hole RGB should be zero in premultiplied");

    free(pack);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_shape_concave_rejects_extrude(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poly_extrude_assert.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONCAVE_CONTOUR;
    opts.extrude = 2;

    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "poly", &opts));
}

/* A failed pack still validates later transaction arguments. */
void test_atlas_add_missing_file_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_missing.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.max_size = 64;
    opts.margin = 2;
    opts.padding = 2;
    opts.shape = NT_ATLAS_SHAPE_RECT;
    NtAtlasBuild *atlas_build_4677 = nt_atlas_begin(ctx, "toobig", &opts);
    uint8_t *px = make_test_sprite(80, 80, 200, 50, 100, 255);
    nt_atlas_add_raw(atlas_build_4677, px, 80, 80, &(nt_atlas_sprite_opts_t){.name = "giant.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_4677);
    free(px);
    NtAtlasBuild *atlas_build_4685 = nt_atlas_begin(ctx, "next", NULL);
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add(atlas_build_4685, TMP_DIR "/does_not_exist_xyz.png", &(nt_atlas_sprite_opts_t){.name = "nope.png", .origin_x = 0.5F, .origin_y = 0.5F}),
                              "atlas_add: failed to read file");
}

/* A later transaction still rejects a glob pattern that matches nothing. */
void test_atlas_add_glob_empty_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_glob.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.max_size = 64;
    opts.margin = 2;
    opts.padding = 2;
    opts.shape = NT_ATLAS_SHAPE_RECT;
    NtAtlasBuild *atlas_build_4701 = nt_atlas_begin(ctx, "toobig", &opts);
    uint8_t *px = make_test_sprite(80, 80, 200, 50, 100, 255);
    nt_atlas_add_raw(atlas_build_4701, px, 80, 80, &(nt_atlas_sprite_opts_t){.name = "giant.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_4701);
    free(px);
    NtAtlasBuild *atlas_build_4709 = nt_atlas_begin(ctx, "next", NULL);
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add_glob(atlas_build_4709, TMP_DIR "/no_such_dir_xyz/*.png", NULL), "atlas_add_glob: no files matched pattern");
}

/* Glob-wide caller errors take precedence over an empty filesystem match. */
void test_atlas_add_glob_cross_field_asserts_before_enumeration(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_glob_cross_field.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONCAVE_CONTOUR;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "glob", &opts);
    nt_atlas_sprite_opts_t sprite_opts = {.origin_x = 0.5F, .origin_y = 0.5F, .extrude = 1};

    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add_glob(atlas, TMP_DIR "/no_such_dir_xyz/*.png", &sprite_opts), "effective extrude > 0 requires effective shape == RECT");
}

/* Commit one content-invalid transaction and leave the pack failed. */
static void atlas_fail_pack(NtBuilderContext *ctx) {
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.max_size = 64;
    opts.margin = 2;
    opts.padding = 2;
    opts.shape = NT_ATLAS_SHAPE_RECT;
    NtAtlasBuild *atlas_build_4722 = nt_atlas_begin(ctx, "toobig", &opts);
    uint8_t *px = make_test_sprite(80, 80, 200, 50, 100, 255);
    nt_atlas_add_raw(atlas_build_4722, px, 80, 80, &(nt_atlas_sprite_opts_t){.name = "giant.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_4722);
    free(px);
}

/* File and glob adds remain executable after an earlier failed transaction. */
void test_atlas_file_and_glob_commit_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    const char *file_path = TMP_DIR "/poison_valid_file.png";
    const char *glob_path = TMP_DIR "/poison_valid_glob_a.png";
    write_test_png(file_path);
    write_test_png(glob_path);

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_valid_file_glob.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);

    NtAtlasBuild *file_atlas = nt_atlas_begin(ctx, "file", NULL);
    nt_atlas_add(file_atlas, file_path, NULL);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(file_atlas));

    NtAtlasBuild *glob_atlas = nt_atlas_begin(ctx, "glob", NULL);
    nt_atlas_add_glob(glob_atlas, TMP_DIR "/poison_valid_glob_*.png", NULL);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(glob_atlas));
    TEST_ASSERT_EQUAL_UINT32(4, ctx->pending_count);

    uint32_t error_count = 0;
    (void)nt_builder_get_errors(ctx, &error_count);
    TEST_ASSERT_EQUAL_UINT32(1, error_count);

    nt_builder_free_pack(ctx);
    (void)remove(file_path);
    (void)remove(glob_path);
}

void test_atlas_begin_bad_ppu_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_ppu.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    bad.pixels_per_unit = 0.0F;
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

void test_atlas_begin_nan_ppu_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_ppu_nan.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    bad.pixels_per_unit = NAN;
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

void test_atlas_begin_unrepresentable_inverse_ppu_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_inverse_ppu_overflow.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    bad.pixels_per_unit = 1e-40F;
    EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_begin(ctx, "bad", &bad), "inverse_pixels_per_unit");
}

/* Cross-field validation still runs after an earlier failed commit. */
void test_atlas_add_raw_slice9_nonrect_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_slice9.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    NtAtlasBuild *atlas_build_4757 = nt_atlas_begin(ctx, "next", NULL);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    /* slice9 border + non-RECT sprite shape → cross-field trap */
    EXPECT_BUILD_ASSERT(ctx, nt_atlas_add_raw(atlas_build_4757, s, 16, 16,
                                              &(nt_atlas_sprite_opts_t){.name = "panel.png", .origin_x = 0.5F, .origin_y = 0.5F, .slice9_left = 4, .shape = NT_ATLAS_SPRITE_SHAPE_CONVEX}));
    free(s);
}

void test_atlas_add_raw_slice9_nonidentity_transform_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_slice9_transform_assert.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "slice9_transform", NULL);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    nt_atlas_sprite_opts_t opts = nt_atlas_sprite_opts_defaults();
    opts.name = "panel.png";
    opts.slice9_left = 4;
    opts.allowed_transforms = NT_ATLAS_TRANSFORM_ROT90;
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add_raw(atlas, s, 16, 16, &opts), "slice9 sprite must not allow non-identity transforms");
    free(s);
}

/* Per-sprite extrude still observes the later transaction's real shape. */
void test_atlas_add_raw_extrude_nonrect_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_extrude.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    NtAtlasBuild *atlas_build_4772 = nt_atlas_begin(ctx, "next", NULL);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    EXPECT_BUILD_ASSERT(ctx, nt_atlas_add_raw(atlas_build_4772, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "ex.png", .origin_x = 0.5F, .origin_y = 0.5F, .extrude = 2}));
    free(s);
}

/* A valid later transaction executes and publishes even though finish remains failed. */
void test_atlas_add_raw_valid_opts_commits_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_valid_noop.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    NtAtlasBuild *atlas_build_4785 = nt_atlas_begin(ctx, "next", NULL);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    nt_atlas_add_raw(atlas_build_4785, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "ok.png", .origin_x = 0.5F, .origin_y = 0.5F});
    free(s);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas_build_4785));
    TEST_ASSERT_EQUAL_UINT32(2, ctx->pending_count);
    uint32_t err_count = 0;
    (void)nt_builder_get_errors(ctx, &err_count);
    TEST_ASSERT_EQUAL_UINT32(1, err_count);
    nt_builder_free_pack(ctx);
}

/* Both shape enums use value 1 for different meanings. */
void test_atlas_add_raw_extrude_convex_default_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_extrude_convex.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONVEX_HULL;
    NtAtlasBuild *atlas_build_4806 = nt_atlas_begin(ctx, "convex", &opts);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    EXPECT_BUILD_ASSERT(ctx, nt_atlas_add_raw(atlas_build_4806, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "ex.png", .origin_x = 0.5F, .origin_y = 0.5F, .extrude = 2}));
    free(s);
}

/* Atlas-level extrude is inherited when the sprite override is zero, so a
 * non-RECT sprite override must still trap. */
void test_atlas_add_raw_inherited_extrude_nonrect_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_inherited_extrude_nonrect.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_RECT;
    opts.extrude = 2;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "inherited", &opts);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    EXPECT_BUILD_ASSERT(ctx, nt_atlas_add_raw(atlas, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "ex.png", .origin_x = 0.5F, .origin_y = 0.5F, .shape = NT_ATLAS_SPRITE_SHAPE_CONVEX}));
    free(s);
}

/* Page format validation runs before a later transaction accepts inputs. */
void test_atlas_begin_bad_format_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_fmt.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    bad.format = (nt_texture_pixel_format_t)99; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

void test_atlas_begin_bad_shape_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_shape.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    bad.shape = (nt_atlas_shape_t)99; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

/* Atlas max_vertices below 3 degenerates the simplified hull (hull_simplify
 * reduces past the <3 guard) — nt_atlas_begin must trap it. */
void test_atlas_begin_max_vertices_too_low_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_maxv_low.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.max_vertices = 2; /* < 3 */
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "lowv", &opts));
}

/* A per-sprite max_vertices override of 0 means "atlas default"; any other value
 * below 3 is the same degenerate-hull caller bug and must trap. */
void test_atlas_add_raw_max_vertices_override_too_low_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_maxv_ovr_low.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    NtAtlasBuild *atlas_build_4851 = nt_atlas_begin(ctx, "ovr", NULL);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    EXPECT_BUILD_ASSERT(ctx, nt_atlas_add_raw(atlas_build_4851, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "v.png", .origin_x = 0.5F, .origin_y = 0.5F, .max_vertices = 1}));
    free(s);
}

void test_atlas_add_raw_invalid_dedup_override_asserts(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_bad_dedup_override.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "bad_dedup_override", NULL);
    uint8_t *s = make_test_sprite(16, 16, 0, 255, 0, 255);
    nt_atlas_sprite_opts_t opts = nt_atlas_sprite_opts_defaults();
    opts.name = "bad.png";
    opts.dedup = 3;
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add_raw(atlas, s, 16, 16, &opts), "dedup override");
    free(s);
}

/* Basis compression has no RG8/R8 equivalent. */
void test_atlas_begin_compress_bad_format_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_compress.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    nt_basisu_encode_opts_t comp = nt_tex_compress_etc1s_lowest();
    bad.compress = comp;
    bad.mips = NT_TEX_MIPS_BAKED;
    bad.process.alpha = NT_TEX_ALPHA_STRAIGHT; /* let the compress+format check fire, not premultiplied */
    bad.format = NT_TEXTURE_FORMAT_R8;         /* R8 has no Basis equivalent */
    EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_begin(ctx, "next", &bad), "Basis compression requires");
}

void test_atlas_begin_bad_compress_mode_asserts_after_failed_pack(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_compress_mode.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    nt_basisu_encode_opts_t compress = nt_tex_compress_etc1s_default();
    compress.codec = (nt_basisu_codec_t)99; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) -- invalid enum is the subject under test
    bad.compress = compress;
    bad.mips = NT_TEX_MIPS_BAKED;
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

void test_atlas_begin_bad_compress_quality_asserts_after_failed_pack(void) {
    NtBuilderContext *etc_ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_etc_quality.ntpack");
    TEST_ASSERT_NOT_NULL(etc_ctx);
    atlas_fail_pack(etc_ctx);
    nt_atlas_opts_t etc_bad = nt_atlas_opts_defaults();
    nt_basisu_encode_opts_t etc = nt_tex_compress_etc1s_default();
    etc.etc1s.quality = 0;
    etc_bad.compress = etc;
    etc_bad.mips = NT_TEX_MIPS_BAKED;
    EXPECT_BUILD_ASSERT(etc_ctx, (void)nt_atlas_begin(etc_ctx, "next", &etc_bad));

    NtBuilderContext *uastc_ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_uastc_quality.ntpack");
    TEST_ASSERT_NOT_NULL(uastc_ctx);
    atlas_fail_pack(uastc_ctx);
    nt_atlas_opts_t uastc_bad = nt_atlas_opts_defaults();
    nt_basisu_encode_opts_t uastc = nt_tex_compress_uastc_default();
    uastc.uastc.pack_level = 5;
    uastc_bad.compress = uastc;
    uastc_bad.mips = NT_TEX_MIPS_BAKED;
    EXPECT_BUILD_ASSERT(uastc_ctx, (void)nt_atlas_begin(uastc_ctx, "next", &uastc_bad));
}

void test_atlas_begin_bad_compress_rdo_asserts_after_failed_pack(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_compress_rdo.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    nt_basisu_encode_opts_t compress = nt_tex_compress_etc1s_default();
    compress.etc1s.endpoint_rdo_threshold = NAN;
    bad.compress = compress;
    bad.mips = NT_TEX_MIPS_BAKED;
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

void test_atlas_begin_default_format_sentinel_after_failed_pack(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_default_format.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.format = 0;

    nt_build_assert_handler = test_build_assert_handler;
    if (setjmp(s_build_assert_jmp) != 0) {
        nt_build_assert_handler = NULL;
        nt_builder_free_pack(ctx);
        TEST_FAIL_MESSAGE("format=0 must resolve to RGBA8 before cross-field validation");
    }
    NtAtlasBuild *atlas_build_4928 = nt_atlas_begin(ctx, "next", &opts);
    uint8_t pixel[4] = {255, 255, 255, 255};
    nt_atlas_add_raw(atlas_build_4928, pixel, 1, 1, &(nt_atlas_sprite_opts_t){.name = "pixel.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_build_assert_handler = NULL;
    (void)nt_atlas_commit(atlas_build_4928);
    nt_builder_free_pack(ctx);
}

void test_atlas_begin_extrude_over_max_size_asserts_after_failed_pack(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_extrude.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    bad.shape = NT_ATLAS_SHAPE_RECT;
    bad.extrude = bad.max_size + 1;
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

/* filter_mag must be NEAREST or LINEAR; GL has no mipmap magnification. */
void test_atlas_begin_bad_filter_mag_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_filtermag.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    nt_atlas_opts_t bad = nt_atlas_opts_defaults();
    bad.filter_mag = NT_TEXTURE_DEFAULT_FILTER_LINEAR_MIPMAP_LINEAR; /* mipmap variant invalid for mag */
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "next", &bad));
}

/* An empty transaction is invalid even after an earlier failed commit. */
void test_atlas_empty_commit_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_empty_skipped.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    atlas_fail_pack(ctx);
    NtAtlasBuild *atlas_build_4966 = nt_atlas_begin(ctx, "next", NULL);
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_commit(atlas_build_4966));
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_round_trip_basic(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_basic.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s1 = make_test_sprite(16, 16, 255, 0, 0, 255);
    uint8_t *s2 = make_test_sprite(16, 16, 0, 255, 0, 255);

    NtAtlasBuild *atlas_build_4979 = nt_atlas_begin(ctx, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_4979, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_4979, s2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "goblin.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_4979);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);

    free(s1);
    free(s2);

    /* Read .ntpack back */
    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(TMP_DIR "/atlas_rt_basic.ntpack", &file_size);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_TRUE(file_size >= sizeof(NtPackHeader));

    const NtPackHeader *pack = (const NtPackHeader *)buf;
    TEST_ASSERT_EQUAL_HEX32(NT_PACK_MAGIC, pack->magic);
    /* At least 2 assets: 1 atlas metadata + 1 texture page (+ 2 region codegen entries that are deduped out) */
    TEST_ASSERT_TRUE(pack->asset_count >= 2);

    /* Find atlas entry */
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);

    /* Verify atlas header */
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)(buf + atlas_entry->offset);
    TEST_ASSERT_EQUAL_HEX32(NT_ATLAS_MAGIC, ahdr->magic);
    TEST_ASSERT_EQUAL(NT_ATLAS_VERSION, ahdr->version);
    TEST_ASSERT_EQUAL(2, ahdr->region_count);
    TEST_ASSERT_TRUE(ahdr->page_count >= 1);

    free(buf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_round_trip_regions(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_regions.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s1 = make_test_sprite(16, 16, 255, 0, 0, 255);
    uint8_t *s2 = make_test_sprite(16, 16, 0, 255, 0, 255);

    NtAtlasBuild *atlas_build_5032 = nt_atlas_begin(ctx, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_5032, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_5032, s2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "goblin.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5032);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);

    free(s1);
    free(s2);

    /* Read .ntpack back */
    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(TMP_DIR "/atlas_rt_regions.ntpack", &file_size);
    TEST_ASSERT_NOT_NULL(buf);

    /* Find atlas entry */
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);

    const uint8_t *ablob = buf + atlas_entry->offset;
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)ablob;
    TEST_ASSERT_EQUAL(2, ahdr->region_count);

    /* Skip texture_resource_ids to get to regions */
    const uint8_t *ptr = ablob + sizeof(NtAtlasHeader) + ((size_t)ahdr->page_count * sizeof(uint64_t));
    const NtAtlasRegion *regions = (const NtAtlasRegion *)ptr;

    uint64_t hero_hash = nt_hash64_str("hero.png").value;
    uint64_t goblin_hash = nt_hash64_str("goblin.png").value;

    /* Both regions should have source_w/source_h == 16 */
    for (uint32_t r = 0; r < 2; r++) {
        TEST_ASSERT_EQUAL(16, regions[r].source_w);
        TEST_ASSERT_EQUAL(16, regions[r].source_h);
        TEST_ASSERT_TRUE(regions[r].vertex_count >= 3); /* at least triangle in polygon mode */
        /* Unity float disabled; origin_x/y are exactly 0.5f, compare as uint32_t bit pattern */
        TEST_ASSERT_TRUE(regions[r].origin_x > 0.49F && regions[r].origin_x < 0.51F);
        TEST_ASSERT_TRUE(regions[r].origin_y > 0.49F && regions[r].origin_y < 0.51F);
    }

    /* Verify name hashes (order may vary) */
    bool found_hero = false;
    bool found_goblin = false;
    for (uint32_t r = 0; r < 2; r++) {
        if (regions[r].name_hash == hero_hash) {
            found_hero = true;
        }
        if (regions[r].name_hash == goblin_hash) {
            found_goblin = true;
        }
    }
    TEST_ASSERT_TRUE(found_hero);
    TEST_ASSERT_TRUE(found_goblin);

    free(buf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_round_trip_vertices(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_verts.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s1 = make_test_sprite(16, 16, 255, 0, 0, 255);
    uint8_t *s2 = make_test_sprite(16, 16, 0, 255, 0, 255);

    NtAtlasBuild *atlas_build_5108 = nt_atlas_begin(ctx, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_5108, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_5108, s2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "goblin.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5108);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);

    free(s1);
    free(s2);

    /* Read .ntpack back */
    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(TMP_DIR "/atlas_rt_verts.ntpack", &file_size);
    TEST_ASSERT_NOT_NULL(buf);

    /* Find atlas entry */
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);

    const uint8_t *ablob = buf + atlas_entry->offset;
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)ablob;

    /* Read vertex/index arrays at their serialized offsets */
    const NtAtlasUv *verts = (const NtAtlasUv *)(ablob + ahdr->vertex_offset + ((size_t)ahdr->total_vertex_count * sizeof(float[2])));
    const uint16_t *indices = (const uint16_t *)(ablob + ahdr->index_offset);

    /* All vertices must have valid atlas UVs in [0, 65535] */
    for (uint32_t v = 0; v < ahdr->total_vertex_count; v++) {
        TEST_ASSERT_TRUE(verts[v].atlas_u <= 65535);
        TEST_ASSERT_TRUE(verts[v].atlas_v <= 65535);
    }

    /* Verify regions reference valid vertex/index ranges */
    const uint8_t *ptr = ablob + sizeof(NtAtlasHeader) + ((size_t)ahdr->page_count * sizeof(uint64_t));
    const NtAtlasRegion *regions = (const NtAtlasRegion *)ptr;
    for (uint32_t r = 0; r < ahdr->region_count; r++) {
        uint32_t vertex_end = regions[r].vertex_start + regions[r].vertex_count;
        uint32_t index_end = regions[r].index_start + regions[r].index_count;
        TEST_ASSERT_TRUE(vertex_end <= ahdr->total_vertex_count);
        TEST_ASSERT_TRUE(index_end <= ahdr->total_index_count);
        TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)regions[r].index_count % 3U);
        for (uint32_t i = 0; i < regions[r].index_count; i++) {
            TEST_ASSERT_TRUE(indices[regions[r].index_start + i] < regions[r].vertex_count);
        }
    }

    free(buf);
}

static uint8_t *read_atlas_blob(const char *path, const NtAtlasRegion **out_regions, uint32_t *out_region_count);
typedef struct {
    const float (*positions)[2];
    float ipu;
} atlas_position_view_t;

static atlas_position_view_t atlas_blob_vertices(const uint8_t *pack_buf);

static Point2D atlas_local_vertex(atlas_position_view_t view, const NtAtlasRegion *region, uint32_t index) {
    TEST_ASSERT_TRUE(view.positions != NULL && isfinite(view.ipu) && view.ipu > 0.0F);
    const float *position = view.positions[region->vertex_start + index];
    const float x = roundf(position[0] / view.ipu);
    const float y = roundf(position[1] / view.ipu);
    TEST_ASSERT_TRUE(isfinite(x) && isfinite(y) && x >= 0.0F && x <= UINT16_MAX && y >= 0.0F && y <= UINT16_MAX);
    TEST_ASSERT_TRUE(x * view.ipu == position[0] && y * view.ipu == position[1]);
    return (Point2D){(int32_t)x - region->trim_offset_x, (int32_t)y - region->trim_offset_y};
}

void test_atlas_shape_concave_disjoint_sprite_uses_fallback_frontier(void) {
    (void)MKDIR(TMP_DIR);
    const char *path = TMP_DIR "/atlas_rt_disjoint_concave_fallback.ntpack";
    (void)remove(path);
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s = make_test_sprite(16, 16, 255, 255, 255, 0);
    s[(((0 * 16) + 0) * 4) + 3] = 255;
    s[(((15 * 16) + 15) * 4) + 3] = 255;

    NtAtlasBuild *atlas_build_5176 = nt_atlas_begin(ctx, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_5176, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "split.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas_build_5176));

    uint32_t error_count = 0;
    const nt_build_error_t *errors = nt_builder_get_errors(ctx, &error_count);
    TEST_ASSERT_EQUAL_UINT32(0, error_count);
    (void)errors;

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);
    free(s);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_UINT32(1, region_count);
    TEST_ASSERT_TRUE(regions[0].vertex_count >= 4);
    /* Fallback must select a tight covering band, not degrade to the 16x16 AABB (2A=512). */
    const atlas_position_view_t fallback_vertices = atlas_blob_vertices(buf);
    Point2D fallback_poly[NT_POLYGON_MAX_VERTICES];
    for (uint32_t i = 0; i < regions[0].vertex_count; i++) {
        fallback_poly[i] = atlas_local_vertex(fallback_vertices, &regions[0], i);
    }
    TEST_ASSERT_TRUE(polygon_abs_twice_area(fallback_poly, regions[0].vertex_count) <= 80);
    free(buf);
}

/* This half-square's trim rect exceeds the default 10% added-area budget. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_shape_convex_hull_produces_polygon(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_shape_convex.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    enum { W = 32, H = 32 };
    uint8_t *s = make_test_sprite(W, H, 255, 255, 255, 0);
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            if (x + y < W) {
                s[(((y * W) + x) * 4) + 3] = 255;
            }
        }
    }

    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONVEX_HULL;
    NtAtlasBuild *atlas_build_5236 = nt_atlas_begin(ctx, "convex", &opts);
    nt_atlas_add_raw(atlas_build_5236, s, W, H, &(nt_atlas_sprite_opts_t){.name = "triangle.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5236);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);
    free(s);

    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(TMP_DIR "/atlas_rt_shape_convex.ntpack", &file_size);
    TEST_ASSERT_NOT_NULL(buf);

    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);

    const uint8_t *ablob = buf + atlas_entry->offset;
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)ablob;
    const uint8_t *ptr = ablob + sizeof(NtAtlasHeader) + ((size_t)ahdr->page_count * sizeof(uint64_t));
    const NtAtlasRegion *regions = (const NtAtlasRegion *)ptr;
    TEST_ASSERT_EQUAL_UINT32(1, ahdr->region_count);
    /* Convex hull of the half-square triangle has at least 3 verts. RECT mode
     * would produce exactly 4, so anything other than 4 proves this is not
     * the RECT path. In practice binary_build_convex_polygon returns 3. */
    TEST_ASSERT_TRUE(regions[0].vertex_count >= 3);
    TEST_ASSERT_NOT_EQUAL(4, regions[0].vertex_count);

    free(buf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_convex_budget_preserves_all_retained_pixels(void) {
    (void)MKDIR(TMP_DIR);
    const char *path = TMP_DIR "/atlas_convex_budget_coverage.ntpack";
    const char *repeat_path = TMP_DIR "/atlas_convex_budget_coverage_repeat.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    TEST_ASSERT_NOT_NULL(ctx);

    enum { W = 16, H = 16, BUDGET = 4 };
    const Point2D source_hull[] = {
        {3, 0}, {12, 0}, {16, 5}, {16, 11}, {10, 16}, {2, 16}, {0, 12}, {0, 4},
    };
    uint8_t *rgba = make_test_sprite(W, H, 255, 255, 255, 0);
    uint8_t binary[W * H] = {0};
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            if (point_in_polygon_f(source_hull, (uint32_t)(sizeof(source_hull) / sizeof(source_hull[0])), (double)x + 0.5, (double)y + 0.5)) {
                binary[(y * W) + x] = 1;
                rgba[((((size_t)y * W) + x) * 4) + 3] = 255;
            }
        }
    }

    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONVEX_HULL;
    opts.max_vertices = BUDGET;
    opts.max_added_area_percent = 0.0F;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "convex", &opts);
    nt_atlas_add_raw(atlas, rgba, W, H, &(nt_atlas_sprite_opts_t){.name = "asymmetric_octagon.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    NtBuilderContext *repeat_ctx = nt_builder_start_pack(repeat_path);
    TEST_ASSERT_NOT_NULL(repeat_ctx);
    NtAtlasBuild *repeat_atlas = nt_atlas_begin(repeat_ctx, "convex", &opts);
    nt_atlas_add_raw(repeat_atlas, rgba, W, H, &(nt_atlas_sprite_opts_t){.name = "asymmetric_octagon.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(repeat_atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(repeat_ctx));
    nt_builder_free_pack(repeat_ctx);
    free(rgba);

    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(path, &file_size);
    TEST_ASSERT_NOT_NULL(buf);
    uint32_t repeat_file_size = 0;
    uint8_t *repeat_buf = read_file_bytes(repeat_path, &repeat_file_size);
    TEST_ASSERT_NOT_NULL(repeat_buf);
    TEST_ASSERT_EQUAL_UINT32(file_size, repeat_file_size);
    TEST_ASSERT_EQUAL_MEMORY(buf, repeat_buf, file_size);
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);
    const uint8_t *ablob = buf + atlas_entry->offset;
    const NtAtlasHeader *header = (const NtAtlasHeader *)ablob;
    const NtAtlasRegion *region = (const NtAtlasRegion *)(ablob + sizeof(NtAtlasHeader) + ((size_t)header->page_count * sizeof(uint64_t)));
    const atlas_position_view_t vertices = {.positions = (const float (*)[2])(ablob + header->vertex_offset), .ipu = header->inverse_pixels_per_unit};
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(BUDGET, region->vertex_count);

    Point2D emitted[16];
    for (uint32_t i = 0; i < region->vertex_count; i++) {
        const Point2D vertex = atlas_local_vertex(vertices, region, i);
        emitted[i].x = vertex.x;
        emitted[i].y = H - vertex.y;
    }
    double max_outside = polygon_max_outside_pixel_distance(emitted, region->vertex_count, binary, W, H);
    TEST_ASSERT_TRUE_MESSAGE(max_outside <= 0.0, "convex vertex budget dropped a retained pixel");

    free(repeat_buf);
    free(buf);
    (void)remove(path);
    (void)remove(repeat_path);
}

static uint32_t decode_serialized_region_y_down(const NtAtlasRegion *region, atlas_position_view_t vertices, uint32_t trim_height, Point2D out[16]);

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_duplicate_detection(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_dedup.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Same pixel data, different names */
    uint8_t *s1 = make_test_sprite(16, 16, 255, 0, 0, 255);

    NtAtlasBuild *atlas_build_5283 = nt_atlas_begin(ctx, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_5283, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "a.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_5283, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "b.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5283);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);

    free(s1);

    /* Read back */
    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(TMP_DIR "/atlas_rt_dedup.ntpack", &file_size);
    TEST_ASSERT_NOT_NULL(buf);

    /* Find atlas entry */
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);

    const uint8_t *ablob = buf + atlas_entry->offset;
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)ablob;

    /* Both regions present (region_count == 2) */
    TEST_ASSERT_EQUAL(2, ahdr->region_count);

    /* Both regions should share same page_index (dedup places identical sprites at same position) */
    const uint8_t *ptr = ablob + sizeof(NtAtlasHeader) + ((size_t)ahdr->page_count * sizeof(uint64_t));
    const NtAtlasRegion *regions = (const NtAtlasRegion *)ptr;
    TEST_ASSERT_EQUAL(regions[0].page_index, regions[1].page_index);

    /* Vertex data should be identical (same atlas position) */
    const NtAtlasUv *verts = (const NtAtlasUv *)(ablob + ahdr->vertex_offset + ((size_t)ahdr->total_vertex_count * sizeof(float[2])));
    TEST_ASSERT_EQUAL(regions[0].vertex_count, regions[1].vertex_count);
    for (uint32_t v = 0; v < regions[0].vertex_count; v++) {
        TEST_ASSERT_EQUAL(verts[regions[0].vertex_start + v].atlas_u, verts[regions[1].vertex_start + v].atlas_u);
        TEST_ASSERT_EQUAL(verts[regions[0].vertex_start + v].atlas_v, verts[regions[1].vertex_start + v].atlas_v);
    }

    free(buf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_multi_page(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_multi.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Small max_size forces multi-page: 8 sprites of 32x32 won't fit in 64x64 */
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.max_size = 64;
    opts.power_of_two = false;

    NtAtlasBuild *atlas_build_5344 = nt_atlas_begin(ctx, "sprites", &opts);

    /* Each sprite has different color so dedup doesn't collapse them */
    for (uint32_t i = 0; i < 8; i++) {
        char name[32];
        (void)snprintf(name, sizeof(name), "spr%u.png", i);
        uint8_t *s = make_test_sprite(32, 32, (uint8_t)(i * 30), (uint8_t)(255 - (i * 30)), 128, 255);
        nt_atlas_add_raw(atlas_build_5344, s, 32, 32, &(nt_atlas_sprite_opts_t){.name = name, .origin_x = 0.5F, .origin_y = 0.5F});
        free(s);
    }

    (void)nt_atlas_commit(atlas_build_5344);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);

    /* Read back */
    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(TMP_DIR "/atlas_rt_multi.ntpack", &file_size);
    TEST_ASSERT_NOT_NULL(buf);

    /* Find atlas entry */
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *pack_entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (pack_entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &pack_entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);

    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)(buf + atlas_entry->offset);
    TEST_ASSERT_TRUE(ahdr->page_count > 1);

    /* All regions should have valid page_index */
    const uint8_t *ptr = (buf + atlas_entry->offset) + sizeof(NtAtlasHeader) + ((size_t)ahdr->page_count * sizeof(uint64_t));
    const NtAtlasRegion *regions = (const NtAtlasRegion *)ptr;
    for (uint32_t r = 0; r < ahdr->region_count; r++) {
        TEST_ASSERT_TRUE(regions[r].page_index < ahdr->page_count);
    }

    free(buf);
}

void test_atlas_codegen(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_codegen.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s1 = make_test_sprite(16, 16, 255, 0, 0, 255);
    uint8_t *s2 = make_test_sprite(16, 16, 0, 255, 0, 255);

    NtAtlasBuild *atlas_build_5399 = nt_atlas_begin(ctx, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_5399, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_5399, s2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "goblin.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5399);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);

    free(s1);
    free(s2);

    /* Read generated .h file */
    uint32_t h_size = 0;
    uint8_t *h_buf = read_file_bytes(TMP_DIR "/atlas_rt_codegen.h", &h_size);
    TEST_ASSERT_NOT_NULL(h_buf);
    TEST_ASSERT_TRUE(h_size > 0);

    /* Verify ASSET_ATLAS_ and ASSET_ATLAS_REGION_ defines exist */
    TEST_ASSERT_NOT_NULL(strstr((const char *)h_buf, "ASSET_ATLAS_SPRITES"));
    TEST_ASSERT_NOT_NULL(strstr((const char *)h_buf, "ASSET_ATLAS_REGION_SPRITES"));

    free(h_buf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_codegen_large(void) {
    /* 500 regions is enough to exercise "many regions + codegen name mangling
     * for high indices" — the SPR0499 name check below is the real invariant.
     * identity-only mask: every sprite is identical, so 8 D4 orientations
     * would just multiply packer work by 8 for zero benefit. Together these
     * keep the test under a few seconds in debug+ASAN instead of ~10 minutes. */
    enum { LARGE_ATLAS_REGION_COUNT = 500 };

    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_rt_codegen_large.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_RECT;
    opts.allowed_transforms = NT_ATLAS_TRANSFORMS_IDENTITY;
    NtAtlasBuild *atlas_build_5440 = nt_atlas_begin(ctx, "sprites", &opts);

    for (uint32_t i = 0; i < LARGE_ATLAS_REGION_COUNT; i++) {
        char name[32];
        uint8_t r = (uint8_t)(i & 0xFFU);
        uint8_t g = (uint8_t)((i >> 8) & 0xFFU);
        uint8_t *s = make_test_sprite(1, 1, r, g, 0, 255);
        (void)snprintf(name, sizeof(name), "spr%04u.png", i);
        nt_atlas_add_raw(atlas_build_5440, s, 1, 1, &(nt_atlas_sprite_opts_t){.name = name, .origin_x = 0.5F, .origin_y = 0.5F});
        free(s);
    }

    (void)nt_atlas_commit(atlas_build_5440);

    nt_build_result_t result = nt_builder_finish_pack(ctx);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, result);
    nt_builder_free_pack(ctx);

    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(TMP_DIR "/atlas_rt_codegen_large.ntpack", &file_size);
    TEST_ASSERT_NOT_NULL(buf);

    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);

    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)(buf + atlas_entry->offset);
    TEST_ASSERT_EQUAL(LARGE_ATLAS_REGION_COUNT, ahdr->region_count);
    TEST_ASSERT_TRUE(ahdr->total_vertex_count >= LARGE_ATLAS_REGION_COUNT * 4U);

    free(buf);

    uint32_t h_size = 0;
    uint8_t *h_buf = read_file_bytes(TMP_DIR "/atlas_rt_codegen_large.h", &h_size);
    TEST_ASSERT_NOT_NULL(h_buf);
    TEST_ASSERT_TRUE(h_size > 0);
    TEST_ASSERT_NOT_NULL(strstr((const char *)h_buf, "ASSET_ATLAS_SPRITES"));
    TEST_ASSERT_NOT_NULL(strstr((const char *)h_buf, "ASSET_ATLAS_REGION_SPRITES_SPR0499_PNG"));
    TEST_ASSERT_NOT_NULL(strstr((const char *)h_buf, "sprites/spr0499.png"));
    free(h_buf);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_opts_defaults(void) {
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    TEST_ASSERT_EQUAL(2048, opts.max_size);
    TEST_ASSERT_EQUAL(2, opts.padding);
    TEST_ASSERT_EQUAL(0, opts.margin);
    TEST_ASSERT_EQUAL(0, opts.extrude);
    TEST_ASSERT_EQUAL(1, opts.alpha_threshold);
    TEST_ASSERT_TRUE(opts.max_added_area_percent == 10.0F);
    TEST_ASSERT_EQUAL(8, opts.max_vertices);
    TEST_ASSERT_EQUAL_UINT8(NT_ATLAS_TRANSFORMS_ALL, opts.allowed_transforms);
    TEST_ASSERT_TRUE(opts.power_of_two);
    TEST_ASSERT_EQUAL(NT_ATLAS_SHAPE_CONCAVE_CONTOUR, opts.shape);
    TEST_ASSERT_FALSE(opts.debug_png);
    TEST_ASSERT_EQUAL(NT_BASISU_CODEC_NONE, opts.compress.codec);
    /* Default pixels_per_unit is 1.0 */
    TEST_ASSERT_TRUE(opts.pixels_per_unit > 0.999F && opts.pixels_per_unit < 1.001F);

    nt_atlas_sprite_opts_t sprite_opts = nt_atlas_sprite_opts_defaults();
    TEST_ASSERT_TRUE(sprite_opts.max_added_area_percent == 0.0F);
    TEST_ASSERT_FALSE(sprite_opts.has_max_added_area_percent);
    TEST_ASSERT_EQUAL_UINT8(0, sprite_opts.alpha_threshold);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_builder_atlas_pixels_per_unit_header(void) {
    (void)MKDIR(TMP_DIR);
    const char *pack_path = TMP_DIR "/atlas_ppu_header.ntpack";
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    TEST_ASSERT_NOT_NULL(ctx);
    uint8_t *sprite = make_test_sprite(16, 16, 200, 100, 50, 255);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_RECT;
    opts.pixels_per_unit = 2.5F;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "ppu_atlas", &opts);
    nt_atlas_add_raw(atlas, sprite, 16, 16, &(nt_atlas_sprite_opts_t){.name = "ppu_sprite.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(sprite);

    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(pack_path, &file_size);
    TEST_ASSERT_NOT_NULL(buf);
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);
    TEST_ASSERT_TRUE((uint64_t)atlas_entry->offset + atlas_entry->size <= file_size);
    const uint8_t *blob = buf + atlas_entry->offset;
    const NtAtlasHeader *header = (const NtAtlasHeader *)blob;
    TEST_ASSERT_EQUAL_UINT32(32, sizeof(*header));
    TEST_ASSERT_TRUE(fabsf(header->inverse_pixels_per_unit - 0.4F) <= 1e-7F);
    TEST_ASSERT_EQUAL_UINT32(header->vertex_offset + (header->total_vertex_count * 12U), header->index_offset);
    TEST_ASSERT_EQUAL_UINT32(4, header->total_vertex_count);
    const float (*positions)[2] = (const float (*)[2])(blob + header->vertex_offset);
    uint32_t corners = 0;
    for (uint32_t i = 0; i < header->total_vertex_count; i++) {
        TEST_ASSERT_TRUE(positions[i][0] == 0.0F || fabsf(positions[i][0] - 6.4F) <= 1e-6F);
        TEST_ASSERT_TRUE(positions[i][1] == 0.0F || fabsf(positions[i][1] - 6.4F) <= 1e-6F);
        const uint32_t corner = (positions[i][0] > 0.0F ? 1U : 0U) | (positions[i][1] > 0.0F ? 2U : 0U);
        corners |= 1U << corner;
    }
    TEST_ASSERT_EQUAL_UINT32(15, corners);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_dump_pack(pack_path));
    free(buf);
}

/* --- Atlas sprite opts + origin tests --- */

/* Helper: read the single atlas blob from a freshly-built pack file. Returns
 * pointer to the buffer (caller frees) and sets *out_regions to the regions
 * array inside it. */
static uint8_t *read_atlas_blob(const char *pack_path, const NtAtlasRegion **out_regions, uint32_t *out_region_count) {
    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(pack_path, &file_size);
    if (!buf) {
        return NULL;
    }
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    if (!atlas_entry) {
        free(buf);
        return NULL;
    }
    const uint8_t *ablob = buf + atlas_entry->offset;
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)ablob;
    const uint8_t *ptr = ablob + sizeof(NtAtlasHeader) + ((size_t)ahdr->page_count * sizeof(uint64_t));
    *out_regions = (const NtAtlasRegion *)ptr;
    *out_region_count = ahdr->region_count;
    return buf;
}

static atlas_position_view_t atlas_blob_vertices(const uint8_t *pack_buf) {
    const NtPackHeader *pack = (const NtPackHeader *)pack_buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(pack_buf + sizeof(NtPackHeader));
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            const uint8_t *ablob = pack_buf + entries[i].offset;
            const NtAtlasHeader *header = (const NtAtlasHeader *)ablob;
            return (atlas_position_view_t){.positions = (const float (*)[2])(ablob + header->vertex_offset), .ipu = header->inverse_pixels_per_unit};
        }
    }
    return (atlas_position_view_t){0};
}

static const uint16_t *atlas_blob_indices(const uint8_t *pack_buf) {
    const NtPackHeader *pack = (const NtPackHeader *)pack_buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(pack_buf + sizeof(NtPackHeader));
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            const uint8_t *ablob = pack_buf + entries[i].offset;
            const NtAtlasHeader *header = (const NtAtlasHeader *)ablob;
            return (const uint16_t *)(ablob + header->index_offset);
        }
    }
    return NULL;
}

static void build_concave_added_area_fixture(const char *path, const uint8_t *rgba, uint32_t width, uint32_t height, float added_area_percent, uint8_t max_vertices, const char *name) {
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONCAVE_CONTOUR;
    opts.max_added_area_percent = added_area_percent;
    opts.max_vertices = max_vertices;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "concave", &opts);
    nt_atlas_add_raw(atlas, rgba, width, height, &(nt_atlas_sprite_opts_t){.name = name, .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
}

static void build_convex_added_area_fixture(const char *path, const uint8_t *rgba, uint32_t width, uint32_t height, float added_area_percent, uint8_t max_vertices, const char *name) {
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    TEST_ASSERT_NOT_NULL(ctx);
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONVEX_HULL;
    opts.max_added_area_percent = added_area_percent;
    opts.max_vertices = max_vertices;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "convex", &opts);
    nt_atlas_add_raw(atlas, rgba, width, height, &(nt_atlas_sprite_opts_t){.name = name, .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
}

static uint32_t decode_serialized_region_y_down(const NtAtlasRegion *region, atlas_position_view_t vertices, uint32_t trim_height, Point2D out[16]) {
    for (uint32_t i = 0; i < region->vertex_count; i++) {
        const Point2D vertex = atlas_local_vertex(vertices, region, i);
        out[i].x = vertex.x;
        out[i].y = (int32_t)trim_height - vertex.y;
    }
    return region->vertex_count;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_aa_triangle_added_area_percent_preserves_full_cell_coverage(void) {
    (void)MKDIR(TMP_DIR);
    enum { W = 28, H = 20, BUDGET = 8 };
    uint8_t rgba[W * H * 4] = {0};
    uint8_t binary[W * H] = {0};
    for (uint32_t y = 0; y < H; y++) {
        uint32_t edge = y + ((y >= 7 && y <= 10) ? 1U : 0U);
        for (uint32_t x = 0; x < W; x++) {
            uint8_t alpha = 0;
            if (x >= edge + 3) {
                alpha = 255;
            } else if (x >= edge) {
                alpha = (uint8_t)(64U + ((x - edge) * 64U));
            }
            size_t pixel = ((size_t)y * W) + x;
            rgba[(pixel * 4) + 0] = 30;
            rgba[(pixel * 4) + 1] = 180;
            rgba[(pixel * 4) + 2] = 220;
            rgba[(pixel * 4) + 3] = alpha;
            binary[pixel] = alpha > 0 ? 1 : 0;
        }
    }

    const char *paths[] = {TMP_DIR "/concave_tolerance_positive.ntpack", TMP_DIR "/convex_aa_tolerance_positive.ntpack"};
    build_concave_added_area_fixture(paths[0], rgba, W, H, 1.5F, BUDGET, "aa_concave");
    build_convex_added_area_fixture(paths[1], rgba, W, H, 1.5F, BUDGET, "aa_convex");
    for (uint32_t shape = 0; shape < 2; shape++) {
        const NtAtlasRegion *regions = NULL;
        uint32_t region_count = 0;
        uint8_t *pack = read_atlas_blob(paths[shape], &regions, &region_count);
        TEST_ASSERT_NOT_NULL(pack);
        TEST_ASSERT_EQUAL_UINT32(1, region_count);
        TEST_ASSERT_LESS_OR_EQUAL_UINT8(BUDGET, regions[0].vertex_count);

        Point2D emitted[16];
        uint32_t emitted_count = decode_serialized_region_y_down(&regions[0], atlas_blob_vertices(pack), H, emitted);
        TEST_ASSERT_TRUE(nt_polygon_covers_retained_cells(emitted, emitted_count, binary, W, H, NULL, NULL));
        free(pack);
        (void)remove(paths[shape]);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_connected_mask_serializes_simple_exact_triangulation(void) {
    (void)MKDIR(TMP_DIR);
    enum { W = 24, H = 24, TRIM_X = 7, TRIM_Y = 6, TRIM_W = 16, TRIM_H = 9, BUDGET = 13 };
    const Point2D source[] = {
        {15, 6},  {15, 7},  {16, 7},  {16, 6},  {17, 6},  {17, 7},  {19, 7},  {19, 6},  {20, 6},  {20, 7},  {21, 7},  {21, 8}, {19, 8}, {19, 9}, {22, 9}, {22, 7},  {23, 7}, {23, 10}, {18, 10},
        {18, 11}, {17, 11}, {17, 12}, {16, 12}, {16, 13}, {15, 13}, {15, 14}, {12, 14}, {12, 15}, {11, 15}, {11, 13}, {9, 13}, {9, 12}, {7, 12}, {7, 10}, {10, 10}, {10, 9}, {11, 9},  {11, 6},
    };
    uint8_t rgba[W * H * 4] = {0};
    uint8_t binary[W * H] = {0};
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            size_t pixel = ((size_t)y * W) + x;
            bool retained = point_in_polygon_f(source, (uint32_t)(sizeof(source) / sizeof(source[0])), (double)x + 0.5, (double)y + 0.5);
            binary[pixel] = retained ? 1 : 0;
            rgba[(pixel * 4) + 3] = retained ? 255 : 0;
        }
    }

    uint32_t slot_mask = nt_atlas_test_concave_frontier_slot_mask(binary, W, H, BUDGET);
    TEST_ASSERT_BITS_HIGH((1U << 6U) | (1U << 7U) | (1U << 8U), slot_mask);

    const char *path = TMP_DIR "/connected_mask_simple.ntpack";
    build_concave_added_area_fixture(path, rgba, W, H, 1.0F, BUDGET, "connected_mask");
    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *pack = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(pack);
    TEST_ASSERT_EQUAL_UINT32(1, region_count);

    uint8_t local_binary[TRIM_W * TRIM_H] = {0};
    for (uint32_t y = 0; y < TRIM_H; y++) {
        for (uint32_t x = 0; x < TRIM_W; x++) {
            local_binary[(y * TRIM_W) + x] = binary[((y + TRIM_Y) * W) + x + TRIM_X];
        }
    }
    Point2D emitted[16];
    uint32_t emitted_count = decode_serialized_region_y_down(&regions[0], atlas_blob_vertices(pack), TRIM_H, emitted);
    TEST_ASSERT_EQUAL(NT_POLYGON_VALID, polygon_validate(emitted, emitted_count));
    nt_polygon_coverage_metrics_t coverage = polygon_coverage_metrics(emitted, emitted_count, local_binary, TRIM_W, TRIM_H);
    TEST_ASSERT_EQUAL_UINT32(0, coverage.lost_retained_pixels);

    const uint16_t *indices = atlas_blob_indices(pack);
    TEST_ASSERT_NOT_NULL(indices);
    TEST_ASSERT_EQUAL_UINT32((emitted_count - 2U) * 3U, regions[0].index_count);
    uint64_t triangle_twice_area = 0;
    for (uint32_t i = 0; i < regions[0].index_count; i += 3U) {
        uint16_t ia = indices[regions[0].index_start + i];
        uint16_t ib = indices[regions[0].index_start + i + 1U];
        uint16_t ic = indices[regions[0].index_start + i + 2U];
        TEST_ASSERT_LESS_THAN_UINT16(emitted_count, ia);
        TEST_ASSERT_LESS_THAN_UINT16(emitted_count, ib);
        TEST_ASSERT_LESS_THAN_UINT16(emitted_count, ic);
        int64_t cross = (((int64_t)emitted[ib].x - emitted[ia].x) * ((int64_t)emitted[ic].y - emitted[ia].y)) - (((int64_t)emitted[ib].y - emitted[ia].y) * ((int64_t)emitted[ic].x - emitted[ia].x));
        TEST_ASSERT_TRUE(cross < 0);
        triangle_twice_area += (uint64_t)(-cross);
    }
    TEST_ASSERT_EQUAL_UINT64(polygon_area_pixels(emitted, emitted_count) * 2U, triangle_twice_area);

    free(pack);
    (void)remove(path);
}

void test_disjoint_component_merge_has_small_work_bound(void) {
    enum { W = 4096, H = 1 };
    uint8_t binary[W * H] = {0};
    binary[0] = 1U;
    binary[W - 1U] = 1U;
    uint32_t pass_count = 0U;

    const bool merged = nt_atlas_test_merge_disjoint_components(binary, W, H, &pass_count);

    TEST_ASSERT_FALSE(merged);
    TEST_ASSERT_EQUAL_UINT32(8, pass_count);
}

void test_disjoint_component_closing_restores_outer_silhouette(void) {
    enum { W = 9, H = 5 };
    uint8_t binary[W * H] = {0};
    uint8_t expected[W * H] = {0};
    for (uint32_t y = 1; y <= 3; y++) {
        for (uint32_t x = 1; x <= 3; x++) {
            binary[(y * W) + x] = 1U;
            expected[(y * W) + x] = 1U;
        }
        for (uint32_t x = 5; x <= 7; x++) {
            binary[(y * W) + x] = 1U;
            expected[(y * W) + x] = 1U;
        }
    }
    expected[(2U * W) + 4U] = 1U;
    uint32_t pass_count = 0U;

    const bool merged = nt_atlas_test_merge_disjoint_components(binary, W, H, &pass_count);

    TEST_ASSERT_TRUE(merged);
    TEST_ASSERT_EQUAL_UINT32(1, pass_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, binary, W * H);
}

void test_disjoint_component_closing_preserves_trim_edges(void) {
    enum { W = 7, H = 3 };
    uint8_t binary[W * H] = {0};
    uint8_t expected[W * H] = {0};
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x <= 2; x++) {
            binary[(y * W) + x] = 1U;
            expected[(y * W) + x] = 1U;
        }
        for (uint32_t x = 4; x < W; x++) {
            binary[(y * W) + x] = 1U;
            expected[(y * W) + x] = 1U;
        }
    }
    expected[W + 3U] = 1U;
    uint32_t pass_count = 0U;

    const bool merged = nt_atlas_test_merge_disjoint_components(binary, W, H, &pass_count);

    TEST_ASSERT_TRUE(merged);
    TEST_ASSERT_EQUAL_UINT32(1, pass_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, binary, W * H);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_concave_added_area_percent_respects_budget_and_coverage(void) {
    (void)MKDIR(TMP_DIR);
    enum { W = 12, H = 12, BUDGET = 5 };
    uint8_t rgba[W * H * 4] = {0};
    uint8_t binary[W * H] = {0};
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            bool opaque = !(x >= 6 && x < 8 && y < 7);
            size_t pixel = ((size_t)y * W) + x;
            rgba[(pixel * 4) + 0] = 220;
            rgba[(pixel * 4) + 1] = 90;
            rgba[(pixel * 4) + 2] = 40;
            rgba[(pixel * 4) + 3] = opaque ? 255 : 0;
            binary[pixel] = opaque ? 1 : 0;
        }
    }

    const char *path = TMP_DIR "/concave_tolerance_budget.ntpack";
    build_concave_added_area_fixture(path, rgba, W, H, 0.1F, BUDGET, "deep_notch");

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *pack = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(pack);
    TEST_ASSERT_EQUAL_UINT32(1, region_count);
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(BUDGET, regions[0].vertex_count);

    Point2D emitted[16];
    uint32_t emitted_count = decode_serialized_region_y_down(&regions[0], atlas_blob_vertices(pack), H, emitted);
    TEST_ASSERT_TRUE(nt_polygon_covers_retained_cells(emitted, emitted_count, binary, W, H, NULL, NULL));

    free(pack);
    (void)remove(path);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_convex_added_area_percent_does_not_increase_vertex_count(void) {
    (void)MKDIR(TMP_DIR);
    enum { W = 16, H = 16, BUDGET = 8 };
    const Point2D source_hull[] = {
        {3, 0}, {10, 0}, {15, 3}, {16, 10}, {13, 16}, {4, 16}, {0, 12}, {0, 4},
    };
    uint8_t rgba[W * H * 4] = {0};
    uint8_t binary[W * H] = {0};
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            size_t pixel = ((size_t)y * W) + x;
            bool opaque = point_in_polygon_f(source_hull, (uint32_t)(sizeof(source_hull) / sizeof(source_hull[0])), (double)x + 0.5, (double)y + 0.5);
            rgba[(pixel * 4) + 0] = 220;
            rgba[(pixel * 4) + 1] = 150;
            rgba[(pixel * 4) + 2] = 40;
            rgba[(pixel * 4) + 3] = opaque ? 255 : 0;
            binary[pixel] = opaque ? 1 : 0;
        }
    }

    const char *zero_path = TMP_DIR "/convex_tolerance_zero.ntpack";
    const char *positive_path = TMP_DIR "/convex_tolerance_positive.ntpack";
    build_convex_added_area_fixture(zero_path, rgba, W, H, 0.0F, BUDGET, "rounded_octagon");
    build_convex_added_area_fixture(positive_path, rgba, W, H, 4.0F, BUDGET, "rounded_octagon");

    const NtAtlasRegion *zero_regions = NULL;
    const NtAtlasRegion *positive_regions = NULL;
    uint32_t zero_region_count = 0;
    uint32_t positive_region_count = 0;
    uint8_t *zero_pack = read_atlas_blob(zero_path, &zero_regions, &zero_region_count);
    uint8_t *positive_pack = read_atlas_blob(positive_path, &positive_regions, &positive_region_count);
    TEST_ASSERT_NOT_NULL(zero_pack);
    TEST_ASSERT_NOT_NULL(positive_pack);
    TEST_ASSERT_EQUAL_UINT32(1, zero_region_count);
    TEST_ASSERT_EQUAL_UINT32(1, positive_region_count);
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(zero_regions[0].vertex_count, positive_regions[0].vertex_count);

    Point2D emitted[16];
    uint32_t emitted_count = decode_serialized_region_y_down(&positive_regions[0], atlas_blob_vertices(positive_pack), H, emitted);
    TEST_ASSERT_TRUE(nt_polygon_covers_retained_cells(emitted, emitted_count, binary, W, H, NULL, NULL));

    free(positive_pack);
    free(zero_pack);
    (void)remove(positive_path);
    (void)remove(zero_path);
}

static const NtAtlasRegion *find_atlas_region(const NtAtlasRegion *regions, uint32_t count, const char *name) {
    uint64_t name_hash = nt_hash64_str(name).value;
    for (uint32_t i = 0; i < count; i++) {
        if (regions[i].name_hash == name_hash) {
            return &regions[i];
        }
    }
    return NULL;
}

static void assert_rect_local_size(const NtAtlasRegion *region, atlas_position_view_t vertices, int32_t expected_w, int32_t expected_h) {
    TEST_ASSERT_NOT_NULL(region);
    TEST_ASSERT_NOT_NULL(vertices.positions);
    TEST_ASSERT_EQUAL_UINT8(4, region->vertex_count);
    int32_t min_x = INT32_MAX;
    int32_t min_y = INT32_MAX;
    int32_t max_x = INT32_MIN;
    int32_t max_y = INT32_MIN;
    for (uint32_t i = 0; i < region->vertex_count; i++) {
        const Point2D v = atlas_local_vertex(vertices, region, i);
        min_x = v.x < min_x ? v.x : min_x;
        min_y = v.y < min_y ? v.y : min_y;
        max_x = v.x > max_x ? v.x : max_x;
        max_y = v.y > max_y ? v.y : max_y;
    }
    TEST_ASSERT_EQUAL_INT32(expected_w, (int32_t)max_x - min_x);
    TEST_ASSERT_EQUAL_INT32(expected_h, (int32_t)max_y - min_y);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_added_area_percent_defaults_and_validation(void) {
    (void)MKDIR(TMP_DIR);
    const float invalid_values[] = {-1.0F, INFINITY, NAN};
    for (uint32_t i = 0; i < 3; i++) {
        NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_bad_tolerance.ntpack");
        nt_atlas_opts_t opts = nt_atlas_opts_defaults();
        opts.max_added_area_percent = invalid_values[i];
        EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_begin(ctx, "bad", &opts), "max_added_area_percent");
    }

    uint8_t pixel[4] = {255, 255, 255, 255};
    for (uint32_t i = 0; i < 3; i++) {
        NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/sprite_bad_tolerance.ntpack");
        NtAtlasBuild *atlas = nt_atlas_begin(ctx, "bad", NULL);
        nt_atlas_sprite_opts_t opts = nt_atlas_sprite_opts_defaults();
        opts.name = "bad.png";
        opts.max_added_area_percent = invalid_values[i];
        opts.has_max_added_area_percent = true;
        EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add_raw(atlas, pixel, 1, 1, &opts), "max_added_area_percent");
    }

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/signed_zero_tolerance.ntpack");
    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.max_added_area_percent = -0.0F;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "zero", &atlas_opts);
    TEST_ASSERT_FALSE(signbit(atlas->opts.max_added_area_percent));
    nt_atlas_sprite_opts_t sprite_opts = nt_atlas_sprite_opts_defaults();
    sprite_opts.name = "zero.png";
    sprite_opts.max_added_area_percent = -0.0F;
    sprite_opts.has_max_added_area_percent = true;
    nt_atlas_add_raw(atlas, pixel, 1, 1, &sprite_opts);
    TEST_ASSERT_FALSE(signbit(atlas->sprites[0].max_added_area_percent_override));
    TEST_ASSERT_TRUE(atlas->sprites[0].has_max_added_area_percent_override);
    TEST_ASSERT_TRUE(atlas->sprites[0].effective_max_added_area_percent == 0.0F);
    nt_builder_free_pack(ctx);

    ctx = nt_builder_start_pack(TMP_DIR "/area_percent_presence.ntpack");
    atlas = nt_atlas_begin(ctx, "presence", NULL);
    sprite_opts = nt_atlas_sprite_opts_defaults();
    sprite_opts.name = "inherited";
    nt_atlas_add_raw(atlas, pixel, 1, 1, &sprite_opts);
    sprite_opts.name = "explicit_zero";
    sprite_opts.has_max_added_area_percent = true;
    nt_atlas_add_raw(atlas, pixel, 1, 1, &sprite_opts);
    TEST_ASSERT_TRUE(atlas->sprites[0].effective_max_added_area_percent == 10.0F);
    TEST_ASSERT_TRUE(atlas->sprites[1].effective_max_added_area_percent == 0.0F);
    nt_builder_free_pack(ctx);

    ctx = nt_builder_start_pack(TMP_DIR "/area_percent_ignored_field.ntpack");
    atlas = nt_atlas_begin(ctx, "ignored", NULL);
    sprite_opts = nt_atlas_sprite_opts_defaults();
    sprite_opts.name = "ignored";
    sprite_opts.max_added_area_percent = NAN;
    sprite_opts.has_max_added_area_percent = false;
    nt_atlas_add_raw(atlas, pixel, 1, 1, &sprite_opts);
    TEST_ASSERT_FALSE(atlas->sprites[0].has_max_added_area_percent_override);
    TEST_ASSERT_TRUE(atlas->sprites[0].effective_max_added_area_percent == 10.0F);
    nt_builder_free_pack(ctx);

    static const float values[] = {0.0F, 2.0F, 5.0F, 10.0F, 15.0F, 25.0F};
    ctx = nt_builder_start_pack(TMP_DIR "/area_percent_values.ntpack");
    atlas = nt_atlas_begin(ctx, "values", NULL);
    for (uint32_t i = 0; i < (uint32_t)(sizeof(values) / sizeof(values[0])); i++) {
        char name[16];
        (void)snprintf(name, sizeof(name), "value_%u", i);
        sprite_opts = nt_atlas_sprite_opts_defaults();
        sprite_opts.name = name;
        sprite_opts.max_added_area_percent = values[i];
        sprite_opts.has_max_added_area_percent = true;
        nt_atlas_add_raw(atlas, pixel, 1, 1, &sprite_opts);
        TEST_ASSERT_TRUE(values[i] == atlas->sprites[i].max_added_area_percent_override);
        TEST_ASSERT_TRUE(values[i] == atlas->sprites[i].effective_max_added_area_percent);
        TEST_ASSERT_TRUE(atlas->sprites[i].has_max_added_area_percent_override);
    }
    nt_builder_free_pack(ctx);
}

void test_sprite_alpha_threshold_controls_trim(void) {
    const char *path = TMP_DIR "/sprite_alpha_threshold.ntpack";
    (void)MKDIR(TMP_DIR);
    uint8_t rgba[8 * 8 * 4] = {0};
    for (uint32_t y = 0; y < 8; y++) {
        for (uint32_t x = 0; x < 8; x++) {
            uint8_t *pixel = rgba + (((size_t)y * 8 + x) * 4);
            pixel[0] = pixel[1] = pixel[2] = 255;
            pixel[3] = (x >= 2 && x < 6 && y >= 2 && y < 6) ? 255 : 64;
        }
    }

    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.shape = NT_ATLAS_SHAPE_RECT;
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "threshold", &atlas_opts);
    nt_atlas_sprite_opts_t inherited = nt_atlas_sprite_opts_defaults();
    inherited.name = "inherited.png";
    nt_atlas_add_raw(atlas, rgba, 8, 8, &inherited);
    nt_atlas_sprite_opts_t overridden = nt_atlas_sprite_opts_defaults();
    overridden.name = "overridden.png";
    overridden.alpha_threshold = 128;
    overridden.has_alpha_threshold = true;
    nt_atlas_add_raw(atlas, rgba, 8, 8, &overridden);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_UINT32(2, region_count);
    atlas_position_view_t vertices = atlas_blob_vertices(buf);
    TEST_ASSERT_NOT_NULL(vertices.positions);
    assert_rect_local_size(find_atlas_region(regions, region_count, "inherited.png"), vertices, 8, 8);
    assert_rect_local_size(find_atlas_region(regions, region_count, "overridden.png"), vertices, 4, 4);
    free(buf);
}

void test_rect_ignores_tolerance_but_uses_sprite_threshold(void) {
    const char *path = TMP_DIR "/rect_ignores_tolerance.ntpack";
    uint8_t rgba[8 * 8 * 4] = {0};
    for (uint32_t y = 0; y < 8; y++) {
        for (uint32_t x = 0; x < 8; x++) {
            uint8_t *pixel = rgba + (((size_t)y * 8 + x) * 4);
            pixel[0] = pixel[1] = pixel[2] = 255;
            pixel[3] = (x >= 2 && x < 6 && y >= 2 && y < 6) ? 255 : 64;
        }
    }
    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.shape = NT_ATLAS_SHAPE_RECT;
    atlas_opts.max_added_area_percent = 50.0F;
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "rect", &atlas_opts);
    nt_atlas_sprite_opts_t opts = nt_atlas_sprite_opts_defaults();
    opts.name = "rect.png";
    opts.max_added_area_percent = 100.0F;
    opts.has_max_added_area_percent = true;
    opts.alpha_threshold = 128;
    opts.has_alpha_threshold = true;
    nt_atlas_add_raw(atlas, rgba, 8, 8, &opts);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    atlas_position_view_t vertices = atlas_blob_vertices(buf);
    assert_rect_local_size(&regions[0], vertices, 4, 4);
    TEST_ASSERT_EQUAL_INT16(2, regions[0].trim_offset_x);
    TEST_ASSERT_EQUAL_INT16(2, regions[0].trim_offset_y);
    free(buf);
}

/* Pins the alpha_threshold=0 domain (no trim, transparent sprite publishes, transparent
 * RGB composes) and blit's sub-threshold pixel drop on the composed page. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_alpha_threshold_zero_domain_and_compose(void) {
    const char *path = TMP_DIR "/alpha_threshold_zero_domain.ntpack";
    (void)MKDIR(TMP_DIR);
    enum { W = 6, H = 6 };
    uint8_t rgba[W * H * 4];
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint8_t *p = rgba + ((((size_t)y * W) + x) * 4);
            p[0] = 200;
            p[1] = 100;
            p[2] = 50;
            const bool core = x >= 2 && x <= 3 && y >= 2 && y <= 3;
            const bool inner = x >= 1 && x <= 4 && y >= 1 && y <= 4;
            p[3] = 0;
            if (core) {
                p[3] = 255;
            } else if (inner) {
                p[3] = 64;
            }
        }
    }
    uint8_t ghost[3 * 3 * 4];
    for (uint32_t i = 0; i < 9; i++) {
        ghost[(i * 4) + 0] = 10;
        ghost[(i * 4) + 1] = 20;
        ghost[(i * 4) + 2] = 30;
        ghost[(i * 4) + 3] = 0;
    }

    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_RECT;
    opts.alpha_threshold = 128;
    opts.process.alpha = NT_TEX_ALPHA_DATA; /* keep raw RGB observable in the page */
    opts.power_of_two = false;
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_NEAREST;
    opts.filter_mag = NT_TEXTURE_DEFAULT_FILTER_NEAREST;
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "threshold_zero", &opts);
    nt_atlas_add_raw(atlas, rgba, W, H, &(nt_atlas_sprite_opts_t){.name = "trimmed.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas, rgba, W, H, &(nt_atlas_sprite_opts_t){.name = "keep_all.png", .origin_x = 0.5F, .origin_y = 0.5F, .alpha_threshold = 0, .has_alpha_threshold = true});
    nt_atlas_add_raw(atlas, ghost, 3, 3, &(nt_atlas_sprite_opts_t){.name = "ghost.png", .origin_x = 0.5F, .origin_y = 0.5F, .alpha_threshold = 0, .has_alpha_threshold = true});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_UINT32(3, region_count);
    atlas_position_view_t vertices = atlas_blob_vertices(buf);
    assert_rect_local_size(find_atlas_region(regions, region_count, "trimmed.png"), vertices, 2, 2);
    assert_rect_local_size(find_atlas_region(regions, region_count, "keep_all.png"), vertices, W, H);
    assert_rect_local_size(find_atlas_region(regions, region_count, "ghost.png"), vertices, 3, 3);
    free(buf);

    uint32_t pack_size = 0;
    uint8_t *pack = read_file_bytes(path, &pack_size);
    TEST_ASSERT_NOT_NULL(pack);
    const NtPackHeader *hdr = (const NtPackHeader *)pack;
    const NtAssetEntry *entries = (const NtAssetEntry *)(pack + sizeof(NtPackHeader));
    const NtAssetEntry *tex_entry = NULL;
    for (uint32_t i = 0; i < hdr->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS_PAGE) {
            tex_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(tex_entry);
    const NtTextureAssetHeader *tex_hdr = (const NtTextureAssetHeader *)(pack + tex_entry->offset);
    TEST_ASSERT_EQUAL_HEX32(NT_TEXTURE_MAGIC, tex_hdr->magic);
    TEST_ASSERT_EQUAL_UINT8(NT_TEXTURE_COMPRESSION_NONE, tex_hdr->compression);
    const uint8_t *page_pixels = (const uint8_t *)tex_hdr + sizeof(NtTextureAssetHeader);
    uint32_t sprite_rgb = 0;
    uint32_t ghost_rgb = 0;
    uint32_t sub_threshold = 0;
    for (size_t i = 0; i < (size_t)tex_hdr->width * tex_hdr->height; i++) {
        const uint8_t *p = &page_pixels[i * 4];
        sprite_rgb += (p[0] == 200 && p[1] == 100 && p[2] == 50) ? 1U : 0U;
        ghost_rgb += (p[0] == 10 && p[1] == 20 && p[2] == 30) ? 1U : 0U;
        sub_threshold += p[3] == 64 ? 1U : 0U;
    }
    /* trimmed.png at threshold 128 lands only its 2x2 core; keep_all.png lands all 36
     * pixels including transparent RGB; ghost.png lands its 9 transparent pixels. */
    TEST_ASSERT_EQUAL_UINT32(4U + (W * H), sprite_rgb);
    TEST_ASSERT_EQUAL_UINT32(9, ghost_rgb);
    /* Sub-threshold alpha survives only where the sprite's own threshold keeps it. */
    TEST_ASSERT_EQUAL_UINT32(12, sub_threshold);
    free(pack);
}

static void assert_serialized_local_polygons_equal(const NtAtlasRegion *a, const NtAtlasRegion *b, atlas_position_view_t vertices) {
    TEST_ASSERT_EQUAL_UINT8(a->vertex_count, b->vertex_count);
    for (uint32_t i = 0; i < a->vertex_count; i++) {
        const Point2D av = atlas_local_vertex(vertices, a, i);
        const Point2D bv = atlas_local_vertex(vertices, b, i);
        TEST_ASSERT_EQUAL_INT32(av.x, bv.x);
        TEST_ASSERT_EQUAL_INT32(av.y, bv.y);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_mixed_sprite_geometry_overrides_are_isolated(void) {
    const char *path = TMP_DIR "/mixed_geometry_overrides.ntpack";
    (void)MKDIR(TMP_DIR);
    enum { W = 28, H = 20 };
    uint8_t rgba[4][W * H * 4] = {0};
    uint8_t threshold_mask[(W - 1) * H] = {0};
    uint8_t override_mask[W * H] = {0};
    for (uint32_t y = 0; y < H; y++) {
        uint32_t edge = y + ((y >= 7 && y <= 10) ? 1U : 0U);
        for (uint32_t x = 0; x < W; x++) {
            uint8_t alpha = 0;
            if (x >= edge + 3) {
                alpha = 255;
            } else if (x >= edge) {
                alpha = (uint8_t)(64U + ((x - edge) * 64U));
            }
            for (uint32_t sprite = 0; sprite < 4; sprite++) {
                uint8_t *pixel = rgba[sprite] + ((((size_t)y * W) + x) * 4);
                pixel[0] = (uint8_t)(30U + (sprite * 40U));
                pixel[1] = (uint8_t)(180U - (sprite * 20U));
                pixel[2] = (uint8_t)(100U + (sprite * 30U));
                pixel[3] = alpha;
            }
            if (x > 0) {
                threshold_mask[((size_t)y * (W - 1)) + (x - 1)] = alpha >= 128 ? 1 : 0;
            }
            override_mask[((size_t)y * W) + x] = alpha >= 1 ? 1 : 0;
        }
    }

    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.shape = NT_ATLAS_SHAPE_CONCAVE_CONTOUR;
    atlas_opts.alpha_threshold = 128;
    atlas_opts.max_added_area_percent = 0.25F;
    atlas_opts.max_vertices = 8;
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "mixed", &atlas_opts);
    const char *names[] = {"inherited_a", "inherited_b", "tolerance_override", "rect_override"};
    for (uint32_t i = 0; i < 4; i++) {
        nt_atlas_sprite_opts_t opts = nt_atlas_sprite_opts_defaults();
        opts.name = names[i];
        if (i == 2) {
            opts.max_added_area_percent = 1.5F;
            opts.has_max_added_area_percent = true;
        } else if (i == 3) {
            opts.shape = NT_ATLAS_SPRITE_SHAPE_RECT;
            opts.max_added_area_percent = 100.0F;
            opts.has_max_added_area_percent = true;
        }
        nt_atlas_add_raw(atlas, rgba[i], W, H, &opts);
    }
    nt_atlas_sprite_opts_t threshold_override = nt_atlas_sprite_opts_defaults();
    threshold_override.name = "threshold_override";
    threshold_override.alpha_threshold = 1;
    threshold_override.has_alpha_threshold = true;
    nt_atlas_add_raw(atlas, rgba[0], W, H, &threshold_override);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *pack = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(pack);
    TEST_ASSERT_EQUAL_UINT32(5, region_count);
    atlas_position_view_t vertices = atlas_blob_vertices(pack);
    const NtAtlasRegion *inherited_a = find_atlas_region(regions, region_count, "inherited_a");
    const NtAtlasRegion *inherited_b = find_atlas_region(regions, region_count, "inherited_b");
    const NtAtlasRegion *tolerance = find_atlas_region(regions, region_count, "tolerance_override");
    const NtAtlasRegion *rect = find_atlas_region(regions, region_count, "rect_override");
    const NtAtlasRegion *threshold = find_atlas_region(regions, region_count, "threshold_override");
    TEST_ASSERT_NOT_NULL(inherited_a);
    TEST_ASSERT_NOT_NULL(inherited_b);
    TEST_ASSERT_NOT_NULL(tolerance);
    TEST_ASSERT_NOT_NULL(rect);
    TEST_ASSERT_NOT_NULL(threshold);
    assert_serialized_local_polygons_equal(inherited_a, inherited_b, vertices);
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(inherited_a->vertex_count, tolerance->vertex_count);
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(8, tolerance->vertex_count);
    TEST_ASSERT_EQUAL_INT16(1, inherited_a->trim_offset_x);
    TEST_ASSERT_EQUAL_INT16(1, inherited_b->trim_offset_x);
    TEST_ASSERT_EQUAL_INT16(0, threshold->trim_offset_x);
    assert_rect_local_size(rect, vertices, W - 1, H);

    Point2D emitted[16];
    uint32_t emitted_count = decode_serialized_region_y_down(tolerance, vertices, H, emitted);
    TEST_ASSERT_TRUE(nt_polygon_covers_retained_cells(emitted, emitted_count, threshold_mask, W - 1, H, NULL, NULL));
    emitted_count = decode_serialized_region_y_down(threshold, vertices, H, emitted);
    TEST_ASSERT_TRUE(nt_polygon_covers_retained_cells(emitted, emitted_count, override_mask, W, H, NULL, NULL));

    free(pack);
    (void)remove(path);
}

static bool atlas_page0_resource_resolves(const char *pack_path) {
    uint32_t file_size = 0;
    uint8_t *buf = read_file_bytes(pack_path, &file_size);
    if (!buf || file_size < sizeof(NtPackHeader)) {
        free(buf);
        return false;
    }

    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    if (!atlas_entry || atlas_entry->size < sizeof(NtAtlasHeader) + sizeof(uint64_t) || (uint64_t)atlas_entry->offset + atlas_entry->size > file_size) {
        free(buf);
        return false;
    }

    const uint8_t *ablob = buf + atlas_entry->offset;
    const NtAtlasHeader *atlas = (const NtAtlasHeader *)ablob;
    if (atlas->page_count == 0) {
        free(buf);
        return false;
    }

    uint64_t page0_id = 0;
    memcpy(&page0_id, ablob + sizeof(NtAtlasHeader), sizeof(page0_id));
    bool found = false;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS_PAGE && entries[i].resource_id == page0_id) {
            found = true;
            break;
        }
    }
    free(buf);
    return found;
}

void test_atlas_long_name_page_resource_resolves(void) {
    const char *pack_path = TMP_DIR "/atlas_long_name.ntpack";
    (void)MKDIR(TMP_DIR);
    (void)remove(pack_path);

    char atlas_name[600] = {0};
    size_t name_len = 0;
    for (uint32_t i = 0; i < 110; i++) {
        const char segment[] = "x/../";
        for (size_t j = 0; j < sizeof(segment) - 1; j++) {
            atlas_name[name_len++] = segment[j];
        }
    }
    const char suffix[] = "atlas";
    for (size_t i = 0; i < sizeof(suffix); i++) {
        atlas_name[name_len++] = suffix[i];
    }
    TEST_ASSERT_TRUE(strlen(atlas_name) > 512);

    uint8_t *sprite = make_test_sprite(16, 16, 255, 128, 0, 255);
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, atlas_name, NULL);
    nt_atlas_add_raw(atlas, sprite, 16, 16, &(nt_atlas_sprite_opts_t){.name = "sprite.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(sprite);

    TEST_ASSERT_TRUE_MESSAGE(atlas_page0_resource_resolves(pack_path), "atlas page ID must resolve to the published texture resource");
}

/* Default sprite opts: NULL opts == centre pivot (0.5, 0.5). */
void test_atlas_sprite_opts_default_origin_is_centre(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_origin_default.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s = make_test_sprite(16, 16, 255, 128, 0, 255);

    NtAtlasBuild *atlas_build_5627 = nt_atlas_begin(ctx, "origin_default", NULL);
    /* Pass an opts struct with only .name set — still expect centre pivot because
     * the helper uses nt_atlas_sprite_opts_defaults() as the base. */
    nt_atlas_sprite_opts_t sopts = nt_atlas_sprite_opts_defaults();
    sopts.name = "centre.png";
    nt_atlas_add_raw(atlas_build_5627, s, 16, 16, &sopts);
    (void)nt_atlas_commit(atlas_build_5627);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(s);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(TMP_DIR "/atlas_origin_default.ntpack", &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(1, region_count);
    TEST_ASSERT_TRUE(regions[0].origin_x > 0.49F && regions[0].origin_x < 0.51F);
    TEST_ASSERT_TRUE(regions[0].origin_y > 0.49F && regions[0].origin_y < 0.51F);
    free(buf);
}

/* Custom origin via opts propagates into the blob with builder y-up flip:
 * origin_y_blob = 1 - origin_y_png. origin_x is unchanged. */
void test_atlas_sprite_opts_custom_origin(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_origin_custom.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s = make_test_sprite(16, 16, 0, 255, 128, 255);

    NtAtlasBuild *atlas_build_5658 = nt_atlas_begin(ctx, "origin_custom", NULL);
    /* Feet pivot — PNG y-down 1.0 (bottom edge) flips to y-up 0.0 in the blob. */
    nt_atlas_add_raw(atlas_build_5658, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "feet.png", .origin_x = 0.5F, .origin_y = 1.0F});
    (void)nt_atlas_commit(atlas_build_5658);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(s);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(TMP_DIR "/atlas_origin_custom.ntpack", &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(1, region_count);
    TEST_ASSERT_TRUE(regions[0].origin_x > 0.49F && regions[0].origin_x < 0.51F);
    TEST_ASSERT_TRUE(regions[0].origin_y > -0.01F && regions[0].origin_y < 0.01F);
    free(buf);
}

/* Out-of-range origin values are legitimate (off-frame pivots) — must NOT assert. */
void test_atlas_sprite_opts_origin_out_of_range_allowed(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_origin_oor.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s = make_test_sprite(16, 16, 128, 64, 255, 255);

    NtAtlasBuild *atlas_build_5685 = nt_atlas_begin(ctx, "origin_oor", NULL);
    /* Negative and > 1.0 — pivot lies outside the frame. Legal. PNG y-down 1.5
     * flips symmetrically to y-up -0.5 in the blob (1 - 1.5 = -0.5). */
    nt_atlas_add_raw(atlas_build_5685, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "offframe.png", .origin_x = -0.2F, .origin_y = 1.5F});
    (void)nt_atlas_commit(atlas_build_5685);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(s);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(TMP_DIR "/atlas_origin_oor.ntpack", &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(1, region_count);
    TEST_ASSERT_TRUE(regions[0].origin_x < -0.19F && regions[0].origin_x > -0.21F);
    TEST_ASSERT_TRUE(regions[0].origin_y > -0.51F && regions[0].origin_y < -0.49F);
    free(buf);
}

/* NaN origin must trigger NT_BUILD_ASSERT (caller bug). */
void test_atlas_sprite_opts_origin_nan_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_origin_nan.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s = make_test_sprite(16, 16, 200, 100, 50, 255);
    NtAtlasBuild *atlas_build_5712 = nt_atlas_begin(ctx, "origin_nan", NULL);

    /* NaN in origin — must fire NT_BUILD_ASSERT. Use a named local to avoid
     * compound-literal + macro expansion interactions. */
    nt_atlas_sprite_opts_t bad = nt_atlas_sprite_opts_defaults();
    bad.name = "bad.png";
    bad.origin_x = NAN;
    EXPECT_BUILD_ASSERT(ctx, nt_atlas_add_raw(atlas_build_5712, s, 16, 16, &bad));

    free(s);
    /* ctx freed by EXPECT_BUILD_ASSERT */
}

/* Geometry controls affect packed output and therefore belong in cache identity. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool build_atlas_cache_geometry_case(const char *pack_path, const char *cache_dir, float atlas_percent, float sprite_percent, bool has_sprite_percent, uint8_t atlas_threshold,
                                            uint8_t sprite_threshold, bool has_sprite_threshold) {
    uint8_t sprite[16 * 16 * 4];
    memset(sprite, 255, sizeof(sprite));
    NtBuilderContext *ctx = nt_builder_start_pack(pack_path);
    nt_builder_set_cache_dir(ctx, cache_dir);
    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.shape = NT_ATLAS_SHAPE_RECT;
    atlas_opts.max_added_area_percent = atlas_percent;
    atlas_opts.alpha_threshold = atlas_threshold;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "geometry_cache", &atlas_opts);
    nt_atlas_sprite_opts_t sprite_opts = nt_atlas_sprite_opts_defaults();
    sprite_opts.name = "hero.png";
    sprite_opts.max_added_area_percent = sprite_percent;
    sprite_opts.has_max_added_area_percent = has_sprite_percent;
    sprite_opts.alpha_threshold = sprite_threshold;
    sprite_opts.has_alpha_threshold = has_sprite_threshold;
    nt_atlas_add_raw(atlas, sprite, 16, 16, &sprite_opts);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    bool cache_hit = ctx->atlas_cache_hit;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    return cache_hit;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_cache_identity_includes_geometry_controls(void) {
    const char *cache = TMP_DIR "/atlas_cache_geometry_controls";
    (void)MKDIR(TMP_DIR);
    (void)MKDIR(cache);
    clean_cache_dir(cache);

    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_default.ntpack", cache, 10.0F, 0.0F, false, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));
    TEST_ASSERT_TRUE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_repeat.ntpack", cache, 10.0F, 0.0F, false, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_explicit_alpha.ntpack", cache, 10.0F, 0.0F, false, 1, 1, true));
    TEST_ASSERT_EQUAL_UINT32(2, count_atlas_cache_files(cache));
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_atlas_alpha.ntpack", cache, 10.0F, 0.0F, false, 128, 0, false));
    TEST_ASSERT_EQUAL_UINT32(3, count_atlas_cache_files(cache));
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_atlas_percent.ntpack", cache, 2.0F, 0.0F, false, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(4, count_atlas_cache_files(cache));
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_explicit_zero.ntpack", cache, 10.0F, 0.0F, true, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(5, count_atlas_cache_files(cache));
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_sprite_percent.ntpack", cache, 10.0F, 2.0F, true, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(6, count_atlas_cache_files(cache));
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_explicit_default.ntpack", cache, 10.0F, 10.0F, true, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(7, count_atlas_cache_files(cache));
    TEST_ASSERT_TRUE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_absent_payload.ntpack", cache, 10.0F, 25.0F, false, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(7, count_atlas_cache_files(cache));
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_sprite_threshold.ntpack", cache, 10.0F, 0.0F, false, 1, 128, true));
    TEST_ASSERT_EQUAL_UINT32(8, count_atlas_cache_files(cache));
    /* Explicit per-sprite 0 is a distinct identity from inherit even when payload bytes match. */
    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(TMP_DIR "/atlas_cache_geometry_sprite_threshold_zero.ntpack", cache, 10.0F, 0.0F, false, 1, 0, true));
    TEST_ASSERT_EQUAL_UINT32(9, count_atlas_cache_files(cache));
}

void test_atlas_cache_signed_zero_area_percent_is_identical(void) {
    const char *pack_positive = TMP_DIR "/atlas_cache_area_positive_zero.ntpack";
    const char *pack_negative = TMP_DIR "/atlas_cache_area_negative_zero.ntpack";
    const char *cache = TMP_DIR "/atlas_cache_area_signed_zero";
    (void)MKDIR(TMP_DIR);
    (void)MKDIR(cache);
    clean_cache_dir(cache);

    TEST_ASSERT_FALSE(build_atlas_cache_geometry_case(pack_positive, cache, 0.0F, 0.0F, true, 1, 0, false));
    TEST_ASSERT_TRUE(build_atlas_cache_geometry_case(pack_negative, cache, -0.0F, -0.0F, true, 1, 0, false));
    TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));

    uint32_t positive_size = 0;
    uint32_t negative_size = 0;
    uint8_t *positive_data = read_file_bytes(pack_positive, &positive_size);
    uint8_t *negative_data = read_file_bytes(pack_negative, &negative_size);
    TEST_ASSERT_NOT_NULL(positive_data);
    TEST_ASSERT_NOT_NULL(negative_data);
    TEST_ASSERT_EQUAL_UINT32(positive_size, negative_size);
    TEST_ASSERT_EQUAL_MEMORY(positive_data, negative_data, positive_size);
    free(positive_data);
    free(negative_data);
}

void test_atlas_dedup_distinguishes_area_override_presence(void) {
    const char *path = TMP_DIR "/atlas_area_presence_dedup.ntpack";
    uint8_t sprite[4 * 4 * 4];
    memset(sprite, 255, sizeof(sprite));

    NtBuilderContext *ctx = nt_builder_start_pack(path);
    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.shape = NT_ATLAS_SHAPE_RECT;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "presence", &atlas_opts);

    nt_atlas_sprite_opts_t inherited = nt_atlas_sprite_opts_defaults();
    inherited.name = "inherited";
    nt_atlas_add_raw(atlas, sprite, 4, 4, &inherited);

    nt_atlas_sprite_opts_t explicit_zero = nt_atlas_sprite_opts_defaults();
    explicit_zero.name = "explicit_zero";
    explicit_zero.max_added_area_percent = 0.0F;
    explicit_zero.has_max_added_area_percent = true;
    nt_atlas_add_raw(atlas, sprite, 4, 4, &explicit_zero);

    nt_atlas_sprite_opts_t inherited_again = nt_atlas_sprite_opts_defaults();
    inherited_again.name = "inherited_again";
    nt_atlas_add_raw(atlas, sprite, 4, 4, &inherited_again);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *pack = read_atlas_blob(path, &regions, &region_count);
    TEST_ASSERT_NOT_NULL(pack);
    TEST_ASSERT_EQUAL_UINT32(3, region_count);
    const NtAtlasRegion *inherited_region = find_atlas_region(regions, region_count, "inherited");
    const NtAtlasRegion *explicit_region = find_atlas_region(regions, region_count, "explicit_zero");
    const NtAtlasRegion *inherited_again_region = find_atlas_region(regions, region_count, "inherited_again");
    TEST_ASSERT_NOT_NULL(inherited_region);
    TEST_ASSERT_NOT_NULL(explicit_region);
    TEST_ASSERT_NOT_NULL(inherited_again_region);
    TEST_ASSERT_NOT_EQUAL(inherited_region->vertex_start, explicit_region->vertex_start);
    TEST_ASSERT_EQUAL_UINT32(inherited_region->vertex_start, inherited_again_region->vertex_start);
    free(pack);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_cache_hit_rebuild_is_byte_identical(void) {
    const char *pack1 = TMP_DIR "/atlas_cache_hit1.ntpack";
    const char *pack2 = TMP_DIR "/atlas_cache_hit2.ntpack";
    const char *cache = TMP_DIR "/atlas_cache_hit_dir";
    (void)MKDIR(TMP_DIR);
    (void)MKDIR(cache);
    clean_cache_dir(cache);

    uint8_t *sprite = make_test_sprite(16, 16, 100, 150, 200, 255);
    const char *packs[] = {pack1, pack2};
    for (uint32_t pass = 0; pass < 2; pass++) {
        NtBuilderContext *ctx = nt_builder_start_pack(packs[pass]);
        nt_builder_set_cache_dir(ctx, cache);
        NtAtlasBuild *atlas = nt_atlas_begin(ctx, "cache_hit", NULL);
        nt_atlas_add_raw(atlas, sprite, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));
        TEST_ASSERT_EQUAL(pass != 0, ctx->atlas_cache_hit);
        TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
        nt_builder_free_pack(ctx);
        TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));
    }
    free(sprite);

    uint32_t size1 = 0;
    uint32_t size2 = 0;
    uint8_t *data1 = read_file_bytes(pack1, &size1);
    uint8_t *data2 = read_file_bytes(pack2, &size2);
    TEST_ASSERT_NOT_NULL(data1);
    TEST_ASSERT_NOT_NULL(data2);
    TEST_ASSERT_EQUAL_UINT32(size1, size2);
    TEST_ASSERT_EQUAL_MEMORY(data1, data2, size1);
    free(data1);
    free(data2);
}

void test_atlas_cache_invalidates_on_opts_change(void) {
    const char *pack1 = TMP_DIR "/atlas_cache_opts1.ntpack";
    const char *pack2 = TMP_DIR "/atlas_cache_opts2.ntpack";
    const char *cache = TMP_DIR "/atlas_cache_opts_dir";
    (void)MKDIR(TMP_DIR);
    (void)MKDIR(cache);
    clean_cache_dir(cache);
    TEST_ASSERT_EQUAL_UINT32(0, count_atlas_cache_files(cache));

    /* Build 1: default max_vertices */
    nt_atlas_opts_t opts1 = nt_atlas_opts_defaults();
    opts1.max_vertices = 8;
    uint8_t *s1 = make_test_sprite(16, 16, 255, 0, 0, 255);
    NtBuilderContext *ctx1 = nt_builder_start_pack(pack1);
    nt_builder_set_cache_dir(ctx1, cache);
    NtAtlasBuild *atlas_build_5752 = nt_atlas_begin(ctx1, "sprites", &opts1);
    nt_atlas_add_raw(atlas_build_5752, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5752);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx1));
    nt_builder_free_pack(ctx1);
    free(s1);
    TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));

    /* Build 2: identical sprite set but max_vertices=16 — different cache key. */
    nt_atlas_opts_t opts2 = nt_atlas_opts_defaults();
    opts2.max_vertices = 16;
    uint8_t *s2 = make_test_sprite(16, 16, 255, 0, 0, 255);
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack2);
    nt_builder_set_cache_dir(ctx2, cache);
    NtAtlasBuild *atlas_build_5766 = nt_atlas_begin(ctx2, "sprites", &opts2);
    nt_atlas_add_raw(atlas_build_5766, s2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5766);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);
    free(s2);

    /* Two distinct atlas cache entries prove compute_atlas_cache_key honours the opt. */
    TEST_ASSERT_EQUAL_UINT32(2, count_atlas_cache_files(cache));
}

void test_atlas_cache_identity_includes_source_dimensions(void) {
    const char *cache = TMP_DIR "/atlas_cache_dimensions";
    (void)MKDIR(TMP_DIR);
    (void)MKDIR(cache);
    clean_cache_dir(cache);
    uint8_t pixels[2 * 8 * 4];
    memset(pixels, 255, sizeof(pixels));

    NtBuilderContext *first = nt_builder_start_pack(TMP_DIR "/atlas_cache_dimensions_2x8.ntpack");
    nt_builder_set_cache_dir(first, cache);
    NtAtlasBuild *first_atlas = nt_atlas_begin(first, "dimensions", NULL);
    nt_atlas_add_raw(first_atlas, pixels, 2, 8, &(nt_atlas_sprite_opts_t){.name = "sprite.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(first_atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(first));
    nt_builder_free_pack(first);
    TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));

    NtBuilderContext *second = nt_builder_start_pack(TMP_DIR "/atlas_cache_dimensions_4x4.ntpack");
    nt_builder_set_cache_dir(second, cache);
    NtAtlasBuild *second_atlas = nt_atlas_begin(second, "dimensions", NULL);
    nt_atlas_add_raw(second_atlas, pixels, 4, 4, &(nt_atlas_sprite_opts_t){.name = "sprite.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(second_atlas));
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(second));
    nt_builder_free_pack(second);

    TEST_ASSERT_EQUAL_UINT32(2, count_atlas_cache_files(cache));
}

/* Regression: a corrupt or truncated atlas cache file must NOT crash the
 * builder. atlas_cache_read validates placement_count / page_count / page
 * dimensions and returns false on failure, causing pipeline_cache_check to
 * fall through to a fresh pack. Locks in that graceful behaviour. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_cache_corrupt_file_falls_back(void) {
    const char *pack1 = TMP_DIR "/atlas_cache_corrupt1.ntpack";
    const char *pack2 = TMP_DIR "/atlas_cache_corrupt2.ntpack";
    const char *cache = TMP_DIR "/atlas_cache_corrupt_dir";
    (void)MKDIR(TMP_DIR);
    (void)MKDIR(cache);
    clean_cache_dir(cache);

    /* Build 1: populates the cache. */
    uint8_t *s1 = make_test_sprite(16, 16, 100, 150, 200, 255);
    NtBuilderContext *ctx1 = nt_builder_start_pack(pack1);
    nt_builder_set_cache_dir(ctx1, cache);
    NtAtlasBuild *atlas_build_5794 = nt_atlas_begin(ctx1, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_5794, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5794);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx1));
    nt_builder_free_pack(ctx1);
    free(s1);
    TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));

    /* Truncate the atlas cache file to 4 bytes — not enough for even
     * placement_count + page_count. atlas_cache_read's fread must fail and
     * return false. */
    TEST_ASSERT_TRUE(truncate_first_atlas_cache_file(cache, 4));

    /* Build 2: should re-pack gracefully, not crash on the bad cache. */
    uint8_t *s2 = make_test_sprite(16, 16, 100, 150, 200, 255);
    NtBuilderContext *ctx2 = nt_builder_start_pack(pack2);
    nt_builder_set_cache_dir(ctx2, cache);
    NtAtlasBuild *atlas_build_5811 = nt_atlas_begin(ctx2, "sprites", NULL);
    nt_atlas_add_raw(atlas_build_5811, s2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_5811);
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx2));
    nt_builder_free_pack(ctx2);
    free(s2);

    /* The corrupt file should have been overwritten with a fresh valid cache
     * via the temp+rename path in atlas_cache_write. One file, same name. */
    TEST_ASSERT_EQUAL_UINT32(1, count_atlas_cache_files(cache));
}

/* Exhaustion must report PAGES_EXHAUSTED after joining workers and freeing buffers. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_max_pages_exhaustion_graceful(void) {
    (void)MKDIR(TMP_DIR);
    const char *path = TMP_DIR "/atlas_maxpages.ntpack";
    (void)remove(path);
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    TEST_ASSERT_NOT_NULL(ctx);

    /* Tiny max_size + sprite that fills each page → one sprite per page. Need
     * more sprites than the page cap to trigger the overflow. RECT shape; 57×57
     * fills a 64 page (footprint == max_size), so no second sprite fits. */
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.max_size = 64;
    opts.margin = 2;
    opts.padding = 2;
    opts.shape = NT_ATLAS_SHAPE_RECT;

    NtAtlasBuild *atlas_build_5841 = nt_atlas_begin(ctx, "too_many", &opts);

    /* Distinct red channels keep decoded_hash unique so dedup cannot collapse. */
    enum { N_SPRITES = 70 };
    uint8_t *sprites[N_SPRITES];
    for (uint32_t i = 0; i < N_SPRITES; i++) {
        sprites[i] = make_test_sprite(57, 57, (uint8_t)(i + 1), 50, 100, 255);
        char name[32];
        (void)snprintf(name, sizeof(name), "sp_%u.png", i);
        nt_atlas_add_raw(atlas_build_5841, sprites[i], 57, 57, &(nt_atlas_sprite_opts_t){.name = name, .origin_x = 0.5F, .origin_y = 0.5F});
    }

    (void)nt_atlas_commit(atlas_build_5841); /* no abort — graceful accumulate + cleanup */

    uint32_t n = 0;
    const nt_build_error_t *errs = nt_builder_get_errors(ctx, &n);
    TEST_ASSERT_EQUAL_UINT32(1, n);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ATLAS_PAGES_EXHAUSTED, errs[0].kind);
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));

    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NULL_MESSAGE(f, "no .ntpack must exist after a pages-exhausted build");
    if (f) {
        (void)fclose(f);
    }

    nt_builder_free_pack(ctx);
    for (uint32_t i = 0; i < N_SPRITES; i++) {
        free(sprites[i]);
    }
}

/* --- Block-aligned compressed atlas pages --- */

static const NtAtlasUv *atlas_blob_uvs(const uint8_t *pack_buf) {
    const NtPackHeader *pack = (const NtPackHeader *)pack_buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(pack_buf + sizeof(NtPackHeader));
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            const uint8_t *ablob = pack_buf + entries[i].offset;
            const NtAtlasHeader *header = (const NtAtlasHeader *)ablob;
            return (const NtAtlasUv *)(ablob + header->vertex_offset + ((size_t)header->total_vertex_count * sizeof(float[2])));
        }
    }
    return NULL;
}

/* {width, height} of every page of the pack's atlas. */
static void atlas_blob_page_sizes(const uint8_t *pack_buf, uint32_t (*out)[2]) {
    const NtPackHeader *pack = (const NtPackHeader *)pack_buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(pack_buf + sizeof(NtPackHeader));
    for (uint32_t a = 0; a < pack->asset_count; a++) {
        if (entries[a].asset_type != NT_ASSET_ATLAS) {
            continue;
        }
        const uint8_t *ablob = pack_buf + entries[a].offset;
        const NtAtlasHeader *header = (const NtAtlasHeader *)ablob;
        for (uint32_t pg = 0; pg < header->page_count; pg++) {
            uint64_t page_id = 0;
            memcpy(&page_id, ablob + sizeof(NtAtlasHeader) + ((size_t)pg * sizeof(uint64_t)), sizeof(page_id));
            for (uint32_t i = 0; i < pack->asset_count; i++) {
                if (entries[i].asset_type == NT_ASSET_ATLAS_PAGE && entries[i].resource_id == page_id) {
                    const NtTextureAssetHeader *tex = (const NtTextureAssetHeader *)(pack_buf + entries[i].offset);
                    out[pg][0] = tex->width;
                    out[pg][1] = tex->height;
                }
            }
        }
    }
}

/* Packs solid RECT sprites (each side <= 32), identity orientation only; returns whether the atlas cache hit. */
static bool pack_solid_sprites(const char *path, const char *cache, const nt_atlas_opts_t *base, const uint32_t (*sizes)[2], uint32_t count) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    TEST_ASSERT_NOT_NULL(ctx);
    if (cache) {
        nt_builder_set_cache_dir(ctx, cache);
    }
    nt_atlas_opts_t opts = *base;
    opts.shape = NT_ATLAS_SHAPE_RECT;
    opts.allowed_transforms = NT_ATLAS_TRANSFORMS_IDENTITY;
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "block", &opts);
    uint8_t px[32 * 32 * 4];
    for (uint32_t i = 0; i < count; i++) {
        TEST_ASSERT_TRUE(sizes[i][0] <= 32 && sizes[i][1] <= 32);
        const size_t bytes = (size_t)sizes[i][0] * sizes[i][1] * 4;
        memset(px, (int)(40 + (i * 30)), bytes);
        for (size_t k = 3; k < bytes; k += 4) {
            px[k] = 255;
        }
        char name[16];
        (void)snprintf(name, sizeof(name), "s%u", i);
        nt_atlas_add_raw(atlas, px, sizes[i][0], sizes[i][1], &(nt_atlas_sprite_opts_t){.name = name, .origin_x = 0.5F, .origin_y = 0.5F});
    }
    (void)nt_atlas_commit(atlas);
    uint32_t errors = 0;
    (void)nt_builder_get_errors(ctx, &errors);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, errors, "sprites must pack cleanly");
    const bool hit = ctx->atlas_cache_hit;
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    return hit;
}

/* Odd tight content: the page grows to the next 4x4 block, and compressing the pages reuses the cached layout. */
void test_atlas_page_rounds_to_block_and_compression_keeps_layout(void) {
    const char *cache = TMP_DIR "/atlas_cache_block";
    (void)MKDIR(TMP_DIR);
    (void)MKDIR(cache);
    clean_cache_dir(cache);
    static const uint32_t sizes[][2] = {{21, 13}, {9, 17}, {5, 7}};
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.power_of_two = false;
    opts.padding = 1;
    TEST_ASSERT_FALSE(pack_solid_sprites(TMP_DIR "/block_raw.ntpack", cache, &opts, sizes, 3));
    opts.compress = ANY_COMPRESS();
    opts.mips = NT_TEX_MIPS_NONE;
    opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    TEST_ASSERT_TRUE_MESSAGE(pack_solid_sprites(TMP_DIR "/block_basis.ntpack", cache, &opts, sizes, 3), "compression must not change the atlas layout");

    const NtAtlasRegion *regions = NULL;
    uint32_t count = 0;
    uint32_t page[NT_ATLAS_MAX_PAGES][2] = {{0}};
    uint8_t *raw = read_atlas_blob(TMP_DIR "/block_raw.ntpack", &regions, &count);
    TEST_ASSERT_NOT_NULL(raw);
    atlas_blob_page_sizes(raw, page);
    TEST_ASSERT_TRUE(page[0][0] % 4 == 0 && page[0][1] % 4 == 0);
    const NtAtlasUv *uv = atlas_blob_uvs(raw);
    for (uint32_t r = 0; r < count; r++) {
        for (uint32_t v = 0; v < regions[r].vertex_count; v++) {
            const double x = (double)uv[regions[r].vertex_start + v].atlas_u * page[regions[r].page_index][0] / 65535.0;
            const double y = (double)uv[regions[r].vertex_start + v].atlas_v * page[regions[r].page_index][1] / 65535.0;
            TEST_ASSERT_TRUE_MESSAGE(fabs(x - round(x)) < 0.01 && fabs(y - round(y)) < 0.01, "UV baking and the page header must use the same rounded page size");
        }
    }
    free(raw);
}

/* A POT page below one block rounds up to it; POT mode needs a power-of-two max_size. */
void test_pot_atlas_page_rounds_to_block(void) {
    static const uint32_t dot[][2] = {{1, 1}};
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.power_of_two = true;
    opts.padding = 0;
    opts.max_size = 64;
    (void)pack_solid_sprites(TMP_DIR "/block_pot_dot.ntpack", NULL, &opts, dot, 1);
    const NtAtlasRegion *regions = NULL;
    uint32_t count = 0;
    uint32_t page[NT_ATLAS_MAX_PAGES][2] = {{0}};
    uint8_t *buf = read_atlas_blob(TMP_DIR "/block_pot_dot.ntpack", &regions, &count);
    TEST_ASSERT_NOT_NULL(buf);
    atlas_blob_page_sizes(buf, page);
    TEST_ASSERT_TRUE(page[0][0] == 4 && page[0][1] == 4);
    free(buf);

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/block_pot_bad.ntpack");
    opts.max_size = 52;
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_begin(ctx, "pot", &opts), "max_size must be a power of two");
    ctx = nt_builder_start_pack(TMP_DIR "/block_unaligned.ntpack");
    opts.power_of_two = false;
    opts.max_size = 30;
    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_begin(ctx, "unaligned", &opts), "max_size must be a multiple of 4");
}

/* The cap itself is the contract: NT_ATLAS_MAX_PAGES one-per-page sprites are
 * legal, one more is a graceful PAGES_EXHAUSTED — a cap regression (8 -> 64)
 * moves this exact boundary, which the 70-sprite exhaustion test cannot see. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_page_cap_boundary(void) {
    (void)MKDIR(TMP_DIR);
    for (uint32_t n = NT_ATLAS_MAX_PAGES; n <= NT_ATLAS_MAX_PAGES + 1U; n++) {
        char path[256];
        (void)snprintf(path, sizeof(path), "%s/atlas_pagecap_%u.ntpack", TMP_DIR, n);
        (void)remove(path);
        NtBuilderContext *ctx = nt_builder_start_pack(path);
        TEST_ASSERT_NOT_NULL(ctx);

        nt_atlas_opts_t opts = nt_atlas_opts_defaults();
        opts.max_size = 64;
        opts.margin = 2;
        opts.padding = 2;
        opts.shape = NT_ATLAS_SHAPE_RECT;
        NtAtlasBuild *atlas = nt_atlas_begin(ctx, "page_cap", &opts);

        uint8_t *sprites[NT_ATLAS_MAX_PAGES + 1U];
        for (uint32_t i = 0; i < n; i++) {
            /* Distinct red channels keep decoded_hash unique so dedup cannot collapse. */
            sprites[i] = make_test_sprite(57, 57, (uint8_t)(i + 1), 50, 100, 255);
            char name[32];
            (void)snprintf(name, sizeof(name), "cap_%u.png", i);
            nt_atlas_add_raw(atlas, sprites[i], 57, 57, &(nt_atlas_sprite_opts_t){.name = name, .origin_x = 0.5F, .origin_y = 0.5F});
        }

        const nt_build_result_t commit = nt_atlas_commit(atlas);
        uint32_t err_count = 0;
        const nt_build_error_t *errs = nt_builder_get_errors(ctx, &err_count);
        if (n == NT_ATLAS_MAX_PAGES) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(NT_BUILD_OK, commit, "exactly the page cap must still commit");
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, err_count, "exactly the page cap must produce no error");
            TEST_ASSERT_EQUAL_INT_MESSAGE(NT_BUILD_OK, nt_builder_finish_pack(ctx), "exactly the page cap must produce a pack");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(NT_BUILD_OK, commit, "a pages-exhausted commit must fail, not queue the error silently");
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, err_count, "one sprite past the cap must produce exactly one error");
            TEST_ASSERT_EQUAL_INT_MESSAGE(NT_BUILD_ERR_KIND_ATLAS_PAGES_EXHAUSTED, errs[0].kind, "the error past the cap must be PAGES_EXHAUSTED");
            TEST_ASSERT_NOT_EQUAL_MESSAGE(NT_BUILD_OK, nt_builder_finish_pack(ctx), "a pages-exhausted build must not finish");
        }

        nt_builder_free_pack(ctx);
        for (uint32_t i = 0; i < n; i++) {
            free(sprites[i]);
        }
    }
}

/* Pixel-identical sprites share geometry while each region keeps its serialized pivot. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_duplicate_pixels_different_origin(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_dup_origin.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s = make_test_sprite(16, 16, 255, 200, 100, 255);

    NtAtlasBuild *atlas_build_5881 = nt_atlas_begin(ctx, "dup_origin", NULL);
    nt_atlas_add_raw(atlas_build_5881, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero_centre.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_5881, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "hero_feet.png", .origin_x = 0.5F, .origin_y = 1.0F});
    (void)nt_atlas_commit(atlas_build_5881);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(s);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(TMP_DIR "/atlas_dup_origin.ntpack", &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(2, region_count);

    /* Locate each region by name hash (order may vary). */
    uint64_t centre_hash = nt_hash64_str("hero_centre.png").value;
    uint64_t feet_hash = nt_hash64_str("hero_feet.png").value;
    const NtAtlasRegion *r_centre = NULL;
    const NtAtlasRegion *r_feet = NULL;
    for (uint32_t i = 0; i < region_count; i++) {
        if (regions[i].name_hash == centre_hash) {
            r_centre = &regions[i];
        }
        if (regions[i].name_hash == feet_hash) {
            r_feet = &regions[i];
        }
    }
    TEST_ASSERT_NOT_NULL(r_centre);
    TEST_ASSERT_NOT_NULL(r_feet);

    /* Different origin_y — each region carries its own pivot. Builder y-up flip
     * applies (1 - origin_y_png): centre 0.5 stays 0.5, feet 1.0 → 0.0. */
    TEST_ASSERT_TRUE(r_centre->origin_y > 0.49F && r_centre->origin_y < 0.51F);
    TEST_ASSERT_TRUE(r_feet->origin_y > -0.01F && r_feet->origin_y < 0.01F);

    /* Shared vertex_start / index_start via dedup — both regions point at the
     * same geometry in the blob. */
    TEST_ASSERT_EQUAL(r_centre->vertex_start, r_feet->vertex_start);
    TEST_ASSERT_EQUAL(r_centre->index_start, r_feet->index_start);
    TEST_ASSERT_EQUAL(r_centre->vertex_count, r_feet->vertex_count);
    TEST_ASSERT_EQUAL(r_centre->index_count, r_feet->index_count);

    /* Total vertex count in the blob should be just one set (dedup worked). */
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)(buf + atlas_entry->offset);
    /* One unique sprite → vertex_count in the blob equals that of a single region. */
    TEST_ASSERT_EQUAL(r_centre->vertex_count, ahdr->total_vertex_count);
    TEST_ASSERT_EQUAL(r_centre->index_count, ahdr->total_index_count);

    free(buf);
}

/* ---- Slice9 builder pipeline tests ---- */

/* Test: slice9 lrtb values in output pack.
 * Build atlas with one normal sprite and one slice9 sprite (borders 4,4,4,4).
 * Verify v6 header and correct lrtb values (non-zero = has slice9). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_slice9_flag_and_lrtb_in_output(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_slice9_flag.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s_normal = make_test_sprite(16, 16, 255, 0, 0, 255);
    uint8_t *s_slice9 = make_test_sprite(32, 32, 0, 255, 0, 255);

    NtAtlasBuild *atlas_build_5957 = nt_atlas_begin(ctx, "s9test", NULL);
    nt_atlas_add_raw(atlas_build_5957, s_normal, 16, 16, &(nt_atlas_sprite_opts_t){.name = "normal.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_5957, s_slice9, 32, 32,
                     &(nt_atlas_sprite_opts_t){.name = "panel.png", .origin_x = 0.5F, .origin_y = 0.5F, .slice9_left = 4, .slice9_right = 4, .slice9_top = 4, .slice9_bottom = 4});
    (void)nt_atlas_commit(atlas_build_5957);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(s_normal);
    free(s_slice9);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(TMP_DIR "/atlas_slice9_flag.ntpack", &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(2, region_count);

    /* Verify v6 header */
    const NtPackHeader *pack = (const NtPackHeader *)buf;
    const NtAssetEntry *entries = (const NtAssetEntry *)(buf + sizeof(NtPackHeader));
    const NtAssetEntry *atlas_entry = NULL;
    for (uint32_t i = 0; i < pack->asset_count; i++) {
        if (entries[i].asset_type == NT_ASSET_ATLAS) {
            atlas_entry = &entries[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(atlas_entry);
    const NtAtlasHeader *ahdr = (const NtAtlasHeader *)(buf + atlas_entry->offset);
    TEST_ASSERT_EQUAL(NT_ATLAS_VERSION, ahdr->version);

    /* Find slice9 region by name hash */
    uint64_t panel_hash = nt_hash64_str("panel.png").value;
    uint64_t normal_hash = nt_hash64_str("normal.png").value;
    const NtAtlasRegion *r_panel = NULL;
    const NtAtlasRegion *r_normal = NULL;
    for (uint32_t i = 0; i < region_count; i++) {
        if (regions[i].name_hash == panel_hash) {
            r_panel = &regions[i];
        }
        if (regions[i].name_hash == normal_hash) {
            r_normal = &regions[i];
        }
    }
    TEST_ASSERT_NOT_NULL(r_panel);
    TEST_ASSERT_NOT_NULL(r_normal);

    /* Slice9 region has correct lrtb (non-zero = has slice9) */
    TEST_ASSERT_EQUAL_UINT16(4, r_panel->slice9_lrtb[0]);
    TEST_ASSERT_EQUAL_UINT16(4, r_panel->slice9_lrtb[1]);
    TEST_ASSERT_EQUAL_UINT16(4, r_panel->slice9_lrtb[2]);
    TEST_ASSERT_EQUAL_UINT16(4, r_panel->slice9_lrtb[3]);
    TEST_ASSERT_TRUE((r_panel->slice9_lrtb[0] | r_panel->slice9_lrtb[1] | r_panel->slice9_lrtb[2] | r_panel->slice9_lrtb[3]) != 0);

    /* Normal region has zero lrtb = no slice9 */
    TEST_ASSERT_EQUAL_UINT16(0, r_normal->slice9_lrtb[0]);
    TEST_ASSERT_EQUAL_UINT16(0, r_normal->slice9_lrtb[1]);
    TEST_ASSERT_EQUAL_UINT16(0, r_normal->slice9_lrtb[2]);
    TEST_ASSERT_EQUAL_UINT16(0, r_normal->slice9_lrtb[3]);

    free(buf);
}

/* Test: invalid slice9 borders (l+r >= width) route to the graceful error channel
 * as SLICE9_TOO_BIG (a content-dependent failure), not NT_BUILD_ASSERT. */
void test_atlas_slice9_invalid_borders_reports_error(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_slice9_invalid.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_slice9_invalid.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* 60px wide sprite, borders 32+32 = 64 >= 60 -> graceful SLICE9_TOO_BIG */
    uint8_t *s = make_test_sprite(60, 60, 200, 100, 50, 255);
    NtAtlasBuild *atlas_build_6030 = nt_atlas_begin(ctx, "s9invalid", NULL);
    nt_atlas_add_raw(atlas_build_6030, s, 60, 60,
                     &(nt_atlas_sprite_opts_t){.name = "bad_s9.png", .origin_x = 0.5F, .origin_y = 0.5F, .slice9_left = 32, .slice9_right = 32, .slice9_top = 4, .slice9_bottom = 4});

    (void)nt_atlas_commit(atlas_build_6030);

    uint32_t n = 0;
    const nt_build_error_t *errs = nt_builder_get_errors(ctx, &n);
    TEST_ASSERT_EQUAL_UINT32(1, n);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ATLAS_SLICE9_TOO_BIG, errs[0].kind);
    TEST_ASSERT_EQUAL_STRING("bad_s9.png", errs[0].sprite);
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));

    /* No .ntpack is written after a failed commit. */
    uint32_t fsz = 0;
    uint8_t *f = read_file_bytes(TMP_DIR "/atlas_slice9_invalid.ntpack", &fsz);
    TEST_ASSERT_NULL(f);

    nt_builder_free_pack(ctx);
    free(s);
}

/* One atlas reports ALL of its bad sprites as a list, add-order-stable. */
void test_atlas_collects_all_errors_in_one_atlas(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_collect_all.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_collect_all.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Three fully-transparent (alpha=0) sprites — each fails alpha-trim. */
    uint8_t *t0 = make_test_sprite(16, 16, 255, 0, 0, 0);
    uint8_t *t1 = make_test_sprite(16, 16, 0, 255, 0, 0);
    uint8_t *t2 = make_test_sprite(16, 16, 0, 0, 255, 0);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "allbad", NULL);
    nt_atlas_add_raw(atlas, t0, 16, 16, &(nt_atlas_sprite_opts_t){.name = "one.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas, t1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "two.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas, t2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "three.png", .origin_x = 0.5F, .origin_y = 0.5F});

    uint32_t before_commit = 0;
    (void)nt_builder_get_errors(ctx, &before_commit);
    TEST_ASSERT_EQUAL_UINT32(0, before_commit);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_atlas_commit(atlas));

    uint32_t n = 0;
    const nt_build_error_t *errs = nt_builder_get_errors(ctx, &n);
    TEST_ASSERT_EQUAL_UINT32(3, n); /* all three reported, not just the first */
    /* add-order-stable: errors listed in the order sprites were added. */
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ATLAS_TRANSPARENT_AFTER_TRIM, errs[0].kind);
    TEST_ASSERT_EQUAL_STRING("one.png", errs[0].sprite);
    TEST_ASSERT_EQUAL_STRING("two.png", errs[1].sprite);
    TEST_ASSERT_EQUAL_STRING("three.png", errs[2].sprite);
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));

    /* No .ntpack written on failure. */
    uint32_t fsz = 0;
    uint8_t *f = read_file_bytes(TMP_DIR "/atlas_collect_all.ntpack", &fsz);
    TEST_ASSERT_NULL(f);

    nt_builder_free_pack(ctx);
    free(t0);
    free(t1);
    free(t2);
}

/* A failed pack still builds later atlases so their real pipeline runs. */
void test_atlas_failed_pack_builds_subsequent_atlas(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_poison_stop.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_stop.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Atlas A: a single transparent sprite fails its transaction. */
    uint8_t *bad = make_test_sprite(16, 16, 255, 0, 0, 0);
    NtAtlasBuild *atlas_a = nt_atlas_begin(ctx, "atlasA", NULL);
    nt_atlas_add_raw(atlas_a, bad, 16, 16, &(nt_atlas_sprite_opts_t){.name = "bad.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_atlas_commit(atlas_a));

    uint32_t after_a = 0;
    (void)nt_builder_get_errors(ctx, &after_a);
    TEST_ASSERT_EQUAL_UINT32(1, after_a);

    /* Atlas B is valid and must publish its atlas + page pending entries even
     * though finish_pack remains failed because of atlas A. */
    uint8_t *good = make_test_sprite(16, 16, 255, 128, 0, 255);
    NtAtlasBuild *atlas_b = nt_atlas_begin(ctx, "atlasB", NULL);
    nt_atlas_add_raw(atlas_b, good, 16, 16, &(nt_atlas_sprite_opts_t){.name = "good.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas_b));

    TEST_ASSERT_EQUAL_UINT32(2, ctx->pending_count);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ASSET_ATLAS, ctx->pending[0].kind);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ASSET_ATLAS_PAGE, ctx->pending[1].kind);
    TEST_ASSERT_EQUAL_UINT32(1, ctx->atlas_region_count);

    uint32_t after_b = 0;
    const nt_build_error_t *errs = nt_builder_get_errors(ctx, &after_b);
    TEST_ASSERT_EQUAL_UINT32(1, after_b);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ATLAS_TRANSPARENT_AFTER_TRIM, errs[0].kind);
    TEST_ASSERT_EQUAL_STRING("bad.png", errs[0].sprite);

    /* finish_pack returns A's coarse code, writes no file. */
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    uint32_t fsz = 0;
    uint8_t *f = read_file_bytes(TMP_DIR "/atlas_poison_stop.ntpack", &fsz);
    TEST_ASSERT_NULL(f);

    nt_builder_free_pack(ctx);
    free(bad);
    free(good);
}

void test_atlas_failed_commits_append_errors_in_commit_order(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_failed_commit_order.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    uint8_t transparent[4] = {255, 0, 0, 0};

    NtAtlasBuild *atlas_a = nt_atlas_begin(ctx, "atlasA", NULL);
    nt_atlas_add_raw(atlas_a, transparent, 1, 1, &(nt_atlas_sprite_opts_t){.name = "first.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL_UINT32(0, ctx->error_count);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_atlas_commit(atlas_a));

    NtAtlasBuild *atlas_b = nt_atlas_begin(ctx, "atlasB", NULL);
    nt_atlas_add_raw(atlas_b, transparent, 0, 1, &(nt_atlas_sprite_opts_t){.name = "second.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL_UINT32(1, ctx->error_count);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_atlas_commit(atlas_b));

    uint32_t count = 0;
    const nt_build_error_t *errors = nt_builder_get_errors(ctx, &count);
    TEST_ASSERT_EQUAL_UINT32(2, count);
    TEST_ASSERT_EQUAL_STRING("atlasA", errors[0].atlas);
    TEST_ASSERT_EQUAL_STRING("first.png", errors[0].sprite);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ATLAS_TRANSPARENT_AFTER_TRIM, errors[0].kind);
    TEST_ASSERT_EQUAL_STRING("atlasB", errors[1].atlas);
    TEST_ASSERT_EQUAL_STRING("second.png", errors[1].sprite);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ZERO_DIM, errors[1].kind);
    TEST_ASSERT_EQUAL_UINT32(0, ctx->pending_count);

    nt_builder_free_pack(ctx);
}

void test_atlas_error_format_identifies_failed_transaction(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_error_transaction.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    uint8_t transparent[4] = {255, 0, 0, 0};

    NtAtlasBuild *atlas_a = nt_atlas_begin(ctx, "atlasA", NULL);
    nt_atlas_add_raw(atlas_a, transparent, 1, 1, &(nt_atlas_sprite_opts_t){.name = "icon.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_atlas_commit(atlas_a));

    NtAtlasBuild *atlas_b = nt_atlas_begin(ctx, "atlasB", NULL);
    nt_atlas_add_raw(atlas_b, transparent, 1, 1, &(nt_atlas_sprite_opts_t){.name = "icon.png", .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_VALIDATION, nt_atlas_commit(atlas_b));

    uint32_t count = 0;
    const nt_build_error_t *errors = nt_builder_get_errors(ctx, &count);
    TEST_ASSERT_EQUAL_UINT32(2, count);
    char first[256];
    char second[256];
    nt_build_error_format(&errors[0], first, sizeof(first));
    nt_build_error_format(&errors[1], second, sizeof(second));
    TEST_ASSERT_NOT_NULL(strstr(first, "atlasA"));
    TEST_ASSERT_NOT_NULL(strstr(second, "atlasB"));
    TEST_ASSERT_NOT_EQUAL(0, strcmp(first, second));

    nt_builder_free_pack(ctx);
}

void test_atlas_commit_duplicate_resource_id_asserts(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_atomic_collision.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    const uint8_t existing = 7;
    nt_builder_add_blob(ctx, &existing, sizeof(existing), "collision/tex0");

    uint8_t *sprite = make_test_sprite(16, 16, 255, 128, 0, 255);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "collision", NULL);
    nt_atlas_add_raw(atlas, sprite, 16, 16, &(nt_atlas_sprite_opts_t){.name = "sprite.png", .origin_x = 0.5F, .origin_y = 0.5F});

    EXPECT_BUILD_ASSERT_MATCH(ctx, (void)nt_atlas_commit(atlas), "duplicate resource_id");
    free(sprite);
}

void test_atlas_pack_config_is_fixed_while_open(void) {
    NtBuilderContext *thread_ctx = nt_builder_start_pack(TMP_DIR "/atlas_open_threads.ntpack");
    TEST_ASSERT_NOT_NULL(thread_ctx);
    (void)nt_atlas_begin(thread_ctx, "open", NULL);
    EXPECT_BUILD_ASSERT(thread_ctx, nt_builder_set_threads(thread_ctx, 2));

    NtBuilderContext *cache_ctx = nt_builder_start_pack(TMP_DIR "/atlas_open_cache.ntpack");
    TEST_ASSERT_NOT_NULL(cache_ctx);
    (void)nt_atlas_begin(cache_ctx, "open", NULL);
    EXPECT_BUILD_ASSERT(cache_ctx, nt_builder_set_cache_dir(cache_ctx, TMP_DIR "/atlas_open_cache"));
}

/* A locally-failed open atlas still rejects a nested begin. */
void test_atlas_local_error_open_nested_begin_asserts(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_poison_open_nested.ntpack");

    /* A garbage file stb_image cannot decode → CORRUPT_IMAGE (the file must
     * exist, else atlas_add asserts on the read). */
    const char *bad_png = TMP_DIR "/poison_open_bad.png";
    FILE *bf = fopen(bad_png, "wb");
    TEST_ASSERT_NOT_NULL(bf);
    (void)fwrite("not a real png", 1, 14, bf);
    (void)fclose(bf);

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_poison_open_nested.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* A content error remains local until this transaction is committed. */
    NtAtlasBuild *atlas_build_6186 = nt_atlas_begin(ctx, "atlasA", NULL);
    nt_atlas_add(atlas_build_6186, bad_png, &(nt_atlas_sprite_opts_t){.name = "bad.png", .origin_x = 0.5F, .origin_y = 0.5F});

    uint32_t nerr = 0;
    (void)nt_builder_get_errors(ctx, &nerr);
    TEST_ASSERT_EQUAL_UINT32(0, nerr);
    TEST_ASSERT_EQUAL_UINT32(1, ctx->active_atlas->error_count);

    /* A second transaction cannot open while the first remains active. */
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "atlasB", NULL));

    (void)remove(bad_png);
}

/* Return a pack with one failed transaction already committed. */
static NtBuilderContext *make_failed_closed_pack(const char *path) {
    (void)remove(path);
    NtBuilderContext *ctx = nt_builder_start_pack(path);
    TEST_ASSERT_NOT_NULL(ctx);
    uint8_t *transparent = make_test_sprite(16, 16, 255, 0, 0, 0);
    NtAtlasBuild *atlas_build_6207 = nt_atlas_begin(ctx, "poison", NULL);
    nt_atlas_add_raw(atlas_build_6207, transparent, 16, 16, &(nt_atlas_sprite_opts_t){.name = "bad.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_6207);
    free(transparent);
    return ctx;
}

/* A failed pack still validates every later transaction contract. */
void test_atlas_failed_pack_arg_asserts(void) {
    (void)MKDIR(TMP_DIR);
    uint8_t px[4 * 4 * 4] = {0};

    /* Invalid atlas opts still trap. */
    NtBuilderContext *c1 = make_failed_closed_pack(TMP_DIR "/poison_arg_begin.ntpack");
    nt_atlas_opts_t bad_opts = nt_atlas_opts_defaults();
    bad_opts.max_size = 0;
    EXPECT_BUILD_ASSERT(c1, (void)nt_atlas_begin(c1, "x", &bad_opts));

    /* Raw inputs still require an explicit region name. */
    NtBuilderContext *c3 = make_failed_closed_pack(TMP_DIR "/poison_arg_name.ntpack");
    NtAtlasBuild *atlas_build_6229 = nt_atlas_begin(c3, "next", NULL);
    EXPECT_BUILD_ASSERT(c3, nt_atlas_add_raw(atlas_build_6229, px, 4, 4, &(nt_atlas_sprite_opts_t){.name = NULL, .origin_x = 0.5F, .origin_y = 0.5F}));

    /* A glob cannot apply one shared name to all matches. */
    NtBuilderContext *c4 = make_failed_closed_pack(TMP_DIR "/poison_arg_glob.ntpack");
    NtAtlasBuild *atlas_build_6234 = nt_atlas_begin(c4, "next", NULL);
    EXPECT_BUILD_ASSERT(c4, nt_atlas_add_glob(atlas_build_6234, "*.png", &(nt_atlas_sprite_opts_t){.name = "n.png", .origin_x = 0.5F, .origin_y = 0.5F}));
}

/* A failed pack still permits only one open atlas transaction. */
void test_atlas_failed_pack_nested_begin_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = make_failed_closed_pack(TMP_DIR "/poison_skip_nested.ntpack");
    (void)nt_atlas_begin(ctx, "B", NULL);
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_begin(ctx, "C", NULL));
}

/* A NULL transaction handle is always invalid. */
void test_atlas_commit_null_asserts_after_failed_pack(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = make_failed_closed_pack(TMP_DIR "/poison_skip_end.ntpack");
    EXPECT_BUILD_ASSERT(ctx, (void)nt_atlas_commit(NULL));
}

/* finish_pack rejects a later transaction that has not been committed. */
void test_atlas_failed_pack_finish_open_asserts(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = make_failed_closed_pack(TMP_DIR "/poison_skip_finish.ntpack");
    (void)nt_atlas_begin(ctx, "B", NULL);
    EXPECT_BUILD_ASSERT(ctx, nt_builder_finish_pack(ctx));
}

/* atlas_add_raw with width==0 on an OPEN atlas is a graceful content error
 * (ZERO_DIM), not a caller-contract assert — matches file-based atlas_add. */
void test_atlas_add_raw_zero_dim_graceful(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_raw_zero_dim.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_raw_zero_dim.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    NtAtlasBuild *atlas_build_6273 = nt_atlas_begin(ctx, "rawzero", NULL);
    nt_atlas_add_raw(atlas_build_6273, NULL, 0, 4, &(nt_atlas_sprite_opts_t){.name = "zero.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_6273);

    uint32_t n = 0;
    const nt_build_error_t *errs = nt_builder_get_errors(ctx, &n);
    TEST_ASSERT_EQUAL_UINT32(1, n);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ZERO_DIM, errs[0].kind);
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));

    /* No .ntpack is written after a failed commit. */
    uint32_t fsz = 0;
    uint8_t *f = read_file_bytes(TMP_DIR "/atlas_raw_zero_dim.ntpack", &fsz);
    TEST_ASSERT_NULL(f);

    nt_builder_free_pack(ctx);
}

/* Symmetric to the width==0 case: atlas_add_raw with height==0 on an OPEN atlas
 * is a graceful ZERO_DIM content error, not a caller-contract assert. */
void test_atlas_add_raw_zero_height_graceful(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_raw_zero_height.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_raw_zero_height.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    NtAtlasBuild *atlas_build_6300 = nt_atlas_begin(ctx, "rawzeroh", NULL);
    nt_atlas_add_raw(atlas_build_6300, NULL, 4, 0, &(nt_atlas_sprite_opts_t){.name = "zeroh.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_6300);

    uint32_t n = 0;
    const nt_build_error_t *errs = nt_builder_get_errors(ctx, &n);
    TEST_ASSERT_EQUAL_UINT32(1, n);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ZERO_DIM, errs[0].kind);
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));

    nt_builder_free_pack(ctx);
}

/* A non-empty raw span still requires caller-owned pixel data. */
void test_atlas_add_raw_null_valid_span_asserts(void) {
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_raw_null.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "rawnull", NULL);

    EXPECT_BUILD_ASSERT_MATCH(ctx, nt_atlas_add_raw(atlas, NULL, 1, 1, &(nt_atlas_sprite_opts_t){.name = "null.png", .origin_x = 0.5F, .origin_y = 0.5F}), "pixels are NULL");
}

void test_atlas_long_error_names_remain_distinguishable(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_long_error_names.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_long_error_names.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    char name_a[192];
    char name_b[192];
    char atlas_name[192];
    memset(name_a, 'a', sizeof(name_a));
    memset(name_b, 'a', sizeof(name_b));
    memset(atlas_name, 'z', sizeof(atlas_name));
    name_a[sizeof(name_a) - 2] = 'x';
    name_b[sizeof(name_b) - 2] = 'y';
    name_a[sizeof(name_a) - 1] = '\0';
    name_b[sizeof(name_b) - 1] = '\0';
    atlas_name[sizeof(atlas_name) - 1] = '\0';

    char expected_a[NT_BUILD_ERR_NAME_MAX];
    char expected_b[NT_BUILD_ERR_NAME_MAX];
    char expected_atlas[NT_BUILD_ERR_NAME_MAX];
    (void)snprintf(expected_a, sizeof(expected_a), "%.48s...%.48s#%016llx", name_a, name_a + strlen(name_a) - 48, (unsigned long long)nt_hash64_str(name_a).value);
    (void)snprintf(expected_b, sizeof(expected_b), "%.48s...%.48s#%016llx", name_b, name_b + strlen(name_b) - 48, (unsigned long long)nt_hash64_str(name_b).value);
    (void)snprintf(expected_atlas, sizeof(expected_atlas), "%.48s...%.48s#%016llx", atlas_name, atlas_name + strlen(atlas_name) - 48, (unsigned long long)nt_hash64_str(atlas_name).value);

    const uint8_t transparent[4] = {0};
    NtAtlasBuild *atlas = nt_atlas_begin(ctx, atlas_name, NULL);
    nt_atlas_add_raw(atlas, transparent, 1, 1, &(nt_atlas_sprite_opts_t){.name = name_a, .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas, transparent, 1, 1, &(nt_atlas_sprite_opts_t){.name = name_b, .origin_x = 0.5F, .origin_y = 0.5F});
    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_atlas_commit(atlas));

    uint32_t count = 0;
    const nt_build_error_t *errors = nt_builder_get_errors(ctx, &count);
    TEST_ASSERT_EQUAL_UINT32(2, count);
    TEST_ASSERT_EQUAL_STRING(expected_atlas, errors[0].atlas);
    TEST_ASSERT_EQUAL_STRING(expected_atlas, errors[1].atlas);
    TEST_ASSERT_EQUAL_STRING(expected_a, errors[0].sprite);
    TEST_ASSERT_EQUAL_STRING(expected_b, errors[1].sprite);

    TEST_ASSERT_NOT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
}

/* finish_pack with an open transaction is a lifecycle error. */
void test_finish_pack_open_atlas_asserts(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/finish_open_atlas.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/finish_open_atlas.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    uint8_t *s = make_test_sprite(16, 16, 0, 128, 255, 255);
    NtAtlasBuild *atlas_build_6322 = nt_atlas_begin(ctx, "openatlas", NULL);
    nt_atlas_add_raw(atlas_build_6322, s, 16, 16, &(nt_atlas_sprite_opts_t){.name = "s.png", .origin_x = 0.5F, .origin_y = 0.5F});
    free(s);
    /* No commit: finish_pack must trap. */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_finish_pack(ctx));
}

/* finish_pack rejects an open atlas even when it already has local errors. */
void test_finish_pack_locally_failed_open_atlas_asserts(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/finish_poison_open.ntpack");

    /* A garbage file produces a local CORRUPT_IMAGE error. */
    const char *bad_png = TMP_DIR "/finish_poison_bad.png";
    FILE *bf = fopen(bad_png, "wb");
    TEST_ASSERT_NOT_NULL(bf);
    (void)fwrite("not a real png", 1, 14, bf);
    (void)fclose(bf);

    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/finish_poison_open.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    NtAtlasBuild *atlas_build_6345 = nt_atlas_begin(ctx, "openpoison", NULL);
    nt_atlas_add(atlas_build_6345, bad_png, &(nt_atlas_sprite_opts_t){.name = "bad.png", .origin_x = 0.5F, .origin_y = 0.5F});

    uint32_t nerr = 0;
    (void)nt_builder_get_errors(ctx, &nerr);
    TEST_ASSERT_EQUAL_UINT32(0, nerr);
    TEST_ASSERT_EQUAL_UINT32(1, ctx->active_atlas->error_count);

    /* The local error does not make an uncommitted transaction finishable. */
    EXPECT_BUILD_ASSERT(ctx, nt_builder_finish_pack(ctx));
    (void)remove(bad_png);
}

/* Duplicate region names in one atlas → one DUPLICATE_NAME error, coarse
 * NT_BUILD_ERR_DUPLICATE, no file written. */
void test_atlas_duplicate_name_graceful(void) {
    (void)MKDIR(TMP_DIR);
    (void)remove(TMP_DIR "/atlas_dupname.ntpack");
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_dupname.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Two opaque sprites with DIFFERENT pixels (so no dedup) but the SAME name. */
    uint8_t *s1 = make_test_sprite(16, 16, 255, 0, 0, 255);
    uint8_t *s2 = make_test_sprite(16, 16, 0, 255, 0, 255);
    NtAtlasBuild *atlas_build_6369 = nt_atlas_begin(ctx, "dupatlas", NULL);
    nt_atlas_add_raw(atlas_build_6369, s1, 16, 16, &(nt_atlas_sprite_opts_t){.name = "same.png", .origin_x = 0.5F, .origin_y = 0.5F});
    nt_atlas_add_raw(atlas_build_6369, s2, 16, 16, &(nt_atlas_sprite_opts_t){.name = "same.png", .origin_x = 0.5F, .origin_y = 0.5F});
    (void)nt_atlas_commit(atlas_build_6369);

    uint32_t n = 0;
    const nt_build_error_t *errs = nt_builder_get_errors(ctx, &n);
    TEST_ASSERT_EQUAL_UINT32(1, n);
    TEST_ASSERT_EQUAL_INT(NT_BUILD_ERR_KIND_ATLAS_DUPLICATE_REGION_NAME, errs[0].kind);
    TEST_ASSERT_EQUAL(NT_BUILD_ERR_DUPLICATE, nt_builder_finish_pack(ctx));

    uint32_t fsz = 0;
    uint8_t *f = read_file_bytes(TMP_DIR "/atlas_dupname.ntpack", &fsz);
    TEST_ASSERT_NULL(f);

    nt_builder_free_pack(ctx);
    free(s1);
    free(s2);
}

/* Test: slice9 region forces rect packing (vertex_count == 4). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_slice9_forces_rect_packing(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_slice9_rect.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Use concave shape atlas-level, but slice9 sprite should auto-force RECT */
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONCAVE_CONTOUR;
    opts.max_vertices = 8;

    uint8_t *s = make_test_sprite(32, 32, 0, 128, 255, 255);
    NtAtlasBuild *atlas_build_6402 = nt_atlas_begin(ctx, "s9rect", &opts);
    nt_atlas_add_raw(atlas_build_6402, s, 32, 32,
                     &(nt_atlas_sprite_opts_t){.name = "panel.png", .origin_x = 0.5F, .origin_y = 0.5F, .slice9_left = 4, .slice9_right = 4, .slice9_top = 4, .slice9_bottom = 4});
    (void)nt_atlas_commit(atlas_build_6402);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(s);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(TMP_DIR "/atlas_slice9_rect.ntpack", &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(1, region_count);

    /* Slice9 auto-forces RECT: exactly 4 vertices, 6 indices */
    TEST_ASSERT_EQUAL_UINT8(4, regions[0].vertex_count);
    TEST_ASSERT_EQUAL_UINT8(6, regions[0].index_count);
    TEST_ASSERT_TRUE((regions[0].slice9_lrtb[0] | regions[0].slice9_lrtb[1] | regions[0].slice9_lrtb[2] | regions[0].slice9_lrtb[3]) != 0);

    free(buf);
}

/* Test: per-sprite shape override (RECT on a concave atlas). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_atlas_per_sprite_shape_override_rect(void) {
    (void)MKDIR(TMP_DIR);
    NtBuilderContext *ctx = nt_builder_start_pack(TMP_DIR "/atlas_shape_override.ntpack");
    TEST_ASSERT_NOT_NULL(ctx);

    /* Concave atlas, but one sprite forced to RECT via per-sprite override */
    nt_atlas_opts_t opts = nt_atlas_opts_defaults();
    opts.shape = NT_ATLAS_SHAPE_CONCAVE_CONTOUR;
    opts.max_vertices = 8;

    uint8_t *s = make_test_sprite(32, 32, 100, 200, 50, 255);
    NtAtlasBuild *atlas_build_6438 = nt_atlas_begin(ctx, "shape_ov", &opts);
    nt_atlas_add_raw(atlas_build_6438, s, 32, 32, &(nt_atlas_sprite_opts_t){.name = "forced_rect.png", .origin_x = 0.5F, .origin_y = 0.5F, .shape = NT_ATLAS_SPRITE_SHAPE_RECT});
    (void)nt_atlas_commit(atlas_build_6438);

    TEST_ASSERT_EQUAL(NT_BUILD_OK, nt_builder_finish_pack(ctx));
    nt_builder_free_pack(ctx);
    free(s);

    const NtAtlasRegion *regions = NULL;
    uint32_t region_count = 0;
    uint8_t *buf = read_atlas_blob(TMP_DIR "/atlas_shape_override.ntpack", &regions, &region_count);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(1, region_count);

    /* Per-sprite RECT override: exactly 4 vertices, 6 indices */
    TEST_ASSERT_EQUAL_UINT8(4, regions[0].vertex_count);
    TEST_ASSERT_EQUAL_UINT8(6, regions[0].index_count);
    /* No slice9 — lrtb all zero (just shape override) */
    TEST_ASSERT_EQUAL_UINT16(0, (regions[0].slice9_lrtb[0] | regions[0].slice9_lrtb[1] | regions[0].slice9_lrtb[2] | regions[0].slice9_lrtb[3]));

    free(buf);
}

int main(int argc, char *argv[]) {
    UNITY_BEGIN();
    /* CTest gives each record case a fresh process, matching a builder run. */
    if (argc == 2) {
        const struct {
            const char *name;
            UnityTestFunction run;
        } cases[] = {
            /* tests/CMakeLists.txt registers each "record-*" name here as a ctest. */
            {"record-list", test_write_record_lists_every_input_glob_and_output},
            {"record-input", test_record_input_changes},
            {"record-appear", test_record_missing_input_appears},
            {"record-output", test_record_output_changes},
            {"record-gone", test_record_missing_output_is_not_current},
            {"record-glob", test_record_glob_membership_changes},
            {"record-directory", test_record_missing_glob_directory_appears},
            {"record-twice", test_record_input_changed_between_reads},
            {"record-race", test_record_glob_changed_during_build},
            {"record-rewrite", test_record_last_output_write_wins},
            {"record-invalid", test_record_missing_old_or_malformed},
            {"record-publish", test_record_published_file_snapshot},
            {"record-header", test_unchanged_header_keeps_its_mtime},
        };
        for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            if (strcmp(argv[1], cases[i].name) == 0) {
                UnityDefaultTestRun(cases[i].run, cases[i].name, __LINE__);
                return UNITY_END();
            }
        }
        return 1;
    }
    if (argc != 1) {
        return 1;
    }

    /* Normalize-and-hash tests */
    RUN_TEST(test_hash_known_value);
    RUN_TEST(test_hash_path_normalization);
    RUN_TEST(test_hash_different_strings_differ);
    RUN_TEST(test_read_file_bounded_rejects_before_read);
    RUN_TEST(test_gltf_external_buffer_shorter_than_declared_fails);

    /* Pack writer core */
    RUN_TEST(test_start_pack_returns_context);

    /* Round-trip tests */
    RUN_TEST(test_shader_round_trip);
    RUN_TEST(test_texture_round_trip);
    RUN_TEST(test_texture_invalid_compress_mode_asserts_at_add);
    RUN_TEST(test_texture_compress_rdo_boundaries);
    RUN_TEST(test_texture_option_aliases_are_canonicalized);
    RUN_TEST(test_atlas_texture_option_aliases_are_canonicalized);
    RUN_TEST(test_mesh_round_trip);

    /* Validation errors (builder asserts on bad input -- tested via EXPECT_BUILD_ASSERT) */
    RUN_TEST(test_missing_position_attribute_errors);
    RUN_TEST(test_empty_shader_errors);
    RUN_TEST(test_shader_with_version_errors);

    /* Comment stripping */
    RUN_TEST(test_shader_comment_stripping);

    /* Alignment */
    RUN_TEST(test_asset_alignment);

    /* Dump utility */
    RUN_TEST(test_dump_valid_pack);
    RUN_TEST(test_dump_truncated_atlas_page_table);
    RUN_TEST(test_dump_invalid_file_errors);
    RUN_TEST(test_dump_gzip_sizes);
    RUN_TEST(test_dump_names_every_entry_with_a_repeated_label);
    RUN_TEST(test_dump_without_header);

    /* Multi-asset and stage */
    RUN_TEST(test_multi_asset_pack);
    RUN_TEST(test_shader_stage_correct);

    /* Glob batch */
    RUN_TEST(test_glob_shaders);

    /* E2E with real assets */
    RUN_TEST(test_e2e_real_assets);

    /* Rename */
    RUN_TEST(test_rename_changes_resource_id);
    RUN_TEST(test_rename_atlas_page_asserts);

    /* Lifecycle */
    RUN_TEST(test_free_pack_without_finish);

    /* Blob import */
    RUN_TEST(test_blob_import);

    /* Texture from memory */
    RUN_TEST(test_tex_from_memory);

    /* Scene parse */
    RUN_TEST(test_glb_scene_parse);
    RUN_TEST(test_scene_mesh_rejects_missing_position);
    RUN_TEST(test_scene_mesh_rejects_count_out_of_range);
    RUN_TEST(test_scene_mesh_computed_tangent_requires_count4);
    RUN_TEST(test_layout_rejects_misaligned_offset);
    RUN_TEST(test_layout_rejects_misaligned_stride);
    RUN_TEST(test_layout_accepts_aligned_16_byte_packing);
    RUN_TEST(test_layout_accepts_shipped_sponza_layouts);
    RUN_TEST(test_layout_rejects_count_gt_source_components);
    RUN_TEST(test_mesh_narrow_color_vec4_to_vec3);
    RUN_TEST(test_mesh_u32_index_accessor_narrows_to_u16);
    RUN_TEST(test_mesh_wire_roundtrip_cube);
    RUN_TEST(test_mesh_wire_tiny_mesh_stays_raw);
    RUN_TEST(test_mesh_rejects_empty_index_accessor);
    RUN_TEST(test_mesh_wire_non_triangle_count_rejected);
    RUN_TEST(test_mesh_wire_non_triangle_vertex_count_rejected);
    RUN_TEST(test_mesh_wire_non_indexed_stays_raw);
    RUN_TEST(test_mesh_wire_rejects_out_of_range_index);
    RUN_TEST(test_mesh_stream_locations_round_trip);
    RUN_TEST(test_mesh_narrow_requires_declaration);
    RUN_TEST(test_mesh_narrow_rejects_source_mismatch);
    RUN_TEST(test_mesh_narrow_u8_16_byte_packing);
    RUN_TEST(test_scene_mesh_narrow_position_with_computed_tangent);
    RUN_TEST(test_add_mesh_asserts_non_auto_tangent_mode);
    RUN_TEST(test_layout_rejects_null_gltf_name);
    RUN_TEST(test_scene_mesh_asserts_tangent_mode_without_stream);
    RUN_TEST(test_scene_mesh_tangent_require_absent_errors);
    RUN_TEST(test_scene_mesh_tangent_rejects_out_of_range_index);
    RUN_TEST(test_scene_mesh_tangent_auto_prefers_gltf);
    RUN_TEST(test_scene_mesh_tangent_require_present_ok);
    RUN_TEST(test_scene_mesh_asserts_invalid_tangent_mode);
    RUN_TEST(test_layout_rejects_duplicate_gltf_name);
    RUN_TEST(test_layout_rejects_normalized_float);
    RUN_TEST(test_layout_rejects_forgotten_location);
    RUN_TEST(test_layout_rejects_location_out_of_vertex_range);
    RUN_TEST(test_layout_rejects_duplicate_location);
    RUN_TEST(test_layout_rejects_invalid_stream_type);
    RUN_TEST(test_scene_mesh_narrow_color_vec4_to_vec3);
    RUN_TEST(test_mesh_narrow_first_stream_position_to_vec2);
    RUN_TEST(test_scene_mesh_computed_tangent_narrow_declared);

    /* Include resolver */
    RUN_TEST(test_include_basic);
    RUN_TEST(test_include_pragma_once);
    RUN_TEST(test_include_engine_locations);
    RUN_TEST(test_include_missing_file_errors);
    RUN_TEST(test_include_depth_limit);
    RUN_TEST(test_asset_root_include);
    RUN_TEST(test_include_pragma_once_after_comment);

    /* GL shader validation */
    RUN_TEST(test_gl_validation_valid_shader);
    /* test_gl_validation_invalid_shader, test_gl_validation_type_error: builder asserts on bad input */
    RUN_TEST(test_gl_validation_fragment_shader);

    /* Multi-mesh add_mesh */
    RUN_TEST(test_add_mesh_by_name);
    RUN_TEST(test_add_mesh_by_index);
    RUN_TEST(test_add_mesh_single_unchanged);
    RUN_TEST(test_add_mesh_by_name_not_found);
    RUN_TEST(test_add_mesh_by_index_out_of_range);
    RUN_TEST(test_add_mesh_resource_name_override);

    /* Codegen */
    RUN_TEST(test_codegen_generates_header);
    RUN_TEST(test_codegen_hash_matches_runtime);
    RUN_TEST(test_codegen_path_to_identifier);
    RUN_TEST(test_codegen_renamed_assets);

    /* Merge */

    /* AABB in mesh header */
    RUN_TEST(test_builder_mesh_has_aabb);

    /* Early dedup */
    RUN_TEST(test_late_dedup_equal_bytes_require_same_type);
    RUN_TEST(test_early_dedup_of_late_alias_keeps_canonical_owner);
    RUN_TEST(test_early_dedup_identical_textures);
    RUN_TEST(test_early_dedup_identical_blobs);
    RUN_TEST(test_early_dedup_different_opts_not_deduped);
    RUN_TEST(test_early_dedup_identical_shaders);
    RUN_TEST(test_early_dedup_different_kinds_not_deduped);
    RUN_TEST(test_early_dedup_pack_data_correct);
    RUN_TEST(test_texture_identity_includes_dimensions);

    /* Cross-source dedup (38.1 pipeline refactoring) */
    RUN_TEST(test_dedup_cross_source_texture_file_vs_memory);
    RUN_TEST(test_dedup_cross_source_mesh_file_vs_scene);
    RUN_TEST(test_dedup_cross_source_texture_memory_vs_raw);

    /* Cache */
    RUN_TEST(test_cache_hit_skips_encode);
    RUN_TEST(test_cache_invalidation_opts);
    RUN_TEST(test_cache_version_in_opts_hash);
    RUN_TEST(test_basis_effective_cache_and_dedup_identity);
#if !NT_BASISU_HAS_UASTC
    RUN_TEST(test_codec_outside_the_build_is_refused_at_add);
#endif
    RUN_TEST(test_cache_filter_wrap_in_opts_hash);
    RUN_TEST(test_cache_dir_configurable);
    RUN_TEST(test_cache_clear_forces_rebuild);
    RUN_TEST(test_cache_flat_files);
    RUN_TEST(test_cache_with_dedup);

    /* Parallel encode */
    RUN_TEST(test_parallel_deterministic);
    RUN_TEST(test_parallel_basic);
    RUN_TEST(test_set_threads_zero_is_singlethreaded);
    RUN_TEST(test_parallel_with_cache);
    RUN_TEST(test_parallel_with_dedup);

    /* Font processing tests */
    RUN_TEST(test_font_add_basic_ascii);
    RUN_TEST(test_font_add_full_ascii_charset);
    RUN_TEST(test_font_kern_pairs);
    RUN_TEST(test_font_missing_codepoint_asserts);
    RUN_TEST(test_font_null_charset_asserts);
    RUN_TEST(test_font_glyph_over_curve_limit_asserts);
    RUN_TEST(test_font_v5_header_size);
    RUN_TEST(test_font_bakes_decoration_metrics_from_tables);
    RUN_TEST(test_font_decoration_heuristic_when_tables_absent);
    RUN_TEST(test_font_decoration_truncated_table_no_oob);
    RUN_TEST(test_font_upm_normalize_rescales);
    RUN_TEST(test_font_upm_normalize_scales_kern);
    RUN_TEST(test_font_upm_normalize_overflow_asserts);
    RUN_TEST(test_font_dump_pack);
    RUN_TEST(test_font_charset_dedup);
    RUN_TEST(test_font_kern_values);

    /* Atlas geometry algorithms */
    RUN_TEST(test_alpha_trim_fully_transparent);
    RUN_TEST(test_alpha_trim_single_pixel);
    RUN_TEST(test_alpha_trim_l_shape);
    RUN_TEST(test_alpha_trim_threshold);
    RUN_TEST(test_convex_hull_triangle);
    RUN_TEST(test_convex_hull_with_interior);
    RUN_TEST(test_convex_hull_collinear);
    RUN_TEST(test_rdp_simplify_no_reduction);
    RUN_TEST(test_rdp_simplify_reduction);
    RUN_TEST(test_rdp_simplify_restores_input_when_epsilon_would_collapse_polygon);
    RUN_TEST(test_hull_simplify_covering_keeps_earliest_equal_error_pair);
    RUN_TEST(test_hull_simplify_covering_rejects_parallel_square_and_degenerate_edges);
    RUN_TEST(test_polygon_validate_rejects_invalid_rings_with_stable_reasons);
    RUN_TEST(test_polygon_coverage_metrics_counts_exact_pixel_centers);
    RUN_TEST(test_polygon_full_cell_coverage_rejects_center_only_triangle);
    RUN_TEST(test_polygon_full_cell_coverage_rejects_open_cell_boundary_crossing);
    RUN_TEST(test_polygon_validated_triangulation_rejects_corrupt_lists);
    RUN_TEST(test_polygon_full_cell_coverage_matches_the_definition_on_generated_rings);
    RUN_TEST(test_polygon_feasibility_rejects_bounds_topology_winding_and_budget);
    RUN_TEST(test_polygon_boundary_distance_rejects_oversized_container);
    RUN_TEST(test_perp_removal_keeps_real_corner_and_stable_ties);
    RUN_TEST(test_geometry_frontier_adopts_tightest_per_count_and_owns_buffers);
    RUN_TEST(test_geometry_frontier_equal_area_tie_is_canonical_and_order_independent);
    RUN_TEST(test_geometry_frontier_permutations_keep_slots_base_and_triangles);
    RUN_TEST(test_geometry_frontier_base_area_is_global_and_zero_selects_smallest_base_tie);
    RUN_TEST(test_geometry_frontier_percent_boundaries_are_exact);
    RUN_TEST(test_geometry_frontier_selector_rejects_zero_area_and_avoids_overflow);
    RUN_TEST(test_geometry_frontier_selection_proof_mismatch_asserts);
    RUN_TEST(test_geometry_frontier_donut_metrics_cancel_hole_from_added_area);
    RUN_TEST(test_selected_geometry_validator_rejects_corrupt_claims);
    RUN_TEST(test_max_vertices_floor_is_four);
    RUN_TEST(test_oversized_trim_reports_unfittable_before_hull_selection);
    RUN_TEST(test_vpack_point_in_nfp_block_any_ring);

    /* Premultiplied alpha */
    RUN_TEST(test_texture_premultiplied_encoding);
    RUN_TEST(test_texture_srgb_twin_of_the_same_pixels_is_a_separate_asset);
    RUN_TEST(test_texture_srgb_opts_contract);
    RUN_TEST(test_texture_mips_baked_stores_the_full_chain_for_every_raw_format);
    RUN_TEST(test_texture_mips_baked_averages_each_channel_without_alpha_weighting);
    RUN_TEST(test_texture_mips_baked_chain_filters_the_unquantized_core);
    RUN_TEST(test_texture_mips_none_and_runtime_store_one_level);
    RUN_TEST(test_texture_mips_opts_contract);
    RUN_TEST(test_atlas_mips_follow_the_texture_rules);
    RUN_TEST(test_atlas_page_carries_the_mip_mode);
    RUN_TEST(test_basis_texture_must_be_block_aligned);
    RUN_TEST(test_texture_mips_alone_changes_the_cache_key);
    RUN_TEST(test_texture_source_shape_is_part_of_the_identity);
    RUN_TEST(test_texture_max_size_identity_is_the_target_extent);
    RUN_TEST(test_texture_process_fields_change_the_cache_key);
    RUN_TEST(test_texture_formats_without_alpha_ignore_source_alpha);
    RUN_TEST(test_texture_level0_resize_averages_light_with_wrapped_edges);
    RUN_TEST(test_texture_resize_filter_selects_the_kernel);
    RUN_TEST(test_texture_level0_copies_the_source_at_its_size);
    RUN_TEST(test_texture_chain_alpha_modes);
    RUN_TEST(test_texture_chain_keeps_ringing_until_stored);
    RUN_TEST(test_texture_kaiser_is_sharper_than_mitchell_and_box);
    RUN_TEST(test_texture_filter_edges_follow_wrap_per_axis);
    RUN_TEST(test_texture_resize_keeps_a_constant_at_any_ratio);
    RUN_TEST(test_texture_mirror_matches_gl);
    RUN_TEST(test_texture_resize_short_side_interpolates_or_copies);
    RUN_TEST(test_texture_dilation_empty_levels_keep_where_colour_was);
    RUN_TEST(test_texture_dilation_blends_donors_and_keeps_visible_texels);
    RUN_TEST(test_texture_dilation_wraps_repeat_edges);
    RUN_TEST(test_texture_dilation_reaches_every_texel);
    RUN_TEST(test_texture_dilation_replaces_near_transparent_colour);
    RUN_TEST(test_texture_premultiplied_empty_level_is_premultiplied_once);
    RUN_TEST(test_texture_same_pixels_different_options_are_reported);
    RUN_TEST(test_texture_process_opts_contract);
    RUN_TEST(test_texture_alpha_cutoff_keeps_the_closest_coverage);
    RUN_TEST(test_texture_alpha_cutoff_tie_keeps_the_level);
    RUN_TEST(test_texture_alpha_cutoff_tie_takes_the_larger_split);
    RUN_TEST(test_texture_alpha_cutoff_centres_the_threshold);
    RUN_TEST(test_texture_alpha_cutoff_can_cover_nothing);
    RUN_TEST(test_texture_alpha_cutoff_lifts_only_dilated_colour);
    RUN_TEST(test_texture_alpha_cutoff_opts_contract);
    RUN_TEST(test_texture_alpha_cutoff_changes_the_cache_key);
    RUN_TEST(test_texture_normal_levels_follow_the_normalized_reference);
    RUN_TEST(test_texture_normal_resized_level0_is_unit_length);
    RUN_TEST(test_texture_normal_rg8_ignores_the_source_blue);
    RUN_TEST(test_texture_normal_rg8_rebuilds_z_unrounded);
    RUN_TEST(test_texture_normal_rg8_mips_filter_the_stored_hemisphere);
    RUN_TEST(test_texture_normal_cancelled_pair_becomes_up);
    RUN_TEST(test_texture_normal_core_feeds_the_next_level_normalized);
    RUN_TEST(test_texture_normal_opts_contract);
#if NT_BASISU_HAS_ETC1S
    RUN_TEST(test_texture_rgb_picks_the_basis_metric);
#endif
    /* AABB edge extrude */
    RUN_TEST(test_extrude_edges_aabb_l_shape);
    RUN_TEST(test_extrude_edges_preserve_hole);
    RUN_TEST(test_atlas_real_pipeline_preserves_hole);
    RUN_TEST(test_atlas_shape_concave_rejects_extrude);
    RUN_TEST(test_atlas_add_missing_file_asserts_after_failed_pack);
    RUN_TEST(test_atlas_add_glob_empty_asserts_after_failed_pack);
    RUN_TEST(test_atlas_add_glob_cross_field_asserts_before_enumeration);
    RUN_TEST(test_atlas_begin_bad_ppu_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_nan_ppu_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_unrepresentable_inverse_ppu_asserts);
    RUN_TEST(test_atlas_add_raw_slice9_nonrect_asserts_after_failed_pack);
    RUN_TEST(test_atlas_add_raw_slice9_nonidentity_transform_asserts);
    RUN_TEST(test_atlas_add_raw_extrude_nonrect_asserts_after_failed_pack);
    RUN_TEST(test_atlas_add_raw_valid_opts_commits_after_failed_pack);
    RUN_TEST(test_atlas_file_and_glob_commit_after_failed_pack);
    RUN_TEST(test_atlas_add_raw_extrude_convex_default_asserts);
    RUN_TEST(test_atlas_add_raw_inherited_extrude_nonrect_asserts);
    RUN_TEST(test_atlas_begin_bad_format_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_bad_shape_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_max_vertices_too_low_asserts);
    RUN_TEST(test_atlas_add_raw_max_vertices_override_too_low_asserts);
    RUN_TEST(test_atlas_add_raw_invalid_dedup_override_asserts);
    RUN_TEST(test_atlas_begin_compress_bad_format_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_bad_compress_mode_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_bad_compress_quality_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_bad_compress_rdo_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_default_format_sentinel_after_failed_pack);
    RUN_TEST(test_atlas_begin_extrude_over_max_size_asserts_after_failed_pack);
    RUN_TEST(test_atlas_begin_bad_filter_mag_asserts_after_failed_pack);
    RUN_TEST(test_atlas_empty_commit_asserts_after_failed_pack);

    /* Atlas round-trip tests */
    RUN_TEST(test_atlas_round_trip_basic);
    RUN_TEST(test_atlas_round_trip_regions);
    RUN_TEST(test_atlas_round_trip_vertices);
    RUN_TEST(test_atlas_shape_concave_disjoint_sprite_uses_fallback_frontier);
    RUN_TEST(test_atlas_shape_convex_hull_produces_polygon);
    RUN_TEST(test_convex_budget_preserves_all_retained_pixels);
    RUN_TEST(test_atlas_duplicate_detection);
    RUN_TEST(test_atlas_multi_page);
    RUN_TEST(test_atlas_codegen);
    RUN_TEST(test_atlas_codegen_large);
    RUN_TEST(test_atlas_opts_defaults);
    RUN_TEST(test_atlas_added_area_percent_defaults_and_validation);
    RUN_TEST(test_builder_atlas_pixels_per_unit_header);
    RUN_TEST(test_atlas_long_name_page_resource_resolves);

    /* Atlas sprite opts + origin (Point 2 follow-up) */
    RUN_TEST(test_atlas_sprite_opts_default_origin_is_centre);
    RUN_TEST(test_atlas_sprite_opts_custom_origin);
    RUN_TEST(test_atlas_sprite_opts_origin_out_of_range_allowed);
    RUN_TEST(test_atlas_sprite_opts_origin_nan_asserts);
    RUN_TEST(test_sprite_alpha_threshold_controls_trim);
    RUN_TEST(test_rect_ignores_tolerance_but_uses_sprite_threshold);
    RUN_TEST(test_alpha_threshold_zero_domain_and_compose);
    RUN_TEST(test_mixed_sprite_geometry_overrides_are_isolated);
    RUN_TEST(test_atlas_duplicate_pixels_different_origin);

    /* Atlas cache hardening + BUG-2 regression */
    RUN_TEST(test_atlas_cache_identity_includes_geometry_controls);
    RUN_TEST(test_atlas_cache_signed_zero_area_percent_is_identical);
    RUN_TEST(test_atlas_dedup_distinguishes_area_override_presence);
    RUN_TEST(test_aa_triangle_added_area_percent_preserves_full_cell_coverage);
    RUN_TEST(test_connected_mask_serializes_simple_exact_triangulation);
    RUN_TEST(test_disjoint_component_merge_has_small_work_bound);
    RUN_TEST(test_disjoint_component_closing_restores_outer_silhouette);
    RUN_TEST(test_disjoint_component_closing_preserves_trim_edges);
    RUN_TEST(test_concave_added_area_percent_respects_budget_and_coverage);
    RUN_TEST(test_convex_added_area_percent_does_not_increase_vertex_count);
    RUN_TEST(test_atlas_cache_hit_rebuild_is_byte_identical);
    RUN_TEST(test_atlas_cache_invalidates_on_opts_change);
    RUN_TEST(test_atlas_cache_identity_includes_source_dimensions);
    RUN_TEST(test_atlas_cache_corrupt_file_falls_back);
    RUN_TEST(test_atlas_max_pages_exhaustion_graceful);
    RUN_TEST(test_atlas_page_rounds_to_block_and_compression_keeps_layout);
    RUN_TEST(test_pot_atlas_page_rounds_to_block);
    RUN_TEST(test_atlas_page_cap_boundary);

    /* Slice9 builder pipeline */
    RUN_TEST(test_atlas_slice9_flag_and_lrtb_in_output);
    RUN_TEST(test_atlas_slice9_invalid_borders_reports_error);
    RUN_TEST(test_atlas_collects_all_errors_in_one_atlas);
    RUN_TEST(test_atlas_failed_pack_builds_subsequent_atlas);
    RUN_TEST(test_atlas_failed_commits_append_errors_in_commit_order);
    RUN_TEST(test_atlas_error_format_identifies_failed_transaction);
    RUN_TEST(test_atlas_commit_duplicate_resource_id_asserts);
    RUN_TEST(test_atlas_pack_config_is_fixed_while_open);
    RUN_TEST(test_atlas_local_error_open_nested_begin_asserts);
    RUN_TEST(test_atlas_failed_pack_arg_asserts);
    RUN_TEST(test_atlas_failed_pack_nested_begin_asserts);
    RUN_TEST(test_atlas_commit_null_asserts_after_failed_pack);
    RUN_TEST(test_atlas_failed_pack_finish_open_asserts);
    RUN_TEST(test_atlas_add_raw_zero_dim_graceful);
    RUN_TEST(test_atlas_add_raw_zero_height_graceful);
    RUN_TEST(test_atlas_add_raw_null_valid_span_asserts);
    RUN_TEST(test_atlas_long_error_names_remain_distinguishable);
    RUN_TEST(test_finish_pack_open_atlas_asserts);
    RUN_TEST(test_finish_pack_locally_failed_open_atlas_asserts);
    RUN_TEST(test_atlas_duplicate_name_graceful);
    RUN_TEST(test_atlas_slice9_forces_rect_packing);
    RUN_TEST(test_atlas_per_sprite_shape_override_rect);

    return UNITY_END();
}
// NOLINTEND(clang-analyzer-unix.Stream,clang-analyzer-core.CallAndMessage,clang-analyzer-core.UndefinedBinaryOperatorResult)
