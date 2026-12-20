#include "app/nt_app.h"
#include "cJSON.h"
#include "clay.h"
#include "core/nt_assert.h"
#include "core/nt_core.h"
#include "core/nt_platform.h"
#include "devapi/nt_devapi.h"
#include "graphics/nt_gfx.h"
#include "version/nt_version.h"
#ifdef __EMSCRIPTEN__
#include "devapi/nt_devapi_web.h" /* nt_devapi_web_install_shim — the web push/pull bridge. */
#else
#include "devapi/nt_devapi_net.h"
#endif
#ifdef NT_DEVAPI_GROUP_RECORDER
#include <math.h>

#include "recorder/nt_recorder.h"
#endif
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "input/nt_input.h"
#include "log/nt_log.h"
#include "log/nt_log_ring.h"
#include "memory/nt_mem_scratch.h"
#include "metrics/nt_metrics.h"
#include "time/nt_time.h"
#include "transform_comp/nt_transform_comp.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_button.h" /* NT_UI_BUTTON_DEF for the registered-widget role. */
#include "window/nt_window.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

_Alignas(max_align_t) static uint8_t s_scratch_mem[(size_t)64U * 1024U];

/* game-layer command via the public nt_devapi_register path — zero engine edits. Result uses the
   public cJSON API (devapi_add_* is devapi-internal). */
static bool cmd_game_echo(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    const cJSON *msg = cJSON_GetObjectItemCaseSensitive(params, "msg");
    if (!cJSON_IsString(msg)) {
        return nt_devapi_fail(err, "game.echo requires a string \"msg\"");
    }
    cJSON *added = cJSON_AddStringToObject(result, "msg", msg->valuestring);
    NT_ASSERT(added != NULL);
    (void)added;
    return true;
}

/* game-layer WRITE command via the public register path — zero engine edits: flips an observable host
   bool and returns it as {poked}, proving a write mutates host state over either transport. */
static bool s_game_poked = false; /* the observable: each game.poke toggles it. */

static bool cmd_game_poke(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    s_game_poked = !s_game_poked;
    cJSON *added = cJSON_AddBoolToObject(result, "poked", s_game_poked);
    NT_ASSERT(added != NULL);
    (void)added;
    return true;
}

static const nt_devapi_command k_game_cmds[] = {
    {.method = "game.echo", .summary = "echo {msg} back", .params_shape = "{msg:string}", .result_shape = "{msg:string}", .fn = cmd_game_echo},
    {.method = "game.poke", .summary = "flip an observable host bool (game state), return {poked}", .params_shape = "{}", .result_shape = "{poked:bool}", .fn = cmd_game_poke},
};

/* Asset-free probe hud (layout + registered-widget slots only; host never calls nt_ui_walk). A button
   carries a togglable enabled flag a synthetic ui.click flips, observable via ui.element. */
/* Sized to clear nt_ui_min_arena_size for the default desc (create asserts on a too-small arena). */
#define HUD_ARENA_SIZE ((size_t)2U * 1024U * 1024U)
static NT_UI_DECLARE_ARENA(s_hud_arena, HUD_ARENA_SIZE);
static nt_ui_context_t *s_hud_ctx;
static bool s_hud_btn_on = true; /* the observable: a synthetic click on "hud_btn" toggles it. */
static bool s_box_btn_on = true;

/* One rect for the green box render_pattern draws and the floating "box_btn" over it, so a bot finds it in a
   capture and clicks it through input.* with the same numbers. Low in the frame, so a y mismatch between
   capture, ui.tree and input.* misses it. */
typedef struct {
    int x, y, w, h;
} box_rect_t;
static box_rect_t box_rect(int fb_w, int fb_h) { return (box_rect_t){fb_w / 16, fb_h * 13 / 16, fb_w / 4, fb_h / 8}; }

/* A second, SCALED hud ("hud_scaled"): same layout through a non-trivial nt_ui_compute_scale viewport
   (LETTERBOX: 300x300 ref into the 800x600 fb -> 2x scale + 100px horizontal margin), so a ui.click
   on a scaled ctx exercises the layout->device map via the ctx viewport. */
