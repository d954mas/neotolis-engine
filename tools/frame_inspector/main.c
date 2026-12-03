/* Frame inspector: opens capture files (render architecture, "Capture text") and shows what each recorded
 * frame did. Usage: frame_inspector [file...] [--frame INDEX] [--base INDEX] [--page frames|commands|info|compare|init|end]
 * [--select RECORD [--object FIELD]] [--filter TEXT] [--monkey SECONDS [SEED]] [--script FILE]; Open... adds more files.
 * --frame takes the frame's index across the files (query frames lists them), --select a record's @ number in that frame.
 * Run it by its path: its asset pack is found next to argv[0].
 * Pages: Frames (per-file tracks of draw calls, GL calls, upload and records on one zoomable axis, and a table),
 * Commands (the logical tree with a panel for the selection or a Shift range), Information (the frame's numbers),
 * Compare (the frame against a base frame set with B: numbers, groups and their requests aligned like a text diff),
 * Init and End state.
 * One interaction rule on every page:
 * - A link (blue text) acts on one click. Text naming one record or object opens that record in Commands (an object:
 *   its definition); a number filters Commands to the records it counts. A zero is dim and no link. Blue means a link
 *   and nothing else.
 * - A row (a frame, a command) is selected by a click, a Shift+click selects a range of commands; a double-click does
 *   what Enter does: opens a frame in Commands, follows a draw to the draw it joined or to what broke its merge.
 * - A toggle (a boxed word) changes how the page shows; a page button switches the page.
 * - Back (Alt+Left) returns to the place before every jump: a link, a page or frame switch, a selection by click or
 *   by D/P/Enter/Backspace, a filter change. A place is the page, the frame, every filter and the selection. Steps
 *   through a list (Up/Down, PgUp/PgDn, Home/End) and folds are no jumps.
 * - The status line says what a click on the hovered item does, else the keys of the page, from one key table.
 * --monkey drives random clicks, drags, wheel and keys for that long and prints the frame times. --script FILE
 * runs the steps of FILE as a bot (bot input, so the real mouse and keys are shut out) and exits 1 at the first
 * failed step: click TEXT [N] [shift] / dbl TEXT [N] / hover TEXT [N] (the N-th clickable item whose text starts with
 * TEXT as a word, once it stops moving), absent TEXT (no such item), key [alt+][ctrl+][shift+]NAME, type TEXT (ASCII),
 * expect KEY=VALUE... (page, frame, selected, anchor, filter, find, draws, problems, view, range, back, fwd, rows,
 * shown, base, status; KEY~TEXT: contains TEXT); # starts a comment. A window closed before the end fails it too.
 * Automated runs drop the side effects the UI asks for: dialog, clipboard, closing a file.
 * Without a window, for scripts and agents: frame_inspector query FILE... [--frame INDEX] COMMAND [ARGS]
 * answers one command; frame_inspector --serve FILE... [--frame INDEX] answers a command per stdin line,
 * each answer between a "> command" line and a "= ok" or "= error" line. Answers are "key value  # meaning" lines; help lists the commands:
 * frames, frame, summary, groups, record @N, state @N|init|end [all], find TEXT, list KEY (a summary key),
 * compare INDEX [GROUP], object @N[.FIELD]. */

#include "app/nt_app.h"
#include "atlas/nt_atlas.h"
#include "clipboard/nt_clipboard.h"
#include "color/nt_color.h"
#include "core/nt_assert.h"
#include "core/nt_core.h"
#include "fi_model.h"
#include "fi_query.h"
#include "file_dialog/nt_file_dialog.h"
#include "font/nt_font.h"
#include "frame_inspector.h"
#include "fs/nt_fs.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_capture_text.h"
#include "hash/nt_hash.h"
#include "input/nt_input.h"
#include "input/nt_input_feed.h"
#include "log/nt_log.h"
#include "material/nt_material.h"
#include "material/nt_program_ref.h"
#include "math/nt_math.h"
#include "memory/nt_mem_scratch.h"
#include "nt_pack_format.h"
#include "render/nt_render_defs.h"
#include "renderers/nt_sprite_renderer.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "time/nt_time.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_input.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_scale.h"
#include "ui/nt_ui_scroll.h"
#include "ui/nt_ui_vlist.h"
#include "window/nt_window.h"

#include <ctype.h>
#include <math.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES 16
#define ROW_H 20.0F
#define FONT 15.0F
#define LAYER_RECT 0
#define LAYER_TEXT 1
#define SIDE_W 560
#define HISTORY 64
#define TRACK_H 40.0F
#define LABEL_NAME_W 110
#define LABEL_VALUE_W 80
#define LABEL_MAX_W 90
#define LABEL_GAP 6
#define TRACK_LABEL_W (float)(LABEL_NAME_W + LABEL_VALUE_W + LABEL_MAX_W + (3 * LABEL_GAP))

