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
_Static_assert(NT_CURSOR_MODE_HIDDEN == 1 && NT_CURSOR_MODE_LOCKED == 2 && NT_MOUSE_UNLOCKED == 0 && NT_MOUSE_LOCK_PENDING == 1 && NT_MOUSE_LOCKED == 2,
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
        ev.mouse.relative_dx = (float)d; /* browser movement units, unscaled */
        ev.mouse.relative_dy = (float)e;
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
        if (!e.repeat && e.key !== "Escape" && !e.shiftKey && !e.altKey && !e.ctrlKey && !e.metaKey) {
            requestLock(true); /* Escape is no user activation; a shortcut such as Alt+Tab must not grab the mouse */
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
    }
    canvas.addEventListener("blur", focusLost);
    window.addEventListener("blur", focusLost);

    /* Pointer events — pass CSS-relative coords, C maps with engine DPR. Every mouse press, release and
       move is a move with the buttons (a release keeps the mouse), a leave is its own event; touch and
       pen are contacts. The buttons
       count only from a press on the canvas until they are all up, like a native window: a drag from
       outside never presses, and a cancel or a blur never leaves a button stuck. */
    var mouseId = null; /* the pointerId of the press on the canvas */
    var mouseX = 0, mouseY = 0;
    function mouseMove(e, buttons) {
        if (!buttons) mouseId = null; /* a held back button keeps the press on the canvas */
        /* A locked pointer keeps its place (browsers report no position then); only the device motion counts. */
        var locked = document.pointerLockElement === canvas;
        if (!locked) {
            mouseX = e.clientX - rect.left;
            mouseY = e.clientY - rect.top;
        }
        ev(EV_MOUSE_MOVE, mouseX, mouseY, buttons & 7 /* back/forward are not engine buttons */,
           locked ? e.movementX : 0, locked ? e.movementY : 0);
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
            requestLock(true); /* only a mouse press asks: a touch device has no mouse to lock */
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

    /* Cursor modes: ask at once while the page has user activation, else at the next press on the canvas.
       A refusal in a gesture ends the mode; one on activation alone (Safari) waits for the next gesture. */
    var wantLock = false;
    var pending = 0; /* the request in flight: 1 asked in a gesture, 2 on activation alone */
    function locked() {
        return document.pointerLockElement === canvas;
    }
    function publish() {
        HEAPU32[mouse_lock >> 2] = !wantLock ? 0 : locked() ? 2 : 1; /* nt_mouse_lock_t */
    }
    function requestLock(gesture) {
        if (!wantLock || pending || locked()) return;
        pending = gesture ? 1 : 2;
        var request = canvas.requestPointerLock();
        if (request) request.catch(function() {}); /* pointerlockerror reports a refusal; Firefox returns no promise */
    }
    document.addEventListener("pointerlockerror", function() {
        if (pending === 1) wantLock = false; /* refused in a gesture: an iframe without allow-pointer-lock */
        pending = 0;
        publish();
    });
    document.addEventListener("pointerlockchange", function() {
        pending = 0;
        if (locked() && !wantLock) document.exitPointerLock(); /* granted after the game left the locked mode */
        else if (!locked()) wantLock = false; /* the browser ended the lock (Escape, focus loss) */
        publish();
        if (!document.pointerLockElement && mouseId !== null) canvas.setPointerCapture(mouseId); /* the lock took a held drag's capture */
    });
    var cursorHidden = false;
    var cursor = "default"; /* the CSS value of the chosen cursor */
    function showCursor() {
        canvas.style.cursor = "default"; /* a browser drops a value it does not know and would keep the last one */
        canvas.style.cursor = cursorHidden ? "none" : cursor;
    }
    Module['ntSetCursor'] = function(css) {
        cursor = css;
        showCursor();
    };
    Module['ntSetCursorMode'] = function(mode) {
        cursorHidden = mode === 1;
        showCursor();
        wantLock = mode === 2 && !!canvas.requestPointerLock; /* no Pointer Lock API: refused at once */
        if (!wantLock && locked()) document.exitPointerLock();
        var activation = navigator['userActivation'];
        if (activation && activation['isActive']) requestLock(false);
        publish();
    };
})
/* clang-format on */
#pragma clang diagnostic pop

