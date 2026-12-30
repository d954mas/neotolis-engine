#ifndef NT_UI_H
#define NT_UI_H

#ifndef NT_UI_CHECKS
#error "NT_UI_CHECKS must be defined by the nt_ui_interface target"
#endif

#ifndef NT_UI_TIMING_ENABLED
#error "NT_UI_TIMING_ENABLED must be defined by the nt_ui_interface target"
#endif

/* Immediate-mode UI bridge over Clay v0.14. Only one ctx may be in-frame at a time. */

/* Must come from the nt_ui target compile-defines; consumers without the link see stubs that mismatch ABI. */
#ifndef NT_UI_DEBUG_TOOLS
#error "NT_UI_DEBUG_TOOLS not defined — link against nt_ui via target_link_libraries(<target> PUBLIC|PRIVATE nt_ui)"
#endif

#include <stdalign.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "atlas/nt_atlas.h"
#include "core/nt_types.h"
#include "font/nt_font.h"
#include "input/nt_input.h"
#include "material/nt_material.h"
#include "resource/nt_resource.h"

#ifndef NT_UI_MAX_FONTS
#define NT_UI_MAX_FONTS 8
#endif

/* Clip elements (.clip on either axis) one frame may declare; also sizes Clay's scroll-container pool. */
#ifndef NT_UI_MAX_CLIPS
#define NT_UI_MAX_CLIPS 64
#endif

/* Clay places its Clay_Context at the arena head via raw cast. */
#define NT_UI_ARENA_ALIGN _Alignof(max_align_t)

/* ---- Tunables ----
 *
 * `max_elements` (in nt_ui_create_desc_t) is the single per-ctx knob that
 * sizes all layout-bound storage; a frame past Clay's per-frame capacity asserts:
 *   - Clay arena (sized via Clay's own formula; its id hashmap holds 2 * max_elements ids)
 *   - tree/hit baked-xform + index arrays (production; hit_* mirrors hold 2 * max_elements slots)
 *   - debug_zones, widget_registry, inspector_collapsed_ids, probe_scratch (DEBUG_TOOLS only)
 *
 * Memory cost per ctx, nt_ui_min_arena_size on native x64 (production / production+debug):
 *   max_elements=384   → ~510 KB / ~700 KB
 *   max_elements=1024  → ~1.2 MB / ~1.7 MB
 *   max_elements=7168  → ~8.0 MB / ~11.3 MB
 * The DEBUG_TOOLS delta is dominated by probe_scratch (~290 B/element — owned-string POD nodes sized
 * to max_elements so the devapi reads the FULL tree). tree_baked + hit_baked grow at 240 B/element.
 *
 * Override the default via game's compile defs:
 *   target_compile_definitions(my_game PRIVATE NT_UI_DEFAULT_MAX_ELEMENT_COUNT=4096)
 * Game's `-D` propagates because this header's #ifndef picks it up when the
 * game includes nt_ui.h. Alternatively set desc.max_elements at runtime.
 *
 * 3D ctx (use_raycast_input=true) hot-path costs (native-release bench, post-refactor):
 *   - hit-test raycast: 6.8 ns/op (vs 2D inverse-affine 3.4 ns/op; 2× slower)
 *   - compose mat4×mat4: 15.2 ns/op (vs 2x3 affine 6.5 ns/op; 2.3× slower)
 * All well under any frame budget at typical UI scale (≤1024 elements, ≤10 hit-tested widgets).
 *
 * NT_UI_TREE_DFS_DEPTH_CAP (256, in nt_ui_internal.h) caps UI nesting depth
 * — independent of max_elements. Overriding requires patching nt_ui's own
 * compile defs (target_compile_definitions on the nt_ui target itself);
 * game's `-D` won't reach internal.h. */
#ifndef NT_UI_DEFAULT_MAX_ELEMENT_COUNT
#define NT_UI_DEFAULT_MAX_ELEMENT_COUNT 1024
#endif

/* Default overlay z-band stride: overlay stack slot i sits at stride + i * NT_UI_OVERLAY_MAX, whatever
 * floating encloses it (spec: "Floating zIndex is relative"). Per-context override via
 * nt_ui_create_desc_t.overlay_zband_stride. */
#define NT_UI_OVERLAY_ZBAND_STRIDE 1000

/* Bare uint8_t[N] is 1-byte aligned; create_context asserts otherwise. */
#define NT_UI_DECLARE_ARENA(name, size) alignas(NT_UI_ARENA_ALIGN) uint8_t name[(size)]

typedef struct nt_ui_context nt_ui_context_t;

/* Per-widget custom per-vertex block — scratch-allocated, referenced by pointer only
 * for custom-attr widgets so a plain image keeps the payload small. Untyped: the bound
 * material's attr_map names the floats (walker injects a_layout/a_uvrect by name). Sized
 * for four FLOAT4 attrs (NT_SPRITE_CUSTOM_STRIDE_MAX = 64).
 * injection vocabulary: docs/spec/ui/radial-widgets.md
 * "Radial widgets & the custom-attr image path" */
typedef struct {
    float custom_attrs[16];
    uint8_t custom_bytes; /* > 0; the material declares this many per-vertex custom bytes. */
    uint8_t geom_mode;    /* NT_UI_IMAGE_GEOM_* — bbox rasterization strategy (not widget identity) */
} nt_ui_image_custom_block_t;

#define NT_UI_IMAGE_SLICE9_OVERRIDE (1U << 0) /* use slice9_lrtb; with {0,0,0,0} a baked nine-patch draws as a plain quad */
#define NT_UI_IMAGE_ORIGIN_OVERRIDE (1U << 1) /* use origin_x/y instead of atlas default */

