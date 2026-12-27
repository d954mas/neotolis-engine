#ifndef NT_TEST_HELPER_UI_ATLAS_H
#define NT_TEST_HELPER_UI_ATLAS_H

#include <stdint.h>

#include "atlas/nt_atlas.h"
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "resource/nt_resource.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Region names of the minimal atlas. */
#define MINIMAL_UI_ATLAS_WHITE_HASH 0x57484954454E4555ULL   /* region 0 */
#define MINIMAL_UI_ATLAS_POLYGON_HASH 0x504F4C59474F4E32ULL /* region 1 */
#define MINIMAL_UI_ATLAS_PACKED_HASH 0x5041434B45445551ULL  /* region 2 */

/* Min/max atlas UV (0..1) of the packed sub-region (index 2). Tests assert the
 * walker-baked a_uvrect against these. Raw u16: u in [0.25,0.5], v in [0.5,0.75]. */
#define MINIMAL_UI_ATLAS_PACKED_V0_RAW 0x8000U
#define MINIMAL_UI_ATLAS_PACKED_V1_RAW 0xC000U
#define MINIMAL_UI_ATLAS_PACKED_U0 (0x4000 / 65535.0F)
#define MINIMAL_UI_ATLAS_PACKED_V0 (MINIMAL_UI_ATLAS_PACKED_V0_RAW / 65535.0F)
#define MINIMAL_UI_ATLAS_PACKED_U1 (0x8000 / 65535.0F)
#define MINIMAL_UI_ATLAS_PACKED_V1 (MINIMAL_UI_ATLAS_PACKED_V1_RAW / 65535.0F)

/* Opens a memory pack with a synthetic atlas blob and a 1x1 white page and assigns
 * its atlas through the full atlas activator, yielding a real READY resource
 * handle with a 1x1 white region at index 0 (4 verts), a 6-vertex
 * polygon region at index 1 (for polygon-hull preservation tests), and
 * a 4-vert PACKED sub-region at index 2 whose atlas UV does NOT span
 * [0,1] (for region-local radial-image reveal tests).
 *
 * Caller must have init'd nt_hash, nt_gfx, nt_resource, nt_atlas before
 * calling create. Lifetime: valid until destroy.
 *
 * Multiple instances coexist (each owns its own pack ids + blob), so
 * tests that need two atlases get two with no interaction. */
typedef struct {
    nt_resource_t handle;
    uint32_t white_region_idx;   /* always 0 */
    uint32_t polygon_region_idx; /* always 1 */
    uint32_t packed_region_idx;  /* always 2 — non-[0,1] UV sub-region */

    /* Implementation-private. Do not access directly. */
    void *_pack_blob;
    uint32_t _pack_total;
    nt_hash32_t _atlas_pack_id;
    nt_hash64_t _atlas_rid;
} minimal_ui_atlas_t;

minimal_ui_atlas_t minimal_ui_atlas_create(void);
/* The atlas object the handle publishes now. */
nt_atlas_t minimal_ui_atlas_object(const minimal_ui_atlas_t *atlas);
/* Opens a second pack and assigns its atlas under the same name, with its own page and the white and
 * packed regions at each other's index, and steps. */
minimal_ui_atlas_t minimal_ui_atlas_replace(const minimal_ui_atlas_t *atlas);
/* Empties the names that show this pack and closes it; the objects go in the next nt_resource_step. */
void minimal_ui_atlas_destroy(minimal_ui_atlas_t *atlas);

#ifdef __cplusplus
}
#endif

#endif /* NT_TEST_HELPER_UI_ATLAS_H */
