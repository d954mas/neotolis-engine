/* Real-GL proofs: a glyph missing from the cache draws on its first appearance (its curve row is written
 * while the draw is recorded, and the draw executes after the write), and the shipped text shaders pad a
 * glyph by the half pixel its antialiasing needs, whatever the units, scale and view. */

/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font/nt_font.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "math/nt_math.h"
#include "nt_font_format.h"
#include "render/nt_render_defs.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_test_font_blob.h"
#include "test_helpers/nt_test_shaders.h"
#include "unity.h"
#include "window/nt_window.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glad/gl.h>

enum { FB_SIZE = 32, CAPTURE_BYTES = 512 * 64 * 4, MAX_GLYPHS = 4 };

/* Em units straight to NDC: at size = units_per_em a glyph spans its bbox / 1000. */
static const char *s_vs_src = "precision highp float;\n"
                              "layout(location = 0) in vec3 a_position;\n"
                              "layout(location = 2) in vec2 a_glyph_data;\n"
                              "flat out uint v_row;\n"
                              "void main() { v_row = uint(a_glyph_data.x); gl_Position = vec4(a_position.xy * 0.001, 0.0, 1.0); }\n";

/* Green where the glyph's row header holds curves, red where the row is still empty. */
static const char *s_fs_src = "precision highp float;\n"
                              "precision highp int;\n"
                              "uniform highp sampler2D u_curve_texture;\n"
                              "flat in uint v_row;\n"
                              "out vec4 frag_color;\n"
                              "void main() {\n"
                              "    vec4 h = texelFetch(u_curve_texture, ivec2(0, int(v_row)), 0);\n"
                              "    frag_color = (h.y + h.w > 0.5) ? vec4(0.0, 1.0, 0.0, 1.0) : vec4(1.0, 0.0, 0.0, 1.0);\n"
                              "}\n";

static uint8_t s_pixels[CAPTURE_BYTES];
static uint8_t *s_blob;
static nt_font_t s_font;
static nt_material_t s_material;

void setUp(void) {
    nt_gfx_init(&NT_GFX_TEST_DESC(.max_shaders = 8, .max_pipelines = 4, .max_buffers = 8, .max_textures = 4, .max_meshes = 2, .max_vertex_inputs = 4, .max_render_targets = 2));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);

    nt_resource_init();
    nt_material_init(&(nt_material_desc_t){.max_materials = 4});
    nt_font_init(&(nt_font_desc_t){.max_fonts = 2, .max_glyphs = MAX_GLYPHS, .glyph_texels = 2048});

    uint32_t size = 0;
    s_blob = nt_test_font_blob('A', 'B', &size);
    s_font = nt_font_create();
    nt_font_fill(s_font, s_blob, size);

    nt_font_step();

    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = s_vs_src});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = s_fs_src});
    const nt_test_shaders_t shaders = nt_test_shaders(vs, fs);
    s_material = nt_material_create(&(nt_material_create_desc_t){NT_TEST_SHADERS(shaders), .state = {.cull_mode = NT_CULL_NONE}, .label = "native_text_row"});
    nt_test_gfx_link_wait(nt_material_get_info(s_material)->pipeline, g_nt_window.fb_width, g_nt_window.fb_height);
}

void tearDown(void) {
    nt_text_renderer_shutdown();
    nt_material_shutdown();
    nt_resource_shutdown();
    nt_font_destroy(s_font);
    nt_font_shutdown();

    nt_gfx_shutdown();
    nt_hash_shutdown();
    free(s_blob);
    s_blob = NULL;
}

/* The window may be wider than requested (OS minimum width), so probes are in NDC. */
static void assert_ndc_pixel(float x, float y, uint8_t r, uint8_t g, uint8_t b) {
    const uint32_t w = g_nt_window.fb_width;
    const uint32_t h = g_nt_window.fb_height;
    const uint32_t px = (uint32_t)((x + 1.0F) * 0.5F * (float)w);
    const uint32_t py = (uint32_t)((1.0F - y) * 0.5F * (float)h); /* captured rows are top-left */
    const uint8_t expected[3] = {r, g, b};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, &s_pixels[((size_t)py * w + px) * 4U], 3);
}

