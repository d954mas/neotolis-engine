/* devapi input.* group via submit() (no socket). Scheduling: write g_nt_app.frame, call
   nt_devapi_update() (releases due entries only on a real sim-advance), then nt_input_poll(). */

/* System headers before Unity to avoid noreturn / __declspec conflict on MSVC */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* clang-format off */
#include "app/nt_app.h"
#include "devapi/nt_devapi_input_internal.h" /* the schedule-fill tests derive from the real sched cap */
#include "devapi/nt_devapi_internal.h" /* nt_devapi_update (via nt_devapi.h) — ticks the schedule on a sim-advance */
#include "input/nt_input.h"
#include "input/nt_input_feed.h"
#include "test_helpers/nt_input_test_frame.h"
#include "window/nt_window.h"        /* g_nt_window.fb_height: set, to show input.* ignores it */
#include "unity.h"
/* clang-format on */

/* A framebuffer height the input.* handlers must not use: their x/y are device px, top-left, injected as given. */
#define TEST_FB_HEIGHT 600U

void setUp(void) {
    TEST_ASSERT_EQUAL(NT_OK, nt_devapi_init());
    nt_devapi_register_input();             /* re-registers input -> resets the schedule */
    nt_input_init();                        /* clean input state */
    g_nt_window.fb_height = TEST_FB_HEIGHT; /* a flip by it would show */
}

void tearDown(void) { nt_devapi_shutdown(); }

/* ---- frame driving ---- */

/* One real sim-advance: bump the frame, run devapi update (which sees the advance and injects the due
   schedule entries), then poll to publish them. */
static void advance(void) {
    g_nt_app.frame++;
    nt_devapi_update();
    nt_input_poll();
}

/* A frozen tick (pause / manual-idle): frame UNCHANGED, so nt_devapi_update releases nothing. poll
   still runs (real device input would still flow), but no scheduled inject is released. */
static void tick_no_advance(void) {
    nt_devapi_update();
    nt_input_poll();
}

/* ---- helpers (clone of test_devapi_time.c cadence) ---- */

/* Parse `resp`, assert ok:false + error.code == "bad_params", free the tree. */
static void assert_bad_params(const char *resp) {
    TEST_ASSERT_NOT_NULL(resp);
    cJSON *root = cJSON_Parse(resp);
    TEST_ASSERT_NOT_NULL(root);
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root, "ok")));
    cJSON *err = cJSON_GetObjectItemCaseSensitive(root, "error");
    TEST_ASSERT_EQUAL_STRING("bad_params", cJSON_GetObjectItemCaseSensitive(err, "code")->valuestring);
    cJSON_Delete(root);
}

/* Parse `resp`, assert ok:true, return the (borrowed) root — caller deletes. */
static cJSON *parse_ok(const char *resp) {
    TEST_ASSERT_NOT_NULL(resp);
    cJSON *root = cJSON_Parse(resp);
    TEST_ASSERT_NOT_NULL(root);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "ok")));
    return root;
}

static bool endpoints_has_method_with_shapes(const char *method) {
    const char *resp = nt_devapi_submit("{\"method\":\"endpoints\"}");
    cJSON *root = parse_ok(resp);
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    cJSON *commands = cJSON_GetObjectItemCaseSensitive(result, "commands");
    bool found = false;
    cJSON *cmd = NULL;
    cJSON_ArrayForEach(cmd, commands) {
        const cJSON *m = cJSON_GetObjectItemCaseSensitive(cmd, "method");
        if (cJSON_IsString(m) && strcmp(m->valuestring, method) == 0) {
            const cJSON *ps = cJSON_GetObjectItemCaseSensitive(cmd, "params_shape");
            const cJSON *rs = cJSON_GetObjectItemCaseSensitive(cmd, "result_shape");
            found = cJSON_IsString(ps) && strlen(ps->valuestring) > 0 && cJSON_IsString(rs) && strlen(rs->valuestring) > 0;
            break;
        }
    }
    cJSON_Delete(root);
    return found;
}

/* ---- discovery ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_input_group_registers(void) {
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.key"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.pointer"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.move"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.click"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.wheel"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.drag"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.gesture"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.button"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.set_player_enabled"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.text"));
}

/* ---- forwarding (ok envelopes; fire-and-forget, never deferred) ---- */

static void test_input_key_ok(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
}

static void test_input_key_hold_ok(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"SPACE\",\"hold\":3}}"));
    cJSON_Delete(root);
}

static void test_input_pointer_ok(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"down\",\"id\":0,\"x\":10,\"y\":20}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
    advance();
    const nt_pointer_t *slot = &g_nt_input.pointers[1];
    TEST_ASSERT_TRUE(slot->buttons[NT_BUTTON_LEFT].is_pressed); /* a contact presses without buttons */
    TEST_ASSERT_TRUE(slot->x >= 9.999F && slot->x <= 10.001F);
    TEST_ASSERT_TRUE(slot->y >= 19.999F && slot->y <= 20.001F);
}

static void test_input_click_queues_two(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":5,\"y\":6}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
}

static void test_input_gesture_queues_ordered(void) {
    /* down@0 carries point[0]; a move per SUBSEQUENT point (no redundant move@0 for point[0]) + up.
       2 points -> down + 1 move + up = 3 entries. */
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.gesture\",\"params\":{\"id\":1,\"points\":[[0,0],[5,5]]}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(3, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
}

static void test_input_set_player_enabled_ok(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":false}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(result, "enabled")));
    cJSON_Delete(root);
    /* restore so a leaked gate state can't affect later tests in the same process */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":true}}")));
}

/* Handing control back keeps the schedule: the bot's pending release still lands. */
static void test_input_set_player_enabled_true_keeps_schedule(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":false}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"hold\":2}}")));
    advance();
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":true}}")));
    advance();
    advance();
    advance();
    TEST_ASSERT_FALSE(nt_input_key_is_down(NT_KEY_A));
}

/* ---- input.text ---- */

static void test_input_text_ok(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"hi\"}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
}

/* A 2-byte UTF-8 sequence (U+00E9 é) decodes to ONE codepoint. */
static void test_input_text_utf8_multibyte(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"\\u00e9\"}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
}

/* ---- bad_params (fail-fast, never assert) ---- */

static void test_input_key_unknown_name_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"NOPE\"}}")); }

static void test_input_key_wrong_type_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":123}}")); }

static void test_input_pointer_bad_action_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"xyz\",\"id\":0,\"x\":1,\"y\":2}}")); }

static void test_input_pointer_bad_type_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"move\",\"id\":0,\"x\":1,\"y\":2,\"type\":\"finger\"}}"));
    /* the mouse has its own commands: input.pointer is touch/pen only */
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"down\",\"id\":0,\"x\":1,\"y\":2,\"type\":\"mouse\"}}"));
}

static void test_input_text_bad_type_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":42}}")); }

static void test_input_set_player_enabled_bad_type_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":1}}")); }

/* ---- out-of-domain numeric bot input -> bad_params (never silently coerced) ---- */

static void test_input_pointer_negative_id_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"down\",\"id\":-1,\"x\":1,\"y\":2}}")); }

static void test_input_pointer_buttons_out_of_range_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"down\",\"id\":0,\"x\":1,\"y\":2,\"buttons\":8}}"));
}

static void test_input_click_button_out_of_range_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":1,\"y\":2,\"button\":8}}")); }

static void test_input_button_out_of_range_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.button\",\"params\":{\"buttons\":256}}")); }

/* ---- multi-event sugar is whole-or-nothing on a near-full SCHEDULE ---- */

/* Each input.key (no hold) stages exactly 1 schedule entry; we never advance(), so none drain.
   Leaves the schedule with `free` slots to probe whole-or-nothing reservation. */
static void fill_schedule_leaving(uint32_t free) {
    for (uint32_t i = 0; i < NT_DEVAPI_INPUT_SCHED_MAX - free; i++) {
        cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}")));
    }
}

/* A click needs 2 entries; with only 1 free it must reject WHOLE and enqueue nothing (no orphan DOWN).
   Proof of "nothing enqueued": after the reject, exactly 1 free slot must remain — one 1-entry key
   then succeeds and a second overflows. */
static void test_input_click_near_full_atomic(void) {
    fill_schedule_leaving(1U);
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":5,\"y\":6}}"));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"B\"}}"))); /* the 1 free slot survived */
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"C\"}}"));      /* now full -> proves click wrote nothing */
}

/* A 2-point gesture needs 3 entries (down + 1 move + up); with only 2 free it rejects whole. */
static void test_input_gesture_near_full_atomic(void) {
    fill_schedule_leaving(2U);
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gesture\",\"params\":{\"id\":1,\"points\":[[0,0],[5,5]]}}"));
    /* 2 free slots must remain intact: two 1-entry keys succeed, the third overflows. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"B\"}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"C\"}}")));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"D\"}}"));
}

/* Each command checks the free slots for its whole command before its first entry; with one slot too
   few it answers the overflow error instead of reaching the scheduler's assert. */
static void expect_overflow(uint32_t free, const char *request) {
    advance(); /* releases every queued entry (all at offset 0), emptying the schedule */
    fill_schedule_leaving(free);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(nt_devapi_submit(request), "inject schedule overflow"), request);
}

