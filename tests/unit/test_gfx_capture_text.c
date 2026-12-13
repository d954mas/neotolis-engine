#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_capture_text.h"
#include "hash/nt_hash.h"
#include "test_helpers/nt_assert_trap.h"
#include "test_helpers/nt_gfx_fake.h"
#include "unity.h"

static nt_program_t s_program;

void setUp(void) {
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 256;
    desc.capture_string_capacity = 16384;
    desc.frame_capacity[NT_GFX_FRAME_VERTEX] = 4096;
    desc.frame_capacity[NT_GFX_FRAME_UNIFORM] = 4096;
    nt_gfx_init(&desc);
    s_program = nt_gfx_fake_make_program(NULL, 0);
    nt_gfx_begin_frame(0, 0);
}

void tearDown(void) {
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
}

#if NT_GFX_CAPTURE_ENABLED
static char *format_all(const nt_gfx_capture_view_t *view) {
    const size_t needed = nt_gfx_capture_format(view, NULL, 0);
    char *text = (char *)malloc(needed + 1);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_EQUAL_UINT64(needed, nt_gfx_capture_format(view, text, needed + 1));
    TEST_ASSERT_EQUAL_UINT64(needed, strlen(text));
    return text;
}

/* Strings of hand-built views, in record order as gfx appends them; [0] is the "" of offset 0. */
static char s_strings[4096];
static uint32_t s_string_bytes;

static nt_gfx_capture_string_t add_string(const char *src) {
    const uint32_t at = s_string_bytes;
    memcpy(s_strings + at, src, strlen(src) + 1);
    s_string_bytes += (uint32_t)strlen(src) + 1U;
    return at;
}

/* Parsed strings: the document's own (one file's documents share it), then a second parse's. */
static char s_parsed[1U << 20];
static char s_again[1U << 20];

static float float_from_bits(uint32_t bits) {
    float f = 0.0F;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

#define NT_RECORD_COUNT 26

// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- one record per data arm
static void build_records(nt_gfx_event_t *ev) {
    memset(ev, 0, NT_RECORD_COUNT * sizeof(*ev));
    s_string_bytes = 1;
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PASS, .result = NT_GFX_RESULT_ACCEPTED};
    ev[0].data.pass.target = 3;
    ev[0].data.pass.color[0] = 0.25F;
    ev[0].data.pass.color[3] = 1.0F;
    ev[0].data.pass.depth = 1.0F / 3.0F; /* the shortest exact form needs 8 digits */
    ev[0].data.pass.load_color = true;
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_BACKEND, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_GL_glClearColor, .link = 1, .arg_count = 4U << 4};
    ev[1].data.backend.values[0] = 0.25F;
    ev[1].data.backend.values[3] = 1.0F;
    /* A trailing zero argument is still an argument. */
    ev[2] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_BACKEND, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_GL_glGenBuffers, .arg_count = 2};
    ev[2].data.backend.args[0] = 1;
    ev[3] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_SKIP, .operation = NT_GFX_OP_TEXTURE, .result = NT_GFX_RESULT_CACHE, .detail = NT_GFX_GL_glBindTexture};
    ev[3].data.backend.args[0] = 7;
    ev[4] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_SKIP, .operation = NT_GFX_OP_TEXTURE_SET, .result = NT_GFX_RESULT_INACTIVE};
    ev[4].data.texture_binding.name = 99;
    ev[5].note.kind = NT_GFX_EVENT_MARKER_PUSH;
    ev[5].note.label = add_string("frame \"a\"\n");
    ev[6].note.kind = NT_GFX_EVENT_NOTE;
    ev[6].note.label = add_string("mesh");
    const nt_gfx_note_type_t types[5] = {NT_GFX_NOTE_U32, NT_GFX_NOTE_I32, NT_GFX_NOTE_U64, NT_GFX_NOTE_F32, NT_GFX_NOTE_STR};
    const char *keys[5] = {"material", "offset", "bits", "scale", "drop"};
    for (int i = 0; i < 5; i++) {
        ev[7 + i].field.kind = NT_GFX_EVENT_NOTE_FIELD;
        ev[7 + i].field.type = types[i];
        ev[7 + i].field.key = add_string(keys[i]);
    }
    ev[7].field.value.u32 = 5;
    ev[8].field.value.i32 = -2;
    ev[9].field.value.u64 = 1ULL << 60;
    ev[10].field.value.f32 = -0.0F;
    ev[11].field.value.str = add_string("font not loaded");
    ev[12] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_DRAW_INDEXED, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = 65537, .result = NT_GFX_RESULT_ACCEPTED};
    ev[12].data.draw.first = 6;
    ev[12].data.draw.count = 3;
    ev[12].data.draw.vertices = 4;
    ev[12].data.draw.instances = 1;
    ev[12].data.draw.vertex_input = 65538;
    ev[13] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 65539};
    ev[13].data.texture.slot = 2;
    ev[13].data.texture.sampler = 5;
    ev[13].data.texture.width = 13;
    ev[13].data.texture.height = 7;
    ev[13].data.texture.format = 1;
    ev[13].data.texture.levels = 1;
    ev[13].data.texture.label = add_string("albedo");
    ev[14] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_OBJECT_TEXTURE};
    ev[14].data.backend_resource.slot = 2;
    ev[14].data.backend_resource.gl_name = 11;
    ev[15] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_ATTRIBUTE, .object_kind = NT_GFX_OBJECT_VERTEX_INPUT, .object = 65540};
    ev[15].data.attribute.buffer = 65541;
    ev[15].data.attribute.stride = 16;
    ev[15].data.attribute.location = 1;
    ev[15].data.attribute.type = 3;
    ev[15].data.attribute.count = 2;
    ev[16] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_INITIAL, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_INITIAL_BACKEND};
    ev[16].data.backend_state.program = 4;
    ev[16].data.backend_state.window_alpha = 8;
    ev[16].data.backend_state.window_depth = 24;
    ev[16].data.backend_state.window_samples = 4;
    ev[16].data.backend_state.game_blocks[0] = add_string("Scene");
    ev[16].data.backend_state.game_blocks[1] = add_string("Lights");
    ev[17] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_INITIAL, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_INITIAL_FRONTEND};
    ev[17].data.frontend.context_lost = true;
    ev[17].data.frontend.width = 640;
    ev[17].data.frontend.height = 480;
    ev[17].data.frontend.ubo_align = 256;
    ev[17].data.frontend.vendor = add_string("ACME");
    ev[17].data.frontend.renderer = add_string("ACME Fast 9000 (0x1234)");
    ev[17].data.frontend.api_version = add_string("4.6 build 7");
    ev[18] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CLEAR, .result = NT_GFX_RESULT_ACCEPTED};
    ev[18].data.clear.clear_color[0] = float_from_bits(0x7fc00001U);
    ev[18].data.clear.clear_depth = 0.5F;
    ev[18].data.clear.color = true;
    ev[19].kind = NT_GFX_EVENT_MARKER_POP;
    ev[20] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_ARGUMENT, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 65539, .link = 1};
    ev[20].data.texture_binding.sampler = 3;
    ev[20].data.texture_binding.name = 42;
    ev[21] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_UBO, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 65541};
    ev[21].data.ubo.slot = 1;
    ev[21].data.ubo.offset = 256;
    ev[21].data.ubo.size = 64;
    ev[22] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_DRAW_INDEXED, .result = NT_GFX_RESULT_CACHE, .detail = 13};
    ev[22].data.draw.first = 9;
    ev[22].data.draw.count = 3;
    ev[23].note.kind = NT_GFX_EVENT_NOTE;
    ev[23].note.label = add_string("sprite");
    ev[24].field.kind = NT_GFX_EVENT_NOTE_FIELD;
    ev[24].field.type = NT_GFX_NOTE_HANDLE;
    ev[24].field.key = add_string("page");
    ev[24].field.value.handle.kind = NT_GFX_OBJECT_TEXTURE;
    ev[24].field.value.handle.id = 65539;
    ev[25] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_PROGRAM, .object = 65542};
    ev[25].data.program.slot = 1;
    ev[25].data.program.vertex_glsl = (nt_gfx_payload_ref_t){.offset = 0, .bytes = 120, .hash = 0x0123456789abcdefULL};
    ev[25].data.program.fragment_glsl = (nt_gfx_payload_ref_t){.offset = 120, .bytes = 180, .hash = 0xfedcba9876543210ULL};
    ev[25].data.program.label = add_string("pbr");
}

