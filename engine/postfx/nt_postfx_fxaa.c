#include "postfx/nt_postfx_fxaa.h"

#include "core/nt_assert.h"

#include <string.h>

/* Attribute-less fullscreen triangle: vertices 0, 1, 2 cover uv (0,0), (2,0), (0,2). */
static const char *s_fxaa_vs_src = "precision highp float;\n"
                                   "out highp vec2 v_uv;\n"
                                   "void main() {\n"
                                   "    v_uv = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                                   "    gl_Position = vec4(v_uv * 2.0 - 1.0, 0.0, 1.0);\n"
                                   "}\n";

/* FXAA 3.11 quality (search steps of preset 12) on display-encoded color.
 * highp throughout: search distances are differences of nearby UVs, which fp16 loses past ~1024 texels.
 * textureLod, not texture: taps sit in non-uniform control flow, where implicit derivatives are undefined. */
static const char *s_fxaa_fs_src = "precision highp float;\n"
                                   "uniform mediump sampler2D u_source;\n"
                                   "in highp vec2 v_uv;\n"
                                   "out vec4 frag_color;\n"
                                   "const float EDGE_THRESHOLD = 0.125;\n"
                                   "const float EDGE_THRESHOLD_MIN = 0.0312;\n"
                                   "const float SUBPIXEL = 0.75;\n"
                                   "vec4 tap(vec2 uv) { return textureLod(u_source, uv, 0.0); }\n"
                                   "float luma(vec4 c) { return dot(c.rgb, vec3(0.299, 0.587, 0.114)); }\n"
                                   "void main() {\n"
                                   "    vec2 texel = 1.0 / vec2(textureSize(u_source, 0));\n"
                                   "    vec4 center = tap(v_uv);\n"
                                   "    float l_m = luma(center);\n"
                                   "    float l_n = luma(tap(v_uv + vec2(0.0, texel.y)));\n"
                                   "    float l_s = luma(tap(v_uv - vec2(0.0, texel.y)));\n"
                                   "    float l_e = luma(tap(v_uv + vec2(texel.x, 0.0)));\n"
                                   "    float l_w = luma(tap(v_uv - vec2(texel.x, 0.0)));\n"
                                   "    float l_min = min(l_m, min(min(l_n, l_s), min(l_e, l_w)));\n"
                                   "    float l_max = max(l_m, max(max(l_n, l_s), max(l_e, l_w)));\n"
                                   "    float range = l_max - l_min;\n"
                                   "    if (range < max(EDGE_THRESHOLD_MIN, l_max * EDGE_THRESHOLD)) {\n"
                                   "        frag_color = center;\n"
                                   "        return;\n"
                                   "    }\n"
                                   "    float l_nw = luma(tap(v_uv + vec2(-texel.x, texel.y)));\n"
                                   "    float l_ne = luma(tap(v_uv + texel));\n"
                                   "    float l_sw = luma(tap(v_uv - texel));\n"
                                   "    float l_se = luma(tap(v_uv + vec2(texel.x, -texel.y)));\n"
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
                                   "    const float steps[5] = float[5](1.0, 1.5, 2.0, 4.0, 12.0);\n"
                                   "    vec2 uv_a = uv_edge - along;\n"
                                   "    vec2 uv_b = uv_edge + along;\n"
                                   "    float end_a = luma(tap(uv_a)) - l_local;\n"
                                   "    float end_b = luma(tap(uv_b)) - l_local;\n"
                                   "    bool done_a = abs(end_a) >= grad_scaled;\n"
                                   "    bool done_b = abs(end_b) >= grad_scaled;\n"
                                   "    for (int i = 1; i < 5; i++) {\n"
                                   "        if (done_a && done_b) { break; }\n"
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
    nt_shader_t fs;
    nt_program_t program;
    nt_pipeline_t pipeline;
    nt_vertex_input_t vertex_input;
    nt_sampler_t sampler;
    nt_hash32_t u_source;
    bool initialized;
} s_fxaa;