static void test_every_command_preflights_its_entries(void) {
    expect_overflow(0U, "{\"method\":\"input.key\",\"params\":{\"key\":\"B\"}}");
    expect_overflow(1U, "{\"method\":\"input.key\",\"params\":{\"key\":\"B\",\"hold\":2}}");
    expect_overflow(0U, "{\"method\":\"input.pointer\",\"params\":{\"action\":\"down\",\"id\":1,\"x\":1,\"y\":1}}");
    expect_overflow(0U, "{\"method\":\"input.move\",\"params\":{\"x\":1,\"y\":1}}");
    expect_overflow(1U, "{\"method\":\"input.click\",\"params\":{\"x\":1,\"y\":1}}");
    expect_overflow(0U, "{\"method\":\"input.wheel\",\"params\":{\"dy\":1}}");
    expect_overflow(1U, "{\"method\":\"input.wheel\",\"params\":{\"dy\":1,\"x\":1,\"y\":1}}");
    expect_overflow(2U, "{\"method\":\"input.drag\",\"params\":{\"from\":[0,0],\"to\":[1,1],\"frames\":1}}");
    expect_overflow(2U, "{\"method\":\"input.gesture\",\"params\":{\"id\":1,\"points\":[[0,0],[5,5]]}}");
    expect_overflow(0U, "{\"method\":\"input.button\",\"params\":{\"buttons\":1}}");
    expect_overflow(1U, "{\"method\":\"input.text\",\"params\":{\"text\":\"ab\"}}");
}

/* ---- input.text malformed-UTF-8 reject paths ---- */

/* Raw 0xFF byte (NOT a \u escape, which would produce valid UTF-8) -> malformed lead byte. cJSON
   copies high bytes between quotes verbatim, so the handler's decoder is what rejects it. */
static void test_input_text_bad_lead_byte_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"\xff\"}}")); }

/* A 2-byte lead (0xC0) with no continuation byte -> truncated sequence -> bad_params. */
static void test_input_text_truncated_continuation_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"\xc0\"}}")); }

/* ---- structurally-valid-but-invalid UTF-8 scalars -> bad_params ---- */

/* Overlong: 0xC0 0x80 is a 2-byte form of U+0000 (below the 2-byte minimum 0x80). */
static void test_input_text_overlong_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"\xc0\x80\"}}")); }

/* UTF-16 surrogate: 0xED 0xA0 0x80 decodes to U+D800 (illegal scalar in UTF-8). */
static void test_input_text_surrogate_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"\xed\xa0\x80\"}}")); }

/* Out-of-range: 0xF4 0x90 0x80 0x80 decodes to U+110000 (> U+10FFFF). */
static void test_input_text_above_max_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"\xf4\x90\x80\x80\"}}")); }

/* ---- empty text is valid -> queued:0 (no-op), NOT bad_params ---- */

static void test_input_text_empty_queued_zero(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"\"}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
}

/* ---- > 32 codepoints can never land whole in one frame -> bad_params ---- */

/* Build an input.text request of `count` ASCII 'a's so the boundary derives from the real cap. */
static char *make_text_request(uint32_t count) {
    static const char k_prefix[] = "{\"method\":\"input.text\",\"params\":{\"text\":\"";
    static const char k_suffix[] = "\"}}";
    size_t prefix_len = sizeof(k_prefix) - 1;
    size_t suffix_len = sizeof(k_suffix) - 1;
    char *buf = malloc(prefix_len + count + suffix_len + 1);
    TEST_ASSERT_NOT_NULL(buf);
    memcpy(buf, k_prefix, prefix_len);
    memset(buf + prefix_len, 'a', count);
    memcpy(buf + prefix_len + count, k_suffix, suffix_len + 1);
    return buf;
}

/* One over NT_INPUT_CHAR_MAX: can never land whole in one frame. queued must never overstate. */
static void test_input_text_exceeds_char_max_bad_params(void) {
    char *req = make_text_request(NT_INPUT_CHAR_MAX + 1U);
    assert_bad_params(nt_devapi_submit(req));
    free(req);
}

/* Exactly NT_INPUT_CHAR_MAX codepoints is the boundary -> still accepted (queued:MAX). */
static void test_input_text_at_char_max_ok(void) {
    char *req = make_text_request(NT_INPUT_CHAR_MAX);
    cJSON *root = parse_ok(nt_devapi_submit(req));
    free(req);
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(NT_INPUT_CHAR_MAX, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
}

/* The cap is per frame, not per command: a second batch that would not fit the same frame is rejected,
   so a reply's queued is always what the game reads. */
static void test_input_text_second_batch_over_frame_cap_bad_params(void) {
    char *req = make_text_request(NT_INPUT_CHAR_MAX);
    cJSON_Delete(parse_ok(nt_devapi_submit(req)));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"x\"}}"));
    advance();
    cJSON_Delete(parse_ok(nt_devapi_submit(req))); /* the next frame has room again */
    free(req);
    uint32_t n = 0;
    uint32_t cp = 0;
    while (nt_input_pop_char(&cp)) {
        n++;
    }
    TEST_ASSERT_EQUAL_UINT32(NT_INPUT_CHAR_MAX, n);
}

/* ---- hold / frame_stride strict integral+sign parse (not silent valueint truncation) ---- */

static void test_input_key_hold_fractional_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"hold\":2.9}}")); }

static void test_input_key_hold_negative_fractional_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"hold\":-0.5}}")); }

static void test_input_gesture_frame_stride_fractional_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gesture\",\"params\":{\"id\":1,\"points\":[[0,0],[5,5]],\"frame_stride\":1.5}}"));
}

/* A fractional button mask must NOT silently truncate to an int (symmetric with hold/id). */
static void test_input_button_fractional_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.button\",\"params\":{\"buttons\":2.5}}")); }

static void test_input_click_button_fractional_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":1,\"y\":2,\"button\":1.9}}")); }

static void test_input_pointer_buttons_fractional_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"down\",\"id\":0,\"x\":1,\"y\":2,\"buttons\":2.5}}"));
}

/* ---- non-finite coordinate / wheel-delta bot input -> bad_params (never stored as inf/nan) ---- */

/* 1e309 overflows strtod to +inf as a double -> rejected before narrowing. JSON has no NaN literal
   and cJSON's number scanner only consumes [0-9eE+-.] (a bare `nan` token fails the whole parse, not
   a number we could store), so the second non-finite vector is a FINITE double past FLT_MAX (1e300):
   isfinite(double) passes but isfinite((float)v) fails -> the float-narrow guard rejects it. */
static void test_input_move_inf_x_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.move\",\"params\":{\"x\":1e309,\"y\":0}}")); }

static void test_input_move_overfloat_y_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.move\",\"params\":{\"x\":0,\"y\":1e300}}")); }

static void test_input_click_inf_x_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":1e309,\"y\":0}}")); }

static void test_input_pointer_inf_y_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"down\",\"id\":0,\"x\":0,\"y\":1e309}}")); }

static void test_input_pointer_overfloat_x_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.pointer\",\"params\":{\"action\":\"move\",\"id\":0,\"x\":1e300,\"y\":0}}")); }

static void test_input_gesture_inf_point_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.gesture\",\"params\":{\"id\":1,\"points\":[[0,0],[1e309,5]]}}")); }

static void test_input_wheel_inf_dx_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.wheel\",\"params\":{\"dx\":1e309}}")); }

static void test_input_wheel_overfloat_dy_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.wheel\",\"params\":{\"dy\":1e300}}")); }

/* ---- scheduling: offset-0 applies on the next advancing update ---- */

/* input.key down@0 -> not visible until a sim-advance ticks the schedule + polls. */
static void test_sched_offset0_applies_on_advance(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}"))); /* down@0 staged in schedule */
    tick_no_advance();                                                                                 /* a frozen tick polls but releases nothing */
    TEST_ASSERT_FALSE(nt_input_key_is_down(NT_KEY_A));
    advance();
    TEST_ASSERT_TRUE(nt_input_key_is_pressed(NT_KEY_A));
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
}

/* A frozen tick releases NOTHING: an enqueued down@0 stays unscheduled while the frame is unchanged
   (pause / manual-idle), then lands on the next real advance. */
static void test_sched_pause_freeze(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}")));
    tick_no_advance(); /* frame frozen -> schedule releases nothing */
    TEST_ASSERT_FALSE(nt_input_key_is_down(NT_KEY_A));
    tick_no_advance(); /* still frozen */
    TEST_ASSERT_FALSE(nt_input_key_is_down(NT_KEY_A));
    advance(); /* real advance -> down@0 releases + applies */
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
}

/* Reset drops ONLY the devapi-owned schedule (a pending UP never resurfaces); already-APPLIED input
   is game-owned and stays held — the engine must not release it on a client drop. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_reset_drops_schedule_keeps_applied_input(void) {
    /* down@0 + up@100: the DOWN applies on the first advance, the UP is far in the future. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"hold\":100}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":4,\"y\":5,\"hold\":100}}")));
    advance(); /* DOWNs apply; key A held, left button held, UPs still scheduled */
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    TEST_ASSERT_TRUE(nt_input_mouse_is_down(NT_BUTTON_LEFT));

    nt_devapi_run_reset_hooks(); /* simulate client disconnect: drop the schedule, KEEP applied input */
    nt_input_poll();
    /* Applied input is game-owned -> still held after the reset (NOT released by the engine). */
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    TEST_ASSERT_TRUE(nt_input_mouse_is_down(NT_BUTTON_LEFT));

    /* The scheduled UP WAS dropped (devapi-owned) -> it must not resurface on later advances; the
       key/button stay held because nothing releases them (the engine no longer does). */
    advance();
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    TEST_ASSERT_TRUE(nt_input_mouse_is_down(NT_BUTTON_LEFT));
}

