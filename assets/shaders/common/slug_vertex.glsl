#pragma once

// Text vertex inputs of nt_text_renderer and the varyings common/slug_coverage.glsl reads.
// Four vertices per glyph quad, BL BR TR TL; every quad starts at a multiple of 4, so gl_VertexID & 3 is the corner.
// a_glyph_data and a_glyph_bounds hold exact integers; a_color is normalized.
layout(location = 0) in highp vec3 a_position;     // corner of the glyph's bounding box, world space
layout(location = 1) in highp vec4 a_axes0;        // x axis xyz, y axis x: world offset of SLUG_AXIS_UNITS font units
layout(location = 2) in highp vec2 a_glyph_data;   // band_row, band_count
layout(location = 3) in highp vec4 a_glyph_bounds; // bbox x0, y0, x1, y1 in em
layout(location = 4) in vec4 a_color;
layout(location = 5) in highp vec2 a_axes1; // y axis yz

out highp vec2 v_texcoord;
flat out highp uvec2 v_glyph;
flat out highp vec4 v_band_transform; // bbox x0, y0, band_count / width, band_count / height
out mediump vec4 v_color;

const highp float SLUG_AXIS_UNITS = 1024.0; // nt_text_renderer.c TEXT_AXIS_UNITS

// Clip position of the vertex, moved out so the quad covers the half pixel of falloff SlugCoverage()
// draws outside the outline. viewport_px: size in physical pixels of the viewport the text is drawn into.
vec4 SlugVertex(mat4 clip_from_world, vec2 viewport_px) {
    vec4 c = clip_from_world * vec4(a_position, 1.0);
    vec4 cx = clip_from_world * vec4(a_axes0.xyz, 0.0);
    vec4 cy = clip_from_world * vec4(a_axes0.w, a_axes1, 0.0);

    // Screen pixels per axis, times 2 w^2: no division by w, so a corner behind the camera stays finite.
    vec2 jx = (cx.xy * c.w - c.xy * cx.w) * viewport_px;
    vec2 jy = (cy.xy * c.w - c.xy * cy.w) * viewport_px;
    float det = abs(jx.x * jy.y - jx.y * jy.x);
    // 0.5 * fwidth(v_texcoord) in axis lengths; the cap keeps a side-on glyph finite. With no area (an axis
    // flushed by FP16, a decoration quad) the glyph stays unpadded rather than stretched inside its quad.
    vec2 pad = det > 0.0 ? min(c.w * c.w * vec2(abs(jy.x) + abs(jy.y), abs(jx.x) + abs(jx.y)) / det, vec2(1.0)) : vec2(0.0);
    // FP16 rounding moves curve points past the bbox by at most maxabs / 2048.
    pad += max(abs(a_glyph_bounds.xy), abs(a_glyph_bounds.zw)) / (2048.0 * SLUG_AXIS_UNITS);

    int corner = gl_VertexID & 3;
    bvec2 high = bvec2(corner == 1 || corner == 2, corner >= 2);
    vec2 offset = mix(-pad, pad, high);

    v_texcoord = mix(a_glyph_bounds.xy, a_glyph_bounds.zw, high) + offset * SLUG_AXIS_UNITS;
    v_glyph = uvec2(a_glyph_data);
    // Divide per vertex so the fragment shader picks a band without dividing.
    v_band_transform = vec4(a_glyph_bounds.xy, a_glyph_data.yy / (a_glyph_bounds.zw - a_glyph_bounds.xy));
    v_color = a_color;
    return c + cx * offset.x + cy * offset.y;
}