// #region palette
static const Clay_Color k_bg = {24, 26, 30, 255};
static const Clay_Color k_panel = {32, 35, 41, 255};
static const Clay_Color k_hover = {60, 66, 80, 255};
static const Clay_Color k_select = {92, 70, 24, 255}; /* amber: never confused with blue draw rows */
static const Clay_Color k_bar = {110, 116, 130, 255};
static const Clay_Color k_bar_bad = {200, 70, 60, 255};
static const Clay_Color k_bar_warn = {220, 150, 50, 255};
static const Clay_Color k_bar_sel = {90, 160, 255, 255};
static const Clay_Color k_bar_base = {120, 200, 120, 255}; /* Compare's base frame A */
static const Clay_Color k_hover_bar = {170, 176, 190, 255};
static const Clay_Color k_draw_bg = {34, 52, 82, 255}; /* draws and clears, as in Spector */
static const Clay_Color k_select_border = {250, 200, 90, 255};
// clang-format off
#define TEXT_(r, g, b) {.font_id = 0, .font_size = FONT, .color = NT_RGBA8(r, g, b, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE}
// clang-format on
static const nt_ui_label_style_t k_text = TEXT_(220, 222, 228);
static const nt_ui_label_style_t k_dim = TEXT_(140, 145, 155);
static const nt_ui_label_style_t k_head = TEXT_(255, 255, 255);
static const nt_ui_label_style_t k_link = TEXT_(120, 180, 255);
static const nt_ui_label_style_t k_bad = TEXT_(255, 110, 100);
static const nt_ui_label_style_t k_warn = TEXT_(245, 150, 50);
static const nt_ui_label_style_t k_note = TEXT_(235, 150, 190);
static const nt_ui_label_style_t k_marker = TEXT_(235, 215, 100);
static const nt_ui_label_style_t k_backend = TEXT_(165, 185, 225);
static const nt_ui_label_style_t k_state = TEXT_(130, 215, 140);
static const nt_ui_label_style_t k_skip = TEXT_(110, 200, 200); /* a GL call the backend cache left out */
static const nt_ui_label_style_t k_link_wrap = {.font_id = 0, .font_size = FONT, .color = NT_RGBA8(120, 180, 255, 255)};
static const nt_ui_label_style_t k_changed = TEXT_(215, 150, 255); /* state that differs from the previous draw */
static const nt_ui_label_style_t k_big = {.font_id = 0, .font_size = 24.0F, .color = NT_RGBA8(120, 180, 255, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_big_dim = {.font_id = 0, .font_size = 24.0F, .color = NT_RGBA8(140, 145, 155, 255), .wrap_mode = CLAY_TEXT_WRAP_NONE};
static const nt_ui_label_style_t k_wrap = {.font_id = 0, .font_size = FONT, .color = NT_RGBA8(220, 222, 228, 255)};
// #endregion

// #region state
typedef enum { VIEW_LOGICAL, VIEW_RAW, VIEW_GL, VIEW_COUNT } view_t;
/* One task per page, as in Spector: frames over time, the frame's commands, its numbers, the frame against a base
 * frame, its start and end state. */
typedef enum { PAGE_FRAMES, PAGE_COMMANDS, PAGE_INFO, PAGE_COMPARE, PAGE_INIT, PAGE_END, PAGE_COUNT } page_t;
typedef enum { TRACK_DRAW_CALLS, TRACK_GL_CALLS, TRACK_UPLOAD, TRACK_RECORDS, TRACK_COUNT } track_t;

/* What Commands lists: every filter, so Back brings a filtered list back. */
typedef struct {
    fi_query_t query;
    char label[96]; /* what the query counts, as the link that set it said */
    char find[64];
    bool draws_only, problems;
    uint32_t range_lo, range_end; /* the logical rows a Shift-range number filters to; range_end 0 without one */
} filters_t;

/* Where the user is. Back returns to the place before each jump. */
typedef struct {
    int page;
    uint32_t file, frame; /* the selected frame */
    uint32_t selected;    /* the selected row id: a record or FI_NODE_BASE + node */
    uint32_t anchor;      /* the other end of a Shift range, FI_NONE without one */
    view_t view;
    filters_t f;
} place_t;

static struct {
    fi_file_t files[MAX_FILES];
    uint64_t click_target; /* the last row click's target and time: a second click within 0.5 s is a double-click */
    double click_time;
    double notice_until;
    double flash_until;
    double axis_first; /* the frame axis: first visible frame (fractional) and how many are visible */
    double axis_count;
    double drag_first;
    double strip_grab;  /* where in the strip's thumb the pointer took it, in frames */
    uint8_t *collapsed; /* per logical row of the selected frame */
    uint32_t *vis;      /* visible row ids */
    uint32_t *vis_row;  /* their logical row, FI_NONE in flat lists */
    uint16_t *vis_depth;
    place_t at;
    place_t history[HISTORY]; /* places left by a jump, for Back */
    place_t future[HISTORY];
    uint32_t file_count;
    uint32_t hover_file, hover_frame;
    uint32_t history_count;
    uint32_t future_count;
    uint32_t flash;    /* the row a jump landed on, lit until flash_until */
    float track_wheel; /* the wheel over the tracks: it zooms the frame axis */
    float track_pan;   /* Shift+wheel or a sideways wheel over the tracks: it pans the axis */
    uint32_t vis_count;
    uint32_t close_file;            /* the file whose x was clicked; FI_NONE */
    uint32_t id_seed, cell_seq;     /* positional ids: next_id counts from the scope's seed */
    uint32_t frame_epoch;           /* changes with the selected frame; keys the caches */
    uint32_t base_file, base_frame; /* Compare's frame A, base_file FI_NONE without one */
    float fb_w, fb_h;
    bool state_all;
    bool jump;         /* this frame jumped: the frame's end puts the place it left in history, if it changed */
    bool find_editing; /* the find box is being edited: its first edit was the jump */
    bool axis_fit;     /* every frame shows, as files come and go */
    bool axis_dragged; /* a track or the strip holds the axis this frame: no spring back */
    bool dirty;
    bool follow;     /* scroll the tree to the selection */
    bool scroll_top; /* a new frame opens at its first row */
    /* Side effects the UI asks for, run between frames (run_requests). */
    bool open_requested;
    bool copy_requested;
    bool compare_all; /* Compare lists equal numbers and groups too */
    char hint[256];   /* what a click on the hovered item does, declared by the item this frame */
    char notice[96];  /* what the last Ctrl+C did, until notice_until */
} s;

/* Compare: the selected frame (B) against the base (A), numbers first, then the groups and their commands
 * aligned. One flat list of rows, so a frame of thousands of requests scrolls as Commands does. */
typedef enum { CMP_TITLE, CMP_NUMBER_HEAD, CMP_NUMBER, CMP_DIFF_HEAD, CMP_GROUP, CMP_FULL, CMP_DIFF, CMP_SAME, CMP_SHIFT } cmp_kind_t;
typedef struct {
    uint8_t kind; /* cmp_kind_t */
    uint32_t a;   /* title: section (FI_SECTION_GL + 1: groups); number: its index; group, full, same, shift: the group; diff: its row */
    uint32_t b;   /* same, shift: the run's first row */
    uint32_t n;   /* same: the run's rows; shift: its changed requests */
} cmp_row_t;

static struct {
    uint32_t base_file, base_frame, file, frame; /* the frames compared; base_file FI_NONE: nothing yet */
    fi_diff_t diff;
    fi_number_diff_t numbers;
    uint8_t *open; /* per group: its commands show */
    uint8_t *full; /* per group: its runs of same rows show */
    cmp_row_t *rows;
    uint32_t row_count;
    bool dirty;
} s_cmp = {.base_file = FI_NONE};

_Alignas(max_align_t) static uint8_t s_scratch_mem[(size_t)4U * 1024U * 1024U]; /* frame scratch: UI text and Clay data */
static nt_ui_context_t *s_ctx;
static void *s_ui_arena;
static nt_resource_t s_atlas;
static nt_font_t s_font;
static bool s_bound_atlas, s_bound_font;
static nt_material_t s_sprite_material, s_text_material;
static nt_program_ref_t s_sprite_program, s_text_program;

/* This frame's keys, read once so every handler sees one set (a monkey run fills it instead). */
static struct {
    bool pressed[NT_KEY_COUNT];
    bool shift, ctrl, alt;
} s_keys;

static void read_keys(void) {
    for (int k = 0; k < NT_KEY_COUNT; k++) {
        s_keys.pressed[k] = nt_input_key_is_pressed((nt_key_t)k);
    }
    s_keys.shift = nt_input_key_is_down(NT_KEY_LSHIFT) || nt_input_key_is_down(NT_KEY_RSHIFT);
    s_keys.ctrl = nt_input_key_is_down(NT_KEY_LCTRL) || nt_input_key_is_down(NT_KEY_RCTRL);
    s_keys.alt = nt_input_key_is_down(NT_KEY_LALT) || nt_input_key_is_down(NT_KEY_RALT);
}

static fi_frame_t *frame_sel(void) { return &s.files[s.at.file].frames[s.at.frame]; }
static bool frame_ok(const fi_frame_t *fr) { return fr->view.events != NULL; }
// #endregion

// #region monkey
/* --monkey SECONDS [SEED]: random clicks, double-clicks, drags, wheel and keys every frame, to shake out
 * crashes and slow frames; the run prints frame times and exits. It drops the side effects the UI asks for
 * (run_requests): no dialog, clipboard or closed file. */
static struct {
    bool on;
    double seconds;
    uint32_t seed;
    uint32_t frames;
    double total_ms, worst_ms, started;
    uint32_t press_frames; /* frames left to hold the button */
    uint32_t again;        /* frames until the second click of a double-click */
    nt_pointer_t pointer;  /* the monkey's mouse: published input is replaced by the next poll */
} s_monkey;

/* The pointer this frame's UI follows. */
static const nt_pointer_t *frame_pointer(void) { return s_monkey.on ? &s_monkey.pointer : &g_nt_input.pointers[g_nt_input.primary]; }

static uint32_t monkey_rand(void) {
    s_monkey.seed ^= s_monkey.seed << 13U;
    s_monkey.seed ^= s_monkey.seed >> 17U;
    s_monkey.seed ^= s_monkey.seed << 5U;
    return s_monkey.seed;
}

/* Replaces this frame's mouse and keys with random ones. */
static void monkey_input(float w, float h) {
    static const nt_key_t k_keys[] = {NT_KEY_ARROW_UP, NT_KEY_ARROW_DOWN, NT_KEY_ARROW_LEFT, NT_KEY_ARROW_RIGHT, NT_KEY_PAGE_UP, NT_KEY_PAGE_DOWN, NT_KEY_HOME, NT_KEY_END,
                                      NT_KEY_D,        NT_KEY_P,          NT_KEY_ENTER,      NT_KEY_BACKSPACE,   NT_KEY_ESCAPE,  NT_KEY_C,         NT_KEY_B};
    nt_pointer_t *p = &s_monkey.pointer;
    p->active = true;
    p->wheel_dy = 0.0F;
    p->dx = 0.0F;
    p->dy = 0.0F;
    nt_button_state_t *b = &p->buttons[NT_BUTTON_LEFT];
    b->is_pressed = false;
    b->is_released = false;
    memset(&s_keys, 0, sizeof(s_keys));
    if (s_monkey.press_frames > 0) {
        s_monkey.press_frames--;
        if (s_monkey.press_frames == 0) {
            b->is_down = false;
            b->is_released = true;
            return;
        }
    }
    if (b->is_down) {
        p->dx = (float)((int)(monkey_rand() % 21U) - 10);
        p->x += p->dx; /* a drag */
        return;
    }
    if (s_monkey.again > 0) {
        s_monkey.again--;
        if (s_monkey.again == 0) {
            b->is_down = true;
            b->is_pressed = true;
            s_monkey.press_frames = 1;
            return;
        }
    }
    const uint32_t r = monkey_rand() % 100U;
    if (r < 35U) {
        p->dx = ((float)(monkey_rand() % 10000U) / 10000.0F * w) - p->x;
        p->dy = ((float)(monkey_rand() % 10000U) / 10000.0F * h) - p->y;
        p->x += p->dx;
        p->y += p->dy;
    } else if (r < 65U) {
        b->is_down = true;
        b->is_pressed = true;
        s_monkey.press_frames = 1U + (monkey_rand() % 4U);                            /* a click, or a short drag */
        s_monkey.again = (monkey_rand() % 4U) == 0 ? 2U + s_monkey.press_frames : 0U; /* sometimes a double-click */
    } else if (r < 75U) {
        p->wheel_dy = (float)((int)(monkey_rand() % 7U) - 3);
    } else {
        s_keys.pressed[k_keys[monkey_rand() % (sizeof(k_keys) / sizeof(k_keys[0]))]] = true;
        const uint32_t mod = monkey_rand() % 8U;
        s_keys.shift = mod == 1U;
        s_keys.ctrl = mod == 2U;
        s_keys.alt = mod == 3U;
    }
}

static void monkey_frame_time(void) {
    const double now = nt_time_now();
    static double last;
    if (last > 0.0) {
        const double ms = (now - last) * 1000.0;
        s_monkey.total_ms += ms;
        s_monkey.worst_ms = ms > s_monkey.worst_ms ? ms : s_monkey.worst_ms;
        if (ms > 50.0) {
            (void)fprintf(stderr, "monkey: slow frame %.1f ms on page %d, frame %u/%u, selected %u, anchor %u\n", ms, s.at.page, s.at.file, s.at.frame, s.at.selected, s.at.anchor);
        }
        s_monkey.frames++;
    }
    last = now;
    if (s_monkey.started == 0.0) {
        s_monkey.started = now;
    }
    if (now - s_monkey.started > s_monkey.seconds) {
        nt_app_quit();
    }
}
// #endregion

// #region helpers

/* A file name shortened in the middle, so both its start and its extension stay readable. */
static void short_name(const char *name, char *buf, size_t size) {
    const size_t n = strlen(name);
    if (n < 40) {
        (void)snprintf(buf, size, "%s", name);
    } else {
        (void)snprintf(buf, size, "%.18s...%s", name, name + n - 18);
    }
}

/* The badge's color: a skip, redundant work (CACHE), a failure. */
static const nt_ui_label_style_t *result_style(const nt_gfx_event_t *e) {
    if (e->kind == NT_GFX_EVENT_SKIP) {
        return &k_skip;
    }
    return e->result == NT_GFX_RESULT_CACHE ? &k_warn : &k_bad;
}
// #endregion

// #region visible rows
static bool filtering(void) { return s.at.f.query.kind != FI_Q_NONE || s.at.f.find[0] != '\0' || s.at.f.problems || s.at.f.draws_only || s.at.f.range_end != 0; }

static bool passes(const fi_frame_t *fr, uint32_t i) {
    const nt_gfx_event_t *e = &fr->view.events[i];
    if (s.at.f.range_end != 0 && (fi_row_of(fr, i) < s.at.f.range_lo || fi_row_of(fr, i) >= s.at.f.range_end)) {
        return false;
    }
    if (s.at.view == VIEW_GL && e->kind != NT_GFX_EVENT_BACKEND && e->kind != NT_GFX_EVENT_SKIP) {
        return false;
    }
    if (s.at.f.draws_only && !fi_is_draw(e) && !(e->kind == NT_GFX_EVENT_BACKEND && fi_is_draw_call(e->detail))) {
        return false;
    }
    if (s.at.f.problems && !fi_matches(fr, i, (fi_query_t){.kind = FI_Q_PROBLEM})) {
        return false;
    }
    if (s.at.f.query.kind != FI_Q_NONE && !fi_matches(fr, i, s.at.f.query)) {
        return false;
    }
    if (s.at.f.find[0] != '\0') {
        const char *line = NULL;
        const size_t len = fi_record_text(fr, i, &line);
        return fi_contains_ci(line, len, s.at.f.find);
    }
    return true;
}

static void add_row(uint32_t id, uint16_t depth, uint32_t row) {
    s.vis[s.vis_count] = id;
    s.vis_depth[s.vis_count] = depth;
    s.vis_row[s.vis_count++] = row;
}

/* Logical tree with folded subtrees skipped, or a flat list: raw order, GL calls, or what the filters keep. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void rebuild_rows(void) {
    s.dirty = false;
    s.vis_count = 0;
    if (s.file_count == 0 || !frame_ok(frame_sel())) {
        return;
    }
    const fi_frame_t *fr = frame_sel();
    if (s.at.view == VIEW_LOGICAL && !filtering()) {
        uint32_t skip = UINT32_MAX;
        for (uint32_t r = 0; r < fr->row_count; r++) {
            if (skip != UINT32_MAX && fr->depth[r] > skip) {
                continue;
            }
            skip = s.collapsed[r] != 0 ? fr->depth[r] : UINT32_MAX;
            add_row(fr->row[r], fr->depth[r], r);
        }
    } else if (s.at.view == VIEW_LOGICAL) {
        for (uint32_t r = 0; r < fr->row_count; r++) {
            if (fr->row[r] < FI_NODE_BASE && passes(fr, fr->row[r])) {
                add_row(fr->row[r], 0, FI_NONE);
            }
        }
    } else {
        for (uint32_t i = 0; i < fr->view.count; i++) {
            if (passes(fr, i)) {
                add_row(i, 0, FI_NONE);
            }
        }
    }
}

static uint32_t vis_index_of(uint32_t id) {
    for (uint32_t k = 0; k < s.vis_count; k++) {
        if (s.vis[k] == id) {
            return k;
        }
    }
    return FI_NONE;
}

/* The listed row of the selection, else the listed row nearest to its logical row: a filter that hides the selected
 * record keeps the list at its place rather than at an old scroll offset. */
static uint32_t vis_nearest(const fi_frame_t *fr, uint32_t id) {
    const uint32_t at = vis_index_of(id);
    if (at != FI_NONE || s.vis_count == 0) {
        return at;
    }
    const uint32_t row = fi_row_of(fr, id);
    uint32_t best = 0;
    uint32_t gap = UINT32_MAX;
    for (uint32_t k = 0; k < s.vis_count; k++) {
        const uint32_t r = fi_row_of(fr, s.vis[k]);
        const uint32_t d = r > row ? r - row : row - r;
        best = d < gap ? k : best;
        gap = d < gap ? d : gap;
    }
    return best;
}

/* Rows change under a new filter set: the list keeps the selection in view. */
static void filters_changed(void) {
    s.dirty = true;
    s.follow = s.at.selected != FI_NONE;
}

static void clear_filters(void) {
    s.at.f = (filters_t){0};
    filters_changed();
}

/* A group filter follows its group into the new frame: group numbers are per frame. */
static void select_frame(uint32_t file, uint32_t frame) {
    const fi_frame_t *was = s.at.f.query.kind == FI_Q_GROUP ? frame_sel() : NULL;
    const bool object_elsewhere = s.at.f.query.kind == FI_Q_OBJECT && file != s.at.file; /* handles name objects of one file */
    s.at.file = file;
    s.at.frame = frame;
    s.frame_epoch++;
    s.click_target = 0; /* a row of the old frame */
    const fi_frame_t *fr = frame_sel();
    if (object_elsewhere || s.at.f.range_end != 0) { /* a range number counted rows of the old frame */
        clear_filters();
    }
    if (was != NULL) {
        s.at.f.query.a = frame_ok(fr) ? fi_group_in(fr, was, s.at.f.query.a) : FI_NONE;
        if (s.at.f.query.a == FI_NONE) {
            clear_filters();
        }
    }
    const uint32_t rows = fr->row_count + fr->view.count + 1U;
    free(s.collapsed);
    free(s.vis);
    free(s.vis_row);
    free(s.vis_depth);
    s.collapsed = (uint8_t *)calloc(rows, 1);
    s.vis = (uint32_t *)calloc(rows, sizeof(uint32_t));
    s.vis_row = (uint32_t *)calloc(rows, sizeof(uint32_t));
    s.vis_depth = (uint16_t *)calloc(rows, sizeof(uint16_t));
    NT_ASSERT(s.collapsed != NULL && s.vis != NULL && s.vis_row != NULL && s.vis_depth != NULL);
    /* The snapshot and finished links are long and rarely the question: they start folded. */
    for (uint32_t r = 0; r < fr->row_count; r++) {
        s.collapsed[r] = fr->row[r] == FI_NODE_BASE + FI_NODE_SNAPSHOT || fr->row[r] == FI_NODE_BASE + FI_NODE_PROGRAM_LINKS;
    }
    s.at.selected = FI_NONE;
    s.at.anchor = FI_NONE;
    s.vis_count = 0;
    s.flash = FI_NONE;
    s.dirty = true;
    s.scroll_top = true;
}

/* Selects a row, unfolding its ancestors and lighting it; ends a Shift range. */
static void show_row(uint32_t id) {
    const fi_frame_t *fr = frame_sel();
    for (uint32_t p = fi_parent(fr, id); p != FI_NONE; p = fi_parent(fr, p)) {
        const uint32_t r = fi_row_of(fr, p);
        if (r != FI_NONE) {
            s.collapsed[r] = 0;
        }
    }
    s.at.anchor = FI_NONE;
    s.at.selected = id;
    s.dirty = true;
    s.follow = true;
    s.flash = id;
    s.flash_until = nt_time_now() + 0.8;
}

/* A jump to a record (a link, Enter, Backspace, D/P) opens it in Commands. A record the filters or the view hide
 * clears them, so the jump lands on a row that shows; the place it left keeps them for Back. */
static void select_record(uint32_t id) {
    const fi_frame_t *fr = frame_sel();
    s.jump = true;
    if (id < fr->view.count && !passes(fr, id)) {
        clear_filters();
        s.at.view = VIEW_LOGICAL;
    }
    show_row(id);
    s.at.page = PAGE_COMMANDS;
}

static bool same_query(fi_query_t a, fi_query_t b) { return a.kind == b.kind && a.a == b.a && a.b == b.b; }

static bool same_place(const place_t *a, const place_t *b) {
    const filters_t *x = &a->f;
    const filters_t *y = &b->f;
    return a->page == b->page && a->file == b->file && a->frame == b->frame && a->selected == b->selected && a->anchor == b->anchor && a->view == b->view && same_query(x->query, y->query) &&
           strcmp(x->find, y->find) == 0 && x->draws_only == y->draws_only && x->problems == y->problems && x->range_lo == y->range_lo && x->range_end == y->range_end;
}

/* A new jump drops the places Forward would return to. */
static void push_place(const place_t *p) {
    if (s.history_count == HISTORY) {
        memmove(s.history, s.history + 1, (HISTORY - 1U) * sizeof(place_t));
        s.history_count--;
    }
    s.history[s.history_count++] = *p;
    s.future_count = 0;
}

static void go_to(const place_t *p) {
    if (p->file != s.at.file || p->frame != s.at.frame) {
        select_frame(p->file, p->frame);
    }
    s.at = *p;
    s.at.selected = FI_NONE;
    filters_changed();
    if (p->selected != FI_NONE && frame_ok(frame_sel())) {
        show_row(p->selected);
    }
    s.at.anchor = p->anchor;
}

/* History holds file and frame numbers: closing a file drops it (close_file). */
static void go_back(void) {
    if (s.history_count > 0) {
        s.future[s.future_count++] = s.at;
        go_to(&s.history[--s.history_count]);
    }
}

static void go_forward(void) {
    if (s.future_count > 0) {
        s.history[s.history_count++] = s.at;
        go_to(&s.future[--s.future_count]);
    }
}

/* Fold every operation and group, leaving the frame's phases open: the list then reads as an outline. */
static void fold_all(bool fold) {
    const fi_frame_t *fr = frame_sel();
    for (uint32_t r = 0; r < fr->row_count; r++) {
        const uint32_t id = fr->row[r];
        const bool phase = id >= FI_NODE_BASE && id != FI_NODE_BASE + FI_NODE_SNAPSHOT && id != FI_NODE_BASE + FI_NODE_PROGRAM_LINKS;
        s.collapsed[r] = phase ? 0U : (uint8_t)(fold || id == FI_NODE_BASE + FI_NODE_SNAPSHOT || id == FI_NODE_BASE + FI_NODE_PROGRAM_LINKS);
    }
    s.dirty = true;
}

/* Filters Commands to exactly the records a number counted: the logical rows lo..end of a Shift range (end 0: the
 * frame), no other filter, and the logical view (the GL-calls view would hide the requests it counts). */
static void apply_query(fi_query_t q, const char *label, uint32_t lo, uint32_t end) {
    s.at.f = (filters_t){.query = q, .range_lo = lo, .range_end = end};
    (void)snprintf(s.at.f.label, sizeof(s.at.f.label), "%s", label);
    s.at.page = PAGE_COMMANDS;
    s.at.view = VIEW_LOGICAL;
    filters_changed();
}

/* B on any page makes the selected frame the base A; on the base itself it clears it. */
static void toggle_base(void) {
    if (s.base_file == s.at.file && s.base_frame == s.at.frame) {
        s.base_file = FI_NONE;
    } else if (frame_ok(frame_sel())) {
        s.base_file = s.at.file;
        s.base_frame = s.at.frame;
    }
}
// #endregion

// #region files
static void add_file(const char *path) {
    if (s.file_count == MAX_FILES) {
        nt_log_error("frame_inspector: %d files are open; close one first", MAX_FILES);
        return;
    }
    fi_file_t *file = &s.files[s.file_count];
    if (!fi_file_open(file, path)) {
        nt_log_error("frame_inspector: cannot read %s", path);
    } else if (file->frame_count == 0) {
        nt_log_error("frame_inspector: %s holds no capture", path);
        fi_file_close(file);
    } else if (++s.file_count == 1) {
        select_frame(0, 0);
        s.at.page = PAGE_COMMANDS;
    }
}

/* Runs between frames: the dialog blocks the loop until it closes. */
static void open_files(void) {
    static char paths[16384];
    const uint32_t n = nt_file_dialog_open("Open capture files", "*.txt", paths, sizeof(paths));
    const char *p = paths;
    for (uint32_t k = 0; k < n; k++) {
        add_file(p);
        p += strlen(p) + 1U;
    }
}

/* Closing another file keeps the selection; closing this one opens the first frame left. History names
 * files by number, so it goes. */
static void close_file(uint32_t f) {
    const bool current = s.at.file == f;
    fi_file_close(&s.files[f]);
    memmove(&s.files[f], &s.files[f + 1U], (s.file_count - f - 1U) * sizeof(fi_file_t));
    s.file_count--;
    s.history_count = 0;
    s.future_count = 0;
    s.base_file = s.base_file == f ? FI_NONE : s.base_file - (s.base_file != FI_NONE && s.base_file > f ? 1U : 0U);
    s_cmp.base_file = FI_NONE; /* a file opened later takes the closed one's numbers */
    if (!current) {
        s.at.file -= s.at.file > f ? 1U : 0U;
        return;
    }
    clear_filters();
    if (s.file_count > 0) {
        select_frame(0, 0);
    }
}
// #endregion

// #region widgets
/* Positional ids count from a scope's seed, as ImGui's PushID: an item that comes and goes shifts only the ids
 * after it in its scope. */
static void id_scope(uint32_t seed) {
    s.id_seed = nt_ui_fmix_id(0x51A7E001U, seed); /* salted: a scope named as a list never takes the list's row ids */
    s.cell_seq = 0;
}

static uint32_t next_id(void) { return nt_ui_fmix_id(s.id_seed, ++s.cell_seq); }

static void text(const char *t, const nt_ui_label_style_t *style) { nt_ui_label(s_ctx, NT_UI_DATA_LAYER(LAYER_TEXT), t, style); }

static void textf(const nt_ui_label_style_t *style, const char *fmt, ...) NT_PRINTF_ATTR(2, 3);
static void textf(const nt_ui_label_style_t *style, const char *fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    text(buf, style);
}

/* Text that wraps at its container's width: the record panel and the pages never cut a sentence. */
static void para(const nt_ui_label_style_t *style, const char *fmt, ...) NT_PRINTF_ATTR(2, 3);
static void para(const nt_ui_label_style_t *style, const char *fmt, ...) {
    char buf[640];
    va_list args;
    va_start(args, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    nt_ui_label_style_t wrap = *style;
    wrap.wrap_mode = CLAY_TEXT_WRAP_WORDS;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) { text(buf, &wrap); }
}

#define ROW_(gap) CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = (gap), .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}})
#define COLUMN_(gap) CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (gap)}})
#define CELL_(w) CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIT(0)}}})

static void script_seen(uint32_t id, const char *text);

/* Every clickable item steps its id here: its text finds it for --script, and while hovered the status line says
 * what a click on it does. */
static nt_ui_interaction_t vitem(uint32_t id, const char *text, const char *hint, va_list args) NT_PRINTF_ATTR(3, 0);
static nt_ui_interaction_t vitem(uint32_t id, const char *text, const char *hint, va_list args) {
    const nt_ui_interaction_t ev = nt_ui_step(s_ctx, id, NULL);
    script_seen(id, text);
    if (ev.hovered) {
        (void)vsnprintf(s.hint, sizeof(s.hint), hint, args);
    }
    return ev;
}

static nt_ui_interaction_t item(uint32_t id, const char *text, const char *hint, ...) NT_PRINTF_ATTR(3, 4);
static nt_ui_interaction_t item(uint32_t id, const char *text, const char *hint, ...) {
    va_list args;
    va_start(args, hint);
    const nt_ui_interaction_t ev = vitem(id, text, hint, args);
    va_end(args);
    return ev;
}

/* A boxed word: a toggle or a page button, amber while on; also the body of links (k_link text). */
static nt_ui_interaction_t boxed(const char *label, const nt_ui_label_style_t *style, bool active, const char *hint, ...) NT_PRINTF_ATTR(4, 5);
static nt_ui_interaction_t boxed(const char *label, const nt_ui_label_style_t *style, bool active, const char *hint, ...) {
    const uint32_t id = next_id();
    va_list args;
    va_start(args, hint);
    const nt_ui_interaction_t ev = vitem(id, label, hint, args);
    va_end(args);
    CLAY({.id = (Clay_ElementId){.id = id}, .layout = {.padding = {6, 6, 2, 2}}, .backgroundColor = active ? k_select : (ev.hovered ? k_hover : k_panel), .cornerRadius = CLAY_CORNER_RADIUS(3)}) {
        text(label, style);
    }
    return ev;
}

static bool button(const char *label, const nt_ui_label_style_t *style, bool active, const char *hint) { return boxed(label, style, active, "click: %s", hint).clicked; }

/* A zero where links stand: dim, no link, padded as a link so a column stays aligned. */
static void no_link(const char *label) {
    CLAY({.layout = {.padding = {6, 6, 2, 2}}}) { text(label, &k_dim); }
}

/* Whether a row click repeats the last one on the same target within 0.5 s (the Windows default). Keyed by frame
 * or record rather than nt_ui's per-widget double-click: a track spans many frames, and list rows recycle ids. */
enum { CLICK_FRAME = 1, CLICK_RECORD }; /* double_click targets: the tag in the top 3 bits */
#define CLICK_TAG(tag) ((uint64_t)(tag) << 61U)

static bool double_click(uint64_t target) {
    const double now = nt_time_now();
    const bool again = s.click_target == target && now - s.click_time < 0.5;
    s.click_target = again ? 0U : target;
    s.click_time = now;
    return again;
}

/* A link that names one record: opens it in Commands. */
static void record_link(const char *label, uint32_t record) {
    if (boxed(label, &k_link, false, "click: open @%u in Commands", record).clicked) {
        select_record(record);
    }
}

/* A record link that takes its line's width and wraps: the record panel's lines. */
static void record_line(const char *label, uint32_t record) {
    const uint32_t id = next_id();
    const nt_ui_interaction_t ev = item(id, label, "click: open @%u in Commands", record);
    CLAY({.id = (Clay_ElementId){.id = id}, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {4, 4, 1, 1}}, .backgroundColor = ev.hovered ? k_hover : k_panel}) {
        text(label, &k_link_wrap);
    }
    if (ev.clicked) {
        select_record(record);
    }
}

/* What an object filter shows, as its link says. */
static void naming(const fi_frame_t *fr, uint32_t kind, uint32_t object, char *out, size_t size) {
    char alias[FI_ALIAS_LEN];
    fi_alias_text(fr, kind, object, alias, sizeof(alias));
    (void)snprintf(out, size, "records naming %s", alias);
}

/* A link that counts records: filters Commands to them, inside the logical rows lo..end of a Shift range (end 0:
 * the whole frame); amber while it is the filter. A zero is no link. */
static void query_link(const char *label, fi_query_t q, uint64_t records, const char *meaning, uint32_t lo, uint32_t end) {
    if (records == 0) {
        no_link(label);
        return;
    }
    const bool on = same_query(s.at.f.query, q) && s.at.f.range_lo == lo && s.at.f.range_end == end;
    if (boxed(label, &k_link, on, "click: show its %llu record%s in Commands: %s", (unsigned long long)records, records == 1 ? "" : "s", meaning).clicked) {
        s.jump = true;
        apply_query(q, meaning, lo, end);
    }
}

/* A number that filters the tree to the records it counts. */
static void number(fi_query_t q, uint64_t value, const char *meaning) {
    char buf[32];
    (void)snprintf(buf, sizeof(buf), "%llu", (unsigned long long)value);
    query_link(buf, q, fi_cell(frame_sel(), q).n, meaning, 0, 0);
}

/* A sentence that filters the tree to the records it describes, then plain words that may carry a kind's color. */
static void insight(fi_query_t q, const char *link, const char *after, const nt_ui_label_style_t *after_style) {
    char meaning[256];
    (void)snprintf(meaning, sizeof(meaning), "%s%s", link, after != NULL ? after : "");
    ROW_(0) {
        query_link(link, q, fi_cell(frame_sel(), q).n, meaning, 0, 0);
        if (after != NULL) {
            para(after_style, "%s", after); /* wraps rather than squeeze the row */
        }
    }
}
// #endregion

// #region frame tracks
static const char *const k_track_names[TRACK_COUNT] = {"GL draw calls", "GL calls", "upload KiB", "records"};

static uint64_t track_value(const fi_frame_t *fr, track_t t) {
    if (!frame_ok(fr)) {
        return 0;
    }
    switch (t) {
    case TRACK_DRAW_CALLS:
        return fr->summary.draw_calls.n;
    case TRACK_GL_CALLS:
        return fr->summary.gl_any.n;
    case TRACK_UPLOAD:
        return (fr->summary.upload[2].sum + 1023U) / 1024U;
    case TRACK_RECORDS:
        return fr->view.count;
    case TRACK_COUNT:
        break;
    }
    return 0;
}

static void declare_file_header(uint32_t f) {
    const fi_file_t *file = &s.files[f];
    char name[64];
    short_name(file->name, name, sizeof(name));
    ROW_(8) {
        if (button("x", &k_text, false, "close the file")) {
            s.close_file = f;
        }
        text(name, &k_head);
        const fi_frame_t *first = &file->frames[0];
        const fi_frame_t *last = &file->frames[file->frame_count - 1U];
        textf(&k_dim, "%s  %u frame%s  (sequence %llu..%llu)", frame_ok(first) && first->view.platform == NT_GFX_CAPTURE_WEB ? "web" : "native", file->frame_count, file->frame_count == 1 ? "" : "s",
              (unsigned long long)first->view.counters.frame_sequence, (unsigned long long)last->view.counters.frame_sequence);
    }
}

/* The frame axis shared by every track of every file: frame k sits in the same column in all files. */
static uint32_t axis_frames(void) {
    uint32_t most = 1;
    for (uint32_t f = 0; f < s.file_count; f++) {
        most = s.files[f].frame_count > most ? s.files[f].frame_count : most;
    }
    return most;
}

/* The axis shows from one frame to all of them, from any point; `fit` keeps all of them as files come and go. */
static void axis_clamp(void) {
    const double most = (double)axis_frames();
    s.axis_count = s.axis_fit || s.axis_count > most ? most : s.axis_count;
    s.axis_count = s.axis_count < 1.0 ? 1.0 : s.axis_count;
    s.axis_first = s.axis_fit ? 0.0 : s.axis_first;
}

/* The start the axis rests at: from the first frame to the one that shows the last frame at the right edge. */
static double axis_hold(double first) {
    const double last = (double)axis_frames() - s.axis_count;
    first = first > last ? last : first;
    return first < 0.0 ? 0.0 : first;
}

/* Past either end a pan meets resistance and shows the empty space there; released, the axis springs back. */
static double axis_overscroll(double first) {
    const double held = axis_hold(first);
    double over = (first - held) * 0.35;
    over = over > s.axis_count * 0.25 ? s.axis_count * 0.25 : over;
    over = over < -s.axis_count * 0.25 ? -s.axis_count * 0.25 : over;
    return held + over;
}

static void axis_settle(void) {
    if (s.axis_dragged) {
        return;
    }
    const double held = axis_hold(s.axis_first);
    const double k = (double)g_nt_app.dt * 14.0;
    s.axis_first += (held - s.axis_first) * (k < 1.0 ? k : 1.0);
    const double left = held - s.axis_first;
    s.axis_first = left < 0.002 && left > -0.002 ? held : s.axis_first;
}

static uint32_t track_id(uint32_t f, track_t t) { return nt_ui_fmix_id(0x7A3C0001U, (f * TRACK_COUNT) + (uint32_t)t + 1U); }

/* A frame column's width share: under 1 in sum, or Clay would squeeze a row that overflows by a rounding. */
#define SHARE_ 0.999

/* Frames per column: a column is at least 2 px, and every track of every file shares a column budget, since
 * Clay has a fixed element count. */
static uint32_t axis_step(float width) {
    const double frame_w = (double)width * SHARE_ / s.axis_count;
    const double budget = (double)width / (3000.0 / (TRACK_COUNT * s.file_count));
    const double min_w = budget > 2.0 ? budget : 2.0;
    return frame_w >= min_w ? 1U : (uint32_t)(min_w / frame_w) + 1U;
}

/* The frame of a column whose bar it draws: the largest of the column's frames, so a spike never disappears. */
static uint32_t column_pick(const fi_file_t *file, track_t t, uint32_t first, uint32_t step) {
    uint32_t pick = first;
    for (uint32_t j = first; j < first + step && j < file->frame_count; j++) {
        pick = track_value(&file->frames[j], t) > track_value(&file->frames[pick], t) ? j : pick;
    }
    return pick;
}

/* Enter or a double-click on a frame: the selected frame in Commands. */
static void open_frame(void) {
    s.jump = true;
    s.at.page = PAGE_COMMANDS;
}

/* A click selects a frame; a double-click opens it. */
static void pick_frame(uint32_t f, uint32_t k) {
    if (f != s.at.file || k != s.at.frame) {
        s.jump = true;
        select_frame(f, k); /* it forgets the last click: its rows are gone */
    }
    if (double_click(CLICK_TAG(CLICK_FRAME) | ((uint64_t)f << 32U) | k)) {
        open_frame();
    }
}

/* Input for the axis before any track draws, so every track shows the same axis: the wheel over the tracks
 * zooms around the cursor, Shift+wheel or a sideways wheel pans, a drag on a track pans, a click picks. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void tracks_input(void) {
    const nt_ui_bbox_t box = nt_ui_get_bbox(s_ctx, track_id(0, TRACK_DRAW_CALLS));
    if (!box.found || box.width <= 0.0F) {
        return;
    }
    const nt_pointer_t *pointer = frame_pointer();
    double at = ((double)pointer->x - (double)box.x) / ((double)box.width * SHARE_);
    at = at < 0.0 ? 0.0 : (at > 1.0 ? 1.0 : at); // NOLINT(readability-avoid-nested-conditional-operator)
    if (s.track_wheel != 0.0F) {
        const double cursor = s.axis_first + (at * s.axis_count);
        s.axis_fit = false;
        s.axis_count *= pow(1.25, (double)s.track_wheel); /* a notch is a fifth; a touchpad's fraction is less */
        axis_clamp();
        s.axis_first = cursor - (at * s.axis_count);
    }
    if (s.track_pan != 0.0F) {
        const double tenth = s.axis_count / 10.0;
        s.axis_fit = false;
        s.axis_first = axis_overscroll(s.axis_first + ((double)s.track_pan * (tenth > 1.0 ? tenth : 1.0)));
    }
    const double frame_w = (double)box.width * SHARE_ / s.axis_count;
    const uint32_t step = axis_step(box.width);
    s.hover_file = FI_NONE;
    for (uint32_t f = 0; f < s.file_count; f++) {
        for (int t = 0; t < TRACK_COUNT; t++) {
            const uint32_t id = track_id(f, (track_t)t);
            const nt_ui_interaction_t ev = nt_ui_step(s_ctx, id, NULL); /* a canvas: its hint names the frame under the pointer */
            script_seen(id, k_track_names[t]);
            if (ev.pressed_now) {
                s.drag_first = s.axis_first;
            }
            if (ev.pressed) {
                s.axis_fit = false;
                s.axis_first = axis_overscroll(s.drag_first - ((double)ev.drag_dx / frame_w));
                s.axis_dragged = true;
            }
            const double pointed = s.axis_first + (((double)ev.pos[0] - (double)box.x) / frame_w);
            if (!(ev.hovered || ev.clicked) || pointed < 0.0 || (uint32_t)pointed >= s.files[f].frame_count) {
                continue;
            }
            const uint32_t k = column_pick(&s.files[f], (track_t)t, ((uint32_t)pointed / step) * step, step);
            s.hover_file = ev.hovered ? f : s.hover_file;
            s.hover_frame = ev.hovered ? k : s.hover_frame;
            if (ev.hovered) {
                const fi_frame_t *fr = &s.files[f].frames[k];
                (void)snprintf(s.hint, sizeof(s.hint), "frame %llu: %llu GL draw calls, %llu GL calls, %llu KiB uploaded, %u records   click: select it; double-click: open it in Commands; drag: pan",
                               (unsigned long long)fr->view.counters.frame_sequence, (unsigned long long)track_value(fr, TRACK_DRAW_CALLS), (unsigned long long)track_value(fr, TRACK_GL_CALLS),
                               (unsigned long long)track_value(fr, TRACK_UPLOAD), fr->view.count);
            }
            if (ev.clicked && ev.drag_dx < 3.0F && ev.drag_dx > -3.0F) {
                pick_frame(f, k);
            }
        }
    }
}

