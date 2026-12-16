#include <glad/gl.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "core/nt_assert.h"
#include "input/nt_input_feed.h"
#include "log/nt_log.h"
#include "window/nt_window.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static GLFWwindow *s_glfw_window = NULL;

/* ---- Pre-fullscreen size for restore ---- */
static int s_windowed_x;
static int s_windowed_y;
static int s_windowed_w;
static int s_windowed_h;

/* ---- Mouse tracking ---- */

static uint8_t s_cached_buttons;
static nt_cursor_mode_t s_cursor_mode;
static bool s_focused;
static bool s_cursor_jump; /* the next cursor position only sets the origin of relative motion */
static double s_cursor_x;  /* the last cursor position, the origin of relative motion */
static double s_cursor_y;
static float s_pointer_x; /* the mouse position before a lock: a locked pointer keeps it */
static float s_pointer_y;

/* ---- Key mapping ---- */

static nt_key_t glfw_key_to_nt(int key) {
    /* Letters A-Z */
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
        return (nt_key_t)(NT_KEY_A + (key - GLFW_KEY_A));
    }
    /* Digits 0-9 */
    if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9) {
        return (nt_key_t)(NT_KEY_0 + (key - GLFW_KEY_0));
    }
    if (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_9) {
        return (nt_key_t)(NT_KEY_NUMPAD_0 + (key - GLFW_KEY_KP_0));
    }
    /* Function keys F1-F12 */
    if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F12) {
        return (nt_key_t)(NT_KEY_F1 + (key - GLFW_KEY_F1));
    }

    switch (key) {
    case GLFW_KEY_UP:
        return NT_KEY_ARROW_UP;
    case GLFW_KEY_DOWN:
        return NT_KEY_ARROW_DOWN;
    case GLFW_KEY_LEFT:
        return NT_KEY_ARROW_LEFT;
    case GLFW_KEY_RIGHT:
        return NT_KEY_ARROW_RIGHT;
    case GLFW_KEY_SPACE:
        return NT_KEY_SPACE;
    case GLFW_KEY_ENTER:
        return NT_KEY_ENTER;
    case GLFW_KEY_ESCAPE:
        return NT_KEY_ESCAPE;
    case GLFW_KEY_TAB:
        return NT_KEY_TAB;
    case GLFW_KEY_BACKSPACE:
        return NT_KEY_BACKSPACE;
    case GLFW_KEY_LEFT_SHIFT:
        return NT_KEY_LSHIFT;
    case GLFW_KEY_RIGHT_SHIFT:
        return NT_KEY_RSHIFT;
    case GLFW_KEY_LEFT_CONTROL:
        return NT_KEY_LCTRL;
    case GLFW_KEY_RIGHT_CONTROL:
        return NT_KEY_RCTRL;
    case GLFW_KEY_LEFT_ALT:
        return NT_KEY_LALT;
    case GLFW_KEY_RIGHT_ALT:
        return NT_KEY_RALT;
    case GLFW_KEY_LEFT_SUPER:
        return NT_KEY_LMETA;
    case GLFW_KEY_RIGHT_SUPER:
        return NT_KEY_RMETA;
    case GLFW_KEY_DELETE:
        return NT_KEY_DELETE;
    case GLFW_KEY_INSERT:
        return NT_KEY_INSERT;
    case GLFW_KEY_HOME:
        return NT_KEY_HOME;
    case GLFW_KEY_END:
        return NT_KEY_END;
    case GLFW_KEY_PAGE_UP:
        return NT_KEY_PAGE_UP;
    case GLFW_KEY_PAGE_DOWN:
        return NT_KEY_PAGE_DOWN;
    case GLFW_KEY_MINUS:
        return NT_KEY_MINUS;
    case GLFW_KEY_EQUAL:
        return NT_KEY_EQUAL;
    case GLFW_KEY_GRAVE_ACCENT:
        return NT_KEY_BACKQUOTE;
    case GLFW_KEY_LEFT_BRACKET:
        return NT_KEY_BRACKET_LEFT;
    case GLFW_KEY_RIGHT_BRACKET:
        return NT_KEY_BRACKET_RIGHT;
    case GLFW_KEY_BACKSLASH:
        return NT_KEY_BACKSLASH;
    case GLFW_KEY_SEMICOLON:
        return NT_KEY_SEMICOLON;
    case GLFW_KEY_APOSTROPHE:
        return NT_KEY_QUOTE;
    case GLFW_KEY_COMMA:
        return NT_KEY_COMMA;
    case GLFW_KEY_PERIOD:
        return NT_KEY_PERIOD;
    case GLFW_KEY_SLASH:
        return NT_KEY_SLASH;
    case GLFW_KEY_KP_ENTER:
        return NT_KEY_NUMPAD_ENTER;
    case GLFW_KEY_KP_ADD:
        return NT_KEY_NUMPAD_ADD;
    case GLFW_KEY_KP_SUBTRACT:
        return NT_KEY_NUMPAD_SUBTRACT;
    case GLFW_KEY_KP_MULTIPLY:
        return NT_KEY_NUMPAD_MULTIPLY;
    case GLFW_KEY_KP_DIVIDE:
        return NT_KEY_NUMPAD_DIVIDE;
    case GLFW_KEY_KP_DECIMAL:
        return NT_KEY_NUMPAD_DECIMAL;
    default:
        return NT_KEY_COUNT; /* Unmapped sentinel */
    }
}

