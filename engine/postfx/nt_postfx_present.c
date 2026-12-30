#include "postfx/nt_postfx_present.h"

#include "core/nt_assert.h"

#include <string.h>

/* Attribute-less fullscreen triangle: vertices 0, 1, 2 cover uv (0,0), (2,0), (0,2). */
static const char *s_vs_src = "out highp vec2 v_uv;\n"
                              "void main() {\n"
                              "    v_uv = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                              "    gl_Position = vec4(v_uv * 2.0 - 1.0, 0.0, 1.0);\n"
                              "}\n";

static const char *s_copy_fs_src = "precision mediump float;\n"
                                   "uniform mediump sampler2D u_source;\n"
                                   "in highp vec2 v_uv;\n"
                                   "out vec4 frag_color;\n"
                                   "void main() { frag_color = texture(u_source, v_uv); }\n";

/* FXAA 3.11 quality, preset 12, on display-encoded color.
 * highp UV math: search distances are differences of nearby UVs, which fp16 loses past ~1024 texels.
 * textureLod, not texture: taps sit in non-uniform control flow, where implicit derivatives are undefined.
 * The 3x3 neighbours use constant texel offsets, which the texture instruction carries for free. */
static const char *s_fxaa_fs_src = "precision highp float;\n"
                                   "uniform mediump sampler2D u_source;\n"
                                   "in highp vec2 v_uv;\n"
                                   "out vec4 frag_color;\n"
                                   "const float EDGE_THRESHOLD = 0.125;\n"
                                   "const float EDGE_THRESHOLD_MIN = 0.0312;\n"
                                   "const float SUBPIXEL = 0.75;\n"
                                   "vec4 tap(vec2 uv) { return textureLod(u_source, uv, 0.0); }\n"
                                   "float luma(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)); }\n"
                                   "#define LUMA_AT(x, y) luma(textureLodOffset(u_source, v_uv, 0.0, ivec2(x, y)))\n"
                                   "void main() {\n"
                                   "    vec4 center = tap(v_uv);\n"
                                   "    float l_m = luma(center);\n"
                                   "    float l_n = LUMA_AT(0, 1);\n"
                                   "    float l_s = LUMA_AT(0, -1);\n"
                                   "    float l_e = LUMA_AT(1, 0);\n"
                                   "    float l_w = LUMA_AT(-1, 0);\n"
                                   "    float l_min = min(l_m, min(min(l_n, l_s), min(l_e, l_w)));\n"
                                   "    float l_max = max(l_m, max(max(l_n, l_s), max(l_e, l_w)));\n"
                                   "    float range = l_max - l_min;\n"
                                   "    if (range < max(EDGE_THRESHOLD_MIN, l_max * EDGE_THRESHOLD)) {\n"
                                   "        frag_color = center;\n"
                                   "        return;\n"
                                   "    }\n"
                                   "    vec2 texel = 1.0 / vec2(textureSize(u_source, 0));\n"
                                   "    float l_nw = LUMA_AT(-1, 1);\n"
                                   "    float l_ne = LUMA_AT(1, 1);\n"
                                   "    float l_sw = LUMA_AT(-1, -1);\n"
                                   "    float l_se = LUMA_AT(1, -1);\n"
                                   "    float l_ns = l_n + l_s;\n"
                                   "    float l_ew = l_e + l_w;\n"
                                   "    float l_left = l_nw + l_sw;\n"
                                   "    float l_right = l_ne + l_se;\n"
                                   "    float l_top = l_nw + l_ne;\n"
                                   "    float l_bottom = l_sw + l_se;\n"
                                   /* A horizontal edge has the larger change along y, so the step across it is vertical. */
                                   "    float edge_h = abs(l_left - 2.0 * l_w) + 2.0 * abs(l_ns - 2.0 * l_m) + abs(l_right - 2.0 * l_e);\n"
                                   "    float edge_v = abs(l_top - 2.0 * l_n) + 2.0 * abs(l_ew - 2.0 * l_m) + abs(l_bottom - 2.0 * l_s);\n"
                                   "    bool horizontal = edge_h >= edge_v;\n"
                                   "    float l_neg = horizontal ? l_s : l_w;\n"
                                   "    float l_pos = horizontal ? l_n : l_e;\n"
                                   "    float grad_neg = abs(l_neg - l_m);\n"
                                   "    float grad_pos = abs(l_pos - l_m);\n"
                                   "    float step_len = horizontal ? texel.y : texel.x;\n"
                                   "    float l_local;\n"
                                   "    if (grad_neg >= grad_pos) {\n"
                                   "        step_len = -step_len;\n"
                                   "        l_local = 0.5 * (l_neg + l_m);\n"
                                   "    } else {\n"
                                   "        l_local = 0.5 * (l_pos + l_m);\n"
                                   "    }\n"
                                   "    float grad_scaled = 0.25 * max(grad_neg, grad_pos);\n"
                                   /* Walk both ways along the edge, half a texel across it, until the luma leaves the edge. */
                                   "    vec2 uv_edge = v_uv;\n"
                                   "    if (horizontal) { uv_edge.y += 0.5 * step_len; } else { uv_edge.x += 0.5 * step_len; }\n"
                                   "    vec2 along = horizontal ? vec2(texel.x, 0.0) : vec2(0.0, texel.y);\n"
                                   "    const float steps[4] = float[4](1.0, 1.5, 2.0, 4.0);\n"
                                   "    vec2 uv_a = uv_edge;\n"
                                   "    vec2 uv_b = uv_edge;\n"
                                   "    float end_a = 0.0;\n"
                                   "    float end_b = 0.0;\n"
                                   "    bool done_a = false;\n"
                                   "    bool done_b = false;\n"
                                   "    for (int i = 0; i < 4; i++) {\n"
                                   "        if (!done_a) {\n"
                                   "            uv_a -= along * steps[i];\n"
                                   "            end_a = luma(tap(uv_a)) - l_local;\n"
                                   "            done_a = abs(end_a) >= grad_scaled;\n"
                                   "        }\n"
                                   "        if (!done_b) {\n"
                                   "            uv_b += along * steps[i];\n"
                                   "            end_b = luma(tap(uv_b)) - l_local;\n"
                                   "            done_b = abs(end_b) >= grad_scaled;\n"
                                   "        }\n"
                                   "    }\n"
                                   /* Preset 12 takes its last step of 12 texels without a tap: the edge is assumed to go on. */
                                   "    if (!done_a) { uv_a -= along * 12.0; }\n"
                                   "    if (!done_b) { uv_b += along * 12.0; }\n"
                                   "    float dist_a = horizontal ? (v_uv.x - uv_a.x) : (v_uv.y - uv_a.y);\n"
                                   "    float dist_b = horizontal ? (uv_b.x - v_uv.x) : (uv_b.y - v_uv.y);\n"
                                   "    bool nearer_a = dist_a < dist_b;\n"
                                   "    float pixel_offset = 0.5 - min(dist_a, dist_b) / (dist_a + dist_b);\n"
                                   /* Blend only when the nearer end bends the same way the center differs from the edge. */
                                   "    bool good_span = ((nearer_a ? end_a : end_b) < 0.0) != (l_m < l_local);\n"
                                   "    float edge_offset = good_span ? pixel_offset : 0.0;\n"
                                   "    float l_avg = (2.0 * (l_ns + l_ew) + l_left + l_right) / 12.0;\n"
                                   "    float sub = clamp(abs(l_avg - l_m) / range, 0.0, 1.0);\n"
                                   "    sub = (-2.0 * sub + 3.0) * sub * sub;\n"
                                   "    float offset = max(edge_offset, sub * sub * SUBPIXEL);\n"
                                   "    vec2 uv_out = v_uv;\n"
                                   "    if (horizontal) { uv_out.y += offset * step_len; } else { uv_out.x += offset * step_len; }\n"
                                   "    frag_color = tap(uv_out);\n"
                                   "}\n";

