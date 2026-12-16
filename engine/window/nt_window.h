#ifndef NT_WINDOW_H
#define NT_WINDOW_H

#include "core/nt_types.h"

/* ---- Vsync mode (used by nt_window_set_vsync and nt_app_t) ---- */

typedef enum {
    NT_VSYNC_OFF = 0,
    NT_VSYNC_ON = 1,
    NT_VSYNC_ADAPTIVE = 2,
} nt_vsync_t;

/* ---- Window / canvas state ---- */

/* Cursor lock state, published by nt_window_poll. */
typedef enum {
    NT_MOUSE_UNLOCKED,     /* not locked mode, or the browser ended or refused the lock */
    NT_MOUSE_LOCK_PENDING, /* locked mode waits for window focus (native) or a gesture on the canvas (web) */
    NT_MOUSE_LOCKED,
} nt_mouse_lock_t;

typedef struct nt_window_t {
    /* Config (game writes before init) */
    float max_dpr;     /* Default 2.0, effective DPR = min(device_dpr, max_dpr) */
    const char *title; /* Window title, default "Neotolis" */
    bool resizable;    /* Default true on desktop */

    /* State (engine writes, game reads) */
    uint32_t width;     /* Canvas width (pixels) */
    uint32_t height;    /* Canvas height (pixels) */
    uint32_t fb_width;  /* Actual framebuffer width */
    uint32_t fb_height; /* Actual framebuffer height */
    float dpr;          /* Current effective Device Pixel Ratio */
    /* How much the OS enlarges content: 1.5 at 150%. Not dpr, the framebuffer ratio that max_dpr caps.
       Web: devicePixelRatio, page zoom included. */
    float display_scale;
    nt_mouse_lock_t mouse_lock;

    /* Internal platform context (used by backends) */
    void *platform_handle;
} nt_window_t;

extern nt_window_t g_nt_window;

/* ---- Lifecycle (platform-specific) ---- */

void nt_window_init(void);
/* Feed pending device events to nt_input's next frame (native: GLFW callbacks; web: the DOM listeners
   already did as each event fired), mapped with the DPR of the last poll; then publish the window
   sizes, so a DPR change maps input from the next frame. Call before nt_input_poll. */
void nt_window_poll(void);
void nt_window_shutdown(void);
void nt_window_set_fullscreen(bool fullscreen);

typedef enum {
    NT_CURSOR_MODE_NORMAL,
    NT_CURSOR_MODE_HIDDEN,
    NT_CURSOR_MODE_LOCKED,
} nt_cursor_mode_t;

/* Call on a transition, not every frame: when the browser ends or refuses a lock, the mode returns to
   normal and another LOCKED call asks again. g_nt_window.mouse_lock reports the state from the next poll.
   A locked pointer keeps its position; the game picks its aim point (usually the screen center). */
void nt_window_set_cursor_mode(nt_cursor_mode_t mode);

/* Cursor numbers: the shapes the OS draws, then the game's image slots. */
enum {
    NT_CURSOR_SYSTEM_ARROW, /* shown after init */
    NT_CURSOR_SYSTEM_POINTER,
    NT_CURSOR_SYSTEM_CROSSHAIR,
    NT_CURSOR_SYSTEM_TEXT,
    NT_CURSOR_SYSTEM_MOVE,
    NT_CURSOR_SYSTEM_NOT_ALLOWED,
    NT_CURSOR_GAME, /* + i, i < NT_CURSOR_MAX_GAME */
};
#define NT_CURSOR_MAX_GAME 16

typedef struct {
    const uint8_t *rgba; /* width * height * 4, sRGB, straight alpha, rows top to bottom; copied by the call */
    uint32_t width;      /* image pixels, 1..256 */
    uint32_t height;
    uint32_t hot_x; /* the hotspot, an image pixel */
    uint32_t hot_y;
    float size; /* shown width at 100% display scale, 1..128; the height keeps the aspect, at most 128 */
} nt_cursor_image_desc_t;

/* Fill or replace the slot NT_CURSOR_GAME + i. The OS shows size * display_scale pixels: an image of that
   width stays as it is, any other is resampled. Call at load; slots live until nt_window_shutdown. */
void nt_window_set_cursor_image(uint32_t cursor, const nt_cursor_image_desc_t *desc);

/* Choose the cursor; repeating it every frame is free. An empty slot asserts. The hidden and locked modes
   keep the choice, normal mode shows it. */
void nt_window_set_cursor(uint32_t cursor);

/* ---- On-screen keyboard ---- */

/* Hint to the platform on-screen keyboard / text-entry surface (mobile soft keyboard). Web maps
 * these to the <canvas> inputmode/type; native + stub are no-ops. The web EM_JS depends on the
 * numeric values (PASSWORD == 4) -- keep them in sync. */
typedef enum {
    NT_TEXT_INPUT_TEXT = 0,
    NT_TEXT_INPUT_NUMERIC,
    NT_TEXT_INPUT_EMAIL,
    NT_TEXT_INPUT_URL,
    NT_TEXT_INPUT_PASSWORD,
} nt_text_input_mode_t;

/* Declare the keyboard for the focused text field, every frame; repeating a mode is free. */
void nt_window_set_text_input_mode(nt_text_input_mode_t mode);

/* ---- Presentation ---- */

void nt_window_swap_buffers(void);
void nt_window_set_vsync(nt_vsync_t mode);

/* ---- Close management ---- */

bool nt_window_should_close(void);
void nt_window_request_close(void);

/* ---- Shared by the platform backends ---- */

void nt_window_apply_sizes(float canvas_w, float canvas_h, float device_dpr);
void nt_window_assert_cursor_image(uint32_t cursor, const nt_cursor_image_desc_t *desc);

#endif /* NT_WINDOW_H */
