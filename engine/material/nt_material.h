#ifndef NT_MATERIAL_H
#define NT_MATERIAL_H

#include "core/nt_types.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "render/nt_render_defs.h"
#include "resource/nt_resource.h"

/* ---- Compile-time limits ---- */

#define NT_MATERIAL_MAX_TEXTURES 4
/* Bytes of a material's `Material` uniform block (16 vec4). */
#define NT_MATERIAL_MAX_PARAM_BYTES 256
#define NT_MATERIAL_MAX_ATTR_MAP 8

/* ---- Handle type ---- */

typedef struct {
    uint32_t id;
} nt_material_t;

#define NT_MATERIAL_INVALID ((nt_material_t){0})

/* ---- Cull mode enum ---- */

typedef enum {
    NT_CULL_NONE = 0,
    NT_CULL_BACK,
    NT_CULL_FRONT,
} nt_cull_mode_t;

/* ---- Descriptor sub-types ---- */

typedef struct {
    const char *name;       /* required sampler uniform name; hashed at create, not retained */
    nt_resource_t resource; /* declared NT_ASSET_TEXTURE name (asserted), read at each nt_material_apply; the placeholder stands in while it is empty */
    nt_sampler_t sampler;   /* override; .id==0 = use texture's asset-baked default */
} nt_material_texture_desc_t;

typedef struct {
    const char *stream_name;
    uint8_t location;
    float default_value[4]; /* read only when the desc sets has_attr_defaults */
} nt_material_attr_desc_t;

/* ---- Creation descriptor ---- */

typedef struct {
    /* Declared NT_ASSET_SHADER_CODE names, both required (asserted). gfx makes one program per pair of shaders,
     * so materials with the same pair share it. */
    nt_resource_t vertex_shader;
    nt_resource_t fragment_shader;
    /* The material's own samplers; a renderer supplies its textures (atlas page, font, skin)
     * per draw through nt_material_apply. */
    nt_material_texture_desc_t textures[NT_MATERIAL_MAX_TEXTURES];
    uint8_t texture_count;
    /* Bytes of the program's `Material` uniform block, copied at create: a C struct mirroring
     * the std140 block (vec4/ivec4/uvec4/mat4 members). params_size is 0 (no params, NULL
     * params) or a multiple of 16 up to NT_MATERIAL_MAX_PARAM_BYTES. */
    const void *params;
    uint16_t params_size;
    /* Sprite path only: a mesh feeds every stream at its pack location, so the mesh renderer
     * assert that a mesh material has none. */
    nt_material_attr_desc_t attr_map[NT_MATERIAL_MAX_ATTR_MAP];
    uint8_t attr_map_count;
    /* Sprite renderer: an emit without its own custom block bakes these instead of asserting. */
    bool has_attr_defaults;
    bool depth_test;
    bool depth_write;
    nt_depth_func_t depth_func;
    nt_blend_state_t blend;
    nt_cull_mode_t cull_mode;
    const char *label; /* optional debug name, also of a program this material makes first; static storage */
} nt_material_create_desc_t;

/* ---- Init descriptor ---- */

typedef struct {
    uint16_t max_materials;
} nt_material_desc_t;

/* ---- Defaults ---- */

static inline nt_material_desc_t nt_material_desc_defaults(void) {
    return (nt_material_desc_t){
        .max_materials = 64,
    };
}

/* ---- Material info (read-only query for render module) ---- */

typedef struct {
    /* Program of the two shaders, taken at create and in nt_material_step once both have arrived. INVALID before that, and
     * may name one still linking or already dead: ask nt_gfx_program_ready(program) before drawing with it. */
    nt_program_t program;
    uint32_t attr_map_hashes[NT_MATERIAL_MAX_ATTR_MAP];
    uint8_t attr_map_locations[NT_MATERIAL_MAX_ATTR_MAP];
    float attr_map_defaults[NT_MATERIAL_MAX_ATTR_MAP][4];
    uint8_t attr_map_count;
    bool has_attr_defaults;
    nt_blend_state_t blend;
    bool depth_test;
    bool depth_write;
    nt_depth_func_t depth_func;
    nt_cull_mode_t cull_mode;
    const char *label; /* debug name; "" when the desc had none */
} nt_material_info_t;

/* ---- Lifecycle ---- */

/* NULL desc, zero capacity, double init and allocation failure assert. */
void nt_material_init(const nt_material_desc_t *desc);
void nt_material_shutdown(void);

/* ---- Create / Destroy / Query ---- */

nt_material_t nt_material_create(const nt_material_create_desc_t *desc);
void nt_material_destroy(nt_material_t mat);
bool nt_material_valid(nt_material_t mat);
/* Gives the materials the programs of the shaders their names show now. Call every frame right after nt_resource_step
 * and before the first pass; one compare in a frame where nt_resource_step had no work. */
void nt_material_step(void);
/* NULL for an invalid handle. Asserts when nt_material_step did not follow the last nt_resource_step that changed names. */
const nt_material_info_t *nt_material_get_info(nt_material_t mat);
/* The program is linked and every texture the material declares, or the placeholder in its place, can be bound.
 * Says nothing about what a renderer supplies: the atlas page, the font, the skin. */
bool nt_material_ready(nt_material_t mat);

/* ---- Params and apply ---- */

/* Texture bound for a material texture whose name is empty: not loaded yet, failed or cleared. A texture name, or
 * NT_RESOURCE_INVALID, the default, for none. Draw textures never use it. */
void nt_material_set_placeholder_texture(nt_resource_t res);

/* Replaces the params bytes; size must equal the create-time params_size. A draw reads the bytes
 * of its nt_material_apply, so a write reaches the draws applied after it. */
void nt_material_set_params(nt_material_t mat, const void *params, uint32_t size);

/* Binds the material for the next draws, after nt_gfx_bind_pipeline in a pass: its params through
 * nt_gfx_bind_uniform_block at NT_GFX_SLOT_MATERIAL (a material without params unbinds the slot,
 * so a program that reads `Material` asserts at draw) and the complete texture set -- the
 * material's textures resolved now, followed by draw_textures (texture default or explicit sampler each; borrowed for the
 * call; NULL iff count is 0). A renderer supplies its atlas page, font or skin texture here, and
 * so may a game for its own per-draw texture. Repeated equal applies end CACHE in gfx. */
void nt_material_apply(nt_material_t mat, const nt_gfx_texture_binding_t *draw_textures, uint8_t count);

#endif /* NT_MATERIAL_H */
