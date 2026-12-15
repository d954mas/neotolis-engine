#include "input/nt_input_feed.h"

#include <string.h>

#include "core/nt_assert.h"

/* ---- Input state: the frame the game reads, and the next one events apply to ---- */

nt_input_t g_nt_input; /* published by nt_input_poll */
static uint32_t s_char_read;
static nt_input_t s_next; /* events apply here in arrival order */

static bool s_player_enabled = true;

/* A frame with a button edge shows the pointer where its first edge happened (a press or a release): where
   it goes afterwards is published next frame. A press of the released button waits with it, so a frame
   never reads a release together with a newer press. Bit b = button b. */
static uint8_t s_waiting_press[NT_INPUT_MAX_POINTERS];
static uint8_t s_waiting_down[NT_INPUT_MAX_POINTERS]; /* that press is still held */
static float s_held_pos[NT_INPUT_MAX_POINTERS][2];    /* where the pointer is since its first edge */
static uint8_t s_held_jump;                           /* bit i: pointer i came back untracked while held: catching up is no motion */
static uint8_t s_waiting_cancel;                      /* bit i: a cancel lifted pointer i's waiting press: its tap is cancelled */

/* ---- Pointer helpers ---- */

static nt_pointer_t *find_contact(uint32_t id) {
    for (int i = 1; i < NT_INPUT_MAX_POINTERS; i++) {
        /* a lifted contact is gone: a new down with its id takes another slot, so its release edge stays */
        if (s_next.pointers[i].active && !s_next.pointers[i].deactivate_pending && s_next.pointers[i].id == id) {
            return &s_next.pointers[i];
        }
    }
    return NULL;
}

static nt_pointer_t *find_free_contact_slot(void) {
    for (int i = 1; i < NT_INPUT_MAX_POINTERS; i++) {
        if (!s_next.pointers[i].active) {
            return &s_next.pointers[i];
        }
    }
    return NULL;
}

static bool pos_held(const nt_pointer_t *ptr) {
    for (int b = 0; b < NT_BUTTON_MAX; b++) {
        if (ptr->buttons[b].is_pressed || ptr->buttons[b].is_released) {
            return true;
        }
    }
    return false;
}

static void apply_buttons_mask(nt_pointer_t *ptr, uint8_t buttons_mask) {
    static const uint8_t masks[NT_BUTTON_MAX] = {1U, 2U, 4U};
    NT_ASSERT(buttons_mask <= 7U);
    const ptrdiff_t i = ptr - s_next.pointers;
    /* The first edge of the frame: the pointer holds here (the position does not change within this call). */
    const bool held = pos_held(ptr);
    for (int b = 0; b < NT_BUTTON_MAX; b++) {
        bool now = (buttons_mask & masks[b]) != 0;
        if ((s_waiting_press[i] & masks[b]) != 0U || (now && ptr->buttons[b].is_released)) {
            s_waiting_press[i] |= masks[b];
            s_waiting_down[i] = (uint8_t)(now ? (s_waiting_down[i] | masks[b]) : (s_waiting_down[i] & ~masks[b]));
            continue;
        }
        if (now != ptr->buttons[b].is_down && !held) {
            s_held_pos[i][0] = ptr->x;
            s_held_pos[i][1] = ptr->y;
        }
        if (now && !ptr->buttons[b].is_down) {
            ptr->buttons[b].is_pressed = true;
        }
        if (!now && ptr->buttons[b].is_down) {
            ptr->buttons[b].is_released = true;
        }
        ptr->buttons[b].is_down = now;
    }
}

/* Moves a pointer; after a button edge the new position waits for the next frame. */
static void move_pointer(nt_pointer_t *ptr, float x, float y, bool delta) {
    const ptrdiff_t i = ptr - s_next.pointers;
    if (pos_held(ptr)) {
        if (s_waiting_press[i] != 0U) {
            return; /* a waiting press is published where it was made: motion after it is dropped */
        }
        s_held_pos[i][0] = x;
        s_held_pos[i][1] = y;
        if (!delta) {
            s_held_jump |= (uint8_t)(1U << i);
        }
        return;
    }
    if (delta) {
        ptr->dx += x - ptr->x;
        ptr->dy += y - ptr->y;
    }
    ptr->x = x;
    ptr->y = y;
}

