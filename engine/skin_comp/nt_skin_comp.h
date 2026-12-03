#ifndef NT_SKIN_COMP_H
#define NT_SKIN_COMP_H

#include "core/nt_types.h"
#include "entity/nt_entity.h"
#include "skin_comp/nt_deformation_binding.h"

/* One by-value deformation binding per skinned mesh entity (skeletal spec, GPU
 * preparation). Dynamic CPU bindings expire at begin_frame or context loss;
 * bank bindings stay valid until bake, shutdown, or context loss. The component
 * owns nothing — the texture belongs to skeletal_gpu or a bank. */

typedef struct {
    uint16_t capacity;
} nt_skin_comp_desc_t;

/* ---- Defaults ---- */

static inline nt_skin_comp_desc_t nt_skin_comp_desc_defaults(void) {
    return (nt_skin_comp_desc_t){
        .capacity = 256,
    };
}

nt_result_t nt_skin_comp_init(const nt_skin_comp_desc_t *desc);
void nt_skin_comp_shutdown(void);

/* A fresh component holds the zero binding; drawing it is the renderer's assert. */
bool nt_skin_comp_add(nt_entity_t entity);
bool nt_skin_comp_has(nt_entity_t entity);
void nt_skin_comp_remove(nt_entity_t entity);

/* Caller MUST call nt_skin_comp_has() first — traps if entity has no component */
nt_deformation_binding_t *nt_skin_comp_handle(nt_entity_t entity);

/* Bulk SoA view — pointers stable until shutdown; count, sparse mapping and dense order change on add/remove. */
typedef struct {
    uint16_t count;
    const uint16_t *sparse_indices;           /* entity_index -> dense_idx; NT_INVALID_COMP_INDEX if absent */
    const nt_deformation_binding_t *bindings; /* dense_idx -> binding */
} nt_skin_comp_view_t;

nt_skin_comp_view_t nt_skin_comp_view(void);

#endif /* NT_SKIN_COMP_H */
