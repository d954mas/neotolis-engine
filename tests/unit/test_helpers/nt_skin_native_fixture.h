#ifndef NT_SKIN_NATIVE_FIXTURE_H
#define NT_SKIN_NATIVE_FIXTURE_H

#include <stdbool.h>
#include <stdint.h>

#include "graphics/nt_gfx.h"

/* Shared shader-fixture loader and 4-vertex quad mesh builder for native OpenGL
 * skinning tests (test_skinned_mesh_renderer_native, test_skeletal_bank_native). */

enum { NT_SKIN_NATIVE_VERTEX_COUNT = 4 };

typedef struct {
    float position[3];
    float normal[3];
    float tangent[4];
    uint8_t joints[4];
    uint8_t weights[4];
} nt_skin_native_vertex_t;

_Static_assert(sizeof(nt_skin_native_vertex_t) == 48, "native skin fixture vertex must stay tightly packed");

/* Loads and expands the skinned vertex shader (inlining common/skin.glsl and
 * nt/locations.glsl), reference vertex shader, and shared fragment shader.
 * On success caller frees all three strings; on failure all outputs are NULL. */
bool nt_skin_native_load_sources(char **out_skin_vs, char **out_ref_vs, char **out_fs);

/* Activates a 4-vertex 2-triangle quad mesh with POSITION/NORMAL/TANGENT/JOINTS/WEIGHTS. */
nt_mesh_t nt_skin_native_make_mesh(const nt_skin_native_vertex_t vertices[NT_SKIN_NATIVE_VERTEX_COUNT]);

#endif /* NT_SKIN_NATIVE_FIXTURE_H */