/* ---- GLFW Callbacks — each event applies to the next input frame as it arrives ---- */

/* The mouse at a cursor position in window coordinates, with the held buttons. A locked cursor is
   virtual and unbounded: the pointer keeps its place and only the device motion counts. */
static void mouse_at(double xpos, double ypos) {
    const bool locked = s_cursor_mode == NT_CURSOR_MODE_LOCKED;
    if (!locked) {
        s_pointer_x = (float)xpos * g_nt_window.dpr;
        s_pointer_y = (float)ypos * g_nt_window.dpr;
    }
    const bool moved = locked && !s_cursor_jump;
    const nt_input_event_t e = {
        .kind = NT_INPUT_EV_MOUSE_MOVE,
        .mouse = {.x = s_pointer_x, .y = s_pointer_y, .buttons = s_cached_buttons, .relative_dx = moved ? (float)(xpos - s_cursor_x) : 0.0F, .relative_dy = moved ? (float)(ypos - s_cursor_y) : 0.0F}};
    s_cursor_jump = false;
    s_cursor_x = xpos;
    s_cursor_y = ypos;
    nt_input_feed(e);
}

static void mouse_at_cursor(void) {
    double xpos = 0.0;
    double ypos = 0.0;
    glfwGetCursorPos(s_glfw_window, &xpos, &ypos);
    mouse_at(xpos, ypos);
}

static void glfw_key_callback(GLFWwindow *window, int key, int scancode, int action, int mods) {
    (void)window;
    (void)scancode;
    (void)mods;
    nt_key_t nt_key = glfw_key_to_nt(key);
    if (nt_key < NT_KEY_COUNT) {
        nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_KEY, .key = {(uint8_t)nt_key, action != GLFW_RELEASE}});
    }
}

static void glfw_char_callback(GLFWwindow *window, unsigned int codepoint) {
    (void)window;
    nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_CHAR, .cp = codepoint}); /* GLFW delivers native-endian UTF-32 already */
}

static void glfw_cursor_pos_callback(GLFWwindow *window, double xpos, double ypos) {
    (void)window;
    mouse_at(xpos, ypos);
}

static void glfw_cursor_enter_callback(GLFWwindow *window, int entered) {
    (void)window;
    if (entered) {
        s_cursor_jump = true; /* no motion was reported outside; X11 also feeds the entry position to a locked cursor */
    }
    if (s_cursor_mode == NT_CURSOR_MODE_LOCKED) {
        return;
    }
    if (entered) {
        mouse_at_cursor(); /* a window shown under a still cursor gets no move */
    } else {
        nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_LEAVE});
    }
}

