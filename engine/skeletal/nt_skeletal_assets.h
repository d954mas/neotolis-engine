#ifndef NT_SKELETAL_ASSETS_H
#define NT_SKELETAL_ASSETS_H

#include <stdint.h>

#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal.h"

/*
 * nt_skeletal_assets — the NSKL / NSKN / NANM adapters.
 *
 * Each activator asserts structure, then fills one owned allocation: NSKL and
 * NSKN copy their payload and read its arrays in place (malloc's alignment
 * carries them); NANM decodes its quantized rows into FP32 once. Source pack
 * bytes are not retained; blob retention follows the resource policy. No value
 * is checked: duration is read only as grid structure (skeletal spec, Builder,
 * codec, wire formats).
 *
 * nt_skeletal_assets_init registers NT_ASSET_SKELETON, NT_ASSET_SKIN_BINDING,
 * and NT_ASSET_CLIP with nt_resource automatically.
 *
 * Views are borrowed and live until their asset is deactivated (unmount,
 * reload, shutdown), so the game refetches them after nt_resource_step
 * (skeletal spec, Resources and lifetimes).
 * rig_compat_id is not cross-checked here — no second asset exists at
 * activation; the game asserts equal rig_compat_id once, when it pairs a
 * skeleton, a binding and a clip.
 */

/* One fixed pool for all three types, allocated once: the game decides how many
 * skeletal assets may be live at a time, exactly like nt_font's max_fonts.
 * Activating past the capacity is a programming error, not a load failure.
 *
 * The capacity counts every *activated* asset, not every published one: when
 * one resource id sits in two mounted packs both copies activate and take a
 * slot, only the winner is published, and the loser is released when its own
 * pack unmounts. Size the pool for the peak mounted set, overlaps included.
 *
 * A second init without shutdown asserts. Call after nt_resource_init and
 * before the first mount; registers all three skeletal asset types with
 * nt_resource. */
void nt_skeletal_assets_init(uint16_t max_assets);
/* Frees every still-live asset and the pool itself; every view published by
 * this module is dangling afterwards. Shut the resource system down first: a
 * deactivate callback arriving after this call asserts. */
void nt_skeletal_assets_shutdown(void);

/* ---- Views ----
 *
 * Returns NULL when the handle is invalid (id == 0) or not yet ready.
 * Passing a non-zero handle of a different asset type asserts.
 * A non-NULL view stays valid until the asset is deactivated. */

const nt_skeletal_skeleton_t *nt_skeletal_assets_skeleton(nt_resource_t skeleton);
const nt_skin_binding_t *nt_skeletal_assets_skin_binding(nt_resource_t binding);
const nt_skeletal_clip_t *nt_skeletal_assets_clip(nt_resource_t clip);

// #region test_access
#ifdef NT_TEST_ACCESS
/* Activators are registered internally by nt_skeletal_assets_init; exposed
 * only under NT_TEST_ACCESS for direct wire-validation unit tests. */
uint32_t nt_skeletal_assets_activate_skeleton(const uint8_t *data, uint32_t size);
uint32_t nt_skeletal_assets_activate_skin_binding(const uint8_t *data, uint32_t size);
uint32_t nt_skeletal_assets_activate_clip(const uint8_t *data, uint32_t size);
void nt_skeletal_assets_deactivate(uint32_t runtime_handle);
#endif /* NT_TEST_ACCESS */
// #endregion

#endif /* NT_SKELETAL_ASSETS_H */
