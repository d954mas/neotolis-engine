#ifndef NT_ATLAS_H
#define NT_ATLAS_H

#include <stdint.h>

#include "core/nt_assert.h"
#include "core/nt_types.h"
#include "graphics/nt_gfx.h"
#include "nt_atlas_format.h"
#include "nt_pack_format.h"
#include "resource/nt_resource.h"

/* ---- Public constants ---- */

#define NT_ATLAS_INVALID_REGION ((uint32_t)0xFFFFFFFFU)

/* NT_ATLAS_MAX_PAGES comes from nt_atlas_format.h — one cap shared with the builder. */

/* ---- Public types ---- */

/* One loaded atlas: regions, geometry and the page textures it owns. Immutable; a replacement or a
 * context restore is a new object with a new handle, so a handle compare detects either. 0 = none. */
typedef struct {
    uint32_t id;
} nt_atlas_t;

/* The serialized types: activation copies the arrays whole. */
typedef NtAtlasUv nt_atlas_uv_t;
typedef NtAtlasRegion nt_texture_region_t;

/* "Sprite-in-atlas" reference: (atlas resource, region name). A plain value that stays valid across
 * loads, replacements and context restores; nt_atlas_ref_resolve finds the name in whatever object the
 * resource publishes. atlas.id == 0 = unset/no art. */
typedef struct {
    uint64_t name_hash;  /* xxh64 of region name */
    nt_resource_t atlas; /* may be set before the atlas loads */
    uint32_t _pad;
} nt_atlas_region_ref_t;
_Static_assert(sizeof(nt_atlas_region_ref_t) == 16, "nt_atlas_region_ref_t: 8B hash + 4B resource + 4B pad");

/* A region of one atlas object; valid until that object is destroyed. atlas.id == 0 = nothing to draw. */
typedef struct {
    nt_atlas_t atlas;
    uint32_t region;
} nt_atlas_sprite_t;

/* Borrowed views of one region, valid while its atlas object lives. */
typedef struct {
    const nt_texture_region_t *region;
    const float (*positions)[2];
    const nt_atlas_uv_t *uvs;
    const uint16_t *indices;
    nt_texture_t page;
    float ipu; /* the atlas's inverse pixels per unit */
} nt_atlas_region_view_t;

/* ---- Public API ---- */

/* Creates the atlas pool and registers the ATLAS type. Call after nt_resource_init(), before the
 * first mount. max_atlases counts every canonical atlas entry of the open packs, both SD and HD while
 * both are open. Zero capacity and double init assert. */
void nt_atlas_init(uint16_t max_atlases);
/* After nt_resource_shutdown (unmount destroys the objects and their pages); asserts that none is left. */
void nt_atlas_shutdown(void);

/* Every accessor below asserts a live handle: an index or view kept past a replacement or a context
 * restore names a destroyed object. */
uint32_t nt_atlas_region_count(nt_atlas_t atlas);
/* Index of a region by name hash, or NT_ATLAS_INVALID_REGION. */
uint32_t nt_atlas_find_region(nt_atlas_t atlas, uint64_t name_hash);
const nt_texture_region_t *nt_atlas_region(nt_atlas_sprite_t sprite);
void nt_atlas_region_view(nt_atlas_sprite_t sprite, nt_atlas_region_view_t *out);
uint8_t nt_atlas_page_count(nt_atlas_t atlas);
/* The page as an ordinary texture, owned by the atlas: draw with it, show it, never destroy it. */
nt_texture_t nt_atlas_page_texture(nt_atlas_t atlas, uint8_t page);
/* Intrinsic atlas scale, already baked into positions. */
float nt_atlas_inverse_pixels_per_unit(nt_atlas_t atlas);

static inline nt_atlas_region_ref_t nt_atlas_ref(nt_resource_t atlas, uint64_t name_hash) { return (nt_atlas_region_ref_t){.name_hash = name_hash, .atlas = atlas}; }

/* The named region in the atlas's published object, found each call (one hash probe). atlas.id == 0
 * when the ref is unset, no object is published, or the name is absent (warned once): draw nothing. */
nt_atlas_sprite_t nt_atlas_ref_resolve(nt_atlas_region_ref_t ref);

#endif /* NT_ATLAS_H */