/* ---- Gamepads (opt-in: NT_INPUT_MAX_GAMEPADS=0 builds no bridge or listeners) ---- */

#if NT_INPUT_MAX_GAMEPADS
// #region gamepads
_Static_assert(NT_GAMEPAD_BTN_SOUTH == 0 && NT_GAMEPAD_BTN_EAST == 1 && NT_GAMEPAD_BTN_WEST == 2 && NT_GAMEPAD_BTN_NORTH == 3 && NT_GAMEPAD_BTN_LEFT_SHOULDER == 4 &&
                   NT_GAMEPAD_BTN_RIGHT_SHOULDER == 5 && NT_GAMEPAD_BTN_BACK == 6 && NT_GAMEPAD_BTN_START == 7 && NT_GAMEPAD_BTN_LEFT_STICK == 8 && NT_GAMEPAD_BTN_RIGHT_STICK == 9 &&
                   NT_GAMEPAD_BTN_DPAD_UP == 10 && NT_GAMEPAD_BTN_DPAD_DOWN == 11 && NT_GAMEPAD_BTN_DPAD_LEFT == 12 && NT_GAMEPAD_BTN_DPAD_RIGHT == 13 && NT_GAMEPAD_BUTTON_COUNT == 14,
               "BTN_MAP in nt_window_web_register_gamepads");
_Static_assert(NT_GAMEPAD_LEFT_X == 0 && NT_GAMEPAD_LEFT_Y == 1 && NT_GAMEPAD_RIGHT_X == 2 && NT_GAMEPAD_RIGHT_Y == 3 && NT_GAMEPAD_LEFT_TRIGGER == 4 && NT_GAMEPAD_RIGHT_TRIGGER == 5 &&
                   NT_GAMEPAD_AXIS_COUNT == 6,
               "axes order in nt_window_web_on_gamepad_sample");

static int s_gamepad_poll_needed; /* written by JS via HEAPU32; 0 skips WASM->JS crossing on idle frames */

EMSCRIPTEN_KEEPALIVE void nt_window_web_on_gamepad_focus(int focused) { nt_input_gamepad_focus(focused != 0); }

EMSCRIPTEN_KEEPALIVE void nt_window_web_on_gamepad_sample(uint32_t device, uint32_t vid_pid, uint32_t down, float lx, float ly, float rx, float ry, float lt, float rt) {
    const nt_gamepad_report_t report = {.axes = {lx, ly, rx, ry, lt, rt}, .down = (uint16_t)down};
    nt_input_gamepad_feed(device, (uint16_t)(vid_pid >> 16U), (uint16_t)(vid_pid & 0xFFFFU), &report);
}

