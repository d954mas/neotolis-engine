#include <math.h>
#include <stdio.h>
#include <string.h>

#include "unity.h"

/* Include the real native window TU directly so unit tests reach its static helpers without
   adding test-only hooks to production code. */
// NOLINTNEXTLINE(bugprone-suspicious-include)
#include "window/native/nt_window_native.c"

/* Suppress GLFW/GLX internal leaks on Linux Xvfb (matches test_window_native.c). */
const char *__lsan_default_suppressions(void);                                           // NOLINT(bugprone-reserved-identifier)
const char *__lsan_default_suppressions(void) { return "leak:extensionSupportedGLX\n"; } // NOLINT(bugprone-reserved-identifier)

_Static_assert(NT_INPUT_MAX_GAMEPADS > 0, "gamepad native tests require at least one slot");

void setUp(void) { g_nt_window = (nt_window_t){.max_dpr = 2.0F, .resizable = true}; }
void tearDown(void) {}

static void test_guid_vid_pid_parsing(void) {
    uint16_t vid = 0xFFFFU;
    uint16_t pid = 0xFFFFU;

    /* Win32 DirectInput Sony DualSense */
    parse_guid_vid_pid("030000004c050000e60c000000000000", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0x054cU, vid);
    TEST_ASSERT_EQUAL_UINT16(0x0ce6U, pid);

    /* Linux USB SDL2 GUID carries bcdDevice in bytes 12..13 */
    parse_guid_vid_pid("030000004c050000e60c000011810000", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0x054cU, vid);
    TEST_ASSERT_EQUAL_UINT16(0x0ce6U, pid);

    /* XInput synthetic GUID encodes subtype, not hardware VID/PID */
    parse_guid_vid_pid("78696e70757401000000000000000000", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0U, vid);
    TEST_ASSERT_EQUAL_UINT16(0U, pid);

    /* Win32 DirectInput name-hash GUID (bus 0x0005 holds ASCII name bytes, including short zero-padded names) */
    parse_guid_vid_pid("0500000058626f7820436f6e74726f00", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0U, vid);
    TEST_ASSERT_EQUAL_UINT16(0U, pid);
    parse_guid_vid_pid("05000000414200000000000000000000", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0U, vid);
    TEST_ASSERT_EQUAL_UINT16(0U, pid);

    /* Zero VID or PID, wrong length, or non-hex bytes */
    parse_guid_vid_pid("0300000000000000e60c000000000000", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0U, vid);
    TEST_ASSERT_EQUAL_UINT16(0U, pid);

    parse_guid_vid_pid("030000004c050000e60c00000000000", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0U, vid);
    TEST_ASSERT_EQUAL_UINT16(0U, pid);

    parse_guid_vid_pid("030000004c050000e60c000000000000ff", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0U, vid);
    TEST_ASSERT_EQUAL_UINT16(0U, pid);

    parse_guid_vid_pid("03000000zz050000e60c000000000000", &vid, &pid);
    TEST_ASSERT_EQUAL_UINT16(0U, vid);
    TEST_ASSERT_EQUAL_UINT16(0U, pid);
}

static uint16_t map_single_glfw_button(int glfw_btn) {
    GLFWgamepadstate st = {0};
    st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = -1.0F;
    st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0F;
    st.buttons[glfw_btn] = GLFW_PRESS;
    return gamepad_report_from_glfw(&st).down;
}

static void test_glfw_report_mapping_buttons_and_guide(void) {
    /* All 14 non-guide GLFW buttons map 1-to-1 onto NT_GAMEPAD_SOUTH..DPAD_RIGHT (bits 0..13). */
    uint16_t seen = 0U;
    for (int b = 0; b <= GLFW_GAMEPAD_BUTTON_LAST; ++b) {
        const uint16_t bit = map_single_glfw_button(b);
        if (b == GLFW_GAMEPAD_BUTTON_GUIDE) {
            TEST_ASSERT_EQUAL_UINT16(0U, bit);
        } else {
            TEST_ASSERT_TRUE(bit != 0U && (bit & (uint16_t)(bit - 1U)) == 0U);
            TEST_ASSERT_EQUAL_UINT16(0U, (uint16_t)(seen & bit));
            seen = (uint16_t)(seen | bit);
        }
    }
    TEST_ASSERT_EQUAL_UINT16(0x3FFFU, seen);

    /* Verify non-trivial order differences: GUIDE gap before sticks and clockwise vs cardinal D-pad. */
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_LEFT_STICK, map_single_glfw_button(GLFW_GAMEPAD_BUTTON_LEFT_THUMB));
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_RIGHT_STICK, map_single_glfw_button(GLFW_GAMEPAD_BUTTON_RIGHT_THUMB));
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_DPAD_UP, map_single_glfw_button(GLFW_GAMEPAD_BUTTON_DPAD_UP));
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_DPAD_RIGHT, map_single_glfw_button(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT));
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_DPAD_DOWN, map_single_glfw_button(GLFW_GAMEPAD_BUTTON_DPAD_DOWN));
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_DPAD_LEFT, map_single_glfw_button(GLFW_GAMEPAD_BUTTON_DPAD_LEFT));
}

