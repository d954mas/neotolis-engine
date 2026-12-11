#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fi_model.h"
#include "fi_query.h"
#include "fs/nt_fs.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_capture_text.h"
#include "hash/nt_hash.h"
#include "test_helpers/nt_gfx_fake.h"
#include "unity.h"

static fi_file_t s_file;
static nt_pipeline_t s_pipeline;
static nt_vertex_input_t s_vi;
static nt_buffer_t s_vbo;

void setUp(void) {
    nt_gfx_desc_t desc = nt_gfx_desc_defaults();
    desc.capture_capacity = 512;
    desc.capture_string_capacity = 16384;
    desc.frame_capacity[NT_GFX_FRAME_VERTEX] = 4096;
    desc.frame_capacity[NT_GFX_FRAME_UNIFORM] = 4096;
    nt_gfx_init(&desc);
    static const float verts[36] = {0};
    static const uint16_t indices[12] = {0};
    s_vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .data = verts, .size = sizeof(verts)});
    nt_buffer_t ibo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_INDEX, .usage = NT_USAGE_IMMUTABLE, .data = indices, .size = sizeof(indices), .index_type = NT_INDEX_UINT16});
    s_vi = nt_gfx_make_vertex_input(
        &(nt_vertex_input_desc_t){.layout = {.attr_count = 1, .stride = 12, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3}}}, .vertex_buffer = s_vbo, .index_buffer = ibo});
    s_pipeline = nt_gfx_make_pipeline(&(nt_pipeline_desc_t){.program = nt_gfx_fake_make_program(NULL, 0)});
    nt_gfx_begin_frame(0, 0);
}

static void reset_compare_bodies(void);

void tearDown(void) {
    reset_compare_bodies();
    fi_file_close(&s_file);
    nt_gfx_shutdown();
    nt_gfx_fake_reset();
}

// #region helpers
/* Records one frame of body and returns its capture text (malloc'd). */
static char *record(void (*body)(void), size_t *len) {
    nt_gfx_capture_request();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    body();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_NOT_NULL(view.events);
    *len = nt_gfx_capture_format(&view, NULL, 0);
    char *text = (char *)malloc(*len + 1);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_capture_format(&view, text, *len + 1);
    return text;
}

static const fi_frame_t *load(fi_file_t *file, char *text, size_t len) {
    fi_file_load(file, "test", text, len);
    TEST_ASSERT_EQUAL_UINT32(1, file->frame_count);
    TEST_ASSERT_NULL_MESSAGE(file->frames[0].error, file->frames[0].error);
    return &file->frames[0];
}

/* Formats hand-made records into capture text and loads it into file. */
static const fi_frame_t *load_events(fi_file_t *file, const nt_gfx_event_t *ev, uint32_t count, const nt_gfx_counters_t *counters) {
    nt_gfx_capture_view_t view = {.events = ev, .count = count};
    if (counters != NULL) {
        view.counters = *counters;
    }
    const size_t len = nt_gfx_capture_format(&view, NULL, 0);
    char *text = (char *)malloc(len + 1);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_capture_format(&view, text, len + 1);
    return load(file, text, len);
}

/* Every counter equals its recount from the records. */
static void assert_counters_match(const fi_frame_t *fr) {
    fi_counter_row_t rows[FI_COUNTER_ROWS];
    const uint32_t n = fi_counter_rows(fr, rows);
    TEST_ASSERT_GREATER_THAN_UINT32(0, n);
    for (uint32_t k = 0; k < n; k++) {
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(rows[k].counter, rows[k].recount, rows[k].name);
    }
}

static const fi_frame_t *capture(void (*body)(void)) {
    size_t len = 0;
    char *text = record(body, &len);
    return load(&s_file, text, len);
}

/* The nth (0-based) top-level or nested OP record of an operation. */
static uint32_t find_op(const fi_frame_t *fr, nt_gfx_operation_t op, uint32_t nth) {
    for (uint32_t i = 0; i < fr->view.count; i++) {
        if (fr->view.events[i].kind == NT_GFX_EVENT_OP && fr->view.events[i].operation == op && nth-- == 0) {
            return i;
        }
    }
    TEST_FAIL_MESSAGE("operation not recorded");
    return FI_NONE;
}

static uint32_t find_kind(const fi_frame_t *fr, nt_gfx_event_kind_t kind, uint32_t nth) {
    for (uint32_t i = 0; i < fr->view.count; i++) {
        if (fr->view.events[i].kind == kind && nth-- == 0) {
            return i;
        }
    }
    TEST_FAIL_MESSAGE("record kind not recorded");
    return FI_NONE;
}

static void draw_setup(void) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_pipeline(s_pipeline);
    nt_gfx_bind_vertex_input(s_vi);
}
// #endregion

// #region tree
static void tree_body(void) {
    NT_GFX_MARKER_PUSH("scene");
    NT_GFX_NOTE("mesh", NT_NOTE_U32("material", 1));
    nt_gfx_update_buffer(s_vbo, 0, (const float[3]){0}, 12);
    draw_setup();
    static const float block[4] = {1, 2, 3, 4};
    nt_gfx_bind_uniform_block(4, block, sizeof(block));
    nt_gfx_draw(0, 3);
    NT_GFX_NOTE("sprite", NT_NOTE_STR("drop", "page not ready"));
    nt_gfx_end_pass();
    NT_GFX_MARKER_POP();
}

/* A note covers the operations after it up to the next note or marker; a drop note stands alone. */
static void test_notes_cover_the_operations_after_them(void) {
    const fi_frame_t *fr = capture(tree_body);
    const uint32_t marker = find_kind(fr, NT_GFX_EVENT_MARKER_PUSH, 0);
    const uint32_t mesh = find_kind(fr, NT_GFX_EVENT_NOTE, 0);
    const uint32_t sprite = find_kind(fr, NT_GFX_EVENT_NOTE, 1);
    TEST_ASSERT_EQUAL_UINT32(marker, fr->parent[mesh]);
    TEST_ASSERT_EQUAL_UINT32(marker, fr->parent[sprite]);
    TEST_ASSERT_EQUAL_UINT32(mesh, fr->parent[find_kind(fr, NT_GFX_EVENT_NOTE_FIELD, 0)]);
    TEST_ASSERT_EQUAL_UINT32(mesh, fr->parent[find_op(fr, NT_GFX_OP_BUFFER_UPLOAD, 0)]);
    TEST_ASSERT_EQUAL_UINT32(mesh, fr->parent[find_op(fr, NT_GFX_OP_DRAW, 0)]);
    TEST_ASSERT_EQUAL_UINT32(sprite, fr->parent[find_op(fr, NT_GFX_OP_END_PASS, 0)]);
    TEST_ASSERT_EQUAL_STRING("scene > mesh", fr->group_key[fr->group[find_op(fr, NT_GFX_OP_DRAW, 0)]]);
    TEST_ASSERT_EQUAL_UINT64(1, fi_cell(fr, (fi_query_t){.kind = FI_Q_DROP}).n);
    TEST_ASSERT_EQUAL_UINT64(1, fi_cell(fr, (fi_query_t){.kind = FI_Q_GROUP, .a = fr->group[sprite], .b = FI_METRIC_DROPS}).n);
}

static void same_label_body(void) {
    NT_GFX_MARKER_PUSH("ui");
    NT_GFX_MARKER_POP();
    NT_GFX_NOTE("ui", NT_NOTE_U32("n", 1));
}

/* A marker and a note of one label are two groups, and their keys tell them apart. */
static void test_a_marker_and_a_note_of_one_label_differ(void) {
    const fi_frame_t *fr = capture(same_label_body);
    const uint32_t marker = fr->group[find_kind(fr, NT_GFX_EVENT_MARKER_PUSH, 0)];
    const uint32_t note = fr->group[find_kind(fr, NT_GFX_EVENT_NOTE, 0)];
    TEST_ASSERT_NOT_EQUAL_UINT32(marker, note);
    TEST_ASSERT_EQUAL_STRING("ui", fr->group_key[marker]);
    TEST_ASSERT_EQUAL_STRING("> ui", fr->group_key[note]);
    TEST_ASSERT_EQUAL_UINT32(note, fi_group_in(fr, fr, note));
    TEST_ASSERT_EQUAL_UINT32(marker, fi_group_in(fr, fr, marker));
}

static void control_label_body(void) { NT_GFX_NOTE("a\nb", NT_NOTE_U32("n", 1)); }

/* A label's line break shows as \x0a: a group key is one line wherever it is printed. */
static void test_a_group_key_is_one_line(void) {
    const fi_frame_t *fr = capture(control_label_body);
    TEST_ASSERT_EQUAL_STRING("> a\\x0ab", fr->group_key[fr->group[find_kind(fr, NT_GFX_EVENT_NOTE, 0)]]);
}

/* The snapshot opens begin_frame; the frame storage upload of the uniform block belongs to end_frame. */
static void test_phases_follow_the_frame(void) {
    const fi_frame_t *fr = capture(tree_body);
    TEST_ASSERT_EQUAL_UINT32(FI_NODE_BASE + FI_NODE_SNAPSHOT, fr->parent[0]);
    const uint32_t storage = find_op(fr, NT_GFX_OP_BUFFER_UPLOAD, 1);
    TEST_ASSERT_TRUE(storage >= fr->view.execute_begin && storage < fr->view.execute_end);
    TEST_ASSERT_EQUAL_UINT32(FI_NODE_BASE + FI_NODE_END_FRAME, fr->parent[storage]);
    TEST_ASSERT_EQUAL_UINT32(0, fr->group[storage]);
    TEST_ASSERT_EQUAL_UINT64(1, fi_cell(fr, (fi_query_t){.kind = FI_Q_FRAME_STORE}).n);
    TEST_ASSERT_EQUAL_UINT64(16, fi_cell(fr, (fi_query_t){.kind = FI_Q_FRAME_STORE}).sum);
}

/* A program that finished linking in begin_frame is a finished link, not inherited state. */
static void test_a_finished_link_is_not_the_snapshot(void) {
    nt_gfx_event_t ev[4];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_DEFINITION;
    ev[0].operation = NT_GFX_OP_CREATE;
    ev[0].object_kind = NT_GFX_OBJECT_PROGRAM;
    ev[0].object = 0x10001;
    ev[0].data.program.slot = 1;
    ev[1].kind = NT_GFX_EVENT_BACKEND;
    ev[1].operation = NT_GFX_OP_STATE;
    ev[1].detail = NT_GFX_GL_glGetProgramiv;
    ev[2] = ev[0];
    ev[2].object = 0x10002;
    ev[2].data.program.slot = 2;
    ev[3].kind = NT_GFX_EVENT_OP;
    ev[3].operation = NT_GFX_OP_VIEWPORT;
    ev[3].result = NT_GFX_RESULT_ACCEPTED;
    nt_gfx_counters_t counters = {0};
    counters.gl[NT_GFX_GL_glGetProgramiv] = 1;
    counters.accepted[NT_GFX_OP_VIEWPORT] = 1;
    const fi_frame_t *fr = load_events(&s_file, ev, 4, &counters);
    TEST_ASSERT_EQUAL_UINT32(FI_NODE_BASE + FI_NODE_SNAPSHOT, fr->parent[0]);
    TEST_ASSERT_EQUAL_UINT32(FI_NODE_BASE + FI_NODE_PROGRAM_LINKS, fr->parent[1]);
    TEST_ASSERT_EQUAL_UINT32(FI_NODE_BASE + FI_NODE_PROGRAM_LINKS, fr->parent[2]);
    TEST_ASSERT_EQUAL_UINT64(1, fi_cell(fr, (fi_query_t){.kind = FI_Q_RESOURCE, .a = NT_GFX_OBJECT_PROGRAM, .b = FI_RES_LIVE}).n);
}