/* The scrollbar under the tracks: its thumb is the part of the frames that shows. Drag the thumb, or press
 * beside it to centre the axis there. Returns the thumb as shares of the strip. */
static void strip_input(float *thumb_x, float *thumb_w) {
    const uint32_t id = nt_ui_id("axis_strip");
    const nt_ui_bbox_t box = nt_ui_get_bbox(s_ctx, id);
    const nt_ui_interaction_t ev = item(id, "strip", "drag the thumb: pan the frames; click beside it: centre there");
    const double most = (double)axis_frames();
    const double first = axis_hold(s.axis_first);
    const float width = box.found && box.width > 0.0F ? box.width : 1.0F;
    *thumb_w = (float)(s.axis_count / most);
    *thumb_w = *thumb_w * width > 8.0F || !box.found ? *thumb_w : 8.0F / width; /* at least 8 px, once the width is known */
    *thumb_w = *thumb_w < 1.0F ? *thumb_w : 1.0F;
    *thumb_x = (float)(first / most);
    *thumb_x = *thumb_x + *thumb_w > 1.0F ? 1.0F - *thumb_w : *thumb_x;
    *thumb_x = *thumb_x > 0.0F ? *thumb_x : 0.0F;
    if (!box.found) {
        return;
    }
    const double at = ((double)ev.pos[0] - (double)box.x) / (double)width * most;
    if (ev.pressed_now) {
        const float x = (ev.pos[0] - box.x) / width;
        s.strip_grab = x >= *thumb_x && x <= *thumb_x + *thumb_w ? at - first : s.axis_count / 2.0;
    }
    if (ev.pressed) {
        s.axis_fit = false;
        s.axis_first = axis_hold(at - s.strip_grab);
        s.axis_dragged = true;
    }
}

/* The label cells in front of every track and of the strip, so they all start at one x. */
static void track_labels(const char *name, const char *value, const nt_ui_label_style_t *value_style, const char *max) {
    CELL_(LABEL_NAME_W) { text(name, &k_dim); }
    CELL_(LABEL_VALUE_W) { text(value, value_style); }
    CELL_(LABEL_MAX_W) { text(max, &k_dim); }
}

/* One track, profiler style: the visible frames side by side over the width, each a filled column whose
 * height is the metric against its maximum over all files. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_track(uint32_t f, track_t t, uint64_t max, uint32_t step) {
    NT_ASSERT(t < TRACK_COUNT);
    const fi_file_t *file = &s.files[f];
    const uint32_t hovered = s.hover_file == f ? s.hover_frame : FI_NONE;
    uint32_t at = f == s.at.file ? s.at.frame : FI_NONE;
    at = hovered != FI_NONE ? hovered : at;
    char value[24] = "";
    char most[32];
    if (at != FI_NONE) {
        (void)snprintf(value, sizeof(value), "%llu", (unsigned long long)track_value(&file->frames[at], t));
    }
    (void)snprintf(most, sizeof(most), "max %llu", (unsigned long long)max);
    const nt_ui_bbox_t box = nt_ui_get_bbox(s_ctx, track_id(f, t));
    const float width = box.found ? box.width : s.fb_w - TRACK_LABEL_W;
    const double from_frame = s.axis_first;
    const double to_frame = s.axis_first + s.axis_count;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = LABEL_GAP, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        track_labels(k_track_names[t], value, hovered != FI_NONE ? &k_head : &k_text, most);
        /* No clip: Clay counts every clip as a scroll container and has few. Columns hold `step` frames from a
         * multiple of step, the first and last cut to the part that shows. Their widths are shares of the track,
         * not pixels from the last layout: a pixel width from a wider frame (the first one, a shrinking window)
         * would hold the track open. */
        CLAY({.id = (Clay_ElementId){.id = track_id(f, t)},
              .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(TRACK_H)}, .childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}},
              .backgroundColor = k_bg}) {
            if (from_frame < 0.0) { /* overscrolled past the first frame: the empty space before it */
                const double gap = -from_frame / s.axis_count * SHARE_;
                CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT((float)(gap < SHARE_ ? gap : SHARE_)), CLAY_SIZING_FIXED(TRACK_H)}}}) {}
            }
            const uint32_t start = from_frame > 0.0 ? (uint32_t)from_frame : 0U;
            for (uint32_t k = (start / step) * step; k < file->frame_count && (double)k < to_frame; k += step) {
                const double lo = (double)k > from_frame ? (double)k : from_frame;
                const double hi = (double)(k + step) < to_frame ? (double)(k + step) : to_frame;
                const float share = (float)((hi - lo) / s.axis_count * SHARE_);
                const float column = share * width;
                if (share <= 0.0F) {
                    continue;
                }
                const uint32_t pick = column_pick(file, t, k, step);
                bool bad = false;
                bool warn = false;
                bool sel = false;
                bool base = false;
                bool hot = false;
                for (uint32_t j = k; j < k + step && j < file->frame_count; j++) {
                    const fi_frame_t *fr = &file->frames[j];
                    bad |= !frame_ok(fr) || fr->error != NULL;
                    warn |= frame_ok(fr) && (fr->merge_mismatch != FI_NONE || fr->view.overflow);
                    sel |= f == s.at.file && j == s.at.frame;
                    base |= f == s.base_file && j == s.base_frame;
                    hot |= j == hovered;
                }
                Clay_Color color = hot ? k_hover_bar : k_bar;
                color = warn ? k_bar_warn : color;
                color = bad ? k_bar_bad : color;
                color = base ? k_bar_base : color;
                color = sel ? k_bar_sel : color;
                const float gap = column >= 6.0F ? 1.0F : 0.0F;
                const bool label = column >= 34.0F; /* wide columns print their value over the bar */
                const float room = label ? TRACK_H - 16.0F : TRACK_H;
                const float h = bad ? room : 2.0F + ((room - 2.0F) * (float)track_value(&file->frames[pick], t) / (float)(max > 0 ? max : 1));
                CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(share), CLAY_SIZING_FIXED(TRACK_H)},
                                 .padding = {.right = (uint16_t)gap},
                                 .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                 .childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}},
                      .backgroundColor = hot ? k_hover : k_bg}) {
                    if (label) {
                        textf(sel ? &k_head : &k_dim, "%llu", (unsigned long long)track_value(&file->frames[pick], t));
                    }
                    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(h)}}, .backgroundColor = color}) {}
                }
            }
        }
    }
}

static void declare_strip(float thumb_x, float thumb_w) {
    const double first = axis_hold(s.axis_first);
    char range[32];
    (void)snprintf(range, sizeof(range), "%u..%u of %u", (uint32_t)first + 1U, (uint32_t)(first + s.axis_count + 0.5), axis_frames());
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = LABEL_GAP, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        track_labels(range, "", &k_dim, "");
        CLAY({.id = (Clay_ElementId){.id = nt_ui_id("axis_strip")},
              .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(12)}},
              .backgroundColor = k_bg,
              .cornerRadius = CLAY_CORNER_RADIUS(3)}) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(thumb_x), CLAY_SIZING_FIXED(12)}}}) {}
            CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(thumb_w), CLAY_SIZING_FIXED(12)}}, .backgroundColor = s.axis_dragged ? k_hover_bar : k_bar, .cornerRadius = CLAY_CORNER_RADIUS(3)}) {}
        }
    }
}

/* Every frame as a row: the numbers to compare at a glance when there are not too many frames. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_frame_table(void) {
    static const float k_w[] = {60, 70, 130, 70, 80, 90, 110, 80};
    static const char *const k_heads[] = {"pos", "frame", "GL draw calls", "requests", "merged", "GL calls", "upload KiB", "problems"};
    CLAY({.layout = {.padding = {0, 0, 12, 2}}}) { text("All frames (click: select, double-click or Enter: open in Commands)", &k_head); }
    ROW_(4) {
        for (uint32_t c = 0; c < sizeof(k_w) / sizeof(k_w[0]); c++) {
            CELL_(k_w[c]) { text(k_heads[c], &k_dim); }
        }
    }
    char name[64];
    for (uint32_t f = 0; f < s.file_count; f++) {
        short_name(s.files[f].name, name, sizeof(name));
        text(name, &k_head);
        for (uint32_t k = 0; k < s.files[f].frame_count; k++) {
            const fi_frame_t *fr = &s.files[f].frames[k];
            const uint32_t id = next_id();
            char what[32];
            (void)snprintf(what, sizeof(what), "frame %llu", (unsigned long long)fr->view.counters.frame_sequence);
            const nt_ui_interaction_t ev = item(id, what, "click: select %s; double-click or Enter: open it in Commands", what);
            if (ev.clicked) {
                pick_frame(f, k);
            }
            const bool sel = f == s.at.file && k == s.at.frame;
            const nt_ui_label_style_t *style = sel ? &k_head : &k_text;
            CLAY({.id = (Clay_ElementId){.id = id}, .layout = {.childGap = 4}, .backgroundColor = sel ? k_select : (ev.hovered ? k_hover : k_panel)}) {
                CELL_(k_w[0]) { textf(style, "%u%s", k + 1U, f == s.base_file && k == s.base_frame ? " A" : ""); }
                CELL_(k_w[1]) { textf(style, "%llu", (unsigned long long)fr->view.counters.frame_sequence); }
                if (!frame_ok(fr)) {
                    textf(&k_bad, "rejected: %s", fr->error != NULL ? fr->error : "?");
                } else {
                    CELL_(k_w[2]) { textf(style, "%llu", (unsigned long long)fr->summary.draw_calls.n); }
                    CELL_(k_w[3]) { textf(style, "%llu", (unsigned long long)fr->summary.vertices.n); }
                    CELL_(k_w[4]) { textf(style, "%llu", (unsigned long long)fr->summary.merged.n); }
                    CELL_(k_w[5]) { textf(style, "%llu", (unsigned long long)fr->summary.gl_any.n); }
                    CELL_(k_w[6]) { textf(style, "%.1f", (double)fr->summary.upload[2].sum / 1024.0); }
                    CELL_(k_w[7]) { textf(fr->summary.problems.n > 0 ? &k_bad : style, "%llu", (unsigned long long)fr->summary.problems.n); }
                }
            }
        }
    }
}

/* Frames: the tracks and their scrollbar stay put above the frame table, which scrolls: a scroll around the
 * tracks would take a drag that drifts vertically away from the axis. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_frames(void) {
    uint64_t max[TRACK_COUNT] = {0};
    for (uint32_t f = 0; f < s.file_count; f++) {
        for (uint32_t k = 0; k < s.files[f].frame_count; k++) {
            for (int t = 0; t < TRACK_COUNT; t++) {
                const uint64_t v = track_value(&s.files[f].frames[k], (track_t)t);
                max[t] = v > max[t] ? v : max[t];
            }
        }
    }
    axis_clamp();
    s.axis_dragged = false;
    float thumb_x = 0.0F;
    float thumb_w = 1.0F;
    tracks_input();
    strip_input(&thumb_x, &thumb_w);
    const nt_ui_bbox_t box = nt_ui_get_bbox(s_ctx, track_id(0, TRACK_DRAW_CALLS));
    const uint32_t step = axis_step(box.found && box.width > 0.0F ? box.width : s.fb_w - TRACK_LABEL_W);
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = CLAY_PADDING_ALL(8), .childGap = 4}, .backgroundColor = k_panel}) {
        ROW_(10) {
            if (s.file_count > 0) {
                text("files align by position in the file", &k_dim);
                if (button("fit", &k_text, s.axis_fit, "show every frame, as files come and go")) {
                    s.axis_fit = true;
                }
                text("blue: current   green: base A of Compare   red: rejected   orange: overflow or merge rule stale", &k_dim);
                const bool is_base = s.base_file == s.at.file && s.base_frame == s.at.frame;
                if (button(is_base ? "clear base (B)" : "set base (B)", &k_text, is_base, is_base ? "clear Compare's base frame A" : "make this frame Compare's base frame A")) {
                    toggle_base();
                }
            } else {
                text("Open a capture file (ntcapture text, one or more frames).", &k_dim);
            }
        }
        CLAY({.id = CLAY_ID("tracks"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}}) {
            for (uint32_t f = 0; f < s.file_count; f++) {
                declare_file_header(f);
                for (int t = 0; t < TRACK_COUNT; t++) {
                    declare_track(f, (track_t)t, max[t], step);
                }
            }
            if (s.file_count > 0) {
                declare_strip(thumb_x, thumb_w);
            }
        }
        axis_settle();
        uint32_t frames = 0;
        for (uint32_t f = 0; f < s.file_count; f++) {
            frames += s.files[f].frame_count;
        }
        if (frames <= 200U) {
            const nt_ui_scroll_style_t scroll = nt_ui_scroll_style_defaults();
            nt_ui_scroll_begin(s_ctx, NULL, nt_ui_id("frames"), &scroll,
                               &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}});
            declare_frame_table();
            nt_ui_scroll_end(s_ctx);
        }
    }
}
// #endregion

// #region tree
/* Spector's colors: state changes green, redundant work orange (CACHE, backend SKIP), failures red;
 * draws and clears get a blue background (row_background). */
static const nt_ui_label_style_t *row_style(const fi_frame_t *fr, uint32_t id) {
    if (id >= FI_NODE_BASE) {
        return &k_head;
    }
    const nt_gfx_event_t *e = &fr->view.events[id];
    if (fi_matches(fr, id, (fi_query_t){.kind = FI_Q_PROBLEM})) {
        return &k_bad;
    }
    switch (e->kind) {
    case NT_GFX_EVENT_OP:
        if (e->result == NT_GFX_RESULT_CACHE) {
            return &k_warn;
        }
        return fi_is_draw(e) ? &k_head : &k_state;
    case NT_GFX_EVENT_SKIP:
        return &k_skip;
    case NT_GFX_EVENT_BACKEND:
        return &k_backend;
    case NT_GFX_EVENT_NOTE:
    case NT_GFX_EVENT_NOTE_FIELD:
        return &k_note;
    case NT_GFX_EVENT_MARKER_PUSH:
    case NT_GFX_EVENT_MARKER_POP:
        return &k_marker;
    default:
        return &k_dim;
    }
}

static bool draws_pixels(const fi_frame_t *fr, uint32_t id) {
    const nt_gfx_event_t *e = &fr->view.events[id];
    return id < fr->view.count && (fi_is_draw(e) || (e->kind == NT_GFX_EVENT_OP && e->operation == NT_GFX_OP_CLEAR));
}

/* Where Enter or a double-click on a record goes: the draw it joined, else the record that broke its merge. */
static uint32_t follow_target(const fi_frame_t *fr, uint32_t id) {
    if (id >= fr->view.count) {
        return FI_NONE;
    }
    const uint32_t joined = fi_joined(fr, id);
    return joined != FI_NONE ? joined : fr->cause[id];
}

/* A row's name: @N for a record, the node's name for a phase. */
static void row_name(uint32_t id, char *buf, size_t size) {
    if (id == FI_NONE) {
        (void)snprintf(buf, size, "none");
    } else if (id >= FI_NODE_BASE) {
        (void)snprintf(buf, size, "%s", fi_node_name((fi_node_t)(id - FI_NODE_BASE)));
    } else {
        (void)snprintf(buf, size, "@%u", id);
    }
}

/* The row text after its indentation; a folded group tells what it holds. */
static void row_label(const fi_frame_t *fr, uint32_t k, char *buf, size_t size) {
    const uint32_t id = s.vis[k];
    const int indent = 2 * (int)s.vis_depth[k];
    if (id >= FI_NODE_BASE) {
        if (id == FI_NODE_BASE + FI_NODE_FRAME) {
            (void)snprintf(buf, size, "%*sframe %llu  (%s, %u records)", indent, "", (unsigned long long)fr->view.counters.frame_sequence, fr->view.platform == NT_GFX_CAPTURE_WEB ? "web" : "native",
                           fr->view.count);
        } else {
            (void)snprintf(buf, size, "%*s%s", indent, "", fi_node_name((fi_node_t)(id - FI_NODE_BASE)));
        }
        return;
    }
    char body[512];
    fi_row_text(fr, id, body, sizeof(body));
    const int n = snprintf(buf, size, "%*s%s", indent, "", body);
    const nt_gfx_event_t *e = &fr->view.events[id];
    const bool group = e->kind == NT_GFX_EVENT_NOTE || e->kind == NT_GFX_EVENT_MARKER_PUSH;
    const fi_tally_t t = fi_tally(fr, id);
    if (group && t.draws > 0 && n > 0 && (size_t)n < size) {
        (void)snprintf(buf + n, size - (size_t)n, "   %u draw request%s -> %u GL draw call%s, %u merged", t.draws, t.draws == 1 ? "" : "s", t.gl_draws, t.gl_draws == 1 ? "" : "s", t.merged);
    } else if (fr->brk[id] != FI_BREAK_NONE && n > 0 && (size_t)n < size) {
        (void)snprintf(buf + n, size - (size_t)n, "   new GL draw: %s", fi_break_name((fi_break_t)fr->brk[id]));
    }
}

/* The whole frame in one strip, as RenderDoc's timeline bar: a column per slice of records, tall where a GL draw
 * was issued, short where draws merged, red at a problem; group bands alternate; the selection is amber. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_timeline(const fi_frame_t *fr) {
    enum { ISSUED = 1, MERGED = 2, PROBLEM = 4, MAX_COLUMNS = 1024 };
    static uint8_t flags[MAX_COLUMNS];
    static uint32_t targets[MAX_COLUMNS];
    static uint32_t cached_epoch;
    static uint32_t cached_columns;
    const uint32_t n = fr->view.count;
    const float width = s.fb_w - (float)SIDE_W - 40.0F;
    uint32_t columns = width > 3.0F ? (uint32_t)(width / 3.0F) : 0U;
    columns = columns < n ? columns : n;
    columns = columns < MAX_COLUMNS ? columns : MAX_COLUMNS;
    if (columns == 0) {
        return;
    }
    if (cached_epoch != s.frame_epoch || cached_columns != columns) { /* one pass over the records per frame and width */
        cached_epoch = s.frame_epoch;
        cached_columns = columns;
        for (uint32_t c = 0; c < columns; c++) {
            const uint32_t from = (uint32_t)(((uint64_t)c * n) / columns);
            const uint32_t to = (uint32_t)(((uint64_t)(c + 1U) * n) / columns);
            flags[c] = 0;
            targets[c] = from;
            for (uint32_t i = from; i < to; i++) {
                const nt_gfx_event_t *e = &fr->view.events[i];
                const bool draw = fi_is_draw(e);
                targets[c] = draw && targets[c] == from ? i : targets[c];
                flags[c] |= (uint8_t)((draw && e->result == NT_GFX_RESULT_ACCEPTED ? ISSUED : 0) | (draw && e->result == NT_GFX_RESULT_CACHE ? MERGED : 0) |
                                      (fi_matches(fr, i, (fi_query_t){.kind = FI_Q_PROBLEM}) ? PROBLEM : 0));
            }
        }
    }
    const uint32_t selected_column = s.at.selected < n ? (uint32_t)(((uint64_t)s.at.selected * columns) / n) : FI_NONE;
    const float column_w = width / (float)columns;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(16)}, .childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}}, .backgroundColor = k_bg}) {
        for (uint32_t c = 0; c < columns; c++) {
            const uint32_t from = (uint32_t)(((uint64_t)c * n) / columns);
            const bool issued = (flags[c] & ISSUED) != 0;
            const bool merged = (flags[c] & MERGED) != 0;
            const bool problem = (flags[c] & PROBLEM) != 0;
            const bool selected = c == selected_column;
            const uint32_t target = targets[c];
            const uint32_t id = next_id();
            char what[32];
            (void)snprintf(what, sizeof(what), "slice @%u", target);
            const nt_ui_interaction_t ev = item(id, what, "click: open @%u in Commands (the first draw of this slice, else its first record)", target);
            if (ev.clicked) {
                select_record(target);
            }
            Clay_Color color = issued ? k_bar_sel : k_bar;
            color = problem ? k_bar_bad : color;
            color = selected ? k_select_border : color;
            float h = merged ? 6.0F : 0.0F;
            h = issued ? 16.0F : h;
            h = problem || selected ? 16.0F : h;
            const Clay_Color band = (fr->group[from] & 1U) != 0 ? k_panel : k_bg;
            CLAY({.id = (Clay_ElementId){.id = id},
                  .layout = {.sizing = {CLAY_SIZING_FIXED(column_w), CLAY_SIZING_FIXED(16)}, .childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}},
                  .backgroundColor = ev.hovered ? k_hover : band}) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(h)}}, .backgroundColor = color}) {}
            }
        }
    }
}

static void declare_object_filter(const fi_frame_t *fr);

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_tree_bar(void) {
    static const char *const k_views[VIEW_COUNT] = {"logical", "raw order", "GL calls"};
    ROW_(6) {
        if (button("fold all", &k_text, false, "fold every operation and group: the list reads as an outline")) {
            fold_all(true);
        }
        if (button("unfold all", &k_text, false, "unfold every row")) {
            fold_all(false);
        }
        text("  view:", &k_dim);
        static const char *const k_view_hints[VIEW_COUNT] = {"the logical tree", "every record in capture order", "only the GL calls"};
        for (int v = 0; v < VIEW_COUNT; v++) {
            if (button(k_views[v], &k_text, s.at.view == (view_t)v, k_view_hints[v])) {
                s.jump = true;
                s.at.view = (view_t)v;
                filters_changed();
            }
        }
        text("  only:", &k_dim);
        if (button("draws", &k_text, s.at.f.draws_only, "show only draws and their GL draw calls, or everything again")) {
            s.jump = true;
            s.at.f.draws_only = !s.at.f.draws_only;
            filters_changed();
        }
        if (button("problems", &k_text, s.at.f.problems, "show only drops and failed requests, or everything again")) {
            s.jump = true;
            s.at.f.problems = !s.at.f.problems;
            filters_changed();
        }
        nt_ui_input_style_t style = nt_ui_input_style_defaults();
        style.text = k_text;
        style.placeholder = k_dim;
        const uint32_t find_id = nt_ui_id("filter");
        script_seen(find_id, "find text");
        if (nt_ui_input_text(s_ctx, NT_UI_DATA_LAYER(LAYER_RECT), LAYER_TEXT, find_id, s.at.f.find, sizeof(s.at.f.find), &(nt_ui_input_props_t){.placeholder = "find text"}, &style,
                             &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(200), CLAY_SIZING_FIXED(22)}}}, true, NULL)) {
            s.jump = s.jump || !s.find_editing; /* one edit of the box is one jump: Back restores the text before it */
            s.find_editing = true;
            filters_changed();
        }
    }
    ROW_(6) {
        if (filtering()) {
            if (s.at.f.query.kind == FI_Q_OBJECT) {
                declare_object_filter(frame_sel());
            } else {
                textf(&k_text, "showing: %s", s.at.f.query.kind != FI_Q_NONE ? s.at.f.label : "filtered");
            }
            textf(&k_dim, "(%u of %u records)", s.vis_count, frame_sel()->view.count);
            if (button("clear", &k_text, false, "show every record again")) {
                s.jump = true;
                clear_filters();
            }
        } else {
            textf(&k_dim, "%u rows   ", s.vis_count);
            text("draw/clear", &k_head);
            text("state", &k_state);
            text("no-op request", &k_warn);
            text("GL skipped", &k_skip);
            text("GL call", &k_backend);
            text("note", &k_note);
            text("marker", &k_marker);
            text("failure", &k_bad);
        }
    }
}

static bool in_range(const fi_frame_t *fr, uint32_t id);