/* 'A' misses before the run opens and 'B' in the middle of it; both rows are written after
 * the frame's first recorded command and before its draws execute. */
void test_cold_glyph_misses_draw_in_their_first_frame(void) {
    /* Every glyph row empty, so a draw that ran before its row arrived reads red. */
    static uint16_t zeros[MAX_GLYPHS * 2048 * 4];
    nt_gfx_update_texture(nt_font_get_curve_texture(), (nt_texture_rect_t){.w = 2048, .h = MAX_GLYPHS}, zeros);

    nt_text_renderer_set_material(s_material);
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0.0F, 0.0F, 0.0F, 1.0F}, .clear_depth = 1.0F});
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    nt_text_renderer_draw(&(nt_text_style_t){.font = s_font, .size = 1000.0F, .color = 0xFFFFFFFFU}, identity, "AB");

    const uint32_t w = g_nt_window.fb_width;
    const uint32_t h = g_nt_window.fb_height;
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels((nt_render_target_t){0}, 0, 0, (int)w, (int)h, s_pixels, sizeof(s_pixels));
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    TEST_ASSERT_TRUE_MESSAGE(read, "framebuffer larger than the capture buffer");
    TEST_ASSERT_EQUAL_UINT32(GL_NO_ERROR, glGetError());

    assert_ndc_pixel(0.2F, 0.3F, 0, 255, 0); /* 'A' */
    assert_ndc_pixel(0.7F, 0.3F, 0, 255, 0); /* 'B' */
    assert_ndc_pixel(-0.5F, -0.5F, 0, 0, 0); /* outside both quads */
}

/* ---- Antialiasing padding of the shipped shaders ---- */

/* Far from square, so a swapped x and y pads by more than the pixel allowed. */
enum { RT_W = 256, RT_H = 64, RT_BYTES = RT_W * RT_H * 4, SHADER_CAP = 32 * 1024 };

static void append_line(char *out, const char *line) {
    const size_t used = strlen(out);
    const size_t size = strlen(line) + 1U;
    TEST_ASSERT_TRUE(used + size <= SHADER_CAP);
    memcpy(out + used, line, size);
}

static FILE *open_shader(const char *name) {
    char path[512];
    (void)snprintf(path, sizeof path, "%s%s", NT_SHADER_DIR, name);
    FILE *file = fopen(path, "r");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    return file;
}

/* Reads a shipped shader into out with its includes in place. The common files it includes have none of
 * their own, and each is included once. */
static void load_shader(char out[SHADER_CAP], const char *name) {
    out[0] = '\0';
    FILE *file = open_shader(name);
    char line[512];
    while (fgets(line, sizeof line, file) != NULL) {
        char include[128];
        if (sscanf(line, "#include \"%127[^\"]\"", include) != 1) {
            append_line(out, line);
            continue;
        }
        FILE *common = open_shader(include);
        while (fgets(line, sizeof line, common) != NULL) {
            TEST_ASSERT_NULL_MESSAGE(strstr(line, "#include"), include);
            if (strncmp(line, "#pragma once", 12) != 0) {
                append_line(out, line);
            }
        }
        (void)fclose(common);
    }
    (void)fclose(file);
}

/* Solid color, so the quad itself is visible, empty padding included. */
static const char *s_solid_fs = "precision highp float;\nout vec4 frag_color;\nvoid main() { frag_color = vec4(1.0); }\n";

typedef struct {
    mat4 view_proj;
    mat4 model;
    float size;
    nt_font_t font;
} text_view_t;

/* solid: a fragment shader that fills the whole quad instead of slug_text.frag. */
static nt_material_t make_text_material(bool solid) {
    static char vs_source[SHADER_CAP];
    static char fs_source[SHADER_CAP];
    load_shader(vs_source, "slug_text.vert");
    if (!solid) {
        load_shader(fs_source, "slug_text.frag");
    }
    nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = vs_source});
    nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = solid ? s_solid_fs : fs_source});
    const nt_test_shaders_t shaders = nt_test_shaders(vs, fs);
    const nt_material_t material = nt_material_create(&(nt_material_create_desc_t){NT_TEST_SHADERS(shaders), .state = {.cull_mode = NT_CULL_NONE}, .label = "native_text"});
    nt_test_gfx_link_wait(nt_material_get_info(material)->pipeline, g_nt_window.fb_width, g_nt_window.fb_height);
    return material;
}

