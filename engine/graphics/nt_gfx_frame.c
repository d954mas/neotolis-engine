#include "graphics/nt_gfx_frame.h"

#include <stdlib.h>

#include "core/nt_assert.h"
#include "log/nt_log.h"
#include "pool/nt_pool.h"

nt_gfx_stream_t g_nt_gfx_stream;
nt_gfx_frame_storage_t g_nt_gfx_frame_storage[NT_GFX_FRAME_STREAM_COUNT];

// #region lifecycle
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT expansion inflates the metric
void nt_gfx_frame_init(const nt_gfx_desc_t *desc) {
    NT_ASSERT(desc->stream_capacity >= 4U && "nt_gfx_desc_t.stream_capacity is below one word -- use nt_gfx_desc_defaults() or set explicitly");
    g_nt_gfx_stream.capacity = desc->stream_capacity / 4U;
    g_nt_gfx_stream.words = (uint32_t *)malloc((size_t)g_nt_gfx_stream.capacity * sizeof(uint32_t));
    NT_ASSERT(g_nt_gfx_stream.words != NULL);
    g_nt_gfx_stream.used = 0;
    for (uint32_t s = 0; s < NT_GFX_FRAME_STREAM_COUNT; s++) {
        g_nt_gfx_frame_storage[s] = (nt_gfx_frame_storage_t){0};
        /* Zero capacity disables the stream: its allocations reach the overflow. */
        if (desc->frame_capacity[s] == 0) {
            continue;
        }
        /* Alignment padding is uploaded too: define it once. */
        g_nt_gfx_frame_storage[s] = (nt_gfx_frame_storage_t){.staging = (uint8_t *)calloc(desc->frame_capacity[s], 1), .capacity = desc->frame_capacity[s]};
        NT_ASSERT(g_nt_gfx_frame_storage[s].staging != NULL && "gfx init: out of memory for frame storage");
    }
}

void nt_gfx_frame_shutdown(void) {
    free(g_nt_gfx_stream.words);
    g_nt_gfx_stream = (nt_gfx_stream_t){0};
    for (uint32_t s = 0; s < NT_GFX_FRAME_STREAM_COUNT; s++) {
        free(g_nt_gfx_frame_storage[s].staging);
        g_nt_gfx_frame_storage[s] = (nt_gfx_frame_storage_t){0};
    }
}

void nt_gfx_frame_create_buffers(void) {
    _Static_assert(NT_GFX_FRAME_INDEX == 0 && NT_GFX_FRAME_UNIFORM == 1 && NT_GFX_FRAME_VERTEX == 2, "labels below follow the stream order");
    static const char *const labels[NT_GFX_FRAME_VERTEX + 1] = {"frame_index", "frame_uniform", "frame_vertex"};
    for (uint32_t s = 0; s < NT_GFX_FRAME_STREAM_COUNT; s++) {
        nt_gfx_frame_storage_t *storage = &g_nt_gfx_frame_storage[s];
        if (storage->capacity == 0) {
            continue;
        }
        /* After a restore the old handle holds a wiped name. */
        if (storage->buffer.id != 0) {
            nt_gfx_destroy_buffer(storage->buffer);
        }
        /* A new context loss is the only expected failure; the next restore makes them again. */
        storage->buffer = nt_gfx_make_buffer(&(nt_buffer_desc_t){
            /* GL buffers are untyped; only index data has its own target in WebGL 2, so uniform blocks live in a vertex-type buffer. */
            .type = s == NT_GFX_FRAME_INDEX ? NT_BUFFER_INDEX : NT_BUFFER_VERTEX,
            .usage = NT_USAGE_STREAM,
            .size = storage->capacity,
            .index_type = s == NT_GFX_FRAME_INDEX ? NT_INDEX_UINT32 : NT_INDEX_NONE,
            .label = labels[s < NT_GFX_FRAME_VERTEX ? s : NT_GFX_FRAME_VERTEX],
        });
        if (storage->buffer.id != 0) {
            nt_gfx_set_buffer_frame_stream(storage->buffer, s);
        }
    }
}
// #endregion

// #region storage
void nt_gfx_frame_begin(void) {
    for (uint32_t s = 0; s < NT_GFX_FRAME_STREAM_COUNT; s++) {
        /* end_frame uploads everything allocated in the frame; later bytes would never reach the GPU. */
        NT_ASSERT(g_nt_gfx_frame_storage[s].used == g_nt_gfx.counters.frame_bytes[s] && "frame storage allocated outside begin_frame..end_frame");
        g_nt_gfx_frame_storage[s].used = 0;
    }
}

_Noreturn void nt_gfx_frame_alloc_overflow(uint32_t stream, uint32_t size, uint32_t align) {
    NT_LOG_ERROR("gfx frame storage overflow: needed %u bytes aligned to %u, free %u of %u in frame_capacity[%u]", size, align,
                 g_nt_gfx_frame_storage[stream].capacity - g_nt_gfx_frame_storage[stream].used, g_nt_gfx_frame_storage[stream].capacity, stream);
    NT_ASSERT(false && "gfx frame storage overflow: raise nt_gfx_desc_t.frame_capacity");
    __builtin_trap(); /* the allocation would point past the staging */
}

/* Sends each stream's bytes of the frame; the stream's draws read them after this. */
static void upload_storage(void) {
    for (uint32_t s = 0; s < NT_GFX_FRAME_STREAM_COUNT; s++) {
        const nt_gfx_frame_storage_t *storage = &g_nt_gfx_frame_storage[s];
        if (storage->used == 0) {
            continue;
        }
        g_nt_gfx.counters.frame_bytes[s] = storage->used;
        nt_gfx_update_buffer(storage->buffer, 0, storage->staging, storage->used);
    }
}
// #endregion