/* A restored context remakes the frame storage buffers inside begin_frame; the game's buffers come after. */
static void test_a_context_restore_belongs_to_begin_frame(void) {
    nt_gfx_event_t ev[3 + (2 * NT_GFX_FRAME_STREAM_COUNT)];
    memset(ev, 0, sizeof(ev));
    uint32_t n = 0;
    ev[n].kind = NT_GFX_EVENT_OP;
    ev[n].operation = NT_GFX_OP_CONTEXT;
    ev[n++].result = NT_GFX_RESULT_ACCEPTED;
    for (uint32_t k = 0; k < NT_GFX_FRAME_STREAM_COUNT; k++) {
        for (uint32_t op = 0; op < 2; op++) {
            ev[n].kind = NT_GFX_EVENT_OP;
            ev[n].operation = op == 0 ? NT_GFX_OP_DESTROY : NT_GFX_OP_CREATE;
            ev[n].object_kind = NT_GFX_OBJECT_BUFFER;
            ev[n].object = 0x10001 + k;
            ev[n++].result = NT_GFX_RESULT_ACCEPTED;
        }
    }
    ev[n] = ev[n - 1];
    ev[n++].object = 0x20001; /* the game's own buffer */
    nt_gfx_counters_t counters = {0};
    counters.accepted[NT_GFX_OP_CONTEXT] = 1;
    counters.accepted[NT_GFX_OP_DESTROY] = NT_GFX_FRAME_STREAM_COUNT;
    counters.accepted[NT_GFX_OP_CREATE] = NT_GFX_FRAME_STREAM_COUNT + 1;
    const fi_frame_t *fr = load_events(&s_file, ev, n, &counters);
    for (uint32_t i = 0; i + 1U < n; i++) {
        TEST_ASSERT_EQUAL_UINT32(FI_NODE_BASE + FI_NODE_BEGIN_FRAME, fr->parent[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(FI_NODE_BASE + FI_NODE_CALLS, fr->parent[n - 1U]);
}

/* Rows hold every record once, each after its parent and one level deeper. */
static void test_rows_are_a_preorder_of_the_tree(void) {
    const fi_frame_t *fr = capture(tree_body);
    uint32_t *at = (uint32_t *)malloc(sizeof(uint32_t) * (fr->view.count + FI_NODE_COUNT));
    TEST_ASSERT_NOT_NULL(at);
    memset(at, 0xFF, sizeof(uint32_t) * (fr->view.count + FI_NODE_COUNT));
    for (uint32_t r = 0; r < fr->row_count; r++) {
        const uint32_t id = fr->row[r] >= FI_NODE_BASE ? fr->view.count + (fr->row[r] - FI_NODE_BASE) : fr->row[r];
        TEST_ASSERT_EQUAL_UINT32(FI_NONE, at[id]);
        at[id] = r;
    }
    for (uint32_t i = 0; i < fr->view.count; i++) {
        TEST_ASSERT_NOT_EQUAL_UINT32(FI_NONE, at[i]);
        const uint32_t p = fr->parent[i] >= FI_NODE_BASE ? fr->view.count + (fr->parent[i] - FI_NODE_BASE) : fr->parent[i];
        TEST_ASSERT_LESS_THAN_UINT32(at[i], at[p]);
        TEST_ASSERT_EQUAL_UINT16(fr->depth[at[p]] + 1U, fr->depth[at[i]]);
    }
    free(at);
}
// #endregion

// #region merge check
static void merge_body(void) {
    draw_setup();
    nt_gfx_draw(0, 3);               /* opens a chain */
    nt_gfx_draw(3, 3);               /* merges */
    nt_gfx_draw(9, 3);               /* RANGE */
    nt_gfx_draw_indexed(0, 3, 3);    /* FUNCTION */
    nt_gfx_draw_instanced(0, 3, 2);  /* records a command, never merges */
    nt_gfx_draw(0, 3);               /* INSTANCED */
    nt_gfx_set_viewport(0, 0, 4, 4); /* records a command */
    nt_gfx_draw(3, 3);               /* COMMAND */
    nt_gfx_update_buffer(s_vbo, 0, (const float[3]){0}, 12);
    nt_gfx_draw(6, 3); /* immediate work between keeps the merge */
    static const float block[4] = {0};
    nt_gfx_bind_uniform_block(5, block, sizeof(block)); /* COMMAND */
    nt_gfx_draw(9, 3);
    nt_gfx_unbind_uniform_block(5); /* a logical unbind records nothing */
    nt_gfx_draw(12, 3);             /* merges */
    nt_gfx_end_pass();
}

static void test_merge_rule_matches_the_frontend(void) {
    const fi_frame_t *fr = capture(merge_body);
    TEST_ASSERT_EQUAL_UINT32(FI_NONE, fr->merge_mismatch);
    const uint8_t expected[] = {FI_BREAK_COMMAND, FI_BREAK_NONE, FI_BREAK_RANGE, FI_BREAK_INSTANCED, FI_BREAK_COMMAND, FI_BREAK_NONE, FI_BREAK_COMMAND, FI_BREAK_NONE};
    for (uint32_t k = 0; k < sizeof(expected); k++) {
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(expected[k], fr->brk[find_op(fr, NT_GFX_OP_DRAW, k)], "draw break");
    }
    TEST_ASSERT_EQUAL_UINT8(FI_BREAK_FUNCTION, fr->brk[find_op(fr, NT_GFX_OP_DRAW_INDEXED, 0)]);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_VIEWPORT, 0), fr->cause[find_op(fr, NT_GFX_OP_DRAW, 4)]);
    TEST_ASSERT_EQUAL_UINT64(3, fi_cell(fr, (fi_query_t){.kind = FI_Q_MERGED}).n);
    TEST_ASSERT_EQUAL_UINT64(3, fi_cell(fr, (fi_query_t){.kind = FI_Q_BREAK, .a = FI_BREAK_COMMAND}).n);
    /* The frame row's tally and a range over every row give the summary's numbers. */
    const fi_tally_t all = fi_tally(fr, FI_NODE_BASE + FI_NODE_FRAME);
    TEST_ASSERT_EQUAL_UINT32(fr->summary.vertices.n, all.draws);
    TEST_ASSERT_EQUAL_UINT32(fr->summary.merged.n, all.merged);
    TEST_ASSERT_EQUAL_UINT32(fr->summary.draw_calls.n, all.gl_draws);
    uint64_t by_group = 0; /* every GL draw call belongs to one group */
    for (uint32_t g = 0; g < fr->group_count; g++) {
        by_group += fi_cell(fr, (fi_query_t){.kind = FI_Q_GROUP, .a = g, .b = FI_METRIC_DRAW_CALLS}).n;
    }
    TEST_ASSERT_EQUAL_UINT64(fr->summary.draw_calls.n, by_group);
    fi_summary_t range;
    TEST_ASSERT_EQUAL_UINT32(fr->view.count, fi_range(fr, 0, fr->row_count - 1U, &range));
    TEST_ASSERT_EQUAL_UINT64(fr->summary.vertices.sum, range.vertices.sum);
    TEST_ASSERT_EQUAL_UINT64(fr->summary.draw_calls.n, range.draw_calls.n);
}

/* A merge the rule does not predict marks the frame. */
static void test_a_wrong_merge_marks_the_frame(void) {
    size_t len = 0;
    char *text = record(merge_body, &len);
    /* The draw that breaks on its range claims to join the first chain. */
    const char *joined = strstr(text, "result=CACHE joined=@");
    char *range = strstr(text, "result=ACCEPTED first=9 ");
    TEST_ASSERT_NOT_NULL(joined);
    TEST_ASSERT_NOT_NULL(range);
    char head[16] = {0};
    const char *ref = joined + strlen("result=CACHE joined=");
    for (size_t k = 0; k + 1 < sizeof(head) && ref[k] != ' ' && ref[k] != '\n'; k++) {
        head[k] = ref[k];
    }
    char *planted = (char *)malloc(len + 32);
    TEST_ASSERT_NOT_NULL(planted);
    const size_t before = (size_t)(range - text);
    const size_t old = strlen("result=ACCEPTED");
    const int added = snprintf(planted + before, 32, "result=CACHE joined=%s", head);
    memcpy(planted, text, before);
    memcpy(planted + before + added, range + old, len - before - old);
    len = len - old + (size_t)added;
    free(text);
    fi_file_load(&s_file, "test", planted, len);
    TEST_ASSERT_NULL(s_file.frames[0].error);
    const fi_frame_t *fr = &s_file.frames[0];
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_DRAW, 2), fr->merge_mismatch);
}
// #endregion

// #region summary
/* Every summary number equals the records its query selects, so a click shows exactly what was counted. */
static void test_each_number_counts_the_records_its_query_selects(void) {
    const fi_frame_t *fr = capture(merge_body);
    const fi_query_t queries[] = {
        {.kind = FI_Q_OP, .a = NT_GFX_OP_DRAW, .b = NT_GFX_RESULT_CACHE},
        {.kind = FI_Q_OP, .a = NT_GFX_OP_DRAW, .b = NT_GFX_RESULT_ACCEPTED},
        {.kind = FI_Q_OP_ANY, .a = NT_GFX_OP_DRAW},
        {.kind = FI_Q_MERGED},
        {.kind = FI_Q_VERTICES},
        {.kind = FI_Q_INSTANCES},
        {.kind = FI_Q_BREAK, .a = FI_BREAK_RANGE},
        {.kind = FI_Q_RESOURCE, .a = NT_GFX_OBJECT_BUFFER, .b = FI_RES_LIVE},
    };
    for (uint32_t k = 0; k < sizeof(queries) / sizeof(queries[0]); k++) {
        uint64_t matched = 0;
        for (uint32_t i = 0; i < fr->view.count; i++) {
            matched += fi_matches(fr, i, queries[k]);
        }
        TEST_ASSERT_GREATER_THAN_UINT64(0, matched);
        TEST_ASSERT_EQUAL_UINT64(matched, fi_cell(fr, queries[k]).n);
    }
    TEST_ASSERT_EQUAL_UINT64(2, fi_cell(fr, (fi_query_t){.kind = FI_Q_INSTANCES}).sum);
}

/* Counters rebuilt from the records equal the recorded ones. */
static void test_recount_equals_the_counters(void) {
    const fi_frame_t *fr = capture(merge_body);
    assert_counters_match(fr);
    TEST_ASSERT_GREATER_THAN_UINT64(0, fr->summary.vertices.sum);
    TEST_ASSERT_GREATER_THAN_UINT64(0, fr->summary.indices.sum);
}

/* Uploads count issued calls with payload by call; a texture definition is sized by its levels and layers. */
static void test_uploads_and_resource_bytes(void) {
    nt_gfx_event_t ev[3];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_DEFINITION;
    ev[0].operation = NT_GFX_OP_CREATE;
    ev[0].object_kind = NT_GFX_OBJECT_TEXTURE;
    ev[0].object = 0x10001;
    ev[0].data.texture.slot = 1;
    ev[0].data.texture.width = 4;
    ev[0].data.texture.height = 4;
    ev[0].data.texture.format = NT_TEXTURE_FORMAT_RGBA8;
    ev[0].data.texture.levels = 3;
    ev[1].kind = NT_GFX_EVENT_OP;
    ev[1].operation = NT_GFX_OP_BUFFER_UPLOAD;
    ev[1].object_kind = NT_GFX_OBJECT_BUFFER;
    ev[1].result = NT_GFX_RESULT_ACCEPTED;
    ev[2].kind = NT_GFX_EVENT_BACKEND;
    ev[2].operation = NT_GFX_OP_STATE;
    ev[2].detail = NT_GFX_GL_glBufferSubData;
    ev[2].link = 2;
    ev[2].data.backend.bytes = 64;
    ev[1].object = 0x20001;
    nt_gfx_counters_t counters = {0};
    counters.accepted[NT_GFX_OP_BUFFER_UPLOAD] = 1;
    counters.gl[NT_GFX_GL_glBufferSubData] = 1;
    counters.buffer_upload_calls = 1;
    counters.buffer_upload_bytes = 64;
    const fi_frame_t *fr = load_events(&s_file, ev, 3, &counters);
    TEST_ASSERT_EQUAL_UINT64((4 * 4 + 2 * 2 + 1) * 4, fi_cell(fr, (fi_query_t){.kind = FI_Q_RESOURCE, .a = NT_GFX_OBJECT_TEXTURE, .b = FI_RES_LIVE}).sum);
    TEST_ASSERT_EQUAL_UINT64(64, fi_cell(fr, (fi_query_t){.kind = FI_Q_UPLOAD, .a = 0}).sum);
    TEST_ASSERT_EQUAL_UINT64(1, fi_cell(fr, (fi_query_t){.kind = FI_Q_OP_CALLS, .a = NT_GFX_OP_BUFFER_UPLOAD}).n);
    assert_counters_match(fr);
    TEST_ASSERT_EQUAL_UINT32(1, fr->buffer_upload_count);
    TEST_ASSERT_EQUAL_UINT32(0x20001, fr->buffer_upload[0].object);
    TEST_ASSERT_EQUAL_UINT64(64, fr->buffer_upload[0].bytes);
    TEST_ASSERT_EQUAL_UINT32(1, fi_alias(fr, NT_GFX_OBJECT_BUFFER, 0x20001).ordinal);

    ev[0].data.texture.layers = 2;
    fi_file_close(&s_file);
    fr = load_events(&s_file, ev, 3, &counters);
    TEST_ASSERT_EQUAL_UINT64((4 * 4 + 2 * 2 + 1) * 4 * 2, fi_cell(fr, (fi_query_t){.kind = FI_Q_RESOURCE, .a = NT_GFX_OBJECT_TEXTURE, .b = FI_RES_LIVE}).sum);
}

/* Only the four draw functions count as GL draw calls: glDrawBuffers selects attachments. */
static void test_draw_buffers_is_not_a_draw_call(void) {
    nt_gfx_event_t ev[2];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_BACKEND;
    ev[0].operation = NT_GFX_OP_STATE;
    ev[0].detail = NT_GFX_GL_glDrawBuffers;
    ev[1] = ev[0];
    ev[1].detail = NT_GFX_GL_glDrawArrays;
    const fi_frame_t *fr = load_events(&s_file, ev, 2, NULL);
    TEST_ASSERT_EQUAL_UINT64(1, fi_cell(fr, (fi_query_t){.kind = FI_Q_DRAW_CALL}).n);
}
/* A replay frame's read calls count in gl[], never in the game's group calls. */
static void test_content_calls_stay_out_of_groups(void) {
    nt_gfx_event_t ev[4];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_OP;
    ev[0].operation = NT_GFX_OP_CONTENT;
    ev[0].object_kind = NT_GFX_OBJECT_BUFFER;
    ev[0].result = NT_GFX_RESULT_ACCEPTED;
    ev[0].data.content.status = NT_GFX_CONTENT_CAPTURED;
    ev[1].kind = NT_GFX_EVENT_BACKEND;
    ev[1].operation = NT_GFX_OP_CONTENT;
    ev[1].detail = NT_GFX_GL_glGetBufferSubData;
    ev[1].link = 1;
    ev[2].kind = NT_GFX_EVENT_OP;
    ev[2].operation = NT_GFX_OP_VIEWPORT;
    ev[2].result = NT_GFX_RESULT_ACCEPTED;
    ev[3] = ev[1];
    ev[3].operation = NT_GFX_OP_VIEWPORT;
    ev[3].detail = NT_GFX_GL_glViewport;
    ev[3].link = 3;
    const fi_frame_t *fr = load_events(&s_file, ev, 4, NULL);
    TEST_ASSERT_EQUAL_UINT64(2, fi_cell(fr, (fi_query_t){.kind = FI_Q_GL_ANY}).n);
    TEST_ASSERT_EQUAL_UINT32(fr->group[1], fr->group[3]);
    TEST_ASSERT_EQUAL_UINT64(1, fi_cell(fr, (fi_query_t){.kind = FI_Q_GROUP, .a = fr->group[3], .b = FI_METRIC_CALLS}).n);
}

/* Real captures (web clears; a native skeletal_showcase frame with merged draws): every frame's counters
 * rebuild from its records and its merges follow the rule. */
static void test_real_captures_recount(void) {
    const char *const paths[] = {NT_CAPTURE_FIXTURE, NT_NATIVE_FIXTURE};
    for (uint32_t p = 0; p < 2; p++) {
        TEST_ASSERT_EQUAL(NT_OK, nt_fs_init());
        const bool opened = fi_file_open(&s_file, paths[p]);
        nt_fs_shutdown();
        TEST_ASSERT_TRUE(opened);
        for (uint32_t f = 0; f < s_file.frame_count; f++) {
            const fi_frame_t *fr = &s_file.frames[f];
            TEST_ASSERT_NULL(fr->error);
            TEST_ASSERT_EQUAL_UINT32(FI_NONE, fr->merge_mismatch);
            assert_counters_match(fr);
            TEST_ASSERT_GREATER_THAN_UINT64(0, fi_cell(fr, (fi_query_t){.kind = FI_Q_GL_CALL, .a = NT_GFX_GL_glClear}).n);
        }
        fi_file_close(&s_file);
    }
    TEST_ASSERT_EQUAL(NT_OK, nt_fs_init());
    TEST_ASSERT_TRUE(fi_file_open(&s_file, NT_NATIVE_FIXTURE));
    nt_fs_shutdown();
    TEST_ASSERT_GREATER_THAN_UINT64(0, fi_cell(&s_file.frames[0], (fi_query_t){.kind = FI_Q_MERGED}).n);
}
// #endregion

// #region state folds
static void request_body(void) {
    draw_setup();
    nt_gfx_bind_pipeline(s_pipeline); /* CACHE: already bound */
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_set_scissor_enabled(true);
    nt_gfx_set_viewport(0, 0, 4, 4);
    nt_gfx_bind_pipeline((nt_pipeline_t){.id = 0x00FF00FFU}); /* invalid: the unbind */
    nt_gfx_end_pass();
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_depth = 1.0F});
    nt_gfx_bind_vertex_input(s_vi);
    nt_gfx_end_pass();
}

static void texture_set_body(void) {
    draw_setup();
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_set_scissor(5, 6, 7, 8);
    nt_gfx_set_scissor(1, 2, 3, 4);
    nt_gfx_end_pass();
}

/* Two scissor requests with one value are the same setting, another value is not; an inherited and a
 * requested value compare by value. */
