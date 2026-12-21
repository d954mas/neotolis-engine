#ifndef NT_RESOURCE_H
#define NT_RESOURCE_H

#include "core/nt_platform.h"
#include "core/nt_types.h"
#include "hash/nt_hash.h"

/* ---- Compile-time limits (overridable via -D) ---- */

#ifndef NT_RESOURCE_MAX_PACKS
#define NT_RESOURCE_MAX_PACKS 16
#endif

#ifndef NT_RESOURCE_MAX_ASSETS
#define NT_RESOURCE_MAX_ASSETS 2048
#endif

/* nt_resource_pack_count()/_asset_count() return uint16_t, so an override past UINT16_MAX would wrap. */
_Static_assert(NT_RESOURCE_MAX_PACKS > 0 && NT_RESOURCE_MAX_PACKS <= UINT16_MAX, "NT_RESOURCE_MAX_PACKS must be in (0, UINT16_MAX]");
_Static_assert(NT_RESOURCE_MAX_ASSETS > 0 && NT_RESOURCE_MAX_ASSETS <= UINT16_MAX, "NT_RESOURCE_MAX_ASSETS must be in (0, UINT16_MAX]");

#ifndef NT_RESOURCE_MAX_SLOTS
#define NT_RESOURCE_MAX_SLOTS 2048
#endif

/* The slot map reserves two buckets per requested resource. */
_Static_assert(NT_RESOURCE_MAX_SLOTS > 0 && NT_RESOURCE_MAX_SLOTS <= UINT32_MAX / 2U, "NT_RESOURCE_MAX_SLOTS must be in [1, UINT32_MAX / 2]");

/* ---- Activation time budget (ms per nt_resource_step call) ---- */

#ifndef NT_RESOURCE_ACTIVATE_TIME_BUDGET_MS
#define NT_RESOURCE_ACTIVATE_TIME_BUDGET_MS 8.0f
#endif

/* ---- Pack state (game-visible for polling) ---- */

typedef enum {
    NT_PACK_STATE_NONE = 0,    /* not loaded */
    NT_PACK_STATE_REQUESTED,   /* I/O request issued */
    NT_PACK_STATE_DOWNLOADING, /* receiving data (progress available) */
    NT_PACK_STATE_LOADED,      /* data received, not yet parsed */
    NT_PACK_STATE_READY,       /* parsed, assets registered */
    NT_PACK_STATE_FAILED,      /* load failed (may retry) */
} nt_pack_state_t;

/* Stable slot index from request until resource shutdown; unmount/reload changes only the provider.
 * Never retain handles across shutdown/init: an index may be assigned to a different name. */

typedef struct {
    uint32_t id;
} nt_resource_t;

#define NT_RESOURCE_INVALID ((nt_resource_t){0})

/* ---- Activator callback types ---- */

/* Callbacks must not step or mutate resource lifecycle/registrations: traversal borrows registry state.
 * Resource access uses callback arguments and explicitly callback-safe APIs, such as find.
 * Only on_post_resolve may also request/get, after publication. */

typedef uint32_t (*nt_activate_fn)(const uint8_t *data, uint32_t size);
typedef void (*nt_deactivate_fn)(uint32_t runtime_handle);
/* Borrowed pack bytes; NULL for virtual winners or an evicted blob. Never free or mutate.
 * Non-NULL bytes are valid only during the callback; copy anything retained. */
typedef void (*nt_resolve_fn)(const uint8_t *data, uint32_t size, uint32_t runtime_handle, void **user_data);
typedef void (*nt_cleanup_fn)(void *user_data);
typedef void (*nt_post_resolve_fn)(const uint8_t *data, uint32_t size, nt_resource_t handle, uint32_t runtime_handle, void *user_data);

