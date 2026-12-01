#include "core/nt_platform.h"

#ifdef NT_PLATFORM_WEB

#include "core/nt_assert.h"
#include "input/nt_input_feed.h"
#include "window/nt_window.h"
#include <emscripten.h>
#include <emscripten/html5.h>

/* ---- EM_JS canvas bridge ---- */

/* clang-format off */
EM_JS(double, nt_window_js_get_dpr, (void), {
    return window.devicePixelRatio || 1.0;
})

EM_JS(double, nt_window_js_get_canvas_width, (void), {
    return Module['canvas'].clientWidth;
})

EM_JS(double, nt_window_js_get_canvas_height, (void), {
    return Module['canvas'].clientHeight;
})

EM_JS(void, nt_window_js_set_backing_size, (int w, int h), {
    var canvas = Module['canvas'];
    if (canvas.width !== w || canvas.height !== h) { /* a write clears the drawing buffer */
        canvas.width = w;
        canvas.height = h;
    }
})
/* clang-format on */

/* ---- Input events (the DOM listeners in nt_window_web_register_input call the dispatcher) ---- */

/* The JS listeners below write these enum values as numbers. */
_Static_assert(NT_INPUT_EV_KEY == 0 && NT_INPUT_EV_CHAR == 1 && NT_INPUT_EV_MOUSE_MOVE == 2 && NT_INPUT_EV_MOUSE_LEAVE == 4 && NT_INPUT_EV_CONTACT_DOWN == 5 && NT_INPUT_EV_CONTACT_MOVE == 6 &&
                   NT_INPUT_EV_CONTACT_UP == 7 && NT_INPUT_EV_WHEEL == 8 && NT_INPUT_EV_FOCUS_LOST == 9 && NT_INPUT_EV_POINTER_CANCEL == 10,
               "EV_* in nt_window_web_register_input");
_Static_assert(NT_CURSOR_HIDDEN == 1 && NT_CURSOR_LOCKED == 2 && NT_MOUSE_UNLOCKED == 0 && NT_MOUSE_LOCK_PENDING == 1 && NT_MOUSE_LOCKED == 2,
               "cursor modes and lock states in nt_window_web_register_input");
_Static_assert(NT_POINTER_MOUSE == 0 && NT_POINTER_TOUCH == 1 && NT_POINTER_PEN == 2, "the contact type in nt_window_web_register_input");
_Static_assert(NT_TEXT_INPUT_URL == 3 && NT_TEXT_INPUT_PASSWORD == 4, "modes in nt_window_js_set_text_input_mode");

/* One DOM event: kind = nt_input_event_kind_t, a..f its fields. CSS coordinates map with the last
   poll's DPR, fractional, so a sub-pixel move is kept. */
EMSCRIPTEN_KEEPALIVE void nt_window_web_on_input(int kind, double a, double b, double c, double d, double e, double f) {
    const float scale = g_nt_window.dpr;
    nt_input_event_t ev = {.kind = (uint8_t)kind};
    switch ((nt_input_event_kind_t)kind) {
    case NT_INPUT_EV_KEY:
        ev.key.key = (uint8_t)a;
        ev.key.down = b != 0.0;
        break;
    case NT_INPUT_EV_CHAR:
        ev.cp = (uint32_t)a;
        break;
    case NT_INPUT_EV_MOUSE_MOVE:
        ev.mouse.x = (float)a * scale;
        ev.mouse.y = (float)b * scale;
        ev.mouse.buttons = (uint8_t)c;
        ev.mouse.jump = d != 0.0;
        ev.mouse.relative_dx = (float)e; /* browser movement units, unscaled */
        ev.mouse.relative_dy = (float)f;
        break;
    case NT_INPUT_EV_CONTACT_DOWN:
    case NT_INPUT_EV_CONTACT_MOVE:
    case NT_INPUT_EV_CONTACT_UP:
    case NT_INPUT_EV_POINTER_CANCEL:
        ev.contact.id = (uint32_t)(int32_t)a; /* pointerId is a signed long */
        ev.contact.x = (float)b * scale;
        ev.contact.y = (float)c * scale;
        ev.contact.pressure = (float)d;
        ev.contact.type = (uint8_t)e;
        ev.contact.buttons = (uint8_t)f;
        break;
    case NT_INPUT_EV_WHEEL:
        ev.wheel.dx = (float)a;
        ev.wheel.dy = (float)b;
        break;
    default:
        break; /* MOUSE_LEAVE and FOCUS_LOST carry nothing; the core asserts an unknown kind */
    }
    nt_input_feed(ev);
}