/* Its release is published with it; it is gone the frame after. */
static void release_pointer(nt_pointer_t *ptr) {
    apply_buttons_mask(ptr, 0);
    ptr->pressure = 0.0F;
    ptr->deactivate_pending = true;
}

/* A release that did not happen: the held buttons and a waiting press are released and marked cancelled. */
static void cancel_buttons(nt_pointer_t *ptr) {
    const ptrdiff_t i = ptr - s_next.pointers;
    for (int b = 0; b < NT_BUTTON_MAX; b++) {
        ptr->cancelled = ptr->cancelled || ptr->buttons[b].is_down;
    }
    if (s_waiting_down[i] != 0U) {
        s_waiting_cancel |= (uint8_t)(1U << i);
    }
    apply_buttons_mask(ptr, 0);
    ptr->pressure = 0.0F;
}

#if NT_INPUT_MAX_GAMEPADS
enum {
    GAMEPAD_BOT_NONE = 0,
    GAMEPAD_BOT_RESERVED, /* reserved by devapi; blocks physical admission, overwrites and blur */
    GAMEPAD_BOT_LIVE,     /* s_next.gamepads[i] is currently driven by the bot */
};

typedef struct {
    uint32_t device; /* 0: no live physical pad; cleared on remove while retiring holds the slot */
    uint8_t bot;     /* GAMEPAD_BOT_* */
    bool retiring;   /* s_next.gamepads[i] holds an unpublished disconnect frame */
    bool baseline;   /* the next accepted physical sample sets the held state without a press */
} gamepad_slot_t;

_Static_assert(sizeof(gamepad_slot_t) == 8, "gamepad_slot_t bookkeeping stays 8 bytes per slot");

static gamepad_slot_t s_slots[NT_INPUT_MAX_GAMEPADS];
static bool s_gamepad_focused;

static inline uint8_t gamepad_bot(const gamepad_slot_t *slot) { return NT_INPUT_BOT_GAMEPADS ? slot->bot : GAMEPAD_BOT_NONE; }

static void gamepad_buttons(nt_gamepad_t *pad, uint16_t down) {
    pad->pressed |= (uint16_t)(down & ~pad->down);
    pad->released |= (uint16_t)(pad->down & ~down);
    pad->down = down;
}

static void gamepad_neutral(nt_gamepad_t *pad) {
    gamepad_buttons(pad, 0);
    memset(pad->axes, 0, sizeof(pad->axes));
}

static void gamepad_stage_disconnect(unsigned slot) {
    nt_gamepad_t *pad = &s_next.gamepads[slot];
    gamepad_neutral(pad);
    pad->connected = false;
    s_slots[slot].retiring = true; /* even a neutral pad publishes one disconnected frame */
}

void nt_input_gamepad_remove(uint32_t device) {
    NT_ASSERT(device != 0);
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        if (s_slots[i].device == device) {
            s_slots[i].device = 0;
            s_slots[i].baseline = false;
            if (gamepad_bot(&s_slots[i]) != GAMEPAD_BOT_LIVE && s_next.gamepads[i].connected) {
                gamepad_stage_disconnect(i);
            }
            return;
        }
    }
}

/* Normalized as the frame publishes it: the 14 named buttons, sticks -1..1, triggers 0..1. */
static bool gamepad_report_valid(const nt_gamepad_report_t *report) {
    bool valid = ((unsigned)report->down >> (unsigned)NT_GAMEPAD_BUTTON_COUNT) == 0U;
    for (unsigned a = 0; a < NT_GAMEPAD_AXIS_COUNT; ++a) {
        const float lo = a < NT_GAMEPAD_LEFT_TRIGGER ? -1.0F : 0.0F;
        valid = valid && report->axes[a] >= lo && report->axes[a] <= 1.0F;
    }
    return valid;
}

static void gamepad_apply_report(nt_gamepad_t *pad, const nt_gamepad_report_t *report) {
    gamepad_buttons(pad, report->down);
    memcpy(pad->axes, report->axes, sizeof(pad->axes));
}

