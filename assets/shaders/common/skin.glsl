#pragma once

precision highp float;
precision highp int;

#include "nt/locations.glsl"
layout(location = NT_LOC_JOINTS) in vec4 a_joints;
layout(location = NT_LOC_WEIGHTS) in vec4 a_weights;
layout(location = NT_INST_LOC_WORLD_ROW0) in vec4 a_world_row0;
layout(location = NT_INST_LOC_WORLD_ROW1) in vec4 a_world_row1;
layout(location = NT_INST_LOC_WORLD_ROW2) in vec4 a_world_row2;
layout(location = NT_INST_LOC_COLOR) in vec4 a_color;
layout(location = NT_INST_LOC_SKIN_FRAMES) in vec4 a_skin_frames;
layout(location = NT_INST_LOC_SKIN_ALPHA) in float a_skin_alpha;

uniform highp sampler2D u_skin_matrices;

const float NT_SKIN_VECTOR_EPSILON = 1e-12;
const float NT_SKIN_VECTOR_BIG = 1e30;

void nt_skin_accum_frame(ivec4 jx, ivec2 origin, vec4 w, inout vec4 r0, inout vec4 r1, inout vec4 r2) {
    int x0 = origin.x + jx.x;
    r0 += w.x * texelFetch(u_skin_matrices, ivec2(x0, origin.y), 0);
    r1 += w.x * texelFetch(u_skin_matrices, ivec2(x0 + 1, origin.y), 0);
    r2 += w.x * texelFetch(u_skin_matrices, ivec2(x0 + 2, origin.y), 0);
    int x1 = origin.x + jx.y;
    r0 += w.y * texelFetch(u_skin_matrices, ivec2(x1, origin.y), 0);
    r1 += w.y * texelFetch(u_skin_matrices, ivec2(x1 + 1, origin.y), 0);
    r2 += w.y * texelFetch(u_skin_matrices, ivec2(x1 + 2, origin.y), 0);
    int x2 = origin.x + jx.z;
    r0 += w.z * texelFetch(u_skin_matrices, ivec2(x2, origin.y), 0);
    r1 += w.z * texelFetch(u_skin_matrices, ivec2(x2 + 1, origin.y), 0);
    r2 += w.z * texelFetch(u_skin_matrices, ivec2(x2 + 2, origin.y), 0);
    int x3 = origin.x + jx.w;
    r0 += w.w * texelFetch(u_skin_matrices, ivec2(x3, origin.y), 0);
    r1 += w.w * texelFetch(u_skin_matrices, ivec2(x3 + 1, origin.y), 0);
    r2 += w.w * texelFetch(u_skin_matrices, ivec2(x3 + 2, origin.y), 0);
}

mat4x3 nt_skin_blended_matrix() {
    ivec4 jx = ivec4(a_joints + 0.5) * 3;
    vec4 r0 = vec4(0.0);
    vec4 r1 = vec4(0.0);
    vec4 r2 = vec4(0.0);
    nt_skin_accum_frame(jx, ivec2(a_skin_frames.xy), a_weights, r0, r1, r2);
    if (a_skin_alpha != 0.0) {
        r0 *= (1.0 - a_skin_alpha);
        r1 *= (1.0 - a_skin_alpha);
        r2 *= (1.0 - a_skin_alpha);
        nt_skin_accum_frame(jx, ivec2(a_skin_frames.zw), a_weights * a_skin_alpha, r0, r1, r2);
    }
    return mat4x3(
        vec3(r0.x, r1.x, r2.x),
        vec3(r0.y, r1.y, r2.y),
        vec3(r0.z, r1.z, r2.z),
        vec3(r0.w, r1.w, r2.w)
    );
}

mat3 nt_skin_linear(mat4x3 transform) {
    return mat3(transform[0], transform[1], transform[2]);
}

vec3 nt_skin_transform_position(mat4x3 skin, vec3 position) {
    return skin * vec4(position, 1.0);
}

vec3 nt_skin_safe_normalize(vec3 value, vec3 fallback) {
    float len2 = dot(value, value);
    if (len2 > NT_SKIN_VECTOR_EPSILON && len2 < NT_SKIN_VECTOR_BIG) {
        return value * inversesqrt(len2);
    }
    return fallback;
}

vec3 nt_skin_transform_normal(mat4x3 skin, mat3 world, vec3 normal) {
    return nt_skin_safe_normalize(world * nt_skin_linear(skin) * normal, vec3(0.0, 1.0, 0.0));
}

vec3 nt_skin_orthogonal_fallback(vec3 normal) {
    vec3 axis = abs(normal.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    return nt_skin_safe_normalize(cross(axis, normal), vec3(0.0, 0.0, 1.0));
}

vec3 nt_skin_transform_tangent(mat4x3 skin, mat3 world, vec3 tangent, vec3 final_normal) {
    vec3 transformed = world * nt_skin_linear(skin) * tangent;
    vec3 orthogonal = transformed - final_normal * dot(final_normal, transformed);
    return nt_skin_safe_normalize(orthogonal, nt_skin_orthogonal_fallback(final_normal));
}
