#include "gamepad_inspector.h"

#include "core/nt_assert.h"

/* Visual-only header activity thresholds; raw axes are never filtered or deadzoned. */
#define GP_ACTIVITY_STICK_THRESHOLD 0.15F
#define GP_ACTIVITY_TRIGGER_THRESHOLD 0.05F

#define GP_VID_SONY 0x054CU
#define GP_VID_MICROSOFT 0x045EU

/* Canonical control tables: one source of truth shared by diagram, inspector and history. */
const gp_button_desc_t k_gp_buttons[NT_GAMEPAD_BUTTON_COUNT] = {
    {"south", {"A", "Cross"}, NT_GAMEPAD_SOUTH},
    {"east", {"B", "Circle"}, NT_GAMEPAD_EAST},
    {"west", {"X", "Square"}, NT_GAMEPAD_WEST},
    {"north", {"Y", "Triangle"}, NT_GAMEPAD_NORTH},
    {"left_shoulder", {"LB", "L1"}, NT_GAMEPAD_LEFT_SHOULDER},
    {"right_shoulder", {"RB", "R1"}, NT_GAMEPAD_RIGHT_SHOULDER},
    {"back", {"View", "Create"}, NT_GAMEPAD_BACK},
    {"start", {"Menu", "Options"}, NT_GAMEPAD_START},
    {"left_stick", {"LS", "L3"}, NT_GAMEPAD_LEFT_STICK},
    {"right_stick", {"RS", "R3"}, NT_GAMEPAD_RIGHT_STICK},
    {"dpad_up", {"D-Up", "D-Up"}, NT_GAMEPAD_DPAD_UP},
    {"dpad_down", {"D-Down", "D-Down"}, NT_GAMEPAD_DPAD_DOWN},
    {"dpad_left", {"D-Left", "D-Left"}, NT_GAMEPAD_DPAD_LEFT},
    {"dpad_right", {"D-Right", "D-Right"}, NT_GAMEPAD_DPAD_RIGHT},
};

const gp_axis_desc_t k_gp_axes[NT_GAMEPAD_AXIS_COUNT] = {
    {"left_x", {"LS X", "L3 X"}, GP_GLYPH_LEFT_STICK},   {"left_y", {"LS Y", "L3 Y"}, GP_GLYPH_LEFT_STICK},     {"right_x", {"RS X", "R3 X"}, GP_GLYPH_RIGHT_STICK},
    {"right_y", {"RS Y", "R3 Y"}, GP_GLYPH_RIGHT_STICK}, {"left_trigger", {"LT", "L2"}, GP_GLYPH_LEFT_TRIGGER}, {"right_trigger", {"RT", "R2"}, GP_GLYPH_RIGHT_TRIGGER},
};

static void push_history(gp_inspector_t *m, gp_hist_entry_t entry) {
    m->history[m->history_head] = entry;
    m->history_head = (m->history_head + 1U) % GP_HISTORY_CAP;
    if (m->history_count < GP_HISTORY_CAP) {
        m->history_count++;
    }
}

bool gp_pad_active(const nt_gamepad_t *pad) {
    NT_ASSERT(pad != NULL);
    if (!pad->connected) {
        return false;
    }
    if ((pad->down | pad->pressed | pad->released) != 0U) {
        return true;
    }
    for (uint32_t a = 0; a < NT_GAMEPAD_LEFT_TRIGGER; ++a) {
        if (pad->axes[a] > GP_ACTIVITY_STICK_THRESHOLD || pad->axes[a] < -GP_ACTIVITY_STICK_THRESHOLD) {
            return true;
        }
    }
    return pad->axes[NT_GAMEPAD_LEFT_TRIGGER] > GP_ACTIVITY_TRIGGER_THRESHOLD || pad->axes[NT_GAMEPAD_RIGHT_TRIGGER] > GP_ACTIVITY_TRIGGER_THRESHOLD;
}