static void test_settings_compare_by_value(void) {
    const fi_frame_t *fr = capture(texture_set_body);
    const uint32_t a = find_op(fr, NT_GFX_OP_SCISSOR, 0);
    const uint32_t b = find_op(fr, NT_GFX_OP_SCISSOR, 1);
    const uint32_t c = find_op(fr, NT_GFX_OP_SCISSOR, 2);
    TEST_ASSERT_TRUE(fi_same_setting(fr, a, c));
    TEST_ASSERT_FALSE(fi_same_setting(fr, a, b));
    TEST_ASSERT_FALSE(fi_same_setting(fr, a, FI_NONE));
}

/* A texture set compares by the textures in its ARGUMENT records, not by its count. */
static void test_texture_sets_compare_by_textures(void) {
    nt_gfx_event_t ev[4];
    memset(ev, 0, sizeof(ev));
    for (uint32_t k = 0; k < 4; k += 2) {
        ev[k].kind = NT_GFX_EVENT_OP;
        ev[k].operation = NT_GFX_OP_TEXTURE_SET;
        ev[k].object_kind = NT_GFX_OBJECT_PIPELINE;
        ev[k].object = 0x10001;
        ev[k].result = NT_GFX_RESULT_ACCEPTED;
        ev[k].data.texture_set.count = 1;
        ev[k + 1].kind = NT_GFX_EVENT_ARGUMENT;
        ev[k + 1].operation = NT_GFX_OP_TEXTURE_SET;
        ev[k + 1].object_kind = NT_GFX_OBJECT_TEXTURE;
        ev[k + 1].object = 0x20001 + k;
        ev[k + 1].link = k + 1U;
    }
    nt_gfx_counters_t counters = {0};
    counters.accepted[NT_GFX_OP_TEXTURE_SET] = 2;
    const fi_frame_t *fr = load_events(&s_file, ev, 4, &counters);
    TEST_ASSERT_FALSE(fi_same_setting(fr, 0, 2));
}

/* PASS resets the pass bindings, an invalid pipeline unbinds, the scissor rectangle carries over passes, and every
 * pass ends with scissor off. */
static void test_request_state_follows_the_frontend_rules(void) {
    const fi_frame_t *fr = capture(request_body);
    fi_request_state_t st;
    const uint32_t viewport = find_op(fr, NT_GFX_OP_VIEWPORT, 0);
    TEST_ASSERT_EQUAL_UINT8(NT_GFX_RESULT_CACHE, fr->view.events[find_op(fr, NT_GFX_OP_PIPELINE, 1)].result);
    fi_request_state(fr, viewport, &st);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_PIPELINE, 0), st.pipeline);
    TEST_ASSERT_EQUAL_UINT32(viewport, st.viewport);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_SCISSOR, 0), st.scissor);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_SCISSOR_ENABLE, 0), st.scissor_enable);
    fi_request_state(fr, find_op(fr, NT_GFX_OP_PIPELINE, 2), &st);
    TEST_ASSERT_EQUAL_UINT32(FI_NONE, st.pipeline);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_VERTEX_INPUT, 0), st.vertex_input);
    fi_request_state(fr, find_op(fr, NT_GFX_OP_VERTEX_INPUT, 1), &st);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_PASS, 1), st.pass);
    TEST_ASSERT_EQUAL_UINT32(FI_NONE, st.viewport);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_VERTEX_INPUT, 1), st.vertex_input);
    TEST_ASSERT_EQUAL_UINT32(find_op(fr, NT_GFX_OP_SCISSOR, 0), st.scissor);
    TEST_ASSERT_EQUAL_UINT32(FI_NONE, st.scissor_enable);
}

static const fi_gl_slot_t *gl_slot(const fi_gl_state_t *st, uint32_t call, uint32_t k0, uint32_t k1) {
    for (uint32_t k = 0; k < st->count; k++) {
        if (st->slot[k].call == call && st->slot[k].key[0] == k0 && st->slot[k].key[1] == k1) {
            return &st->slot[k];
        }
    }
    return NULL;
}

/* An inherited cache entry and a bind call of the same name leave the slot alike. */
static void test_gl_slots_compare_by_name(void) {
    nt_gfx_event_t ev[3];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_INITIAL;
    ev[0].operation = NT_GFX_OP_STATE;
    ev[0].detail = NT_GFX_INITIAL_BACKEND;
    ev[0].data.backend_state.program = 6;
    ev[0].data.backend_state.active_texture = 0x84C0;
    for (uint32_t k = 1; k < 3; k++) {
        ev[k].kind = NT_GFX_EVENT_BACKEND;
        ev[k].operation = NT_GFX_OP_STATE;
        ev[k].detail = NT_GFX_GL_glUseProgram;
        ev[k].arg_count = 1;
        ev[k].data.backend.args[0] = 5 + k; /* 6, then 7 */
    }
    nt_gfx_counters_t counters = {0};
    counters.gl[NT_GFX_GL_glUseProgram] = 2;
    const fi_frame_t *fr = load_events(&s_file, ev, 3, &counters);
    const fi_gl_slot_t slot = {.call = NT_GFX_GL_glUseProgram};
    TEST_ASSERT_TRUE(fi_gl_same(fr, &slot, 0, 1));
    TEST_ASSERT_FALSE(fi_gl_same(fr, &slot, 0, 2));
}

/* A texture bind lands on the active unit, inherited as a GL enum; a restored context starts over. */
static void test_gl_state_follows_issued_calls(void) {
    nt_gfx_event_t ev[6];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_INITIAL;
    ev[0].operation = NT_GFX_OP_STATE;
    ev[0].detail = NT_GFX_INITIAL_BACKEND;
    ev[0].data.backend_state.active_texture = 0x84C2; /* GL_TEXTURE2 */
    for (uint32_t k = 1; k < 6; k++) {
        ev[k].kind = NT_GFX_EVENT_BACKEND;
        ev[k].operation = NT_GFX_OP_STATE;
    }
    ev[1].detail = NT_GFX_GL_glBindTexture;
    ev[1].arg_count = 2;
    ev[1].data.backend.args[0] = 0x0DE1;
    ev[1].data.backend.args[1] = 5;
    ev[2].detail = NT_GFX_GL_glActiveTexture;
    ev[2].arg_count = 1;
    ev[2].data.backend.args[0] = 0x84C1;
    ev[3] = ev[1];
    ev[3].data.backend.args[1] = 7;
    ev[4].kind = NT_GFX_EVENT_OP;
    ev[4].operation = NT_GFX_OP_CONTEXT;
    ev[4].result = NT_GFX_RESULT_ACCEPTED;
    ev[5].detail = NT_GFX_GL_glUseProgram;
    ev[5].arg_count = 1;
    ev[5].data.backend.args[0] = 9;
    nt_gfx_counters_t counters = {0};
    counters.gl[NT_GFX_GL_glBindTexture] = 2;
    counters.gl[NT_GFX_GL_glActiveTexture] = 1;
    counters.gl[NT_GFX_GL_glUseProgram] = 1;
    counters.accepted[NT_GFX_OP_CONTEXT] = 1;
    const fi_frame_t *fr = load_events(&s_file, ev, 6, &counters);
    fi_gl_state_t st;
    fi_gl_state(fr, 3, &st);
    TEST_ASSERT_EQUAL_UINT32(1, gl_slot(&st, NT_GFX_GL_glBindTexture, 2, 0x0DE1)->record);
    TEST_ASSERT_EQUAL_UINT32(3, gl_slot(&st, NT_GFX_GL_glBindTexture, 1, 0x0DE1)->record);
    TEST_ASSERT_TRUE(gl_slot(&st, NT_GFX_GL_glUseProgram, 0, 0)->inherited);
    fi_gl_state(fr, 5, &st);
    TEST_ASSERT_EQUAL_UINT32(1, st.count);
    TEST_ASSERT_EQUAL_UINT32(5, gl_slot(&st, NT_GFX_GL_glUseProgram, 0, 0)->record);
}

/* A unit's inherited records file under their own targets, and the state text names the array one. */
static void test_gl_state_inherits_a_binding_per_texture_type(void) {
    nt_gfx_event_t ev[3];
    memset(ev, 0, sizeof(ev));
    ev[0].kind = NT_GFX_EVENT_INITIAL;
    ev[0].operation = NT_GFX_OP_STATE;
    ev[0].detail = NT_GFX_INITIAL_BACKEND;
    for (uint32_t k = 1; k < 3; k++) {
        ev[k].kind = NT_GFX_EVENT_INITIAL;
        ev[k].operation = NT_GFX_OP_TEXTURE;
        ev[k].data.texture_unit.unit = 2;
        ev[k].data.texture_unit.texture = 4 + k;
    }
    ev[2].data.texture_unit.texture_type = NT_TEXTURE_2D_ARRAY;
    const fi_frame_t *fr = load_events(&s_file, ev, 3, NULL);
    fi_gl_state_t st;
    fi_gl_state(fr, 2, &st);
    TEST_ASSERT_EQUAL_UINT32(1, gl_slot(&st, NT_GFX_GL_glBindTexture, 2, 0x0DE1)->record);
    TEST_ASSERT_EQUAL_UINT32(2, gl_slot(&st, NT_GFX_GL_glBindTexture, 2, 0x8C1A)->record);
    fi_session_t session = {.files = &s_file, .file_count = 1};
    fi_out_t out = {0};
    TEST_ASSERT_TRUE(fi_query(&session, "state end all", &out));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out.text, "texture unit 2 array"), out.text);
    free(out.text);
}
// #endregion

// #region compare
static bool s_split;     /* compare_body records a viewport between two draws that merge without it */
static uint32_t s_n = 3; /* compare_body's note field */
static bool s_page;      /* compare_body's note has a field `page` before n */

static void compare_body(void) {
    if (s_page) {
        NT_GFX_NOTE("sprite", NT_NOTE_U32("page", 2), NT_NOTE_U32("n", s_n));
    } else {
        NT_GFX_NOTE("sprite", NT_NOTE_U32("n", s_n));
    }
    draw_setup();
    nt_gfx_draw(0, 3);
    if (s_split) {
        nt_gfx_set_viewport(0, 0, 4, 4);
    }
    nt_gfx_draw(3, 3);
    nt_gfx_draw(6, 3);
    nt_gfx_end_pass();
}

/* The rows of the diff's only group with requests named `label`, as kind letters: = ~ - +. */
static void diff_letters(const fi_diff_t *d, const fi_frame_t *b, const char *label, char *out) {
    for (uint32_t g = 0; g < d->group_count; g++) {
        if (d->group[g].b != FI_NONE && strcmp(b->group_key[d->group[g].b], label) == 0) {
            for (uint32_t r = 0; r < d->group[g].count; r++) {
                out[r] = "=~-+"[d->row[d->group[g].first + r].kind];
            }
            out[d->group[g].count] = '\0';
            return;
        }
    }
    TEST_FAIL_MESSAGE("group not compared");
}

/* A frame against itself differs nowhere; a viewport recorded between two draws is only in B, and the draw
 * after it changes: it no longer merges, so it ends ACCEPTED and names the break. */
static void test_compare_aligns_requests_and_names_changes(void) {
    s_split = false;
    size_t len = 0;
    char *text = record(compare_body, &len);
    const fi_frame_t *a = load(&s_file, text, len);
    fi_diff_t d;
    fi_diff(a, a, &d);
    for (uint32_t r = 0; r < d.row_count; r++) {
        TEST_ASSERT_EQUAL_UINT8(FI_DIFF_SAME, d.row[r].kind);
    }
    for (uint32_t g = 0; g < d.group_count; g++) {
        TEST_ASSERT_EQUAL_UINT32(d.group[g].a, d.group[g].b);
        TEST_ASSERT_TRUE(d.group[g].aligned);
    }
    fi_diff_free(&d);

    s_split = true;
    fi_file_t split = {0};
    text = record(compare_body, &len);
    const fi_frame_t *b = load(&split, text, len);
    fi_diff(a, b, &d);
    char letters[64];
    diff_letters(&d, b, "> sprite", letters);
    TEST_ASSERT_EQUAL_STRING("=====+~==", letters); /* note, pass, pipeline, vertex input, draw, viewport, draw, draw, end pass */
    const uint32_t viewport = find_op(b, NT_GFX_OP_VIEWPORT, 0);
    const uint32_t moved = find_op(b, NT_GFX_OP_DRAW, 1);
    for (uint32_t r = 0; r < d.row_count; r++) {
        if (d.row[r].kind == FI_DIFF_ONLY_B) {
            TEST_ASSERT_EQUAL_UINT32(viewport, d.row[r].b);
        }
        if (d.row[r].kind == FI_DIFF_CHANGED) {
            TEST_ASSERT_EQUAL_UINT32(moved, d.row[r].b);
            TEST_ASSERT_EQUAL_UINT32(find_op(a, NT_GFX_OP_DRAW, 1), d.row[r].a);
            TEST_ASSERT_EQUAL_UINT8(FI_CHANGE_RESULT | FI_CHANGE_MERGE, d.row[r].change); /* the fake backend issues no GL calls */
        }
    }
    fi_diff_free(&d);
    fi_file_close(&split);

    s_split = false; /* a note field of another value changes the note */
    s_n = 4;
    text = record(compare_body, &len);
    b = load(&split, text, len);
    s_n = 3;
    fi_diff(a, b, &d);
    diff_letters(&d, b, "> sprite", letters);
    TEST_ASSERT_EQUAL_STRING("~=======", letters);
    char change[256];
    for (uint32_t r = 0; r < d.row_count; r++) {
        TEST_ASSERT_EQUAL_UINT8(d.row[r].b == find_kind(b, NT_GFX_EVENT_NOTE, 0) ? FI_CHANGE_ITEMS : 0, d.row[r].change);
        if (d.row[r].kind == FI_DIFF_CHANGED) {
            fi_change_text(a, b, &d, &d.row[r], change, sizeof(change));
            TEST_ASSERT_EQUAL_STRING("n 3 -> 4", change);
        }
    }
    fi_diff_free(&d);
    fi_file_close(&split);

    s_page = true; /* a field added before n: fields pair by key, so only the new one differs */
    text = record(compare_body, &len);
    b = load(&split, text, len);
    s_page = false;
    fi_diff(a, b, &d);
    diff_letters(&d, b, "> sprite", letters);
    TEST_ASSERT_EQUAL_STRING("~=======", letters);
    for (uint32_t r = 0; r < d.row_count; r++) {
        if (d.row[r].kind == FI_DIFF_CHANGED) {
            fi_change_text(a, b, &d, &d.row[r], change, sizeof(change));
            TEST_ASSERT_EQUAL_STRING("+NOTE_FIELD page=2", change);
        }
    }
    fi_diff_free(&d);
    fi_diff(b, a, &d); /* and removed the other way */
    diff_letters(&d, a, "> sprite", letters);
    TEST_ASSERT_EQUAL_STRING("~=======", letters);
    for (uint32_t r = 0; r < d.row_count; r++) {
        if (d.row[r].kind == FI_DIFF_CHANGED) {
            fi_change_text(b, a, &d, &d.row[r], change, sizeof(change));
            TEST_ASSERT_EQUAL_STRING("-NOTE_FIELD page=2", change);
        }
    }
    fi_diff_free(&d);
    fi_file_close(&split);
}