/* ---- Resolve behavior flags ----
 *
 * Asset types that derive persistent auxiliary state from pack bytes (atlas,
 * future similar assets) can opt into deferred publish:
 *   - the highest-priority READY asset remains the target winner
 *   - the published winner stays on the best currently usable asset
 *   - when the target needs aux data but its blob is missing, the slot is not
 *     published as READY until aux state is synchronized, and the pack is
 *     scheduled for immediate re-download
 */
typedef enum {
    NT_RESOURCE_BEHAVIOR_NONE = 0,
    NT_RESOURCE_BEHAVIOR_AUX_BACKED = 1 << 0,
} nt_resource_behavior_t;

typedef struct {
    nt_activate_fn activate;
    nt_deactivate_fn deactivate;
    nt_resolve_fn on_resolve;
    nt_cleanup_fn on_cleanup;
    nt_post_resolve_fn on_post_resolve;
    uint8_t behavior_flags;
} nt_resource_type_desc_t;

/* Copies non-NULL desc; pointer borrowed only for this call. Register once per type after resource init, before the first successful file or virtual mount.
 * Duplicate or late registration asserts. on_resolve requires on_cleanup;
 * AUX_BACKED requires both.
 * Simple virtual providers need no registration. BLOB packs register nt_blob adapters. Full contract: docs/spec/assets/resource.md. */
void nt_resource_register_type(uint8_t asset_type, const nt_resource_type_desc_t *desc);

/* ---- Descriptor ---- */

typedef struct {
    uint8_t _reserved; /* placeholder for future config */
} nt_resource_desc_t;

/* ---- Lifecycle ---- */

nt_result_t nt_resource_init(const nt_resource_desc_t *desc);
void nt_resource_shutdown(void);
void nt_resource_step(void);

/* ---- Diagnostics ---- */

/* Last completed parse, including direct API calls and recoverable failures. */
float nt_resource_get_last_parse_ms(void);
/* Last initialized step; activation includes scans and CPU activator calls.
 * Nested durations must not be added. All timings start at zero and return zero with timing OFF. */
float nt_resource_get_last_activate_ms(void);
float nt_resource_get_last_step_ms(void);

/* Current non-NULL pack blobs, once per pack.
 * Available with timing OFF; excludes registry, I/O buffers and runtime assets. */
uint64_t nt_resource_get_resident_blob_bytes(void);

/* ---- Pack management ---- */

nt_result_t nt_resource_mount(nt_hash32_t pack_id, int16_t priority);
void nt_resource_unmount(nt_hash32_t pack_id);
nt_result_t nt_resource_set_priority(nt_hash32_t pack_id, int16_t new_priority);

/* ---- Pack parsing ---- */

/* A file mount accepts one parse; remount to replace data. Returns NT_ERR_INVALID_ARG and retains nothing for an unmounted
 * or already parsed pack, bytes that are not a pack, or a checksum mismatch. Verified bytes are builder output: a wrong
 * version, a manifest violation or a missing non-FONT activator asserts; register activators before mounting.
 * blob starts at a 4-byte aligned address and is read in place: the caller keeps it valid and unchanged until
 * unmount/shutdown, and it is never evicted. Asserts on an unparsed pack whose load or retry is in flight. */
nt_result_t nt_resource_parse_pack(nt_hash32_t pack_id, const uint8_t *blob, uint32_t blob_size);

/* ---- Resource access ---- */

/* Zero names, out-of-range types and FONT assert before creating a slot. */
nt_resource_t nt_resource_request(nt_hash64_t resource_id, uint8_t asset_type);

/* Bridge until the pack registry owns entry bytes.
 * Pure lookup of a named entry in one pack. No I/O, activation or resource slot.
 * Returns NULL if absent or nonresident; out_size may be NULL, receives 0 on miss.
 * Borrowed bytes remain valid until pack byte eviction, unmount or shutdown.
 * Copy/fill before then. FONT entries are inputs to nt_font_fill, not resources. */
const uint8_t *nt_resource_entry_bytes(nt_hash32_t pack_id, nt_hash64_t entry_id, uint32_t *out_size);

