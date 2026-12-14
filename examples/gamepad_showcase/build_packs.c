/* Build gamepad showcase asset pack:
 *   gamepad_showcase.ntpack -- sprite + text shaders, Kenney CC0 Xbox/PlayStation
 *   input prompt atlas (+ _white), and DejaVu Sans Mono ASCII font.
 * Usage: build_gamepad_showcase_packs <pack_dir>
 * Run from the project root directory. */

/* clang-format off */
#include "nt_builder.h"
/* clang-format on */

#include <stdint.h>
#include <stdio.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0755)
#endif

#define HEADER_DIR "examples/gamepad_showcase/generated"
#define FONT_PATH "assets/fonts/DejaVuSansMono.ttf"
#define KENNEY_DIR "examples/gamepad_showcase/raw/kenney"

typedef struct {
    const char *region_name;
    const char *filename;
} glyph_asset_t;

static const glyph_asset_t k_glyphs[] = {
    /* Xbox (18 icons: 14 digital + 2 triggers + 2 sticks) */
    {"xbox_south", "xbox_button_color_a.png"},
    {"xbox_east", "xbox_button_color_b.png"},
    {"xbox_west", "xbox_button_color_x.png"},
    {"xbox_north", "xbox_button_color_y.png"},
    {"xbox_left_shoulder", "xbox_lb.png"},
    {"xbox_right_shoulder", "xbox_rb.png"},
    {"xbox_back", "xbox_button_view.png"},
    {"xbox_start", "xbox_button_menu.png"},
    {"xbox_left_stick", "xbox_ls.png"},
    {"xbox_right_stick", "xbox_rs.png"},
    {"xbox_dpad_up", "xbox_dpad_up.png"},
    {"xbox_dpad_down", "xbox_dpad_down.png"},
    {"xbox_dpad_left", "xbox_dpad_left.png"},
    {"xbox_dpad_right", "xbox_dpad_right.png"},
    {"xbox_left_trigger", "xbox_lt.png"},
    {"xbox_right_trigger", "xbox_rt.png"},
    {"xbox_stick_l", "xbox_stick_l.png"},
    {"xbox_stick_r", "xbox_stick_r.png"},
    /* PlayStation (18 icons: 14 digital + 2 triggers + 2 sticks) */
    {"ps_south", "playstation_button_color_cross.png"},
    {"ps_east", "playstation_button_color_circle.png"},
    {"ps_west", "playstation_button_color_square.png"},
    {"ps_north", "playstation_button_color_triangle.png"},
    {"ps_left_shoulder", "playstation_trigger_l1.png"},
    {"ps_right_shoulder", "playstation_trigger_r1.png"},
    {"ps_back", "playstation5_button_create.png"},
    {"ps_start", "playstation5_button_options.png"},
    {"ps_left_stick", "playstation_button_l3.png"},
    {"ps_right_stick", "playstation_button_r3.png"},
    {"ps_dpad_up", "playstation_dpad_up.png"},
    {"ps_dpad_down", "playstation_dpad_down.png"},
    {"ps_dpad_left", "playstation_dpad_left.png"},
    {"ps_dpad_right", "playstation_dpad_right.png"},
    {"ps_left_trigger", "playstation_trigger_l2.png"},
    {"ps_right_trigger", "playstation_trigger_r2.png"},
    {"ps_stick_l", "playstation_stick_l.png"},
    {"ps_stick_r", "playstation_stick_r.png"},
};

static char s_path_buf[512];

