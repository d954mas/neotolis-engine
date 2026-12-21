#include "ui/nt_ui_input.h"

#include <math.h>
#include <string.h>

#include "clipboard/nt_clipboard.h"
#include "color/nt_color.h"
#include "core/nt_assert.h"
#include "font/nt_font.h"
#include "input/nt_input.h"
#include "memory/nt_mem_scratch.h"
#include "ui/nt_ui_clay_impl.h"
#include "ui/nt_ui_debug_hit_zones.h"
#include "ui/nt_ui_image.h"
#include "ui/nt_ui_internal.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_state.h"
#include "utf8/nt_utf8.h"
#include "window/nt_window.h"

/* The keyboard hint is UX only (web soft keyboard); the allow filter restricts input. The canvas has one mode, so a
 * field focused behind no_keys must not overwrite the key owner's; one a press focuses sets it that frame, before it
 * owns the keys. */
static inline void apply_keyboard_hint(nt_ui_context_t *ctx, uint32_t id, nt_ui_input_keyboard_t kb, bool password) {
    if (ctx->no_keys || !nt_ui_internal_live(ctx, id)) {
        return;
    }
    nt_text_input_mode_t mode = NT_TEXT_INPUT_TEXT;
    if (password) {
        mode = NT_TEXT_INPUT_PASSWORD;
    } else {
        switch (kb) {
        case NT_UI_KB_NUMERIC:
            mode = NT_TEXT_INPUT_NUMERIC;
            break;
        case NT_UI_KB_EMAIL:
            mode = NT_TEXT_INPUT_EMAIL;
            break;
        case NT_UI_KB_URL:
            mode = NT_TEXT_INPUT_URL;
            break;
        case NT_UI_KB_PASSWORD:
            mode = NT_TEXT_INPUT_PASSWORD;
            break;
        case NT_UI_KB_TEXT:
        default:
            mode = NT_TEXT_INPUT_TEXT;
            break;
        }
    }
    nt_window_set_text_input_mode(mode);
}

const nt_ui_widget_def_t NT_UI_INPUT_DEF = {
    .name = "nt_input",
    .pill_color = 0xFF70A0D0U,
    ._reserved = 0U,
};

#define NT_UI_INPUT_MASK_CHAR '*'

/* PC-style auto-repeat for held nav/edit keys: an initial delay, then a faster repeat rate (ImGui reference). */
#define NT_UI_INPUT_REPEAT_DELAY 0.275F
#define NT_UI_INPUT_REPEAT_RATE 0.05F

/* Salt for the per-field edit-state cell; the string stays game-owned. */
#define NT_UI_INPUT_STATE_SALT 0x10D70001U
/* Distinct salt for the bg/border colour-ease cell in the retained state pool so it never collides
 * with a game's own cell on the field id, nor with the input edit-state cell. */
#define NT_UI_INPUT_FADE_SALT 0x10D70002U
typedef struct {
    uint32_t caret;      /* caret byte offset (the active selection end); always on a codepoint boundary */
    uint32_t anchor;     /* selection anchor byte offset; anchor == caret = empty selection */
    float scroll_x;      /* horizontal scroll px (text origin shifts left by this) */
    float blink;         /* accumulated seconds since the caret last reset its phase */
    float repeat_t;      /* seconds until the held repeat_key fires again (initial delay, then rate) */
    uint16_t repeat_key; /* the nt_key_t currently auto-repeating (0 = none) */
    uint8_t drag;        /* 1 while a press is dragging to extend the selection */
    uint8_t tap_focus;   /* the press found the field unfocused inside a scroll: focus on its tap release */
} nt_ui_input_state_t;

static inline uint32_t input_state_id(uint32_t id) { return nt_ui_derived_id(id, NT_UI_INPUT_STATE_SALT); }

// #region oklab colour-ease (bg/border cross-fade)
/* bg/border cross-fade cell; the OKLab math lives in color/nt_color.h. */
#define NT_UI_INPUT_FADE_TAG NT_UI_STATE_TAG('i', 'f', 'a', 'd')

typedef struct {
    bool seen;     /* false until the first ease snaps cur=tgt (no-flash first-touch) */
    nt_oklab_t bg; /* current eased bg colour */
    nt_oklab_t bd; /* current eased border colour */
} input_fade_cell_t;

/* Eased OKLab cell -> Clay_Color via the packed gamut-clamp path. */
static inline Clay_Color oklab_to_clay(nt_oklab_t o) { return nt_ui_unpack_abgr(nt_color_oklab_to_packed(o)); }
// #endregion

// #region utf8 helpers
/* Byte length of the codepoint at `off` (off < len): 1..4, 1 for a malformed byte, the rest for a
 * truncated tail. */
static uint32_t utf8_seq_len(const char *buf, uint32_t off, uint32_t len) {
    uint32_t state = NT_UTF8_ACCEPT;
    uint32_t cp = 0U;
    uint32_t i = off;
    while (i < len) {
        const uint32_t s = nt_utf8_decode(&state, &cp, (uint8_t)buf[i]);
        ++i;
        if (s == NT_UTF8_ACCEPT) {
            return i - off;
        }
        if (s == NT_UTF8_REJECT) {
            return 1U; /* malformed: step one byte */
        }
    }
    return i - off;
}

/* Byte offset of the codepoint boundary one step LEFT of `off` (continuation bytes are 10xxxxxx). */
static uint32_t utf8_prev_boundary(const char *buf, uint32_t off) {
    if (off == 0U) {
        return 0U;
    }
    uint32_t i = off - 1U;
    while (i > 0U && ((uint8_t)buf[i] & 0xC0U) == 0x80U) {
        --i;
    }
    return i;
}

/* Encode `cp` to UTF-8 in `out` (>= 4 bytes). Returns the byte count, or 0 for NUL, a surrogate
 * or an out-of-range codepoint (dropped, never spliced). */
static uint32_t utf8_encode(uint32_t cp, char out[4]) {
    if (cp == 0U || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        return 0U; /* NUL, out-of-range, or surrogate: never splice */
    }
    if (cp < 0x80U) {
        out[0] = (char)cp;
        return 1U;
    }
    if (cp < 0x800U) {
        out[0] = (char)(0xC0U | (cp >> 6));
        out[1] = (char)(0x80U | (cp & 0x3FU));
        return 2U;
    }
    if (cp < 0x10000U) {
        out[0] = (char)(0xE0U | (cp >> 12));
        out[1] = (char)(0x80U | ((cp >> 6) & 0x3FU));
        out[2] = (char)(0x80U | (cp & 0x3FU));
        return 3U;
    }
    out[0] = (char)(0xF0U | (cp >> 18));
    out[1] = (char)(0x80U | ((cp >> 12) & 0x3FU));
    out[2] = (char)(0x80U | ((cp >> 6) & 0x3FU));
    out[3] = (char)(0x80U | (cp & 0x3FU));
    return 4U;
}
// #endregion

// #region selection helpers
/* Whitespace test for word-class scanning (double-click select-word). ASCII space class only;
 * a non-whitespace codepoint (incl. any multi-byte letter) is a "word" byte. */