/* The device's bound slot, else the first free one; a retiring or bot-owned slot is not free. */
static unsigned gamepad_slot_for(uint32_t device) {
    unsigned slot = NT_INPUT_MAX_GAMEPADS;
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        if (s_slots[i].device == device) {
            return i;
        }
        if (slot == NT_INPUT_MAX_GAMEPADS && !s_slots[i].device && !s_slots[i].retiring && gamepad_bot(&s_slots[i]) == GAMEPAD_BOT_NONE) {
            slot = i;
        }
    }
    return slot;
}

void nt_input_gamepad_feed(uint32_t device, uint16_t vid, uint16_t pid, const nt_gamepad_report_t *report) {
    NT_ASSERT(device != 0 && report != NULL);
    NT_ASSERT(gamepad_report_valid(report));
    const unsigned slot = gamepad_slot_for(device);
    if (slot == NT_INPUT_MAX_GAMEPADS) {
        return; /* overflow: the adapter feeds it again later */
    }
    gamepad_slot_t *owner = &s_slots[slot];
    if (gamepad_bot(owner) != GAMEPAD_BOT_NONE || owner->retiring) {
        return; /* bot owns the slot, or a disconnect frame is awaiting publication */
    }
    nt_gamepad_t *pad = &s_next.gamepads[slot];
    if (!owner->device) {
        owner->device = device;
        owner->baseline = false;
    }
    pad->connected = true;
    pad->vid = vid;
    pad->pid = pid;
    if (!s_gamepad_focused || !s_player_enabled) {
        return; /* held state waits for the baseline after the return */
    }
    if (owner->baseline) {
        pad->released |= (uint16_t)(pad->down & ~report->down); /* a release is true; only a press would be stale */
        pad->down = report->down;
        owner->baseline = false;
        memcpy(pad->axes, report->axes, sizeof(pad->axes));
    } else {
        gamepad_apply_report(pad, report);
    }
}

#if NT_INPUT_BOT_GAMEPADS
bool nt_input_player_enabled(void) { return s_player_enabled; }

bool nt_input_gamepad_bot_reserve(unsigned slot) {
    NT_ASSERT(slot < NT_INPUT_MAX_GAMEPADS);
    gamepad_slot_t *owner = &s_slots[slot];
    if (owner->bot != GAMEPAD_BOT_NONE || owner->retiring || (s_player_enabled && owner->device != 0U)) {
        return false;
    }
    owner->bot = GAMEPAD_BOT_RESERVED;
    return true;
}

bool nt_input_gamepad_bot_feed(unsigned slot, uint16_t vid, uint16_t pid, const nt_gamepad_report_t *report) {
    NT_ASSERT(slot < NT_INPUT_MAX_GAMEPADS && report != NULL);
    NT_ASSERT(gamepad_report_valid(report));
    gamepad_slot_t *owner = &s_slots[slot];
    NT_ASSERT(owner->bot != GAMEPAD_BOT_NONE);
    nt_gamepad_t *pad = &s_next.gamepads[slot];
    if (owner->bot != GAMEPAD_BOT_LIVE) {
        if (pad->connected) {
            gamepad_stage_disconnect(slot); /* takeover: publish outgoing physical disconnect first */
        }
        if (owner->retiring) {
            return false; /* caller retries on the next advancing tick after the disconnect publishes */
        }
        owner->bot = GAMEPAD_BOT_LIVE;
        pad->connected = true;
    }
    pad->vid = vid;
    pad->pid = pid;
    gamepad_apply_report(pad, report);
    return true;
}

void nt_input_gamepad_bot_disconnect(unsigned slot) {
    NT_ASSERT(slot < NT_INPUT_MAX_GAMEPADS);
    gamepad_slot_t *owner = &s_slots[slot];
    if (owner->bot == GAMEPAD_BOT_NONE) {
        return; /* idempotent no-op; leaves any physical occupant untouched */
    }
    if (owner->bot == GAMEPAD_BOT_LIVE) {
        gamepad_stage_disconnect(slot);
    }
    owner->bot = GAMEPAD_BOT_NONE;
    if (owner->device != 0U) {
        owner->baseline = true;
    }
}
#endif

/* Focus loss releases held controls; the gate freezes them. Either way, each physical connection's
   next accepted sample is a baseline. Bot-owned slots are untouched by focus loss. */
