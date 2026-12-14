#include "unity.h"

#include "gamepad_inspector.h"

void setUp(void) {}
void tearDown(void) {}

static void assert_printable_ascii(const char *s) {
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_TRUE(s[0] != '\0');
    for (; *s != '\0'; ++s) {
        TEST_ASSERT_TRUE(*s >= 32 && *s <= 126);
    }
}

static void test_slot0_first_connect_stays_selected_on_disconnect(void) {
    gp_inspector_t m = {0};
    TEST_ASSERT_NULL(gp_inspector_history_newest(&m, 0));

    nt_gamepad_t pads[GP_SHOWCASE_SLOTS] = {0};
    pads[0].connected = true;
    pads[0].vid = 0x054CU;
    pads[0].pid = 0x0CE6U;
    gp_inspector_observe(&m, pads, 1);
    TEST_ASSERT_EQUAL_INT(GP_SEL_AUTO, m.sel_mode);
    TEST_ASSERT_EQUAL_UINT32(0U, m.selected_slot);

    /* Second pad connects on slot 1 with input and drift: slot 0 stays selected. */
    pads[1].connected = true;
    pads[1].down = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH);
    pads[1].pressed = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH);
    pads[1].axes[NT_GAMEPAD_LEFT_X] = 0.03F;
    gp_inspector_observe(&m, pads, 2);
    TEST_ASSERT_EQUAL_UINT32(0U, m.selected_slot);

    /* Slot 0 disconnects while slot 1 stays connected: inspector stays on slot 0 (no jump). */
    pads[0].connected = false;
    pads[0].released = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_EAST);
    pads[1].pressed = 0U;
    gp_inspector_observe(&m, pads, 3);
    TEST_ASSERT_EQUAL_UINT32(0U, m.selected_slot);
    TEST_ASSERT_EQUAL_INT(GP_SEL_AUTO, m.sel_mode);
    TEST_ASSERT_FALSE(gp_pad_active(&pads[0]));
    TEST_ASSERT_TRUE(gp_pad_active(&pads[1]));

    /* Disconnect frame logged DISCONNECT and release edge, both retaining detached VID/PID. */
    const gp_hist_entry_t *e0 = gp_inspector_history_newest(&m, 0);
    const gp_hist_entry_t *e1 = gp_inspector_history_newest(&m, 1);
    TEST_ASSERT_NOT_NULL(e0);
    TEST_ASSERT_NOT_NULL(e1);
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_BUTTON, e0->kind);
    TEST_ASSERT_EQUAL_UINT8(NT_GAMEPAD_BTN_EAST, e0->control);
    TEST_ASSERT_EQUAL_UINT8(GP_FLAG_RELEASED, e0->flags);
    TEST_ASSERT_EQUAL_UINT16(0x054CU, e0->vid);
    TEST_ASSERT_EQUAL_UINT16(0x0CE6U, e0->pid);
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_DISCONNECT, e1->kind);
    TEST_ASSERT_EQUAL_UINT16(0x054CU, e1->vid);
    TEST_ASSERT_EQUAL_UINT16(0x0CE6U, e1->pid);
}