/* A replay frame's CONTENT reads are capture work, not requests: against a trace of the same frame it differs nowhere. */
static void test_contents_are_not_requests(void) {
    size_t len = 0;
    char *text = record(compare_body, &len);
    const fi_frame_t *a = load(&s_file, text, len);
    static uint8_t s_payload[1U << 16];
    nt_gfx_capture_replay_begin(s_payload, sizeof(s_payload), NT_GFX_POINTS_STREAM_START);
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    nt_gfx_capture_replay_end();
    compare_body();
    nt_gfx_end_frame();
    nt_gfx_begin_frame(0, 0);
    const nt_gfx_capture_view_t view = nt_gfx_capture_read();
    TEST_ASSERT_NOT_EQUAL_UINT32(0, view.counters.accepted[NT_GFX_OP_CONTENT]);
    len = nt_gfx_capture_format(&view, NULL, 0);
    text = (char *)malloc(len + 1);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_capture_format(&view, text, len + 1);
    fi_file_t replay = {0};
    const fi_frame_t *b = load(&replay, text, len);
    fi_diff_t d;
    fi_diff(a, b, &d);
    for (uint32_t r = 0; r < d.row_count; r++) {
        TEST_ASSERT_EQUAL_UINT8(FI_DIFF_SAME, d.row[r].kind);
    }
    fi_diff_free(&d);
    fi_file_close(&replay);
}

/* A pass, then five draws of one pipeline and vertex input end to end; the first draws `grow` more indices, so
 * every later one starts `grow` later. `call`: the fourth draw issues a GL call. */
static uint32_t shift_body(nt_gfx_event_t *ev, uint32_t grow, bool call) {
    uint32_t n = 0;
    ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PASS, .result = NT_GFX_RESULT_ACCEPTED};
    ev[n++].data.pass.target = 3;
    uint32_t first = 0;
    for (uint32_t k = 0; k < 5U; k++) {
        const uint32_t op = n;
        ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_DRAW, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = 1, .result = NT_GFX_RESULT_ACCEPTED};
        ev[n].data.draw.first = first;
        ev[n].data.draw.count = k == 0 ? 6U + grow : 6U;
        ev[n++].data.draw.vertex_input = 2;
        first += ev[op].data.draw.count;
        if (call && k == 3U) {
            ev[n++] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_BACKEND, .operation = NT_GFX_OP_DRAW, .detail = NT_GFX_GL_glUseProgram, .link = op + 1U};
        }
    }
    return n;
}

/* One count that grows shifts every later draw's first: the cause prints its own change and the draws after it
 * fold into one line, as they do when it shrinks. A run broken by a draw whose GL-call count also changed, or
 * by shifts of other amounts, does not fold. */