static void glfw_mouse_button_callback(GLFWwindow *window, int button, int action, int mods) {
    (void)window;
    (void)mods;

    uint8_t bit = 0;
    switch (button) {
    case GLFW_MOUSE_BUTTON_LEFT:
        bit = 1;
        break;
    case GLFW_MOUSE_BUTTON_RIGHT:
        bit = 2;
        break;
    case GLFW_MOUSE_BUTTON_MIDDLE:
        bit = 4;
        break;
    default:
        return;
    }

    if (action == GLFW_PRESS) {
        s_cached_buttons |= bit;
    } else if ((s_cached_buttons & bit) == 0) {
        return; /* GLFW's synthetic release after a focus loss: the loss already released it */
    } else {
        s_cached_buttons &= (uint8_t)~bit;
    }

    mouse_at_cursor();
    if (s_cursor_mode != NT_CURSOR_MODE_LOCKED && s_cached_buttons == 0 && !glfwGetWindowAttrib(s_glfw_window, GLFW_HOVERED)) {
        nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_LEAVE}); /* a drag released outside: the leave was ignored while held */
    }
}

static void glfw_scroll_callback(GLFWwindow *window, double xoffset, double yoffset) {
    (void)window;
    /* The wheel lands on the mouse: a move to the cursor first, since a bot may have left the mouse elsewhere
       and GLFW reports no position before the first cursor move. A wheel from outside brings no mouse in. */
    if (glfwGetWindowAttrib(s_glfw_window, GLFW_HOVERED)) {
        mouse_at_cursor();
    }
    /* GLFW yoffset is ±1.0 per notch with OPPOSITE Y sign to the DOM (GLFW: up=+, DOM deltaY: down=+).
     * Web is canonical, so negate yoffset to match. X already agrees (right=+ on both). */
    nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_WHEEL, .wheel = {(float)xoffset, -(float)yoffset}});
}

static void glfw_focus_callback(GLFWwindow *window, int focused) {
    (void)window;
    s_focused = focused != 0;
    if (!focused) {
        s_cached_buttons = 0;
        nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_FOCUS_LOST}); /* GLFW's synthetic key releases that follow are no-ops; the button callback drops the mouse ones */
    }
#if NT_INPUT_MAX_GAMEPADS
    nt_input_gamepad_focus(s_focused);
#endif
}

#if NT_INPUT_MAX_GAMEPADS
// #region gamepads
static uint16_t s_pad_mask; /* bit jid: connected mapped gamepad */
static uint16_t s_pad_vid[GLFW_JOYSTICK_LAST + 1];
static uint16_t s_pad_pid[GLFW_JOYSTICK_LAST + 1];

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    return -1;
}

static bool hex_le16(const char *p, uint16_t *out) {
    const int a = hex_nibble(p[0]);
    const int b = hex_nibble(p[1]);
    const int c = hex_nibble(p[2]);
    const int d = hex_nibble(p[3]);
    if (a < 0 || b < 0 || c < 0 || d < 0) {
        return false;
    }
    *out = (uint16_t)(((unsigned)a << 4U) | (unsigned)b | ((unsigned)c << 12U) | ((unsigned)d << 8U));
    return true;
}

/* GLFW formats USB/DirectInput PIDVID GUIDs as lowercase 32-char hex:
   "03000000" + LE vid (4) + "0000" + LE pid (4) + "0000" + optional bcdDevice (4) + "0000". */
static void parse_guid_vid_pid(const char *guid, uint16_t *out_vid, uint16_t *out_pid) {
    *out_vid = 0;
    *out_pid = 0;
    if (strlen(guid) != 32U || memcmp(guid, "03000000", 8) != 0 || memcmp(guid + 12, "0000", 4) != 0 || memcmp(guid + 20, "0000", 4) != 0 || memcmp(guid + 28, "0000", 4) != 0) {
        return;
    }
    uint16_t vid = 0;
    uint16_t pid = 0;
    if (hex_le16(guid + 8, &vid) && hex_le16(guid + 16, &pid) && vid != 0U && pid != 0U) {
        *out_vid = vid;
        *out_pid = pid;
    }
}

