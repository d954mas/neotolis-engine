#ifndef NT_UI_INTERNAL_H
#define NT_UI_INTERNAL_H

/* Concrete layout of opaque nt_ui_context_t. */

#include <stdbool.h>
#include <stdint.h>

#include "atlas/nt_atlas.h"
#include "clay.h"
#include "color/nt_color.h" /* canonical packed<->float color home (Clay-free) */
#include "core/nt_assert.h"
#include "font/nt_font.h"
#include "input/nt_input.h"
#include "renderers/nt_text_renderer.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_anim.h"
#include "ui/nt_ui_inspector.h"
#include "ui/nt_ui_scroll.h"
#include "ui/nt_ui_state.h"

/* Depth (not count) — independent of max_elements; deep nests are rare. */
#ifndef NT_UI_TREE_DFS_DEPTH_CAP
#define NT_UI_TREE_DFS_DEPTH_CAP 256
#endif

typedef struct {
    uint32_t id;                   /* 0 = slot empty */
    const nt_ui_widget_def_t *def; /* NULL = slot empty (kept in sync with id==0) */
    uint8_t has_padding;
    uint8_t enabled; /* 1 = enabled (default); written every frame at register */
    uint8_t _pad[2];
    int16_t hit_padding_lrtb[4];
} nt_ui_widget_slot_t;

typedef struct {
    uint32_t id;
    /* Padded layout-space bbox (l/t/r/b), Clay Y-down. */
    float layout_l, layout_t, layout_r, layout_b;
    /* Exact visual bbox (unpadded). */
    float visual_l, visual_t, visual_r, visual_b;
    /* Full composed mat4 (column-major); overlay extracts the top-left 2×2 + col3 (a=m[0],
     * b=m[4], c=m[1], d=m[5], tx=m[12], ty=m[13]) for the planar highlight box. For 3D ctx
     * widgets with rotation_x/y or offset_z this is a 2D-projection approximation — overlay
     * still draws something, just not the rotated-out-of-plane outline. Full 3D-pose overlay
     * would need view_proj-projected corners; not implemented (debug-only path). */
    float m[16];
    /* Used by both rotation pivot and inverse-affine so draw matches hit-test. */
    float center_x, center_y;
    uint32_t order; /* the element's stacking order (nt_ui_baked_xform_t.order); 0 when its slot was stale */
    /* bit0 hovered, bit1 pressed, bit2 captured, bit3 disabled-heuristic. */
    uint16_t state_flags;
} nt_ui_debug_zone_t;

#define NT_UI_DEBUG_FLAG_HOVERED (1U << 0)
#define NT_UI_DEBUG_FLAG_PRESSED (1U << 1)
#define NT_UI_DEBUG_FLAG_CAPTURED (1U << 2)
#define NT_UI_DEBUG_FLAG_DISABLED (1U << 3)

/* Column-major mat4 storage. 2D consumers extract a/b/c/d/tx/ty via the helpers below.
 * If this grows, nt_ui_min_arena_size + create_context's offset cascade must update together. */
typedef struct {
    float m[16];
    float opacity;
    uint16_t hierarchy_depth;
    uint16_t last_inside; /* last layout element index declared inside this one: [own index, last_inside] */
    /* Stacking order for painting and hit: (tree root index in Clay's sorted root order: band, then
     * declaration) << 16 | layout element index (declaration order, preorder inside one root). */
    uint32_t order;
    /* clips[] entries: its own box draws and hits under `clip` (its ancestors'), its content under `inner` (its
     * own entry when it clips, else `clip`), as CSS overflow clips a box's content and never its border box. */
    uint16_t clip;
    uint16_t inner;
} nt_ui_baked_xform_t;
_Static_assert(sizeof(nt_ui_baked_xform_t) == 80, "nt_ui_baked_xform_t fixed at 80B");

typedef struct {
    int32_t elem_idx;
    float m[16];
    float opacity;
    uint16_t hierarchy_depth;
    uint16_t clip; /* the clips[] entry its children inherit */
    int32_t children_cursor;
} nt_ui_dfs_frame_t;
_Static_assert(sizeof(nt_ui_dfs_frame_t) == 80, "nt_ui_dfs_frame_t fixed at 80B");

/* 2D affine extraction from column-major mat4 (matches [a b tx; c d ty]·[x;y;1] applied to (x,y,0,1)):
 *   a = m[0], b = m[4], c = m[1], d = m[5], tx = m[12], ty = m[13]
 * Callers (walker, hit-test, debug_zone fill) inline this indexing directly. */

/* Packed 0xAABBGGRR -> Clay_Color (0..255), literal (no sentinel). Callers that
 * treat 0xFFFFFFFF as "no tint" must guard it before calling. Routes the packed
 * layout through nt_color (the canonical home) then scales [0,1]->0..255; the
 * byte/255*255 round-trip is exact for all 256 byte values, so output is
 * byte-identical to a direct byte extract. */
/* model = world × T(ox, oy) × S(sx, -sy, 1). Sprite and text renderers are Y-up locally while layout
 * is Y-down, so col1 is negated — here and nowhere else. Glyphs read upright under any world_mat4
 * (2D ortho, 3D billboard via negative scale_y, inspector screen-space) for the same reason. */
static inline void nt_ui_sprite_mat4(const float world[16], float ox, float oy, float sx, float sy, float out[16]) {
    for (int r = 0; r < 4; ++r) {
        out[r] = sx * world[r];
        out[4 + r] = -sy * world[4 + r];
        out[8 + r] = world[8 + r];
        out[12 + r] = (ox * world[r]) + (oy * world[4 + r]) + world[12 + r];
    }
}