static void test_compare_folds_a_shift(void) {
    nt_gfx_event_t ev[2][8];
    const fi_frame_t *a = load_events(&s_file, ev[0], shift_body(ev[0], 0, false), NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, ev[1], shift_body(ev[1], 6, false), NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    TEST_ASSERT_EQUAL_UINT32(1, d.group_count);
    const fi_diff_group_t *g = &d.group[0];
    char letters[16];
    diff_letters(&d, b, b->group_key[g->b], letters);
    TEST_ASSERT_EQUAL_STRING("=~~~~~", letters);
    char change[256];
    fi_change_text(a, b, &d, &d.row[g->first + 1U], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("count 6 -> 12", change);
    TEST_ASSERT_EQUAL_UINT8(FI_FOLD_NONE, fi_fold(a, b, &d, g, g->first + 1U).kind); /* the cause */
    const fi_fold_t fold = fi_fold(a, b, &d, g, g->first + 2U);
    TEST_ASSERT_EQUAL_UINT8(FI_FOLD_SHIFT, fold.kind);
    TEST_ASSERT_EQUAL_UINT32(g->first + g->count, fold.end);
    TEST_ASSERT_EQUAL_UINT32(4, fold.count);
    fi_shift_text(a, b, &d, &d.row[g->first + 2U], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("first +6", change);
    fi_diff_free(&d);
    fi_file_close(&other);

    b = load_events(&other, ev[1], shift_body(ev[1], 6, true), NULL);
    fi_diff(a, b, &d);
    g = &d.group[0];
    fi_change_text(a, b, &d, &d.row[g->first + 4U], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("GL calls 0 -> 1; first 18 -> 24", change);
    for (uint32_t r = g->first + 1U; r < g->first + g->count; r++) {
        TEST_ASSERT_EQUAL_UINT8(FI_FOLD_NONE, fi_fold(a, b, &d, g, r).kind);
    }
    fi_diff_free(&d);
    fi_file_close(&other);

    b = load_events(&other, ev[1], shift_body(ev[1], 6, false), NULL);
    fi_diff(b, a, &d); /* the other way: the count shrinks, the draws after it start 6 sooner */
    g = &d.group[0];
    TEST_ASSERT_EQUAL_UINT8(FI_FOLD_SHIFT, fi_fold(b, a, &d, g, g->first + 2U).kind);
    fi_shift_text(b, a, &d, &d.row[g->first + 2U], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("first -6", change);
    fi_diff_free(&d);
    fi_file_close(&other);

    (void)shift_body(ev[1], 6, false);
    ev[1][3].data.draw.first += 1U; /* the draws after the cause shift by 6, 7, 8 and 6 */
    ev[1][4].data.draw.first += 2U;
    b = load_events(&other, ev[1], 6, NULL);
    fi_diff(a, b, &d);
    g = &d.group[0];
    TEST_ASSERT_EQUAL_UINT8(FI_FOLD_NONE, fi_fold(a, b, &d, g, g->first + 2U).kind);
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* Three requests of ops[k] with rect x at x: viewports and scissors both have one. */
static uint32_t rect_body(nt_gfx_event_t *ev, const nt_gfx_operation_t ops[3], int32_t x) {
    for (uint32_t k = 0; k < 3U; k++) {
        ev[k] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = (uint8_t)ops[k], .result = NT_GFX_RESULT_ACCEPTED};
        ev[k].data.rect.x = x;
        ev[k].data.rect.width = 4;
    }
    return 3;
}

/* Three viewports that move left fold, the I32 delta signed; a scissor between them that moves alike is another
 * operation, and breaks the run. */
static void test_compare_folds_one_operation(void) {
    static const nt_gfx_operation_t k_same[3] = {NT_GFX_OP_VIEWPORT, NT_GFX_OP_VIEWPORT, NT_GFX_OP_VIEWPORT};
    static const nt_gfx_operation_t k_mixed[3] = {NT_GFX_OP_VIEWPORT, NT_GFX_OP_SCISSOR, NT_GFX_OP_VIEWPORT};
    const nt_gfx_operation_t *ops[2] = {k_same, k_mixed};
    for (uint32_t k = 0; k < 2U; k++) {
        nt_gfx_event_t ev[2][3];
        const fi_frame_t *a = load_events(&s_file, ev[0], rect_body(ev[0], ops[k], 0), NULL);
        fi_file_t other = {0};
        const fi_frame_t *b = load_events(&other, ev[1], rect_body(ev[1], ops[k], -2), NULL);
        fi_diff_t d;
        fi_diff(a, b, &d);
        const fi_fold_t fold = fi_fold(a, b, &d, &d.group[0], d.group[0].first);
        TEST_ASSERT_EQUAL_UINT8(k == 0 ? FI_FOLD_SHIFT : FI_FOLD_NONE, fold.kind);
        char change[64];
        fi_shift_text(a, b, &d, &d.row[d.group[0].first], change, sizeof(change));
        TEST_ASSERT_EQUAL_STRING("x -2", change);
        fi_diff_free(&d);
        fi_file_close(&other);
        fi_file_close(&s_file);
    }
}

/* Two names alike for their first 150 bytes print whole on both sides of a change. */
static void test_compare_prints_long_names_whole(void) {
    char name[2][160];
    nt_gfx_event_t ev[2][2];
    for (uint32_t k = 0; k < 2U; k++) {
        memset(name[k], 'u', sizeof(name[k]) - 1U);
        name[k][150] = k == 0 ? 'a' : 'b';
        name[k][sizeof(name[k]) - 1U] = '\0';
        ev[k][0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
        ev[k][0].data.texture_set.count = 1;
        ev[k][1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_ARGUMENT, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x20001, .link = 1};
        ev[k][1].data.texture_binding.name = nt_hash32_str(name[k]).value;
    }
    const fi_frame_t *a = load_events(&s_file, ev[0], 2, NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, ev[1], 2, NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    TEST_ASSERT_EQUAL_UINT8(FI_DIFF_CHANGED, d.row[0].kind);
    char want[400];
    (void)snprintf(want, sizeof(want), "ARGUMENT[0]: name \"%s\" -> \"%s\"", name[0], name[1]);
    char change[400];
    TEST_ASSERT_EQUAL_size_t(strlen(want), fi_change_text(a, b, &d, &d.row[0], change, sizeof(change)));
    TEST_ASSERT_EQUAL_STRING(want, change);
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* Each frame names a hash with its own string, never the registry's: two files whose names share an XXH32 show
 * their own while the registry holds the first, and a frame holding both names, or only the number, neither. */
static void test_names_come_from_their_frame(void) {
    nt_gfx_event_t ev[3];
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
    ev[0].data.texture_set.count = 2;
    const uint32_t hash = nt_hash32_str("u_3ce60").value; /* XXH32 of "u_a21b6" too */
    for (uint32_t k = 1; k < 3U; k++) {
        ev[k] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_ARGUMENT, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x20000U + k, .link = 1};
        ev[k].data.texture_binding.name = hash;
    }
    const nt_gfx_capture_view_t view = {.events = ev, .count = 3, .strings = "", .string_bytes = 1};
    const size_t len = nt_gfx_capture_format(&view, NULL, 0);
    char *texts[4];
    for (uint32_t k = 0; k < 3U; k++) {
        texts[k] = (char *)malloc(len + 1);
        TEST_ASSERT_NOT_NULL(texts[k]);
        (void)nt_gfx_capture_format(&view, texts[k], len + 1);
    }
    nt_hash_shutdown(); /* nothing registered: the hash prints as a number */
    const size_t number_len = nt_gfx_capture_format(&view, NULL, 0);
    texts[3] = (char *)malloc(number_len + 1);
    TEST_ASSERT_NOT_NULL(texts[3]);
    (void)nt_gfx_capture_format(&view, texts[3], number_len + 1);
    TEST_ASSERT_NOT_NULL(strstr(texts[3], " name=1577083068\n"));
    (void)nt_hash32_str("u_3ce60");                                                    /* the registry holds the first again */
    char *names[3] = {strstr(texts[1], "u_3ce60"), NULL, strstr(texts[2], "u_3ce60")}; /* the second name: B */
    names[1] = strstr(names[0] + 1, "u_3ce60");
    for (uint32_t k = 0; k < 3U; k++) {
        names[k][2] = 'a'; /* u_3ce60 -> u_a21b6, one length */
        names[k][3] = '2';
        names[k][4] = '1';
        names[k][5] = 'b';
        names[k][6] = '6';
    }
    const char *want[4] = {"u_3ce60", "u_a21b6", NULL, NULL};
    for (uint32_t k = 0; k < 4U; k++) {
        fi_file_t file = {0};
        const fi_frame_t *fr = load(&file, texts[k], k < 3U ? len : number_len);
        if (want[k] != NULL) {
            TEST_ASSERT_EQUAL_STRING(want[k], fi_hash_name(fr, hash));
        } else {
            TEST_ASSERT_NULL(fi_hash_name(fr, hash));
        }
        fi_file_close(&file);
    }
}

/* Three draws that each issue one GL call more and change nothing else fold: native and web differ so. */
static void test_compare_folds_calls_alone(void) {
    nt_gfx_event_t ev[2][7];
    for (uint32_t side = 0; side < 2U; side++) {
        uint32_t n = 0;
        for (uint32_t k = 0; k < 3U; k++) {
            const uint32_t op = n;
            ev[side][n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_DRAW, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = 1, .result = NT_GFX_RESULT_ACCEPTED};
            ev[side][n].data.draw.count = 3;
            ev[side][n++].data.draw.vertex_input = 2;
            if (side == 1U) {
                ev[side][n++] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_BACKEND, .operation = NT_GFX_OP_DRAW, .detail = NT_GFX_GL_glUseProgram, .link = op + 1U};
            }
        }
    }
    const fi_frame_t *a = load_events(&s_file, ev[0], 3, NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, ev[1], 6, NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    const fi_fold_t fold = fi_fold(a, b, &d, &d.group[0], d.group[0].first);
    TEST_ASSERT_EQUAL_UINT8(FI_FOLD_SHIFT, fold.kind);
    TEST_ASSERT_EQUAL_UINT32(3, fold.count);
    char change[64];
    fi_shift_text(a, b, &d, &d.row[d.group[0].first], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("GL calls 0 -> 1", change);
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* Three uploads to one buffer. 0 -> UINT64_MAX grows by more than any signed delta holds: it does not fold with
 * two that shrink by 1. */
static uint32_t upload_body(nt_gfx_event_t *ev, const uint64_t size[3]) {
    for (uint32_t k = 0; k < 3U; k++) {
        ev[k] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_BUFFER_UPLOAD, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 1, .result = NT_GFX_RESULT_ACCEPTED};
        ev[k].data.upload.size = size[k];
    }
    return 3;
}

static void test_compare_keeps_a_delta_no_int64_holds(void) {
    static const uint64_t k_a[3] = {0, 1, 1};
    static const uint64_t k_b[3] = {UINT64_MAX, 0, 0};
    nt_gfx_event_t ev[2][3];
    const fi_frame_t *a = load_events(&s_file, ev[0], upload_body(ev[0], k_a), NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, ev[1], upload_body(ev[1], k_b), NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    const fi_diff_group_t *g = &d.group[0];
    TEST_ASSERT_EQUAL_UINT32(3, g->count);
    TEST_ASSERT_EQUAL_UINT8(FI_FOLD_NONE, fi_fold(a, b, &d, g, g->first).kind);
    char change[256];
    fi_change_text(a, b, &d, &d.row[g->first], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("size 0 -> 18446744073709551615", change);
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* A pass whose alpha and depth turn -0: a -0 differs from a 0 by its bits, and prints, in a list and alone. */
static void test_compare_prints_a_negative_zero(void) {
    nt_gfx_event_t ev[2];
    for (uint32_t k = 0; k < 2U; k++) {
        ev[k] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PASS, .result = NT_GFX_RESULT_ACCEPTED};
        ev[k].data.pass.color[0] = 1.0F;
        ev[k].data.pass.color[3] = k == 0 ? 0.0F : -0.0F;
        ev[k].data.pass.depth = k == 0 ? 0.0F : -0.0F;
    }
    const fi_frame_t *a = load_events(&s_file, &ev[0], 1, NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, &ev[1], 1, NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    TEST_ASSERT_EQUAL_UINT8(FI_DIFF_CHANGED, d.row[d.group[0].first].kind);
    char change[256];
    fi_change_text(a, b, &d, &d.row[d.group[0].first], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("color [1] -> [1,0,0,-0]; depth 0 -> -0", change);
    fi_row_text(b, 0, change, sizeof(change));
    TEST_ASSERT_NOT_NULL(strstr(change, " depth=-0"));
    fi_diff_free(&d);
    fi_file_close(&other);
}

static uint32_t s_note_case; /* note_body's note, see its cases */
#define LONG1_ "a string long enough that any fixed cut of a value would end inside it, past which two values differ: "
#define LONG_ LONG1_ LONG1_ LONG1_ LONG1_ LONG1_ LONG1_

static void note_body(void) {
    switch (s_note_case) {
    case 0:
        NT_GFX_NOTE("n", NT_NOTE_U32("n", 1));
        break;
    case 1:
        NT_GFX_NOTE("n", NT_NOTE_I32("n", 1));
        break;
    case 2:
    case 3: /* a long string ending a or b */
        NT_GFX_NOTE("n", NT_NOTE_STR("s", s_note_case == 2 ? LONG_ "a" : LONG_ "b"));
        break;
    case 4:
    case 5: /* two fields, both changed */
        NT_GFX_NOTE("n", NT_NOTE_U32("k0", s_note_case), NT_NOTE_U32("k1", s_note_case));
        break;
    case 6: /* the keys of case 7 in another order after a shared first one */
        NT_GFX_NOTE("n", NT_NOTE_U32("k", 1), NT_NOTE_U32("n", 1), NT_NOTE_U32("page", 1));
        break;
    case 7:
        NT_GFX_NOTE("n", NT_NOTE_U32("k", 1), NT_NOTE_U32("page", 1), NT_NOTE_U32("n", 1));
        break;
    default: /* case 0 and a long string field */
        NT_GFX_NOTE("n", NT_NOTE_U32("n", 1), NT_NOTE_STR("s", LONG_ "a"));
        break;
    }
}

/* The diff row of B's record r. */
static const fi_diff_row_t *row_of(const fi_diff_t *d, uint32_t r) {
    for (uint32_t k = 0; k < d->row_count; k++) {
        if (d->row[k].b == r) {
            return &d->row[k];
        }
    }
    TEST_FAIL_MESSAGE("record not compared");
    return NULL;
}

static fi_file_t s_pair[2]; /* note_pair's frames A and B; tearDown closes them */

/* note_body's note in case x as frame A and in case y as frame B: its change text and whole length, also
 * through a buffer that cuts it; empty when the notes compare as the same. */
static size_t note_pair(uint32_t x, uint32_t y, char *change, size_t size) {
    fi_file_close(&s_pair[0]);
    fi_file_close(&s_pair[1]);
    size_t len = 0;
    s_note_case = x;
    char *text = record(note_body, &len);
    const fi_frame_t *a = load(&s_pair[0], text, len);
    s_note_case = y;
    text = record(note_body, &len);
    const fi_frame_t *b = load(&s_pair[1], text, len);
    fi_diff_t d;
    fi_diff(a, b, &d);
    const fi_diff_row_t *row = row_of(&d, find_kind(b, NT_GFX_EVENT_NOTE, 0));
    change[0] = '\0';
    size_t whole = 0;
    if (row->kind == FI_DIFF_CHANGED) {
        whole = fi_change_text(a, b, &d, row, change, size);
        char small[4];
        TEST_ASSERT_EQUAL_size_t(whole, fi_change_text(a, b, &d, row, small, sizeof(small)));
    }
    fi_diff_free(&d);
    return whole;
}

/* What the text of a changed note field could hide is in it: the types of a value whose type changed, a
 * string past any cut, an added field whole, every changed field. Keys that part after a shared first one
 * still pair by key. The CLI prints a change longer than any line buffer whole. */
static void test_compare_prints_every_note_change_whole(void) {
    char change[2048];
    TEST_ASSERT_EQUAL_size_t(16, note_pair(0, 1, change, sizeof(change)));
    TEST_ASSERT_EQUAL_STRING("n U32 1 -> I32 1", change);
    TEST_ASSERT_EQUAL_size_t(20, note_pair(4, 5, change, sizeof(change)));
    TEST_ASSERT_EQUAL_STRING("k0 4 -> 5; k1 4 -> 5", change);
    TEST_ASSERT_EQUAL_size_t(0, note_pair(6, 7, change, sizeof(change)));
    (void)note_pair(0, 8, change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("+NOTE_FIELD s=\"" LONG_ "a\"", change);

    const size_t len = note_pair(2, 3, change, sizeof(change));
    TEST_ASSERT_GREATER_THAN_size_t(1024, len);
    TEST_ASSERT_EQUAL_STRING("s \"" LONG_ "a\" -> \"" LONG_ "b\"", change);
    fi_session_t q = {.files = s_pair, .file_count = 2, .file = 1, .frame = 0};
    const fi_frame_t *b = &s_pair[1].frames[0];
    char line[32];
    (void)snprintf(line, sizeof(line), "compare 0 g%u", b->group[find_kind(b, NT_GFX_EVENT_NOTE, 0)]);
    fi_out_t out = {0};
    TEST_ASSERT_TRUE(fi_query(&q, line, &out));
    TEST_ASSERT_NOT_NULL(strstr(out.text, change));
    free(out.text);
}
#undef LONG_
#undef LONG1_

/* A pipeline, a GL call A's issues and B's does not, two texture sets, then a pass, a vertex input, a draw
 * and a create, each naming handles in its arguments. The second texture set names texture `second` of the
 * two the frame uses, as its alias. */
static uint32_t handles_body(nt_gfx_event_t *ev, uint32_t base, bool call, uint32_t second) {
    const uint32_t pipeline = base + 1U;
    const uint32_t texture[2] = {base + 2U, base + 3U};
    const uint32_t vi = base + 4U;
    uint32_t n = 0;
    ev[n++] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PIPELINE, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = pipeline, .result = NT_GFX_RESULT_ACCEPTED};
    if (call) {
        ev[n++] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_BACKEND, .operation = NT_GFX_OP_PIPELINE, .detail = NT_GFX_GL_glUseProgram, .link = 1};
    }
    for (uint32_t k = 0; k < 2U; k++) {
        const uint32_t op = n;
        ev[n++] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = pipeline, .result = NT_GFX_RESULT_ACCEPTED};
        ev[op].data.texture_set.count = 1;
        ev[n++] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_ARGUMENT, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = texture[k == 0 ? 0 : second], .link = op + 1U};
        ev[n - 1U].data.texture_binding.sampler = base + 5U;
    }
    ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PASS, .result = NT_GFX_RESULT_ACCEPTED};
    ev[n++].data.pass.target = base + 6U;
    ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VERTEX_INPUT, .object_kind = NT_GFX_OBJECT_VERTEX_INPUT, .object = vi, .result = NT_GFX_RESULT_ACCEPTED};
    ev[n].data.instance_binding.buffer = base + 7U;
    ev[n++].data.instance_binding.layout = base + 8U;
    ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_DRAW, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = pipeline, .result = NT_GFX_RESULT_ACCEPTED};
    ev[n].data.draw.count = 3;
    ev[n++].data.draw.vertex_input = vi;
    ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = base + 9U, .result = NT_GFX_RESULT_ACCEPTED};
    ev[n].data.pipeline.slot = base;
    ev[n++].data.pipeline.program = base + 10U;
    return n;
}

/* Requests pair and match by alias, whatever their handles: B's handles all differ from A's. A GL call
 * fewer and a texture set naming the other texture are the changes. */
static void test_compare_pairs_handles_by_alias(void) {
    nt_gfx_event_t ev[2][12];
    const uint32_t na = handles_body(ev[0], 10, true, 1);
    const fi_frame_t *a = load_events(&s_file, ev[0], na, NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, ev[1], handles_body(ev[1], 20, false, 1), NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    TEST_ASSERT_EQUAL_UINT32(1, d.group_count);
    char letters[16];
    diff_letters(&d, b, b->group_key[d.group[0].b], letters);
    TEST_ASSERT_EQUAL_STRING("~======", letters); /* the pipeline, two texture sets, pass, vertex input, draw, create */
    TEST_ASSERT_EQUAL_UINT8(FI_CHANGE_CALLS, d.row[0].change);
    TEST_ASSERT_EQUAL_UINT32(1, d.row[0].calls_a);
    TEST_ASSERT_EQUAL_UINT32(0, d.row[0].calls_b);
    fi_diff_free(&d);
    fi_file_close(&other);

    b = load_events(&other, ev[1], handles_body(ev[1], 20, true, 0), NULL);
    fi_diff(a, b, &d);
    diff_letters(&d, b, b->group_key[d.group[0].b], letters);
    TEST_ASSERT_EQUAL_STRING("==~====", letters);
    TEST_ASSERT_EQUAL_UINT8(FI_CHANGE_ITEMS, d.row[2].change);
    char change[128];
    fi_change_text(a, b, &d, &d.row[2], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("ARGUMENT[0]: obj tex#2 -> tex#1", change);
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* A texture set of two textures whose second names the first in B: the change names the argument by place. */
static void test_compare_names_an_argument_by_place(void) {
    nt_gfx_event_t ev[2][3];
    for (uint32_t side = 0; side < 2U; side++) {
        ev[side][0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
        ev[side][0].data.texture_set.count = 2;
        for (uint32_t k = 1; k < 3U; k++) {
            ev[side][k] =
                (nt_gfx_event_t){.kind = NT_GFX_EVENT_ARGUMENT, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = side == 1U ? 0x20001U : 0x20000U + k, .link = 1};
        }
    }
    const fi_frame_t *a = load_events(&s_file, ev[0], 3, NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, ev[1], 3, NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    char change[128];
    fi_change_text(a, b, &d, &d.row[0], change, sizeof(change));
    TEST_ASSERT_EQUAL_STRING("ARGUMENT[1]: obj tex#2 -> tex#1", change);
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* A frame that defines a render target and two textures under handles from base, then a note naming one of the
 * textures (`page`) and, on native, a buffer read of the render target or the default framebuffer. */
static const fi_frame_t *read_and_note_frame(fi_file_t *file, nt_gfx_event_t *ev, uint32_t base, uint32_t page, bool screen) {
    uint32_t n = 0;
    memset(ev, 0, 6 * sizeof(*ev));
    ev[n++] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_RENDER_TARGET, .object = base};
    for (uint32_t k = 0; k < 2U; k++) { /* labeled: an unlabeled object is named by its first use, so it pairs by role */
        ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = base + 1U + k};
        ev[n++].data.texture.label = 6U + (2U * k);
    }
    ev[n].note.kind = NT_GFX_EVENT_NOTE;
    ev[n++].note.label = 1;
    ev[n].field.kind = NT_GFX_EVENT_NOTE_FIELD;
    ev[n].field.type = NT_GFX_NOTE_HANDLE;
    ev[n].field.key = 1;
    ev[n].field.value.handle.kind = NT_GFX_OBJECT_TEXTURE;
    ev[n++].field.value.handle.id = base + 1U + page;
#if !defined(NT_PLATFORM_WEB)
    ev[n] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_BUFFER_READ, .object_kind = NT_GFX_OBJECT_BUFFER, .object = base + 3U, .result = NT_GFX_RESULT_ACCEPTED};
    ev[n].data.rect.width = 4;
    ev[n].data.rect.height = 4;
    ev[n++].data.rect.source = screen ? 0U : base;
#endif
    nt_gfx_capture_view_t view = {.events = ev, .count = n, .strings = "\0page\0a\0b", .string_bytes = 10};
    const size_t len = nt_gfx_capture_format(&view, NULL, 0);
    char *text = (char *)malloc(len + 1);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_capture_format(&view, text, len + 1);
    return load(file, text, len);
}

/* A note's texture handle and a buffer read's render target compare by alias: two runs under other handles are
 * the same, another texture or the default framebuffer is a change. */
static void test_compare_names_note_handles_and_read_sources(void) {
    nt_gfx_event_t ev[2][6];
    const fi_frame_t *a = read_and_note_frame(&s_file, ev[0], 0x10001U, 0, false);
    char row[256];
    fi_row_text(a, 4, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("NOTE_FIELD page=tex/a#1", row);
    fi_file_t other = {0};
    const struct {
        uint32_t page;
        bool screen;
        const char *letters;
    } k_cases[] = {
        {0, false, "=="},
        {1, false, "~="},
#if !defined(NT_PLATFORM_WEB)
        {0, true, "=~"},
#endif
    };
    for (uint32_t k = 0; k < sizeof(k_cases) / sizeof(k_cases[0]); k++) {
        const fi_frame_t *b = read_and_note_frame(&other, ev[1], 0x20005U, k_cases[k].page, k_cases[k].screen);
        fi_diff_t d;
        fi_diff(a, b, &d);
        char letters[16];
        diff_letters(&d, b, b->group_key[d.group[0].b], letters);
        TEST_ASSERT_EQUAL_STRING(k_cases[k].letters, letters);
        fi_diff_free(&d);
        fi_file_close(&other);
    }
#if !defined(NT_PLATFORM_WEB)
    fi_row_text(a, 5, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("BUFFER_READ buf#1 width=4 height=4 source=rt#1", row);
    const fi_frame_t *b = read_and_note_frame(&other, ev[1], 0x20005U, 0, true);
    fi_row_text(b, 5, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("BUFFER_READ buf#1 width=4 height=4 source=default framebuffer", row);
    fi_file_close(&other);
#endif
}

/* A record of a nested operation (a default sampler made inside a texture create, its GL call) has the engine
 * state of the top-level operation. */
static void test_nested_records_take_the_top_request_state(void) {
    nt_gfx_event_t ev[5];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VIEWPORT, .result = NT_GFX_RESULT_ACCEPTED};
    ev[0].data.rect.width = 4;
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
    ev[2] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_SAMPLER, .object = 1, .result = NT_GFX_RESULT_ACCEPTED, .link = 2};
    ev[3] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_BACKEND, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_GL_glGenSamplers, .link = 3, .arg_count = 2};
    ev[3].data.backend.args[0] = 1;
    ev[3].data.backend.args[1] = 7;
    ev[4] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VIEWPORT, .result = NT_GFX_RESULT_ACCEPTED};
    ev[4].data.rect.width = 8;
    nt_gfx_counters_t counters = {0};
    counters.gl[NT_GFX_GL_glGenSamplers] = 1;
    counters.accepted[NT_GFX_OP_VIEWPORT] = 2;
    counters.accepted[NT_GFX_OP_CREATE] = 2;
    const fi_frame_t *fr = load_events(&s_file, ev, 5, &counters);
    static fi_state_view_t top;
    static fi_state_view_t call;
    fi_state_at(fr, 1, &top);
    fi_state_at(fr, 3, &call);
    TEST_ASSERT_EQUAL_UINT32(0, top.req.viewport);
    TEST_ASSERT_EQUAL_UINT32(0, call.req.viewport); /* not the viewport the frame sets after the create */
    TEST_ASSERT_EQUAL_UINT32(3, call.gl_at);        /* a GL call is its own GL point */
    static fi_state_view_t nested;
    fi_state_at(fr, 2, &nested);
    TEST_ASSERT_EQUAL_UINT32(3, nested.gl_at); /* a nested operation's own GL point, not its parent's */
    fi_file_close(&s_file);
}

/* A note's handle counts as a use: the texture it names first is #1 of the unlabeled textures. */
static void test_note_handles_number_their_objects(void) {
    nt_gfx_event_t ev[3];
    memset(ev, 0, sizeof(ev));
    ev[0].note.kind = NT_GFX_EVENT_NOTE;
    ev[1].field.kind = NT_GFX_EVENT_NOTE_FIELD;
    ev[1].field.type = NT_GFX_NOTE_HANDLE;
    ev[1].field.value.handle.kind = NT_GFX_OBJECT_TEXTURE;
    ev[1].field.value.handle.id = 0x10002;
    ev[2] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_ARGUMENT, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x10001};
    nt_gfx_capture_view_t view = {.events = ev, .count = 3, .strings = "", .string_bytes = 1};
    const size_t len = nt_gfx_capture_format(&view, NULL, 0);
    char *text = (char *)malloc(len + 1);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_capture_format(&view, text, len + 1);
    const fi_frame_t *fr = load(&s_file, text, len);
    TEST_ASSERT_EQUAL_UINT32(1, fi_alias(fr, NT_GFX_OBJECT_TEXTURE, 0x10002).ordinal);
    TEST_ASSERT_EQUAL_UINT32(2, fi_alias(fr, NT_GFX_OBJECT_TEXTURE, 0x10001).ordinal);
    fi_file_close(&s_file);
}

/* Row text keeps apart what the records keep apart: two floats one ulp apart, a quoted string's backslash and
 * quote, and a label that holds '#' next to an alias number. */
static void test_rows_keep_values_apart(void) {
    nt_gfx_event_t ev[6];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 0x10001};
    ev[0].data.buffer.label = 1; /* "mesh#1": the label's own # must not read as the alias number */
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PASS, .result = NT_GFX_RESULT_ACCEPTED};
    const uint32_t next_after_half = 0x3F000001U; /* the float32 one ulp above 0.5 */
    memcpy(&ev[1].data.pass.depth, &next_after_half, sizeof(float));
    ev[2].note.kind = NT_GFX_EVENT_NOTE;
    ev[3].field.kind = NT_GFX_EVENT_NOTE_FIELD;
    ev[3].field.type = NT_GFX_NOTE_STR;
    ev[3].field.key = 8;
    ev[3].field.value.str = 10;
    ev[4] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_UBO, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
    ev[5] = ev[1];
    const uint32_t quiet_nan = 0x7FC00001U; /* one NaN payload of many */
    memcpy(&ev[5].data.pass.depth, &quiet_nan, sizeof(float));
    static const char k_strings[] = "\0mesh#1\0v\0a\\b\"";
    nt_gfx_capture_view_t view = {.events = ev, .count = 6, .strings = k_strings, .string_bytes = sizeof(k_strings)};
    const size_t len = nt_gfx_capture_format(&view, NULL, 0);
    char *text = (char *)malloc(len + 1);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_capture_format(&view, text, len + 1);
    const fi_frame_t *fr = load(&s_file, text, len);
    char row[256];
    fi_row_text(fr, 1, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("PASS target=default framebuffer depth=0.50000006", row);
    fi_row_text(fr, 3, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("NOTE_FIELD v=\"a\\x5cb\\x22\"", row);
    fi_row_text(fr, 4, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("UBO buf/mesh\\x231#1", row);
    fi_row_text(fr, 5, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("PASS target=default framebuffer depth=nan:0x7fc00001", row);
    fi_file_close(&s_file);
}

static uint16_t s_offset; /* layout_body's attribute offset */

static void layout_body(void) { /* destroyed again, so the next frame's snapshot is this one's */
    const nt_buffer_t vbo = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 48});
    nt_gfx_destroy_vertex_input(nt_gfx_make_vertex_input(
        &(nt_vertex_input_desc_t){.layout = {.attr_count = 1, .stride = 16, .attrs = {{.location = 0, .type = NT_VERTEX_FLOAT, .count = 3, .offset = s_offset}}}, .vertex_buffer = vbo}));
    nt_gfx_destroy_buffer(vbo);
}

/* A buffer and a vertex input created in each frame, under other handles: equal layouts pair as same, an
 * attribute at another offset changes the vertex input's create through its DEFINITION records. */
static void test_compare_checks_what_a_create_defines(void) {
    size_t len = 0;
    char *text = record(layout_body, &len);
    const fi_frame_t *a = load(&s_file, text, len);
    fi_file_t other = {0};
    for (uint16_t offset = 0; offset <= 4U; offset += 4U) {
        s_offset = offset;
        text = record(layout_body, &len);
        const fi_frame_t *b = load(&other, text, len);
        TEST_ASSERT_NOT_EQUAL_UINT32(a->view.events[find_op(a, NT_GFX_OP_CREATE, 0)].object, b->view.events[find_op(b, NT_GFX_OP_CREATE, 0)].object);
        fi_diff_t d;
        fi_diff(a, b, &d);
        char letters[8];
        diff_letters(&d, b, b->group_key[d.group[0].b], letters);
        TEST_ASSERT_EQUAL_STRING(offset == 0 ? "=====" : "==~==", letters); /* timer, two creates, two destroys */
        TEST_ASSERT_EQUAL_UINT8(offset == 0 ? 0 : FI_CHANGE_ITEMS, d.row[2].change);
        fi_diff_free(&d);
        fi_file_close(&other);
    }
}

static uint16_t s_texture_w = 4; /* texture_body's width */

/* The compare bodies' switches back to their start, and note_pair's frames closed, after any test, a failed one too. */
static void reset_compare_bodies(void) {
    s_split = false;
    s_n = 3;
    s_page = false;
    s_note_case = 0;
    s_texture_w = 4;
    fi_file_close(&s_pair[0]);
    fi_file_close(&s_pair[1]);
}

static void texture_body(void) { /* destroyed again, so the next frame's snapshot is this one's */
    static const uint8_t pixels[8 * 4 * 4] = {0};
    nt_gfx_destroy_texture(nt_gfx_make_texture(&(nt_texture_desc_t){.width = s_texture_w, .height = 4, .format = NT_TEXTURE_FORMAT_RGBA8, .data = pixels}));
}

/* A texture create makes its default sampler inside it: the sampler's records sit between the texture's own, and
 * the texture's DEFINITION after them still compares. */
static void test_compare_checks_a_definition_after_a_nested_create(void) {
    size_t len = 0;
    char *text = record(texture_body, &len);
    const fi_frame_t *a = load(&s_file, text, len);
    fi_file_t other = {0};
    s_texture_w = 8;
    text = record(texture_body, &len);
    const fi_frame_t *b = load(&other, text, len);
    fi_diff_t d;
    fi_diff(a, b, &d);
    const fi_diff_row_t *row = row_of(&d, find_op(b, NT_GFX_OP_CREATE, 0));
    char change[256];
    fi_change_text(a, b, &d, row, change, sizeof(change));
    TEST_ASSERT_EQUAL_UINT8(FI_CHANGE_ARGS | FI_CHANGE_ITEMS, row->change);
    TEST_ASSERT_EQUAL_STRING("width 4 -> 8; CREATE: width 4 -> 8", change);
    fi_diff_free(&d);
    fi_file_close(&other);
}

static bool s_extra; /* labeled_body creates a buffer labeled "extra" before "shared" */

static void labeled_body(void) {
    const nt_buffer_t extra = s_extra ? nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16, .label = "extra"}) : (nt_buffer_t){0};
    nt_gfx_destroy_buffer(nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 48, .label = "shared"}));
    if (s_extra) {
        nt_gfx_destroy_buffer(extra);
    }
}

/* B's snapshot holds one more live buffer of the same label that B never uses: numbered after the frame's work,
 * it shifts nothing, so the frames' requests are equal and pair. */
static void test_compare_ignores_an_unused_live_object(void) {
    s_extra = false;
    size_t len = 0;
    char *text = record(labeled_body, &len);
    const fi_frame_t *a = load(&s_file, text, len);
    const nt_buffer_t unused = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16, .label = "shared"});
    text = record(labeled_body, &len);
    nt_gfx_destroy_buffer(unused);
    fi_file_t other = {0};
    const fi_frame_t *b = load(&other, text, len);
    fi_diff_t d;
    fi_diff(a, b, &d);
    char letters[8];
    diff_letters(&d, b, b->group_key[d.group[0].b], letters);
    TEST_ASSERT_EQUAL_STRING("===", letters); /* timer, create, destroy */
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* B creates and uses a buffer of another label before the shared one: only that buffer is new, and the
 * shared buffer still pairs. */
static void test_compare_pairs_objects_by_label(void) {
    s_extra = false;
    size_t len = 0;
    char *text = record(labeled_body, &len);
    const fi_frame_t *a = load(&s_file, text, len);
    s_extra = true;
    text = record(labeled_body, &len);
    s_extra = false;
    fi_file_t other = {0};
    const fi_frame_t *b = load(&other, text, len);
    fi_diff_t d;
    fi_diff(a, b, &d);
    char letters[8];
    diff_letters(&d, b, b->group_key[d.group[0].b], letters);
    TEST_ASSERT_EQUAL_STRING("=+==+", letters); /* timer, create extra, create shared, destroy shared, destroy extra */
    fi_diff_free(&d);
    fi_file_close(&other);
}

static const char *s_labels[2] = {"mesh", "mesh"}; /* pair_body's buffers */
static uint32_t s_second_size = 48;

static void pair_body(void) {
    const nt_buffer_t first = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = 16, .label = s_labels[0]});
    const nt_buffer_t second = nt_gfx_make_buffer(&(nt_buffer_desc_t){.type = NT_BUFFER_VERTEX, .usage = NT_USAGE_DYNAMIC, .size = s_second_size, .label = s_labels[1]});
    nt_gfx_destroy_buffer(second);
    nt_gfx_destroy_buffer(first);
}