typedef struct {
    uint32_t color_packed;   /* 0xAABBGGRR; 0xFFFFFFFF = no tint, alpha 0 draws nothing */
    uint16_t slice9_lrtb[4]; /* {0,0,0,0} + no flag = atlas default */
    float origin_x;          /* 0..1; only used when ORIGIN_OVERRIDE set */
    float origin_y;
    float slice9_scale; /* MUST be finite > 0 (helper asserts) */
    uint8_t flip_bits;  /* NT_SPRITE_FLAG_FLIP_X | _FLIP_Y */
    uint8_t flags;      /* NT_UI_IMAGE_SLICE9_OVERRIDE | NT_UI_IMAGE_ORIGIN_OVERRIDE */
} nt_ui_image_style_t;
_Static_assert(sizeof(nt_ui_image_style_t) <= 28, "nt_ui_image_style_t fits in 28 B");

/* Pointed to by Clay_ImageElementConfig.imageData; must outlive the matching nt_ui_walk.
 * The atlas object must stay live until the walk: no nt_resource_step between the widget call and the
 * walk. The element's backgroundColor stays zero: the tint is style.color_packed. Its cornerRadius shapes
 * only the border: bake the rounding of the art into the atlas. */
typedef struct {
    nt_atlas_sprite_t sprite;
    nt_ui_image_style_t style;
    /* Optional per-element material override. .id==0 = use the walker's bound base
     * material; re-bound only when .id differs, so same-material elements batch. */
    nt_material_t material;
    /* NULL = plain image (common case). Non-NULL = custom-attr widget; the block
     * (payload-lifetime scratch) carries the per-vertex attrs. */
    const nt_ui_image_custom_block_t *custom;
} nt_ui_image_payload_t;
_Static_assert(sizeof(nt_ui_image_payload_t) == 40U + sizeof(void *), "nt_ui_image_payload_t stable ABI (44 B wasm / 48 B native)");

/* A widget background: `art` multiplied by `color`, or a flat fill of `color` when no art is set. An art
 * that is set but not resolved draws nothing. Assign art together with its color: style defaults hold fill
 * colors, dark or transparent. */
typedef struct {
    nt_atlas_region_ref_t art; /* atlas.id == 0 = none */
    uint32_t color;            /* 0xAABBGGRR; alpha 0 draws nothing */
} nt_ui_bg_t;
_Static_assert(sizeof(nt_ui_bg_t) == 24, "nt_ui_bg_t stable ABI (16 ref + color + 8B align pad)");

/* geom_mode: bbox rasterization when custom_bytes > 0. REGION = textured emit (real
 * atlas art). GEOMETRY = clean white-region bbox quad for SDF shaders that derive a
 * [-1,1] coord from gl_VertexID&3. See spec "Radial widgets & the custom-attr image path". */
#define NT_UI_IMAGE_GEOM_REGION 0U
#define NT_UI_IMAGE_GEOM_GEOMETRY 1U

/* Frame snapshot passed to the CUSTOM handler.
 *   ctx        — the UI context (read-only): lets a handler read state/material defaults + viewport
 *                without closing over it. Opaque to game handlers (the full struct is engine-internal).
 *   clay_cmd   — opaque Clay_RenderCommand*; boundingBox is in LAYOUT (Y-down).
 *   world_mat4 — column-major mat4 taking LAYOUT point → world (parent chain).
 *                Default 2D ctx bakes the screen Y-flip (LAYOUT Y-down → GL Y-up) into world_mat4;
 *                3D ctx (use_raycast_input) leaves it unflipped — the handler composes view_proj as needed.
 *   opacity    — accumulated [0..1]; multiply into alpha. */
typedef struct {
    const nt_ui_context_t *ctx;
    const void *clay_cmd;
    float world_mat4[16];
    float opacity;
} nt_ui_custom_frame_t;

/* Handler owns any gfx draw state it changes, through nt_gfx only; walker only rebinds sprite material on return. */
typedef void (*nt_ui_custom_handler_t)(const nt_ui_custom_frame_t *frame, void *userdata);

/* Command and borrowed payload must outlive every consuming walk; scratch reset invalidates both.
 * CALLBACK receives data, GAME receives the context handler's user_data. No ownership transfer. */
typedef struct {
    uint8_t type;
    void *data;
    nt_ui_custom_handler_t emit;
} nt_ui_custom_data_t;

#define NT_UI_CUSTOM_TYPE_NONE 0     /* engine anchor: skip, bbox only */
#define NT_UI_CUSTOM_TYPE_GAME 1     /* context handler; emit is unused */
#define NT_UI_CUSTOM_TYPE_CALLBACK 2 /* command handler; emit must be non-NULL */

_Static_assert(sizeof(nt_ui_custom_data_t) == 3U * sizeof(void *), "CUSTOM command layout");

/* Render-time transform — no layout effect.
 * 3D-capable: offset_z + rotation_x/y for card-flip and world-space UI; 2D paths
 * ignore z (rotation_z is the legacy 2D Z-rotation). Text stays sharp under any of them: glyphs are curves. */
typedef struct {
    float offset_x; /* slide-in/out, additive */
    float offset_y;
    float offset_z;
    float rotation_x; /* radians; Euler XYZ order */
    float rotation_y;
    float rotation_z;
    float scale_x; /* 1.0 = default, multiplicative */
    float scale_y;
    float scale_z;
} nt_ui_transform_t;

/* MUST use this, not zero-init — scale must be positive; use opacity=0 to hide. */
static inline nt_ui_transform_t nt_ui_transform_defaults(void) {
    return (nt_ui_transform_t){.offset_x = 0, .offset_y = 0, .offset_z = 0, .rotation_x = 0, .rotation_y = 0, .rotation_z = 0, .scale_x = 1.0F, .scale_y = 1.0F, .scale_z = 1.0F};
}

/* Cleared bit = "ignore the field" — build pass skips composition; walker reads identity. */
#define NT_UI_ELEM_FLAG_HAS_TRANSFORM (1U << 0)
#define NT_UI_ELEM_FLAG_HAS_OPACITY (1U << 1)