static const char *const k_expected = "ntcapture 12\n"
                                      "frame sequence=9 platform=native records=26 overflow=1 execute=12..13 engine=1a2b3c4d-dirty\n"
                                      "payload series=9 bytes=300 points=STREAM_START\n"
                                      "counter vertices=4\n"
                                      "counter buffer_upload_bytes=1099511627776\n"
                                      "counter accepted.DRAW_INDEXED=1\n"
                                      "counter frame_bytes.1=64\n"
                                      "counter gl.glClearColor=1\n"
                                      "0 OP op=PASS result=ACCEPTED target=3 color=[0.25,0,0,1] depth=0.33333334 load_color=1\n"
                                      "1   BACKEND op=STATE call=glClearColor link=@0 values=[0.25,0,0,1]\n"
                                      "2 BACKEND op=STATE call=glGenBuffers args=[1,0]\n"
                                      "3 SKIP op=TEXTURE result=CACHE call=glBindTexture texture=7\n"
                                      "4 SKIP op=TEXTURE_SET result=INACTIVE name=99\n"
                                      "5 MARKER_PUSH label=\"frame \\x22a\\x22\\x0a\"\n"
                                      "6   NOTE label=\"mesh\"\n"
                                      "7   NOTE_FIELD key=\"material\" type=U32 value=5\n"
                                      "8   NOTE_FIELD key=\"offset\" type=I32 value=-2\n"
                                      "9   NOTE_FIELD key=\"bits\" type=U64 value=1152921504606846976\n"
                                      "10   NOTE_FIELD key=\"scale\" type=F32 value=-0\n"
                                      "11   NOTE_FIELD key=\"drop\" type=STR value=\"font not loaded\"\n"
                                      "12   OP op=DRAW_INDEXED obj=PIPELINE:65537 result=ACCEPTED first=6 count=3 vertices=4 instances=1 vertex_input=65538\n"
                                      "13   DEFINITION op=CREATE obj=TEXTURE:65539 slot=2 width=13 height=7 format=1 levels=1 sampler=5 label=\"albedo\"\n"
                                      "14   DEFINITION op=STATE resource=TEXTURE slot=2 gl_name=11\n"
                                      "15   DEFINITION op=ATTRIBUTE obj=VERTEX_INPUT:65540 buffer=65541 stride=16 location=1 type=3 count=2\n"
                                      "16   INITIAL op=STATE layer=BACKEND program=4 window_alpha=8 window_depth=24 window_samples=4 game_block0=\"Scene\" game_block1=\"Lights\"\n"
                                      "17   INITIAL op=STATE layer=FRONTEND context_lost=1 width=640 height=480 ubo_align=256 vendor=\"ACME\" renderer=\"ACME Fast 9000 (0x1234)\" "
                                      "api_version=\"4.6 build 7\"\n"
                                      "18   OP op=CLEAR result=ACCEPTED clear_color=[nan:0x7fc00001] clear_depth=0.5 color=1\n"
                                      "19 MARKER_POP\n"
                                      "20   ARGUMENT op=TEXTURE_SET obj=TEXTURE:65539 link=@0 name=42 sampler=3\n"
                                      "21 OP op=UBO obj=BUFFER:65541 slot=1 offset=256 size=64\n"
                                      "22 OP op=DRAW_INDEXED result=CACHE joined=@12 first=9 count=3\n"
                                      "23 NOTE label=\"sprite\"\n"
                                      "24 NOTE_FIELD key=\"page\" type=HANDLE value=TEXTURE:65539\n"
                                      "25 DEFINITION op=CREATE obj=PROGRAM:65542 slot=1 vertex_glsl=0+120:0123456789abcdef fragment_glsl=120+180:fedcba9876543210 label=\"pbr\"\n";

static nt_gfx_capture_view_t hand_built_view(nt_gfx_event_t *ev) {
    build_records(ev);
    nt_gfx_capture_view_t view = {.overflow = true,
                                  .events = ev,
                                  .count = NT_RECORD_COUNT,
                                  .execute_begin = 12,
                                  .execute_end = 13,
                                  .strings = s_strings,
                                  .string_bytes = s_string_bytes,
                                  .series = 9,
                                  .payload_bytes = 300,
                                  .points = NT_GFX_POINTS_STREAM_START,
                                  .engine = "1a2b3c4d-dirty"};
    view.counters.frame_sequence = 9;
    view.counters.vertices = 4;
    view.counters.buffer_upload_bytes = 1ULL << 40;
    view.counters.accepted[NT_GFX_OP_DRAW_INDEXED] = 1;
    view.counters.frame_bytes[1] = 64;
    view.counters.gl[NT_GFX_GL_glClearColor] = 1;
    return view;
}

static void test_every_data_arm_prints_by_name(void) {
    nt_gfx_event_t ev[NT_RECORD_COUNT];
    const nt_gfx_capture_view_t view = hand_built_view(ev);
    char *text = format_all(&view);
    TEST_ASSERT_EQUAL_STRING(k_expected, text);
    free(text);
}

static void test_size_and_truncation(void) {
    nt_gfx_event_t ev[NT_RECORD_COUNT];
    const nt_gfx_capture_view_t view = hand_built_view(ev);
    const size_t needed = strlen(k_expected);
    TEST_ASSERT_EQUAL_UINT64(needed, nt_gfx_capture_format(&view, NULL, 0));
    char small[10];
    memset(small, 'x', sizeof(small));
    TEST_ASSERT_EQUAL_UINT64(needed, nt_gfx_capture_format(&view, small, sizeof(small)));
    TEST_ASSERT_EQUAL_STRING("ntcapture", small);
}

static void test_every_operation_has_a_name(void) {
    for (uint32_t op = 0; op < NT_GFX_OP_COUNT; op++) {
        nt_gfx_event_t e = {.kind = NT_GFX_EVENT_OP, .operation = (uint8_t)op};
        const nt_gfx_capture_view_t view = {.events = &e, .count = 1};
        char *text = format_all(&view);
        TEST_ASSERT_NOT_NULL(strstr(text, "0 OP op="));
        free(text);
    }
}

static void test_deep_markers_cap_the_indent(void) {
    enum { DEPTH = 40 };
    nt_gfx_event_t ev[DEPTH + 1];
    memset(ev, 0, sizeof(ev));
    for (int i = 0; i < DEPTH; i++) {
        ev[i].note.kind = NT_GFX_EVENT_MARKER_PUSH;
        ev[i].note.label = 1;
    }
    ev[DEPTH].note.kind = NT_GFX_EVENT_NOTE;
    const nt_gfx_capture_view_t view = {.events = ev, .count = DEPTH + 1, .strings = "\0m", .string_bytes = 3};
    char *text = format_all(&view);
    const char *last = strstr(text, "40 ");
    TEST_ASSERT_NOT_NULL(last);
    TEST_ASSERT_EQUAL_UINT64(strlen("40 ") + 64U + strlen("NOTE label=\"\"\n"), strlen(last));
    free(text);
}

static uint32_t count_lines(const char *text, const char *prefix) {
    uint32_t lines = 0;
    for (const char *line = text; *line != '\0'; line = strchr(line, '\n') + 1) {
        lines += prefix == NULL || strncmp(line, prefix, strlen(prefix)) == 0;
    }
    return lines;
}

static void test_a_recorded_frame_prints_one_line_per_record(void) {
    nt_gfx_capture_request();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_program});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_GREATER_THAN_UINT32(0, view.count);
    char *text = format_all(&view);
    TEST_ASSERT_EQUAL_UINT32(3U + count_lines(text, "counter ") + view.count, count_lines(text, NULL));
    free(text);
}

/* Text -> records -> text gives the same bytes. */
static void test_text_round_trips(void) {
    nt_gfx_event_t ev[NT_RECORD_COUNT];
    const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(k_expected, strlen(k_expected), ev, NT_RECORD_COUNT, s_parsed, sizeof(s_parsed));
    TEST_ASSERT_NULL(r.error);
    TEST_ASSERT_EQUAL_UINT64(strlen(k_expected), r.next);
    TEST_ASSERT_EQUAL_UINT32(NT_RECORD_COUNT, r.view.count);
    TEST_ASSERT_EQUAL_UINT64(9, r.view.counters.frame_sequence);
    TEST_ASSERT_TRUE(r.view.overflow);
    TEST_ASSERT_EQUAL_UINT32(300, r.view.payload_bytes);
    TEST_ASSERT_EQUAL_UINT64(9, r.view.series);
    char *text = format_all(&r.view);
    TEST_ASSERT_EQUAL_STRING(k_expected, text);
    free(text);
}

/* Records -> text -> records gives the same bytes: a field both directions skip would show here. */
static void assert_records_round_trip(const nt_gfx_capture_view_t *view) {
    char *text = format_all(view);
    nt_gfx_event_t *parsed = (nt_gfx_event_t *)calloc(view->count + 1U, sizeof(*parsed));
    TEST_ASSERT_NOT_NULL(parsed);
    const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(text, strlen(text), parsed, view->count, s_parsed, sizeof(s_parsed));
    TEST_ASSERT_NULL(r.error);
    TEST_ASSERT_EQUAL_UINT32(view->count, r.view.count);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(view->string_bytes, r.view.string_bytes); /* the names of hashes follow */
    TEST_ASSERT_EQUAL_MEMORY(view->strings, r.view.strings, view->string_bytes);
    TEST_ASSERT_EQUAL_UINT32(view->execute_begin, r.view.execute_begin);
    TEST_ASSERT_EQUAL_UINT32(view->execute_end, r.view.execute_end);
    TEST_ASSERT_EQUAL(view->platform, r.view.platform);
    TEST_ASSERT_EQUAL_UINT64(view->series, r.view.series);
    TEST_ASSERT_EQUAL_UINT32(view->payload_bytes, r.view.payload_bytes);
    TEST_ASSERT_EQUAL_MEMORY(view->events, parsed, (size_t)view->count * sizeof(*parsed));
    TEST_ASSERT_EQUAL_MEMORY(&view->counters, &r.view.counters, sizeof(view->counters));
    free(parsed);
    free(text);
}

/* A hash the label registry names prints as the name and parses back to the hash; the name stays with the
 * parsed strings, after the record strings. */
static void test_hash_fields_print_registered_names(void) {
    char long_name[200]; /* escapes, printed and parsed whole */
    memset(long_name, 'u', sizeof(long_name) - 1U);
    memcpy(long_name, "u\"\\\x80", 4);
    long_name[sizeof(long_name) - 1U] = '\0';
    nt_gfx_event_t ev[3];
    for (uint32_t i = 0; i < 3U; i++) {
        ev[i] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_SKIP, .operation = NT_GFX_OP_TEXTURE_SET, .result = NT_GFX_RESULT_INACTIVE};
    }
    ev[0].data.texture_binding.name = nt_hash32_str("u_texture").value;
    ev[1].data.texture_binding.name = nt_hash32_str(long_name).value;
    ev[2].data.texture_binding.name = 7;
    const nt_gfx_capture_view_t view = {.events = ev, .count = 3, .strings = "", .string_bytes = 1};
    char *text = format_all(&view);
    TEST_ASSERT_NOT_NULL(strstr(text, "0 SKIP op=TEXTURE_SET result=INACTIVE name=\"u_texture\"\n"));
    TEST_ASSERT_NOT_NULL(strstr(text, " name=\"u\\x22\\x5c\\x80uuu"));
    TEST_ASSERT_NOT_NULL(strstr(text, " name=7\n"));
    nt_gfx_event_t parsed[3];
    const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(text, strlen(text), parsed, 3, s_parsed, sizeof(s_parsed));
    TEST_ASSERT_NULL(r.error);
    TEST_ASSERT_EQUAL_UINT32(1U + sizeof("u_texture") + sizeof(long_name), r.view.string_bytes); /* "", then the two names */
    TEST_ASSERT_EQUAL_MEMORY(long_name, r.view.strings + 1, sizeof(long_name));                  /* names stack down from the end */
    TEST_ASSERT_EQUAL_STRING("u_texture", r.view.strings + 1 + sizeof(long_name));
    free(text);
    assert_records_round_trip(&view);
}

