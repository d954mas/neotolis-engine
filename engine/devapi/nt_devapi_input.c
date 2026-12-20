#include <string.h>

#include "app/nt_app.h" /* g_nt_app.frame — the advance clock the schedule ticks on. */
#include "core/nt_assert.h"
#include "devapi/nt_devapi_input_internal.h"
#include "devapi/nt_devapi_internal.h"
#include "input/nt_input_feed.h"

/* Veneer over the core inject API: range-check bot input -> bad_params, never assert. */

// #region devapi input schedule
/* Schedule lives in devapi, not nt_input: only the devtool legitimately knows g_nt_app.frame. */

#if NT_INPUT_MAX_GAMEPADS
typedef enum {
    PAD_OP_CONNECT = 0,
    PAD_OP_DISCONNECT,
    PAD_OP_BUTTON,
    PAD_OP_AXIS,
} pad_op_kind_t;

typedef struct {
    uint8_t op;      /* pad_op_kind_t */
    uint8_t slot;    /* 0..NT_INPUT_MAX_GAMEPADS-1 */
    uint8_t control; /* nt_gamepad_button_t or nt_gamepad_axis_t */
    bool down;
    float value;
} pad_sched_op_t;

typedef struct {
    nt_gamepad_report_t report;
    uint16_t vid;
    uint16_t pid;
    bool active; /* accepts button/axis/disconnect commands (false once disconnect is queued) */
} bot_pad_shadow_t;

static bot_pad_shadow_t s_bot_pads[NT_INPUT_MAX_GAMEPADS];
#endif

typedef struct {
    uint16_t frames_remaining; /* sim-advance countdown; 0 = release on the next advancing tick */
#if NT_INPUT_MAX_GAMEPADS
    bool is_pad;
    union {
        nt_input_event_t ev;
        pad_sched_op_t pad;
    };
#else
    nt_input_event_t ev;
#endif
} sched_entry_t;

static sched_entry_t s_sched[NT_DEVAPI_INPUT_SCHED_MAX];
static uint32_t s_sched_count;

bool nt_devapi_input_sched_can_reserve(uint32_t n) { return n <= NT_DEVAPI_INPUT_SCHED_MAX - s_sched_count; }

void nt_devapi_input_sched(nt_input_event_t ev, uint16_t at_frame) {
    NT_ASSERT(nt_devapi_input_sched_can_reserve(1));
    s_sched[s_sched_count++] = (sched_entry_t){.frames_remaining = at_frame, .ev = ev};
}

/* A bot contact presses at full pressure. */
static nt_input_event_t contact_ev(nt_input_event_kind_t kind, uint32_t id, float x, float y, uint8_t type, uint8_t buttons) {
    return (nt_input_event_t){.kind = (uint8_t)kind, .contact = {id, x, y, 1.0F, type, buttons}};
}

#if NT_INPUT_MAX_GAMEPADS
static void sched_pad_op(pad_sched_op_t op, uint16_t at_frame) {
    NT_ASSERT(nt_devapi_input_sched_can_reserve(1));
    s_sched[s_sched_count++] = (sched_entry_t){.frames_remaining = at_frame, .is_pad = true, .pad = op};
}

static void drop_scheduled_pads(uint32_t slot_mask) {
    uint32_t out = 0;
    for (uint32_t i = 0; i < s_sched_count; i++) {
        if (s_sched[i].is_pad && (slot_mask & (1U << s_sched[i].pad.slot)) != 0U) {
            continue;
        }
        s_sched[out++] = s_sched[i];
    }
    s_sched_count = out;
}

static void revoke_all_bot_pads(void) {
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        nt_input_gamepad_bot_disconnect(i);
        s_bot_pads[i] = (bot_pad_shadow_t){0};
    }
    drop_scheduled_pads(UINT32_MAX);
}

/* Returns false only when a takeover CONNECT staged an outgoing physical disconnect and must retry
   on the next advancing tick. */