static void gamepad_rebaseline(void) {
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        if (gamepad_bot(&s_slots[i]) != GAMEPAD_BOT_NONE) {
            continue;
        }
        if (s_next.gamepads[i].connected) {
            s_slots[i].baseline = true;
            if (!s_gamepad_focused) {
                gamepad_neutral(&s_next.gamepads[i]);
            }
        }
    }
}

void nt_input_gamepad_focus(bool focused) {
    if (focused != s_gamepad_focused) {
        s_gamepad_focused = focused;
        if (s_player_enabled) {
            gamepad_rebaseline();
        }
    }
}
#endif

/* ---- Lifecycle ---- */

void nt_input_init(void) {
    memset(&g_nt_input, 0, sizeof(g_nt_input));
    memset(&s_next, 0, sizeof(s_next));
    memset(s_waiting_press, 0, sizeof(s_waiting_press));
    memset(s_waiting_down, 0, sizeof(s_waiting_down));
    s_held_jump = 0U;
    s_waiting_cancel = 0U;
    s_char_read = 0;
    s_player_enabled = true;
#if NT_INPUT_MAX_GAMEPADS
    memset(s_slots, 0, sizeof(s_slots));
    s_gamepad_focused = true;
#endif
}

void nt_input_shutdown(void) { nt_input_init(); }

static bool pointer_in_use(const nt_pointer_t *p) {
    for (int b = 0; b < NT_BUTTON_MAX; b++) {
        if (p->buttons[b].is_down || p->buttons[b].is_released) {
            return p->active;
        }
    }
    return false;
}

/* A single-pointer consumer never sees a press or a release it did not get, and a held capture never
   moves to another device. Contacts are always held, so only the mouse can take it by hovering. */
static void primary_update(void) {
    if (pointer_in_use(&s_next.pointers[s_next.primary])) {
        return;
    }
    bool in_use = false;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        for (int b = 0; b < NT_BUTTON_MAX; b++) {
            if (s_next.pointers[i].active && s_next.pointers[i].buttons[b].is_pressed) {
                s_next.primary = (uint8_t)i;
                return;
            }
        }
        in_use = in_use || pointer_in_use(&s_next.pointers[i]);
    }
    if (!in_use && s_next.pointers[0].active && !s_next.pointers[0].deactivate_pending) {
        s_next.primary = 0;
    }
}

void nt_input_poll(void) {
    primary_update();
    g_nt_input = s_next;
#if NT_INPUT_MAX_GAMEPADS
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        nt_gamepad_t *pad = &s_next.gamepads[i];
        pad->pressed = 0;
        pad->released = 0;
        if (s_slots[i].retiring) { /* the disconnect just published: free the slot */
            s_slots[i].retiring = false;
            pad->vid = 0;
            pad->pid = 0;
        }
    }
#endif
    s_char_read = 0;

    /* Edges, deltas and text are per frame; a released pointer was published once and is gone now. */
    memset(s_next.key_pressed, 0, sizeof(s_next.key_pressed));
    memset(s_next.key_released, 0, sizeof(s_next.key_released));
    s_next.char_count = 0;
    s_next.mouse_relative_dx = 0.0F;
    s_next.mouse_relative_dy = 0.0F;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        nt_pointer_t *p = &s_next.pointers[i];
        const bool held = pos_held(p);
        if (p->deactivate_pending && s_waiting_press[i] == 0U) { /* a waiting tap is published first */
            p->active = false;
            p->deactivate_pending = false;
        }
        p->dx = 0.0F;
        p->dy = 0.0F;
        if (held && p->active) { /* the motion the edge held back; a waiting press published below holds here */
            if ((s_held_jump & (1U << i)) == 0U) {
                p->dx = s_held_pos[i][0] - p->x;
                p->dy = s_held_pos[i][1] - p->y;
            }
            p->x = s_held_pos[i][0];
            p->y = s_held_pos[i][1];
        }
        p->wheel_dx = 0.0F;
        p->wheel_dy = 0.0F;
        p->cancelled = p->active && (s_waiting_cancel & (1U << i)) != 0U;
        for (int b = 0; b < NT_BUTTON_MAX; b++) {
            p->buttons[b].is_pressed = false;
            p->buttons[b].is_released = false;
            if (p->active && (s_waiting_press[i] & (1U << b)) != 0U) {
                p->buttons[b].is_pressed = true;
                p->buttons[b].is_down = (s_waiting_down[i] & (1U << b)) != 0U;
                p->buttons[b].is_released = !p->buttons[b].is_down; /* lifted again meanwhile: a whole tap */
            }
        }
        s_waiting_press[i] = 0U;
        s_waiting_down[i] = 0U;
    }
    s_held_jump = 0U;
    s_waiting_cancel = 0U;
}

