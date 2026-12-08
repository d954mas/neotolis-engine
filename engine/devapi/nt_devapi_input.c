#include <string.h>

#include "app/nt_app.h" /* g_nt_app.frame — the advance clock the schedule ticks on. */
#include "core/nt_assert.h"
#include "devapi/nt_devapi_input_internal.h"
#include "devapi/nt_devapi_internal.h"
#include "input/nt_input_feed.h"
#include "window/nt_window.h" /* g_nt_window.fb_height — the height basis for the input.* Y flip. */

/* Veneer over the core inject API: range-check bot input -> bad_params, never assert. */

// #region devapi input schedule
/* Schedule lives in devapi, not nt_input: only the devtool legitimately knows g_nt_app.frame. */

typedef struct {
    uint16_t frames_remaining; /* sim-advance countdown; 0 = release on the next advancing tick */
    nt_input_event_t ev;
} sched_entry_t;

static sched_entry_t s_sched[NT_DEVAPI_INPUT_SCHED_MAX];
static uint32_t s_sched_count;

bool nt_devapi_input_sched_can_reserve(uint32_t n) { return n <= NT_DEVAPI_INPUT_SCHED_MAX - s_sched_count; }

void nt_devapi_input_sched(nt_input_event_t ev, uint16_t at_frame) {
    NT_ASSERT(nt_devapi_input_sched_can_reserve(1));
    s_sched[s_sched_count++] = (sched_entry_t){at_frame, ev};
}

/* A bot contact presses at full pressure. */
static nt_input_event_t contact_ev(nt_input_event_kind_t kind, uint32_t id, float x, float y, uint8_t type, uint8_t buttons) {
    return (nt_input_event_t){.kind = (uint8_t)kind, .contact = {id, x, y, 1.0F, type, buttons}};
}

#if NT_INPUT_GAMEPAD_ENABLED
static bool scheduled_pad_matches(const nt_input_event_t *ev, unsigned slots) { return nt_input_event_is_gamepad(ev->kind) && (slots & (1U << ev->gamepad.slot)) != 0; }

static void drop_scheduled_pads(unsigned slots) {
    uint32_t out = 0;
    for (uint32_t i = 0; i < s_sched_count; ++i) {
        if (!scheduled_pad_matches(&s_sched[i].ev, slots)) {
            s_sched[out++] = s_sched[i];
        }
    }
    s_sched_count = out;
}
#endif

/* Release due entries in enqueue order (preserves bot event ordering); survivors decrement + compact. */
static void sched_tick(void) {
#if NT_INPUT_GAMEPAD_ENABLED
    unsigned retired = 0;
#endif
    uint32_t out = 0;
    for (uint32_t i = 0; i < s_sched_count; i++) {
        if (s_sched[i].frames_remaining == 0) {
#if NT_INPUT_GAMEPAD_ENABLED
            if (retired && scheduled_pad_matches(&s_sched[i].ev, retired)) {
                continue;
            }
            if (s_sched[i].ev.kind == NT_INPUT_EV_GAMEPAD_DISCONNECT) {
                retired |= 1U << s_sched[i].ev.gamepad.slot;
            }
#endif
            nt_input_inject(s_sched[i].ev); /* due: release, do NOT carry forward. */
            continue;
        }
        s_sched[i].frames_remaining--;
        s_sched[out++] = s_sched[i]; /* survivor: decrement + compact down. */
    }
    s_sched_count = out;
#if NT_INPUT_GAMEPAD_ENABLED
    if (retired) {
        drop_scheduled_pads(retired); /* Also discard survivors earlier in enqueue order. */
    }
#endif
}

/* Real sim-advance = g_nt_app.frame changed since last update. Seeded at register so the
   first post-register tick doesn't fire spuriously. */
static uint32_t s_last_frame;

/* The last sim-advancing poll, which input.state reports: frozen polls clear nt_input's edges and text. */
static nt_input_t s_seen;

/* true: s_seen lacks the last advancing poll. Commands run after one tick's poll and before the next
   tick's input update (native transport phase, web between frames), so a refresh there copies it. */
static bool s_seen_stale;

static void seen_refresh(void) {
    if (!s_seen_stale) {
        return;
    }
    s_seen_stale = false;
    s_seen = g_nt_input;
}

static void nt_devapi_input_update(void) {
    bool advanced = (g_nt_app.frame != s_last_frame);
    s_last_frame = g_nt_app.frame;
    /* A frozen tick (pause / manual-idle) releases nothing: synthetic input holds until the sim
       advances, so an injected edge can't be missed by a stalled update. */
    if (advanced) {
        s_seen_stale = true;
        sched_tick();
    } else {
        seen_refresh();
    }
}