/* Bytes of entry_id in the resident pack that holds entry_data: an activator reads the other entries
 * of its own pack (an atlas its ATLAS_PAGE entries). Pure lookup, safe inside activators; valid as long as
 * entry_data. Asserts that the pack, the entry and its type exist and checks the entry's common header. */
const uint8_t *nt_resource_sibling_bytes(const uint8_t *entry_data, nt_hash64_t entry_id, uint8_t asset_type, uint32_t *out_size);

/* Pure lookup — returns the handle for an already-registered resource, or
 * NT_RESOURCE_INVALID if no slot exists. Never allocates a new slot.
 * Safe to call inside all resource callbacks. */
nt_resource_t nt_resource_find(nt_hash64_t resource_id);

uint32_t nt_resource_get(nt_resource_t handle);
/* READY means the published winner is usable, including synchronized auxiliary data. */
bool nt_resource_is_ready(nt_resource_t handle);
uint8_t nt_resource_get_state(nt_resource_t handle);
/* Returns the asset type (NT_ASSET_*) the slot was created for. Returns 0
 * for invalid handles. Useful for runtime type checks at API
 * boundaries (e.g. nt_atlas_*() asserting it received an atlas resource). */
uint8_t nt_resource_get_asset_type(nt_resource_t handle);
/* Advances during resolve when a published winner, state, or auxiliary payload changes,
 * and immediately on unmount, unregister, or restore_gpu when a published slot is cleared. */
uint32_t nt_resource_publication_epoch(void);

/* ---- Virtual packs ---- */

/* Virtual packs store caller-owned runtime handles; unregister/unmount never deactivate their objects. Cleanup callbacks may still release per-slot user_data.
 * Register/unregister assert on zero resource_id.
 * Re-registering an existing name requires the same asset type; a mismatch asserts before mutation.
 * Unregister is virtual-only; file assets leave through whole-pack unmount. */
nt_result_t nt_resource_create_pack(nt_hash32_t pack_id, int16_t priority);
nt_result_t nt_resource_register(nt_hash32_t pack_id, nt_hash64_t resource_id, uint8_t asset_type, uint32_t runtime_handle);
void nt_resource_unregister(nt_hash32_t pack_id, nt_hash64_t resource_id);

/* ---- Placeholder ---- */

void nt_resource_set_placeholder_texture(nt_hash64_t resource_id);

/* ---- Pack loading ---- */

/* No filesystem on web: load packs with nt_resource_load_url / nt_resource_load_auto. */
#ifndef NT_PLATFORM_WEB
nt_result_t nt_resource_load_file(nt_hash32_t pack_id, const char *path);
#endif
nt_result_t nt_resource_load_url(nt_hash32_t pack_id, const char *url);
nt_result_t nt_resource_load_auto(nt_hash32_t pack_id, const char *path);
nt_pack_state_t nt_resource_pack_state(nt_hash32_t pack_id);
void nt_resource_pack_progress(nt_hash32_t pack_id, uint32_t *received, uint32_t *total);

/* Borrowed current slot aux pointer. Returns NULL for invalid handles or
 * slots with no current aux data. Non-NULL is valid only until the next resource
 * resolve/cleanup that changes this slot, or shutdown. Resolve/cleanup callbacks
 * own mutation and freeing; caller must not free, mutate, or store it. */
const void *nt_resource_peek_user_data(nt_resource_t handle);

/* ---- Activation time budget ---- */

/* Set max milliseconds spent activating assets per nt_resource_step() call.
 * 0 = unlimited (activate all pending assets immediately).
 * Default: NT_RESOURCE_ACTIVATE_TIME_BUDGET_MS (8ms). */
void nt_resource_set_activate_time_budget(float max_ms);

/* ---- Retry policy ---- */

