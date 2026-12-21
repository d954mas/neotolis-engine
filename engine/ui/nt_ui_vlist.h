#ifndef NT_UI_VLIST_H
#define NT_UI_VLIST_H

/* Code-first virtualized-list clipper. vlist_begin owns ONE internal nt_ui_scroll (one Clay
 * clip), derives a {first,last} window from scroll pos + viewport + item_extent, and emits a
 * LEADING spacer; the game loops first..last; vlist_end emits the TRAILING spacer and closes the
 * scroll. Leading+trailing spacers reserve the off-screen rows (incl. style.gap) so the scrollbar
 * geometry tracks the full list. Fixed item_extent, both axes (1-D). */

#include <stdbool.h>
#include <stdint.h>

#include "clay.h"
#include "ui/nt_ui.h"        /* nt_ui_element_data_t */
#include "ui/nt_ui_scroll.h" /* nt_ui_scroll_style_t */

typedef struct nt_ui_context nt_ui_context_t;

/* Scroll/window axis. Y = vertical list (default), X = horizontal. */
typedef enum { NT_UI_AXIS_Y = 0, NT_UI_AXIS_X } nt_ui_axis_t;

/* Inclusive visible window. EMPTY when first > last (e.g. count == 0): a
 * `for (i = r.first; i <= r.last; ++i)` loop body never runs. */
typedef struct {
    uint32_t first, last;
} nt_ui_vlist_range_t;

typedef struct {
    nt_ui_scroll_style_t scroll; /* the owned scroll's tunables (one clip) */
    int32_t overscan;            /* extra rows rendered each side of the viewport (hides recycle pop) */
    float gap;                   /* inter-row spacing (px, finite 0..UINT16_MAX, truncated to int); scroll container's childGap */
    /* Id recycle modulus: per-row id keys on (index % id_ring), so distinct ids per list are bounded
     * by id_ring, NOT the row count, and so are the non-evicting nt_ui_state cells of stateful row
     * widgets (scroll, slider, input) — size state_slots for id_ring plus the rest of the UI. MUST exceed the max simultaneously-visible window (begin asserts
     * otherwise, before visible rows can alias). Default 256, far beyond any real viewport. 0/1
     * disables recycling (absolute ids; safe only for rows without per-id widget state). */
    uint32_t id_ring;
} nt_ui_vlist_style_t;
_Static_assert(sizeof(nt_ui_vlist_style_t) == 120, "nt_ui_vlist_style_t stable ABI (104B scroll + i32 overscan + f32 gap + u32 id_ring + 4B tail pad, 8B aligned)");

/* Valid baseline: y-only-derived scroll defaults, 2-row overscan, no gap, id_ring 256. */
nt_ui_vlist_style_t nt_ui_vlist_style_defaults(void);

/* Recycling contract (id_ring): per-row ids are RECYCLED by a frame-stable ring (slot = index %
 * id_ring), so the same screen slot reuses one id as you scroll. Consequences for the game:
 *   - Dispatch per-row ACTIONS by the ABSOLUTE loop index, NEVER by the id (the id is shared by
 *     every row index that lands on the same slot).
 *   - Keep per-row PERSISTENT values game-owned (arrays/bitsets keyed by absolute index, re-fed each
 *     frame) — never hang them off the recycled id.
 *   - Reveal a row by its absolute index (nt_ui_vlist_reveal), never by its recycled id.
 *   - Transient UI state (hover / press anim / focus / capture) follows the screen SLOT, not the row
 *     content — standard immediate-mode virtualization.
 * id_ring MUST exceed the max visible window; begin asserts on overflow. */

/* Collision-safe per-item id: maps index onto a bounded ring slot (index % ring, ring>1) then fmixes
 * base_id + slot into one widely-spread id so per-slot retained state never aliases a neighbor's Clay
 * anon-child space. NEVER base_id+index / nt_ui_derived_id — additive ids collide (Clay's anon-child
 * id is seed+offset, so consecutive seeds' child spaces overlap). ring<=1 disables recycling (slot =
 * index). Pure: same (base,index,ring)
 * -> same id every frame, and id_of(base,i,ring) == id_of(base,i+ring,ring). */
static inline uint32_t nt_ui_vlist_item_id_of(uint32_t base_id, uint32_t index, uint32_t ring) {
    const uint32_t slot = (ring > 1U) ? (index % ring) : index;
    return nt_ui_fmix_id(base_id, slot + 1U);
}

/* Opens the owned scroll (one Clay clip), emits the leading spacer, returns the visible
 * window. `id` is the vlist identity (also the scroll id). `count` rows of `item_extent`
 * along `axis`. `style` NULL -> defaults. `decl` supplies the scroll container's sizing/
 * padding (id/clip/userData are engine-owned). Must be balanced with nt_ui_vlist_end. */
nt_ui_vlist_range_t nt_ui_vlist_begin(nt_ui_context_t *ctx, const nt_ui_element_data_t *data, uint32_t id, uint32_t count, float item_extent, nt_ui_axis_t axis, const nt_ui_vlist_style_t *style,
                                      const Clay_ElementDeclaration *decl);

/* Emits the trailing spacer and closes the scroll. */
void nt_ui_vlist_end(nt_ui_context_t *ctx);

/* Scrolls vlist `id` so row `index` shows whole with `margin` px clear of each edge, by nt_ui_scroll_reveal's
 * rules. Rows need no layout: a request before nt_ui_vlist_begin aims at it, this frame, once the list has been
 * laid out, by this frame's count, so a list whose count just changed lands on the row. An index past the end
 * shows the last row; an empty list keeps the request until it has rows. */
void nt_ui_vlist_reveal(nt_ui_context_t *ctx, uint32_t id, uint32_t index, nt_ui_reveal_t align, float margin);

/* Per-item id for the row currently being emitted (reads the active-vlist base id + id_ring). Use for
 * any per-row widget's id; the id RECYCLES by the ring (see the recycling contract above) so transient
 * UI state follows the screen SLOT — dispatch actions / store values by the absolute index, not the id. */
uint32_t nt_ui_vlist_item_id(nt_ui_context_t *ctx, uint32_t index);

#ifdef NT_TEST_ACCESS
/* Pure window math probe: derives {first,last} from a scroll pos (Clay negative-down sign),
 * viewport, item_extent, count, overscan — no Clay frame needed. Bounds-safe: count==0 ->
 * empty (first>last); item_extent<=0 / viewport<=0 -> {0,0}; last never exceeds count-1. */
nt_ui_vlist_range_t nt_ui_vlist_test_window(float pos_on_axis, float viewport, float item_extent, uint32_t count, int overscan);
#endif

#endif /* NT_UI_VLIST_H */