static bool byte_is_word(char c) {
    const unsigned char u = (unsigned char)c;
    return !(u == ' ' || u == '\t' || u == '\n' || u == '\r' || u == '\f' || u == '\v');
}

/* Word bounds around byte offset `off`: scan left/right over a single class (word vs whitespace).
 * Lands on codepoint boundaries automatically since UTF-8 continuation bytes (0x80..0xBF) are all
 * non-whitespace, so a multi-byte letter is one contiguous word run. */
static void word_bounds(const char *buffer, uint32_t len, uint32_t off, uint32_t *out_start, uint32_t *out_end) {
    if (len == 0U) {
        *out_start = 0U;
        *out_end = 0U;
        return;
    }
    uint32_t probe = (off < len) ? off : (len - 1U);
    const bool word = byte_is_word(buffer[probe]);
    uint32_t s = probe;
    while (s > 0U && byte_is_word(buffer[s - 1U]) == word) {
        --s;
    }
    uint32_t e = (off < len) ? off : len;
    while (e < len && byte_is_word(buffer[e]) == word) {
        ++e;
    }
    *out_start = s;
    *out_end = e;
}

/* Order the selection endpoints (anchor/caret) into [lo,hi). */
static void selection_span(const nt_ui_input_state_t *st, uint32_t *lo, uint32_t *hi) {
    if (st->anchor <= st->caret) {
        *lo = st->anchor;
        *hi = st->caret;
    } else {
        *lo = st->caret;
        *hi = st->anchor;
    }
}
// #endregion

// #region stock predicates
bool nt_ui_filter_numeric(uint32_t cp) { return (cp >= (uint32_t)'0' && cp <= (uint32_t)'9') || cp == (uint32_t)'.' || cp == (uint32_t)'+' || cp == (uint32_t)'-'; }

static bool is_ascii_alnum(uint32_t cp) { return (cp >= (uint32_t)'0' && cp <= (uint32_t)'9') || (cp >= (uint32_t)'a' && cp <= (uint32_t)'z') || (cp >= (uint32_t)'A' && cp <= (uint32_t)'Z'); }

bool nt_ui_filter_email(uint32_t cp) {
    if (is_ascii_alnum(cp)) {
        return true;
    }
    switch (cp) {
    case (uint32_t)'@':
    case (uint32_t)'.':
    case (uint32_t)'_':
    case (uint32_t)'%':
    case (uint32_t)'+':
    case (uint32_t)'-':
        return true;
    default:
        return false;
    }
}

bool nt_ui_filter_url(uint32_t cp) {
    if (is_ascii_alnum(cp)) {
        return true;
    }
    switch (cp) {
    case (uint32_t)':':
    case (uint32_t)'/':
    case (uint32_t)'.':
    case (uint32_t)'-':
    case (uint32_t)'_':
    case (uint32_t)'~':
    case (uint32_t)'?':
    case (uint32_t)'#':
    case (uint32_t)'&':
    case (uint32_t)'=':
    case (uint32_t)'%':
        return true;
    default:
        return false;
    }
}

/* Default allow when props->allow == NULL: any printable (drop C0/C1 control + DEL). */
static bool allow_printable(uint32_t cp) { return cp >= 0x20U && cp != 0x7FU && !(cp >= 0x80U && cp <= 0x9FU); }
// #endregion

static inline bool shift_held(const nt_ui_context_t *ctx, uint32_t id) { return nt_ui_key_down(ctx, id, NT_KEY_LSHIFT) || nt_ui_key_down(ctx, id, NT_KEY_RSHIFT); }
/* Ctrl, or Cmd on macOS. */
static inline bool shortcut_held(const nt_ui_context_t *ctx, uint32_t id) {
    return nt_ui_key_down(ctx, id, NT_KEY_LCTRL) || nt_ui_key_down(ctx, id, NT_KEY_RCTRL) || nt_ui_key_down(ctx, id, NT_KEY_LMETA) || nt_ui_key_down(ctx, id, NT_KEY_RMETA);
}

/* PC-style auto-repeat core; last-pressed wins (a newer repeatable key re-arms to it). */
#ifdef NT_TEST_ACCESS
bool nt_ui_input_key_repeat_step(uint16_t *repeat_key, float *repeat_t, nt_key_t k, bool pressed, bool down, float dt)
#else
static bool key_repeat_step(uint16_t *repeat_key, float *repeat_t, nt_key_t k, bool pressed, bool down, float dt)
#endif
{
    if (pressed) {
        *repeat_key = (uint16_t)k; /* last-pressed wins: re-arm to this key */
        *repeat_t = NT_UI_INPUT_REPEAT_DELAY;
        return true; /* initial action */
    }
    if (down && *repeat_key == (uint16_t)k) {
        *repeat_t -= dt;
        if (*repeat_t <= 0.0F) {
            *repeat_t = NT_UI_INPUT_REPEAT_RATE;
            return true; /* delay/rate elapsed: repeat */
        }
        return false;
    }
    if (*repeat_key == (uint16_t)k) {
        *repeat_key = 0U; /* the armed key is no longer down: disarm */
    }
    return false;
}

#ifdef NT_TEST_ACCESS
static bool key_repeat_step(uint16_t *repeat_key, float *repeat_t, nt_key_t k, bool pressed, bool down, float dt) { return nt_ui_input_key_repeat_step(repeat_key, repeat_t, k, pressed, down, dt); }
#endif

/* Field-side wrapper: reads the live input edges for `k` and steps the per-field accumulator. */
static bool key_repeat_fires(const nt_ui_context_t *ctx, uint32_t id, nt_ui_input_state_t *st, nt_key_t k, float dt) {
    return key_repeat_step(&st->repeat_key, &st->repeat_t, k, nt_ui_key_pressed(ctx, id, k), nt_ui_key_down(ctx, id, k), dt);
}

bool nt_ui_input_focused(const nt_ui_context_t *ctx, uint32_t id) {
    NT_ASSERT(ctx != NULL && "nt_ui_input_focused: ctx must be non-NULL");
    return id != 0U && ctx->focused_input_id == id;
}

// #region edit ops
/* Splice the UTF-8 encoding of `cp` into buffer at `caret`, clamping to buffer_size-1 and
 * max_len. A multi-byte codepoint that does not fit is dropped WHOLE (never split).
 * Returns the new caret byte-offset; sets *changed when the buffer mutated. */
static uint32_t insert_codepoint(char *buffer, size_t buffer_size, size_t max_len, uint32_t caret, uint32_t cur_len, uint32_t cp, bool *changed) {
    char enc[4];
    const uint32_t n = utf8_encode(cp, enc);
    if (n == 0U) {
        return caret; /* unencodable: drop, no mutation */
    }
    /* Effective byte cap: full capacity leaves room for the NUL; max_len (if set) caps tighter. */
    size_t cap = buffer_size - 1U;
    if (max_len != 0U && (max_len - 1U) < cap) {
        cap = max_len - 1U;
    }
    if ((size_t)cur_len + n > cap) {
        return caret; /* would overflow: drop the whole codepoint */
    }
    /* Shift the tail right by n (incl. the NUL), then write the encoding at the caret. */
    memmove(&buffer[caret + n], &buffer[caret], (size_t)(cur_len - caret) + 1U);
    memcpy(&buffer[caret], enc, n);
    *changed = true;
    return caret + n;
}