/* ---- Queries (the published frame) ---- */

bool nt_input_key_is_down(nt_key_t key) { return key < NT_KEY_COUNT && g_nt_input.key_down[key]; }

bool nt_input_key_is_pressed(nt_key_t key) { return key < NT_KEY_COUNT && g_nt_input.key_pressed[key]; }

bool nt_input_key_is_released(nt_key_t key) { return key < NT_KEY_COUNT && g_nt_input.key_released[key]; }

bool nt_input_any_key_pressed(void) {
    for (int i = 0; i < NT_KEY_COUNT; i++) {
        if (g_nt_input.key_pressed[i]) {
            return true;
        }
    }
    return false;
}

bool nt_input_pop_char(uint32_t *out_codepoint) {
    if (s_char_read == g_nt_input.char_count) {
        return false; /* empty — leave *out untouched */
    }
    *out_codepoint = g_nt_input.chars[s_char_read++];
    return true;
}

bool nt_input_mouse_is_down(nt_button_t button) { return button < NT_BUTTON_MAX && g_nt_input.pointers[0].active && g_nt_input.pointers[0].buttons[button].is_down; }

bool nt_input_mouse_is_pressed(nt_button_t button) { return button < NT_BUTTON_MAX && g_nt_input.pointers[0].active && g_nt_input.pointers[0].buttons[button].is_pressed; }

bool nt_input_mouse_is_released(nt_button_t button) { return button < NT_BUTTON_MAX && g_nt_input.pointers[0].active && g_nt_input.pointers[0].buttons[button].is_released; }

/* ---- Applying an event to the next frame ---- */

static void apply_key(nt_key_t key, bool down) {
    NT_ASSERT(key < NT_KEY_COUNT);
    s_next.key_pressed[key] = s_next.key_pressed[key] || (down && !s_next.key_down[key]);
    s_next.key_released[key] = s_next.key_released[key] || (!down && s_next.key_down[key]);
    s_next.key_down[key] = down;
}

static void apply_mouse_move(float x, float y, uint8_t buttons) {
    nt_pointer_t *m = &s_next.pointers[0];
    const bool tracked = m->active && !m->deactivate_pending;
    if (!m->active) {
        *m = (nt_pointer_t){.active = true};
    }
    m->deactivate_pending = false; /* back before the leave took effect: keep this frame's edges */
    m->pressure = buttons != 0U ? 1.0F : 0.0F;
    move_pointer(m, x, y, tracked);
    apply_buttons_mask(m, buttons);
}

static void apply_contact_down(uint32_t id, float x, float y, float pressure, uint8_t type, uint8_t buttons) {
    NT_ASSERT((type == NT_POINTER_TOUCH || type == NT_POINTER_PEN) && "a contact is touch or pen; the mouse moves");
    nt_pointer_t *ptr = find_contact(id);
    if (ptr == NULL) {
        ptr = find_free_contact_slot();
        if (ptr == NULL) {
            return; /* All slots full */
        }
        *ptr = (nt_pointer_t){.id = id, .type = type, .active = true};
    }
    ptr->pressure = pressure;
    move_pointer(ptr, x, y, false);
    apply_buttons_mask(ptr, buttons);
}

static void apply_contact_move(uint32_t id, float x, float y, float pressure, uint8_t buttons) {
    nt_pointer_t *ptr = find_contact(id);
    if (ptr == NULL) {
        return; /* a contact exists only from its down to its up (a hovering pen has no slot) */
    }
    ptr->pressure = pressure;
    move_pointer(ptr, x, y, true);
    apply_buttons_mask(ptr, buttons);
}

