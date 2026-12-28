#ifndef NT_RESOURCE_H
#define NT_RESOURCE_H

#include "core/nt_platform.h"
#include "core/nt_types.h"
#include "hash/nt_hash.h"

/* ---- Compile-time limits (overridable via -D) ---- */

#ifndef NT_RESOURCE_MAX_PACKS
#define NT_RESOURCE_MAX_PACKS 16
#endif

/* Pack records are indexed with 16 bits. */
_Static_assert(NT_RESOURCE_MAX_PACKS > 0 && NT_RESOURCE_MAX_PACKS <= UINT16_MAX, "NT_RESOURCE_MAX_PACKS must be in (0, UINT16_MAX]");

#ifndef NT_RESOURCE_MAX_SLOTS
#define NT_RESOURCE_MAX_SLOTS 2048
#endif

/* Names live until shutdown and are never reused; the slot map reserves two buckets for each. */
_Static_assert(NT_RESOURCE_MAX_SLOTS > 0 && NT_RESOURCE_MAX_SLOTS <= UINT32_MAX / 2U, "NT_RESOURCE_MAX_SLOTS must be in [1, UINT32_MAX / 2]");

/* Model: a pack is a file with a list of assets; a name is what the game draws with. The game decides which
 * asset stands under a name, and an asset lives while at least one name points at it.
 * Full contract: docs/spec/assets/resource.md. */

/* ---- States ---- */

typedef enum {
    NT_PACK_STATE_NONE = 0, /* not open */
    NT_PACK_STATE_LOADING,  /* a request is in flight or waits for its next attempt */
    NT_PACK_STATE_READY,    /* the list is known and the bytes are resident: assign from it */
    NT_PACK_STATE_FAILED,   /* attempts ran out (they never do by default), or the bytes are not the expected pack */
} nt_pack_state_t;

typedef enum {
    NT_ASSET_STATE_NONE = 0,   /* a name with nothing assigned or bound */
    NT_ASSET_STATE_REGISTERED, /* not created yet, or for a name not shown yet */
    NT_ASSET_STATE_FAILED,     /* the activator refused it: assign again; or it waits for a FAILED pack */
    NT_ASSET_STATE_READY,      /* the object is usable */
} nt_asset_state_t;

/* A pack's handle, made by nt_resource_open. A path always gives the same handle, and a closed pack opened again keeps it.
 * {0} is a pack never opened. */
typedef struct {
    uint32_t id; /* nt_hash32 of the path */
} nt_pack_t;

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
/* Runs in nt_resource_step and shutdown only. */
typedef void (*nt_deactivate_fn)(uint32_t runtime_handle);

/* Both callbacks are required. Once per type after init, before the first assign of that type.
 * Bound objects need no registration. */
void nt_resource_register_type(uint8_t asset_type, nt_activate_fn activate, nt_deactivate_fn deactivate);

/* ---- Lifecycle ---- */

/* Asserts a second init without shutdown. The setters below need it first. */
void nt_resource_init(void);
/* Releases every created asset and all pack bytes; bound objects stay with the game. */
void nt_resource_shutdown(void);
/* Once per frame, before the first pass and after this frame's assigns: it creates, shows and destroys objects.
 * Creates assigned assets within the time budget, switches names whose new asset is ready, releases assets no
 * name points at. A replaced asset lives until the next step, so pools need room for both. */
void nt_resource_step(void);

/* ---- Packs ---- */

/* Reads a pack from a path: a URL on web, a file on native. The path is copied and is the pack's identity.
 * On web the bytes arrive only while the game calls nt_http_update. Wait for NT_PACK_STATE_READY, then assign.
 * Opening a closed pack reads its file again; an open one asserts.
 * How to take a changed file or retry a FAILED pack: docs/spec/assets/resource.md, Model. */
nt_pack_t nt_resource_open(const char *path);

/* Frees the pack's bytes once its assigned assets are created, so it may directly follow assign_all; assets under names
 * stay. Fill fonts first, and once: a font keeps its glyphs. Closing a pack that is not open asserts. */
void nt_resource_close(nt_pack_t handle);

/* NONE for a closed pack and one never opened. READY says nothing about assets: ask nt_resource_is_ready for a name. */
nt_pack_state_t nt_resource_pack_state(nt_pack_t handle);
/* Transport bytes of an open pack: the file size once READY, 0 and 0 between attempts, once closed or FAILED, and on native
 * until READY. In flight on web total may be 0 (unknown) or less than received (a compressed transfer). */
void nt_resource_pack_progress(nt_pack_t handle, uint32_t *received, uint32_t *total);

/* Pure lookup of a named entry in an open pack. No I/O, activation or name.
 * Returns NULL if the pack is not ready or has no such entry; out_size may be NULL, receives 0 on miss.
 * Asserts the magic, version and minimum size of the entry's header: a stale pack stops here, not in the reader.
 * Borrowed bytes remain valid until close or shutdown. FONT entries are inputs to nt_font_fill, not resources. */
const uint8_t *nt_resource_entry_bytes(nt_pack_t handle, nt_hash64_t entry_id, uint32_t *out_size);

/* Inside an activator only (asserted): bytes of an ATLAS_PAGE entry in the pack of the entry being activated.
 * Valid for the activator call. Asserts that the page exists and checks its common header. */
const uint8_t *nt_resource_sibling_bytes(nt_hash64_t entry_id, uint32_t *out_size);

/* ---- Names ---- */

/* Declares a name and its type, or returns the handle of the declared one. Loads nothing: the name is empty until
 * assign or bind. Zero names, FONT, ATLAS_PAGE and a second type for a name assert. */
nt_resource_t nt_resource_declare(nt_hash64_t resource_id, uint8_t asset_type);