/* Client reset: drop the schedule and re-enable the gate (no game sets it, so a bot that leaves gated never
   locks the player out). No clock re-seed: a native reset runs mid-tick, after frame++. */
static void nt_devapi_input_reset(void) {
    s_sched_count = 0;
#if NT_INPUT_GAMEPAD_ENABLED
    if (!nt_input_set_player_enabled(true)) {
        nt_input_gamepad_revoke_bots();
    }
#else
    nt_input_set_player_enabled(true);
#endif
}
// #endregion

/* Bot key names: each is the enum minus NT_KEY_. */
static const char *const k_key_names[NT_KEY_COUNT] = {
    [NT_KEY_A] = "A",
    [NT_KEY_B] = "B",
    [NT_KEY_C] = "C",
    [NT_KEY_D] = "D",
    [NT_KEY_E] = "E",
    [NT_KEY_F] = "F",
    [NT_KEY_G] = "G",
    [NT_KEY_H] = "H",
    [NT_KEY_I] = "I",
    [NT_KEY_J] = "J",
    [NT_KEY_K] = "K",
    [NT_KEY_L] = "L",
    [NT_KEY_M] = "M",
    [NT_KEY_N] = "N",
    [NT_KEY_O] = "O",
    [NT_KEY_P] = "P",
    [NT_KEY_Q] = "Q",
    [NT_KEY_R] = "R",
    [NT_KEY_S] = "S",
    [NT_KEY_T] = "T",
    [NT_KEY_U] = "U",
    [NT_KEY_V] = "V",
    [NT_KEY_W] = "W",
    [NT_KEY_X] = "X",
    [NT_KEY_Y] = "Y",
    [NT_KEY_Z] = "Z",
    [NT_KEY_0] = "0",
    [NT_KEY_1] = "1",
    [NT_KEY_2] = "2",
    [NT_KEY_3] = "3",
    [NT_KEY_4] = "4",
    [NT_KEY_5] = "5",
    [NT_KEY_6] = "6",
    [NT_KEY_7] = "7",
    [NT_KEY_8] = "8",
    [NT_KEY_9] = "9",
    [NT_KEY_ARROW_UP] = "ARROW_UP",
    [NT_KEY_ARROW_DOWN] = "ARROW_DOWN",
    [NT_KEY_ARROW_LEFT] = "ARROW_LEFT",
    [NT_KEY_ARROW_RIGHT] = "ARROW_RIGHT",
    [NT_KEY_SPACE] = "SPACE",
    [NT_KEY_ENTER] = "ENTER",
    [NT_KEY_ESCAPE] = "ESCAPE",
    [NT_KEY_TAB] = "TAB",
    [NT_KEY_BACKSPACE] = "BACKSPACE",
    [NT_KEY_LSHIFT] = "LSHIFT",
    [NT_KEY_RSHIFT] = "RSHIFT",
    [NT_KEY_LCTRL] = "LCTRL",
    [NT_KEY_RCTRL] = "RCTRL",
    [NT_KEY_LALT] = "LALT",
    [NT_KEY_RALT] = "RALT",
    [NT_KEY_LMETA] = "LMETA",
    [NT_KEY_RMETA] = "RMETA",
    [NT_KEY_F1] = "F1",
    [NT_KEY_F2] = "F2",
    [NT_KEY_F3] = "F3",
    [NT_KEY_F4] = "F4",
    [NT_KEY_F5] = "F5",
    [NT_KEY_F6] = "F6",
    [NT_KEY_F7] = "F7",
    [NT_KEY_F8] = "F8",
    [NT_KEY_F9] = "F9",
    [NT_KEY_F10] = "F10",
    [NT_KEY_F11] = "F11",
    [NT_KEY_F12] = "F12",
    [NT_KEY_DELETE] = "DELETE",
    [NT_KEY_INSERT] = "INSERT",
    [NT_KEY_HOME] = "HOME",
    [NT_KEY_END] = "END",
    [NT_KEY_PAGE_UP] = "PAGE_UP",
    [NT_KEY_PAGE_DOWN] = "PAGE_DOWN",
    [NT_KEY_MINUS] = "MINUS",
    [NT_KEY_EQUAL] = "EQUAL",
    [NT_KEY_BACKQUOTE] = "BACKQUOTE",
    [NT_KEY_BRACKET_LEFT] = "BRACKET_LEFT",
    [NT_KEY_BRACKET_RIGHT] = "BRACKET_RIGHT",
    [NT_KEY_BACKSLASH] = "BACKSLASH",
    [NT_KEY_SEMICOLON] = "SEMICOLON",
    [NT_KEY_QUOTE] = "QUOTE",
    [NT_KEY_COMMA] = "COMMA",
    [NT_KEY_PERIOD] = "PERIOD",
    [NT_KEY_SLASH] = "SLASH",
    [NT_KEY_NUMPAD_0] = "NUMPAD_0",
    [NT_KEY_NUMPAD_1] = "NUMPAD_1",
    [NT_KEY_NUMPAD_2] = "NUMPAD_2",
    [NT_KEY_NUMPAD_3] = "NUMPAD_3",
    [NT_KEY_NUMPAD_4] = "NUMPAD_4",
    [NT_KEY_NUMPAD_5] = "NUMPAD_5",
    [NT_KEY_NUMPAD_6] = "NUMPAD_6",
    [NT_KEY_NUMPAD_7] = "NUMPAD_7",
    [NT_KEY_NUMPAD_8] = "NUMPAD_8",
    [NT_KEY_NUMPAD_9] = "NUMPAD_9",
    [NT_KEY_NUMPAD_ENTER] = "NUMPAD_ENTER",
    [NT_KEY_NUMPAD_ADD] = "NUMPAD_ADD",
    [NT_KEY_NUMPAD_SUBTRACT] = "NUMPAD_SUBTRACT",
    [NT_KEY_NUMPAD_MULTIPLY] = "NUMPAD_MULTIPLY",
    [NT_KEY_NUMPAD_DIVIDE] = "NUMPAD_DIVIDE",
    [NT_KEY_NUMPAD_DECIMAL] = "NUMPAD_DECIMAL",
};

