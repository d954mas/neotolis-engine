#ifndef NT_INPUT_FEED_H
#define NT_INPUT_FEED_H

#include "input/nt_input.h"

/* Input feed: the window module's platform pump and the devapi input group hand events to the core
   here, on the game thread. Each event applies to the next frame in arrival order; nt_input_poll
   publishes it. Coordinates are in framebuffer pixels. */

typedef enum {
    NT_INPUT_EV_KEY = 0,
    NT_INPUT_EV_CHAR,          /* a typed UTF-32 codepoint */
    NT_INPUT_EV_MOUSE_MOVE,    /* a real pump reports a button change as a move with the held buttons */
    NT_INPUT_EV_MOUSE_BUTTONS, /* bot only: buttons at the mouse's current position; no-op off the window */
    NT_INPUT_EV_MOUSE_LEAVE,   /* ignored while a button is held: a drag outside keeps the mouse */
    NT_INPUT_EV_CONTACT_DOWN,  /* touch/pen: a down creates a contact, a move for an unknown id is ignored */
    NT_INPUT_EV_CONTACT_MOVE,
    NT_INPUT_EV_CONTACT_UP,
    NT_INPUT_EV_WHEEL, /* notches, on the mouse */
    NT_INPUT_EV_FOCUS_LOST,
    NT_INPUT_EV_POINTER_CANCEL, /* a platform cancel: the mouse when contact.type is NT_POINTER_MOUSE, else the contact contact.id */
#if NT_INPUT_GAMEPAD_ENABLED
    NT_INPUT_EV_GAMEPAD_CONNECT,
    NT_INPUT_EV_GAMEPAD_DISCONNECT,
    NT_INPUT_EV_GAMEPAD_BUTTON,
    NT_INPUT_EV_GAMEPAD_AXIS,
#endif
} nt_input_event_kind_t;

typedef struct {
    uint8_t kind; /* nt_input_event_kind_t */
    union {
        struct {
            uint8_t key; /* nt_key_t */
            bool down;
        } key;
        uint32_t cp;
        struct {
            float x, y;
            uint8_t buttons;                /* {1,2,4} = left, right, middle */
            float relative_dx, relative_dy; /* device displacement while the cursor is locked, platform units; else 0 */
        } mouse;
        struct {
            uint32_t id;
            float x, y, pressure;
            uint8_t type; /* NT_POINTER_TOUCH or NT_POINTER_PEN */
            uint8_t buttons;
        } contact; /* UP reads only id, POINTER_CANCEL id and type */
        struct {
            float dx, dy;
        } wheel;
#if NT_INPUT_GAMEPAD_ENABLED
        struct {
            uint8_t slot, axis;
            uint16_t button;
            bool down;
            float value;
        } gamepad;
#endif
    };
} nt_input_event_t;

#if NT_INPUT_GAMEPAD_ENABLED
typedef struct {
    float axes[NT_GAMEPAD_AXIS_COUNT];
    uint16_t down;
} nt_gamepad_report_t;

/* Game-thread reports use a nonzero connection key. Send remove before reusing the key.
   Retry overflow devices on later polls. Keep discovered_on_reconcile with each connection
   until remove: the core uses it only on first admission, which can happen on a retry. */
void nt_input_gamepad_feed(uint32_t device, uint16_t vid, uint16_t pid, const nt_gamepad_report_t *report, bool discovered_on_reconcile);
void nt_input_gamepad_remove(uint32_t device);
void nt_input_gamepad_focus(bool focused);
/* Consume once per focused sampling pass, even with no known pads. When true, reconcile
   topology and mark newly discovered connections with discovered_on_reconcile. */
bool nt_input_gamepad_take_reconcile(void);

/* Reserve at command acceptance; inject CONNECT on the scheduled advance. A takeover
   first publishes the old owner's disconnect. A busy/retiring slot rejects the reservation. */
bool nt_input_gamepad_reserve_bot(unsigned slot);
void nt_input_gamepad_revoke_bots(void); /* Client loss also revokes while the gate is already open. */

static inline bool nt_input_event_is_gamepad(uint8_t kind) { return kind >= NT_INPUT_EV_GAMEPAD_CONNECT && kind <= NT_INPUT_EV_GAMEPAD_AXIS; }
#endif

/* A real device event: dropped while the player gate is closed. */
void nt_input_feed(nt_input_event_t e);

/* A bot event: always applies. The devapi group validates untrusted commands; a bad event asserts. */
void nt_input_inject(nt_input_event_t e);

/* Closed while a bot drives the host, so a real mouse cannot move the bot's pointer. Closing releases
   nothing: whoever pressed releases. */
bool nt_input_set_player_enabled(bool enabled); /* Returns true when the gate changed. */

#endif /* NT_INPUT_FEED_H */