#define SCALED_REF_W 300.0F
#define SCALED_REF_H 300.0F
static NT_UI_DECLARE_ARENA(s_hud_scaled_arena, HUD_ARENA_SIZE);
static nt_ui_context_t *s_hud_scaled_ctx;
static bool s_scaled_btn_on = true;

/* Re-declared each frame: a click on "hud_btn" (real or synthetic ui.click) flips s_hud_btn_on, and
   the widget re-registers with enabled=s_hud_btn_on so the toggle surfaces through the probe. */
static void declare_hud(void) {
    const float fb_w = (float)(g_nt_window.fb_width > 0 ? g_nt_window.fb_width : 800);
    const float fb_h = (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 600);
    /* Feed ALL pointer slots, not just [0]: a synthetic ui.click lands in the first FREE slot, which is
       NOT 0 when a real mouse already holds slot 0. Deactivated slots keep stale x/y but their button
       edge bits are cleared, so they fire no buttons and never spuriously hit a widget. */
    nt_ui_begin(s_hud_ctx, &(nt_ui_frame_desc_t){.mapping = {fb_w, fb_h, {0, 0, (int32_t)fb_w, (int32_t)fb_h}},
                                                 .dt = g_nt_app.dt,
                                                 .pointers = g_nt_input.pointers,
                                                 .pointer_count = NT_INPUT_MAX_POINTERS,
                                                 .primary = g_nt_input.primary,
                                                 .px_per_dp = g_nt_window.dpr});
    CLAY({.id = CLAY_ID("hud_root"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = CLAY_PADDING_ALL(20), .childGap = 12}}) {
        CLAY({.id = CLAY_ID("hud_btn"), .layout = {.sizing = {CLAY_SIZING_FIXED(160), CLAY_SIZING_FIXED(40)}}}) {}
        CLAY({.id = CLAY_ID("hud_btn_b"), .layout = {.sizing = {CLAY_SIZING_FIXED(160), CLAY_SIZING_FIXED(40)}}}) {}
        const box_rect_t box = box_rect((int)fb_w, (int)fb_h);
        CLAY({.id = CLAY_ID("box_btn"),
              .layout = {.sizing = {CLAY_SIZING_FIXED((float)box.w), CLAY_SIZING_FIXED((float)box.h)}},
              .floating = {.attachTo = CLAY_ATTACH_TO_ROOT, .offset = {(float)box.x, (float)box.y}}}) {}
    }
    /* Register AFTER declare so the ids exist this frame; enabled reflects the current toggle. */
    nt_ui_widget_register(s_hud_ctx, nt_ui_id("hud_btn"), &NT_UI_BUTTON_DEF, NULL, s_hud_btn_on);
    nt_ui_widget_register(s_hud_ctx, nt_ui_id("hud_btn_b"), &NT_UI_BUTTON_DEF, NULL, true);
    nt_ui_widget_register(s_hud_ctx, nt_ui_id("box_btn"), &NT_UI_BUTTON_DEF, NULL, s_box_btn_on);
    if (nt_ui_step(s_hud_ctx, nt_ui_id("hud_btn"), NULL).clicked) {
        s_hud_btn_on = !s_hud_btn_on;
    }
    if (nt_ui_step(s_hud_ctx, nt_ui_id("box_btn"), NULL).clicked) {
        s_box_btn_on = !s_box_btn_on;
    }
    nt_ui_end(s_hud_ctx);
}

/* Scaled hud: same layout, but the view's viewport is the LETTERBOX rect, so the ctx maps the
   device pointer device->layout internally. The 800x600 stand-in keeps
   a headless host (no framebuffer) answering ui.* commands. */