static void test_selection_rearm_pinning_and_activity_thresholds(void) {
    /* Pre-connect manual pin on slot 0 blocks auto-select when first pad connects on slot 2. */
    gp_inspector_t pre = {.selected_slot = 0U, .sel_mode = GP_SEL_PINNED};
    nt_gamepad_t p2[GP_SHOWCASE_SLOTS] = {[2] = {.connected = true}};
    gp_inspector_observe(&pre, p2, 1);
    TEST_ASSERT_EQUAL_UINT32(0U, pre.selected_slot);
    TEST_ASSERT_EQUAL_INT(GP_SEL_PINNED, pre.sel_mode);

    /* Unplugging all pads keeps a manual pin locked when another slot later connects. */
    p2[2].connected = false;
    gp_inspector_observe(&pre, p2, 2);
    TEST_ASSERT_EQUAL_INT(GP_SEL_PINNED, pre.sel_mode);
    p2[1].connected = true;
    gp_inspector_observe(&pre, p2, 3);
    TEST_ASSERT_EQUAL_UINT32(0U, pre.selected_slot);

    /* Auto mode: first pad in slot 2 auto-selects slot 2; unplugging all re-arms auto for slot 0. */
    gp_inspector_t m = {0};
    nt_gamepad_t pads[GP_SHOWCASE_SLOTS] = {0};
    gp_inspector_observe(&m, pads, 1);
    TEST_ASSERT_EQUAL_INT(GP_SEL_NONE, m.sel_mode);

    pads[2].connected = true;
    pads[2].axes[NT_GAMEPAD_LEFT_X] = 0.03F;
    gp_inspector_observe(&m, pads, 2);
    TEST_ASSERT_EQUAL_INT(GP_SEL_AUTO, m.sel_mode);
    TEST_ASSERT_EQUAL_UINT32(2U, m.selected_slot);
    TEST_ASSERT_FALSE(gp_pad_active(&pads[2]));

    pads[2].connected = false;
    gp_inspector_observe(&m, pads, 3);
    TEST_ASSERT_EQUAL_UINT32(2U, m.selected_slot); /* stays on disconnecting slot on that frame */
    TEST_ASSERT_EQUAL_INT(GP_SEL_NONE, m.sel_mode);

    pads[0].connected = true;
    gp_inspector_observe(&m, pads, 4);
    TEST_ASSERT_EQUAL_UINT32(0U, m.selected_slot);
    TEST_ASSERT_EQUAL_INT(GP_SEL_AUTO, m.sel_mode);

    /* Activity thresholds: stick (>0.15), triggers (>0.05), released-only connected edge. */
    nt_gamepad_t a = {.connected = true};
    a.axes[NT_GAMEPAD_RIGHT_X] = 0.15F;
    TEST_ASSERT_FALSE(gp_pad_active(&a));
    a.axes[NT_GAMEPAD_RIGHT_X] = -0.16F;
    TEST_ASSERT_TRUE(gp_pad_active(&a));
    a.axes[NT_GAMEPAD_RIGHT_X] = 0.0F;
    a.axes[NT_GAMEPAD_LEFT_TRIGGER] = 0.05F;
    TEST_ASSERT_FALSE(gp_pad_active(&a));
    a.axes[NT_GAMEPAD_LEFT_TRIGGER] = 0.06F;
    TEST_ASSERT_TRUE(gp_pad_active(&a));
    a.axes[NT_GAMEPAD_LEFT_TRIGGER] = 0.0F;
    a.axes[NT_GAMEPAD_RIGHT_TRIGGER] = 0.10F;
    TEST_ASSERT_TRUE(gp_pad_active(&a));
    a.axes[NT_GAMEPAD_RIGHT_TRIGGER] = 0.0F;
    a.released = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_START);
    TEST_ASSERT_TRUE(gp_pad_active(&a));
}