/* A client that leaves gated hands the player back; an observer leaving keeps the real mouse. */
static void test_reset_reenables_player(void) {
    nt_input_feed(nt_test_mouse(10.0F, 10.0F, 0));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":false}}")));
    nt_devapi_run_reset_hooks();
    nt_input_feed(nt_test_key(NT_KEY_B, true));
    nt_input_poll();
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_B));
    nt_input_poll(); /* a released mouse would still publish once */
    TEST_ASSERT_TRUE(g_nt_input.pointers[0].active);
}

/* input.key{hold:3} = down@0 + up@3: held across exactly 3 advances, released on the 4th. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_sched_hold_releases_after_n_advances(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"hold\":3}}")));
    advance(); /* down@0 applies; up frames_remaining 3->2 */
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    advance(); /* up 2->1 */
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    advance(); /* up 1->0 */
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    advance(); /* up==0 releases */
    TEST_ASSERT_FALSE(nt_input_key_is_down(NT_KEY_A));
    TEST_ASSERT_TRUE(nt_input_key_is_released(NT_KEY_A));
}

/* input.click default hold=1: DOWN frame N (pressed+down), UP frame N+1 (released, not down). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_sched_click_default_hold(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":5,\"y\":6}}")));
    advance(); /* down@0 applies; up frames_remaining 1->0 (not released yet) */
    TEST_ASSERT_TRUE(nt_input_mouse_is_pressed(NT_BUTTON_LEFT));
    TEST_ASSERT_TRUE(nt_input_mouse_is_down(NT_BUTTON_LEFT));
    TEST_ASSERT_FALSE(nt_input_mouse_is_released(NT_BUTTON_LEFT));
    advance(); /* up==0 releases */
    TEST_ASSERT_TRUE(nt_input_mouse_is_released(NT_BUTTON_LEFT));
    TEST_ASSERT_FALSE(nt_input_mouse_is_down(NT_BUTTON_LEFT));
}

/* gesture ordering across frames: down@0, move@1, up@2 (2 points, stride 1 -> last_offset=1; up@1).
   3 points keep the offsets clean: down@0 + move@1 + move@2 + up@2. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_sched_gesture_ordered_across_frames(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gesture\",\"params\":{\"id\":3,\"type\":\"touch\",\"points\":[[0,5],[10,15],[20,25]]}}")));
    nt_pointer_t *slot = NULL;
    advance(); /* down@0 lands at (0,5) */
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (g_nt_input.pointers[i].active && g_nt_input.pointers[i].id == 3U) {
            slot = &g_nt_input.pointers[i];
        }
    }
    TEST_ASSERT_NOT_NULL(slot);
    TEST_ASSERT_TRUE(slot->x >= -0.001F && slot->x <= 0.001F);
    TEST_ASSERT_TRUE(slot->y >= 4.999F && slot->y <= 5.001F);
    advance(); /* move@1 -> (10,15) */
    TEST_ASSERT_TRUE(slot->x >= 9.999F && slot->x <= 10.001F);
    TEST_ASSERT_TRUE(slot->y >= 14.999F && slot->y <= 15.001F);
    advance(); /* move@2 -> (20,25); up@2 also due this tick (last_offset=2) -> release */
    TEST_ASSERT_TRUE(slot->x >= 19.999F && slot->x <= 20.001F);
    TEST_ASSERT_TRUE(slot->y >= 24.999F && slot->y <= 25.001F);
    TEST_ASSERT_TRUE(slot->buttons[NT_BUTTON_LEFT].is_released);
}

/* input.move on the mouse applies its position on the next advancing tick (by value,
   not just queued count). The input.* {x,y} is device px: y=34 lands at device Y 34. */
static void test_sched_move_applies_on_advance(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.move\",\"params\":{\"x\":12,\"y\":34}}")));
    advance();
    nt_pointer_t *slot = NULL;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (i == 0 && g_nt_input.pointers[i].active) {
            slot = &g_nt_input.pointers[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(slot);
    TEST_ASSERT_TRUE(slot->x >= 11.999F && slot->x <= 12.001F);
    TEST_ASSERT_TRUE(slot->y >= 33.999F && slot->y <= 34.001F);
}

/* The input.* space, locked end to end: a click at (10, 20) presses the mouse slot at device (10, 20), the space
   ui.* reads bounds in, with no flip by the framebuffer height. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_input_click_lands_at_device_point(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":10,\"y\":20}}")));
    advance(); /* down@0 applies: the slot is created + pressed at the device point. */
    nt_pointer_t *slot = NULL;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (i == 0 && g_nt_input.pointers[i].active) {
            slot = &g_nt_input.pointers[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(slot);
    TEST_ASSERT_TRUE(slot->x >= 9.999F && slot->x <= 10.001F);
    TEST_ASSERT_TRUE(slot->y >= 19.999F && slot->y <= 20.001F);
    TEST_ASSERT_TRUE(nt_input_mouse_is_down(NT_BUTTON_LEFT));
}

/* input.drag's last move lands exactly on `to`: float interpolation turned 1e8 -> 1 into 0. The release
   defers deactivation one frame, so the mouse still holds the final move position. */
static void test_drag_lands_exactly_on_to(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":[1e8,0],\"to\":[1,7],\"frames\":1}}")));
    advance(); /* press@0 */
    advance(); /* move@1 + release@1 */
    const nt_pointer_t *slot = &g_nt_input.pointers[0];
    TEST_ASSERT_TRUE(slot->x >= 0.999F && slot->x <= 1.001F);
    TEST_ASSERT_TRUE(slot->y >= 6.999F && slot->y <= 7.001F);
}

/* A span whose float difference overflows (-3e38 -> 3e38) queues finite moves: float math made the midpoint inf. */
static void test_drag_huge_span_moves_stay_finite(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":[-3e38,0],\"to\":[3e38,0],\"frames\":2}}")));
    advance(); /* press@0 */
    advance(); /* move@1, the midpoint */
    const nt_pointer_t *slot = &g_nt_input.pointers[0];
    TEST_ASSERT_TRUE(nt_input_mouse_is_down(NT_BUTTON_LEFT));
    TEST_ASSERT_TRUE(isfinite(slot->x) && slot->x >= -0.001F && slot->x <= 0.001F);
}

/* Press at `from`, one held move per frame along the line (x and y differ, so a swapped axis shows), release at `to`. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_drag_presses_at_from_holds_along_the_line_releases_at_to(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":[10,20],\"to\":[50,100],\"frames\":4}}")));
    const nt_pointer_t *slot = &g_nt_input.pointers[0];
    advance();
    TEST_ASSERT_TRUE(nt_input_mouse_is_pressed(NT_BUTTON_LEFT));
    TEST_ASSERT_TRUE(slot->x >= 9.999F && slot->x <= 10.001F && slot->y >= 19.999F && slot->y <= 20.001F);
    for (int i = 1; i <= 4; i++) {
        advance();
        const float ex = 10.0F + (10.0F * (float)i);
        const float ey = 20.0F + (20.0F * (float)i);
        TEST_ASSERT_TRUE(slot->x >= ex - 0.001F && slot->x <= ex + 0.001F && slot->y >= ey - 0.001F && slot->y <= ey + 0.001F);
        TEST_ASSERT_EQUAL(i < 4, nt_input_mouse_is_down(NT_BUTTON_LEFT));
    }
    TEST_ASSERT_TRUE(nt_input_mouse_is_released(NT_BUTTON_LEFT));
}

static void test_drag_point_not_xy_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":{\"x\":0,\"y\":0},\"to\":[1,1]}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":[0,0],\"to\":[1,1e39]}}"));
}

/* input.wheel lands on the mouse slot after an advance: a move creates the slot, the wheel delta
   accumulates onto it — exercises sched_release_one's NT_INJECT_WHEEL branch by value. */
static void test_sched_wheel_applies_on_advance(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.move\",\"params\":{\"x\":5,\"y\":5}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.wheel\",\"params\":{\"dy\":3}}")));
    advance(); /* move creates the mouse slot, wheel accumulates on it (same advancing tick). */
    nt_pointer_t *slot = NULL;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (i == 0 && g_nt_input.pointers[i].active) {
            slot = &g_nt_input.pointers[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(slot);
    TEST_ASSERT_TRUE(slot->wheel_dy >= 2.999F && slot->wheel_dy <= 3.001F);
}

/* input.wheel{dx,dy,x,y}: self-contained positioned scroll. The handler enqueues a MOVE to (x,y) on
   the mouse then the wheel, so after one advance the slot exists at (x,y) and carries
   the wheel delta — no prior input.move needed. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_sched_wheel_with_coords_scrolls_at_xy(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.wheel\",\"params\":{\"dy\":2,\"x\":40,\"y\":50}}")));
    advance();
    nt_pointer_t *slot = NULL;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (i == 0 && g_nt_input.pointers[i].active) {
            slot = &g_nt_input.pointers[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(slot);
    TEST_ASSERT_TRUE(slot->x >= 39.999F && slot->x <= 40.001F);
    TEST_ASSERT_TRUE(slot->y >= 49.999F && slot->y <= 50.001F);
    TEST_ASSERT_TRUE(slot->wheel_dy >= 1.999F && slot->wheel_dy <= 2.001F);
}

/* input.wheel without x/y applies at the mouse slot's APPLY-TIME position: a prior input.move(60,70)
   places the slot, then a coordless wheel lands there (not a phantom (0,0)). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_sched_wheel_no_coords_applies_at_moved_position(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.move\",\"params\":{\"x\":60,\"y\":70}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.wheel\",\"params\":{\"dy\":4}}")));
    advance(); /* move creates the slot @ (60,70), wheel accumulates on it in stage order */
    nt_pointer_t *slot = NULL;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (i == 0 && g_nt_input.pointers[i].active) {
            slot = &g_nt_input.pointers[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(slot);
    TEST_ASSERT_TRUE(slot->x >= 59.999F && slot->x <= 60.001F);
    TEST_ASSERT_TRUE(slot->y >= 69.999F && slot->y <= 70.001F);
    TEST_ASSERT_TRUE(slot->wheel_dy >= 3.999F && slot->wheel_dy <= 4.001F);
}

/* Non-finite x/y on a positioned wheel -> bad_params (never stored as inf). */
static void test_input_wheel_inf_x_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.wheel\",\"params\":{\"dy\":1,\"x\":1e309,\"y\":0}}")); }

