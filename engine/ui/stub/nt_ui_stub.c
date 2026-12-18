#include <stddef.h>

#include "core/nt_assert.h"
#include "ui/nt_ui.h"

#if !defined(NT_UI_DEBUG_TOOLS) || !NT_UI_DEBUG_TOOLS
#error "nt_ui_stub requires NT_UI_DEBUG_TOOLS=1"
#endif

/* Headless stub of the nt_ui probe + bbox surface for stub-linked tests, without pulling Clay or the
   renderer chain. The empty tree + not-found bbox suffice for discovery / bad_params tests; behavioral
   ui.* tests link the real nt_ui. */

#if NT_UI_DEBUG_TOOLS
uint32_t nt_ui_probe_collect(const nt_ui_context_t *ctx, nt_ui_probe_node_t *out, uint32_t cap, uint32_t *out_count, bool *out_truncated) {
    (void)ctx;
    (void)out;
    (void)cap;
    if (out_count != NULL) {
        *out_count = 0U;
    }
    if (out_truncated != NULL) {
        *out_truncated = false; /* empty tree never truncates */
    }
    return 0U;
}

/* Headless: no arena scratch, no tree — empty result keeps stub-linked ui.* resolve paths running. */
const nt_ui_probe_node_t *nt_ui_probe_collect_owned(const nt_ui_context_t *ctx, uint32_t *out_count, bool *out_truncated) {
    (void)ctx;
    if (out_count != NULL) {
        *out_count = 0U;
    }
    if (out_truncated != NULL) {
        *out_truncated = false;
    }
    return NULL;
}
#endif

/* FNV-1a over the bytes — deterministic, no Clay. Real id hashing lives in the impl; the stub only
   needs a stable non-asserting value so resolve paths run. */
uint32_t nt_ui_id(const char *s) {
    NT_ASSERT(s != NULL && "nt_ui_id: string must be non-NULL");
    uint32_t h = 2166136261U;
    for (; *s != '\0'; s++) {
        h ^= (uint32_t)(unsigned char)*s;
        h *= 16777619U;
    }
    return h;
}

bool nt_ui_context_uses_raycast(const nt_ui_context_t *ctx) {
    (void)ctx;
    return false;
}

/* Headless: no layout, so every id resolves not-found (ui.click/drag -> bad_params in stub tests). */
nt_ui_bbox_t nt_ui_get_bbox(const nt_ui_context_t *ctx, uint32_t id) {
    (void)ctx;
    (void)id;
    return (nt_ui_bbox_t){0};
}

/* Headless identity: no stored viewport/dims, so device==layout (stub coord tests never scale). */
void nt_ui_screen_to_layout(const nt_ui_context_t *ctx, const float screen[2], float out_layout[2]) {
    (void)ctx;
    NT_ASSERT(screen != NULL && out_layout != NULL && "nt_ui_screen_to_layout: vec args must be non-NULL");
    out_layout[0] = screen[0];
    out_layout[1] = screen[1];
}

/* Headless: no layout, so nothing takes a pointer. */
bool nt_ui_probe_hits(const nt_ui_context_t *ctx, uint32_t id, float x, float y) {
    (void)ctx;
    (void)id;
    (void)x;
    (void)y;
    return false;
}
