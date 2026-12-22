#include "atlas/nt_atlas.h"

#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "log/nt_log.h"
#include "nt_atlas_format.h"
#include "nt_pack_format.h"
#include "pool/nt_pool.h"
#include "resource/nt_resource.h"

_Static_assert(sizeof(nt_atlas_uv_t) == sizeof(NtAtlasUv), "nt_atlas_uv_t must match NtAtlasUv");
_Static_assert(sizeof(nt_texture_region_t) == 48, "nt_texture_region_t layout changed — update translate_region()");

// #region object storage
/* Open addressing, linear probing. region_index stores index + 1, so 0 marks an empty entry. */
typedef struct {
    uint64_t name_hash;
    uint32_t region_index;
} nt_atlas_hash_entry_t;

/* Regions, the hash table and the geometry share one allocation (block). */
typedef struct {
    void *block;
    const nt_texture_region_t *regions;
    const nt_atlas_hash_entry_t *hash;
    const float (*positions)[2];
    const nt_atlas_uv_t *uvs;
    const uint16_t *indices;
    uint32_t region_count;
    uint32_t hash_capacity; /* power of two */
    float ipu;              /* intrinsic atlas scale, already baked into positions */
    uint8_t page_count;
    nt_texture_t pages[NT_ATLAS_MAX_PAGES];
} nt_atlas_object_t;

static struct {
    nt_pool_t pool;
    nt_atlas_object_t *objects; /* [capacity + 1], indexed by pool slot */
} s_atlas;

static const nt_atlas_object_t *atlas_object(nt_atlas_t atlas) {
    NT_ASSERT(s_atlas.objects != NULL && nt_pool_valid(&s_atlas.pool, atlas.id) && "stale or invalid atlas handle: resolve again after a resource change");
    return &s_atlas.objects[nt_pool_slot_index(atlas.id)];
}
// #endregion

// #region blob carving
/* Payload arrays can be unaligned in pack data; they are copied into the object. */
typedef struct {
    const NtAtlasHeader *hdr;
    const uint8_t *page_ids_bytes;
    const NtAtlasRegion *regions;
    const uint8_t *geometry_bytes;
    uint32_t position_bytes;
    uint32_t uv_bytes;
    uint32_t index_bytes;
} nt_atlas_blob_view_t;

/* Asserts the layout the builder writes; the resource core checked the header. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static nt_atlas_blob_view_t atlas_carve_blob(const uint8_t *data, uint32_t size) {
    const NtAtlasHeader *hdr = (const NtAtlasHeader *)data;
    NT_ASSERT(hdr->page_count <= NT_ATLAS_MAX_PAGES && "atlas page_count over the cap");
    const uint64_t page_bytes = (uint64_t)hdr->page_count * sizeof(uint64_t);
    const uint64_t region_bytes = (uint64_t)hdr->region_count * sizeof(NtAtlasRegion);
    const uint64_t position_bytes = (uint64_t)hdr->total_vertex_count * sizeof(float[2]);
    const uint64_t uv_bytes = (uint64_t)hdr->total_vertex_count * sizeof(NtAtlasUv);
    const uint64_t index_bytes = (uint64_t)hdr->total_index_count * sizeof(uint16_t);
    const uint64_t vertex_offset = sizeof(NtAtlasHeader) + page_bytes + region_bytes;
    NT_ASSERT(hdr->vertex_offset == vertex_offset && hdr->index_offset == vertex_offset + position_bytes + uv_bytes && hdr->index_offset + index_bytes <= size &&
              "atlas sections not packed inside the blob");

    const uint8_t *page_ids_bytes = data + sizeof(NtAtlasHeader);
    const NtAtlasRegion *regions = (const NtAtlasRegion *)(page_ids_bytes + page_bytes);
    for (uint32_t i = 0; i < hdr->region_count; i++) {
        const NtAtlasRegion *region = &regions[i];
        /* Also bounds the page read in nt_atlas_region_view. */
        NT_ASSERT(region->page_index < hdr->page_count && "atlas region on an undeclared page");
        NT_ASSERT(region->vertex_count > 0 && region->index_count > 0 && "atlas region without geometry");
        NT_ASSERT(region->vertex_start <= hdr->total_vertex_count && region->vertex_count <= hdr->total_vertex_count - region->vertex_start && region->index_start <= hdr->total_index_count &&
                  region->index_count <= hdr->total_index_count - region->index_start && "atlas region span out of range");
    }
    return (nt_atlas_blob_view_t){
        .hdr = hdr,
        .page_ids_bytes = page_ids_bytes,
        .regions = regions,
        .geometry_bytes = data + hdr->vertex_offset,
        .position_bytes = (uint32_t)position_bytes,
        .uv_bytes = (uint32_t)uv_bytes,
        .index_bytes = (uint32_t)index_bytes,
    };
}

/* Field-by-field copy from the packed blob struct to the runtime struct.
 * Order differs for padding efficiency; all values are raw (no decode). */