static struct {
    nt_shader_t vs;
    nt_shader_t copy_fs;
    nt_shader_t fxaa_fs;
    nt_program_t copy;
    nt_program_t fxaa;
    nt_pipeline_t copy_pipeline;
    nt_pipeline_t fxaa_pipeline;
    nt_vertex_input_t vertex_input;
    nt_sampler_t sampler;
    nt_hash32_t u_source;
    bool initialized;
} s_present;

static void destroy_gpu_resources(void) {
    nt_gfx_destroy_vertex_input(s_present.vertex_input);
    nt_gfx_destroy_shader(s_present.vs);
    nt_gfx_destroy_shader(s_present.copy_fs);
    nt_gfx_destroy_shader(s_present.fxaa_fs);
}

/* Straight line: a loss met on the way latches in gfx, and every later create returns 0. */
static void make_gpu_resources(void) {
    /* FXAA taps between texels on purpose (edge search, final blend), whatever the source's filter. */
    s_present.sampler = nt_gfx_make_sampler(
        &(nt_sampler_desc_t){.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR, .wrap_u = NT_WRAP_CLAMP_TO_EDGE, .wrap_v = NT_WRAP_CLAMP_TO_EDGE, .label = "postfx_present_sampler"});
    s_present.vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = s_vs_src, .label = "postfx_present_vs"});
    s_present.copy_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = s_copy_fs_src, .label = "postfx_copy_fs"});
    s_present.fxaa_fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = s_fxaa_fs_src, .label = "postfx_fxaa_fs"});
    s_present.copy = nt_gfx_make_program(s_present.vs, s_present.copy_fs, "postfx/copy");
    s_present.fxaa = nt_gfx_make_program(s_present.vs, s_present.fxaa_fs, "postfx/fxaa");
    s_present.copy_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_present.copy});
    s_present.fxaa_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_present.fxaa});
    s_present.vertex_input = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){.label = "postfx_present_vi"});
}

