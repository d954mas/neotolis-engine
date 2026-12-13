/* Real GL: both programs link on the active driver (also after a restore), the copy reproduces and
 * stretches its source with the source's filter, and FXAA softens an aliased edge while it leaves the rest, low-contrast detail and
 * alpha unchanged. */

#include "graphics/nt_gfx.h"
#include "postfx/nt_postfx_present.h"
#include "unity.h"
#include "window/nt_window.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

enum { W = 67, H = 45, ALPHA = 200 };

/* A slanted edge, white above y = slope * x + offset and black below, every texel at ALPHA. Row 0 is the
 * bottom. */
typedef struct {
    float slope, offset;
    const char *name;
} edge_t;

static const edge_t EDGE = {0.37F, 10.0F, "edge"};

/* Signed distance of the texel centre from the edge line, in texels along y. */
static float edge_dist(edge_t e, uint32_t x, uint32_t y) { return ((float)y + 0.5F) - ((e.slope * ((float)x + 0.5F)) + e.offset); }

static uint8_t *texel_at(uint8_t *texels, uint32_t x, uint32_t y) { return &texels[((size_t)(y * W) + x) * 4U]; }

static void fill_edge(uint8_t *texels, edge_t e) {
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const uint8_t v = edge_dist(e, x, y) > 0.0F ? 255 : 0;
            memcpy(texel_at(texels, x, y), (const uint8_t[4]){v, v, v, ALPHA}, 4);
        }
    }
}

/* Draws a width x height source filtered by filter with present into a dest_w x dest_h target and reads it
 * back, top row first. */
static void present_into(void (*present)(nt_texture_t), const uint8_t *texels, nt_texture_filter_t filter, uint16_t width, uint16_t height, uint16_t dest_w, uint16_t dest_h, uint8_t *out) {
    nt_texture_t source = nt_gfx_make_texture(&(nt_texture_desc_t){.width = width, .height = height, .data = texels, .format = NT_TEXTURE_FORMAT_RGBA8, .min_filter = filter, .mag_filter = filter});
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = dest_w, .height = dest_h, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_render_target_t dest = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = dest});
    present(source);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    TEST_ASSERT_TRUE(nt_gfx_read_pixels(dest, 0, 0, dest_w, dest_h, out, (uint32_t)dest_w * dest_h * 4U));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_destroy_texture(color);
    nt_gfx_destroy_texture(source);
}

/* The programs link over several frames (parallel compile). The copy reproduces the edge once it draws,
 * and FXAA changes it once its own program draws instead of the copy. */
