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
typed characters); it and the query functions are read-only for their consumers.

A focus loss is applied in that order: it releases all held input (while the bot drives, the gate
drops it and the bot's input stays), and events after it apply after it. A release and a new press
of one key in one frame therefore read pressed and released together, like any fast press and
release inside one frame. On web a focus loss is a blur of the canvas or of the window: a browser
may keep the canvas focused across an app or tab switch.

## Cursor modes

`nt_window_set_cursor_mode` (`window/nt_window.h`) sets `NT_CURSOR_NORMAL`, `NT_CURSOR_HIDDEN` or
`NT_CURSOR_LOCKED`. A game calls it on a transition, for example LOCKED on the press that starts
mouselook and NORMAL on Escape. Hidden mode only hides the cursor over the window.
`nt_window_poll` publishes the lock state in `g_nt_window.mouse_lock`:

- `NT_MOUSE_UNLOCKED`: the mode is normal or hidden, or the browser ended or refused the lock.
- `NT_MOUSE_LOCK_PENDING`: the locked mode waits. Native waits for window focus: a focus loss only
  pauses the lock, and GLFW captures the cursor again when the window regains focus. Web waits for
  a user gesture, because browsers grant a lock only inside one. A request made while the page has
  transient activation (within seconds of a click or key press) asks at once; otherwise the next
  mouse press on the canvas asks, or a key press the browser counts as activation. Escape, a lone
  Shift or other modifier, auto-repeat, modifier shortcuts and touch presses never ask; a touch's activation can.
- `NT_MOUSE_LOCKED`.

On web, the browser owns the end of a lock. When it ends the lock (Escape, focus loss) or refuses
it (no Pointer Lock API, an iframe without `allow-pointer-lock`, a request right after the user
left a lock), the mode returns to normal and the state reads `NT_MOUSE_UNLOCKED`. The game sees
mouselook end and decides what follows, such as a pause menu; another LOCKED call asks again.
A refusal of a request made on activation alone waits for a gesture instead of ending: Safari
grants a lock only inside a gesture handler, so there a lock asked after a short click takes the
next click. A game that leaves the locked mode and asks again before the browser has released the
old lock keeps its request, also when the old request is refused later. A lock taken or released
by another element of the page does not touch the canvas lock.

The engine does not handle Escape. Native platforms rarely refuse: Windows refuses cursor
confinement to a background process, a Wayland compositor may defer or ignore a lock, and X11
hides a competing client's grab. In these cases the state still reads locked while focused; on a
Wayland compositor without pointer constraints the cursor is hidden and does not move. The click
that returns the focus to a locked native window arrives as a press at the center. While a native
lock waits for focus, the mouse may stay where it was.

While locked, `pointers[0]` stays at the framebuffer center, so it aims through the screen center.
Its buttons and wheel work as usual and its `dx`/`dy` are 0. Acquiring the lock, also again after
a native focus regain, places the mouse at the center, and a resize moves it to the new center, at
the latest one frame later: a press edge in the same frame keeps its own position. Rare cases wait
for the next motion: a DPR-only change, a resize in a frame with a repeated press still waiting, and
an unlock with a button held while the cursor comes back outside the window. Leaving the lock places the mouse where the cursor reappears:
native at once (a cursor outside the window leaves), web at the next mouse event. A placement
restarts the frame's delta, like a return from outside the window. A bot move overrides the center
until the next real motion, whose delta is the way back.

`g_nt_input.mouse_relative_dx` and `mouse_relative_dy` carry the mouse device's displacement in
every cursor mode while the window receives mouse events, accumulated per frame, right/down positive. They are platform units, not
framebuffer pixels, and the DPR does not scale them: browser movement units on web, differences of
GLFW's cursor position on native (raw motion where supported, while locked). The physical distance
per unit differs between platforms, so the game owns the sensitivity. A placement restarts the frame's
displacement, so motion before a lock boundary never reaches a locked frame; a resize while locked
drops at most one frame of motion. On native, the first motion after a mode change, a locked focus
regain or a cursor enter only sets the origin. Bot moves carry no displacement, and the player gate
drops the player's.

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
  button is held (a drag outside the window keeps it), or while the cursor is locked. A button release keeps it; after a leave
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