/* The rows of pair_body in A (default labels and size) against B recorded with `labels` and `second_size`. */
static void pair_letters(const char *labels[2], uint32_t second_size, char *letters) {
    size_t len = 0;
    char *text = record(pair_body, &len);
    const fi_frame_t *a = load(&s_file, text, len);
    s_labels[0] = labels[0];
    s_labels[1] = labels[1];
    s_second_size = second_size;
    text = record(pair_body, &len);
    s_labels[0] = "mesh";
    s_labels[1] = "mesh";
    s_second_size = 48;
    fi_file_t other = {0};
    const fi_frame_t *b = load(&other, text, len);
    fi_diff_t d;
    fi_diff(a, b, &d);
    diff_letters(&d, b, b->group_key[d.group[0].b], letters);
    fi_diff_free(&d);
    fi_file_close(&other);
    fi_file_close(&s_file);
}

/* Objects of one label pair by their number within it: a changed second "mesh" is that object changed. A
 * renamed object is another object: nothing of it pairs. The alias shows kind, label and number. */
static void test_compare_pairs_one_label_by_number(void) {
    char letters[8];
    pair_letters((const char *[2]){"mesh", "mesh"}, 64, letters);
    TEST_ASSERT_EQUAL_STRING("==~==", letters); /* timer, create, create, destroy, destroy */

    pair_letters((const char *[2]){"mesh", "renamed"}, 48, letters);
    TEST_ASSERT_NULL(strchr(letters, '~'));
    uint32_t same = 0;
    for (const char *c = letters; *c != '\0'; c++) {
        same += *c == '=';
    }
    TEST_ASSERT_EQUAL_UINT32(3, same); /* timer, the first mesh's create and destroy */

    size_t len = 0;
    char *text = record(pair_body, &len);
    const fi_frame_t *fr = load(&s_file, text, len);
    const fi_alias_t second = fi_alias(fr, NT_GFX_OBJECT_BUFFER, fr->view.events[find_op(fr, NT_GFX_OP_CREATE, 1)].object);
    TEST_ASSERT_EQUAL_STRING("mesh", second.label);
    TEST_ASSERT_EQUAL_UINT32(2, second.ordinal);
}

/* A request may name handles the frame never defines (a hand-made or cut capture): each still gets an alias. */
static void test_handles_without_definitions_get_aliases(void) {
    nt_gfx_event_t ev = {.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VERTEX_INPUT, .object_kind = NT_GFX_OBJECT_VERTEX_INPUT, .object = 7, .result = NT_GFX_RESULT_ACCEPTED};
    ev.data.instance_binding.buffer = 8;
    ev.data.instance_binding.layout = 9;
    const fi_frame_t *fr = load_events(&s_file, &ev, 1, NULL);
    TEST_ASSERT_EQUAL_UINT32(1, fi_alias(fr, NT_GFX_OBJECT_VERTEX_INPUT, 7).ordinal);
    TEST_ASSERT_EQUAL_UINT32(1, fi_alias(fr, NT_GFX_OBJECT_BUFFER, 8).ordinal);
    TEST_ASSERT_EQUAL_UINT32(1, fi_alias(fr, NT_GFX_OBJECT_INSTANCE_LAYOUT, 9).ordinal);
    fi_file_close(&s_file);

    nt_gfx_event_t texture = {.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 7};
    texture.data.texture.sampler = 3;
    fr = load_events(&s_file, &texture, 1, NULL);
    TEST_ASSERT_EQUAL_UINT32(1, fi_alias(fr, NT_GFX_OBJECT_SAMPLER, 3).ordinal);
}

/* A replay frame reads texture 9, known only from the snapshot: it keeps the number a trace of the frame gives it. */
static void test_contents_number_objects_last(void) {
    nt_gfx_event_t ev[3] = {
        {.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 7},
        {.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 9},
        {.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CONTENT, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 9, .result = NT_GFX_RESULT_ACCEPTED},
    };
    ev[2].data.content.status = NT_GFX_CONTENT_SKIPPED_CLEARED;
    const fi_frame_t *fr = load_events(&s_file, ev, 3, NULL);
    TEST_ASSERT_EQUAL_UINT32(1, fi_alias(fr, NT_GFX_OBJECT_TEXTURE, 7).ordinal);
    TEST_ASSERT_EQUAL_UINT32(2, fi_alias(fr, NT_GFX_OBJECT_TEXTURE, 9).ordinal);
}

/* Matches inside the changed middle: A's VIEWPORTs (v) and SCISSORs (s) "svvs" against B's "vvsv" keep the
 * one longest common run "vvs", in order. */
static void test_compare_keeps_the_longest_common_run(void) {
    nt_gfx_event_t ev[8];
    const char *ops = "svvsvvsv";
    for (uint32_t i = 0; i < 8U; i++) {
        ev[i] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = ops[i] == 'v' ? NT_GFX_OP_VIEWPORT : NT_GFX_OP_SCISSOR, .result = NT_GFX_RESULT_ACCEPTED};
    }
    const fi_frame_t *a = load_events(&s_file, ev, 4, NULL);
    fi_file_t other = {0};
    const fi_frame_t *b = load_events(&other, ev + 4, 4, NULL);
    fi_diff_t d;
    fi_diff(a, b, &d);
    char letters[8];
    diff_letters(&d, b, b->group_key[d.group[0].b], letters);
    TEST_ASSERT_EQUAL_STRING("-===+", letters);
    TEST_ASSERT_EQUAL_UINT32(0, d.row[0].a);
    TEST_ASSERT_EQUAL_UINT32(3, d.row[4].b);
    fi_diff_free(&d);
    fi_file_close(&other);
}