/* padding_scale > 1 tells the shader of a smaller viewport, which widens the padding by that factor and
 * leaves the coverage of every pixel as it was. */
static void render_text(nt_material_t material, const text_view_t *view, const char *text, float padding_scale, uint8_t out[RT_BYTES]) {
    nt_texture_t color = nt_gfx_make_texture(&(nt_texture_desc_t){.width = RT_W, .height = RT_H, .format = NT_TEXTURE_FORMAT_RGBA8});
    nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = color});
    nt_frame_uniforms_t globals = {.resolution = {(float)RT_W / padding_scale, (float)RT_H / padding_scale}};
    memcpy(globals.view_proj, view->view_proj, sizeof globals.view_proj);

    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .clear_color = {0.0F, 0.0F, 0.0F, 0.0F}, .clear_depth = 1.0F});
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_GLOBALS, &globals, sizeof globals);
    nt_text_renderer_set_material(material);
    nt_text_renderer_draw(&(nt_text_style_t){.font = view->font, .size = view->size, .color = 0xFFFFFFFFU}, (const float *)view->model, text);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    const bool read = nt_gfx_read_pixels(rt, 0, 0, RT_W, RT_H, out, RT_BYTES);
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_gfx_destroy_render_target(rt);
    nt_gfx_destroy_texture(color);
    TEST_ASSERT_TRUE(read);
}

static uint8_t alpha_at(const uint8_t *pixels, int x, int y_up) { return pixels[((((size_t)(RT_H - 1 - y_up)) * RT_W) + (size_t)x) * 4U + 3U]; }

/* The 'A' of a 20 px em with its bbox at (30.9, 14.9)..(38.9, 34.9): the pixel columns left of it and the
 * row below it have their centers 0.4 px outside the glyph. unit is screen pixels per world unit. */
static text_view_t ortho_view(float unit, float model_scale) {
    text_view_t v = {.font = s_font, .size = 20.0F / (unit * model_scale)};
    glm_ortho(0.0F, (float)RT_W / unit, 0.0F, (float)RT_H / unit, -1.0F, 1.0F, v.view_proj);
    glm_translate_make(v.model, (vec3){30.9F / unit, 18.9F / unit, 0.0F});
    glm_scale_uni(v.model, model_scale);
    return v;
}

/* A one-metre em four metres away, seen through a real perspective. */
static text_view_t perspective_view(float yaw) {
    text_view_t v = {.font = s_font, .size = 1.0F};
    mat4 proj;
    mat4 view;
    glm_perspective(glm_rad(40.0F), (float)RT_W / (float)RT_H, 0.1F, 100.0F, proj);
    glm_lookat((vec3){0.13F, 0.07F, 4.0F}, (vec3){0.13F, 0.07F, 0.0F}, (vec3){0.0F, 1.0F, 0.0F}, view);
    glm_mat4_mul(proj, view, v.view_proj);
    glm_mat4_identity(v.model);
    glm_rotate_y(v.model, yaw, v.model);
    return v;
}

typedef struct {
    text_view_t view;
    const char *name;
    int tolerance;     /* of 255; perspective pads by the derivative at the corner, not along the way out */
    float extra_reach; /* px past the one allowed: a sheared quad's slanted side adds its lean */
} padding_case_t;