static void declare_hud_scaled(void) {
    const float fb_w = (float)(g_nt_window.fb_width > 0 ? g_nt_window.fb_width : 800);
    const float fb_h = (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 600);
    nt_ui_begin(s_hud_scaled_ctx, &(nt_ui_frame_desc_t){.mapping = nt_ui_compute_scale(SCALED_REF_W, SCALED_REF_H, NT_UI_SCALE_LETTERBOX, (int32_t)fb_w, (int32_t)fb_h),
                                                        .dt = g_nt_app.dt,
                                                        .pointers = g_nt_input.pointers,
                                                        .pointer_count = NT_INPUT_MAX_POINTERS,
                                                        .primary = g_nt_input.primary,
                                                        .px_per_dp = g_nt_window.dpr});
    CLAY({.id = CLAY_ID("scaled_root"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = CLAY_PADDING_ALL(20), .childGap = 12}}) {
        CLAY({.id = CLAY_ID("scaled_btn"), .layout = {.sizing = {CLAY_SIZING_FIXED(80), CLAY_SIZING_FIXED(30)}}}) {}
    }
    nt_ui_widget_register(s_hud_scaled_ctx, nt_ui_id("scaled_btn"), &NT_UI_BUTTON_DEF, NULL, s_scaled_btn_on);
    if (nt_ui_step(s_hud_scaled_ctx, nt_ui_id("scaled_btn"), NULL).clicked) {
        s_scaled_btn_on = !s_scaled_btn_on;
    }
    nt_ui_end(s_hud_scaled_ctx);
}

/* Host-owned client-reset recovery: the engine resets only devapi-owned state when a client leaves, so
   a bot that drops mid-MANUAL would leave the host frozen. Force RUN so the bare host stays usable for
   the next client. A graceful bot restores mode itself; this catches a drop, a takeover and a web reset. */
static void recover_on_client_reset(void) {
    g_nt_app.mode = NT_APP_MODE_RUN;
    g_nt_app.paused = false;
    g_nt_app.pending_steps = 0;
}

/* A blue field, an orange plate and box_btn's green box: a blank or flipped pre-swap capture shows; a recording
   adds a white flash on the plate. */
static const float k_bg_color[4] = {0.10F, 0.20F, 0.45F, 1.0F};
static const float k_fg_color[4] = {0.90F, 0.55F, 0.10F, 1.0F};
static const float k_box_color[4] = {0.10F, 0.80F, 0.20F, 1.0F};

static void render_pattern(bool flash) {
    nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {k_bg_color[0], k_bg_color[1], k_bg_color[2], k_bg_color[3]}, .clear_depth = 1.0F});
    const int fb_w = (int)g_nt_window.fb_width;
    const int fb_h = (int)g_nt_window.fb_height;
    /* Upper left of centre, so a recording that swaps red/blue or rows shows it. */
    nt_gfx_set_scissor(fb_w / 8, fb_h / 8, fb_w / 2, fb_h / 2);
    const float *fg = flash ? (const float[4]){1.0F, 1.0F, 1.0F, 1.0F} : k_fg_color;
    nt_gfx_clear(&(nt_clear_desc_t){.color = true, .clear_color = {fg[0], fg[1], fg[2], fg[3]}});
    const box_rect_t box = box_rect(fb_w, fb_h);
    nt_gfx_set_scissor(box.x, box.y, box.w, box.h);
    nt_gfx_clear(&(nt_clear_desc_t){.color = true, .clear_color = {k_box_color[0], k_box_color[1], k_box_color[2], k_box_color[3]}});
    nt_gfx_end_pass();
}

#ifdef NT_DEVAPI_GROUP_RECORDER
/* A/V probe for record.*, mixed like a game: each frame pushes the samples for its advance, and the
   step that crosses a whole game second starts a 50 ms 1 kHz beep at the block start while its frame
   starts a 100 ms white flash. */
enum { HOST_TONE_RATE = 48000, HOST_BEEP_FRAMES = HOST_TONE_RATE / 20 };
static uint32_t s_beep_left;

static bool second_crossed(void) { return floor(g_nt_app.time) != floor(g_nt_app.time - (double)g_nt_app.dt); }

