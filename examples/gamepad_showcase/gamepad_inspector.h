#ifndef GP_INSPECTOR_H
#define GP_INSPECTOR_H

#include <stdbool.h>
#include <stdint.h>

#include "input/nt_input.h"

#if NT_INPUT_MAX_GAMEPADS < 4
#error "gamepad_showcase requires NT_INPUT_MAX_GAMEPADS >= 4"
#endif

#define GP_SHOWCASE_SLOTS 4U
#define GP_GLYPH_COUNT 18U
#define GP_HISTORY_CAP 64U

#define GP_GLYPH_LEFT_TRIGGER 14U
#define GP_GLYPH_RIGHT_TRIGGER 15U
#define GP_GLYPH_LEFT_STICK 16U
#define GP_GLYPH_RIGHT_STICK 17U

#define GP_FLAG_PRESSED ((uint8_t)(1U << 0))
#define GP_FLAG_RELEASED ((uint8_t)(1U << 1))
#define GP_FLAG_DOWN ((uint8_t)(1U << 2))

typedef enum {
    GP_FAMILY_XBOX = 0,
    GP_FAMILY_PLAYSTATION = 1,
} gp_family_t;

typedef enum {
    GP_STYLE_AUTO = 0,
    GP_STYLE_XBOX = 1,
    GP_STYLE_PLAYSTATION = 2,
} gp_style_mode_t;

typedef enum {
    GP_SEL_NONE = 0,
    GP_SEL_AUTO = 1,
    GP_SEL_PINNED = 2,
} gp_sel_mode_t;

typedef enum {
    GP_HIST_CONNECT = 0,
    GP_HIST_DISCONNECT = 1,
    GP_HIST_BUTTON = 2,
} gp_hist_kind_t;

typedef struct {
    const char *engine_name;
    const char *label[2]; /* indexed by gp_family_t */
    uint16_t bit;
} gp_button_desc_t;

typedef struct {
    const char *engine_name;
    const char *label[2]; /* indexed by gp_family_t */
    uint8_t glyph_id;
} gp_axis_desc_t;

typedef struct {
    const char *device_label;
    const char *mode_summary;
    gp_family_t family;
} gp_prompt_t;

typedef struct {
    uint32_t frame; /* g_nt_app.frame at observation */
    uint16_t vid;
    uint16_t pid;
    uint8_t slot;
    uint8_t kind;    /* gp_hist_kind_t */
    uint8_t control; /* 0..NT_GAMEPAD_BUTTON_COUNT-1 for GP_HIST_BUTTON */
    uint8_t flags;   /* GP_FLAG_PRESSED | GP_FLAG_RELEASED | GP_FLAG_DOWN */
} gp_hist_entry_t;

/* Zero-initializes directly into valid default state (slot 0, GP_SEL_NONE, GP_STYLE_AUTO). */
typedef struct {
    uint32_t selected_slot;
    uint32_t history_head;
    uint32_t history_count;
    gp_style_mode_t style_mode;
    uint8_t sel_mode; /* gp_sel_mode_t */
    bool prev_connected[GP_SHOWCASE_SLOTS];
    gp_hist_entry_t history[GP_HISTORY_CAP];
} gp_inspector_t;

extern const gp_button_desc_t k_gp_buttons[NT_GAMEPAD_BUTTON_COUNT];
extern const gp_axis_desc_t k_gp_axes[NT_GAMEPAD_AXIS_COUNT];

/* Call once right after nt_input_poll(), independent of rendering. */
void gp_inspector_observe(gp_inspector_t *m, const nt_gamepad_t pads[GP_SHOWCASE_SLOTS], uint32_t app_frame);
/* offset == 0 returns the newest entry; NULL when offset >= m->history_count. */
const gp_hist_entry_t *gp_inspector_history_newest(const gp_inspector_t *m, uint32_t offset);
bool gp_pad_active(const nt_gamepad_t *pad);
gp_prompt_t gp_resolve_prompt(gp_style_mode_t mode, const nt_gamepad_t *pad);

#endif /* GP_INSPECTOR_H */