static uint32_t padding_cases(padding_case_t out[10]) {
    uint32_t n = 0;
    out[n++] = (padding_case_t){.view = ortho_view(1.0F, 1.0F), .name = "one unit per pixel", .tolerance = 1};
    out[n++] = (padding_case_t){.view = ortho_view(64.0F, 1.0F), .name = "metres", .tolerance = 1};
    out[n++] = (padding_case_t){.view = ortho_view(1.0F, 0.05F), .name = "model scaled down", .tolerance = 1};
    out[n++] = (padding_case_t){.view = ortho_view(1.0F, 20.0F), .name = "model scaled up", .tolerance = 1};
    text_view_t lean = ortho_view(1.0F, 1.0F);
    glm_rotate_z(lean.model, 0.4F, lean.model);
    glm_scale(lean.model, (vec3){1.5F, 0.4F, 1.0F});
    out[n++] = (padding_case_t){.view = lean, .name = "turned and squeezed", .tolerance = 1};
    text_view_t shear = ortho_view(1.0F, 1.0F);
    shear.model[1][0] = 0.6F; /* x += 0.6 y, the oblique lean */
    out[n++] = (padding_case_t){.view = shear, .name = "sheared", .tolerance = 1, .extra_reach = 0.5F};
    out[n++] = (padding_case_t){.view = perspective_view(0.0F), .name = "perspective", .tolerance = 3};
    out[n++] = (padding_case_t){.view = perspective_view(glm_rad(60.0F)), .name = "perspective, yaw 60", .tolerance = 5};
    out[n++] = (padding_case_t){.view = perspective_view(glm_rad(150.0F)), .name = "seen from behind", .tolerance = 5};
    return n;
}

/* The padding is wide enough: four times as much adds no coverage anywhere. */
void test_padding_cuts_no_coverage(void) {
    const nt_material_t material = make_text_material(false);
    static uint8_t pixels[RT_BYTES];
    static uint8_t generous[RT_BYTES];
    padding_case_t cases[10];
    const uint32_t count = padding_cases(cases);
    for (uint32_t i = 0; i < count; i++) {
        render_text(material, &cases[i].view, "A", 1.0F, pixels);
        render_text(material, &cases[i].view, "A", 4.0F, generous);
        int worst = 0;
        int brightest = 0;
        for (size_t p = 3; p < RT_BYTES; p += 4U) {
            const int lost = (int)generous[p] - (int)pixels[p];
            worst = lost > worst ? lost : worst;
            brightest = generous[p] > brightest ? generous[p] : brightest;
        }
        char message[128];
        (void)snprintf(message, sizeof message, "%s: lost %d of 255", cases[i].name, worst);
        TEST_ASSERT_TRUE_MESSAGE(brightest > 200, cases[i].name);
        TEST_ASSERT_TRUE_MESSAGE(worst <= cases[i].tolerance, message);
    }

    /* The comparison means something: a pixel outside the glyph carries its 0.1 of coverage. */
    const text_view_t view = ortho_view(64.0F, 1.0F);
    render_text(material, &view, "A", 1.0F, pixels);
    TEST_ASSERT_INT_WITHIN(6, 26, alpha_at(pixels, 30, 18)); /* left of the stem */
    TEST_ASSERT_INT_WITHIN(6, 26, alpha_at(pixels, 33, 14)); /* below the base */
}

static uint32_t count_lit(const uint8_t *pixels) {
    uint32_t lit = 0;
    for (size_t p = 3; p < RT_BYTES; p += 4U) {
        lit += pixels[p] != 0U ? 1U : 0U;
    }
    return lit;
}

/* Screen-space box of the unpadded 'A' bbox (0, -0.2)..(0.4, 0.8) em. */
static void glyph_screen_box(const text_view_t *v, float lo[2], float hi[2]) {
    mat4 mvp;
    glm_mat4_mul((vec4 *)v->view_proj, (vec4 *)v->model, mvp);
    const float em = v->size;
    const float corners[4][2] = {{0.0F, -0.2F * em}, {0.4F * em, -0.2F * em}, {0.4F * em, 0.8F * em}, {0.0F, 0.8F * em}};
    lo[0] = lo[1] = 1e9F;
    hi[0] = hi[1] = -1e9F;
    for (int c = 0; c < 4; c++) {
        vec4 clip;
        glm_mat4_mulv(mvp, (vec4){corners[c][0], corners[c][1], 0.0F, 1.0F}, clip);
        const float screen[2] = {((clip[0] / clip[3]) + 1.0F) * 0.5F * (float)RT_W, ((clip[1] / clip[3]) + 1.0F) * 0.5F * (float)RT_H};
        for (int axis = 0; axis < 2; axis++) {
            lo[axis] = fminf(lo[axis], screen[axis]);
            hi[axis] = fmaxf(hi[axis], screen[axis]);
        }
    }
}