/* Delete the codepoint to the LEFT of caret (Backspace). Returns the new caret. */
static uint32_t delete_left(char *buffer, uint32_t caret, uint32_t cur_len, bool *changed) {
    if (caret == 0U) {
        return 0U;
    }
    const uint32_t start = utf8_prev_boundary(buffer, caret);
    memmove(&buffer[start], &buffer[caret], (size_t)(cur_len - caret) + 1U);
    *changed = true;
    return start;
}

/* Delete the byte range [start,end) in the buffer (selection delete). Returns the new caret
 * (= start). Endpoints must already be codepoint-aligned + ordered. */
static uint32_t delete_range(char *buffer, uint32_t start, uint32_t end, uint32_t cur_len, bool *changed) {
    if (end <= start) {
        return start;
    }
    memmove(&buffer[start], &buffer[end], (size_t)(cur_len - end) + 1U);
    *changed = true;
    return start;
}

/* Delete the codepoint to the RIGHT of caret (Delete). Caret unchanged. */
static void delete_right(char *buffer, uint32_t caret, uint32_t cur_len, bool *changed) {
    if (caret >= cur_len) {
        return;
    }
    const uint32_t step = utf8_seq_len(buffer, caret, cur_len);
    memmove(&buffer[caret], &buffer[caret + step], (size_t)(cur_len - (caret + step)) + 1U);
    *changed = true;
}
// #endregion

// #region clipboard (Ctrl+C/X/V)
/* Copy the selected byte range to the system clipboard. No-op on an empty selection. */
static void clipboard_copy_selection(const char *buffer, const nt_ui_input_state_t *st) {
    if (st->anchor == st->caret) {
        return;
    }
    uint32_t lo = 0U;
    uint32_t hi = 0U;
    selection_span(st, &lo, &hi);
    const uint32_t n = hi - lo;
    char *tmp = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, char, n + 1U);
    memcpy(tmp, &buffer[lo], n);
    tmp[n] = '\0';
    nt_clipboard_set_text(tmp);
}

/* Decode one codepoint from src[off..len). On success writes *out_cp and returns the bytes
 * consumed (>=1). On a malformed/truncated run writes *out_cp=0 and returns the bytes to skip
 * (>=1) so the caller resyncs without reading OOB. */
static uint32_t decode_one(const char *src, size_t off, size_t len, uint32_t *out_cp) {
    uint32_t state = NT_UTF8_ACCEPT;
    uint32_t cp = 0U;
    uint32_t consumed = 0U;
    while (off + consumed < len) {
        const uint32_t s = nt_utf8_decode(&state, &cp, (uint8_t)src[off + consumed]);
        ++consumed;
        if (s == NT_UTF8_ACCEPT) {
            *out_cp = cp;
            return consumed;
        }
        if (s == NT_UTF8_REJECT) {
            /* Malformed. The DFA rejects ON the offending byte: if a multi-byte run was interrupted
             * by a non-continuation (consumed > 1), back up one so that byte is re-decoded (it may be
             * a valid lead or ASCII). A lone bad first byte (consumed == 1) is just skipped. */
            *out_cp = 0U;
            return (consumed > 1U) ? (consumed - 1U) : 1U;
        }
    }
    *out_cp = 0U;
    return (consumed > 0U) ? consumed : 1U;
}

/* Splice untrusted clipboard text at the caret (replacing any selection): decode per codepoint,
 * filter through allow, stop at the first that does not fit. Returns the new caret. */
static uint32_t clipboard_paste(char *buffer, size_t buffer_size, const nt_ui_input_props_t *props, nt_ui_input_state_t *st, uint32_t cur_len, bool *changed) {
    /* Read in place: valid until the next clipboard call, and allow must not make one. */
    const char *clip = nt_clipboard_get_text();
    if (clip[0] == '\0') {
        return st->caret;
    }
    const size_t clip_len = strlen(clip);

    /* Replace any selection first. */
    if (st->anchor != st->caret) {
        uint32_t lo = 0U;
        uint32_t hi = 0U;
        selection_span(st, &lo, &hi);
        st->caret = delete_range(buffer, lo, hi, cur_len, changed);
        st->anchor = st->caret;
        cur_len -= hi - lo;
    }

    size_t i = 0U;
    while (i < clip_len) {
        uint32_t cp = 0U;
        const uint32_t consumed = decode_one(clip, i, clip_len, &cp);
        i += consumed;
        if (cp == 0U) {
            continue; /* malformed run skipped */
        }
        const bool ok = (props->allow != NULL) ? props->allow(cp) : allow_printable(cp);
        if (!ok) {
            continue; /* predicate-filtered (e.g. numeric field drops letters) */
        }
        const uint32_t before = st->caret;
        st->caret = insert_codepoint(buffer, buffer_size, props->max_length, st->caret, cur_len, cp, changed);
        if (st->caret == before) {
            break; /* buffer full: stop (clamp), the rest of the paste is dropped */
        }
        st->anchor = st->caret;
        cur_len += st->caret - before;
    }
    return st->caret;
}
// #endregion

/* Codepoint count in [0,caret) (one decode pass). password mode measures one mask glyph per
 * codepoint, so the caret tracks the rendered dots not the raw bytes. */
static uint32_t codepoint_count(const char *buffer, uint32_t caret) {
    uint32_t count = 0U;
    uint32_t i = 0U;
    while (i < caret) {
        i += utf8_seq_len(buffer, i, caret);
        ++count;
    }
    return count;
}

/* Width of `count` mask glyphs (closed form: N glyphs + (N-1) tracking gaps). */
static float mask_width(const nt_ui_input_style_t *style, nt_font_t font, uint32_t count) {
    if (count == 0U) {
        return 0.0F;
    }
    const char m = NT_UI_INPUT_MASK_CHAR;
    const float glyph_w = nt_font_measure_n(font, &m, 1U, style->text.font_size, (float)style->text.letter_tracking).width;
    return ((float)count * glyph_w) + ((float)(count - 1U) * (float)style->text.letter_tracking);
}

/* Caret x (px from text origin) at byte offset `caret` using prefix measure. */
static float caret_x_at(const nt_ui_input_style_t *style, bool password, nt_font_t font, const char *buffer, uint32_t caret) {
    if (!password) {
        return nt_font_measure_n(font, buffer, (size_t)caret, style->text.font_size, (float)style->text.letter_tracking).width;
    }
    return mask_width(style, font, codepoint_count(buffer, caret));
}

/* Map a click x (px from text origin, scroll added) to the nearest codepoint boundary; prefix widths
 * keep kerning + tracking exact. */
static uint32_t caret_from_x(const nt_ui_input_style_t *style, bool password, nt_font_t font, const char *buffer, uint32_t len, float local_x) {
    if (local_x <= 0.0F || len == 0U) {
        return 0U;
    }
    uint32_t off = 0U;
    uint32_t cp_index = 0U; /* codepoints consumed so far -- avoids re-counting from 0 (password) */
    float prev_w = 0.0F;
    while (off < len) {
        const uint32_t next = off + utf8_seq_len(buffer, off, len);
        ++cp_index;
        const float next_w = password ? mask_width(style, font, cp_index) : nt_font_measure_n(font, buffer, (size_t)next, style->text.font_size, (float)style->text.letter_tracking).width;
        if (local_x < (prev_w + ((next_w - prev_w) * 0.5F))) {
            return off; /* click landed in the left half of this glyph */
        }
        prev_w = next_w;
        off = next;
    }
    return len;
}