static nt_gamepad_report_t gamepad_report_from_glfw(const GLFWgamepadstate *st) {
    /* GLFW order skips GUIDE (index 8) and orders D-pad clockwise (up/right/down/left),
       unlike NT_GAMEPAD_BTN_DPAD_* (up/down/left/right). */
    static const uint16_t k_btn_bit[GLFW_GAMEPAD_BUTTON_LAST + 1] = {
        [GLFW_GAMEPAD_BUTTON_A] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH),
        [GLFW_GAMEPAD_BUTTON_B] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_EAST),
        [GLFW_GAMEPAD_BUTTON_X] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST),
        [GLFW_GAMEPAD_BUTTON_Y] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_NORTH),
        [GLFW_GAMEPAD_BUTTON_LEFT_BUMPER] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_LEFT_SHOULDER),
        [GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_RIGHT_SHOULDER),
        [GLFW_GAMEPAD_BUTTON_BACK] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_BACK),
        [GLFW_GAMEPAD_BUTTON_START] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_START),
        [GLFW_GAMEPAD_BUTTON_LEFT_THUMB] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_LEFT_STICK),
        [GLFW_GAMEPAD_BUTTON_RIGHT_THUMB] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_RIGHT_STICK),
        [GLFW_GAMEPAD_BUTTON_DPAD_UP] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_DPAD_UP),
        [GLFW_GAMEPAD_BUTTON_DPAD_RIGHT] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_DPAD_RIGHT),
        [GLFW_GAMEPAD_BUTTON_DPAD_DOWN] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_DPAD_DOWN),
        [GLFW_GAMEPAD_BUTTON_DPAD_LEFT] = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_DPAD_LEFT),
    };
    nt_gamepad_report_t r = {0};
    for (int i = 0; i <= GLFW_GAMEPAD_BUTTON_LAST; ++i) {
        if (st->buttons[i] == GLFW_PRESS) {
            r.down = (uint16_t)(r.down | k_btn_bit[i]);
        }
    }
    r.axes[NT_GAMEPAD_LEFT_X] = st->axes[GLFW_GAMEPAD_AXIS_LEFT_X];
    r.axes[NT_GAMEPAD_LEFT_Y] = st->axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
    r.axes[NT_GAMEPAD_RIGHT_X] = st->axes[GLFW_GAMEPAD_AXIS_RIGHT_X];
    r.axes[NT_GAMEPAD_RIGHT_Y] = st->axes[GLFW_GAMEPAD_AXIS_RIGHT_Y];
    r.axes[NT_GAMEPAD_LEFT_TRIGGER] = (st->axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] + 1.0F) * 0.5F;
    r.axes[NT_GAMEPAD_RIGHT_TRIGGER] = (st->axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] + 1.0F) * 0.5F;
    return r;
}

static void glfw_joystick_callback(int jid, int event) {
    const uint16_t bit = (uint16_t)(1U << (unsigned)jid);
    if (event == GLFW_CONNECTED) {
        if (!glfwJoystickIsGamepad(jid)) {
            const char *name = glfwGetJoystickName(jid);
            const char *guid = glfwGetJoystickGUID(jid);
            if (name != NULL || guid != NULL) {
                NT_LOG_INFO("unmapped joystick jid=%d name=\"%s\" guid=%s", jid, name != NULL ? name : "", guid != NULL ? guid : "");
            }
            return;
        }
        const char *guid = glfwGetJoystickGUID(jid);
        if (guid == NULL) {
            return; /* device vanished between presence polls */
        }
        parse_guid_vid_pid(guid, &s_pad_vid[jid], &s_pad_pid[jid]);
        s_pad_mask = (uint16_t)(s_pad_mask | bit);
    } else if (event == GLFW_DISCONNECTED && (s_pad_mask & bit) != 0U) {
        s_pad_mask = (uint16_t)(s_pad_mask & (uint16_t)~bit);
        nt_input_gamepad_remove((uint32_t)jid + 1U);
    }
}