void nt_resource_set_retry_policy(uint32_t max_attempts, uint32_t base_delay_ms, uint32_t max_delay_ms);
/* Idle limit for HTTP pack requests issued from now on, retries included; 0 disables.
 * A stalled request fails and follows the retry policy. */
void nt_resource_set_http_idle_timeout(uint32_t idle_timeout_ms);

/* Release owned pack bytes at the end of step, after activation and AUX resolve.
 * Future activation rereads the source and releases those bytes again. Caller-owned
 * parse_pack bytes stay borrowed until unmount/shutdown. Unmounted pack asserts.
 * Fill fonts from the pack's FONT entries first: the bytes may go in the same step. */
void nt_resource_evict(nt_hash32_t pack_id);

/* ---- Context loss recovery ---- */

/* Call once when g_nt_gfx.context_restored is set, after nt_gfx_begin_frame and before this frame's nt_resource_step and first pass.
 * Every file-pack entry of a GPU type (MESH, TEXTURE, SHADER_CODE; their registrations need a deactivate), FAILED included,
 * retires its object and returns to activation; evicted packs holding such entries are reread. Their published slots
 * clear at once. CPU types and virtual packs are untouched. */
void nt_resource_restore_gpu(void);

/* ---- Debug: dump loaded pack contents to log ---- */

void nt_resource_dump_pack(nt_hash32_t pack_id);

/* ---- Enumeration accessors (compact POD; no internal struct crosses the boundary) ----
 * `state` carries the nt_pack_state_t / nt_asset_state_t numeric value verbatim;
 * the JSON layer maps it to a stable token. Accessors return false on out-of-range index. */

typedef struct {
    uint32_t id;          /* nt_hash32 value of pack name/path */
    uint16_t pack_index;  /* raw packs[] slot index — same index space as nt_resource_asset_info_t.pack_index */
    uint16_t asset_count; /* registered assets belonging to this pack */
    int16_t priority;     /* higher wins on conflict, signed */
    uint8_t state;        /* nt_pack_state_t value */
    uint8_t mounted;      /* 1 if slot is mounted */
} nt_resource_pack_info_t;

typedef struct {
    uint64_t resource_id; /* nt_hash64 value */
    uint16_t pack_index;  /* index into the pack store (packs[]) */
    uint8_t type;         /* nt_asset_type_t */
    uint8_t state;        /* nt_asset_state_t value */
} nt_resource_asset_info_t;

/* Count of mounted packs; enumeration index runs 0..count-1. */
uint16_t nt_resource_pack_count(void);
bool nt_resource_pack_info(uint16_t i, nt_resource_pack_info_t *out);

/* Count of registered assets; enumeration index runs 0..count-1. */
uint16_t nt_resource_asset_count(void);
bool nt_resource_asset_info(uint16_t i, nt_resource_asset_info_t *out);

#if NT_INTROSPECT_ENABLED
/* Dev-only: the resource_id (nt_hash64 of the asset name) that published runtime `handle` for
   `asset_type` (nt_asset_type_t), or 0 if no live slot publishes it (procedural / not resource-backed).
   O(slots) scan of the canonical slot table — no separate index, no desync; introspection only, not a
   hot path. Pair with nt_hash64_label() for the human name when NT_HASH_LABELS is built. */
uint64_t nt_resource_source_of(uint8_t asset_type, uint32_t runtime_handle);
#endif

// #region test_access
#ifdef NT_TEST_ACCESS
void nt_resource_test_set_asset_state(nt_hash64_t resource_id, uint16_t pack_index, uint8_t state, uint32_t runtime_handle);
uint8_t nt_resource_test_pack_blob_resident(uint16_t pack_index);
/* Force a pack's io_type so unmount frees its blob (simulates an I/O-owned pack for a
 * parse_pack'd blob). Value is nt_io_type_t; nonzero hands blob ownership to the resource system. */
void nt_resource_test_set_pack_io_type(uint16_t pack_index, uint8_t io_type);
#endif
// #endregion

#endif /* NT_RESOURCE_H */
