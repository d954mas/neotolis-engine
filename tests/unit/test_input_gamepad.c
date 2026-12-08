#include "input/nt_input_feed.h"
#include "test_helpers/nt_input_test_frame.h"
#include "unity.h"

void setUp(void) { nt_input_init(); }
void tearDown(void) { nt_input_shutdown(); }

static const nt_gamepad_report_t held = {.axes = {0.03F, -1.0F, 1.0F, -0.25F, 0.0F, 1.0F}, .down = NT_GAMEPAD_SOUTH};

static void test_observed_edges_and_steady_axes(void) {
    nt_gamepad_report_t up = held;
    up.down = 0;
    nt_input_gamepad_feed(8, 0, 0, &held, false);
    nt_input_gamepad_feed(8, 0, 0, &up, false);
    nt_input_feed(nt_test_key(NT_KEY_A, true));
    nt_input_feed(nt_test_mouse(1.0F, 2.0F, 1));
    const nt_gamepad_t *pad = &g_nt_input.gamepads[0];
    TEST_ASSERT_FALSE(pad->connected);
    nt_input_poll();
    TEST_ASSERT_TRUE(nt_input_key_is_pressed(NT_KEY_A));
    TEST_ASSERT_TRUE(nt_input_mouse_is_pressed(NT_BUTTON_LEFT));
    TEST_ASSERT_TRUE(pad->connected);
    TEST_ASSERT_EQUAL_UINT16(0, pad->down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pad->pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pad->released);
    nt_input_gamepad_feed(8, 0, 0, &held, false);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pad->pressed);
    for (unsigned i = 0; i < 10; ++i) {
        nt_input_gamepad_feed(8, 0, 0, &held, false);
        nt_input_poll();
        TEST_ASSERT_EQUAL_MEMORY(held.axes, pad->axes, sizeof(held.axes));
        TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pad->down);
        TEST_ASSERT_EQUAL_UINT16(0, pad->pressed | pad->released);
    }
}

static void test_detach_and_overflow(void) {
    nt_gamepad_report_t opposite = held;
    opposite.axes[NT_GAMEPAD_LEFT_X] = -held.axes[NT_GAMEPAD_LEFT_X];
    const uint16_t vid = 0x54c;
    const unsigned removed_slot = NT_INPUT_MAX_GAMEPADS / 2;
    const uint32_t removed_id = removed_slot + 1U;
    const uint32_t overflow_id = NT_INPUT_MAX_GAMEPADS + 1U;
    for (uint32_t id = 1; id <= overflow_id; ++id) {
        nt_gamepad_report_t sample = id == removed_id ? opposite : held;
        sample.axes[NT_GAMEPAD_LEFT_TRIGGER] = (float)(id - 1U) / NT_INPUT_MAX_GAMEPADS;
        nt_input_gamepad_feed(id, vid, 1, &sample, false);
    }
    opposite.axes[NT_GAMEPAD_LEFT_TRIGGER] = (float)removed_slot / NT_INPUT_MAX_GAMEPADS;
    nt_input_poll();
    TEST_ASSERT_EQUAL_MEMORY(opposite.axes, g_nt_input.gamepads[removed_slot].axes, sizeof(opposite.axes));
    nt_input_gamepad_remove(removed_id);
    nt_input_gamepad_feed(removed_id, vid, 1, &opposite, false); /* platform index reused before publication */
    nt_input_poll();
    const nt_gamepad_t *slot = &g_nt_input.gamepads[removed_slot];
    TEST_ASSERT_FALSE(slot->connected);
    TEST_ASSERT_EQUAL_UINT16(vid, slot->vid);
    TEST_ASSERT_EQUAL_UINT16(0, slot->down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, slot->released);
    const float zero[NT_GAMEPAD_AXIS_COUNT] = {0};
    TEST_ASSERT_EQUAL_MEMORY(zero, slot->axes, sizeof(zero));
    nt_input_gamepad_feed(overflow_id, 0, 0, &held, false); /* existing candidate sampled again */
    nt_input_poll();
    TEST_ASSERT_TRUE(slot->connected);
    TEST_ASSERT_EQUAL_UINT16(0, slot->vid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, slot->pressed);
    TEST_ASSERT_EQUAL_UINT16(0, slot->released);
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, g_nt_input.gamepads[i].down);
        if (i != removed_slot) {
            const float trigger = (float)i / NT_INPUT_MAX_GAMEPADS;
            TEST_ASSERT_EQUAL_MEMORY(&trigger, &g_nt_input.gamepads[i].axes[NT_GAMEPAD_LEFT_TRIGGER], sizeof(trigger));
            TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[i].pressed | g_nt_input.gamepads[i].released);
        }
    }
}

