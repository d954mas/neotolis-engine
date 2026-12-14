#ifndef NT_INPUT_H
#define NT_INPUT_H

#include "core/nt_types.h"

/* ---- Key enum (physical keys, layout-independent) ---- */

typedef enum {
    NT_KEY_A = 0,
    NT_KEY_B,
    NT_KEY_C,
    NT_KEY_D,
    NT_KEY_E,
    NT_KEY_F,
    NT_KEY_G,
    NT_KEY_H,
    NT_KEY_I,
    NT_KEY_J,
    NT_KEY_K,
    NT_KEY_L,
    NT_KEY_M,
    NT_KEY_N,
    NT_KEY_O,
    NT_KEY_P,
    NT_KEY_Q,
    NT_KEY_R,
    NT_KEY_S,
    NT_KEY_T,
    NT_KEY_U,
    NT_KEY_V,
    NT_KEY_W,
    NT_KEY_X,
    NT_KEY_Y,
    NT_KEY_Z,
    NT_KEY_0, // NOLINT(misc-confusable-identifiers)
    NT_KEY_1, // NOLINT(misc-confusable-identifiers)
    NT_KEY_2,
    NT_KEY_3,
    NT_KEY_4,
    NT_KEY_5,
    NT_KEY_6,
    NT_KEY_7,
    NT_KEY_8,
    NT_KEY_9,
    NT_KEY_ARROW_UP,
    NT_KEY_ARROW_DOWN,
    NT_KEY_ARROW_LEFT,
    NT_KEY_ARROW_RIGHT,
    NT_KEY_SPACE,
    NT_KEY_ENTER,
    NT_KEY_ESCAPE,
    NT_KEY_TAB,
    NT_KEY_BACKSPACE,
    NT_KEY_LSHIFT,
    NT_KEY_RSHIFT,
    NT_KEY_LCTRL,
    NT_KEY_RCTRL,
    NT_KEY_LALT,
    NT_KEY_RALT,
    NT_KEY_LMETA, /* Cmd on macOS, Win on Windows */
    NT_KEY_RMETA,
    NT_KEY_F1,
    NT_KEY_F2,
    NT_KEY_F3,
    NT_KEY_F4,
    NT_KEY_F5,
    NT_KEY_F6,
    NT_KEY_F7,
    NT_KEY_F8,
    NT_KEY_F9,
    NT_KEY_F10,
    NT_KEY_F11,
    NT_KEY_F12,
    NT_KEY_DELETE,
    NT_KEY_INSERT,
    NT_KEY_HOME,
    NT_KEY_END,
    NT_KEY_PAGE_UP,
    NT_KEY_PAGE_DOWN,
    NT_KEY_MINUS,
    NT_KEY_EQUAL,
    NT_KEY_BACKQUOTE,
    NT_KEY_BRACKET_LEFT,
    NT_KEY_BRACKET_RIGHT,
    NT_KEY_BACKSLASH,
    NT_KEY_SEMICOLON,
    NT_KEY_QUOTE,
    NT_KEY_COMMA,
    NT_KEY_PERIOD,
    NT_KEY_SLASH,
    NT_KEY_NUMPAD_0,
    NT_KEY_NUMPAD_1,
    NT_KEY_NUMPAD_2,
    NT_KEY_NUMPAD_3,
    NT_KEY_NUMPAD_4,
    NT_KEY_NUMPAD_5,
    NT_KEY_NUMPAD_6,
    NT_KEY_NUMPAD_7,
    NT_KEY_NUMPAD_8,
    NT_KEY_NUMPAD_9,
    NT_KEY_NUMPAD_ENTER,
    NT_KEY_NUMPAD_ADD,
    NT_KEY_NUMPAD_SUBTRACT,
    NT_KEY_NUMPAD_MULTIPLY,
    NT_KEY_NUMPAD_DIVIDE,
    NT_KEY_NUMPAD_DECIMAL,
    NT_KEY_COUNT /* Must be last -- array size sentinel */
} nt_key_t;

/* ---- Pointer types ---- */

typedef enum {
    NT_POINTER_MOUSE = 0,
    NT_POINTER_TOUCH,
    NT_POINTER_PEN,
} nt_pointer_type_t;

/* ---- Button enum and state ---- */