/* Clay colors are byte scale, so each byte converts exactly (no /255 round trip). */
static inline Clay_Color nt_ui_unpack_abgr(uint32_t packed) {
    return (Clay_Color){
        .r = (float)(packed & 0xFFU),
        .g = (float)((packed >> 8) & 0xFFU),
        .b = (float)((packed >> 16) & 0xFFU),
        .a = (float)(packed >> 24),
    };
}

/* Clay_Color -> 0xAABBGGRR: Clay's floats are already byte scale (0..255, unclamped), so each rounds straight to a byte. */
static inline uint32_t nt_ui_pack_clay(Clay_Color c) { return nt_color_round_u8(c.r) | (nt_color_round_u8(c.g) << 8) | (nt_color_round_u8(c.b) << 16) | (nt_color_round_u8(c.a) << 24); }

/* 0xAABBGGRR -> Clay_Color with the IMAGE "no tint" sentinel: 0xFFFFFFFF -> {0}
 * (the walker maps a {0,0,0,0} backgroundColor back to white). Text must NOT use this. */
static inline Clay_Color nt_ui_unpack_tint(uint32_t packed) { return (packed == 0xFFFFFFFFU) ? (Clay_Color){0} : nt_ui_unpack_abgr(packed); }

/* Atomic ref inherit: the whole ref if its atlas is set, else `fallback`. */
static inline nt_atlas_region_ref_t nt_ui_ref_or(nt_atlas_region_ref_t ref, nt_atlas_region_ref_t fallback) { return (ref.atlas.id != 0U) ? ref : fallback; }