/* Attached via Clay's userData slot. ANY non-NULL userData MUST be nt_ui_element_data_t*
 * (walker casts blindly); game pointers go into the user_data field.
 *
 * Composition is scene-graph standard: world_point = accum_parent · L_child · local_point.
 *
 *   CLAY({ .userData = NT_UI_DATA_LAYER(LAYER_BG), ... })
 *   CLAY({ .userData = NT_UI_DATA_FULL(LAYER_HUD, &my_button), ... })
 *   CLAY({ .userData = NT_UI_DATA_XFORM(LAYER_HUD, &t, 0.8F), ... }) */
typedef uint8_t nt_ui_layer_t;

/* Optional per-element payload tagged by special_kind. The union holds a POINTER into frame scratch, so
 * element_data grows by exactly one pointer no matter how many kinds are added, and this header needs only
 * forward decls. NONE (0) = a plain element with no special data (shares the layer singleton). */
typedef struct nt_ui_label_deco nt_ui_label_deco_t; /* full definition in nt_ui_internal.h */
typedef enum {
    NT_UI_SPECIAL_NONE = 0,
    NT_UI_SPECIAL_TEXT_DECO, /* special.text_deco valid */
} nt_ui_special_kind_t;

typedef struct {
    void *user_data;
    nt_ui_layer_t layer;  /* 0..255; lower draws first */
    uint8_t flags;        /* NT_UI_ELEM_FLAG_HAS_TRANSFORM | _HAS_OPACITY */
    uint8_t special_kind; /* nt_ui_special_kind_t; NONE unless this element carries special data */
    uint8_t _reserved;
    nt_ui_transform_t transform; /* identity when !HAS_TRANSFORM */
    float opacity;               /* 1.0F when !HAS_OPACITY */
    union {
        const nt_ui_label_deco_t *text_deco; /* NT_UI_SPECIAL_TEXT_DECO */
    } special;
} nt_ui_element_data_t;
/* 64B on 64-bit, 52B on 32-bit/WASM. */
_Static_assert(sizeof(nt_ui_element_data_t) == (sizeof(void *) == 8 ? 64 : 52), "nt_ui_element_data_t stable ABI");
_Static_assert(sizeof(nt_ui_transform_t) == 36, "nt_ui_transform_t — fail loudly if extended");

#if NT_UI_DEBUG_TOOLS
/* Reserved 240-255 when tools ON; full 0..255 is free for game code when OFF.
 * BG/TEXT split keeps the walker batching one BG->TEXT boundary per segment. */
#define NT_UI_LAYER_DEBUG_HIGHLIGHT ((nt_ui_layer_t)240)
#define NT_UI_LAYER_DEBUG_PANEL_BG ((nt_ui_layer_t)250)
#define NT_UI_LAYER_DEBUG_PANEL_TEXT ((nt_ui_layer_t)251)
_Static_assert(NT_UI_LAYER_DEBUG_HIGHLIGHT >= 240 && NT_UI_LAYER_DEBUG_PANEL_BG >= 240 && NT_UI_LAYER_DEBUG_PANEL_TEXT >= 240, "debug layers must be in engine-reserved range 240-255");
#endif /* NT_UI_DEBUG_TOOLS */

/* Allocates from g_nt_mem_scratch — game MUST init scratch before any CLAY({...}) declaration. */
const nt_ui_element_data_t *nt_ui_make_element_data(nt_ui_layer_t layer, void *user_data);

/* Scratch-alloc + sets HAS_TRANSFORM | HAS_OPACITY. Transform copied by value. */
const nt_ui_element_data_t *nt_ui_make_element_data_xform(nt_ui_layer_t layer, void *user_data, const nt_ui_transform_t *transform, float opacity);

/* For Clay's .userData (void*), use NT_UI_CLAY_DATA() wrapper. */
#define NT_UI_DATA_LAYER(layer_value) nt_ui_make_element_data((layer_value), NULL)
#define NT_UI_DATA_FULL(layer_value, user_ptr) nt_ui_make_element_data((layer_value), (user_ptr))
#define NT_UI_DATA_XFORM(layer_value, t_ptr, opacity_value) nt_ui_make_element_data_xform((layer_value), NULL, (t_ptr), (opacity_value))
#define NT_UI_DATA_XFORM_FULL(layer_value, user_ptr, t_ptr, opacity_value) nt_ui_make_element_data_xform((layer_value), (user_ptr), (t_ptr), (opacity_value))
#define NT_UI_CLAY_DATA(layer_value) ((void *)nt_ui_make_element_data((layer_value), NULL))
/* void*-returning xform variant so Clay's .userData slot needs no const-cast. */
#define NT_UI_CLAY_DATA_XFORM(layer_value, t_ptr, opacity_value) ((void *)nt_ui_make_element_data_xform((layer_value), NULL, (t_ptr), (opacity_value)))

/* Required per context before the first walk: the walk asserts both materials and draws nothing until
 * the atlas publishes. Every published object must hold the named 1x1, PPU 1 white region (asserted);
 * a replacement is followed by name. */
void nt_ui_set_atlas_white_region(nt_ui_context_t *ctx, nt_resource_t atlas, uint64_t white_name_hash);
void nt_ui_set_sprite_material(nt_ui_context_t *ctx, nt_material_t sprite_material);
void nt_ui_set_text_material(nt_ui_context_t *ctx, nt_material_t text_material);
/* NULL fn silently skips CUSTOM commands. userdata may be NULL. Non-NULL userdata
 * is stored by reference and passed to each CUSTOM call until the handler is
 * replaced; caller owns it and the UI context never frees it. */
void nt_ui_set_custom_handler(nt_ui_context_t *ctx, nt_ui_custom_handler_t fn, void *userdata);

void nt_ui_module_init(void);
void nt_ui_module_shutdown(void);