static void test_glfw_report_mapping_axes_and_triggers(void) {
    /* First sample with mapped signed trigger at 0.0F must read exact 0.5F (never suppressed). */
    GLFWgamepadstate mid = {0};
    mid.axes[GLFW_GAMEPAD_AXIS_LEFT_X] = 0.03F;
    mid.axes[GLFW_GAMEPAD_AXIS_LEFT_Y] = -0.75F;
    mid.axes[GLFW_GAMEPAD_AXIS_RIGHT_X] = 1.0F;
    mid.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y] = 0.25F;
    mid.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = 0.0F;
    mid.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0F;

    nt_gamepad_report_t r = gamepad_report_from_glfw(&mid);
    const float expected_lx = 0.03F;
    const float expected_ly = -0.75F;
    const float expected_rx = 1.0F;
    const float expected_ry = 0.25F;
    const float expected_half = 0.5F;
    const float expected_zero = 0.0F;
    TEST_ASSERT_EQUAL_MEMORY(&expected_lx, &r.axes[NT_GAMEPAD_LEFT_X], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_ly, &r.axes[NT_GAMEPAD_LEFT_Y], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_rx, &r.axes[NT_GAMEPAD_RIGHT_X], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_ry, &r.axes[NT_GAMEPAD_RIGHT_Y], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_half, &r.axes[NT_GAMEPAD_LEFT_TRIGGER], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_zero, &r.axes[NT_GAMEPAD_RIGHT_TRIGGER], sizeof(float));

    /* Endpoints and XInput 8-bit midrange samples (127/255 and 128/255). */
    GLFWgamepadstate full = {0};
    full.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = (127.0F / 127.5F) - 1.0F;
    full.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = (128.0F / 127.5F) - 1.0F;
    nt_gamepad_report_t r_xmid = gamepad_report_from_glfw(&full);
    TEST_ASSERT_TRUE(r_xmid.axes[NT_GAMEPAD_LEFT_TRIGGER] < 0.5F);
    TEST_ASSERT_TRUE(r_xmid.axes[NT_GAMEPAD_RIGHT_TRIGGER] > 0.5F);
    TEST_ASSERT_TRUE(fabsf(r_xmid.axes[NT_GAMEPAD_LEFT_TRIGGER] - (127.0F / 255.0F)) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(r_xmid.axes[NT_GAMEPAD_RIGHT_TRIGGER] - (128.0F / 255.0F)) < 1e-6F);

    full.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = 1.0F;
    full.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0F;
    nt_gamepad_report_t r_end = gamepad_report_from_glfw(&full);
    const float expected_one = 1.0F;
    TEST_ASSERT_EQUAL_MEMORY(&expected_one, &r_end.axes[NT_GAMEPAD_LEFT_TRIGGER], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_zero, &r_end.axes[NT_GAMEPAD_RIGHT_TRIGGER], sizeof(float));
}

static void init_hidden_focused_window(void) {
    TEST_ASSERT_TRUE_MESSAGE(glfwInit(), "glfwInit failed");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window.width = 320;
    g_nt_window.height = 240;
    nt_window_init();
    /* Hidden windows start unfocused; force focus so nt_input publishes live axes instead of zeroing them. */
    glfw_focus_callback(s_glfw_window, GLFW_TRUE);
}

static unsigned count_glfw_mapped_pads(void) {
    unsigned count = 0U;
    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; ++jid) {
        if (glfwJoystickPresent(jid) && glfwJoystickIsGamepad(jid)) {
            count++;
        }
    }
    return count > NT_INPUT_MAX_GAMEPADS ? NT_INPUT_MAX_GAMEPADS : count;
}

static unsigned count_published_pads_and_check_triggers(void) {
    unsigned connected_count = 0U;
    for (unsigned i = 0; i < NT_INPUT_MAX_GAMEPADS; ++i) {
        if (!g_nt_input.gamepads[i].connected) {
            continue;
        }
        connected_count++;
        const float lt = g_nt_input.gamepads[i].axes[NT_GAMEPAD_LEFT_TRIGGER];
        const float rt = g_nt_input.gamepads[i].axes[NT_GAMEPAD_RIGHT_TRIGGER];
        TEST_ASSERT_TRUE(lt >= 0.0F && lt <= 1.0F);
        TEST_ASSERT_TRUE(rt >= 0.0F && rt <= 1.0F);
    }
    return connected_count;
}

