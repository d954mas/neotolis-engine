#include <glad/gl.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <stdlib.h>
#include <string.h>

#include "test_helpers/nt_assert_trap.h"
#include "unity.h"

/* The window TU below calls these instead of GLFW: they set the monitor and record the calls. */
static float s_fake_scale;
static int s_fake_platform;
static bool s_fake_unavailable;
static int s_made; /* glfwCreateCursor calls */
static int s_made_width;
static int s_made_height;
static int s_made_hot_x;
static int s_made_hot_y;
static uint8_t s_made_pixels[16 * 4];
static GLFWcursor *s_shown;
static int s_shows; /* glfwSetCursor calls */

// NOLINTNEXTLINE(readability-non-const-parameter): the GLFW signature
static void fake_content_scale(GLFWwindow *window, float *x, float *y) {
    (void)window;
    (void)y;
    *x = s_fake_scale;
}

static GLFWcursor *fake_create_cursor(const GLFWimage *image, int hot_x, int hot_y) {
    s_made++;
    s_made_width = image->width;
    s_made_height = image->height;
    s_made_hot_x = hot_x;
    s_made_hot_y = hot_y;
    const size_t bytes = (size_t)image->width * (size_t)image->height * 4U;
    memcpy(s_made_pixels, image->pixels, bytes < sizeof s_made_pixels ? bytes : sizeof s_made_pixels);
    return s_fake_unavailable ? NULL : glfwCreateCursor(image, hot_x, hot_y);
}

static GLFWcursor *fake_create_standard_cursor(int shape) { return s_fake_unavailable ? NULL : glfwCreateStandardCursor(shape); }

static void fake_set_cursor(GLFWwindow *window, GLFWcursor *cursor) {
    s_shown = cursor;
    s_shows++;
    glfwSetCursor(window, cursor);
}

static void fake_destroy_cursor(GLFWcursor *cursor) {
    TEST_ASSERT_TRUE_MESSAGE(cursor == NULL || cursor != s_shown, "destroying the shown cursor flashes the arrow");
    glfwDestroyCursor(cursor);
}

static int fake_platform(void) { return s_fake_platform; }

#define glfwGetWindowContentScale fake_content_scale
#define glfwCreateCursor fake_create_cursor
#define glfwCreateStandardCursor fake_create_standard_cursor
#define glfwSetCursor fake_set_cursor
#define glfwDestroyCursor fake_destroy_cursor
#define glfwGetPlatform fake_platform
// NOLINTNEXTLINE(bugprone-suspicious-include)
#include "window/native/nt_window_native.c"

/* Suppress GLFW/GLX internal leaks on Linux Xvfb (matches test_window_native.c). */
const char *__lsan_default_suppressions(void);                                           // NOLINT(bugprone-reserved-identifier)
const char *__lsan_default_suppressions(void) { return "leak:extensionSupportedGLX\n"; } // NOLINT(bugprone-reserved-identifier)

static uint8_t s_image[256 * 256 * 4];

static nt_cursor_image_desc_t image_desc(uint32_t width, uint32_t height, uint32_t size) { return (nt_cursor_image_desc_t){.rgba = s_image, .width = width, .height = height, .size = size}; }

static void init_window(void) {
    TEST_ASSERT_TRUE_MESSAGE(glfwInit(), "glfwInit failed");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    g_nt_window = (nt_window_t){.max_dpr = 2.0F, .resizable = true, .width = 320, .height = 240};
    nt_window_init();
}

void setUp(void) {
    s_fake_scale = 1.0F;
    s_fake_platform = GLFW_PLATFORM_WIN32;
    s_fake_unavailable = false;
    s_made = 0;
    s_shown = NULL;
    s_shows = 0;
    memset(s_image, 255, sizeof s_image);
}
void tearDown(void) { nt_window_shutdown(); }