static bool nt_input_key_from_name(const char *name, nt_key_t *out) {
    for (int i = 0; i < NT_KEY_COUNT; i++) {
        NT_ASSERT(k_key_names[i] != NULL && "every nt_key_t has a bot name");
        if (strcmp(name, k_key_names[i]) == 0) {
            *out = (nt_key_t)i;
            return true;
        }
    }
    return false;
}

/* Map an optional contact "type" string -> nt_pointer_type_t. Default touch; the mouse has its own commands. */
static bool contact_type_from_name(const cJSON *t, uint8_t *out) {
    if (t == NULL) {
        *out = (uint8_t)NT_POINTER_TOUCH;
        return true;
    }
    if (!cJSON_IsString(t) || t->valuestring == NULL) {
        return false;
    }
    if (strcmp(t->valuestring, "touch") == 0) {
        *out = (uint8_t)NT_POINTER_TOUCH;
    } else if (strcmp(t->valuestring, "pen") == 0) {
        *out = (uint8_t)NT_POINTER_PEN;
    } else {
        return false;
    }
    return true;
}

/* Mouse-button mask: bits {1,2,4}, so [0,7]; a wider value would set phantom bits. */
static bool parse_button_mask(const cJSON *bj, const char *message, uint8_t *out, nt_devapi_error *err) {
    uint16_t v = 0;
    if (!nt_devapi_parse_u16_param_exact(bj, 7, err, message, &v)) {
        return false;
    }
    *out = (uint8_t)v;
    return true;
}

/* The ONE Y-up -> device flip for input.*. Basis is g_nt_window.fb_height (device space), distinct
   from ui.*'s ctx LAYOUT height — different basis by design, not a bug. */
static float flip_y_up_to_device(float y_up) { return (float)g_nt_window.fb_height - y_up; }

// #region input.*
static bool cmd_input_key(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *k = cJSON_GetObjectItemCaseSensitive(params, "key");
    if (!cJSON_IsString(k) || k->valuestring == NULL) {
        return nt_devapi_fail(err, "input.key: key must be a string");
    }
    nt_key_t key;
    if (!nt_input_key_from_name(k->valuestring, &key)) {
        return nt_devapi_fail(err, "input.key: unknown key name");
    }
    const cJSON *hold = cJSON_GetObjectItemCaseSensitive(params, "hold");
    if (hold != NULL) {
        uint16_t h;
        if (!nt_devapi_parse_u16_param_exact(hold, UINT16_MAX, err, "input.key: hold must be an integer in [0, 65535]", &h)) {
            return false;
        }
        if (!nt_devapi_input_sched_can_reserve(2U)) {
            return nt_devapi_fail(err, "input.key: inject schedule overflow");
        }
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_KEY, .key = {(uint8_t)key, true}}, 0);
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_KEY, .key = {(uint8_t)key, false}}, h);
    } else {
        bool down = true;
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(params, "down");
        if (d != NULL) {
            if (!cJSON_IsBool(d)) {
                return nt_devapi_fail(err, "input.key: down must be a bool");
            }
            down = cJSON_IsTrue(d);
        }
        if (!nt_devapi_input_sched_can_reserve(1U)) {
            return nt_devapi_fail(err, "input.key: inject schedule overflow");
        }
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_KEY, .key = {(uint8_t)key, down}}, 0);
    }
    devapi_add_bool(result, "ok", true);
    return true;
}