static void push_tone(void) {
    static float s_buf[4800 * 2];
    if (!nt_recorder_active()) {
        s_beep_left = 0;
        return;
    }
    double start = g_nt_app.time - (double)g_nt_app.dt;
    int64_t n = llround(g_nt_app.time * (double)HOST_TONE_RATE) - llround(start * (double)HOST_TONE_RATE);
    /* Cap a huge step: past the recorder's two-second catch-up the next frame call ends the recording. */
    n = n < 3LL * HOST_TONE_RATE ? n : 3LL * HOST_TONE_RATE;
    if (second_crossed()) {
        s_beep_left = HOST_BEEP_FRAMES;
    }
    for (int64_t done = 0; done < n && nt_recorder_active();) {
        uint32_t chunk = (n - done) < 4800 ? (uint32_t)(n - done) : 4800U;
        for (uint32_t i = 0; i < chunk; i++) {
            float v = 0.0F;
            if (s_beep_left > 0) {
                v = 0.5F * sinf(6.2831853F * 1000.0F * (float)(HOST_BEEP_FRAMES - s_beep_left) / (float)HOST_TONE_RATE);
                s_beep_left--;
            }
            s_buf[(size_t)i * 2U] = v;
            s_buf[((size_t)i * 2U) + 1U] = v;
        }
        nt_recorder_push_audio(s_buf, chunk);
        done += chunk;
    }
}
#endif

static void frame(void) {
    /* Host owns measurement; nt_metrics only stores. */
#if NT_METRICS_ENABLED
    static double s_last_begin = 0.0;
    double now = nt_time_now();
    float frame_ms = (s_last_begin > 0.0) ? (float)((now - s_last_begin) * 1000.0) : -1.0F;
    s_last_begin = now;
    double cpu_begin = now;
#endif

    nt_window_poll();
    /* Between frames, before nt_gfx_begin_frame; before nt_input_poll so injected rising edges survive the edge-clear. */
    nt_devapi_update();
    nt_gfx_begin_frame(g_nt_window.fb_width, g_nt_window.fb_height);
    nt_input_poll();

    /* Build the hud tree AFTER input_poll so this frame's (possibly injected) pointer drives the
       interaction step. nt_devapi's ui.tree/ui.element read the LAST completed frame — exactly this
       nt_ui_end's baked tables. Scratch is reset each frame for the per-element CLAY data. */
    nt_arena_reset(&g_nt_mem_scratch);
    declare_hud();
    declare_hud_scaled();

    /* Swap only under the render flag so draw_calls / render.* stay honest. The pattern gives
       capture, read at nt_devapi_frame_rendered before the swap, a non-blank frame. */
    const bool render = nt_app_render_enabled();
    if (render) {
#ifdef NT_DEVAPI_GROUP_RECORDER
        /* Flash only while recording, so captures of a non-recording host stay the plain pattern. */
        render_pattern(nt_recorder_active() && (second_crossed() || g_nt_app.time - floor(g_nt_app.time) < 0.1));
#else
        render_pattern(false);
#endif
    }
    nt_gfx_end_frame();
#ifdef NT_DEVAPI_GROUP_RECORDER
    push_tone(); /* the mixer runs with the update, rendered or not */
    if (render) {
        nt_recorder_frame(g_nt_app.time, (double)g_nt_app.dt);
    }
#endif
    if (render) {
        nt_devapi_frame_rendered();
        nt_window_swap_buffers();
    }

#if NT_METRICS_ENABLED
    float cpu_ms = (float)((nt_time_now() - cpu_begin) * 1000.0);

    /* Seed a user int + float channel so perf.* has something to observe. The user counter is named
       frame_cpu_ms, not cpu_ms, so it does not shadow the fixed cpu_ms channel on the wire. */
    static uint64_t s_frame_counter = 0;
    s_frame_counter++;
    nt_metrics_count("frames", s_frame_counter);
    nt_metrics_count_f("frame_cpu_ms", (double)cpu_ms);

    /* No GPU timer and no draw count fed to metrics here, so gpu_ms is the "no timer" sentinel and the
       metrics draw_calls stays 0 (render.info's own draw_calls comes from nt_gfx, not this frame). */
    /* Throttled mem probe: nt_platform_memory_usage() walks the allocator (mallinfo is O(allocations)
       on web); in-use bytes drift slowly, so sample every 30 frames and push the cached value. */
    static uint64_t s_mem_used;
    static uint32_t s_mem_tick;
    if ((s_mem_tick++ % 30U) == 0U) {
        s_mem_used = nt_platform_memory_usage().used;
    }
    nt_metrics_frame_t mf = {
        .frame_ms = frame_ms,
        .cpu_ms = cpu_ms,
        .gpu_ms = -1.0F,
        .draw_calls = 0,
        .mem_used = s_mem_used,
        .scratch_hwm = (uint32_t)g_nt_mem_scratch.high_water,
        .scratch_used = (uint32_t)g_nt_mem_scratch.used,
    };
    nt_metrics_sample(&mf);
#endif

    /* No auto-exit: the driver owns quit (ESC for interactive, else a kill by the caller's outer
       deadline). A frame-count cap would also kill long stability sims. */
    if (nt_input_key_is_pressed(NT_KEY_ESCAPE)) {
        nt_app_quit();
    }
}