/* The padding is no wider than that: the quad stays within a pixel of the glyph's box on screen, and it
 * follows the viewport size the shader is given. */
void test_padding_stays_within_a_pixel(void) {
    const nt_material_t material = make_text_material(true);
    static uint8_t pixels[RT_BYTES];
    static uint8_t generous[RT_BYTES];
    padding_case_t cases[10];
    const uint32_t count = padding_cases(cases);
    for (uint32_t i = 0; i < count; i++) {
        const text_view_t *v = &cases[i].view;
        render_text(material, v, "A", 1.0F, pixels);

        float lo[2];
        float hi[2];
        glyph_screen_box(v, lo, hi);
        uint32_t lit = 0;
        for (int y = 0; y < RT_H; y++) {
            for (int x = 0; x < RT_W; x++) {
                if (alpha_at(pixels, x, y) == 0) {
                    continue;
                }
                lit++;
                const float reach = 1.0F + cases[i].extra_reach;
                const float px = (float)x + 0.5F;
                const float py = (float)y + 0.5F;
                TEST_ASSERT_TRUE_MESSAGE(px > lo[0] - reach && px < hi[0] + reach && py > lo[1] - reach && py < hi[1] + reach, cases[i].name);
            }
        }
        TEST_ASSERT_TRUE_MESSAGE(lit > 20U, cases[i].name);
        render_text(material, v, "A", 4.0F, generous);
        TEST_ASSERT_TRUE_MESSAGE(count_lit(generous) > lit, cases[i].name);
    }
}

/* A panel a tenth of a degree from side-on, in the camera's plane: the glyph is under a pixel wide, and
 * the padding, capped at one em, adds nothing visible. Uncapped it stretches past the camera into a streak. */
void test_side_on_padding_stays_bounded(void) {
    const nt_material_t material = make_text_material(true);
    static uint8_t pixels[RT_BYTES];
    text_view_t view = perspective_view(0.0F);
    glm_translate_make(view.model, (vec3){0.13F, 0.0F, 0.0F});
    glm_rotate_y(view.model, glm_rad(89.9F), view.model);
    render_text(material, &view, "A", 1.0F, pixels);
    TEST_ASSERT_TRUE(count_lit(pixels) < 16U);
}

/* A glyph 4 px wide at 1e-4 world units per em: its x axis is below the smallest FP16 normal and flushes to
 * zero. It loses its padding, never its shape: every pixel the glyph fills at 1 px per unit stays filled. */
void test_flushed_axis_keeps_the_glyph_shape(void) {
    const nt_material_t material = make_text_material(false);
    static uint8_t reference[RT_BYTES];
    static uint8_t tiny[RT_BYTES];
    text_view_t view = ortho_view(1.0F, 1.0F);
    glm_scale(view.model, (vec3){0.5F, 1.0F, 1.0F});
    render_text(material, &view, "A", 1.0F, reference);
    view = ortho_view(2.0e5F, 1.0F);
    glm_scale(view.model, (vec3){0.5F, 1.0F, 1.0F});
    render_text(material, &view, "A", 1.0F, tiny);
    uint32_t filled = 0;
    for (size_t p = 3; p < RT_BYTES; p += 4U) {
        if (reference[p] == 255U) {
            filled++;
            TEST_ASSERT_TRUE(tiny[p] >= 250U);
        } else if (reference[p] == 0U) {
            TEST_ASSERT_EQUAL_UINT8(0U, tiny[p]);
        }
    }
    TEST_ASSERT_TRUE(filled > 10U);
}