typedef struct {
    uint32_t max_elements; /* Clay layout-element cap. */
    /* true = raycast hit-test against game's view_proj (3D ctx); every frame passes it in
     * nt_ui_frame_desc_t.view_proj. false (default) =
     * inverse-affine 2D hit-test against baked screen-space transform. */
    bool use_raycast_input;
    /* 3D ctx render-only depth bias. 0 = off. Positive values draw deeper hierarchy levels
     * slightly closer in NDC Z; hit-test keeps using the unbiased widget plane. Panels whose
     * backgrounds write depth need it above 0, or their children are coplanar with the background. */
    float element_depth_bias_ndc;
    /* Absolute z-band of overlay stack slot 0 (> 0); default from nt_ui_create_desc_defaults. */
    int16_t overlay_zband_stride;
    /* Per-id retained-state pool size; MUST be power-of-2. 0 = default NT_UI_STATE_SLOTS. */
    uint32_t state_slots;
    /* Linear-probe window for the state pool; 1..state_slots. 0 = default NT_UI_STATE_PROBE_MAX. */
    uint32_t state_probe_max;
    /* Per-rich-BLOCK frame-scratch caps; each 0 = compile-time NT_UI_RICH_MAX_* default. Rich blocks
     * coexist (deferred Clay-walker emit) so the cost is per-block-cap x blocks-per-frame -- lower
     * them for a memory-constrained / labels-only context. */
    uint32_t rich_max_runs;
    uint32_t rich_max_styles;
    uint32_t rich_max_text_bytes;
} nt_ui_create_desc_t;

static inline nt_ui_create_desc_t nt_ui_create_desc_defaults(void) {
    return (nt_ui_create_desc_t){
        .max_elements = NT_UI_DEFAULT_MAX_ELEMENT_COUNT,
        .use_raycast_input = false,
        .element_depth_bias_ndc = 0.0F,
        .overlay_zband_stride = NT_UI_OVERLAY_ZBAND_STRIDE,
        .state_slots = 0U,         /* 0 = compile-time NT_UI_STATE_SLOTS default */
        .state_probe_max = 0U,     /* 0 = compile-time NT_UI_STATE_PROBE_MAX default */
        .rich_max_runs = 0U,       /* 0 = compile-time NT_UI_RICH_MAX_RUNS default */
        .rich_max_styles = 0U,     /* 0 = compile-time NT_UI_RICH_MAX_STYLES default */
        .rich_max_text_bytes = 0U, /* 0 = compile-time NT_UI_RICH_MAX_TEXT_BYTES default */
    };
}

size_t nt_ui_min_arena_size(const nt_ui_create_desc_t *desc);
nt_ui_context_t *nt_ui_create_context(void *arena, size_t arena_size, const nt_ui_create_desc_t *desc);
void nt_ui_destroy_context(nt_ui_context_t *ctx);

/* The ctx's 3D-mode flag (the create-desc use_raycast_input). Lets read-only consumers (e.g. the
   probe / devapi) report a 2D-vs-3D projection tag without reaching into the opaque ctx. */
bool nt_ui_context_uses_raycast(const nt_ui_context_t *ctx);

void nt_ui_set_font(nt_ui_context_t *ctx, uint16_t font_id, nt_font_t font);

/* A device rect: pixels of the surface the walk draws into, top-left origin. */
typedef struct {
    int32_t x, y, w, h;
} nt_ui_viewport_t;

/* A frame's layout and the one device rect it maps onto, per axis. Input, the walk's viewport and
 * scissor, the debug overlays and the game's Globals.resolution all read the viewport.
 * viewport.w, h > 0; x, y may be negative and the rect larger than the surface (CROP). */
typedef struct {
    float layout_w, layout_h; /* Clay layout size, > 0 */
    nt_ui_viewport_t viewport;
} nt_ui_mapping_t;

typedef enum {
    NT_UI_SCALE_STRETCH,   /* layout = ref; the viewport is the whole framebuffer -- aspect distorted */
    NT_UI_SCALE_LETTERBOX, /* fit inside, bars; layout = ref */
    NT_UI_SCALE_CROP,      /* fit outside, edges clipped (negative viewport origin); layout = ref */
    NT_UI_SCALE_EXPAND,    /* fit inside; the layout grows past ref to fill the framebuffer */
} nt_ui_scale_mode_t;

/* Maps a reference resolution (ref_w, ref_h > 0) to the framebuffer; recompute per frame. fb_w, fb_h > 0: skip the UI
 * frame on an empty framebuffer (minimized window). The viewport is rounded once, size first: whole
 * pixels, at most half a pixel of aspect error per axis. */
nt_ui_mapping_t nt_ui_compute_scale(float ref_w, float ref_h, nt_ui_scale_mode_t mode, int32_t fb_w, int32_t fb_h);

/* The 2D UI projection of a frame's mapping: layout x=[0,layout_w], y=[0,layout_h] maps to GL Y-up world;
 * nt_ui_walk folds Clay Y-down into world_mat4 for 2D/screen passes. Build it from the mapping the frame
 * begins with, so the draw and the hit-test share one layout size. */
void nt_ui_make_screen_view_proj(const nt_ui_mapping_t *mapping, float out_view_proj[16]);

/* Device px to layout through the viewport of the last nt_ui_begin (cglm vec2 = float[2], passed
 * float[16]-style so the public header stays cglm-free). No Y-flip (device and Clay layout are both Y-down). */
void nt_ui_screen_to_layout(const nt_ui_context_t *ctx, const float screen[2], float out_layout[2]);

/* The device pixels of layout rect [l, r) x [t, b) under the viewport of the last nt_ui_begin, each
 * edge rounded by the pixel-center rule, as the walk rounds its clips; an empty rect gets w or h 0. */
nt_ui_viewport_t nt_ui_layout_rect_to_screen(const nt_ui_context_t *ctx, float l, float t, float r, float b);

