#include "sprite_comp/nt_sprite_comp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "atlas/nt_atlas.h"
#include "comp_storage/nt_comp_storage.h"
#include "core/nt_assert.h"
#include "resource/nt_resource.h"
#if NT_INTROSPECT_ENABLED
#include "hash/nt_hash.h"
#include "introspect/nt_introspect.h"
#endif

/* ---- Static state ---- */

static nt_comp_storage_t s_storage;
static uint32_t s_last_publication_epoch;

/* ---- SoA data arrays ---- */

static nt_atlas_region_ref_t *s_ref; /* what the game bound: the identity */
static nt_atlas_sprite_t *s_sprite;  /* cache: the ref in the object it was found in; atlas 0 = unresolved */
static nt_atlas_region_view_t *s_resolved;
static float (*s_origin)[2];         /* effective origin */
static uint16_t (*s_slice9_lrtb)[4]; /* per-entity slice9 override [l,r,t,b] */
static float *s_slice9_scale;        /* per-entity slice9 scale, default 1.0F */
static uint8_t *s_flags;

/* ---- Helpers ---- */

/* Views borrow the atlas object, which unmount and restore_gpu destroy at once. */
static void sprite_assert_synced(void) { NT_ASSERT(s_last_publication_epoch == nt_resource_publication_epoch() && "sprite_comp: call nt_sprite_comp_sync_resources after the last resource change"); }

static void sprite_clear_resolved(uint16_t idx) {
    s_sprite[idx] = (nt_atlas_sprite_t){0};
    s_resolved[idx] = (nt_atlas_region_view_t){0};
    s_flags[idx] &= (uint8_t)~NT_SPRITE_FLAG_RESOLVED;
    if ((s_flags[idx] & NT_SPRITE_FLAG_ORIGIN_OV) == 0) {
        s_origin[idx][0] = 0.0F;
        s_origin[idx][1] = 0.0F;
    }
}

static void sprite_set_authored_origin(uint16_t idx) {
    if ((s_flags[idx] & NT_SPRITE_FLAG_ORIGIN_OV) != 0) {
        return;
    }
    s_origin[idx][0] = s_resolved[idx].region->origin_x;
    s_origin[idx][1] = s_resolved[idx].region->origin_y;
}

static void sprite_resolve_dense(uint16_t idx) {
    const uint32_t published = nt_resource_get(s_ref[idx].atlas);
    if (published != 0 && published == s_sprite[idx].atlas.id) {
        return;
    }
    s_sprite[idx] = nt_atlas_ref_resolve(s_ref[idx]);
    if (s_sprite[idx].atlas.id == 0) {
        sprite_clear_resolved(idx);
        return;
    }
    nt_atlas_region_view(s_sprite[idx], &s_resolved[idx]);
    s_flags[idx] |= (uint8_t)NT_SPRITE_FLAG_RESOLVED;
    sprite_set_authored_origin(idx);
}

/* ---- Callbacks ---- */

static void sprite_default(uint16_t idx) {
    s_ref[idx] = (nt_atlas_region_ref_t){0};
    s_sprite[idx] = (nt_atlas_sprite_t){0};
    s_resolved[idx] = (nt_atlas_region_view_t){0};
    s_origin[idx][0] = 0.0F;
    s_origin[idx][1] = 0.0F;
    memset(s_slice9_lrtb[idx], 0, sizeof(s_slice9_lrtb[0]));
    s_slice9_scale[idx] = 1.0F;
    s_flags[idx] = 0;
}

static void sprite_swap(uint16_t dst, uint16_t src) {
    s_ref[dst] = s_ref[src];
    s_sprite[dst] = s_sprite[src];
    s_resolved[dst] = s_resolved[src];
    s_origin[dst][0] = s_origin[src][0];
    s_origin[dst][1] = s_origin[src][1];
    memcpy(s_slice9_lrtb[dst], s_slice9_lrtb[src], sizeof(s_slice9_lrtb[0]));
    s_slice9_scale[dst] = s_slice9_scale[src];
    s_flags[dst] = s_flags[src];
}

static void sprite_on_destroy(nt_entity_t entity) {
    if (nt_comp_storage_has(&s_storage, entity)) {
        nt_comp_storage_remove(&s_storage, entity);
    }
}