/* A record the parser drops leaves no name behind. */
static void test_a_dropped_record_keeps_no_name(void) {
    const char *text = "ntcapture 12\nframe sequence=1 platform=native records=2 overflow=0 execute=0..0\npayload series=0 bytes=0\n"
                       "0 SKIP op=TEXTURE_SET result=INACTIVE name=\"abc\"\n1 SKIP op=TEXTURE_SET result=INACTIVE name=\"def\" bogus=1\n";
    nt_gfx_event_t ev[2];
    const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(text, strlen(text), ev, 2, s_parsed, sizeof(s_parsed));
    TEST_ASSERT_NOT_NULL(r.error);
    TEST_ASSERT_EQUAL_UINT32(1, r.view.count);
    TEST_ASSERT_EQUAL_UINT32(5, r.view.string_bytes); /* "" and "abc" */
    TEST_ASSERT_EQUAL_STRING("abc", r.view.strings + 1);
}

static void test_a_recorded_frame_round_trips(void) {
    nt_gfx_capture_request();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    NT_GFX_MARKER_PUSH("scene");
    NT_GFX_NOTE("mesh", NT_NOTE_U32("material", 3), NT_NOTE_STR("drop", "none"));
    nt_pipeline_t pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = s_program});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_bind_pipeline(pipeline);
    nt_gfx_end_pass();
    NT_GFX_MARKER_POP();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_GREATER_THAN_UINT32(0, view.count);
    assert_records_round_trip(&view);
}

/* Extremes of every scalar kind survive both directions. */
static void test_extremes_round_trip(void) {
    nt_gfx_event_t ev[4];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_OP;
    ev[0].operation = NT_GFX_OP_CLEAR;
    ev[0].data.clear.clear_color[0] = float_from_bits(1U);          /* the smallest subnormal */
    ev[0].data.clear.clear_color[1] = float_from_bits(0x7f800000U); /* inf */
    ev[0].data.clear.clear_color[2] = float_from_bits(0xff800000U); /* -inf */
    ev[0].data.clear.clear_color[3] = float_from_bits(0x7f7fffffU); /* FLT_MAX */
    ev[0].data.clear.clear_depth = float_from_bits(0xffc00123U);    /* a negative NaN with payload */
    ev[1].kind = NT_GFX_EVENT_OP;
    ev[1].operation = NT_GFX_OP_BUFFER_UPLOAD;
    ev[1].object_kind = NT_GFX_OBJECT_BUFFER;
    ev[1].object = UINT32_MAX;
    ev[1].data.upload.size = UINT64_MAX;
    ev[1].data.upload.offset = UINT32_MAX;
    ev[2].note.kind = NT_GFX_EVENT_NOTE;
    static char strings[302];
    memset(strings + 1, 'x', 300); /* strings have no length limit */
    ev[2].note.label = 1;
    ev[3].kind = NT_GFX_EVENT_OP;
    ev[3].operation = NT_GFX_OP_SCISSOR;
    ev[3].data.rect.x = INT32_MIN;
    ev[3].data.rect.y = INT32_MAX;
    ev[3].data.rect.width = -1;
    const nt_gfx_capture_view_t view = {.events = ev, .count = 4, .platform = NT_GFX_CAPTURE_WEB, .strings = strings, .string_bytes = sizeof(strings)};
    assert_records_round_trip(&view);
}

/* Issued-call argument counts, cache keys, joined draws and note fields come back byte for byte. */
static void test_every_arm_round_trips(void) {
    nt_gfx_event_t ev[NT_RECORD_COUNT];
    const nt_gfx_capture_view_t view = hand_built_view(ev);
    assert_records_round_trip(&view);
}

/* A value for every field of a record's shape: nonzero, so the text prints it, and distinct per field. */
static void fill_fields(nt_gfx_event_t *e, uint32_t seed) {
    const nt_gfx_capture_field_t *fields = NULL;
    const uint32_t n = nt_gfx_capture_fields(e, &fields);
    unsigned char *base = (unsigned char *)e;
    for (uint32_t f = 0; f < n; f++) {
        unsigned char *at = base + fields[f].offset;
        const uint32_t v = seed + f + 1U;
        switch ((nt_gfx_field_type_t)fields[f].type) {
        case NT_GFX_FIELD_U32:
            memcpy(at, &v, sizeof(v));
            break;
        case NT_GFX_FIELD_I32:
            memcpy(at, &(int32_t){-(int32_t)v}, sizeof(int32_t));
            break;
        case NT_GFX_FIELD_U64:
            memcpy(at, &(uint64_t){((uint64_t)v << 33) + 1U}, sizeof(uint64_t));
            break;
        case NT_GFX_FIELD_F32:
            memcpy(at, &(float){(float)v + 0.5F}, sizeof(float));
            break;
        case NT_GFX_FIELD_BOOL:
            *(bool *)at = true;
            break;
        case NT_GFX_FIELD_U32S:
        case NT_GFX_FIELD_F32S:
            for (uint32_t k = 0; k < fields[f].size; k++) {
                uint32_t bits = v + k;
                if (fields[f].type == NT_GFX_FIELD_F32S) {
                    const float real = (float)bits;
                    memcpy(&bits, &real, sizeof(bits));
                }
                memcpy(at + ((size_t)k * sizeof(bits)), &bits, sizeof(bits));
            }
            break;
        case NT_GFX_FIELD_STR:
            memcpy(at, &(nt_gfx_capture_string_t){add_string("s")}, sizeof(nt_gfx_capture_string_t));
            break;
        case NT_GFX_FIELD_PAYLOAD:
            memcpy(at, &(nt_gfx_payload_ref_t){.offset = v, .bytes = v, .hash = ((uint64_t)v << 40) | v}, sizeof(nt_gfx_payload_ref_t));
            break;
        }
    }
    if (e->kind == NT_GFX_EVENT_BACKEND) {
        e->arg_count = (uint8_t)(12U | (4U << 4));
    }
}

/* No byte of a record belongs to two of its fields. */
static void assert_fields_disjoint(const nt_gfx_event_t *e) {
    uint8_t owner[sizeof(nt_gfx_event_t)] = {0};
    const nt_gfx_capture_field_t *fields = NULL;
    const uint32_t n = nt_gfx_capture_fields(e, &fields);
    for (uint32_t f = 0; f < n; f++) {
        size_t width = (size_t)fields[f].size * 4U;
        if (fields[f].type == NT_GFX_FIELD_U64) {
            width = 8U;
        } else if (fields[f].type == NT_GFX_FIELD_PAYLOAD) {
            width = 16U;
        } else if (fields[f].type == NT_GFX_FIELD_BOOL) {
            width = 1U;
        }
        for (size_t b = fields[f].offset; b < fields[f].offset + width; b++) {
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, owner[b], fields[f].name);
            owner[b] = (uint8_t)(f + 1U);
        }
    }
}

/* A record header the text can name: detail 0 except a call (one valid call), a resource kind or a layer. */
static bool header_names(nt_gfx_event_t *e, uint32_t detail) {
    const bool call = e->kind == NT_GFX_EVENT_BACKEND || e->kind == NT_GFX_EVENT_SKIP;
    const bool resource = e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_STATE;
    const bool layer = e->kind == NT_GFX_EVENT_INITIAL && e->operation == NT_GFX_OP_STATE;
    if (call) {
        e->detail = detail == 1 ? (uint32_t)NT_GFX_GL_glBindTexture : 0U;
        return detail <= 1 && (e->kind == NT_GFX_EVENT_SKIP || e->detail != 0); /* an issued call names its call */
    }
    e->detail = detail;
    return detail == 0 || resource || (layer && detail <= NT_GFX_INITIAL_BACKEND);
}

/* Every record the field table describes, with every field set: the table's offsets fit the record and both
 * directions read and write each field. */
static void test_every_shape_round_trips(void) {
    enum { MAX_RECORDS = 4096 };
    nt_gfx_event_t *ev = (nt_gfx_event_t *)calloc(MAX_RECORDS, sizeof(*ev));
    TEST_ASSERT_NOT_NULL(ev);
    const nt_gfx_event_kind_t kinds[] = {NT_GFX_EVENT_OP, NT_GFX_EVENT_BACKEND, NT_GFX_EVENT_SKIP, NT_GFX_EVENT_INITIAL, NT_GFX_EVENT_DEFINITION, NT_GFX_EVENT_ARGUMENT};
    uint32_t count = 0;
    s_string_bytes = 1;
    for (uint32_t s = 0; s < (uint32_t)(sizeof(kinds) / sizeof(kinds[0])) * NT_GFX_OP_COUNT * 100U; s++) {
        const uint32_t object = s % 10U;
        const uint32_t detail = (s / 10U) % 10U;
        nt_gfx_event_t e = {.kind = kinds[s / (NT_GFX_OP_COUNT * 100U)], .operation = (uint8_t)((s / 100U) % NT_GFX_OP_COUNT), .object_kind = (uint8_t)object, .object = object != 0 ? 65537U : 0U};
        const nt_gfx_capture_field_t *fields = NULL;
        if (object > NT_GFX_OBJECT_INSTANCE_LAYOUT || detail > NT_GFX_OBJECT_INSTANCE_LAYOUT || !header_names(&e, detail) || nt_gfx_capture_fields(&e, &fields) == 0) {
            continue;
        }
        TEST_ASSERT_LESS_THAN_UINT32(MAX_RECORDS, count);
        assert_fields_disjoint(&e);
        fill_fields(&e, count * 16U);
        ev[count++] = e;
    }
    TEST_ASSERT_GREATER_THAN_UINT32(30, count);
    const nt_gfx_capture_view_t view = {.events = ev,
                                        .count = count,
                                        .strings = s_strings,
                                        .string_bytes = s_string_bytes,
                                        .counters.frame_sequence = 1,
                                        .series = 1,
                                        .payload_bytes = UINT32_MAX,
                                        .points = NT_GFX_POINTS_STREAM_START};
    assert_records_round_trip(&view);
    free(ev);
}

