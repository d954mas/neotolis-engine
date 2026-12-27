#include "resource/nt_resource.h"

#include "resource/nt_resource_internal.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "core/nt_assert.h"
#include "core/nt_platform.h"
#ifndef NT_PLATFORM_WEB
#include "fs/nt_fs.h"
#endif
#include "hash/nt_hash.h"
#include "http/nt_http.h"
#include "log/nt_log.h"
#include "nt_atlas_format.h"
#include "nt_blob_format.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_shader_format.h"
#include "nt_skeletal_format.h"
#include "nt_texture_format.h"
#include "time/nt_time.h"

#ifndef NT_RESOURCE_TIMING_ENABLED
#error "NT_RESOURCE_TIMING_ENABLED must be defined by the build (0 or 1)"
#endif

/* ---- Slot map: resource_id -> slot index, open-addressing hash table ---- */

#define NT_SLOT_MAP_SIZE (NT_RESOURCE_MAX_SLOTS * 2U)

/* ---- Module state ---- */

static struct {
    NtPackMeta packs[NT_RESOURCE_MAX_PACKS];
    NtAssetMeta assets[NT_RESOURCE_MAX_ASSETS];
    NtResourceSlot slots[NT_RESOURCE_MAX_SLOTS + 1]; /* index 0 stays empty: an invalid handle reads as an empty name */
    nt_resource_type_desc_t types[NT_RESOURCE_MAX_ASSET_TYPES];
    uint16_t free_assets[NT_RESOURCE_MAX_ASSETS];
    uint32_t free_asset_count;
    uint32_t slot_map[NT_SLOT_MAP_SIZE];
    uint32_t slot_count;
    uint32_t asset_hwm;                /* high-water mark in assets[] */
    uint32_t publication_epoch;        /* bumps when what names show may have changed */
    uint32_t placeholder_slot;         /* name whose texture stands in for empty texture names, 0 = none */
    float activate_time_budget_ms;     /* per-step time limit, 0 = unlimited */
    const NtPackMeta *activating_pack; /* pack of the entry an activator builds, NULL outside activators */
    /* Retry policy (global) */
    uint32_t retry_max_attempts; /* 0 = infinite */
    uint32_t retry_base_delay_ms;
    uint32_t retry_max_delay_ms;
    uint32_t http_idle_timeout_ms; /* 0 = disabled */
    bool dirty;                    /* names, objects or pack bytes changed: the next step walks the tables */
    bool initialized;
#if NT_RESOURCE_TIMING_ENABLED
    float parse_ms;
    float activate_ms;
    float step_ms;
#endif
} s_resource;

/* ---- Diagnostics ---- */

float nt_resource_get_last_parse_ms(void) {
#if NT_RESOURCE_TIMING_ENABLED
    return s_resource.parse_ms;
#else
    return 0.0F;
#endif
}

float nt_resource_get_last_activate_ms(void) {
#if NT_RESOURCE_TIMING_ENABLED
    return s_resource.activate_ms;
#else
    return 0.0F;
#endif
}

float nt_resource_get_last_step_ms(void) {
#if NT_RESOURCE_TIMING_ENABLED
    return s_resource.step_ms;
#else
    return 0.0F;
#endif
}

uint64_t nt_resource_get_resident_blob_bytes(void) {
    uint64_t bytes = 0;
    for (uint16_t pi = 0; pi < NT_RESOURCE_MAX_PACKS; pi++) {
        const NtPackMeta *pack = &s_resource.packs[pi];
        if (pack->blob != NULL) {
            bytes += pack->blob_size;
        }
    }
    return bytes;
}

/* ---- Pack lookup ---- */

/* Open or closed: a closed pack stays registered while a name uses one of its assets. */
static NtPackMeta *pack_find(nt_hash32_t pack_id) {
    NT_ASSERT(s_resource.initialized && "nt_resource is not initialized");
    NT_ASSERT(pack_id.value != 0 && "zero pack id");
    for (uint16_t i = 0; i < NT_RESOURCE_MAX_PACKS; i++) {
        if (s_resource.packs[i].pack_id == pack_id.value) {
            return &s_resource.packs[i];
        }
    }
    return NULL;
}

static NtPackMeta *pack_find_open(nt_hash32_t pack_id) {
    NtPackMeta *pack = pack_find(pack_id);
    return pack != NULL && !pack->closed ? pack : NULL;
}

static NtPackMeta *pack_find_ready(nt_hash32_t pack_id) {
    NtPackMeta *pack = pack_find_open(pack_id);
    NT_ASSERT(pack != NULL && pack->pack_state == NT_PACK_STATE_READY && "the pack is not open or not ready -- wait for NT_PACK_STATE_READY");
    return pack;
}

static uint16_t pack_index_of(const NtPackMeta *pack) { return (uint16_t)(pack - s_resource.packs); }

/* ---- Slot map helpers ---- */

static uint32_t slot_map_find(uint64_t resource_id) {
    uint32_t idx = (uint32_t)(resource_id % (uint64_t)NT_SLOT_MAP_SIZE);
    for (uint32_t i = 0; i < NT_SLOT_MAP_SIZE; i++) {
        uint32_t si = s_resource.slot_map[idx];
        if (si == 0) {
            return 0;
        }
        if (s_resource.slots[si].resource_id == resource_id) {
            return si;
        }
        idx = (idx + 1U) % NT_SLOT_MAP_SIZE;
    }
    return 0;
}

static void slot_map_insert(uint64_t resource_id, uint32_t slot_index) {
    uint32_t idx = (uint32_t)(resource_id % (uint64_t)NT_SLOT_MAP_SIZE);
    for (uint32_t i = 0; i < NT_SLOT_MAP_SIZE; i++) {
        if (s_resource.slot_map[idx] == 0) {
            s_resource.slot_map[idx] = slot_index;
            return;
        }
        idx = (idx + 1U) % NT_SLOT_MAP_SIZE;
    }
}

/* ---- Time helper ---- */