/* input.click hold=0 (same-frame instant click): down@0 + up@0 both release on one advancing tick,
   so the button is pressed AND released this frame, ending not-down. Exercises the sched up@0 path. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_sched_click_hold_zero_same_frame(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":5,\"y\":6,\"hold\":0}}")));
    advance(); /* down@0 + up@0 both due this tick */
    TEST_ASSERT_TRUE(nt_input_mouse_is_pressed(NT_BUTTON_LEFT));
    TEST_ASSERT_TRUE(nt_input_mouse_is_released(NT_BUTTON_LEFT));
    TEST_ASSERT_FALSE(nt_input_mouse_is_down(NT_BUTTON_LEFT));
}

/* ---- offline input.state{text} coverage (no socket) ---- */

static void test_input_state_text_reads_codepoints(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"hi\"}}"))); /* enqueue char@0 'h','i' */
    advance();                                                                                            /* advance -> inject + publish */
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.state\",\"params\":{\"text\":true}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    cJSON *cps = cJSON_GetObjectItemCaseSensitive(result, "codepoints");
    TEST_ASSERT_TRUE(cJSON_IsArray(cps));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(cps));
    TEST_ASSERT_EQUAL_INT(104, cJSON_GetArrayItem(cps, 0)->valueint);
    TEST_ASSERT_EQUAL_INT(105, cJSON_GetArrayItem(cps, 1)->valueint);
    cJSON_Delete(root);
}

/* The game reading the text does not hide it from the bot. */
static void test_input_state_text_after_game_read(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"hi\"}}")));
    advance();
    uint32_t cp = 0;
    while (nt_input_pop_char(&cp)) {
    }
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.state\",\"params\":{\"text\":true}}"));
    const cJSON *cps = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "result"), "codepoints");
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(cps));
    cJSON_Delete(root);
}

/* ---- input.state (the observation read-back hook) ---- */

static void test_input_state_registers(void) { TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.state")); }

static void test_input_state_describe(void) {
    const char *resp = nt_devapi_submit("{\"method\":\"command.describe\",\"params\":{\"method\":\"input.state\"}}");
    cJSON *root = parse_ok(resp);
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_STRING("input.state", cJSON_GetObjectItemCaseSensitive(result, "method")->valuestring);
    cJSON_Delete(root);
}

/* No params -> ok with no key/text fields (read is valid with everything omitted). */
static void test_input_state_empty_ok(void) {
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.state\",\"params\":{}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(result, "down"));
    cJSON_Delete(root);
}

static void test_input_state_unknown_key_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.state\",\"params\":{\"key\":\"NOPE\"}}")); }

static void test_input_state_bad_text_bad_params(void) { assert_bad_params(nt_devapi_submit("{\"method\":\"input.state\",\"params\":{\"text\":1}}")); }

static cJSON *state_result(const char *request) {
    cJSON *root = parse_ok(nt_devapi_submit(request));
    cJSON *result = cJSON_DetachItemFromObjectCaseSensitive(root, "result");
    cJSON_Delete(root);
    return result;
}

static void assert_bool_field(const cJSON *obj, const char *name, bool expected) {
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(obj, name);
    TEST_ASSERT_TRUE(cJSON_IsBool(f));
    TEST_ASSERT_EQUAL(expected, cJSON_IsTrue(f));
}

static void assert_key_state(bool down, bool pressed, bool released) {
    cJSON *r = state_result("{\"method\":\"input.state\",\"params\":{\"key\":\"A\"}}");
    assert_bool_field(r, "down", down);
    assert_bool_field(r, "pressed", pressed);
    assert_bool_field(r, "released", released);
    cJSON_Delete(r);
}

static int text_count(void) {
    cJSON *r = state_result("{\"method\":\"input.state\",\"params\":{\"text\":true}}");
    const cJSON *cps = cJSON_GetObjectItemCaseSensitive(r, "codepoints");
    TEST_ASSERT_TRUE(cJSON_IsArray(cps));
    int n = cJSON_GetArraySize(cps);
    cJSON_Delete(r);
    return n;
}

/* An inject is invisible to input.state until a sim-advance: inject A -> input.state reads down==false (stale, no
   advance yet) -> advance -> input.state reads down==true. */
static void test_input_state_observes_injected_key(void) {
    assert_key_state(false, false, false); /* pre: not yet polled */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}")));
    advance(); /* advance -> release applies the inject */
    assert_key_state(true, true, false);
}

/* MANUAL: frozen ticks between the step and the read clear nt_input's edges and text, yet input.state
   still reports the last advancing poll; the next advance's poll replaces the copy. */
static void test_input_state_survives_frozen_ticks(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"hi\"}}")));
    advance();
    tick_no_advance();
    tick_no_advance();
    TEST_ASSERT_FALSE(nt_input_key_is_pressed(NT_KEY_A)); /* the game-facing edge is gone */
    assert_key_state(true, true, false);

    cJSON *r = state_result("{\"method\":\"input.state\",\"params\":{\"text\":true}}");
    cJSON *cps = cJSON_GetObjectItemCaseSensitive(r, "codepoints");
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(cps));
    TEST_ASSERT_EQUAL_INT(104, cJSON_GetArrayItem(cps, 0)->valueint);
    TEST_ASSERT_EQUAL_INT(105, cJSON_GetArrayItem(cps, 1)->valueint);
    cJSON_Delete(r);
    TEST_ASSERT_EQUAL_INT(2, text_count()); /* a read consumes nothing */

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.text\",\"params\":{\"text\":\"hi\"}}")));
    advance();
    tick_no_advance(); /* a copy with unread text */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"down\":false}}")));
    advance();
    assert_key_state(false, false, true);
    tick_no_advance();
    assert_key_state(false, false, true);
    TEST_ASSERT_EQUAL_INT(0, text_count()); /* the new copy replaced the old text */
    g_nt_app.frame++;                       /* a native read in an advancing tick's transport phase, before the hook */
    assert_key_state(false, false, true);
}

/* Re-init drops the old copy and re-seeds the advance clock. */
static void test_input_state_reregister_drops_old_copy(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}")));
    advance();
    tick_no_advance();
    nt_devapi_shutdown();
    g_nt_app.frame++;
    TEST_ASSERT_EQUAL(NT_OK, nt_devapi_init());
    nt_devapi_register_input();
    assert_key_state(true, false, false);
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"B\"}}")));
    tick_no_advance();
    TEST_ASSERT_FALSE(nt_input_key_is_down(NT_KEY_B));
}

/* The copy observes game input, so a client reset keeps it; a mid-tick native reset (after frame++,
   before the input update) does not hide that tick's advance. */
static void test_input_state_copy_survives_client_reset(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\"}}")));
    advance();
    tick_no_advance();
    nt_devapi_run_reset_hooks();
    tick_no_advance();
    assert_key_state(true, true, false);

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"down\":false}}")));
    g_nt_app.frame++;
    nt_devapi_run_reset_hooks(); /* drops the up: the schedule is the gone client's */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"down\":false}}")));
    nt_devapi_update();
    nt_input_poll();
    tick_no_advance();
    assert_key_state(false, false, true);
}

/* ---- input.button happy path — mask actually presses the mapped mouse button ---- */

/* input.button applies the mask at the slot's APPLY-TIME position, not the live submit-time one: a
   move queued ahead of the button must win. input.move(100,100) then input.button(1) then one
   advance -> the button lands at (100,100), not the (0,0) a submit-time read would have baked. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_input_button_applies_at_pending_move_position(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.move\",\"params\":{\"x\":100,\"y\":100}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.button\",\"params\":{\"buttons\":1}}")));
    advance(); /* move (creates slot @100,100) then buttons applied at that slot position, in order */
    const nt_pointer_t *slot = &g_nt_input.pointers[0];
    TEST_ASSERT_TRUE(slot->active);
    TEST_ASSERT_TRUE(slot->x >= 99.999F && slot->x <= 100.001F);
    TEST_ASSERT_TRUE(slot->y >= 99.999F && slot->y <= 100.001F);
    TEST_ASSERT_TRUE(nt_input_mouse_is_down(NT_BUTTON_LEFT));
}

