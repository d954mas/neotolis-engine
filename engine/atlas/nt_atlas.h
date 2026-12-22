#ifndef NT_ATLAS_H
#define NT_ATLAS_H

#include <stddef.h>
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

/* UVs match NtAtlasUv in the serialized atlas. */
typedef struct {
    uint16_t atlas_u;
    uint16_t atlas_v;
} nt_atlas_uv_t;

/* An atlas region: the layout of NtAtlasRegion (nt_atlas_format.h), naturally aligned. The pack
 * gives no alignment, so the blob type stays packed and activation copies the array whole. */
typedef struct {
    uint64_t name_hash;      /*  0: xxh64 of region name */
    uint32_t vertex_start;   /*  8: index into positions and UV arrays */
    uint32_t index_start;    /* 12: index into the atlas's index array */
    float origin_x;          /* 16: normalized pivot 0..1 (may lie outside) */
    float origin_y;          /* 20 */
    uint16_t source_w;       /* 24: pre-trim source image width */
    uint16_t source_h;       /* 26 */
    int16_t trim_offset_x;   /* 28: pixels stripped from left edge */
    int16_t trim_offset_y;   /* 30 */
    uint8_t vertex_count;    /* 32: never 0: the builder rejects empty sprites */
    uint8_t index_count;     /* 33 */
    uint8_t page_index;      /* 34 */
    uint8_t transform;       /* 35: D4 element VALUE 0..7 (bit0=flipH, bit1=flipV, bit2=diagonal).
                              *     Exporter metadata only — UVs are baked. v7: stores
                              *     compose(placement, relative), so two regions sharing one
                              *     placement may carry different values. */
    uint8_t flags;           /* 36: builder-authored render hints */
    uint8_t _pad0;           /* 37: alignment padding for uint16 */
    uint16_t slice9_lrtb[4]; /* 38: slice9 borders [left, right, top, bottom]; all zero = no slice9 */
    uint8_t _pad[2];         /* 46: zero */
} nt_texture_region_t;
_Static_assert(sizeof(nt_texture_region_t) == sizeof(NtAtlasRegion), "region layout matches the blob");
_Static_assert(offsetof(nt_texture_region_t, vertex_start) == offsetof(NtAtlasRegion, vertex_start) && offsetof(nt_texture_region_t, origin_x) == offsetof(NtAtlasRegion, origin_x) &&
                   offsetof(nt_texture_region_t, source_w) == offsetof(NtAtlasRegion, source_w) && offsetof(nt_texture_region_t, trim_offset_x) == offsetof(NtAtlasRegion, trim_offset_x) &&
                   offsetof(nt_texture_region_t, vertex_count) == offsetof(NtAtlasRegion, vertex_count) && offsetof(nt_texture_region_t, index_count) == offsetof(NtAtlasRegion, index_count) &&
                   offsetof(nt_texture_region_t, page_index) == offsetof(NtAtlasRegion, page_index) && offsetof(nt_texture_region_t, transform) == offsetof(NtAtlasRegion, transform) &&
                   offsetof(nt_texture_region_t, flags) == offsetof(NtAtlasRegion, flags) && offsetof(nt_texture_region_t, slice9_lrtb) == offsetof(NtAtlasRegion, slice9_lrtb),
               "region layout matches the blob");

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
const nt_texture_region_t *nt_atlas_region(nt_atlas_t atlas, uint32_t region);
void nt_atlas_region_view(nt_atlas_t atlas, uint32_t region, nt_atlas_region_view_t *out);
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