static uint32_t resource_get_time_ms(void) { return (uint32_t)(nt_time_now() * 1000.0); }

/* ---- Asset header check ---- */

/* Every activator payload starts with its type's {u32 magic; u16 version}. */
_Static_assert(offsetof(NtMeshAssetHeader, version) == 4 && offsetof(NtTextureAssetHeader, version) == 4 && offsetof(NtShaderCodeHeader, version) == 4 && offsetof(NtAtlasHeader, version) == 4 &&
                   offsetof(NtSklHeader, version) == 4 && offsetof(NtSknHeader, version) == 4 && offsetof(NtAnmHeader, version) == 4 && offsetof(NtBlobAssetHeader, version) == 4,
               "asset headers share the {u32 magic; u16 version} prefix");
static const struct {
    uint32_t magic;
    uint32_t header_size;
    uint16_t version;
    bool gpu;   /* activate makes GPU objects: nt_resource_restore_gpu retires them */
    bool input; /* bytes another object reads: never activated or put under a name */
} s_asset_headers[NT_ASSET_LAST + 1] = {
    [NT_ASSET_MESH] = {NT_MESH_MAGIC, sizeof(NtMeshAssetHeader), NT_MESH_VERSION, true, false},
    [NT_ASSET_TEXTURE] = {NT_TEXTURE_MAGIC, sizeof(NtTextureAssetHeader), NT_TEXTURE_VERSION, true, false},
    [NT_ASSET_SHADER_CODE] = {NT_SHADER_CODE_MAGIC, sizeof(NtShaderCodeHeader), NT_SHADER_CODE_VERSION, true, false},
    [NT_ASSET_BLOB] = {NT_BLOB_MAGIC, sizeof(NtBlobAssetHeader), NT_BLOB_VERSION, false, false},
    /* nt_font_fill checks the font header. */
    [NT_ASSET_FONT] = {0, 0, 0, false, true},
    /* The atlas owns its page textures: context loss rebuilds it. */
    [NT_ASSET_ATLAS] = {NT_ATLAS_MAGIC, sizeof(NtAtlasHeader), NT_ATLAS_VERSION, true, false},
    [NT_ASSET_SKELETON] = {NT_SKL_MAGIC, sizeof(NtSklHeader), NT_SKELETAL_FORMAT_VERSION, false, false},
    [NT_ASSET_SKIN_BINDING] = {NT_SKN_MAGIC, sizeof(NtSknHeader), NT_SKELETAL_FORMAT_VERSION, false, false},
    [NT_ASSET_CLIP] = {NT_ANM_MAGIC, sizeof(NtAnmHeader), NT_SKELETAL_FORMAT_VERSION, false, false},
    [NT_ASSET_ATLAS_PAGE] = {NT_TEXTURE_MAGIC, sizeof(NtTextureAssetHeader), NT_TEXTURE_VERSION, false, true},
};

/* A game may also bind objects of its own types above NT_ASSET_LAST. 0 is no type. */
static bool asset_type_is_input(uint8_t asset_type) {
    NT_ASSERT(asset_type != 0 && asset_type < NT_RESOURCE_MAX_ASSET_TYPES && "asset type out of range");
    return asset_type <= NT_ASSET_LAST && s_asset_headers[asset_type].input;
}

/* A mismatch means a stale pack: rebuild packs after a format change. */
static void asset_header_check(const NtAssetMeta *meta, const uint8_t *data) {
    const uint8_t atype = meta->asset_type;
    NT_ASSERT(meta->size >= s_asset_headers[atype].header_size && "asset shorter than its header -- rebuild packs");
    uint32_t magic;
    uint16_t version;
    memcpy(&magic, data, sizeof magic);
    memcpy(&version, data + sizeof magic, sizeof version);
    NT_ASSERT(magic == s_asset_headers[atype].magic && version == s_asset_headers[atype].version && "asset magic or version mismatch -- rebuild packs");
}

/* ---- Asset records ---- */

/* The object goes; a later assign starts the record over. */
static void asset_release(NtAssetMeta *meta) {
    if (meta->state == NT_ASSET_STATE_READY) {
        s_resource.types[meta->asset_type].deactivate(meta->runtime_handle);
    }
    meta->state = NT_ASSET_STATE_REGISTERED;
    meta->runtime_handle = 0;
}

static void asset_create(NtAssetMeta *meta) {
    const NtPackMeta *pack = &s_resource.packs[meta->pack_index];
    const uint8_t *data = pack->blob + meta->offset;
    asset_header_check(meta, data);
    s_resource.activating_pack = pack;
    meta->runtime_handle = s_resource.types[meta->asset_type].activate(data, meta->size);
    s_resource.activating_pack = NULL;
    meta->state = meta->runtime_handle != 0 ? NT_ASSET_STATE_READY : NT_ASSET_STATE_FAILED;
}

/* ---- Pack bytes and I/O ---- */

static uint32_t pack_checksum(const uint8_t *blob, uint32_t blob_size) { return (uint32_t)nt_hash64(blob + NT_PACK_CHECKSUM_START, blob_size - NT_PACK_CHECKSUM_START).value; }

/* Drops the resident bytes and the request that brings them. */
static void pack_drop_bytes(NtPackMeta *pack) {
    if (pack->io_request_id != 0) {
#ifdef NT_PLATFORM_WEB
        nt_http_free((nt_http_request_t){.id = pack->io_request_id});
#else
        nt_fs_free((nt_fs_request_t){.id = pack->io_request_id});
#endif
        pack->io_request_id = 0;
    }
    if (pack->path != NULL) {
        free((void *)pack->blob);
    }
    pack->blob = NULL;
}

/* Gives up on the pack's bytes. Live assets stay; the ones that waited fail until a new assign or a context restore. */
static void pack_fail(NtPackMeta *pack) {
    pack->pack_state = NT_PACK_STATE_FAILED;
    for (uint32_t i = 0; i < s_resource.asset_hwm; i++) {
        NtAssetMeta *meta = &s_resource.assets[i];
        if (meta->resource_id != 0 && meta->pack_index == pack_index_of(pack) && meta->state == NT_ASSET_STATE_REGISTERED) {
            meta->state = NT_ASSET_STATE_FAILED;
        }
    }
}