static void observe_slot_buttons(gp_inspector_t *m, uint8_t slot, const nt_gamepad_t *pad, uint32_t app_frame) {
    const uint16_t edges = (uint16_t)(pad->pressed | pad->released);
    if (edges == 0U) {
        return;
    }
    for (uint8_t b = 0; b < NT_GAMEPAD_BUTTON_COUNT; ++b) {
        const uint16_t bit = k_gp_buttons[b].bit;
        if ((edges & bit) == 0U) {
            continue;
        }
        uint8_t flags = 0U;
        if ((pad->pressed & bit) != 0U) {
            flags |= GP_FLAG_PRESSED;
        }
        if ((pad->released & bit) != 0U) {
            flags |= GP_FLAG_RELEASED;
        }
        if ((pad->down & bit) != 0U) {
            flags |= GP_FLAG_DOWN;
        }
        push_history(m, (gp_hist_entry_t){.frame = app_frame, .slot = slot, .kind = (uint8_t)GP_HIST_BUTTON, .control = b, .flags = flags});
    }
}

void gp_inspector_observe(gp_inspector_t *m, const nt_gamepad_t pads[GP_SHOWCASE_SLOTS], uint32_t app_frame) {
    NT_ASSERT(m != NULL && pads != NULL);
    NT_ASSERT(m->selected_slot < GP_SHOWCASE_SLOTS);

    if (m->sel_mode == GP_SEL_NONE) {
        for (uint32_t i = 0; i < GP_SHOWCASE_SLOTS; ++i) {
            if (pads[i].connected) {
                m->selected_slot = i;
                m->sel_mode = GP_SEL_AUTO;
                break;
            }
        }
    }

    for (uint32_t i = 0; i < GP_SHOWCASE_SLOTS; ++i) {
        const nt_gamepad_t *pad = &pads[i];
        const bool was_connected = m->prev_connected[i];
        m->prev_connected[i] = pad->connected;

        if (was_connected != pad->connected) {
            push_history(m, (gp_hist_entry_t){
                                .frame = app_frame,
                                .vid = pad->vid,
                                .pid = pad->pid,
                                .slot = (uint8_t)i,
                                .kind = (uint8_t)(pad->connected ? GP_HIST_CONNECT : GP_HIST_DISCONNECT),
                            });
        }
        observe_slot_buttons(m, (uint8_t)i, pad, app_frame);
    }
}

const gp_hist_entry_t *gp_inspector_history_newest(const gp_inspector_t *m, uint32_t offset) {
    NT_ASSERT(m != NULL);
    if (offset >= m->history_count) {
        return NULL;
    }
    return &m->history[(m->history_head + GP_HISTORY_CAP - 1U - offset) % GP_HISTORY_CAP];
}

gp_prompt_t gp_resolve_prompt(gp_style_mode_t mode, const nt_gamepad_t *pad) {
    NT_ASSERT(pad != NULL && (unsigned)mode <= (unsigned)GP_STYLE_PLAYSTATION);

    gp_family_t detected = GP_FAMILY_XBOX;
    bool recognized = false;
    const char *dev = "IDs unknown (Xbox fallback)";

    if (pad->vid == GP_VID_SONY) {
        detected = GP_FAMILY_PLAYSTATION;
        recognized = true;
        if (pad->pid == 0x0CE6U) {
            dev = "Sony DualSense";
        } else if (pad->pid == 0x0DF2U) {
            dev = "Sony DualSense Edge";
        } else if (pad->pid == 0x05C4U || pad->pid == 0x09CCU) {
            dev = "Sony DualShock 4";
        } else if (pad->pid == 0x0268U) {
            dev = "Sony DualShock 3";
        } else {
            dev = "Sony PlayStation family";
        }
    } else if (pad->vid == GP_VID_MICROSOFT) {
        recognized = true;
        dev = "Microsoft Xbox family";
    } else if (pad->vid != 0U || pad->pid != 0U) {
        dev = "Unrecognized IDs (Xbox fallback)";
    }

    if (mode == GP_STYLE_XBOX) {
        return (gp_prompt_t){.device_label = dev, .mode_summary = "Manual Xbox preview", .family = GP_FAMILY_XBOX};
    }
    if (mode == GP_STYLE_PLAYSTATION) {
        return (gp_prompt_t){.device_label = dev, .mode_summary = "Manual PlayStation preview", .family = GP_FAMILY_PLAYSTATION};
    }
    const char *summary = "Auto -> Xbox (fallback)";
    if (recognized) {
        summary = detected == GP_FAMILY_PLAYSTATION ? "Auto -> PlayStation" : "Auto -> Xbox";
    }
    return (gp_prompt_t){.device_label = dev, .mode_summary = summary, .family = detected};
}