static void translate_region(nt_texture_region_t *dst, const NtAtlasRegion *src) {
    dst->name_hash = src->name_hash;
    dst->vertex_start = src->vertex_start;
    dst->index_start = src->index_start;
    dst->origin_x = src->origin_x;
    dst->origin_y = src->origin_y;
    dst->source_w = src->source_w;
    dst->source_h = src->source_h;
    dst->trim_offset_x = src->trim_offset_x;
    dst->trim_offset_y = src->trim_offset_y;
    dst->vertex_count = src->vertex_count;
    dst->index_count = src->index_count;
    dst->page_index = src->page_index;
    dst->transform = src->transform;
    dst->flags = src->flags;
    dst->_pad0 = 0;
    memcpy(dst->slice9_lrtb, src->slice9_lrtb, sizeof(dst->slice9_lrtb));
    memset(dst->_pad, 0, sizeof(dst->_pad));
}
// #endregion

// #region activation
static uint32_t next_pow2(uint32_t v) {
    if (v <= 1) {
        return 1;
    }
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return v + 1;
}

static void destroy_pages(nt_atlas_object_t *a, uint8_t count) {
    for (uint8_t p = 0; p < count; p++) {
        nt_gfx_destroy_texture(a->pages[p]);
    }
}

/* Builds the regions, the hash table and the geometry in one allocation. */
static void build_block(nt_atlas_object_t *a, const nt_atlas_blob_view_t *v) {
    const uint32_t count = v->hdr->region_count;
    uint32_t hash_capacity = next_pow2(count * 2U);
    if (hash_capacity < 16U) {
        hash_capacity = 16U;
    }
    const size_t region_bytes = (size_t)count * sizeof(nt_texture_region_t);
    const size_t hash_bytes = (size_t)hash_capacity * sizeof(nt_atlas_hash_entry_t);
    const size_t geometry_bytes = (size_t)v->position_bytes + v->uv_bytes + v->index_bytes;
    uint8_t *block = (uint8_t *)calloc(1, region_bytes + hash_bytes + geometry_bytes);
    NT_ASSERT(block != NULL);

    nt_texture_region_t *regions = (nt_texture_region_t *)block;
    nt_atlas_hash_entry_t *hash = (nt_atlas_hash_entry_t *)(block + region_bytes);
    uint8_t *geometry = block + region_bytes + hash_bytes;
    memcpy(geometry, v->geometry_bytes, geometry_bytes);

    const uint32_t mask = hash_capacity - 1U;
    for (uint32_t i = 0; i < count; i++) {
        translate_region(&regions[i], &v->regions[i]);
        uint32_t pos = (uint32_t)(regions[i].name_hash & mask);
        while (hash[pos].region_index != 0) {
            NT_ASSERT(hash[pos].name_hash != regions[i].name_hash && "atlas region name repeated");
            pos = (pos + 1U) & mask;
        }
        hash[pos] = (nt_atlas_hash_entry_t){.name_hash = regions[i].name_hash, .region_index = i + 1U};
    }

    a->block = block;
    a->regions = regions;
    a->hash = hash;
    a->positions = (const float (*)[2])geometry;
    a->uvs = (const nt_atlas_uv_t *)(geometry + v->position_bytes);
    a->indices = (const uint16_t *)(geometry + v->position_bytes + v->uv_bytes);
    a->region_count = count;
    a->hash_capacity = hash_capacity;
    a->ipu = v->hdr->inverse_pixels_per_unit;
}

/* Creates the pages first: a page the device rejects (lost context, a size limit) leaves nothing. */
static uint32_t atlas_activate(const uint8_t *data, uint32_t size) {
    const nt_atlas_blob_view_t v = atlas_carve_blob(data, size);
    /* Every blob and page assert runs before any state exists. */
    const uint8_t *page_bytes[NT_ATLAS_MAX_PAGES];
    uint32_t page_sizes[NT_ATLAS_MAX_PAGES];
    for (uint8_t p = 0; p < (uint8_t)v.hdr->page_count; p++) {
        uint64_t page_id = 0;
        memcpy(&page_id, v.page_ids_bytes + ((size_t)p * sizeof(uint64_t)), sizeof page_id);
        page_bytes[p] = nt_resource_sibling_bytes((nt_hash64_t){page_id}, NT_ASSET_ATLAS_PAGE, &page_sizes[p]);
    }
    const uint32_t id = nt_pool_alloc(&s_atlas.pool);
    NT_ASSERT(id != 0 && "atlas pool exhausted -- raise nt_atlas_init max_atlases");
    nt_atlas_object_t *a = &s_atlas.objects[nt_pool_slot_index(id)];
    *a = (nt_atlas_object_t){0};
    for (uint8_t p = 0; p < (uint8_t)v.hdr->page_count; p++) {
        a->pages[p] = (nt_texture_t){nt_gfx_activate_texture(page_bytes[p], page_sizes[p])};
        if (a->pages[p].id == 0) {
            destroy_pages(a, p);
            nt_pool_free(&s_atlas.pool, id);
            return 0;
        }
    }
    a->page_count = (uint8_t)v.hdr->page_count;
    build_block(a, &v);
    return id;
}

