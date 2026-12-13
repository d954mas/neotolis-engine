#include "graphics/nt_gfx.h"
#include "postfx/nt_postfx_present.h"
#include "window/nt_window.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define NT_TEST_KEEPALIVE EMSCRIPTEN_KEEPALIVE
#else
#define NT_TEST_KEEPALIVE
#endif

enum { FXAA_W = 33, FXAA_H = 21, FXAA_ALPHA = 200 };

uint32_t nt_test_present_probe(void);

/* White above y = 0.37x + 6, black below, every texel at FXAA_ALPHA; row 0 is the bottom. */
static float edge_y(uint32_t x) { return (0.37F * ((float)x + 0.5F)) + 6.0F; }

/* Draws source with present into a fresh target and reads it back, top row first. */
static bool present_into(void (*present)(nt_texture_t), nt_texture_t source, uint8_t *out, uint32_t size) {
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = FXAA_W, .height = FXAA_H, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "present_probe_color"});
    const nt_render_target_t target = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color, .label = "present_probe_rt"});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = target});
    present(source);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(target, 0, 0, FXAA_W, FXAA_H, out, size);
    nt_gfx_destroy_texture(color);
    return read;
}

/* 0 while a program links (call again on a later frame): until then the copy draws nothing and FXAA draws
 * the copy. Then bits: 1 the copy reproduces the source, 2 FXAA blends the slanted edge, 4 FXAA keeps
 * pixels away from the edge and every alpha. */
NT_TEST_KEEPALIVE uint32_t nt_test_present_probe(void) {
    static uint8_t texels[FXAA_W * FXAA_H * 4];
    static uint8_t copied[FXAA_W * FXAA_H * 4];
    static uint8_t out[FXAA_W * FXAA_H * 4];
    for (uint32_t y = 0; y < FXAA_H; y++) {
        for (uint32_t x = 0; x < FXAA_W; x++) {
            uint8_t v = ((float)y + 0.5F) > edge_y(x) ? 255 : 0;
            uint8_t *t = &texels[((size_t)(y * FXAA_W) + x) * 4U];
            t[0] = v;
            t[1] = v;
            t[2] = v;
            t[3] = FXAA_ALPHA;
        }
    }
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    const nt_texture_t source = nt_gfx_make_texture(&(nt_texture_desc_t){.width = FXAA_W, .height = FXAA_H, .data = texels, .format = NT_TEXTURE_FORMAT_RGBA8, .label = "present_probe_source"});
    nt_gfx_end_frame();
    const bool read = present_into(nt_postfx_present_copy, source, copied, sizeof(copied)) && present_into(nt_postfx_present_fxaa, source, out, sizeof(out));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_destroy_texture(source);
    nt_gfx_end_frame();
    if (!read) {
        return 0;
    }
    bool copy_exact = true;
    bool changed = false;
    uint32_t blended = 0;
    bool kept = true;
    for (uint32_t y = 0; y < FXAA_H; y++) {
        for (uint32_t x = 0; x < FXAA_W; x++) {
            /* read_pixels rows run top-down. */
            const size_t row = (size_t)((FXAA_H - 1U - y) * FXAA_W) + x;
            const uint8_t *src = &texels[((size_t)(y * FXAA_W) + x) * 4U];
            const uint8_t *got = &out[row * 4U];
            copy_exact = copy_exact && memcmp(&copied[row * 4U], src, 4) == 0;
            changed = changed || got[0] != src[0];
            const float dist = (float)y + 0.5F - edge_y(x);
            kept = kept && got[3] >= FXAA_ALPHA - 1 && got[3] <= FXAA_ALPHA + 1;
            if (dist > 3.0F || dist < -3.0F) {
                kept = kept && got[0] == src[0] && got[1] == src[1] && got[2] == src[2];
            } else {
                blended += got[0] > 10U && got[0] < 245U;
            }
        }
    }
    if (!copy_exact || !changed) {
        return 0;
    }
    return 1U | (blended >= FXAA_W / 2U ? 2U : 0U) | (kept ? 4U : 0U);
}