#if NT_INTROSPECT_ENABLED
static void sprite_describe(nt_entity_t entity, nt_introspect_sink *s) {
    /* atlas is the resource HANDLE (stable slot), not a name-hash resource_id — emit it as a handle,
       since `resource` on the obs surface always means an nt_hash64 name hash (joinable with resource.list). */
    s->field_ref(s, "atlas", NT_REF_HANDLE, nt_sprite_comp_ref(entity)->atlas.id);
    s->field_bool(s, "resolved", nt_sprite_comp_is_resolved(entity));
    s->field_u64(s, "flags", *nt_sprite_comp_flags(entity));
    s->field_floats(s, "origin", nt_sprite_comp_origin(entity), 2);
    uint64_t rh = nt_sprite_comp_ref(entity)->name_hash;
    if (rh != 0) {
        s->field_u64_hex(s, "region_hash", rh); /* 64-bit name hash: exact hex, not the lossy double channel */
        const char *name = nt_hash64_label((nt_hash64_t){.value = rh});
        if (name != NULL) {
            s->field_str(s, "region", name);
        }
    }
    if (nt_sprite_comp_is_resolved(entity)) {
        s->field_u64(s, "region_index", s_sprite[nt_comp_storage_index(&s_storage, entity)].region);
    }
}
#endif

/* ---- Lifecycle ---- */

nt_result_t nt_sprite_comp_init(const nt_sprite_comp_desc_t *desc) {
    NT_ASSERT(desc != NULL);
    NT_ASSERT(desc->capacity > 0);
    NT_ASSERT(s_ref == NULL && "sprite_comp already initialized");

    nt_result_t res = nt_comp_storage_init(&s_storage, desc->capacity, sprite_default, sprite_swap);
    if (res != NT_OK) {
        return res;
    }

    uint16_t cap = desc->capacity;
    s_ref = (nt_atlas_region_ref_t *)calloc(cap, sizeof(nt_atlas_region_ref_t));
    s_sprite = (nt_atlas_sprite_t *)calloc(cap, sizeof(nt_atlas_sprite_t));
    s_resolved = (nt_atlas_region_view_t *)calloc(cap, sizeof(nt_atlas_region_view_t));
    s_origin = calloc(cap, sizeof(*s_origin));
    s_slice9_lrtb = calloc(cap, sizeof(*s_slice9_lrtb));
    s_slice9_scale = (float *)calloc(cap, sizeof(float));
    s_flags = (uint8_t *)calloc(cap, sizeof(uint8_t));

    if (!s_ref || !s_sprite || !s_resolved || !s_origin || !s_slice9_lrtb || !s_slice9_scale || !s_flags) {
        nt_sprite_comp_shutdown();
        return NT_ERR_INIT_FAILED;
    }
    /* Register last. No nt_entity_unregister_storage exists, so if this ran before
     * the SoA allocations and any of them failed, shutdown could not un-publish the
     * callbacks — they would dangle with freed state. Keep register after the final
     * allocation success check. */
    nt_entity_register_storage(&(nt_comp_storage_reg_t){
        .name = "sprite",
        .has = nt_sprite_comp_has,
        .on_destroy = sprite_on_destroy,
#if NT_INTROSPECT_ENABLED
        .describe = sprite_describe,
#endif
    });

    s_last_publication_epoch = 0;

    return NT_OK;
}

void nt_sprite_comp_shutdown(void) {
    free(s_ref);
    free(s_sprite);
    free(s_resolved);
    free(s_origin);
    free(s_slice9_lrtb);
    free(s_slice9_scale);
    free(s_flags);
    s_ref = NULL;
    s_sprite = NULL;
    s_resolved = NULL;
    s_origin = NULL;
    s_slice9_lrtb = NULL;
    s_slice9_scale = NULL;
    s_flags = NULL;
    s_last_publication_epoch = 0;
    nt_comp_storage_shutdown(&s_storage);
}

void nt_sprite_comp_sync_resources(void) {
    const uint32_t publication_epoch = nt_resource_publication_epoch();
    if (s_last_publication_epoch == publication_epoch) {
        return;
    }
    const uint16_t count = nt_comp_storage_count(&s_storage);
    for (uint16_t i = 0; i < count; i++) {
        sprite_resolve_dense(i);
    }
    s_last_publication_epoch = publication_epoch;
}

/* ---- Per-entity operations ---- */

bool nt_sprite_comp_add(nt_entity_t entity) { return nt_comp_storage_add(&s_storage, entity) != NT_INVALID_COMP_INDEX; }

bool nt_sprite_comp_has(nt_entity_t entity) { return nt_comp_storage_has(&s_storage, entity); }

void nt_sprite_comp_remove(nt_entity_t entity) { nt_comp_storage_remove(&s_storage, entity); }