static void test_native_window_gamepad_init_orders_and_reinit(void) {
    /* Standard order used by examples/hello: window_init BEFORE input_init. */
    init_hidden_focused_window();
    nt_input_init();
    const unsigned expected = count_glfw_mapped_pads();

    nt_window_poll();
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT(expected, count_published_pads_and_check_triggers());

    /* Window shutdown must cleanly detach active pads from nt_input. */
    nt_window_shutdown();
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT(0U, count_published_pads_and_check_triggers());

    /* Reverse order: input_init BEFORE window_init, reusing the same jid cleanly after remove. */
    nt_input_init();
    g_nt_window = (nt_window_t){.max_dpr = 2.0F, .resizable = true};
    init_hidden_focused_window();
    const unsigned expected_after_reinit = count_glfw_mapped_pads();
    nt_window_poll();
    nt_input_poll();
    TEST_ASSERT_EQUAL_UINT(expected_after_reinit, count_published_pads_and_check_triggers());

    nt_window_shutdown();
    nt_input_shutdown();
}

static int first_connected_jid(void) {
    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; ++jid) {
        if ((s_pad_mask & (uint16_t)(1U << (unsigned)jid)) != 0U) {
            return jid;
        }
    }
    return -1;
}

static void apply_live_mapping(int jid, const char *guid, const char *name, const char *bindings) {
    char mapping[256];
    int n = snprintf(mapping, sizeof(mapping), "%s,%s,%s", guid, name, bindings);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof(mapping));
    TEST_ASSERT_TRUE(glfwUpdateGamepadMappings(mapping));
    TEST_ASSERT_EQUAL_STRING(name, glfwGetGamepadName(jid));
}

/* Paired partial/complementary mapping check through real GLFW when a physical gamepad is present.
   Verifies that a partial mapping omitting triggers publishes exact 0.0F, while a complementary
   mapping (a0 and a0~) publishes real nonzero triggers summing to 1.0F while focused and zeros on blur. */
static void test_glfw_partial_vs_complete_mapping_live(void) {
    init_hidden_focused_window();
    nt_input_init();

    const int active_jid = first_connected_jid();
    if (active_jid < 0) {
        nt_window_shutdown();
        nt_input_shutdown();
        TEST_IGNORE_MESSAGE("no mapped gamepad attached on this host");
    }

    const char *guid = glfwGetJoystickGUID(active_jid);
    TEST_ASSERT_NOT_NULL(guid);
    const char *gp_name = glfwGetGamepadName(active_jid);
    printf("[gamepad-live] jid=%d name=\"%s\" guid=%s vid=0x%04x pid=0x%04x\n", active_jid, gp_name != NULL ? gp_name : "", guid, s_pad_vid[active_jid], s_pad_pid[active_jid]);

    /* Partial mapping (no lefttrigger / righttrigger): unmapped triggers must read exact 0.0F. */
    apply_live_mapping(active_jid, guid, "Partial Trigger Test", "a:b0,b:b1,x:b2,y:b3,leftx:a0,lefty:a1,");
    GLFWgamepadstate st = {0};
    TEST_ASSERT_TRUE(glfwGetGamepadState(active_jid, &st));
    const float expected_neg_one = -1.0F;
    TEST_ASSERT_EQUAL_MEMORY(&expected_neg_one, &st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_neg_one, &st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER], sizeof(float));

    nt_window_poll();
    nt_input_poll();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    const float expected_zero = 0.0F;
    TEST_ASSERT_EQUAL_MEMORY(&expected_zero, &g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_TRIGGER], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_zero, &g_nt_input.gamepads[0].axes[NT_GAMEPAD_RIGHT_TRIGGER], sizeof(float));

    /* Complementary trigger mapping (a0 and inverted a0~): published LT + RT must equal 1.0F while focused. */
    apply_live_mapping(active_jid, guid, "Complementary Trigger Test", "a:b0,lefttrigger:a0,righttrigger:a0~,");
    nt_window_poll();
    nt_input_poll();
    const float lt = g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_TRIGGER];
    const float rt = g_nt_input.gamepads[0].axes[NT_GAMEPAD_RIGHT_TRIGGER];
    TEST_ASSERT_TRUE(lt >= 0.0F && lt <= 1.0F && rt >= 0.0F && rt <= 1.0F);
    TEST_ASSERT_TRUE(fabsf((lt + rt) - 1.0F) < 1e-4F);

    /* Focus loss must keep the connection while zeroing published trigger axes. */
    glfw_focus_callback(s_glfw_window, GLFW_FALSE);
    nt_window_poll();
    nt_input_poll();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_MEMORY(&expected_zero, &g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_TRIGGER], sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(&expected_zero, &g_nt_input.gamepads[0].axes[NT_GAMEPAD_RIGHT_TRIGGER], sizeof(float));

    nt_window_shutdown();
    nt_input_shutdown();
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_guid_vid_pid_parsing);
    RUN_TEST(test_glfw_report_mapping_buttons_and_guide);
    RUN_TEST(test_glfw_report_mapping_axes_and_triggers);
    RUN_TEST(test_native_window_gamepad_init_orders_and_reinit);
    RUN_TEST(test_glfw_partial_vs_complete_mapping_live);
    return UNITY_END();
}
