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

/* Names live until shutdown and are never reused; the slot map reserves two buckets for each. */
_Static_assert(NT_RESOURCE_MAX_SLOTS > 0 && NT_RESOURCE_MAX_SLOTS <= UINT32_MAX / 2U, "NT_RESOURCE_MAX_SLOTS must be in [1, UINT32_MAX / 2]");

/* ---- Activation time budget (ms per nt_resource_step call) ---- */

#ifndef NT_RESOURCE_ACTIVATE_TIME_BUDGET_MS
#define NT_RESOURCE_ACTIVATE_TIME_BUDGET_MS 8.0f
#endif

/* Model: a pack is a file with a list of assets; a name is what the game draws with. The game decides which
 * asset stands under a name, and an asset lives while at least one name points at it.
 * Full contract: docs/spec/assets/resource.md. */

/* ---- States ---- */

typedef enum {
    NT_PACK_STATE_NONE = 0, /* not open */
    NT_PACK_STATE_LOADING,  /* a request is in flight or waits for its next attempt */
    NT_PACK_STATE_READY,    /* the list is known and the bytes are resident: assign from it */
    NT_PACK_STATE_FAILED,   /* attempts ran out, or the bytes are not this pack; close and open to try again */
} nt_pack_state_t;

typedef enum {
    NT_ASSET_STATE_REGISTERED = 0, /* not created */
    NT_ASSET_STATE_FAILED,         /* the activator or the pack failed; assign again to try again */
    NT_ASSET_STATE_READY,          /* the object is usable */
} nt_asset_state_t;

/* Stable index of a declared name until resource shutdown; what stands under the name changes, the handle does not.
 * Never retain handles across shutdown/init: an index may be assigned to a different name. */

typedef struct {
    uint32_t id;
} nt_resource_t;

#define NT_RESOURCE_INVALID ((nt_resource_t){0})

/* ---- Activator callback types ---- */

/* Callbacks must not step or change packs, names or registrations: traversal borrows registry state. */

/* Returns the runtime handle, or 0 when a device or build limit refuses the asset. */
typedef uint32_t (*nt_activate_fn)(const uint8_t *data, uint32_t size);
/* Runs in nt_resource_step, nt_resource_restore_gpu and shutdown only. */
typedef void (*nt_deactivate_fn)(uint32_t runtime_handle);

typedef struct {
    nt_activate_fn activate;
    nt_deactivate_fn deactivate;
} nt_resource_type_desc_t;

/* Copies desc; both callbacks are required. Once per type after init, before the first assign of that type.
 * Bound objects need no registration. */
void nt_resource_register_type(uint8_t asset_type, const nt_resource_type_desc_t *desc);

/* ---- Descriptor ---- */

typedef struct {
    uint8_t _reserved; /* placeholder for future config */
} nt_resource_desc_t;

/* ---- Lifecycle ---- */

nt_result_t nt_resource_init(const nt_resource_desc_t *desc);
/* Releases every created asset and all pack bytes; bound objects stay with the game. */
void nt_resource_shutdown(void);
/* Once per frame, before the first pass and after this frame's assigns: it creates, shows and destroys objects.
 * Creates assigned assets within the time budget, switches names whose new asset is ready, releases assets no
 * name points at. A replaced asset lives until the next step, so pools need room for both. Pumps nt_http. */
void nt_resource_step(void);

/* ---- Diagnostics ---- */

/* Last completed parse, including recoverable failures. */
float nt_resource_get_last_parse_ms(void);
/* Last step; activation includes scans and CPU activator calls.
 * Nested durations must not be added. All timings start at zero and return zero with timing OFF. */
float nt_resource_get_last_activate_ms(void);
float nt_resource_get_last_step_ms(void);

/* Current non-NULL pack blobs, once per pack.
 * Available with timing OFF; excludes registry, I/O buffers and runtime assets. */
uint64_t nt_resource_get_resident_blob_bytes(void);

/* ---- Packs ---- */

/* Opens a pack by path: an HTTP request on web, a file read on native. Changes no name: wait for
 * NT_PACK_STATE_READY, then assign. The path is copied and may be read again after a context loss.
 * One id names one file. A closed pack may be opened again by the same path and keeps its assets; another path
 * asserts while the registry still remembers the pack, and so does opening an open pack. */
void nt_resource_open(nt_hash32_t pack_id, const char *path);

/* Opens a pack from complete .ntpack bytes: READY at once, or FAILED for bytes that are not a pack or are damaged.
 * blob starts at a 4-byte aligned address and is read in place: the caller keeps it valid and unchanged until close.
 * After a context loss a closed memory pack has nothing to reread: open the same bytes again, names stay assigned. */
void nt_resource_open_memory(nt_hash32_t pack_id, const uint8_t *blob, uint32_t blob_size);

/* Frees the pack's bytes once its assigned assets are created. Assets under names stay, and after a context loss the
 * engine rereads the file for them. Fill fonts first. A memory pack asserts while an assigned asset is not
 * created yet. Closing a pack that is not open asserts. */
void nt_resource_close(nt_hash32_t pack_id);

/* NONE for a closed or unknown pack. READY says nothing about assets: ask nt_resource_is_ready for a name. */
nt_pack_state_t nt_resource_pack_state(nt_hash32_t pack_id);
void nt_resource_pack_progress(nt_hash32_t pack_id, uint32_t *received, uint32_t *total);