/* The contact primitive: action -> event kind, type string -> nt_pointer_type_t. */
static bool cmd_input_pointer(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(params, "action");
    if (!cJSON_IsString(a) || a->valuestring == NULL) {
        return nt_devapi_fail(err, "input.pointer: action must be a string");
    }
    nt_input_event_kind_t kind;
    if (strcmp(a->valuestring, "down") == 0) {
        kind = NT_INPUT_EV_CONTACT_DOWN;
    } else if (strcmp(a->valuestring, "move") == 0) {
        kind = NT_INPUT_EV_CONTACT_MOVE;
    } else if (strcmp(a->valuestring, "up") == 0) {
        kind = NT_INPUT_EV_CONTACT_UP;
    } else {
        return nt_devapi_fail(err, "input.pointer: action must be 'down', 'move' or 'up'");
    }
    const cJSON *idj = cJSON_GetObjectItemCaseSensitive(params, "id");
    uint32_t id;
    if (!nt_devapi_parse_u32_param_exact(idj, UINT32_MAX, err, "input.pointer: id must be an integer in [0, 4294967295]", &id)) {
        return false;
    }
    float x = 0.0F;
    float y = 0.0F;
    if (kind != NT_INPUT_EV_CONTACT_UP) {
        const cJSON *xj = cJSON_GetObjectItemCaseSensitive(params, "x");
        const cJSON *yj = cJSON_GetObjectItemCaseSensitive(params, "y");
        if (!nt_devapi_parse_f32_param(xj, err, "input.pointer: x must be a finite number for down/move", &x) ||
            !nt_devapi_parse_f32_param(yj, err, "input.pointer: y must be a finite number for down/move", &y)) {
            return false;
        }
        y = flip_y_up_to_device(y);
    }
    uint8_t type;
    if (!contact_type_from_name(cJSON_GetObjectItemCaseSensitive(params, "type"), &type)) {
        return nt_devapi_fail(err, "input.pointer: type must be 'touch' or 'pen'");
    }
    uint8_t buttons = 1; /* a touching contact is pressed */
    const cJSON *bj = cJSON_GetObjectItemCaseSensitive(params, "buttons");
    if (bj != NULL) {
        if (!parse_button_mask(bj, "input.pointer: buttons must be an integer mask in [0, 7]", &buttons, err)) {
            return false;
        }
    }
    if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "input.pointer: inject schedule overflow");
    }
    nt_devapi_input_sched(contact_ev(kind, id, x, y, type, buttons), 0);
    devapi_add_number(result, "queued", 1.0);
    return true;
}

/* sugar = pointer move on the mouse. */
static bool cmd_input_move(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *xj = cJSON_GetObjectItemCaseSensitive(params, "x");
    const cJSON *yj = cJSON_GetObjectItemCaseSensitive(params, "y");
    float x;
    float y;
    if (!nt_devapi_parse_f32_param(xj, err, "input.move: x must be a finite number", &x) || !nt_devapi_parse_f32_param(yj, err, "input.move: y must be a finite number", &y)) {
        return false;
    }
    y = flip_y_up_to_device(y);
    if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "input.move: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = x, .y = y, .buttons = 0}}, 0);
    devapi_add_number(result, "queued", 1.0);
    return true;
}