/* Puts an entry of a READY pack under a name of the same type; the entry's own name may differ. The next steps create
 * it, and until it is ready the name keeps what it shows. The last assignment wins. Assigning a failed asset tries again. */
void nt_resource_assign(nt_resource_t res, nt_pack_t pack, nt_hash64_t entry_id);
/* Declares and assigns every entry of a READY pack under its own name, except FONT and ATLAS_PAGE. */
void nt_resource_assign_all(nt_pack_t handle);

/* Shows a runtime object the registry does not own, at once. It never destroys or recreates the object: rebind or clear
 * before its owner destroys it, and bind a new one after a context loss. */
void nt_resource_bind(nt_resource_t res, uint32_t runtime_handle);

/* Empties a name at once: do not draw with it later in the frame. The asset is released in the next step
 * unless another name uses it. */
void nt_resource_clear(nt_resource_t res);
/* Closes the pack if it is open and takes its assets, shown or assigned, off every name. A pack the registry forgot is fine. */
void nt_resource_unload(nt_pack_t handle);

/* An empty texture name shows this name's texture instead; it does not become ready. NT_RESOURCE_INVALID turns it off. */
void nt_resource_set_placeholder_texture(nt_resource_t res);

/* Runtime handle under the name, 0 while empty; an empty texture name returns the placeholder's, so ask nt_resource_is_ready.
 * Here and below NT_RESOURCE_INVALID reads as an empty name. */
uint32_t nt_resource_get(nt_resource_t handle);
/* The name shows its own object, not the placeholder. */
bool nt_resource_is_ready(nt_resource_t handle);
/* State of the last assignment: REGISTERED until the name shows it, FAILED if it could not be created, though the name
 * may still show the previous object. READY for a bound object, NONE when nothing is assigned: often a misspelled name. */
nt_asset_state_t nt_resource_get_state(nt_resource_t handle);
/* The declared type (NT_ASSET_*); 0 for NT_RESOURCE_INVALID. */
uint8_t nt_resource_get_asset_type(nt_resource_t handle);

/* Advances in every step that has work: names, assets or pack bytes changed. Equal epochs mean the handles read since
 * then still name live objects. The next step reports assign, bind, clear, unload and restore_gpu; a new placeholder is
 * not reported. */
uint32_t nt_resource_publication_epoch(void);

/* ---- Activation time budget ---- */

/* Milliseconds one nt_resource_step may spend creating assets, at least one asset per step. 0, the default, is no limit:
 * everything assigned from a READY pack exists after one step. */
void nt_resource_set_activate_time_budget(float max_ms);

/* ---- Retry policy ---- */

/* max_attempts counts the first try; 0, the default, never gives up: a missing file stays LOADING. The delay grows by half
 * each time, from base_delay_ms to max_delay_ms (500 and 10000 by default). A load under way takes a new max_attempts at its
 * next failure and a new max_delay_ms one wait later; base_delay_ms counts from the next load. */
void nt_resource_set_retry_policy(uint32_t max_attempts, uint32_t base_delay_ms, uint32_t max_delay_ms);
/* Idle limit for HTTP pack requests issued from now on, retries included; 0 disables.
 * A stalled request fails and follows the retry policy. */
void nt_resource_set_http_idle_timeout(uint32_t idle_timeout_ms);

/* ---- Context loss recovery ---- */

/* Call once when g_nt_gfx.context_restored is set, after nt_gfx_begin_frame and before this frame's nt_resource_step and first pass.
 * Empties the names that show objects of GPU types (MESH, TEXTURE, SHADER_CODE, ATLAS). The next steps destroy the dead
 * objects and create them again under the same names, rereading closed packs. CPU types and bound objects are untouched. */
void nt_resource_restore_gpu(void);

/* ---- Walks ----
 * One item per call: start with *cursor = 0, false ends the walk. */

typedef struct {
    nt_hash64_t id;
    uint8_t type; /* NT_ASSET_*; FONT and ATLAS_PAGE entries cannot be put under a name */
} nt_resource_entry_t;

/* The entries of a READY pack, for a game that assigns by hand. */
bool nt_resource_next_entry(nt_pack_t pack, uint32_t *cursor, nt_resource_entry_t *out);

typedef struct {
    nt_pack_t pack;
    const char *path;        /* valid until the next nt_resource_step */
    uint32_t resident_bytes; /* the pack's bytes in memory, 0 when it has none */
    uint16_t entry_count;    /* 0 until the first read */
    bool closed;             /* the game closed it; names still use its assets */
    nt_pack_state_t state;   /* a step turns a closed pack to NONE once no name waits for its bytes */
} nt_resource_pack_info_t;

/* For tools: open packs and closed ones still in use. */
bool nt_resource_next_pack(uint32_t *cursor, nt_resource_pack_info_t *out);

typedef struct {
    nt_pack_t pack; /* {0}: nothing */
    nt_hash64_t entry;
} nt_resource_source_t;

typedef struct {
    nt_hash64_t name;
    nt_resource_source_t current; /* what the name shows, or will again after a context loss */
    nt_resource_source_t pending; /* assigned, not shown yet */
    uint32_t runtime_handle;      /* a handle without current is an object bound by the game */
    uint8_t type;                 /* NT_ASSET_* */
    nt_asset_state_t state;       /* as nt_resource_get_state */
} nt_resource_name_info_t;

/* For tools: names in declaration order. *cursor counts the names passed, so a walk may start at any of them.
 * An alias entry is reported as the entry that owns its bytes. */
bool nt_resource_next_name(uint32_t *cursor, nt_resource_name_info_t *out);

#endif /* NT_RESOURCE_H */