static void wait_for_links(void) {
    static uint8_t texels[W * H * 4];
    static uint8_t out[W * H * 4];
    fill_edge(texels, EDGE);
    bool copied = false;
    bool filtered = false;
    for (int frame = 0; frame < 600 && !(copied && filtered); frame++) {
        present_into(nt_postfx_present_copy, texels, NT_FILTER_LINEAR, W, H, W, H, out);
        copied = memcmp(&out[(size_t)(H - 1) * W * 4U], texels, (size_t)W * 4U) == 0 && out[3] == ALPHA;
        present_into(nt_postfx_present_fxaa, texels, NT_FILTER_LINEAR, W, H, W, H, out);
        filtered = false;
        for (size_t i = 0; i < sizeof(out); i += 4) {
            filtered = filtered || (out[i] > 0 && out[i] < 255);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(copied && filtered, "the present programs never finished linking");
}

void setUp(void) {
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(g_nt_gfx.initialized);
    nt_postfx_present_init();
    wait_for_links();
}

void tearDown(void) {
    nt_postfx_present_shutdown();
    nt_gfx_shutdown();
}

static const uint8_t *out_texel(const uint8_t *out, uint32_t x, uint32_t y) { return &out[((size_t)((H - 1U - y) * W) + x) * 4U]; }

/* At the source size the taps land on texel centres; stretched 2x, the source's own filter decides: LINEAR
 * blends the neighbours, NEAREST repeats each texel. */
static void test_copy_reproduces_its_source_and_stretches_it_with_its_filter(void) {
    static uint8_t texels[W * H * 4];
    static uint8_t out[W * H * 4];
    fill_edge(texels, EDGE);
    present_into(nt_postfx_present_copy, texels, NT_FILTER_LINEAR, W, H, W, H, out);
    for (uint32_t y = 0; y < H; y++) {
        TEST_ASSERT_EQUAL_MEMORY(texel_at(texels, 0, y), out_texel(out, 0, y), (size_t)W * 4U);
    }
    /* Texel centres of the 4-wide target sample the 2-wide source at 0.25, 0.75, 1.25 and 1.75 texels. */
    const uint8_t pair[8] = {0, 0, 0, 255, 255, 255, 255, 255};
    uint8_t stretched[16];
    present_into(nt_postfx_present_copy, pair, NT_FILTER_LINEAR, 2, 1, 4, 1, stretched);
    TEST_ASSERT_EQUAL_UINT8(0, stretched[0]);
    TEST_ASSERT_UINT8_WITHIN(2, 64, stretched[4]);
    TEST_ASSERT_UINT8_WITHIN(2, 191, stretched[8]);
    TEST_ASSERT_EQUAL_UINT8(255, stretched[12]);
    present_into(nt_postfx_present_copy, pair, NT_FILTER_NEAREST, 2, 1, 4, 1, stretched);
    TEST_ASSERT_EQUAL_MEMORY(((const uint8_t[16]){0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255}), stretched, 16);
}

/* White area of texel (x, y) above the edge line, from 64 column samples. */
static float edge_coverage(edge_t e, uint32_t x, uint32_t y) {
    float area = 0.0F;
    for (int i = 0; i < 64; i++) {
        const float line = (e.slope * ((float)x + (((float)i + 0.5F) / 64.0F))) + e.offset;
        area += fminf(fmaxf((float)y + 1.0F - line, 0.0F), 1.0F);
    }
    return area / 64.0F;
}

/* FXAA over the source transposed (H x W), its output transposed back: the vertical edge branch. */
static void present_fxaa_transposed(const uint8_t *texels, uint8_t *out) {
    static uint8_t swapped[W * H * 4];
    static uint8_t swapped_out[W * H * 4];
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            memcpy(&swapped[((size_t)(x * H) + y) * 4U], &texels[((size_t)(y * W) + x) * 4U], 4);
        }
    }
    present_into(nt_postfx_present_fxaa, swapped, NT_FILTER_LINEAR, H, W, H, W, swapped_out);
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            memcpy(&out[((size_t)((H - 1U - y) * W) + x) * 4U], &swapped_out[((size_t)((W - 1U - x) * H) + y) * 4U], 4);
        }
    }
}

/* FXAA moves the stair steps toward the true edge: its error against the area coverage drops to about a
 * third of the hard edge's at slope 0.37, through either edge branch, while subpixel blending alone, no edge
 * search, a swapped orientation or a wrong axis in the vertical branch keep about half. The 0.05 slope makes
 * 20-texel stairs: about 0.39 with the last 12-texel step, 0.72 without it. */
static void test_fxaa_softens_slanted_edges_toward_their_coverage_and_keeps_the_rest(void) {
    const struct {
        edge_t edge;
        bool transposed;
        float max_ratio;
    } cases[] = {{EDGE, false, 0.4F}, {{0.37F, 10.0F, "steep edge"}, true, 0.4F}, {{0.05F, 20.0F, "shallow edge"}, false, 0.5F}};
    static uint8_t texels[W * H * 4];
    static uint8_t out[W * H * 4];
    /* Restore rebuilds and relinks both programs on the real driver. */
    nt_postfx_present_restore_gpu();
    wait_for_links();
    for (size_t i = 0; i < NT_COUNTOF(cases); i++) {
        const edge_t e = cases[i].edge;
        fill_edge(texels, e);
        if (cases[i].transposed) {
            present_fxaa_transposed(texels, out);
        } else {
            present_into(nt_postfx_present_fxaa, texels, NT_FILTER_LINEAR, W, H, W, H, out);
        }
        float error_source = 0.0F;
        float error_fxaa = 0.0F;
        for (uint32_t y = 0; y < H; y++) {
            for (uint32_t x = 0; x < W; x++) {
                const uint8_t *got = out_texel(out, x, y);
                const uint8_t *src = texel_at(texels, x, y);
                TEST_ASSERT_UINT8_WITHIN_MESSAGE(1, ALPHA, got[3], e.name);
                const float dist = edge_dist(e, x, y);
                if (dist > 3.0F || dist < -3.0F) {
                    /* Away from the edge FXAA exits early and returns the centre texel exactly. */
                    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(src, got, 3, e.name);
                } else {
                    const float expected = 255.0F * edge_coverage(e, x, y);
                    error_source += fabsf((float)src[0] - expected);
                    error_fxaa += fabsf((float)got[0] - expected);
                }
            }
        }
        TEST_ASSERT_LESS_THAN_UINT32_MESSAGE((uint32_t)(error_source * cases[i].max_ratio), (uint32_t)error_fxaa, e.name);
    }
}