static bool apply_pad_op(const pad_sched_op_t *op) {
    bot_pad_shadow_t *shadow = &s_bot_pads[op->slot];
    switch ((pad_op_kind_t)op->op) {
    case PAD_OP_CONNECT:
        return nt_input_gamepad_bot_feed(op->slot, shadow->vid, shadow->pid, &shadow->report);
    case PAD_OP_DISCONNECT:
        nt_input_gamepad_bot_disconnect(op->slot);
        *shadow = (bot_pad_shadow_t){0};
        return true;
    case PAD_OP_BUTTON: {
        const uint16_t bit = NT_GAMEPAD_BIT(op->control);
        shadow->report.down = op->down ? (uint16_t)(shadow->report.down | bit) : (uint16_t)(shadow->report.down & ~bit);
        break;
    }
    case PAD_OP_AXIS:
        shadow->report.axes[op->control] = op->value;
        break;
    }
    const bool applied = nt_input_gamepad_bot_feed(op->slot, shadow->vid, shadow->pid, &shadow->report);
    NT_ASSERT(applied);
    (void)applied;
    return true;
}
#endif

/* Release due entries in enqueue order (preserves bot event ordering); survivors decrement + compact. */
static void sched_tick(void) {
#if NT_INPUT_MAX_GAMEPADS
    uint32_t retired = 0;
    uint32_t deferred = 0;
#endif
    uint32_t out = 0;
    for (uint32_t i = 0; i < s_sched_count; i++) {
#if NT_INPUT_MAX_GAMEPADS
        const uint32_t bit = s_sched[i].is_pad ? 1U << s_sched[i].pad.slot : 0U;
        if ((deferred & bit) != 0U) {
            s_sched[out++] = s_sched[i]; /* takeover waits without consuming hold time */
            continue;
        }
#endif
        if (s_sched[i].frames_remaining != 0) {
            s_sched[i].frames_remaining--;
            s_sched[out++] = s_sched[i];
            continue;
        }
#if NT_INPUT_MAX_GAMEPADS
        if (s_sched[i].is_pad) {
            if (!apply_pad_op(&s_sched[i].pad)) {
                deferred |= bit;
                s_sched[out++] = s_sched[i];
            } else if (s_sched[i].pad.op == PAD_OP_DISCONNECT) {
                retired |= bit;
            }
            continue;
        }
#endif
        nt_input_inject(s_sched[i].ev);
    }
    s_sched_count = out;
#if NT_INPUT_MAX_GAMEPADS
    if (retired != 0U) {
        drop_scheduled_pads(retired); /* also drop surviving holds queued before the disconnect */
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

/* Client reset: drop the schedule, revoke virtual pads and re-enable the gate (no game sets it, so a
   bot that leaves gated never locks the player out). No clock re-seed: a native reset runs mid-tick,
   after frame++. */
static void nt_devapi_input_reset(void) {
    s_sched_count = 0;
#if NT_INPUT_MAX_GAMEPADS
    revoke_all_bot_pads();
#endif
    nt_input_set_player_enabled(true);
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

#if NT_INPUT_MAX_GAMEPADS
static const char *const k_gamepad_button_names[NT_GAMEPAD_BUTTON_COUNT] = {
    [NT_GAMEPAD_BTN_SOUTH] = "south",
    [NT_GAMEPAD_BTN_EAST] = "east",
    [NT_GAMEPAD_BTN_WEST] = "west",
    [NT_GAMEPAD_BTN_NORTH] = "north",
    [NT_GAMEPAD_BTN_LEFT_SHOULDER] = "left_shoulder",
    [NT_GAMEPAD_BTN_RIGHT_SHOULDER] = "right_shoulder",
    [NT_GAMEPAD_BTN_BACK] = "back",
    [NT_GAMEPAD_BTN_START] = "start",
    [NT_GAMEPAD_BTN_LEFT_STICK] = "left_stick",
    [NT_GAMEPAD_BTN_RIGHT_STICK] = "right_stick",
    [NT_GAMEPAD_BTN_DPAD_UP] = "dpad_up",
    [NT_GAMEPAD_BTN_DPAD_DOWN] = "dpad_down",
    [NT_GAMEPAD_BTN_DPAD_LEFT] = "dpad_left",
    [NT_GAMEPAD_BTN_DPAD_RIGHT] = "dpad_right",
};

static const char *const k_gamepad_axis_names[NT_GAMEPAD_AXIS_COUNT] = {
    [NT_GAMEPAD_LEFT_X] = "left_x",
    [NT_GAMEPAD_LEFT_Y] = "left_y",
    [NT_GAMEPAD_RIGHT_X] = "right_x",
    [NT_GAMEPAD_RIGHT_Y] = "right_y",
    [NT_GAMEPAD_LEFT_TRIGGER] = "left_trigger",
    [NT_GAMEPAD_RIGHT_TRIGGER] = "right_trigger",
};

static bool gamepad_button_from_name(const char *name, nt_gamepad_button_t *out) {
    for (int i = 0; i < NT_GAMEPAD_BUTTON_COUNT; i++) {
        NT_ASSERT(k_gamepad_button_names[i] != NULL);
        if (strcmp(name, k_gamepad_button_names[i]) == 0) {
            *out = (nt_gamepad_button_t)i;
            return true;
        }
    }
    return false;
}

static bool gamepad_axis_from_name(const char *name, nt_gamepad_axis_t *out) {
    for (int i = 0; i < NT_GAMEPAD_AXIS_COUNT; i++) {
        NT_ASSERT(k_gamepad_axis_names[i] != NULL);
        if (strcmp(name, k_gamepad_axis_names[i]) == 0) {
            *out = (nt_gamepad_axis_t)i;
            return true;
        }
    }
    return false;
}

/* DevAPI speaks Y-up for both stick Y axes; nt_input stores right/down positive. Canonicalize -0.0. */
static float translate_stick_y(nt_gamepad_axis_t axis, float value) {
    if (axis == NT_GAMEPAD_LEFT_Y || axis == NT_GAMEPAD_RIGHT_Y) {
        return value == 0.0F ? 0.0F : -value;
    }
    return value == 0.0F ? 0.0F : value;
}

static bool parse_gamepad_slot(const cJSON *node, const char *message, uint32_t *out, nt_devapi_error *err) {
    return nt_devapi_parse_u32_param_exact(node, (uint32_t)(NT_INPUT_MAX_GAMEPADS - 1), err, message, out);
}

static void add_button_mask_names(cJSON *obj, const char *key, uint16_t mask) {
    cJSON *arr = cJSON_AddArrayToObject(obj, key);
    NT_ASSERT(arr != NULL);
    for (unsigned b = 0; b < NT_GAMEPAD_BUTTON_COUNT; ++b) {
        if ((mask & NT_GAMEPAD_BIT(b)) == 0U) {
            continue;
        }
        cJSON *str = cJSON_CreateString(k_gamepad_button_names[b]);
        bool added = str != NULL && cJSON_AddItemToArray(arr, str);
        NT_ASSERT(added);
        (void)added;
    }
}

static cJSON *build_gamepad_state_object(unsigned slot, const nt_gamepad_t *pad) {
    cJSON *obj = cJSON_CreateObject();
    NT_ASSERT(obj != NULL);
    devapi_add_number(obj, "slot", (double)slot);
    devapi_add_bool(obj, "connected", pad->connected);
    devapi_add_number(obj, "vid", (double)pad->vid);
    devapi_add_number(obj, "pid", (double)pad->pid);
    add_button_mask_names(obj, "down", pad->down);
    add_button_mask_names(obj, "pressed", pad->pressed);
    add_button_mask_names(obj, "released", pad->released);
    cJSON *axes = cJSON_AddObjectToObject(obj, "axes");
    NT_ASSERT(axes != NULL);
    for (unsigned a = 0; a < NT_GAMEPAD_AXIS_COUNT; ++a) {
        devapi_add_number(axes, k_gamepad_axis_names[a], (double)translate_stick_y((nt_gamepad_axis_t)a, pad->axes[a]));
    }
    return obj;
}
#endif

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

// #region mouse actions
_Static_assert(NT_DEVAPI_INPUT_DRAG_FRAMES_MAX + 2 <= NT_DEVAPI_INPUT_SCHED_MAX, "drag frames+2 must fit the input scheduler");
_Static_assert(NT_DEVAPI_INPUT_DRAG_FRAMES_MAX <= UINT16_MAX, "drag frames are a uint16 frame offset");
#define DRAG_FRAMES_RANGE "[1, " NT_DEVAPI_STR(NT_DEVAPI_INPUT_DRAG_FRAMES_MAX) "]"

bool nt_devapi_input_mouse_move(float x, float y, cJSON *result, nt_devapi_error *err) {
    if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "move: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = x, .y = y, .buttons = 0}}, 0);
    devapi_add_number(result, "queued", 1.0);
    return true;
}

/* press@0 + release@hold; hold default 1 (1-frame click), 0 = same-frame. The mouse stays, like the real one. */
bool nt_devapi_input_mouse_click(const cJSON *params, float x, float y, cJSON *result, nt_devapi_error *err) {
    uint8_t buttons = 1U; /* default left */
    const cJSON *bj = cJSON_GetObjectItemCaseSensitive(params, "button");
    if (bj != NULL && !parse_button_mask(bj, "click: button must be an integer mask in [0, 7]", &buttons, err)) {
        return false;
    }
    uint16_t hold = 1U;
    const cJSON *hj = cJSON_GetObjectItemCaseSensitive(params, "hold");
    if (hj != NULL && !nt_devapi_parse_u16_param_exact(hj, UINT16_MAX, err, "click: hold must be an integer in [0, 65535]", &hold)) {
        return false;
    }
    if (!nt_devapi_input_sched_can_reserve(2U)) {
        return nt_devapi_fail(err, "click: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = x, .y = y, .buttons = buttons}}, 0);
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_BUTTONS, .mouse = {.buttons = 0}}, hold);
    devapi_add_number(result, "queued", 2.0);
    return true;
}

/* dx/dy are notch deltas (content-scroll sign, see nt_pointer_t.wheel_dy), not coords. Without `at` the mouse
   may not be over the window at apply time: then the wheel is a no-op. */
bool nt_devapi_input_mouse_wheel(const cJSON *params, const float *at, cJSON *result, nt_devapi_error *err) {
    float dx = 0.0F;
    float dy = 0.0F;
    const cJSON *dxj = cJSON_GetObjectItemCaseSensitive(params, "dx");
    const cJSON *dyj = cJSON_GetObjectItemCaseSensitive(params, "dy");
    if (dxj != NULL && !nt_devapi_parse_f32_param(dxj, err, "wheel: dx must be a finite number", &dx)) {
        return false;
    }
    if (dyj != NULL && !nt_devapi_parse_f32_param(dyj, err, "wheel: dy must be a finite number", &dy)) {
        return false;
    }
    const uint32_t count = at != NULL ? 2U : 1U;
    if (!nt_devapi_input_sched_can_reserve(count)) {
        return nt_devapi_fail(err, "wheel: inject schedule overflow");
    }
    if (at != NULL) {
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = at[0], .y = at[1], .buttons = 0}}, 0);
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_WHEEL, .wheel = {dx, dy}}, 0);
    devapi_add_number(result, "queued", (double)count);
    return true;
}