/* Alpha of text at world (x, y) with 8 px per font unit. */
static uint8_t alpha_near(nt_material_t material, nt_font_t font, const char *text, float x, float y) {
    text_view_t view = {.font = font, .size = 4102.0F};
    const float half_w = (float)RT_W / 16.0F;
    const float half_h = (float)RT_H / 16.0F;
    glm_mat4_identity(view.model);
    glm_ortho(x - half_w, x + half_w, y - half_h, y + half_h, -1.0F, 1.0F, view.view_proj);
    static uint8_t pixels[RT_BYTES];
    render_text(material, &view, text, 1.0F, pixels);
    return alpha_at(pixels, RT_W / 2, RT_H / 2);
}

/* FP16 rounds the box's 2051 and -2051 to 2052 and -2052, past the bbox: the quad must still reach them. */
void test_padding_covers_fp16_rounded_controls(void) {
    struct {
        NtFontAssetHeader header;
        NtFontGlyphEntry glyph;
        uint8_t contour[24];
    } blob = {
        .header = {.magic = NT_FONT_MAGIC, .version = NT_FONT_VERSION, .glyph_count = 1, .units_per_em = 4102, .ascent = 2051, .descent = -2051},
        .glyph = {.codepoint = 'A', .advance = 2051, .bbox_y0 = -2051, .bbox_x1 = 2051, .bbox_y1 = 2051, .curve_count = 4},
        /* One contour, four on-curve points: (0,-2051) up 4102, right 2051, down 4102. */
        .contour = {1, 0, 4, 0, 0x0F, 0, 0, 0, 0xFD, 0xF7, 0, NT_FONT_DELTA_SENTINEL, 0x06, 0x10, NT_FONT_DELTA_SENTINEL, 0x03, 0x08, 0, 0, NT_FONT_DELTA_SENTINEL, 0xFA, 0xEF},
    };
    blob.glyph.data_offset = (uint32_t)offsetof(__typeof__(blob), contour);
    nt_font_t font = nt_font_create();
    nt_font_fill(font, (const uint8_t *)&blob, sizeof blob);

    const nt_material_t material = make_text_material(false);
    TEST_ASSERT_EQUAL_UINT8(255U, alpha_near(material, font, "A", 1000.0F, 2050.5F));  /* inside the bbox */
    TEST_ASSERT_EQUAL_UINT8(255U, alpha_near(material, font, "A", 1000.0F, 2051.5F));  /* past its top */
    TEST_ASSERT_EQUAL_UINT8(255U, alpha_near(material, font, "A", 2051.5F, 0.0F));     /* past its right */
    TEST_ASSERT_EQUAL_UINT8(255U, alpha_near(material, font, "A", 1000.0F, -2051.5F)); /* past its bottom */
    TEST_ASSERT_EQUAL_UINT8(0U, alpha_near(material, font, "A", 1000.0F, 2053.0F));
    TEST_ASSERT_EQUAL_UINT8(0U, alpha_near(material, font, "A", 2053.0F, 0.0F));
    /* A missing glyph has no row: the shader fills its box. */
    TEST_ASSERT_EQUAL_UINT8(255U, alpha_near(material, font, "Z", 1000.0F, 0.0F));
    TEST_ASSERT_EQUAL_UINT8(0U, alpha_near(material, font, "Z", 2053.0F, 0.0F));

    nt_font_destroy(font);
}

int main(void) {
    /* One hidden window and GL context serve every test; setUp/tearDown reset only engine state. */
    if (!glfwInit()) {
        return 1;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window = (nt_window_t){.max_dpr = 1.0F, .resizable = false, .width = FB_SIZE, .height = FB_SIZE};
    nt_window_init();
    UNITY_BEGIN();
    RUN_TEST(test_cold_glyph_misses_draw_in_their_first_frame);
    RUN_TEST(test_padding_cuts_no_coverage);
    RUN_TEST(test_padding_stays_within_a_pixel);
    RUN_TEST(test_side_on_padding_stays_bounded);
    RUN_TEST(test_padding_covers_fp16_rounded_controls);
    RUN_TEST(test_flushed_axis_keeps_the_glyph_shape);
    int failures = UNITY_END();
    nt_window_shutdown();
    return failures;
}