/* One group of `viewports` VIEWPORT requests in A against B's `same` VIEWPORTs then `scissors` SCISSORs. */
static void diff_runs(uint32_t viewports, uint32_t same, uint32_t scissors, fi_file_t files[2], fi_diff_t *d) {
    const uint32_t total = viewports + same + scissors;
    nt_gfx_event_t *ev = (nt_gfx_event_t *)calloc(total, sizeof(nt_gfx_event_t));
    TEST_ASSERT_NOT_NULL(ev);
    for (uint32_t i = 0; i < total; i++) {
        ev[i].kind = NT_GFX_EVENT_OP;
        ev[i].operation = i < viewports + same ? NT_GFX_OP_VIEWPORT : NT_GFX_OP_SCISSOR;
        ev[i].result = NT_GFX_RESULT_ACCEPTED;
    }
    const fi_frame_t *a = load_events(&files[0], ev, viewports, NULL);
    const fi_frame_t *b = load_events(&files[1], ev + viewports, same + scissors, NULL);
    fi_diff(a, b, d);
    free(ev);
    TEST_ASSERT_EQUAL_UINT32(1, d->group_count);
    TEST_ASSERT_EQUAL_UINT32((viewports > same ? viewports : same) + scissors, d->group[0].count);
}

/* FI_DIFF_EDITS edits still align; one more lists A's requests, then B's, never paired. Requests only one
 * side adds need no search, however many. */
static void test_compare_aligns_up_to_its_edit_limit(void) {
    static fi_file_t files[2];
    fi_diff_t d;
    const uint32_t half = FI_DIFF_EDITS / 2U;
    diff_runs(half, 0, half, files, &d);
    TEST_ASSERT_TRUE(d.group[0].aligned);
    TEST_ASSERT_EQUAL_UINT32(FI_DIFF_EDITS, d.group[0].differ);
    fi_diff_free(&d);
    fi_file_close(&files[0]);
    fi_file_close(&files[1]);

    diff_runs(half + 1U, 0, half, files, &d);
    TEST_ASSERT_FALSE(d.group[0].aligned);
    TEST_ASSERT_EQUAL_UINT8(FI_DIFF_ONLY_A, d.row[0].kind);
    TEST_ASSERT_EQUAL_UINT8(FI_DIFF_ONLY_B, d.row[half + 1U].kind);
    fi_diff_free(&d);
    fi_file_close(&files[0]);
    fi_file_close(&files[1]);

    diff_runs(FI_DIFF_EDITS + 8U, FI_DIFF_EDITS + 8U, FI_DIFF_EDITS + 8U, files, &d);
    TEST_ASSERT_TRUE(d.group[0].aligned);
    TEST_ASSERT_EQUAL_UINT32(FI_DIFF_EDITS + 8U, d.group[0].differ);
    TEST_ASSERT_EQUAL_UINT8(FI_DIFF_SAME, d.row[0].kind);
    TEST_ASSERT_EQUAL_UINT8(FI_DIFF_ONLY_B, d.row[d.group[0].count - 1U].kind);
    fi_diff_free(&d);
    fi_file_close(&files[0]);
    fi_file_close(&files[1]);
}
// #endregion

// #region damaged files
/* A broken record keeps the frame's prefix; a broken header rejects only its own document. */
static void test_damage_stays_inside_its_document(void) {
    size_t len = 0;
    char *one = record(merge_body, &len);
    char *text = (char *)malloc((len * 2) + 1);
    TEST_ASSERT_NOT_NULL(text);
    memcpy(text, one, len);
    memcpy(text + len, one, len);
    free(one);
    char *second = text + len;
    strstr(second, "op=VIEWPORT")[3] = 'X';
    fi_file_load(&s_file, "test", text, len * 2);
    TEST_ASSERT_EQUAL_UINT32(2, s_file.frame_count);
    TEST_ASSERT_NULL(s_file.frames[0].error);
    TEST_ASSERT_NOT_NULL(s_file.frames[1].error);
    TEST_ASSERT_NOT_NULL(s_file.frames[1].view.events);
    TEST_ASSERT_LESS_THAN_UINT32(s_file.frames[0].view.count, s_file.frames[1].view.count);
    TEST_ASSERT_GREATER_THAN_UINT32(1, s_file.frames[1].error_line);

    fi_file_close(&s_file);
    one = record(merge_body, &len);
    text = (char *)malloc((len * 2) + 1);
    TEST_ASSERT_NOT_NULL(text);
    memcpy(text, one, len);
    memcpy(text + len, one, len);
    free(one);
    text[10] = '0'; /* no capture version is 0 */
    fi_file_load(&s_file, "test", text, len * 2);
    TEST_ASSERT_EQUAL_UINT32(2, s_file.frame_count);
    TEST_ASSERT_NULL(s_file.frames[0].view.events);
    TEST_ASSERT_NULL(s_file.frames[1].error);
}

static void overflow_body(void) {
    draw_setup();
    for (uint32_t i = 0; i < 600; i++) {
        nt_gfx_draw(0, 3);
    }
    nt_gfx_end_pass();
}

static nt_gfx_event_t gl_call(uint32_t link, uint32_t call, uint32_t a0, uint32_t a1) {
    nt_gfx_event_t e = {.kind = NT_GFX_EVENT_BACKEND, .detail = call, .link = link + 1U, .arg_count = 2};
    e.data.backend.args[0] = a0;
    e.data.backend.args[1] = a1;
    return e;
}

static nt_gfx_event_t buffer_definition(uint32_t link, uint32_t object, uint32_t slot, uint32_t label) {
    nt_gfx_event_t e = {.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_BUFFER, .object = object, .link = link};
    e.data.buffer.slot = slot;
    e.data.buffer.label = label;
    return e;
}

static nt_gfx_event_t backend_buffer(uint32_t link, uint32_t slot, uint32_t gl_name) {
    nt_gfx_event_t e = {.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_OBJECT_BUFFER, .link = link};
    e.data.backend_resource.slot = slot;
    e.data.backend_resource.gl_name = gl_name;
    return e;
}

static const fi_frame_t *load_built(nt_gfx_capture_view_t view) {
    const size_t len = nt_gfx_capture_format(&view, NULL, 0);
    char *text = (char *)malloc(len + 1);
    TEST_ASSERT_NOT_NULL(text);
    nt_gfx_capture_format(&view, text, len + 1);
    return load(&s_file, text, len);
}

/* A GL name reads as the object it belonged to at its record: slot 1 and GL name 5 pass from a destroyed buffer to a
 * new one, and a query is a timer query. */
static void test_gl_names_follow_their_objects(void) {
    enum { GL_ARRAY_BUFFER = 0x8892, GL_QUERY_RESULT_AVAILABLE = 0x8867 };
    nt_gfx_event_t ev[13];
    memset(ev, 0, sizeof(ev));
    ev[0] = buffer_definition(0, 0x10001, 1, 1); /* snapshot: a, slot 1, GL name 5 */
    ev[1] = backend_buffer(0, 1, 5);
    ev[2] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_BUFFER_UPLOAD, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
    ev[3] = gl_call(2, NT_GFX_GL_glBindBuffer, GL_ARRAY_BUFFER, 5);
    ev[4] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_DESTROY, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
    ev[5] = gl_call(4, NT_GFX_GL_glDeleteBuffers, 1, 5);
    ev[6] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 0x20001, .result = NT_GFX_RESULT_ACCEPTED}; /* slot 1 again */
    ev[7] = gl_call(6, NT_GFX_GL_glGenBuffers, 1, 5);
    ev[8] = gl_call(6, NT_GFX_GL_glBindBuffer, GL_ARRAY_BUFFER, 5);
    ev[9] = backend_buffer(7, 1, 5); /* the engine's order: backend definition, then frontend */
    ev[10] = buffer_definition(7, 0x20001, 1, 3);
    ev[11] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_SEGMENT_POLL, .result = NT_GFX_RESULT_ACCEPTED};
    ev[12] = gl_call(11, NT_GFX_GL_glGetQueryObjectuiv, 9, GL_QUERY_RESULT_AVAILABLE); /* a query made before the frame */
    static const char k_strings[] = "\0a\0b";
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 13, .strings = k_strings, .string_bytes = sizeof(k_strings)});
    static const struct {
        uint32_t record;
        const char *row;
    } k_rows[] = {
        {3, "glBindBuffer(GL_ARRAY_BUFFER,5 buf/a#1)"},
        {5, "glDeleteBuffers(1,5 buf/a#1)"},
        {7, "glGenBuffers(1,5 buf/b#1)"}, /* GL reused the name before the new buffer's definitions */
        {8, "glBindBuffer(GL_ARRAY_BUFFER,5 buf/b#1)"},
        {9, "DEFINITION STATE BUFFER slot=1 gl_name=5 buf/b#1"}, /* slot 1 is b's before its frontend definition */
        {12, "glGetQueryObjectuiv(9 timer query,GL_QUERY_RESULT_AVAILABLE)"},
    };
    char row[256];
    for (uint32_t k = 0; k < sizeof(k_rows) / sizeof(k_rows[0]); k++) {
        fi_row_text(fr, k_rows[k].record, row, sizeof(row));
        TEST_ASSERT_EQUAL_STRING(k_rows[k].row, row);
    }
    const fi_object_t b = fi_object(fr, NT_GFX_OBJECT_BUFFER, 0x20001);
    TEST_ASSERT_EQUAL_UINT32(10, b.definition);
    TEST_ASSERT_EQUAL_UINT32(5, b.gl_name);
    /* the records that name b: its create and its own records, none of a's */
    static const uint32_t k_b[] = {6, 7, 8, 9, 10};
    uint32_t n = 0;
    for (uint32_t i = 0; i < fr->view.count; i++) {
        if (fi_matches(fr, i, (fi_query_t){.kind = FI_Q_OBJECT, .a = 0x20001, .b = NT_GFX_OBJECT_BUFFER})) {
            TEST_ASSERT_LESS_THAN_UINT32(sizeof(k_b) / sizeof(k_b[0]), n);
            TEST_ASSERT_EQUAL_UINT32(k_b[n++], i);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(sizeof(k_b) / sizeof(k_b[0]), n);
}

/* Multisampled storage is a renderbuffer: GL texture name 7 and renderbuffer name 7 are two objects, and its bytes count
 * every sample. */
static void test_renderbuffer_names_are_their_own_namespace(void) {
    enum { GL_TEXTURE_2D = 0x0DE1, GL_RENDERBUFFER = 0x8D41 };
    nt_gfx_event_t ev[7];
    memset(ev, 0, sizeof(ev));
    for (uint32_t i = 0; i < 2; i++) {
        nt_gfx_event_t *definition = &ev[(size_t)i * 2U];
        definition[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x10001 + i};
        definition[0].data.texture.slot = 1 + i;
        definition[0].data.texture.width = 4;
        definition[0].data.texture.height = 4;
        definition[0].data.texture.format = NT_TEXTURE_FORMAT_RGBA8;
        definition[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_OBJECT_TEXTURE};
        definition[1].data.backend_resource.slot = 1 + i;
    }
    ev[1].data.backend_resource.gl_name = 7;
    ev[2].data.texture.samples = 4;
    ev[3].data.backend_resource.renderbuffer = 7;
    ev[4] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_SEGMENT_POLL, .result = NT_GFX_RESULT_ACCEPTED};
    ev[5] = gl_call(4, NT_GFX_GL_glBindTexture, GL_TEXTURE_2D, 7);
    ev[6] = gl_call(4, NT_GFX_GL_glBindRenderbuffer, GL_RENDERBUFFER, 7);
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 7});
    TEST_ASSERT_TRUE(fi_matches(fr, 5, (fi_query_t){.kind = FI_Q_OBJECT, .a = 0x10001, .b = NT_GFX_OBJECT_TEXTURE}));
    TEST_ASSERT_FALSE(fi_matches(fr, 5, (fi_query_t){.kind = FI_Q_OBJECT, .a = 0x10002, .b = NT_GFX_OBJECT_TEXTURE}));
    TEST_ASSERT_TRUE(fi_matches(fr, 6, (fi_query_t){.kind = FI_Q_OBJECT, .a = 0x10002, .b = NT_GFX_OBJECT_TEXTURE}));
    TEST_ASSERT_FALSE(fi_matches(fr, 6, (fi_query_t){.kind = FI_Q_OBJECT, .a = 0x10001, .b = NT_GFX_OBJECT_TEXTURE}));
    TEST_ASSERT_EQUAL_UINT64((4 * 4 * 4) + (4 * 4 * 4 * 4), fi_cell(fr, (fi_query_t){.kind = FI_Q_RESOURCE, .a = NT_GFX_OBJECT_TEXTURE, .b = FI_RES_LIVE}).sum);
}

/* After a context loss a sampler keeps its handle: the snapshot defines it as a husk (no GL name), and its first
 * texture set re-creates it lazily, in the pipeline's operation, before its new definition names the GL name. */
static void test_a_lazy_sampler_takes_its_name(void) {
    nt_gfx_event_t ev[4];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_SAMPLER, .object = 2};
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_TEXTURE_SET, .object_kind = NT_GFX_OBJECT_PIPELINE, .object = 0x10009, .result = NT_GFX_RESULT_ACCEPTED};
    ev[2] = gl_call(1, NT_GFX_GL_glGenSamplers, 1, 3);
    ev[3] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_SAMPLER, .object = 2, .link = 2};
    ev[3].data.sampler.gl_name = 3;
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 4, .strings = "", .string_bytes = 1});
    char row[256];
    fi_row_text(fr, 2, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("glGenSamplers(1,3 smp/nearest_clamp#1)", row);
    const fi_object_t smp = fi_object(fr, NT_GFX_OBJECT_SAMPLER, 2);
    TEST_ASSERT_EQUAL_UINT32(3, smp.definition); /* the latest definition, not the husk */
    TEST_ASSERT_EQUAL_UINT32(3, smp.gl_name);
}

static nt_gfx_event_t layout_attribute(uint32_t location, uint32_t type, uint32_t count, bool normalized, uint32_t offset) {
    nt_gfx_event_t e = {.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_ATTRIBUTE, .object_kind = NT_GFX_OBJECT_INSTANCE_LAYOUT, .object = 1};
    e.data.attribute.stride = 44;
    e.data.attribute.location = location;
    e.data.attribute.type = type;
    e.data.attribute.count = count;
    e.data.attribute.normalized = normalized;
    e.data.attribute.offset = offset;
    e.data.attribute.divisor = 1;
    return e;
}

/* A sampler and an instance layout are shared by content, so their content names them; a mag filter shows only
 * when it differs from the min filter's, a wrap per axis only when the axes differ; a layout by stride, locations
 * and a hash of its attributes. */
