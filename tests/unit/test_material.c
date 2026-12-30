/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <stdlib.h>
#include <string.h>

/* clang-format off */
#include "core/nt_assert.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h"
#include "material/nt_material.h"
#include "resource/nt_resource.h"
#include "hash/nt_hash.h"
#include "nt_pack_format.h"
#include "nt_shader_format.h"
#include "time/nt_time.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_test_pack.h"
#include "test_helpers/nt_test_pack_io.h"
#include "test_helpers/nt_test_shaders.h"
#include "unity.h"
/* clang-format on */

/* ---- Unity setUp / tearDown ---- */

static void init_material_defaults(void) {
    nt_material_desc_t d = nt_material_desc_defaults();
    nt_material_init(&d);
}

void setUp(void) {
    nt_resource_init();
    nt_gfx_fake_reset();
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_programs = 4, .max_pipelines = 4, .max_buffers = 32, .max_textures = 8, .max_meshes = 4, .max_vertex_inputs = 4, .max_render_targets = 4));
    nt_gfx_begin_frame(0, 0);
    init_material_defaults();
}

void tearDown(void) {
    nt_material_shutdown();
    nt_gfx_end_frame();
    nt_gfx_shutdown();
    nt_resource_shutdown();
    nt_hash_shutdown();
}

/* ---- Helper: a declared name showing a given handle ---- */

static nt_resource_t register_test_resource(const char *name, uint8_t asset_type, uint32_t runtime_handle) {
    const nt_resource_t res = nt_resource_declare(nt_hash64_str(name), asset_type);
    nt_resource_bind(res, runtime_handle);
    return res;
}

/* ---- Helper: build a basic material descriptor ---- */

/* The `Material` block of the test shaders: one vec4. */
static const float s_params[4] = {0.5F, 0.0F, 0.0F, 0.0F};

static nt_material_create_desc_t make_test_desc(void) {
    nt_material_create_desc_t d;
    memset(&d, 0, sizeof(d));
    d.vertex_shader = nt_resource_declare(nt_hash64_str("test.vert"), NT_ASSET_SHADER_CODE);
    d.fragment_shader = nt_resource_declare(nt_hash64_str("test.frag"), NT_ASSET_SHADER_CODE);
    d.label = "test_material";
    d.textures[0].name = "u_albedo";
    d.textures[0].resource = (nt_resource_t){.id = 3};
    d.texture_count = 1;
    d.params = s_params;
    d.params_size = sizeof(s_params);
    d.attr_map[0].stream_name = "position";
    d.attr_map[0].location = 0;
    d.attr_map_count = 1;
    d.depth_test = true;
    d.depth_write = true;
    d.cull_mode = NT_CULL_BACK;
    return d;
}

static void assert_blend_rgb(nt_blend_state_t blend, nt_blend_factor_t src, nt_blend_factor_t dst, nt_blend_op_t op) {
    TEST_ASSERT_TRUE(blend.enabled);
    TEST_ASSERT_EQUAL(src, blend.src_rgb);
    TEST_ASSERT_EQUAL(dst, blend.dst_rgb);
    TEST_ASSERT_EQUAL(op, blend.op_rgb);
}

static void assert_blend_preserves_alpha(nt_blend_state_t blend) {
    TEST_ASSERT_EQUAL(NT_BLEND_ZERO, blend.src_alpha);
    TEST_ASSERT_EQUAL(NT_BLEND_ONE, blend.dst_alpha);
    TEST_ASSERT_EQUAL(NT_BLEND_OP_ADD, blend.op_alpha);
}

static void assert_blend_source_over_alpha(nt_blend_state_t blend) {
    TEST_ASSERT_EQUAL(NT_BLEND_ONE, blend.src_alpha);
    TEST_ASSERT_EQUAL(NT_BLEND_ONE_MINUS_SRC_ALPHA, blend.dst_alpha);
    TEST_ASSERT_EQUAL(NT_BLEND_OP_ADD, blend.op_alpha);
}

void test_blend_opaque_disables_blending(void) {
    nt_blend_state_t blend = nt_blend_opaque();
    TEST_ASSERT_FALSE(blend.enabled);
}

void test_blend_alpha_uses_straight_source(void) {
    nt_blend_state_t blend = nt_blend_alpha();
    assert_blend_rgb(blend, NT_BLEND_SRC_ALPHA, NT_BLEND_ONE_MINUS_SRC_ALPHA, NT_BLEND_OP_ADD);
    assert_blend_source_over_alpha(blend);
}

void test_blend_alpha_premultiplied_uses_source_as_is(void) {
    nt_blend_state_t blend = nt_blend_alpha_premultiplied();
    assert_blend_rgb(blend, NT_BLEND_ONE, NT_BLEND_ONE_MINUS_SRC_ALPHA, NT_BLEND_OP_ADD);
    assert_blend_source_over_alpha(blend);
}