EMSCRIPTEN_KEEPALIVE void nt_window_web_on_gamepad_remove(uint32_t device) { nt_input_gamepad_remove(device); }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Woverlength-strings"
/* clang-format off */
EM_JS(void, nt_window_web_register_gamepads, (int *poll_flag), {
    if (!navigator.getGamepads) {
        HEAPU32[poll_flag >> 2] = 0;
        return;
    }

    var canvas = Module['canvas'];
    /* W3C Standard Gamepad button indices for NT_GAMEPAD_BTN_* bits 0..13; 6/7 are analog triggers, 16 (guide) ignored. */
    var BTN_MAP = [0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15];
    var RE_CHROME = new RegExp("[(](?:[^()]*[ \t])?Vendor:[ \t]*([0-9a-fA-F]{4})[ \t]+Product:[ \t]*([0-9a-fA-F]{4})[)]$");
    var RE_FIREFOX = new RegExp("^([0-9a-fA-F]{1,4})-([0-9a-fA-F]{1,4})-");

    /* Indexed directly by browser gp.index (device id = index + 1); trailing nulls are popped on remove. */
    var tracked = [];
    var apiDenied = false;
    var needDiscovery = true; /* first focused nt_window_poll runs the single initial discovery after nt_input_init */

    function parseVidPid(id) {
        if (!id) return 0;
        var m = RE_CHROME.exec(id) || RE_FIREFOX.exec(id);
        if (!m) return 0;
        var vid = parseInt(m[1], 16);
        var pid = parseInt(m[2], 16);
        return (vid > 0 && pid > 0) ? (((vid << 16) | pid) >>> 0) : 0;
    }

    function isEligible(gp) {
        return !!(gp && gp.connected && gp.mapping === "standard" && gp.index >= 0);
    }

    function clamp(v, lo) {
        return Number.isFinite(v) ? (v <= lo ? lo : v >= 1 ? 1 : v + 0) : 0;
    }

    function computeFocused(activeEl) {
        return document.visibilityState === "visible" &&
               document.hasFocus() &&
               (activeEl === canvas || activeEl === document.body);
    }

    var focused = computeFocused(document.activeElement);

    function syncPollFlag() {
        /* Keep crossing armed while !focused so focus recovery works even if the browser misses a focus event. */
        HEAPU32[poll_flag >> 2] = (!apiDenied && (!focused || needDiscovery || tracked.length > 0)) ? 1 : 0;
    }

    function clearTracked(idx) {
        if (tracked[idx]) {
            _nt_window_web_on_gamepad_remove((idx + 1) >>> 0);
            tracked[idx] = null;
            while (tracked.length && !tracked[tracked.length - 1]) tracked.pop();
        }
    }

    function trackPad(idx, gpId) {
        var entry = tracked[idx];
        if (entry) {
            if (entry.gpId === gpId) return entry;
            clearTracked(idx);
        }
        return (tracked[idx] = { gpId: gpId, vp: parseVidPid(gpId) });
    }

    function reconcile(pads) {
        var n = pads.length | 0;
        var len = n > tracked.length ? n : tracked.length;
        for (var i = 0; i < len; i++) {
            var gp = i < n ? pads[i] : null;
            if (!isEligible(gp) || (gp.index | 0) !== i) {
                clearTracked(i);
                continue;
            }
            var entry = trackPad(i, gp.id || "");
            var btns = gp.buttons;
            var axes = gp.axes;
            var down = 0;
            for (var b = 0; b < 14; b++) {
                var btn = btns[BTN_MAP[b]];
                if (btn && btn.pressed) down |= (1 << b);
            }
            _nt_window_web_on_gamepad_sample((i + 1) >>> 0, entry.vp, down,
                clamp(axes[0], -1), clamp(axes[1], -1), clamp(axes[2], -1), clamp(axes[3], -1),
                clamp(btns[6] && btns[6].value, 0), clamp(btns[7] && btns[7].value, 0));
        }
    }

    function syncFocus(activeEl) {
        if (apiDenied) return;
        var next = computeFocused(activeEl);
        if (next !== focused) {
            focused = next;
            if (focused) needDiscovery = true;
            _nt_window_web_on_gamepad_focus(focused ? 1 : 0);
            syncPollFlag();
        }
    }

    function onFocusChange() { syncFocus(document.activeElement); }

    window.addEventListener("blur", onFocusChange);
    window.addEventListener("focus", onFocusChange);
    document.addEventListener("visibilitychange", onFocusChange);
    document.addEventListener("focusin", onFocusChange, true);
    /* On focusout, document.activeElement transiently reports body even between two inputs; use relatedTarget. */
    document.addEventListener("focusout", function(e) { syncFocus(e.relatedTarget || document.body); }, true);

    window.addEventListener("gamepadconnected", function(e) {
        if (apiDenied) return;
        var gp = e && e.gamepad;
        if (!isEligible(gp)) return;
        var idx = gp.index | 0;
        var gpId = gp.id || "";
        var prev = tracked[idx];
        if (prev && prev.gpId === gpId) return;
        if (!focused) {
            /* Register neutrally while unfocused so refocus baselines it even without an intervening poll. */
            _nt_window_web_on_gamepad_focus(0);
            var entry = trackPad(idx, gpId);
            _nt_window_web_on_gamepad_sample((idx + 1) >>> 0, entry.vp, 0, 0, 0, 0, 0, 0, 0);
        } else {
            if (prev) clearTracked(idx);
            needDiscovery = true;
        }
        syncPollFlag();
    });

    window.addEventListener("gamepaddisconnected", function(e) {
        if (apiDenied) return;
        var gp = e && e.gamepad;
        if (!gp || !(gp.index >= 0)) return;
        var idx = gp.index | 0;
        if (tracked[idx] && tracked[idx].gpId === (gp.id || "")) {
            clearTracked(idx);
            syncPollFlag();
        }
    });

    Module['ntPollGamepads'] = function() {
        onFocusChange();
        if (apiDenied) return;
        if (!focused) {
            if (tracked.length) {
                /* Re-feed neutral presence so overflow pads can enter a slot freed while unfocused. */
                _nt_window_web_on_gamepad_focus(0);
                for (var i = 0; i < tracked.length; i++) {
                    if (tracked[i]) _nt_window_web_on_gamepad_sample((i + 1) >>> 0, tracked[i].vp, 0, 0, 0, 0, 0, 0, 0);
                }
            }
            return;
        }
        if (!needDiscovery && !tracked.length) return;
        needDiscovery = false;
        var pads;
        try {
            pads = navigator.getGamepads();
        } catch (e) {
            for (var j = tracked.length - 1; j >= 0; j--) clearTracked(j);
            apiDenied = true;
            syncPollFlag();
            return;
        }
        if (pads) reconcile(pads);
        syncPollFlag();
    };

    syncPollFlag();
})
/* clang-format on */
#pragma clang diagnostic pop