// #region render
/* A filled rect floated at (x,y) inside the field; used for both the caret and the selection
 * highlight (the highlight sits BEHIND the text by emitting before the label). Every floating part of
 * the field omits zIndex on purpose: delta 0 keeps it in the field's own band (NT patch 4). */
static void emit_rect(nt_ui_context_t *ctx, uint8_t layer, float x, float y, float w, float h, uint32_t color) {
    nt_ui_transform_t tt = nt_ui_transform_defaults();
    tt.offset_x = x;
    tt.offset_y = y;
    nt_ui_element_data_t *rd = NT_ARENA_ALLOC(&g_nt_mem_scratch, nt_ui_element_data_t);
    *rd = (nt_ui_element_data_t){.user_data = NULL, .layer = layer, .flags = (uint8_t)NT_UI_ELEM_FLAG_HAS_TRANSFORM, .transform = tt, .opacity = 1.0F};
    const Clay_ElementDeclaration rect_decl = {
        .layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIXED(h)}},
        .backgroundColor = nt_ui_unpack_abgr(color),
        .userData = (void *)rd, /* carries layer + transform offset; without it the walker ignores both */
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT, .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_CENTER, .parent = CLAY_ATTACH_POINT_LEFT_CENTER}},
    };
    nt_ui_clay_priv_open_element();
    nt_ui_clay_priv_configure_open_element(rect_decl);
    nt_ui_clay_priv_close_element();
}

/* Build the password mask string: one NT_UI_INPUT_MASK_CHAR per codepoint of [buffer,len), into
 * frame scratch (NUL-terminated). Render-only — the game buffer is never modified. */
const char *nt_ui_input_build_display_text(const char *buffer, uint32_t len) {
    const uint32_t count = codepoint_count(buffer, len);
    char *masked = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, char, count + 1U);
    memset(masked, NT_UI_INPUT_MASK_CHAR, count);
    masked[count] = '\0';
    return masked;
}

/* Picks the hint string the field shows when nothing is entered: the per-field placeholder, but only
 * while empty AND unfocused (focusing clears it so the caret reads against a blank field). Render-
 * only -- the game buffer is never written. NULL/"" placeholder = render nothing. */
const char *nt_ui_input_placeholder_for(const char *buffer, const char *placeholder, bool focused) {
    const bool empty = (buffer[0] == '\0');
    const bool has_hint = (placeholder != NULL && placeholder[0] != '\0');
    return (empty && !focused && has_hint) ? placeholder : NULL;
}

#ifdef NT_TEST_ACCESS
bool nt_ui_input_test_state(nt_ui_context_t *ctx, uint32_t id, uint32_t *out_caret, uint8_t *out_drag, float *out_scroll_x) {
    const nt_ui_input_state_t *st = (const nt_ui_input_state_t *)nt_ui_state_find(ctx, input_state_id(id));
    if (st == NULL) {
        return false;
    }
    if (out_caret != NULL) {
        *out_caret = st->caret;
    }
    if (out_drag != NULL) {
        *out_drag = st->drag;
    }
    if (out_scroll_x != NULL) {
        *out_scroll_x = st->scroll_x;
    }
    return true;
}
#endif

/* Content box (pad_x-inset) that clips the selection/text/caret floats on both axes; needed because a
 * field can straddle an outer scroll. Caller must close. */
static void emit_content_clip_open(nt_ui_context_t *ctx, uint8_t text_layer) {
    nt_ui_element_data_t *id = NT_ARENA_ALLOC(&g_nt_mem_scratch, nt_ui_element_data_t);
    *id = (nt_ui_element_data_t){.user_data = NULL, .layer = text_layer, .flags = 0U, .transform = nt_ui_transform_defaults(), .opacity = 1.0F};
    const Clay_ElementDeclaration content_decl = {
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
        .userData = (void *)id,
        .clip = {.horizontal = true, .vertical = true},
    };
    nt_ui_clay_priv_open_element();
    nt_ui_clay_priv_configure_open_element(content_decl);
}

/* Float the text at the shared -scroll_x origin so it z-orders by declaration (selection, text, caret)
 * and clips with the content box. */
static void emit_text(nt_ui_context_t *ctx, uint8_t text_layer, float x, float y, const char *disp, const nt_ui_label_style_t *ts) {
    nt_ui_transform_t tt = nt_ui_transform_defaults();
    tt.offset_x = x;
    tt.offset_y = y;
    nt_ui_element_data_t *wd = NT_ARENA_ALLOC(&g_nt_mem_scratch, nt_ui_element_data_t);
    *wd = (nt_ui_element_data_t){.user_data = NULL, .layer = text_layer, .flags = (uint8_t)NT_UI_ELEM_FLAG_HAS_TRANSFORM, .transform = tt, .opacity = 1.0F};
    const Clay_ElementDeclaration text_decl = {
        .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}},
        .userData = (void *)wd, /* carries layer + transform offset (-scroll_x); without it the text ignores scroll */
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .clipTo = CLAY_CLIP_TO_ATTACHED_PARENT, .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_CENTER, .parent = CLAY_ATTACH_POINT_LEFT_CENTER}},
    };
    nt_ui_clay_priv_open_element();
    nt_ui_clay_priv_configure_open_element(text_decl);
    nt_ui_label(ctx, nt_ui_make_element_data(text_layer, NULL), disp, ts);
    nt_ui_clay_priv_close_element();
}

/* Frame-scratch bg-sprite payload, or NULL when unset/unresolved. Resolves a local copy: the style is
 * shared and const, so the ref is never memoized into it. slice9 comes from the region's baked borders. */
static nt_ui_image_payload_t *make_bg_payload(const nt_atlas_region_ref_t *skin_art) {
    if (skin_art->atlas.id == 0U) {
        return NULL;
    }
    nt_atlas_region_ref_t art = *skin_art;
    if (nt_atlas_ref_resolve(&art).id == 0U) {
        return NULL;
    }
    nt_ui_image_payload_t *p = NT_ARENA_ALLOC(&g_nt_mem_scratch, nt_ui_image_payload_t);
    *p = (nt_ui_image_payload_t){.atlas = art.object, .region_index = art.region, .slice9_scale = 1.0F};
    return p;
}

/* Resolve the active interaction state to a visual skin. Order: disabled > focused > hover > idle.
 * A non-idle skin left ALL-ZERO inherits idle, so hover/disabled look like idle until authored. */
