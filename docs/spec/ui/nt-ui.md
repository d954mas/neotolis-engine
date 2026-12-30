# nt_ui Module

The minimal immediate-mode UI module built on vendored Clay: what it deliberately
is not, the Clay dependency contract, the render-time transform pipeline, the
interaction and arbitration model, the anim cache and state pool, stateful
widgets, scroll physics, virtualization, text input, popups and menus, and the
two known rendering limitations.

Related: [Scope](../core/scope.md), [Core Principles](../core/principles.md), [Rich Text](rich-text.md), [Radial Widgets](radial-widgets.md), [Render Items, Sorting, Batching](../render/items-sorting-batching.md)

## Not a full UI framework

`nt_ui` is a minimal immediate-mode layout + render bridge module. It is **not**
a full UI framework — no widget authoring tools, no styling pipeline beyond
inline calls, no asset hot-reload of UI definitions, no scene-graph
integration. Game owns the loop and render order; `nt_ui` provides
building blocks per the engine's "set of modules" principle.

## Clay as a public dependency

`NT_UI_TIMING_ENABLED` independently selects layout/build/walk measurement.
OFF keeps the getters but returns zero without clock reads or timing fields;
see [optional measurements](../debug/logging-errors-debugging.md#optional-measurements).

`nt_ui_rich` is an optional library in the UI family: link it alongside `nt_ui`
for rich text and markup. It depends on `nt_ui_interface`, leaving the executable
to select the UI implementation. It shares the UI private ABI and must be built with the
same engine sources. The base `nt_ui` library does not link it. Ordinary labels
and widgets need only `nt_ui`.

### CUSTOM command callbacks

`nt_ui_custom_data_t` carries a type, borrowed `data`, and `emit` callback.
`NONE` is an inert layout anchor. `GAME` preserves the context handler installed
by `nt_ui_set_custom_handler`, receiving that handler's user data; `emit` is unused.
`CALLBACK` requires a non-NULL `emit` and invokes it with the frame snapshot and
the command's `data`. Rich text creates one CALLBACK command per solved block;
the walker has no direct reference to the rich renderer.

The command and payload must outlive every consuming walk. Frame-scratch data
is invalidated by the scratch reset (`nt_arena_reset(&g_nt_mem_scratch)`); the engine never frees user data.
Repeated walks may invoke the callback again. A callback must not re-enter walk,
change the layout tree, or reset scratch. It preserves active clipping and owns
the GPU state it touches. Sprites and text record at the call, so call order is
draw order and the walker drains nothing around the callback. Every later sprite
and text command selects its own material, so a callback may leave another
sprite or text material selected. A callback that emits sprites or text calls
`nt_sprite_renderer_set_material` or `nt_text_renderer_set_material` first: the
selection it finds is whatever an earlier command left. The walk's draw count (`nt_ui_get_last_walk_draw_calls`)
counts the draws the walk added, so a walk whose first sprite or text draw merges
into the caller's preceding draw in the same pass adds nothing for it.
The supplied frame contains the composed world matrix, opacity, context and
layout-space Clay command.

Consumers must recompile after this public-struct change: the wrapper is 12 bytes
on wasm32 and 24 bytes on native 64-bit. Existing GAME/NONE aggregate initializers
zero the new trailing field. Replace direct `NT_UI_CUSTOM_TYPE_RICH_TEXT`
construction with CALLBACK plus the desired function; rich API callers need no
manual callback setup.

### Public Clay surface

`NT_UI_CLAY_DEBUG_VIEW` defaults to **OFF** in every preset, independently of
`NT_UI_DEBUG_TOOLS` (the Neotolis inspector). OFF removes Clay's built-in debug
renderer, helpers, strings, per-element debug data and arena allocations. It
preserves layout and duplicate-ID reporting. The vendor guard is private to the
Clay implementation TU; applications use the same public headers.

With OFF, `Clay_IsDebugModeEnabled()` returns false and
`Clay_SetDebugModeEnabled(false)` is valid. Passing true reports the disabled
feature through the existing error handler; Neotolis treats this as an assert.
Enable `-DNT_UI_CLAY_DEBUG_VIEW=ON` explicitly to use the view. `nt_ui_begin`
resets it to false as before; call `Clay_SetDebugModeEnabled(true)` after begin
and before `nt_ui_end` to inspect that frame. Layout finalization reserves the
sidebar width, keeping the panel inside the viewport and shrinking the content
area. The next frame uses the full width unless the game enables the view again.
Both view settings work with the engine inspector ON or OFF. Internal debug
child floats use relative z offsets, like other engine floating elements.

Clay v0.14 is vendored as a **public** dependency of `nt_ui`: game
code declares layout and widgets via `CLAY_*` macros directly,
while `nt_ui` owns lifecycle (contexts, the walker that turns Clay's
render commands into sprite/text renderer calls). Styling is
game-owned: `nt_ui_label_style_t` is a plain data struct passed by
const-pointer; engine ships no theme manager or style registry. This
is a deliberate compromise — wrapping Clay's full surface in an
engine-owned adapter API would be ~100+ shim functions for no
benefit beyond hiding the dependency. The cost we accept is that
Clay's pinned API (`CLAY_PINNED_MAJOR/MINOR` enforced via
`_Static_assert` in `nt_ui.c`) becomes part of the engine's
publicly-promised surface; bumping Clay can require coordinated
game-side changes.

## Font measurements

Each context keeps the last `nt_font_content_epoch` it saw. Before layout,
`nt_ui_begin` resets Clay's measurement cache if any font was filled since,
including when this context was inactive during the fill. `nt_ui_set_font`
forces the next reset when a different handle is bound under the same font ID.
GPU glyph eviction and texture recovery do not change the epoch. A destroyed
font may stay bound while no text uses its font ID; using it is invalid, and the
measurement callback or text rendering asserts.
Fill fonts before `nt_ui_begin`: a fill after it leaves this frame's Clay
measurements stale until the next begin.

## Widget IDs

Never assign sibling widget IDs as `base_id + index`: Clay's anonymous child IDs
are additive (`seed + offset`), so consecutive seeds can collide with children of
adjacent widgets. Derive sub-IDs with `nt_ui_child_id` / `nt_ui_fmix_id` instead.
Clay's element ID hashmap retains IDs for one frame: `Clay_EndLayout` prunes
every ID not declared in that frame, and the next frame still reads the boxes of
the IDs it kept. The table holds `2 × max_elements` IDs, one per element for the
previous and current frame. An element with an explicit ID whose declaration
calls `Clay_Hovered`, `Clay_OnHover` or `Clay_GetScrollOffset` also keeps an
anonymous alias ID; nt_ui widgets never do. A frame past Clay's per-frame
capacity (`max_elements - 1` layout elements, or its configs and render commands
sized by `max_elements`) asserts. Per-ID widget state in `nt_ui_state` is not
pruned, so stateful widgets with ever-new IDs still need recycling.

A floating `parentId` must name an element declared earlier in the same frame
(NT patch 8). A kept ID or a later declaration does not qualify; the declaration
asserts through Clay's error callback.

## Floating zIndex is relative

Upstream Clay sorts every floating element globally by its own
`zIndex`. The vendored copy diverges (NT patch 4 in `deps/clay/clay.h`):
a floating declared inside another floating gets `parent_z + own_z`, so
`zIndex` reads as a stacking context, like CSS. A widget's floating part
therefore composes anywhere without knowing its global band, which is
what lets the slider thumb, the input caret and the scrollbar declare a
bare delta instead of reading the modal subsystem's depth counter.

A delta of 0 ties with the parent and, since the root sort is stable,
paints after it with a same-frame bbox. A NEGATIVE delta sorts ahead of
its parent and reads the parent's PREVIOUS-frame bbox; one part uses
it, the inspector highlight, which attaches to a base-band element. An
overlay part that must lie right under its panel (the catcher) takes the
panel's delta and is declared before the panel instead: a negative delta
would also sink under the overlay the panel is nested in.

Bands accumulate with declaration nesting, NOT with attachment:
`attachTo = ROOT` still stacks where it was declared. Overlays are the
exception: each takes an absolute band from its slot in the overlay stack (see
"Overlay stack"), slot `i` at `overlay_zband_stride + i *
NT_UI_OVERLAY_MAX`, whatever floating encloses it (popup-core declares
the difference as its delta), so an overlay opened later covers every earlier
one together with its widget parts. A game floating with its own positive
`zIndex` inside an overlay can rise over it, and above
`NT_UI_OVERLAY_MAX` (16) over a later overlay too. A widget's own floating
parts declare delta 0 and paint above their container's content because each
is a later tree root of the same band, and `layer` never reorders across tree
roots. A floating declared AFTER one of them in the same band paints over it.
Apart from an overlay, there is no way out of an enclosing stacking context: a
game floating that must stay under all UI belongs at the root level.

