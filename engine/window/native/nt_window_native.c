#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "core/nt_assert.h"
#include "input/nt_input_feed.h"
#include "log/nt_log.h"
#include "window/nt_window.h"

static GLFWwindow *s_glfw_window = NULL;

/* ---- Pre-fullscreen size for restore ---- */
static int s_windowed_x;
static int s_windowed_y;
static int s_windowed_w;
static int s_windowed_h;

/* ---- Mouse tracking ---- */

static uint8_t s_cached_buttons;
static nt_cursor_mode_t s_cursor_mode;
static bool s_cursor_jump; /* the next cursor position is placed, not moved: it only sets the origin */
static double s_cursor_x;  /* the last cursor position, the origin of relative motion */
static double s_cursor_y;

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
   virtual and unbounded: the mouse stays at the framebuffer center and moves only relatively. */
static void mouse_at(double xpos, double ypos) {
    const bool locked = s_cursor_mode == NT_CURSOR_LOCKED;
    const nt_input_event_t e = {.kind = NT_INPUT_EV_MOUSE_MOVE,
                                .mouse = {.x = locked ? (float)g_nt_window.fb_width * 0.5F : (float)xpos * g_nt_window.dpr,
                                          .y = locked ? (float)g_nt_window.fb_height * 0.5F : (float)ypos * g_nt_window.dpr,
                                          .buttons = s_cached_buttons,
                                          .jump = s_cursor_jump,
                                          .relative_dx = (float)(xpos - s_cursor_x),
                                          .relative_dy = (float)(ypos - s_cursor_y)}};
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
    if (s_cursor_mode == NT_CURSOR_LOCKED) {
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
    if (s_cursor_mode != NT_CURSOR_LOCKED && s_cached_buttons == 0 && !glfwGetWindowAttrib(s_glfw_window, GLFW_HOVERED)) {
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
    if (!focused) {
        s_cached_buttons = 0;
        nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_FOCUS_LOST}); /* GLFW's synthetic key releases that follow are no-ops; the button callback drops the mouse ones */
    } else if (s_cursor_mode == NT_CURSOR_LOCKED) {
        s_cursor_jump = true;
        mouse_at_cursor(); /* GLFW recaptured the cursor; raw motion drops its recentering move */
    }
}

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

    /* Query initial sizes via shared DPR logic (respects max_dpr) */
    sync_sizes();

    /* Save initial windowed position/size for fullscreen restore */
    glfwGetWindowPos(s_glfw_window, &s_windowed_x, &s_windowed_y);
    s_windowed_w = (int)g_nt_window.width;
    s_windowed_h = (int)g_nt_window.height;
    g_nt_window.platform_handle = s_glfw_window;

    /* Register GLFW callbacks */
    s_cursor_jump = true; /* the first cursor position only sets the origin */
    glfwSetKeyCallback(s_glfw_window, glfw_key_callback);
    glfwSetCharCallback(s_glfw_window, glfw_char_callback);
    glfwSetCursorPosCallback(s_glfw_window, glfw_cursor_pos_callback);
    glfwSetCursorEnterCallback(s_glfw_window, glfw_cursor_enter_callback);
    glfwSetMouseButtonCallback(s_glfw_window, glfw_mouse_button_callback);
    glfwSetScrollCallback(s_glfw_window, glfw_scroll_callback);
    glfwSetWindowFocusCallback(s_glfw_window, glfw_focus_callback);
    if (glfwRawMouseMotionSupported()) {
        glfwSetInputMode(s_glfw_window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE); /* GLFW applies it only to a locked cursor */
    }

    /* Establish a known swap interval. Without this the interval depends on
       the driver default, which varies across vendors. */
    nt_window_set_vsync(NT_VSYNC_ON);
}

/* A focus loss pauses a lock: GLFW keeps the mode and captures the cursor again on focus. */
static nt_mouse_lock_t lock_status(void) {
    if (s_cursor_mode != NT_CURSOR_LOCKED) {
        return NT_MOUSE_UNLOCKED;
    }
    return glfwGetWindowAttrib(s_glfw_window, GLFW_FOCUSED) ? NT_MOUSE_LOCKED : NT_MOUSE_LOCK_PENDING;
}

void nt_window_poll(void) {
    const uint32_t fb_width = g_nt_window.fb_width;
    const uint32_t fb_height = g_nt_window.fb_height;
    glfwPollEvents(); /* Pump OS events → callbacks apply input */
    sync_sizes();
    g_nt_window.mouse_lock = lock_status();
    if (g_nt_window.mouse_lock == NT_MOUSE_LOCKED && (g_nt_window.fb_width != fb_width || g_nt_window.fb_height != fb_height)) {
        s_cursor_jump = true;
        mouse_at_cursor(); /* the locked mouse follows the center */
    }
}

void nt_window_shutdown(void) {
    if (s_glfw_window) {
        glfwDestroyWindow(s_glfw_window);
        s_glfw_window = NULL;
    }
    s_cursor_mode = NT_CURSOR_NORMAL;
    g_nt_window.mouse_lock = NT_MOUSE_UNLOCKED;
    s_cached_buttons = 0;
    glfwTerminate();
}

void nt_window_set_cursor_mode(nt_cursor_mode_t mode) {
    static const int k_glfw_modes[] = {GLFW_CURSOR_NORMAL, GLFW_CURSOR_HIDDEN, GLFW_CURSOR_DISABLED};
    NT_ASSERT((unsigned)mode <= NT_CURSOR_LOCKED);
    NT_ASSERT(s_glfw_window != NULL && "nt_window_init first");
    if (mode != s_cursor_mode) {
        s_cursor_mode = mode;
        glfwSetInputMode(s_glfw_window, GLFW_CURSOR, k_glfw_modes[mode]);
        s_cursor_jump = true; /* GLFW moves the cursor between its real and virtual positions */
        if (glfwGetWindowAttrib(s_glfw_window, mode == NT_CURSOR_LOCKED ? GLFW_FOCUSED : GLFW_HOVERED)) {
            mouse_at_cursor(); /* place the mouse now: a still mouse sends no move; an unfocused lock waits for the focus */
        } else if (mode != NT_CURSOR_LOCKED && s_cached_buttons == 0) {
            nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_LEAVE}); /* the unlocked cursor came back outside */
        }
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