static void poll_pads(void) {
    /* Sync initial focus even when nt_input_init() ran after nt_window_init(). */
    nt_input_gamepad_focus(s_focused);
    for (uint32_t mask = s_pad_mask; mask != 0U; mask &= mask - 1U) {
        const int jid = __builtin_ctz(mask);
        GLFWgamepadstate st;
        if (!glfwGetGamepadState(jid, &st)) {
            continue; /* real unplug fired glfw_joystick_callback; transient error keeps the slot */
        }
        const nt_gamepad_report_t report = gamepad_report_from_glfw(&st);
        nt_input_gamepad_feed((uint32_t)jid + 1U, s_pad_vid[jid], s_pad_pid[jid], &report);
    }
}
// #endregion
#endif

// #region cursors
typedef struct {
    nt_cursor_image_desc_t image; /* owns rgba, NULL in an empty slot: a new display scale resamples it */
    GLFWcursor *cursor;
} cursor_slot_t;

static GLFWcursor *s_system_cursors[NT_CURSOR_GAME]; /* NULL shows the arrow */
static cursor_slot_t s_cursor_slots[NT_CURSOR_MAX_GAME];
static uint32_t s_cursor; /* the chosen one */

/* The average of the source rectangle, weighted by alpha so transparent pixels do not tint the edges. */
static void average_pixels(const nt_cursor_image_desc_t *image, float x0, float y0, float x1, float y1, uint8_t out[4]) {
    float sum[4] = {0};
    for (uint32_t y = (uint32_t)y0; y < image->height && (float)y < y1; ++y) {
        const float cover_y = fminf((float)(y + 1U), y1) - fmaxf((float)y, y0);
        for (uint32_t x = (uint32_t)x0; x < image->width && (float)x < x1; ++x) {
            const uint8_t *p = &image->rgba[(((size_t)y * image->width) + x) * 4U];
            const float alpha = cover_y * (fminf((float)(x + 1U), x1) - fmaxf((float)x, x0)) * (float)p[3];
            sum[0] += alpha * (float)p[0];
            sum[1] += alpha * (float)p[1];
            sum[2] += alpha * (float)p[2];
            sum[3] += alpha;
        }
    }
    for (int c = 0; c < 3; ++c) {
        out[c] = sum[3] > 0.0F ? (uint8_t)lroundf(sum[c] / sum[3]) : 0U;
    }
    out[3] = (uint8_t)lroundf(sum[3] / ((x1 - x0) * (y1 - y0)));
}

static GLFWcursor *create_image_cursor(const nt_cursor_image_desc_t *image) {
    /* Cursor pixels are physical on Windows and X11, points on macOS and Wayland. */
    const int platform = glfwGetPlatform();
    const float scale = platform == GLFW_PLATFORM_WIN32 || platform == GLFW_PLATFORM_X11 ? g_nt_window.display_scale : 1.0F;
    const float shown = image->size * scale;
    const uint32_t width = (uint32_t)fmaxf(1.0F, roundf(shown));
    const uint32_t height = (uint32_t)fmaxf(1.0F, roundf(shown * (float)image->height / (float)image->width));

    uint8_t *pixels = (uint8_t *)malloc((size_t)width * height * 4U);
    NT_ASSERT(pixels != NULL);
    const float step_x = (float)image->width / (float)width;
    const float step_y = (float)image->height / (float)height;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            average_pixels(image, (float)x * step_x, (float)y * step_y, (float)(x + 1U) * step_x, (float)(y + 1U) * step_y, &pixels[(((size_t)y * width) + x) * 4U]);
        }
    }
    GLFWcursor *cursor =
        glfwCreateCursor(&(GLFWimage){.width = (int)width, .height = (int)height, .pixels = pixels}, (int)(image->hot_x * width / image->width), (int)(image->hot_y * height / image->height));
    free(pixels);
    if (cursor == NULL) {
        NT_LOG_WARN("cursor image %ux%u unavailable: the arrow replaces it", width, height);
    }
    return cursor;
}

static void rebuild_slot_cursor(uint32_t slot) {
    GLFWcursor *old = s_cursor_slots[slot].cursor;
    s_cursor_slots[slot].cursor = create_image_cursor(&s_cursor_slots[slot].image);
    if (s_cursor == NT_CURSOR_GAME + slot) {
        glfwSetCursor(s_glfw_window, s_cursor_slots[slot].cursor); /* before the destroy, which would show the arrow */
    }
    glfwDestroyCursor(old);
}