The value Clay stores and reports for a floating is the accumulated
band, not the declared delta. Clay sorts its tree roots (the document and
every floating element) by that band, stably, so equal bands keep
declaration order. `nt_ui` bakes each element's stacking order — its tree
root's place in that sort, then its declaration index — and the walker and
the pointer arbiter both order on it; the `zIndex` field of individual
render commands is never read by the engine (Clay fills it only for
RECTANGLE, TEXT and the floating root's clip SCISSOR). Paint order is tree
root, then `layer` asc within each barrier-delimited run of one root, then
Clay's command order (a parent's border after its children); SCISSOR/CUSTOM
are hard barriers. An accumulated band that would saturate
`int16` raises a Clay error, which `nt_ui` asserts on rather than
silently merging two bands. `nt_ui_create_context` asserts that the tooltip
band (see "Popup-core") fits `int16`, so no overlay can overflow. A game floating
inside an overlay adds its own `zIndex` to that overlay's band, which must
still fit `int16`.

## Clay private symbols

Even with `NT_UI_DEBUG_TOOLS=OFF`, nt_ui touches ~10 Clay **private**
symbols (`Clay__OpenElement` / `Clay__ConfigureOpenElement` /
`Clay__CloseElement`, the `Clay__MeasureText` callback hookup, a few
`Clay__default*` size constants) — all routed through thin wrappers in
`engine/ui/nt_ui_clay_impl.c`, the exclusive `CLAY_IMPLEMENTATION`
TU. The widget composition pattern (button / panel / group `_begin`)
splits Clay's `CLAY({...}) { body }` into separate `_begin`/`_end`
calls so widget code can run between them — Clay's public macro
bundles `Open` + `Configure` + scoped body into a single statement
and can't be split across function boundaries. The wrappers are the
smallest possible escape hatch.

One of those wrappers reads state that exists only because of NT patch 4:
`nt_ui_clay_priv_open_floating_z` returns the top of Clay's
`openFloatingZStack`, and `nt_ui_popup` uses it to rank overlays. Re-applying
patch 4 is therefore a precondition for overlay arbitration, not only for
painting.

With `NT_UI_DEBUG_TOOLS=ON` this expands by ~30 more Clay private
symbols for the verbatim Clay debug-view port (the inspector body
lives in the same TU). Either way, bumping Clay can require
coordinated nt_ui-side changes.

## Render-time pipeline

`nt_ui` composes a per-element column-major
`mat4` + opacity in a post-`Clay_EndLayout` build pass
(`nt_ui_internal_build_tree`). The transform is `nt_ui_transform_t`
with 9 floats (offset_xyz, rotation_xyz Euler, scale_xyz). Composition
follows standard scene-graph order: `world = accum_parent · L_child`,
where `L = T(O+C) · R(rot_xyz) · S · T(-C)` is built around the element's
layout-space bbox center via cglm. The walker reads each element's composed mat4
by its layout index (no hashmap lookup on the hot path) and ships
`world_mat4[16]` to every emit_*.

`emit_region` and `emit_slice9` share one local space: Y-up, pivot-relative,
`flip_bits` negate positions (which reverses winding). The walker's mat4
carries the Y inversion and the bbox center; a nine-patch gets a centered
pivot so it fills its bbox unless `NT_UI_IMAGE_ORIGIN_OVERRIDE` moves it, and
a `NT_UI_IMAGE_SLICE9_OVERRIDE` of all zeros turns a baked nine-patch back
into a plain quad. `emit_geometry` takes caller-space corners, no pivot or
flip. Slice9 corner bands are the one place `pixels_per_unit` reaches the
layout: borders are source px ÷ ppu, so a denser HD atlas renders the same
corner; a stretched region divides ppu straight back out.

Two coord-space modes are gated by `nt_ui_create_desc_t.use_raycast_input`:

- **2D ctx** (default): screen Y-flip (Clay layout Y-down → GL Y-up) is
  folded into `world_mat4` once per dispatch (negate m[1]/m[5]/m[9],
  add the layout height to m[13]); the viewport maps layout to device. Hit-test
  reverses through the top-left 2×2 + col3 of the same mat4 (closed-form
  inverse-affine).
- **3D ctx** (`use_raycast_input=true`): walker leaves `world_mat4`
  unflipped; the game owns the screen mapping via `nt_ui_frame_desc_t.view_proj`,
  inside the frame's viewport, which the walk sets in both modes.
  Hit-test raycasts pointer → NDC (Clay Y-down to NDC Y-up) → world ray
  via `inv_view_proj` → ray-plane at widget Z=0 → `mat4_inv_trs(baked.m)`
  back to widget-local → bbox check. Optional `element_depth_bias_ndc`
  is render-only: positive values move deeper hierarchy levels slightly
  closer in projected depth to avoid z-fighting; panels whose backgrounds
  write depth need it above 0, or their children are coplanar with the
  background. Text drawn without depth writes occludes nothing: a farther
  panel drawn later covers a label wherever the label's own background does
  not. Hit-test stays on the unbiased widget plane. With depth-writing
  panels the depth test, not the stacking order, decides what is drawn on
  top: the bias grows with `hierarchy_depth`, so document content nested
  deeper than an overlay can cover it while the pointer goes to the
  overlay. This is a known divergence from the stacking order. Debug inspector render commands are excluded
  from the regular 3D walk and drawn by `nt_ui_debug_inspector_walk` as
  a separate final screen-space pass. The game binds a 2D UI projection
  first; `nt_ui_make_screen_view_proj(&mapping, ...)` builds the standard
  Y-up orthographic matrix from the frame's mapping, so the draw and the
  hit-test share one layout size. The post-walk highlight
  overlay (`nt_ui_inspector_overlay_draw`) differs: in 3D ctx it emits the
  hovered element's bbox under that element's hit-test world matrix, so
  the game binds the perspective VP for it while the sidebar tree stays
  orthographic.

Both modes draw and hit-test with the same composed transforms: the hit test
reads each id's transform from the previous frame's layout, and an id that frame
did not declare has none, so a reused id never hits a stale element. Opacity
accumulates down the tree like the transform.

### Custom-attr base material

