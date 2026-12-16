# Input System

Polling-based input: the game queries state each frame, no event callbacks.
The mouse and touch/pen contacts share one pointer struct with position,
deltas and button edges, but live by different rules.

Related: [Platform Architecture](../runtime/platform.md), [Frame Lifecycle](../runtime/frame-lifecycle.md), [Logging, Errors, Debugging](../debug/logging-errors-debugging.md)

## Model

The window module applies each device event to the next frame's input state when the platform
delivers it, in arrival order (native: GLFW callbacks during `glfwPollEvents` in `nt_window_poll`;
web: the DOM listeners, as each event fires). Coordinates map with the DPR of the last poll, so a DPR
change (another monitor, browser zoom) maps input from the next frame. A GLFW callback outside
`glfwPollEvents` (a window operation such as fullscreen) also writes only the next frame.
`nt_input_poll` publishes that state for the frame and starts the next one, so the state the game
reads changes only at the poll. Edges accumulate: a press and a release between two polls are both
readable. `g_nt_input` is the whole published frame (pointers, primary, key state, the frame's
typed characters and optional gamepad slots); it and the query functions are read-only for their consumers.

A focus loss is applied in that order: it releases all held input (while the bot drives, the gate
drops it and the bot's input stays), and events after it apply after it. A release and a new press
of one key in one frame therefore read pressed and released together, like any fast press and
release inside one frame. On web a focus loss is a blur of the canvas or of the window: a browser
may keep the canvas focused across an app or tab switch.

## Gamepads

Set `NT_INPUT_MAX_GAMEPADS` (0–32, default 0) when configuring the engine to read
`g_nt_input.gamepads` after the usual input poll. For example, `-DNT_INPUT_MAX_GAMEPADS=4`
publishes slots 0–3; 0 builds no gamepad code. Physical input requires a platform adapter
(Windows, Web). Gamepads coexist with keys, pointers and text. Each slot has a connection flag,
VID/PID (0/0 when unknown), six float axes and three 14-bit button masks. For example:

```c
const nt_gamepad_t *pad = &g_nt_input.gamepads[player_slot];
bool jumped = (pad->pressed & NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH)) != 0;
float aim_y = pad->axes[NT_GAMEPAD_RIGHT_Y];
```

South/east/west/north name positions, independent of the controller's labels.
Both shoulders, back/start, both stick clicks and the four d-pad directions are
digital. Sticks range from −1 to +1, right/down positive. Triggers range from 0
to 1. The game chooses its deadzone, response curve and digital trigger threshold.

The adapter feeds every connected device on each sampling pass with a normalized sample; values
outside these ranges assert. The input core compares each sample with the previous accepted one.
A first connection with a button held sets both `down` and `pressed`. A press and release
observed between two publications set both edges; repeated held samples leave the edges clear.
Motion wholly between hardware samples may go unobserved. Edges clear after each input poll; the
last axes and held mask persist.

Slots identify connections for their lifetime. Two identical devices have independent slots.
The adapter reports a removal before reusing a connection id. Removing a device publishes one
disconnected frame with its VID/PID, zero axes and a release for every held button. Its slot
becomes available after this publication even if it held no buttons. Other devices keep their
slots. A device that finds every slot taken is ignored; the adapter keeps feeding it, and it is
admitted, as a new connection, once a slot opens.

Loss of gameplay focus keeps the connection, releases held controls once and zeros the axes.
Closing the player gate (a bot drives the host) keeps the published pad state as it is.
Connections still come and go during either. When both focus and the gate are back, each
connection's first sample is a baseline: it sets `down` and the axes, publishes a release for a
button let go in the meantime, and never a press. A device that the adapter first reports after
the return is a new connection, so a button held on it reads pressed; a blur and refocus inside
one frame publish the blur's `released` together with the baseline's `down`.

With DevAPI and its input group enabled, a virtual (bot) gamepad feeds the same normalized `nt_gamepad_report_t` through the core injection
path (`nt_input_gamepad_bot_*` in `engine/input/nt_input_feed.h`), so the game sees identical
published `g_nt_input.gamepads[]` state. Physical reports and focus loss never overwrite a
bot-owned slot; hardware arriving while a bot holds a slot takes another free slot (or overflows
until a slot opens). With the player gate open, reserving a physically occupied slot is rejected;
with the gate closed, a bot may claim a physical slot — the first feed stages the outgoing physical
pad's disconnect frame and returns `false` so the caller retries after that poll publishes. DevAPI
owns the virtual-pad lifecycle: on explicit gate reopen (closed → open) or bot client loss it
disconnects all virtual pads before reopening the player gate, publishing each virtual pad's
disconnect/release once in poll N and restoring any surviving physical pad to its original slot at
poll N+1 with a baseline sample (devices unplugged while gated stay disconnected).

On Win64 and wasm32, the frame without gamepads is 820 bytes; each slot adds 36 bytes to it
(964 bytes with four slots). The core keeps 8 bytes per slot for bookkeeping.

The native window module samples mapped controllers through the vendored GLFW gamepad API on
every native OS (Windows is verified; Linux and macOS are unverified). With `NT_INPUT_MAX_GAMEPADS=0`
it makes no GLFW joystick calls. Already-present pads are discovered at `nt_window_init` and first
delivered on the first `nt_window_poll`, so both `nt_window_init` → `nt_input_init` and the reverse
order publish a stationary controller on the first frame. Unmapped joysticks are logged once and
ignored; the guide button is skipped. A local patch in vendored GLFW rests unmapped trigger axes at
`-1` so partial mappings read 0, while mapped signed triggers remap `[-1, 1]` to `[0, 1]` (0 reads
0.5, including on the first sample). VID/PID are decoded from USB/DirectInput PIDVID GUIDs
(`0x0003`); XInput, name-hash, and Linux Bluetooth (`0x0005`) GUIDs publish `(0, 0)`.

The web window module samples browser gamepads through the W3C Gamepad API
(`navigator.getGamepads()`, `gamepadconnected`, `gamepaddisconnected`). With
`NT_INPUT_MAX_GAMEPADS=0` it omits the JS/WASM gamepad bridge and listeners at build time and makes
zero discovery calls, including at startup. The Gamepad API requires a secure context (HTTPS or `localhost`) and document focus; cross-origin
iframes are allowed under the W3C default `*` Permissions Policy unless the host restricts
`gamepad` (requiring explicit `allow="gamepad"` delegation when restricted).
For fingerprinting protection, browsers may withhold a connected controller until the user performs
a first button press **or axis movement** on that controller after page load. Where the API is
absent or denied by Permissions Policy, denial is latched and keyboard, pointer and game logic keep
working.

Only devices with `mapping === "standard"` are accepted; nonstandard devices are ignored. Buttons
`6` and `7` supply analog triggers via `.value`, axes `0–3` supply sticks (`+X` right, `+Y` down),
buttons `12–15` supply the d-pad and button `16` (guide) is ignored; non-finite or out-of-range
values clamp to `[-1, 1]` (sticks) and `[0, 1]` (triggers) at the JS/WASM boundary. Explicit VID/PID
are parsed once per connection from Chromium (`Vendor: XXXX Product: YYYY)`) and Firefox
(`<vid>-<pid>-`) IDs with nonzero values; unrecognized formats (such as XInput or name-only Safari
IDs) publish `(0, 0)`.

On web, `nt_window_init` installs the listeners and arms one initial discovery that runs on the
first focused `nt_window_poll` (after `nt_input_init`), so both `nt_window_init` → `nt_input_init`
and the reverse order publish a stationary pre-exposed controller on the first focused frame with at
most one discovery call. Steady-state focused idle frames skip the JS bridge altogether (zero `navigator.getGamepads()`
calls and zero WASM→JS crossings); unfocused polls also make zero `navigator.getGamepads()` calls
(while keeping focus recovery armed); active focused polls sample at most once per poll; after the
last eligible device disconnects, focused idle calls return to zero. Physical pad input is accepted while the
document is visible and focused (`document.visibilityState === "visible"` and `document.hasFocus()`)
with `document.body` or the game `canvas` active, so gameplay works without requiring a mouse click
to start, and moving focus between `body` and `canvas` preserves pad ownership. Switching to a
hidden tab, blurring the window, or focusing another interactive element (including editable fields
and buttons) suppresses physical pad input while leaving existing key/pointer blur behavior
unchanged. Returning to gameplay focus triggers at most one event-driven discovery (coalesced with
active sampling in the same poll) to reconcile missed background plug/unplug events even when the
tracked set was empty. Known browser limits: Chrome natively exposes at most four slots in
`navigator.getGamepads()` (overflow admission of a fifth pad applies on browsers exposing more than
`NT_INPUT_MAX_GAMEPADS` slots and is verified via stubs), and a missed background unplug plus replug
of an identical `(index, id)` controller is indistinguishable in the W3C API and baselines as the
existing connection.

## Cursor modes

`nt_window_set_cursor_mode` (`window/nt_window.h`) sets `NT_CURSOR_MODE_NORMAL`, `NT_CURSOR_MODE_HIDDEN` or
`NT_CURSOR_MODE_LOCKED`. A game calls it on a transition, for example LOCKED on the press that starts
mouselook and NORMAL on Escape. Hidden mode only hides the cursor over the window. The shape that
normal mode shows is a separate choice: [Cursor](../runtime/platform.md#cursor).
`nt_window_poll` publishes the lock state in `g_nt_window.mouse_lock`:

- `NT_MOUSE_UNLOCKED`: the mode is normal or hidden, or the browser ended or refused the lock.
- `NT_MOUSE_LOCK_PENDING`: the locked mode waits. Native waits for window focus: a focus loss only
  pauses the lock. Web waits for a user gesture: a request asks at once while the page has
  transient activation (a few seconds after a click or key press), otherwise at the next mouse
  press or plain key press on the canvas (not Escape, auto-repeat or a key with Shift, Ctrl, Alt or
  Meta).
- `NT_MOUSE_LOCKED`.

On web, the browser owns the end of a lock. When it ends the lock (Escape, focus loss) or refuses a
request made inside a gesture (an iframe without `allow-pointer-lock`), the mode returns to normal
and the state reads `NT_MOUSE_UNLOCKED`; another LOCKED call asks again. A refused request made on
activation alone keeps waiting for the next gesture: Safari grants a lock only inside a gesture
handler, so there the lock takes the next click. A browser without the Pointer Lock API reads
`NT_MOUSE_UNLOCKED` at once. The engine does not handle Escape.

While locked, `pointers[0]` keeps the position it had when the lock began; its buttons and wheel
work as usual, and it is active from the first mouse event. The game picks the aim point, usually
the framebuffer center, for its raycast and for the pointer it passes to the UI.

`g_nt_input.mouse_relative_dx` and `mouse_relative_dy` carry the mouse device's displacement while
the cursor is locked, accumulated per frame, right/down positive, and nothing from before the lock,
so it never turns a locked camera. The frame in which the lock ends may still carry motion from
before the end: read it while the state is `NT_MOUSE_LOCKED`. They are platform units, not
framebuffer pixels, and the DPR does not scale them: browser movement units on web, GLFW cursor
units on native, both with the OS pointer acceleration. The physical distance per unit differs
between platforms, so the game owns the sensitivity. Without a lock, the same motion in the same
units is `pointers[0].dx / g_nt_window.dpr`, which stops at the screen edge; only a lock moves
without bounds:

```c
float look_dx = g_nt_window.mouse_lock == NT_MOUSE_LOCKED ? g_nt_input.mouse_relative_dx
                                                          : g_nt_input.pointers[0].dx / g_nt_window.dpr;
```

Known limits: a lock taken by another element of the page, a canvas in a Shadow DOM, and a
NORMAL→LOCKED switch before the browser has released the old lock or answered the old request are
not handled. Native locks on Linux and macOS go through GLFW and were not tested.

## Keys

`nt_key_t` names physical keys, independent of the layout: letters, top-row digits, arrows,
Space/Enter/Escape/Tab/Backspace, left and right Shift/Ctrl/Alt/Meta (Meta is Cmd on macOS),
F1–F12, Delete/Insert/Home/End/PageUp/PageDown, the punctuation keys and the numpad. Each platform
maps its own key codes to it by name (web: `KeyboardEvent.code`; native: GLFW keys); a key outside
the set is not reported. macOS sends no keyup for a key released while Cmd is held, so on web
Cmd's release also releases the keys pressed with it.

## Typed characters

Text input is separate from key state: characters arrive as UTF-32 codepoints, up to
`NT_INPUT_CHAR_MAX` (32) per frame, read in order by the focused widget via:

```c
bool nt_input_pop_char(uint32_t *out_codepoint);  // false when empty
void nt_window_set_text_input_mode(nt_text_input_mode_t mode);  // soft-keyboard hint (window/nt_window.h); no-op on native/stub
```

Which field declares the hint: see "Text input" in [nt_ui](../ui/nt-ui.md#text-input).

- Chars carry *text* (layout-resolved, includes key repeat); physical keys carry
  navigation/editing. Web has no GLFW char callback, so the web keydown listener
  synthesizes chars from `e.key` incl. `e.repeat` to match native behavior.
- Frame-local like key edges: `nt_input_poll` publishes the characters typed since
  the previous poll and drops the ones the game left unread. Each publish has its own
  capacity, so unread text never takes room from the next frame's typing.
- Overflow is drop-newest: earlier characters of the frame are never clobbered.

## Pointers

`g_nt_input.pointers[NT_INPUT_MAX_POINTERS]` holds `nt_pointer_t` (`engine/input/nt_input.h`):
the platform contact `id` (0 for the mouse), position and deltas in framebuffer pixels (fractional, never
rounded), wheel notches, pressure, type, `active`, `deactivate_pending`, `cancelled`, and per-button
`is_down`/`is_pressed`/`is_released`. `deactivate_pending` is set on the frames a pointer that is going away
is still published: a contact after its up or cancel, the mouse after a leave or a focus loss.

- **A cancel is a release that did not happen.** A platform cancel (web `pointercancel`: an
  edge swipe, a system overlay) and a focus loss set `is_released` for each held button and
  `cancelled` in that frame; a waiting press still held is published next frame as a cancelled
  tap. A consumer that acts on a release (a click, a drop) checks `cancelled` first. `cancelled` is per pointer,
  not per button: a frame that releases one button normally and cancels another reads both
  releases as cancelled.

- **An edge is published where it happened.** After a frame's first button edge, a press or a
  release, the pointer holds its position for the rest of that frame; where it goes afterwards is
  published next frame, and that frame's `dx`/`dy` cover the motion, as Dear ImGui trickles input.
  So the frame of a press targets what lies where it pressed, not what the pointer moved onto
  before the poll (a scene press dragged over a button stays the scene's), and the frame of a
  release never shows a later hover. A press and its release in one frame are published where the
  press happened. A mouse that left and came back in that frame is published at its new position
  next frame too, and that frame's catch-up adds no delta: neither the untracked jump nor the tracked
  motion around it.
- **A frame never reads a release together with a newer press.** A press of the released button
  that arrives before the poll waits for the next frame, where it is published where it happened
  (the motion up to it is that frame's delta), as a whole tap when the button was lifted again
  meanwhile; a pointer that leaves or loses focus in that frame is published once more for that tap.
  Anything further in that frame folds into that press; motion after a waiting press is dropped
  (the next move reports the pointer), so the press is published where it was made. A press and its release from an up button still read together:
  `is_pressed && is_released` always means "pressed, then released". Keys keep both edges in one
  frame. Only that button waits: another button's edge, the wheel and the pressure of that frame
  are published with the release, at the position of the frame's first edge. A bot's waiting press is published by
  the next poll even when that tick does not advance the game.
- **`pointers[0]` is the mouse.** It is active while the cursor is over the window, while a
  button is held (a drag outside the window keeps it). A button release keeps it; after a leave
  or a focus loss it is published once more (that frame still reads the release) and then
  deactivates, unless a move brings it back first. The wheel
  lands only on an active mouse. On a device without a mouse it stays inactive. Its pressure is 1
  while its last event held a button (a waiting press included), else 0. A press counts only when it starts on the window (on web: from a
  press on the canvas until all buttons are up, focus is lost (canvas or window blur) or the
  browser cancels the pointer), so a drag from outside
  never presses.
- **Touch and pen contacts take slots 1..7** (7 contacts), each from its down to its up, with the
  platform contact id. A move for an unknown id is ignored, so a hovering pen has no slot (pen
  hover is not supported).
- **The primary pointer**, for code that follows one pointer: `g_nt_input.pointers[g_nt_input.primary]`,
  chosen by `nt_input_poll` before it publishes. A pointer becomes primary by a press; the mouse also takes
  it by hovering while no pointer is held or releasing. It stays primary from its press through its
  release frame. A contact already held when the primary ends never takes over, and a press that
  lands while the primary is held or releasing is not primary: a single-pointer consumer never sees
  a press or a release it did not get, and a widget capture never moves to another device. The cost
  is that a single-pointer consumer misses such a press, for example a second finger landing in the
  frame the first lifts; a UI that needs it passes the whole array. With no candidate the index
  stays on the last primary, which may be inactive. `nt_ui_begin`'s frame desc takes the
  primary explicitly (`.pointers`, `.pointer_count`, `.primary`): a single-pointer UI passes
  `&pointers[g_nt_input.primary]`, count 1, primary 0; a multi-pointer UI passes the whole array with
  `g_nt_input.primary`, so a widget capture stays with its slot (see "Interaction model" in [nt_ui](../ui/nt-ui.md#interaction-model)).

Every real mouse event is a move with the held buttons (a button change too) and the device
displacement, a leave, or a cancel, which keeps the mouse; each real wheel event over the window
first moves the mouse to the cursor. Contacts arrive as down, move and up, or a cancel instead of the up.
Devapi input automation drives the same mouse and its own contacts (see "Input automation" in
[Logging, errors and debugging](../debug/logging-errors-debugging.md)).

Pointer capture lives in `nt_ui` (per pointer index), not in the input system.