/* Writers fill the fields their records print: a recorded frame formats (no byte outside a record's fields), and
 * the unpacked sampler, the texture and buffer requests, a texture write's level and layer and a signed rectangle hold the
 * values passed. */
static void test_writers_fill_their_fields(void) {
    nt_gfx_capture_request();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_sampler_desc_t sd = {.min_filter = NT_FILTER_LINEAR_MIPMAP_NEAREST, .mag_filter = NT_FILTER_LINEAR, .wrap_u = NT_WRAP_REPEAT, .wrap_v = NT_WRAP_MIRRORED_REPEAT};
    const nt_sampler_t smp = nt_gfx_make_sampler(&sd);
    const uint8_t pixel[4] = {0};
    (void)nt_gfx_make_texture(&(nt_texture_desc_t){.width = 1, .height = 1, .data = pixel, .format = NT_TEXTURE_FORMAT_RGBA8, .gen_mipmaps = true});
    (void)nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_INDEX, .usage = NT_USAGE_STREAM, .size = 16, .index_type = NT_INDEX_UINT16});
    const nt_texture_t chain = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 8, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .level_count = 4, .type = NT_TEXTURE_2D_ARRAY, .layers = 5});
    nt_gfx_update_texture(chain, (nt_texture_rect_t){.level = 2, .layer = 3, .x = 1, .w = 1, .h = 1}, pixel);
    const nt_texture_t msaa = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8, .samples = 4});
    const nt_texture_t resolved = nt_gfx_make_texture(&(nt_texture_desc_t){.width = 2, .height = 2, .format = NT_TEXTURE_FORMAT_RGBA8});
    const nt_render_target_t rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = msaa});
    const nt_render_target_t resolve_rt = nt_gfx_make_render_target(&(nt_render_target_desc_t){.color = resolved});
    nt_gfx_begin_pass(&(nt_pass_desc_t){.target = rt, .resolve_target = resolve_rt});
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_set_scissor(-3, 4, 5, 6);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    free(format_all(&view));
    uint32_t seen = 0;
    uint32_t chain_records = 0;
    uint32_t msaa_records = 0;
    for (uint32_t i = 0; i < view.count; i++) {
        const nt_gfx_event_t *e = &view.events[i];
        if (e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_SAMPLER && e->object == smp.id) {
            TEST_ASSERT_EQUAL_UINT32(NT_FILTER_LINEAR_MIPMAP_NEAREST, e->data.sampler.min_filter);
            TEST_ASSERT_EQUAL_UINT32(NT_FILTER_LINEAR, e->data.sampler.mag_filter);
            TEST_ASSERT_EQUAL_UINT32(NT_WRAP_REPEAT, e->data.sampler.wrap_u);
            TEST_ASSERT_EQUAL_UINT32(NT_WRAP_MIRRORED_REPEAT, e->data.sampler.wrap_v);
            seen |= 1U;
        } else if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_TEXTURE_UPLOAD) {
            TEST_ASSERT_EQUAL_UINT32(chain.id, e->object);
            TEST_ASSERT_EQUAL_UINT32(2, e->data.rect.level);
            TEST_ASSERT_EQUAL_UINT32(3, e->data.rect.layer);
            TEST_ASSERT_EQUAL_INT32(1, e->data.rect.x);
            TEST_ASSERT_EQUAL_INT32(1, e->data.rect.width);
            seen |= 16U;
        } else if (e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_TEXTURE && e->object == chain.id) {
            TEST_ASSERT_EQUAL_UINT32(5, e->data.texture.layers);
            chain_records++;
        } else if (e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_TEXTURE && e->object == msaa.id) {
            TEST_ASSERT_EQUAL_UINT32(4, e->data.texture.samples);
            TEST_ASSERT_EQUAL_UINT32(0, e->data.texture.sampler); /* multisampled storage has no default sampler */
            msaa_records++;
        } else if (e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_TEXTURE && e->object == resolved.id) {
            TEST_ASSERT_EQUAL_UINT32(0, e->data.texture.samples); /* single-sampled prints no samples */
        } else if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_PASS && e->data.pass.target == rt.id) {
            TEST_ASSERT_EQUAL_UINT32(resolve_rt.id, e->data.pass.resolve_target);
            seen |= 32U;
        } else if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_TEXTURE) {
            TEST_ASSERT_TRUE(e->data.texture.gen_mipmaps);
            TEST_ASSERT_EQUAL_UINT32(NT_TEXTURE_FORMAT_RGBA8, e->data.texture.format);
            seen |= 2U;
        } else if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_BUFFER) {
            TEST_ASSERT_EQUAL_UINT32(NT_BUFFER_INDEX, e->data.buffer.type);
            TEST_ASSERT_EQUAL_UINT32(NT_USAGE_STREAM, e->data.buffer.usage);
            TEST_ASSERT_EQUAL_UINT32(NT_INDEX_UINT16, e->data.buffer.index_type);
            TEST_ASSERT_FALSE(e->data.buffer.data);
            seen |= 4U;
        } else if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_SCISSOR) {
            TEST_ASSERT_EQUAL_INT32(-3, e->data.rect.x);
            TEST_ASSERT_EQUAL_INT32(6, e->data.rect.height);
            seen |= 8U;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(63U, seen);
    TEST_ASSERT_EQUAL_UINT32(2, msaa_records);
    TEST_ASSERT_EQUAL_UINT32(2, chain_records); /* the request and the definition each state the layer count */
}

static void test_documents_parse_back_to_back(void) {
    const char *bad = "ntcapture 12\nframe sequence=1 platform=native records=2 overflow=0 execute=0..0\npayload series=0 bytes=0\n0 OP op=PASS\n1 OP op=NO_SUCH_OP\n";
    const char *web_head = "ntcapture 12\nframe sequence=9 platform=web";
    const char *tail = strstr(k_expected, " records="); /* the same records, recorded on the other platform */
    const size_t len = strlen(k_expected) + strlen(bad) + strlen(web_head) + strlen(tail);
    char *text = (char *)malloc(len + 1U);
    TEST_ASSERT_NOT_NULL(text);
    (void)snprintf(text, len + 1U, "%s%s%s%s", k_expected, bad, web_head, tail);
    nt_gfx_event_t ev[(NT_RECORD_COUNT * 2) + 2];
    size_t at = 0;
    uint32_t used = 0;
    uint32_t string_used = 0;
    const char *errors[3] = {NULL, NULL, NULL};
    uint32_t counts[3] = {0};
    uint32_t documents = 0;
    while (at < strlen(text) && documents < 3) {
        const nt_gfx_capture_parsed_t r =
            nt_gfx_capture_parse(text + at, strlen(text) - at, ev + used, (uint32_t)(sizeof(ev) / sizeof(ev[0])) - used, s_parsed + string_used, (uint32_t)sizeof(s_parsed) - string_used);
        errors[documents] = r.error;
        counts[documents] = r.view.count;
        if (documents == 2) {
            TEST_ASSERT_EQUAL(NT_GFX_CAPTURE_WEB, r.view.platform);
        }
        used += r.view.count;
        string_used += r.view.string_bytes;
        at += r.next;
        documents++;
    }
    TEST_ASSERT_EQUAL_UINT32(3, documents);
    TEST_ASSERT_EQUAL_UINT64(strlen(text), at);
    TEST_ASSERT_NULL(errors[0]);
    TEST_ASSERT_NOT_NULL(errors[1]);
    TEST_ASSERT_NULL(errors[2]);
    TEST_ASSERT_EQUAL_UINT32(NT_RECORD_COUNT, counts[0]);
    TEST_ASSERT_EQUAL_UINT32(1, counts[1]); /* the valid prefix before the unknown name */
    TEST_ASSERT_EQUAL_UINT32(NT_RECORD_COUNT, counts[2]);
    free(text);
}

#define NT_HEADER_ "ntcapture 12\nframe sequence=1 platform=native records=2 overflow=0 execute=0..0\npayload series=0 bytes=0\n"

/* Each outcome: rejected (NULL events) or the records kept, and where the error points (`at`: its first
 * occurrence in the text; NULL: the end of the text). */