/* The first size and hotspot come from the init scale: no poll runs before the registration. */
static void test_shown_size_and_hotspot(void) {
    static const struct {
        int platform;
        float scale;
        uint32_t width, height, hot_x, hot_y;
        uint32_t size;
        int out_width, out_height, out_hot_x, out_hot_y;
    } k_cases[] = {
        {GLFW_PLATFORM_WIN32, 1.5F, 128, 128, 127, 64, 32, 48, 48, 47, 24}, /* down */
        {GLFW_PLATFORM_WIN32, 1.5F, 32, 32, 31, 1, 32, 48, 48, 46, 1},      /* up */
        {GLFW_PLATFORM_WIN32, 1.5F, 14, 21, 13, 20, 9, 14, 21, 13, 20},     /* drawn for the scale, 13.5 rounded up: 1:1 */
        {GLFW_PLATFORM_WIN32, 1.0F, 256, 1, 255, 0, 64, 64, 1, 63, 0},      /* a side never rounds to 0 */
        {GLFW_PLATFORM_WIN32, 1.5F, 64, 32, 10, 31, 32, 48, 24, 7, 23},     /* the aspect */
        {GLFW_PLATFORM_X11, 2.0F, 64, 64, 5, 6, 32, 64, 64, 5, 6},          /* physical pixels */
        {GLFW_PLATFORM_COCOA, 2.0F, 64, 64, 5, 6, 32, 32, 32, 2, 3},        /* points */
    };
    for (size_t i = 0; i < sizeof k_cases / sizeof k_cases[0]; ++i) {
        s_fake_platform = k_cases[i].platform;
        s_fake_scale = k_cases[i].scale;
        init_window();
        TEST_ASSERT_TRUE(g_nt_window.display_scale == k_cases[i].scale);
        nt_cursor_image_desc_t desc = image_desc(k_cases[i].width, k_cases[i].height, k_cases[i].size);
        desc.hot_x = k_cases[i].hot_x;
        desc.hot_y = k_cases[i].hot_y;
        nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
        TEST_ASSERT_EQUAL_INT(k_cases[i].out_width, s_made_width);
        TEST_ASSERT_EQUAL_INT(k_cases[i].out_height, s_made_height);
        TEST_ASSERT_EQUAL_INT(k_cases[i].out_hot_x, s_made_hot_x);
        TEST_ASSERT_EQUAL_INT(k_cases[i].out_hot_y, s_made_hot_y);
        nt_window_shutdown();
    }
}

static void expect_pixels(const uint8_t *expected, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        TEST_ASSERT_INT_WITHIN_MESSAGE(1, expected[i], s_made_pixels[i], "channel");
    }
}

static void test_pixels(void) {
    init_window();

    /* 1:1: every byte, with both axes told apart. */
    for (int i = 0; i < 3 * 2 * 4; ++i) {
        s_image[i] = (uint8_t)((i * 11) + 1);
    }
    nt_cursor_image_desc_t desc = image_desc(3, 2, 3);
    nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s_image, s_made_pixels, 3 * 2 * 4);

    /* Down 4 -> 1: the transparent green half does not tint the red one. */
    for (int i = 0; i < 4 * 4; ++i) {
        const uint8_t red[4] = {255, 0, 0, 255};
        const uint8_t clear_green[4] = {0, 255, 0, 0};
        memcpy(&s_image[(size_t)i * 4U], i % 4 < 2 ? red : clear_green, 4);
    }
    desc = image_desc(4, 4, 1);
    nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
    expect_pixels((const uint8_t[]){255, 0, 0, 128}, 4);

    /* Down 4 -> 3: fractional coverage, 1 + 1/3 source pixels each. */
    static const uint8_t k_row[] = {255, 0, 0, 255, 0, 0, 255, 255, 9, 9, 9, 0, 0, 255, 0, 128};
    memcpy(s_image, k_row, sizeof k_row);
    desc = image_desc(4, 1, 3);
    nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
    expect_pixels((const uint8_t[]){191, 0, 64, 255, 0, 0, 255, 128, 0, 255, 0, 96}, 12);

    /* Up 2 -> 3. */
    desc = image_desc(2, 1, 3);
    nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
    expect_pixels((const uint8_t[]){255, 0, 0, 255, 128, 0, 128, 255, 0, 0, 255, 255}, 12);
}

