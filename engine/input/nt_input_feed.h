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
    };
} nt_input_event_t;

#if NT_INPUT_MAX_GAMEPADS
typedef struct {
    float axes[NT_GAMEPAD_AXIS_COUNT]; /* normalized as published: sticks -1..1, triggers 0..1 */
    uint16_t down;                     /* nt_gamepad_button_t bits */
} nt_gamepad_report_t;

/* A platform adapter feeds every connected device on each sampling pass, keyed by a nonzero
   connection id, and reports its removal before reusing the id. A device that finds no free slot is
   admitted by a later feed. While focus is lost or the player gate is closed, feeds only keep the
   connection; the first sample after both return is a baseline. */
void nt_input_gamepad_feed(uint32_t device, uint16_t vid, uint16_t pid, const nt_gamepad_report_t *report);
void nt_input_gamepad_remove(uint32_t device);
void nt_input_gamepad_focus(bool focused);

#if NT_INPUT_BOT_GAMEPADS
/* Virtual (bot) gamepad slot ownership. A bot feeds the same normalized nt_gamepad_report_t as a
   platform adapter. Reserve only after command validation; physical reports and focus loss never
   overwrite a bot-owned slot. Bot feed returns false when it stages an outgoing physical pad's
   disconnect (or while the slot is retiring), signaling the caller to retry after that poll.
   The caller owns the virtual pad lifecycle (revoking on gate reopen or client loss). */
bool nt_input_gamepad_bot_reserve(unsigned slot);
bool nt_input_gamepad_bot_feed(unsigned slot, uint16_t vid, uint16_t pid, const nt_gamepad_report_t *report);
void nt_input_gamepad_bot_disconnect(unsigned slot);
bool nt_input_player_enabled(void);
#endif
#endif

/* A real device event: dropped while the player gate is closed. */
void nt_input_feed(nt_input_event_t e);

/* A bot event: always applies. The devapi group validates untrusted commands; a bad event asserts. */
void nt_input_inject(nt_input_event_t e);

/* Closed while a bot drives the host, so a real device cannot overwrite bot input. Closing releases
   nothing: whoever pressed releases. Reopening baselines surviving physical gamepads; the caller
   disconnects any virtual gamepads before reopening. */
void nt_input_set_player_enabled(bool enabled);

#endif /* NT_INPUT_FEED_H */