/* press@0 + release@hold on the mouse; hold default 1 (1-frame click), 0 = same-frame. The mouse stays, like the real one. */
static bool cmd_input_click(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *xj = cJSON_GetObjectItemCaseSensitive(params, "x");
    const cJSON *yj = cJSON_GetObjectItemCaseSensitive(params, "y");
    float x;
    float y;
    if (!nt_devapi_parse_f32_param(xj, err, "input.click: x must be a finite number", &x) || !nt_devapi_parse_f32_param(yj, err, "input.click: y must be a finite number", &y)) {
        return false;
    }
    y = flip_y_up_to_device(y);
    uint8_t buttons = 1U; /* default left */
    const cJSON *bj = cJSON_GetObjectItemCaseSensitive(params, "button");
    if (bj != NULL) {
        if (!parse_button_mask(bj, "input.click: button must be an integer mask in [0, 7]", &buttons, err)) {
            return false;
        }
    }
    uint16_t hold = 1U; /* default: 1-frame-held click (down@0 + up@1) */
    const cJSON *hj = cJSON_GetObjectItemCaseSensitive(params, "hold");
    if (hj != NULL) {
        if (!nt_devapi_parse_u16_param_exact(hj, UINT16_MAX, err, "input.click: hold must be an integer in [0, 65535]", &hold)) {
            return false;
        }
    }
    if (!nt_devapi_input_sched_can_reserve(2U)) {
        return nt_devapi_fail(err, "input.click: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = x, .y = y, .buttons = buttons}}, 0);
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_BUTTONS, .mouse = {.buttons = 0}}, hold);
    devapi_add_number(result, "queued", 2.0);
    return true;
}

/* Without x/y the wheel applies at the mouse's apply-time position (no submit-time g_nt_input read). */
static bool cmd_input_wheel(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    /* dx/dy are notch deltas (content-scroll sign, see nt_pointer_t.wheel_dy), NOT spatial coords —
       the Y-up flip applies only to the positioned (x,y) below, never to the wheel delta. */
    float dx = 0.0F;
    float dy = 0.0F;
    const cJSON *dxj = cJSON_GetObjectItemCaseSensitive(params, "dx");
    const cJSON *dyj = cJSON_GetObjectItemCaseSensitive(params, "dy");
    if (dxj != NULL && !nt_devapi_parse_f32_param(dxj, err, "input.wheel: dx must be a finite number", &dx)) {
        return false;
    }
    if (dyj != NULL && !nt_devapi_parse_f32_param(dyj, err, "input.wheel: dy must be a finite number", &dy)) {
        return false;
    }
    const cJSON *xj = cJSON_GetObjectItemCaseSensitive(params, "x");
    const cJSON *yj = cJSON_GetObjectItemCaseSensitive(params, "y");
    if (xj != NULL || yj != NULL) {
        /* Positioned scroll: x AND y both required, both finite. */
        float x;
        float y;
        if (!nt_devapi_parse_f32_param(xj, err, "input.wheel: x must be a finite number", &x) || !nt_devapi_parse_f32_param(yj, err, "input.wheel: y must be a finite number", &y)) {
            return false;
        }
        y = flip_y_up_to_device(y); /* positioned scroll: Y-up in -> device Y-down for the MOVE entry. */
        if (!nt_devapi_input_sched_can_reserve(2U)) {
            return nt_devapi_fail(err, "input.wheel: inject schedule overflow");
        }
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = x, .y = y, .buttons = 0}}, 0);
    } else if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "input.wheel: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_WHEEL, .wheel = {dx, dy}}, 0);
    devapi_add_bool(result, "ok", true);
    return true;
}