/* ---- Input event registration ---- */

/* KeyboardEvent.code (the physical key, layout-independent) of each nt_key_t. */
static const char *const k_dom_codes[NT_KEY_COUNT] = {
    [NT_KEY_A] = "KeyA",
    [NT_KEY_B] = "KeyB",
    [NT_KEY_C] = "KeyC",
    [NT_KEY_D] = "KeyD",
    [NT_KEY_E] = "KeyE",
    [NT_KEY_F] = "KeyF",
    [NT_KEY_G] = "KeyG",
    [NT_KEY_H] = "KeyH",
    [NT_KEY_I] = "KeyI",
    [NT_KEY_J] = "KeyJ",
    [NT_KEY_K] = "KeyK",
    [NT_KEY_L] = "KeyL",
    [NT_KEY_M] = "KeyM",
    [NT_KEY_N] = "KeyN",
    [NT_KEY_O] = "KeyO",
    [NT_KEY_P] = "KeyP",
    [NT_KEY_Q] = "KeyQ",
    [NT_KEY_R] = "KeyR",
    [NT_KEY_S] = "KeyS",
    [NT_KEY_T] = "KeyT",
    [NT_KEY_U] = "KeyU",
    [NT_KEY_V] = "KeyV",
    [NT_KEY_W] = "KeyW",
    [NT_KEY_X] = "KeyX",
    [NT_KEY_Y] = "KeyY",
    [NT_KEY_Z] = "KeyZ",
    [NT_KEY_0] = "Digit0",
    [NT_KEY_1] = "Digit1",
    [NT_KEY_2] = "Digit2",
    [NT_KEY_3] = "Digit3",
    [NT_KEY_4] = "Digit4",
    [NT_KEY_5] = "Digit5",
    [NT_KEY_6] = "Digit6",
    [NT_KEY_7] = "Digit7",
    [NT_KEY_8] = "Digit8",
    [NT_KEY_9] = "Digit9",
    [NT_KEY_ARROW_UP] = "ArrowUp",
    [NT_KEY_ARROW_DOWN] = "ArrowDown",
    [NT_KEY_ARROW_LEFT] = "ArrowLeft",
    [NT_KEY_ARROW_RIGHT] = "ArrowRight",
    [NT_KEY_SPACE] = "Space",
    [NT_KEY_ENTER] = "Enter",
    [NT_KEY_ESCAPE] = "Escape",
    [NT_KEY_TAB] = "Tab",
    [NT_KEY_BACKSPACE] = "Backspace",
    [NT_KEY_LSHIFT] = "ShiftLeft",
    [NT_KEY_RSHIFT] = "ShiftRight",
    [NT_KEY_LCTRL] = "ControlLeft",
    [NT_KEY_RCTRL] = "ControlRight",
    [NT_KEY_LALT] = "AltLeft",
    [NT_KEY_RALT] = "AltRight",
    [NT_KEY_LMETA] = "MetaLeft",
    [NT_KEY_RMETA] = "MetaRight",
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
    [NT_KEY_DELETE] = "Delete",
    [NT_KEY_INSERT] = "Insert",
    [NT_KEY_HOME] = "Home",
    [NT_KEY_END] = "End",
    [NT_KEY_PAGE_UP] = "PageUp",
    [NT_KEY_PAGE_DOWN] = "PageDown",
    [NT_KEY_MINUS] = "Minus",
    [NT_KEY_EQUAL] = "Equal",
    [NT_KEY_BACKQUOTE] = "Backquote",
    [NT_KEY_BRACKET_LEFT] = "BracketLeft",
    [NT_KEY_BRACKET_RIGHT] = "BracketRight",
    [NT_KEY_BACKSLASH] = "Backslash",
    [NT_KEY_SEMICOLON] = "Semicolon",
    [NT_KEY_QUOTE] = "Quote",
    [NT_KEY_COMMA] = "Comma",
    [NT_KEY_PERIOD] = "Period",
    [NT_KEY_SLASH] = "Slash",
    [NT_KEY_NUMPAD_0] = "Numpad0",
    [NT_KEY_NUMPAD_1] = "Numpad1",
    [NT_KEY_NUMPAD_2] = "Numpad2",
    [NT_KEY_NUMPAD_3] = "Numpad3",
    [NT_KEY_NUMPAD_4] = "Numpad4",
    [NT_KEY_NUMPAD_5] = "Numpad5",
    [NT_KEY_NUMPAD_6] = "Numpad6",
    [NT_KEY_NUMPAD_7] = "Numpad7",
    [NT_KEY_NUMPAD_8] = "Numpad8",
    [NT_KEY_NUMPAD_9] = "Numpad9",
    [NT_KEY_NUMPAD_ENTER] = "NumpadEnter",
    [NT_KEY_NUMPAD_ADD] = "NumpadAdd",
    [NT_KEY_NUMPAD_SUBTRACT] = "NumpadSubtract",
    [NT_KEY_NUMPAD_MULTIPLY] = "NumpadMultiply",
    [NT_KEY_NUMPAD_DIVIDE] = "NumpadDivide",
    [NT_KEY_NUMPAD_DECIMAL] = "NumpadDecimal",
};