/* One frame's input. nt_ui_begin converts the pointers, resolves the front-most record per pointer
 * and decides the scroll gestures once, from it: every step and query of the frame then only reads.
 *
 * view_proj (3D ctx only, required there; finite, non-singular): baked.m carries NO implicit Y-flip,
 * so it maps LAYOUT-space input (Y-down, matching Clay) to clip space directly — `glm_ortho(0, w, h,
 * 0, near, far)` for screen-fit 3D UI, lookAt with up = (0, -1, 0) for perspective world UI. The
 * sprite/text materials must receive the SAME view_proj through the game's frame uniforms before
 * nt_ui_walk, or the drawn geometry will not match the hit-test. */
typedef struct {
    nt_ui_mapping_t mapping;      /* required (nt_ui_compute_scale); pointers are in its viewport's pixels */
    float dt;                     /* seconds, >= 0 */
    const nt_pointer_t *pointers; /* RAW DEVICE coords; [0..count) drive multitouch (see nt_ui_interaction_t) */
    uint32_t pointer_count;       /* 1..NT_INPUT_MAX_POINTERS */
    uint32_t primary;             /* anchors menus, the Clay feed and the inspector */
    float px_per_dp;              /* required, > 0: device px per dp (the window DPR); gesture tolerances are finger sizes */
    const float *view_proj;       /* 3D ctx: mat4 (above); 2D ctx: NULL */
    const float *occlusion;       /* per pointer: 3D the max ray distance, e.g. the nearest world hit; 0 hides it (2D: 0 or +INFINITY); NULL = none */
    bool no_keys;                 /* no key owner this frame: a context in front has the keys (its nt_ui_wants_keyboard) */
} nt_ui_frame_desc_t;

void nt_ui_begin(nt_ui_context_t *ctx, const nt_ui_frame_desc_t *frame);
void nt_ui_end(nt_ui_context_t *ctx);

/* Extensible widget descriptor for the inspector. Descriptors must be pointer-stable
 * for the registering module's lifetime (static const is the canonical pattern).
 *
 *   static const nt_ui_widget_def_t INV_SLOT_DEF = {
 *       .name = "inv_slot", .pill_color = 0xFFB060A0,
 *   };
 *   nt_ui_widget_register(ctx, id, &INV_SLOT_DEF, NULL, true); */
typedef struct nt_ui_widget_def_t {
    const char *name;    /* shown in inspector pill; e.g. "button" */
    uint32_t pill_color; /* 0xAABBGGRR */
    /* Reserved for future extension (icon region, tooltip, ...). */
    uint32_t _reserved;
} nt_ui_widget_def_t;
_Static_assert(sizeof(nt_ui_widget_def_t) == (sizeof(void *) == 8 ? 16 : 12), "nt_ui_widget_def_t stable ABI (ptr + 2 u32, padded to ptr alignment)");

/* `pad_lrtb` (optional) is the touch-target inflation; pass NULL for none.
 * Storage is direct-mapped, replace-on-collision (observability-only). */
#if NT_UI_DEBUG_TOOLS
void nt_ui_widget_register(nt_ui_context_t *ctx, uint32_t id, const nt_ui_widget_def_t *def, const int16_t pad_lrtb[4], bool enabled);
#else
static inline void nt_ui_widget_register(nt_ui_context_t *ctx, uint32_t id, const nt_ui_widget_def_t *def, const int16_t pad_lrtb[4], bool enabled) {
    (void)ctx;
    (void)id;
    (void)def;
    (void)pad_lrtb;
    (void)enabled;
}
#endif

/* Returns NULL when no widget is registered at that id; pointer is caller-owned. */
const nt_ui_widget_def_t *nt_ui_widget_lookup(const nt_ui_context_t *ctx, uint32_t id);

/* Returns false (out untouched) when the id is unregistered or has no recorded padding. */
bool nt_ui_widget_get_hit_padding(const nt_ui_context_t *ctx, uint32_t id, int16_t out_lrtb[4]);

// #region probe
/* Flat POD tree extraction for a bot / smoke-test. Clay-free by contract: no Clay type may appear
 * in the node struct or the collect signature. id_string is COPIED into a node-owned fixed-cap
 * buffer on collect (the borrowed Clay pointer dies at the next nt_ui_begin). DEBUG_TOOLS-gated. */

#ifndef NT_UI_PROBE_ID_CAP
#define NT_UI_PROBE_ID_CAP 64 /* owned id_string copy cap incl. NUL */
#endif
#ifndef NT_UI_PROBE_TEXT_CAP
#define NT_UI_PROBE_TEXT_CAP 64 /* owned text / label copy cap incl. NUL */
#endif
/* Fallback cap for the caller-buffer nt_ui_probe_collect form (tests / general callers). The devapi
   path uses nt_ui_probe_collect_owned, whose arena scratch is sized to the ctx RUNTIME max_elements, so
   it never count-truncates regardless of this compile-time default. */
#ifndef NT_UI_PROBE_MAX_NODES
#define NT_UI_PROBE_MAX_NODES NT_UI_DEFAULT_MAX_ELEMENT_COUNT
#endif

/* Coarse role tag. Registered widgets resolve to their def->name; unregistered elements fall
 * back to the Clay config-mask kind (box/text/image/floating). */
typedef enum nt_ui_probe_role_t {
    NT_UI_PROBE_ROLE_BOX = 0, /* default / unregistered container */
    NT_UI_PROBE_ROLE_TEXT,
    NT_UI_PROBE_ROLE_IMAGE,
    NT_UI_PROBE_ROLE_FLOATING,
    NT_UI_PROBE_ROLE_WIDGET, /* a registered widget; name carries the specific kind (def->name) */
} nt_ui_probe_role_t;

/* Flat node, NO Clay types. parent is emitted from the DFS stack (NT_UI_PROBE_NO_PARENT for roots);
 * bounds = {x, y, w, h} device px, top-left (the space of nt_ui_mapping_t.viewport). collect emits nodes incl. invisible/offscreen/disabled
 * so the bot decides what to filter; up to the caller's cap (NT_UI_PROBE_MAX_NODES static form; ctx
 * max_elements arena form), then truncated (see collect). */