/* Pure lookup of a named entry in an open pack. No I/O, activation or name.
 * Returns NULL if the pack is not ready or has no such entry; out_size may be NULL, receives 0 on miss.
 * Borrowed bytes remain valid until close or shutdown. FONT entries are inputs to nt_font_fill, not resources. */
const uint8_t *nt_resource_entry_bytes(nt_hash32_t pack_id, nt_hash64_t entry_id, uint32_t *out_size);

/* Inside an activator only (asserted): bytes of entry_id in the pack of the entry being activated, so an
 * atlas reads its ATLAS_PAGE entries. Valid for the activator call. Asserts that the entry exists and is
 * an input type, and checks its common header. */
const uint8_t *nt_resource_sibling_bytes(nt_hash64_t entry_id, uint32_t *out_size);

/* ---- Names ---- */

/* Declares a name and its type, or returns the handle of the declared one. Loads nothing: the name is empty until
 * assign or bind. Zero names, FONT, ATLAS_PAGE and a second type for a name assert. */
nt_resource_t nt_resource_declare(nt_hash64_t resource_id, uint8_t asset_type);

/* Puts an entry of a READY pack under a name of the same type; the entry's own name may differ. The next steps create
 * it, and until it is ready the name keeps what it shows. The last assignment wins. Assigning a failed asset tries again. */
void nt_resource_assign(nt_resource_t res, nt_hash32_t pack_id, nt_hash64_t entry_id);
/* Declares and assigns every entry of a READY pack under its own name, except FONT and ATLAS_PAGE. */
void nt_resource_assign_all(nt_hash32_t pack_id);

/* Shows an object the game owns, at once. The engine never destroys or recreates it: after a context loss bind a new
 * one. Rebinding or clearing before destroying it is up to the game. */
void nt_resource_bind(nt_resource_t res, uint32_t runtime_handle);

/* Empties a name at once: do not draw with it later in the frame. The asset is released in the next step
 * unless another name uses it. */
void nt_resource_clear(nt_resource_t res);
/* Empties every name that points at an asset of the pack, open or closed; other names stay. Unknown pack: no-op. */
void nt_resource_clear_all(nt_hash32_t pack_id);

/* An empty texture name shows this name's texture instead; it does not become ready. NT_RESOURCE_INVALID turns it off. */
void nt_resource_set_placeholder_texture(nt_resource_t res);

/* Runtime handle under the name, 0 while empty. Here and below NT_RESOURCE_INVALID reads as an empty name. */
uint32_t nt_resource_get(nt_resource_t handle);
/* The name shows its own object, not the placeholder. */
bool nt_resource_is_ready(nt_resource_t handle);
/* READY while the name shows an object, even if a newer assignment failed. */
nt_asset_state_t nt_resource_get_state(nt_resource_t handle);
/* The declared type (NT_ASSET_*); 0 for NT_RESOURCE_INVALID. */
uint8_t nt_resource_get_asset_type(nt_resource_t handle);

/* Advances in every step that did any work and in nt_resource_restore_gpu. Equal epochs mean the handles
 * read since then still name live objects; assign, bind and clear are reported by the next step. */
uint32_t nt_resource_publication_epoch(void);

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

/* ---- Context loss recovery ---- */

/* Call once when g_nt_gfx.context_restored is set, after nt_gfx_begin_frame and before this frame's nt_resource_step and first pass.
 * Destroys the dead objects of GPU types (MESH, TEXTURE, SHADER_CODE, ATLAS) and empties the names that showed them.
 * The next steps create them again under the same names, rereading closed packs. CPU types and bound objects are untouched. */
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
    uint8_t state;        /* nt_pack_state_t value; for a closed pack the outcome of its last read */
    bool closed;          /* the game closed it; names still use its assets */
} nt_resource_pack_info_t;

typedef struct {
    uint64_t resource_id; /* nt_hash64 value */
    uint16_t pack_index;  /* index into the pack store (packs[]) */
    uint8_t type;         /* nt_asset_type_t */
    uint8_t state;        /* nt_asset_state_t value */
} nt_resource_asset_info_t;

/* The assets of a READY pack, one per call: start with *cursor = 0, false ends the list. */
bool nt_resource_next_asset(nt_hash32_t pack_id, uint32_t *cursor, nt_resource_asset_info_t *out);

/* Count of open packs and closed ones still in use; enumeration index runs 0..count-1. */
uint16_t nt_resource_pack_count(void);
bool nt_resource_pack_info(uint16_t i, nt_resource_pack_info_t *out);

/* Count of registered assets; enumeration index runs 0..count-1. */
uint16_t nt_resource_asset_count(void);
bool nt_resource_asset_info(uint16_t i, nt_resource_asset_info_t *out);

#if NT_INTROSPECT_ENABLED
/* Dev-only: the resource_id (nt_hash64 of the asset name) that shows runtime `handle` for
   `asset_type` (nt_asset_type_t), or 0 if no name shows it (procedural / not resource-backed).
   O(slots) scan of the canonical slot table — no separate index, no desync; introspection only, not a
   hot path. Pair with nt_hash64_label() for the human name when NT_HASH_LABELS is built. */
uint64_t nt_resource_source_of(uint8_t asset_type, uint32_t runtime_handle);
#endif

#endif /* NT_RESOURCE_H */