/* clang-format off */
EM_JS(void, nt_window_web_poll_gamepads, (void), {
    Module['ntPollGamepads']();
})
/* clang-format on */
// #endregion
#endif

/* ---- Helpers ---- */

static void sync_sizes(void) {
    const double device_dpr = nt_window_js_get_dpr();
    nt_window_apply_sizes((float)nt_window_js_get_canvas_width(), (float)nt_window_js_get_canvas_height(), (float)device_dpr);
    nt_window_js_set_backing_size((int)g_nt_window.fb_width, (int)g_nt_window.fb_height);
    g_nt_window.display_scale = (float)device_dpr;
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
#if NT_INPUT_MAX_GAMEPADS
    nt_window_web_register_gamepads(&s_gamepad_poll_needed);
#endif
}

void nt_window_poll(void) {
    sync_sizes();
    g_nt_window.mouse_lock = (nt_mouse_lock_t)s_mouse_lock;
#if NT_INPUT_MAX_GAMEPADS
    if (s_gamepad_poll_needed) {
        nt_window_web_poll_gamepads();
    }
#endif
}

void nt_window_shutdown(void) { /* No-op on web */ }

/* clang-format off */
EM_JS(void, nt_window_js_set_cursor_mode, (int mode), {
    Module['ntSetCursorMode'](mode);
})
/* clang-format on */

void nt_window_set_cursor_mode(nt_cursor_mode_t mode) {
    NT_ASSERT((unsigned)mode <= NT_CURSOR_MODE_LOCKED);
    NT_ASSERT(s_registered && "nt_window_init first");
    nt_window_js_set_cursor_mode((int)mode); /* the page owns the mode: the browser may end it */
}

// #region cursors
_Static_assert(NT_CURSOR_SYSTEM_ARROW == 0 && NT_CURSOR_SYSTEM_POINTER == 1 && NT_CURSOR_SYSTEM_CROSSHAIR == 2 && NT_CURSOR_SYSTEM_TEXT == 3 && NT_CURSOR_SYSTEM_MOVE == 4 &&
                   NT_CURSOR_SYSTEM_NOT_ALLOWED == 5 && NT_CURSOR_GAME == 6,
               "shapes in nt_window_js_set_cursor");