EM_JS_DEPS(nt_window_web, "$UTF8ToString")

/* One closure owns the listeners and their shared state. Its source is one string literal, longer than
   the C99 portability minimum; clang and Emscripten have no such limit. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Woverlength-strings"
/* clang-format off */
EM_JS(void, nt_window_web_register_input, (const char *const *codes, int count, int *mouse_lock), {
    var canvas = Module['canvas'];

    var keyMap = {}; /* KeyboardEvent.code -> nt_key_t */
    for (var k = 0; k < count; k++) {
        keyMap[UTF8ToString(HEAPU32[(codes >> 2) + k])] = k;
    }

    /* Keys that need preventDefault to avoid browser defaults */
    var preventSet = {
        "Space": 1, "Tab": 1,
        "ArrowUp": 1, "ArrowDown": 1, "ArrowLeft": 1, "ArrowRight": 1,
        "F1": 1, "F2": 1, "F3": 1, "F4": 1,
        "F6": 1, "F7": 1, "F8": 1, "F9": 1, "F10": 1,
        "Slash": 1, "Quote": 1 /* Firefox quick find */
    };

    /* macOS sends no keyup for a key released while Cmd is held: Cmd's keyup releases them. */
    var pressedWithMeta = [];

    /* Cached canvas rect — updated on resize */
    var rect = canvas.getBoundingClientRect();
    new ResizeObserver(function() {
        rect = canvas.getBoundingClientRect();
        if (document.pointerLockElement === canvas) placeLocked(); /* the locked mouse follows the center */
    }).observe(canvas);

    /* Each event applies to nt_input's next frame as it fires; the published frame changes only at
       nt_input_poll. */
    var onInput = Module['_nt_window_web_on_input'];
    /* nt_input_event_kind_t (input/nt_input_feed.h) */
    var EV_KEY = 0, EV_CHAR = 1, EV_MOUSE_MOVE = 2, EV_MOUSE_LEAVE = 4, EV_CONTACT_DOWN = 5, EV_CONTACT_MOVE = 6,
        EV_CONTACT_UP = 7, EV_WHEEL = 8, EV_FOCUS_LOST = 9, EV_POINTER_CANCEL = 10;
    function ev(t, a, b, c, d, e, f) {
        onInput(t, a || 0, b || 0, c || 0, d || 0, e || 0, f || 0);
    }

    /* Keyboard events */
    canvas.addEventListener("keydown", function(e) {
        /* OS auto-repeat (e.repeat) pushes no key event: the field's own timer repeats nav/edit
           keys from is_down. */
        if (!e.repeat) {
            var k = keyMap[e.code];
            if (k !== undefined) {
                ev(EV_KEY, k, 1);
                if (e.metaKey && e.key !== "Meta") {
                    pressedWithMeta.push(k);
                }
            }
        }
        var activation = navigator['userActivation'];
        if (!e.repeat && e.key !== "Escape" && e.key !== "Shift" && !e.altKey && !e.ctrlKey && !e.metaKey && (!activation || activation['isActive'])) {
            requestLock(1); /* only a key the browser counts as activation (not Escape or a lone Shift); Alt+Tab must not grab the mouse */
        }
        /* Typed character: e.key is a single printable codepoint (not "Enter"/"ArrowUp"/...).
           Array.from counts CODEPOINTS, so a non-BMP char (e.key.length 2 surrogate pair) still
           passes -- typed text is UTF-32. Exclude Ctrl/Cmd shortcuts so Ctrl+A does not type 'a'. No
           glfwSetCharCallback on web; this hand-rolled path is the char source. Emitted on e.repeat
           too so a held key types a run, matching native GLFW char-repeat. */
        if (Array.from(e.key).length === 1 && !e.ctrlKey && !e.metaKey) {
            ev(EV_CHAR, e.key.codePointAt(0));
        }
        if (preventSet[e.code]) {
            e.preventDefault();
        }
    });

    canvas.addEventListener("keyup", function(e) {
        var k = keyMap[e.code];
        if (k !== undefined) {
            ev(EV_KEY, k, 0);
        }
        if (e.key === "Meta") {
            pressedWithMeta.forEach(function(held) { ev(EV_KEY, held, 0); });
            pressedWithMeta.length = 0;
        }
    });

    /* Blur: held input releases in order with the events around it. The window too: a browser that
       keeps the canvas focused across an app or tab switch still blurs the window; a second loss is a no-op. */
    function focusLost() {
        ev(EV_FOCUS_LOST);
        pressedWithMeta.length = 0;
        mouseId = null; /* the release may land outside; a held capture or the next wheel must not press again */
        mouseButtons = 0;
    }
    canvas.addEventListener("blur", focusLost);
    window.addEventListener("blur", focusLost);

    /* Pointer events — pass CSS-relative coords, C maps with engine DPR. Every mouse press, release and
       move is a move with the buttons (a release keeps the mouse), a leave is its own event; touch and
       pen are contacts. The buttons
       count only from a press on the canvas until they are all up, like a native window: a drag from
       outside never presses, and a cancel or a blur never leaves a button stuck. */
    var mouseId = null; /* the pointerId of the press on the canvas */
    var mouseButtons = 0; /* the held engine buttons, for a placement without a DOM event */
    var wasLocked = false;
    function mouseMove(e, buttons) {
        if (!buttons) mouseId = null; /* a held back button keeps the press on the canvas */
        mouseButtons = buttons & 7; /* back/forward are not engine buttons */
        /* A locked mouse stays at the canvas center and moves only relatively; a lock boundary places it. */
        var locked = document.pointerLockElement === canvas;
        ev(EV_MOUSE_MOVE, locked ? rect.width / 2 : e.clientX - rect.left, locked ? rect.height / 2 : e.clientY - rect.top,
           mouseButtons, locked !== wasLocked, e.movementX, e.movementY);
        wasLocked = locked;
    }
    function placeLocked() {
        ev(EV_MOUSE_MOVE, rect.width / 2, rect.height / 2, mouseButtons, 1); /* a still mouse sends no move */
        wasLocked = true;
    }

    function ownedButtons(e) {
        return mouseId !== null ? e.buttons : 0;
    }

    function isContact(e) {
        return e.pointerType === "touch" || e.pointerType === "pen";
    }

    function contact(type, e) {
        ev(type, e.pointerId, e.clientX - rect.left, e.clientY - rect.top,
           e.pressure, e.pointerType === "pen" ? 2 : 1, e.buttons & 7);
    }

    canvas.addEventListener("pointerdown", function(e) {
        canvas.focus();
        if (!document.pointerLockElement) canvas.setPointerCapture(e.pointerId); /* a lock already routes the mouse here */
        if (isContact(e)) {
            contact(EV_CONTACT_DOWN, e);
        } else {
            mouseId = e.pointerId;
            mouseMove(e, e.buttons);
            requestLock(1); /* only a mouse press asks: a touch device has no mouse to lock */
        }
        e.preventDefault();
    });

    canvas.addEventListener("pointermove", function(e) {
        if (isContact(e)) {
            contact(EV_CONTACT_MOVE, e);
        } else {
            mouseMove(e, ownedButtons(e));
        }
    });

    canvas.addEventListener("pointerup", function(e) {
        if (isContact(e)) {
            contact(EV_CONTACT_UP, e);
        } else {
            mouseMove(e, ownedButtons(e));
        }
        e.preventDefault();
    });

    canvas.addEventListener("pointercancel", function(e) {
        if (isContact(e)) {
            contact(EV_POINTER_CANCEL, e);
        } else {
            mouseId = null;
            mouseButtons = 0;
            ev(EV_POINTER_CANCEL); /* type 0: the mouse */
        }
        e.preventDefault();
    });

    canvas.addEventListener("pointerleave", function(e) {
        if (!isContact(e) && document.pointerLockElement !== canvas) {
            ev(EV_MOUSE_LEAVE);
            if (mouseId !== null && !canvas.hasPointerCapture(mouseId)) canvas.setPointerCapture(mouseId); /* Chrome can drop the capture taken back as a lock ends */
        }
    });

    /* Wheel event (passive: false for preventDefault). Normalize to the nt_input NOTCH unit
     * (1.0 == one detent) so wheel strength is platform-independent. deltaMode: 0 = pixels
     * (~120/notch), 1 = lines (~3/notch), 2 = pages (1 page ~ 1 notch). Trackpads send small
     * pixel deltas -> fractional notches. */
    var WHEEL_PX_PER_NOTCH = 120.0;
    var WHEEL_LINES_PER_NOTCH = 3.0;
    canvas.addEventListener("wheel", function(e) {
        var dx = e.deltaX;
        var dy = e.deltaY;
        if (e.deltaMode === 1) {
            dx /= WHEEL_LINES_PER_NOTCH;
            dy /= WHEEL_LINES_PER_NOTCH;
        } else if (e.deltaMode === 2) {
            dx = Math.sign(dx);
            dy = Math.sign(dy);
        } else {
            dx /= WHEEL_PX_PER_NOTCH;
            dy /= WHEEL_PX_PER_NOTCH;
        }
        mouseMove(e, ownedButtons(e)); /* the wheel lands on the mouse at the cursor: a bot may have left it elsewhere */
        ev(EV_WHEEL, dx, dy);
        e.preventDefault();
    }, {passive: false});

    /* Disable browser touch gestures on canvas */
    canvas.style.touchAction = "none";

    /* Cursor modes. Browsers grant a lock only inside a user gesture: a request asks at once while the
       page still has activation (the frame after a click), otherwise at the next mouse or key press on
       the canvas. When the browser ends or refuses the lock, the mode returns to normal. The status is
       an nt_mouse_lock_t. */
    var wantLock = false;
    var held = false;    /* the canvas holds the lock: pointerlockchange also reports other elements */
    var exiting = false; /* the engine asked to unlock: that unlock is no browser end */
    var requested = 0;   /* the request in flight: 1 in a gesture, 2 on activation alone (Safari refuses that one) */
    function publish() {
        HEAPU32[mouse_lock >> 2] = !wantLock ? 0 : !exiting && document.pointerLockElement === canvas ? 2 : 1;
    }
    function exitLock() {
        exiting = true;
        document.exitPointerLock();
    }
    function requestLock(kind) {
        if (wantLock && !requested && document.pointerLockElement !== canvas) {
            requested = kind;
            var request = canvas.requestPointerLock();
            if (request) request.catch(function() {}); /* pointerlockerror reports the refusal */
        }
    }
    document.addEventListener("pointerlockchange", function() {
        var locked = document.pointerLockElement === canvas;
        var lost = held && !locked;
        held = locked;
        if (locked) requested = 0;
        if (locked && !wantLock) exitLock(); /* granted after the game left the locked mode */
        else if (locked) placeLocked();
        else if (lost && exiting) exiting = false;
        else if (lost) wantLock = false; /* the browser ended the lock (Escape, focus loss) */
        publish();
        if (!document.pointerLockElement && mouseId !== null) canvas.setPointerCapture(mouseId); /* the lock took a held drag's capture */
    });
    document.addEventListener("pointerlockerror", function() {
        if (requested === 1) wantLock = false; /* refused in a gesture; a refused activation waits for one */
        requested = 0;
        publish();
    });
    Module['ntSetCursorMode'] = function(mode) {
        canvas.style.cursor = mode === 1 ? "none" : "";
        var wanted = wantLock;
        wantLock = mode === 2 && !!canvas.requestPointerLock; /* no Pointer Lock API refuses at once */
        if (requested && wantLock && !wanted) requested = 2; /* asked again: the old request's refusal must not end this one */
        if (!wantLock && document.pointerLockElement === canvas) exitLock();
        var activation = navigator['userActivation'];
        if (activation && activation['isActive']) requestLock(2);
        publish();
    };
})
/* clang-format on */
#pragma clang diagnostic pop