void nt_postfx_present_init(void) {
    NT_ASSERT(!s_present.initialized && "nt_postfx_present_init: already initialized");
    s_present.u_source = nt_hash32_str("u_source");
    make_gpu_resources();
    s_present.initialized = true;
}

void nt_postfx_present_shutdown(void) {
    destroy_gpu_resources();
    memset(&s_present, 0, sizeof(s_present));
}

void nt_postfx_present_restore_gpu(void) {
    /* Games may include inactive modules in their recovery sequence. */
    if (!s_present.initialized) {
        return;
    }
    destroy_gpu_resources();
    make_gpu_resources();
}

static void draw(nt_program_t program, nt_pipeline_t pipeline, nt_texture_t source, nt_sampler_t sampler) {
    NT_ASSERT(s_present.initialized && "nt_postfx_present: module is not initialized");
    /* A lost context leaves this module's and the caller's GPU objects unusable; nothing would draw. */
    if (g_nt_gfx.context_lost) {
        return;
    }
    NT_ASSERT(nt_gfx_texture_ready(source) && "nt_postfx_present: source texture is not ready");
    NT_ASSERT(nt_texture_format_is_sampled_color(nt_gfx_texture_format(source)) && "nt_postfx_present: source must use a sampler2D color format");
    if (!nt_gfx_program_ready(program)) {
        return;
    }
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_vertex_input(s_present.vertex_input);
    const nt_gfx_texture_binding_t binding = {.name = s_present.u_source, .texture = source, .sampler = sampler};
    nt_gfx_apply_texture_bindings(&binding, 1);
    nt_gfx_draw(0, 3);
}

void nt_postfx_present_copy(nt_texture_t source) { draw(s_present.copy, s_present.copy_pipeline, source, NT_SAMPLER_DEFAULT); }

void nt_postfx_present_fxaa(nt_texture_t source) {
    if (nt_gfx_program_ready(s_present.fxaa)) {
        draw(s_present.fxaa, s_present.fxaa_pipeline, source, s_present.sampler);
    } else {
        nt_postfx_present_copy(source);
    }
}