typedef enum {
    NT_BUTTON_LEFT = 0,
    NT_BUTTON_RIGHT,
    NT_BUTTON_MIDDLE,
    NT_BUTTON_MAX /* Array size sentinel */
} nt_button_t;

typedef struct {
    bool is_down;
    bool is_pressed;
    bool is_released;
} nt_button_state_t;

/* ---- Pointer state ---- */

#define NT_INPUT_MAX_POINTERS 8

typedef struct {
    uint32_t id;             /* touch/pen: the platform contact id; 0 for the mouse */
    float x, y;              /* Framebuffer pixels, canvas-relative, fractional; in a frame with a button edge, where its first edge happened */
    float dx, dy;            /* Movement delta in framebuffer pixels */
    float wheel_dx;          /* Wheel delta in NOTCHES: 1.0 == one physical detent (platform edge
                                normalizes; trackpads deliver fractional notches). Consumers scale
                                by px-per-notch, not here. */
    float wheel_dy;          /* Vertical wheel delta in notches (see wheel_dx). Sign: positive ==
                                content scrolls down, matching DOM WheelEvent.deltaY (web is canonical;
                                the native GLFW edge negates yoffset to agree). */
    float pressure;          /* 0.0-1.0 */
    uint8_t type;            /* nt_pointer_type_t */
    bool active;             /* Pointer currently exists */
    bool deactivate_pending; /* an up, a contact cancel, a mouse leave or a focus loss defers deactivation by one frame */
    bool cancelled;          /* this frame's releases did not happen (a platform cancel, a focus loss): no click, no drop */
    nt_button_state_t buttons[NT_BUTTON_MAX];
} nt_pointer_t;

/* Gamepad slots in the frame; 0 builds none. The engine target defines it for every consumer, so all
   of them see one nt_input_t layout. */
#ifndef NT_INPUT_MAX_GAMEPADS
#error "NT_INPUT_MAX_GAMEPADS must be defined by the engine target (0 = no gamepads)"
#endif

#if NT_INPUT_MAX_GAMEPADS
typedef enum {
    NT_GAMEPAD_BTN_SOUTH = 0,
    NT_GAMEPAD_BTN_EAST,
    NT_GAMEPAD_BTN_WEST,
    NT_GAMEPAD_BTN_NORTH,
    NT_GAMEPAD_BTN_LEFT_SHOULDER,
    NT_GAMEPAD_BTN_RIGHT_SHOULDER,
    NT_GAMEPAD_BTN_BACK,
    NT_GAMEPAD_BTN_START,
    NT_GAMEPAD_BTN_LEFT_STICK,
    NT_GAMEPAD_BTN_RIGHT_STICK,
    NT_GAMEPAD_BTN_DPAD_UP,
    NT_GAMEPAD_BTN_DPAD_DOWN,
    NT_GAMEPAD_BTN_DPAD_LEFT,
    NT_GAMEPAD_BTN_DPAD_RIGHT,
    NT_GAMEPAD_BUTTON_COUNT,
} nt_gamepad_button_id_t;

#define NT_GAMEPAD_BIT(id) ((uint16_t)(1U << (unsigned)(id)))

typedef enum {
    NT_GAMEPAD_SOUTH = 1U << NT_GAMEPAD_BTN_SOUTH,
    NT_GAMEPAD_EAST = 1U << NT_GAMEPAD_BTN_EAST,
    NT_GAMEPAD_WEST = 1U << NT_GAMEPAD_BTN_WEST,
    NT_GAMEPAD_NORTH = 1U << NT_GAMEPAD_BTN_NORTH,
    NT_GAMEPAD_LEFT_SHOULDER = 1U << NT_GAMEPAD_BTN_LEFT_SHOULDER,
    NT_GAMEPAD_RIGHT_SHOULDER = 1U << NT_GAMEPAD_BTN_RIGHT_SHOULDER,
    NT_GAMEPAD_BACK = 1U << NT_GAMEPAD_BTN_BACK,
    NT_GAMEPAD_START = 1U << NT_GAMEPAD_BTN_START,
    NT_GAMEPAD_LEFT_STICK = 1U << NT_GAMEPAD_BTN_LEFT_STICK,
    NT_GAMEPAD_RIGHT_STICK = 1U << NT_GAMEPAD_BTN_RIGHT_STICK,
    NT_GAMEPAD_DPAD_UP = 1U << NT_GAMEPAD_BTN_DPAD_UP,
    NT_GAMEPAD_DPAD_DOWN = 1U << NT_GAMEPAD_BTN_DPAD_DOWN,
    NT_GAMEPAD_DPAD_LEFT = 1U << NT_GAMEPAD_BTN_DPAD_LEFT,
    NT_GAMEPAD_DPAD_RIGHT = 1U << NT_GAMEPAD_BTN_DPAD_RIGHT,
} nt_gamepad_button_t;