/* An isolated white texel on black is all subpixel aliasing: FXAA moves its tap 0.75 texel (SUBPIXEL)
 * toward a darker neighbour, so the texel keeps a quarter of its value. */
static void test_fxaa_blends_an_isolated_texel_by_the_subpixel_amount(void) {
    static uint8_t texels[W * H * 4];
    static uint8_t out[W * H * 4];
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            memcpy(texel_at(texels, x, y), (const uint8_t[4]){0, 0, 0, ALPHA}, 4);
        }
    }
    memcpy(texel_at(texels, W / 2U, H / 2U), (const uint8_t[4]){255, 255, 255, ALPHA}, 4);
    present_into(nt_postfx_present_fxaa, texels, NT_FILTER_LINEAR, W, H, W, H, out);
    TEST_ASSERT_UINT8_WITHIN(3, 64, out_texel(out, W / 2U, H / 2U)[0]);
}

/* Checkers on either side of each threshold. Kept bit exact: 200/210 below the relative one (range 0.039 <
 * 0.125 * l_max), 0/7 below the absolute minimum (0.027 < 0.0312), and red against grey of the same Rec. 601
 * luma (76.2 and 76), which green-as-luma or Rec. 709 luma would see as an edge; a blur or a half-texel offset
 * would average them. Blended: 160/190 above the relative one (0.118 > 0.093) and 0/10 above the minimum
 * (0.039 > 0.0312), which higher thresholds would keep. */
static void test_fxaa_keeps_detail_below_its_thresholds_and_blends_detail_above(void) {
    static const struct {
        uint8_t rgb[2][3];
        bool kept;
        const char *name;
    } cases[] = {
        {{{200, 200, 200}, {210, 210, 210}}, true, "below the relative threshold"},
        {{{0, 0, 0}, {7, 7, 7}}, true, "below the minimum threshold"},
        {{{255, 0, 0}, {76, 76, 76}}, true, "Rec. 601 luma"},
        {{{160, 160, 160}, {190, 190, 190}}, false, "above the relative threshold"},
        {{{0, 0, 0}, {10, 10, 10}}, false, "above the minimum threshold"},
    };
    static uint8_t texels[W * H * 4];
    static uint8_t out[W * H * 4];
    for (size_t c = 0; c < NT_COUNTOF(cases); c++) {
        for (uint32_t y = 0; y < H; y++) {
            for (uint32_t x = 0; x < W; x++) {
                const uint8_t *rgb = cases[c].rgb[(x + y) & 1U];
                memcpy(texel_at(texels, x, y), (const uint8_t[4]){rgb[0], rgb[1], rgb[2], ALPHA}, 4);
            }
        }
        present_into(nt_postfx_present_fxaa, texels, NT_FILTER_LINEAR, W, H, W, H, out);
        if (cases[c].kept) {
            for (uint32_t y = 0; y < H; y++) {
                TEST_ASSERT_EQUAL_MEMORY_MESSAGE(texel_at(texels, 0, y), out_texel(out, 0, y), (size_t)W * 4U, cases[c].name);
            }
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(0, memcmp(texel_at(texels, 0, H / 2U), out_texel(out, 0, H / 2U), (size_t)W * 4U), cases[c].name);
        }
    }
}

int main(void) {
    /* One hidden window and GL context serve every test; setUp/tearDown reset only engine state. */
    if (!glfwInit()) {
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window = (nt_window_t){
        .max_dpr = 1.0F,
        .resizable = false,
        .width = 64,
        .height = 64,
    };
    nt_window_init();
    UNITY_BEGIN();
    RUN_TEST(test_copy_reproduces_its_source_and_stretches_it_with_its_filter);
    RUN_TEST(test_fxaa_softens_slanted_edges_toward_their_coverage_and_keeps_the_rest);
    RUN_TEST(test_fxaa_blends_an_isolated_texel_by_the_subpixel_amount);
    RUN_TEST(test_fxaa_keeps_detail_below_its_thresholds_and_blends_detail_above);
    int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