static const char *pack_path(const char *dir, const char *name) {
    (void)snprintf(s_path_buf, sizeof(s_path_buf), "%s/%s", dir, name);
    return s_path_buf;
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        (void)fprintf(stderr, "Usage: build_gamepad_showcase_packs <pack_dir>\n");
        return 1;
    }
    const char *out_dir = argv[1];
    if (nt_builder_up_to_date(out_dir)) {
        return 0;
    }

    (void)printf("=== Build Gamepad Showcase Pack -> %s ===\n\n", out_dir);

    MKDIR(out_dir);
    MKDIR(HEADER_DIR);

    char cache_dir[512];
    (void)snprintf(cache_dir, sizeof(cache_dir), "%s/_cache", out_dir);
    MKDIR(cache_dir);

    NtBuilderContext *ctx = nt_builder_start_pack(pack_path(out_dir, "gamepad_showcase.ntpack"));
    if (!ctx) {
        (void)fprintf(stderr, "Failed to start gamepad_showcase.ntpack\n");
        return 1;
    }

    nt_builder_set_header_dir(ctx, HEADER_DIR);
    nt_builder_set_cache_dir(ctx, cache_dir);
    nt_builder_set_threads_auto(ctx);

    nt_builder_add_shader(ctx, "assets/shaders/sprite.vert", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(ctx, "assets/shaders/sprite.frag", NT_BUILD_SHADER_FRAGMENT);
    nt_builder_add_shader(ctx, "assets/shaders/slug_text.vert", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(ctx, "assets/shaders/slug_text.frag", NT_BUILD_SHADER_FRAGMENT);

    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.shape = NT_ATLAS_SHAPE_RECT;
    atlas_opts.allowed_transforms = NT_ATLAS_TRANSFORMS_IDENTITY;
    atlas_opts.pixels_per_unit = 1.0F;
    atlas_opts.padding = 2;
    atlas_opts.margin = 2;
    atlas_opts.extrude = 1;
    atlas_opts.compress = (nt_basisu_encode_opts_t){0};
    atlas_opts.filter_min = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    atlas_opts.filter_mag = NT_TEXTURE_DEFAULT_FILTER_LINEAR;
    atlas_opts.wrap_u = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    atlas_opts.wrap_v = NT_TEXTURE_DEFAULT_WRAP_CLAMP_TO_EDGE;
    atlas_opts.mips = NT_TEX_MIPS_NONE;

    NtAtlasBuild *atlas = nt_atlas_begin(ctx, "gamepad_showcase_atlas", &atlas_opts);
    static const uint8_t white_pixel[4] = {255, 255, 255, 255};
    nt_atlas_sprite_opts_t white_opts = nt_atlas_sprite_opts_defaults();
    white_opts.name = "_white";
    nt_atlas_add_raw(atlas, white_pixel, 1, 1, &white_opts);

    char src_path[512];
    for (size_t i = 0; i < sizeof(k_glyphs) / sizeof(k_glyphs[0]); ++i) {
        (void)snprintf(src_path, sizeof(src_path), "%s/%s", KENNEY_DIR, k_glyphs[i].filename);
        nt_atlas_sprite_opts_t opts = nt_atlas_sprite_opts_defaults();
        opts.name = k_glyphs[i].region_name;
        nt_atlas_add(atlas, src_path, &opts);
    }
    (void)nt_atlas_commit(atlas);

    nt_builder_add_font(ctx, FONT_PATH,
                        &(nt_font_opts_t){
                            .charset = NT_CHARSET_ASCII,
                            .resource_name = "gamepad_showcase/mono",
                        });

    nt_build_result_t r = nt_builder_finish_pack(ctx);
    if (r != NT_BUILD_OK) {
        uint32_t err_count = 0;
        const nt_build_error_t *errs = nt_builder_get_errors(ctx, &err_count);
        for (uint32_t i = 0; i < err_count; ++i) {
            char msg[256];
            nt_build_error_format(&errs[i], msg, sizeof(msg));
            (void)fprintf(stderr, "  error: %s\n", msg);
        }
        (void)fprintf(stderr, "gamepad_showcase.ntpack failed: %d\n", r);
        nt_builder_free_pack(ctx);
        return 1;
    }
    nt_builder_free_pack(ctx);

    FILE *f = fopen(pack_path(out_dir, "gamepad_showcase.ntpack"), "rb");
    if (f) {
        (void)fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        (void)fclose(f);
        (void)printf("  gamepad_showcase.ntpack %8.1f KB\n", (double)sz / 1024.0);
    }

    nt_builder_write_record(out_dir);
    (void)printf("\n=== Done ===\n");
    return 0;
}