static void pack_attempt_failed(NtPackMeta *pack) {
    if (s_resource.retry_max_attempts != 0 && pack->attempt_count >= s_resource.retry_max_attempts) {
        NT_LOG_ERROR("pack 0x%08X FAILED after %u attempts", pack->pack_id, pack->attempt_count);
        pack_fail(pack);
        return;
    }
    if (pack->retry_delay_ms == 0) {
        pack->retry_delay_ms = s_resource.retry_base_delay_ms;
    } else {
        pack->retry_delay_ms = (uint32_t)((float)pack->retry_delay_ms * 1.5F);
        if (pack->retry_delay_ms > s_resource.retry_max_delay_ms) {
            pack->retry_delay_ms = s_resource.retry_max_delay_ms;
        }
    }
    pack->retry_time_ms = resource_get_time_ms() + pack->retry_delay_ms;
    NT_LOG_INFO("pack 0x%08X attempt %u, retry in %ums", pack->pack_id, pack->attempt_count, pack->retry_delay_ms);
}

static void pack_attempt(NtPackMeta *pack) {
    pack->attempt_count++;
#ifdef NT_PLATFORM_WEB
    pack->io_request_id = nt_http_request_ex(pack->path, &(nt_http_options_t){.idle_timeout_ms = s_resource.http_idle_timeout_ms}).id;
#else
    pack->io_request_id = nt_fs_read_file(pack->path).id;
#endif
    if (pack->io_request_id == 0) {
        /* All I/O slots busy, as when one context restore rereads every closed pack: an ordinary failed attempt. */
        pack_attempt_failed(pack);
    }
}

/* First read or reread, with a fresh series of attempts. LOADING lasts until bytes or FAILED, so a pack never has two requests. */
static void pack_load(NtPackMeta *pack) {
    NT_LOG_INFO("loading pack 0x%08X from %s", pack->pack_id, pack->path);
    pack->pack_state = NT_PACK_STATE_LOADING;
    pack->attempt_count = 0;
    pack->retry_delay_ms = 0;
    pack->bytes_received = 0;
    pack->bytes_total = 0;
    pack_attempt(pack);
}

/* True when the request ended; *blob stays NULL unless it brought bytes. */
static bool pack_io_done(NtPackMeta *pack, uint8_t **blob, uint32_t *blob_size) {
#ifdef NT_PLATFORM_WEB
    const nt_http_request_t req = {.id = pack->io_request_id};
    const nt_http_state_t state = nt_http_state(req);
    nt_http_progress(req, &pack->bytes_received, &pack->bytes_total);
    if (state != NT_HTTP_STATE_DONE && state != NT_HTTP_STATE_FAILED) {
        return false;
    }
    if (state == NT_HTTP_STATE_DONE) {
        /* DONE means a full response, any status: a 404 body is not a pack */
        const uint16_t status = nt_http_status(req);
        if (status / 100 == 2) {
            *blob = nt_http_take_data(req, blob_size);
        } else {
            NT_LOG_ERROR("pack 0x%08X http status %u", pack->pack_id, status);
        }
    }
    nt_http_free(req);
#else
    const nt_fs_request_t req = {.id = pack->io_request_id};
    const nt_fs_state_t state = nt_fs_state(req);
    if (state != NT_FS_STATE_DONE && state != NT_FS_STATE_FAILED) {
        return false;
    }
    if (state == NT_FS_STATE_DONE) {
        *blob = nt_fs_take_data(req, blob_size);
    }
    nt_fs_free(req);
#endif
    pack->io_request_id = 0;
    return true;
}

/* ---- Pack parsing ---- */

/* First read: registers the pack's list. False leaves the pack untouched. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool pack_parse(NtPackMeta *pack, const uint8_t *blob, uint32_t blob_size) {
#if NT_RESOURCE_TIMING_ENABLED
    double parse_start = nt_time_now();
#endif
    bool parsed = false;

    /* Not a pack, or damaged bytes: the only recoverable rejections, taken before any state changes. */
    const NtPackHeader *h = (const NtPackHeader *)blob;
    if (blob_size < sizeof(NtPackHeader) || h->magic != NT_PACK_MAGIC) {
        NT_LOG_ERROR("pack 0x%08X: not a pack", pack->pack_id);
        goto parse_done;
    }
    if (pack_checksum(blob, blob_size) != h->checksum) {
        NT_LOG_ERROR("pack 0x%08X: checksum mismatch", pack->pack_id);
        goto parse_done;
    }

    /* The checksum matched, so the bytes are builder output: a wrong version is a stale pack, a bad manifest a builder bug. */
    NT_ASSERT(h->version == NT_PACK_VERSION && "pack version mismatch -- rebuild packs");
    const NtAssetEntry *entries = (const NtAssetEntry *)(blob + sizeof(NtPackHeader));
    uint32_t data_start = (uint32_t)sizeof(NtPackHeader) + ((uint32_t)h->asset_count * (uint32_t)sizeof(NtAssetEntry));
    NT_ASSERT(data_start <= blob_size && "manifest outside pack");
    NT_ASSERT(h->asset_count <= s_resource.free_asset_count);
    uint32_t old_top = s_resource.free_asset_count;
    s_resource.free_asset_count -= h->asset_count;
    /* The reserved suffix maps manifest ordinals until parsing ends; no callbacks run here. */
    for (uint32_t i = 0; i < h->asset_count; i++) {
        const NtAssetEntry *entry = &entries[i];
        NT_ASSERT(entry->asset_type >= NT_ASSET_MESH && entry->asset_type <= NT_ASSET_LAST && "unsupported asset type");
        NT_ASSERT(entry->offset >= data_start && entry->size <= blob_size && entry->offset <= blob_size - entry->size && "entry data outside pack");
        NT_ASSERT(entry->resource_id != 0 && entry->owner_entry <= i && "invalid asset identity or owner");
        const NtAssetEntry *owner = &entries[entry->owner_entry];
        NT_ASSERT(owner->owner_entry == entry->owner_entry && owner->asset_type == entry->asset_type && owner->offset == entry->offset && owner->size == entry->size && "invalid alias owner");
        uint16_t idx = s_resource.free_assets[old_top - 1U - i];
        if (idx >= s_resource.asset_hwm) {
            s_resource.asset_hwm = (uint32_t)idx + 1;
        }
        NtAssetMeta *meta = &s_resource.assets[idx];
        *meta = (NtAssetMeta){
            .resource_id = entry->resource_id,
            .asset_type = entry->asset_type,
            .owner_asset = s_resource.free_assets[old_top - 1U - entry->owner_entry],
            .pack_index = pack_index_of(pack),
            .offset = entry->offset,
            .size = entry->size,
            .state = NT_ASSET_STATE_REGISTERED,
        };
    }

    pack->blob_size = blob_size;
    pack->checksum = h->checksum;
    parsed = true;