_Static_assert(NT_GAMEPAD_BUTTON_COUNT <= 16, "nt_gamepad_button_id_t must fit uint16_t masks");

typedef enum { NT_GAMEPAD_LEFT_X, NT_GAMEPAD_LEFT_Y, NT_GAMEPAD_RIGHT_X, NT_GAMEPAD_RIGHT_Y, NT_GAMEPAD_LEFT_TRIGGER, NT_GAMEPAD_RIGHT_TRIGGER, NT_GAMEPAD_AXIS_COUNT } nt_gamepad_axis_t;

typedef struct {
    float axes[NT_GAMEPAD_AXIS_COUNT]; /* Sticks: right/down positive. Triggers: 0..1. */
    uint16_t down, pressed, released;  /* nt_gamepad_button_t bits */
    uint16_t vid, pid;
    bool connected;
} nt_gamepad_t;
#endif

/* ---- Global input state ---- */

/* Typed UTF-32 characters per frame; later ones in the same frame are dropped. Fixed: it sizes the
   published struct, so every target must agree. */
#define NT_INPUT_CHAR_MAX 32

/* pointers[0] is the mouse: active while the cursor is over the window or a button is held, and a
   button release keeps it; a focus loss releases it until the next move. Touch and pen contacts take
   slots 1.., each from its down to its up.
   primary indexes the pointer a single-pointer consumer follows: taken
   by a press, or by hovering while nothing is held, and kept from the press through its release
   frame. A contact already held when the primary ends never takes over. nt_input_poll publishes
   it; consumers only read it. */
typedef struct {
    nt_pointer_t pointers[NT_INPUT_MAX_POINTERS];
    /* The mouse device's displacement this frame while the cursor was locked, right/down positive, in
       platform units, not DPR-scaled. Read it while g_nt_window.mouse_lock is LOCKED; without a lock the
       same units are pointers[0].dx / g_nt_window.dpr, bounded by the screen edge. */
    float mouse_relative_dx, mouse_relative_dy;
    uint8_t primary;
    bool key_down[NT_KEY_COUNT];
    bool key_pressed[NT_KEY_COUNT];
    bool key_released[NT_KEY_COUNT];
    uint32_t chars[NT_INPUT_CHAR_MAX]; /* typed this frame, in order; nt_input_pop_char reads them */
    uint32_t char_count;
#if NT_INPUT_MAX_GAMEPADS
    nt_gamepad_t gamepads[NT_INPUT_MAX_GAMEPADS];
#endif
} nt_input_t;

extern nt_input_t g_nt_input;

/* ---- Key query functions ---- */

bool nt_input_key_is_down(nt_key_t key);
bool nt_input_key_is_pressed(nt_key_t key);
bool nt_input_key_is_released(nt_key_t key);
bool nt_input_any_key_pressed(void);

/* Read the next character typed before the last poll (FIFO). Returns false and leaves *out
   untouched when none is left. */
bool nt_input_pop_char(uint32_t *out_codepoint);

/* ---- Mouse convenience helpers ---- */

bool nt_input_mouse_is_down(nt_button_t button);
bool nt_input_mouse_is_pressed(nt_button_t button);
bool nt_input_mouse_is_released(nt_button_t button);

/* ---- Lifecycle ---- */

void nt_input_init(void);

/* Publish the input that reached the core since the previous poll and start the next frame. Call
   once per frame AFTER nt_window_poll(). nt_input keeps no schedule: nt_devapi_update injects due bot
   events before this poll. */
void nt_input_poll(void);

void nt_input_shutdown(void);

#endif /* NT_INPUT_H */