static void create_system_cursors(void) {
    static const int k_shapes[NT_CURSOR_GAME] = {
        [NT_CURSOR_SYSTEM_POINTER] = GLFW_POINTING_HAND_CURSOR, [NT_CURSOR_SYSTEM_CROSSHAIR] = GLFW_CROSSHAIR_CURSOR,     [NT_CURSOR_SYSTEM_TEXT] = GLFW_IBEAM_CURSOR,
        [NT_CURSOR_SYSTEM_MOVE] = GLFW_RESIZE_ALL_CURSOR,       [NT_CURSOR_SYSTEM_NOT_ALLOWED] = GLFW_NOT_ALLOWED_CURSOR,
    };
    for (uint32_t i = NT_CURSOR_SYSTEM_ARROW + 1U; i < NT_CURSOR_GAME; ++i) {
        s_system_cursors[i] = glfwCreateStandardCursor(k_shapes[i]);
        if (s_system_cursors[i] == NULL) {
            NT_LOG_WARN("system cursor %u unavailable: the arrow replaces it", i);
        }
    }
}

static void sync_display_scale(void) {
    float scale = 0.0F;
    glfwGetWindowContentScale(s_glfw_window, &scale, NULL);
    if (scale <= 0.0F || scale == g_nt_window.display_scale) { /* 0: Windows failed to tell */
        return;
    }
    g_nt_window.display_scale = scale;
    for (uint32_t i = 0; i < NT_CURSOR_MAX_GAME; ++i) {
        if (s_cursor_slots[i].image.rgba != NULL) {
            rebuild_slot_cursor(i);
        }
    }
}

void nt_window_set_cursor_image(uint32_t cursor, const nt_cursor_image_desc_t *desc) {
    nt_window_assert_cursor_image(cursor, desc);
    NT_ASSERT(s_glfw_window != NULL && "nt_window_init first");
    const uint32_t slot = cursor - NT_CURSOR_GAME;
    const size_t bytes = (size_t)desc->width * desc->height * 4U;
    uint8_t *rgba = (uint8_t *)malloc(bytes);
    NT_ASSERT(rgba != NULL);
    memcpy(rgba, desc->rgba, bytes);
    free((void *)s_cursor_slots[slot].image.rgba);
    s_cursor_slots[slot].image = *desc;
    s_cursor_slots[slot].image.rgba = rgba;
    rebuild_slot_cursor(slot);
}

void nt_window_set_cursor(uint32_t cursor) {
    NT_ASSERT(s_glfw_window != NULL && "nt_window_init first");
    NT_ASSERT(cursor < NT_CURSOR_GAME + NT_CURSOR_MAX_GAME);
    NT_ASSERT((cursor < NT_CURSOR_GAME || s_cursor_slots[cursor - NT_CURSOR_GAME].image.rgba != NULL) && "nt_window_set_cursor_image first");
    if (cursor != s_cursor) {
        s_cursor = cursor;
        glfwSetCursor(s_glfw_window, cursor < NT_CURSOR_GAME ? s_system_cursors[cursor] : s_cursor_slots[cursor - NT_CURSOR_GAME].cursor);
    }
}
// #endregion

/* ---- Helpers ---- */

static void sync_sizes(void) {
    int win_w = 0;
    int win_h = 0;
    glfwGetWindowSize(s_glfw_window, &win_w, &win_h);

    int fb_w = 0;
    int fb_h = 0;
    glfwGetFramebufferSize(s_glfw_window, &fb_w, &fb_h);

    /* Derive DPR from actual framebuffer/logical ratio, not content scale.
       Content scale may not reflect the real framebuffer size on Windows
       when the process lacks DPI awareness. */
    float device_dpr = (win_w > 0) ? (float)fb_w / (float)win_w : 1.0F;
    nt_window_apply_sizes((float)win_w, (float)win_h, device_dpr);
    sync_display_scale();
}

/* ---- Lifecycle ---- */