static const nt_ui_input_skin_t *resolve_skin(const nt_ui_input_style_t *style, bool enabled, bool focused, bool hovered) {
    int state = NT_UI_INPUT_IDLE;
    if (!enabled) {
        state = NT_UI_INPUT_DISABLED;
    } else if (focused) {
        state = NT_UI_INPUT_FOCUSED;
    } else if (hovered) {
        state = NT_UI_INPUT_HOVER;
    }
    const nt_ui_input_skin_t *s = &style->skin[state];
    if (state != NT_UI_INPUT_IDLE && s->bg_art.atlas.id == 0U && s->bg_color == 0U && s->border_color == 0U) {
        return &style->skin[NT_UI_INPUT_IDLE]; /* unauthored non-idle state: inherit idle */
    }
    return s;
}
// #endregion

// #region input_text step helpers
/* Shared per-frame working set threaded through the four step helpers below (focus_step/edit_step/
 * scroll_step/emit_field). Pointer-passed so the helpers stay static (inlined, one TU) without an
 * unwieldy parameter list. */
typedef struct {
    nt_ui_context_t *ctx;
    const nt_ui_element_data_t *data;
    uint8_t text_layer;
    uint32_t id;
    char *buffer;
    size_t buffer_size;
    const nt_ui_input_props_t *props;
    const nt_ui_input_style_t *style;
    const Clay_ElementDeclaration *decl;
    bool enabled;
    /* derived/live */
    nt_ui_input_state_t *st;
    nt_font_t font;
    float line_h;
    uint32_t cur_len;
    nt_ui_interaction_t in;
    nt_ui_bbox_t bb;
    bool focused;
} input_frame_t;

/* An unfocused field inside a scroll focuses on the tap's release, so a list drag never opens the
 * keyboard; a scroll that takes the drag leaves the field silent. Otherwise the press focuses. */
static bool input_focus_edge(nt_ui_input_state_t *st, const nt_ui_interaction_t *in, bool was_focused) {
    if (in->pressed_now) {
        st->tap_focus = (in->gesture_pending && !was_focused) ? 1U : 0U;
        return st->tap_focus == 0U;
    }
    return in->clicked && st->tap_focus != 0U; /* the tap's release: a scroll that took the press gives no click */
}

/* A field that is not live (inert, or under the top overlay) takes the disabled path for input but keeps its
 * look; only a live field is a Tab stop. */
static bool input_live(nt_ui_context_t *ctx, const input_frame_t *f) { return f->enabled && nt_ui_internal_live(ctx, f->id); }

/* focus-order bookkeeping (Tab wrap) + the single mutating interaction step + focus capture / drag.
 * Resolves f->st, f->in, f->bb, f->focused for the rest of the frame. */
static void focus_step(input_frame_t *f) {
    nt_ui_context_t *ctx = f->ctx;
    const uint32_t id = f->id;
    char *buffer = f->buffer;
    const nt_ui_input_props_t *props = f->props;
    const nt_ui_input_style_t *style = f->style;

    // #region Tab bookkeeping (wrap + next-field target)
    /* Tab wraps inside the top overlay, as in an HTML modal dialog. */
    const bool enabled = input_live(ctx, f);
    if (enabled && ctx->focus_first_id == 0U) {
        ctx->focus_first_id = id;
    }
    if (enabled && ctx->focus_tab_seek != 0U) {
        ctx->focus_tab_pending = id; /* replaces the wrap fallback */
        ctx->focus_tab_seek = 0U;
    }
    // #endregion

    // #region interaction + focus capture
    const uint32_t cur_len = f->cur_len;
    nt_font_t font = f->font;
    nt_ui_input_state_t *st = (nt_ui_input_state_t *)nt_ui_state(ctx, input_state_id(id), (uint32_t)sizeof(nt_ui_input_state_t), NT_UI_STATE_TAG('i', 'n', 'p', 't'));
    f->st = st;
    /* Contract: the game must not rewrite a FOCUSED field's buffer CONTENT mid-edit. Only length
     * changes are clamped here; a content rewrite that lands the caret mid-codepoint is undefined. */
    if (st->caret > cur_len) {
        st->caret = cur_len; /* the game shortened the buffer behind our back */
    }
    if (st->anchor > cur_len) {
        st->anchor = cur_len; /* keep the selection anchor in-bounds too */
    }

    /* One mutating step; a focused field drags its selection along x, so inside a vertical list that
     * drag is the field's. */
    const bool was_focused = (ctx->focused_input_id == id);
    const nt_ui_step_desc_t step = {.drag_axes = was_focused ? NT_UI_DRAG_X : 0U};
    nt_ui_interaction_t in;
    if (enabled) {
        in = nt_ui_step(ctx, id, &step);
    } else {
        in = (nt_ui_interaction_t){0};
        nt_ui_block_pointer(ctx, id, NULL);
        /* A disabled field can't be clicked to refocus and gates out Esc/Tab while focused==false, so
         * a still-declared disabled field would hold focus forever (nt_ui_wants_keyboard stuck true). Drop it
         * the frame it's declared disabled. */
        if (ctx->focused_input_id == id) {
            ctx->focused_input_id = 0U;
        }
    }
    if (!f->enabled) {
        nt_ui_debug_record_disabled_zone(ctx, id, NULL); /* a field only covered by an overlay is not disabled */
    }
    const bool focus_now = input_focus_edge(st, &in, was_focused);

    /* Map a pointer x (UI-space) to a codepoint boundary via the prev-frame bbox. */
    const nt_ui_bbox_t bb = nt_ui_get_bbox(ctx, id);
    if (enabled && focus_now) {
        ctx->focused_input_id = id;
        st->blink = 0.0F;
        if (bb.found) {
            /* The press (or tap release) point. */
            const float local_x = (in.pos[0] - bb.x - style->pad_x) + st->scroll_x;
            st->caret = caret_from_x(style, props->password, font, buffer, cur_len, local_x);
        }
        st->anchor = st->caret; /* a fresh press collapses the selection to the click point */
        st->drag = (uint8_t)in.pressed;
    }

    /* Double-click select-word rides the same single step. */
    if (enabled && in.double_clicked) {
        uint32_t ws = 0U;
        uint32_t we = 0U;
        word_bounds(buffer, cur_len, st->caret, &ws, &we);
        st->anchor = ws;
        st->caret = we;
        st->drag = 0U; /* word-select replaces the drag selection */
        st->blink = 0.0F;
    }

    /* Drag only lives while THIS field holds focus. If focus moved off mid-drag (Esc unfocused it, or
     * another field claimed it), abandon the drag so a stale flag can't keep moving the caret on an
     * unfocused field. */
    if (ctx->focused_input_id != id) {
        st->drag = 0U;
    }
    /* Held drag extends the selection: the anchor stays at the press point, the caret tracks x. */
    if (enabled && st->drag != 0U && in.pressed && bb.found) {
        const float local_x = (in.pos[0] - bb.x - style->pad_x) + st->scroll_x;
        st->caret = caret_from_x(style, props->password, font, buffer, cur_len, local_x);
        st->blink = 0.0F;
    }
    if (!in.pressed) {
        st->drag = 0U; /* released, or a scroll took the press */
    }

    /* Mark the focused field present for next begin's orphan cleanup. */
    if (ctx->focused_input_id == id) {
        ctx->focused_input_seen = 1U;
    }
    f->in = in;
    f->bb = bb;
    f->focused = enabled && (ctx->focused_input_id == id);
    if (f->focused) {
        apply_keyboard_hint(ctx, id, props->keyboard, props->password);
    }
    // #endregion
}