void test_blend_additive_presets_preserve_destination_alpha(void) {
    nt_blend_state_t straight = nt_blend_additive();
    assert_blend_rgb(straight, NT_BLEND_SRC_ALPHA, NT_BLEND_ONE, NT_BLEND_OP_ADD);
    assert_blend_preserves_alpha(straight);

    nt_blend_state_t premultiplied = nt_blend_additive_premultiplied();
    assert_blend_rgb(premultiplied, NT_BLEND_ONE, NT_BLEND_ONE, NT_BLEND_OP_ADD);
    assert_blend_preserves_alpha(premultiplied);
}

void test_blend_subtractive_presets_preserve_destination_alpha(void) {
    nt_blend_state_t straight = nt_blend_subtractive();
    assert_blend_rgb(straight, NT_BLEND_SRC_ALPHA, NT_BLEND_ONE, NT_BLEND_OP_REVERSE_SUBTRACT);
    assert_blend_preserves_alpha(straight);

    nt_blend_state_t premultiplied = nt_blend_subtractive_premultiplied();
    assert_blend_rgb(premultiplied, NT_BLEND_ONE, NT_BLEND_ONE, NT_BLEND_OP_REVERSE_SUBTRACT);
    assert_blend_preserves_alpha(premultiplied);
}

void test_blend_multiply_multiplies_rgb_and_preserves_destination_alpha(void) {
    nt_blend_state_t blend = nt_blend_multiply();
    assert_blend_rgb(blend, NT_BLEND_DST_COLOR, NT_BLEND_ZERO, NT_BLEND_OP_ADD);
    assert_blend_preserves_alpha(blend);
}

/* ---- Test 1: init/shutdown lifecycle ---- */

void test_init_shutdown(void) {
    /* Re-init restores a usable material pool. */
    nt_material_shutdown();
    init_material_defaults();
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    TEST_ASSERT_TRUE(nt_material_valid(mat));

    /* Shutdown and re-init should succeed */
    nt_material_shutdown();
    init_material_defaults();
    mat = nt_material_create(&d);
    TEST_ASSERT_TRUE(nt_material_valid(mat));
}

/* ---- Test 2: create returns valid handle ---- */

void test_create_basic(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    TEST_ASSERT_TRUE(mat.id != 0);
}

/* ---- Params: CPU bytes, copied to the frame at apply ---- */

void test_material_makes_no_gpu_buffer(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_gfx_fake_reset();
    TEST_ASSERT_TRUE(nt_material_valid(nt_material_create(&d)));
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_last_buffer_desc().size);
}

/* Renderers note a material by its label, so a material without one reads "". */
void test_a_missing_label_reads_empty(void) {
    nt_material_create_desc_t d = make_test_desc();
    d.label = NULL;
    TEST_ASSERT_EQUAL_STRING("", nt_material_get_info(nt_material_create(&d))->label);
}

/* The bytes mirror a std140 block of 16-byte members, so the size is a multiple of 16. */
void test_create_asserts_bad_params(void) {
    static const float big[(NT_MATERIAL_MAX_PARAM_BYTES / 4) + 4] = {0};
    nt_material_create_desc_t d = make_test_desc();
    d.params_size = 20;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
    d.params = big;
    d.params_size = sizeof(big);
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
    d.params = NULL;
    d.params_size = 16;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
    d.params = s_params;
    d.params_size = 0;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
}

void test_set_params_asserts_size_or_handle(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    static const float two[8] = {0};
    NT_TEST_EXPECT_ASSERT(nt_material_set_params(mat, two, sizeof(two)));
    NT_TEST_EXPECT_ASSERT(nt_material_set_params(NT_MATERIAL_INVALID, s_params, sizeof(s_params)));
    d.params = NULL;
    d.params_size = 0;
    nt_material_t no_params = nt_material_create(&d);
    NT_TEST_EXPECT_ASSERT(nt_material_set_params(no_params, s_params, sizeof(s_params)));
}