parse_done:
#if NT_RESOURCE_TIMING_ENABLED
    s_resource.parse_ms = (float)((nt_time_now() - parse_start) * 1000.0);
#endif
    return parsed;
}

/* Takes the bytes of a LOADING pack or of the caller. A known list keeps offsets into them, so only the same file fits it.
 * False leaves them to the caller. */
static bool pack_accept(NtPackMeta *pack, const uint8_t *blob, uint32_t blob_size) {
    if (pack->blob_size == 0) {
        if (!pack_parse(pack, blob, blob_size)) {
            return false;
        }
    } else if (blob_size != pack->blob_size || pack_checksum(blob, blob_size) != pack->checksum) {
        NT_LOG_ERROR("pack 0x%08X: the file differs from the one first read", pack->pack_id);
        return false;
    }
    pack->blob = blob;
    pack->pack_state = NT_PACK_STATE_READY;
    s_resource.dirty = true;
    return true;
}

static void packs_poll(void) {
    for (uint16_t pi = 0; pi < NT_RESOURCE_MAX_PACKS; pi++) {
        NtPackMeta *pack = &s_resource.packs[pi];
        if (pack->pack_id == 0 || pack->pack_state != NT_PACK_STATE_LOADING) {
            continue;
        }
        if (pack->io_request_id == 0) {
            if (resource_get_time_ms() >= pack->retry_time_ms) {
                pack_attempt(pack);
            }
            continue;
        }
        uint8_t *blob = NULL;
        uint32_t blob_size = 0;
        if (!pack_io_done(pack, &blob, &blob_size)) {
            continue;
        }
        /* A completed load with no bytes (204, empty file) is a failed attempt; nt_fs may hand over a non-NULL empty buffer. */
        if (blob == NULL || blob_size == 0) {
            free(blob);
            pack_attempt_failed(pack);
        } else if (pack_accept(pack, blob, blob_size)) {
            NT_LOG_INFO("pack 0x%08X loaded (%u bytes)", pack->pack_id, blob_size);
        } else {
            free(blob);
            pack_fail(pack);
        }
    }
}

/* ---- Pack records ---- */

static NtPackMeta *pack_add(nt_hash32_t pack_id) {
    for (uint16_t i = 0; i < NT_RESOURCE_MAX_PACKS; i++) {
        if (s_resource.packs[i].pack_id == 0) {
            s_resource.packs[i] = (NtPackMeta){.pack_id = pack_id.value};
            return &s_resource.packs[i];
        }
    }
    NT_ASSERT(0 && "pack records exhausted -- raise NT_RESOURCE_MAX_PACKS");
    return NULL; /* unreachable */
}

static void pack_release_source(NtPackMeta *pack) {
    pack_drop_bytes(pack);
    free(pack->path);
}

/* No name may point at the pack: its record indices are reused. */
static void pack_forget(NtPackMeta *pack) {
    for (uint32_t i = 0; i < s_resource.asset_hwm; i++) {
        NtAssetMeta *meta = &s_resource.assets[i];
        if (meta->resource_id != 0 && meta->pack_index == pack_index_of(pack)) {
            meta->resource_id = 0;
            s_resource.free_assets[s_resource.free_asset_count++] = (uint16_t)i;
        }
    }
    pack_release_source(pack);
    *pack = (NtPackMeta){0};
}

/* ---- Lifecycle ---- */

nt_result_t nt_resource_init(const nt_resource_desc_t *desc) {
    (void)desc;

    if (s_resource.initialized) {
        return NT_ERR_INIT_FAILED;
    }

    memset(&s_resource, 0, sizeof(s_resource));

    s_resource.free_asset_count = NT_RESOURCE_MAX_ASSETS;
    for (uint32_t i = 0; i < NT_RESOURCE_MAX_ASSETS; i++) {
        s_resource.free_assets[i] = (uint16_t)(NT_RESOURCE_MAX_ASSETS - 1U - i);
    }

    s_resource.slots[0] = (NtResourceSlot){.current = NT_ASSET_INDEX_NONE, .pending = NT_ASSET_INDEX_NONE};

    s_resource.activate_time_budget_ms = NT_RESOURCE_ACTIVATE_TIME_BUDGET_MS;
    s_resource.retry_max_attempts = 0; /* infinite by default */
    s_resource.retry_base_delay_ms = 500;
    s_resource.retry_max_delay_ms = 10000;

    s_resource.initialized = true;
    return NT_OK;
}

void nt_resource_shutdown(void) {
    for (uint32_t i = 0; i < s_resource.asset_hwm; i++) {
        if (s_resource.assets[i].resource_id != 0) {
            asset_release(&s_resource.assets[i]);
        }
    }
    for (uint16_t i = 0; i < NT_RESOURCE_MAX_PACKS; i++) {
        pack_release_source(&s_resource.packs[i]);
    }
    memset(&s_resource, 0, sizeof(s_resource));
}

