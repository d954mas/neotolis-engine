#include <math.h>
#include <stdint.h>
#include <string.h>

#include "core/nt_assert.h"
#include "devapi/nt_devapi_input_internal.h" /* the input scheduler reuse surface ui delegates to. */
#include "devapi/nt_devapi_internal.h"
#include "ui/nt_ui.h"         /* nt_ui_probe_collect + the POD node + nt_ui_id (resolve via the probe). */
#include "window/nt_window.h" /* g_nt_window: the one coordinate-space metadata source (like core view). */

/* Veneer over the probe: range-check bot input -> bad_params, never assert. The host
   names its UI contexts in one table; the engine keeps NO global ctx registry. */

// #region ui contexts
/* The host's table, by reference. Read only when a ui.* command runs, so the host may set it at any
   point; it survives client reconnects. */
static const nt_devapi_ui_context *s_ui_ctx;
static size_t s_ui_ctx_count;

static bool name_taken(const nt_devapi_ui_context *list, size_t count, const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

void nt_devapi_ui_set_contexts(const nt_devapi_ui_context *list, size_t count) {
    NT_ASSERT(list != NULL || count == 0);
    for (size_t i = 0; i < count; i++) {
        /* a NULL row or a duplicate name is a host bug */
        NT_ASSERT(list[i].name != NULL && list[i].ctx != NULL && !name_taken(list, i, list[i].name));
    }
    s_ui_ctx = list;
    s_ui_ctx_count = count;
}
// #endregion

/* Resolve the target ctx from an optional `ctx` string. Miss/empty -> bad_params, NEVER assert on
   bot input; absent -> the sole/first context. Returns NULL on failure (err is set). */
static nt_ui_context_t *resolve_ctx(const cJSON *params, nt_devapi_error *err) {
    if (s_ui_ctx_count == 0) {
        nt_devapi_fail(err, "ui: no UI context registered");
        return NULL;
    }
    nt_ui_context_t *ctx = NULL;
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(params, "ctx");
    if (jc == NULL) {
        ctx = s_ui_ctx[0].ctx; /* default = sole/first */
    } else {
        if (!cJSON_IsString(jc) || jc->valuestring == NULL) {
            nt_devapi_fail(err, "ui: ctx must be a string");
            return NULL;
        }
        for (size_t i = 0; i < s_ui_ctx_count; i++) {
            if (strcmp(s_ui_ctx[i].name, jc->valuestring) == 0) {
                ctx = s_ui_ctx[i].ctx;
                break;
            }
        }
        if (ctx == NULL) {
            nt_devapi_fail(err, "ui: unknown context");
            return NULL;
        }
    }
    /* A ctx that has not completed a frame has degenerate (0) layout dims; the coord converters
       (add_meta, resolve_target) trap on them. Reject pre-frame so NO bot input reaches the converter. */
    if (!nt_ui_context_has_frame(ctx)) {
        nt_devapi_fail(err, "ui: context has not rendered a frame yet");
        return NULL;
    }
    return ctx;
}

// #region ui reads
/* Declares the one ui.* contract (Y-up, origin bottom-left) that both the read and the write speak.
   width/height are the ctx LAYOUT dims (the same space bounds + the resolve_target flip use), NOT raw
   g_nt_window.fb_* — those differ under nt_ui_scale. viewport block emitted for 2D only. */
static void add_meta(cJSON *result, const nt_ui_context_t *ctx) {
    float lw = 0.0F;
    float lh = 0.0F;
    nt_ui_context_layout_size(ctx, &lw, &lh);
    devapi_add_string(result, "space", "ui");
    devapi_add_string(result, "origin", "bottom-left");
    devapi_add_string(result, "y_axis", "up");
    devapi_add_number(result, "width", (double)lw);
    devapi_add_number(result, "height", (double)lh);
    devapi_add_number(result, "dpr", (double)g_nt_window.dpr);
    const bool raycast = nt_ui_context_uses_raycast(ctx);
    devapi_add_string(result, "projection", raycast ? "3d" : "2d");
    /* The viewport block is a 2D-affine device rect; under a 3D-raycast ctx it would be a meaningless
       identity rect (no device<->layout affine exists), so OMIT it there — present only for 2D. */
    if (raycast) {
        return;
    }
    /* Informational device viewport rect, recovered from the converters (no engine getter): the layout
       origin + the (lw,lh) corner map to the device content rect, so a remote bot can map layout<->screen
       itself. Identity (unscaled) -> {0,0,lw,lh}. */
    const float origin_layout[2] = {0.0F, 0.0F};
    const float corner_layout[2] = {lw, lh};
    float origin_dev[2];
    float corner_dev[2];
    nt_ui_layout_to_screen(ctx, origin_layout, origin_dev);
    nt_ui_layout_to_screen(ctx, corner_layout, corner_dev);
    cJSON *vp = cJSON_AddObjectToObject(result, "viewport");
    NT_ASSERT(vp != NULL);
    devapi_add_number(vp, "x", (double)origin_dev[0]);
    devapi_add_number(vp, "y", (double)origin_dev[1]);
    devapi_add_number(vp, "w", (double)(corner_dev[0] - origin_dev[0]));
    devapi_add_number(vp, "h", (double)(corner_dev[1] - origin_dev[1]));
}

/* Serialize one probe node into a fresh JSON object. bounds = {x,y,w,h} in the declared ui space
   (Y-up, origin bottom-left). read==write: a bot may feed these bounds straight into ui.click({x,y})
   with no flip — the one Y-up->device flip lives in resolve_target. */
static cJSON *node_to_json(const nt_ui_probe_node_t *n) {
    cJSON *obj = cJSON_CreateObject();
    NT_ASSERT(obj != NULL); /* OOM traps fail-early (matches devapi_add_*). */
    devapi_add_number(obj, "id", (double)n->id);
    devapi_add_number(obj, "parent", (double)n->parent);
    devapi_add_string(obj, "role", n->role_name[0] != '\0' ? n->role_name : "");
    devapi_add_number(obj, "role_kind", (double)n->role);
    devapi_add_string(obj, "id_string", n->id_string);
    devapi_add_string(obj, "text", n->text);
    devapi_add_string(obj, "label", n->label);
    devapi_add_number(obj, "child_count", (double)n->child_count);
    devapi_add_bool(obj, "visible", n->visible);
    devapi_add_bool(obj, "enabled", n->enabled);
    cJSON *b = cJSON_AddObjectToObject(obj, "bounds");
    NT_ASSERT(b != NULL);
    devapi_add_number(b, "x", (double)n->bounds[0]);
    devapi_add_number(b, "y", (double)n->bounds[1]);
    devapi_add_number(b, "w", (double)n->bounds[2]);
    devapi_add_number(b, "h", (double)n->bounds[3]);
    cJSON *sh = cJSON_AddObjectToObject(obj, "shown");
    NT_ASSERT(sh != NULL);
    devapi_add_number(sh, "x", (double)n->shown[0]);
    devapi_add_number(sh, "y", (double)n->shown[1]);
    devapi_add_number(sh, "w", (double)n->shown[2]);
    devapi_add_number(sh, "h", (double)n->shown[3]);
    return obj;
}

/* ui.tree: IMMEDIATE read of the last completed frame's tree. Emits the FULL tree (scratch sized to the
   ctx's max_elements — no count-truncation) incl. invisible/offscreen/disabled carrying their flags (the
   bot filters, not the engine); `truncated` now signals ONLY the internal DFS-depth limit, not a count cap. */
static bool cmd_ui_tree(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    if (ctx == NULL) {
        return false;
    }
    uint32_t count = 0;
    bool truncated = false;
    const nt_ui_probe_node_t *nodes = nt_ui_probe_collect_owned(ctx, &count, &truncated);
    add_meta(result, ctx);
    devapi_add_bool(result, "truncated", truncated);
    cJSON *arr = cJSON_AddArrayToObject(result, "nodes");
    NT_ASSERT(arr != NULL);
    for (uint32_t i = 0; i < count; i++) {
        cJSON_bool added = cJSON_AddItemToArray(arr, node_to_json(&nodes[i]));
        NT_ASSERT(added);
        (void)added;
    }
    return true;
}

/* ui.element: one node resolved by developer string id. collect-then-select so the returned
   node keeps its parent/label/children consistent. Unknown/stale id -> bad_params, never assert. */
static bool cmd_ui_element(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *jid = cJSON_GetObjectItemCaseSensitive(params, "id");
    if (!cJSON_IsString(jid) || jid->valuestring == NULL) {
        return nt_devapi_fail(err, "ui.element: id must be a string");
    }
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    if (ctx == NULL) {
        return false;
    }
    uint32_t target = nt_ui_id(jid->valuestring);
    uint32_t count = 0;
    bool truncated = false;
    const nt_ui_probe_node_t *nodes = nt_ui_probe_collect_owned(ctx, &count, &truncated);
    for (uint32_t i = 0; i < count; i++) {
        if (nodes[i].id == target) {
            add_meta(result, ctx);
            devapi_add_bool(result, "truncated", truncated);
            cJSON_bool added = cJSON_AddItemToObject(result, "node", node_to_json(&nodes[i]));
            NT_ASSERT(added);
            (void)added;
            return true;
        }
    }
    /* A miss under a DFS-depth-truncated snapshot may be a real widget below the depth limit, not a stale id. */
    return nt_devapi_fail(err, truncated ? "ui.element: id not found in the probe snapshot (truncated at DFS depth)" : "ui.element: unknown or stale id");
}

static bool cmd_ui_contexts(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    cJSON *arr = cJSON_AddArrayToObject(result, "contexts");
    NT_ASSERT(arr != NULL);
    for (size_t i = 0; i < s_ui_ctx_count; i++) {
        cJSON *s = cJSON_CreateString(s_ui_ctx[i].name);
        NT_ASSERT(s != NULL);
        cJSON_bool added = cJSON_AddItemToArray(arr, s);
        NT_ASSERT(added);
        (void)added;
    }
    return true;
}
// #endregion

// #region ui writes
/* Drag-frame DoS cap: bounds the per-command move-point expansion (frames+2 schedule entries) so a
   single ui.drag can't blow the schedule. Derived from the INPUT scheduler's cap (ui delegates there)
   with room for DOWN+UP. */
#ifndef NT_DEVAPI_UI_DRAG_FRAMES_MAX
#define NT_DEVAPI_UI_DRAG_FRAMES_MAX (NT_DEVAPI_INPUT_SCHED_MAX - 2)
#endif
_Static_assert(NT_DEVAPI_UI_DRAG_FRAMES_MAX + 2 <= NT_DEVAPI_INPUT_SCHED_MAX, "ui.drag frames+2 must fit the input scheduler");
_Static_assert(NT_DEVAPI_UI_DRAG_FRAMES_MAX <= UINT16_MAX, "ui.drag frames are a uint16 frame offset");
#define UI_DRAG_FRAMES_RANGE "[1, " NT_DEVAPI_STR(NT_DEVAPI_UI_DRAG_FRAMES_MAX) "]"

/* Resolve a target field (string id | {x,y}) to a DEVICE-space pixel center for the inject path. The
   ONE Y-up->device flip lives HERE: flip to layout, then layout->device through the ctx viewport. An id
   resolves to the SAME probe projection ui.tree reports for that id (not the untransformed Clay bbox), so
   read==id-write — a click by id lands exactly where ui.tree says the widget is. `key` names the field
   ("id"/"from"/"to") for the error messages. */
static bool resolve_target(const cJSON *params, const char *key, nt_ui_context_t *ctx, float *out_x, float *out_y, nt_devapi_error *err) {
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(params, key);
    if (cJSON_IsString(jt)) {
        if (jt->valuestring == NULL || jt->valuestring[0] == '\0') {
            return nt_devapi_fail(err, "ui: target id must be a non-empty string");
        }
        uint32_t uid = nt_ui_id(jt->valuestring); /* non-empty pre-checked above; nt_ui_id asserts s!=NULL, not the hash. */
        uint32_t count = 0;
        bool truncated = false;
        const nt_ui_probe_node_t *nodes = nt_ui_probe_collect_owned(ctx, &count, &truncated);
        const nt_ui_probe_node_t *hit = NULL;
        for (uint32_t i = 0; i < count; i++) {
            if (nodes[i].id == uid) {
                hit = &nodes[i];
                break;
            }
        }
        if (hit == NULL) {
            /* Below the DFS-depth limit the id may be a real widget the snapshot dropped — don't call it stale. */
            return nt_devapi_fail(err, truncated ? "ui: target id not found in the probe snapshot (truncated at DFS depth)" : "ui: unknown or stale target id");
        }
        /* A behind-camera 3D node / collapsed element has a zero rect (visible=false); its center would
           resolve to a screen corner, so fail loudly instead of clicking the wrong point. */
        if (!hit->visible || hit->shown[2] <= 0.0F || hit->shown[3] <= 0.0F) {
            return nt_devapi_fail(err, "ui: target id is offscreen, clipped out or behind camera");
        }
        /* The center of the part a clip leaves ({x,y,w,h} Y-up layout px): a row half under a list's edge takes the
           press inside the list. Then the SAME Y-up->Y-down flip the {x,y} path uses (layout_y = layout_h - y_up). */
        const float yup_cx = hit->shown[0] + (hit->shown[2] * 0.5F);
        const float yup_cy = hit->shown[1] + (hit->shown[3] * 0.5F);
        float lw = 0.0F;
        float lh = 0.0F;
        nt_ui_context_layout_size(ctx, &lw, &lh);
        const float layout[2] = {yup_cx, lh - yup_cy};
        float device[2];
        nt_ui_layout_to_screen(ctx, layout, device);
        *out_x = device[0];
        *out_y = device[1];
        return true;
    }
    if (cJSON_IsObject(jt)) {
        const cJSON *jx = cJSON_GetObjectItemCaseSensitive(jt, "x");
        const cJSON *jy = cJSON_GetObjectItemCaseSensitive(jt, "y");
        float in_x = 0.0F;
        float in_y = 0.0F;
        if (!nt_devapi_parse_f32_param(jx, err, "ui: target x must be a finite number", &in_x) || !nt_devapi_parse_f32_param(jy, err, "ui: target y must be a finite number", &in_y)) {
            return false;
        }
        /* The sole documented Y-up -> layout Y-down flip; same layout height as the probe bounds. */
        float lw = 0.0F;
        float lh = 0.0F;
        nt_ui_context_layout_size(ctx, &lw, &lh);
        const float layout[2] = {in_x, lh - in_y};
        float device[2];
        nt_ui_layout_to_screen(ctx, layout, device);
        if (!isfinite(device[0]) || !isfinite(device[1])) {
            return nt_devapi_fail(err, "ui: target maps outside the finite screen range");
        }
        *out_x = device[0];
        *out_y = device[1];
        return true;
    }
    return nt_devapi_fail(err, "ui: target must be a string id or an {x,y} object");
}

/* ui.click: resolve id|{x,y} -> center -> mouse press@0 + release@hold via the SAME inject path as input.click.
   Fire-and-forget. Whole-or-nothing preflight: reserve both entries or reject (no press without its release). */
static bool cmd_ui_click(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    if (ctx == NULL) {
        return false;
    }
    float cx;
    float cy;
    if (!resolve_target(params, "id", ctx, &cx, &cy, err)) {
        return false;
    }
    uint16_t hold = 1U; /* default: 1-frame-held click (down@0 + up@1), matches input.click. */
    const cJSON *hj = cJSON_GetObjectItemCaseSensitive(params, "hold");
    if (hj != NULL) {
        if (!nt_devapi_parse_u16_param_exact(hj, UINT16_MAX, err, "ui.click: hold must be an integer in [0, 65535]", &hold)) {
            return false;
        }
    }
    if (!nt_devapi_input_sched_can_reserve(2U)) {
        return nt_devapi_fail(err, "ui.click: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = cx, .y = cy, .buttons = 1U}}, 0);
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_BUTTONS, .mouse = {.buttons = 0}}, hold);
    devapi_add_number(result, "queued", 2.0);
    return true;
}

/* ui.move: resolve id|{x,y} center -> MOVE there, no button: a hover. */
static bool cmd_ui_move(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    if (ctx == NULL) {
        return false;
    }
    float cx;
    float cy;
    if (!resolve_target(params, "id", ctx, &cx, &cy, err)) {
        return false;
    }
    if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "ui.move: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = cx, .y = cy, .buttons = 0}}, 0);
    devapi_add_number(result, "queued", 1.0);
    return true;
}

/* ui.scroll: resolve id|{x,y} center -> MOVE there + wheel(dx,dy) notches via the inject path
   (reuse the positioned input.wheel form). Whole-or-nothing: MOVE + wheel reserved together. */
static bool cmd_ui_scroll(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    if (ctx == NULL) {
        return false;
    }
    float cx;
    float cy;
    if (!resolve_target(params, "id", ctx, &cx, &cy, err)) {
        return false;
    }
    float dx = 0.0F;
    float dy = 0.0F;
    const cJSON *dxj = cJSON_GetObjectItemCaseSensitive(params, "dx");
    const cJSON *dyj = cJSON_GetObjectItemCaseSensitive(params, "dy");
    if (dxj != NULL && !nt_devapi_parse_f32_param(dxj, err, "ui.scroll: dx must be a finite number", &dx)) {
        return false;
    }
    if (dyj != NULL && !nt_devapi_parse_f32_param(dyj, err, "ui.scroll: dy must be a finite number", &dy)) {
        return false;
    }
    if (!nt_devapi_input_sched_can_reserve(2U)) {
        return nt_devapi_fail(err, "ui.scroll: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = cx, .y = cy, .buttons = 0}}, 0);
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_WHEEL, .wheel = {dx, dy}}, 0);
    devapi_add_number(result, "queued", 2.0);
    return true;
}

/* ui.drag: resolve `from` AND `to` (id|{x,y}) -> mouse press@from + `frames` explicit interpolated MOVE
   points (the handler expands them — NO engine-side interpolation owner) + release@to. frames CAPPED
   (DoS guard); whole-or-nothing preflight reserves press + frames moves + release up front. */
static bool cmd_ui_drag(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    if (ctx == NULL) {
        return false;
    }
    float fx;
    float fy;
    float tx;
    float ty;
    if (!resolve_target(params, "from", ctx, &fx, &fy, err) || !resolve_target(params, "to", ctx, &tx, &ty, err)) {
        return false;
    }
    /* A 0-frame drag emits no MOVE, so the release (at the mouse's CURRENT position, not at `to`) would
       land back at `from`; frames >= 1 gives the instant from->to->release drag. */
    const char *bad_frames = "ui.drag: frames must be an integer in " UI_DRAG_FRAMES_RANGE;
    uint16_t frames = 8U; /* default: a short multi-frame drag. */
    const cJSON *frj = cJSON_GetObjectItemCaseSensitive(params, "frames");
    if (frj != NULL && !nt_devapi_parse_u16_param_exact(frj, NT_DEVAPI_UI_DRAG_FRAMES_MAX, err, bad_frames, &frames)) {
        return false;
    }
    if (frames == 0U) {
        return nt_devapi_fail(err, bad_frames);
    }
    /* press@0 + `frames` interpolated MOVEs (one per frame, t=1..frames) + release@frames. */
    uint32_t total = (uint32_t)frames + 2U;
    if (!nt_devapi_input_sched_can_reserve(total)) {
        return nt_devapi_fail(err, "ui.drag: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = fx, .y = fy, .buttons = 1U}}, 0);
    for (uint32_t i = 1; i <= frames; i++) { /* uint32: the cap may be -D'd up to UINT16_MAX */
        /* In double: to - from cannot overflow and keeps its precision; the last MOVE lands exactly on to. */
        double t = (double)i / (double)frames; /* frames >= 1 enforced above, so the divisor is never 0. */
        float mx = i == frames ? tx : (float)((double)fx + (((double)tx - (double)fx) * t));
        float my = i == frames ? ty : (float)((double)fy + (((double)ty - (double)fy) * t));
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = mx, .y = my, .buttons = 1U}}, (uint16_t)i);
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_BUTTONS, .mouse = {.buttons = 0}}, frames);
    devapi_add_number(result, "queued", (double)total);
    return true;
}
// #endregion