static void test_identical_pads_unplug_clear_and_slot_reuse(void) {
    gp_inspector_t m = {0};
    nt_gamepad_t pads[GP_SHOWCASE_SLOTS] = {0};
    const uint16_t south_bit = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH);

    /* Two identical devices (same VID/PID), opposite sticks, same button held. */
    pads[0] = (nt_gamepad_t){.connected = true, .vid = 0x054CU, .pid = 0x0CE6U, .down = south_bit, .pressed = south_bit, .axes = {-1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F}};
    pads[1] = (nt_gamepad_t){.connected = true, .vid = 0x054CU, .pid = 0x0CE6U, .down = south_bit, .pressed = south_bit, .axes = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F}};
    gp_inspector_observe(&m, pads, 1);
    TEST_ASSERT_EQUAL_UINT32(0U, m.selected_slot);
    TEST_ASSERT_EQUAL_UINT32(4U, m.history_count);

    /* Clearing history keeps prev_connected intact so staying connected does not re-log CONNECT. */
    m.history_head = 0U;
    m.history_count = 0U;
    pads[0].pressed = 0U;
    pads[1].pressed = 0U;
    gp_inspector_observe(&m, pads, 2);
    TEST_ASSERT_EQUAL_UINT32(0U, m.history_count);

    /* Unplug slot 0; slot 1 keeps its hold and direction. */
    pads[0] = (nt_gamepad_t){.connected = false, .vid = 0x054CU, .pid = 0x0CE6U, .released = south_bit};
    gp_inspector_observe(&m, pads, 3);
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_BUTTON, gp_inspector_history_newest(&m, 0)->kind);
    TEST_ASSERT_EQUAL_UINT8(0U, gp_inspector_history_newest(&m, 0)->slot);
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_DISCONNECT, gp_inspector_history_newest(&m, 1)->kind);
    TEST_ASSERT_EQUAL_UINT8(0U, gp_inspector_history_newest(&m, 1)->slot);
    TEST_ASSERT_TRUE(gp_pad_active(&pads[1]));

    /* Frame 4: cleared disconnect slot; frame 5: slot 0 reused by Xbox pad. Earlier DualSense
       button entry must keep its recorded VID/PID so Auto still renders PlayStation (Cross). */
    pads[0] = (nt_gamepad_t){0};
    gp_inspector_observe(&m, pads, 4);
    pads[0] = (nt_gamepad_t){.connected = true, .vid = 0x045EU, .pid = 0x02EAU};
    gp_inspector_observe(&m, pads, 5);
    const gp_hist_entry_t *reconn = gp_inspector_history_newest(&m, 0);
    const gp_hist_entry_t *old_btn = gp_inspector_history_newest(&m, 1);
    TEST_ASSERT_NOT_NULL(reconn);
    TEST_ASSERT_NOT_NULL(old_btn);
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_CONNECT, reconn->kind);
    TEST_ASSERT_EQUAL_UINT8(0U, reconn->slot);
    TEST_ASSERT_EQUAL_UINT16(0x045EU, reconn->vid);
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_BUTTON, old_btn->kind);
    TEST_ASSERT_EQUAL_UINT16(0x054CU, old_btn->vid);
    TEST_ASSERT_EQUAL_UINT16(0x0CE6U, old_btn->pid);
    TEST_ASSERT_EQUAL_INT(GP_FAMILY_PLAYSTATION, gp_resolve_prompt(GP_STYLE_AUTO, old_btn->vid, old_btn->pid).family);
}