static void test_refocus_replacement_waits_for_slot(void) {
    const nt_gamepad_report_t up = {0};
    const uint32_t replacement = NT_INPUT_MAX_GAMEPADS + 1U;
    for (uint32_t id = 1; id <= NT_INPUT_MAX_GAMEPADS; ++id) {
        nt_input_gamepad_feed(id, 0, 0, &up, false);
    }
    nt_input_poll();
    nt_input_gamepad_focus(false);
    nt_input_poll();
    nt_input_gamepad_focus(true);
    const bool discovered_on_reconcile = nt_input_gamepad_take_reconcile();
    TEST_ASSERT_TRUE(discovered_on_reconcile);
    nt_input_gamepad_remove(1);
    nt_input_gamepad_feed(replacement, 0, 0, &held, discovered_on_reconcile);
    nt_input_poll();
    const nt_gamepad_t *slot = &g_nt_input.gamepads[0];
    TEST_ASSERT_FALSE(slot->connected);

    TEST_ASSERT_FALSE(nt_input_gamepad_take_reconcile());
    nt_input_gamepad_feed(replacement, 0, 0, &held, discovered_on_reconcile);
    nt_input_poll();
    TEST_ASSERT_TRUE(slot->connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, slot->down);
    TEST_ASSERT_EQUAL_UINT16(0, slot->pressed | slot->released);

    nt_input_gamepad_feed(replacement, 0, 0, &up, discovered_on_reconcile);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, slot->released);
    nt_input_gamepad_feed(replacement, 0, 0, &held, discovered_on_reconcile);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, slot->pressed);
}

static void test_refocus_baselines_each_connection(void) {
    if (NT_INPUT_MAX_GAMEPADS < 4) {
        TEST_IGNORE_MESSAGE("Requires 4 gamepad slots");
    }
    nt_input_gamepad_feed(1, 0, 0, &held, false);
    nt_input_gamepad_feed(2, 0, 0, &held, false);
    nt_input_poll();
    nt_input_gamepad_focus(false);
    nt_input_gamepad_focus(false);
    nt_input_gamepad_feed(1, 0, 0, &held, false);
    nt_input_poll();
    const nt_gamepad_t *pads = g_nt_input.gamepads;
    TEST_ASSERT_TRUE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pads[0].released);
    TEST_ASSERT_EQUAL_UINT16(0, pads[1].down);
    const float zero[NT_GAMEPAD_AXIS_COUNT] = {0};
    TEST_ASSERT_EQUAL_MEMORY(zero, pads[1].axes, sizeof(zero));
    nt_input_gamepad_focus(true);
    TEST_ASSERT_TRUE(nt_input_gamepad_take_reconcile());
    nt_input_gamepad_feed(1, 0, 0, &held, true);
    nt_input_gamepad_feed(3, 0, 0, &held, true); /* discovered on restoration */
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].pressed | pads[0].released | pads[2].pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pads[2].down);
    TEST_ASSERT_FALSE(nt_input_gamepad_take_reconcile());
    nt_input_gamepad_feed(2, 0, 0, &held, false); /* its first sample was late */
    nt_input_gamepad_feed(4, 0, 0, &held, false); /* ordinary hot-plug */
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(0, pads[1].pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pads[3].pressed);
    nt_input_gamepad_focus(false);
    nt_input_gamepad_focus(true);
    nt_input_gamepad_feed(2, 0, 0, &held, true);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pads[1].released);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pads[1].down);
    TEST_ASSERT_EQUAL_UINT16(0, pads[1].pressed);
}

static void test_reserved_bot_and_neutral_disconnect(void) {
    if (NT_INPUT_MAX_GAMEPADS < 2) {
        TEST_IGNORE_MESSAGE("Requires 2 gamepad slots");
    }
    const nt_gamepad_report_t idle = {0};
    TEST_ASSERT_TRUE(nt_input_gamepad_reserve_bot(0));
    nt_input_gamepad_feed(1, 0, 0, &idle, false);
    nt_input_poll(); /* A reservation holds the slot while a DevAPI command waits for an advance. */
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);
    TEST_ASSERT_FALSE(nt_input_gamepad_reserve_bot(1));
    nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_GAMEPAD_CONNECT, .gamepad.slot = 0});
    nt_input_poll();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    nt_input_gamepad_remove(1);
    TEST_ASSERT_FALSE(nt_input_gamepad_reserve_bot(1));
    nt_input_poll();
    TEST_ASSERT_FALSE(g_nt_input.gamepads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[1].released);
    TEST_ASSERT_TRUE(nt_input_gamepad_reserve_bot(1));
}

