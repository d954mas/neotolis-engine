#include "gamepad_inspector.h"

#include "core/nt_assert.h"

/* Visual-only header activity thresholds; raw axes are never filtered or deadzoned. */
#define GP_ACTIVITY_STICK_THRESHOLD 0.15F
#define GP_ACTIVITY_TRIGGER_THRESHOLD 0.05F

#define GP_VID_SONY 0x054CU
#define GP_VID_MICROSOFT 0x045EU

/* Canonical control tables: one source of truth shared by diagram, inspector and history. */
const gp_control_desc_t k_gp_buttons[NT_GAMEPAD_BUTTON_COUNT] = {
    [NT_GAMEPAD_BTN_SOUTH] = {"south", {"A", "Cross"}},
    [NT_GAMEPAD_BTN_EAST] = {"east", {"B", "Circle"}},
    [NT_GAMEPAD_BTN_WEST] = {"west", {"X", "Square"}},
    [NT_GAMEPAD_BTN_NORTH] = {"north", {"Y", "Triangle"}},
    [NT_GAMEPAD_BTN_LEFT_SHOULDER] = {"left_shoulder", {"LB", "L1"}},
    [NT_GAMEPAD_BTN_RIGHT_SHOULDER] = {"right_shoulder", {"RB", "R1"}},
    [NT_GAMEPAD_BTN_BACK] = {"back", {"View", "Create"}},
    [NT_GAMEPAD_BTN_START] = {"start", {"Menu", "Options"}},
    [NT_GAMEPAD_BTN_LEFT_STICK] = {"left_stick", {"LS", "L3"}},
    [NT_GAMEPAD_BTN_RIGHT_STICK] = {"right_stick", {"RS", "R3"}},
    [NT_GAMEPAD_BTN_DPAD_UP] = {"dpad_up", {"D-Up", "D-Up"}},
    [NT_GAMEPAD_BTN_DPAD_DOWN] = {"dpad_down", {"D-Down", "D-Down"}},
    [NT_GAMEPAD_BTN_DPAD_LEFT] = {"dpad_left", {"D-Left", "D-Left"}},
    [NT_GAMEPAD_BTN_DPAD_RIGHT] = {"dpad_right", {"D-Right", "D-Right"}},
};

const gp_control_desc_t k_gp_axes[NT_GAMEPAD_AXIS_COUNT] = {
    [NT_GAMEPAD_LEFT_X] = {"left_x", {"LS X", "L3 X"}},   [NT_GAMEPAD_LEFT_Y] = {"left_y", {"LS Y", "L3 Y"}},         [NT_GAMEPAD_RIGHT_X] = {"right_x", {"RS X", "R3 X"}},
    [NT_GAMEPAD_RIGHT_Y] = {"right_y", {"RS Y", "R3 Y"}}, [NT_GAMEPAD_LEFT_TRIGGER] = {"left_trigger", {"LT", "L2"}}, [NT_GAMEPAD_RIGHT_TRIGGER] = {"right_trigger", {"RT", "R2"}},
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
    for (uint8_t b = 0; b < (uint8_t)NT_GAMEPAD_BUTTON_COUNT; ++b) {
        const uint16_t bit = NT_GAMEPAD_BIT(b);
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
        push_history(m, (gp_hist_entry_t){
                            .frame = app_frame,
                            .vid = pad->vid,
                            .pid = pad->pid,
                            .slot = slot,
                            .kind = (uint8_t)GP_HIST_BUTTON,
                            .control = b,
                            .flags = flags,
                        });
    }
}

void gp_inspector_observe(gp_inspector_t *m, const nt_gamepad_t pads[GP_SHOWCASE_SLOTS], uint32_t app_frame) {
    NT_ASSERT(m != NULL && pads != NULL && m->selected_slot < GP_SHOWCASE_SLOTS && (unsigned)m->sel_mode <= (unsigned)GP_SEL_PINNED && m->history_head < GP_HISTORY_CAP &&
              m->history_count <= GP_HISTORY_CAP);

    bool any_conn = false;
    for (uint32_t i = 0; i < GP_SHOWCASE_SLOTS; ++i) {
        if (pads[i].connected) {
            if (!any_conn && m->sel_mode == GP_SEL_NONE) {
                m->selected_slot = i;
                m->sel_mode = GP_SEL_AUTO;
            }
            any_conn = true;
        }
    }
    /* Re-arm auto-select once every slot disconnects; manual pins stay locked. */
    if (!any_conn && m->sel_mode == GP_SEL_AUTO) {
        m->sel_mode = GP_SEL_NONE;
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
    NT_ASSERT(m != NULL && m->history_head < GP_HISTORY_CAP && m->history_count <= GP_HISTORY_CAP);
    if (offset >= m->history_count) {
        return NULL;
    }
    return &m->history[(m->history_head + GP_HISTORY_CAP - 1U - offset) % GP_HISTORY_CAP];
}

gp_prompt_t gp_resolve_prompt(gp_style_mode_t mode, uint16_t vid, uint16_t pid) {
    NT_ASSERT((unsigned)mode <= (unsigned)GP_STYLE_PLAYSTATION);

    gp_family_t detected = GP_FAMILY_XBOX;
    bool recognized = false;
    const char *dev = "IDs unknown (Xbox fallback)";

    if (vid == GP_VID_SONY) {
        detected = GP_FAMILY_PLAYSTATION;
        recognized = true;
        if (pid == 0x0CE6U) {
            dev = "Sony DualSense";
        } else if (pid == 0x0DF2U) {
            dev = "Sony DualSense Edge";
        } else if (pid == 0x05C4U || pid == 0x09CCU) {
            dev = "Sony DualShock 4";
        } else if (pid == 0x0268U) {
            dev = "Sony DualShock 3";
        } else {
            dev = "Sony PlayStation family";
        }
    } else if (vid == GP_VID_MICROSOFT) {
        recognized = true;
        dev = "Microsoft Xbox family";
    } else if (vid != 0U || pid != 0U) {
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