/* ---- Step ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void names_update(void) {
    s_resource.dirty = false;
    s_resource.publication_epoch++;

    // #region release what no name needs, before creating: a level change must fit pools sized for one level
    for (uint32_t si = 1; si <= s_resource.slot_count; si++) {
        const NtResourceSlot *slot = &s_resource.slots[si];
        if (slot->current != NT_ASSET_INDEX_NONE) {
            s_resource.assets[slot->current].needed = true;
        }
        if (slot->pending != NT_ASSET_INDEX_NONE) {
            s_resource.assets[slot->pending].needed = true;
        }
    }
    bool pack_needed[NT_RESOURCE_MAX_PACKS] = {false};
    bool pack_waiting[NT_RESOURCE_MAX_PACKS] = {false}; /* holds a needed asset that is not created yet */
    for (uint32_t i = 0; i < s_resource.asset_hwm; i++) {
        NtAssetMeta *meta = &s_resource.assets[i];
        if (meta->resource_id == 0) {
            continue;
        }
        if (meta->needed) {
            pack_needed[meta->pack_index] = true;
            if (meta->state == NT_ASSET_STATE_REGISTERED) {
                pack_waiting[meta->pack_index] = true;
            }
        } else {
            asset_release(meta);
        }
        meta->needed = false;
    }
    // #endregion

    // #region packs: forget, reread, free bytes
    for (uint16_t pi = 0; pi < NT_RESOURCE_MAX_PACKS; pi++) {
        NtPackMeta *pack = &s_resource.packs[pi];
        if (pack->pack_id == 0) {
            continue;
        }
        if (pack->closed && !pack_needed[pi]) {
            pack_forget(pack);
        } else if (pack_waiting[pi] && pack->blob == NULL && pack->path != NULL && pack->pack_state != NT_PACK_STATE_LOADING) {
            pack_load(pack);
        } else if (pack->closed && !pack_waiting[pi]) {
            pack_drop_bytes(pack);
            if (pack->pack_state == NT_PACK_STATE_LOADING) {
                pack->pack_state = NT_PACK_STATE_READY; /* the reread is called off, not failed */
            }
        }
    }
    // #endregion

    // #region create within the time budget and show
    const double start = nt_time_now();
    const double budget_s = (double)s_resource.activate_time_budget_ms / 1000.0;
    uint32_t created = 0;
    bool in_budget = true;
    for (uint32_t si = 1; si <= s_resource.slot_count; si++) {
        NtResourceSlot *slot = &s_resource.slots[si];
        const uint16_t sources[2] = {slot->current, slot->pending};
        for (uint32_t k = 0; k < 2; k++) {
            if (sources[k] == NT_ASSET_INDEX_NONE) {
                continue;
            }
            NtAssetMeta *meta = &s_resource.assets[sources[k]];
            if (meta->state != NT_ASSET_STATE_REGISTERED || s_resource.packs[meta->pack_index].blob == NULL) {
                continue;
            }
            /* Another step follows: to go on past the budget, or to free the bytes of a closed pack. */
            s_resource.dirty = true;
            /* At least one asset per step, so a small budget cannot starve. */
            in_budget = in_budget && (created == 0 || budget_s <= 0.0 || nt_time_now() - start < budget_s);
            if (in_budget) {
                asset_create(meta);
                created++;
            }
        }
        if (slot->pending != NT_ASSET_INDEX_NONE && s_resource.assets[slot->pending].state == NT_ASSET_STATE_READY) {
            slot->current = slot->pending;
            slot->pending = NT_ASSET_INDEX_NONE;
            s_resource.dirty = true; /* the next step releases the replaced object */
        }
        if (slot->current != NT_ASSET_INDEX_NONE) {
            slot->runtime_handle = s_resource.assets[slot->current].runtime_handle;
        }
    }
    // #endregion
#if NT_RESOURCE_TIMING_ENABLED
    s_resource.activate_ms = (float)((nt_time_now() - start) * 1000.0);
#endif
    if (created > 0) {
        NT_LOG_INFO("created %u assets", created);
    }
}

void nt_resource_step(void) {
    NT_ASSERT(s_resource.initialized && "nt_resource is not initialized");
#if NT_RESOURCE_TIMING_ENABLED
    const double step_start = nt_time_now();
    s_resource.activate_ms = 0.0F;
#endif

    /* The only pump of nt_http, for the game's own requests too. */
    nt_http_update();
    packs_poll();
    if (s_resource.dirty) {
        names_update();
    }

#if NT_RESOURCE_TIMING_ENABLED
    s_resource.step_ms = (float)((nt_time_now() - step_start) * 1000.0);
#endif
}

/* ---- Packs ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_resource_open(nt_hash32_t pack_id, const char *path) {
    NT_ASSERT(path != NULL);
    NtPackMeta *pack = pack_find(pack_id);
    if (pack == NULL) {
        pack = pack_add(pack_id);
        const size_t path_size = strlen(path) + 1U;
        pack->path = (char *)malloc(path_size);
        NT_ASSERT(pack->path != NULL);
        memcpy(pack->path, path, path_size);
    } else {
        NT_ASSERT(pack->closed && "the pack is already open");
        NT_ASSERT(pack->path != NULL && strcmp(pack->path, path) == 0 && "one pack id names one file: names still use the assets of another file under this id");
        pack->closed = false;
    }
    if (pack->blob == NULL && pack->pack_state != NT_PACK_STATE_LOADING) {
        pack_load(pack);
    }
}

void nt_resource_open_memory(nt_hash32_t pack_id, const uint8_t *blob, uint32_t blob_size) {
    NtPackMeta *pack = pack_find(pack_id);
    if (pack == NULL) {
        pack = pack_add(pack_id);
    } else {
        NT_ASSERT(pack->closed && "the pack is already open");
        NT_ASSERT(pack->path == NULL && "one pack id names one file: names still use the assets of a file under this id");
        pack->closed = false;
    }
    if (!pack_accept(pack, blob, blob_size)) {
        pack_fail(pack);
    }
}

/* The caller takes its bytes back at close, so nothing may still need them. */
static bool pack_has_uncreated(const NtPackMeta *pack) {
    for (uint32_t si = 1; si <= s_resource.slot_count; si++) {
        const uint16_t sources[2] = {s_resource.slots[si].current, s_resource.slots[si].pending};
        for (uint32_t k = 0; k < 2; k++) {
            if (sources[k] == NT_ASSET_INDEX_NONE) {
                continue;
            }
            const NtAssetMeta *meta = &s_resource.assets[sources[k]];
            if (meta->pack_index == pack_index_of(pack) && meta->state == NT_ASSET_STATE_REGISTERED) {
                return true;
            }
        }
    }
    return false;
}