/* press@from + `frames` interpolated moves, one per frame, the last exactly on `to` + release@frames. frames >= 1:
   the release lands at the mouse's position, so with no move it would land back at `from`. */
bool nt_devapi_input_mouse_drag(const cJSON *params, float fx, float fy, float tx, float ty, cJSON *result, nt_devapi_error *err) {
    const char *bad_frames = "drag: frames must be an integer in " DRAG_FRAMES_RANGE;
    uint16_t frames = 8U;
    const cJSON *frj = cJSON_GetObjectItemCaseSensitive(params, "frames");
    if (frj != NULL && !nt_devapi_parse_u16_param_exact(frj, NT_DEVAPI_INPUT_DRAG_FRAMES_MAX, err, bad_frames, &frames)) {
        return false;
    }
    if (frames == 0U) {
        return nt_devapi_fail(err, bad_frames);
    }
    const uint32_t total = (uint32_t)frames + 2U;
    if (!nt_devapi_input_sched_can_reserve(total)) {
        return nt_devapi_fail(err, "drag: inject schedule overflow");
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = fx, .y = fy, .buttons = 1U}}, 0);
    for (uint32_t i = 1; i <= frames; i++) { /* uint32: the cap may be -D'd up to UINT16_MAX */
        /* In double: to - from cannot overflow and keeps its precision. */
        double t = (double)i / (double)frames;
        float mx = i == frames ? tx : (float)((double)fx + (((double)tx - (double)fx) * t));
        float my = i == frames ? ty : (float)((double)fy + (((double)ty - (double)fy) * t));
        nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_MOVE, .mouse = {.x = mx, .y = my, .buttons = 1U}}, (uint16_t)i);
    }
    nt_devapi_input_sched((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_BUTTONS, .mouse = {.buttons = 0}}, frames);
    devapi_add_number(result, "queued", (double)total);
    return true;
}
// #endregion