static void test_bad_text_reports_where_and_keeps_a_prefix(void) {
    static const struct {
        const char *text;
        const char *at;
        uint32_t skip; /* bytes from the start of `at` to the error */
        int32_t kept;  /* -1: the document is rejected */
        uint32_t cap;
    } rows[] = {
        {"ntcapture 1\n", "1\n", 0, -1, 4},
        {"ntcapture 5\n", "5\n", 0, -1, 4}, /* only the current version reads */
        {"ntcapture 11\n", "11\n", 0, -1, 4},
        /* An engine name is 1 to 15 printable characters without a space. */
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0 engine=\n", "engine=", 7, -1, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0 engine=0123456789abcdef\n", "engine=", 7, -1, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0 engine=a b\n", "engine=", 7, -1, 4},
        {"nt\n", "nt", 0, -1, 4},
        {NT_HEADER_ "counter bogus=1\n0 OP op=PASS\n1 OP op=PASS\n", "bogus", 0, -1, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=1 overflow=0 execute=0..2\npayload series=0 bytes=0\n0 OP op=PASS\n", "\npayload", 0, -1, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0\npayload series=0 bytes=x\n", "x\n", 0, -1, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0\npayload series=0 bytes=1\n", "=1\n", 2, -1, 4}, /* a trace frame has no payload */
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0\npayload series=2 bytes=0 points=STREAM_START\n", "START\n", 5, -1,
         4}, /* a run starts at or before its frame */
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0\npayload series=0 bytes=0 points=EVERY_PASS\n", " points", 0, -1, 4}, /* a trace frame records no contents */
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0\npayload series=1 bytes=0\n", "bytes=0\n", 7, -1, 4},                 /* a replay frame names its points */
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=0 execute=0..0\npayload series=1 bytes=0 points=SOME\n", "SOME", 0, -1, 4},
        {NT_HEADER_ "0 OP op=PASS\n1 OP op=PASS\nbinary\n", "binary", 0, 2, 4}, /* nothing follows the records */
        {NT_HEADER_ "0 OP op=PASS\n1 OP op=NO_SUCH_OP\n", "NO_SUCH", 0, 1, 4},
        {NT_HEADER_ "0 OP op=PASS\n", NULL, 0, 1, 4},
        {NT_HEADER_ "0 OP op=PASS\n1 OP op=PASS", "1 OP", 0, 1, 4},
        {NT_HEADER_ "0 OP op=PASS\n1 OP op=PASS\n2 OP op=PASS\n", "2 OP", 0, 2, 4},
        {NT_HEADER_ "0 OP op=PASS\n1 OP op=PASS\n", "1 OP", 0, 1, 1},
        {NT_HEADER_ "0 OP op=PASS\n1 OP op=PASS link=@1\n", "@1", 1, 1, 4},
        {NT_HEADER_ "0 OP op=PASS\n1 OP op=DRAW joined=@0\n", "@0", 1, 1, 4},
        {NT_HEADER_ "0 OP op=PASS load_color=2\n", "=2\n", 1, 0, 4},
        {NT_HEADER_ "0 OP op=SCISSOR x=2147483648\n", "2147483648", 0, 0, 4},
        {NT_HEADER_ "0 OP op=SCISSOR x=-2147483649\n", "2147483649", 0, 0, 4},
        {NT_HEADER_ "0 NOTE label=\"a\"\n1 NOTE_FIELD key=\"k\" type=HANDLE value=NOPE:1\n", "NOPE", 0, 1, 4},
        {NT_HEADER_ "0 NOTE label=\"a\"\n1 NOTE_FIELD key=\"k\" type=HANDLE value=NONE:1\n", ":1", 0, 1, 4}, /* gfx never records a handle of no kind */
        {NT_HEADER_ "0 OP op=PASS\r\n", "\r", 0, 0, 4},
        {NT_HEADER_ "0 BACKEND op=STATE args=[1]\n", " args", 0, 0, 4},
        {NT_HEADER_ "0 NOTE_FIELD key=\"k\" type=U32 value=1\n", " key", 0, 0, 4},
        {NT_HEADER_ "0 NOTE label=\"a\\x00\"\n", "\\x00", 0, 0, 4},
        {NT_HEADER_ "0 OP op=CLEAR clear_depth=0x1p3\n", "0x1p3", 0, 0, 4},
        {NT_HEADER_ "1 OP op=PASS\n", "1 OP", 0, 0, 4},
        {NT_HEADER_ "0 OP op=CLEAR clear_color=[1,2,3,4,5]\n", "5]", 0, 0, 4},
        {NT_HEADER_ "0 OP op=CLEAR clear_depth=nan:0x7f800000\n", "nan:", 0, 0, 4},
        {NT_HEADER_ "0 OP op=CLEAR clear_depth=1..5\n", "1..5", 0, 0, 4},
        {NT_HEADER_ "0 OP op=CLEAR clear_depth=1e100\n", "1e100", 0, 0, 4},
        {NT_HEADER_ "counter frame_bytes.99=5\n0 OP op=PASS\n1 OP op=PASS\n", "99=", 2, -1, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=0 overflow=2 execute=0..0\n", "2 exec", 0, -1, 4},
        {"ntcapture 12\nframe sequence=1 platform=mars records=0 overflow=0 execute=0..0\n", "mars", 0, -1, 4},
        /* A payload reference names bytes below bytes=, a hash of 16 hex digits. */
        {"ntcapture 12\nframe sequence=1 platform=native records=1 overflow=0 execute=0..0\npayload series=1 bytes=10 points=STREAM_START\n0 DEFINITION op=CREATE obj=PROGRAM:1 "
         "vertex_glsl=4+7:0000000000000001\n",
         "4+7", 0, 0, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=1 overflow=0 execute=0..0\npayload series=1 bytes=4294967295 points=STREAM_START\n0 DEFINITION op=CREATE obj=PROGRAM:1 "
         "vertex_glsl=4294967295+1:0000000000000001\n",
         "4294967295+", 0, 0, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=1 overflow=0 execute=0..0\npayload series=1 bytes=10 points=STREAM_START\n0 DEFINITION op=CREATE obj=PROGRAM:1 "
         "vertex_glsl=0+0:0000000000000000\n",
         "0+0", 0, 0, 4},
        {"ntcapture 12\nframe sequence=1 platform=native records=1 overflow=0 execute=0..0\npayload series=1 bytes=10 points=STREAM_START\n0 DEFINITION op=CREATE obj=PROGRAM:1 "
         "vertex_glsl=0+1:00000000000000g1\n",
         "g1", 0, 0, 4},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        nt_gfx_event_t ev[4];
        const size_t len = strlen(rows[i].text);
        const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(rows[i].text, len, ev, rows[i].cap, s_parsed, sizeof(s_parsed));
        TEST_ASSERT_NOT_NULL_MESSAGE(r.error, rows[i].text);
        const size_t expected_at = rows[i].at != NULL ? (size_t)(strstr(rows[i].text, rows[i].at) - rows[i].text) + rows[i].skip : len;
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected_at, r.error_at, rows[i].text);
        if (rows[i].kept < 0) {
            TEST_ASSERT_NULL_MESSAGE(r.view.events, rows[i].text);
        } else {
            TEST_ASSERT_EQUAL_UINT32_MESSAGE((uint32_t)rows[i].kept, r.view.count, rows[i].text);
        }
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(len, r.next, rows[i].text);
    }
    /* A valid prefix keeps the execution range inside its records. */
    const char *cut = "ntcapture 12\nframe sequence=1 platform=native records=3 overflow=0 execute=1..3\npayload series=0 bytes=0\n0 OP op=PASS\n1 OP op=PASS\n2 OP op=NO\n";
    nt_gfx_event_t ev[3];
    const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(cut, strlen(cut), ev, 3, s_parsed, sizeof(s_parsed));
    TEST_ASSERT_EQUAL_UINT32(2, r.view.count);
    TEST_ASSERT_EQUAL_UINT32(1, r.view.execute_begin);
    TEST_ASSERT_EQUAL_UINT32(2, r.view.execute_end);
}

/* Strings that run past the array end the document like records do: the lines before keep their strings, the
 * failed line's are dropped. */
static void test_strings_past_the_array_keep_a_prefix(void) {
    const char *text = NT_HEADER_ "0 NOTE label=\"ab\"\n1 NOTE label=\"cdef\"\n";
    nt_gfx_event_t ev[2];
    char strings[6];
    const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(text, strlen(text), ev, 2, strings, sizeof(strings));
    TEST_ASSERT_NOT_NULL(r.error);
    TEST_ASSERT_EQUAL_UINT64((size_t)(strstr(text, "cdef") - text) + 1U, r.error_at); /* only "c" and its NUL fit beside "ab" */
    TEST_ASSERT_EQUAL_UINT32(1, r.view.count);
    TEST_ASSERT_EQUAL_UINT32(4, r.view.string_bytes);
    TEST_ASSERT_EQUAL_STRING("ab", r.view.strings + ev[0].note.label);

    /* A line whose first string fits and second does not drops both. */
    const char *field = NT_HEADER_ "0 NOTE label=\"ab\"\n1 NOTE_FIELD key=\"k\" type=STR value=\"long\"\n";
    const nt_gfx_capture_parsed_t f = nt_gfx_capture_parse(field, strlen(field), ev, 2, strings, sizeof(strings));
    TEST_ASSERT_NOT_NULL(f.error);
    TEST_ASSERT_EQUAL_UINT32(1, f.view.count);
    TEST_ASSERT_EQUAL_UINT32(4, f.view.string_bytes);
}

/* Real frames saved by gfx_demo from the web host: each document parses whole and formats to its own bytes on native. */
static void test_a_saved_web_file_round_trips(void) {
    FILE *f = fopen(NT_CAPTURE_FIXTURE, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, NT_CAPTURE_FIXTURE);
    char *text = (char *)malloc(1U << 20);
    TEST_ASSERT_NOT_NULL(text);
    const size_t len = fread(text, 1, 1U << 20, f);
    (void)fclose(f);
    TEST_ASSERT_LESS_THAN_UINT64(1U << 20, len);
    uint32_t lines = 0;
    for (size_t i = 0; i < len; i++) {
        lines += text[i] == '\n';
    }
    nt_gfx_event_t *events = (nt_gfx_event_t *)calloc((size_t)lines + 1U, sizeof(*events));
    TEST_ASSERT_NOT_NULL(events);
    uint32_t used = 0;
    uint32_t string_used = 0;
    uint32_t documents = 0;
    for (size_t at = 0; at < len; documents++) {
        const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(text + at, len - at, events + used, lines - used, s_parsed + string_used, (uint32_t)sizeof(s_parsed) - string_used);
        TEST_ASSERT_NULL_MESSAGE(r.error, r.error);
        TEST_ASSERT_EQUAL(NT_GFX_CAPTURE_WEB, r.view.platform);
        char *again = format_all(&r.view);
        TEST_ASSERT_EQUAL_UINT64(r.next, strlen(again));
        TEST_ASSERT_EQUAL_MEMORY(text + at, again, r.next);
        free(again);
        used += r.view.count;
        string_used += r.view.string_bytes;
        at += r.next;
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2, documents);
    free(events);
    free(text);
}