/* The focused edit pipeline: drain the typed chars, then run the physical editing keys
 * (delete/arrows/home/end), selection chords (Shift/Ctrl+A), clipboard (Ctrl+C/X/V), submit + Tab/Esc.
 * Runs for the field that held focus at nt_ui_begin while it is live, even when a press took the focus
 * earlier in the declaration: the frame's keys are its alone. Sets changed/submitted; cur_len re-derived in
 * f->cur_len. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void edit_step(input_frame_t *f, bool *changed, bool *submitted) {
    if (!input_live(f->ctx, f) || !nt_ui_internal_owns_keys(f->ctx, f->id)) {
        return;
    }
    nt_ui_context_t *ctx = f->ctx;
    const uint32_t id = f->id;
    char *buffer = f->buffer;
    const size_t buffer_size = f->buffer_size;
    const nt_ui_input_props_t *props = f->props;
    nt_ui_input_state_t *st = f->st;
    uint32_t cur_len = f->cur_len;
    {
        // #region drain typed chars (FIFO, this frame's)
        uint32_t cp = 0U;
        while (nt_ui_pop_char(ctx, id, &cp)) {
            const bool ok = (props->allow != NULL) ? props->allow(cp) : allow_printable(cp);
            if (!ok) {
                continue;
            }
            /* A non-empty selection is replaced by the typed char (standard editor semantics). */
            if (st->anchor != st->caret) {
                uint32_t lo = 0U;
                uint32_t hi = 0U;
                selection_span(st, &lo, &hi);
                st->caret = delete_range(buffer, lo, hi, cur_len, changed);
                st->anchor = st->caret;
                cur_len = (uint32_t)strlen(buffer);
            }
            st->caret = insert_codepoint(buffer, buffer_size, props->max_length, st->caret, cur_len, cp, changed);
            st->anchor = st->caret;
            cur_len = (uint32_t)strlen(buffer);
            st->blink = 0.0F;
        }
        // #endregion

        // #region physical editing keys
        const bool sel = (st->anchor != st->caret);
        const bool shift = shift_held(ctx, id);
        const float dt = ctx->frame_dt;
        if (key_repeat_fires(ctx, id, st, NT_KEY_BACKSPACE, dt)) {
            if (sel) {
                uint32_t lo = 0U;
                uint32_t hi = 0U;
                selection_span(st, &lo, &hi);
                st->caret = delete_range(buffer, lo, hi, cur_len, changed);
                st->anchor = st->caret;
            } else {
                st->caret = delete_left(buffer, st->caret, cur_len, changed);
                st->anchor = st->caret;
            }
            cur_len = (uint32_t)strlen(buffer);
            st->blink = 0.0F;
        }
        if (key_repeat_fires(ctx, id, st, NT_KEY_DELETE, dt)) {
            if (sel) {
                uint32_t lo = 0U;
                uint32_t hi = 0U;
                selection_span(st, &lo, &hi);
                st->caret = delete_range(buffer, lo, hi, cur_len, changed);
                st->anchor = st->caret;
            } else {
                delete_right(buffer, st->caret, cur_len, changed);
            }
            cur_len = (uint32_t)strlen(buffer);
            st->blink = 0.0F;
        }
        if (key_repeat_fires(ctx, id, st, NT_KEY_ARROW_LEFT, dt)) {
            /* Shift extends (move only the caret); a plain arrow with a selection collapses to its
             * left edge, otherwise steps one codepoint left. */
            if (!shift && sel) {
                uint32_t lo = 0U;
                uint32_t hi = 0U;
                selection_span(st, &lo, &hi);
                st->caret = lo;
            } else {
                st->caret = utf8_prev_boundary(buffer, st->caret);
            }
            if (!shift) {
                st->anchor = st->caret;
            }
            st->blink = 0.0F;
        }
        if (key_repeat_fires(ctx, id, st, NT_KEY_ARROW_RIGHT, dt)) {
            if (!shift && sel) {
                uint32_t lo = 0U;
                uint32_t hi = 0U;
                selection_span(st, &lo, &hi);
                st->caret = hi;
            } else if (st->caret < cur_len) {
                st->caret += utf8_seq_len(buffer, st->caret, cur_len);
            }
            if (!shift) {
                st->anchor = st->caret;
            }
            st->blink = 0.0F;
        }
        if (key_repeat_fires(ctx, id, st, NT_KEY_HOME, dt)) {
            st->caret = 0U;
            if (!shift) {
                st->anchor = st->caret;
            }
            st->blink = 0.0F;
        }
        if (key_repeat_fires(ctx, id, st, NT_KEY_END, dt)) {
            st->caret = cur_len;
            if (!shift) {
                st->anchor = st->caret;
            }
            st->blink = 0.0F;
        }
        if (shortcut_held(ctx, id) && nt_ui_key_pressed(ctx, id, NT_KEY_A)) {
            st->anchor = 0U; /* Ctrl+A selects the whole buffer */
            st->caret = cur_len;
            st->blink = 0.0F;
        }
        // #region clipboard chords (Ctrl+C/X/V)
        if (shortcut_held(ctx, id) && nt_ui_key_pressed(ctx, id, NT_KEY_C)) {
            clipboard_copy_selection(buffer, st); /* copy selection; no-op if empty */
        }
        if (shortcut_held(ctx, id) && nt_ui_key_pressed(ctx, id, NT_KEY_X) && nt_clipboard_available()) {
            /* No-op cut when the clipboard is unavailable: deleting locally without a store is data loss. */
            clipboard_copy_selection(buffer, st);
            if (st->anchor != st->caret) {
                uint32_t lo = 0U;
                uint32_t hi = 0U;
                selection_span(st, &lo, &hi);
                st->caret = delete_range(buffer, lo, hi, cur_len, changed);
                st->anchor = st->caret;
                cur_len = (uint32_t)strlen(buffer);
                st->blink = 0.0F;
            }
        }
        if (shortcut_held(ctx, id) && nt_ui_key_pressed(ctx, id, NT_KEY_V)) {
            st->caret = clipboard_paste(buffer, buffer_size, props, st, cur_len, changed);
            cur_len = (uint32_t)strlen(buffer);
            st->blink = 0.0F;
        }
        // #endregion
        if (nt_ui_key_pressed(ctx, id, NT_KEY_ENTER)) {
            *submitted = true;
        }
        if (nt_ui_key_pressed(ctx, id, NT_KEY_ESCAPE)) {
            if (ctx->focused_input_id == id) {
                ctx->focused_input_id = 0U; /* a press elsewhere this frame keeps the focus it took */
            }
        } else if (nt_ui_key_pressed(ctx, id, NT_KEY_TAB)) {
            ctx->focus_tab_seek = id;
            ctx->focus_tab_pending = ctx->focus_first_id;
        }
        // #endregion
    }
    f->cur_len = cur_len;
}

