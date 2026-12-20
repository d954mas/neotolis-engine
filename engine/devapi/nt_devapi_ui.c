#include <stdint.h>
#include <string.h>

#include "core/nt_assert.h"
#include "devapi/nt_devapi_input_internal.h" /* the mouse actions a resolved id runs. */
#include "devapi/nt_devapi_internal.h"
#include "ui/nt_ui.h" /* nt_ui_probe_collect + the POD node + nt_ui_id (resolve via the probe). */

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
    return ctx;
}

// #region ui reads
/* Serialize one probe node into a fresh JSON object. bounds and shown = {x,y,w,h} device px, top-left:
   read==write, a bot feeds them straight into input.click. */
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
    devapi_add_string(result, "projection", nt_ui_context_uses_raycast(ctx) ? "3d" : "2d");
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
            devapi_add_string(result, "projection", nt_ui_context_uses_raycast(ctx) ? "3d" : "2d");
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
/* Resolve the string id in `key` to the device px a press lands on: the center of the pixels ui.tree reports it
   shows, and only when the element takes a pointer there (a tilted panel's AABB center may lie outside it).
   A point needs no UI: it goes through input.*. */
static bool resolve_target(const cJSON *params, const char *key, nt_ui_context_t *ctx, float *out_x, float *out_y, nt_devapi_error *err) {
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(params, key);
    if (!cJSON_IsString(jt) || jt->valuestring == NULL || jt->valuestring[0] == '\0') {
        return nt_devapi_fail(err, "ui: target must be a non-empty string id");
    }
    uint32_t uid = nt_ui_id(jt->valuestring);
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
    if (!hit->visible) {
        return nt_devapi_fail(err, "ui: target id is offscreen, clipped out or behind camera");
    }
    /* The center of the part a clip leaves: a row half under a list's edge takes the press inside the list. */
    *out_x = hit->shown[0] + (hit->shown[2] * 0.5F);
    *out_y = hit->shown[1] + (hit->shown[3] * 0.5F);
    if (!nt_ui_probe_hits(ctx, uid, *out_x, *out_y)) {
        return nt_devapi_fail(err, "ui: target id does not take a pointer at the center of its shown pixels");
    }
    return true;
}

/* Each write resolves its id(s) to a point, then runs the input group's mouse action there. */
static bool cmd_ui_click(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    float x;
    float y;
    return ctx != NULL && resolve_target(params, "id", ctx, &x, &y, err) && nt_devapi_input_mouse_click(params, x, y, result, err);
}

static bool cmd_ui_move(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    float x;
    float y;
    return ctx != NULL && resolve_target(params, "id", ctx, &x, &y, err) && nt_devapi_input_mouse_move(x, y, result, err);
}

static bool cmd_ui_scroll(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    float at[2];
    return ctx != NULL && resolve_target(params, "id", ctx, &at[0], &at[1], err) && nt_devapi_input_mouse_wheel(params, at, result, err);
}

static bool cmd_ui_drag(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_ui_context_t *ctx = resolve_ctx(params, err);
    float from[2];
    float to[2];
    return ctx != NULL && resolve_target(params, "from", ctx, &from[0], &from[1], err) && resolve_target(params, "to", ctx, &to[0], &to[1], err) &&
           nt_devapi_input_mouse_drag(params, from[0], from[1], to[0], to[1], result, err);
}
// #endregion

static const nt_devapi_command k_ui_cmds[] = {
    {
        .method = "ui.tree",
        .summary = "IMMEDIATE read of the last completed frame's UI tree (FULL tree of the ctx incl. invisible/disabled; `truncated` true only when the internal DFS-depth limit cut it, never "
                   "an element-count cap); bounds and shown are device px, origin top-left, y down, the space of input.* and capture.*",
        .params_shape = "{ctx?:string}",
        .result_shape = "{projection:string,truncated:bool,nodes:[{id,parent,role,id_string,text,label,child_count,visible,enabled,bounds,shown}]}",
        .fn = cmd_ui_tree,
    },
    {
        .method = "ui.element",
        .summary = "one UI node resolved by developer string id (unknown/stale id -> bad_params; a miss under a truncated snapshot says so); bounds device px, origin top-left",
        .params_shape = "{id:string, ctx?:string}",
        .result_shape = "{projection:string,truncated:bool,node:{id,parent,role,id_string,text,label,child_count,visible,enabled,bounds,shown}}",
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
        .summary = "input.click at the center of the id's shown pixels (the element must take the pointer there, else bad_params); fire-and-forget",
        .params_shape = "{id:string, button?:number, hold?:number, ctx?:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_ui_click,
    },
    {
        .method = "ui.move",
        .summary = "input.move to the center of the id's shown pixels: a hover; fire-and-forget",
        .params_shape = "{id:string, ctx?:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_ui_move,
    },
    {
        .method = "ui.scroll",
        .summary = "input.wheel at the center of the id's shown pixels; fire-and-forget",
        .params_shape = "{id:string, dx?:number, dy?:number, ctx?:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_ui_scroll,
    },
    {
        .method = "ui.drag",
        .summary = "input.drag from the center of one id's shown pixels to another's; fire-and-forget",
        .params_shape = "{from:string, to:string, frames?:number, ctx?:string}",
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