void nt_resource_close(nt_hash32_t pack_id) {
    NtPackMeta *pack = pack_find_open(pack_id);
    NT_ASSERT(pack != NULL && "close: the pack is not open");
    if (pack->blob_size == 0) {
        pack_forget(pack); /* the list was never read, so no name uses it */
        return;
    }
    if (pack->path == NULL) {
        NT_ASSERT((pack->blob == NULL || !pack_has_uncreated(pack)) && "close: an assigned asset of a memory pack is not created yet");
        pack->blob = NULL;
    }
    pack->closed = true;
    s_resource.dirty = true;
}

nt_pack_state_t nt_resource_pack_state(nt_hash32_t pack_id) {
    const NtPackMeta *pack = pack_find_open(pack_id);
    return pack != NULL ? (nt_pack_state_t)pack->pack_state : NT_PACK_STATE_NONE;
}

void nt_resource_pack_progress(nt_hash32_t pack_id, uint32_t *received, uint32_t *total) {
    const NtPackMeta *pack = pack_find_open(pack_id);
    if (received != NULL) {
        *received = pack != NULL ? pack->bytes_received : 0;
    }
    if (total != NULL) {
        *total = pack != NULL ? pack->bytes_total : 0;
    }
}

static void asset_info_fill(const NtAssetMeta *meta, nt_resource_asset_info_t *out) {
    *out = (nt_resource_asset_info_t){
        .resource_id = meta->resource_id,
        .pack_index = meta->pack_index,
        .type = meta->asset_type,
        .state = s_resource.assets[meta->owner_asset].state,
    };
}

bool nt_resource_next_asset(nt_hash32_t pack_id, uint32_t *cursor, nt_resource_asset_info_t *out) {
    const uint16_t pi = pack_index_of(pack_find_ready(pack_id));
    while (*cursor < s_resource.asset_hwm) {
        const NtAssetMeta *meta = &s_resource.assets[(*cursor)++];
        if (meta->resource_id != 0 && meta->pack_index == pi) {
            asset_info_fill(meta, out);
            return true;
        }
    }
    return false;
}

static const NtAssetMeta *pack_entry(const NtPackMeta *pack, nt_hash64_t entry_id) {
    for (uint32_t i = 0; i < s_resource.asset_hwm; i++) {
        const NtAssetMeta *meta = &s_resource.assets[i];
        if (meta->resource_id == entry_id.value && entry_id.value != 0 && meta->pack_index == pack_index_of(pack)) {
            return meta;
        }
    }
    return NULL;
}

const uint8_t *nt_resource_entry_bytes(nt_hash32_t pack_id, nt_hash64_t entry_id, uint32_t *out_size) {
    const NtPackMeta *pack = pack_find_open(pack_id);
    const NtAssetMeta *meta = pack != NULL && pack->blob != NULL ? pack_entry(pack, entry_id) : NULL;
    if (out_size != NULL) {
        *out_size = meta != NULL ? meta->size : 0;
    }
    return meta != NULL ? pack->blob + meta->offset : NULL;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
const uint8_t *nt_resource_sibling_bytes(nt_hash64_t entry_id, uint32_t *out_size) {
    NT_ASSERT(s_resource.activating_pack != NULL && "nt_resource_sibling_bytes: only inside an activator");
    const NtAssetMeta *meta = pack_entry(s_resource.activating_pack, entry_id);
    NT_ASSERT(meta != NULL && "sibling entry missing from the pack -- rebuild packs");
    NT_ASSERT(s_asset_headers[meta->asset_type].input && "sibling entry is not an input type -- rebuild packs");
    const uint8_t *data = s_resource.activating_pack->blob + meta->offset;
    asset_header_check(meta, data);
    *out_size = meta->size;
    return data;
}

/* ---- Names ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
nt_resource_t nt_resource_declare(nt_hash64_t resource_id, uint8_t asset_type) {
    NT_ASSERT(s_resource.initialized && "nt_resource is not initialized");
    NT_ASSERT(!asset_type_is_input(asset_type) && "FONT and ATLAS_PAGE entries are read by other objects, not put under names");
    NT_ASSERT(resource_id.value != 0);

    uint32_t index = slot_map_find(resource_id.value);
    if (index != 0) {
        NT_ASSERT(s_resource.slots[index].asset_type == asset_type && "the name is declared with another type");
        return (nt_resource_t){.id = index};
    }

    NT_ASSERT(s_resource.slot_count < NT_RESOURCE_MAX_SLOTS && "names exhausted -- raise NT_RESOURCE_MAX_SLOTS");
    index = ++s_resource.slot_count;
    s_resource.slots[index] = (NtResourceSlot){
        .resource_id = resource_id.value,
        .current = NT_ASSET_INDEX_NONE,
        .pending = NT_ASSET_INDEX_NONE,
        .asset_type = asset_type,
    };
    slot_map_insert(resource_id.value, index);
    return (nt_resource_t){.id = index};
}

static NtResourceSlot *slot_of(nt_resource_t res) {
    NT_ASSERT(res.id != 0 && res.id <= s_resource.slot_count && "not a declared resource handle");
    return &s_resource.slots[res.id];
}

static void slot_assign(NtResourceSlot *slot, const NtAssetMeta *meta) {
    NT_ASSERT(meta->asset_type == slot->asset_type && "the name and the asset have different types");
    NT_ASSERT(s_resource.types[meta->asset_type].activate != NULL && "no activator registered for this asset type");
    NtAssetMeta *owner = &s_resource.assets[meta->owner_asset];
    if (owner->state == NT_ASSET_STATE_FAILED) {
        owner->state = NT_ASSET_STATE_REGISTERED; /* assigning again tries again */
        s_resource.dirty = true;
    }
    const uint16_t pending = slot->current == meta->owner_asset ? NT_ASSET_INDEX_NONE : meta->owner_asset;
    if (slot->pending != pending) {
        slot->pending = pending;
        s_resource.dirty = true;
    }
}