/* ---- Helpers ---- */

static void sync_sizes(void) {
    nt_window_apply_sizes((float)nt_window_js_get_canvas_width(), (float)nt_window_js_get_canvas_height(), (float)nt_window_js_get_dpr());
    nt_window_js_set_backing_size((int)g_nt_window.fb_width, (int)g_nt_window.fb_height);
}

/* ---- Lifecycle ---- */

static int s_mouse_lock; /* nt_mouse_lock_t, written by the DOM listeners */

static bool s_registered;

void nt_window_init(void) {
    NT_ASSERT(!s_registered && "the DOM listeners are never removed: init once per page");
    s_registered = true;
    sync_sizes();
    for (int k = 0; k < NT_KEY_COUNT; k++) {
        NT_ASSERT(k_dom_codes[k] != NULL && "every nt_key_t has a DOM code");
    }
    nt_window_web_register_input(k_dom_codes, NT_KEY_COUNT, &s_mouse_lock);
}

void nt_window_poll(void) {
    sync_sizes();
    g_nt_window.mouse_lock = (nt_mouse_lock_t)s_mouse_lock;
}

void nt_window_shutdown(void) { /* No-op on web */ }

/* clang-format off */
EM_JS(void, nt_window_js_set_cursor_mode, (int mode), {
    Module['ntSetCursorMode'](mode);
})
/* clang-format on */