/* ---- a single-point gesture applies point[0] exactly once at frame 0 (no double-apply) ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_input_gesture_single_point_applied_once(void) {
    /* 1 point -> down@0 only (no move, no double-apply); queued = 1 down + 0 moves + 1 up = 2. */
    cJSON *root = parse_ok(nt_devapi_submit("{\"method\":\"input.gesture\",\"params\":{\"id\":7,\"points\":[[7,7]]}}"));
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetObjectItemCaseSensitive(result, "queued")->valueint);
    cJSON_Delete(root);
    advance(); /* down@0 + up@0 both release this advancing tick (last_offset==0 for a single point) */
    /* The slot landed at (7,7) with zero accumulated delta — DOWN set it once, no redundant MOVE. */
    nt_pointer_t *slot = NULL;
    for (int i = 0; i < NT_INPUT_MAX_POINTERS; i++) {
        if (g_nt_input.pointers[i].id == 7U) {
            slot = &g_nt_input.pointers[i];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(slot);
    TEST_ASSERT_TRUE(slot->x >= 6.999F && slot->x <= 7.001F);
    TEST_ASSERT_TRUE(slot->y >= 6.999F && slot->y <= 7.001F);
    TEST_ASSERT_TRUE(slot->dx >= -0.001F && slot->dx <= 0.001F); /* no move@0 -> no delta */
    TEST_ASSERT_TRUE(slot->dy >= -0.001F && slot->dy <= 0.001F);
}

/* ---- a FULL schedule rejects the next command and releases every entry in one tick ---- */

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_sched_full_rejects_then_releases(void) {
    /* Fill the WHOLE schedule with NT_DEVAPI_INPUT_SCHED_MAX frame-0-due key-down entries. */
    fill_schedule_leaving(0U);
    /* One more 1-entry command must now overflow (schedule full) -> whole-or-nothing reject. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"B\"}}"));
    /* One advance injects every due entry. */
    advance();
    /* All released + applied: the key set by fill_schedule_leaving (NT_KEY_A) is down, and the
       schedule is now empty so a fresh 1-entry command succeeds again. */
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));
    fill_schedule_leaving(0U); /* every entry fits again */
}

/* Over-reserving the schedule is whole-or-nothing: a command that needs more entries than the cap
   can ever fit is rejected as bad_params with NO partial inject (no orphan DOWN without its UP).
   A full schedule + a 2-entry click proves the preflight rejects before writing anything. */
static void test_sched_over_reserve_whole_or_nothing(void) {
    fill_schedule_leaving(1U); /* exactly 1 free slot */
    /* A click needs 2 entries -> rejects whole; the 1 free slot must survive intact. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":1,\"y\":2}}"));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"B\"}}"))); /* the free slot survived */
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"C\"}}"));      /* now full -> proves click wrote nothing */
}

/* At the cap a drag fills the whole empty schedule. */
static void test_drag_at_cap_reserves_whole(void) {
    char req[160];
    (void)snprintf(req, sizeof req, "{\"method\":\"input.drag\",\"params\":{\"from\":[0,0],\"to\":[1,1],\"frames\":%u}}", (unsigned)NT_DEVAPI_INPUT_DRAG_FRAMES_MAX);
    cJSON *root = parse_ok(nt_devapi_submit(req));
    TEST_ASSERT_EQUAL_INT(NT_DEVAPI_INPUT_SCHED_MAX, cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "result"), "queued")->valueint);
    cJSON_Delete(root);
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"C\"}}"));
}

/* frames outside [1, cap]: fractional, negative, zero (no move, so the release would land at `from`) and over the cap. */
static void test_drag_frames_out_of_range_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":[0,0],\"to\":[1,1],\"frames\":1.5}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":[0,0],\"to\":[1,1],\"frames\":-3}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.drag\",\"params\":{\"from\":[0,0],\"to\":[1,1],\"frames\":0}}"));
    char req[160];
    (void)snprintf(req, sizeof req, "{\"method\":\"input.drag\",\"params\":{\"from\":[0,0],\"to\":[1,1],\"frames\":%u}}", (unsigned)NT_DEVAPI_INPUT_DRAG_FRAMES_MAX + 1U);
    assert_bad_params(nt_devapi_submit(req));
}

static void test_input_click_hold_not_u16_bad_params(void) {
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":1,\"y\":2,\"hold\":2.5}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":1,\"y\":2,\"hold\":-1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.click\",\"params\":{\"x\":1,\"y\":2,\"hold\":true}}"));
}

/* ---- command.describe ---- */

static void test_input_describe(void) {
    const char *resp = nt_devapi_submit("{\"method\":\"command.describe\",\"params\":{\"method\":\"input.key\"}}");
    cJSON *root = parse_ok(resp);
    cJSON *result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_STRING("input.key", cJSON_GetObjectItemCaseSensitive(result, "method")->valuestring);
    const cJSON *ps = cJSON_GetObjectItemCaseSensitive(result, "params_shape");
    TEST_ASSERT_TRUE(cJSON_IsString(ps) && strlen(ps->valuestring) > 0);
    cJSON_Delete(root);

    resp = nt_devapi_submit("{\"method\":\"command.describe\",\"params\":{\"method\":\"input.text\"}}");
    root = parse_ok(resp);
    result = cJSON_GetObjectItemCaseSensitive(root, "result");
    TEST_ASSERT_EQUAL_STRING("input.text", cJSON_GetObjectItemCaseSensitive(result, "method")->valuestring);
    cJSON_Delete(root);
}

#if !NT_INPUT_MAX_GAMEPADS
static void test_gamepad_commands_absent_when_disabled(void) {
    static const char *const k_disabled_methods[3] = {"input.gamepad", "input.gamepad_button", "input.gamepad_axis"};
    for (unsigned i = 0; i < 3U; ++i) {
        TEST_ASSERT_FALSE(endpoints_has_method_with_shapes(k_disabled_methods[i]));
        char req[128];
        (void)snprintf(req, sizeof(req), "{\"method\":\"%s\",\"params\":{\"slot\":0}}", k_disabled_methods[i]);
        cJSON *root = cJSON_Parse(nt_devapi_submit(req));
        TEST_ASSERT_NOT_NULL(root);
        TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root, "ok")));
        cJSON *err = cJSON_GetObjectItemCaseSensitive(root, "error");
        TEST_ASSERT_EQUAL_STRING("unknown_method", cJSON_GetObjectItemCaseSensitive(err, "code")->valuestring);
        cJSON_Delete(root);
    }
    cJSON *desc = parse_ok(nt_devapi_submit("{\"method\":\"command.describe\",\"params\":{\"method\":\"input.state\"}}"));
    const cJSON *res = cJSON_GetObjectItemCaseSensitive(desc, "result");
    TEST_ASSERT_NULL(strstr(cJSON_GetObjectItemCaseSensitive(res, "params_shape")->valuestring, "gamepad"));
    TEST_ASSERT_NULL(strstr(cJSON_GetObjectItemCaseSensitive(res, "result_shape")->valuestring, "gamepad"));
    cJSON_Delete(desc);
}
#else

static bool json_array_has_string(const cJSON *arr, const char *needle) {
    if (!cJSON_IsArray(arr)) {
        return false;
    }
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, arr) {
        if (cJSON_IsString(item) && item->valuestring != NULL && strcmp(item->valuestring, needle) == 0) {
            return true;
        }
    }
    return false;
}

static void assert_axis_near(const cJSON *axes, const char *name, float expected) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(axes, name);
    TEST_ASSERT_TRUE(cJSON_IsNumber(v));
    const float got = (float)v->valuedouble;
    TEST_ASSERT_TRUE(got >= expected - 0.0001F && got <= expected + 0.0001F);
}

static void test_gamepad_commands_register(void) {
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.gamepad"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.gamepad_button"));
    TEST_ASSERT_TRUE(endpoints_has_method_with_shapes("input.gamepad_axis"));
}