#define NT_UI_PROBE_NO_PARENT 0U /* root nodes have id != 0, so 0 is an unambiguous "no parent" */

typedef struct nt_ui_probe_node_t {
    uint32_t id;     /* Clay element id */
    uint32_t parent; /* parent id, or NT_UI_PROBE_NO_PARENT for a root */
    nt_ui_probe_role_t role;
    char id_string[NT_UI_PROBE_ID_CAP]; /* owned copy, NUL-terminated */
    char text[NT_UI_PROBE_TEXT_CAP];    /* own text content (text leaves only), NUL-terminated */
    char label[NT_UI_PROBE_TEXT_CAP];   /* first text-child caption, distinct from text */
    char role_name[NT_UI_PROBE_ID_CAP]; /* registered def->name when role==WIDGET, else "" */
    float bounds[4];                    /* x, y, w, h: the AABB of the box as projected, device px, top-left */
    float shown[4];                     /* the whole pixels of bounds the draw covers (rounded, cut by its clip), same space */
    uint16_t id_string_len;
    uint16_t text_len;
    uint16_t label_len;
    uint16_t child_count; /* number of direct children emitted in this collect */
    bool visible;         /* shown is not empty AND composed opacity > threshold */
    bool enabled;         /* per-id slot signal; unregistered -> true */
} nt_ui_probe_node_t;

#if NT_UI_DEBUG_TOOLS
/* Collects the LAST completed frame's tree into `out` (up to `cap` nodes). Writes the node count to
 * *out_count (nullable). Sets *out_truncated (nullable) true when the walk stopped early — the `cap`
 * node limit or the internal DFS-stack limit was hit, so the tree is partial. Returns the count.
 * ctx must have completed nt_ui_end. Stops at `cap`; never writes past out[cap-1]. */
uint32_t nt_ui_probe_collect(const nt_ui_context_t *ctx, nt_ui_probe_node_t *out, uint32_t cap, uint32_t *out_count, bool *out_truncated);

/* Owned-scratch collect: walks into the ctx's arena probe_scratch (cap = max_elements) and returns it.
 * Because the scratch tracks the ctx element budget, a within-capacity tree never count-truncates —
 * *out_truncated then reflects ONLY the internal DFS-stack depth limit, not an element-count cap.
 * The returned pointer is owned by the ctx and stays valid until the next collect on this ctx. */
const nt_ui_probe_node_t *nt_ui_probe_collect_owned(const nt_ui_context_t *ctx, uint32_t *out_count, bool *out_truncated);

/* Whether element `id` of the last completed frame takes a pointer at device px (x, y): inside its clip and
 * its box, as the front-most resolve tests each record, before the records compete. */
bool nt_ui_probe_hits(const nt_ui_context_t *ctx, uint32_t id, float x, float y);
#else
static inline uint32_t nt_ui_probe_collect(const nt_ui_context_t *ctx, nt_ui_probe_node_t *out, uint32_t cap, uint32_t *out_count, bool *out_truncated) {
    (void)ctx;
    (void)out;
    (void)cap;
    if (out_count != NULL) {
        *out_count = 0U;
    }
    if (out_truncated != NULL) {
        *out_truncated = false;
    }
    return 0U;
}

static inline const nt_ui_probe_node_t *nt_ui_probe_collect_owned(const nt_ui_context_t *ctx, uint32_t *out_count, bool *out_truncated) {
    (void)ctx;
    if (out_count != NULL) {
        *out_count = 0U;
    }
    if (out_truncated != NULL) {
        *out_truncated = false;
    }
    return NULL;
}
#endif
// #endregion

/* Order: tree root (band, then declaration), then layer asc within each barrier-delimited run of one root, then command order. SCISSOR/CUSTOM are hard barriers. */
/* Draws into the open pass at the viewport of the last nt_ui_begin and leaves the pass viewport and
 * scissor there: set your own before drawing after it. */
void nt_ui_walk(nt_ui_context_t *ctx);

/* Window delta over the walk in recorded draws (merged draws count once); includes CUSTOM-handler draws. */
uint32_t nt_ui_get_last_walk_draw_calls(const nt_ui_context_t *ctx);
/* Total Clay commands incl. SCISSOR/CUSTOM/NONE. */
uint32_t nt_ui_get_last_walk_command_count(const nt_ui_context_t *ctx);
/* CPU timings (ms); each reset to 0 on early-out walks. */
float nt_ui_get_last_layout_ms(const nt_ui_context_t *ctx);
float nt_ui_get_last_build_tree_ms(const nt_ui_context_t *ctx);
/* Excludes draining the caller's pending geometry (same scope as draw_calls). */
float nt_ui_get_last_walk_ms(const nt_ui_context_t *ctx);
/* Monotonic; nonzero delta across frames means raise NT_UI_ANIM_SLOTS. */
uint32_t nt_ui_get_anim_collision_count(const nt_ui_context_t *ctx);
/* Per-type command counts (pre-emit; use draw_calls for GPU cost). */
uint32_t nt_ui_get_last_walk_rect_command_count(const nt_ui_context_t *ctx);
/* Counts Clay IMAGE render-commands (nt_ui_image UI images) only. Inline rich-text images emit inside the
 * rich block's coalesced sprite batch during its CUSTOM self-emit -- they are NOT Clay commands and do NOT
 * count here (see nt_ui_rich_test_image_emit_count for the rich-image probe). */
uint32_t nt_ui_get_last_walk_image_command_count(const nt_ui_context_t *ctx);
uint32_t nt_ui_get_last_walk_text_command_count(const nt_ui_context_t *ctx);
uint32_t nt_ui_get_last_walk_border_command_count(const nt_ui_context_t *ctx);
/* Scissor changes the walk made between commands: each also ends a draw merge. */
uint32_t nt_ui_get_last_walk_scissor_command_count(const nt_ui_context_t *ctx);

