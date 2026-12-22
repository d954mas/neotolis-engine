#include "atlas/nt_atlas.h"

#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "log/nt_log.h"
#include "nt_atlas_format.h"
#include "nt_pack_format.h"
#include "pool/nt_pool.h"
#include "resource/nt_resource.h"

// #region object storage
/* The regions head one allocation; the geometry and the name table follow. */
typedef struct {
    nt_texture_region_t *regions;
    const float (*positions)[2];
    const nt_atlas_uv_t *uvs;
    const uint16_t *indices;
    uint16_t *names;         /* open addressing by name hash, linear probing: region index + 1, 0 = empty */
    uint32_t names_capacity; /* power of two */
    uint32_t region_count;
    float ipu; /* intrinsic atlas scale, already baked into positions */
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

// #region activation
/* Asserts the layout the builder writes and returns the regions' offset; the resource core checked the header. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static uint32_t atlas_check_blob(const uint8_t *data, uint32_t size) {
    const NtAtlasHeader *hdr = (const NtAtlasHeader *)data;
    NT_ASSERT(hdr->page_count <= NT_ATLAS_MAX_PAGES && "atlas page_count over the cap");
    const uint32_t regions_offset = (uint32_t)sizeof(NtAtlasHeader) + ((uint32_t)hdr->page_count * (uint32_t)sizeof(uint64_t));
    const uint32_t vertex_offset = regions_offset + ((uint32_t)hdr->region_count * (uint32_t)sizeof(NtAtlasRegion));
    const uint64_t vertex_bytes = (uint64_t)hdr->total_vertex_count * (sizeof(float[2]) + sizeof(NtAtlasUv));
    const uint64_t index_bytes = (uint64_t)hdr->total_index_count * sizeof(uint16_t);
    NT_ASSERT(hdr->vertex_offset == vertex_offset && hdr->index_offset == vertex_offset + vertex_bytes && hdr->index_offset + index_bytes == size && "atlas sections do not fill the blob");

    const NtAtlasRegion *regions = (const NtAtlasRegion *)(data + regions_offset);
    for (uint32_t i = 0; i < hdr->region_count; i++) {
        const NtAtlasRegion *region = &regions[i];
        /* Also bounds the page read in nt_atlas_region_view. */
        NT_ASSERT(region->page_index < hdr->page_count && "atlas region on an undeclared page");
        NT_ASSERT(region->vertex_count > 0 && region->index_count > 0 && "atlas region without geometry");
        NT_ASSERT(region->vertex_start <= hdr->total_vertex_count && region->vertex_count <= hdr->total_vertex_count - region->vertex_start && region->index_start <= hdr->total_index_count &&
                  region->index_count <= hdr->total_index_count - region->index_start && "atlas region span out of range");
    }
    return regions_offset;
}

static void destroy_pages(nt_atlas_object_t *a, uint8_t count) {
    for (uint8_t p = 0; p < count; p++) {
        nt_gfx_destroy_texture(a->pages[p]);
    }
}

/* Copies the regions and the geometry whole and builds the name table behind them. */
static void build_data(nt_atlas_object_t *a, const uint8_t *data, uint32_t size, uint32_t regions_offset) {
    const NtAtlasHeader *hdr = (const NtAtlasHeader *)data;
    const uint32_t copy_bytes = size - regions_offset;
    uint32_t capacity = 16U;
    while (capacity < hdr->region_count * 2U) {
        capacity *= 2U;
    }
    uint8_t *block = (uint8_t *)calloc(1, (size_t)copy_bytes + (capacity * sizeof(uint16_t)));
    NT_ASSERT(block != NULL);
    memcpy(block, data + regions_offset, copy_bytes);

    a->regions = (nt_texture_region_t *)block;
    a->positions = (const float (*)[2])(block + (hdr->vertex_offset - regions_offset));
    a->uvs = (const nt_atlas_uv_t *)(a->positions + hdr->total_vertex_count);
    a->indices = (const uint16_t *)(block + (hdr->index_offset - regions_offset));
    a->names = (uint16_t *)(block + copy_bytes);
    a->names_capacity = capacity;
    a->region_count = hdr->region_count;
    a->ipu = hdr->inverse_pixels_per_unit;

    const uint32_t mask = capacity - 1U;
    for (uint32_t i = 0; i < a->region_count; i++) {
        uint32_t pos = (uint32_t)(a->regions[i].name_hash & mask);
        while (a->names[pos] != 0) {
            NT_ASSERT(a->regions[a->names[pos] - 1U].name_hash != a->regions[i].name_hash && "atlas region name repeated");
            pos = (pos + 1U) & mask;
        }
        a->names[pos] = (uint16_t)(i + 1U);
    }
}

