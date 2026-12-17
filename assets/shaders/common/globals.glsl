#pragma once

layout(std140) uniform Globals {
    mat4 view_proj;
    mat4 view;
    mat4 proj;
    vec4 camera_pos;
    vec4 time;
    vec4 resolution; // xy: physical pixels of the viewport drawn into, zw: 1 / xy
    vec4 near_far;
};