/* clang-format off */
/* scale = image pixels per CSS pixel; the hotspot is in CSS pixels. */
EM_JS(void, nt_window_js_set_cursor_image, (uint32_t cursor, const uint8_t *rgba, int width, int height, double scale, int hot_x, int hot_y), {
    /* A BMP keeps the bytes: a 2D canvas premultiplies and spoils the colour of soft edges. */
    var HEADER = 122;
    var bytes = width * height * 4;
    var bmp = new Uint8Array(HEADER + bytes);
    var view = new DataView(bmp.buffer);
    function u32(at, value) { view.setUint32(at, value, true); }
    view.setUint16(0, 0x4D42, true); /* "BM" */
    u32(2, HEADER + bytes);
    u32(10, HEADER);
    u32(14, 108); /* BITMAPV4HEADER */
    u32(18, width);
    u32(22, -height); /* rows top to bottom */
    view.setUint16(26, 1, true); /* planes */
    view.setUint16(28, 32, true); /* bits per pixel */
    u32(30, 3); /* BI_BITFIELDS */
    u32(34, bytes);
    u32(54, 0x000000FF); /* R, G, B, A masks */
    u32(58, 0x0000FF00);
    u32(62, 0x00FF0000);
    u32(66, 0xFF000000);
    u32(70, 0x73524742); /* sRGB */
    bmp.set(HEAPU8.subarray(rgba, rgba + bytes), HEADER);

    var images = Module['ntCursorImages'] = Module['ntCursorImages'] || [];
    if (images[cursor]) URL.revokeObjectURL(images[cursor].image.src);
    var image = new Image(); /* loaded ahead: the first show would flash the arrow */
    image.src = URL.createObjectURL(new Blob([bmp], {"type": "image/bmp"}));
    images[cursor] = {
        image: image,
        css: '-webkit-image-set(url("' + image.src + '") ' + scale + 'x) ' + hot_x + ' ' + hot_y + ', default'
    };
})

EM_JS(void, nt_window_js_set_cursor, (uint32_t cursor), {
    var shapes = ["default", "pointer", "crosshair", "text", "move", "not-allowed"];
    Module['ntSetCursor'](shapes[cursor] || Module['ntCursorImages'][cursor].css);
})
/* clang-format on */

static uint32_t s_cursor;
static bool s_cursor_filled[NT_CURSOR_MAX_GAME];

void nt_window_set_cursor_image(uint32_t cursor, const nt_cursor_image_desc_t *desc) {
    nt_window_assert_cursor_image(cursor, desc);
    NT_ASSERT(s_registered && "nt_window_init first");
    const double size = (double)desc->size;
    const double width = (double)desc->width;
    /* Whole CSS pixels: Chromium truncates a fraction and Firefox rounds it. */
    nt_window_js_set_cursor_image(cursor, desc->rgba, (int)desc->width, (int)desc->height, width / size, (int)(desc->hot_x * size / width), (int)(desc->hot_y * size / width));
    s_cursor_filled[cursor - NT_CURSOR_GAME] = true;
    if (cursor == s_cursor) {
        nt_window_js_set_cursor(cursor);
    }
}

void nt_window_set_cursor(uint32_t cursor) {
    NT_ASSERT(s_registered && "nt_window_init first");
    NT_ASSERT(cursor < NT_CURSOR_GAME + NT_CURSOR_MAX_GAME);
    NT_ASSERT((cursor < NT_CURSOR_GAME || s_cursor_filled[cursor - NT_CURSOR_GAME]) && "nt_window_set_cursor_image first");
    if (cursor != s_cursor) {
        s_cursor = cursor;
        nt_window_js_set_cursor(cursor);
    }
}
// #endregion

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
