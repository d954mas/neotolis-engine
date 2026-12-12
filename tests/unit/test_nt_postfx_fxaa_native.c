/* Real GL: the shader pair links on the active driver (also after a restore), and FXAA softens an
 * aliased edge while it leaves pixels away from the edge, low-contrast detail and alpha unchanged. */

#include "graphics/nt_gfx.h"
#include "postfx/nt_postfx_fxaa.h"
#include "unity.h"
#include "window/nt_window.h"

#include <stdint.h>
#include <string.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

enum { W = 67, H = 45, ALPHA = 200 };

void setUp(void) {
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE(g_nt_gfx.initialized);
    nt_postfx_fxaa_init();
}

void tearDown(void) {
    nt_postfx_fxaa_shutdown();
    nt_gfx_shutdown();
}

/* A shallow slanted edge: white above y = 0.37x + 10, black below, every texel at ALPHA. Row 0 is the bottom. */
static float edge_y(uint32_t x) { return (0.37F * ((float)x + 0.5F)) + 10.0F; }

static void fill_edge(uint8_t *texels) {
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint8_t v = ((float)y + 0.5F) > edge_y(x) ? 255 : 0;
            uint8_t *t = &texels[((size_t)(y * W) + x) * 4U];
            t[0] = v;
            t[1] = v;
            t[2] = v;
            t[3] = ALPHA;
        }
    }
}

/* Draws source through FXAA into a W x H target and reads it back, top row first. The program may
 * link over several frames (parallel compile), so frames repeat until the draw is recorded. */
static void fxaa_into(const uint8_t *texels, uint8_t *out) {
    nt_texture_t source = nt_gfx_make_texture(&(nt_texture_desc_t){.width = W, .height = H, .data = texels, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = W, .height = H, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_render_target_t dest = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    bool drawn = false;
    for (int frame = 0; frame < 600 && !drawn; frame++) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.target = dest});
        drawn = nt_postfx_fxaa_draw(source);
        nt_gfx_end_pass();
        nt_gfx_end_frame();
        if (drawn) {
            TEST_ASSERT_TRUE(nt_gfx_read_pixels(dest, 0, 0, W, H, out, W * H * 4U));
        }
        nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    }
    TEST_ASSERT_TRUE_MESSAGE(drawn, "the FXAA program never finished linking");
    nt_gfx_destroy_texture(color);
    nt_gfx_destroy_texture(source);
}

static const uint8_t *out_texel(const uint8_t *out, uint32_t x, uint32_t y) { return &out[((size_t)((H - 1U - y) * W) + x) * 4U]; }

static void test_fxaa_softens_a_slanted_edge_and_keeps_the_rest(void) {
    static uint8_t texels[W * H * 4];
    static uint8_t out[W * H * 4];
    /* The relink after a restore must give the same result. */
    nt_postfx_fxaa_restore_gpu();
    fill_edge(texels);
    fxaa_into(texels, out);

    uint32_t softened = 0;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const uint8_t *got = out_texel(out, x, y);
            const uint8_t *src = &texels[((size_t)(y * W) + x) * 4U];
            TEST_ASSERT_UINT8_WITHIN(1, ALPHA, got[3]);
            float dist = (float)y + 0.5F - edge_y(x);
            if (dist > 3.0F || dist < -3.0F) {
                /* Away from the edge FXAA exits early and returns the centre texel exactly. */
                TEST_ASSERT_EQUAL_UINT8(src[0], got[0]);
                TEST_ASSERT_EQUAL_UINT8(src[1], got[1]);
                TEST_ASSERT_EQUAL_UINT8(src[2], got[2]);
            } else if (got[0] > 10 && got[0] < 245) {
                softened++;
            }
        }
    }
    /* The edge crosses every column; a working FXAA blends most of them. */
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(W / 2U, softened);
}

/* A 200/210 checker has a luma range below FXAA's minimum edge threshold, so FXAA must return it exactly;
 * a blur, a half-texel offset or a missing early exit would average it toward 205. */
static void test_fxaa_leaves_low_contrast_detail_bit_exact(void) {
    static uint8_t texels[W * H * 4];
    static uint8_t out[W * H * 4];
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const uint8_t v = ((x + y) & 1U) != 0 ? 210 : 200;
            memcpy(&texels[((size_t)(y * W) + x) * 4U], (const uint8_t[4]){v, v, v, ALPHA}, 4);
        }
    }
    fxaa_into(texels, out);
    /* The readback is top row first. */
    for (uint32_t y = 0; y < H; y++) {
        TEST_ASSERT_EQUAL_MEMORY(&texels[(size_t)y * W * 4U], out_texel(out, 0, y), (size_t)W * 4U);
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
    RUN_TEST(test_fxaa_softens_a_slanted_edge_and_keeps_the_rest);
    RUN_TEST(test_fxaa_leaves_low_contrast_detail_bit_exact);
    int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
