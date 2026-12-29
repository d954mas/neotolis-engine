#ifndef NT_RESOURCE_H
#define NT_RESOURCE_H

#include "core/nt_platform.h"
#include "core/nt_types.h"
#include "hash/nt_hash.h"

/* ---- Compile-time limits (overridable via -D) ---- */

#ifndef NT_RESOURCE_MAX_PACKS
#define NT_RESOURCE_MAX_PACKS 16
#endif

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
    NT_PACK_STATE_NONE = 0, /* never opened, or closed without a reread */
    NT_PACK_STATE_LOADING,  /* waits for the bytes, between two attempts too */
    NT_PACK_STATE_READY,    /* the list is known and the bytes are resident: assign from it */
    NT_PACK_STATE_FAILED,   /* the bytes did not come, or are not the expected pack */
} nt_pack_state_t;

typedef enum {
    NT_ASSET_STATE_NONE = 0,   /* a name with nothing assigned or bound */
    NT_ASSET_STATE_REGISTERED, /* not created yet, or for a name not shown yet */
    NT_ASSET_STATE_FAILED,     /* the activator refused it: assign again; or it waits for a FAILED pack */
    NT_ASSET_STATE_READY,      /* the object is usable */
} nt_asset_state_t;

/* The handle of an opened pack. A path always gives the same handle, and a closed pack opened again keeps it.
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

/* Both calls below open a pack; the bytes arrive in later steps. Wait for NT_PACK_STATE_READY, then assign. The path is
 * copied and is the pack's identity. Opening a closed pack reads it again; an open one asserts.
 * How to take a changed file: docs/spec/assets/resource.md, Model. */

typedef struct {
    uint32_t max_attempts;       /* of a load and of each reread, the first one included; 0 -> no limit */
    uint32_t retry_delay_ms;     /* the wait after the first failed attempt, then twice as long each time; the wait for a free nt_http slot; not 0 */
    uint32_t max_retry_delay_ms; /* the longest wait; at least retry_delay_ms */
    uint32_t idle_timeout_ms;    /* 0 -> disabled; an attempt fails after this time without new body bytes */
} nt_resource_url_options_t;

/* Requests the pack through nt_http, which the game initializes and updates each frame. opts is copied, NULL asserts. A 4xx
 * status other than 408 and 429 fails the pack at once. */
nt_pack_t nt_resource_open_url(const char *url, const nt_resource_url_options_t *opts);
#ifndef NT_PLATFORM_WEB
/* The next nt_resource_step reads the file, blocking; the path is what fopen takes. A missing, unreadable or empty file fails the pack at once. */
nt_pack_t nt_resource_open_file(const char *path);
#endif

/* Loads a FAILED pack again from the same place, with the same options. Assignments stay, and a closed pack stays closed.
 * It fails again if the file changed while names use the old one: nt_resource_unload, then open. Asserts in any other state. */
void nt_resource_retry(nt_pack_t handle);

/* Frees the pack's bytes once its assigned assets are created, so it may directly follow assign_all; assets under names
 * stay. Fill fonts first, and once: a font keeps its glyphs. Closing a pack that is not open asserts. */
void nt_resource_close(nt_pack_t handle);

/* One check per frame covers the first load and the reread of a closed pack after a context loss: that is LOADING or
 * FAILED too, but never READY, as nothing can be assigned from it. After close or unload a load that has not ended well
 * shows until the next step. READY says nothing about assets: ask nt_resource_is_ready for a name. */
nt_pack_state_t nt_resource_pack_state(nt_pack_t handle);
/* Transport bytes: the file size while the pack holds its bytes, 0 and 0 between attempts, once FAILED, and for a file
 * until it is read. In flight total may be 0 (unknown) or, on web, less than received (a compressed transfer). */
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
 * Like the next two calls, it reads NT_RESOURCE_INVALID as an empty name. */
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

/* ---- Context loss recovery ---- */

/* Call once when g_nt_gfx.context_restored is set, after nt_gfx_begin_frame and before this frame's nt_resource_step and first pass.
 * Empties the names that show objects of GPU types (MESH, TEXTURE, SHADER_CODE, ATLAS). The next steps destroy the dead
 * objects and create them again under the same names, rereading closed packs. CPU types and bound objects are untouched. */
void nt_resource_restore_gpu(void);

/* ---- Views for tools ---- */

typedef struct {
    nt_pack_t pack;
    const char *path;        /* valid until the next nt_resource_step or shutdown */
    uint32_t resident_bytes; /* the pack's bytes in memory, 0 when it has none */
    uint16_t entry_count;    /* 0 while its list is not known */
    bool closed;             /* the next step forgets it unless names use its assets */
    nt_pack_state_t state;   /* a step turns a closed pack to NONE once no name waits for its bytes */
} nt_resource_pack_info_t;

/* Open packs and closed ones not forgotten yet, one per call: start with *cursor = 0, false ends the walk. */
bool nt_resource_next_pack(uint32_t *cursor, nt_resource_pack_info_t *out);

typedef struct {
    nt_pack_t pack; /* {0}: nothing */
    nt_hash64_t entry;
} nt_resource_source_t;

typedef struct {
    nt_hash64_t name;
    nt_resource_source_t current; /* what the name shows, or will again after a context loss */
    nt_resource_source_t pending; /* assigned, not shown yet */
    uint32_t runtime_handle;      /* never the placeholder's; without current it is an object bound by the game */
} nt_resource_name_info_t;

/* The declared names are the handles {1} to {count}, in declaration order. */
uint32_t nt_resource_name_count(void);
/* An alias entry is reported as the entry that owns its bytes. */
nt_resource_name_info_t nt_resource_name_info(nt_resource_t res);

#endif /* NT_RESOURCE_H */