static void test_choice_and_replacement(void) {
    init_window();
    nt_window_set_cursor(NT_CURSOR_SYSTEM_ARROW);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, s_shows, "the arrow already shows after init");

    nt_window_set_cursor(NT_CURSOR_SYSTEM_POINTER);
    TEST_ASSERT_EQUAL_PTR(s_system_cursors[NT_CURSOR_SYSTEM_POINTER], s_shown);
    nt_window_set_cursor(NT_CURSOR_SYSTEM_POINTER);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, s_shows, "a repeated choice is free");

    const uint32_t last = NT_CURSOR_GAME + NT_CURSOR_MAX_GAME - 1U;
    nt_cursor_image_desc_t desc = image_desc(32, 32, 32);
    nt_window_set_cursor_image(last, &desc);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, s_shows, "filling a slot chooses nothing");
    nt_window_set_cursor(last);
    TEST_ASSERT_NOT_NULL(s_shown);

    desc = image_desc(16, 16, 16);
    nt_window_set_cursor_image(last, &desc); /* the shown one: fake_destroy_cursor checks the order */
    TEST_ASSERT_EQUAL_INT(16, s_made_width);
    TEST_ASSERT_EQUAL_PTR(s_cursor_slots[NT_CURSOR_MAX_GAME - 1].cursor, s_shown);
    TEST_ASSERT_EQUAL_INT(3, s_shows);

    nt_window_set_cursor(NT_CURSOR_SYSTEM_ARROW);
    TEST_ASSERT_NULL(s_shown);
}

static int glfw_cursor_mode(void) { return glfwGetInputMode(s_glfw_window, GLFW_CURSOR); }

static void test_hidden_and_lock(void) {
    init_window();
    nt_window_set_cursor(NT_CURSOR_HIDDEN);
    TEST_ASSERT_EQUAL_INT(GLFW_CURSOR_HIDDEN, glfw_cursor_mode());
    nt_window_set_mouse_lock(true);
    TEST_ASSERT_EQUAL_INT(GLFW_CURSOR_DISABLED, glfw_cursor_mode());
    nt_window_set_mouse_lock(false);
    TEST_ASSERT_EQUAL_INT(GLFW_CURSOR_HIDDEN, glfw_cursor_mode());

    nt_window_set_mouse_lock(true);
    nt_window_set_cursor(NT_CURSOR_SYSTEM_TEXT);
    TEST_ASSERT_EQUAL_INT_MESSAGE(GLFW_CURSOR_DISABLED, glfw_cursor_mode(), "a choice does not end the lock");
    nt_window_set_mouse_lock(false);
    TEST_ASSERT_EQUAL_INT(GLFW_CURSOR_NORMAL, glfw_cursor_mode());
    TEST_ASSERT_EQUAL_PTR(s_system_cursors[NT_CURSOR_SYSTEM_TEXT], s_shown);
}

static void test_display_scale_change(void) {
    init_window();
    nt_cursor_image_desc_t desc = image_desc(64, 64, 32);
    nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
    nt_window_set_cursor_image(NT_CURSOR_GAME + 5, &desc);
    nt_window_set_cursor(NT_CURSOR_GAME + 5);
    memset(s_image, 0, sizeof s_image); /* the engine kept its copy */

    s_fake_scale = 1.5F;
    nt_window_poll();
    TEST_ASSERT_TRUE(g_nt_window.display_scale == 1.5F);
    TEST_ASSERT_EQUAL_INT_MESSAGE(4, s_made, "each filled slot once");
    TEST_ASSERT_EQUAL_INT(48, s_made_width);
    TEST_ASSERT_EQUAL_HEX8(255, s_made_pixels[0]);
    TEST_ASSERT_EQUAL_PTR(s_cursor_slots[5].cursor, s_shown);

    nt_window_poll();
    s_fake_scale = 0.0F; /* Windows failed to tell */
    nt_window_poll();
    TEST_ASSERT_TRUE(g_nt_window.display_scale == 1.5F);
    TEST_ASSERT_EQUAL_INT(4, s_made);
}