static void atlas_deactivate(uint32_t handle) {
    NT_ASSERT(s_atlas.objects != NULL && nt_pool_valid(&s_atlas.pool, handle));
    nt_atlas_object_t *a = &s_atlas.objects[nt_pool_slot_index(handle)];
    destroy_pages(a, a->page_count);
    free(a->block);
    *a = (nt_atlas_object_t){0};
    nt_pool_free(&s_atlas.pool, handle);
}
// #endregion

// #region public api
void nt_atlas_init(uint16_t max_atlases) {
    NT_ASSERT(s_atlas.objects == NULL && max_atlases > 0 && "nt_atlas_init: called twice or with zero capacity");
    nt_pool_init(&s_atlas.pool, max_atlases);
    s_atlas.objects = (nt_atlas_object_t *)calloc((size_t)max_atlases + 1U, sizeof(*s_atlas.objects));
    NT_ASSERT(s_atlas.objects != NULL);
    nt_resource_register_type(NT_ASSET_ATLAS, &(nt_resource_type_desc_t){.activate = atlas_activate, .deactivate = atlas_deactivate});
}

void nt_atlas_shutdown(void) {
    if (s_atlas.objects == NULL) {
        return;
    }
    NT_ASSERT(s_atlas.pool.queue_top == s_atlas.pool.capacity && "nt_atlas_shutdown with live atlases: shut nt_resource down first");
    free(s_atlas.objects);
    nt_pool_shutdown(&s_atlas.pool);
    memset(&s_atlas, 0, sizeof s_atlas);
}

uint32_t nt_atlas_region_count(nt_atlas_t atlas) { return atlas_object(atlas)->region_count; }

uint32_t nt_atlas_find_region(nt_atlas_t atlas, uint64_t name_hash) {
    const nt_atlas_object_t *a = atlas_object(atlas);
    const uint32_t mask = a->hash_capacity - 1U;
    for (uint32_t pos = (uint32_t)(name_hash & mask);; pos = (pos + 1U) & mask) {
        const nt_atlas_hash_entry_t *e = &a->hash[pos];
        if (e->region_index == 0) {
            return NT_ATLAS_INVALID_REGION;
        }
        if (e->name_hash == name_hash) {
            return e->region_index - 1U;
        }
    }
}

const nt_texture_region_t *nt_atlas_region(nt_atlas_t atlas, uint32_t region) {
    const nt_atlas_object_t *a = atlas_object(atlas);
    NT_ASSERT(region < a->region_count && "atlas region index out of range");
    return &a->regions[region];
}

void nt_atlas_region_view(nt_atlas_t atlas, uint32_t region, nt_atlas_region_view_t *out) {
    const nt_atlas_object_t *a = atlas_object(atlas);
    NT_ASSERT(out != NULL && region < a->region_count && "atlas region index out of range");
    const nt_texture_region_t *r = &a->regions[region];
    *out = (nt_atlas_region_view_t){
        .region = r,
        .positions = &a->positions[r->vertex_start],
        .uvs = &a->uvs[r->vertex_start],
        .indices = &a->indices[r->index_start],
        .page = a->pages[r->page_index],
        .ipu = a->ipu,
    };
}

uint8_t nt_atlas_page_count(nt_atlas_t atlas) { return atlas_object(atlas)->page_count; }

nt_texture_t nt_atlas_page_texture(nt_atlas_t atlas, uint8_t page) {
    const nt_atlas_object_t *a = atlas_object(atlas);
    NT_ASSERT(page < a->page_count && "atlas page index out of range");
    return a->pages[page];
}

float nt_atlas_inverse_pixels_per_unit(nt_atlas_t atlas) { return atlas_object(atlas)->ipu; }

nt_atlas_sprite_t nt_atlas_ref_resolve(nt_atlas_region_ref_t ref) {
    const nt_atlas_t object = {nt_resource_get(ref.atlas)};
    if (object.id == 0) {
        return (nt_atlas_sprite_t){0};
    }
    NT_ASSERT(nt_resource_get_asset_type(ref.atlas) == NT_ASSET_ATLAS && "nt_atlas_ref_resolve: resource is not an atlas");
    const uint32_t region = nt_atlas_find_region(object, ref.name_hash);
    if (region == NT_ATLAS_INVALID_REGION) {
        nt_log_warn_unique("nt_atlas_ref_resolve: name_hash 0x%016llx not present in atlas %u (typo?)", (unsigned long long)ref.name_hash, (unsigned)ref.atlas.id);
        return (nt_atlas_sprite_t){0};
    }
    return (nt_atlas_sprite_t){object, region};
}
// #endregion
