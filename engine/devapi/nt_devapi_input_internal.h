#ifndef NT_DEVAPI_INPUT_INTERNAL_H
#define NT_DEVAPI_INPUT_INTERNAL_H

#include "devapi/nt_devapi_internal.h"
#include "input/nt_input_feed.h"

#include <stdbool.h>
#include <stdint.h>

/* Input-group internals: the inject scheduler shared with the ui group (ui resolves coords then reuses
   this one scheduler). Only included by group-on TUs. */

/* Bounded BSS schedule cap (-D overridable). Lives here, not in nt_devapi_input.c, so the ui drag cap +
   the unit tests derive their sizes from the real cap. */
#ifndef NT_DEVAPI_INPUT_SCHED_MAX
#define NT_DEVAPI_INPUT_SCHED_MAX 256
#endif

/* Reuse surface for the ui group: it resolves coords then DELEGATES scheduling here, so there is one
   scheduler. Whole-or-nothing: preflight can_reserve(N), then issue N
   nt_devapi_input_sched calls (single-threaded -> atomic). */
bool nt_devapi_input_sched_can_reserve(uint32_t n);
/* Inject ev at the at_frame-th sim-advance from now (0 = the next). A mouse buttons event applies at
   the mouse's position then, so a queued move is honored. */
void nt_devapi_input_sched(nt_input_event_t ev, uint16_t at_frame);

/* Press + frames moves + release of one drag must fit the schedule. */
#ifndef NT_DEVAPI_INPUT_DRAG_FRAMES_MAX
#define NT_DEVAPI_INPUT_DRAG_FRAMES_MAX (NT_DEVAPI_INPUT_SCHED_MAX - 2)
#endif

/* Mouse actions at a device point (px, origin top-left): input.* takes the point, ui.* resolves an id to it.
   Each parses its own options from params, reserves its events whole-or-nothing and writes {queued}. */
bool nt_devapi_input_mouse_move(float x, float y, cJSON *result, nt_devapi_error *err);
bool nt_devapi_input_mouse_click(const cJSON *params, float x, float y, cJSON *result, nt_devapi_error *err);
/* at = {x,y} turns the wheel there; NULL turns it at the mouse's apply-time position. */
bool nt_devapi_input_mouse_wheel(const cJSON *params, const float *at, cJSON *result, nt_devapi_error *err);
bool nt_devapi_input_mouse_drag(const cJSON *params, float fx, float fy, float tx, float ty, cJSON *result, nt_devapi_error *err);

#endif /* NT_DEVAPI_INPUT_INTERNAL_H */