/* A device point given as fields x and y, both finite. */
static bool parse_xy(const cJSON *params, const char *message, float *x, float *y, nt_devapi_error *err) {
    return nt_devapi_parse_f32_param(cJSON_GetObjectItemCaseSensitive(params, "x"), err, message, x) && nt_devapi_parse_f32_param(cJSON_GetObjectItemCaseSensitive(params, "y"), err, message, y);
}

/* A device point given as [x,y], both finite. */
static bool parse_point(const cJSON *p, const char *message, float out[2], nt_devapi_error *err) {
    if (!cJSON_IsArray(p) || cJSON_GetArraySize(p) != 2) {
        return nt_devapi_fail(err, message);
    }
    return nt_devapi_parse_f32_param(cJSON_GetArrayItem(p, 0), err, message, &out[0]) && nt_devapi_parse_f32_param(cJSON_GetArrayItem(p, 1), err, message, &out[1]);
}

static bool cmd_input_move(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    float x;
    float y;
    return parse_xy(params, "input.move: x and y must be finite numbers", &x, &y, err) && nt_devapi_input_mouse_move(x, y, result, err);
}

static bool cmd_input_click(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    float x;
    float y;
    return parse_xy(params, "input.click: x and y must be finite numbers", &x, &y, err) && nt_devapi_input_mouse_click(params, x, y, result, err);
}