// #region transform_opacity_api
/* Transforms/opacity attach via Clay's userData (NT_UI_DATA_XFORM / _FULL);
 * build_tree composes them into tree_baked. Clipping uses Clay's `.clip = {...}`. */

/* data is passed through to the handler registered via nt_ui_set_custom_handler. */
void nt_ui_custom(nt_ui_context_t *ctx, const nt_ui_element_data_t *elem_data, void *data);

// #region interaction_api
/* Engine-owned, transform-aware: inverse-affine via prev-frame tree_baked,
 * then point-in-bbox against Clay's persistent layout bbox. */

/* Wraps Clay_GetElementId; result is never 0. Asserts s != NULL. */
uint32_t nt_ui_id(const char *s);

/* Collision-safe 32-bit id fold (Knuth/Murmur mix): spreads (base, key) far apart so consecutive
 * seeds' Clay anon-child spaces never overlap (an additive base+key would alias -> DUPLICATE_ID).
 * Pure; folds 0 to 1 (the no-widget sentinel). Shared by child ids, vlist rows, tabbar tabs. */
static inline uint32_t nt_ui_fmix_id(uint32_t base, uint32_t key) {
    uint32_t h = base * 0x9E3779B1U;
    h = h ^ (key * 0x85EBCA6BU);
    h = (h ^ (h >> 13)) * 0xC2B2AE35U;
    h = h ^ (h >> 16);
    return (h != 0U) ? h : 1U;
}

/* Child id from a parent scope + a string label (fmix, never 0) — game code derives per-widget
 * ids without inventing numeric salts: nt_ui_child_id(row_id, "btn") recycles with row_id. */
uint32_t nt_ui_child_id(uint32_t parent_id, const char *label);

/* `found == false` if id was not declared the immediately preceding frame. */
typedef struct {
    float x, y, width, height;
    bool found;
} nt_ui_bbox_t;
nt_ui_bbox_t nt_ui_get_bbox(const nt_ui_context_t *ctx, uint32_t id);

/* Multitouch (α-semantics: single capture per widget). step/query iterate all
 * frame_pointers[0..count) and resolve the pointer that "owns" each widget:
 *   - if a pidx is already holding the id, it stays the owner
 *   - else the first pressed_now pointer over the widget captures it
 *   - additional fingers landing on a captured widget are silently ignored
 *   - a pointer bound to one widget is invisible to all other widgets
 * Aggregated interaction_t.hovered = any pointer over; pressed/released/clicked
 * track the single owner pidx. pointer and the positions are the owning pointer's,
 * else the right-clicking one's, else the first hovering one's, else the primary's;
 * distance is the right-clicking one's when no pointer holds the widget, else the first hovering one's. */
/* This-frame pointer vs PREVIOUS-frame bbox (1-frame IM lag). */
typedef struct {
    bool hovered;           /* the pointer's target is this widget; for its holder, the target lies in it */
    bool pressed;           /* currently captured (held) */
    bool pressed_now;       /* press began this frame */
    bool released_now;      /* the capture ended this frame on its real release (also off-widget), not cancelled */
    bool clicked;           /* released_now while hovered -> one-shot */
    bool double_clicked;    /* step only: 2nd press within the dbl window+radius -> one-shot */
    bool gesture_pending;   /* an enclosing scroll may still take this press: hold off value changes; a pending release is a tap */
    bool right_clicked;     /* the release of a gesture whose first press was the right button, not on the top overlay's catcher, with this widget the target */
    float hold_secs;        /* seconds since the press while the capturing pointer stays over the widget; 0 otherwise */
    float hold_prev_secs;   /* hold_secs of the previous frame */
    float press_pos[2];     /* where press began (UI-space) */
    float pos[2];           /* current pointer pos (UI-space) */
    float drag_dx, drag_dy; /* = pos - press_pos (convenience) */
    uint32_t pointer;       /* the frame slot (index into nt_ui_frame_desc_t.pointers) the fields above read */
    float distance;         /* 3D ctx: world distance (near-plane-relative) to this widget; 0 in 2D */
} nt_ui_interaction_t;

/* Front-most interactive record under a pointer, resolved per frame (3D: nearest; then tree root, then record). */
typedef struct {
    uint32_t id;    /* 0 = none under the pointer */
    float distance; /* world distance in 3D ctx; 0 in 2D */
} nt_ui_hot_t;

/* Pure read: same result N times per frame; safe outside begin/end. Capture and button edges live
 * in nt_ui_step; once the step has run, read one-shot edges from its result. */
nt_ui_interaction_t nt_ui_query_interaction(nt_ui_context_t *ctx, uint32_t id);

/* Drag axes a widget consumes itself (slider, thumb, custom draggable): a drag along them stays with
 * the widget instead of being taken by an enclosing scroll. */
#define NT_UI_DRAG_X ((uint8_t)1U)
#define NT_UI_DRAG_Y ((uint8_t)2U)

typedef struct {
    const int16_t *pad_lrtb; /* inflates the bbox BEFORE the inverse-affine (touch targets); NULL = none, each >= 0 */
    uint8_t drag_axes;       /* NT_UI_DRAG_X | NT_UI_DRAG_Y; 0 = taps only (a scroll may take the drag) */
} nt_ui_step_desc_t;

/* MUTATING — call ONCE per widget per frame from the widget's begin. desc NULL = unpadded, no drag axes. */
nt_ui_interaction_t nt_ui_step(nt_ui_context_t *ctx, uint32_t id, const nt_ui_step_desc_t *desc);

/* One-shot long press: true on the frame the hold crosses secs > 0. secs must stay constant for the
 * whole hold. Compares stored values: subtracting dt could round across secs and fire twice. */
bool nt_ui_hold_crossed(const nt_ui_interaction_t *in, float secs);

/* Linear 0..1 ramp toward secs > 0 while the hold is live, 0 otherwise (the hold-to-confirm signal). */
float nt_ui_hold_progress(const nt_ui_interaction_t *in, float secs);