/* ---- Test 6: render state stored correctly ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_create_stores_render_state(void) {
    nt_material_create_desc_t d = make_test_desc();
    d.blend = nt_blend_multiply();
    d.blend.constant_color[0] = 0.25F;
    d.blend.constant_color[1] = 0.5F;
    d.blend.constant_color[2] = 0.75F;
    d.blend.constant_color[3] = 1.0F;
    nt_material_t mat = nt_material_create(&d);
    const nt_material_info_t *info = nt_material_get_info(mat);
    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_TRUE(info->depth_test);
    TEST_ASSERT_TRUE(info->depth_write);
    TEST_ASSERT_EQUAL(NT_CULL_BACK, info->cull_mode);
    TEST_ASSERT_EQUAL_MEMORY(&d.blend, &info->blend, sizeof(d.blend));
}

void test_blend_reserved_byte_is_canonicalized(void) {
    nt_material_create_desc_t clean_desc = make_test_desc();
    nt_material_create_desc_t dirty_desc = make_test_desc();
    clean_desc.blend = nt_blend_alpha();
    dirty_desc.blend = nt_blend_alpha();
    dirty_desc.blend._reserved = UINT8_MAX;

    nt_material_t clean = nt_material_create(&clean_desc);
    nt_material_t dirty = nt_material_create(&dirty_desc);
    const nt_material_info_t *clean_info = nt_material_get_info(clean);
    const nt_material_info_t *dirty_info = nt_material_get_info(dirty);

    TEST_ASSERT_EQUAL_UINT8(0, dirty_info->blend._reserved);
    TEST_ASSERT_EQUAL_MEMORY(&clean_info->blend, &dirty_info->blend, sizeof(clean_info->blend));
}

/* Lane inputs of the pipeline / vertex-input keys are rejected at the API boundary,
 * not on the first draw. */
void test_create_asserts_out_of_range_key_lanes(void) {
    nt_material_create_desc_t d = make_test_desc();
    const int bad_cull = NT_CULL_FRONT + 1; /* memcpy: an enum cast of a literal trips the analyzer */
    memcpy(&d.cull_mode, &bad_cull, sizeof(d.cull_mode));
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));

    d = make_test_desc();
    d.blend = nt_blend_alpha();
    d.blend.src_rgb = 16;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));

    d = make_test_desc();
    d.blend = nt_blend_alpha();
    d.blend.op_alpha = 8;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));

    d = make_test_desc();
    d.attr_map[0].location = 16;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));

    /* Ranges hold for a disabled blend too: garbage is a bug, not "don't care". */
    d = make_test_desc();
    d.blend = nt_blend_opaque();
    d.blend.src_rgb = 16;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
}

/* ---- Test 7: attr_map stored correctly ---- */

void test_create_stores_attr_map(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    const nt_material_info_t *info = nt_material_get_info(mat);
    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT8(1, info->attr_map_count);
    TEST_ASSERT_EQUAL_UINT8(0, info->attr_map_locations[0]);
}

/* ---- Uniform names are mandatory ---- */

void test_create_asserts_null_texture_name(void) {
    nt_material_create_desc_t d = make_test_desc();
    d.textures[0].name = NULL;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
}

/* Two slots on one sampler name would fight over its unit at every draw. */
void test_create_asserts_duplicate_texture_name(void) {
    nt_material_create_desc_t d = make_test_desc();
    d.textures[1].name = d.textures[0].name;
    d.textures[1].resource = (nt_resource_t){.id = 4};
    d.texture_count = 2;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "same sampler uniform"));
}

/* ---- Test 10: valid returns true for live handle ---- */

void test_valid_true_after_create(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    TEST_ASSERT_TRUE(nt_material_valid(mat));
}

/* ---- Test 11: valid returns false after destroy ---- */

void test_valid_false_after_destroy(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    nt_material_destroy(mat);
    TEST_ASSERT_FALSE(nt_material_valid(mat));
}

/* ---- Test 12: valid returns false for invalid handle ---- */

void test_valid_false_for_invalid(void) { TEST_ASSERT_FALSE(nt_material_valid(NT_MATERIAL_INVALID)); }

/* ---- Test 13: destroy stale handle is no-op ---- */

void test_destroy_stale_noop(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    nt_material_destroy(mat);
    /* Destroying the same stale handle again should not crash */
    nt_material_destroy(mat);
    TEST_ASSERT_FALSE(nt_material_valid(mat));
}

/* ---- Test 14: pool full returns invalid ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_pool_full_returns_invalid(void) {
    /* Re-init with a small pool to test pool exhaustion */
    nt_material_shutdown();
    nt_material_init(&(nt_material_desc_t){.max_materials = 4});

    nt_material_create_desc_t d = make_test_desc();
    nt_material_t handles[4];
    for (int i = 0; i < 4; i++) {
        handles[i] = nt_material_create(&d);
        TEST_ASSERT_TRUE(handles[i].id != 0);
    }
    /* One more should fail */
    nt_material_t overflow = nt_material_create(&d);
    TEST_ASSERT_EQUAL_UINT32(0, overflow.id);

    /* Cleanup */
    for (int i = 0; i < 4; i++) {
        nt_material_destroy(handles[i]);
    }
}

/* ---- The program of the two shaders ---- */

static void step(void) {
    nt_resource_step();
    nt_material_step();
}

static nt_material_t make_shader_material(nt_test_shaders_t shaders) { return nt_material_create(&(nt_material_create_desc_t){NT_TEST_SHADERS(shaders), .label = "test_material"}); }