static void destroy_gpu_resources(void) {
    nt_gfx_destroy_vertex_input(s_fxaa.vertex_input);
    nt_gfx_destroy_program(s_fxaa.program);
    nt_gfx_destroy_shader(s_fxaa.fs);
    nt_gfx_destroy_shader(s_fxaa.vs);
    s_fxaa.vertex_input = NT_VERTEX_INPUT_INVALID;
    s_fxaa.pipeline = (nt_pipeline_t){0};
    s_fxaa.program = NT_PROGRAM_INVALID;
    s_fxaa.fs = (nt_shader_t){0};
    s_fxaa.vs = (nt_shader_t){0};
}

/* Straight line: a loss met on the way latches in gfx, and every later create returns 0. */
static void make_gpu_resources(void) {
    /* The taps sit between texels on purpose (edge search, final blend), so the sampler is LINEAR. */
    s_fxaa.sampler = nt_gfx_make_sampler(
        &(nt_sampler_desc_t){.min_filter = NT_FILTER_LINEAR, .mag_filter = NT_FILTER_LINEAR, .wrap_u = NT_WRAP_CLAMP_TO_EDGE, .wrap_v = NT_WRAP_CLAMP_TO_EDGE, .label = "postfx_fxaa_sampler"});
    s_fxaa.vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = s_fxaa_vs_src, .label = "postfx_fxaa_vs"});
    s_fxaa.fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = s_fxaa_fs_src, .label = "postfx_fxaa_fs"});
    s_fxaa.program = nt_gfx_make_program(s_fxaa.vs, s_fxaa.fs, "postfx/fxaa");
    s_fxaa.pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_fxaa.program, .depth_func = NT_DEPTH_ALWAYS});
    s_fxaa.vertex_input = nt_gfx_make_vertex_input(&(nt_vertex_input_desc_t){.label = "postfx_fxaa_vi"});
}

void nt_postfx_fxaa_init(void) {
    NT_ASSERT(!s_fxaa.initialized && "nt_postfx_fxaa_init: already initialized");
    memset(&s_fxaa, 0, sizeof(s_fxaa));
    s_fxaa.u_source = nt_hash32_str("u_source");
    make_gpu_resources();
    s_fxaa.initialized = true;
}

void nt_postfx_fxaa_shutdown(void) {
    destroy_gpu_resources();
    memset(&s_fxaa, 0, sizeof(s_fxaa));
}

void nt_postfx_fxaa_restore_gpu(void) {
    /* Games may include inactive modules in their recovery sequence. */
    if (!s_fxaa.initialized) {
        return;
    }
    destroy_gpu_resources();
    make_gpu_resources();
}

bool nt_postfx_fxaa_draw(nt_texture_t source) {
    NT_ASSERT(s_fxaa.initialized && "nt_postfx_fxaa_draw: module is not initialized");
    /* A lost context leaves this module's and the caller's GPU objects unusable; nothing would draw. */
    if (g_nt_gfx.context_lost) {
        return false;
    }
    NT_ASSERT(nt_gfx_texture_ready(source) && "nt_postfx_fxaa_draw: source texture is not ready");
    NT_ASSERT(nt_texture_format_is_sampled_color(nt_gfx_texture_format(source)) && "nt_postfx_fxaa_draw: source must use a sampler2D color format");
    if (!nt_gfx_program_ready(s_fxaa.program)) {
        return false;
    }
    nt_gfx_bind_pipeline(s_fxaa.pipeline);
    nt_gfx_bind_vertex_input(s_fxaa.vertex_input);
    const nt_gfx_texture_binding_t binding = {.name = s_fxaa.u_source, .texture = source, .sampler = s_fxaa.sampler};
    nt_gfx_apply_texture_bindings(&binding, 1);
    nt_gfx_draw(0, 3);
    return true;
}