void nt_window_init(void) {
    if (g_nt_window.width == 0 || g_nt_window.height == 0) {
        NT_LOG_ERROR("g_nt_window width/height must be set before nt_window_init()");
        __builtin_trap();
    }

    if (!glfwInit()) {
        const char *description = NULL;
        const int code = glfwGetError(&description);
        (void)code;
        NT_LOG_ERROR("GLFW-init: code=0x%08X \"%s\"", (unsigned)code, description != NULL ? description : "");
        __builtin_trap();
    }

    /* GL 3.3 Core context */
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_RESIZABLE, g_nt_window.resizable ? GLFW_TRUE : GLFW_FALSE);
#if NT_GFX_NATIVE_GL_DEBUG
    glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, GLFW_TRUE); /* Required for reliable KHR_debug delivery. */
#endif

    const char *title = g_nt_window.title ? g_nt_window.title : "Neotolis";

    s_glfw_window = glfwCreateWindow((int)g_nt_window.width, (int)g_nt_window.height, title, NULL, NULL);
    if (!s_glfw_window) {
        const char *description = NULL;
        const int code = glfwGetError(&description);
        (void)code;
        NT_LOG_ERROR("context-create: GLFW code=0x%08X requested=3.3-core debug=%d size=%ux%u \"%s\"", (unsigned)code, NT_GFX_NATIVE_GL_DEBUG, g_nt_window.width, g_nt_window.height,
                     description != NULL ? description : "");
        glfwTerminate();
        __builtin_trap();
    }

    glfwMakeContextCurrent(s_glfw_window);
    /* The module that creates the context loads its entry points; gfx renders into it. */
    if (!gladLoadGL(glfwGetProcAddress)) {
        NT_LOG_ERROR("GL-load: failed requested=3.3-core");
        glfwTerminate();
        __builtin_trap();
    }

    /* Query initial sizes via shared DPR logic (respects max_dpr) */
    sync_sizes();
    create_system_cursors();

    /* Save initial windowed position/size for fullscreen restore */
    glfwGetWindowPos(s_glfw_window, &s_windowed_x, &s_windowed_y);
    s_windowed_w = (int)g_nt_window.width;
    s_windowed_h = (int)g_nt_window.height;
    g_nt_window.platform_handle = s_glfw_window;

    /* Register GLFW callbacks */
    s_focused = glfwGetWindowAttrib(s_glfw_window, GLFW_FOCUSED) != 0;
    s_cursor_jump = true; /* the first cursor position only sets the origin */
    glfwSetKeyCallback(s_glfw_window, glfw_key_callback);
    glfwSetCharCallback(s_glfw_window, glfw_char_callback);
    glfwSetCursorPosCallback(s_glfw_window, glfw_cursor_pos_callback);
    glfwSetCursorEnterCallback(s_glfw_window, glfw_cursor_enter_callback);
    glfwSetMouseButtonCallback(s_glfw_window, glfw_mouse_button_callback);
    glfwSetScrollCallback(s_glfw_window, glfw_scroll_callback);
    glfwSetWindowFocusCallback(s_glfw_window, glfw_focus_callback);
#if NT_INPUT_MAX_GAMEPADS
    s_pad_mask = 0;
    /* GLFW runs lazy joystick init inside glfwSetJoystickCallback before storing the callback,
       so scan already-present devices explicitly; first samples land on the first nt_window_poll. */
    glfwSetJoystickCallback(glfw_joystick_callback);
    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; ++jid) {
        if (glfwJoystickPresent(jid)) {
            glfw_joystick_callback(jid, GLFW_CONNECTED);
        }
    }
#endif

    /* Establish a known swap interval. Without this the interval depends on
       the driver default, which varies across vendors. */
    nt_window_set_vsync(NT_VSYNC_ON);
}

void nt_window_poll(void) {
    glfwPollEvents(); /* Pump OS events → callbacks apply input */
    sync_sizes();
    g_nt_window.mouse_lock = NT_MOUSE_UNLOCKED;
    if (s_cursor_mode == NT_CURSOR_MODE_LOCKED) { /* a focus loss pauses a lock: GLFW captures the cursor again on focus */
        g_nt_window.mouse_lock = s_focused ? NT_MOUSE_LOCKED : NT_MOUSE_LOCK_PENDING;
    }
#if NT_INPUT_MAX_GAMEPADS
    poll_pads();
#endif
}