static nt_shader_t make_test_shader(nt_shader_type_t type) { return nt_gfx_make_shader(&(nt_shader_desc_t){.type = type, .source = "void main(){}"}); }

void test_materials_with_one_pair_share_its_program(void) {
    const nt_test_shaders_t first = nt_test_fake_shaders(NULL, 0);
    const nt_test_shaders_t second = nt_test_fake_shaders(NULL, 0);
    step();
    const nt_material_t a = make_shader_material(first);
    const nt_material_t b = make_shader_material(first);
    const nt_material_t other = make_shader_material(second);
    TEST_ASSERT_EQUAL_UINT32(first.program.id, nt_material_get_info(a)->program.id);
    TEST_ASSERT_EQUAL_UINT32(first.program.id, nt_material_get_info(b)->program.id);
    TEST_ASSERT_EQUAL_UINT32(second.program.id, nt_material_get_info(other)->program.id);
}

void test_the_program_waits_for_both_shaders(void) {
    const nt_material_create_desc_t d = make_test_desc();
    const nt_material_t mat = nt_material_create(&d);
    const nt_material_info_t *info = nt_material_get_info(mat);
    TEST_ASSERT_EQUAL_UINT32(0, info->program.id);
    nt_resource_bind(d.vertex_shader, make_test_shader(NT_SHADER_VERTEX).id);
    step();
    TEST_ASSERT_EQUAL_UINT32(0, info->program.id);
    nt_resource_bind(d.fragment_shader, make_test_shader(NT_SHADER_FRAGMENT).id);
    step();
    TEST_ASSERT_TRUE(nt_gfx_program_valid(info->program));
    nt_resource_clear(d.vertex_shader);
    step();
    TEST_ASSERT_EQUAL_UINT32(0, info->program.id);
}

void test_a_replaced_shader_gives_a_new_program(void) {
    const nt_test_shaders_t shaders = nt_test_fake_shaders(NULL, 0);
    step();
    const nt_material_t mat = make_shader_material(shaders);
    const nt_shader_t vs = {nt_resource_get(shaders.vs)};
    const nt_shader_t fs = make_test_shader(NT_SHADER_FRAGMENT);
    nt_resource_bind(shaders.fs, fs.id);
    step();
    const nt_program_t replaced = nt_material_get_info(mat)->program;
    TEST_ASSERT_NOT_EQUAL_UINT32(shaders.program.id, replaced.id);
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_make_program(vs, fs, NULL).id, replaced.id);
}

void test_new_shaders_after_a_loss_bring_the_program_back(void) {
    const nt_test_shaders_t shaders = nt_test_fake_shaders(NULL, 0);
    step();
    const nt_material_t mat = make_shader_material(shaders);
    nt_test_gfx_link_wait(shaders.program, 0, 0);
    TEST_ASSERT_TRUE(nt_material_ready(mat));
    nt_gfx_fake_lose_and_restore_context();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    TEST_ASSERT_TRUE(g_nt_gfx.context_restored);
    step();
    TEST_ASSERT_FALSE(nt_material_ready(mat));
    nt_resource_bind(shaders.vs, make_test_shader(NT_SHADER_VERTEX).id);
    nt_resource_bind(shaders.fs, make_test_shader(NT_SHADER_FRAGMENT).id);
    step();
    nt_test_gfx_link_wait(nt_material_get_info(mat)->program, 0, 0);
    TEST_ASSERT_TRUE(nt_material_ready(mat));
}

void test_create_asserts_names_that_are_not_shaders(void) {
    nt_material_create_desc_t d = make_test_desc();
    d.vertex_shader = NT_RESOURCE_INVALID;
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
    d = make_test_desc();
    d.fragment_shader = nt_resource_declare(nt_hash64_str("albedo"), NT_ASSET_TEXTURE);
    NT_TEST_EXPECT_ASSERT(nt_material_create(&d));
}

void test_get_info_asserts_a_forgotten_step(void) {
    const nt_material_t mat = make_shader_material(nt_test_fake_shaders(NULL, 0));
    nt_resource_step();
    NT_TEST_EXPECT_ASSERT(nt_material_get_info(mat));
    nt_material_step();
    TEST_ASSERT_NOT_NULL(nt_material_get_info(mat));
}

// #region replacement under a time budget
/* Longer than the test's budget, so a step creates one object. */
static void wait_past_budget(void) {
    const double end = nt_time_now() + 0.002;
    while (nt_time_now() < end) {
    }
}

static uint32_t slow_activate_shader(const uint8_t *data, uint32_t size) {
    wait_past_budget();
    return nt_gfx_activate_shader(data, size);
}

static uint32_t slow_activate_texture(const uint8_t *data, uint32_t size) {
    wait_past_budget();
    return nt_gfx_activate_texture(data, size);
}