static Clay_Color row_background(const fi_frame_t *fr, uint32_t id, bool hovered) {
    if (s.flash == id && nt_time_now() < s.flash_until) {
        return k_select_border;
    }
    if (s.at.selected == id || in_range(fr, id)) {
        return k_select;
    }
    if (hovered) {
        return k_hover;
    }
    return id < FI_NODE_BASE && draws_pixels(fr, id) ? k_draw_bg : k_panel;
}

static void panel_cache(const fi_frame_t *fr, uint32_t at);
static uint32_t panel_prev_draw(void);
static float list_height(uint32_t slot_id);
static nt_ui_vlist_style_t list_style(float height);

/* The record number, the badge (result) and the row text: the cells every record row shows. */
static void record_cells(const fi_frame_t *fr, uint32_t id, const char *body) {
    char number[16] = "";
    const nt_ui_label_style_t *badge_style = &k_dim;
    const char *badge = "";
    if (id < FI_NODE_BASE) {
        (void)snprintf(number, sizeof(number), "@%u", id);
        badge = fi_result_word(&fr->view.events[id]);
        badge_style = result_style(&fr->view.events[id]);
    }
    const bool call = id < FI_NODE_BASE && (fr->view.events[id].kind == NT_GFX_EVENT_BACKEND || fr->view.events[id].kind == NT_GFX_EVENT_SKIP);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(64), CLAY_SIZING_FIXED(ROW_H)}, .childAlignment = {.x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_CENTER}}}) { text(number, call ? &k_dim : &k_text); }
    CELL_(96) { text(badge, badge_style); }
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ROW_H)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) { text(body, row_style(fr, id)); }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_tree(void) {
    const fi_frame_t *fr = frame_sel();
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4}, .clip = {.horizontal = true}}) {
        declare_tree_bar();
        declare_timeline(fr);
        const uint32_t list_id = nt_ui_id("tree");
        const uint32_t slot_id = nt_ui_id("tree_slot");
        CLAY({.id = (Clay_ElementId){.id = slot_id}, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}, .clip = {.vertical = true}}) {
            const float height = list_height(slot_id);
            const nt_ui_vlist_style_t vstyle = list_style(height);
            const nt_ui_vlist_range_t range = nt_ui_vlist_begin(s_ctx, NULL, list_id, s.vis_count, ROW_H, NT_UI_AXIS_Y, &vstyle,
                                                                &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height)}}, .backgroundColor = k_panel});
            /* Scroll requests wait for a list that exists: on the window's first frame there is none to scroll. */
            const bool listed = nt_ui_get_bbox(s_ctx, slot_id).found;
            if (s.scroll_top && listed) {
                nt_ui_scroll_to(s_ctx, list_id, 0.0F, 0.0F);
                s.scroll_top = false;
            }
            {
                if (s.follow && s.at.selected != FI_NONE && !s.dirty && listed) { /* after the rows rebuild */
                    const uint32_t at = vis_nearest(fr, s.at.selected);
                    const uint32_t half = (uint32_t)(height / ROW_H) / 2U;
                    const bool top = at >= range.first + 3U || range.first == 0; /* at the list's ends no margin is left to keep */
                    const bool bottom = at + 3U <= range.last || range.last + 1U >= s.vis_count;
                    const bool shown = at == FI_NONE || (top && bottom);
                    if (!shown) {
                        nt_ui_scroll_to(s_ctx, list_id, 0.0F, -(float)(at > half ? at - half : 0U) * ROW_H); /* Clay sign: down is negative */
                    }
                    s.follow = !shown; /* until the row shows: a list that just appeared may not take the first request */
                }
                char buf[640];
                /* The draw the selected one is compared with, tagged in the gutter. */
                uint32_t compared = FI_NONE;
                if (s.at.selected < fr->view.count && fi_is_draw(&fr->view.events[s.at.selected])) {
                    panel_cache(fr, s.at.selected);
                    compared = panel_prev_draw();
                }
                for (uint32_t k = range.first; k <= range.last && k < s.vis_count; ++k) {
                    const uint32_t id = s.vis[k];
                    const uint32_t r = s.vis_row[k];
                    const uint32_t row_id = nt_ui_vlist_item_id(s_ctx, k);
                    const uint32_t fold_id = nt_ui_child_id(row_id, "fold");
                    const bool parent = r != FI_NONE && r + 1U < fr->row_count && fr->depth[r + 1U] > fr->depth[r];
                    char name[48];
                    row_name(id, name, sizeof(name));
                    const uint32_t follow = follow_target(fr, id);
                    char hint[160];
                    if (follow != FI_NONE) {
                        (void)snprintf(hint, sizeof(hint), "click: select %s; Shift+click: select a range; double-click or Enter: @%u, %s", name, follow,
                                       fi_joined(fr, id) != FI_NONE ? "the draw it joined" : "what broke its merge");
                    } else {
                        (void)snprintf(hint, sizeof(hint), "click: select %s; Shift+click: select a range", name);
                    }
                    const nt_ui_interaction_t ev = item(row_id, name, "%s", hint);
                    char fold[64];
                    (void)snprintf(fold, sizeof(fold), "fold %s", name);
                    const nt_ui_interaction_t fold_ev =
                        parent ? item(fold_id, fold, "click: %s %s", s.collapsed[r] != 0 ? "unfold" : "fold", name) : item(fold_id, "", "%s", hint); /* a leaf's gutter selects its row */
                    if (fold_ev.clicked && parent) {
                        s.collapsed[r] ^= 1U;
                        s.dirty = true;
                    } else if ((ev.clicked || fold_ev.clicked) && s_keys.shift) {
                        s.jump = true;
                        s.click_target = 0; /* the next click starts a new double-click */
                        s.at.anchor = s.at.anchor != FI_NONE ? s.at.anchor : s.at.selected;
                        s.at.selected = id;
                    } else if ((ev.clicked || fold_ev.clicked) && double_click(CLICK_TAG(CLICK_RECORD) | id) && follow != FI_NONE) {
                        select_record(follow);
                    } else if (ev.clicked || fold_ev.clicked) {
                        s.jump = true;
                        s.at.anchor = FI_NONE;
                        s.at.selected = id;
                    }
                    row_label(fr, k, buf, sizeof(buf));
                    const bool selected = s.at.selected == id;
                    CLAY({.id = (Clay_ElementId){.id = row_id},
                          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ROW_H)}, .padding = {.right = 6}, .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                          .backgroundColor = row_background(fr, id, ev.hovered || (fold_ev.hovered && !parent)),
                          .border = {.color = k_select_border, .width = {selected ? 1U : 0U, selected ? 1U : 0U, selected ? 1U : 0U, selected ? 1U : 0U, 0}}}) {
                        CLAY({.id = (Clay_ElementId){.id = fold_id},
                              .layout = {.sizing = {CLAY_SIZING_FIXED(44), CLAY_SIZING_FIXED(ROW_H)}, .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER}},
                              .backgroundColor = fold_ev.hovered && parent ? k_hover : (Clay_Color){0}}) {
                            if (id == compared) {
                                text("prev", &k_changed);
                            } else if (parent) {
                                text(s.collapsed[r] != 0 ? "+" : "-", &k_head);
                            }
                        }
                        record_cells(fr, id, buf);
                    }
                }
            }
            nt_ui_vlist_end(s_ctx);
        }
    }
}
// #endregion

// #region summary
static void section(const char *title) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {0, 0, 10, 2}}}) { para(&k_head, "%s", title); }
}

static bool counters_differ(const fi_frame_t *fr) {
    static fi_counter_row_t rows[FI_COUNTER_ROWS];
    const uint32_t n = fi_counter_rows(fr, rows);
    for (uint32_t k = 0; k < n; k++) {
        if (rows[k].counter != rows[k].recount) {
            return true;
        }
    }
    return false;
}

static void declare_banners(const fi_frame_t *fr) {
    if (fr->error != NULL) {
        textf(&k_bad, "incomplete: %s at line %u:%u; the records before it are shown", fr->error, fr->error_line, fr->error_col);
    }
    if (fr->view.overflow) {
        text("events truncated, counters complete", &k_warn);
    }
    if (fr->merge_mismatch != FI_NONE) {
        textf(&k_bad, "inspector merge rule out of date: draw @%u", fr->merge_mismatch);
    }
}

static void card(fi_query_t q, const char *value, const char *label, const char *detail) {
    const uint32_t id = next_id();
    const uint64_t records = fi_cell(frame_sel(), q).n;
    const bool any = records > 0;
    nt_ui_interaction_t ev = {0};
    if (any) { /* a card that counts nothing is no link */
        ev = item(id, label, "click: show its %llu record%s in Commands: %s", (unsigned long long)records, records == 1 ? "" : "s", label);
    }
    if (ev.clicked) {
        s.jump = true;
        apply_query(q, label, 0, 0);
    }
    Clay_Color background = ev.hovered ? k_hover : k_bg;
    background = any && same_query(s.at.f.query, q) && s.at.f.range_end == 0 ? k_select : background;
    CLAY({.id = (Clay_ElementId){.id = id},
          .layout = {.sizing = {CLAY_SIZING_FIXED(230), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = {8, 8, 4, 4}},
          .backgroundColor = background}) {
        text(value, any ? &k_big : &k_big_dim);
        text(label, &k_text);
        text(detail, &k_dim);
    }
}

static void declare_card(const fi_frame_t *fr) {
    const fi_summary_t *sm = &fr->summary;
    char detail[4][48];
    char value[4][24];
    (void)snprintf(value[0], sizeof(value[0]), "%llu", (unsigned long long)sm->draw_calls.n);
    (void)snprintf(value[1], sizeof(value[1]), "%llu", (unsigned long long)sm->gl_any.n);
    (void)snprintf(value[2], sizeof(value[2]), "%.1f KiB", (double)sm->upload[2].sum / 1024.0);
    (void)snprintf(value[3], sizeof(value[3]), "%llu", (unsigned long long)sm->problems.n);
    (void)snprintf(detail[0], sizeof(detail[0]), "%llu requests, %llu merged", (unsigned long long)sm->vertices.n, (unsigned long long)sm->merged.n);
    (void)snprintf(detail[1], sizeof(detail[1]), "%llu skipped by GL cache", (unsigned long long)sm->skips.n);
    (void)snprintf(detail[2], sizeof(detail[2]), "in %llu upload calls", (unsigned long long)sm->upload[2].n);
    (void)snprintf(detail[3], sizeof(detail[3]), "drops and failed requests");
    ROW_(6) {
        card((fi_query_t){.kind = FI_Q_DRAW_CALL}, value[0], "GL draw calls", detail[0]);
        card((fi_query_t){.kind = FI_Q_GL_ANY}, value[1], "GL calls", detail[1]);
        card((fi_query_t){.kind = FI_Q_UPLOAD, .a = 2}, value[2], "uploaded", detail[2]);
        card((fi_query_t){.kind = FI_Q_PROBLEM}, value[3], "problems", detail[3]);
    }
}

/* Where the draws went, as parts that add up: merged, new because the merge broke, instanced, failed. */
static void declare_draw_equation(const fi_frame_t *fr) {
    const fi_summary_t *sm = &fr->summary;
    const uint64_t instanced = sm->op[NT_GFX_OP_DRAW_INSTANCED][NT_GFX_RESULT_ACCEPTED].n + sm->op[NT_GFX_OP_DRAW_INDEXED_INSTANCED][NT_GFX_RESULT_ACCEPTED].n;
    char buf[160];
    textf(&k_text, "%llu draw requests -> %llu GL draw calls:", (unsigned long long)sm->vertices.n, (unsigned long long)sm->draw_calls.n);
    if (sm->merged.n > 0) {
        (void)snprintf(buf, sizeof(buf), "%llu merged into the previous draw (no GL call)", (unsigned long long)sm->merged.n);
        insight((fi_query_t){.kind = FI_Q_MERGED}, buf, NULL, NULL);
    }
    for (uint32_t b = FI_BREAK_COMMAND; b < FI_BREAK_COUNT; b++) {
        if (sm->brk[b].n > 0) {
            (void)snprintf(buf, sizeof(buf), "%llu new GL draws: %s", (unsigned long long)sm->brk[b].n, fi_break_name((fi_break_t)b));
            insight((fi_query_t){.kind = FI_Q_BREAK, .a = b}, buf, NULL, NULL);
        }
    }
    if (instanced > 0) {
        (void)snprintf(buf, sizeof(buf), "%llu instanced (instanced draws never merge)", (unsigned long long)instanced);
        insight((fi_query_t){.kind = FI_Q_INSTANCES}, buf, NULL, NULL);
    }
}

/* Plain sentences about what the frame did, each a filter for the records it is about. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_insights(const fi_frame_t *fr) {
    const fi_summary_t *sm = &fr->summary;
    section("Insights (click: show the records)");
    declare_draw_equation(fr);

    /* Redundant requests are one line of chips, not a sentence each. */
    uint32_t chips = 0;
    for (uint32_t op = 0; op < NT_GFX_OP_COUNT; op++) {
        chips += sm->op[op][NT_GFX_RESULT_CACHE].n > 0 && op != NT_GFX_OP_DRAW && op != NT_GFX_OP_DRAW_INDEXED ? 1U : 0U;
    }
    if (chips > 0) {
        text("No-op requests (CACHE: already set), per operation:", &k_text);
    }
    char buf[160];
    char label[96];
    for (uint32_t op = 0; op < NT_GFX_OP_COUNT && chips > 0; op += 4) {
        ROW_(4) {
            for (uint32_t k = op; k < op + 4 && k < NT_GFX_OP_COUNT; k++) {
                const uint64_t cached = sm->op[k][NT_GFX_RESULT_CACHE].n;
                if (cached > 0 && k != NT_GFX_OP_DRAW && k != NT_GFX_OP_DRAW_INDEXED) {
                    text(nt_gfx_operation_name(k), &k_warn); /* the kind's color on the name, the link on the count */
                    (void)snprintf(label, sizeof(label), "%s CACHE", nt_gfx_operation_name(k));
                    number((fi_query_t){.kind = FI_Q_OP, .a = k, .b = NT_GFX_RESULT_CACHE}, cached, label);
                }
            }
        }
    }
    for (uint32_t op = 0; op < NT_GFX_OP_COUNT; op++) {
        for (uint32_t r = NT_GFX_RESULT_INACTIVE; r < FI_RESULTS; r++) {
            if (sm->op[op][r].n > 0) {
                (void)snprintf(buf, sizeof(buf), "%llu %s requests", (unsigned long long)sm->op[op][r].n, nt_gfx_operation_name(op));
                (void)snprintf(label, sizeof(label), " ended %s", nt_gfx_result_name(r));
                insight((fi_query_t){.kind = FI_Q_OP, .a = op, .b = (uint8_t)r}, buf, label, &k_bad);
            }
        }
    }
    if (sm->skips.n > 0) {
        (void)snprintf(buf, sizeof(buf), "%llu GL calls", (unsigned long long)sm->skips.n);
        insight((fi_query_t){.kind = FI_Q_SKIP}, buf, " skipped (SKIP): GL already held that state", &k_skip);
    }
    if (sm->drops.n > 0) {
        (void)snprintf(buf, sizeof(buf), "%llu renderer drops", (unsigned long long)sm->drops.n);
        insight((fi_query_t){.kind = FI_Q_DROP}, buf, NULL, NULL);
    }
    if (!fr->view.overflow && counters_differ(fr)) {
        text("the frame's counters differ from its records: see Counters check", &k_bad);
    }
}

/* One section of the frame's numbers, as summary prints them: the meaning, then the number. */
static void declare_numbers(const fi_frame_t *fr, fi_section_t name, const char *title) {
    static fi_number_t numbers[FI_NUMBERS];
    static uint32_t epoch = FI_NONE;
    static uint32_t count;
    if (epoch != s.frame_epoch) {
        epoch = s.frame_epoch;
        count = fi_numbers(fr, false, numbers);
    }
    section(title);
    for (uint32_t k = 0; k < count; k++) {
        if (numbers[k].section == name) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                CELL_(530) { text(numbers[k].meaning, &k_text); }
                CELL_(90) { number(numbers[k].q, numbers[k].value, numbers[k].meaning); }
            }
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_funnel(const fi_frame_t *fr) {
    static const float k_w[] = {210, 44, 80, 60, 44, 44, 44};
    static const char *const k_heads[] = {"operation", "req", "ACCEPTED", "CACHE", "GL", "SKIP", "nest"};
    section("Operations");
    text("CACHE: already set, merged, or an existing object", &k_dim);
    text("GL: calls issued   SKIP: left out by the GL cache", &k_dim);
    ROW_(4) {
        for (int c = 0; c < 7; c++) {
            CELL_(k_w[c]) { text(k_heads[c], &k_dim); }
        }
        text("other results", &k_dim);
    }
    char label[96];
    for (uint32_t op = 0; op < NT_GFX_OP_COUNT; op++) {
        const uint64_t requested = fr->summary.op_any[op].n;
        if (requested == 0) {
            continue;
        }
        const char *name = nt_gfx_operation_name(op);
        ROW_(4) {
            CELL_(k_w[0]) { text(name, &k_text); }
            (void)snprintf(label, sizeof(label), "%s requests", name);
            CELL_(k_w[1]) { number((fi_query_t){.kind = FI_Q_OP_ANY, .a = op}, requested, label); }
            (void)snprintf(label, sizeof(label), "%s ACCEPTED", name);
            CELL_(k_w[2]) { number((fi_query_t){.kind = FI_Q_OP, .a = op, .b = NT_GFX_RESULT_ACCEPTED}, fr->summary.op[op][NT_GFX_RESULT_ACCEPTED].n, label); }
            (void)snprintf(label, sizeof(label), "%s CACHE", name);
            CELL_(k_w[3]) { number((fi_query_t){.kind = FI_Q_OP, .a = op, .b = NT_GFX_RESULT_CACHE}, fr->summary.op[op][NT_GFX_RESULT_CACHE].n, label); }
            (void)snprintf(label, sizeof(label), "GL calls of %s", name);
            CELL_(k_w[4]) { number((fi_query_t){.kind = FI_Q_OP_CALLS, .a = op}, fr->summary.op_calls[op].n, label); }
            (void)snprintf(label, sizeof(label), "SKIP records of %s", name);
            CELL_(k_w[5]) { number((fi_query_t){.kind = FI_Q_OP_SKIPS, .a = op}, fr->summary.op_skips[op].n, label); }
            (void)snprintf(label, sizeof(label), "%s nested in another operation", name);
            CELL_(k_w[6]) { number((fi_query_t){.kind = FI_Q_OP_NESTED, .a = op}, fr->summary.op_nested[op].n, label); }
            for (uint32_t r = 0; r < FI_RESULTS; r++) {
                if (r == NT_GFX_RESULT_ACCEPTED || r == NT_GFX_RESULT_CACHE || fr->summary.op[op][r].n == 0) {
                    continue;
                }
                (void)snprintf(label, sizeof(label), "%s %s", name, nt_gfx_result_name(r));
                text(nt_gfx_result_name(r), r == NT_GFX_RESULT_NONE ? &k_dim : &k_bad);
                number((fi_query_t){.kind = FI_Q_OP, .a = op, .b = (uint8_t)r}, fr->summary.op[op][r].n, label);
            }
        }
    }
}

/* Which buffers received the uploaded bytes, the biggest first: as an object row of the record panel, the name links
 * to the buffer's definition and the record count filters Commands to the records that name it. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool names(const fi_named_t *named, uint32_t n, const fi_named_t *o) {
    for (uint32_t j = 0; j < n; j++) {
        if (named[j].kind == o->kind && named[j].object == o->object) {
            return true;
        }
    }
    return false;
}

/* Per uploaded buffer of the first n: its latest definition and the records that name it, in one pass, as the
 * panel's objects. */
static void buffer_records(const fi_frame_t *fr, uint32_t n, uint32_t *definition, uint32_t *records) {
    for (uint32_t k = 0; k < n; k++) {
        definition[k] = FI_NONE;
        records[k] = 0;
    }
    for (uint32_t i = 0; i < fr->view.count; i++) {
        const nt_gfx_event_t *e = &fr->view.events[i];
        const bool defines = e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE && e->object_kind == NT_GFX_OBJECT_BUFFER;
        fi_named_t named[FI_NAMED];
        const uint32_t m = fi_named_objects(fr, i, named);
        for (uint32_t k = 0; k < n; k++) {
            const fi_named_t o = {.kind = NT_GFX_OBJECT_BUFFER, .object = fr->buffer_upload[k].object};
            definition[k] = defines && e->object == o.object ? i : definition[k];
            records[k] += names(named, m, &o) ? 1U : 0U;
        }
    }
}

static void declare_uploads_by_buffer(const fi_frame_t *fr) {
    enum { SHOWN = 16 };
    static struct {
        uint32_t epoch;
        uint32_t definition[SHOWN];
        uint32_t records[SHOWN];
    } c = {.epoch = FI_NONE};
    if (fr->buffer_upload_count == 0) {
        return;
    }
    const uint32_t shown = fr->buffer_upload_count < SHOWN ? fr->buffer_upload_count : SHOWN;
    if (c.epoch != s.frame_epoch) {
        c.epoch = s.frame_epoch;
        buffer_records(fr, shown, c.definition, c.records);
    }
    section("Uploads by buffer");
    char alias[FI_ALIAS_LEN];
    char buf[FI_ALIAS_LEN + 64U];
    for (uint32_t k = 0; k < shown; k++) {
        const fi_buffer_upload_t *u = &fr->buffer_upload[k];
        fi_alias_text(fr, NT_GFX_OBJECT_BUFFER, u->object, alias, sizeof(alias));
        ROW_(6) {
            CELL_(180) {
                if (c.definition[k] != FI_NONE) {
                    record_link(alias, c.definition[k]);
                } else {
                    text(alias, &k_text);
                }
            }
            CELL_(200) { textf(&k_text, "%8.1f KiB in %u call%s", (double)u->bytes / 1024.0, u->calls, u->calls == 1 ? "" : "s"); }
            (void)snprintf(buf, sizeof(buf), "%u record%s", c.records[k], c.records[k] == 1 ? "" : "s");
            char meaning[FI_ALIAS_LEN + 32U];
            naming(fr, NT_GFX_OBJECT_BUFFER, u->object, meaning, sizeof(meaning));
            query_link(buf, (fi_query_t){.kind = FI_Q_OBJECT, .a = u->object, .b = NT_GFX_OBJECT_BUFFER}, c.records[k], meaning, 0, 0);
        }
    }
    if (fr->buffer_upload_count > SHOWN) {
        textf(&k_dim, "... %u more buffers", fr->buffer_upload_count - SHOWN);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_groups(const fi_frame_t *fr) {
    section("Where the work is: by marker and note");
    text("requests: draw requests to the engine", &k_dim);
    text("GL draws: GL draw calls they cost (merged requests share one)", &k_dim);
    ROW_(4) {
        CELL_(200) { text("marker path > note", &k_dim); }
        for (int m = 0; m < FI_METRIC_COUNT; m++) {
            CELL_(80) { text(fi_metric_names[m], &k_dim); }
        }
    }
    enum { SHOWN = 200 }; /* a frame of per-entity notes would pass Clay's element count */
    uint32_t shown = 0;
    uint32_t hidden = 0;
    for (uint32_t g = 0; g < fr->group_count; g++) {
        const fi_cell_t *c = &fr->summary.group[(size_t)g * FI_METRIC_COUNT];
        if (!fi_group_has_work(fr, g)) {
            continue;
        }
        if (shown == SHOWN) {
            hidden++;
            continue;
        }
        shown++;
        ROW_(4) {
            CELL_(200) { textf(&k_text, "%.24s", fr->group_key[g]); }
            for (uint32_t m = 0; m < FI_METRIC_COUNT; m++) {
                char label[FI_KEY_LEN + 16];
                (void)snprintf(label, sizeof(label), "%s of %s", fi_metric_names[m], fr->group_key[g]);
                CELL_(80) { number((fi_query_t){.kind = FI_Q_GROUP, .a = g, .b = (uint8_t)m}, m == FI_METRIC_BYTES ? c[m].sum : c[m].n, label); }
            }
        }
    }
    if (hidden > 0) {
        textf(&k_dim, "... %u more groups", hidden);
    }
}

static void declare_counters(const fi_frame_t *fr);
static void declare_details(const fi_frame_t *fr);
static void declare_state(const fi_frame_t *fr, const fi_state_view_t *st, bool *all);
static const fi_state_view_t *panel_state(const fi_frame_t *fr, uint32_t at);
static void declare_raw(const fi_frame_t *fr, uint32_t id);
static void link_line(const fi_frame_t *fr, const char *what, uint32_t record);

/* Information: the frame's numbers in one readable column; a click on a number shows its records. */
static void declare_info_page(void) {
    const fi_frame_t *fr = frame_sel();
    const nt_ui_scroll_style_t scroll = nt_ui_scroll_style_defaults();
    nt_ui_scroll_begin(
        s_ctx, NULL, nt_ui_id("info"), &scroll,
        &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = CLAY_PADDING_ALL(12), .childGap = 3},
                                   .backgroundColor = k_panel});
    text("Click a number or a sentence to see its records in Commands.", &k_dim);
    declare_card(fr);
    declare_banners(fr);
    CLAY({.layout = {.childGap = 40, .layoutDirection = s.fb_w < 1400.0F ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(640), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 3}}) {
            declare_insights(fr);
            declare_groups(fr);
            declare_uploads_by_buffer(fr);
            declare_numbers(fr, FI_SECTION_FRAME, "Frame");
            declare_numbers(fr, FI_SECTION_DRAWS, "Draws");
            declare_numbers(fr, FI_SECTION_UPLOADS, "Uploads (bytes sent to GL)");
            declare_numbers(fr, FI_SECTION_RESOURCES, "Resources (bytes requested from GL, from definitions)");
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(640), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 3}}) {
            declare_funnel(fr);
            declare_numbers(fr, FI_SECTION_GL, "GL calls by name");
            declare_counters(fr);
        }
    }
    nt_ui_scroll_end(s_ctx);
}