int main(void) {
    nt_engine_config_t config = {0};
    config.app_name = "devapi_host";

    nt_result_t result = nt_engine_init(&config);
    if (result != NT_OK) {
        printf("Failed to initialize engine: error %d\n", result);
        return 1; /* nothing inited yet */
    }
    nt_log_info("engine %s", nt_version_engine());

    /* Partial-init teardown ladder: each fail jumps to the label that releases exactly what was inited,
       sharing one cleanup path with the clean exit. status stays 1 until a clean run. */
    int status = 1;

    g_nt_window.width = 800;
    g_nt_window.height = 600;
    nt_window_init();
    /* vsync OFF so time.set_fps{fps:0} truly uncaps the managed loop. */
    nt_window_set_vsync(NT_VSYNC_OFF);
    nt_input_init();
    /* A real GL context so capture and the recorder read a non-blank frame. */
    nt_gfx_desc_t gfx_desc = nt_gfx_desc_defaults();
#ifdef NT_DEVAPI_GROUP_GFX
    gfx_desc.capture_capacity = 16384;               /* gfx.record: records of one frame */
    gfx_desc.capture_string_capacity = 512U * 1024U; /* gfx.record: string bytes of one frame */
#endif
    nt_gfx_init(&gfx_desc);

    /* Obs wiring: host pushes frames into nt_metrics; the log ring captures nt_log_write for log.tail.
       The obs group's commands are registered by nt_devapi_register_default() above. */
    nt_log_ring_init();
    nt_log_add_sink(nt_log_ring_sink, NULL);
    nt_metrics_init();

    /* devapi wiring (game-layer consumer; no engine edits). */
    if (nt_devapi_init() != NT_OK) {
        printf("Failed to initialize devapi\n");
        goto shutdown_base;
    }
#ifndef __EMSCRIPTEN__
    /* Native: start the loopback TCP transport (port from NT_DEVAPI_PORT, so the launcher gives each
       host its own). Placed early to fail fast on a taken port before building the UI/entity surface;
       order vs register_default no longer matters — net_poll runs in the transport-poll phase, ahead of
       the input tick. Web has no listener. */
    uint16_t devapi_port = 0;
    if (!nt_devapi_net_port_from_env(NT_DEVAPI_DEFAULT_PORT, &devapi_port) || !nt_devapi_net_start(devapi_port)) {
        printf("[devapi_host] failed to start the devapi TCP server (see the devapi_net log)\n");
        goto shutdown_devapi;
    }
#endif                            /* !__EMSCRIPTEN__ */
    nt_devapi_register_default(); /* full host: register every compiled-in group (incl. capture). */
    nt_devapi_register_reset(recover_on_client_reset);
    nt_devapi_register(k_game_cmds, NT_COUNTOF(k_game_cmds), NULL);

    /* Probe-able "hud" UI context. g_nt_mem_scratch backs CLAY's per-element data; nt_ui_module_init is
       self-contained (no gfx/font). The host registers the CTX here; the ui group's commands are
       registered by nt_devapi_register_default() above. */
    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof s_scratch_mem);
    nt_ui_module_init();
    {
        const nt_ui_create_desc_t ui_desc = nt_ui_create_desc_defaults();
        s_hud_ctx = nt_ui_create_context(s_hud_arena, sizeof s_hud_arena, &ui_desc);
        NT_ASSERT(s_hud_ctx != NULL && "devapi_host: failed to create hud UI context");

        s_hud_scaled_ctx = nt_ui_create_context(s_hud_scaled_arena, sizeof s_hud_scaled_arena, &ui_desc);
        NT_ASSERT(s_hud_scaled_ctx != NULL && "devapi_host: failed to create scaled hud UI context");
#ifdef NT_DEVAPI_GROUP_UI
        /* The ui group's host-facing registrar exists only when GROUP_UI is built; without it the host
           still renders the hud, it is just not probe-able over devapi ui.*. */
        static nt_devapi_ui_context s_ui_ctxs[2];
        s_ui_ctxs[0] = (nt_devapi_ui_context){.name = "hud", .ctx = s_hud_ctx};
        s_ui_ctxs[1] = (nt_devapi_ui_context){.name = "hud_scaled", .ctx = s_hud_scaled_ctx};
        nt_devapi_ui_set_contexts(s_ui_ctxs, NT_COUNTOF(s_ui_ctxs));
#endif
    }

    /* Seed entities so entity.list / entity.set have live data; the comp inits register each
       component's describe()/apply(). */
    nt_entity_init(&(nt_entity_desc_t){.max_entities = 64});
    nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = 64});
    nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = 64});
    {
        nt_entity_t seed_a = nt_entity_create(); /* transform only */
        nt_transform_comp_add(seed_a);
        nt_transform_comp_set_position(seed_a, 1.0F, 2.0F, 3.0F);
        nt_entity_t seed_b = nt_entity_create(); /* drawable only */
        nt_drawable_comp_add(seed_b);
        nt_entity_t seed_c = nt_entity_create(); /* both */
        nt_transform_comp_add(seed_c);
        nt_drawable_comp_add(seed_c);
    }

    /* Seed the log ring so log.tail has at least one entry the moment a bot connects. */
    nt_log_info("devapi_host listening");