static void create_one_object_per_step(void) {
    nt_resource_register_type(NT_ASSET_SHADER_CODE, slow_activate_shader, nt_gfx_deactivate_shader);
    nt_resource_register_type(NT_ASSET_TEXTURE, slow_activate_texture, nt_gfx_deactivate_texture);
    nt_resource_set_activate_time_budget(0.5F);
}

/* The entries "vert", "gap" (a texture) and "frag". */
static nt_pack_t open_shader_pack(const char *name) {
    static const char source[] = "void main(){}";
    enum { COUNT = 3, STRIDE = 128, DATA = (sizeof(NtPackHeader) + (COUNT * sizeof(NtAssetEntry)) + NT_PACK_ASSET_ALIGN - 1U) & ~(NT_PACK_ASSET_ALIGN - 1U), TOTAL = DATA + (COUNT * STRIDE) };
    const char *const names[COUNT] = {"vert", "gap", "frag"};
    uint8_t *blob = (uint8_t *)calloc(1, TOTAL);
    TEST_ASSERT_NOT_NULL(blob);
    NtPackHeader *header = (NtPackHeader *)blob;
    *header = (NtPackHeader){.magic = NT_PACK_MAGIC, .version = NT_PACK_VERSION, .asset_count = COUNT};
    NtAssetEntry *entries = (NtAssetEntry *)(blob + sizeof(NtPackHeader));
    for (uint32_t i = 0; i < COUNT; i++) {
        uint8_t *data = blob + DATA + ((size_t)i * STRIDE);
        const bool texture = i == 1;
        uint32_t size = nt_test_texture_payload_size(1, 1);
        if (texture) {
            nt_test_write_texture_payload(data, 1, 1);
        } else {
            const NtShaderCodeHeader code = {
                .magic = NT_SHADER_CODE_MAGIC,
                .version = NT_SHADER_CODE_VERSION,
                .stage = (uint8_t)(i == 0 ? NT_SHADER_STAGE_VERTEX : NT_SHADER_STAGE_FRAGMENT),
                .code_size = sizeof(source),
            };
            memcpy(data, &code, sizeof(code));
            memcpy(data + sizeof(code), source, sizeof(source));
            size = (uint32_t)(sizeof(code) + sizeof(source));
        }
        entries[i] = (NtAssetEntry){.resource_id = nt_hash64_str(names[i]).value,
                                    .offset = DATA + (i * STRIDE),
                                    .size = size,
                                    .owner_entry = (uint16_t)i,
                                    .asset_type = (uint8_t)(texture ? NT_ASSET_TEXTURE : NT_ASSET_SHADER_CODE)};
    }
    header->checksum = nt_test_pack_checksum(blob, TOTAL);
    return nt_test_open_pack(name, blob, TOTAL);
}

/* The new shaders arrive two steps apart; until the second the material keeps the old pair. */
void test_a_replacement_never_mixes_the_pairs(void) {
    create_one_object_per_step();
    const nt_resource_t vs = nt_resource_declare(nt_hash64_str("vert"), NT_ASSET_SHADER_CODE);
    const nt_resource_t gap = nt_resource_declare(nt_hash64_str("gap"), NT_ASSET_TEXTURE);
    const nt_resource_t fs = nt_resource_declare(nt_hash64_str("frag"), NT_ASSET_SHADER_CODE);
    const nt_shader_t old_vs = make_test_shader(NT_SHADER_VERTEX);
    const nt_shader_t old_fs = make_test_shader(NT_SHADER_FRAGMENT);
    nt_resource_bind(vs, old_vs.id);
    nt_resource_bind(fs, old_fs.id);
    step();
    const nt_material_t mat = nt_material_create(&(nt_material_create_desc_t){.vertex_shader = vs, .fragment_shader = fs, .label = "test_material"});
    const nt_program_t old_program = nt_material_get_info(mat)->program;
    TEST_ASSERT_TRUE(nt_gfx_program_valid(old_program));

    nt_resource_assign_all(open_shader_pack("shaders"));
    step();
    TEST_ASSERT_NOT_EQUAL_UINT32(old_vs.id, nt_resource_get(vs));
    TEST_ASSERT_EQUAL_UINT32(old_fs.id, nt_resource_get(fs));
    TEST_ASSERT_EQUAL_UINT32(old_program.id, nt_material_get_info(mat)->program.id);
    step();
    TEST_ASSERT_TRUE(nt_resource_is_ready(gap));
    TEST_ASSERT_EQUAL_UINT32(old_fs.id, nt_resource_get(fs));
    TEST_ASSERT_EQUAL_UINT32(old_program.id, nt_material_get_info(mat)->program.id);
    step();
    const nt_program_t replaced = nt_material_get_info(mat)->program;
    TEST_ASSERT_NOT_EQUAL_UINT32(old_program.id, replaced.id);
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_make_program((nt_shader_t){nt_resource_get(vs)}, (nt_shader_t){nt_resource_get(fs)}, NULL).id, replaced.id);
}