static bool cmd_input_wheel(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    if (cJSON_GetObjectItemCaseSensitive(params, "x") == NULL && cJSON_GetObjectItemCaseSensitive(params, "y") == NULL) {
        return nt_devapi_input_mouse_wheel(params, NULL, result, err);
    }
    float at[2];
    return parse_xy(params, "input.wheel: x and y must be finite numbers", &at[0], &at[1], err) && nt_devapi_input_mouse_wheel(params, at, result, err);
}

static bool cmd_input_drag(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    float from[2];
    float to[2];
    const char *bad = "input.drag: from and to must be [x,y] of finite numbers";
    return parse_point(cJSON_GetObjectItemCaseSensitive(params, "from"), bad, from, err) && parse_point(cJSON_GetObjectItemCaseSensitive(params, "to"), bad, to, err) &&
           nt_devapi_input_mouse_drag(params, from[0], from[1], to[0], to[1], result, err);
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
        float tmp[2];
        if (!parse_point(p, "input.gesture: each point must be [x,y] of finite numbers", tmp, err)) {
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
    float fy = (float)cJSON_GetArrayItem(first, 1)->valuedouble;
    nt_devapi_input_sched(contact_ev(NT_INPUT_EV_CONTACT_DOWN, id, fx, fy, type, 1U), 0);
    int idx = 0;
    cJSON_ArrayForEach(p, points) {
        if (idx == 0) {
            idx++;
            continue; /* DOWN already applied point[0] @0 -- skip the redundant same-frame MOVE. */
        }
        float mx = (float)cJSON_GetArrayItem(p, 0)->valuedouble;
        float my = (float)cJSON_GetArrayItem(p, 1)->valuedouble;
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
#if NT_INPUT_MAX_GAMEPADS
    if (enabled && !nt_input_player_enabled()) {
        revoke_all_bot_pads(); /* closed -> open: revoke bots and drop pad schedule (keep key/mouse) */
    }
#endif
    nt_input_set_player_enabled(enabled);
    devapi_add_bool(result, "enabled", enabled);
    return true;
}

#if NT_INPUT_MAX_GAMEPADS
static bool cmd_input_gamepad(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    uint32_t slot = 0;
    if (!parse_gamepad_slot(cJSON_GetObjectItemCaseSensitive(params, "slot"), "input.gamepad: slot must be an integer in [0, " NT_DEVAPI_STR(NT_INPUT_MAX_GAMEPADS) ")", &slot, err)) {
        return false;
    }
    const cJSON *cj = cJSON_GetObjectItemCaseSensitive(params, "connected");
    if (!cJSON_IsBool(cj)) {
        return nt_devapi_fail(err, "input.gamepad: connected must be a bool");
    }
    const bool connected = cJSON_IsTrue(cj);
    const cJSON *vidj = cJSON_GetObjectItemCaseSensitive(params, "vid");
    const cJSON *pidj = cJSON_GetObjectItemCaseSensitive(params, "pid");
    if (!connected) {
        if (vidj != NULL || pidj != NULL) {
            return nt_devapi_fail(err, "input.gamepad: vid/pid are only valid when connected is true");
        }
        if (!s_bot_pads[slot].active) {
            return nt_devapi_fail(err, "input.gamepad: slot has no connected virtual gamepad");
        }
        if (!nt_devapi_input_sched_can_reserve(1U)) {
            return nt_devapi_fail(err, "input.gamepad: inject schedule overflow");
        }
        s_bot_pads[slot].active = false;
        sched_pad_op((pad_sched_op_t){.op = PAD_OP_DISCONNECT, .slot = (uint8_t)slot}, 0);
        devapi_add_bool(result, "ok", true);
        return true;
    }
    uint16_t vid = 0;
    uint16_t pid = 0;
    if (vidj != NULL && !nt_devapi_parse_u16_param_exact(vidj, UINT16_MAX, err, "input.gamepad: vid must be an integer in [0, 65535]", &vid)) {
        return false;
    }
    if (pidj != NULL && !nt_devapi_parse_u16_param_exact(pidj, UINT16_MAX, err, "input.gamepad: pid must be an integer in [0, 65535]", &pid)) {
        return false;
    }
    if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "input.gamepad: inject schedule overflow");
    }
    if (!nt_input_gamepad_bot_reserve(slot)) {
        return nt_devapi_fail(err, "input.gamepad: slot is unavailable (occupied, retiring, or already bot-owned)");
    }
    s_bot_pads[slot] = (bot_pad_shadow_t){.vid = vid, .pid = pid, .active = true};
    sched_pad_op((pad_sched_op_t){.op = PAD_OP_CONNECT, .slot = (uint8_t)slot}, 0);
    devapi_add_bool(result, "ok", true);
    return true;
}