/* Connect, press/release (incl. omitted down, explicit down:false, hold:0, all 14 buttons), timed
   hold, analog bounds & both Y directions (incl. -0.0 canonicalization), readback, frozen ticks,
   and disconnect while holding a button. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_gamepad_connect_buttons_axes_readback_and_disconnect(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true,\"vid\":1356,\"pid\":3302}}")));
    tick_no_advance(); /* frozen tick: scheduled connect must not fire yet */
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);

    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(1356, g_nt_input.gamepads[0].vid);
    TEST_ASSERT_EQUAL_UINT16(3302, g_nt_input.gamepads[0].pid);

    /* Timed hold (hold:2 -> down@0, up@2), omitted down (default true), hold:0 same-frame tap,
       and asymmetric axes (both Y directions + triggers). */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"hold\":2}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"west\"}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"north\",\"hold\":0}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":0.5}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_y\",\"value\":0.75}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"right_x\",\"value\":-0.5}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"right_y\",\"value\":-0.25}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_trigger\",\"value\":0.25}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"right_trigger\",\"value\":1.0}}")));

    tick_no_advance(); /* frozen tick releases nothing */
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].down);

    advance(); /* down@0 applies; hold countdown 2->1; hold:0 produces pressed+released+!down */
    const nt_gamepad_t *pad = &g_nt_input.gamepads[0];
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH) | NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST), pad->down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH) | NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST) | NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_NORTH), pad->pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_NORTH), pad->released);
    /* C frame is Y-down: LY=+0.75 -> -0.75, RY=-0.25 -> +0.25. */
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_LEFT_X] >= 0.4999F && pad->axes[NT_GAMEPAD_LEFT_X] <= 0.5001F);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_LEFT_Y] >= -0.7501F && pad->axes[NT_GAMEPAD_LEFT_Y] <= -0.7499F);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_RIGHT_X] >= -0.5001F && pad->axes[NT_GAMEPAD_RIGHT_X] <= -0.4999F);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_RIGHT_Y] >= 0.2499F && pad->axes[NT_GAMEPAD_RIGHT_Y] <= 0.2501F);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_LEFT_TRIGGER] >= 0.2499F && pad->axes[NT_GAMEPAD_LEFT_TRIGGER] <= 0.2501F);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_RIGHT_TRIGGER] >= 0.9999F && pad->axes[NT_GAMEPAD_RIGHT_TRIGGER] <= 1.0001F);

    /* Frozen ticks after the advance clear g_nt_input edges, while input.state keeps last advancing poll. */
    tick_no_advance();
    TEST_ASSERT_EQUAL_UINT16(0, pad->pressed | pad->released);

    cJSON *st = state_result("{\"method\":\"input.state\",\"params\":{\"gamepad\":0}}");
    const cJSON *gp = cJSON_GetObjectItemCaseSensitive(st, "gamepad");
    TEST_ASSERT_NOT_NULL(gp);
    assert_bool_field(gp, "connected", true);
    TEST_ASSERT_EQUAL_INT(1356, cJSON_GetObjectItemCaseSensitive(gp, "vid")->valueint);
    TEST_ASSERT_EQUAL_INT(3302, cJSON_GetObjectItemCaseSensitive(gp, "pid")->valueint);
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(gp, "down")));
    TEST_ASSERT_EQUAL_INT(3, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(gp, "pressed")));
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(gp, "released")));
    TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "down"), "south"));
    TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "down"), "west"));
    TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "pressed"), "south"));
    TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "pressed"), "west"));
    TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "pressed"), "north"));
    TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "released"), "north"));
    const cJSON *axes = cJSON_GetObjectItemCaseSensitive(gp, "axes");
    assert_axis_near(axes, "left_x", 0.5F);
    assert_axis_near(axes, "left_y", 0.75F);
    assert_axis_near(axes, "right_x", -0.5F);
    assert_axis_near(axes, "right_y", -0.25F);
    assert_axis_near(axes, "left_trigger", 0.25F);
    assert_axis_near(axes, "right_trigger", 1.0F);
    cJSON_Delete(st);

    /* Test opposite Y signs, endpoints (-1/+1/0), -0.0 canonicalization, and explicit down:false. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_y\",\"value\":-1.0}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"right_y\",\"value\":1.0}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_trigger\",\"value\":0.0}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":-0.0}}")));
    advance(); /* hold 1->0: south still down */
    TEST_ASSERT_TRUE((pad->down & NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH)) != 0);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_LEFT_Y] >= 0.9999F && pad->axes[NT_GAMEPAD_LEFT_Y] <= 1.0001F);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_RIGHT_Y] >= -1.0001F && pad->axes[NT_GAMEPAD_RIGHT_Y] <= -0.9999F);
    TEST_ASSERT_TRUE(pad->axes[NT_GAMEPAD_LEFT_TRIGGER] >= -0.0001F && pad->axes[NT_GAMEPAD_LEFT_TRIGGER] <= 0.0001F);
    TEST_ASSERT_FALSE(signbit(pad->axes[NT_GAMEPAD_LEFT_X]));

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_y\",\"value\":0.0}}")));
    advance(); /* hold==0: south releases; west remains held; left_y == +0.0 */
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST), pad->down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), pad->released);
    TEST_ASSERT_FALSE(signbit(pad->axes[NT_GAMEPAD_LEFT_Y]));

    /* Explicit release with down:false, then verify all 14 button names map to their enum bit. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"west\",\"down\":false}}")));
    advance();
    TEST_ASSERT_EQUAL_UINT16(0, pad->down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST), pad->released);

    static const char *const k_all_buttons[NT_GAMEPAD_BUTTON_COUNT] = {
        "south", "east", "west", "north", "left_shoulder", "right_shoulder", "back", "start", "left_stick", "right_stick", "dpad_up", "dpad_down", "dpad_left", "dpad_right",
    };
    uint16_t expected_down = 0;
    for (unsigned b = 0; b < NT_GAMEPAD_BUTTON_COUNT; ++b) {
        char req[128];
        (void)snprintf(req, sizeof(req), "{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"%s\",\"down\":true}}", k_all_buttons[b]);
        cJSON_Delete(parse_ok(nt_devapi_submit(req)));
        advance();
        expected_down |= NT_GAMEPAD_BIT(b);
        TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(b), pad->pressed);
        TEST_ASSERT_EQUAL_UINT16(expected_down, pad->down);
    }

    /* Disconnect while holding all buttons: publishes disconnected + all releases + VID/PID + zero axes once. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}")));
    advance();
    TEST_ASSERT_FALSE(pad->connected);
    TEST_ASSERT_EQUAL_UINT16(0, pad->down);
    TEST_ASSERT_EQUAL_UINT16((uint16_t)((1U << NT_GAMEPAD_BUTTON_COUNT) - 1U), pad->released);
    TEST_ASSERT_EQUAL_UINT16(1356, pad->vid);
    TEST_ASSERT_EQUAL_UINT16(3302, pad->pid);
    const float zero[NT_GAMEPAD_AXIS_COUNT] = {0};
    TEST_ASSERT_EQUAL_MEMORY(zero, pad->axes, sizeof(zero));

    st = state_result("{\"method\":\"input.state\",\"params\":{\"gamepad\":0,\"gamepads\":true}}");
    gp = cJSON_GetObjectItemCaseSensitive(st, "gamepad");
    assert_bool_field(gp, "connected", false);
    TEST_ASSERT_EQUAL_INT(1356, cJSON_GetObjectItemCaseSensitive(gp, "vid")->valueint);
    TEST_ASSERT_EQUAL_INT(3302, cJSON_GetObjectItemCaseSensitive(gp, "pid")->valueint);
    TEST_ASSERT_EQUAL_INT(NT_GAMEPAD_BUTTON_COUNT, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(gp, "released")));
    assert_axis_near(cJSON_GetObjectItemCaseSensitive(gp, "axes"), "right_y", 0.0F);
    const cJSON *gps = cJSON_GetObjectItemCaseSensitive(st, "gamepads");
    TEST_ASSERT_TRUE(cJSON_IsArray(gps));
    TEST_ASSERT_EQUAL_INT(NT_INPUT_MAX_GAMEPADS, cJSON_GetArraySize(gps));
    assert_bool_field(cJSON_GetArrayItem(gps, 0), "connected", false);
    cJSON_Delete(st);

    advance(); /* next poll clears the disconnect release and VID/PID */
    TEST_ASSERT_FALSE(pad->connected);
    TEST_ASSERT_EQUAL_UINT16(0, pad->released | pad->vid | pad->pid);
}

/* Invalid slot, control name, axis value, or command shape returns bad_params without mutation. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_gamepad_bad_params_no_mutation(void) {
    char req[128];
    /* Invalid slots (including exact upper bound NT_INPUT_MAX_GAMEPADS) and shapes before connect. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":-1,\"connected\":true}}"));
    (void)snprintf(req, sizeof(req), "{\"method\":\"input.gamepad\",\"params\":{\"slot\":%u,\"connected\":true}}", (unsigned)NT_INPUT_MAX_GAMEPADS);
    assert_bad_params(nt_devapi_submit(req));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0.5,\"connected\":true}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true,\"vid\":70000}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true,\"pid\":70000}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\"}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":0.5}}"));
    (void)snprintf(req, sizeof(req), "{\"method\":\"input.state\",\"params\":{\"gamepad\":%u}}", (unsigned)NT_INPUT_MAX_GAMEPADS);
    assert_bad_params(nt_devapi_submit(req));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.state\",\"params\":{\"gamepads\":1}}"));

    /* Schedule overflow on connect must NOT reserve the slot (subsequent connect succeeds). */
    fill_schedule_leaving(0U);
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}"));
    advance(); /* clear schedule */

    /* Connect slot 0 with NON-ZERO state so any unwanted mutation on rejected commands is visible. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true,\"vid\":1,\"pid\":2}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"west\",\"down\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":0.5}}")));
    advance();

    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false,\"vid\":1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":-1,\"button\":\"south\"}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"nope\"}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"down\":true,\"hold\":2}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"hold\":-1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"hold\":65536}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"hold\":1.5}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"down\":1}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":-1,\"axis\":\"left_x\",\"value\":0.5}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"bad_axis\",\"value\":0.5}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":1.01}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":1.00000001}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_y\",\"value\":-1.01}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":1e309}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":1e300}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_trigger\",\"value\":-0.01}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_trigger\",\"value\":-0.00000001}}"));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"right_trigger\",\"value\":1.01}}"));

    /* Preflight overflow on button/axis/disconnect leaves non-zero pad state intact. */
    expect_overflow(0U, "{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\"}}");
    expect_overflow(1U, "{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"hold\":2}}");
    expect_overflow(0U, "{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_x\",\"value\":0.25}}");
    expect_overflow(0U, "{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}");
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(1, g_nt_input.gamepads[0].vid);
    TEST_ASSERT_EQUAL_UINT16(2, g_nt_input.gamepads[0].pid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST), g_nt_input.gamepads[0].down);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_X] >= 0.4999F && g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_X] <= 0.5001F);

    /* Double-disconnect queued before advance rejects the second without mutation. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}")));
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}"));
    advance();
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
}

/* Disconnect/reconnect cannot deliver a previous bot's scheduled release to a replacement pad. */
static void test_gamepad_disconnect_reconnect_drops_old_release(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"hold\":6}}")));
    advance();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}")));
    advance(); /* publishes disconnect and drops the old up@6 */
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"down\":true}}")));
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);

    for (int i = 0; i < 10; ++i) {
        advance();
        TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);
        TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].released);
    }
}