/* sugar: down@0 + a move per point (each on its own frame_offset using frame_stride, default 1) + up.
   NO C interpolation — the bot supplies the path samples. No room for the whole gesture -> bad_params. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool cmd_input_gesture(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *idj = cJSON_GetObjectItemCaseSensitive(params, "id");
    uint32_t id;
    if (!nt_devapi_parse_u32_param_exact(idj, UINT32_MAX, err, "input.gesture: id must be an integer in [0, 4294967295]", &id)) {
        return false;
    }
    uint8_t type;
    if (!contact_type_from_name(cJSON_GetObjectItemCaseSensitive(params, "type"), &type)) {
        return nt_devapi_fail(err, "input.gesture: type must be 'touch' or 'pen'");
    }
    const cJSON *points = cJSON_GetObjectItemCaseSensitive(params, "points");
    if (!cJSON_IsArray(points)) {
        return nt_devapi_fail(err, "input.gesture: points must be an array of [x,y]");
    }
    int npoints = cJSON_GetArraySize(points);
    if (npoints < 1) {
        return nt_devapi_fail(err, "input.gesture: points must have at least one [x,y]");
    }
    uint16_t stride = 1;
    const cJSON *sj = cJSON_GetObjectItemCaseSensitive(params, "frame_stride");
    if (sj != NULL) {
        if (!nt_devapi_parse_u16_param_exact(sj, UINT16_MAX, err, "input.gesture: frame_stride must be an integer in [0, 65535]", &stride)) {
            return false;
        }
    }
    /* Validate every point up front (incl. finiteness) so a malformed point rejects the whole gesture
       before any enqueue — extraction below then trusts the values are finite. */
    const cJSON *p = NULL;
    cJSON_ArrayForEach(p, points) {
        if (!cJSON_IsArray(p) || cJSON_GetArraySize(p) != 2) {
            return nt_devapi_fail(err, "input.gesture: each point must be [x,y]");
        }
        float tmp;
        if (!nt_devapi_parse_f32_param(cJSON_GetArrayItem(p, 0), err, "input.gesture: point x must be a finite number", &tmp) ||
            !nt_devapi_parse_f32_param(cJSON_GetArrayItem(p, 1), err, "input.gesture: point y must be a finite number", &tmp)) {
            return false;
        }
    }
    /* Frame-offset arithmetic guard: (npoints-1)*stride must fit in the uint16 countdown.
       Compute in a wider type so the multiplication itself can't overflow int (untrusted npoints). */
    int64_t last_offset = (int64_t)(npoints - 1) * (int64_t)stride;
    if (last_offset > UINT16_MAX) {
        return nt_devapi_fail(err, "input.gesture: span (points*frame_stride) exceeds the frame-offset range");
    }
    /* DOWN + (npoints-1) moves + UP: DOWN@0 carries point[0], so moves cover points[1..n-1] only. */
    if (!nt_devapi_input_sched_can_reserve((uint32_t)npoints + 1U)) {
        return nt_devapi_fail(err, "input.gesture: inject schedule overflow");
    }
    /* down@0 carrying first point, a move per SUBSEQUENT point at its frame offset, up after the last. */
    const cJSON *first = cJSON_GetArrayItem(points, 0);
    float fx = (float)cJSON_GetArrayItem(first, 0)->valuedouble;
    float fy = flip_y_up_to_device((float)cJSON_GetArrayItem(first, 1)->valuedouble); /* each point's Y is Y-up. */
    nt_devapi_input_sched(contact_ev(NT_INPUT_EV_CONTACT_DOWN, id, fx, fy, type, 1U), 0);
    int idx = 0;
    cJSON_ArrayForEach(p, points) {
        if (idx == 0) {
            idx++;
            continue; /* DOWN already applied point[0] @0 -- skip the redundant same-frame MOVE. */
        }
        float mx = (float)cJSON_GetArrayItem(p, 0)->valuedouble;
        float my = flip_y_up_to_device((float)cJSON_GetArrayItem(p, 1)->valuedouble); /* Y-up point. */
        /* Compute the offset in int64 so the narrowing source is self-evidently within the
           already-validated [0, UINT16_MAX] span (idx <= npoints-1 => at <= last_offset). */
        uint16_t at = (uint16_t)((int64_t)idx * (int64_t)stride);
        nt_devapi_input_sched(contact_ev(NT_INPUT_EV_CONTACT_MOVE, id, mx, my, type, 1U), at);
        idx++;
    }
    nt_devapi_input_sched(contact_ev(NT_INPUT_EV_CONTACT_UP, id, 0.0F, 0.0F, type, 0), (uint16_t)last_offset);
    devapi_add_number(result, "queued", (double)npoints + 1.0);
    return true;
}

/* mouse-button mask {1,2,4} on the mouse. */
static bool cmd_input_button(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *bj = cJSON_GetObjectItemCaseSensitive(params, "buttons");
    uint8_t buttons;
    if (!parse_button_mask(bj, "input.button: buttons must be an integer mask in [0, 7]", &buttons, err)) {
        return false;
    }
    if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "input.button: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_BUTTONS, .mouse = {.buttons = buttons}}, 0);
    devapi_add_bool(result, "ok", true);
    return true;
}

static bool cmd_input_set_player_enabled(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *e = cJSON_GetObjectItemCaseSensitive(params, "enabled");
    if (!cJSON_IsBool(e)) {
        return nt_devapi_fail(err, "input.set_player_enabled: enabled must be a bool");
    }
    bool enabled = cJSON_IsTrue(e);
#if NT_INPUT_GAMEPAD_ENABLED
    if (nt_input_set_player_enabled(enabled) && enabled) {
        drop_scheduled_pads((1U << NT_INPUT_MAX_GAMEPADS) - 1U);
    }
#else
    nt_input_set_player_enabled(enabled);
#endif
    devapi_add_bool(result, "enabled", enabled);
    return true;
}