static bool cmd_input_gamepad_button(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    uint32_t slot = 0;
    if (!parse_gamepad_slot(cJSON_GetObjectItemCaseSensitive(params, "slot"), "input.gamepad_button: slot must be an integer in [0, " NT_DEVAPI_STR(NT_INPUT_MAX_GAMEPADS) ")", &slot, err)) {
        return false;
    }
    const cJSON *bj = cJSON_GetObjectItemCaseSensitive(params, "button");
    if (!cJSON_IsString(bj) || bj->valuestring == NULL) {
        return nt_devapi_fail(err, "input.gamepad_button: button must be a string");
    }
    nt_gamepad_button_t btn;
    if (!gamepad_button_from_name(bj->valuestring, &btn)) {
        return nt_devapi_fail(err, "input.gamepad_button: unknown button name");
    }
    const cJSON *dj = cJSON_GetObjectItemCaseSensitive(params, "down");
    const cJSON *hj = cJSON_GetObjectItemCaseSensitive(params, "hold");
    if (dj != NULL && hj != NULL) {
        return nt_devapi_fail(err, "input.gamepad_button: down and hold are mutually exclusive");
    }
    bool down = true;
    uint16_t hold = 0;
    if (hj != NULL) {
        if (!nt_devapi_parse_u16_param_exact(hj, UINT16_MAX, err, "input.gamepad_button: hold must be an integer in [0, 65535]", &hold)) {
            return false;
        }
    } else if (dj != NULL) {
        if (!cJSON_IsBool(dj)) {
            return nt_devapi_fail(err, "input.gamepad_button: down must be a bool");
        }
        down = cJSON_IsTrue(dj);
    }
    if (!s_bot_pads[slot].active) {
        return nt_devapi_fail(err, "input.gamepad_button: slot has no connected virtual gamepad");
    }
    const uint32_t need = hj != NULL ? 2U : 1U;
    if (!nt_devapi_input_sched_can_reserve(need)) {
        return nt_devapi_fail(err, "input.gamepad_button: inject schedule overflow");
    }
    if (hj != NULL) {
        sched_pad_op((pad_sched_op_t){.op = PAD_OP_BUTTON, .slot = (uint8_t)slot, .control = (uint8_t)btn, .down = true}, 0);
        sched_pad_op((pad_sched_op_t){.op = PAD_OP_BUTTON, .slot = (uint8_t)slot, .control = (uint8_t)btn, .down = false}, hold);
    } else {
        sched_pad_op((pad_sched_op_t){.op = PAD_OP_BUTTON, .slot = (uint8_t)slot, .control = (uint8_t)btn, .down = down}, 0);
    }
    devapi_add_bool(result, "ok", true);
    return true;
}

