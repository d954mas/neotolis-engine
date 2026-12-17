precision highp float;
precision highp int;

#include "common/globals.glsl"
#include "common/slug_vertex.glsl"

void main() {
    gl_Position = SlugVertex(view_proj, resolution.xy);
}