static void test_same_frame_edges_frozen_polls_and_ring_wrap(void) {
    gp_inspector_t m = {0};
    nt_gamepad_t pads[GP_SHOWCASE_SLOTS] = {0};
    const uint16_t south_bit = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH);
    const uint16_t west_bit = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST);
    const uint16_t north_bit = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_NORTH);
    const uint16_t start_bit = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_START);

    /* Connect + remove before first poll: connected=false, prev_connected=false, edges nonzero. */
    pads[1].vid = 0x054CU;
    pads[1].pid = 0x0CE6U;
    pads[1].pressed = start_bit;
    pads[1].released = start_bit;
    gp_inspector_observe(&m, pads, 0);
    TEST_ASSERT_EQUAL_UINT32(1U, m.history_count);
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_BUTTON, gp_inspector_history_newest(&m, 0)->kind);
    TEST_ASSERT_EQUAL_UINT8(GP_FLAG_PRESSED | GP_FLAG_RELEASED, gp_inspector_history_newest(&m, 0)->flags);

    /* Same-frame tap (PR-), frozen zero-edge poll, blur+refocus (-RD) at same frozen frame, then PRD. */
    pads[1] = (nt_gamepad_t){0};
    pads[0].connected = true;
    gp_inspector_observe(&m, pads, 10);

    pads[0].pressed = south_bit;
    pads[0].released = south_bit;
    gp_inspector_observe(&m, pads, 11);
    TEST_ASSERT_EQUAL_UINT8(GP_FLAG_PRESSED | GP_FLAG_RELEASED, gp_inspector_history_newest(&m, 0)->flags);

    pads[0].pressed = 0U;
    pads[0].released = 0U;
    const uint32_t count_before = m.history_count;
    gp_inspector_observe(&m, pads, 11);
    TEST_ASSERT_EQUAL_UINT32(count_before, m.history_count);

    pads[0].released = west_bit;
    pads[0].down = west_bit;
    gp_inspector_observe(&m, pads, 11);
    TEST_ASSERT_EQUAL_UINT32(11U, gp_inspector_history_newest(&m, 0)->frame);
    TEST_ASSERT_EQUAL_UINT8(GP_FLAG_RELEASED | GP_FLAG_DOWN, gp_inspector_history_newest(&m, 0)->flags);

    pads[0].pressed = north_bit;
    pads[0].released = north_bit;
    pads[0].down = north_bit;
    gp_inspector_observe(&m, pads, 12);
    TEST_ASSERT_EQUAL_UINT8(GP_FLAG_PRESSED | GP_FLAG_RELEASED | GP_FLAG_DOWN, gp_inspector_history_newest(&m, 0)->flags);

    /* Disconnect holding all 14 buttons logs 1 DISCONNECT + 14 releases = 15 entries (all fit GP_HISTORY_CAP). */
    pads[0].connected = false;
    pads[0].down = 0U;
    pads[0].pressed = 0U;
    pads[0].released = (uint16_t)((1U << NT_GAMEPAD_BUTTON_COUNT) - 1U);
    gp_inspector_observe(&m, pads, 13);
    TEST_ASSERT_EQUAL_UINT32(GP_HISTORY_CAP, m.history_count);
    for (uint32_t k = 0; k < (uint32_t)NT_GAMEPAD_BUTTON_COUNT; ++k) {
        const gp_hist_entry_t *e = gp_inspector_history_newest(&m, k);
        TEST_ASSERT_NOT_NULL(e);
        TEST_ASSERT_EQUAL_UINT8(GP_HIST_BUTTON, e->kind);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)((uint32_t)NT_GAMEPAD_BUTTON_COUNT - 1U - k), e->control);
        TEST_ASSERT_EQUAL_UINT8(GP_FLAG_RELEASED, e->flags);
    }
    TEST_ASSERT_EQUAL_UINT8(GP_HIST_DISCONNECT, gp_inspector_history_newest(&m, NT_GAMEPAD_BUTTON_COUNT)->kind);

    /* Exact wrap to history_head == 0 (offset CAP-1 reads slot 0) and further wrap past cap. */
    m = (gp_inspector_t){0};
    pads[0] = (nt_gamepad_t){.connected = true};
    gp_inspector_observe(&m, pads, 100); /* 1 CONNECT */
    for (uint32_t i = 1; i < GP_HISTORY_CAP; ++i) {
        pads[0].pressed = south_bit;
        pads[0].down = south_bit;
        gp_inspector_observe(&m, pads, 100U + i);
    }
    TEST_ASSERT_EQUAL_UINT32(0U, m.history_head);
    TEST_ASSERT_EQUAL_UINT32(GP_HISTORY_CAP, m.history_count);
    TEST_ASSERT_EQUAL_UINT32(100U + GP_HISTORY_CAP - 1U, gp_inspector_history_newest(&m, 0)->frame);
    TEST_ASSERT_EQUAL_UINT32(100U, gp_inspector_history_newest(&m, GP_HISTORY_CAP - 1U)->frame);
    TEST_ASSERT_NULL(gp_inspector_history_newest(&m, GP_HISTORY_CAP));

    for (uint32_t i = 0; i < 8U; ++i) {
        pads[0].pressed = south_bit;
        gp_inspector_observe(&m, pads, 200U + i);
    }
    TEST_ASSERT_EQUAL_UINT32(GP_HISTORY_CAP, m.history_count);
    TEST_ASSERT_EQUAL_UINT32(207U, gp_inspector_history_newest(&m, 0)->frame);
    TEST_ASSERT_EQUAL_UINT32(108U, gp_inspector_history_newest(&m, GP_HISTORY_CAP - 1U)->frame);
}

