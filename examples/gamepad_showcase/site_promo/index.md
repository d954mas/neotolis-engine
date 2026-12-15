---
title: Gamepad Showcase
description: Live multi-slot gamepad inspector — 14 positional buttons, analog sticks and triggers, auto Xbox/PlayStation prompt glyphs, slot pinning, and per-frame edge history.
---

Interactive showcase of the opt-in `nt_input` gamepad path (`NT_INPUT_MAX_GAMEPADS=4`):

- **Live controller diagram** — lights up all 14 positional buttons, plots raw left/right sticks in `[-1, +1]` squares and analog triggers in `[0, 1]`.
- **Multi-slot inspection** — switch between slots `S0`–`S3` (buttons or keys `1`–`4`); input or drift on other slots never steals selection.
- **Prompt styles** — `Auto` follows the inspected slot's VID/PID (`054C` PlayStation, `045E` Xbox, unknown fallback to Xbox), or force `Xbox` / `PlayStation` glyphs manually.
- **Edge history** — bounded 16-entry ring showing exact `P`/`R`/`D` flags per frame.

[Full credits and license notices](/wasm/gamepad_showcase/CREDITS.md).