/* A Shift range spans logical rows, folded ones included. */
static bool range_rows(const fi_frame_t *fr, uint32_t *lo, uint32_t *hi) {
    if (s.at.anchor == FI_NONE || s.at.selected == FI_NONE || s.at.anchor == s.at.selected) {
        return false;
    }
    const uint32_t a = fi_row_of(fr, s.at.anchor);
    const uint32_t b = fi_row_of(fr, s.at.selected);
    if (a == FI_NONE || b == FI_NONE) {
        return false;
    }
    *lo = a < b ? a : b;
    *hi = a < b ? b : a;
    return true;
}

static bool in_range(const fi_frame_t *fr, uint32_t id) {
    uint32_t lo = 0;
    uint32_t hi = 0;
    const uint32_t r = range_rows(fr, &lo, &hi) ? fi_row_of(fr, id) : FI_NONE;
    return r != FI_NONE && r >= lo && r <= hi;
}

/* A number of the Shift range: filters Commands to the records it counts inside the range (logical rows lo..hi). */
static void range_number(fi_query_t q, uint64_t value, const char *what, uint32_t lo, uint32_t hi) {
    char buf[32];
    (void)snprintf(buf, sizeof(buf), "%llu", (unsigned long long)value);
    const fi_frame_t *fr = frame_sel();
    uint32_t first = FI_NONE;
    uint32_t last = FI_NONE;
    for (uint32_t r = lo; r <= hi; r++) {
        if (fr->row[r] < FI_NODE_BASE) {
            first = first == FI_NONE ? fr->row[r] : first;
            last = fr->row[r];
        }
    }
    char meaning[128];
    (void)snprintf(meaning, sizeof(meaning), "%s in the rows of @%u..@%u", what, first, last);
    query_link(buf, q, value, meaning, lo, hi + 1U);
}

/* What the rows from the anchor to the selection did, counted as the summary counts. */
static void declare_range(const fi_frame_t *fr, uint32_t lo, uint32_t hi) {
    static struct {
        uint32_t epoch, lo, hi, records;
        fi_summary_t sum;
    } range = {.epoch = FI_NONE};
    if (range.epoch != s.frame_epoch || range.lo != lo || range.hi != hi) {
        range.epoch = s.frame_epoch;
        range.lo = lo;
        range.hi = hi;
        range.records = fi_range(fr, lo, hi, &range.sum);
    }
    const fi_summary_t *sm = &range.sum;
    textf(&k_head, "%u records selected (Shift+click or Shift+Up/Down)", range.records);
    ROW_(0) {
        range_number((fi_query_t){.kind = FI_Q_VERTICES}, sm->vertices.n, "draw requests", lo, hi);
        text(" draw requests -> ", &k_text);
        range_number((fi_query_t){.kind = FI_Q_DRAW_CALL}, sm->draw_calls.n, "GL draw calls", lo, hi);
        text(" GL draw calls, ", &k_text);
        range_number((fi_query_t){.kind = FI_Q_MERGED}, sm->merged.n, "merged draws", lo, hi);
        text(" merged", &k_text);
    }
    ROW_(0) {
        range_number((fi_query_t){.kind = FI_Q_GL_ANY}, sm->gl_any.n, "GL calls", lo, hi);
        text(" GL calls, ", &k_text);
        range_number((fi_query_t){.kind = FI_Q_SKIP}, sm->skips.n, "GL calls left out by the GL cache", lo, hi);
        text(" left out by the GL cache", &k_text);
    }
    ROW_(0) {
        range_number((fi_query_t){.kind = FI_Q_UPLOAD, .a = 2}, sm->upload[2].n, "upload calls", lo, hi);
        textf(&k_text, " upload calls, %.1f KiB", (double)sm->upload[2].sum / 1024.0);
    }
    ROW_(0) {
        range_number((fi_query_t){.kind = FI_Q_PROBLEM}, sm->problems.n, "problems", lo, hi);
        text(" problems", sm->problems.n > 0 ? &k_bad : &k_text);
    }
    section("Requests by operation");
    char meaning[64];
    for (uint32_t op = 0; op < NT_GFX_OP_COUNT; op++) {
        const uint64_t requests = sm->op_any[op].n;
        if (requests > 0) {
            ROW_(6) {
                CELL_(210) { text(nt_gfx_operation_name(op), &k_text); }
                (void)snprintf(meaning, sizeof(meaning), "%s requests", nt_gfx_operation_name(op));
                range_number((fi_query_t){.kind = FI_Q_OP_ANY, .a = op}, requests, meaning, lo, hi);
            }
        }
    }
}

/* The selected command: what it is, why it merged or not, its GL calls and the state it ran with. */
static void declare_selection(void) {
    const nt_ui_scroll_style_t scroll = nt_ui_scroll_style_defaults();
    nt_ui_scroll_begin(
        s_ctx, NULL, nt_ui_id("selection"), &scroll,
        &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(SIDE_W), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = CLAY_PADDING_ALL(8), .childGap = 2},
                                   .backgroundColor = k_panel});
    const fi_frame_t *fr = frame_sel();
    uint32_t lo = 0;
    uint32_t hi = 0;
    if (range_rows(fr, &lo, &hi)) {
        declare_range(fr, lo, hi);
    } else {
        declare_details(fr);
        if (s.at.selected < fr->view.count) {
            declare_state(fr, panel_state(fr, s.at.selected), &s.state_all);
            declare_raw(fr, s.at.selected);
        }
    }
    nt_ui_scroll_end(s_ctx);
}

/* A list's height from last frame's layout of its GROW slot. The slot clips, so the list never props it open; a growing
 * list instead makes Clay shrink its tall content in float, which at a million pixels takes tens of thousands of steps. */
static float list_height(uint32_t slot_id) {
    const nt_ui_bbox_t slot = nt_ui_get_bbox(s_ctx, slot_id);
    const float h = slot.found ? slot.height : (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 900) - 200.0F;
    return h > ROW_H ? h : ROW_H;
}

/* The vlist recycles row ids over a ring that must outnumber the rows on screen. */
static nt_ui_vlist_style_t list_style(float height) {
    nt_ui_vlist_style_t style = nt_ui_vlist_style_defaults();
    const uint32_t rows = (uint32_t)(height / ROW_H) + 2U + (2U * (uint32_t)style.overscan);
    style.id_ring = rows + 16U > style.id_ring ? rows + 16U : style.id_ring;
    return style;
}

/* Init and End state show one view: the state at the frame's start, and at its end compared with the start. */
static void declare_frame_state(const fi_frame_t *fr, bool end) {
    static struct {
        uint32_t epoch;
        bool recorded;
        fi_state_view_t init, end;
    } view = {.epoch = FI_NONE};
    if (view.epoch != s.frame_epoch) {
        view.epoch = s.frame_epoch;
        view.recorded = fi_state_frame(fr, false, &view.init);
        (void)fi_state_frame(fr, true, &view.end);
    }
    const nt_ui_scroll_style_t scroll = nt_ui_scroll_style_defaults();
    nt_ui_scroll_begin(
        s_ctx, NULL, nt_ui_id(end ? "end_state" : "init_state"), &scroll,
        &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = CLAY_PADDING_ALL(12), .childGap = 2},
                                   .backgroundColor = k_panel});
    if (end) {
        text("State after the frame's last record; violet: what the frame changed since its start (Init state).", &k_dim);
    } else {
        text("State the game's first call starts from: what begin_frame inherited. Its records are under begin_frame in Commands.", &k_dim);
    }
    if (!view.recorded) {
        text("The frame recorded no begin_frame state.", &k_dim);
    } else {
        declare_state(fr, end ? &view.end : &view.init, &s.state_all);
    }
    nt_ui_scroll_end(s_ctx);
}
// #endregion

// #region compare
static const fi_frame_t *base_frame(void) { return &s.files[s.base_file].frames[s.base_frame]; }

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void compare_rows(const fi_frame_t *a, const fi_frame_t *b) {
    s_cmp.dirty = false;
    s_cmp.row_count = 0;
    const fi_number_diff_t *nd = &s_cmp.numbers;
    uint32_t section = FI_NONE;
    for (uint32_t c = 0; c < nd->count; c++) {
        const uint32_t k = nd->order[c];
        if (!s.compare_all && nd->number[k].value == nd->was[k]) {
            continue;
        }
        if (section == FI_NONE) {
            s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_NUMBER_HEAD};
        }
        if (nd->number[k].section != section) {
            section = nd->number[k].section;
            s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_TITLE, .a = section};
        }
        s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_NUMBER, .a = k};
    }
    s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_TITLE, .a = FI_SECTION_GL + 1U};
    const fi_diff_t *d = &s_cmp.diff;
    const uint32_t groups_at = s_cmp.row_count;
    for (uint32_t g = 0; g < d->group_count; g++) {
        const fi_diff_group_t *dg = &d->group[g];
        if (!s.compare_all && !fi_group_differs(a, b, dg)) {
            continue;
        }
        if (s_cmp.row_count == groups_at) {
            s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_DIFF_HEAD};
        }
        s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_GROUP, .a = g};
        if (s_cmp.open[g] != 0 && s_cmp.full[g] != 0) {
            s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_FULL, .a = g};
        }
        for (uint32_t r = dg->first; s_cmp.open[g] != 0 && r < dg->first + dg->count;) {
            const fi_fold_t f = s_cmp.full[g] == 0 ? fi_fold(a, b, d, dg, r) : (fi_fold_t){.kind = FI_FOLD_NONE, .end = r + 1U, .count = 1};
            if (f.kind == FI_FOLD_SAME) {
                s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_SAME, .a = g, .b = r, .n = f.count};
            } else if (f.kind == FI_FOLD_SHIFT) {
                s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_SHIFT, .a = g, .b = r, .n = f.count};
            } else {
                s_cmp.rows[s_cmp.row_count++] = (cmp_row_t){.kind = CMP_DIFF, .a = r};
            }
            r = f.end;
        }
    }
}

/* The diff and the numbers of the last pair compared, so Back and forward to it keep its folds; groups that
 * differ start open. */
static void compare_cache(const fi_frame_t *a, const fi_frame_t *b) {
    if (s_cmp.base_file != s.base_file || s_cmp.base_frame != s.base_frame || s_cmp.file != s.at.file || s_cmp.frame != s.at.frame) {
        s_cmp.base_file = s.base_file;
        s_cmp.base_frame = s.base_frame;
        s_cmp.file = s.at.file;
        s_cmp.frame = s.at.frame;
        fi_diff_free(&s_cmp.diff);
        free(s_cmp.open);
        free(s_cmp.full);
        free(s_cmp.rows);
        fi_diff(a, b, &s_cmp.diff);
        fi_number_diff(a, b, &s_cmp.numbers);
        const fi_diff_t *d = &s_cmp.diff;
        s_cmp.open = (uint8_t *)calloc((size_t)d->group_count + 1U, 1);
        s_cmp.full = (uint8_t *)calloc((size_t)d->group_count + 1U, 1);
        s_cmp.rows = (cmp_row_t *)calloc((size_t)(2U * FI_NUMBERS) + (2U * (size_t)d->group_count) + d->row_count + 3U, sizeof(cmp_row_t)); /* titles at most one per number, two heads */
        NT_ASSERT(s_cmp.open != NULL && s_cmp.full != NULL && s_cmp.rows != NULL);
        for (uint32_t g = 0; g < d->group_count; g++) {
            s_cmp.open[g] = d->group[g].differ > 0 ? 1U : 0U;
        }
        s_cmp.dirty = true;
    }
    if (s_cmp.dirty) {
        compare_rows(a, b);
    }
}

/* A link of side A (0) or B (1): one click opens its record, or its number's records, in that frame. */
static void compare_link(const char *label, uint32_t side, uint32_t record, fi_query_t q, uint64_t records, const char *meaning) {
    const char *frame = side == 0 ? "frame A (it becomes the current frame; Back returns to B)" : "frame B";
    const nt_ui_interaction_t ev = record != FI_NONE ? boxed(label, &k_link, false, "click: open @%u of %s in Commands", record, frame)
                                                     : boxed(label, &k_link, false, "click: show its %llu record%s of %s in Commands", (unsigned long long)records, records == 1 ? "" : "s", frame);
    if (!ev.clicked) {
        return;
    }
    const uint32_t file = side == 0 ? s.base_file : s.at.file;
    const uint32_t at = side == 0 ? s.base_frame : s.at.frame;
    s.jump = true;
    if (file != s.at.file || at != s.at.frame) {
        select_frame(file, at);
    }
    if (record != FI_NONE) {
        select_record(record);
    } else {
        apply_query(q, meaning, 0, 0);
    }
}

static void declare_compare_number(const fi_frame_t *a, const fi_frame_t *b, uint32_t k) {
    const fi_number_t *x = &s_cmp.numbers.number[k];
    const uint64_t was = s_cmp.numbers.was[k];
    char buf[32];
    CELL_(560) { text(x->meaning, &k_text); }
    for (uint32_t side = 0; side < 2U; side++) {
        const uint64_t v = side == 0 ? was : x->value;
        (void)snprintf(buf, sizeof(buf), "%llu", (unsigned long long)v);
        CELL_(100) {
            const uint64_t records = fi_cell(side == 0 ? a : b, x->q).n;
            if (records == 0) {
                no_link(buf);
            } else {
                compare_link(buf, side, FI_NONE, x->q, records, x->meaning);
            }
        }
    }
    (void)snprintf(buf, sizeof(buf), "%+lld", (long long)(x->value - was));
    CELL_(100) { text(x->value == was ? "" : buf, &k_changed); }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_compare_group(const fi_frame_t *a, const fi_frame_t *b, uint32_t g, bool clicked) {
    const fi_diff_group_t *dg = &s_cmp.diff.group[g];
    if (clicked) {
        s_cmp.open[g] ^= 1U;
        s_cmp.dirty = true;
    }
    CELL_(20) { text(s_cmp.open[g] != 0 ? "-" : "+", &k_head); }
    CELL_(300) { textf(&k_head, "%.40s", dg->b != FI_NONE ? b->group_key[dg->b] : a->group_key[dg->a]); }
    char buf[256];
    fi_group_change_text(a, b, dg, buf, sizeof(buf));
    text(buf[0] != '\0' ? buf : "same", buf[0] != '\0' ? &k_changed : &k_dim);
}

/* Ends text at byte `at` with a "..." mark, not inside a UTF-8 sequence; at + 4 fits its buffer. */
static void cut_text(char *buf, size_t at) {
    while (at > 0 && ((uint8_t)buf[at] & 0xC0U) == 0x80U) {
        at--;
    }
    memcpy(buf + at, "...", 4U);
}

/* Cuts text to the longest start that fits width with a "..." mark. Not a clip: Clay counts every clip as a
 * scroll container and has few, and Compare shows a row per line. */
static void fit_text(char *buf, size_t size, float width) {
    const size_t len = strlen(buf);
    if (nt_font_measure_n(s_font, buf, len, FONT, 0.0F).width <= width) {
        return;
    }
    const float room = width - nt_font_measure_n(s_font, "...", 3U, FONT, 0.0F).width;
    size_t lo = 0;
    size_t hi = len < size - 4U ? len : size - 4U;
    while (lo < hi) { /* the longest start that fits */
        const size_t mid = (lo + hi + 1U) / 2U;
        if (nt_font_measure_n(s_font, buf, mid, FONT, 0.0F).width <= room) {
            lo = mid;
        } else {
            hi = mid - 1U;
        }
    }
    cut_text(buf, lo);
}

/* Where a diff row's change text starts: its cells (640) and their gaps (20), then the list's scroll bar (12)
 * and a margin. */
#define CMP_CHANGE_X 680.0F

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_compare_diff(const fi_frame_t *a, const fi_frame_t *b, uint32_t r, float width) {
    static const nt_ui_label_style_t *const k_styles[] = {&k_dim, &k_changed, &k_bad, &k_state};
    const fi_diff_row_t *row = &s_cmp.diff.row[r];
    CELL_(20) {}
    CELL_(20) { textf(k_styles[row->kind], "%c", "=~-+"[row->kind]); }
    char buf[640];
    const uint32_t records[2] = {row->a, row->b};
    for (uint32_t side = 0; side < 2U; side++) {
        CELL_(70) {
            if (records[side] != FI_NONE) {
                (void)snprintf(buf, sizeof(buf), "@%u", records[side]);
                compare_link(buf, side, records[side], (fi_query_t){0}, 0, "");
            }
        }
    }
    fi_row_text(row->b != FI_NONE ? b : a, row->b != FI_NONE ? row->b : row->a, buf, sizeof(buf));
    fit_text(buf, sizeof(buf), 460.0F); /* a long request would run under the change text after it */
    CELL_(460) { text(buf, row->kind == FI_DIFF_SAME ? &k_dim : &k_text); }
    if (row->kind == FI_DIFF_CHANGED) {
        if (fi_change_text(a, b, &s_cmp.diff, row, buf, sizeof(buf)) >= sizeof(buf)) { /* the whole one: compare INDEX GROUP */
            cut_text(buf, sizeof(buf) - 4U);
        }
        fit_text(buf, sizeof(buf), width - CMP_CHANGE_X);
        text(buf, &k_changed);
    } else if (row->kind != FI_DIFF_SAME) {
        text(row->kind == FI_DIFF_ONLY_A ? "only in A" : "only in B", k_styles[row->kind]);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_compare_list(void) {
    static const char *const k_titles[] = {
        "Frame", "Draws", "Uploads", "Resources", "Operations", "GL calls by name", "Groups and their commands (click a group: fold; - only in A, + only in B, ~ changed)"};
    {
        const fi_frame_t *a = base_frame();
        const fi_frame_t *b = frame_sel();
        compare_cache(a, b);
        ROW_(10) {
            textf(&k_head, "A: frame %llu", (unsigned long long)a->view.counters.frame_sequence);
            textf(&k_dim, "(%s, %s)", s.files[s.base_file].name, a->view.platform == NT_GFX_CAPTURE_WEB ? "web" : "native");
            textf(&k_head, "  B: frame %llu", (unsigned long long)b->view.counters.frame_sequence);
            textf(&k_dim, "(%s, %s)", s.files[s.at.file].name, b->view.platform == NT_GFX_CAPTURE_WEB ? "web" : "native");
            if (button(s.compare_all ? "showing all" : "showing what differs", &k_text, s.compare_all, s.compare_all ? "show only what differs" : "show equal numbers and groups too")) {
                s.compare_all = !s.compare_all;
                s_cmp.dirty = true;
            }
        }
        if (s_cmp.row_count == 1) { /* only the groups title */
            text(a == b ? "A is this frame: select another frame as B (Ctrl+Left/Right, or Back)." : "The frames do not differ.", &k_dim);
        }
        const uint32_t list_id = nt_ui_id("compare");
        const uint32_t slot_id = nt_ui_id("compare_slot");
        CLAY({.id = (Clay_ElementId){.id = slot_id}, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}, .clip = {.vertical = true}}) {
            const float height = list_height(slot_id);
            const nt_ui_bbox_t slot = nt_ui_get_bbox(s_ctx, slot_id);
            const float width = slot.found ? slot.width : (float)g_nt_window.fb_width;
            const nt_ui_vlist_style_t vstyle = list_style(height);
            const nt_ui_vlist_range_t range = nt_ui_vlist_begin(s_ctx, NULL, list_id, s_cmp.row_count, ROW_H, NT_UI_AXIS_Y, &vstyle,
                                                                &(Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height)}}});
            for (uint32_t k = range.first; k <= range.last && k < s_cmp.row_count; ++k) {
                const cmp_row_t *row = &s_cmp.rows[k];
                const uint32_t row_id = nt_ui_vlist_item_id(s_ctx, k);
                id_scope(row_id); /* the row's links take ids from its own, as list rows recycle theirs */
                /* The rows a click folds or unfolds: their script text and hint, by kind. */
                static const char *const k_fold_text[] = {[CMP_FULL] = "fold runs", [CMP_SAME] = "same requests", [CMP_SHIFT] = "changed alike"};
                static const char *const k_fold_hint[] = {
                    [CMP_FULL] = "fold the runs of same and alike requests again", [CMP_SAME] = "show every request of the group", [CMP_SHIFT] = "show every request of the group"};
                nt_ui_interaction_t ev = {0};
                if (row->kind == CMP_GROUP) {
                    const fi_diff_group_t *dg = &s_cmp.diff.group[row->a];
                    ev = item(row_id, dg->b != FI_NONE ? b->group_key[dg->b] : a->group_key[dg->a], "click: %s the group's requests", s_cmp.open[row->a] != 0 ? "fold" : "show");
                } else if (row->kind == CMP_FULL || row->kind == CMP_SAME || row->kind == CMP_SHIFT) {
                    ev = item(row_id, k_fold_text[row->kind], "click: %s", k_fold_hint[row->kind]);
                }
                const bool fold = row->kind == CMP_GROUP || row->kind == CMP_FULL || row->kind == CMP_SAME || row->kind == CMP_SHIFT;
                CLAY({.id = (Clay_ElementId){.id = row_id},
                      .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ROW_H)}, .childGap = 4, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
                      .backgroundColor = fold && ev.hovered ? k_hover : (Clay_Color){0}}) {
                    switch ((cmp_kind_t)row->kind) {
                    case CMP_TITLE:
                        text(k_titles[row->a], &k_head);
                        break;
                    case CMP_NUMBER_HEAD:
                        CELL_(560) { text("number", &k_dim); }
                        CELL_(100) { text("A", &k_dim); }
                        CELL_(100) { text("B", &k_dim); }
                        CELL_(100) { text("B - A", &k_dim); }
                        break;
                    case CMP_DIFF_HEAD:
                        CELL_(40) {}
                        CELL_(70) { text("@A", &k_dim); }
                        CELL_(70) { text("@B", &k_dim); }
                        CELL_(460) { text("request", &k_dim); }
                        text("change", &k_dim);
                        break;
                    case CMP_FULL:
                        CELL_(40) {}
                        text("every request of the group shows (click: fold the runs of same and alike requests again)", &k_dim);
                        if (ev.clicked) {
                            s_cmp.full[row->a] = 0;
                            s_cmp.dirty = true;
                        }
                        break;
                    case CMP_NUMBER:
                        declare_compare_number(a, b, row->a);
                        break;
                    case CMP_GROUP:
                        declare_compare_group(a, b, row->a, ev.clicked);
                        break;
                    case CMP_DIFF:
                        declare_compare_diff(a, b, row->a, width);
                        break;
                    case CMP_SAME:
                        CELL_(40) {}
                        textf(&k_dim, "... %u same requests (click: show every request of the group)", row->n);
                        if (ev.clicked) {
                            s_cmp.full[row->a] = 1;
                            s_cmp.dirty = true;
                        }
                        break;
                    case CMP_SHIFT: {
                        char shift[256];
                        (void)fi_shift_text(a, b, &s_cmp.diff, &s_cmp.diff.row[row->b], shift, sizeof(shift));
                        CELL_(20) {}
                        CELL_(20) { text("~", &k_changed); }
                        textf(&k_changed, "%u requests changed alike: %s (click: show every request of the group)", row->n, shift);
                        if (ev.clicked) {
                            s_cmp.full[row->a] = 1;
                            s_cmp.dirty = true;
                        }
                        break;
                    }
                    }
                }
            }
            nt_ui_vlist_end(s_ctx);
        }
    }
}