static void test_auto_follows_inspected_slot_and_manual_overrides(void) {
    static const struct {
        uint16_t vid;
        uint16_t pid;
        gp_family_t family;
        const char *dev;
        const char *summary;
    } k_cases[] = {
        {0x054CU, 0x0CE6U, GP_FAMILY_PLAYSTATION, "Sony DualSense", "Auto -> PlayStation"},
        {0x054CU, 0x0DF2U, GP_FAMILY_PLAYSTATION, "Sony DualSense Edge", "Auto -> PlayStation"},
        {0x054CU, 0x05C4U, GP_FAMILY_PLAYSTATION, "Sony DualShock 4", "Auto -> PlayStation"},
        {0x054CU, 0x09CCU, GP_FAMILY_PLAYSTATION, "Sony DualShock 4", "Auto -> PlayStation"},
        {0x054CU, 0x0268U, GP_FAMILY_PLAYSTATION, "Sony DualShock 3", "Auto -> PlayStation"},
        {0x054CU, 0x9999U, GP_FAMILY_PLAYSTATION, "Sony PlayStation family", "Auto -> PlayStation"},
        {0x045EU, 0x0000U, GP_FAMILY_XBOX, "Microsoft Xbox family", "Auto -> Xbox"},
        {0x0000U, 0x0000U, GP_FAMILY_XBOX, "IDs unknown (Xbox fallback)", "Auto -> Xbox (fallback)"},
        {0x0000U, 0x1234U, GP_FAMILY_XBOX, "Unrecognized IDs (Xbox fallback)", "Auto -> Xbox (fallback)"},
        {0x2DC8U, 0x3106U, GP_FAMILY_XBOX, "Unrecognized IDs (Xbox fallback)", "Auto -> Xbox (fallback)"},
    };
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); ++i) {
        const gp_prompt_t p = gp_resolve_prompt(GP_STYLE_AUTO, k_cases[i].vid, k_cases[i].pid);
        TEST_ASSERT_EQUAL_INT(k_cases[i].family, p.family);
        TEST_ASSERT_EQUAL_STRING(k_cases[i].dev, p.device_label);
        TEST_ASSERT_EQUAL_STRING(k_cases[i].summary, p.mode_summary);
    }

    /* Manual style overrides presentation family alone. */
    gp_prompt_t p = gp_resolve_prompt(GP_STYLE_XBOX, 0x054CU, 0x0CE6U);
    TEST_ASSERT_EQUAL_INT(GP_FAMILY_XBOX, p.family);
    TEST_ASSERT_EQUAL_STRING("Sony DualSense", p.device_label);
    TEST_ASSERT_EQUAL_STRING("Manual Xbox preview", p.mode_summary);

    p = gp_resolve_prompt(GP_STYLE_PLAYSTATION, 0U, 0U);
    TEST_ASSERT_EQUAL_INT(GP_FAMILY_PLAYSTATION, p.family);
    TEST_ASSERT_EQUAL_STRING("Manual PlayStation preview", p.mode_summary);

    /* Table invariants: pure printable ASCII across every engine name and both prompt families. */
    for (uint32_t i = 0; i < (uint32_t)NT_GAMEPAD_BUTTON_COUNT; ++i) {
        assert_printable_ascii(k_gp_buttons[i].engine_name);
        assert_printable_ascii(k_gp_buttons[i].label[GP_FAMILY_XBOX]);
        assert_printable_ascii(k_gp_buttons[i].label[GP_FAMILY_PLAYSTATION]);
    }
    for (uint32_t i = 0; i < (uint32_t)NT_GAMEPAD_AXIS_COUNT; ++i) {
        assert_printable_ascii(k_gp_axes[i].engine_name);
        assert_printable_ascii(k_gp_axes[i].label[GP_FAMILY_XBOX]);
        assert_printable_ascii(k_gp_axes[i].label[GP_FAMILY_PLAYSTATION]);
    }
    TEST_ASSERT_EQUAL_STRING("A", k_gp_buttons[NT_GAMEPAD_BTN_SOUTH].label[GP_FAMILY_XBOX]);
    TEST_ASSERT_EQUAL_STRING("Cross", k_gp_buttons[NT_GAMEPAD_BTN_SOUTH].label[GP_FAMILY_PLAYSTATION]);
    TEST_ASSERT_EQUAL_STRING("X", k_gp_buttons[NT_GAMEPAD_BTN_WEST].label[GP_FAMILY_XBOX]);
    TEST_ASSERT_EQUAL_STRING("Square", k_gp_buttons[NT_GAMEPAD_BTN_WEST].label[GP_FAMILY_PLAYSTATION]);
    TEST_ASSERT_EQUAL_STRING("RT", k_gp_axes[NT_GAMEPAD_RIGHT_TRIGGER].label[GP_FAMILY_XBOX]);
    TEST_ASSERT_EQUAL_STRING("R2", k_gp_axes[NT_GAMEPAD_RIGHT_TRIGGER].label[GP_FAMILY_PLAYSTATION]);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_slot0_first_connect_stays_selected_on_disconnect);
    RUN_TEST(test_selection_rearm_pinning_and_activity_thresholds);
    RUN_TEST(test_identical_pads_unplug_clear_and_slot_reuse);
    RUN_TEST(test_same_frame_edges_frozen_polls_and_ring_wrap);
    RUN_TEST(test_auto_follows_inspected_slot_and_manual_overrides);
    return UNITY_END();
}