static bool cmd_input_gamepad_axis(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    uint32_t slot = 0;
    if (!parse_gamepad_slot(cJSON_GetObjectItemCaseSensitive(params, "slot"), "input.gamepad_axis: slot must be an integer in [0, " NT_DEVAPI_STR(NT_INPUT_MAX_GAMEPADS) ")", &slot, err)) {
        return false;
    }
    const cJSON *aj = cJSON_GetObjectItemCaseSensitive(params, "axis");
    if (!cJSON_IsString(aj) || aj->valuestring == NULL) {
        return nt_devapi_fail(err, "input.gamepad_axis: axis must be a string");
    }
    nt_gamepad_axis_t axis;
    if (!gamepad_axis_from_name(aj->valuestring, &axis)) {
        return nt_devapi_fail(err, "input.gamepad_axis: unknown axis name");
    }
    const cJSON *vj = cJSON_GetObjectItemCaseSensitive(params, "value");
    float value = 0.0F;
    if (!nt_devapi_parse_f32_param(vj, err, "input.gamepad_axis: value must be a finite number", &value)) {
        return false;
    }
    const double lo = axis < NT_GAMEPAD_LEFT_TRIGGER ? -1.0 : 0.0;
    if (vj->valuedouble < lo || vj->valuedouble > 1.0) {
        return nt_devapi_fail(err, axis < NT_GAMEPAD_LEFT_TRIGGER ? "input.gamepad_axis: stick value must be in [-1, 1]" : "input.gamepad_axis: trigger value must be in [0, 1]");
    }
    if (!s_bot_pads[slot].active) {
        return nt_devapi_fail(err, "input.gamepad_axis: slot has no connected virtual gamepad");
    }
    if (!nt_devapi_input_sched_can_reserve(1U)) {
        return nt_devapi_fail(err, "input.gamepad_axis: inject schedule overflow");
    }
    sched_pad_op(
        (pad_sched_op_t){
            .op = PAD_OP_AXIS,
            .slot = (uint8_t)slot,
            .control = (uint8_t)axis,
            .value = translate_stick_y(axis, value),
        },
        0);
    devapi_add_bool(result, "ok", true);
    return true;
}
#endif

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
#if NT_INPUT_MAX_GAMEPADS
        if (s_sched[i].is_pad) {
            continue;
        }
#endif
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
#if NT_INPUT_MAX_GAMEPADS
    const cJSON *gp = cJSON_GetObjectItemCaseSensitive(params, "gamepad");
    if (gp != NULL) {
        uint32_t slot = 0;
        if (!parse_gamepad_slot(gp, "input.state: gamepad must be an integer slot in [0, " NT_DEVAPI_STR(NT_INPUT_MAX_GAMEPADS) ")", &slot, err)) {
            return false;
        }
        seen_refresh();
        cJSON *pad_item = build_gamepad_state_object(slot, &s_seen.gamepads[slot]);
        cJSON_bool added = cJSON_AddItemToObject(result, "gamepad", pad_item);
        NT_ASSERT(added);
        (void)added;
    }
    const cJSON *gps = cJSON_GetObjectItemCaseSensitive(params, "gamepads");
    if (gps != NULL) {
        if (!cJSON_IsBool(gps)) {
            return nt_devapi_fail(err, "input.state: gamepads must be a bool");
        }
        if (cJSON_IsTrue(gps)) {
            seen_refresh();
            cJSON *arr = cJSON_AddArrayToObject(result, "gamepads");
            NT_ASSERT(arr != NULL);
            for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
                cJSON *pad_item = build_gamepad_state_object(i, &s_seen.gamepads[i]);
                cJSON_bool added = cJSON_AddItemToArray(arr, pad_item);
                NT_ASSERT(added);
                (void)added;
            }
        }
    }
#endif
    return true;
}
// #endregion