// #region replay run
static uint8_t s_payload[4096];

static nt_shader_t shader(nt_shader_type_t type, const char *source) { return nt_gfx_make_shader(&(nt_shader_desc_t){.type = type, .source = source}); }

static nt_program_t program(const char *vs, const char *fs) { return nt_gfx_make_program(shader(NT_SHADER_VERTEX, vs), shader(NT_SHADER_FRAGMENT, fs), NULL); }

static void next_frame(void) {
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
}

/* Records one replay frame into storage and returns it published. */
static nt_gfx_capture_view_t one_frame_run(void *storage, uint32_t capacity) {
    nt_gfx_capture_replay_begin(storage, capacity, NT_GFX_POINTS_STREAM_START);
    next_frame();
    nt_gfx_capture_replay_end();
    next_frame();
    return nt_gfx_capture_read();
}

/* The program DEFINITION records of a frame, in record order; returns how many. */
static uint32_t program_definitions(const nt_gfx_capture_view_t *view, nt_program_t prog, const nt_gfx_event_t **out, uint32_t cap) {
    for (uint32_t i = 0; i < cap; i++) {
        out[i] = view->events; /* the analyzer does not see a failed count check end the test */
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < view->count; i++) {
        const nt_gfx_event_t *e = &view->events[i];
        if (e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_PROGRAM && e->object == prog.id) {
            if (n < cap) {
                out[n] = e;
            }
            n++;
        }
    }
    return n;
}

/* A reference names the source's bytes in the run's payload in storage, with their XXH64. */
static void assert_source(const nt_gfx_capture_view_t *view, const uint8_t *storage, nt_gfx_payload_ref_t ref, const char *source) {
    TEST_ASSERT_EQUAL_UINT32(strlen(source), ref.bytes);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(view->payload_bytes, ref.offset + ref.bytes);
    TEST_ASSERT_EQUAL_MEMORY(source, storage + ref.offset, ref.bytes);
    TEST_ASSERT_EQUAL_UINT64(nt_hash64(source, ref.bytes).value, ref.hash);
}

static void assert_no_sources(const nt_gfx_event_t *definition) {
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_UNKNOWN, definition->result);
    TEST_ASSERT_EQUAL_UINT32(0, definition->data.program.vertex_glsl.bytes);
    TEST_ASSERT_EQUAL_UINT32(0, definition->data.program.fragment_glsl.bytes);
}

/* Stages destroyed before the run, a vertex stage shared by two programs, a program made in the run's second frame
 * with the text of an earlier fragment stage: every source lands once per run, later frames and repeat definitions
 * take the same bytes, and a frame after the run is a trace frame again. */
static void test_a_run_writes_each_source_once(void) {
    const nt_shader_t vs = shader(NT_SHADER_VERTEX, "shared vertex");
    const nt_shader_t fs1 = shader(NT_SHADER_FRAGMENT, "fragment one");
    const nt_shader_t fs2 = shader(NT_SHADER_FRAGMENT, "fragment two");
    const nt_program_t p1 = nt_gfx_make_program(vs, fs1, NULL);
    const nt_program_t p2 = nt_gfx_make_program(vs, fs2, NULL);
    nt_gfx_destroy_shader(vs);
    nt_gfx_destroy_shader(fs1);
    nt_gfx_destroy_shader(fs2);
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    next_frame(); /* opens the run's first frame; the links of p1 and p2 finish in it */
    next_frame();
    const nt_gfx_capture_view_t first = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT64(first.counters.frame_sequence, first.series);
    TEST_ASSERT_EQUAL_UINT32(13U + 13U + 12U + 12U, first.payload_bytes); /* s_program's one text for both stages, then each source above */
    static uint8_t first_bytes[64];
    memcpy(first_bytes, s_payload, first.payload_bytes);
    const nt_gfx_event_t *d[2];
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&first, p1, d, 2)); /* snapshot, then the finished link */
    TEST_ASSERT_EQUAL(NT_GFX_RESULT_NONE, d[0]->result);
    assert_source(&first, s_payload, d[0]->data.program.vertex_glsl, "shared vertex");
    assert_source(&first, s_payload, d[0]->data.program.fragment_glsl, "fragment one");
    TEST_ASSERT_EQUAL_MEMORY(&d[0]->data.program.vertex_glsl, &d[1]->data.program.vertex_glsl, 2U * sizeof(nt_gfx_payload_ref_t));
    const nt_gfx_payload_ref_t p1_vs = d[0]->data.program.vertex_glsl;
    const nt_gfx_payload_ref_t p1_fs = d[0]->data.program.fragment_glsl;
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&first, p2, d, 2));
    TEST_ASSERT_EQUAL_MEMORY(&p1_vs, &d[0]->data.program.vertex_glsl, sizeof(p1_vs));
    assert_source(&first, s_payload, d[0]->data.program.fragment_glsl, "fragment two");
    assert_records_round_trip(&first);

    const nt_program_t p3 = program("made in frame two", "fragment one");
    next_frame();
    const nt_gfx_capture_view_t second = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT64(first.series, second.series);
    TEST_ASSERT_EQUAL_UINT32(first.payload_bytes + 17U, second.payload_bytes);
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&second, p1, d, 2));
    TEST_ASSERT_EQUAL_MEMORY(&p1_vs, &d[0]->data.program.vertex_glsl, sizeof(p1_vs));
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&second, p3, d, 2)); /* its create */
    assert_source(&second, s_payload, d[0]->data.program.vertex_glsl, "made in frame two");
    TEST_ASSERT_EQUAL_MEMORY(&p1_fs, &d[0]->data.program.fragment_glsl, sizeof(p1_fs));
    assert_records_round_trip(&second);

    nt_gfx_capture_replay_end(); /* the frame recording now is the last */
    next_frame();
    const nt_gfx_capture_view_t last = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT64(first.series, last.series);
    TEST_ASSERT_EQUAL_UINT32(second.payload_bytes, last.payload_bytes);
    TEST_ASSERT_EQUAL_MEMORY(first_bytes, s_payload, first.payload_bytes); /* published bytes never change */

    nt_gfx_capture_set_continuous(true);
    next_frame();
    next_frame();
    const nt_gfx_capture_view_t trace = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT64(0, trace.series);
    TEST_ASSERT_EQUAL_UINT32(0, trace.payload_bytes);
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&trace, p1, d, 2));
    assert_no_sources(d[0]);
    /* The sources live on in the programs: one destroyed now, the others until shutdown (AddressSanitizer checks both releases). */
    nt_gfx_destroy_program(p2);
}

/* A stage that does not fit leaves its program UNKNOWN; the other stage and later smaller sources still land. The
 * index shares the gap: 128 bytes hold 32 payload bytes and six 16-byte entries. */
static void test_a_full_payload_leaves_a_program_without_sources(void) {
    const nt_program_t fits = program("va", "fa");
    const nt_program_t big = program("v23456789012345678901234567890123456789012345678901234567890", "fb");
    const nt_program_t last = program("vlast12", "flast1");
    const nt_gfx_capture_view_t view = one_frame_run(s_payload, 128);
    TEST_ASSERT_EQUAL_UINT32(13U + 4U + 2U + 13U, view.payload_bytes);
    const nt_gfx_event_t *d[2];
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&view, fits, d, 2));
    assert_source(&view, s_payload, d[1]->data.program.fragment_glsl, "fa");
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&view, big, d, 2));
    for (uint32_t i = 0; i < 2U; i++) {
        TEST_ASSERT_EQUAL(NT_GFX_RESULT_UNKNOWN, d[i]->result);
        TEST_ASSERT_EQUAL_UINT32(0, d[i]->data.program.vertex_glsl.bytes);
        assert_source(&view, s_payload, d[i]->data.program.fragment_glsl, "fb");
    }
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&view, last, d, 2));
    assert_source(&view, s_payload, d[0]->data.program.vertex_glsl, "vlast12");
    assert_source(&view, s_payload, d[1]->data.program.fragment_glsl, "flast1");
    free(format_all(&view));
}

/* Storage of any alignment holds sources; storage without room for one index entry holds none. */
static void test_storage_alignment_and_size(void) {
    const nt_program_t prog = program("va", "fa");
    const nt_gfx_capture_view_t odd = one_frame_run(s_payload + 1, 200);
    const nt_gfx_event_t *d[2];
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&odd, prog, d, 2));
    assert_source(&odd, s_payload + 1, d[0]->data.program.vertex_glsl, "va");
    assert_source(&odd, s_payload + 1, d[0]->data.program.fragment_glsl, "fa");
    const nt_gfx_capture_view_t view = one_frame_run(s_payload, 15);
    TEST_ASSERT_EQUAL_UINT32(0, view.payload_bytes);
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&view, prog, d, 2));
    assert_no_sources(d[0]);
}

/* A frame out of records writes no bytes for the definitions it drops. */
static void test_dropped_definitions_write_no_payload(void) {
    tearDown();
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 1;
    desc.capture_string_capacity = 64;
    nt_gfx_init(&desc);
    nt_gfx_begin_frame(0, 0);
    (void)program("va", "fa");
    const nt_gfx_capture_view_t view = one_frame_run(s_payload, sizeof(s_payload));
    TEST_ASSERT_TRUE(view.overflow);
    TEST_ASSERT_EQUAL_UINT32(0, view.payload_bytes);
}