/* Physical reports and focus loss (blur) cannot overwrite a bot-owned slot, both gated and open. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_gamepad_bot_immune_to_physical_and_blur(void) {
    /* Open-gate blur actually runs gamepad_rebaseline(): bot slot must remain untouched. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true,\"vid\":11,\"pid\":22}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"down\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_y\",\"value\":0.75}}")));
    advance();
    nt_input_gamepad_focus(false);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].released);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_Y] >= -0.7501F && g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_Y] <= -0.7499F);
    nt_input_gamepad_focus(true);
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}")));
    advance();

    /* Closed-gate physical takeover with non-zero VID/PID + physical reports + blur. */
    const nt_gamepad_report_t phys = {.axes = {0.9F, 0.9F, 0.0F, 0.0F, 1.0F, 0.0F}, .down = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_EAST)};
    nt_input_gamepad_feed(1, 0x045E, 0x028E, &phys);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":false}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true,\"vid\":1356,\"pid\":3302}}")));
    advance(); /* publishes physical disconnect */
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0x045E, g_nt_input.gamepads[0].vid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_EAST), g_nt_input.gamepads[0].released);

    /* Button scheduled one advance after takeover connect must not assert or lose state. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"down\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_axis\",\"params\":{\"slot\":0,\"axis\":\"left_y\",\"value\":0.75}}")));
    nt_input_gamepad_feed(1, 0x045E, 0x028E, &phys);
    nt_input_gamepad_focus(false);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(1356, g_nt_input.gamepads[0].vid);
    TEST_ASSERT_EQUAL_UINT16(3302, g_nt_input.gamepads[0].pid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_Y] >= -0.7501F && g_nt_input.gamepads[0].axes[NT_GAMEPAD_LEFT_Y] <= -0.7499F);

    /* Repeated physical feed + focus flip still cannot alter bot input. */
    nt_input_gamepad_feed(1, 0x045E, 0x028E, &phys);
    nt_input_gamepad_focus(true);
    nt_input_gamepad_focus(false);
    advance();
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].released);
}

/* Takeover connect with hold:1 and hold:0 queued in the same batch across an intervening frozen
   tick: frozen ticks must not consume bot edges, hold:1 stays 1 frame, and hold:0 keeps both edges. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_gamepad_takeover_plus_batch_holds_across_frozen_tick(void) {
    const nt_gamepad_report_t phys = {.down = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_NORTH)};
    nt_input_gamepad_feed(1, 0x054C, 1, &phys);
    advance();

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":false}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true,\"vid\":42,\"pid\":43}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"hold\":1}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"west\",\"hold\":0}}")));
    advance(); /* publishes physical disconnect; bot ops remain deferred in scheduler */
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_NORTH), g_nt_input.gamepads[0].released);

    /* Intervening MANUAL-idle frozen tick must NOT promote the bot or consume pressed edges. */
    tick_no_advance();
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);

    advance(); /* bot connects live + south down@0 + west hold:0 (pressed+released) */
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(42, g_nt_input.gamepads[0].vid);
    TEST_ASSERT_EQUAL_UINT16(43, g_nt_input.gamepads[0].pid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH) | NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST), g_nt_input.gamepads[0].pressed);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_WEST), g_nt_input.gamepads[0].released);

    advance(); /* south up@1 releases cleanly one advance later */
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].released);
}

/* Open gate: reject bot connect to physical slot; hardware avoids bot-occupied slot & admits once
   space opens; connect targeting a retiring slot returns bad_params and succeeds after poll;
   open->open set_player_enabled(true) keeps bot alive while client reset revokes it. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void test_gamepad_open_gate_arbitration_and_retiring_retry(void) {
    const nt_gamepad_report_t idle = {0};
    nt_input_gamepad_feed(1, 0x045E, 1, &idle);
    advance();
    /* Gate open: physical pad owns slot 0 -> bot connect rejected without mutation. */
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}"));
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0x045E, g_nt_input.gamepads[0].vid);

    /* Unplug physical pad 1 -> slot 0 is retiring before next poll -> bot connect rejected, retries ok. */
    nt_input_gamepad_remove(1);
    assert_bad_params(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}"));
    nt_input_poll(); /* publishes slot 0 disconnect and clears retiring */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"south\",\"down\":true}}")));
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);

    /* Redundant set_player_enabled(true) on an already-open gate keeps open-gate virtual pad live. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":true}}")));
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[0].down);

#if NT_INPUT_MAX_GAMEPADS >= 2
    /* Hardware arriving while bot owns slot 0 takes a free slot (slot 1) instead of overwriting 0. */
    nt_input_gamepad_feed(2, 0x054C, 2, &idle);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].vid);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(0x054C, g_nt_input.gamepads[1].vid);
#endif

#if NT_INPUT_MAX_GAMEPADS >= 4
    /* Fill all remaining slots with hardware, overflow one more, then free bot slot 0 -> overflow admitted. */
    const uint32_t overflow_dev = (uint32_t)NT_INPUT_MAX_GAMEPADS + 1U;
    for (uint32_t dev = 3U; dev <= (uint32_t)NT_INPUT_MAX_GAMEPADS; ++dev) {
        nt_input_gamepad_feed(dev, 0x054C, (uint16_t)dev, &idle);
    }
    nt_input_gamepad_feed(overflow_dev, 0x1111, 5, &idle); /* overflow */
    advance();
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[0].vid);

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}")));
    advance(); /* publishes bot disconnect on slot 0 */
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    nt_input_gamepad_feed(overflow_dev, 0x1111, 5, &idle);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(0x1111, g_nt_input.gamepads[0].vid);
#else
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":false}}")));
    advance();
#endif

    /* Client loss while gate is OPEN still revokes open-gate virtual pads. */
    nt_input_init();
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":0,\"button\":\"east\",\"down\":true}}")));
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    nt_devapi_run_reset_hooks();
    advance();
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_EAST), g_nt_input.gamepads[0].released);
}

static void test_gamepad_reinit_after_input_shutdown(void) {
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}")));
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);

    /* Re-init input before devapi re-registration must not assert on stale shadow state. */
    nt_devapi_shutdown();
    nt_input_shutdown();
    nt_input_init();
    TEST_ASSERT_EQUAL(NT_OK, nt_devapi_init());
    nt_devapi_register_input();

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}")));
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
}

#if NT_INPUT_MAX_GAMEPADS >= 2
/* Full gated handback helper: two physical pads (P1 in slot 0 holding east, P2 in slot 1 holding
   south); bot takes BOTH slots (proving unplug under live bot 0 AND original non-zero slot 1
   restoration); bot 1 holds south with release@+10; P1 unplugs while gated; hand back via manual
   gate reopen (preserving a concurrent key hold!) or client loss, optionally with frozen poll N. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void run_handback_scenario(bool client_loss, bool frozen_poll_n) {
    const nt_gamepad_report_t p1_held = {.down = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_EAST)};
    const nt_gamepad_report_t p2_held = {.axes = {0.25F, -0.5F, 0.0F, 0.0F, 0.0F, 0.0F}, .down = NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH)};
    nt_input_gamepad_feed(1, 0x045E, 1, &p1_held);
    nt_input_gamepad_feed(2, 0x054C, 2, &p2_held);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);

    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":false}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":0,\"connected\":true}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad\",\"params\":{\"slot\":1,\"connected\":true}}")));
    advance(); /* Poll publishes P1 and P2 disconnects */
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_FALSE(g_nt_input.gamepads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(0x054C, g_nt_input.gamepads[1].vid);

    /* Hold south on bot 1 with release@+10, plus a key hold to verify mixed schedule compaction. */
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.key\",\"params\":{\"key\":\"A\",\"hold\":3}}")));
    cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.gamepad_button\",\"params\":{\"slot\":1,\"button\":\"south\",\"hold\":10}}")));
    nt_input_gamepad_feed(1, 0x045E, 1, &p1_held);
    nt_input_gamepad_feed(2, 0x054C, 2, &p2_held);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[1].down);
    TEST_ASSERT_TRUE(nt_input_key_is_down(NT_KEY_A));

    /* Unplug P1 underneath live bot 0: bot 0 stays connected while P1 is cleared. */
    nt_input_gamepad_remove(1);
    nt_input_gamepad_feed(2, 0x054C, 2, &p2_held);
    advance();
    TEST_ASSERT_TRUE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);

    /* Hand control back. */
    if (client_loss) {
        nt_devapi_run_reset_hooks();
    } else {
        cJSON_Delete(parse_ok(nt_devapi_submit("{\"method\":\"input.set_player_enabled\",\"params\":{\"enabled\":true}}")));
    }

    /* Publish N: physical feed for P2 arrives, but virtual disconnect/release publishes ONCE. */
    nt_input_gamepad_feed(2, 0x054C, 2, &p2_held);
    if (frozen_poll_n) {
        tick_no_advance();
    } else {
        advance();
    }
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
    TEST_ASSERT_FALSE(g_nt_input.gamepads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[1].down);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[1].released);

    /* Check readback: frozen poll N keeps the last advancing frame (bot still connected), whereas
       advancing poll N reports the virtual disconnect/release. */
    cJSON *st = state_result("{\"method\":\"input.state\",\"params\":{\"gamepad\":1}}");
    const cJSON *gp = cJSON_GetObjectItemCaseSensitive(st, "gamepad");
    assert_bool_field(gp, "connected", frozen_poll_n);
    if (!frozen_poll_n) {
        TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "released"), "south"));
    }
    cJSON_Delete(st);

    /* Publish N+1 (advancing): P2 restores to its ORIGINAL slot 1 (not free slot 0!) with baseline. */
    nt_input_gamepad_feed(2, 0x054C, 2, &p2_held);
    advance();
    TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected); /* P1 unplugged while gated stays off */
    TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);
    TEST_ASSERT_EQUAL_UINT16(0x054C, g_nt_input.gamepads[1].vid);
    TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[1].down);
    TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[1].pressed | g_nt_input.gamepads[1].released);

    st = state_result("{\"method\":\"input.state\",\"params\":{\"gamepad\":1}}");
    gp = cJSON_GetObjectItemCaseSensitive(st, "gamepad");
    assert_bool_field(gp, "connected", true);
    TEST_ASSERT_EQUAL_INT(0x054C, cJSON_GetObjectItemCaseSensitive(gp, "vid")->valueint);
    TEST_ASSERT_TRUE(json_array_has_string(cJSON_GetObjectItemCaseSensitive(gp, "down"), "south"));
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(gp, "pressed")));
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(gp, "released")));
    assert_axis_near(cJSON_GetObjectItemCaseSensitive(gp, "axes"), "left_y", 0.5F);
    cJSON_Delete(st);

    /* Hold south on P2 through the old release deadline (+10 advances): no false release or press.
       On manual reopen, the concurrent key A hold still releases; on client loss, key A stays held. */
    for (int i = 0; i < 12; ++i) {
        nt_input_gamepad_feed(2, 0x054C, 2, &p2_held);
        advance();
        TEST_ASSERT_FALSE(g_nt_input.gamepads[0].connected);
        TEST_ASSERT_TRUE(g_nt_input.gamepads[1].connected);
        TEST_ASSERT_EQUAL_UINT16(NT_GAMEPAD_BIT(NT_GAMEPAD_BTN_SOUTH), g_nt_input.gamepads[1].down);
        TEST_ASSERT_EQUAL_UINT16(0, g_nt_input.gamepads[1].pressed | g_nt_input.gamepads[1].released);
    }
    TEST_ASSERT_EQUAL(client_loss, nt_input_key_is_down(NT_KEY_A));
}