/* Shared scalar clamps for the widget TUs (fill/progress/scroll/slider). */
static inline float nt_ui_clampf(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static inline int nt_ui_clampi(int v, int lo, int hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

/* Identity baked xform: the DFS seed and an element no root reaches. */
static inline nt_ui_baked_xform_t nt_ui_internal_identity_baked(void) {
    nt_ui_baked_xform_t bx = {.m = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F}, .opacity = 1.0F};
    return bx;
}

/* One frame's clips (spec: "Scissor limitation"), at most NT_UI_MAX_CLIPS after entry 0. */
typedef struct {
    nt_ui_viewport_t px; /* device px, cut by the parent's rect */
    /* px in layout, through the mapping it was built under: hit-tests next frame compare in that frame's layout */
    float lt[2];
    float rb[2];
    uint32_t id; /* the clip element; 0 for entry 0, the whole viewport */
} nt_ui_clip_t;

/* Per-frame record of a step, blocker, scroll surface or scrollbar, used next frame by the
 * front-most hot-widget resolve. The transform/bbox are re-fetched by id at resolve time. */
typedef struct {
    uint32_t id;
    int16_t pad[4]; /* hit padding L/R/T/B */
} nt_ui_interactive_t;

/* Live overlays at once: the overlay stack's capacity (fail-early assert, no heap; nt_ui_begin keeps at most half of it fading).
 * Each stack slot also spans this many z-bands. Build-overridable. */
#ifndef NT_UI_OVERLAY_MAX
#define NT_UI_OVERLAY_MAX 16
#endif
_Static_assert(NT_UI_OVERLAY_MAX >= 1 && NT_UI_OVERLAY_MAX * NT_UI_OVERLAY_MAX < INT16_MAX, "NT_UI_OVERLAY_MAX: the tooltip band (stride + MAX * MAX) must fit int16");

/* One overlay stack entry: the stack is the open state (spec: "Input ownership", Overlay stack). Within a frame entries are
 * only appended (a reopened one leaves a dead entry, id 0), so a slot's band never moves before nt_ui_begin. */
typedef struct {
    uint32_t id;     /* 0 = dead (reopened this frame), dropped by the next nt_ui_begin */
    uint32_t parent; /* the overlay it was opened inside (a menu level: the level under it), else 0 */
    uint32_t opener; /* the row that opened a menu level, else 0 */
    bool open;       /* false while it fades out after a close */
    bool seen;       /* declared or opened since the last nt_ui_begin: kept by the next prune */
    bool live;       /* last declared open: its next declaration is OPEN, and it can be the top */
    uint8_t flags;   /* NT_UI_OVERLAY_*: its kind from the open, its own closes from the declaration */
    uint8_t reason;  /* nt_ui_popup_close_t not yet reported to its begin */
} nt_ui_overlay_t;

/* Bound the storage and per-row work of NT_UI_CHECKS duplicate detection. */
#ifndef NT_UI_COMBO_DUP_KEY_WINDOW
#define NT_UI_COMBO_DUP_KEY_WINDOW 64
#endif

typedef struct {
    uint32_t active_id; /* widget this pointer captured; 0 = none */
    float press_pos[2]; /* UI-space press origin */
    float pos[2];       /* the press point, then a scroll owner's last routed position */
    float hold_secs;    /* dt accumulated since the press */
    float hold_prev_secs;
    /* Where the scroll chain of this press starts while a scroll may still take it (0 = decided or
     * none). Lives from the press edge to the release, independent of active_id (an empty-area press
     * has none). */
    uint32_t pending_scroll;
    float wheel_idle;      /* UI time since this pointer's last wheel tick: a latch older than the latch time drops */
    float wheel_anchor[2]; /* where the wheel latch started: moving past the drag slop drops it */
    bool hold_live;        /* false once the pointer left the hitbox; only a new press restarts the hold */
    bool ui_gesture;       /* the gesture's first press had a target: it is the UI's until every button is up */
    bool right_press;      /* the gesture's first press was the right button, not on the top's catcher */
    uint8_t drag_axes;     /* NT_UI_DRAG_* the capturing widget drags along itself (from its step desc) */
} nt_ui_capture_t;

/* Lives at arena head; hot fields first. Per-ctx — no module globals. Field order is deliberately
 * hot-first for cache locality, not padding-optimal; a context is per-UI (not a dense array), so the
 * padding is irrelevant — suppress the analyzer's reorder suggestion. */
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
struct nt_ui_context {
    Clay_Context *clay;
    Clay_RenderCommandArray frozen_cmds;
    bool in_frame;
    /* Orphan-focus cleanup (mirrors capture_seen): set to 1 the frame the focused field runs; if the
     * focused field is not re-declared next frame, nt_ui_begin clears focused_input_id (else a vanished
     * field gates global Esc forever). Reset to 0 each begin. Placed here to reuse in_frame's pad. */
    uint8_t focused_input_seen;
    bool no_keys; /* the frame desc's: a context in front has the keys */

    nt_pointer_t frame_pointers[NT_INPUT_MAX_POINTERS];
    uint32_t frame_pointer_count;
    uint32_t frame_primary; /* the nt_ui_begin primary: menus and the inspector follow it */
    float frame_dt;
    nt_ui_mapping_t mapping; /* the last nt_ui_begin's; layout_w == 0 before the first */

    /* capture_seen[] tracks who touched the capture this frame — orphans cleared on begin. */
    nt_ui_capture_t captures[NT_INPUT_MAX_POINTERS];
    /* Per-pointer front-most interactive widget + game-fed occlusion cutoff (3D), resolved by
     * nt_ui_begin from prev-frame layout (3D: nearest ray-t within cutoff; then the highest stacking order). Ordered
     * here by alignment (after the 4B-aligned captures) to avoid adding struct padding. */
    nt_ui_hot_t pointer_hot[NT_INPUT_MAX_POINTERS];
    uint32_t pointer_under[NT_INPUT_MAX_POINTERS];  /* front-most record but a catcher (0 = none): the panel an outside press lies on */
    float pointer_occlusion[NT_INPUT_MAX_POINTERS]; /* max world ray distance; default +inf = no cutoff */
    /* Per pointer and axis (0 = x, 1 = y): the scroll the wheel is latched to, which consumes this frame's wheel. */
    uint32_t wheel_owner[NT_INPUT_MAX_POINTERS][2];
    /* The top overlay read at nt_ui_begin from the stack: the highest live entry with a catcher (0 = none). */
    uint32_t overlay_top;
    /* The overlay stack in open order, which is also its paint and hit order (slot i takes band
     * stride + i * NT_UI_OVERLAY_MAX), and the ids of the overlays open in the declaration. */
    nt_ui_overlay_t overlays[NT_UI_OVERLAY_MAX];
    uint32_t overlay_decl[NT_UI_OVERLAY_MAX];
    /* Keyboard-focus arbiter (0 = none): a press on a field sets it; Esc, a disabled declaration, a press off it,
     * a drag that takes its press or an overlay opening above it clears it. Survives frames. */
    uint32_t focused_input_id;
    /* Tab bookkeeping for one frame: the focused field seeing Tab sets _seek and points _pending at
     * _first_id (the earliest enabled field, for wrap); the next enabled field declared after it
     * takes _pending and clears _seek. nt_ui_begin moves _pending into focused_input_id. */
    uint32_t focus_tab_seek;
    uint32_t focus_tab_pending;
    uint32_t focus_first_id;
    /* The frame's one keyboard owner, fixed at nt_ui_begin: the focused field, else last frame's top overlay
     * (0 = the game's). A field a press focuses mid-frame reads keys from the next frame. */
    uint32_t keys_owner;
    /* Raw rich-text per-block caps (0 = compile-time NT_UI_RICH_MAX_* default); resolved in
     * nt_ui_rich_begin, which owns the rich #defines. Raw here so this widget-agnostic header stays
     * rich-text-agnostic. Slotted into the uint32 run so they add no struct padding. */
    uint32_t rich_max_runs;
    uint32_t rich_max_styles;
    uint32_t rich_max_text_bytes;
    /* Absolute band of overlay stack slot 0. Validated in create_context. */
    int16_t overlay_zband_stride;
    uint8_t overlay_count; /* entries in overlays[] */
    uint8_t overlay_depth; /* overlays open in the declaration (begin..end) */
    /* Overlay depth of the popup whose body is inert, OPENING or CLOSING (0 = none); cleared by its nt_ui_popup_end. */
    uint8_t inert_from;
    /* Overlay depth of the closed popup whose subtree is CLOSING (0 = none): nothing in it is live. */
    uint8_t closing_from;
    uint8_t capture_seen[NT_INPUT_MAX_POINTERS];

    /* Buttons do not nest (asserted). */
    struct {
        bool active;
        bool clicked;
    } pending_button;

    /* Tab-bar begin/end core. The bar holds the per-call style ptr + layers + base_id so tab_begin can
     * emit the per-state bg + accent without re-passing them; the tab sub-state carries the open tab's id
     * (for tab_end's nt_ui_step) + its click result. Bars/tabs do not nest (asserted). */
    struct {
        const void *style; /* nt_ui_tabbar_style_t* (void to keep the internal header widget-agnostic) */
        uint32_t base_id;
        uint8_t fill_layer;
        uint8_t label_layer;
        bool active;
    } pending_tabbar;
    struct {
        uint32_t id; /* the open tab's id (mixed hash of base_id+index; see tabbar_tab_id, NOT additive) */
        bool active; /* a tab element is open (between tab_begin/tab_end) */
    } pending_tab;

    /* Active-vlist scratch: vlist_begin parks the base id + window so vlist_item_id can derive
     * per-row ids and vlist_end can size the trailing spacer without re-passing them. Vlists do
     * not nest (asserted). */
    struct {
        uint32_t base_id; /* vlist id = scroll id; scope for the per-item fmix */
        uint32_t count;   /* total row count (for the trailing spacer) */
        uint32_t last;    /* last visible index (trailing spacer = (count-1-last)*extent) */
        uint32_t ring;    /* id recycle modulus (style.id_ring); per-row slot = index % ring */
        float extent;     /* per-row stride (item_extent + rounded gap) */
        float gap;        /* rounded inter-row gap (px); trailing spacer subtracts the boundary gap */
        uint8_t axis;     /* nt_ui_axis_t */
        bool empty;       /* count==0 or degenerate -> no spacers */
        bool active;      /* between vlist_begin/vlist_end */
    } pending_vlist;

    /* Immediate-combo begin/selectable/end. Combos do NOT nest (single level, asserted). combo_begin
     * stashes the per-call style ptr + the combo id + layers; each
     * combo_selectable derives its INTERACTIVE row id via mix(id, key) only (KEY-STABLE — reorder/hide a
     * row mid-press never shifts a fixed-key row's identity); row_idx is kept only for the positional LABEL
     * cell id + the test probe. The GAME owns int *selected and writes it on the selectable's clicked return;
     * a row click closes the list. trigger_open marks a custom preview element
     * open between combo_preview_begin/end; row_open marks a custom selectable open between
     * selectable_begin/end (its id + click latch deferred to selectable_end). */
    struct {
        const void *style;    /* nt_ui_dropdown_style_t* (void to keep the internal header widget-agnostic) */
        uint32_t id;          /* the combo id (scope for the row fmix) */
        uint32_t row_id;      /* the open custom selectable's row id (for selectable_end's step + click latch) */
        float trigger_open_t; /* eased open amount stashed by the custom trigger; combo_preview_end's chevron rotation */
        uint16_t row_idx;     /* per-frame running row index (positional LABEL cell id + test probe only, NOT the interactive id) */
        uint8_t fill_layer;
        uint8_t label_layer;
        uint8_t scrolls;      /* list body wraps nt_ui_scroll (vs a plain panel) — combo_end closes the right nesting */
        uint8_t active;       /* a combo list is open between combo_begin/combo_end */
        uint8_t trigger_open; /* a custom trigger element is open between combo_preview_begin/end */
        uint8_t row_open;     /* a custom selectable element is open between selectable_begin/end */
#if NT_UI_CHECKS
        uint16_t dup_key_count;                           /* rows recorded into dup_key_ids this frame */
        uint32_t dup_key_ids[NT_UI_COMBO_DUP_KEY_WINDOW]; /* first-N key-stable row ids; scanned for a duplicate key */
#endif
    } pending_combo;

    /* Rich-text builder scratch (frame-scratch nt_ui_rich_state_t*, void* to keep this header
     * widget-agnostic). nt_ui_rich_begin allocates + parks it here; the builder calls read it; end
     * (and the solver) consume it. Stays set past the terminal as the "last rich state" handle
     * for test probes; re-zeroed each frame by nt_ui_begin. */
    void *pending_rich;
    /* The no-nest guard: true only between nt_ui_rich_begin and its terminal/end. Separate from
     * pending_rich so a completed session releases the lock while probes can still read the state. */
    bool rich_session_open;

    /* The walk and the overlays draw nothing until it resolves (nt_ui_internal_white). */
    nt_atlas_region_ref_t white_ref;
    nt_atlas_sprite_t white; /* white_ref in the object checked last; valid while that object lives */
    /* nt_ui_walk asserts each is non-zero at entry. */
    nt_material_t sprite_material;
    nt_material_t text_material;
    nt_ui_custom_handler_t custom_fn;
    void *custom_user;

    /* Indexed by Clay layout element index — hot path, no hashmap lookup.
     * Live only between EndLayout and the next BeginLayout. */
    nt_ui_baked_xform_t *tree_baked;
    int32_t *tree_root_for_elem;
    nt_ui_dfs_frame_t *tree_dfs_stack;

    /* Indexed by Clay's PERSISTENT hashmap slot — survives BeginLayout (slot stable across frames).
     * hit_generation rejects stale ids Clay still holds but that weren't re-declared this frame. */
    nt_ui_baked_xform_t *hit_baked;
    uint32_t *hit_generation;
    /* Built with tree_baked: the walk draws under them, hit-tests read them until the next build. */
    nt_ui_clip_t clips[NT_UI_MAX_CLIPS + 1];
    uint32_t clip_count;

    /* Double-buffered interactive-widget registry (always-on). nt_ui_step appends to _cur this
     * frame; the hot resolve reads _prev (last frame). Buffers swap each begin. Arena-allocated. */
    nt_ui_interactive_t *interactive_prev;
    nt_ui_interactive_t *interactive_cur;

    uint32_t current_generation;
    uint32_t frame_counter; /* ++ each nt_ui_begin; stable for the whole frame */
    uint32_t interactive_prev_count;
    uint32_t interactive_cur_count;
    uint32_t catchers_from; /* interactive_prev index of the first overlay catcher, which begin appends last */

    /* Per-walk metrics. */
    uint32_t last_walk_draw_call_delta;
    uint32_t last_walk_command_count;
#if NT_UI_TIMING_ENABLED
    float last_layout_ms;
    float last_build_tree_ms;
    float last_walk_ms;
#endif
    uint32_t last_walk_rect_command_count;
    uint32_t last_walk_image_command_count;
    uint32_t last_walk_text_command_count;
    uint32_t last_walk_border_command_count;
    uint32_t last_walk_scissor_command_count;
#ifdef NT_TEST_ACCESS
    uint32_t test_last_walk_unlayered_count;
#endif

    uint32_t max_elements;

    /* 3D-mode flag — copied from create_desc; gates raycast vs inverse-affine hit-test. */
    bool use_raycast_input;
    float element_depth_bias_ndc;
    /* App-wide gesture constants, see nt_ui_set_gesture_constants. Grouped with the float block to avoid padding. */
    float gesture_dbl_window_secs;
    float gesture_move_radius_dp;
    float layout_per_dp[2]; /* layout units per dp on x/y, from the viewport each frame */
    uint32_t last_press_id; /* widget of the previous press; 0 = nothing to pair with */
    float last_press_age;   /* dt accumulated since that press */
    float last_press_pos[2];
    float view_proj[16];
    float inv_view_proj[16];
    /* The camera and layout size of the frame hit_baked holds: a hit tests what was drawn. */
    float hit_inv_view_proj[16];
    float hit_layout[2];
#if NT_UI_DEBUG_TOOLS
    /* The inspector draws flat over a 3D scene: its hits unproject through a pixel ortho of hit_layout. */
    float hit_inv_inspector_view_proj[16];
#endif

    nt_font_t fonts[NT_UI_MAX_FONTS];
    uint32_t font_epoch; /* nt_font_content_epoch at the last measurement-cache reset */

    nt_ui_anim_interaction_t anim[NT_UI_ANIM_SLOTS];
    nt_ui_anim_interaction_t anim_snap; /* nt_ui_anim no-slot fast path (both speeds 0): snapped target, consumes no pool slot */
    /* Monotonic; nonzero delta across frames means raise NT_UI_ANIM_SLOTS. */
    uint32_t anim_collision_count;

    /* Generic per-id retained-state pool. Arena-allocated, cap = state_slots (desc-configurable,
     * power-of-2). state_probe_max = probe window; NON-EVICTING, overflow fail-fast asserts. */
    nt_ui_state_cell_t *state_pool;
    uint32_t state_slots;
    uint32_t state_probe_max;

#if NT_UI_DEBUG_TOOLS
    /* Per-slot layer cache: 3D ctx hit-test branches inspector vs game view_proj on this.
     * Only the inspector-overlay path needs it, so gated under DEBUG_TOOLS. */
    uint8_t *hit_layer;

    /* Arena-allocated, cap = max_elements (worst-case = all interactive). */
    nt_ui_debug_zone_t *debug_zones;
    uint32_t debug_zone_cap;
    uint32_t debug_zone_count;
    bool debug_recording;

    /* Arena-allocated, cap = next_pow2(max_elements * 2) for linear-probing hash
     * (50% load factor). mask = cap - 1; bucket = id & mask + linear probe. */
    nt_ui_widget_slot_t *widget_registry;
    uint32_t widget_registry_cap;
    uint32_t widget_registry_mask;

    /* highlight_id resets each begin; selected_id persists across frames. */
    bool inspector_active;
    uint32_t inspector_highlight_id;
    uint32_t inspector_selected_id;
    /* Prev-frame tree truncation state — warn only on the OFF->ON edge, not every frame. */
    bool inspector_was_truncated;

    /* Arena-allocated, cap = max_elements (user can't collapse more nodes than exist). */
    uint32_t *inspector_collapsed_ids;
    uint32_t inspector_collapsed_cap;
    uint32_t inspector_collapsed_count;

    /* Arena-allocated probe collect scratch, cap = max_elements: a node maps to at most one Clay
     * element (chrome excluded), so the whole tree always fits — no count-truncation. */
    nt_ui_probe_node_t *probe_scratch;
    uint32_t probe_scratch_cap;

    nt_ui_inspector_metrics_t inspector_metrics;
    /* Optional overlay materials (typically depth_test=false); 0 = fall back to the game's sprite/text material. */
    nt_material_t inspector_sprite_material;
    nt_material_t inspector_text_material;
#endif /* NT_UI_DEBUG_TOOLS */
};

typedef struct nt_ui_inspector_element_view {
    uint32_t id; /* Clay-assigned id, 0 if invalid index */
    float x, y;  /* layout bbox top-left (Clay Y-down) */
    float w, h;
} nt_ui_inspector_element_view_t;

int32_t nt_ui_internal_get_layout_element_count(const nt_ui_context_t *ctx);
nt_ui_inspector_element_view_t nt_ui_internal_get_layout_element_view(const nt_ui_context_t *ctx, int32_t index);

/* Top of openLayoutElementStack; 0 if no ctx is in-frame. */
uint32_t nt_ui_internal_current_open_element_id(void);

/* Call IMMEDIATELY after CLAY_TEXT — text leaf is appended but not pushed on the open stack. */
uint32_t nt_ui_internal_last_emitted_element_id(void);

/* Label decoration payload hung off element_data.special. Named struct so nt_ui.h can forward-declare it
 * inside the special union. */
struct nt_ui_label_deco {
    uint8_t variant; /* NT_UI_LABEL_VARIANT_* */
    float weight;    /* em */
    float outline_w; /* em */
    uint32_t outline_color;
    float shadow_dx; /* em */
    float shadow_dy; /* em */
    uint32_t shadow_color;
};

/* Fills the decoration of a text style: real->synth bold cascade, outline/shadow faded by opacity,
 * underline/strike. */
void nt_ui_label_deco_style(const nt_ui_label_deco_t *d, float opacity, nt_text_style_t *style);

/* Flat row borrowing id_string from Clay (valid through next nt_ui_begin). */
typedef struct nt_ui_inspector_tree_row {
    const char *id_string;
    const char *text_chars;
    uint32_t id;
    float bbox_x, bbox_y, bbox_w, bbox_h;
    uint16_t id_string_len;
    uint16_t text_len;
    uint8_t depth;
    uint8_t config_mask; /* bit0=Shared bit1=Text bit2=Aspect bit3=Image bit4=Floating bit5=Clip bit6=Border bit7=Custom */
    uint8_t offscreen;
    uint8_t is_text;
} nt_ui_inspector_tree_row_t;

/* ctx must have just completed nt_ui_end. */
int32_t nt_ui_internal_collect_tree_rows(const nt_ui_context_t *ctx, nt_ui_inspector_tree_row_t *out, int32_t out_cap);

typedef struct nt_ui_inspector_element_info {
    bool found;
    float bbox_x, bbox_y, bbox_w, bbox_h;
    uint8_t layout_direction; /* matches Clay_LayoutDirection */
    uint16_t padding_l, padding_r, padding_t, padding_b;
    uint16_t child_gap;
    uint8_t child_align_x;
    uint8_t child_align_y;
    const char *id_string;
    uint16_t id_string_len;
    uint8_t config_mask;
    float bg_r, bg_g, bg_b, bg_a;
    float corner_tl, corner_tr, corner_bl, corner_br;
    uint16_t text_font_size;
    uint16_t text_font_id;
    float text_color_r, text_color_g, text_color_b, text_color_a;
    uint8_t text_align; /* 0=LEFT 1=CENTER 2=RIGHT */
} nt_ui_inspector_element_info_t;

nt_ui_inspector_element_info_t nt_ui_internal_get_element_info(const nt_ui_context_t *ctx, uint32_t id);

/* Probe reads the per-id `enabled` slot signal. Registered id -> the slot byte; unregistered /
 * non-interactive id -> true (default). Always compiled; independent of inspector/recording. */
bool nt_ui_internal_widget_enabled(const nt_ui_context_t *ctx, uint32_t id);

/* Caller (nt_ui_end) must run inside the Clay current-ctx scope. */
void nt_ui_internal_build_tree(nt_ui_context_t *ctx);

#ifdef NT_TEST_ACCESS
/* The text-field auto-repeat core with explicit storage, so tests drive its timing. */
bool nt_ui_input_key_repeat_step(uint16_t *repeat_key, float *repeat_t, nt_key_t k, bool pressed, bool down, float dt);
/* Text-field probes: password mask string, rendered placeholder, live caret/drag/scroll_x (false if
 * the field has no state slot; out pointers may be NULL). */
const char *nt_ui_input_build_display_text(const char *buffer, uint32_t len);
const char *nt_ui_input_placeholder_for(const char *buffer, const char *placeholder, bool focused);
bool nt_ui_input_test_state(nt_ui_context_t *ctx, uint32_t id, uint32_t *out_caret, uint8_t *out_drag, float *out_scroll_x);
const nt_ui_baked_xform_t *nt_ui_internal_test_get_tree_baked(const nt_ui_context_t *ctx, int32_t elem_idx);
int32_t nt_ui_internal_test_get_tree_baked_count(const nt_ui_context_t *ctx);
int32_t nt_ui_internal_test_get_tree_root_for_elem(const nt_ui_context_t *ctx, int32_t elem_idx);
#endif

/* The hit-snapshot slot of an element declared last frame, else -1 (id 0 included). */
int32_t nt_ui_internal_live_slot(const nt_ui_context_t *ctx, uint32_t id);

/* A popup's catcher id derives from the popup id (salted) so the catcher's own interaction cell never
 * aliases the panel id in the registry / capture table. */
#define NT_UI_POPUP_CATCHER_SALT 0x500CA7C0U
static inline uint32_t nt_ui_internal_popup_catcher_id(uint32_t id) { return nt_ui_derived_id(id, NT_UI_POPUP_CATCHER_SALT); }

/* Shared overlay helpers — single source of truth for the Y-flip + per-level accum convention. */
const nt_ui_debug_zone_t *nt_ui_internal_find_debug_zone(const nt_ui_context_t *ctx, uint32_t id);

/* 3D-ctx inspector viewport pick: the zone the pointer would drive — nearest coplanar band of the
 * cursor ray's hits, then the highest stacking order, as resolve_hot (game view_proj). Scope: recorded debug_zones only (interactive widgets) —
 * non-interactive elements are tree-selectable, not scene-hover-pickable. 0 = none. */
uint32_t nt_ui_internal_pick_zone_3d(const nt_ui_context_t *ctx, float px, float py);

/* Layout point under the affine m, then flipped to the Y-up world over [0, layout_h] the 2D walk draws in. */
void nt_ui_internal_project_layout_to_world(const float m[16], float layout_h, float x, float y, float *out_x, float *out_y);

/* The white region's atlas object, or 0 while none is published: then draw nothing. On success
 * ctx->white is valid until the next resource change; asserts 1x1 and PPU 1 once per object. */
nt_atlas_t nt_ui_internal_white(nt_ui_context_t *ctx);

/* A frame-scratch IMAGE payload of the ref's region, or NULL when it is unset or unresolved: a NULL
 * imageData draws no image. */
nt_ui_image_payload_t *nt_ui_internal_image_payload(nt_atlas_region_ref_t ref, float slice9_scale);

void nt_ui_internal_emit_filled_quad(nt_atlas_sprite_t sprite, const float v[4][2], uint32_t color);

void nt_ui_internal_emit_outline(nt_atlas_sprite_t sprite, const float c[4][2], float thickness, uint32_t color);

/* 3D-ctx variants: corners stay in the element's Clay-layout space and `model` (the recorded world
 * mat4) maps them into the scene. Caller binds the perspective view_proj so the debug overlay lands
 * on the element in 3D. The 2D-ctx helpers above pre-project to screen and emit under identity. */
void nt_ui_internal_emit_filled_quad_m(nt_atlas_sprite_t sprite, const float v[4][2], const float model[16], uint32_t color);

void nt_ui_internal_emit_outline_m(nt_atlas_sprite_t sprite, const float c[4][2], float thickness, const float model[16], uint32_t color);

/* The layout AABB (Y-down edges l, t, r, b) of a layout box through m. flat: m maps layout to layout. Else
 * m is the box's world matrix; the quad is clipped to the near and far planes, as the GPU clips it, and
 * projected through view_proj. False when no part of it lies between them. */
bool nt_ui_internal_box_layout_aabb(const nt_ui_context_t *ctx, const float m[16], Clay_BoundingBox box, bool flat, float out[4]);
/* The device pixels of layout AABB r (l, t, r, b) on the clipped axes, rounded as a fill covers them, the
 * parent's edges on the others, cut by the parent rect. */
nt_ui_viewport_t nt_ui_internal_clip_pixels(const nt_ui_context_t *ctx, const float r[4], nt_ui_viewport_t parent, bool clip_x, bool clip_y);
/* Starts the frame's clip table with entry 0, the device rect. */
void nt_ui_internal_reset_clips(nt_ui_context_t *ctx);
/* Adds the clips[] entry of clip element `id` inside entry b->clip: the pixels of its box as drawn (b with its
 * depth bias unless flat). Returns its index. */
uint16_t nt_ui_internal_add_clip(nt_ui_context_t *ctx, uint32_t id, const nt_ui_baked_xform_t *b, Clay_BoundingBox box, bool clip_x, bool clip_y, bool flat);

/* Scroll offset for an engine-internal clip pane (inspector) keyed by Clay element id; drives
 * the custom scroll integrator off prev-frame dims + wheel, on the axes its clip config enables.
 * Feed the result to clip.childOffset. */
Clay_Vector2 nt_ui_internal_scroll_pane_offset(nt_ui_context_t *ctx, uint32_t id);

/* A vlist's rows along `axis` (0 = x, 1 = y): this frame's count, row stride and extent, the padding before the
 * first row and the content length, which the scroll clamps to (Clay's is last frame's). */
typedef struct {
    uint32_t count;
    float stride, extent, lead, content;
    uint8_t axis;
} nt_ui_scroll_rows_t;
/* nt_ui_scroll_begin for a vlist: `rows` gives its content length and resolves a row reveal (NULL for a plain container). */
void nt_ui_internal_scroll_begin(nt_ui_context_t *ctx, const nt_ui_element_data_t *data, uint32_t id, const nt_ui_scroll_style_t *style, const Clay_ElementDeclaration *decl,
                                 const nt_ui_scroll_rows_t *rows);
/* Records a reveal for the container's next begin: of element `what`, or of row `what` of a vlist. */
void nt_ui_internal_scroll_reveal(nt_ui_context_t *ctx, uint32_t id, uint32_t what, bool row, nt_ui_reveal_t align, float margin);

/* State-pool tag of a scroll cell (game scrolls and inspector panes). */
#define NT_UI_SCROLL_TAG NT_UI_STATE_TAG('s', 'c', 'r', 'l')

/* How a hit on a registry record counts in the front-most resolve. */
typedef enum { NT_UI_HIT_NONE = 0, NT_UI_HIT, NT_UI_HIT_PANE } nt_ui_hit_kind_t;

/* A pointer's buttons as bit masks (bit = nt_button_t), in one scan. */
typedef struct {
    uint8_t down;
    uint8_t released;
    uint8_t pressed;
} nt_ui_buttons_t;
static inline nt_ui_buttons_t nt_ui_internal_buttons(const nt_pointer_t *p) {
    nt_ui_buttons_t m = {0};
    for (int b = 0; b < NT_BUTTON_MAX; ++b) {
        m.down |= p->buttons[b].is_down ? (uint8_t)(1U << b) : 0U;
        m.released |= p->buttons[b].is_released ? (uint8_t)(1U << b) : 0U;
        m.pressed |= p->buttons[b].is_pressed ? (uint8_t)(1U << b) : 0U;
    }
    return m;
}

/* Pointer i is in a gesture the game owns: the UI reads no target, no press and no wheel for it. */
static inline bool nt_ui_internal_game_gesture(const nt_ui_context_t *ctx, uint32_t i) {
    const nt_ui_buttons_t m = nt_ui_internal_buttons(&ctx->frame_pointers[i]);
    return (m.down | m.released) != 0U && !ctx->captures[i].ui_gesture;
}

/* nt_ui_begin's gesture arbiter (nt_ui_scroll.c): starts press records, decides slop crossings,
 * routes and latches the wheel. Reads last frame's layout and this frame's front-most records. */
void nt_ui_internal_scroll_arbitrate(nt_ui_context_t *ctx);

#if NT_UI_DEBUG_TOOLS
/* The inspector sidebar's element id: a record above every game record, under its own panes. */
uint32_t nt_ui_internal_inspector_root_id(void);
#endif

/* How a hit on record `id` counts in the front-most resolve: a scroll's own id is its surface. */
nt_ui_hit_kind_t nt_ui_internal_record_kind(nt_ui_context_t *ctx, uint32_t id);

/* True when `id` lies at or above last frame's top overlay catcher in the stacking order, in 2D and 3D (no top,
 * an inspector pane and id 0 always belong): the top overlay owns gestures, text focus and Tab stops. */
bool nt_ui_internal_owned_by_top(nt_ui_context_t *ctx, uint32_t id);

/* Whether an element on `layer` clips and is probed flat, as it draws: in a 2D ctx, or as the inspector over a
 * 3D scene. */
static inline bool nt_ui_internal_layer_flat(const nt_ui_context_t *ctx, nt_ui_layer_t layer) {
#if NT_UI_DEBUG_TOOLS
    if (layer >= NT_UI_LAYER_DEBUG_HIGHLIGHT) {
        return true;
    }
#else
    (void)layer;
#endif
    return !ctx->use_raycast_input;
}

/* Router reads for overlays and fields (spec: "Input ownership"): `id` is the top overlay fixed at begin, owns
 * this frame's keys, or gets the primary pointer (an idle one unless it is the top and the primary is in no
 * game gesture); outside an inert subtree. */
static inline bool nt_ui_internal_is_top(const nt_ui_context_t *ctx, uint32_t id) { return id == ctx->overlay_top && ctx->inert_from == 0U; }
static inline bool nt_ui_internal_owns_keys(const nt_ui_context_t *ctx, uint32_t id) { return id == ctx->keys_owner && ctx->inert_from == 0U; }
const nt_pointer_t *nt_ui_internal_top_pointer(const nt_ui_context_t *ctx, uint32_t id);
/* nt_ui_hovered_within for the primary pointer only: menu rows follow the pointer their aim corridor reads. */
bool nt_ui_internal_primary_within(const nt_ui_context_t *ctx, uint32_t id);
/* `id` is live: outside an inert subtree, at or above the top's catcher (spec: "Input ownership", Target). */
static inline bool nt_ui_internal_live(nt_ui_context_t *ctx, uint32_t id) { return ctx->inert_from == 0U && nt_ui_internal_owned_by_top(ctx, id); }

/* The overlay stack (spec: "Input ownership", Overlay stack). open pushes or reopens `id` inside `parent` (opened by
 * `opener`, a menu row, or 0) and closes the light overlays that are not its ancestors; close starts the fade of
 * `id` and of the overlays opened inside it; index returns its slot or -1; here is the innermost open overlay
 * declared at the call without a `skip` flag (0 = none); last_open is the last opened one still open (0 = none). */
#define NT_UI_OVERLAY_LIGHT ((uint8_t)(1U << 0))   /* light dismiss: an opening overlay that is not its descendant closes it */
#define NT_UI_OVERLAY_CATCHER ((uint8_t)(1U << 1)) /* gates the UI under it: it can be the top */
#define NT_UI_OVERLAY_ESC ((uint8_t)(1U << 2))     /* its own close on the Esc it owns */
#define NT_UI_OVERLAY_OUTSIDE ((uint8_t)(1U << 3)) /* its own close on a press outside its panel */
void nt_ui_internal_overlay_open(nt_ui_context_t *ctx, uint32_t id, uint32_t parent, uint32_t opener, uint8_t flags);
void nt_ui_internal_overlay_close(nt_ui_context_t *ctx, uint32_t id, uint8_t reason);
int32_t nt_ui_internal_overlay_index(const nt_ui_context_t *ctx, uint32_t id);
uint32_t nt_ui_internal_overlay_here(const nt_ui_context_t *ctx, uint8_t skip);
uint32_t nt_ui_internal_overlay_last_open(const nt_ui_context_t *ctx);

/* Adds a registry record for the front-most resolve. */
void nt_ui_internal_register_interactive(nt_ui_context_t *ctx, uint32_t id, const int16_t pad_lrtb[4]);

/* Map device pointer (px,py) into element `id`'s LOCAL Clay-layout coords via the element's baked
 * transform — the SAME inverse-affine / raycast path as the standard widget hit-test. Sets the Clay
 * current-ctx internally. false => not resolvable this frame / clipped out / 3D ray misses the plane
 * (out args untouched). Used by rich-text link hit-test so transformed/raycast blocks hit where they draw. */
bool nt_ui_internal_pointer_to_local(nt_ui_context_t *ctx, uint32_t id, float px, float py, float *out_lx, float *out_ly);

#endif /* NT_UI_INTERNAL_H */