static void declare_compare_page(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = CLAY_PADDING_ALL(8), .childGap = 4}, .backgroundColor = k_panel}) {
        if (s.base_file == FI_NONE) {
            text("No base frame. On Frames pick a frame and press B (or set base): it becomes A, and the frame you pick next is B.", &k_dim);
        } else {
            declare_compare_list();
        }
    }
}

// #endregion

// #region details
/* A record as a link: @N and its text. */
static void link_text(const char *what, uint32_t record, const char *body) {
    char buf[512];
    (void)snprintf(buf, sizeof(buf), "%s@%u  %s", what, record, body);
    record_line(buf, record);
}

static void link_line(const fi_frame_t *fr, const char *what, uint32_t record) {
    char body[400];
    fi_row_text(fr, record, body, sizeof(body));
    link_text(what, record, body);
}

/* What the selected-command panel needs from whole-frame scans, computed once per selection, not per UI frame. */
static struct {
    uint32_t epoch, at;
    fi_state_view_t st; /* compared with the previous draw and the previous GL draw */
    fi_verdict_t verdict;
    uint32_t children[40];
    uint32_t child_count, child_total;
    uint32_t gl_draw;           /* a merged draw's GL draw call */
    fi_named_t named[FI_NAMED]; /* the objects it names, each with its definition and the records that name it */
    uint32_t named_count, named_def[FI_NAMED], named_records[FI_NAMED];
} s_panel = {.epoch = FI_NONE};

static uint32_t panel_prev_draw(void) { return s_panel.st.was; }

/* Per object the selected record names: its latest definition and the records that name it, in one pass. */
static void panel_objects(const fi_frame_t *fr, uint32_t at) {
    s_panel.named_count = fi_named_objects(fr, at, s_panel.named);
    for (uint32_t k = 0; k < s_panel.named_count; k++) {
        s_panel.named_def[k] = FI_NONE;
        s_panel.named_records[k] = 0;
    }
    for (uint32_t i = 0; s_panel.named_count > 0 && i < fr->view.count; i++) {
        const nt_gfx_event_t *e = &fr->view.events[i];
        const bool definition = e->kind == NT_GFX_EVENT_DEFINITION && e->operation == NT_GFX_OP_CREATE;
        fi_named_t named[FI_NAMED];
        const uint32_t m = fi_named_objects(fr, i, named);
        for (uint32_t k = 0; k < s_panel.named_count; k++) {
            const fi_named_t *o = &s_panel.named[k];
            s_panel.named_def[k] = definition && e->object_kind == o->kind && e->object == o->object ? i : s_panel.named_def[k];
            s_panel.named_records[k] += names(named, m, o) ? 1U : 0U;
        }
    }
}

/* The filter line of an object: its name, a link to its definition, its GL name; built from the shown frame, so
 * it never names a record of the frame it was set in. */
static void declare_object_filter(const fi_frame_t *fr) {
    static struct {
        uint32_t epoch;
        fi_query_t q;
        fi_object_t o;
    } c = {.epoch = FI_NONE};
    if (c.epoch != s.frame_epoch || !same_query(c.q, s.at.f.query)) {
        c.epoch = s.frame_epoch;
        c.q = s.at.f.query;
        c.o = fi_object(fr, s.at.f.query.b, s.at.f.query.a);
    }
    char alias[FI_ALIAS_LEN];
    fi_alias_text(fr, s.at.f.query.b, s.at.f.query.a, alias, sizeof(alias));
    textf(&k_text, "showing records naming %s:", alias);
    if (c.o.definition != FI_NONE) {
        char what[24];
        (void)snprintf(what, sizeof(what), "defined @%u", c.o.definition);
        record_link(what, c.o.definition);
    } else {
        text("no definition in this frame", &k_dim);
    }
    if (c.o.gl_name != 0) {
        textf(&k_text, "GL name %u", c.o.gl_name);
    }
}

static void panel_cache(const fi_frame_t *fr, uint32_t at) {
    if (s_panel.epoch == s.frame_epoch && s_panel.at == at) {
        return;
    }
    s_panel.epoch = s.frame_epoch;
    s_panel.at = at;
    fi_state_at(fr, at, &s_panel.st);
    s_panel.child_count = 0;
    s_panel.child_total = 0;
    for (uint32_t i = at + 1U; i < fr->view.count; i++) {
        if (fr->parent[i] == at && s_panel.child_total++ < 40U) {
            s_panel.children[s_panel.child_count++] = i;
        }
    }
    s_panel.verdict = fi_verdict(fr, at);
    s_panel.gl_draw = fi_gl_draw(fr, at);
    panel_objects(fr, at);
}

static const fi_state_view_t *panel_state(const fi_frame_t *fr, uint32_t at) {
    panel_cache(fr, at);
    return &s_panel.st;
}

/* For a draw, the answer to "did it cost a GL draw call, and why": merged, or new and what broke the merge. */
static void declare_verdict(const fi_frame_t *fr, uint32_t id) {
    panel_cache(fr, id);
    const fi_verdict_t *v = &s_panel.verdict;
    switch ((fi_verdict_kind_t)v->kind) {
    case FI_VERDICT_MERGED:
        para(&k_warn, "MERGED: no new GL draw call; its range joined an earlier draw");
        if (fi_joined(fr, id) != FI_NONE) {
            link_line(fr, "joined ", fi_joined(fr, id));
        }
        if (s_panel.gl_draw != FI_NONE) {
            link_line(fr, "GL draw ", s_panel.gl_draw);
        }
        break;
    case FI_VERDICT_FAILED:
        para(&k_bad, "%s: nothing drawn", nt_gfx_result_name(fr->view.events[id].result));
        break;
    case FI_VERDICT_NEW:
        ROW_(0) {
            textf(&k_head, "NEW GL draw call %u of ", v->ordinal);
            number((fi_query_t){.kind = FI_Q_DRAW_CALL}, nt_gfx_draw_calls(&fr->view.counters), "GL draw calls issued");
        }
        if (!fi_is_mergeable_draw(&fr->view.events[id])) {
            para(&k_text, "instanced draws never merge: joining them would change gl_InstanceID");
        } else if (fr->brk[id] != FI_BREAK_NONE) {
            para(&k_warn, "not merged: %s", fi_break_name((fi_break_t)fr->brk[id]));
            if (fr->cause[id] != FI_NONE) {
                link_line(fr, "because of ", fr->cause[id]);
            }
        }
        break;
    case FI_VERDICT_NOT_DRAW:
        break;
    }
}

/* One object the selected record names: the name links to its definition, as every record link does; the record
 * count filters Commands to the records that name it, as a number on Information does. */
static void object_row(const fi_frame_t *fr, uint32_t k) {
    const fi_named_t *o = &s_panel.named[k];
    char buf[FI_ALIAS_LEN + 64];
    char alias[FI_ALIAS_LEN];
    char count[32];
    fi_alias_text(fr, o->kind, o->object, alias, sizeof(alias));
    (void)snprintf(buf, sizeof(buf), "%s: %s", o->field, alias);
    (void)snprintf(count, sizeof(count), "%u record%s", s_panel.named_records[k], s_panel.named_records[k] == 1 ? "" : "s");
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        if (s_panel.named_def[k] != FI_NONE) {
            record_line(buf, s_panel.named_def[k]);
        } else {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {4, 4, 1, 1}}}) { text(buf, &k_wrap); }
        }
        char meaning[FI_ALIAS_LEN + 32U];
        naming(fr, o->kind, o->object, meaning, sizeof(meaning));
        query_link(count, (fi_query_t){.kind = FI_Q_OBJECT, .a = o->object, .b = o->kind}, s_panel.named_records[k], meaning, 0, 0);
    }
}

static void declare_objects(const fi_frame_t *fr, uint32_t id) {
    panel_cache(fr, id);
    for (uint32_t k = 0; k < s_panel.named_count; k++) {
        if (k == 0) {
            section("Objects it names");
        }
        object_row(fr, k);
    }
}

static void declare_details(const fi_frame_t *fr) {
    const uint32_t id = s.at.selected;
    if (id == FI_NONE) {
        text("Click a row to see it here; -/+ folds.", &k_dim);
        return;
    }
    if (id >= FI_NODE_BASE) {
        text(fi_node_name((fi_node_t)(id - FI_NODE_BASE)), &k_head);
        return;
    }
    char body[600];
    fi_row_text(fr, id, body, sizeof(body));
    textf(&k_head, "@%u", id);
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) { text(body, &k_wrap); }
    declare_verdict(fr, id);
    if (fr->parent[id] < FI_NODE_BASE) {
        link_line(fr, "inside ", fr->parent[id]);
    } else {
        textf(&k_dim, "phase: %s", fi_node_name((fi_node_t)(fr->parent[id] - FI_NODE_BASE)));
    }
    const uint32_t g = fr->group[id];
    const fi_cell_t *metrics = &fr->summary.group[(size_t)g * FI_METRIC_COUNT];
    ROW_(6) { /* as a group row of Information: its numbers filter */
        textf(&k_dim, "group %s:", fr->group_key[g]);
        for (uint32_t m = 0; m < FI_METRIC_COUNT; m++) {
            const uint64_t value = m == FI_METRIC_BYTES ? metrics[m].sum : metrics[m].n;
            if (value > 0) {
                char buf[48];
                char meaning[FI_KEY_LEN + 16];
                (void)snprintf(buf, sizeof(buf), "%llu %s", (unsigned long long)value, fi_metric_names[m]);
                (void)snprintf(meaning, sizeof(meaning), "%s of %s", fi_metric_names[m], fr->group_key[g]);
                query_link(buf, (fi_query_t){.kind = FI_Q_GROUP, .a = g, .b = (uint8_t)m}, metrics[m].n, meaning, 0, 0);
            }
        }
    }
    declare_objects(fr, id);
    for (uint32_t k = 0; k < s_panel.child_count; k++) {
        if (k == 0) {
            section("GL calls and records it caused");
        }
        link_line(fr, "", s_panel.children[k]);
    }
    if (s_panel.child_total > s_panel.child_count) {
        textf(&k_dim, "... %u more", s_panel.child_total - s_panel.child_count);
    }
}

/* The record exactly as captured, last: everything above is read from it. */
static void declare_raw(const fi_frame_t *fr, uint32_t id) {
    const char *line = NULL;
    const size_t len = fi_record_text(fr, id, &line);
    char buf[1024];
    (void)snprintf(buf, sizeof(buf), "%.*s%s", (int)(len > 900 ? 900 : len), line, len > 900 ? " ..." : "");
    section("Record as captured");
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) { text(buf, &k_wrap); }
    const nt_gfx_event_t *e = &fr->view.events[id];
    if (e->kind <= NT_GFX_EVENT_ARGUMENT && e->object_kind != 0 && e->object_kind < FI_OBJECTS && e->object != 0) {
        char alias[FI_ALIAS_LEN];
        fi_alias_text(fr, e->object_kind, e->object, alias, sizeof(alias));
        textf(&k_dim, "obj %u is %s", e->object, alias);
    }
}
// #endregion

// #region state
static void state_line(const fi_frame_t *fr, const fi_state_line_t *l) {
    ROW_(6) {
        const nt_ui_label_style_t *style = l->inherited ? &k_dim : &k_text;
        CELL_(210) { text(l->name, l->changed ? &k_changed : style); }
        char body[400];
        if (l->now == FI_NONE) {
            text("unset", &k_dim);
        } else {
            fi_state_value(fr, l, l->now, body, sizeof(body));
            link_text(l->inherited ? "inherited " : "", l->now, body);
        }
    }
    if (l->changed && l->before != FI_NONE) {
        ROW_(6) {
            CELL_(210) { text("  was", &k_changed); }
            char body[400];
            fi_state_value(fr, l, l->before, body, sizeof(body));
            link_text("", l->before, body);
        }
    }
}

/* Request and GL state of a view; violet marks a value that differs from the record it is compared with.
 * `all` shows unchanged GL state too. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_state(const fi_frame_t *fr, const fi_state_view_t *st, bool *all) {
    static fi_state_line_t lines[FI_STATE_LINES];
    const uint32_t n = fi_state_lines(fr, st, *all, lines);
    const bool compared = st->was != FI_NONE;
    char title[96];
    char prefix[48];
    const bool link_was = st->compare == FI_COMPARE_PREVIOUS_DRAW; /* the frame start is only a point in time */
    (void)snprintf(title, sizeof(title), "Engine state  (violet: a different value than at the %s)", fi_compare_name(st->compare, false));
    section(compared ? title : "Engine state");
    if (compared && link_was) {
        (void)snprintf(prefix, sizeof(prefix), "%s ", fi_compare_name(st->compare, false));
        link_line(fr, prefix, st->was);
    }
    uint32_t k = 0;
    for (; k < n && !lines[k].gl; k++) {
        state_line(fr, &lines[k]);
    }
    const uint32_t prev_issue = st->was_gl_at;
    (void)snprintf(title, sizeof(title), "GL state  (violet: a different value than at the %s)", fi_compare_name(st->compare, true));
    section(prev_issue != FI_NONE ? title : "GL state");
    if (prev_issue != FI_NONE) {
        if (button(*all ? "show changes only" : "show all GL state", &k_text, false, *all ? "show only the state that changed" : "show every GL state, changed or not")) {
            *all = !*all;
        }
        if (link_was) {
            (void)snprintf(prefix, sizeof(prefix), "%s ", fi_compare_name(st->compare, true));
            link_line(fr, prefix, prev_issue);
        }
    }
    const uint32_t shown = n - k;
    for (; k < n; k++) {
        state_line(fr, &lines[k]);
    }
    if (st->gl.full) {
        text("more GL state than the inspector tracks: the rest is not shown", &k_warn);
    }
    if (shown == 0 && prev_issue != FI_NONE) {
        textf(&k_dim, "no GL state changed since the %s", fi_compare_name(st->compare, true));
    }
}
// #endregion

// #region counters
static void counter_row(const char *name, uint64_t counter, uint64_t recount, bool bytes) {
    ROW_(8) {
        CELL_(190) { text(name, counter != recount ? &k_bad : &k_text); }
        CELL_(170) {
            if (bytes) {
                textf(&k_text, "%llu (%.1f KiB)", (unsigned long long)counter, (double)counter / 1024.0);
            } else {
                textf(&k_text, "%llu", (unsigned long long)counter);
            }
        }
        if (counter != recount) {
            textf(&k_bad, "records give %llu", (unsigned long long)recount);
        }
    }
}

static void declare_counters(const fi_frame_t *fr) {
    const nt_gfx_counters_t *c = &fr->view.counters;
    static fi_counter_row_t rows[FI_COUNTER_ROWS];
    const uint32_t n = fi_counter_rows(fr, rows);
    section("Counters check");
    text("The frame's counters against a recount from its", &k_dim);
    text("records: a difference is a capture or inspector bug.", &k_dim);
    if (fr->view.overflow) {
        text("events truncated, counters complete: no check", &k_warn);
    }
    ROW_(8) {
        CELL_(190) { text("stream bytes", &k_text); }
        textf(&k_text, "%u (counter only: command sizes are not recorded)", c->stream_bytes);
    }
    for (int pass = 0; pass < 2; pass++) { /* differences first */
        for (uint32_t k = 0; k < n; k++) {
            const bool differs = !fr->view.overflow && rows[k].counter != rows[k].recount;
            if (differs == (pass == 0) && (rows[k].counter != 0 || rows[k].recount != 0)) {
                counter_row(rows[k].name, rows[k].counter, fr->view.overflow ? rows[k].counter : rows[k].recount, rows[k].bytes);
            }
        }
    }
}
// #endregion

// #region keys
static bool is_op_in(const fi_frame_t *fr, uint32_t id, uint32_t lo, uint32_t hi) {
    return id < fr->view.count && fr->view.events[id].kind == NT_GFX_EVENT_OP && fr->view.events[id].operation >= lo && fr->view.events[id].operation <= hi;
}

/* D/P: a jump to the next visible row (dir +1/-1) that is an operation in [lo, hi]. */
static void jump_to_op(int dir, uint32_t lo, uint32_t hi) {
    const fi_frame_t *fr = frame_sel();
    const uint32_t at = vis_index_of(s.at.selected);
    int64_t k = (int64_t)at;
    if (at == FI_NONE) {
        k = dir > 0 ? -1 : (int64_t)s.vis_count;
    }
    for (k += dir; k >= 0 && k < (int64_t)s.vis_count; k += dir) {
        if (is_op_in(fr, s.vis[k], lo, hi)) {
            s.jump = true;
            s.at.anchor = FI_NONE;
            s.at.selected = s.vis[k];
            s.follow = true;
            return;
        }
    }
}

static void move(int64_t delta) {
    if (s.vis_count == 0) {
        return;
    }
    const bool shift = s_keys.shift;
    if (!shift) {
        s.at.anchor = FI_NONE;
    } else if (s.at.anchor == FI_NONE) {
        s.at.anchor = s.at.selected;
    }
    const uint32_t at = vis_index_of(s.at.selected);
    int64_t k = (int64_t)at + delta;
    if (at == FI_NONE) { /* from before the first row going down, from after the last going up */
        k = delta > 0 ? delta - 1 : (int64_t)s.vis_count + delta;
    }
    k = k < 0 ? 0 : k;
    k = k >= (int64_t)s.vis_count ? (int64_t)s.vis_count - 1 : k;
    s.at.selected = s.vis[k];
    s.follow = true;
}

/* The selected record and the records it caused, or every record of a Shift range, as capture text, for an issue
 * or a PR. Returns the records written; *total counts the records there were. */
static uint32_t copy_text(const fi_frame_t *fr, char *out, size_t size, uint32_t *total) {
    uint32_t lo = 0;
    uint32_t hi = 0;
    const bool range = range_rows(fr, &lo, &hi);
    const uint32_t end = range ? hi + 1U : fr->view.count;
    size_t at = 0;
    uint32_t written = 0;
    *total = 0;
    out[0] = '\0';
    for (uint32_t k = range ? lo : s.at.selected; k < end; k++) {
        const uint32_t i = range ? fr->row[k] : k;
        if (i >= FI_NODE_BASE || (!range && i != s.at.selected && fr->parent[i] != s.at.selected)) {
            continue;
        }
        ++*total;
        if (at + 64U >= size) {
            continue;
        }
        const char *line = NULL;
        const size_t len = fi_record_text(fr, i, &line);
        const size_t room = size - at - 32U; /* the prefix and a cut mark */
        const int n = snprintf(out + at, size - at, "%s@%u %.*s%s\n", range || i == s.at.selected ? "" : "  ", i, (int)(len < room ? len : room), line, len < room ? "" : " ...");
        at += n > 0 && (size_t)n < size - at ? (size_t)n : size - at - 1U;
        written++;
    }
    return written;
}

static void step_frame(int dir) {
    int64_t f = s.at.file;
    int64_t k = (int64_t)s.at.frame + dir;
    while (k < 0 && f > 0) {
        f--;
        k += s.files[f].frame_count;
    }
    while (f < (int64_t)s.file_count && k >= (int64_t)s.files[f].frame_count) {
        k -= s.files[f].frame_count;
        f++;
    }
    if (k >= 0 && f < (int64_t)s.file_count) {
        s.jump = true;
        select_frame((uint32_t)f, (uint32_t)k);
    }
}

static void fold_selected(bool fold) {
    const uint32_t at = vis_index_of(s.at.selected);
    if (at != FI_NONE && s.vis_row[at] != FI_NONE) {
        s.collapsed[s.vis_row[at]] = fold ? 1U : 0U;
        s.dirty = true;
    }
}

/* The key table: handle_keys runs it and the status line prints it, so a hint names only what its key does. A
 * binding's mods must be held exactly, except Shift where MOD_SHIFT lets the action read it. */
enum { MOD_ALT = 1, MOD_CTRL = 2, MOD_SHIFT = 4 };
#define ALL_PAGES ((1U << PAGE_COUNT) - 1U)
#define ON_(page) (1U << (page))
typedef enum { ACT_BACK, ACT_FORWARD, ACT_FRAME, ACT_BASE, ACT_OPEN_FRAME, ACT_MOVE, ACT_FOLD, ACT_OP, ACT_PARENT, ACT_FOLLOW, ACT_CLEAR, ACT_COPY } action_t;
#define TO_END_ (1 << 30) /* a move past the list's end stops at its last row */
typedef struct {
    nt_key_t key;
    uint8_t mods;
    uint8_t pages;
    uint8_t action;
    int32_t arg;
    const char *hint; /* NULL: the binding before it names it */
} binding_t;