static void test_shared_objects_take_their_content_as_name(void) {
    nt_gfx_event_t ev[6];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_SAMPLER, .object = 1};
    ev[0].data.sampler.gl_name = 3;
    ev[0].data.sampler.min_filter = NT_FILTER_LINEAR;
    ev[0].data.sampler.mag_filter = NT_FILTER_NEAREST;
    ev[0].data.sampler.wrap_u = NT_WRAP_CLAMP_TO_EDGE;
    ev[0].data.sampler.wrap_v = NT_WRAP_REPEAT;
    ev[0].data.sampler.compare = NT_COMPARE_LEQUAL;
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_INSTANCE_LAYOUT, .object = 1};
    ev[1].data.instance_layout.slot = 1;
    ev[1].data.instance_layout.stride = 44;
    ev[1].data.instance_layout.locations = 0x96U; /* 1, 2, 4, 7 */
    ev[2] = layout_attribute(1, NT_VERTEX_FLOAT, 3, false, 0);
    ev[3] = layout_attribute(2, NT_VERTEX_FLOAT, 3, false, 12);
    ev[4] = layout_attribute(4, NT_VERTEX_UINT8, 4, true, 24);
    ev[5] = layout_attribute(7, NT_VERTEX_HALF, 2, false, 32); /* 28 would follow: a gap */
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 6, .strings = "", .string_bytes = 1});
    char alias[FI_ALIAS_LEN];
    fi_alias_text(fr, NT_GFX_OBJECT_SAMPLER, 1, alias, sizeof(alias));
    TEST_ASSERT_EQUAL_STRING("smp/linear_mag_nearest_clamp_repeat_lequal#1", alias);
    fi_alias_text(fr, NT_GFX_OBJECT_INSTANCE_LAYOUT, 1, alias, sizeof(alias));
    TEST_ASSERT_EQUAL_STRING("layout/44B:1-2,4,7~bd2d#1", alias);
    ev[5].data.attribute.offset = 28; /* the same locations, another layout: its attributes' hash tells them apart */
    fi_file_close(&s_file);
    fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 6, .strings = "", .string_bytes = 1});
    fi_alias_text(fr, NT_GFX_OBJECT_INSTANCE_LAYOUT, 1, alias, sizeof(alias));
    TEST_ASSERT_EQUAL_STRING_LEN("layout/44B:1-2,4,7~", alias, 19);
    TEST_ASSERT_NOT_EQUAL(0, strcmp("layout/44B:1-2,4,7~bd2d#1", alias));
}

/* The restore, right after begin_frame's snapshot, resets the GL state and then makes the upload VAO. */
static void test_a_restore_makes_the_upload_vao(void) {
    nt_gfx_event_t ev[2];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CONTEXT, .result = NT_GFX_RESULT_ACCEPTED};
    ev[1] = gl_call(0, NT_GFX_GL_glGenVertexArrays, 1, 1);
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 2, .strings = "", .string_bytes = 1});
    char row[256];
    fi_row_text(fr, 1, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("glGenVertexArrays(1,1 upload VAO)", row);
}

/* The first multisampled target's create also makes the backend's resolve framebuffer, which no target owns; later
 * frames learn it from the backend snapshot. */
static void test_the_resolve_fbo_is_the_backends(void) {
    enum { GL_DRAW_FRAMEBUFFER = 0x8CA9 };
    nt_gfx_event_t ev[4];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_RENDER_TARGET, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
    ev[1] = gl_call(0, NT_GFX_GL_glGenFramebuffers, 1, 5);
    ev[2] = gl_call(0, NT_GFX_GL_glGenFramebuffers, 1, 6);
    ev[3] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_OBJECT_RENDER_TARGET, .link = 1};
    ev[3].data.backend_resource.slot = 1;
    ev[3].data.backend_resource.gl_name = 6;
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 4, .strings = "", .string_bytes = 1});
    char row[256];
    fi_row_text(fr, 1, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("glGenFramebuffers(1,5 resolve FBO)", row);
    fi_row_text(fr, 2, row, sizeof(row));
    TEST_ASSERT_NULL_MESSAGE(strstr(row, "resolve FBO"), row);
    fi_file_close(&s_file);
    /* A capture that ends before the target's definition proves nothing: the name stays a number. */
    fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 2, .strings = "", .string_bytes = 1});
    fi_row_text(fr, 1, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("glGenFramebuffers(1,5)", row);
    fi_file_close(&s_file);
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_INITIAL, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_INITIAL_BACKEND};
    ev[0].data.backend_state.resolve_framebuffer = 5;
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_SEGMENT_POLL, .result = NT_GFX_RESULT_ACCEPTED};
    ev[2] = gl_call(1, NT_GFX_GL_glBindFramebuffer, GL_DRAW_FRAMEBUFFER, 5);
    fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 3, .strings = "", .string_bytes = 1});
    fi_row_text(fr, 2, row, sizeof(row));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(row, "5 resolve FBO"), row);
}

/* A GL name made under a CONTENT record has the content read's role (a web texture read's own framebuffer). */
static void test_a_content_read_owns_its_framebuffer(void) {
    nt_gfx_event_t ev[2];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CONTENT, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x10001U, .result = NT_GFX_RESULT_ACCEPTED};
    ev[1] = gl_call(0, NT_GFX_GL_glGenFramebuffers, 1, 1);
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 2, .strings = "", .string_bytes = 1});
    char row[256];
    fi_row_text(fr, 1, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("glGenFramebuffers(1,1 content read)", row);
}

/* A draw-phase request whose execution issued no GL call, with nothing issued before it, sits after the frame storage
 * upload and before the next request's calls. */
static void test_a_silent_request_takes_its_stream_point(void) {
    enum { GL_ARRAY_BUFFER = 0x8892 };
    nt_gfx_event_t ev[6];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PASS, .result = NT_GFX_RESULT_ACCEPTED}; /* a pass whose state GL held */
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VIEWPORT, .result = NT_GFX_RESULT_CACHE};
    ev[2] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VIEWPORT, .result = NT_GFX_RESULT_ACCEPTED};
    ev[3] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_BUFFER_UPLOAD, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 0x10002, .result = NT_GFX_RESULT_ACCEPTED};
    ev[4] = gl_call(3, NT_GFX_GL_glBindBuffer, GL_ARRAY_BUFFER, 4);
    ev[5] = gl_call(2, NT_GFX_GL_glViewport, 0, 0);
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 6, .strings = "", .string_bytes = 1, .execute_begin = 3, .execute_end = 6});
    static fi_state_view_t st;
    fi_state_at(fr, 1, &st);
    TEST_ASSERT_EQUAL_UINT32(4, st.gl_at);
}

/* A silent request with nothing issued before it at end_frame still runs after the game's immediate calls: an
 * update_buffer recorded after it binds buffer 9 before the stream executes. */
static void test_a_silent_request_runs_after_the_immediate_calls(void) {
    enum { GL_ARRAY_BUFFER = 0x8892 };
    nt_gfx_event_t ev[6];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_PASS, .result = NT_GFX_RESULT_ACCEPTED};
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VIEWPORT, .result = NT_GFX_RESULT_CACHE};
    ev[2] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_BUFFER_UPLOAD, .object_kind = NT_GFX_OBJECT_BUFFER, .object = 0x10002, .result = NT_GFX_RESULT_ACCEPTED};
    ev[3] = gl_call(2, NT_GFX_GL_glBindBuffer, GL_ARRAY_BUFFER, 9);
    ev[4] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_VIEWPORT, .result = NT_GFX_RESULT_ACCEPTED};
    ev[5] = gl_call(4, NT_GFX_GL_glViewport, 0, 0);
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 6, .strings = "", .string_bytes = 1, .execute_begin = 5, .execute_end = 6});
    static fi_state_view_t st;
    fi_state_at(fr, 1, &st);
    TEST_ASSERT_EQUAL_UINT32(4, st.gl_at); /* the last record before execution */
    fi_file_close(&s_file);
    ev[1].result = NT_GFX_RESULT_INVALID_HANDLE; /* a request that failed never reached the stream: its own point */
    fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 6, .strings = "", .string_bytes = 1, .execute_begin = 5, .execute_end = 6});
    fi_state_at(fr, 1, &st);
    TEST_ASSERT_EQUAL_UINT32(1, st.gl_at);
}

/* A texture create that failed after its backend made a name (its default sampler lost the context, nt_gfx.c
 * make_texture) has no object: the name is nobody's, not the destroyed texture's whose slot it reused. */
static void test_a_failed_create_owns_no_name(void) {
    nt_gfx_event_t ev[6];
    memset(ev, 0, sizeof(ev));
    ev[0] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x10001};
    ev[0].data.texture.slot = 1;
    ev[0].data.texture.label = 1;
    ev[1] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_DESTROY, .object_kind = NT_GFX_OBJECT_TEXTURE, .object = 0x10001, .result = NT_GFX_RESULT_ACCEPTED};
    ev[2] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_TEXTURE, .result = NT_GFX_RESULT_CONTEXT_LOST};
    ev[3] = gl_call(2, NT_GFX_GL_glGenTextures, 1, 7);
    ev[4] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_DEFINITION, .operation = NT_GFX_OP_STATE, .detail = NT_GFX_OBJECT_TEXTURE, .link = 3};
    ev[4].data.backend_resource.slot = 1;
    ev[4].data.backend_resource.gl_name = 7;
    ev[5] = (nt_gfx_event_t){.kind = NT_GFX_EVENT_OP, .operation = NT_GFX_OP_CREATE, .object_kind = NT_GFX_OBJECT_SAMPLER, .link = 3, .result = NT_GFX_RESULT_CONTEXT_LOST};
    static const char k_strings[] = "\0a";
    const fi_frame_t *fr = load_built((nt_gfx_capture_view_t){.events = ev, .count = 6, .strings = k_strings, .string_bytes = sizeof(k_strings)});
    char row[256];
    fi_row_text(fr, 4, row, sizeof(row));
    TEST_ASSERT_EQUAL_STRING("DEFINITION STATE TEXTURE slot=1 gl_name=7", row);
}

/* An overflowed frame opens with its records; its counters stay complete, so recount falls short. */
static void test_an_overflowed_frame_opens(void) {
    const fi_frame_t *fr = capture(overflow_body);
    TEST_ASSERT_TRUE(fr->view.overflow);
    TEST_ASSERT_GREATER_THAN_UINT32(0, fr->row_count);
    fi_counter_row_t rows[FI_COUNTER_ROWS];
    (void)fi_counter_rows(fr, rows);
    TEST_ASSERT_EQUAL_STRING("vertices", rows[0].name);
    TEST_ASSERT_LESS_THAN_UINT64(rows[0].counter, rows[0].recount);
    fi_named_t named[FI_NAMED];
    uint32_t record = 0;
    while (record < fr->view.count && fi_named_objects(fr, record, named) == 0) {
        record++;
    }
    TEST_ASSERT_LESS_THAN_UINT32(fr->view.count, record);
    char command[32];
    (void)snprintf(command, sizeof(command), "object @%u", record);
    fi_session_t session = {.files = &s_file, .file_count = 1};
    fi_out_t out = {0};
    TEST_ASSERT_TRUE(fi_query(&session, command, &out));
    TEST_ASSERT_NOT_NULL(strstr(out.text, "\nincomplete  # the frame overflowed"));
    free(out.text);
}
// #endregion

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_notes_cover_the_operations_after_them);
    RUN_TEST(test_a_marker_and_a_note_of_one_label_differ);
    RUN_TEST(test_a_finished_link_is_not_the_snapshot);
    RUN_TEST(test_a_context_restore_belongs_to_begin_frame);
    RUN_TEST(test_phases_follow_the_frame);
    RUN_TEST(test_rows_are_a_preorder_of_the_tree);
    RUN_TEST(test_merge_rule_matches_the_frontend);
    RUN_TEST(test_a_wrong_merge_marks_the_frame);
    RUN_TEST(test_each_number_counts_the_records_its_query_selects);
    RUN_TEST(test_recount_equals_the_counters);
    RUN_TEST(test_uploads_and_resource_bytes);
    RUN_TEST(test_draw_buffers_is_not_a_draw_call);
    RUN_TEST(test_real_captures_recount);
    RUN_TEST(test_request_state_follows_the_frontend_rules);
    RUN_TEST(test_settings_compare_by_value);
    RUN_TEST(test_texture_sets_compare_by_textures);
    RUN_TEST(test_gl_slots_compare_by_name);
    RUN_TEST(test_gl_state_follows_issued_calls);
    RUN_TEST(test_gl_state_inherits_a_binding_per_texture_type);
    RUN_TEST(test_damage_stays_inside_its_document);
    RUN_TEST(test_a_group_key_is_one_line);
    RUN_TEST(test_an_overflowed_frame_opens);
    RUN_TEST(test_gl_names_follow_their_objects);
    RUN_TEST(test_renderbuffer_names_are_their_own_namespace);
    RUN_TEST(test_the_resolve_fbo_is_the_backends);
    RUN_TEST(test_a_restore_makes_the_upload_vao);
    RUN_TEST(test_a_content_read_owns_its_framebuffer);
    RUN_TEST(test_a_lazy_sampler_takes_its_name);
    RUN_TEST(test_a_failed_create_owns_no_name);
    RUN_TEST(test_shared_objects_take_their_content_as_name);
    RUN_TEST(test_a_silent_request_takes_its_stream_point);
    RUN_TEST(test_a_silent_request_runs_after_the_immediate_calls);
    RUN_TEST(test_compare_aligns_requests_and_names_changes);
    RUN_TEST(test_contents_are_not_requests);
    RUN_TEST(test_content_calls_stay_out_of_groups);
    RUN_TEST(test_compare_folds_a_shift);
    RUN_TEST(test_compare_folds_one_operation);
    RUN_TEST(test_compare_prints_long_names_whole);
    RUN_TEST(test_names_come_from_their_frame);
    RUN_TEST(test_compare_folds_calls_alone);
    RUN_TEST(test_compare_keeps_a_delta_no_int64_holds);
    RUN_TEST(test_compare_prints_a_negative_zero);
    RUN_TEST(test_compare_prints_every_note_change_whole);
    RUN_TEST(test_compare_pairs_handles_by_alias);
    RUN_TEST(test_compare_names_an_argument_by_place);
    RUN_TEST(test_compare_names_note_handles_and_read_sources);
    RUN_TEST(test_nested_records_take_the_top_request_state);
    RUN_TEST(test_note_handles_number_their_objects);
    RUN_TEST(test_rows_keep_values_apart);
    RUN_TEST(test_compare_checks_what_a_create_defines);
    RUN_TEST(test_compare_checks_a_definition_after_a_nested_create);
    RUN_TEST(test_compare_ignores_an_unused_live_object);
    RUN_TEST(test_compare_pairs_objects_by_label);
    RUN_TEST(test_compare_pairs_one_label_by_number);
    RUN_TEST(test_handles_without_definitions_get_aliases);
    RUN_TEST(test_contents_number_objects_last);
    RUN_TEST(test_compare_keeps_the_longest_common_run);
    RUN_TEST(test_compare_aligns_up_to_its_edit_limit);
    return UNITY_END();
}
