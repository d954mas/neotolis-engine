#ifndef NT_DEVAPI_INPUT_INTERNAL_H
#define NT_DEVAPI_INPUT_INTERNAL_H

#include "devapi/nt_devapi_internal.h"

#include <stdbool.h>

/* Input-group internals: the mouse actions the ui group runs at a resolved id. Only included by group-on TUs. */

/* Bounded BSS schedule cap (-D overridable). Lives here so the unit tests size their fills from the real cap. */
#ifndef NT_DEVAPI_INPUT_SCHED_MAX
#define NT_DEVAPI_INPUT_SCHED_MAX 256
#endif

/* Press + frames moves + release of one drag fill the schedule at most. */
#define NT_DEVAPI_INPUT_DRAG_FRAMES_MAX (NT_DEVAPI_INPUT_SCHED_MAX - 2)

/* Mouse actions at a device point (px, origin top-left): input.* takes the point, ui.* resolves an id to it.
   Each parses its own options from params, reserves its events whole-or-nothing and writes {queued}. */
bool nt_devapi_input_mouse_move(float x, float y, cJSON *result, nt_devapi_error *err);
bool nt_devapi_input_mouse_click(const cJSON *params, float x, float y, cJSON *result, nt_devapi_error *err);
/* at = {x,y} turns the wheel there; NULL turns it at the mouse's apply-time position. */
bool nt_devapi_input_mouse_wheel(const cJSON *params, const float *at, cJSON *result, nt_devapi_error *err);
bool nt_devapi_input_mouse_drag(const cJSON *params, float fx, float fy, float tx, float ty, cJSON *result, nt_devapi_error *err);

#endif /* NT_DEVAPI_INPUT_INTERNAL_H */