/* Slide scroll_x so the caret stays inside the content box; advance the blink phase. */
static void scroll_step(input_frame_t *f) {
    nt_ui_context_t *ctx = f->ctx;
    const nt_ui_input_style_t *style = f->style;
    const nt_ui_input_props_t *props = f->props;
    const Clay_ElementDeclaration *decl = f->decl;
    char *buffer = f->buffer;
    nt_ui_input_state_t *st = f->st;
    nt_font_t font = f->font;
    const nt_ui_bbox_t bb = f->bb;

    /* Blink phase accumulates only while focused; reset on any edit/caret move above. */
    if (f->focused) {
        st->blink += ctx->frame_dt;
    }

    // #region keep caret visible (horizontal scroll)
    /* Inner width = the content box (field width minus pad_x on both sides). FIXED width is known this
     * frame from decl; a GROW/responsive field has no decl width, so fall back to the previous frame's
     * measured bbox (one-frame IM lag) instead of disabling scroll and letting long text escape the clip. */
    float inner_w = 0.0F;
    if (decl != NULL && decl->layout.sizing.width.type == CLAY__SIZING_TYPE_FIXED) {
        inner_w = decl->layout.sizing.width.size.minMax.min - (style->pad_x * 2.0F);
    } else if (bb.found) {
        inner_w = bb.width - (style->pad_x * 2.0F);
    }
    if (inner_w > 0.0F) {
        const float caret_px = caret_x_at(style, props->password, font, buffer, st->caret);
        /* Reserve the caret width on the right edge: the content clip is the inner box, so a caret at
         * end-of-line sitting exactly on the clip edge would be scissored away. Scroll so its RIGHT
         * edge (caret_px + caret_width) stays inside inner_w, keeping it visible. */
        const float caret_right = caret_px + style->caret_width;
        if (caret_right - st->scroll_x > inner_w) {
            st->scroll_x = caret_right - inner_w;
        } else if (caret_px < st->scroll_x) {
            st->scroll_x = caret_px;
        }
        if (st->scroll_x < 0.0F) {
            st->scroll_x = 0.0F;
        }
    } else {
        st->scroll_x = 0.0F;
    }
    // #endregion
}