void nt_window_set_cursor_mode(nt_cursor_mode_t mode) {
    NT_ASSERT((unsigned)mode <= NT_CURSOR_LOCKED);
    NT_ASSERT(s_registered && "nt_window_init first");
    nt_window_js_set_cursor_mode((int)mode); /* the page owns the mode: the browser may end it */
}

void nt_window_set_fullscreen(bool fullscreen) {
    /* Browser requires a user gesture (click/key) on the call stack for this
       to succeed. Calling outside a gesture handler is silently ignored. */
    if (fullscreen) {
        emscripten_request_fullscreen("#canvas", true);
    } else {
        emscripten_exit_fullscreen();
    }
}

/* ---- Soft-keyboard hint ---- */

/* clang-format off */
EM_JS(void, nt_window_js_set_text_input_mode, (int mode), {
    var modes = ['text', 'numeric', 'email', 'url', 'text'];
    var el = Module['canvas'] || document.activeElement;
    if (!el) { return; }
    el.setAttribute('inputmode', modes[mode] || 'text');
    if (mode === 4 /* NT_TEXT_INPUT_PASSWORD */) {
        el.setAttribute('type', 'password');
    } else {
        el.removeAttribute('type');
    }
})
/* clang-format on */

/* The focused field declares its mode every frame; touch the DOM only on a change. -1 = nothing
 * written yet, so the first call also replaces attributes the page shipped with. */
static int s_text_input_mode = -1;

void nt_window_set_text_input_mode(nt_text_input_mode_t mode) {
    if ((int)mode != s_text_input_mode) {
        s_text_input_mode = (int)mode;
        nt_window_js_set_text_input_mode((int)mode);
    }
}

/* ---- Presentation ---- */

void nt_window_swap_buffers(void) { /* No-op: browser swaps after rAF return */ }

void nt_window_set_vsync(nt_vsync_t mode) { (void)mode; /* No-op: browser controls vsync */ }

/* ---- Close management ---- */

bool nt_window_should_close(void) { return false; /* Web apps don't close via window API */ }

void nt_window_request_close(void) { /* No-op on web */ }

#else
typedef int nt_window_web_unused;
#endif /* NT_PLATFORM_WEB */