/* Decode UTF-8 -> codepoints (malformed/invalid scalar -> bad_params, never assert). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool cmd_input_text(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(params, "text");
    if (!cJSON_IsString(t) || t->valuestring == NULL) {
        return nt_devapi_fail(err, "input.text: text must be a string");
    }
    const unsigned char *s = (const unsigned char *)t->valuestring;
    /* Bounded by a frame's char cap: beyond it the reply's queued would overstate what the game can read. */
    uint32_t cps[NT_INPUT_CHAR_MAX];
    uint32_t n = 0;
    while (*s != 0) {
        uint32_t cp;
        uint32_t extra;
        unsigned char c = *s;
        if (c < 0x80U) {
            cp = c;
            extra = 0;
        } else if ((c & 0xE0U) == 0xC0U) {
            cp = c & 0x1FU;
            extra = 1;
        } else if ((c & 0xF0U) == 0xE0U) {
            cp = c & 0x0FU;
            extra = 2;
        } else if ((c & 0xF8U) == 0xF0U) {
            cp = c & 0x07U;
            extra = 3;
        } else {
            return nt_devapi_fail(err, "input.text: malformed UTF-8 lead byte");
        }
        s++;
        for (uint32_t i = 0; i < extra; i++) {
            if ((*s & 0xC0U) != 0x80U) {
                return nt_devapi_fail(err, "input.text: malformed UTF-8 continuation byte");
            }
            cp = (cp << 6U) | (*s & 0x3FU);
            s++;
        }
        /* Reject structurally-valid-but-invalid scalars: an overlong encoding (below the minimum
           for its byte-length), a UTF-16 surrogate, or a value above U+10FFFF. A real keyboard
           never produces these; reject untrusted input -> bad_params (never assert). */
        static const uint32_t k_min_cp[4] = {0x0U, 0x80U, 0x800U, 0x10000U};
        if (cp < k_min_cp[extra] || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
            return nt_devapi_fail(err, "input.text: invalid UTF-8");
        }
        if (n >= NT_INPUT_CHAR_MAX) {
            return nt_devapi_fail(err, "input.text: more than " NT_DEVAPI_STR(NT_INPUT_CHAR_MAX) " codepoints (one frame of text)");
        }
        cps[n] = cp;
        n++;
    }
    /* Empty text is valid UTF-8 -> a no-op queued:0 (the advertised {queued:number} contract
       represents 0), not a hard error mid-script. */
    if (n == 0) {
        devapi_add_number(result, "queued", 0.0);
        return true;
    }
    if (!nt_devapi_input_sched_can_reserve(n)) {
        return nt_devapi_fail(err, "input.text: inject schedule overflow");
    }
    uint32_t due = 0; /* text already scheduled for the same frame: the cap is per frame */
    for (uint32_t i = 0; i < s_sched_count; i++) {
        due += (s_sched[i].ev.kind == NT_INPUT_EV_CHAR && s_sched[i].frames_remaining == 0) ? 1U : 0U;
    }
    if (due + n > NT_INPUT_CHAR_MAX) {
        return nt_devapi_fail(err, "input.text: the next frame already holds text; at most " NT_DEVAPI_STR(NT_INPUT_CHAR_MAX) " codepoints per frame");
    }
    for (uint32_t i = 0; i < n; i++) {
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_CHAR, .cp = cps[i]}, 0);
    }
    devapi_add_number(result, "queued", (double)n);
    return true;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool cmd_input_state(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *k = cJSON_GetObjectItemCaseSensitive(params, "key");
    if (k != NULL) {
        if (!cJSON_IsString(k) || k->valuestring == NULL) {
            return nt_devapi_fail(err, "input.state: key must be a string");
        }
        nt_key_t key;
        if (!nt_input_key_from_name(k->valuestring, &key)) {
            return nt_devapi_fail(err, "input.state: unknown key name");
        }
        seen_refresh();
        devapi_add_bool(result, "down", s_seen.key_down[key]);
        devapi_add_bool(result, "pressed", s_seen.key_pressed[key]);
        devapi_add_bool(result, "released", s_seen.key_released[key]);
    }
    const cJSON *pt = cJSON_GetObjectItemCaseSensitive(params, "text");
    if (pt != NULL) {
        if (!cJSON_IsBool(pt)) {
            return nt_devapi_fail(err, "input.state: text must be a bool");
        }
        if (cJSON_IsTrue(pt)) {
            cJSON *cps = cJSON_AddArrayToObject(result, "codepoints");
            NT_ASSERT(cps != NULL); /* OOM traps fail-early (matches devapi_add_*). */
            seen_refresh();
            for (uint32_t i = 0; i < s_seen.char_count; i++) {
                cJSON *num = cJSON_CreateNumber((double)s_seen.chars[i]);
                NT_ASSERT(num != NULL);
                cJSON_bool added = cJSON_AddItemToArray(cps, num);
                NT_ASSERT(added);
                (void)added;
            }
        }
    }
    return true;
}
// #endregion