static const nt_devapi_command k_ui_cmds[] = {
    {
        .method = "ui.tree",
        .summary = "IMMEDIATE read of the last completed frame's UI tree (FULL tree of the ctx incl. invisible/disabled; `truncated` true only when the internal DFS-depth limit cut it, never "
                   "an element-count cap) + a {space,origin,y_axis,width,height,dpr,projection,viewport?} block (viewport omitted when projection==3d); bounds are Y-up (origin bottom-left), same "
                   "space ui.click({x,y}) takes",
        .params_shape = "{ctx?:string}",
        .result_shape =
            "{space:string,origin:string,y_axis:string,width:number,height:number,dpr:number,projection:string,viewport?:{x,y,w,h},truncated:bool,nodes:[{id,parent,role,id_string,text,label,"
            "child_count,visible,enabled,bounds,shown}]}",
        .fn = cmd_ui_tree,
    },
    {
        .method = "ui.element",
        .summary = "one UI node resolved by developer string id (unknown/stale id -> bad_params; a miss under a truncated snapshot says so); bounds Y-up (origin bottom-left)",
        .params_shape = "{id:string, ctx?:string}",
        .result_shape =
            "{space:string,origin:string,y_axis:string,width:number,height:number,dpr:number,projection:string,viewport?:{x,y,w,h},truncated:bool,node:{id,parent,role,id_string,text,label,"
            "child_count,visible,enabled,bounds,shown}}",
        .fn = cmd_ui_element,
    },
    {
        .method = "ui.contexts",
        .summary = "list the host-registered UI context names",
        .params_shape = "{}",
        .result_shape = "{contexts:[string]}",
        .fn = cmd_ui_contexts,
    },
    {
        .method = "ui.click",
        .summary = "resolve a developer string id (or Y-up {x,y}, origin bottom-left — same space as ui.tree bounds) -> center -> mouse press@0 + release@hold (fire-and-forget; advance a frame "
                   "to apply)",
        .params_shape = "{id:string|{x,y}, hold?:number, ctx?:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_ui_click,
    },
    {
        .method = "ui.move",
        .summary = "resolve id (or Y-up {x,y}, origin bottom-left) -> element center -> synthetic mouse move there, no button: a hover (fire-and-forget)",
        .params_shape = "{id:string|{x,y}, ctx?:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_ui_move,
    },
    {
        .method = "ui.scroll",
        .summary = "resolve id (or Y-up {x,y}, origin bottom-left) -> element center -> synthetic move + wheel(dx,dy) notches (fire-and-forget)",
        .params_shape = "{id:string|{x,y}, dx?:number, dy?:number, ctx?:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_ui_scroll,
    },
    {
        .method = "ui.drag",
        .summary =
            "resolve from/to (id|Y-up {x,y}, origin bottom-left) -> mouse press@from + frames interpolated moves + release@to (explicit points, NO interpolation owner; frames in " UI_DRAG_FRAMES_RANGE
            ", a 0-frame drag cannot reach `to`; fire-and-forget)",
        .params_shape = "{from:string|{x,y}, to:string|{x,y}, frames?:number (>=1), ctx?:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_ui_drag,
    },
};

void nt_devapi_register_ui(void) {
    /* No tick/reset hook: ui.click/drag/scroll delegate scheduling to the input group's single
       scheduler, drained by nt_devapi_input_update. The host's ctx table survives client
       disconnects, so there is no ui-owned transient state to reset. */
    nt_devapi_register(k_ui_cmds, NT_COUNTOF(k_ui_cmds), NULL);
}