static const binding_t k_bindings[] = {
    {NT_KEY_ARROW_LEFT, MOD_ALT, ALL_PAGES, ACT_BACK, 0, "Alt+Left/Right: back/forward"},
    {NT_KEY_ARROW_RIGHT, MOD_ALT, ALL_PAGES, ACT_FORWARD, 0, NULL},
    {NT_KEY_ARROW_LEFT, MOD_CTRL, ALL_PAGES, ACT_FRAME, -1, "Ctrl+Left/Right: previous/next frame"},
    {NT_KEY_ARROW_RIGHT, MOD_CTRL, ALL_PAGES, ACT_FRAME, 1, NULL},
    {NT_KEY_B, 0, ALL_PAGES, ACT_BASE, 0, "B: set or clear Compare's base frame A"},
    {NT_KEY_ENTER, 0, ON_(PAGE_FRAMES), ACT_OPEN_FRAME, 0, "Enter: open the frame in Commands"},
    {NT_KEY_ARROW_DOWN, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_MOVE, 1, "Up/Down/PgUp/PgDn/Home/End: select (Shift: a range)"},
    {NT_KEY_ARROW_UP, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_MOVE, -1, NULL},
    {NT_KEY_PAGE_DOWN, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_MOVE, 30, NULL},
    {NT_KEY_PAGE_UP, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_MOVE, -30, NULL},
    {NT_KEY_HOME, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_MOVE, -TO_END_, NULL},
    {NT_KEY_END, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_MOVE, TO_END_, NULL},
    {NT_KEY_ARROW_LEFT, 0, ON_(PAGE_COMMANDS), ACT_FOLD, 1, "Left/Right: fold/unfold"},
    {NT_KEY_ARROW_RIGHT, 0, ON_(PAGE_COMMANDS), ACT_FOLD, 0, NULL},
    {NT_KEY_D, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_OP, NT_GFX_OP_DRAW, "D/P: next draw/pass (Shift: previous)"},
    {NT_KEY_P, MOD_SHIFT, ON_(PAGE_COMMANDS), ACT_OP, NT_GFX_OP_PASS, NULL},
    {NT_KEY_BACKSPACE, 0, ON_(PAGE_COMMANDS), ACT_PARENT, 0, "Backspace: parent"},
    {NT_KEY_ENTER, 0, ON_(PAGE_COMMANDS), ACT_FOLLOW, 0, "Enter: the draw it joined or what broke its merge"},
    {NT_KEY_ESCAPE, 0, ON_(PAGE_COMMANDS), ACT_CLEAR, 0, "Esc: clear filters"},
    {NT_KEY_C, MOD_CTRL, ON_(PAGE_COMMANDS), ACT_COPY, 0, "Ctrl+C: copy the selection or the range"},
};

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void run_binding(const binding_t *b) {
    const fi_frame_t *fr = frame_sel();
    const uint32_t sel = s.at.selected;
    uint32_t to = FI_NONE;
    switch ((action_t)b->action) {
    case ACT_BACK:
        go_back();
        break;
    case ACT_FORWARD:
        go_forward();
        break;
    case ACT_FRAME:
        step_frame(b->arg);
        break;
    case ACT_BASE:
        toggle_base();
        break;
    case ACT_OPEN_FRAME:
        open_frame();
        break;
    case ACT_MOVE:
        move(b->arg);
        break;
    case ACT_FOLD:
        fold_selected(b->arg != 0);
        break;
    case ACT_OP: /* a pass op is one operation; the draw ops are a run of them */
        jump_to_op(s_keys.shift ? -1 : 1, (uint32_t)b->arg, b->arg == NT_GFX_OP_DRAW ? NT_GFX_OP_DRAW_INDEXED_INSTANCED : (uint32_t)b->arg);
        break;
    case ACT_PARENT:
        to = sel != FI_NONE ? fi_parent(fr, sel) : FI_NONE;
        break;
    case ACT_FOLLOW:
        to = sel != FI_NONE ? follow_target(fr, sel) : FI_NONE;
        break;
    case ACT_CLEAR:
        s.jump = true;
        clear_filters();
        break;
    case ACT_COPY: {
        uint32_t lo = 0;
        uint32_t hi = 0;
        s.copy_requested = sel < fr->view.count || range_rows(fr, &lo, &hi);
        break;
    }
    }
    if (to != FI_NONE) {
        select_record(to);
    }
}

static void handle_keys(void) {
    if (s.file_count == 0) {
        return;
    }
    const bool list = frame_ok(frame_sel()); /* the Commands keys act on the command list */
    const int page = s.at.page;              /* a key that changes the page does not run the new page's binding */
    for (uint32_t k = 0; k < sizeof(k_bindings) / sizeof(k_bindings[0]); k++) {
        const binding_t *b = &k_bindings[k];
        const bool mods = s_keys.alt == ((b->mods & MOD_ALT) != 0) && s_keys.ctrl == ((b->mods & MOD_CTRL) != 0) && (!s_keys.shift || (b->mods & MOD_SHIFT) != 0);
        if (s_keys.pressed[b->key] && mods && (b->pages & ON_(page)) != 0 && (b->pages == ALL_PAGES || list)) {
            run_binding(b);
        }
    }
}

/* The status line's first line: the last Ctrl+C's notice, then what a click on the hovered item does. */
static void hint_line(char *out, size_t size) {
    const bool notice = s.notice[0] != '\0' && nt_time_now() < s.notice_until;
    const char *hint = s.file_count == 0 && s.hint[0] == '\0' ? "Open... picks capture files; frame_inspector file... opens them at start." : s.hint;
    (void)snprintf(out, size, "%s%s%s", notice ? s.notice : "", notice ? "   " : "", hint);
}

/* Its second: the keys of the page. */
static void keys_line(char *out, size_t size) {
    size_t at = 0;
    out[0] = '\0';
    if (s.at.page == PAGE_FRAMES) {
        at += (size_t)snprintf(out, size, "wheel: zoom   drag, Shift+wheel or the strip: pan   ");
    }
    for (uint32_t k = 0; s.file_count > 0 && k < sizeof(k_bindings) / sizeof(k_bindings[0]) && at < size; k++) {
        if (k_bindings[k].hint != NULL && (k_bindings[k].pages & ON_(s.at.page)) != 0) {
            const int n = snprintf(out + at, size - at, "%s   ", k_bindings[k].hint);
            at += n > 0 ? (size_t)n : 0U;
        }
    }
}

/* One line for the hint, cut to the width so hovering never moves the rows above; then the page's keys. */
static void declare_status(void) {
    char buf[512];
    hint_line(buf, sizeof(buf));
    fit_text(buf, sizeof(buf), s.fb_w - 20.0F);
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ROW_H)}}}) { text(buf, &k_text); }
        keys_line(buf, sizeof(buf));
        para(&k_dim, "%s", buf);
    }
}
// #endregion

// #region script
/* --script FILE: one step at a time, as a bot (see the file comment). A click finds its item by the text the item
 * declared last frame, moves the bot mouse to the item's box, presses and releases; every input step then lets
 * two frames pass, so an expectation reads the window after the step took effect. */
enum { SCRIPT_READ, SCRIPT_FIND, SCRIPT_PRESS, SCRIPT_RELEASE, SCRIPT_KEYS_UP };
enum { STEP_CLICK, STEP_DBL, STEP_HOVER, STEP_ABSENT }; /* the item steps, in the order of their names */
static struct {
    bool on, failed, done;
    const char *path;
    char *text; /* the whole file; lines are cut in place as they run */
    char *next;
    uint32_t line;
    uint32_t wait; /* frames to let pass before the next step */
    int phase;
    int mode; /* the item step running */
    char target[128];
    uint32_t nth, seen, found; /* found: the id of the nth item whose text starts with target, 0 before */
    uint32_t tries;            /* frames the click has looked for its item: a list may still scroll to it */
    nt_ui_bbox_t box;          /* the item's box last frame */
    bool shift;                /* the click holds Shift */
    uint8_t keys[4];           /* the keys the last key step holds, released the next frame */
    uint32_t key_count;
} s_script;

static void script_seen(uint32_t id, const char *text) {
    const size_t len = strlen(s_script.target);
    if (s_script.phase == SCRIPT_FIND && s_script.found == 0 && id != 0 && strncmp(text, s_script.target, len) == 0 && (text[len] == '\0' || text[len] == ' ') && ++s_script.seen == s_script.nth) {
        s_script.found = id;
    }
}

static void script_fail(const char *fmt, ...) NT_PRINTF_ATTR(1, 2);
static void script_fail(const char *fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    (void)fprintf(stderr, "frame_inspector: script %s:%u: %s\n", s_script.path, s_script.line, buf);
    s_script.failed = true;
    s_script.done = true;
    nt_app_quit();
}

/* The next word of a line, NULL at its end; "quotes" keep spaces inside a word and are dropped. */
static char *script_word(char **p) {
    char *start = *p;
    while (*start == ' ' || *start == '\t') {
        start++;
    }
    if (*start == '\0') {
        *p = start;
        return NULL;
    }
    char *out = start;
    char *in = start;
    bool quoted = false;
    for (; *in != '\0' && (quoted || (*in != ' ' && *in != '\t')); in++) {
        if (*in == '"') {
            quoted = !quoted;
        } else {
            *out++ = *in;
        }
    }
    *p = *in != '\0' ? in + 1 : in;
    *out = '\0';
    return start;
}

static bool script_key(const char *name, uint8_t *key) {
    static const struct {
        const char *name;
        nt_key_t key;
    } k_names[] = {{"left", NT_KEY_ARROW_LEFT},     {"right", NT_KEY_ARROW_RIGHT}, {"up", NT_KEY_ARROW_UP}, {"down", NT_KEY_ARROW_DOWN}, {"enter", NT_KEY_ENTER},    {"esc", NT_KEY_ESCAPE},
                   {"backspace", NT_KEY_BACKSPACE}, {"home", NT_KEY_HOME},         {"end", NT_KEY_END},     {"pgup", NT_KEY_PAGE_UP},    {"pgdn", NT_KEY_PAGE_DOWN}, {"tab", NT_KEY_TAB}};
    if (name[0] >= 'a' && name[0] <= 'z' && name[1] == '\0') {
        *key = (uint8_t)(NT_KEY_A + (name[0] - 'a'));
        return true;
    }
    for (uint32_t k = 0; k < sizeof(k_names) / sizeof(k_names[0]); k++) {
        if (strcmp(name, k_names[k].name) == 0) {
            *key = (uint8_t)k_names[k].key;
            return true;
        }
    }
    return false;
}

static const char *const k_page_names[PAGE_COUNT] = {"frames", "commands", "info", "compare", "init", "end"};

static uint32_t frame_index(uint32_t file, uint32_t frame) {
    for (uint32_t f = 0; f < file; f++) {
        frame += s.files[f].frame_count;
    }
    return frame;
}

/* The window's value of an expectation's key, as the script writes it; false for an unknown key. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool script_value(const char *key, char *buf, size_t size) {
    static const char *const k_views[VIEW_COUNT] = {"logical", "raw", "gl"};
    if (strcmp(key, "page") == 0) {
        (void)snprintf(buf, size, "%s", k_page_names[s.at.page]);
    } else if (strcmp(key, "frame") == 0) {
        (void)snprintf(buf, size, "%u", frame_index(s.at.file, s.at.frame));
    } else if (strcmp(key, "base") == 0) {
        (void)snprintf(buf, size, "%s", "none");
        if (s.base_file != FI_NONE) {
            (void)snprintf(buf, size, "%u", frame_index(s.base_file, s.base_frame));
        }
    } else if (strcmp(key, "selected") == 0) {
        row_name(s.at.selected, buf, size);
    } else if (strcmp(key, "anchor") == 0) {
        row_name(s.at.anchor, buf, size);
    } else if (strcmp(key, "filter") == 0) {
        (void)snprintf(buf, size, "%s", s.at.f.query.kind != FI_Q_NONE ? s.at.f.label : "");
    } else if (strcmp(key, "find") == 0) {
        (void)snprintf(buf, size, "%s", s.at.f.find);
    } else if (strcmp(key, "draws") == 0 || strcmp(key, "problems") == 0) {
        (void)snprintf(buf, size, "%d", key[0] == 'd' ? s.at.f.draws_only : s.at.f.problems);
    } else if (strcmp(key, "view") == 0) {
        (void)snprintf(buf, size, "%s", k_views[s.at.view]);
    } else if (strcmp(key, "range") == 0) {
        (void)snprintf(buf, size, "%s", s.at.f.range_end != 0 ? "set" : "none");
    } else if (strcmp(key, "back") == 0 || strcmp(key, "fwd") == 0) {
        (void)snprintf(buf, size, "%u", key[0] == 'b' ? s.history_count : s.future_count);
    } else if (strcmp(key, "shown") == 0) {
        (void)snprintf(buf, size, "%d", s.at.selected != FI_NONE && vis_index_of(s.at.selected) != FI_NONE);
    } else if (strcmp(key, "rows") == 0) {
        (void)snprintf(buf, size, "%u", s.vis_count);
    } else if (strcmp(key, "status") == 0) { /* both lines of it */
        hint_line(buf, size);
        const size_t len = strlen(buf);
        if (len + 3U < size) {
            buf[len] = ' ';
            keys_line(buf + len + 1U, size - len - 1U);
        }
    } else {
        return false;
    }
    return true;
}

/* expect KEY=VALUE or KEY~TEXT (contains), each word of the line. */
static void script_expect(char *p) {
    char actual[640];
    for (char *word = script_word(&p); word != NULL && !s_script.failed; word = script_word(&p)) {
        const size_t at = strcspn(word, "=~");
        if (word[at] == '\0') {
            script_fail("expect needs KEY=VALUE or KEY~TEXT, not %s", word);
            return;
        }
        const bool contains = word[at] == '~';
        word[at] = '\0';
        const char *want = word + at + 1;
        if (!script_value(word, actual, sizeof(actual))) {
            script_fail("unknown expect key %s", word);
        } else if (contains ? strstr(actual, want) == NULL : strcmp(actual, want) != 0) {
            script_fail("expected %s%c%s, got \"%s\"", word, contains ? '~' : '=', want, actual);
        }
    }
}

/* The step's item: TEXT, then N (the N-th item whose text starts with TEXT as a word, from 1) and, for a click,
 * the word shift. Any other word fails the step. */
static bool script_target(const char *cmd, char *p, bool shift_ok) {
    const char *target = script_word(&p);
    if (target == NULL) {
        script_fail("%s needs a text", cmd);
        return false;
    }
    (void)snprintf(s_script.target, sizeof(s_script.target), "%s", target);
    s_script.nth = 1;
    s_script.shift = false;
    for (const char *word = script_word(&p); word != NULL; word = script_word(&p)) {
        char *end = NULL;
        const unsigned long nth = strtoul(word, &end, 10);
        if (shift_ok && strcmp(word, "shift") == 0) {
            s_script.shift = true;
        } else if (isdigit((unsigned char)word[0]) && *end == '\0' && nth >= 1 && nth < 100000) {
            s_script.nth = (uint32_t)nth;
        } else {
            script_fail("%s %s: unexpected word %s", cmd, target, word);
            return false;
        }
    }
    s_script.seen = 0;
    s_script.found = 0;
    s_script.tries = 0;
    s_script.box = (nt_ui_bbox_t){0};
    s_script.phase = SCRIPT_FIND; /* this frame's items declare their text */
    return true;
}

static bool script_key_step(char *p) {
    char *spec = script_word(&p);
    if (spec == NULL || script_word(&p) != NULL) {
        script_fail("key needs one [alt+][ctrl+][shift+]NAME");
        return false;
    }
    s_script.key_count = 0;
    for (char *plus = strchr(spec, '+'); plus != NULL; plus = strchr(spec, '+')) {
        *plus = '\0';
        nt_key_t mod = NT_KEY_COUNT;
        mod = strcmp(spec, "alt") == 0 ? NT_KEY_LALT : mod;
        mod = strcmp(spec, "ctrl") == 0 ? NT_KEY_LCTRL : mod;
        mod = strcmp(spec, "shift") == 0 ? NT_KEY_LSHIFT : mod;
        if (mod == NT_KEY_COUNT || s_script.key_count == 3U) {
            script_fail("unknown modifier %s", spec);
            return false;
        }
        s_script.keys[s_script.key_count++] = (uint8_t)mod;
        spec = plus + 1;
    }
    if (!script_key(spec, &s_script.keys[s_script.key_count])) {
        script_fail("unknown key %s", spec);
        return false;
    }
    s_script.key_count++;
    for (uint32_t k = 0; k < s_script.key_count; k++) {
        nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_KEY, .key = {s_script.keys[k], true}});
    }
    s_script.phase = SCRIPT_KEYS_UP;
    return true;
}

static bool script_type(char *p) {
    const char *typed = script_word(&p);
    if (typed == NULL || script_word(&p) != NULL) {
        script_fail("type needs one TEXT (quote it to keep spaces)");
        return false;
    }
    for (const char *c = typed; *c != '\0'; c++) {
        if ((uint8_t)*c >= 0x80U) { /* a byte of UTF-8 is no code point */
            script_fail("type takes ASCII text only");
            return false;
        }
    }
    for (const char *c = typed; *c != '\0'; c++) {
        nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_CHAR, .cp = (uint8_t)*c});
    }
    s_script.wait = 2;
    return true;
}

/* The item a step found, once its box stops moving (a list may still scroll to it) and while it is on screen. */
static bool script_found(nt_ui_bbox_t *out) {
    const nt_ui_bbox_t box = s_script.found != 0 ? nt_ui_get_bbox(s_ctx, s_script.found) : (nt_ui_bbox_t){0};
    const bool still = box.found && box.x == s_script.box.x && box.y == s_script.box.y && box.width == s_script.box.width;
    s_script.box = box;
    if (!still && ++s_script.tries < 120U) {
        s_script.seen = 0;
        s_script.found = 0;
        return false;
    }
    const float x = box.x + (box.width * 0.5F);
    const float y = box.y + (box.height * 0.5F);
    if (!box.found) {
        script_fail("no clickable item \"%s\" (#%u) on page %s: %u seen", s_script.target, s_script.nth, k_page_names[s.at.page], s_script.seen);
    } else if (!still) {
        script_fail("item \"%s\" (#%u) still moves after %u frames", s_script.target, s_script.nth, s_script.tries);
    } else if (x < 0.0F || y < 0.0F || x >= s.fb_w || y >= (float)g_nt_window.fb_height) {
        script_fail("item \"%s\" (#%u) is off screen at %.0f,%.0f", s_script.target, s_script.nth, (double)x, (double)y);
    } else {
        *out = box;
        return true;
    }
    return false;
}

static void script_inject_mouse(nt_input_event_kind_t kind, float x, float y, uint8_t buttons) {
    nt_input_inject((nt_input_event_t){.kind = (uint8_t)kind, .mouse = {.x = x, .y = y, .buttons = buttons}});
}

/* Runs before the poll: input steps inject this frame's input; reading runs steps until one needs frames. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void script_step(void) {
    if (!s_script.on || s_script.done) {
        return;
    }
    if (s_script.wait > 0) {
        s_script.wait--;
        return;
    }
    switch (s_script.phase) {
    case SCRIPT_FIND: {
        if (s_script.mode == STEP_ABSENT) { /* one frame of items is the answer */
            if (s_script.found != 0) {
                script_fail("item \"%s\" is on page %s", s_script.target, k_page_names[s.at.page]);
            }
            s_script.phase = SCRIPT_READ;
            break;
        }
        nt_ui_bbox_t box = {0};
        if (!script_found(&box)) {
            return;
        }
        script_inject_mouse(NT_INPUT_EV_MOUSE_MOVE, box.x + (box.width * 0.5F), box.y + (box.height * 0.5F), 0);
        if (s_script.shift) {
            nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_KEY, .key = {NT_KEY_LSHIFT, true}});
        }
        s_script.phase = SCRIPT_PRESS;
        return;
    }
    case SCRIPT_PRESS: /* last frame's layout had the pointer over the item: a list clips the rows it scrolls past */
        if (nt_ui_pointer_hot(s_ctx, 0).id != s_script.found) {
            script_fail("item \"%s\" (#%u) is not under the pointer: clipped or covered", s_script.target, s_script.nth);
            return;
        }
        if (s_script.mode == STEP_HOVER) { /* that frame declared its hint */
            s_script.phase = SCRIPT_READ;
            break;
        }
        script_inject_mouse(NT_INPUT_EV_MOUSE_BUTTONS, 0.0F, 0.0F, 1);
        s_script.phase = SCRIPT_RELEASE;
        return;
    case SCRIPT_RELEASE: {
        const bool again = s_script.mode == STEP_DBL;
        script_inject_mouse(NT_INPUT_EV_MOUSE_BUTTONS, 0.0F, 0.0F, 0);
        s_script.mode = again ? STEP_CLICK : s_script.mode;
        s_script.phase = again ? SCRIPT_PRESS : SCRIPT_READ;
        s_script.wait = again ? 0U : 2U;
        if (s_script.shift) { /* held through the release, which is the click */
            s_script.keys[0] = NT_KEY_LSHIFT;
            s_script.key_count = 1;
            s_script.phase = SCRIPT_KEYS_UP;
            s_script.wait = 0;
        }
        return;
    }
    case SCRIPT_KEYS_UP:
        for (uint32_t k = s_script.key_count; k-- > 0;) {
            nt_input_inject((nt_input_event_t){.kind = NT_INPUT_EV_KEY, .key = {s_script.keys[k], false}});
        }
        s_script.phase = SCRIPT_READ;
        s_script.wait = 2;
        return;
    default:
        break;
    }
    static const char *const k_steps[] = {"click", "dbl", "hover", "absent"};
    while (!s_script.done && s_script.next != NULL && *s_script.next != '\0') {
        char *line = s_script.next;
        char *end = line + strcspn(line, "\r\n");
        s_script.next = *end != '\0' ? end + 1 + (end[0] == '\r' && end[1] == '\n' ? 1 : 0) : end;
        *end = '\0';
        s_script.line++;
        char *p = line;
        const char *cmd = script_word(&p);
        if (cmd == NULL || cmd[0] == '#') {
            continue;
        }
        if (strcmp(cmd, "expect") == 0) {
            script_expect(p);
            continue;
        }
        for (uint32_t m = 0; m < sizeof(k_steps) / sizeof(k_steps[0]); m++) {
            if (strcmp(cmd, k_steps[m]) == 0) {
                s_script.mode = (int)m;
                (void)script_target(cmd, p, m == STEP_CLICK);
                return;
            }
        }
        if (strcmp(cmd, "key") == 0) {
            (void)script_key_step(p);
            return;
        }
        if (strcmp(cmd, "type") == 0) {
            (void)script_type(p);
            return;
        }
        script_fail("unknown step %s", cmd);
        return;
    }
    if (!s_script.done && !s_script.failed) {
        (void)printf("frame_inspector: script %s passed (%u lines)\n", s_script.path, s_script.line);
    }
    if (!s_script.done) {
        s_script.done = true;
        nt_app_quit();
    }
}

static void script_load(const char *path) {
    s_script.on = true;
    s_script.path = path;
    const nt_fs_request_t req = nt_fs_read_file(path);
    uint32_t size = 0;
    uint8_t *data = nt_fs_state(req) == NT_FS_STATE_DONE ? nt_fs_take_data(req, &size) : NULL;
    nt_fs_free(req);
    s_script.text = (char *)calloc((size_t)size + 1U, 1);
    NT_ASSERT(s_script.text != NULL);
    if (data == NULL) { /* the window shows nothing to test: fail on the first frame */
        s_script.failed = true;
        (void)fprintf(stderr, "frame_inspector: cannot read script %s\n", path);
    } else {
        memcpy(s_script.text, data, size);
        free(data);
    }
    s_script.next = s_script.text;
    s_script.wait = 3; /* the first frames load the font and lay the window out */
}
// #endregion

// #region frame
/* The selected frame, with previous/next. */
static void declare_frame_picker(void) {
    text("  ", &k_dim);
    if (button("<", &k_text, false, "the previous frame (Ctrl+Left)")) {
        step_frame(-1);
    }
    if (button(">", &k_text, false, "the next frame (Ctrl+Right)")) {
        step_frame(1);
    }
    const fi_frame_t *fr = frame_sel();
    textf(&k_head, "frame %llu", (unsigned long long)fr->view.counters.frame_sequence);
    textf(&k_dim, "(%u/%u in %s, %s)", s.at.frame + 1U, s.files[s.at.file].frame_count, s.files[s.at.file].name, frame_ok(fr) && fr->view.platform == NT_GFX_CAPTURE_WEB ? "web" : "native");
    if (frame_ok(fr)) {
        declare_banners(fr);
    }
}

