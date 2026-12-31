#include "material/nt_material.h"

#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "hash/nt_hash.h"
#include "log/nt_log.h"
#include "nt_pack_format.h"
#include "pool/nt_pool.h"

/* ---- Module state ---- */

typedef struct {
    nt_material_info_t info; /* the public, read-only view */
    struct {
        nt_resource_t resource;
        nt_hash32_t name;
        nt_sampler_t sampler;
    } textures[NT_MATERIAL_MAX_TEXTURES];
    nt_resource_t vertex_shader;
    nt_resource_t fragment_shader;
    nt_pipeline_desc_t pipeline_desc; /* its shaders are the ones the pipeline was last asked with */
    uint8_t tex_count;
    uint16_t params_size;
    uint8_t params[NT_MATERIAL_MAX_PARAM_BYTES];
} nt_material_record_t;

static struct {
    nt_pool_t pool;
    nt_material_record_t *slots; /* [capacity+1], index 0 reserved */
    nt_resource_t placeholder;   /* texture name, or INVALID */
    uint32_t resource_epoch;     /* publication epoch the pipelines were taken at */
    bool initialized;
} s_mat;

/* ---- Lifecycle ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_material_init(const nt_material_desc_t *desc) {
    NT_ASSERT(!s_mat.initialized);      /* double init */
    NT_ASSERT(desc);                    /* NULL descriptor */
    NT_ASSERT(desc->max_materials > 0); /* must specify capacity */

    nt_pool_init(&s_mat.pool, desc->max_materials);

    s_mat.slots = (nt_material_record_t *)calloc((size_t)desc->max_materials + 1, sizeof(nt_material_record_t));
    NT_ASSERT(s_mat.slots); /* alloc fail at init = fatal */

    s_mat.resource_epoch = nt_resource_publication_epoch();
    s_mat.initialized = true;
}

void nt_material_shutdown(void) {
    if (!s_mat.initialized) {
        return;
    }
    free(s_mat.slots);
    nt_pool_shutdown(&s_mat.pool);
    memset(&s_mat, 0, sizeof(s_mat));
}

/* ---- Pipeline ---- */

static void update_pipeline(nt_material_record_t *rec) {
    const nt_shader_t vs = {nt_resource_get(rec->vertex_shader)};
    const nt_shader_t fs = {nt_resource_get(rec->fragment_shader)};
    if (vs.id == 0 || fs.id == 0) {
        rec->info.pipeline = (nt_pipeline_t){0};
    } else if (nt_resource_get_state(rec->vertex_shader) == NT_ASSET_STATE_READY && nt_resource_get_state(rec->fragment_shader) == NT_ASSET_STATE_READY) {
        rec->pipeline_desc.vertex_shader = vs;
        rec->pipeline_desc.fragment_shader = fs;
        rec->info.pipeline = nt_gfx_make_pipeline(&rec->pipeline_desc);
    }
    /* Otherwise a replacement is under way: one name may already show the new shader and the other still the old one. */
}

void nt_material_step(void) {
    NT_ASSERT(s_mat.initialized && "material module not initialized");
    const uint32_t epoch = nt_resource_publication_epoch();
    if (s_mat.resource_epoch == epoch) {
        return;
    }
    s_mat.resource_epoch = epoch;
    for (uint32_t i = 1; i <= s_mat.pool.capacity; i++) {
        if (nt_pool_slot_alive(&s_mat.pool, i)) {
            update_pipeline(&s_mat.slots[i]);
        }
    }
}

