#include "test_helpers/ui_walker_fixture.h"
#include "test_helpers/nt_gfx_fake.h"
#include "test_helpers/nt_gfx_test_desc.h"
#include "test_helpers/nt_gfx_test_frame.h"
#include "test_helpers/nt_test_font_blob.h"

/* Empty TU when NT_TEST_ACCESS undefined (helper compiled into non-UI binaries). */
#ifdef NT_TEST_ACCESS

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atlas/nt_atlas.h"
#include "clay.h"
#include "core/nt_assert.h"
#include "font/nt_font.h"
#include "graphics/nt_gfx.h"
#include "graphics/nt_gfx_internal.h"
#include "hash/nt_hash.h"
#include "material/nt_material.h"
#include "memory/nt_mem_scratch.h"
#include "nt_font_format.h"
#include "nt_pack_format.h"
#include "renderers/nt_sprite_renderer.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "ui/nt_ui_internal.h"
#include "unity.h"

_Alignas(max_align_t) static uint8_t s_scratch_mem[(size_t)64U * 1024U];

static nt_material_t make_material(bool with_page_sampler) {
    nt_material_create_desc_t desc;
    memset(&desc, 0, sizeof desc);
    desc.program = with_page_sampler ? nt_gfx_fake_make_program((const char *const[]){"u_texture"}, 1) : nt_gfx_fake_make_program((const char *const[]){"u_curve_texture"}, 1);
    /* Programs the engine links later (shape renderer) must not inherit this template. */
    nt_gfx_fake_set_samplers(NULL, 0);
    desc.depth_test = false;
    desc.depth_write = false;
    desc.cull_mode = NT_CULL_NONE;
    /* The atlas page and the font texture are the renderers' draw textures: neither material declares them. */
    desc.label = "walker_test_material";

    const nt_material_t mat = nt_material_create(&desc);
    return mat;
}

static const nt_pass_desc_t FIXTURE_PASS = {.clear_depth = 1.0F};

void ui_walker_fixture_fill_stub_font(ui_walker_fixture_t *fx) {
    const NtFontAssetHeader payload = {.magic = NT_FONT_MAGIC, .version = NT_FONT_VERSION, .units_per_em = 1000, .ascent = 800, .descent = -200};
    nt_font_fill(fx->stub_font, (const uint8_t *)&payload, sizeof payload);
}

void ui_walker_fixture_init(ui_walker_fixture_t *fx, void *arena, size_t arena_size, ui_walker_fx_bind_t bind) {
    NT_ASSERT(fx != NULL);
    NT_ASSERT(arena != NULL);
    memset(fx, 0, sizeof *fx);

    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof s_scratch_mem); /* NT_UI_DATA_LAYER / NT_UI_DATA_FULL allocate here. */
    nt_gfx_init(
        &NT_GFX_TEST_DESC(.max_shaders = 32, .max_programs = 16, .max_pipelines = 16, .max_buffers = 64, .max_textures = 32, .max_meshes = 16, .max_vertex_inputs = 16, .max_render_targets = 16));
    nt_gfx_begin_frame(800, 600);
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_atlas_init();
    nt_font_init(&(nt_font_desc_t){.max_fonts = 16}); /* rich multi-face tests create up to 6 distinct fonts */
    nt_material_init(&(nt_material_desc_t){.max_materials = 32});

    nt_ui_module_init();

    /* nt_debug_overlay is NOT init'd here -- nt_ui_walk does not depend on it.
     * Tests that need nt_debug_overlay (e.g. test_nt_ui_stats verifying the
     * metrics-bridge pattern) init/shutdown it themselves around the
     * fixture calls. */

    fx->atlas = minimal_ui_atlas_create();
    fx->sprite_material = make_material(true);
    fx->text_material = make_material(false);
    fx->text_material_b = make_material(false);
    /* Program links finish at a begin_frame, so wait for them before any pass. */
    nt_test_gfx_link_wait(nt_material_get_info(fx->sprite_material)->program, 800, 600);
    nt_test_gfx_link_wait(nt_material_get_info(fx->text_material)->program, 800, 600);
    nt_test_gfx_link_wait(nt_material_get_info(fx->text_material_b)->program, 800, 600);

    /* Open a pass so sprite/text renderers can draw_indexed without
     * tripping the stub gfx backend's "no active pass" guard (mirrors the
     * test_nt_sprite_renderer setUp). */
    nt_gfx_begin_pass(&FIXTURE_PASS);

    /* Stub font: valid pool slot, no resource attached. nt_font_valid() is
     * true so walker's contract assert passes, but units_per_em stays 0 so
     * nt_text_renderer_draw_n early-returns before any glyph work. */
    fx->stub_font = nt_font_create(&(nt_font_create_desc_t){
        .max_glyphs = 16,
        .measure_cache_size = 0,
    });

    const nt_ui_create_desc_t desc = nt_ui_create_desc_defaults();
    fx->ctx = nt_ui_create_context(arena, arena_size, &desc);
    TEST_ASSERT_NOT_NULL(fx->ctx);
    nt_ui_set_font(fx->ctx, 0U, fx->stub_font);

    if ((bind & UI_WALKER_FX_BIND_ATLAS) != 0U) {
        nt_ui_set_atlas_white_region(fx->ctx, fx->atlas.handle, fx->atlas.white_region_idx);
    }
    if ((bind & UI_WALKER_FX_BIND_SPRITE_MATERIAL) != 0U) {
        nt_ui_set_sprite_material(fx->ctx, fx->sprite_material);
    }
    if ((bind & UI_WALKER_FX_BIND_TEXT_MATERIAL) != 0U) {
        nt_ui_set_text_material(fx->ctx, fx->text_material);
    }
    nt_ui_set_custom_handler(fx->ctx, NULL, NULL);
}