/* The window color reads at the window's size: an empty window is CAPTURED with no bytes, like an empty buffer, and
 * one the storage cannot hold is BUDGET. */
static void test_the_window_reads_at_its_size(void) {
    const struct {
        uint32_t side, capacity, status, bytes;
    } k_cases[] = {{0, sizeof(s_payload), NT_GFX_CONTENT_CAPTURED, 0}, {2, sizeof(s_payload), NT_GFX_CONTENT_CAPTURED, 16}, {2, 31, NT_GFX_CONTENT_BUDGET, 0}};
    for (uint32_t c = 0; c < sizeof(k_cases) / sizeof(k_cases[0]); c++) {
        nt_gfx_capture_replay_begin(s_payload, k_cases[c].capacity, NT_GFX_POINTS_STREAM_START);
        nt_gfx_end_frame();
        nt_gfx_begin_frame(k_cases[c].side, k_cases[c].side);
        nt_gfx_capture_replay_end();
        nt_gfx_begin_pass(&(nt_pass_desc_t){.load_color = true}); /* a loading pass reads the window */
        nt_gfx_end_pass();
        next_frame();
        const nt_gfx_capture_view_t view = nt_gfx_capture_read();
        const nt_gfx_event_t *window = NULL;
        for (uint32_t i = 0; i < view.count && window == NULL; i++) {
            const nt_gfx_event_t *e = &view.events[i];
            window = e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == NT_GFX_OBJECT_NONE ? e : NULL;
        }
        TEST_ASSERT_NOT_NULL(window);
        TEST_ASSERT_EQUAL_UINT32(k_cases[c].status, window->data.content.status);
        TEST_ASSERT_EQUAL_UINT32(k_cases[c].bytes, window->data.content.payload.bytes);
    }
}

/* The window's last pass-end CONTENT record of its color or of its depth, NULL without one; *count: how many it has. */
static const nt_gfx_event_t *window_pass_end(const nt_gfx_capture_view_t *view, bool depth, uint32_t *count) {
    const nt_gfx_event_t *found = NULL;
    *count = 0;
    for (uint32_t i = 0; i < view->count; i++) {
        const nt_gfx_event_t *e = &view->events[i];
        if (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == NT_GFX_OBJECT_NONE && e->link != 0 && e->data.content.depth == depth) {
            TEST_ASSERT_EQUAL_UINT32(NT_GFX_OP_END_PASS, view->events[e->link - 1U].operation);
            found = e;
            (*count)++;
        }
    }
    return found;
}

/* With every-pass points a window pass end reads the color, then the depth as a second window record under the same
 * pass end; a stream-start run reads neither there. */
static void test_a_window_pass_end_reads_color_then_depth(void) {
    const struct {
        nt_gfx_points_t points;
        uint32_t width, height, capacity, pass_end_records, status, bytes;
    } k_cases[] = {
        {NT_GFX_POINTS_EVERY_PASS, 3, 2, sizeof(s_payload), 1, NT_GFX_CONTENT_CAPTURED, 24},
        {NT_GFX_POINTS_EVERY_PASS, 0, 0, sizeof(s_payload), 1, NT_GFX_CONTENT_CAPTURED, 0},
        {NT_GFX_POINTS_EVERY_PASS, 3, 2, 96, 1, NT_GFX_CONTENT_BUDGET, 0}, /* room for the color and its index entry, not for the depth */
        {NT_GFX_POINTS_STREAM_START, 3, 2, sizeof(s_payload), 0, 0, 0},
    };
    for (uint32_t c = 0; c < sizeof(k_cases) / sizeof(k_cases[0]); c++) {
        nt_gfx_capture_replay_begin(s_payload, k_cases[c].capacity, k_cases[c].points);
        nt_gfx_end_frame();
        nt_gfx_begin_frame(k_cases[c].width, k_cases[c].height);
        nt_gfx_capture_replay_end();
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
        nt_gfx_end_pass();
        next_frame();
        const nt_gfx_capture_view_t view = nt_gfx_capture_read();
        uint32_t colors = 0;
        uint32_t depths = 0;
        const nt_gfx_event_t *color = window_pass_end(&view, false, &colors);
        const nt_gfx_event_t *depth = window_pass_end(&view, true, &depths);
        TEST_ASSERT_EQUAL_UINT32(k_cases[c].pass_end_records, colors);
        TEST_ASSERT_EQUAL_UINT32(k_cases[c].pass_end_records, depths);
        if (depths == 0) {
            continue;
        }
        TEST_ASSERT_TRUE(color < depth);
        TEST_ASSERT_EQUAL_UINT32(color->link, depth->link);
        TEST_ASSERT_EQUAL_UINT32(NT_GFX_CONTENT_CAPTURED, color->data.content.status);
        TEST_ASSERT_EQUAL_UINT32(k_cases[c].status, depth->data.content.status);
        TEST_ASSERT_EQUAL_UINT32(k_cases[c].bytes, depth->data.content.payload.bytes);
        for (uint32_t i = 0; i < k_cases[c].bytes / 4U; i++) { /* the fake's depth: row and column, rows bottom-up */
            uint32_t texel = 0;
            memcpy(&texel, s_payload + depth->data.content.payload.offset + ((size_t)i * 4U), sizeof(texel));
            TEST_ASSERT_EQUAL_HEX32(((i / k_cases[c].width) << 16) | (i % k_cases[c].width), texel);
        }
        char line[32]; /* how the depth record's line ends */
        (void)snprintf(line, sizeof(line), " status=%u depth=1\n", (unsigned)k_cases[c].status);
        char *text = format_all(&view);
        TEST_ASSERT_NOT_NULL(strstr(text, line));
        free(text);
    }
}

/* A loss in the restore that makes the frame-storage buffers leaves streams with staging bytes and no buffer:
 * a replay frame records no CONTENT for them, as there is no object to name. */
static void test_frame_storage_without_a_buffer_records_nothing(void) {
    nt_gfx_fake_set_context_lost(true);
    next_frame(); /* begin_frame takes the loss */
    nt_gfx_fake_set_context_lost(false);
    nt_gfx_fake_lose_context_on_buffer_creates(1); /* the restore's first frame-storage buffer: the loss latches and no stream gets one */
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    next_frame(); /* the run's frame */
    uint32_t offset = 0;
    memset(nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, 16, 4, &offset), 7, 16);
    nt_gfx_capture_replay_end();
    next_frame();
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_NOT_EQUAL_UINT64(0, view.series);
    for (uint32_t i = 0; i < view.count; i++) {
        const nt_gfx_event_t *e = &view.events[i];
        TEST_ASSERT_FALSE(e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CONTENT && e->object_kind == NT_GFX_OBJECT_BUFFER && e->object == 0);
    }
}

/* A request asks for the next frame in a run too: made in the run's last frame, before or after the end, it
 * records the frame after the run; with a run that opened no frame, the next frame. */
static void test_a_request_asks_for_the_next_frame(void) {
    for (uint32_t order = 0; order < 2U; order++) {
        nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
        next_frame();
        if (order == 0) {
            nt_gfx_capture_request();
            nt_gfx_capture_replay_end();
        } else {
            nt_gfx_capture_replay_end();
            nt_gfx_capture_request();
        }
        next_frame();
        const uint64_t run_last = nt_gfx_capture_read().counters.frame_sequence;
        TEST_ASSERT_TRUE(nt_gfx_capture_read().series != 0);
        next_frame();
        TEST_ASSERT_EQUAL_UINT64(0, nt_gfx_capture_read().series);
        TEST_ASSERT_EQUAL_UINT64(run_last + 1U, nt_gfx_capture_read().counters.frame_sequence);
    }
    const uint64_t trace = nt_gfx_capture_read().counters.frame_sequence;
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    nt_gfx_capture_request();
    nt_gfx_capture_replay_end();
    next_frame();
    next_frame();
    TEST_ASSERT_EQUAL_UINT64(0, nt_gfx_capture_read().series);
    TEST_ASSERT_EQUAL_UINT64(trace + 2U, nt_gfx_capture_read().counters.frame_sequence);
}

/* Sources follow the recording frame, not the run: a trace frame recording when the run begins defines its
 * programs without them, and the run's last frame defines its programs with them after the end. */
static void test_sources_follow_the_recording_frame(void) {
    nt_gfx_capture_set_continuous(true);
    next_frame();
    nt_gfx_capture_set_continuous(false);
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    const nt_program_t early = program("ve", "fe");
    next_frame();
    const nt_gfx_capture_view_t trace = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT64(0, trace.series);
    const nt_gfx_event_t *d[2];
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&trace, early, d, 2));
    assert_no_sources(d[0]);
    free(format_all(&trace));
    nt_gfx_capture_replay_end();
    const nt_program_t late = program("vl", "fl");
    next_frame();
    const nt_gfx_capture_view_t last = nt_gfx_capture_read();
    TEST_ASSERT_TRUE(last.series != 0);
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&last, late, d, 2));
    assert_source(&last, s_payload, d[0]->data.program.vertex_glsl, "vl");
    assert_source(&last, s_payload, d[0]->data.program.fragment_glsl, "fl");
}

/* Trace requests and continuous mode made during a run are absorbed by its frames: the request does not wait for the run. */
static void test_a_run_absorbs_trace_requests(void) {
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    next_frame();
    nt_gfx_capture_request();
    nt_gfx_capture_set_continuous(true);
    next_frame();
    TEST_ASSERT_TRUE(nt_gfx_capture_read().series != 0);
    nt_gfx_capture_set_continuous(false);
    nt_gfx_capture_replay_end();
    next_frame();
    const nt_gfx_capture_view_t last = nt_gfx_capture_read();
    TEST_ASSERT_TRUE(last.series != 0);
    next_frame();
    TEST_ASSERT_EQUAL_UINT64(last.counters.frame_sequence, nt_gfx_capture_read().counters.frame_sequence); /* no trace frame after it */
}

