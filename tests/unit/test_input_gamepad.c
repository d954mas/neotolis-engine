#include "input/nt_input_feed.h"
#include "test_helpers/nt_input_test_frame.h"
#include "unity.h"

_Static_assert(NT_INPUT_MAX_GAMEPADS >= 4, "the tests use four slots");

void setUp(void) { nt_input_init(); }
void tearDown(void) { nt_input_shutdown(); }

static const nt_gamepad_report_t held = {.axes = {0.03F, -1.0F, 1.0F, -0.25F, 0.0F, 1.0F}, .down = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH)};

static void test_observed_edges_and_steady_axes(void) {
    nt_gamepad_report_t up = held;
    up.down = 0;
    nt_input_gamepad_feed(8, 0, 0, &held);
    nt_input_gamepad_feed(8, 0, 0, &up);
    nt_input_feed(nt_test_key(NT_KEY_A, true));
    nt_input_feed(nt_test_mouse(1.0F, 2.0F, 1));
    const nt_gamepad_t *pad = &g_nt_input.gamepads[0];
    TEST_ASSERT_FALSE(pad->connected);
    nt_input_poll();
    TEST_ASSERT_TRUE(nt_input_key_is_pressed(NT_KEY_A));
    TEST_ASSERT_TRUE(nt_input_mouse_is_pressed(NT_BUTTON_LEFT));
    TEST_ASSERT_TRUE(pad->connected);
    TEST_ASSERT_EQUAL_UINT16(0, pad->down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pad->pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pad->released);
    nt_input_gamepad_feed(8, 0, 0, &held);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pad->pressed);
    for (unsigned i = 0; i < 10; ++i) {
        nt_input_gamepad_feed(8, 0, 0, &held);
        nt_input_poll();
        TEST_ASSERT_EQUAL_MEMORY(held.axes, pad->axes, sizeof(held.axes));
        TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pad->down);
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
        nt_input_gamepad_feed(id, vid, 1, &sample);
    }
    opposite.axes[NT_GAMEPAD_LEFT_TRIGGER] = (float)removed_slot / NT_INPUT_MAX_GAMEPADS;
    nt_input_poll();
    TEST_ASSERT_EQUAL_MEMORY(opposite.axes, g_nt_input.gamepads[removed_slot].axes, sizeof(opposite.axes));
    nt_input_gamepad_remove(removed_id);
    nt_input_gamepad_feed(removed_id, vid, 1, &opposite); /* platform index reused before publication */
    nt_input_poll();
    const nt_gamepad_t *slot = &g_nt_input.gamepads[removed_slot];
    TEST_ASSERT_FALSE(slot->connected);
    TEST_ASSERT_EQUAL_UINT16(vid, slot->vid);
    TEST_ASSERT_EQUAL_UINT16(0, slot->down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), slot->released);
    const float zero[NT_GAMEPAD_AXIS_COUNT] = {0};
    TEST_ASSERT_EQUAL_MEMORY(zero, slot->axes, sizeof(zero));
    nt_input_poll();
    TEST_ASSERT_FALSE(slot->connected);
    TEST_ASSERT_EQUAL_UINT16(0, slot->vid | slot->released);
    nt_input_gamepad_feed(overflow_id, 0x45e, 0, &held); /* the overflow candidate sampled again */
    nt_input_poll();
    TEST_ASSERT_TRUE(slot->connected);
    TEST_ASSERT_EQUAL_UINT16(0x45e, slot->vid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), slot->pressed);
    TEST_ASSERT_EQUAL_UINT16(0, slot->released);
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[i].down);
        if (i != removed_slot) {
            const float trigger = (float)i / NT_INPUT_MAX_GAMEPADS;
            TEST_ASSERT_EQUAL_MEMORY(&trigger, &g_nt_input.gamepads[i].axes[NT_GAMEPAD_LEFT_TRIGGER], sizeof(trigger));
            TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[i].pressed | g_nt_input.gamepads[i].released);
        }
    }
}

static void test_neutral_removal_publishes_once(void) {
    const nt_gamepad_report_t idle = {0};
    nt_input_gamepad_feed(1, 0, 0, &idle);
    nt_input_poll();
    nt_input_gamepad_remove(1);
    nt_input_gamepad_feed(2, 0, 0, &idle); /* slot 0 still owes its disconnected frame */
    nt_input_poll();
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].released);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);
    nt_input_gamepad_feed(3, 0, 0, &idle);
    nt_input_poll();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
}

static void test_focus_loss_releases_and_return_baselines(void) {
    const nt_gamepad_report_t up = {0};
    const float zero[NT_GAMEPAD_AXIS_COUNT] = {0};
    const nt_gamepad_t *pads = g_nt_input.gamepads;
    nt_input_gamepad_feed(1, 0, 0, &held);
    nt_input_gamepad_feed(2, 0, 0, &held);
    nt_input_poll();
    nt_input_gamepad_focus(false);
    nt_input_gamepad_feed(1, 0, 0, &held);
    nt_input_gamepad_feed(3, 0, 0, &held); /* connected while unfocused */
    nt_input_poll();
    TEST_ASSERT_TRUE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].released);
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].down | pads[0].pressed);
    TEST_ASSERT_EQUAL_MEMORY(zero, pads[0].axes, sizeof(zero));
    TEST_ASSERT_TRUE(pads[2].connected);
    TEST_ASSERT_EQUAL_UINT16(0, pads[2].down | pads[2].pressed);

    nt_input_gamepad_focus(true);
    nt_input_gamepad_feed(1, 0, 0, &held);
    nt_input_gamepad_feed(2, 0, 0, &up);
    nt_input_gamepad_feed(3, 0, 0, &held);
    nt_input_gamepad_feed(4, 0, 0, &held); /* first reported after the return: a new connection */
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].down);
    TEST_ASSERT_EQUAL_MEMORY(held.axes, pads[0].axes, sizeof(held.axes));
    TEST_ASSERT_EQUAL_UINT16(0, pads[1].down | pads[1].released);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[2].down);
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].pressed | pads[0].released | pads[1].pressed | pads[2].pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[3].pressed);

    nt_input_gamepad_focus(false); /* blur and refocus inside one frame */
    nt_input_gamepad_focus(true);
    nt_input_gamepad_feed(1, 0, 0, &held);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].released);
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].pressed);
}