void nt_window_shutdown(void) {
#if NT_INPUT_MAX_GAMEPADS
    for (uint32_t mask = s_pad_mask; mask != 0U; mask &= mask - 1U) {
        glfw_joystick_callback(__builtin_ctz(mask), GLFW_DISCONNECTED);
    }
#endif
    if (s_glfw_window) {
        glfwDestroyWindow(s_glfw_window);
        s_glfw_window = NULL;
    }
    for (uint32_t i = 0; i < NT_CURSOR_MAX_GAME; ++i) {
        free((void *)s_cursor_slots[i].image.rgba);
        s_cursor_slots[i] = (cursor_slot_t){0}; /* glfwTerminate destroys the cursors; init creates the system ones again */
    }
    s_cursor = NT_CURSOR_SYSTEM_ARROW;
    s_cursor_mode = NT_CURSOR_MODE_NORMAL;
    g_nt_window.mouse_lock = NT_MOUSE_UNLOCKED;
    s_cached_buttons = 0;
    glfwTerminate();
}

void nt_window_set_cursor_mode(nt_cursor_mode_t mode) {
    static const int k_glfw_modes[] = {GLFW_CURSOR_NORMAL, GLFW_CURSOR_HIDDEN, GLFW_CURSOR_DISABLED};
    NT_ASSERT((unsigned)mode <= NT_CURSOR_MODE_LOCKED);
    NT_ASSERT(s_glfw_window != NULL && "nt_window_init first");
    if (mode != s_cursor_mode) {
        s_cursor_mode = mode;
        glfwSetInputMode(s_glfw_window, GLFW_CURSOR, k_glfw_modes[mode]);
        glfwGetCursorPos(s_glfw_window, &s_cursor_x, &s_cursor_y); /* GLFW moved between its real and virtual cursor */
        s_cursor_jump = false;
    }
}

void nt_window_set_fullscreen(bool fullscreen) {
    /* Skip if already in the requested mode */
    bool is_currently_fullscreen = glfwGetWindowMonitor(s_glfw_window) != NULL;
    if (fullscreen == is_currently_fullscreen) {
        return;
    }

    if (fullscreen) {
        /* Save current windowed position/size ONLY if we were truly windowed */
        if (!is_currently_fullscreen) {
            glfwGetWindowPos(s_glfw_window, &s_windowed_x, &s_windowed_y);
            glfwGetWindowSize(s_glfw_window, &s_windowed_w, &s_windowed_h);
        }

        GLFWmonitor *monitor = glfwGetPrimaryMonitor();
        const GLFWvidmode *mode = glfwGetVideoMode(monitor);
        glfwSetWindowMonitor(s_glfw_window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
    } else {
        /* Restore windowed mode */
        glfwSetWindowMonitor(s_glfw_window, NULL, s_windowed_x, s_windowed_y, s_windowed_w, s_windowed_h, 0);
    }
}

void nt_window_set_text_input_mode(nt_text_input_mode_t mode) { (void)mode; /* desktop has a physical keyboard */ }

/* ---- Presentation ---- */

void nt_window_swap_buffers(void) { glfwSwapBuffers(s_glfw_window); }

void nt_window_set_vsync(nt_vsync_t mode) {
    switch (mode) {
    case NT_VSYNC_OFF:
        glfwSwapInterval(0);
        break;
    case NT_VSYNC_ADAPTIVE:
        if (glfwExtensionSupported("WGL_EXT_swap_control_tear") || glfwExtensionSupported("GLX_EXT_swap_control_tear")) {
            glfwSwapInterval(-1);
        } else {
            NT_LOG_INFO("adaptive vsync not supported, falling back to vsync on");
            glfwSwapInterval(1);
        }
        break;
    case NT_VSYNC_ON: /* fall through */
    default:
        glfwSwapInterval(1);
        break;
    }
}

/* ---- Close management ---- */

bool nt_window_should_close(void) { return glfwWindowShouldClose(s_glfw_window) != 0; }

void nt_window_request_close(void) { glfwSetWindowShouldClose(s_glfw_window, GLFW_TRUE); }