/* A run ended before its first frame records nothing; begin asserts while a run is active or its last frame records. */
static void test_a_run_begins_and_ends_once(void) {
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    nt_gfx_capture_replay_end();
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    nt_gfx_capture_replay_end();
    next_frame();
    next_frame();
    TEST_ASSERT_EQUAL_UINT64(0, nt_gfx_capture_read().counters.frame_sequence); /* nothing recorded */
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    NT_TEST_EXPECT_ASSERT(nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START));
    next_frame();
    nt_gfx_capture_replay_end();
    NT_TEST_EXPECT_ASSERT(nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START));
    NT_TEST_EXPECT_ASSERT(nt_gfx_capture_replay_end());
    next_frame();
    TEST_ASSERT_TRUE(nt_gfx_capture_read().series != 0);
    NT_TEST_EXPECT_ASSERT(nt_gfx_capture_replay_begin(NULL, 16, NT_GFX_POINTS_STREAM_START));
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START); /* storage is free again */
    nt_gfx_capture_replay_end();
}

/* Trace frames after a run leave its storage alone; a second run into it writes from the start; shutdown inside a
 * run drops its open frame and a new gfx runs again. */
static void test_runs_restart_in_the_same_storage(void) {
    static uint8_t kept[sizeof(s_payload)];
    const nt_program_t prog = program("va", "fa");
    const nt_gfx_capture_view_t first = one_frame_run(s_payload, sizeof(s_payload));
    TEST_ASSERT_EQUAL_UINT32(13U + 4U, first.payload_bytes);
    memcpy(kept, s_payload, sizeof(s_payload));
    nt_gfx_capture_set_continuous(true);
    next_frame();
    next_frame();
    TEST_ASSERT_EQUAL_UINT64(0, nt_gfx_capture_read().series);
    TEST_ASSERT_EQUAL_MEMORY(kept, s_payload, sizeof(s_payload));
    memset(s_payload, 0, sizeof(s_payload));
    const nt_gfx_capture_view_t again = one_frame_run(s_payload, sizeof(s_payload));
    TEST_ASSERT_TRUE(again.series > first.series);
    TEST_ASSERT_EQUAL_UINT32(13U + 4U, again.payload_bytes);
    const nt_gfx_event_t *d[2];
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&again, prog, d, 2));
    assert_source(&again, s_payload, d[0]->data.program.vertex_glsl, "va");
    assert_source(&again, s_payload, d[0]->data.program.fragment_glsl, "fa");

    nt_gfx_capture_set_continuous(false);
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    next_frame();
    tearDown();
    setUp();
    TEST_ASSERT_EQUAL_UINT64(0, nt_gfx_capture_read().counters.frame_sequence);
    memset(s_payload, 0, sizeof(s_payload));
    const nt_program_t remade = program("va", "fa");
    const nt_gfx_capture_view_t fresh = one_frame_run(s_payload, sizeof(s_payload));
    TEST_ASSERT_TRUE(fresh.series != 0);
    TEST_ASSERT_EQUAL_UINT32(13U + 4U, fresh.payload_bytes);
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&fresh, remade, d, 2));
    assert_source(&fresh, s_payload, d[0]->data.program.vertex_glsl, "va");
}

/* Programs remade after a context loss inside a run reference the bytes their texts already have in the run. */
static void test_programs_remade_after_a_loss_reuse_their_bytes(void) {
    const nt_program_t before = program("kept vertex", "kept fragment");
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    next_frame();
    next_frame();
    const nt_gfx_capture_view_t first = nt_gfx_capture_read();
    const nt_gfx_event_t *d[2];
    TEST_ASSERT_EQUAL_UINT32(2, program_definitions(&first, before, d, 2));
    const nt_gfx_payload_ref_t vs = d[0]->data.program.vertex_glsl;
    const nt_gfx_payload_ref_t fs = d[0]->data.program.fragment_glsl;
    nt_gfx_fake_set_context_lost(true);
    next_frame();
    nt_gfx_fake_set_context_lost(false);
    next_frame(); /* restores the context */
    const nt_program_t after = program("kept vertex", "kept fragment");
    next_frame();
    const nt_gfx_capture_view_t restored = nt_gfx_capture_read();
    TEST_ASSERT_EQUAL_UINT64(first.series, restored.series);
    TEST_ASSERT_EQUAL_UINT32(first.payload_bytes, restored.payload_bytes);
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&restored, after, d, 2)); /* its create */
    TEST_ASSERT_EQUAL_MEMORY(&vs, &d[0]->data.program.vertex_glsl, sizeof(vs));
    TEST_ASSERT_EQUAL_MEMORY(&fs, &d[0]->data.program.fragment_glsl, sizeof(fs));
    nt_gfx_capture_replay_end();
}

/* Husks of a lost context have no sources; their stage sources are released at shutdown all the same (LeakSanitizer checks it). */
static void test_husks_have_no_sources(void) {
    const nt_program_t prog = program("lost vertex", "lost fragment");
    nt_gfx_fake_set_context_lost(true);
    const nt_gfx_capture_view_t view = one_frame_run(s_payload, sizeof(s_payload));
    TEST_ASSERT_TRUE(view.series != 0);
    TEST_ASSERT_EQUAL_UINT32(0, view.payload_bytes);
    const nt_gfx_event_t *d[2];
    TEST_ASSERT_EQUAL_UINT32(1, program_definitions(&view, prog, d, 2));
    TEST_ASSERT_EQUAL_UINT32(0, d[0]->data.program.slot);
    assert_no_sources(d[0]);
}
// #endregion

/* The contract for untrusted text: any cut or damaged byte parses without asserting, and whatever is kept formats. */
/* Whatever damaged text is accepted formats canonically, and that text parses back to the same records. */
static void assert_canonical(const nt_gfx_capture_parsed_t *r) {
    if (r->view.events == NULL) {
        return;
    }
    char *text = format_all(&r->view);
    nt_gfx_event_t again[NT_RECORD_COUNT];
    const nt_gfx_capture_parsed_t back = nt_gfx_capture_parse(text, strlen(text), again, NT_RECORD_COUNT, s_again, sizeof(s_again));
    TEST_ASSERT_NULL(back.error);
    TEST_ASSERT_EQUAL_UINT32(r->view.count, back.view.count);
    TEST_ASSERT_EQUAL_UINT32(r->view.string_bytes, back.view.string_bytes);
    TEST_ASSERT_EQUAL_MEMORY(r->view.strings, back.view.strings, back.view.string_bytes);
    if (back.view.count > 0) { /* Unity refuses an empty compare */
        TEST_ASSERT_EQUAL_MEMORY(r->view.events, again, (size_t)back.view.count * sizeof(*again));
    }
    free(text);
}

static void test_damaged_text_never_asserts(void) {
    const size_t len = strlen(k_expected);
    char *text = (char *)malloc(len + 1U);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_event_t ev[NT_RECORD_COUNT];
    static const char k_bytes[] = {'0', '9', '@', ' ', '"', '\\', 'x', '\n', 'A', '-', '[', ',', '=', '.'};
    for (size_t cut = 0; cut <= len; cut++) {
        const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(k_expected, cut, ev, NT_RECORD_COUNT, s_parsed, sizeof(s_parsed));
        assert_canonical(&r);
    }
    for (size_t at = 0; at < len; at++) {
        for (size_t b = 0; b < sizeof(k_bytes); b++) {
            memcpy(text, k_expected, len + 1U);
            text[at] = k_bytes[b];
            const nt_gfx_capture_parsed_t r = nt_gfx_capture_parse(text, len, ev, NT_RECORD_COUNT, s_parsed, sizeof(s_parsed));
            assert_canonical(&r);
        }
    }
    free(text);
}
#endif

int main(void) {
    UNITY_BEGIN();
#if NT_GFX_CAPTURE_ENABLED
    RUN_TEST(test_every_data_arm_prints_by_name);
    RUN_TEST(test_size_and_truncation);
    RUN_TEST(test_every_operation_has_a_name);
    RUN_TEST(test_deep_markers_cap_the_indent);
    RUN_TEST(test_a_recorded_frame_prints_one_line_per_record);
    RUN_TEST(test_text_round_trips);
    RUN_TEST(test_hash_fields_print_registered_names);
    RUN_TEST(test_a_dropped_record_keeps_no_name);
    RUN_TEST(test_a_recorded_frame_round_trips);
    RUN_TEST(test_extremes_round_trip);
    RUN_TEST(test_every_arm_round_trips);
    RUN_TEST(test_every_shape_round_trips);
    RUN_TEST(test_writers_fill_their_fields);
    RUN_TEST(test_documents_parse_back_to_back);
    RUN_TEST(test_bad_text_reports_where_and_keeps_a_prefix);
    RUN_TEST(test_strings_past_the_array_keep_a_prefix);
    RUN_TEST(test_a_saved_web_file_round_trips);
    RUN_TEST(test_a_run_writes_each_source_once);
    RUN_TEST(test_a_full_payload_leaves_a_program_without_sources);
    RUN_TEST(test_storage_alignment_and_size);
    RUN_TEST(test_a_run_absorbs_trace_requests);
    RUN_TEST(test_a_request_asks_for_the_next_frame);
    RUN_TEST(test_the_window_reads_at_its_size);
    RUN_TEST(test_a_window_pass_end_reads_color_then_depth);
    RUN_TEST(test_frame_storage_without_a_buffer_records_nothing);
    RUN_TEST(test_sources_follow_the_recording_frame);
    RUN_TEST(test_dropped_definitions_write_no_payload);
    RUN_TEST(test_a_run_begins_and_ends_once);
    RUN_TEST(test_runs_restart_in_the_same_storage);
    RUN_TEST(test_programs_remade_after_a_loss_reuse_their_bytes);
    RUN_TEST(test_husks_have_no_sources);
    RUN_TEST(test_damaged_text_never_asserts);
#endif
    return UNITY_END();
}