/* Compose + emit: the field root (flat bg / sprite bg / border per the resolved skin), the content-clip
 * child, the selection highlight, the text or placeholder, and the blinking caret. Pure render — no edit. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void emit_field(input_frame_t *f) {
    nt_ui_context_t *ctx = f->ctx;
    const nt_ui_element_data_t *data = f->data;
    const uint8_t text_layer = f->text_layer;
    const uint32_t id = f->id;
    char *buffer = f->buffer;
    const nt_ui_input_props_t *props = f->props;
    const nt_ui_input_style_t *style = f->style;
    const Clay_ElementDeclaration *decl = f->decl;
    const bool enabled = f->enabled;
    nt_ui_input_state_t *st = f->st;
    nt_font_t font = f->font;
    const float line_h = f->line_h;
    const uint32_t cur_len = f->cur_len;
    const bool focused = f->focused;
    const uint8_t layer = (data != NULL) ? data->layer : 0U;
    void *user = (data != NULL) ? data->user_data : NULL;

    // #region compose (bg rect + text/placeholder + caret)
    Clay_ElementDeclaration root = (decl != NULL) ? *decl : (Clay_ElementDeclaration){0};
    root.id = (Clay_ElementId){.id = id};
    root.userData = (void *)nt_ui_make_element_data(layer, user);
    /* Pick the per-state skin (disabled > focused > hover > idle); the bg/border below all read from it. */
    const nt_ui_input_skin_t *skin = resolve_skin(style, enabled, focused, f->in.hovered);

    /* A resolved bg_art draws the sprite with bg_color as its tint (zero = untinted); the sprite snaps
     * across states, only the flat colour cross-fades. */
    nt_ui_image_payload_t *bg_art_p = make_bg_payload(&skin->bg_art);
    if (bg_art_p != NULL) {
        root.image = (Clay_ImageElementConfig){.imageData = bg_art_p};
    }

    const bool has_bg = (skin->bg_color != 0U);
    const bool has_border = (style->border_width > 0.0F && skin->border_color != 0U);
    if (style->state_speed > 0.0F && bg_art_p == NULL && (has_bg || has_border)) {
        /* An absent channel targets its colour at alpha 0, so toggles fade too. */
        const nt_oklab_t bg_t = nt_color_packed_to_oklab(skin->bg_color, has_bg);
        const nt_oklab_t bd_t = nt_color_packed_to_oklab(skin->border_color, has_border);
        input_fade_cell_t *cell = (input_fade_cell_t *)nt_ui_state(ctx, nt_ui_derived_id(id, NT_UI_INPUT_FADE_SALT), (uint32_t)sizeof *cell, NT_UI_INPUT_FADE_TAG);
        if (!cell->seen) {
            /* First-touch / id-replace: snap cur=target, no flash. */
            cell->seen = true;
            cell->bg = bg_t;
            cell->bd = bd_t;
        } else {
            float k = style->state_speed * ctx->frame_dt;
            if (k > 1.0F) {
                k = 1.0F; /* cap a large dt*state_speed overshoot (first-frame no-flash is the !seen snap above) */
            }
            nt_color_oklab_lerp(&cell->bg, bg_t, k);
            nt_color_oklab_lerp(&cell->bd, bd_t, k);
        }
        if (has_bg) {
            root.backgroundColor = oklab_to_clay(cell->bg);
        }
        if (has_border) {
            root.border = (Clay_BorderElementConfig){
                .color = oklab_to_clay(cell->bd),
                .width = {.left = (uint16_t)style->border_width, .right = (uint16_t)style->border_width, .top = (uint16_t)style->border_width, .bottom = (uint16_t)style->border_width}};
        }
    } else {
        /* state_speed == 0 (default) or sprite-bg: instant snap (no cross-fade). */
        if (has_bg) {
            root.backgroundColor = nt_ui_unpack_abgr(skin->bg_color);
        }
        if (has_border) {
            root.border = (Clay_BorderElementConfig){
                .color = nt_ui_unpack_abgr(skin->border_color),
                .width = {.left = (uint16_t)style->border_width, .right = (uint16_t)style->border_width, .top = (uint16_t)style->border_width, .bottom = (uint16_t)style->border_width}};
        }
    }
    /* No vertical padding: the line is centered and clips on both axes, so a vertical inset would shave
     * descenders. */
    root.layout.padding = (Clay_Padding){.left = (uint16_t)style->pad_x, .right = (uint16_t)style->pad_x, .top = 0, .bottom = 0};

    nt_ui_clay_priv_open_element();
    nt_ui_clay_priv_configure_open_element(root);
    nt_ui_widget_register(ctx, id, &NT_UI_INPUT_DEF, NULL, enabled);

    emit_content_clip_open(ctx, text_layer);

    /* Selection highlight behind the text: emit before the label so it renders underneath. */
    if (focused && st->anchor != st->caret) {
        uint32_t lo = 0U;
        uint32_t hi = 0U;
        selection_span(st, &lo, &hi);
        const float x0 = caret_x_at(style, props->password, font, buffer, lo) - st->scroll_x;
        const float x1 = caret_x_at(style, props->password, font, buffer, hi) - st->scroll_x;
        const float sel_w = x1 - x0;
        if (sel_w > 0.0F) {
            const uint32_t scol = (style->selection_color != 0U) ? style->selection_color : 0x80E0B080U;
            emit_rect(ctx, text_layer, x0, 0.0F, sel_w, line_h, scol);
        }
    }

    const bool empty = (cur_len == 0U);
    if (!empty) {
        nt_ui_label_style_t ts = style->text;
        /* Password renders one mask glyph per codepoint; the game buffer is untouched. */
        const char *disp = props->password ? nt_ui_input_build_display_text(buffer, cur_len) : buffer;
        /* Float the text at -scroll_x inside the content clip so it tracks the caret/selection when
         * the line scrolls; an inline label would stay at x=0 and desync. */
        emit_text(ctx, text_layer, -st->scroll_x, 0.0F, disp, &ts);
    } else {
        /* Empty: render the dimmed hint via the same clipped emit path as the real text (so it
         * clips/scrolls identically). Render-only -- the game buffer is never touched. */
        const char *hint = nt_ui_input_placeholder_for(buffer, props->placeholder, focused);
        if (hint != NULL) {
            nt_ui_label_style_t ps = style->placeholder;
            emit_text(ctx, text_layer, -st->scroll_x, 0.0F, hint, &ps);
        }
    }

    if (focused) {
        const float caret_px = caret_x_at(style, props->password, font, buffer, st->caret) - st->scroll_x;
        const bool blink_on = (style->caret_blink_rate <= 0.0F) || (fmodf(st->blink, style->caret_blink_rate) < (style->caret_blink_rate * 0.5F));
        if (blink_on) {
            emit_rect(ctx, text_layer, caret_px, 0.0F, style->caret_width, line_h, style->caret_color);
        }
    }

    nt_ui_clay_priv_close_element(); /* content clip */
    nt_ui_clay_priv_close_element(); /* root */
    // #endregion
}
// #endregion

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
bool nt_ui_input_text(nt_ui_context_t *ctx, const nt_ui_element_data_t *data, uint8_t text_layer, uint32_t id, char *buffer, size_t buffer_size, const nt_ui_input_props_t *props,
                      const nt_ui_input_style_t *style, const Clay_ElementDeclaration *decl, bool enabled, bool *out_submitted) {
    // #region entry asserts
    NT_ASSERT(ctx != NULL && "nt_ui_input_text: ctx must be non-NULL");
    NT_ASSERT(ctx->in_frame && ctx == nt_ui_internal_get_inframe_ctx() && "nt_ui_input_text: must be called between nt_ui_begin and nt_ui_end on the active ctx");
    NT_ASSERT(props != NULL && "nt_ui_input_text: props must be non-NULL");
    NT_ASSERT(style != NULL && "nt_ui_input_text: style must be non-NULL");
    NT_ASSERT(id != 0U && "nt_ui_input_text: id 0 is the no-widget sentinel");
    NT_ASSERT(buffer != NULL && "nt_ui_input_text: buffer must be non-NULL (game owns the string)");
    NT_ASSERT(buffer_size > 0U && "nt_ui_input_text: buffer_size must be > 0 (room for the NUL)");
    NT_ASSERT(style->text.font_id < NT_UI_MAX_FONTS && "nt_ui_input_text: style.text.font_id out of range");
    NT_ASSERT(isfinite(style->caret_width) && style->caret_width > 0.0F && "nt_ui_input_text: style.caret_width must be finite > 0");
    NT_ASSERT(style->text.font_size > 0.0F && "nt_ui_input_text: style.text.font_size must be > 0");
    NT_ASSERT(isfinite(style->state_speed) && style->state_speed >= 0.0F && "nt_ui_input_text: style.state_speed must be finite >= 0");
    if (decl != NULL) {
        NT_ASSERT(decl->id.id == 0U && "nt_ui_input_text: decl->id must be 0 (id is the explicit param)");
        NT_ASSERT(decl->userData == NULL && "nt_ui_input_text: decl->userData must be NULL (data param controls)");
    }
    if (data != NULL) {
        NT_ASSERT((data->flags & (NT_UI_ELEM_FLAG_HAS_TRANSFORM | NT_UI_ELEM_FLAG_HAS_OPACITY)) == 0U && "nt_ui_input_text: data->flags must not set HAS_TRANSFORM/HAS_OPACITY");
    }
    // #endregion

    if (out_submitted != NULL) {
        *out_submitted = false;
    }
    nt_font_t font = ctx->fonts[style->text.font_id];
    /* Font line box (ascent-descent) at the field's font size: the single line, caret and selection are
     * all this tall and vertically centered in the content box, so descenders fit and the caret matches. */
    const nt_font_metrics_t fm = nt_font_get_metrics(font);
    const float line_h = (fm.units_per_em > 0) ? ((float)(fm.ascent - fm.descent) * (style->text.font_size / (float)fm.units_per_em)) : style->text.font_size;

    /* The string is game-owned; the engine assumes a valid NUL-terminated buffer. */
    NT_ASSERT(memchr(buffer, '\0', buffer_size) != NULL && "nt_ui_input_text: buffer must be NUL-terminated within buffer_size");

    input_frame_t f;
    memset(&f, 0, sizeof f);
    f.ctx = ctx;
    f.data = data;
    f.text_layer = text_layer;
    f.id = id;
    f.buffer = buffer;
    f.buffer_size = buffer_size;
    f.props = props;
    f.style = style;
    f.decl = decl;
    f.enabled = enabled;
    f.font = font;
    f.line_h = line_h;
    f.cur_len = (uint32_t)strlen(buffer);

    focus_step(&f);

    bool changed = false;
    bool submitted = false;
    edit_step(&f, &changed, &submitted);
    scroll_step(&f);
    emit_field(&f);

    if (out_submitted != NULL) {
        *out_submitted = submitted;
    }
    return changed;
}

nt_ui_input_style_t nt_ui_input_style_defaults(void) {
    nt_ui_input_style_t s;
    memset(&s, 0, sizeof s);
    s.text = (nt_ui_label_style_t){.font_id = 0, .font_size = 16, .color = NT_RGBA8(255, 255, 255, 255)};
    s.placeholder = (nt_ui_label_style_t){.font_id = 0, .font_size = 16, .color = NT_RGBA8(128, 128, 128, 255)};
    s.skin[NT_UI_INPUT_IDLE] = (nt_ui_input_skin_t){.bg_color = 0xFF202020U, .border_color = 0xFF505050U};
    s.skin[NT_UI_INPUT_FOCUSED] = (nt_ui_input_skin_t){.bg_color = 0xFF303030U, .border_color = 0xFF80B0E0U};
    s.skin[NT_UI_INPUT_DISABLED] = (nt_ui_input_skin_t){.bg_color = 0xFF181818U, .border_color = 0xFF383838U}; /* dimmer than idle */
    /* skin[NT_UI_INPUT_HOVER] left zero -> inherits idle (author fills it to differentiate). */
    s.caret_color = 0xFFFFFFFFU;
    s.selection_color = 0x80E0B080U; /* translucent blue-grey highlight behind the text */
    s.caret_blink_rate = 1.0F;
    s.caret_width = 2.0F;
    s.border_width = 1.0F;
    s.pad_x = 6.0F;
    return s;
}