/* Creates the pages first: a page the device rejects (lost context, a size limit) leaves nothing. */
static uint32_t atlas_activate(const uint8_t *data, uint32_t size) {
    const uint32_t regions_offset = atlas_check_blob(data, size);
    const uint8_t page_count = (uint8_t)((const NtAtlasHeader *)data)->page_count;
    /* Every blob and page assert runs before any state exists. */
    const uint8_t *page_bytes[NT_ATLAS_MAX_PAGES];
    uint32_t page_sizes[NT_ATLAS_MAX_PAGES];
    for (uint8_t p = 0; p < page_count; p++) {
        uint64_t page_id = 0;
        memcpy(&page_id, data + sizeof(NtAtlasHeader) + ((size_t)p * sizeof(uint64_t)), sizeof page_id);
        page_bytes[p] = nt_resource_sibling_bytes((nt_hash64_t){page_id}, NT_ASSET_ATLAS_PAGE, &page_sizes[p]);
    }
    const uint32_t id = nt_pool_alloc(&s_atlas.pool);
    NT_ASSERT(id != 0 && "atlas pool exhausted -- raise nt_atlas_init max_atlases");
    nt_atlas_object_t *a = &s_atlas.objects[nt_pool_slot_index(id)];
    *a = (nt_atlas_object_t){0};
    for (uint8_t p = 0; p < page_count; p++) {
        a->pages[p] = (nt_texture_t){nt_gfx_activate_texture(page_bytes[p], page_sizes[p])};
        if (a->pages[p].id == 0) {
            destroy_pages(a, p);
            nt_pool_free(&s_atlas.pool, id);
            return 0;
        }
    }
    a->page_count = page_count;
    build_data(a, data, size, regions_offset);
    return id;
}

static void atlas_deactivate(uint32_t handle) {
    NT_ASSERT(s_atlas.objects != NULL && nt_pool_valid(&s_atlas.pool, handle));
    nt_atlas_object_t *a = &s_atlas.objects[nt_pool_slot_index(handle)];
    destroy_pages(a, a->page_count);
    free(a->regions);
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
    const uint32_t mask = a->names_capacity - 1U;
    for (uint32_t pos = (uint32_t)(name_hash & mask);; pos = (pos + 1U) & mask) {
        if (a->names[pos] == 0) {
            return NT_ATLAS_INVALID_REGION;
        }
        const uint32_t region = a->names[pos] - 1U;
        if (a->regions[region].name_hash == name_hash) {
            return region;
        }
    }
}

const nt_texture_region_t *nt_atlas_region(nt_atlas_sprite_t sprite) {
    const nt_atlas_object_t *a = atlas_object(sprite.atlas);
    NT_ASSERT(sprite.region < a->region_count && "atlas region index out of range");
    return &a->regions[sprite.region];
}

void nt_atlas_region_view(nt_atlas_sprite_t sprite, nt_atlas_region_view_t *out) {
    const nt_atlas_object_t *a = atlas_object(sprite.atlas);
    NT_ASSERT(out != NULL && sprite.region < a->region_count && "atlas region index out of range");
    const nt_texture_region_t *r = &a->regions[sprite.region];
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
    NT_ASSERT((ref.atlas.id == 0 || nt_resource_get_asset_type(ref.atlas) == NT_ASSET_ATLAS) && "nt_atlas_ref_resolve: resource is not an atlas");
    const nt_atlas_t object = {nt_resource_get(ref.atlas)};
    if (object.id == 0) {
        return (nt_atlas_sprite_t){0};
    }
    const uint32_t region = nt_atlas_find_region(object, ref.name_hash);
    if (region == NT_ATLAS_INVALID_REGION) {
        nt_log_warn_unique("nt_atlas_ref_resolve: name_hash 0x%016llx not present in atlas %u (typo?)", (unsigned long long)ref.name_hash, (unsigned)ref.atlas.id);
        return (nt_atlas_sprite_t){0};
    }
    return (nt_atlas_sprite_t){object, region};
}
// #endregion