/* ---- Create / Destroy / Query ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_material_t nt_material_create(const nt_material_create_desc_t *desc) {
    NT_ASSERT(s_mat.initialized); /* create before init */
    NT_ASSERT(desc);              /* NULL descriptor */

    /* Range-check before a slot is taken: the cache keys pack these into fixed bit
     * lanes. Unconditional -- a disabled blend still has to hold valid values. */
    NT_ASSERT(desc->blend.src_rgb <= NT_BLEND_SRC_ALPHA_SATURATE && desc->blend.dst_rgb <= NT_BLEND_SRC_ALPHA_SATURATE && desc->blend.src_alpha <= NT_BLEND_SRC_ALPHA_SATURATE &&
              desc->blend.dst_alpha <= NT_BLEND_SRC_ALPHA_SATURATE && "invalid blend factor");
    NT_ASSERT(desc->blend.op_rgb <= NT_BLEND_OP_MAX && desc->blend.op_alpha <= NT_BLEND_OP_MAX && "invalid blend op");
    NT_ASSERT((uint32_t)desc->cull_mode <= NT_CULL_FRONT && "invalid cull_mode -- use NT_CULL_NONE/BACK/FRONT");
    NT_ASSERT((uint32_t)desc->depth_func <= NT_DEPTH_NEVER && "invalid depth_func");
    NT_ASSERT(desc->attr_map_count <= NT_MATERIAL_MAX_ATTR_MAP);
    for (uint8_t i = 0; i < desc->attr_map_count; i++) {
        NT_ASSERT(desc->attr_map[i].location < NT_GFX_MAX_VERTEX_ATTRS && "attr_map location out of range");
    }
    NT_ASSERT(desc->params_size <= NT_MATERIAL_MAX_PARAM_BYTES && desc->params_size % 16U == 0 && (desc->params != NULL) == (desc->params_size > 0) &&
              "material params: NULL with size 0, or a multiple of 16 up to NT_MATERIAL_MAX_PARAM_BYTES");

    NT_ASSERT(nt_resource_get_asset_type(desc->vertex_shader) == NT_ASSET_SHADER_CODE && nt_resource_get_asset_type(desc->fragment_shader) == NT_ASSET_SHADER_CODE &&
              "material: vertex_shader and fragment_shader must be declared NT_ASSET_SHADER_CODE names");

    uint32_t id = nt_pool_alloc(&s_mat.pool);
    if (id == 0) {
        NT_LOG_ERROR("pool full -- increase max_materials");
        return NT_MATERIAL_INVALID;
    }

    nt_material_record_t *rec = &s_mat.slots[nt_pool_slot_index(id)];
    memset(rec, 0, sizeof(*rec));
    nt_material_info_t *info = &rec->info;

    rec->vertex_shader = desc->vertex_shader;
    rec->fragment_shader = desc->fragment_shader;

    /* Textures */
    NT_ASSERT(desc->texture_count <= NT_MATERIAL_MAX_TEXTURES);
    rec->tex_count = desc->texture_count;
    for (uint8_t i = 0; i < desc->texture_count; i++) {
        /* A slot with no uniform name is a declaration nothing can bind. */
        NT_ASSERT(desc->textures[i].name != NULL && "material texture slot needs a sampler uniform name");
        NT_ASSERT(nt_resource_get_asset_type(desc->textures[i].resource) == NT_ASSET_TEXTURE && "material: a texture slot needs a declared NT_ASSET_TEXTURE name");
        rec->textures[i].resource = desc->textures[i].resource;
        rec->textures[i].name = nt_hash32_str(desc->textures[i].name);
        rec->textures[i].sampler = desc->textures[i].sampler;
        for (uint8_t j = 0; j < i; j++) {
            /* Two slots on one sampler name would fight over its unit at every draw. */
            NT_ASSERT(rec->textures[j].name.value != rec->textures[i].name.value && "two material texture slots name the same sampler uniform");
        }
    }

    /* Attr map */
    info->attr_map_count = desc->attr_map_count;
    for (uint8_t i = 0; i < desc->attr_map_count; i++) {
        info->attr_map_hashes[i] = desc->attr_map[i].stream_name ? nt_hash32_str(desc->attr_map[i].stream_name).value : 0;
        info->attr_map_locations[i] = desc->attr_map[i].location;
        memcpy(info->attr_map_defaults[i], desc->attr_map[i].default_value, sizeof(float) * 4);
    }
    info->has_attr_defaults = desc->has_attr_defaults;

    info->label = desc->label != NULL ? desc->label : "";

    rec->pipeline_desc = (nt_pipeline_desc_t){
        .depth_test = desc->depth_test,
        .depth_write = desc->depth_write,
        .depth_func = desc->depth_func,
        .cull_mode = (uint8_t)desc->cull_mode,
        .blend = desc->blend,
        .label = info->label,
    };

    rec->params_size = desc->params_size;
    if (desc->params_size > 0) {
        memcpy(rec->params, desc->params, desc->params_size);
    }
    update_pipeline(rec);

    return (nt_material_t){.id = id};
}

