#ifndef NT_RESOURCE_INTERNAL_H
#define NT_RESOURCE_INTERNAL_H

#include "resource/nt_resource.h"

#include <stdint.h>

#include "nt_pack_format.h"

#define NT_RESOURCE_MAX_ASSET_TYPES 16

/* The registry indexes by asset type, so a new type must not outgrow it. */
_Static_assert(NT_ASSET_LAST < NT_RESOURCE_MAX_ASSET_TYPES, "NT_RESOURCE_MAX_ASSET_TYPES must exceed the highest asset type");

/* No asset record. NT_RESOURCE_MAX_ASSETS <= UINT16_MAX keeps it out of the index range. */
#define NT_ASSET_INDEX_NONE UINT16_MAX

/* ---- One entry of a pack's list ---- */

typedef struct {
    uint64_t resource_id;    /* nt_hash64 value of the entry name, 0 = free record */
    uint32_t offset;         /* byte offset in pack blob */
    uint32_t size;           /* asset data size in bytes */
    uint32_t runtime_handle; /* object made by the type's activator, 0 = none */
    uint16_t owner_asset;    /* canonical record index; self for owners */
    uint16_t pack_index;     /* index into packs[] array */
    uint8_t asset_type;      /* nt_asset_type_t */
    uint8_t state;           /* nt_asset_state_t; aliases never leave REGISTERED while their pack is readable */
    bool needed;             /* a name points here; valid only inside nt_resource_step */
} NtAssetMeta;

/* ---- One pack: a file or caller bytes with a list of assets ---- */

typedef struct {
    uint32_t pack_id;    /* nt_hash32 value of pack name, 0 = free record */
    uint8_t pack_state;  /* nt_pack_state_t */
    bool closed;         /* the game closed it; the record stays while a name uses one of its assets */
    const uint8_t *blob; /* pack bytes, NULL while they are not resident */
    uint32_t blob_size;  /* size from the first parse, 0 = the list was never read */
    uint32_t checksum;   /* from the first parse; a reread must match it */
    char *path;          /* owned copy for retries and rereads; NULL = caller bytes, never freed or reread */
    uint32_t bytes_received;
    uint32_t bytes_total;
    /* LOADING: a request in flight, or 0 while waiting for the next attempt */
    uint32_t io_request_id; /* nt_http (web) or nt_fs (native) handle.id */
    uint32_t attempt_count;
    uint32_t retry_delay_ms;
    uint32_t retry_time_ms; /* wall clock ms of the next attempt */
} NtPackMeta;

/* ---- One name the game declared ---- */

typedef struct {
    uint64_t resource_id;    /* nt_hash64 value of the name */
    uint32_t runtime_handle; /* what the game sees; 0 = nothing */
    uint16_t current;        /* record whose object is shown; NT_ASSET_INDEX_NONE for a bound object or an empty name */
    uint16_t pending;        /* assigned record not shown yet, or NT_ASSET_INDEX_NONE */
    uint8_t asset_type;      /* nt_asset_type_t */
} NtResourceSlot;

#endif /* NT_RESOURCE_INTERNAL_H */