#ifdef __EMSCRIPTEN__
    /* Web: install the push/pull bridge (window.__devapi). NO listener — the page's own JS is
       the only caller, under the OFF-by-default NT_DEVAPI_ENABLED gate. */
    nt_devapi_web_install_shim();
#endif

    nt_app_run(frame);

#ifdef __EMSCRIPTEN__
    /* Web nt_app_run registers a callback RAF loop and RETURNS, so the clean path must NOT tear down:
       freeing devapi/scratch here would trap the first window.__devapi submit and the next RAF frame
       (init-error paths above still goto the ladder). */
    return 0;
#else
    status = 0; /* clean run: the native loop returned on quit. */
    /* reverse-init: scene (ui borrows scratch; comps borrow entity) before devapi before base. */
    nt_ui_destroy_context(s_hud_ctx);
    nt_ui_destroy_context(s_hud_scaled_ctx);
    nt_ui_module_shutdown();
    nt_drawable_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
#endif
#ifndef __EMSCRIPTEN__
shutdown_devapi:
    nt_devapi_net_stop(); /* a no-op if the socket was never started. */
#endif
    nt_devapi_shutdown();
shutdown_base:
    nt_gfx_shutdown();
    nt_input_shutdown();
    nt_window_shutdown();
    nt_engine_shutdown();
    return status;
}