static const nt_devapi_command k_input_cmds[] = {
    {
        .method = "input.key",
        .summary = "inject a key edge (down default true) OR a tap (hold frames -> down@0 + up@hold)",
        .params_shape = "{key:string, down?:bool, hold?:number}",
        .result_shape = "{ok:bool}",
        .fn = cmd_input_key,
    },
    {
        .method = "input.pointer",
        .summary =
            "a touch/pen contact: action down/move/up on a given id (default touch; the mouse has its own commands); x/y are Y-up (origin bottom-left), framebuffer px — same convention as ui.*",
        .params_shape = "{action:string, id:number, x?:number, y?:number, type?:string, buttons?:number}, origin:bottom-left, y_axis:up, space:framebuffer-px",
        .result_shape = "{queued:number}",
        .fn = cmd_input_pointer,
    },
    {
        .method = "input.move",
        .summary = "sugar: pointer move on the mouse; x/y are Y-up (origin bottom-left), framebuffer px",
        .params_shape = "{x:number, y:number}, origin:bottom-left, y_axis:up, space:framebuffer-px",
        .result_shape = "{queued:number}",
        .fn = cmd_input_move,
    },
    {
        .method = "input.click",
        .summary = "sugar: mouse move with the button mask @0 + mask 0 @hold (2 entries; the mouse stays); hold default 1 frame, 0 = same-frame; x/y are Y-up (origin bottom-left), framebuffer px",
        .params_shape = "{x:number, y:number, button?:number, hold?:number}, origin:bottom-left, y_axis:up, space:framebuffer-px",
        .result_shape = "{queued:number}",
        .fn = cmd_input_click,
    },
    {
        .method = "input.wheel",
        .summary = "scroll the mouse (notches); with x/y scrolls AT (x,y), else at its apply-time position (mouse not over the window -> no-op); x/y are Y-up (origin bottom-left), framebuffer px; "
                   "dx/dy are notch deltas (not coords)",
        .params_shape = "{dx?:number, dy?:number, x?:number, y?:number}, origin:bottom-left, y_axis:up, space:framebuffer-px",
        .result_shape = "{ok:bool}",
        .fn = cmd_input_wheel,
    },
    {
        .method = "input.gesture",
        .summary = "sugar: down@0 + a move per point (frame_stride apart) + up; NO interpolation; each point's x/y is Y-up (origin bottom-left), framebuffer px",
        .params_shape = "{id:number, type?:string, points:[[x,y]], frame_stride?:number}, origin:bottom-left, y_axis:up, space:framebuffer-px",
        .result_shape = "{queued:number}",
        .fn = cmd_input_gesture,
    },
    {
        .method = "input.button",
        .summary = "set the mouse-button mask {1,2,4} at the mouse's position when applied (no mouse over the window -> no-op)",
        .params_shape = "{buttons:number}",
        .result_shape = "{ok:bool}",
        .fn = cmd_input_button,
    },
    {
        .method = "input.set_player_enabled",
        .summary = "toggle the player-input gate (false suppresses the real device; inject still flows; a client reset re-enables it)",
        .params_shape = "{enabled:bool}",
        .result_shape = "{enabled:bool}",
        .fn = cmd_input_set_player_enabled,
    },
    {
        .method = "input.text",
        .summary =
            "decode a UTF-8 string -> codepoints and enqueue them as typed text (at most " NT_DEVAPI_STR(NT_INPUT_CHAR_MAX) " per frame, all commands together; released on the next sim-advance)",
        .params_shape = "{text:string}",
        .result_shape = "{queued:number}",
        .fn = cmd_input_text,
    },
    {
        .method = "input.state",
        .summary = "IMMEDIATE read of the last sim-advancing poll: key down/edges and the text it published (an inject shows after the next sim-advance)",
        .params_shape = "{key?:string, text?:bool}",
        .result_shape = "{down?:bool, pressed?:bool, released?:bool, codepoints?:[number]}",
        .fn = cmd_input_state,
    },
};

void nt_devapi_register_input(void) {
    nt_devapi_input_reset();
    s_last_frame = g_nt_app.frame;
    s_seen_stale = true;
    /* The only core coupling point: core/net call these generic hooks, never the group symbols. */
    nt_devapi_set_tick(nt_devapi_input_update);
    nt_devapi_register_reset(nt_devapi_input_reset);
    nt_devapi_register(k_input_cmds, NT_COUNTOF(k_input_cmds), NULL);
}