static void test_gamepad_handback_manual_reopen(void) { run_handback_scenario(false, false); }
static void test_gamepad_handback_client_loss(void) { run_handback_scenario(true, false); }
static void test_gamepad_handback_client_loss_frozen_tick(void) { run_handback_scenario(true, true); }
static void test_gamepad_handback_manual_reopen_frozen_tick(void) { run_handback_scenario(false, true); }
#endif
#endif

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_input_group_registers);
    RUN_TEST(test_input_key_ok);
    RUN_TEST(test_input_key_hold_ok);
    RUN_TEST(test_input_pointer_ok);
    RUN_TEST(test_input_click_queues_two);
    RUN_TEST(test_input_gesture_queues_ordered);
    RUN_TEST(test_input_set_player_enabled_ok);
    RUN_TEST(test_input_set_player_enabled_true_keeps_schedule);
    RUN_TEST(test_input_text_ok);
    RUN_TEST(test_input_text_utf8_multibyte);
    RUN_TEST(test_input_key_unknown_name_bad_params);
    RUN_TEST(test_input_key_wrong_type_bad_params);
    RUN_TEST(test_input_pointer_bad_action_bad_params);
    RUN_TEST(test_input_pointer_bad_type_bad_params);
    RUN_TEST(test_input_text_bad_type_bad_params);
    RUN_TEST(test_input_set_player_enabled_bad_type_bad_params);
    RUN_TEST(test_input_pointer_negative_id_bad_params);
    RUN_TEST(test_input_pointer_buttons_out_of_range_bad_params);
    RUN_TEST(test_input_click_button_out_of_range_bad_params);
    RUN_TEST(test_input_button_out_of_range_bad_params);
    RUN_TEST(test_input_click_near_full_atomic);
    RUN_TEST(test_input_gesture_near_full_atomic);
    RUN_TEST(test_every_command_preflights_its_entries);
    RUN_TEST(test_input_text_bad_lead_byte_bad_params);
    RUN_TEST(test_input_text_truncated_continuation_bad_params);
    RUN_TEST(test_input_text_overlong_bad_params);
    RUN_TEST(test_input_text_surrogate_bad_params);
    RUN_TEST(test_input_text_above_max_bad_params);
    RUN_TEST(test_input_text_empty_queued_zero);
    RUN_TEST(test_input_text_exceeds_char_max_bad_params);
    RUN_TEST(test_input_text_at_char_max_ok);
    RUN_TEST(test_input_text_second_batch_over_frame_cap_bad_params);
    RUN_TEST(test_input_key_hold_fractional_bad_params);
    RUN_TEST(test_input_key_hold_negative_fractional_bad_params);
    RUN_TEST(test_input_gesture_frame_stride_fractional_bad_params);
    RUN_TEST(test_input_button_fractional_bad_params);
    RUN_TEST(test_input_click_button_fractional_bad_params);
    RUN_TEST(test_input_pointer_buttons_fractional_bad_params);
    RUN_TEST(test_input_move_inf_x_bad_params);
    RUN_TEST(test_input_move_overfloat_y_bad_params);
    RUN_TEST(test_input_click_inf_x_bad_params);
    RUN_TEST(test_input_pointer_inf_y_bad_params);
    RUN_TEST(test_input_pointer_overfloat_x_bad_params);
    RUN_TEST(test_input_gesture_inf_point_bad_params);
    RUN_TEST(test_input_wheel_inf_dx_bad_params);
    RUN_TEST(test_input_wheel_overfloat_dy_bad_params);
    RUN_TEST(test_sched_offset0_applies_on_advance);
    RUN_TEST(test_sched_pause_freeze);
    RUN_TEST(test_reset_drops_schedule_keeps_applied_input);
    RUN_TEST(test_reset_reenables_player);
    RUN_TEST(test_sched_hold_releases_after_n_advances);
    RUN_TEST(test_sched_click_default_hold);
    RUN_TEST(test_sched_gesture_ordered_across_frames);
    RUN_TEST(test_sched_move_applies_on_advance);
    RUN_TEST(test_input_click_lands_at_device_point);
    RUN_TEST(test_drag_lands_exactly_on_to);
    RUN_TEST(test_drag_huge_span_moves_stay_finite);
    RUN_TEST(test_drag_presses_at_from_holds_along_the_line_releases_at_to);
    RUN_TEST(test_drag_point_not_xy_bad_params);
    RUN_TEST(test_drag_at_cap_reserves_whole);
    RUN_TEST(test_drag_frames_out_of_range_bad_params);
    RUN_TEST(test_input_click_hold_not_u16_bad_params);
    RUN_TEST(test_sched_wheel_applies_on_advance);
    RUN_TEST(test_sched_wheel_with_coords_scrolls_at_xy);
    RUN_TEST(test_sched_wheel_no_coords_applies_at_moved_position);
    RUN_TEST(test_input_wheel_inf_x_bad_params);
    RUN_TEST(test_sched_click_hold_zero_same_frame);
    RUN_TEST(test_input_button_applies_at_pending_move_position);
    RUN_TEST(test_input_gesture_single_point_applied_once);
    RUN_TEST(test_sched_full_rejects_then_releases);
    RUN_TEST(test_sched_over_reserve_whole_or_nothing);
    RUN_TEST(test_input_state_text_reads_codepoints);
    RUN_TEST(test_input_state_text_after_game_read);
    RUN_TEST(test_input_state_registers);
    RUN_TEST(test_input_state_describe);
    RUN_TEST(test_input_state_empty_ok);
    RUN_TEST(test_input_state_unknown_key_bad_params);
    RUN_TEST(test_input_state_bad_text_bad_params);
    RUN_TEST(test_input_state_observes_injected_key);
    RUN_TEST(test_input_state_survives_frozen_ticks);
    RUN_TEST(test_input_state_copy_survives_client_reset);
    RUN_TEST(test_input_state_reregister_drops_old_copy);
    RUN_TEST(test_input_describe);
#if !NT_INPUT_MAX_GAMEPADS
    RUN_TEST(test_gamepad_commands_absent_when_disabled);
#else
    RUN_TEST(test_gamepad_commands_register);
    RUN_TEST(test_gamepad_connect_buttons_axes_readback_and_disconnect);
    RUN_TEST(test_gamepad_bad_params_no_mutation);
    RUN_TEST(test_gamepad_disconnect_reconnect_drops_old_release);
    RUN_TEST(test_gamepad_bot_immune_to_physical_and_blur);
    RUN_TEST(test_gamepad_takeover_plus_batch_holds_across_frozen_tick);
    RUN_TEST(test_gamepad_open_gate_arbitration_and_retiring_retry);
    RUN_TEST(test_gamepad_reinit_after_input_shutdown);
#if NT_INPUT_MAX_GAMEPADS >= 2
    RUN_TEST(test_gamepad_handback_manual_reopen);
    RUN_TEST(test_gamepad_handback_client_loss);
    RUN_TEST(test_gamepad_handback_client_loss_frozen_tick);
    RUN_TEST(test_gamepad_handback_manual_reopen_frozen_tick);
#endif
#endif
    return UNITY_END();
}