/* A pack shader its name no longer shows is destroyed, and the old program with it: the material has
 * a dead program until the new pair is complete. */
void test_a_replaced_pack_pair_draws_nothing_until_it_is_complete(void) {
    create_one_object_per_step();
    const nt_resource_t vs = nt_resource_declare(nt_hash64_str("vert"), NT_ASSET_SHADER_CODE);
    (void)nt_resource_declare(nt_hash64_str("gap"), NT_ASSET_TEXTURE);
    const nt_resource_t fs = nt_resource_declare(nt_hash64_str("frag"), NT_ASSET_SHADER_CODE);
    const nt_material_t mat = nt_material_create(&(nt_material_create_desc_t){.vertex_shader = vs, .fragment_shader = fs, .label = "test_material"});
    nt_resource_assign_all(open_shader_pack("old"));
    for (uint32_t i = 0; i < 3; i++) {
        step();
    }
    const nt_program_t old_program = nt_material_get_info(mat)->program;
    nt_test_gfx_link_wait(old_program, 0, 0);
    TEST_ASSERT_TRUE(nt_material_ready(mat));

    nt_resource_assign_all(open_shader_pack("new"));
    const uint32_t old_vs = nt_resource_get(vs);
    const uint32_t old_fs = nt_resource_get(fs);
    for (uint32_t i = 0; i < 2; i++) {
        step();
        TEST_ASSERT_NOT_EQUAL_UINT32(old_vs, nt_resource_get(vs));
        TEST_ASSERT_EQUAL_UINT32(old_fs, nt_resource_get(fs));
        TEST_ASSERT_EQUAL_UINT32(old_program.id, nt_material_get_info(mat)->program.id);
        /* The replaced shader lives until the step after the one that showed the new one. */
        TEST_ASSERT_EQUAL(i == 0, nt_gfx_program_valid(old_program));
        TEST_ASSERT_EQUAL(i == 0, nt_material_ready(mat));
    }
    step();
    const nt_program_t replaced = nt_material_get_info(mat)->program;
    TEST_ASSERT_NOT_EQUAL_UINT32(old_fs, nt_resource_get(fs));
    nt_test_gfx_link_wait(replaced, 0, 0);
    TEST_ASSERT_TRUE(nt_material_ready(mat));
}
// #endregion

/* ---- Apply ---- */

static nt_texture_t make_test_texture(uint8_t marker) {
    uint8_t pixels[4 * 4 * 4] = {marker};
    return nt_gfx_make_texture(&(nt_texture_desc_t){.width = 4, .height = 4, .data = pixels, .format = NT_TEXTURE_FORMAT_RGBA8});
}

/* A texture that has not loaded counts as ready while the placeholder stands in for it. */
void test_ready_wants_the_program_and_every_texture_or_the_placeholder(void) {
    const nt_test_shaders_t shaders = nt_test_fake_shaders((const char *const[]){"u_albedo"}, 1);
    const nt_resource_t albedo = nt_resource_declare(nt_hash64_str("albedo"), NT_ASSET_TEXTURE);
    step();
    const nt_material_t plain = make_shader_material(shaders);
    const nt_material_t textured = nt_material_create(&(nt_material_create_desc_t){NT_TEST_SHADERS(shaders), .textures = {{.name = "u_albedo", .resource = albedo}}, .texture_count = 1});
    TEST_ASSERT_FALSE(nt_material_ready(NT_MATERIAL_INVALID));
    TEST_ASSERT_FALSE(nt_material_ready(plain)); /* still linking */
    nt_test_gfx_link_wait(shaders.program, 0, 0);
    TEST_ASSERT_TRUE(nt_material_ready(plain));
    TEST_ASSERT_FALSE(nt_material_ready(textured));

    const nt_resource_t gray = register_test_resource("gray", NT_ASSET_TEXTURE, make_test_texture(1).id);
    nt_material_set_placeholder_texture(gray);
    step();
    TEST_ASSERT_TRUE(nt_material_ready(textured));
    nt_material_set_placeholder_texture(NT_RESOURCE_INVALID);
    TEST_ASSERT_FALSE(nt_material_ready(textured));
    nt_resource_bind(albedo, make_test_texture(2).id);
    step();
    TEST_ASSERT_TRUE(nt_material_ready(textured));
}

/* A program sampling u_albedo (the material's) and u_page (a draw texture). */
static nt_pipeline_t begin_apply_pass(void) {
    nt_program_t program = nt_gfx_fake_make_program((const char *const[]){"u_albedo", "u_page"}, 2);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program});
    nt_test_frame_begin_pass();
    nt_gfx_bind_pipeline(pipeline);
    return pipeline;
}

/* The params bind at the Material slot; the set is the material's resolved textures followed by
 * the draw textures. */
