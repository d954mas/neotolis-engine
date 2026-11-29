#include "input/nt_input_feed.h"
#include "window/nt_window.h"

/* No-op platform backend for headless builds and testing.
   Sets default 800x600 at 1x DPR. No GLFW dependency. */

void nt_window_init(void) { nt_window_apply_sizes(800.0F, 600.0F, 1.0F); }

void nt_window_poll(void) { /* No-op */ }

void nt_window_shutdown(void) { /* No-op */ }

void nt_window_set_cursor_mode(nt_cursor_mode_t mode) {
    nt_input_feed((nt_input_event_t){.kind = NT_INPUT_EV_MOUSE_LOCK, .mouse_lock = mode == NT_CURSOR_LOCKED ? NT_MOUSE_LOCK_DENIED : NT_MOUSE_UNLOCKED});
}

void nt_window_set_fullscreen(bool fullscreen) { (void)fullscreen; }

void nt_window_set_text_input_mode(nt_text_input_mode_t mode) { (void)mode; }

/* ---- Presentation ---- */

void nt_window_swap_buffers(void) { /* No-op */ }

void nt_window_set_vsync(nt_vsync_t mode) { (void)mode; }

/* ---- Close management ---- */

bool nt_window_should_close(void) { return false; }

void nt_window_request_close(void) { /* No-op */ }