static void test_shutdown_empties_slots(void) {
    const nt_cursor_image_desc_t desc = image_desc(32, 32, 32);
    init_window();
    nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
    nt_window_set_cursor(NT_CURSOR_GAME);
    nt_window_shutdown();

    init_window();
    NT_TEST_EXPECT_ASSERT(nt_window_set_cursor(NT_CURSOR_GAME));
    s_shown = NULL;
    nt_window_set_cursor_image(NT_CURSOR_GAME, &desc);
    nt_window_set_cursor(NT_CURSOR_GAME);
    TEST_ASSERT_NOT_NULL(s_shown);
}

static void test_unavailable_cursor_shows_arrow(void) {
    s_fake_unavailable = true;
    init_window();
    nt_window_set_cursor(NT_CURSOR_SYSTEM_MOVE);
    nt_window_set_cursor_image(NT_CURSOR_GAME, &(nt_cursor_image_desc_t){.rgba = s_image, .width = 8, .height = 8, .size = 8});
    nt_window_set_cursor(NT_CURSOR_GAME);
    TEST_ASSERT_EQUAL_INT(2, s_shows);
    TEST_ASSERT_NULL(s_shown);
}

static void expect_bad_image(nt_cursor_image_desc_t desc) { NT_TEST_EXPECT_ASSERT(nt_window_assert_cursor_image(NT_CURSOR_GAME, &desc)); }

static void test_contract_asserts(void) {
    const nt_cursor_image_desc_t good = image_desc(32, 32, 32);
    NT_TEST_EXPECT_ASSERT(nt_window_set_cursor_image(NT_CURSOR_GAME, &good)); /* before init */
    NT_TEST_EXPECT_ASSERT(nt_window_set_cursor(NT_CURSOR_SYSTEM_POINTER));

    init_window();
    NT_TEST_EXPECT_ASSERT(nt_window_set_cursor(NT_CURSOR_GAME + NT_CURSOR_MAX_GAME));
    NT_TEST_EXPECT_ASSERT(nt_window_set_cursor_image(NT_CURSOR_SYSTEM_ARROW, &good));
    NT_TEST_EXPECT_ASSERT(nt_window_set_cursor_image(NT_CURSOR_GAME + NT_CURSOR_MAX_GAME, &good));
    NT_TEST_EXPECT_ASSERT(nt_window_assert_cursor_image(NT_CURSOR_GAME, NULL));

    nt_cursor_image_desc_t desc = good;
    desc.rgba = NULL;
    expect_bad_image(desc);
    expect_bad_image(image_desc(0, 32, 32));
    expect_bad_image(image_desc(32, 0, 32));
    expect_bad_image(image_desc(32, 32, 0));
    expect_bad_image(image_desc(32, 32, 129));
    expect_bad_image(image_desc(32, 64, 65)); /* shown height 130 */
    desc = good;
    desc.hot_x = 32;
    expect_bad_image(desc);
    desc = good;
    desc.hot_y = 32;
    expect_bad_image(desc);
    TEST_ASSERT_EQUAL_INT(0, s_made);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_shown_size_and_hotspot);
    RUN_TEST(test_pixels);
    RUN_TEST(test_choice_and_replacement);
    RUN_TEST(test_hidden_and_lock);
    RUN_TEST(test_display_scale_change);
    RUN_TEST(test_shutdown_empties_slots);
    RUN_TEST(test_unavailable_cursor_shows_arrow);
    RUN_TEST(test_contract_asserts);
    return UNITY_END();
}