void nt_material_destroy(nt_material_t mat) {
    NT_ASSERT(s_mat.initialized); /* destroy before init */
    nt_pool_free(&s_mat.pool, mat.id);
}

bool nt_material_valid(nt_material_t mat) {
    if (!s_mat.initialized) {
        return false;
    }
    return nt_pool_valid(&s_mat.pool, mat.id);
}

/* Returns the record of a valid handle, or NULL */
static nt_material_record_t *get_record(nt_material_t mat) {
    NT_ASSERT(s_mat.initialized && "material module not initialized");
    if (!nt_pool_valid(&s_mat.pool, mat.id)) {
        return NULL;
    }
    return &s_mat.slots[nt_pool_slot_index(mat.id)];
}

/* The record for a read of its pipeline, which only nt_material_step keeps current. */
static const nt_material_record_t *get_stepped_record(nt_material_t mat) {
    NT_ASSERT(s_mat.resource_epoch == nt_resource_publication_epoch() && "call nt_material_step right after nt_resource_step");
    return get_record(mat);
}

const nt_material_info_t *nt_material_get_info(nt_material_t mat) {
    const nt_material_record_t *rec = get_stepped_record(mat);
    return rec != NULL ? &rec->info : NULL;
}

/* ---- Params and apply ---- */

void nt_material_set_placeholder_texture(nt_resource_t res) {
    NT_ASSERT(s_mat.initialized && "material module not initialized");
    NT_ASSERT((res.id == 0 || nt_resource_get_asset_type(res) == NT_ASSET_TEXTURE) && "the placeholder must be a texture");
    s_mat.placeholder = res;
}

static nt_texture_t resolve_texture(nt_resource_t name) {
    const uint32_t texture = nt_resource_get(name);
    return (nt_texture_t){texture != 0 ? texture : nt_resource_get(s_mat.placeholder)};
}

bool nt_material_ready(nt_material_t mat) {
    const nt_material_record_t *rec = get_stepped_record(mat);
    if (rec == NULL || !nt_gfx_pipeline_ready(rec->info.pipeline)) {
        return false;
    }
    for (uint8_t t = 0; t < rec->tex_count; t++) {
        if (!nt_gfx_texture_ready(resolve_texture(rec->textures[t].resource))) {
            return false;
        }
    }
    return true;
}

void nt_material_set_params(nt_material_t mat, const void *params, uint32_t size) {
    nt_material_record_t *rec = get_record(mat);
    NT_ASSERT(rec && "set_params on invalid material handle");
    NT_ASSERT(params != NULL && size == rec->params_size && size > 0 && "set_params: size differs from the create-time params_size");
    memcpy(rec->params, params, size);
}

void nt_material_apply(nt_material_t mat, const nt_gfx_texture_binding_t *draw_textures, uint8_t count) {
    const nt_material_record_t *rec = get_record(mat);
    NT_ASSERT(rec && "nt_material_apply on invalid material handle");
    NT_ASSERT((draw_textures != NULL || count == 0) && rec->tex_count + count <= NT_GFX_MAX_TEXTURE_SLOTS && "nt_material_apply: draw textures");
    if (rec->params_size > 0) {
        nt_gfx_bind_uniform_block(NT_GFX_SLOT_MATERIAL, rec->params, rec->params_size);
    } else {
        nt_gfx_unbind_uniform_block(NT_GFX_SLOT_MATERIAL);
    }
    nt_gfx_texture_binding_t bindings[NT_GFX_MAX_TEXTURE_SLOTS];
    for (uint8_t t = 0; t < rec->tex_count; t++) {
        bindings[t] = (nt_gfx_texture_binding_t){
            .name = rec->textures[t].name,
            .texture = resolve_texture(rec->textures[t].resource),
            .sampler = rec->textures[t].sampler,
        };
    }
    for (uint8_t t = 0; t < count; t++) {
        bindings[rec->tex_count + t] = draw_textures[t];
    }
    nt_gfx_apply_texture_bindings(bindings, (uint8_t)(rec->tex_count + count));
}