static void declare_menu(void) {
    static const char *const k_pages[PAGE_COUNT] = {"Frames", "Commands", "Information", "Compare", "Init state", "End state"};
    static const char *const k_page_hints[PAGE_COUNT] = {"the frames of every file",
                                                         "the frame's records as a tree, with the selection's details",
                                                         "the frame's numbers; each number filters Commands",
                                                         "the frame against Compare's base frame A",
                                                         "the GL state the frame started with",
                                                         "the GL state the frame left"};
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        if (button("Open...", &k_text, false, "open capture files")) {
            s.open_requested = true;
        }
        if (button("< back", s.history_count > 0 ? &k_text : &k_dim, false, "return to the place before the last jump (Alt+Left)")) {
            go_back();
        }
        if (button("fwd >", s.future_count > 0 ? &k_text : &k_dim, false, "undo Back (Alt+Right)")) {
            go_forward();
        }
        text("  ", &k_dim);
        for (int p = 0; p < PAGE_COUNT; p++) {
            if (button(k_pages[p], &k_head, s.at.page == p, k_page_hints[p]) && s.file_count > 0) {
                s.jump = true;
                s.at.page = p;
            }
        }
        if (s.file_count > 0) { /* the frame and its banners give way first when the row is too narrow */
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .clip = {.horizontal = true}}) {
                declare_frame_picker();
            }
        }
    }
}

static void declare_ui(void) {
    s.hint[0] = '\0';
    CLAY({.id = CLAY_ID("root"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = CLAY_PADDING_ALL(6), .childGap = 6},
          .backgroundColor = k_bg}) {
        id_scope(nt_ui_id("menu"));
        declare_menu();
        id_scope(nt_ui_id(k_page_names[s.at.page])); /* a page's items keep their ids whatever the menu shows */
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
            if (s.file_count == 0 || s.at.page == PAGE_FRAMES) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) { declare_frames(); }
            } else if (!frame_ok(frame_sel())) {
                const fi_frame_t *fr = frame_sel();
                textf(&k_bad, "frame rejected: %s at line %u:%u", fr->error != NULL ? fr->error : "?", fr->error_line, fr->error_col);
            } else if (s.at.page == PAGE_COMMANDS) {
                declare_tree();
                id_scope(nt_ui_id("panel"));
                declare_selection();
            } else if (s.at.page == PAGE_INFO) {
                declare_info_page();
            } else if (s.at.page == PAGE_COMPARE) {
                declare_compare_page();
            } else {
                declare_frame_state(frame_sel(), s.at.page == PAGE_END);
            }
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) { declare_status(); }
    }
}

static void try_bind(void) {
    if (!s_bound_atlas && nt_resource_is_ready(s_atlas)) {
        const uint32_t white = nt_atlas_find_region(s_atlas, ASSET_ATLAS_REGION_FRAME_INSPECTOR_ATLAS__WHITE.value);
        NT_ASSERT(white != NT_ATLAS_INVALID_REGION);
        nt_ui_set_atlas_white_region(s_ctx, s_atlas, white);
        s_bound_atlas = true;
    }
    if (!s_bound_font && nt_resource_pack_state(nt_hash32_str("frame_inspector")) == NT_PACK_STATE_READY) {
        uint32_t size = 0;
        const uint8_t *bytes = nt_resource_entry_bytes(nt_hash32_str("frame_inspector"), ASSET_FONT_FRAME_INSPECTOR_MONO, &size);
        nt_font_fill(s_font, bytes, size);
        nt_ui_set_font(s_ctx, 0U, s_font);
        s_bound_font = true;
    }
    if (nt_program_ref_update(&s_sprite_program)) {
        nt_material_set_program(s_sprite_material, s_sprite_program.program);
    }
    if (nt_program_ref_update(&s_text_program)) {
        nt_material_set_program(s_text_material, s_text_program.program);
    }
}

/* Side effects the UI asked for, run between frames; an automated run (monkey, script) drops them. */
static void run_requests(void) {
    const bool automated = s_monkey.on || s_script.on;
    if (!automated && s.open_requested) {
        open_files(); /* the dialog blocks the loop until it closes */
    }
    if (s.copy_requested && s.file_count > 0) {
        static char out[32768];
        uint32_t total = 0;
        const uint32_t n = copy_text(frame_sel(), out, sizeof(out), &total);
        if (!automated) {
            nt_clipboard_set_text(out);
        }
        if (n == total) {
            (void)snprintf(s.notice, sizeof(s.notice), "copied %u record%s as capture text", n, n == 1 ? "" : "s");
        } else { /* the clipboard text has a limit */
            (void)snprintf(s.notice, sizeof(s.notice), "copied %u of %u records as capture text: the rest did not fit", n, total);
        }
        s.notice_until = nt_time_now() + 3.0;
    }
    if (!automated && s.close_file != FI_NONE) {
        close_file(s.close_file);
    }
    s.open_requested = false;
    s.copy_requested = false;
    s.close_file = FI_NONE;
}

/* After nt_ui_begin, which fixed this frame's key owner: a focused field's keys stay its. */
static void ui_keys(void) {
    if (!nt_ui_wants_keyboard(s_ctx)) {
        s.find_editing = false;
        handle_keys();
    }
}

static void frame(void) {
    run_requests();
    nt_window_poll();
    nt_gfx_begin_frame();
    const place_t before = s.at;
    script_step(); /* bot input before the poll publishes this frame's input */
    nt_input_poll();
    read_keys();
    if (s_monkey.on) {
        monkey_frame_time();
        monkey_input(s.fb_w > 0.0F ? s.fb_w : 1600.0F, (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 900));
    }
    nt_arena_reset(&g_nt_mem_scratch);
    nt_resource_step();
    try_bind();
    nt_font_step();
    if (s.dirty) {
        rebuild_rows();
    }
    const float fb_w = (float)(g_nt_window.fb_width > 0 ? g_nt_window.fb_width : 1600);
    const float fb_h = (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 900);
    s.fb_w = fb_w;
    const nt_ui_scale_t scale = nt_ui_compute_scale(&(nt_ui_scale_desc_t){.ref_w = fb_w, .ref_h = fb_h, .mode = NT_UI_SCALE_EXPAND}, fb_w, fb_h);
    const nt_ui_scale_ortho_t ortho = nt_ui_scale_ortho(&scale);
    mat4 proj;
    mat4 view;
    glm_ortho(ortho.left, ortho.right, ortho.bottom, ortho.top, -1.0F, 1.0F, proj);
    glm_mat4_identity(view);
    nt_frame_uniforms_t uniforms = {0};
    memcpy(uniforms.view_proj, proj, 64);
    memcpy(uniforms.view, view, 64);
    memcpy(uniforms.proj, proj, 64);
    uniforms.resolution[0] = fb_w;
    uniforms.resolution[1] = fb_h;
    uniforms.resolution[2] = 1.0F / fb_w;
    uniforms.resolution[3] = 1.0F / fb_h;
    uniforms.near_far[0] = -1.0F;
    uniforms.near_far[1] = 1.0F;

    const nt_material_info_t *sprite = nt_material_get_info(s_sprite_material);
    const nt_material_info_t *txt = nt_material_get_info(s_text_material);
    const bool can_render = s_bound_atlas && s_bound_font && sprite != NULL && nt_gfx_program_ready(sprite->program) && txt != NULL && nt_gfx_program_ready(txt->program);
    /* The wheel over the tracks (last frame's layout) belongs to the frame axis: the UI gets the pointer without it. */
    nt_pointer_t pointer = *frame_pointer();
    const nt_ui_bbox_t tracks = nt_ui_get_bbox(s_ctx, CLAY_ID("tracks").id);
    const bool over = s.at.page == PAGE_FRAMES && tracks.found && pointer.x >= tracks.x && pointer.x < tracks.x + tracks.width && pointer.y >= tracks.y && pointer.y < tracks.y + tracks.height;
    s.track_wheel = over && !s_keys.shift ? pointer.wheel_dy : 0.0F;
    s.track_pan = over ? pointer.wheel_dx - (s_keys.shift ? pointer.wheel_dy : 0.0F) : 0.0F;
    if (over) {
        pointer.wheel_dx = 0.0F;
        pointer.wheel_dy = 0.0F;
    }
    if (can_render) {
        nt_ui_begin(
            s_ctx,
            &(nt_ui_frame_desc_t){
                .layout_w = scale.logical_w, .layout_h = scale.logical_h, .dt = g_nt_app.dt, .pointers = &pointer, .pointer_count = 1, .viewport = nt_ui_viewport_from_scale(&scale, g_nt_window.dpr)});
        if (s.dirty) {
            rebuild_rows(); /* keys move over the rows the last click left */
        }
        ui_keys();
        if (s.dirty) {
            rebuild_rows();
        }
        declare_ui();
        nt_ui_end(s_ctx);
    } else {
        handle_keys(); /* no UI frame while assets load: last frame's key owner is stale and nothing else owns the keys */
    }
    if (s.jump && !same_place(&before, &s.at)) { /* a jump that changed nothing leaves no Back step */
        push_place(&before);
    }
    s.jump = false;
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {k_bg.r / 255.0F, k_bg.g / 255.0F, k_bg.b / 255.0F, 1.0F}, .clear_depth = 1.0F});
    if (can_render) {
        nt_gfx_bind_uniform_block(NT_GFX_SLOT_GLOBALS, &uniforms, sizeof(uniforms));
        const nt_ui_target_t target = nt_ui_scale_make_target(&scale);
        nt_ui_walk(s_ctx, &target);
    }
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    nt_window_swap_buffers();
}
// #endregion

// #region main
/* Files to open, --monkey SECONDS [SEED], and where the window opens: --frame INDEX (the frame's index across
 * the files), --base INDEX (Compare's A), --page frames|commands|info|compare|init|end, --select RECORD (its
 * @ number), --object FIELD (filter Commands to the object the selected record names by FIELD), --filter TEXT. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void parse_args(int argc, char *argv[]) {
    const char *frame = NULL;
    const char *base = NULL;
    const char *page = NULL;
    const char *select = NULL;
    const char *filter = NULL;
    const char *object = NULL;
    for (int a = 1; a < argc; a++) {
        const char *arg = argv[a];
        const bool value = a + 1 < argc;
        if (strcmp(arg, "--frame") == 0 && value) {
            frame = argv[++a];
        } else if (strcmp(arg, "--base") == 0 && value) {
            base = argv[++a];
        } else if (strcmp(arg, "--page") == 0 && value) {
            page = argv[++a];
        } else if (strcmp(arg, "--select") == 0 && value) {
            select = argv[++a];
        } else if (strcmp(arg, "--filter") == 0 && value) {
            filter = argv[++a];
        } else if (strcmp(arg, "--object") == 0 && value) {
            object = argv[++a];
        } else if (strcmp(arg, "--script") == 0 && value) {
            script_load(argv[++a]);
        } else if (strcmp(arg, "--monkey") == 0 && value) {
            s_monkey.on = true;
            s_monkey.seconds = strtod(argv[++a], NULL);
            s_monkey.seed = 1U;
            if (a + 1 < argc && isdigit((unsigned char)argv[a + 1][0])) {
                s_monkey.seed = (uint32_t)strtoul(argv[++a], NULL, 10);
            }
            s_monkey.seed = s_monkey.seed != 0 ? s_monkey.seed : 1U;
        } else if (strncmp(arg, "--", 2) == 0) {
            nt_log_error(
                "frame_inspector: unknown option %s (--frame N, --base N, --page frames|commands|info|compare|init|end, --select N, --object FIELD, --filter TEXT, --monkey S [SEED], --script FILE)",
                arg);
        } else {
            add_file(arg);
        }
    }
    if (s.file_count == 0) {
        return;
    }
    uint32_t file = 0;
    uint32_t at = 0;
    char *end = NULL;
    const uint64_t index = frame != NULL ? strtoull(frame, &end, 10) : 0U;
    if (frame != NULL && isdigit((unsigned char)frame[0]) && *end == '\0' && fi_frame_at(s.files, s.file_count, index, &file, &at)) {
        select_frame(file, at);
    } else if (frame != NULL) {
        nt_log_error("frame_inspector: no readable frame %s in the open files", frame);
    }
    const uint64_t base_index = base != NULL ? strtoull(base, &end, 10) : 0U;
    if (base != NULL && !(isdigit((unsigned char)base[0]) && *end == '\0' && fi_frame_at(s.files, s.file_count, base_index, &s.base_file, &s.base_frame))) {
        nt_log_error("frame_inspector: no readable base frame %s in the open files", base);
    }
    const fi_frame_t *fr = frame_sel();
    const uint32_t record = select != NULL ? (uint32_t)strtoul(select[0] == '@' ? select + 1 : select, NULL, 10) : FI_NONE;
    fi_named_t named[FI_NAMED];
    const uint32_t n = object != NULL && select != NULL && frame_ok(fr) && record < fr->view.count ? fi_named_objects(fr, record, named) : 0U;
    uint32_t k = 0;
    while (k < n && strcmp(named[k].field, object) != 0) {
        k++;
    }
    if (k < n) {
        char meaning[FI_ALIAS_LEN + 32U];
        naming(fr, named[k].kind, named[k].object, meaning, sizeof(meaning));
        apply_query((fi_query_t){.kind = FI_Q_OBJECT, .a = named[k].object, .b = named[k].kind}, meaning, 0, 0);
    } else if (object != NULL) {
        nt_log_error("frame_inspector: --object %s needs --select of a record that names an object by that field", object);
    }
    if (filter != NULL) {
        (void)snprintf(s.at.f.find, sizeof(s.at.f.find), "%s", filter);
        s.dirty = true;
    }
    if (select != NULL && frame_ok(fr) && record < fr->view.count) {
        select_record(record);
    } else if (select != NULL) {
        nt_log_error("frame_inspector: frame %llu has no record %s", (unsigned long long)fr->view.counters.frame_sequence, select);
    }
    int p = 0;
    while (page != NULL && p < PAGE_COUNT && strcmp(page, k_page_names[p]) != 0) {
        p++;
    }
    if (page != NULL && p == PAGE_COUNT) {
        nt_log_error("frame_inspector: unknown --page %s (frames, commands, info, compare, init, end)", page);
    } else if (page != NULL) {
        s.at.page = p;
    }
}

static nt_material_t make_material(const char *label) {
    return nt_material_create(&(nt_material_create_desc_t){.blend = nt_blend_alpha_premultiplied(), .depth_test = false, .depth_write = false, .cull_mode = NT_CULL_NONE, .label = label});
}

/* query FILE... [--frame INDEX] COMMAND [ARGS], or --serve FILE... [--frame INDEX] with a command per stdin
 * line: answers on stdout, no window and no gfx. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static int run_query(int argc, char *argv[]) {
    static fi_file_t files[MAX_FILES];
#ifdef _WIN32
    (void)_setmode(_fileno(stdout), _O_BINARY); /* answers end in \n on every OS: a client matches "= ok" exactly */
#endif
    const bool serve = strcmp(argv[1], "--serve") == 0;
    (void)nt_fs_init();
    fi_session_t session = {.files = files};
    char line[1027] = ""; /* a 1023-character command, its \r\n and the NUL */
    size_t at = 0;
    const char *frame = NULL;
    bool command = false;
    for (int a = 2; a < argc; a++) {
        if (!command && strcmp(argv[a], "--frame") == 0 && a + 1 < argc) {
            frame = argv[++a];
        } else if (command || (!serve && fi_query_command(argv[a]))) {
            command = true;
            const int n = snprintf(line + at, 1024U - at, "%s%s", at > 0 ? " " : "", argv[a]);
            if (n < 0 || (size_t)n >= 1024U - at) {
                (void)fprintf(stderr, "frame_inspector: the command is longer than 1023 characters\n");
                return 1;
            }
            at += (size_t)n;
        } else if (session.file_count == MAX_FILES || !fi_file_open(&files[session.file_count], argv[a])) {
            (void)fprintf(stderr, session.file_count > 0 && !serve ? "frame_inspector: unknown command or unreadable file %s (help lists the commands)\n" : "frame_inspector: cannot read %s\n",
                          argv[a]);
            return 1;
        } else if (files[session.file_count++].frame_count == 0) {
            (void)fprintf(stderr, "frame_inspector: %s holds no capture\n", argv[a]);
            return 1;
        }
    }
    if ((session.file_count == 0 && strcmp(line, "help") != 0) || (!serve && !command)) {
        (void)fprintf(stderr, "usage: frame_inspector query FILE... [--frame INDEX] COMMAND [ARGS]  (query help lists the commands)\n"
                              "       frame_inspector --serve FILE... [--frame INDEX]   (a command per stdin line)\n");
        return 1;
    }
    fi_out_t out = {0};
    char select[48];
    const int selected = snprintf(select, sizeof(select), "frame %s", frame != NULL ? frame : "");
    bool ok = frame == NULL || (selected > 0 && (size_t)selected < sizeof(select) && fi_query(&session, select, &out));
    if (ok && !serve) {
        ok = fi_query(&session, line, &out);
    }
    const char *text = out.text != NULL ? out.text : "";
    if (serve && frame != NULL) {
        (void)printf("> %s\n%.*s%s= %s\n", select, (int)out.len, text, out.len > 0 ? "" : "error: the index is too long\n", ok ? "ok" : "error");
    } else {
        (void)printf("%.*s", (int)out.len, text);
    }
    (void)fflush(stdout); /* a client waits for this before it sends a command */
    while (ok && serve && fgets(line, sizeof(line), stdin) != NULL) {
        const bool whole = strchr(line, '\n') != NULL || feof(stdin) != 0;
        for (int c = 0; !whole && c != '\n' && c != EOF;) { /* drop the rest of a line too long to read */
            c = getchar();
        }
        line[strcspn(line, "\r\n")] = '\0';
        if (whole && line[strspn(line, " \t")] == '\0') { /* a blank line asks nothing and gets no answer */
            continue;
        }
        const bool fits = whole && strlen(line) <= 1023U;
        out.len = 0;
        const bool answered = fits && fi_query(&session, line, &out);
        (void)printf("> %s\n%.*s%s= %s\n", line, (int)out.len, out.text != NULL ? out.text : "", fits ? "" : "error: the line is longer than 1023 characters\n", answered ? "ok" : "error");
        (void)fflush(stdout);
    }
    free(out.text);
    for (uint32_t f = 0; f < session.file_count; f++) {
        fi_file_close(&files[f]);
    }
    nt_fs_shutdown();
    return ok ? 0 : 1;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
int main(int argc, char *argv[]) {
    if (argc > 1 && (strcmp(argv[1], "query") == 0 || strcmp(argv[1], "--serve") == 0)) {
        return run_query(argc, argv);
    }
    nt_engine_config_t config = {.app_name = "frame_inspector"};
    s.at.anchor = FI_NONE;
    s.axis_fit = true;
    s.flash = FI_NONE;
    s.close_file = FI_NONE;
    s.hover_file = FI_NONE;
    s.base_file = FI_NONE;
    if (nt_engine_init(&config) != NT_OK) {
        return 1;
    }
    nt_fs_init();
    parse_args(argc, argv);

    g_nt_window.width = 1600;
    g_nt_window.height = 900;
    nt_window_init();
    nt_input_init();
    nt_gfx_desc_t gfx = nt_gfx_desc_defaults();
    gfx.frame_capacity[NT_GFX_FRAME_VERTEX] = 4U * 1024U * 1024U;
    gfx.frame_capacity[NT_GFX_FRAME_INDEX] = 1024U * 1024U;
    nt_gfx_init(&gfx);
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof s_scratch_mem);
    nt_resource_register_type(NT_ASSET_TEXTURE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_texture, .deactivate = nt_gfx_deactivate_texture});
    nt_resource_register_type(NT_ASSET_SHADER_CODE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_shader, .deactivate = nt_gfx_deactivate_shader});
    nt_atlas_init();
    nt_material_init(&(nt_material_desc_t){.max_materials = 2});
    nt_font_init(&(nt_font_desc_t){.max_fonts = 1});
    nt_ui_module_init();
    nt_ui_create_desc_t ui = nt_ui_create_desc_defaults();
    ui.max_elements = 16384U;
    ui.state_slots = 2048U;
    const size_t arena = nt_ui_min_arena_size(&ui);
    s_ui_arena = malloc(arena);
    NT_ASSERT(s_ui_arena != NULL && ((uintptr_t)s_ui_arena % NT_UI_ARENA_ALIGN) == 0);
    s_ctx = nt_ui_create_context(s_ui_arena, arena, &ui);
    NT_ASSERT(s_ctx != NULL);

    /* The pack sits next to the executable, so the inspector opens files from any directory. */
    char pack[1024];
    const char *end = NULL;
    for (const char *c = argv[0]; *c != '\0'; c++) {
        end = *c == '/' || *c == '\\' ? c : end;
    }
    (void)snprintf(pack, sizeof(pack), "%.*sassets/frame_inspector.ntpack", end != NULL ? (int)(end - argv[0] + 1) : 0, argv[0]);
    const nt_hash32_t pack_id = nt_hash32_str("frame_inspector");
    nt_resource_mount(pack_id, 100);
    nt_resource_load_auto(pack_id, pack);
    s_sprite_program = (nt_program_ref_t){.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_VERT, NT_ASSET_SHADER_CODE),
                                          .fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_FRAG, NT_ASSET_SHADER_CODE),
                                          .label = "frame_inspector/sprite"};
    s_text_program = (nt_program_ref_t){.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_VERT, NT_ASSET_SHADER_CODE),
                                        .fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_FRAG, NT_ASSET_SHADER_CODE),
                                        .label = "frame_inspector/text"};
    s_atlas = nt_resource_request(ASSET_ATLAS_FRAME_INSPECTOR_ATLAS, NT_ASSET_ATLAS);

    s_sprite_material = make_material("frame_inspector_sprite");
    s_text_material = make_material("frame_inspector_text");
    nt_ui_set_sprite_material(s_ctx, s_sprite_material);
    nt_ui_set_text_material(s_ctx, s_text_material);
    s_font = nt_font_create(&(nt_font_create_desc_t){.max_glyphs = 128, .measure_cache_size = 1024});
    nt_resource_set_activate_time_budget(0);

    if (s_script.on) {
        nt_input_set_player_enabled(false); /* the script is the only input: a real mouse over the window cannot move its pointer */
    }
    nt_app_run(frame);
    if (s_monkey.on) {
        (void)printf("monkey: %u frames, %.2f ms average, %.2f ms worst\n", s_monkey.frames, s_monkey.frames > 0 ? s_monkey.total_ms / s_monkey.frames : 0.0, s_monkey.worst_ms);
    }

    nt_ui_destroy_context(s_ctx);
    free(s_ui_arena);
    nt_ui_module_shutdown();
    nt_text_renderer_shutdown();
    nt_sprite_renderer_shutdown();
    nt_font_destroy(s_font);
    nt_font_shutdown();
    nt_material_destroy(s_sprite_material);
    nt_material_destroy(s_text_material);
    for (uint32_t f = 0; f < s.file_count; f++) {
        fi_file_close(&s.files[f]);
    }
    free(s.collapsed);
    free(s.vis);
    free(s.vis_row);
    free(s.vis_depth);
    fi_diff_free(&s_cmp.diff);
    free(s_cmp.open);
    free(s_cmp.full);
    free(s_cmp.rows);
    nt_gfx_shutdown();
    nt_input_shutdown();
    nt_window_shutdown();
    nt_fs_shutdown();
    nt_engine_shutdown();
    free(s_script.text);
    return s_script.on && (s_script.failed || !s_script.done) ? 1 : 0; /* a window closed mid-script fails it */
}
// #endregion