void test_apply_binds_the_params_and_the_complete_texture_set(void) {
    const nt_texture_t albedo = make_test_texture(1);
    const nt_texture_t page = make_test_texture(2);
    nt_resource_t albedo_res = register_test_resource("albedo", NT_ASSET_TEXTURE, albedo.id);
    step();
    nt_material_create_desc_t d = make_test_desc();
    d.textures[0].resource = albedo_res;
    nt_material_t mat = nt_material_create(&d);
    begin_apply_pass();
    const nt_gfx_texture_binding_t draw = {.name = nt_hash32_str("u_page"), .texture = page, .sampler = NT_SAMPLER_DEFAULT};
    nt_gfx_fake_reset();
    nt_material_apply(mat, &draw, 1);
    nt_material_apply(mat, &draw, 1); /* equal: CACHE in gfx */
    nt_test_frame_close();
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_UINT32(NT_GFX_SLOT_MATERIAL, nt_gfx_fake_ubo_bind_at(0).slot);
    TEST_ASSERT_EQUAL_UINT32(sizeof(s_params), nt_gfx_fake_ubo_bind_at(0).size);
    TEST_ASSERT_EQUAL_UINT32(2, nt_gfx_fake_bound_texture_count());
    TEST_ASSERT_EQUAL_UINT32(0, nt_gfx_fake_bound_texture_slot_at(0));
    TEST_ASSERT_EQUAL_UINT32(1, nt_gfx_fake_bound_texture_slot_at(1));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(albedo), nt_gfx_fake_bound_texture_at(0));
    TEST_ASSERT_EQUAL_UINT32(nt_gfx_test_texture_backend_id(page), nt_gfx_fake_bound_texture_at(1));
    nt_gfx_begin_frame(0, 0);
}

/* A material without params unbinds the Material slot, so a program that reads it asserts
 * instead of reading the previous material's values. */
void test_apply_without_params_unbinds_the_material_slot(void) {
    const nt_texture_t page = make_test_texture(2);
    nt_material_create_desc_t d = make_test_desc();
    d.texture_count = 0;
    nt_material_t with_params = nt_material_create(&d);
    d.params = NULL;
    d.params_size = 0;
    nt_material_t without_params = nt_material_create(&d);
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 16);
    nt_program_t program = nt_gfx_fake_make_program((const char *const[]){"u_page"}, 1);
    nt_gfx_fake_set_block(NT_GFX_SLOT_MATERIAL, 0);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_test_frame_begin_pass();
    nt_gfx_bind_pipeline(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program}));
    nt_gfx_bind_vertex_input(nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){0}));
    const nt_gfx_texture_binding_t draw = {.name = nt_hash32_str("u_page"), .texture = page, .sampler = NT_SAMPLER_DEFAULT};
    nt_material_apply(with_params, &draw, 1);
    nt_gfx_draw(0, 3);
    nt_material_apply(without_params, &draw, 1);
    NT_TEST_EXPECT_ASSERT(nt_gfx_draw(3, 3));
    TEST_ASSERT_NOT_NULL(strstr(nt_test_assert_last_expr, "uniform block the program uses"));
    nt_test_frame_close();
    nt_gfx_begin_frame(0, 0);
}

void test_apply_asserts_too_many_draw_textures(void) {
    nt_material_create_desc_t d = make_test_desc();
    nt_material_t mat = nt_material_create(&d);
    begin_apply_pass();
    const nt_gfx_texture_binding_t draws[NT_GFX_MAX_TEXTURE_SLOTS] = {{0}};
    NT_TEST_EXPECT_ASSERT(nt_material_apply(mat, draws, NT_GFX_MAX_TEXTURE_SLOTS));
    NT_TEST_EXPECT_ASSERT(nt_material_apply(mat, NULL, 1));
    nt_test_frame_close();
    nt_gfx_begin_frame(0, 0);
}

/* A pass whose program samples nothing, for materials without textures. */
static void begin_params_pass(void) {
    nt_program_t program = nt_gfx_fake_make_program(NULL, 0);
    nt_test_gfx_link_wait(program, 0, 0);
    nt_test_frame_begin_pass();
    nt_gfx_bind_pipeline(nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = program}));
}

/* Each apply copies the params of the call: a write reaches later applies only, and A, B, A copies
 * three blocks. */