static void test_takeover_and_background_return(void) {
    if (NT_INPUT_MAX_GAMEPADS < 2) {
        TEST_IGNORE_MESSAGE("Requires 2 gamepad slots");
    }
    nt_input_gamepad_feed(25, 1, 2, &held, false);
    nt_input_gamepad_feed(17, 1, 2, &held, false);
    nt_input_poll();
    nt_input_set_player_enabled(false);
    TEST_ASSERT_TRUE(nt_input_gamepad_reserve_bot(0));
    nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_GAMEPAD_CONNECT, .gamepad.slot = 0});
    nt_input_poll();
    const nt_gamepad_t *pads = g_nt_input.gamepads;
    TEST_ASSERT_FALSE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pads[0].released);
    nt_input_poll();
    TEST_ASSERT_TRUE(pads[0].connected);
    nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_GAMEPAD_BUTTON, .gamepad = {.slot = 0, .button = NT_GAMEPAD_EAST, .down = true}});
    nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_GAMEPAD_AXIS, .gamepad = {.slot = 0, .axis = NT_GAMEPAD_RIGHT_TRIGGER, .value = 0.5F}});
    nt_input_gamepad_focus(false);
    nt_input_gamepad_remove(17);
    nt_input_gamepad_feed(25, 1, 2, &held, false);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_EAST, pads[0].down);
    const float half = 0.5F;
    TEST_ASSERT_EQUAL_MEMORY(&half, &pads[0].axes[NT_GAMEPAD_RIGHT_TRIGGER], sizeof(half));
    TEST_ASSERT_FALSE(pads[1].connected);
    nt_input_set_player_enabled(true);
    nt_input_poll();
    TEST_ASSERT_FALSE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_EAST, pads[0].released);
    TEST_ASSERT_FALSE(nt_input_gamepad_reserve_bot(0)); /* surviving physical reservation */
    nt_input_gamepad_feed(25, 1, 2, &held, false);
    nt_input_poll();
    TEST_ASSERT_TRUE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].down);
    nt_input_gamepad_focus(true);
    nt_input_gamepad_feed(25, 1, 2, &held, true);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pads[0].down);
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].pressed | pads[0].released);
}

static void test_cancel_pending_owner_after_disconnect_publication(void) {
    nt_input_gamepad_feed(1, 1, 2, &held, false);
    nt_input_poll();
    nt_input_set_player_enabled(false);
    TEST_ASSERT_TRUE(nt_input_gamepad_reserve_bot(0));
    nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_GAMEPAD_CONNECT, .gamepad.slot = 0});
    nt_input_poll();
    nt_input_set_player_enabled(true);
    nt_input_gamepad_feed(1, 1, 2, &held, true);
    nt_input_poll();
    const nt_gamepad_t *pad = &g_nt_input.gamepads[0];
    TEST_ASSERT_TRUE(pad->connected);
    TEST_ASSERT_EQUAL_UINT16(1, pad->vid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, pad->down);
    TEST_ASSERT_EQUAL_UINT16(0, pad->released | pad->pressed);
}

static void test_gate_freezes_physical_controls_and_tracks_unplug_under_bot(void) {
    if (NT_INPUT_MAX_GAMEPADS < 3) {
        TEST_IGNORE_MESSAGE("Requires 3 gamepad slots");
    }
    nt_gamepad_report_t up = {0};
    nt_input_gamepad_feed(1, 1, 2, &held, false);
    nt_input_gamepad_feed(2, 1, 2, &held, false);
    nt_input_poll();
    nt_input_set_player_enabled(false);
    TEST_ASSERT_TRUE(nt_input_gamepad_reserve_bot(0));
    nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_GAMEPAD_CONNECT});
    nt_input_poll();
    nt_input_poll();
    nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_GAMEPAD_BUTTON, .gamepad = {.button = NT_GAMEPAD_EAST, .down = true}});
    nt_input_gamepad_feed(2, 1, 2, &up, false);
    nt_input_gamepad_remove(1);
    nt_input_gamepad_feed(3, 0, 0, &held, false);
    nt_input_gamepad_focus(false);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_EAST, g_nt_input.gamepads[0].down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, g_nt_input.gamepads[1].down);
    TEST_ASSERT_EQUAL_MEMORY(held.axes, g_nt_input.gamepads[1].axes, sizeof(held.axes));
    TEST_ASSERT_FALSE(g_nt_input.gamepads[2].connected);
    nt_input_gamepad_focus(true);
    nt_input_set_player_enabled(true);
    nt_input_poll();
    nt_input_gamepad_feed(2, 1, 2, &up, true);
    nt_input_poll();
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[1].down | g_nt_input.gamepads[1].released);
    nt_input_gamepad_feed(2, 1, 2, &held, false);
    nt_input_gamepad_feed(3, 0, 0, &held, false);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, g_nt_input.gamepads[0].pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_SOUTH, g_nt_input.gamepads[1].pressed);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_observed_edges_and_steady_axes);
    RUN_TEST(test_detach_and_overflow);
    RUN_TEST(test_refocus_replacement_waits_for_slot);
    RUN_TEST(test_refocus_baselines_each_connection);
    RUN_TEST(test_reserved_bot_and_neutral_disconnect);
    RUN_TEST(test_takeover_and_background_return);
    RUN_TEST(test_cancel_pending_owner_after_disconnect_publication);
    RUN_TEST(test_gate_freezes_physical_controls_and_tracks_unplug_under_bot);
    return UNITY_END();
}