_Noreturn void nt_gfx_frame_overflow(uint32_t needed_words) {
    NT_LOG_ERROR("gfx stream overflow: needed %u bytes, free %u of %u", needed_words * 4U, (g_nt_gfx_stream.capacity - g_nt_gfx_stream.used) * 4U, g_nt_gfx_stream.capacity * 4U);
    NT_ASSERT(false && "gfx stream overflow: raise nt_gfx_desc_t.stream_capacity");
    __builtin_trap(); /* the push would write past the stream */
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one case per recorded backend call
void nt_gfx_frame_execute(void) {
    upload_storage();
    if (g_nt_gfx_stream.used == 0) {
        return;
    }
    const uint32_t *w = g_nt_gfx_stream.words;
    const uint32_t *end = w + g_nt_gfx_stream.used;
    g_nt_gfx.counters.stream_bytes += g_nt_gfx_stream.used * 4U;
    g_nt_gfx_stream.used = 0;
    g_nt_gfx_stream.merge_end = 0;              /* an executed draw is never extended */
    const nt_gfx_cmd_begin_pass_t *pass = NULL; /* the open pass; a lost begin_pass records no BEGIN_PASS before its END_PASS */
    while (w < end) {
#if NT_GFX_CAPTURE_ENABLED
        const uint32_t word = *w++;
        const nt_gfx_cmd_t op = (nt_gfx_cmd_t)(word & 0xFFU);
        g_nt_gfx_capture.link = word >> 8; /* the command's records belong to the operation that recorded it */
#else
        const nt_gfx_cmd_t op = (nt_gfx_cmd_t)*w++;
#endif
        switch (op) {
        case NT_GFX_CMD_BEGIN_PASS: {
            const nt_gfx_cmd_begin_pass_t *c = (const nt_gfx_cmd_begin_pass_t *)w;
            nt_gfx_backend_begin_pass(&c->desc, c->render_target, c->width, c->height);
            w += NT_GFX_CMD_WORDS(sizeof(*c));
            pass = c;
            break;
        }
        case NT_GFX_CMD_END_PASS:
            if (pass == NULL) {
                break;
            }
#if NT_GFX_CAPTURE_ENABLED
            if (g_nt_gfx_capture.view.series != 0) {
                nt_gfx_capture_pass_contents(pass); /* before the backend discards attachments */
            }
#endif
            nt_gfx_backend_end_pass(&pass->desc, nt_pool_slot_index(pass->desc.resolve_texture.id), pass->width, pass->height); /* resolve, then discard */
#if NT_GFX_CAPTURE_ENABLED
            if (g_nt_gfx_capture.view.series != 0) {
                nt_gfx_capture_pass_resolve(pass);
            }
#endif
            pass = NULL;
            break;
        case NT_GFX_CMD_CLEAR:
            nt_gfx_backend_clear((const nt_clear_desc_t *)w);
            w += NT_GFX_CMD_WORDS(sizeof(nt_clear_desc_t));
            break;
        case NT_GFX_CMD_BIND_PIPELINE:
            nt_gfx_backend_bind_pipeline(w[0]);
            w += 1;
            break;
        case NT_GFX_CMD_BIND_VERTEX_INPUT:
            nt_gfx_backend_bind_vertex_input(w[0], 0, 0, 0);
            w += 1;
            break;
        case NT_GFX_CMD_BIND_VERTEX_INPUT_INSTANCED:
            nt_gfx_backend_bind_vertex_input(w[0] & 0xFFFFU, w[0] >> 16, w[1], w[2]);
            w += 3;
            break;
        case NT_GFX_CMD_BIND_TEXTURE_UNIT:
            nt_gfx_backend_bind_texture_unit(w[0], w[1], w[2]);
            w += 3;
            break;
        case NT_GFX_CMD_BIND_UNIFORM_BUFFER:
            nt_gfx_backend_bind_uniform_buffer(w[0], w[1], w[2], w[3]);
            w += 4;
            break;
        case NT_GFX_CMD_SET_SCISSOR:
            nt_gfx_backend_set_scissor((int)w[0], (int)w[1], (int)w[2], (int)w[3]);
            w += 4;
            break;
        case NT_GFX_CMD_SET_SCISSOR_ENABLED:
            nt_gfx_backend_set_scissor_enabled(w[0] != 0);
            w += 1;
            break;
        case NT_GFX_CMD_SET_VIEWPORT:
            nt_gfx_backend_set_viewport((int)w[0], (int)w[1], (int)w[2], (int)w[3]);
            w += 4;
            break;
        case NT_GFX_CMD_DRAW:
            nt_gfx_backend_draw(w[0], w[1], w[2]);
            w += 3;
            break;
        case NT_GFX_CMD_DRAW_INDEXED:
            nt_gfx_backend_draw_indexed(w[0], w[1], w[2], (uint8_t)w[3]);
            w += 4;
            break;
        case NT_GFX_CMD_BEGIN_SEGMENT: {
            const char *name;
            memcpy((void *)&name, w, sizeof(name));
            nt_gfx_backend_begin_segment(name);
            w += NT_GFX_CMD_WORDS(sizeof(name));
            break;
        }
        case NT_GFX_CMD_END_SEGMENT:
            nt_gfx_backend_end_segment();
            break;
        }
    }
#if NT_GFX_CAPTURE_ENABLED
    g_nt_gfx_capture.link = 0;
#endif
}