/* Drag slop (dp): how far a press moves along an axis before an enclosing scroll or a draggable
 * widget takes it (Android touchSlop). */
#ifndef NT_UI_DRAG_SLOP_DP
#define NT_UI_DRAG_SLOP_DP 8.0F
#endif

/* Wheel latch time (secs, UI time): a wheel tick within it of the previous one stays on the scroll that took that
 * one (macOS and browsers latch a wheel transaction the same way). */
#ifndef NT_UI_WHEEL_LATCH_SECS
#define NT_UI_WHEEL_LATCH_SECS 0.5F
#endif

/* App-wide gesture constants: the double-click window (secs) and the move radius (dp) within which a
 * second press still counts as a double-click. Hold/long-press is NOT cancelled by movement — only when the
 * pointer stops targeting the widget (leaves it, or a later record covers it). In UI time. Asserts each is finite and >= 0. Defaults: 0.5 s, 16 dp. */
void nt_ui_set_gesture_constants(nt_ui_context_t *ctx, float dbl_window_secs, float move_radius_dp);

/* Inert occluder: enters id into the interactive registry so it wins next-frame front-most
 * arbitration over widgets behind it (the pointer can't leak through), but never captures or
 * clicks; nt_ui_query_interaction on it reads like an unstepped widget (hover and the press edge while
 * it is the target, over the area pad_lrtb gives it). Disabled widgets call this so a modal/overlay blocks input to whatever sits
 * underneath. pad_lrtb inflates the block area (NULL = none, asserts >= 0). */
void nt_ui_block_pointer(nt_ui_context_t *ctx, uint32_t id, const int16_t pad_lrtb[4]);

/* Pointer `pointer_index` of the frame desc is the UI's: its gesture's first press had a target (a widget, a blocker, a
 * scroll, an open overlay's catcher), up to the release of its last button; a free pointer has a target or its wheel
 * is latched. Decided at nt_ui_begin (an inert scroll may drop its wheel latch later in the frame): read it after begin. */
bool nt_ui_wants_pointer(const nt_ui_context_t *ctx, uint32_t pointer_index);

/* True when the UI owns this frame's keys: a focused text field, else last frame's live top overlay (a modal, a
 * menu, a combo list); never in a context begun with no_keys. Fixed at nt_ui_begin, so read it after begin; the
 * game gates its hotkeys on it, and passes it as no_keys to the contexts behind this one. */
bool nt_ui_wants_keyboard(const nt_ui_context_t *ctx);

/* Overlays (a popup, a modal, a menu; opened by nt_ui_popup_open, nt_ui_modal_open, nt_ui_menu_open): close starts
 * the fade of `id` and of every overlay opened inside it, is_open asks. Callable anywhere, also between frames
 * (spec: "Input ownership"). */
void nt_ui_close(nt_ui_context_t *ctx, uint32_t id);
bool nt_ui_is_open(const nt_ui_context_t *ctx, uint32_t id);

/* The keys and typed chars of this frame, read by the widget `id`: answered only while `id` owns the keys
 * (the focused field, else the top overlay, fixed at nt_ui_begin) outside an inert subtree, so a widget never
 * reads another's key. */
bool nt_ui_key_pressed(const nt_ui_context_t *ctx, uint32_t id, nt_key_t key);
bool nt_ui_key_down(const nt_ui_context_t *ctx, uint32_t id, nt_key_t key);
bool nt_ui_pop_char(const nt_ui_context_t *ctx, uint32_t id, uint32_t *out_codepoint);

/* Front-most interactive record under the pointer this frame (3D: nearest within the occlusion
 * cutoff first; then the later tree root — band, then declaration; then the later-declared element
 * in that root). Neither the draw layer nor the nt_ui_step call order is consulted.
 * Resolved by nt_ui_begin from the prev-frame registry: stepped widgets, blockers, scroll surfaces
 * (a scroll id over its empty area) and scrollbars. id 0 = none. */
nt_ui_hot_t nt_ui_pointer_hot(const nt_ui_context_t *ctx, uint32_t pointer_index);

/* True when a pointer's target is id or an element declared inside id, floating ones included (CSS :hover
 * on an ancestor). The target is the pointer's front-most record; a held pointer targets its capture
 * holder instead, and only while it is over it. id need not be interactive. Last frame's layout, like
 * every query. Read-only; `hovered` stays "this record is the target". */
bool nt_ui_hovered_within(const nt_ui_context_t *ctx, uint32_t id);
// #endregion

// #region test_access
#ifdef NT_TEST_ACCESS
nt_ui_context_t *nt_ui_test_inframe_ctx(void);

float nt_ui_test_clay_pointer_x(const nt_ui_context_t *ctx);
float nt_ui_test_clay_pointer_y(const nt_ui_context_t *ctx);
int nt_ui_test_clay_pointer_down(const nt_ui_context_t *ctx); /* 0 released, 1 pressed */

/* Capture state read from test TU. active_id 0 = no capture. */
uint32_t nt_ui_test_capture_active_id(const nt_ui_context_t *ctx, uint32_t pointer_index);

/* Whether `id` takes a pointer at device px (x, y) with hit padding pad_lrtb (nullable), the front-most resolve's
 * per-record test. Padding is in layout space (rotates with the widget). */
bool nt_ui_test_hit(nt_ui_context_t *ctx, uint32_t id, float x, float y, const int16_t pad_lrtb[4]);

/* Count of segmentable cmds with NULL userData (= implicit layer-0 fallback). */
uint32_t nt_ui_test_last_walk_unlayered_count(const nt_ui_context_t *ctx);

int32_t nt_ui_test_clay_default_max_element_count(void);
int32_t nt_ui_test_clay_default_max_measure_text_word_cache_count(void);
#endif
// #endregion

/* Widget headers NOT re-exported — keeps clay.h out of the public umbrella. */

#endif /* NT_UI_H */