The base sprite material may declare an `attr_map` if it also declares attr
defaults ([Attr defaults](../render/material.md#attr-defaults)). Every emit
without its own block bakes them: RECTANGLE, BORDER, IMAGE, rich-text inline
images and the debug overlays. An `nt_ui_image_custom` block replaces them for
its own emit. Custom widgets on the base handle then batch with plain panels and
icons instead of flushing at every boundary.

A custom-attr base moves all base UI to the extended vertex stride
([Sprite custom-attr block](../render/items-sorting-batching.md#sprite-custom-attr-block)),
so its geometry takes more vertex frame storage; size the host's budget from the
measured peak.

## Interaction model

A frame starts with `nt_ui_begin(ctx, &frame)`: `nt_ui_frame_desc_t` carries everything
the frame's input decisions read — layout size, dt, the raw device pointers with their
`pointer_count` and `primary` (the pointer menus, the Clay feed and the inspector follow),
the device viewport and its `px_per_dp` (both required; see "Device rect"), for a 3D ctx
the `view_proj`, the per-pointer
occlusion in 2D and 3D (3D: the ray cutoff; 0 hides the pointer from the context; a 2D ctx
takes only 0 or `+INFINITY`, asserted), and `no_keys` (see "Key owner"). Pass the whole
`g_nt_input.pointers` array (then pointer `i` is the `nt_input` slot) or the primary
pointer alone (then `i` is 0), and the real frame time as `dt`, also while the game is
paused: at `dt == 0` fades stop where they are. Begin converts the pointers to layout
space and makes the decisions of "Input ownership"; no setter may change that input later
in the frame. A frame carries a pointer's release or a whole tap, never a release with a
newer press: `nt_input` publishes that press one frame later ([Input](../io/input.md)), and
`nt_ui_begin` asserts the one shape it can see in a pointer built by hand (pressed,
released and still down).

Game ids interact via `nt_ui_query_interaction` (a pure read, multiple calls per frame OK) and
`nt_ui_step(ctx, id, desc)` (mutating, exactly one call per id per frame; `desc` carries
the hit padding and the drag axes the widget consumes itself, NULL for a plain tap
target). The step commits capture, so a later query that frame can read different edges:
read one-shot edges from the step's result, and `double_clicked` only from there.

### Input ownership

Input ownership has five parts, each a section below: "Target", "Gesture owner", "Key
owner", "Overlay stack" and "Overlay phase". `nt_ui_begin` decides each pointer's target,
the owner of each gesture that starts and the frame's key owner, from last frame's layout
and this frame's input. The overlay stack also changes in the open and close calls, and an
overlay's phase is decided at each of its declarations. No reader hit-tests on its own:
every step, query and `nt_ui_pointer_hot` reads these decisions. The game skips its own
handling while `nt_ui_wants_pointer(ctx, i)` or `nt_ui_wants_keyboard(ctx)` is true, as
with Dear ImGui's `WantCaptureMouse` and `WantCaptureKeyboard`; read before begin, they
give last frame's answer.

Game code:

- *Act after the menu closes.* An activated menu item and a picked combo row close
  their menu or list before they return true, so what you open in response (a popup, a
  modal, another menu) outlives them, as Win32 and Qt send a menu command after the menu
  closed. Declare it outside their body.
- *Drag and drop* is game state read from the source's step:
  `if (in.pressed_now) start; else if (drag && in.released_now) drop; else if (drag && !in.pressed) cancel;`.
  The target under the drag is `nt_ui_pointer_hot(ctx, in.pointer).id` (`in.pointer` is
  the frame slot). The cancel covers every end that reports no release (a cancelled
  release, an overlay, a scroll claim, a source no longer declared). Draw the dragged
  item without stepping it, so it never hides the target.
- *Several contexts.* Begin the front one first; for a pointer it wants pass
  `occlusion[i] = 0` to the ones behind it, and pass them
  `no_keys = nt_ui_wants_keyboard(front)`, so one press or one Esc never reaches two
  contexts. A pointer hidden from a back context still closes its light popups there,
  also one it lies over, and unfocuses its field, as a press elsewhere (see "Overlay
  stack").

#### Target

Per pointer.

- The target is last frame's front-most live record under the pointer, or none (the
  ranking: see "Front-most arbitration"); `nt_ui_pointer_hot` returns it. A record is the
  hit entry `nt_ui_step`, `nt_ui_block_pointer` or a scroll surface makes; a declaration
  writes the records the next frame hits. A plain panel makes none: give it
  `nt_ui_block_pointer`, or a press on it is the game's. The catcher of an open overlay is
  a record too: in 2D it covers the whole window, letterbox bars included, and lies inside
  no element. The inspector sidebar is a record above everything. In 3D a ray that hits no
  record has no target.
- *Live.* A record is live when it lies at or above the top overlay's catcher in last
  frame's paint order (always with no top, and for inspector panes), in 2D and 3D alike:
  an overlay gates its whole context. A hit on a record below the top's catcher targets
  the catcher. A record in an inert body (see "Overlay phase") stays the target, but its
  reads report nothing. Only a live field outside an inert body is focused or a Tab stop.
  `nt_ui_begin` drops a capture, a pending scroll, a wheel latch and the text focus that are
  not live, as a modal dialog cancels its owner's capture and takes focus; an inert scroll
  drops its own while it is declared, and an inert field its focus.
- *Catchers.* Begin registers the catcher of each overlay still open that was declared
  live last frame, so the catcher of one closed since (mid-frame or between frames) gates
  nothing. A popup closed after its declaration keeps the panel and rows it drew as
  records, so the next press on them neither reaches what lies under them nor closes the
  overlay under them.
- While the gesture is the game's, the pointer has no target, as Dear ImGui clears its
  hovered window while the app owns the button.
- *Hover.* `hovered`: the pointer holds no widget and the widget is its target, or the
  widget holds the pointer and the target is the widget or inside it. So a holder dragged
  off, or under a later record, is not hovered. `clicked`: `released_now` while hovered.
  `nt_ui_hovered_within(ctx, id)`: the target is `id` or inside it, as CSS `:hover`; for a
  holder only while hovered.
- *Wheel.* A pointer's wheel goes per axis to the first scroll on its target's chain that
  can move on that axis, and stays latched to it while the wheel keeps turning (ticks
  closer than `NT_UI_WHEEL_LATCH_SECS`, a compile-time constant, 0.5 s by default, in UI
  time) and the pointer stays within the drag slop. A latched scroll at its end takes the
  tick without passing it on. The latch holds only for a free pointer or a UI gesture
  while the pointer is seen (active and not hidden), and drops as *Live* says, also
  mid-frame, so `nt_ui_wants_pointer` can turn false later in that frame. No target and no
  latch scroll nothing.

#### Gesture owner

Per pointer.

- A pointer is free when none of its buttons is down. A gesture runs from the press of a
  free pointer (left, right or middle) to the frame its last button is up, that release
  frame included. Its first press decides the owner: the UI when the press has a target
  (a record, or in 2D anywhere while there is a top overlay), else the game, as Dear
  ImGui's `MouseDownOwned`. `nt_ui_wants_pointer(ctx, i)` is true during a UI gesture,
  false during a game gesture, and for a free pointer true when it has a target or its
  wheel is latched.
- Only that first press is a press for any reader (a capture, `right_clicked`, an own
  close, a double-click, a blur); a press of another button joins the gesture and is
  nothing else. A button held that the UI saw up last frame, or a slot whose contact id
  changed (a frame without `nt_ui_begin` swallowed the press), starts a new gesture by
  the same rule, without a press edge: it captures and clicks nothing. A release with
  `cancelled` set (the platform took the touch, the window lost focus) ends the gesture
  with nothing clicked, for the UI and the game.
- *Capture.* A left first press captures its target (unless a scroll takes it: see
  "Custom scroll physics"). The capture ends on the release, or when `nt_ui_begin` drops
  it: a holder that is not live (see "Target"), a scroll that claimed the drag, a widget
  that did not step last frame (orphan cleanup: a scene switch, a conditional disable, a
  hidden widget), or a frame without `nt_ui_begin` that swallowed the release. However it
  ends, the holder's step stops reading `pressed` that frame; only the real, not cancelled
  release reports `released_now`. Any other end (a cancelled release or a drop, also while
  the button is still down) reports nothing; the drag-and-drop recipe handles it. While a
  widget holds a pointer, other widgets do not see that pointer.
- *Right click.* `right_clicked`: the release of a UI gesture whose first press was the
  right button, on its target (the widget itself; a child record takes it); the result's
  `pointer` (the frame slot), `pos`, `press_pos` and `distance` are that pointer's, unless
  another pointer holds the widget.
- A first press on the top's catcher (outside the overlay) belongs to the overlay, left or
  right, whatever the overlay does with it: its release clicks and right-clicks nothing,
  also when the overlay closed at the press. So with a context menu open, a right click
  elsewhere only closes it, and the next one opens a menu there.

#### Key owner

Per frame.

- The owner is the focused field, else the top overlay, else the game, fixed at begin for
  the whole frame. A context begun with `no_keys` has none; its focused field keeps its
  focus but reads no key. A field a press focuses reads keys from the next frame, one it
  unfocuses still reads this frame's keys, and a field focused at begin that the frame
  declares disabled, closing or not at all still holds that frame's keys:
  `nt_ui_wants_keyboard` stays true, and nothing reads them.
- A first press whose target is not the focused field unfocuses it. A press a scroll may
  still claim waits: it focuses or unfocuses on its tap's release (not a cancelled one),
  unfocuses when the pressed widget's own drag takes it, and keeps the focus when a scroll
  claims it.
- Widgets read keys and typed chars only through `nt_ui_key_pressed`, `nt_ui_key_down`
  and `nt_ui_pop_char` with their own id; an overlay body reads with the overlay's id
  (`nt_ui_key_pressed(ctx, overlay_id, key)`), not raw `nt_input`. Esc in a field inside a
  modal unfocuses the field, and a second Esc closes the modal when its style listens
  (`NT_UI_MODAL_LISTEN_ESC`).

#### Overlay stack

- *Kinds.* A popup (a combo list, a context popup) closes on its own (Esc, a press outside
  it). A menu is a chain of popup levels: its root closes on a press outside it, and Esc
  or Left closes its deepest level, read in `nt_ui_menu_begin` (see "Immediate menu +
  combo"); a level under the root has no catcher and no own close, so it closes with the
  level it was opened in, on such a key, or in the own close walk. Popups and menu levels
  also close when an overlay opens that is not inside their body. A modal closes only when
  you close it, or on its own if its style says so. A tooltip is no overlay: it takes no
  input and has no phase, record or declaration depth.
- *Order.* The stack is the open state, in open order, which is the paint and hit order
  (each slot's band: see "Floating zIndex is relative"). The top is the highest open
  overlay with a catcher (a popup, a modal, a menu's root) declared live last frame; it
  gets the pointer and the keys, wherever in the tree it is declared, and the overlays its
  opening did not close wait under it. The stack changes only in `nt_ui_begin` (undeclared
  closes, pruning, own close) and in the open and close calls, which act at once for what
  is declared after them, as in Dear ImGui; a `_begin` call reads its order and open state
  and records its declaration. Within a frame entries are only appended, so no band moves
  before the next `nt_ui_begin`, which drops the dead ones.
- *Open.* `nt_ui_popup_open`, `nt_ui_modal_open` and `nt_ui_menu_open` push an overlay on
  top, inside its parent: the innermost open overlay being declared at the call (a
  closing one is skipped); for a modal, the innermost such overlay that is not a popup;
  for a menu level, the level under it. Opening an open overlay does nothing, except
  `nt_ui_menu_open`, which reopens the menu at the new point, on top, navigation reset.
  Reopening one that still fades leaves its old entry dead and starts it again on top, its
  subtree closed. Open a nested overlay inside its parent's body, so that it closes with it.
- *Opening closes popups.* Opening an overlay closes every open popup that is not its
  ancestor (its parent and the overlays that one was opened inside), as HTML walks a
  popover's invoker chain and `showModal` closes the auto popovers. So a second menu
  closes the first, a modal closes an open combo or menu (also the one whose item or row
  opened it), and a popup a menu row opens closes the sibling level.
- *Close.* `nt_ui_close(ctx, id)` closes an overlay with the overlays opened inside it;
  `nt_ui_is_open(ctx, id)` asks. An overlay's `_begin` call returns true while it shows
  (open, or fading out), and only then you declare its body. An open overlay neither
  declared nor opened since the previous `nt_ui_begin` closes there, with its subtree,
  before the top is chosen; opening an open one again does not count as declaring it. For
  a popup or a modal, `info.reason` says once what closed it, in the frame its `_begin`
  call sees the close.
- *Own close.* At `nt_ui_begin`, before anything of the frame declares, the top closes as
  its last declaration allows: on the Esc it owns (a popup; a modal whose style listens; a
  menu reads its Esc in `nt_ui_menu_begin` instead), or on a first press of any pointer
  outside its panel (its padded record: see "Popup-core"): on its catcher or with no
  target (a popup), or on its catcher (a modal whose style says so). Esc closes only the
  top.
- *Own close walk.* That press also closes every open light overlay below the top (a
  popup or a menu level), down to the first one whose panel holds the front-most record
  under the press, catchers aside, or the first modal, which stays, as Dear ImGui's
  `ClosePopupsOverWindow`. A pointer with no record under it lies in no panel: one hidden
  from the context (occlusion 0), or in 3D one whose records all lie behind the occlusion
  cutoff, so a press on a panel behind a wall is outside it. With several pointers
  pressing outside, the first one decides the walk.
- *Own close examples.* One press beside a combo opened in a popup closes both; a press
  on the popup's panel closes only the list; a press on a menu's root panel closes a popup
  opened from a level and that level; a press outside three nested popups closes all three.
- *Limits.* Asserted: more than `NT_UI_OVERLAY_MAX` stack slots taken in one frame (open,
  fading, or left dead by a reopen until the next `nt_ui_begin`), and a root overlay or
  tooltip inside a game floating at or above `overlay_zband_stride`; the `int16` band
  checks are in "Floating zIndex is relative". At most `NT_UI_OVERLAY_MAX / 2` overlays
  fade at once: the oldest extra ones vanish at the next `nt_ui_begin`.

#### Overlay phase

An overlay's phase is decided at each of its declarations from whether it is open and
whether it was declared open last frame:

| Phase | When | Draws | Body takes input | Records |
|---|---|---|---|---|
| OPENING | first declaration since it opened | yes | no: from the next frame | kept |
| OPEN | open, declared open last frame | yes | yes | kept |
| CLOSING | closed, fading | yes, its backdrop included | no | none |
| GONE | faded out, or not declared | no | — | — |

OPENING is Dear ImGui's `Appearing`: last frame's hits lie where the overlay was before
(a reopen elsewhere), so nothing in its body (rows, a game button in a custom row, a
field) reads them; its records for the next frame are written. The body of an OPENING or
CLOSING overlay is inert: a call made while it is declared (a step, a query,
`nt_ui_hovered_within`, a key read) reports nothing, as HTML `inert`. A closed overlay
loses input at once and is never the top; while it fades it draws in its own slot, and
nothing declared in it is live, an overlay included.

## Front-most arbitration

When interactive widgets overlap a pointer, only
the front-most may react; the rest are gated off. Each pointer's target (see
"Target") is resolved once per frame, in `nt_ui_begin`, from the previous frame's
records. 3D ctx (`use_raycast_input`):
nearest world ray-distance within a game-fed occlusion cutoff
(`nt_ui_frame_desc_t.occlusion`) so UI can't be clicked through
world geometry — the game owns the raycast, the engine only takes the cutoff distance;
`nt_ui_interaction_t.distance` reports the hit distance. Hits within 1e-5 of the nearest
distance (relative, floored at one unit) are coplanar and compete like 2D. 2D ctx: the
ranking is the stacking order (see "Floating zIndex is relative"): the later tree root wins
(band, then declaration), and inside one root the later-declared element wins, so a child is
over its parent and a later sibling over an earlier one. The order `nt_ui_step` is called in
does not matter. The draw `layer` is not part of it: it reorders painting inside one root for
batching and never changes which element gets the pointer. A child overlaps its parent: a
parent on a higher layer than its interactive child, or the parent's border (Clay emits it
after the children), paints over the child while the child gets the pointer, so keep an
interactive child's layer at or above its parent's. Siblings of one root overlap only
through a transform, overflow without a clip, or hit padding; put such interactive parts on
one layer or make the upper one floating.

A new widget registers on its first step and becomes a target from the NEXT frame:
on its first frame it reacts to nothing, with no raw-hit fallback (as Dear ImGui), so
overlap and occlusion stay unambiguous. Symmetrically, a widget that interacted last frame
but is gone or disabled this frame is still a target for that ONE transition frame (it
can gate widgets beneath it but itself reacts to nothing), then it is no record. A
statically-disabled widget never registers, so never gates, unless it opts in via
`nt_ui_block_pointer(ctx, id, pad_lrtb)`, which writes an INERT hit-registry entry (the
same record `nt_ui_step` makes, minus any interaction). It blocks input to widgets behind
it but never captures or clicks; a query on a blocked id reads like an unstepped widget:
hover and the press edge while it is the pointer's target, with the padding its block
record was given. The stock disabled widgets (button/checkbox/slider) call it so a
disabled overlay or modal can't leak clicks through.

Hover has two readers, both defined in "Target": `hovered` (exclusive) and
`nt_ui_hovered_within` (CSS `:hover` on an ancestor). `id` need not be interactive, but only
records are targets, so the empty area of a plain container is not inside it: a container
that should hover over its gaps blocks the pointer itself (its children are declared later
and still win). Floating children count as inside, overlays
too: the rows of a combo or menu declared inside a container are inside it. Combo rows, the
combo trigger, tabs and tooltips read hover within; menu rows read it for the primary
pointer only.

## Anim cache

`nt_ui_anim_*` provides per-id eased state for widget
visuals. Open-addressing direct-mapped table (`NT_UI_ANIM_SLOTS`,
default 512, power-of-2); 4-probe chain; full-chain collision evicts the STALEST
slot in the probe window — the one with the oldest `last_touch`
generation tick (snap-reseed, easing lost for one id). A slot no frame touched
since the previous one (its widget was hidden or snapped) snaps to the target
on its next touch, so a widget shown again never eases from a stale value. Evicting by
staleness rather than blindly the tail avoids bleeding a slot that
was already touched this frame between widgets sharing the window.
The `anim_collision_count` monotonic counter surfaces this
degradation; game polls the delta to size `NT_UI_ANIM_SLOTS`.

## State pool

`nt_ui_state(ctx, id, size, tag)` is a generic per-widget-id
retained-state pool — the durable counterpart of the anim cache. It returns a
get-or-create cell (zeroed on create; zero is a valid initial state). The 4-char
`tag` (built with `NT_UI_STATE_TAG`) identifies the owning widget so two widgets
that hash to the same id+size trap on re-acquire instead of aliasing silently,
`nt_ui_state_find` returns NULL if absent, and `nt_ui_state_clear` /
`nt_ui_state_clear_all` drop one or all cells (e.g. a screen transition). The
pool is carved from the caller-provided context arena; the engine allocates no
heap. Its size comes from `nt_ui_create_desc_t.state_slots` (default
`NT_UI_STATE_SLOTS` = 256, about 19 KB) and uses the configured probe window.
It is direct-mapped + linear-probe like the anim cache, but with **no LRU
eviction**: a cell dies only via clear or context destroy. This no-eviction property is the contract that
makes the game-owned-pointer escape hatch leak-safe — for an oversize payload the
game allocates, stores the pointer in the cell, and frees it before clear, knowing
the engine will never silently reclaim it. Overflow, a size mismatch, or a tag
mismatch on re-acquire is `NT_ASSERT` (fail early, not a soft fallback). The returned pointer
is a frame-scoped cache, not held across frames — widgets re-acquire by id each
frame (the same const-cast read pattern as `nt_ui_get_bbox`). Occupancy
(slots/bytes) is surfaced on the inspector "UI memory" line. Distinct from the
anim cache: the anim cache evicts (transient easing), the state pool never evicts
(durable retained state such as a slider's drag offset or a scroll container's
momentum). Slider drag state and scroll physics state both ride it, keyed by
(optionally salted) widget id.

## Colors and backgrounds

A color in a style is only a color: `0xFFFFFFFF` is white (art drawn as it is) and alpha 0
is invisible. No color value means "not set", "inherit" or "use a fallback".

Button, dropdown, tabbar, menu, tooltip and text input take a background as
`nt_ui_bg_t { art, color }`: with art the color multiplies it, without art the color fills the
box as a rectangle. Art counts as present when its ref is set (`atlas.id != 0`), so art that is
set but not resolved draws no background at all, never a fill in its place. `cornerRadius` rounds the fill
and the border; art drops it, so a border around art is square. The other widgets take a ref and a
tint, and a part without art is not drawn.

A state of any widget draws only what it holds: neither art nor color comes from idle. A style that
shares a look between states copies it (`style.hover = style.idle`). A state left without any art asserts
in a checkbox, and in a slider whose idle has some; a slider with no art at all is one the game draws.

An image's color travels in its payload (`nt_ui_image_payload_t.color_packed`), never in Clay's
`backgroundColor`: Clay turns a colored element without an image into a rectangle, so an art that
is not resolved would show as a block of its tint. The walker folds the element's opacity into the
payload color, skips the image at alpha 0 and asserts on an IMAGE command that carries a Clay
background color or corner radius.

## Stateful widgets

`nt_ui_checkbox` / `nt_ui_radio` / `nt_ui_toggle`
are leaf widgets over one shared core. Per code-first /
explicit-over-implicit, the engine stores NO logical value — the game owns
it: `bool*` for checkbox/toggle, a shared `int*` for radio (exclusivity is
free — every radio compares `*selected == my_value`, no engine-side group
state). Each returns `changed` only on the release-over-widget frame. One
shared `nt_ui_checkbox_style_t` (strict superset for all three) holds, per
interaction state (idle/hover/pressed/disabled) × value row
(unchecked/checked), the art refs + tint + transform + opacity; only
transient visual easing lives in the engine (the anim cache above). The
indicator (box + overlay) draws on `data->layer`; the label on a separate
`label_layer` arg, so games may batch sprite-then-text. `scale_label`
chooses whether press/hover scales the whole row or only the indicator
(opacity/dim is always whole-widget). Toggle adds a render-only sliding
thumb with a symmetric `thumb_pad` end-margin. On the click-release frame the
widget renders the PRE-flip value and returns `changed` after drawing, so the
pop/slide animation begins the next frame — the same intrinsic 1-frame IM lag as
hit-test and arbitration. `nt_ui_checkbox_tri` adds a tristate (OFF/ON/MIXED) over the
same core, additive to the bool checkbox: MIXED renders a dedicated `mixed` dash row but is a
DISPLAY-only state the game sets (e.g. aggregated from children) — a click NEVER produces MIXED
(it resolves any non-ON value to ON, else toggles ON↔OFF), so the game's value stays authoritative.
`nt_ui_slider` / `nt_ui_progress` extend the same
game-owns-the-value model: the float/int value lives in the game, the engine eases
only the visual fraction (`value_t`); the slider exposes its thumb screen position
(`nt_ui_slider_thumb_pos`) so the game can draw drag-bubbles via a Clay floating
element. A press ON the thumb grabs at its press offset (relative drag, value unchanged
that frame); a press on the track jumps the value to the click point. `step` quantizes
the visual snap with the value, the fill edge meets the thumb CENTER (not `fraction ×
track_w`, which would under/overshoot the thumb's travel), and an out-of-range incoming
`*value` is clamped AND written back so game memory matches what is drawn. A live drag
returns `changed` on every frame the value moves. To act once, query the slider before its
call and commit on `released_now`; a drag that ends without one keeps the last dragged
value, so the game restores its own.
Hit padding inflates the touch target and auto-grows vertically to cover the thumb's
overhang past the track even at zero style pad. An `orientation` style field selects the drag
AXIS (horizontal default / vertical): the SAME `nt_ui_slider_float` / `_int` branch on it, with
`fill_direction` the anchor WITHIN the axis (vertical defaults to BOTTOM_UP — value 0 at the
bottom; horizontal to LTR). A `fill_direction` whose axis disagrees with `orientation` is a
developer assert; the caller's style is never mutated.
Slider and progress share one fill-emit
helper (STRETCH slice9 stretch vs CROP scissor-reveal × four directions).

## Custom scroll physics

`nt_ui` scroll containers bypass Clay's built-in scroll
integration for physics, but `Clay_UpdateScrollContainers` is STILL called each frame
in neutral mode (drag disabled, zero delta) purely for its slot-GC side effect — every
CLIP element reclaims its scroll-pool slot through it, so dropping the call leaks slots
until the pool overflows (type=7 crash). The engine integrates the scroll offset itself
and feeds Clay a ready `clip.childOffset` each frame — it never reads
`Clay_GetScrollOffset`, only `Clay_GetScrollContainerData` for the content/container
clamp dims. Everything is in
Clay's NEGATIVE-down sign convention (childOffset negative going down/right, clamped
to `[-(content-container), 0]`); only the input edge (wheel) and the scrollbar-thumb
mapping flip sign. The four-behavior feel model lives in `nt_ui_scroll_style_t`
tunables: momentum/fling (exponential velocity decay by `friction`), overscroll
rubber-band + critically-damped bounce-back (`rubber_band_c` / `bounce_speed`),
smooth wheel (ease toward target by `wheel_ease_speed`, 0 = instant, no teleport),
and animated `nt_ui_scroll_to` (callable any time, before the container's first declaration
too). Release-fling velocity is tracked over a time window,
not a per-frame delta: a moving frame blends toward the
instantaneous sample, a zero-delta frame decays toward 0, so a fling survives pointer
events arriving slower than the render loop instead of depending on release-frame parity.
A cancelled release stops the drag where it is, with no fling (Android `RecyclerView`, Flutter).
Per-container scroll state (pos/vel/target/flags)
rides the state pool keyed by the scroll id; no heap. With `rubber_band_c == 0` the
edge is hard for drag and fling (no reversal dead zone); a rubber band needs
`bounce_speed > 0` to return (asserted).

**Scroll arbitration.** One arbiter per frame decides every pointer's scroll claim,
in `nt_ui_begin` after the target resolve, so every step and query of the frame only
reads its result. It reads only last frame's layout: the
interactive registry and each scroll's eligible axes (clipped AND overflowing, from the
clip data Clay keeps for a scroll declared last frame). A scroll container registers its own bbox as a
*surface* record, so an empty-area press resolves through the normal front-most
arbitration (z-order, blockers, modals, transforms, 3D occlusion); a scroll whose content
fits (within half a unit) is see-through. The scroll chain of an element is the scrolls
that clip it, innermost first: it is read from last frame's clip table (see "Scissor
limitation"), the one hit-test uses, so no declaration order or bookkeeping is involved. A floating element takes
no clip unless it asks for one (`clipTo`), so everything inside a popup (dropdown, menu,
modal, tooltip) has an empty chain, and a drag inside a popup never
reaches a scroll behind it (a scroll declared inside the popup, a dropdown list, is on the
chain of its own content); the same holds for a game's own unclipped floating element
declared inside a scroll: neither a drag nor the wheel over it reaches that scroll.
Scrollbars clip to their scroll, so they belong to its chain (the wheel over a bar
scrolls it). A thumb is not driven on an axis the style stopped scrolling (its owner is dropped the next
frame). A bar has a hit record only while it shows a thumb that can move: resolved thumb art,
a non-zero thickness, an overflowing axis, room for the thumb to travel, and not faded out; otherwise its strip belongs to the content under
it. `nt_ui_scroll_begin` / `_end` must balance: `nt_ui_end` asserts that no element is left
open. A scroll's own id is its surface and must not be stepped or blocked as a widget (checked
under `NT_UI_CHECKS`).

A left first press starts a scroll claim on its target's chain; a press on a bar that can move makes the pointer its scroll's owner by the thumb
at once (a thumb has no slop; one owner per scroll, by content or by a thumb), and a chain with no eligible axis decides at once (widgets
in fitting panels are never pending). A chain link counts
only if that scroll was declared and its layout solved last frame, so a vanished scroll
takes nothing. While pending, the pressed widget sees `gesture_pending`. Each frame the
pointer's displacement from the press is compared per axis with the drag slop
(`NT_UI_DRAG_SLOP_DP`, 8 dp, Android touchSlop): candidates are the
pressed widget's own `drag_axes` and the chain's eligible axes, inner first. The
strongest crossing (|d| / slop) wins, ties going to the widget, then the inner scroll;
nothing crossed keeps the gesture pending. A scroll that wins takes the capture (see
"Gesture owner"), keeping any value the widget wrote. The excess past
the slop is routed (no jump, no lost distance).
A crossing on the release frame still claims (fling, no click), and the owner keeps the
capture through its release frame. A release with nothing crossed stays pending through
its release frame (`nt_ui_end` ends it, so skipped frames never continue it): the widget gets its release (click when over it) with `gesture_pending`,
which marks a tap; a pending draggable applies a tap only when `clicked`. The newest pointer to claim a scroll or press its bar takes
it from older pointers (Android). A press on a flinging, undragged scroll of the chain
stops the fling and is swallowed (tap-to-stop). The wheel follows "Target" and is consumed the same
frame: a vertical wheel over a horizontal track reaches its vertical parent. Engine-internal
inspector panes are chain roots; the sidebar is a record above every game record
(see "Target"), so a press or a wheel over it reaches only its panes, and a game
drag that enters it stays the game list's (see "Gesture owner"). Wheel input is normalized to a NOTCH unit at the
platform edge — `1.0 == one physical detent` (GLFW pass-through; web `deltaMode` divided
to notches), so wheel strength is platform-independent and the consumer scales by
`wheel_step_px`. Scroll sizes (`wheel_step_px`, bar/hit dimensions) are in the coordinate
space passed to `nt_ui_begin`; gesture tolerances (slop, double-click radius, tap-to-stop
speed) are in dp, converted per axis through `nt_ui_frame_desc_t.px_per_dp` (the window
DPR). The
scrollbar (2-piece slice9 track + thumb, both axes) emits as floating children of
the container with
ALWAYS / AUTO / AUTO_HIDE visibility (AUTO_HIDE shows on scroll activity and fades
out `bar_hide_delay` seconds after the last motion, via one `nt_ui_anim` value_t).
A thumb press grabs at the press offset inside the thumb (no jump-to-center); a press
on the track off the thumb centers the thumb under the pointer: a held press at once, a
tap within one frame smoothly (`nt_ui_scroll_to`). A
thin bar gets a wider touch target from the style's `bar_hit_pad` (default 12, a 24-wide target): extra hit width from the visual bar toward the content only, since the container clips the outer side; the bar floats over the content, so that zone takes presses from the content under it; 0 leaves the visual bar alone. The
"Scissor limitation" note below still holds (AABB clip of a rotated scroll
container is unchanged).

**Reveal.** `nt_ui_scroll_reveal(ctx, id, element_id, align, margin)` scrolls a container so an
element declared inside it shows whole with `margin` px clear of each edge, on the axes the
container scrolls (browser `scrollIntoView` with `scroll-margin`, Qt `ScrollHint`, Unreal
`ScrollWidgetIntoView`, ImGui `ScrollToItem`). `NT_UI_REVEAL_NEAREST` scrolls the least that
shows it, for keyboard steps; `NT_UI_REVEAL_CENTER` centers it, for jumps. Either leaves an
element that already shows, margin included, where it is, measured from where the container is
headed (its target), so a wheel ease still on its way cannot carry the element off. The margin
shrinks to half the room the view has around the element, so a short view centers it instead; an
element longer than the view shows its start; the offset stays inside the content. The request
rides the container's state cell (no new storage) and waits until the container and the element
have a layout (one declared for the first time this frame has it from the next), so a caller never
retries; then `nt_ui_scroll_begin` aims once by last frame's layout, eases like `nt_ui_scroll_to`
and stops a fling (Android `RecyclerView`): the program takes the scroll. A newer reveal or
`nt_ui_scroll_to` replaces a waiting one; a drag, a thumb or a wheel on the container drops it.
A wheel also ends a `nt_ui_scroll_to` or reveal on its way and goes on from where the content is
(browsers, Flutter), so the user's scroll wins. A reveal may be called any time, before the
container's first declaration too. It scrolls that container alone, not a scroll nested in or
around it. An element declared nowhere keeps the request waiting until a newer one replaces it;
one declared outside the container is a caller bug (Clay offers no cheap ancestry test, so the
container scrolls to a meaningless offset).

## Virtual list

`nt_ui_vlist_begin` / `nt_ui_vlist_end` is a code-first virtualized-list
clipper (the immediate-mode analogue of Dear ImGui's `ImGuiListClipper`) over ONE engine-owned
scroll/clip. From the scroll position + viewport + a fixed `item_extent` it derives an inclusive
`{first,last}` visible window (returned to the game), emits a LEADING spacer, lets the game loop
`for (i = first; i <= last; ++i)` emitting only the visible rows, then emits a TRAILING spacer so
the content still measures `count × extent` and the existing scrollbar geometry stays correct — a
10k-row list costs ~the visible count, not the row count. Per-row ids RECYCLE over a frame-stable
ring (`id_ring`, slot = `index % id_ring`), so the distinct ids per list are bounded by the ring,
never the row count, and so are the non-evicting `nt_ui_state` cells of stateful row widgets; the
visible window must stay below the ring; exceeding it asserts before two visible rows can alias a slot.
Because ids follow the screen SLOT, the game dispatches per-row ACTIONS by the ABSOLUTE index and
keeps per-row PERSISTENT state game-owned (keyed by absolute index), never hung off the recycled
id — transient UI state (hover/press) follows the slot, standard IM virtualization. A row is
revealed by its index (`nt_ui_vlist_reveal`), never by its recycled id. Both axes (Y
default, X). The general `nt_ui_child_id(parent_id, "label")` helper derives a per-widget id from a
parent scope + a string label (fmix-folded, never 0), so game code derives child ids without
inventing numeric salts.

A virtual list knows its content length this frame (`padding + count × (item_extent + gap) − gap`)
and gives it to its scroll, so a count change clamps the scroll's bounds and target and sizes the
bar at once, not a frame late from Clay's last layout; a rubber-band style then springs the offset
back to the new end, a hard edge clamps it that frame. The visible window starts past the leading
padding. `nt_ui_vlist_reveal(ctx, id, index, align, margin)` reveals a
row by index under the same rules (see "Reveal"). A row needs no layout: its span is
`padding + index × (item_extent + gap)` along the axis against this frame's `count`, so a request
before `nt_ui_vlist_begin` lands that frame once the list has been laid out, even in the frame its
count grows. An index past the end shows the last row; an empty list keeps the request until it
has rows (Android `LinearLayoutManager` keeps a pending position the same way). A row reveal on a
plain scroll container asserts at its begin.

`style.gap` must be finite and in `[0, UINT16_MAX]`; invalid values assert
before the scroll opens. Its fractional part is discarded once, and the same
integer pixel gap is used for Clay child spacing, row stride and spacers.

## Text input

`nt_ui_input_text` is a single-line field over a game-owned
`char*` buffer: the engine never reallocs or owns the string. The state pool keeps
caret, selection, scroll and blink; focus lives in the context. Editing is UTF-8
codepoint-aware: insert/backspace/delete/arrows never split a multi-byte sequence
and clamp to `buffer_size-1` / `max_length-1` bytes. Typed text arrives via the
`nt_ui_pop_char` UTF-32 characters (frame-local, read by the field that owns the frame's keys);
physical keys drive navigation/edit. It supports selection (Shift+arrows, mouse drag,
double-click word-select, Ctrl+A; Cmd works as Ctrl on macOS), copy/cut/paste via the swappable `nt_clipboard`
façade, a render-only password
mask, stock allow-predicates (numeric/email/url), a per-field `placeholder` string
shown dimmed while empty+unfocused, and a minimal focus arbiter (Esc unfocus, Tab
advance/wrap). A press focuses the field, except an unfocused field whose press waits
for a scroll (`gesture_pending`): it focuses on the tap's release, so a list drag never
opens the keyboard. A focused field drags its selection along x (`drag_axes`).
Tab moves focus to the next enabled field declared after the focused one, wrapping
to the first enabled field, at the next `nt_ui_begin`, so the destination never sees the
Tab frame's keys. Tab wraps inside a modal, as in an HTML modal dialog. A press on another
field and a Tab in one frame move focus by the Tab of the field focused before. Esc
unfocuses and wins over a Tab in the same frame. A focused field loses focus when
it is declared disabled or not declared for a frame, and by "Input ownership"
(a press elsewhere, an overlay over it, turning inert). While a field is focused, the
game may shorten its buffer but must not rewrite its content. The focused live field
declares its keyboard hint (`nt_window_set_text_input_mode`) every frame, from the frame a
press focuses it; the canvas has one mode, so a field focused in a context begun with
`no_keys` declares none. The line
scrolls horizontally to keep the caret visible and clips to the field's
`pad_x`-inset content box, also inside an outer scroll. Cut is a no-op
when `nt_clipboard_available()` is false (no silent delete-without-copy).

The allow-predicate must not call `nt_clipboard_*`. Paste replaces the selection,
then inserts the clipboard text codepoint by codepoint: each passes the
allow-predicate, and the paste stops at the first codepoint that does not fit
the buffer or `max_length` (both count the NUL byte). A codepoint is never split.

## Hold and double-click

`nt_ui_step` also reports the gestures of a press; `nt_ui_button_begin`
returns the same result. Gesture state follows the press, not the widget, and uses no
state-pool cell:

- **Hold** lives in the capturing pointer's capture and counts `dt` since the press:
  `hold_secs` and `hold_prev_secs`. The hold counts while the holder is hovered (see
  "Target"); once it is not, it reads 0 until a new press.
- **Long press** is a threshold over the hold. `nt_ui_hold_crossed` fires once as the
  hold crosses `secs`, which must be positive and stay constant for the whole hold.
  `nt_ui_hold_progress` is the linear 0..1 ramp for hold-to-confirm feedback.
- **Double-click** pairs a stepped press with the previous stepped press through one
  record per context: same widget, within the window and the move radius (dp)
  (`nt_ui_set_gesture_constants`). A stepped press on another widget replaces the
  record, even from another finger, and any other first press empties it (on the
  game, a catcher or a blocker); a completed pair empties it, so a third press starts a new pair.
  The move radius gates double-click only.

Gesture time is UI time. Every `nt_ui_begin` advances it by `dt`, whether or not the
widget stepped, so frames with a disabled widget count toward the window and
`dt==0` pauses both gestures. A frame without `nt_ui_begin` adds no gesture time: the
game passes the elapsed time in the next `dt` if it must count. Edges lost in such a
frame end the capture (see "Gesture owner").

## Popup-core

One floating primitive underpins every overlay (a combo list, a context popup,
a menu level, the modal) and the tooltip. Its form is conditional:
`if (nt_ui_popup_begin(ctx, id, &style, &anchor, &info)) { body;
nt_ui_popup_end(ctx); }` (`nt_ui_modal_begin/end` the same); the open state is
the overlay stack's (see "Overlay stack"). A tooltip uses the same core
without a stack entry, on the band above every slot, shown while its hover
timer says so. It owns a Clay floating panel attached to
the ROOT at an anchor-derived offset (no trigger-id dependency, so a missing
trigger can't trip Clay's parent-not-found); per-side edge-flip
(BELOW/ABOVE/RIGHT/LEFT, CENTER for the modal) read from the panel's
previous-frame bbox; a `value_t` open/close tween whose entrance starts from 0
when the panel was not declared last frame (a snap one, `ease_speed` 0, takes no
anim slot); its stack slot's band; and, for every overlay but a submenu level, a
catcher on that band while it is open, declared before the panel: transparent, or the
modal's dim backdrop, which also draws while the modal fades. While open, the panel is a
pointer-blocking record grown by its close pad (a modal's `backdrop_close_pad`, else 0):
nothing under it is hovered or clicked, a press on the pad is on the panel, and
`nt_ui_hovered_within` the overlay holds there too; its rows, declared later, win their
own presses.

## Immediate menu + combo

The context-menu and the combo are immediate-mode: the game declares the tree
(or list) in code EVERY frame. Menu rows are declared with `nt_ui_menu_begin` / `item` / `item_ex` /
`item_begin..item_end` / `submenu_begin` / `submenu_begin_ex..submenu_end` /
`separator` / `separator_text` / `menu_end`; the combo with `nt_ui_combo_begin`
/ `selectable` / `selectable_icon` / `selectable_begin..selectable_end` /
`preview_begin..preview_end` / `combo_end`. A row call reports its activation
inline (`if (nt_ui_menu_item(...)) act();`, a combo selectable returns clicked).
`nt_ui_menu_begin`, `nt_ui_combo_begin` and the custom trigger's
`nt_ui_combo_preview_end` return whether the body is declared this frame; only
then the game declares the rows and calls the matching end.

Both are popups (see "Overlay stack"). The combo trigger opens its list; a
pick, Esc or an outside press closes it. The list is the overlay under the
combo id (`nt_ui_is_open` and `nt_ui_close` take it); the trigger widget's id
is `nt_ui_combo_trigger_id(id)`. The game opens a menu with `nt_ui_menu_open(menu, ctx, menu_id, x, y)` at
a point in UI space, from anywhere outside its begin..end (`nt_ui_screen_to_layout`
converts a device pointer to that space);
the menu keeps `menu_id`, and `nt_ui_close` and `nt_ui_is_open` take it. The
root's top-left sits at that point, flips above it when it does not fit below,
and shifts left to stay on screen from the first frame that knows its width. Menu
rules:

- *Levels.* A menu is a chain of popup levels on the overlay stack, each
  opened inside the level under it, so closing a level closes the levels past
  it; a parent row opens its child level (a click, Right or Enter, or a hover
  after the aim corridor), and each level keeps one open child. Levels snap (no
  tween).
- *Focus and keys.* One focused row; keys act on its level, one key per
  frame, in this priority: Esc or Left, Right or Enter, Up, Down. Enter on a
  leaf activates it; Right or Enter on a parent opens it in the parent row's own
  call, as Dear ImGui's `BeginMenu`, so its child declares that frame, and
  `nt_ui_menu_end` focuses the child's first enabled row (an empty child stays
  open, focus stays); Up and Down step over
  the level's enabled rows and wrap (with no focus, Down starts at the first and
  Up at the last; focus leaving an open parent closes its child); Left and Esc
  close the deepest open level (at the root, the menu), and when that is the
  focused row's own level, focus returns to the row that opened it. Enter and
  Right without a focused row are no key. The menu reads its key in
  `nt_ui_menu_begin` as the key owner (a field focused in a custom row owns the
  keys instead), and Up and Down act in `nt_ui_menu_end`, over the rows the
  frame declared.
- *Pointer.* The primary pointer moves focus to the enabled row it is hovered within (a disabled
  row, padding or a separator takes none). A key hands focus to the keyboard: a
  pointer resting on a row neither moves focus nor switches a submenu until it
  moves or presses; clicks always act. A hovered row switches its level's open
  child (a parent opens its own, a leaf collapses it): at once when no child is
  open; otherwise not while the pointer is over the child panel, after up to
  twice `NT_UI_MENU_AIM_FALLBACK_SECS` inside the triangle toward the child's
  near edge, and after `NT_UI_MENU_AIM_FALLBACK_SECS` elsewhere, also off the
  rows or outside the window. A press on a level's panel outside its rows (a
  separator, padding) changes nothing; the pointer moving onto another row
  switches the open child, as Win32 and macOS menus. A level highlights one row:
  the focused row on its level, the open parent on every other level.
- *Activation.* A leaf (or an activatable custom row) activates in its own call,
  on a click or on Enter while focused, and closes the whole menu at once (see
  "Act after the menu closes"); a parent row opens its child instead. A parent
  click, the hover and the aim corridor act in `nt_ui_menu_end`, only while
  nothing a custom row opened that frame lies over the menu. A frame activates at
  most one row, the first declared. A click on a parent opens it after the key
  acts, so it wins over Right and one level of each depth declares per frame.

The menu keeps the focused row as a row ID and each level records the row
that opened it, so inserting, deleting or reordering other rows keeps them; an
open parent the frame does not declare as an enabled parent closes its branch
at the next `nt_ui_begin`, as any undeclared overlay, and a focused row its level lacks loses focus.

A custom-content row (`item_begin..item_end`, `selectable_begin..selectable_end`,
`preview_begin..preview_end`, and a tab's `nt_ui_tab_begin..nt_ui_tab_end`) steps
in its `_end`, after its children, but the stacking order is declaration, so an
interactive child declared inside the row wins the press over its own area; the
rest of the row activates it. Over the child the row's own `hovered` is false,
but it is hovered within: combo rows, the combo trigger and tabs keep their hover
look, and a menu row keeps highlight, hover focus and the leaf collapse. A
rich-text block with links is one record over its whole box, so inside a row it
takes the press over all of its text. A custom menu row declared not
`activatable` (`nt_ui_menu_item_begin(menu, key, enabled, false)`) only hosts a
control: it never steps, only blocks the pointer, so it hovers but never
captures or activates.

The game owns one `nt_ui_menu_t` per menu and UI context (the anchor, the focus,
the keyboard mode, the aim corridor and the per-declaration scratch), so the core
`nt_ui_context` keeps only the row that opened each stack entry for menus and
the menu TU dead-strips from a game without one. All-zero is the valid closed state. Row identity is KEY-STABLE:
`mix(scope_id, key)` (fmix, never additive: additive sibling ids collide in
Clay's anonymous child-id space), where the scope is the menu id at the root and
the open parent's row id below it (ImGui `PushID` model), so keys need only be
unique among SIBLINGS; a duplicate sibling key gives two rows one Clay id, a
fatal Clay error in every build. A parent row declared on the deepest level
(`NT_UI_MENU_MAX_DEPTH - 1`), disabled or not, asserts. A combo row's id is
`mix(combo_id, key)` and its Clay id too, so a duplicate key in one list is the
same fatal error; `NT_UI_CHECKS` adds an earlier named assert over the first
`NT_UI_COMBO_DUP_KEY_WINDOW` rows, and OFF removes that scan and its storage
(see [build options](../../build.md#build-options)).

## Atlas region identity

`nt_atlas_region_ref_t { uint64_t name_hash; nt_resource_t atlas; }` is the canonical
"sprite-in-atlas" handle (atlas.id==0 is the unset handle; consumers assign their own
meaning). It is a plain 16-byte value: the widget APIs that take atlas art —
`nt_ui_image`, `nt_ui_panel_begin`, `nt_ui_rich_image`, and the widget style structs —
take it by value or inside const styles, and resolve it by name with `nt_atlas_ref_resolve`
when they emit, so a replacement or restored atlas is followed. An unresolved ref (atlas
not published, name absent) draws no art: the element keeps its box, its input and any text
mark its style gives, and gets no fill (see [colors and backgrounds](#colors-and-backgrounds)). Exceptions that take no box: a rich-text inline image, whose size
comes from the region, a dropdown chevron, a tooltip caret and a scrollbar thumb. A scrollbar
without a resolved thumb takes no input.

`nt_ui_set_atlas_white_region(ctx, atlas, white_name_hash)` names the context's 1×1, PPU 1
white region the same way; each walk resolves it again. The walk draws nothing until the atlas is ready; every
object under that atlas name must hold the region, and the first draw against an object without it asserts. Rich text's `default_atlas` is a resource too, and `<img=name/>` resolves by name
against it. A payload carries the resolved object and region of its own frame; a payload
naming a destroyed object asserts: do not step resources between declaration and walk.

## Device rect

`nt_ui_frame_desc_t.mapping` (`nt_ui_mapping_t {layout_w, layout_h, viewport}`) is a frame's
layout and its one device rect: surface pixels of the pass the walk draws into, top-left
origin, y down, as `nt_gfx_set_viewport` takes it. The layout maps onto the rect per axis.
`nt_ui_begin` converts device pointers through it, `nt_ui_walk(ctx)` sets it as the gfx
viewport and scissor, clips inside it and leaves both there, also when the atlas is not
ready yet. The DevAPI probe reports bounds in it. A zero size asserts: a game skips the UI frame while its
framebuffer is empty. `nt_ui_compute_scale(ref_w, ref_h, mode, fb_w, fb_h)` returns the
mapping for the four scale modes: the size is rounded to whole pixels (at least 1) before
the rect is centred, so CROP gets an exact size and a negative origin. The UI does not know
the target size, so under CROP the DevAPI probe clips to the device rect, not to the screen: a
node in a cut-off edge reports visible.

A clip converts each layout edge to a pixel edge once, `vp_pos + ceil(edge × vp_size /
layout_size − 0.5)`: the pixel-center rule, so a clip keeps the pixels a fill of its box
covers and an empty clip stays empty. At an edge exactly on a pixel center the GPU's tie
rule decides the fill, so the two may differ by one row there. A nested clip intersects its
parent in whole pixels after that conversion. `nt_ui_layout_rect_to_screen` gives the same pixels
for any layout rect, so game drawing inside a UI cell lines up with the cell's clip.

## Scissor limitation

GL scissor is axis-aligned in framebuffer
space. A rotated scroll container is clipped by the AABB of its
rotated corners, so content can poke past the visual corners.
Stencil-mask fix is out of scope for v1.

**One clip table per frame.** `nt_ui_end` resolves every clip once, root by root and in
preorder inside a root, into a table of device-pixel rects. Entry 0 is the device rect;
each element that clips (`.clip` on either axis) adds one entry: the AABB of its box as
drawn, rounded to pixels (see "Device rect") and intersected with its parent entry. On an
axis it does not clip, an entry keeps its parent's edges. Every element carries two indices,
as CSS `overflow: hidden` clips a box's content and never its border box: the entry its own
box is hit under, and the entry of its content. A clip element's own box is hit under its
parent's entry, so its hit padding is cut by its ancestors only; its children take its own
entry. The walker draws every command of an element under its content entry: its
background, border and `betweenChildren` separators lie inside its box, where its own entry
cuts no pixel (the entry is that box rounded as a fill covers it), so a clip element and its
children share one scissor. A custom draw may reach past the box and keeps the parent's
entry; after one the walker sets the scissor again, since a game handler may change it. A floating element takes the content entry of the element named by
its `clipElementId`, or 0. Clay sets that id from `clipTo = ATTACHED_PARENT` to the nearest
clip open where the float is declared: the attach parent or a clip around it under
`ATTACH_TO_PARENT`, the parent's enclosing clip under `ATTACH_TO_ELEMENT_WITH_ID`, none past a
float without `clipTo`. So a float follows its clip under any transform. The walker sets the scissor from that index when it changes between
commands, hit-test takes a pointer only inside the entry's rect, and the DevAPI probe
intersects `shown` with it: the three agree pixel for pixel. Hit-test reads the table in
the layout of the frame that built it (each entry keeps its rect converted to layout; a 3D
ray uses that frame's camera and layout size), so a resize between frames moves clip and box
together. The pointer itself goes through the current frame's mapping, and a game measures
`occlusion` with the camera it passes now, so on a frame the layout size or the camera changes a
3D hit is off by that change; the next frame tests what it drew. A pointer exactly on a right or bottom
edge is outside, for the clip and for the element's own box, as for a pixel.

`NT_UI_MAX_CLIPS` (default 64, a compile definition) sizes the table and Clay's pool of clip and
scroll elements alike. Clay keeps last frame's clip ids in that pool until the next
`nt_ui_begin` drops the ones not declared again (NT patch 11), so the limit counts the distinct clip ids
of two consecutive frames: a frame that swaps every clip id (a virtual list that pages
rows with clipped fields) fits half as many. One more asserts in Clay.

In a 3D context the box goes through the element's world matrix with its depth bias and
through `view_proj`; the quad is clipped to the near and far planes first, as the GPU clips
it, so a panel the camera passes through keeps its visible part and one wholly behind the
camera or past the far plane shows nothing. Hit-test takes only hits between the two
planes, with the camera of the frame the table was built for. The DevAPI probe projects
element boxes with the same function, but without the depth bias: hit-test uses the
unbiased plane, so a DevAPI click lands where the pointer hits. Inspector debug layers in a
3D context clip, hit and are probed in screen space, as they draw.

A clip with zero extent along an axis it clips (for example a collapsed
scroll container) yields a zero-area scissor, so its subtree and any float
clipped to it with `clipTo = ATTACHED_PARENT` draw nothing. A non-finite clip box is a
layout bug and asserts.

## Text under transforms

Labels and rich text pass the font size, letter spacing and line height to
`nt_text_renderer` in layout px; the model matrix alone carries the element's
scale and rotation. Glyphs are curves evaluated per fragment, so text stays
sharp under non-uniform scale and 3D rotation: no size is derived from the
matrix.

The text shader pads each glyph by half a screen pixel, sized from
`Globals.resolution`. For a walk it must be the `w` and `h` of the frame's viewport
(`nt_ui_mapping_t.viewport`), the rect the walk sets, not the framebuffer.