void test_apply_snapshots_the_params(void) {
    nt_material_create_desc_t d = make_test_desc();
    d.texture_count = 0;
    nt_material_t mat = nt_material_create(&d);
    const float changed[4] = {0.25F, 0.0F, 0.0F, 0.0F};
    begin_params_pass();
    nt_gfx_fake_reset();
    nt_material_apply(mat, NULL, 0);
    nt_material_set_params(mat, changed, sizeof(changed));
    nt_material_apply(mat, NULL, 0);
    nt_material_set_params(mat, s_params, sizeof(s_params));
    nt_material_apply(mat, NULL, 0);
    const uint8_t *staging = g_nt_gfx_frame_storage[NT_GFX_FRAME_UNIFORM].staging;
    nt_test_frame_close();
    TEST_ASSERT_EQUAL_UINT32(3, nt_gfx_fake_ubo_bind_count());
    TEST_ASSERT_EQUAL_MEMORY(s_params, staging + nt_gfx_fake_ubo_bind_at(0).offset, sizeof(s_params));
    TEST_ASSERT_EQUAL_MEMORY(changed, staging + nt_gfx_fake_ubo_bind_at(1).offset, sizeof(changed));
    TEST_ASSERT_EQUAL_MEMORY(s_params, staging + nt_gfx_fake_ubo_bind_at(2).offset, sizeof(s_params));
    TEST_ASSERT_TRUE(nt_gfx_fake_ubo_bind_at(2).offset > nt_gfx_fake_ubo_bind_at(1).offset);
    nt_gfx_begin_frame(0, 0);
}

/* ---- Test 21: get_info returns NULL for invalid handle ---- */

void test_placeholder_must_be_a_texture_name(void) {
    NT_TEST_EXPECT_ASSERT(nt_material_set_placeholder_texture(nt_resource_declare(nt_hash64_str("hull"), NT_ASSET_MESH)));
    nt_material_set_placeholder_texture(nt_resource_declare(nt_hash64_str("gray"), NT_ASSET_TEXTURE));
    nt_material_set_placeholder_texture(NT_RESOURCE_INVALID);
}

void test_get_info_returns_null_for_invalid(void) {
    const nt_material_info_t *info = nt_material_get_info(NT_MATERIAL_INVALID);
    TEST_ASSERT_NULL(info);
}

/* ---- main ---- */

int main(void) {
    UNITY_BEGIN();

    /* Init / shutdown */
    RUN_TEST(test_init_shutdown);

    /* Create / query */
    RUN_TEST(test_create_basic);
    RUN_TEST(test_material_makes_no_gpu_buffer);
    RUN_TEST(test_a_missing_label_reads_empty);
    RUN_TEST(test_create_asserts_bad_params);
    RUN_TEST(test_set_params_asserts_size_or_handle);
    RUN_TEST(test_blend_opaque_disables_blending);
    RUN_TEST(test_blend_alpha_uses_straight_source);
    RUN_TEST(test_blend_alpha_premultiplied_uses_source_as_is);
    RUN_TEST(test_blend_additive_presets_preserve_destination_alpha);
    RUN_TEST(test_blend_subtractive_presets_preserve_destination_alpha);
    RUN_TEST(test_blend_multiply_multiplies_rgb_and_preserves_destination_alpha);
    RUN_TEST(test_create_stores_render_state);
    RUN_TEST(test_create_asserts_out_of_range_key_lanes);
    RUN_TEST(test_blend_reserved_byte_is_canonicalized);
    RUN_TEST(test_create_stores_attr_map);
    RUN_TEST(test_create_asserts_null_texture_name);
    RUN_TEST(test_create_asserts_duplicate_texture_name);

    /* Valid / destroy */
    RUN_TEST(test_valid_true_after_create);
    RUN_TEST(test_valid_false_after_destroy);
    RUN_TEST(test_valid_false_for_invalid);
    RUN_TEST(test_destroy_stale_noop);

    /* Pool exhaustion */
    RUN_TEST(test_pool_full_returns_invalid);

    /* The program of the two shaders */
    RUN_TEST(test_materials_with_one_pair_share_its_program);
    RUN_TEST(test_the_program_waits_for_both_shaders);
    RUN_TEST(test_a_replaced_shader_gives_a_new_program);
    RUN_TEST(test_new_shaders_after_a_loss_bring_the_program_back);
    RUN_TEST(test_create_asserts_names_that_are_not_shaders);
    RUN_TEST(test_get_info_asserts_a_forgotten_step);
    RUN_TEST(test_a_replacement_never_mixes_the_pairs);
    RUN_TEST(test_a_replaced_pack_pair_draws_nothing_until_it_is_complete);
    RUN_TEST(test_ready_wants_the_program_and_every_texture_or_the_placeholder);

    /* Apply, lifetime and restore */
    RUN_TEST(test_apply_binds_the_params_and_the_complete_texture_set);
    RUN_TEST(test_apply_without_params_unbinds_the_material_slot);
    RUN_TEST(test_apply_asserts_too_many_draw_textures);
    RUN_TEST(test_apply_snapshots_the_params);

    /* Query edge cases */
    RUN_TEST(test_get_info_returns_null_for_invalid);
    RUN_TEST(test_placeholder_must_be_a_texture_name);

    return UNITY_END();
}