void nt_resource_assign(nt_resource_t res, nt_hash32_t pack_id, nt_hash64_t entry_id) {
    const NtAssetMeta *meta = pack_entry(pack_find_ready(pack_id), entry_id);
    NT_ASSERT(meta != NULL && "assign: no such entry in the pack");
    slot_assign(slot_of(res), meta);
}

void nt_resource_assign_all(nt_hash32_t pack_id) {
    const uint16_t pi = pack_index_of(pack_find_ready(pack_id));
    for (uint32_t i = 0; i < s_resource.asset_hwm; i++) {
        const NtAssetMeta *meta = &s_resource.assets[i];
        if (meta->resource_id != 0 && meta->pack_index == pi && !s_asset_headers[meta->asset_type].input) {
            slot_assign(slot_of(nt_resource_declare((nt_hash64_t){meta->resource_id}, meta->asset_type)), meta);
        }
    }
}

void nt_resource_bind(nt_resource_t res, uint32_t runtime_handle) {
    NtResourceSlot *slot = slot_of(res);
    if (slot->current == NT_ASSET_INDEX_NONE && slot->pending == NT_ASSET_INDEX_NONE && slot->runtime_handle == runtime_handle) {
        return;
    }
    slot->current = NT_ASSET_INDEX_NONE;
    slot->pending = NT_ASSET_INDEX_NONE;
    slot->runtime_handle = runtime_handle;
    s_resource.dirty = true;
}

void nt_resource_clear(nt_resource_t res) { nt_resource_bind(res, 0); }

void nt_resource_clear_all(nt_hash32_t pack_id) {
    const NtPackMeta *pack = pack_find(pack_id);
    if (pack == NULL) {
        return; /* a closed pack is forgotten once its last name leaves */
    }
    const uint16_t pi = pack_index_of(pack);
    for (uint32_t si = 1; si <= s_resource.slot_count; si++) {
        NtResourceSlot *slot = &s_resource.slots[si];
        if (slot->pending != NT_ASSET_INDEX_NONE && s_resource.assets[slot->pending].pack_index == pi) {
            slot->pending = NT_ASSET_INDEX_NONE;
        }
        if (slot->current != NT_ASSET_INDEX_NONE && s_resource.assets[slot->current].pack_index == pi) {
            slot->current = NT_ASSET_INDEX_NONE;
            slot->runtime_handle = 0;
        }
    }
    s_resource.dirty = true;
}

void nt_resource_set_placeholder_texture(nt_resource_t res) {
    NT_ASSERT((res.id == 0 || slot_of(res)->asset_type == NT_ASSET_TEXTURE) && "the placeholder must be a texture");
    if (s_resource.placeholder_slot != res.id) {
        s_resource.placeholder_slot = res.id;
        s_resource.dirty = true;
    }
}

uint32_t nt_resource_get(nt_resource_t handle) {
    NT_ASSERT(handle.id <= s_resource.slot_count && "not a declared resource handle");
    const NtResourceSlot *slot = &s_resource.slots[handle.id];
    if (slot->runtime_handle == 0 && slot->asset_type == NT_ASSET_TEXTURE) {
        return s_resource.slots[s_resource.placeholder_slot].runtime_handle;
    }
    return slot->runtime_handle;
}

bool nt_resource_is_ready(nt_resource_t handle) {
    NT_ASSERT(handle.id <= s_resource.slot_count && "not a declared resource handle");
    return s_resource.slots[handle.id].runtime_handle != 0;
}

nt_asset_state_t nt_resource_get_state(nt_resource_t handle) {
    NT_ASSERT(handle.id <= s_resource.slot_count && "not a declared resource handle");
    const NtResourceSlot *slot = &s_resource.slots[handle.id];
    if (slot->runtime_handle != 0) {
        return NT_ASSET_STATE_READY;
    }
    const uint16_t source = slot->pending != NT_ASSET_INDEX_NONE ? slot->pending : slot->current;
    return source != NT_ASSET_INDEX_NONE ? (nt_asset_state_t)s_resource.assets[source].state : NT_ASSET_STATE_REGISTERED;
}

uint8_t nt_resource_get_asset_type(nt_resource_t handle) {
    NT_ASSERT(handle.id <= s_resource.slot_count && "not a declared resource handle");
    return s_resource.slots[handle.id].asset_type;
}

uint32_t nt_resource_publication_epoch(void) { return s_resource.publication_epoch; }

/* ---- Enumeration accessors: emit compact POD over the internal store ---- */

uint16_t nt_resource_pack_count(void) {
    uint16_t count = 0;
    for (uint16_t i = 0; i < NT_RESOURCE_MAX_PACKS; i++) {
        if (s_resource.packs[i].pack_id != 0) {
            count++;
        }
    }
    return count;
}

bool nt_resource_pack_info(uint16_t i, nt_resource_pack_info_t *out) {
    if (!out) {
        return false;
    }
    uint16_t seen = 0;
    for (uint16_t slot = 0; slot < NT_RESOURCE_MAX_PACKS; slot++) {
        const NtPackMeta *pack = &s_resource.packs[slot];
        if (pack->pack_id == 0) {
            continue;
        }
        if (seen == i) {
            uint16_t asset_count = 0;
            for (uint32_t a = 0; a < s_resource.asset_hwm; a++) {
                if (s_resource.assets[a].resource_id != 0 && s_resource.assets[a].pack_index == slot) {
                    asset_count++;
                }
            }
            *out = (nt_resource_pack_info_t){
                .id = pack->pack_id,
                .pack_index = slot, /* raw packs[] slot — matches NtAssetMeta.pack_index space */
                .asset_count = asset_count,
                .state = pack->pack_state,
                .closed = pack->closed,
            };
            return true;
        }
        seen++;
    }
    return false;
}

