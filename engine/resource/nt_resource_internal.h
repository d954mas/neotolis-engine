#ifndef NT_RESOURCE_INTERNAL_H
#define NT_RESOURCE_INTERNAL_H

#include "resource/nt_resource.h"

#include <stdint.h>

#include "nt_pack_format.h"

#define NT_RESOURCE_MAX_ASSET_TYPES 16

/* The registry indexes by asset type, so a new type must not outgrow it. */
_Static_assert(NT_ASSET_LAST < NT_RESOURCE_MAX_ASSET_TYPES, "NT_RESOURCE_MAX_ASSET_TYPES must exceed the highest asset type");

/* ---- One entry of a pack's list ---- */

typedef struct NtAssetMeta {
    uint64_t resource_id;      /* nt_hash64 value of the entry name */
    uint32_t offset;           /* byte offset in pack blob */
    uint32_t size;             /* asset data size in bytes */
    uint32_t runtime_handle;   /* object made by the type's activator, 0 = none */
    struct NtAssetMeta *owner; /* canonical record; self for owners */
    struct NtPackMeta *pack;
    uint8_t asset_type; /* nt_asset_type_t */
    uint8_t state;      /* nt_asset_state_t; meaningful for owners only */
    bool needed;        /* a name points here; valid only inside nt_resource_step */
} NtAssetMeta;

/* ---- One pack: a file or bytes from memory with a list of assets ---- */

typedef struct NtPackMeta {
    uint32_t pack_id;    /* nt_hash32 value of pack name, 0 = free record */
    uint8_t pack_state;  /* nt_pack_state_t */
    bool closed;         /* the game closed it; the record stays while a name uses one of its assets */
    uint8_t *blob;       /* owned pack bytes, NULL while they are not resident */
    uint32_t blob_size;  /* size from the first parse, 0 = the list was never read */
    uint32_t checksum;   /* from the first parse; a reread must match it */
    NtAssetMeta *assets; /* the list, allocated by the first read */
    uint32_t asset_count;
    char *path; /* owned copy for retries and rereads; NULL = opened from memory, nothing to reread */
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
    NtAssetMeta *current;    /* record whose object is shown; NULL for a bound object or an empty name */
    NtAssetMeta *pending;    /* assigned record not shown yet, or NULL */
    uint8_t asset_type;      /* nt_asset_type_t */
} NtResourceSlot;

#endif /* NT_RESOURCE_INTERNAL_H */