#if NT_INPUT_MAX_GAMEPADS
#define INPUT_GATE_SUMMARY "toggle the player-input gate (false suppresses real devices; closed->open revokes virtual gamepads and drops pending pad ops; a client reset re-enables it)"
#define INPUT_STATE_SUMMARY "IMMEDIATE read of the last sim-advancing poll: key down/edges, text, and gamepad slot state (stick Y is Y-up; an inject shows after the next sim-advance)"
#define INPUT_STATE_PARAMS "{key?:string, text?:bool, gamepad?:number, gamepads?:bool}"
#define INPUT_STATE_RESULT "{down?:bool, pressed?:bool, released?:bool, codepoints?:[number], gamepad?:object, gamepads?:[object]}"
#else
#define INPUT_GATE_SUMMARY "toggle the player-input gate (false suppresses the real device; inject still flows; a client reset re-enables it)"
#define INPUT_STATE_SUMMARY "IMMEDIATE read of the last sim-advancing poll: key down/edges and the text it published (an inject shows after the next sim-advance)"
#define INPUT_STATE_PARAMS "{key?:string, text?:bool}"
#define INPUT_STATE_RESULT "{down?:bool, pressed?:bool, released?:bool, codepoints?:[number]}"
#endif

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
        .summary = "a touch/pen contact: action down/move/up on a given id (default touch; the mouse has its own commands); x/y are device px, origin top-left, y down",
        .params_shape = "{action:string, id:number, x?:number, y?:number, type?:string, buttons?:number}",
        .result_shape = "{queued:number}",
        .fn = cmd_input_pointer,
    },
    {
        .method = "input.move",
        .summary = "move the mouse to (x,y) with no button; x/y are device px, origin top-left, y down",
        .params_shape = "{x:number, y:number}",
        .result_shape = "{queued:number}",
        .fn = cmd_input_move,
    },
    {
        .method = "input.click",
        .summary = "sugar: mouse move with the button mask @0 + mask 0 @hold (2 entries; the mouse stays); hold default 1 frame, 0 = same-frame; x/y are device px, origin top-left, y down",
        .params_shape = "{x:number, y:number, button?:number, hold?:number}",
        .result_shape = "{queued:number}",
        .fn = cmd_input_click,
    },
    {
        .method = "input.wheel",
        .summary = "scroll the mouse (notches); with x/y scrolls AT (x,y), else at its apply-time position (mouse not over the window -> no-op); x/y are device px, origin top-left, y down; "
                   "dx/dy are notch deltas (not coords)",
        .params_shape = "{dx?:number, dy?:number, x?:number, y?:number}",
        .result_shape = "{queued:number}",
        .fn = cmd_input_wheel,
    },
    {
        .method = "input.drag",
        .summary = "mouse press@from + frames interpolated moves, one per frame, the last on `to` + release@frames (frames in " DRAG_FRAMES_RANGE
                   ", default 8); from/to are device px, origin top-left, y down",
        .params_shape = "{from:[x,y], to:[x,y], frames?:number}",
        .result_shape = "{queued:number}",
        .fn = cmd_input_drag,
    },
    {
        .method = "input.gesture",
        .summary = "sugar: down@0 + a move per point (frame_stride apart) + up; NO interpolation; each point's x/y is device px, origin top-left, y down",
        .params_shape = "{id:number, type?:string, points:[[x,y]], frame_stride?:number}",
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
        .summary = INPUT_GATE_SUMMARY,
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
#if NT_INPUT_MAX_GAMEPADS
    {
        .method = "input.gamepad",
        .summary = "connect or disconnect a virtual (bot) gamepad on a slot (optional vid/pid on connect; takeover of a physical slot requires a closed player gate and publishes the old owner's "
                   "disconnect first)",
        .params_shape = "{slot:number, connected:bool, vid?:number, pid?:number}",
        .result_shape = "{ok:bool}",
        .fn = cmd_input_gamepad,
    },
    {
        .method = "input.gamepad_button",
        .summary = "press/release a named virtual gamepad button (down default true) OR tap with hold frames (down@0 + up@hold; down and hold are mutually exclusive)",
        .params_shape = "{slot:number, button:string, down?:bool, hold?:number}",
        .result_shape = "{ok:bool}",
        .fn = cmd_input_gamepad_button,
    },
    {
        .method = "input.gamepad_axis",
        .summary = "set a named virtual gamepad axis (sticks in [-1,1] with Y-up; triggers in [0,1]); left_y/right_y are negated once at the DevAPI boundary",
        .params_shape = "{slot:number, axis:string, value:number}",
        .result_shape = "{ok:bool}",
        .fn = cmd_input_gamepad_axis,
    },
#endif
    {
        .method = "input.state",
        .summary = INPUT_STATE_SUMMARY,
        .params_shape = INPUT_STATE_PARAMS,
        .result_shape = INPUT_STATE_RESULT,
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