uint16_t nt_resource_asset_count(void) {
    uint16_t count = 0;
    for (uint32_t a = 0; a < s_resource.asset_hwm; a++) {
        if (s_resource.assets[a].resource_id != 0) {
            count++;
        }
    }
    return count;
}

bool nt_resource_asset_info(uint16_t i, nt_resource_asset_info_t *out) {
    if (!out) {
        return false;
    }
    uint16_t seen = 0;
    for (uint32_t a = 0; a < s_resource.asset_hwm; a++) {
        const NtAssetMeta *meta = &s_resource.assets[a];
        if (meta->resource_id == 0) {
            continue;
        }
        if (seen == i) {
            asset_info_fill(meta, out);
            return true;
        }
        seen++;
    }
    return false;
}

#if NT_INTROSPECT_ENABLED
uint64_t nt_resource_source_of(uint8_t asset_type, uint32_t runtime_handle) {
    if (runtime_handle == 0) {
        return 0;
    }
    /* Scan the canonical slot table (no separate index to desync). A name shows one runtime handle; handles are unique per gfx object, so the first match is the source. */
    for (uint32_t si = 1; si <= s_resource.slot_count; si++) {
        const NtResourceSlot *slot = &s_resource.slots[si];
        if (slot->asset_type == asset_type && slot->runtime_handle == runtime_handle) {
            return slot->resource_id;
        }
    }
    return 0;
}
#endif

/* ---- Type registration ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void nt_resource_register_type(uint8_t asset_type, const nt_resource_type_desc_t *desc) {
    NT_ASSERT(s_resource.initialized && "nt_resource is not initialized");
    NT_ASSERT(!asset_type_is_input(asset_type) && "FONT and ATLAS_PAGE entries have no activator");
    NT_ASSERT(desc != NULL && desc->activate != NULL && desc->deactivate != NULL && "a type needs both callbacks");
    NT_ASSERT(s_resource.types[asset_type].activate == NULL && "the type is already registered");
    s_resource.types[asset_type] = *desc;
}

/* ---- Activation time budget ---- */

void nt_resource_set_activate_time_budget(float max_ms) { s_resource.activate_time_budget_ms = max_ms; }

/* ---- Retry policy ---- */

void nt_resource_set_retry_policy(uint32_t max_attempts, uint32_t base_delay_ms, uint32_t max_delay_ms) {
    s_resource.retry_max_attempts = max_attempts;
    s_resource.retry_base_delay_ms = base_delay_ms;
    s_resource.retry_max_delay_ms = max_delay_ms;
}

void nt_resource_set_http_idle_timeout(uint32_t idle_timeout_ms) { s_resource.http_idle_timeout_ms = idle_timeout_ms; }

/* ---- Context loss recovery ---- */

void nt_resource_restore_gpu(void) {
    /* FAILED ones too: the loss may be why they failed. Whether a closed pack is reread is up to the next step. */
    for (uint32_t i = 0; i < s_resource.asset_hwm; i++) {
        NtAssetMeta *meta = &s_resource.assets[i];
        if (meta->resource_id != 0 && s_asset_headers[meta->asset_type].gpu) {
            asset_release(meta);
        }
    }
    for (uint32_t si = 1; si <= s_resource.slot_count; si++) {
        NtResourceSlot *slot = &s_resource.slots[si];
        if (slot->current != NT_ASSET_INDEX_NONE) {
            slot->runtime_handle = s_resource.assets[slot->current].runtime_handle;
        }
    }
    s_resource.publication_epoch++;
    s_resource.dirty = true;
}

/* ---- Debug: dump loaded pack contents to log ---- */

void nt_resource_dump_pack(nt_hash32_t pack_id) {
#if NT_LOG_MIN_LEVEL < 3
    const NtPackMeta *pack = pack_find_open(pack_id);
    if (pack == NULL) {
        NT_LOG_ERROR("dump_pack: not open");
        return;
    }

#if NT_LOG_MIN_LEVEL == 0
    NT_LOG_INFO("  Pack 0x%08X  state=%d  blob=%s (%u bytes)", pack->pack_id, (int)pack->pack_state, pack->blob ? "yes" : "no", pack->blob_size);

    if (!pack->blob) {
        NT_LOG_INFO("  (no blob data to dump)");
        return;
    }

    const NtPackHeader *h = (const NtPackHeader *)pack->blob;
    const NtAssetEntry *entries = (const NtAssetEntry *)(pack->blob + sizeof(NtPackHeader));
    for (uint32_t i = 0; i < h->asset_count; i++) {
        const char *tname = "???";
        switch (entries[i].asset_type) {
        case NT_ASSET_MESH:
            tname = "mesh";
            break;
        case NT_ASSET_TEXTURE:
            tname = "texture";
            break;
        case NT_ASSET_SHADER_CODE:
            tname = "shader";
            break;
        case NT_ASSET_BLOB:
            tname = "blob";
            break;
        case NT_ASSET_FONT:
            tname = "font";
            break;
        case NT_ASSET_ATLAS:
            tname = "atlas";
            break;
        case NT_ASSET_SKELETON:
            tname = "skeleton";
            break;
        case NT_ASSET_SKIN_BINDING:
            tname = "skin";
            break;
        case NT_ASSET_CLIP:
            tname = "clip";
            break;
        case NT_ASSET_ATLAS_PAGE:
            tname = "page";
            break;
        default:
            break;
        }
        NT_LOG_INFO("    [%u] 0x%016" PRIX64 "  %-8s  %u bytes", i, entries[i].resource_id, tname, entries[i].size);
    }
#endif
#else
    (void)pack_id;
#endif
}