void ui_walker_fixture_end_frame(ui_walker_fixture_t *fx) {
    NT_ASSERT(fx != NULL && !fx->frame_ended);
    nt_gfx_end_pass();
    nt_gfx_end_frame();
    fx->frame_ended = true;
}

void ui_walker_fixture_next_frame(ui_walker_fixture_t *fx) {
    NT_ASSERT(fx != NULL);
    if (!fx->frame_ended) {
        ui_walker_fixture_end_frame(fx);
    }
    nt_gfx_begin_frame(800, 600);
    nt_gfx_begin_pass(&FIXTURE_PASS);
    fx->frame_ended = false;
}

void ui_walker_fixture_shutdown(ui_walker_fixture_t *fx) {
    NT_ASSERT(fx != NULL);
    if (fx->ctx != NULL) {
        /* If a Unity TEST_ASSERT longjmp'd out of a frame, the ctx is mid-frame
         * and destroy_context would trap. Close the frame defensively so tearDown
         * surfaces the real failure (Unity output) instead of a SIGILL on cleanup. */
        if (fx->ctx->in_frame) {
            fx->ctx->in_frame = false;
            Clay_SetCurrentContext(NULL);
        }
        nt_ui_destroy_context(fx->ctx);
        fx->ctx = NULL;
    }
    /* Destroys wait until the frame is no longer being drawn. */
    if (!fx->frame_ended) {
        ui_walker_fixture_end_frame(fx);
    }
    if (nt_font_valid(fx->stub_font)) {
        nt_font_destroy(fx->stub_font);
    }
    minimal_ui_atlas_destroy(&fx->atlas);

    nt_ui_module_shutdown();
    nt_sprite_renderer_shutdown();
    nt_text_renderer_shutdown();

    nt_material_shutdown();
    nt_font_shutdown();
    free(fx->real_font_blob);
    fx->real_font_blob = NULL;
    nt_atlas_test_reset();
    nt_resource_shutdown();
    nt_gfx_shutdown();
    nt_hash_shutdown();
}

nt_font_t ui_walker_fixture_make_real_font(ui_walker_fixture_t *fx) {
    if (fx->real_font_blob == NULL) {
        fx->real_font_blob = nt_test_font_blob(32U, 126U, &fx->real_font_blob_size);
    }
    const nt_font_t font = nt_font_create(&(nt_font_create_desc_t){.max_glyphs = 16});
    nt_font_fill(font, fx->real_font_blob, fx->real_font_blob_size);
    nt_font_step();
    return font;
}

uint32_t ui_walker_fx_draw_count(nt_program_t program) {
    uint32_t count = 0;
    const uint32_t n = nt_gfx_fake_draw_trace_count();
    for (uint32_t i = 0; i < n; i++) {
        count += (nt_gfx_fake_draw_trace_at(i).program.id == program.id) ? 1U : 0U;
    }
    return count;
}

nt_gfx_fake_draw_t ui_walker_fx_draw_at(nt_program_t program, uint32_t n) {
    const uint32_t total = nt_gfx_fake_draw_trace_count();
    for (uint32_t i = 0; i < total; i++) {
        const nt_gfx_fake_draw_t d = nt_gfx_fake_draw_trace_at(i);
        if (d.program.id == program.id) {
            if (n == 0U) {
                return d;
            }
            n--;
        }
    }
    TEST_FAIL_MESSAGE("no such draw of the program in the trace");
    return (nt_gfx_fake_draw_t){0};
}

const uint8_t *ui_walker_fx_text_vertex(nt_gfx_fake_draw_t draw, uint32_t quad, uint32_t corner) {
    TEST_ASSERT_TRUE(quad < ui_walker_fx_quads(draw));
    uint32_t vertex = 0;
    memcpy(&vertex, g_nt_gfx_frame_storage[NT_GFX_FRAME_INDEX].staging + ((size_t)(draw.first_index + (quad * 6U)) * sizeof vertex), sizeof vertex);
    vertex += corner; /* index 0 of a quad is its BL */
    return g_nt_gfx_frame_storage[NT_GFX_FRAME_VERTEX].staging + ((size_t)vertex * UI_WALKER_FX_TEXT_VERTEX_BYTES);
}

float ui_walker_fx_vertex_float(const uint8_t *vertex, uint32_t byte_offset) {
    float v = 0.0F;
    memcpy(&v, vertex + byte_offset, sizeof v);
    return v;
}

int16_t ui_walker_fx_vertex_i16(const uint8_t *vertex, uint32_t byte_offset) {
    int16_t v = 0;
    memcpy(&v, vertex + byte_offset, sizeof v);
    return v;
}

#endif /* NT_TEST_ACCESS */

void ui_walker_fixture_inject_cmds(ui_walker_fixture_t *fx, Clay_RenderCommand *cmds, int32_t count, int32_t capacity) {
    nt_pointer_t mouse = {0};
    static const float identity[16] = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    nt_ui_begin(fx->ctx, &(nt_ui_frame_desc_t){.layout_w = 800.0F,
                                               .layout_h = 600.0F,
                                               .pointers = &mouse,
                                               .pointer_count = 1,
                                               .view_proj = fx->ctx->use_raycast_input ? identity : NULL,
                                               .viewport = {0, 0, 800, 600},
                                               .px_per_dp = 1.0F});
    nt_ui_end(fx->ctx);
    fx->ctx->frozen_cmds.internalArray = cmds;
    fx->ctx->frozen_cmds.length = count;
    fx->ctx->frozen_cmds.capacity = capacity;
}