static void test_gate_freezes_and_reopen_baselines(void) {
    const nt_gamepad_report_t up = {0};
    const nt_gamepad_t *pads = g_nt_input.gamepads;
    nt_input_gamepad_feed(1, 0, 0, &held);
    nt_input_gamepad_feed(2, 0, 0, &held);
    nt_input_poll();
    nt_input_set_player_enabled(false);
    nt_input_gamepad_feed(1, 0, 0, &up);
    nt_input_gamepad_feed(3, 0, 0, &held); /* plugged while gated */
    nt_input_gamepad_remove(2);
    nt_input_gamepad_focus(false); /* blur under the gate releases nothing */
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].down);
    TEST_ASSERT_EQUAL_MEMORY(held.axes, pads[0].axes, sizeof(held.axes));
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].released);
    TEST_ASSERT_FALSE(pads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[1].released);
    TEST_ASSERT_TRUE(pads[2].connected);
    TEST_ASSERT_EQUAL_UINT16(0, pads[2].down);

    nt_input_gamepad_focus(true);
    nt_input_set_player_enabled(true);
    nt_input_gamepad_feed(1, 0, 0, &up);
    nt_input_gamepad_feed(3, 0, 0, &held);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].released); /* let go while gated */
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[2].down);
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].pressed | pads[2].pressed | pads[2].released);
    nt_input_gamepad_feed(1, 0, 0, &held);
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].pressed);
}

#if NT_INPUT_BOT_GAMEPADS
static void test_bot_open_gate_and_blur(void) {
    const nt_gamepad_t *pads = g_nt_input.gamepads;
    nt_input_gamepad_feed(1, 0x054C, 1, &held);
    nt_input_poll();
    /* Gate open: cannot reserve physically occupied slot; disconnect on non-bot slot is a no-op;
       free slot succeeds and ignores blur. */
    TEST_ASSERT_FALSE(nt_input_gamepad_bot_reserve(0));
    nt_input_gamepad_bot_disconnect(0);
    TEST_ASSERT_TRUE(nt_input_gamepad_bot_reserve(1));
    TEST_ASSERT_FALSE(nt_input_gamepad_bot_reserve(1)); /* already reserved */
    TEST_ASSERT_TRUE(nt_input_gamepad_bot_feed(1, 0x1234, 0x5678, &held));
    nt_input_poll();
    TEST_ASSERT_TRUE(pads[0].connected);
    nt_input_gamepad_focus(false);
    nt_input_poll();
    TEST_ASSERT_TRUE(pads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[1].down);
    TEST_ASSERT_EQUAL_UINT16(0, pads[1].released);
    nt_input_gamepad_focus(true);
    nt_input_gamepad_bot_disconnect(1);
    nt_input_poll();
    TEST_ASSERT_FALSE(pads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[1].released);
}

static void test_bot_takeover_and_reopen(void) {
    const nt_gamepad_t *pads = g_nt_input.gamepads;
    nt_input_gamepad_feed(1, 0x054C, 1, &held);
    nt_input_poll();

    /* Gate closed: takeover stages physical disconnect (returns false) then connects after poll. */
    nt_input_set_player_enabled(false);
    TEST_ASSERT_TRUE(nt_input_gamepad_bot_reserve(0));
    TEST_ASSERT_FALSE(nt_input_gamepad_bot_feed(0, 0x045E, 2, &held));
    nt_input_poll();
    TEST_ASSERT_FALSE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0x054C, pads[0].vid);
    TEST_ASSERT_TRUE(nt_input_gamepad_bot_feed(0, 0x045E, 2, &held));
    nt_input_poll();
    TEST_ASSERT_TRUE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0x045E, pads[0].vid);

    /* Caller disconnects bot then reopens gate -> poll N publishes virtual disconnect, N+1 restores P1 baseline. */
    nt_input_gamepad_bot_disconnect(0);
    nt_input_set_player_enabled(true);
    TEST_ASSERT_TRUE(nt_input_player_enabled());
    nt_input_gamepad_feed(1, 0x054C, 1, &held);
    nt_input_poll();
    TEST_ASSERT_FALSE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].released);
    nt_input_gamepad_feed(1, 0x054C, 1, &held);
    nt_input_poll();
    TEST_ASSERT_TRUE(pads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0x054C, pads[0].vid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pads[0].down);
    TEST_ASSERT_EQUAL_UINT16(0, pads[0].pressed | pads[0].released);
}
#endif

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_observed_edges_and_steady_axes);
    RUN_TEST(test_detach_and_overflow);
    RUN_TEST(test_neutral_removal_publishes_once);
    RUN_TEST(test_focus_loss_releases_and_return_baselines);
    RUN_TEST(test_gate_freezes_and_reopen_baselines);
#if NT_INPUT_BOT_GAMEPADS
    RUN_TEST(test_bot_open_gate_and_blur);
    RUN_TEST(test_bot_takeover_and_reopen);
#endif
    return UNITY_END();
}