static void apply_mouse_buttons(uint8_t buttons) {
    nt_pointer_t *m = &s_next.pointers[0];
    NT_ASSERT(buttons <= 7U);
    if (m->active && !m->deactivate_pending) { /* no press at (0,0) for a mouse that is not over the window */
        m->pressure = buttons != 0U ? 1.0F : 0.0F;
        apply_buttons_mask(m, buttons);
    }
}

static void apply_mouse_leave(void) {
    nt_pointer_t *m = &s_next.pointers[0];
    for (int b = 0; b < NT_BUTTON_MAX; b++) {
        if (m->buttons[b].is_down || s_waiting_down[0] != 0U) {
            return; /* a drag outside keeps the mouse; the window pump leaves after the release */
        }
    }
    m->deactivate_pending = m->active;
}

static void apply_focus_lost(void) {
    for (int i = 0; i < NT_KEY_COUNT; i++) {
        apply_key((nt_key_t)i, false);
    }
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (s_next.pointers[i].active) {
            cancel_buttons(&s_next.pointers[i]);
            s_next.pointers[i].deactivate_pending = true;
        }
    }
}

static void apply(const nt_input_event_t *e) {
    nt_pointer_t *m = &s_next.pointers[0];
    switch ((nt_input_event_kind_t)e->kind) {
    case NT_INPUT_EV_KEY:
        apply_key((nt_key_t)e->key.key, e->key.down);
        break;
    case NT_INPUT_EV_CHAR:
        if (s_next.char_count < NT_INPUT_CHAR_MAX) { /* drop-newest: earlier typing is never clobbered */
            s_next.chars[s_next.char_count++] = e->cp;
        }
        break;
    case NT_INPUT_EV_MOUSE_MOVE:
        s_next.mouse_relative_dx += e->mouse.relative_dx;
        s_next.mouse_relative_dy += e->mouse.relative_dy;
        apply_mouse_move(e->mouse.x, e->mouse.y, e->mouse.buttons);
        break;
    case NT_INPUT_EV_MOUSE_BUTTONS:
        apply_mouse_buttons(e->mouse.buttons);
        break;
    case NT_INPUT_EV_MOUSE_LEAVE:
        apply_mouse_leave();
        break;
    case NT_INPUT_EV_CONTACT_DOWN:
        apply_contact_down(e->contact.id, e->contact.x, e->contact.y, e->contact.pressure, e->contact.type, e->contact.buttons);
        break;
    case NT_INPUT_EV_CONTACT_MOVE:
        apply_contact_move(e->contact.id, e->contact.x, e->contact.y, e->contact.pressure, e->contact.buttons);
        break;
    case NT_INPUT_EV_CONTACT_UP: {
        nt_pointer_t *ptr = find_contact(e->contact.id);
        if (ptr != NULL) {
            release_pointer(ptr);
        }
        break;
    }
    case NT_INPUT_EV_WHEEL:
        if (m->active) { /* no mouse over the window: the window pump and the bot move it first */
            m->wheel_dx += e->wheel.dx;
            m->wheel_dy += e->wheel.dy;
        }
        break;
    case NT_INPUT_EV_FOCUS_LOST:
        apply_focus_lost();
        break;
    case NT_INPUT_EV_POINTER_CANCEL:
        if (e->contact.type == NT_POINTER_MOUSE) {
            cancel_buttons(m); /* the cursor is still there: the mouse stays */
        } else {
            nt_pointer_t *ptr = find_contact(e->contact.id);
            if (ptr != NULL) {
                cancel_buttons(ptr);
                ptr->deactivate_pending = true;
            }
        }
        break;
    default:
        NT_ASSERT(false && "unknown input event kind");
        break;
    }
}

void nt_input_feed(nt_input_event_t e) {
    if (s_player_enabled) { /* closed: the held input is the bot's, and a click into another window must not cut it */
        apply(&e);
    }
}

void nt_input_inject(nt_input_event_t e) { apply(&e); }

void nt_input_set_player_enabled(bool enabled) {
#if NT_INPUT_MAX_GAMEPADS
    if (enabled && !s_player_enabled) {
        gamepad_rebaseline();
    }
#endif
    s_player_enabled = enabled;
}