bool nt_sprite_comp_is_resolved(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    return (s_flags[idx] & NT_SPRITE_FLAG_RESOLVED) != 0;
}

/* ---- Region binding ---- */

void nt_sprite_comp_set_region(nt_entity_t entity, nt_atlas_region_ref_t ref) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    NT_ASSERT(ref.atlas.id != 0 && "nt_sprite_comp_set_region: unset atlas");
    s_ref[idx] = ref;
    s_sprite[idx] = (nt_atlas_sprite_t){0};
    sprite_resolve_dense(idx);
}

/* ---- Origin override ---- */

void nt_sprite_comp_set_origin(nt_entity_t entity, float origin_x, float origin_y) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    NT_ASSERT(isfinite(origin_x) && isfinite(origin_y) && "nt_sprite_comp_set_origin: origin must be finite");
    s_origin[idx][0] = origin_x;
    s_origin[idx][1] = origin_y;
    s_flags[idx] |= (uint8_t)NT_SPRITE_FLAG_ORIGIN_OV;
}

void nt_sprite_comp_reset_origin(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    s_flags[idx] &= (uint8_t)~NT_SPRITE_FLAG_ORIGIN_OV;

    if ((s_flags[idx] & NT_SPRITE_FLAG_RESOLVED) != 0) {
        sprite_assert_synced();
        sprite_set_authored_origin(idx);
        return;
    }

    s_origin[idx][0] = 0.0F;
    s_origin[idx][1] = 0.0F;
}

/* ---- Slice9 override ---- */

void nt_sprite_comp_set_slice9(nt_entity_t entity, uint16_t l, uint16_t r, uint16_t t, uint16_t b) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    s_slice9_lrtb[idx][0] = l;
    s_slice9_lrtb[idx][1] = r;
    s_slice9_lrtb[idx][2] = t;
    s_slice9_lrtb[idx][3] = b;
    s_flags[idx] |= (uint8_t)NT_SPRITE_FLAG_SLICE9_OV;
}

void nt_sprite_comp_reset_slice9(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    memset(s_slice9_lrtb[idx], 0, sizeof(s_slice9_lrtb[0]));
    s_flags[idx] &= (uint8_t)~NT_SPRITE_FLAG_SLICE9_OV;
}

const uint16_t *nt_sprite_comp_slice9_lrtb(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    return s_slice9_lrtb[idx];
}

bool nt_sprite_comp_has_slice9_override(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    return (s_flags[idx] & NT_SPRITE_FLAG_SLICE9_OV) != 0;
}

void nt_sprite_comp_set_slice9_scale(nt_entity_t entity, float scale) {
    NT_ASSERT(isfinite(scale) && scale > 0.0F && "nt_sprite_comp_set_slice9_scale: scale must be finite > 0");
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    s_slice9_scale[idx] = scale;
}

float nt_sprite_comp_slice9_scale(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    return s_slice9_scale[idx];
}

/* ---- Flip control ---- */

void nt_sprite_comp_set_flip(nt_entity_t entity, bool flip_x, bool flip_y) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    s_flags[idx] = (uint8_t)((s_flags[idx] & ~(NT_SPRITE_FLAG_FLIP_X | NT_SPRITE_FLAG_FLIP_Y)) | (flip_x ? NT_SPRITE_FLAG_FLIP_X : 0U) | (flip_y ? NT_SPRITE_FLAG_FLIP_Y : 0U));
}

/* ---- Read accessors ---- */

const nt_atlas_region_ref_t *nt_sprite_comp_ref(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    return &s_ref[idx];
}

const float *nt_sprite_comp_origin(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    return s_origin[idx];
}

const uint8_t *nt_sprite_comp_flags(nt_entity_t entity) {
    uint16_t idx = nt_comp_storage_index(&s_storage, entity);
    NT_ASSERT(idx != NT_INVALID_COMP_INDEX);
    return &s_flags[idx];
}

/* ---- Bulk SoA view ---- */

nt_sprite_comp_view_t nt_sprite_comp_view(void) {
    sprite_assert_synced();
    return (nt_sprite_comp_view_t){
        .count = nt_comp_storage_count(&s_storage),
        .entity_indices = nt_comp_storage_entities(&s_storage),
        .sparse_indices = nt_comp_storage_sparse(&s_storage),
        .resolved = s_resolved,
        .origin = (const float (*)[2])s_origin,
        .slice9_lrtb = (const uint16_t (*)[4])s_slice9_lrtb,
        .slice9_scale = s_slice9_scale,
        .flags = s_flags,
    };
}
