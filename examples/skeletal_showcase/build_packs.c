/* Build the Skeletal showcase packs: the rig pack carries the UI atlas, font
 * and the three rigs (skeleton, skin binding, skinned mesh); the clips pack
 * carries every clip, so the showcase plays clips from one pack on a skeleton
 * mounted from another. The font is reused from ui_showcase and is distributed
 * under Apache 2.0. */

/* clang-format off */
#include "nt_builder.h"
/* clang-format on */

#include "showcase_limits.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#define MKDIR(path) mkdir(path, 0755)
#endif

#define HEADER_DIR "examples/skeletal_showcase/generated"
#define FONT_PATH "examples/ui_showcase/raw/font.ttf"
#define SAMPLE_FPS 24.0F

static char s_path[512];

static const char *pack_path(const char *dir, const char *name) {
    (void)snprintf(s_path, sizeof s_path, "%s/%s", dir, name);
    return s_path;
}

/* One clip of a character: the glTF animation name (NULL = the unnamed one),
 * the resource id it ships under, and optional root-motion / event opts. */
typedef struct {
    const char *animation;
    const char *resource_id;
    const nt_builder_clip_opts_t *opts;
} clip_desc_t;

typedef struct {
    const char *node_name; /* NULL selects the first node skinned by skin 0 */
    const char *resource_id;
} mesh_desc_t;

typedef struct {
    const char *glb_path;
    const char *skeleton_id;
    const char *binding_id;
    const mesh_desc_t *meshes;
    uint32_t mesh_count;
    const char *clothes_binding_id; /* optional second skin (skin 1) on the same rig */
    const mesh_desc_t *clothes_meshes;
    uint32_t clothes_mesh_count;
    const char *texture_id;
    bool has_normal; /* the scene API asserts on a layout stream the primitive lacks */
    float sample_fps;
    const clip_desc_t *clips;
    uint32_t clip_count;
    const clip_desc_t *extra_clips;
    uint32_t extra_clip_count;
} character_desc_t;

/* Packed weights are shared by the GPU shader and the CPU reference. */
static uint32_t skinned_layout(NtStreamLayout out[5], bool has_normal) {
    uint32_t n = 0;
    out[n++] = (NtStreamLayout){"POSITION", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_POSITION};
    if (has_normal) {
        out[n++] = (NtStreamLayout){"NORMAL", NT_STREAM_FLOAT32, 3, false, 0, NT_LOC_NORMAL};
    }
    out[n++] = (NtStreamLayout){"TEXCOORD_0", NT_STREAM_FLOAT32, 2, false, 0, NT_LOC_UV0};
    out[n++] = (NtStreamLayout){"JOINTS", NT_STREAM_UINT8, 4, false, 0, NT_LOC_JOINTS};
    out[n++] = (NtStreamLayout){"WEIGHTS", NT_STREAM_UINT8, 4, true, 0, NT_LOC_WEIGHTS};
    return n;
}

/* The node whose mesh this rig's skin deforms; its primitives are what the
 * export walks. */
static uint32_t skinned_node(const nt_glb_scene_t *scene, uint32_t skin_index, const char *name) {
    for (uint32_t i = 0; i < scene->node_count; i++) {
        const bool name_matches = name == NULL || (scene->nodes[i].name != NULL && strcmp(scene->nodes[i].name, name) == 0);
        if (scene->nodes[i].skin_index == skin_index && scene->nodes[i].mesh_index != UINT32_MAX && name_matches) {
            return i;
        }
    }
    NT_BUILD_ASSERT(0 && "skeletal_showcase: requested skinned node not found");
    return UINT32_MAX;
}

static void print_clip_report(const char *resource_id, const nt_builder_clip_report_t *report) {
    (void)printf("  clip %s: sample_count=%u duration=%.6f cpu_error_lin=%.6f (t=%.6f joint=%u) cpu_error_t=%.6f (t=%.6f joint=%u)\n", resource_id, report->sample_count, (double)report->duration,
                 (double)report->cpu_error_lin, report->worst_time_lin, report->worst_joint_lin, (double)report->cpu_error_t, report->worst_time_t, report->worst_joint_t);
}

/* The rig of skin 0 up to the scene root is imported once and feeds every
 * export of the character: skeleton, binding and primitive 0 of each selected
 * skinned mesh into rig_ctx, the clips into clip_ctx. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void add_character(NtBuilderContext *rig_ctx, NtBuilderContext *clip_ctx, NtBuilderContext *extra_clip_ctx, const character_desc_t *desc) {
    nt_glb_scene_t scene;
    const nt_build_result_t parsed = nt_builder_parse_glb_scene(&scene, desc->glb_path);
    NT_BUILD_ASSERT(parsed == NT_BUILD_OK && "skeletal_showcase: glb parse failed");
    nt_builder_rig_t rig;
    nt_builder_import_rig(&scene, 0, &rig);
    NT_BUILD_ASSERT(rig.skeleton.joint_count <= SKELETAL_SHOWCASE_MAX_JOINTS && "skeletal_showcase: rig exceeds the pose buffers of main.c");
    nt_builder_add_skeleton(rig_ctx, &rig.skeleton, desc->skeleton_id);
    NT_BUILD_ASSERT(rig.palette_count <= SKELETAL_SHOWCASE_MAX_PALETTE);
    nt_builder_add_scene_skin_binding(rig_ctx, &rig, desc->binding_id);

    NtStreamLayout layout[5];
    const uint32_t stream_count = skinned_layout(layout, desc->has_normal);
    const nt_mesh_opts_t mesh_opts = {.layout = layout, .stream_count = stream_count, .tangent_mode = NT_TANGENT_AUTO};
    NT_BUILD_ASSERT(desc->mesh_count > 0 && desc->meshes != NULL);
    uint32_t mesh = UINT32_MAX;
    for (uint32_t m = 0; m < desc->mesh_count; ++m) {
        const uint32_t node = skinned_node(&scene, rig.skin_index, desc->meshes[m].node_name);
        const uint32_t selected_mesh = scene.nodes[node].mesh_index;
        NT_BUILD_ASSERT(scene.meshes[selected_mesh].primitive_count == 1 && "skeletal_showcase: selected mesh must contain exactly one primitive");
        nt_builder_add_scene_skinned_mesh(rig_ctx, &rig, selected_mesh, 0, NT_BUILDER_SKIN_DROP_TOLERANCE, desc->meshes[m].resource_id, &mesh_opts);
        if (mesh == UINT32_MAX) {
            mesh = selected_mesh;
        } else {
            NT_BUILD_ASSERT(scene.meshes[selected_mesh].material_index == scene.meshes[mesh].material_index && "skeletal_showcase: character mesh parts must share one material");
        }
    }

    if (desc->clothes_binding_id != NULL) {
        NT_BUILD_ASSERT(desc->clothes_mesh_count > 0 && desc->clothes_meshes != NULL);
        nt_builder_rig_t clothes_rig;
        nt_builder_import_rig(&scene, 1, &clothes_rig);
        NT_BUILD_ASSERT(clothes_rig.skeleton.rig_compat_id.value == rig.skeleton.rig_compat_id.value && "skeletal_showcase: clothes skin must share the body rig_compat_id");
        NT_BUILD_ASSERT(clothes_rig.palette_count <= SKELETAL_SHOWCASE_MAX_PALETTE);
        nt_builder_add_scene_skin_binding(rig_ctx, &clothes_rig, desc->clothes_binding_id);
        for (uint32_t m = 0; m < desc->clothes_mesh_count; ++m) {
            const uint32_t node = skinned_node(&scene, clothes_rig.skin_index, desc->clothes_meshes[m].node_name);
            const uint32_t selected_mesh = scene.nodes[node].mesh_index;
            NT_BUILD_ASSERT(scene.meshes[selected_mesh].primitive_count == 1 && "skeletal_showcase: selected clothes mesh must contain exactly one primitive");
            nt_builder_add_scene_skinned_mesh(rig_ctx, &clothes_rig, selected_mesh, 0, NT_BUILDER_SKIN_DROP_TOLERANCE, desc->clothes_meshes[m].resource_id, &mesh_opts);
            NT_BUILD_ASSERT(scene.meshes[selected_mesh].material_index == scene.meshes[mesh].material_index && "skeletal_showcase: clothes mesh parts must share one material");
        }
        nt_builder_free_rig(&clothes_rig);
    }

    const uint32_t material = scene.meshes[mesh].material_index;
    NT_BUILD_ASSERT(material < scene.material_count);
    const nt_glb_material_t *surface = &scene.materials[material];
    NT_BUILD_ASSERT(surface->diffuse_index < scene.texture_count);
    for (uint32_t c = 0; c < 4; ++c) {
        NT_BUILD_ASSERT(surface->base_color[c] == 1.0F);
    }
    const nt_glb_texture_t *texture = &scene.textures[surface->diffuse_index];
    nt_tex_opts_t texture_opts = nt_tex_opts_defaults();
    texture_opts.compress = (nt_basisu_encode_opts_t){0};
    texture_opts.max_size = 256; /* deformation checks need no texel detail */
    nt_builder_add_texture_from_memory(rig_ctx, texture->data, texture->size, desc->texture_id, &texture_opts);

    for (uint32_t c = 0; c < desc->clip_count; c++) {
        nt_builder_clip_opts_t clip_opts = desc->clips[c].opts != NULL ? *desc->clips[c].opts : nt_builder_clip_opts_defaults();
        clip_opts.sample_fps = desc->sample_fps;
        nt_builder_clip_report_t report;
        nt_builder_add_scene_clip(clip_ctx, &scene, desc->clips[c].animation, &rig, desc->clips[c].resource_id, &clip_opts, &report);
        print_clip_report(desc->clips[c].resource_id, &report);
    }
    for (uint32_t c = 0; c < desc->extra_clip_count; c++) {
        NT_BUILD_ASSERT(extra_clip_ctx != NULL);
        nt_builder_clip_opts_t clip_opts = desc->extra_clips[c].opts != NULL ? *desc->extra_clips[c].opts : nt_builder_clip_opts_defaults();
        clip_opts.sample_fps = desc->sample_fps;
        nt_builder_clip_report_t report;
        nt_builder_add_scene_clip(extra_clip_ctx, &scene, desc->extra_clips[c].animation, &rig, desc->extra_clips[c].resource_id, &clip_opts, &report);
        print_clip_report(desc->extra_clips[c].resource_id, &report);
    }

    nt_builder_free_rig(&rig);
    nt_builder_free_glb_scene(&scene);
}

static const clip_desc_t k_fox_clips[] = {
    {"Survey", "skeletal_showcase/fox/survey.nanm", NULL},
    {"Walk", "skeletal_showcase/fox/walk.nanm", NULL},
    {"Run", "skeletal_showcase/fox/run.nanm", NULL},
};

static const clip_desc_t k_cesiumman_clips[] = {
    {NULL, "skeletal_showcase/cesiumman.nanm", NULL},
};

static const nt_builder_clip_event_t k_dodge_events[] = {
    {.time = 0.0F, .name = "seam"},
    {.time = 0.033F, .name = "launch"},
    {.time = 0.20F, .name = "apex"},
    {.time = 0.40F, .name = "land"},
};
static const nt_builder_clip_opts_t k_dodge_retained_opts = {
    .sample_fps = 30.0F,
    .q_bits = 12U,
    .root_extract = NT_BUILDER_ROOT_NONE,
    .events = k_dodge_events,
    .event_count = (uint32_t)(sizeof k_dodge_events / sizeof k_dodge_events[0]),
};
static const nt_builder_clip_opts_t k_dodge_extracted_opts = {
    .sample_fps = 30.0F,
    .q_bits = 12U,
    .root_extract = NT_BUILDER_ROOT_XZ,
    .events = k_dodge_events,
    .event_count = (uint32_t)(sizeof k_dodge_events / sizeof k_dodge_events[0]),
};
static const nt_builder_clip_event_t k_aim_events[] = {
    {.time = 0.0F, .name = "seam"},
    {.time = 0.40F, .name = "aim_turn"},
    {.time = 1.20F, .name = "aim_hold"},
};
static const nt_builder_clip_opts_t k_aim_yaw_opts = {
    .sample_fps = 30.0F,
    .q_bits = 12U,
    .root_extract = NT_BUILDER_ROOT_YAW,
    .events = k_aim_events,
    .event_count = (uint32_t)(sizeof k_aim_events / sizeof k_aim_events[0]),
};

static const clip_desc_t k_kaykit_clips[] = {
    {"Idle", "skeletal_showcase/kaykit/idle.nanm", NULL},
    {"Walking_A", "skeletal_showcase/kaykit/walk.nanm", NULL},
    {"Running_A", "skeletal_showcase/kaykit/run.nanm", NULL},
    {"Jump_Full_Short", "skeletal_showcase/kaykit/jump.nanm", NULL},
    {"Unarmed_Melee_Attack_Punch_A", "skeletal_showcase/kaykit/punch.nanm", NULL},
    {"Death_A", "skeletal_showcase/kaykit/death.nanm", NULL},
    {"Lie_StandUp", "skeletal_showcase/kaykit/stand_up.nanm", NULL},
    {"Dodge_Backward", "skeletal_showcase/kaykit/dodge_back_retained.nanm", &k_dodge_retained_opts},
    {"Dodge_Backward", "skeletal_showcase/kaykit/dodge_back_extracted.nanm", &k_dodge_extracted_opts},
    {"2H_Ranged_Aiming", "skeletal_showcase/kaykit/aim_yaw.nanm", &k_aim_yaw_opts},
};

/* Optional R6 clip mounted on demand during playback without rebuilding the character. */
static const clip_desc_t k_kaykit_extra_clips[] = {
    {"Cheer", "skeletal_showcase/kaykit/cheer.nanm", NULL},
};

static const mesh_desc_t k_fox_meshes[] = {{NULL, "skeletal_showcase/fox.mesh"}};
static const mesh_desc_t k_cesiumman_meshes[] = {{NULL, "skeletal_showcase/cesiumman.mesh"}};
static const mesh_desc_t k_kaykit_meshes[] = {
    {"Knight_ArmLeft", "skeletal_showcase/kaykit/arm_left.mesh"}, {"Knight_ArmRight", "skeletal_showcase/kaykit/arm_right.mesh"}, {"Knight_Body", "skeletal_showcase/kaykit/body.mesh"},
    {"Knight_Head", "skeletal_showcase/kaykit/head.mesh"},        {"Knight_LegLeft", "skeletal_showcase/kaykit/leg_left.mesh"},   {"Knight_LegRight", "skeletal_showcase/kaykit/leg_right.mesh"},
};
static const mesh_desc_t k_kaykit_clothes_meshes[] = {
    {"Knight_Helmet", "skeletal_showcase/kaykit/helmet.mesh"},
    {"Knight_Cape", "skeletal_showcase/kaykit/cape.mesh"},
};

static const character_desc_t k_fox = {
    .glb_path = "examples/skeletal_showcase/raw/Fox.glb",
    .skeleton_id = "skeletal_showcase/fox.nskl",
    .binding_id = "skeletal_showcase/fox.nskn",
    .meshes = k_fox_meshes,
    .mesh_count = (uint32_t)(sizeof k_fox_meshes / sizeof k_fox_meshes[0]),
    .texture_id = "skeletal_showcase/fox.texture",
    .has_normal = false,
    .sample_fps = SAMPLE_FPS,
    .clips = k_fox_clips,
    .clip_count = (uint32_t)(sizeof k_fox_clips / sizeof k_fox_clips[0]),
};

static const character_desc_t k_cesiumman = {
    .glb_path = "examples/skeletal_showcase/raw/CesiumMan.glb",
    .skeleton_id = "skeletal_showcase/cesiumman.nskl",
    .binding_id = "skeletal_showcase/cesiumman.nskn",
    .meshes = k_cesiumman_meshes,
    .mesh_count = (uint32_t)(sizeof k_cesiumman_meshes / sizeof k_cesiumman_meshes[0]),
    .texture_id = "skeletal_showcase/cesiumman.texture",
    .has_normal = true,
    .sample_fps = SAMPLE_FPS,
    .clips = k_cesiumman_clips,
    .clip_count = (uint32_t)(sizeof k_cesiumman_clips / sizeof k_cesiumman_clips[0]),
};

static const character_desc_t k_kaykit = {
    .glb_path = "examples/skeletal_showcase/raw/KayKit_Knight_Mixing.glb",
    .skeleton_id = "skeletal_showcase/kaykit.nskl",
    .binding_id = "skeletal_showcase/kaykit.nskn",
    .meshes = k_kaykit_meshes,
    .mesh_count = (uint32_t)(sizeof k_kaykit_meshes / sizeof k_kaykit_meshes[0]),
    .clothes_binding_id = "skeletal_showcase/kaykit_clothes.nskn",
    .clothes_meshes = k_kaykit_clothes_meshes,
    .clothes_mesh_count = (uint32_t)(sizeof k_kaykit_clothes_meshes / sizeof k_kaykit_clothes_meshes[0]),
    .texture_id = "skeletal_showcase/kaykit.texture",
    .has_normal = true,
    .sample_fps = 30.0F,
    .clips = k_kaykit_clips,
    .clip_count = (uint32_t)(sizeof k_kaykit_clips / sizeof k_kaykit_clips[0]),
    .extra_clips = k_kaykit_extra_clips,
    .extra_clip_count = (uint32_t)(sizeof k_kaykit_extra_clips / sizeof k_kaykit_extra_clips[0]),
};

static bool finish(NtBuilderContext *ctx, const char *name) {
    const nt_build_result_t result = nt_builder_finish_pack(ctx);
    nt_builder_free_pack(ctx);
    if (result != NT_BUILD_OK) {
        (void)fprintf(stderr, "%s failed: %d\n", name, result);
        return false;
    }
    return true;
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        (void)fprintf(stderr, "Usage: build_skeletal_showcase_packs <pack_dir>\n");
        return 1;
    }

    const char *out_dir = argv[1];
    if (nt_builder_up_to_date(out_dir)) {
        return 0;
    }
    (void)printf("=== Build Skeletal showcase packs -> %s ===\n\n", out_dir);
    (void)MKDIR(out_dir);
    (void)MKDIR(HEADER_DIR);

    char cache_dir[512];
    (void)snprintf(cache_dir, sizeof cache_dir, "%s/_cache", out_dir);
    (void)MKDIR(cache_dir);

    NtBuilderContext *rig_ctx = nt_builder_start_pack(pack_path(out_dir, "skeletal_showcase.ntpack"));
    if (rig_ctx == NULL) {
        (void)fprintf(stderr, "Failed to start skeletal_showcase.ntpack\n");
        return 1;
    }
    nt_builder_set_header_dir(rig_ctx, HEADER_DIR);
    nt_builder_set_cache_dir(rig_ctx, cache_dir);
    nt_builder_set_threads_auto(rig_ctx);

    /* No cache dir: the cache serves atlas and texture work only. */
    NtBuilderContext *clip_ctx = nt_builder_start_pack(pack_path(out_dir, "skeletal_showcase_clips.ntpack"));
    if (clip_ctx == NULL) {
        (void)fprintf(stderr, "Failed to start skeletal_showcase_clips.ntpack\n");
        nt_builder_free_pack(rig_ctx);
        return 1;
    }
    nt_builder_set_header_dir(clip_ctx, HEADER_DIR);

    NtBuilderContext *extra_clip_ctx = nt_builder_start_pack(pack_path(out_dir, "skeletal_showcase_extra_clips.ntpack"));
    if (extra_clip_ctx == NULL) {
        (void)fprintf(stderr, "Failed to start skeletal_showcase_extra_clips.ntpack\n");
        nt_builder_free_pack(clip_ctx);
        nt_builder_free_pack(rig_ctx);
        return 1;
    }
    nt_builder_set_header_dir(extra_clip_ctx, HEADER_DIR);

    nt_builder_add_shader(rig_ctx, "assets/shaders/sprite.vert", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(rig_ctx, "assets/shaders/sprite.frag", NT_BUILD_SHADER_FRAGMENT);
    nt_builder_add_shader(rig_ctx, "assets/shaders/slug_text.vert", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(rig_ctx, "assets/shaders/slug_text.frag", NT_BUILD_SHADER_FRAGMENT);

    nt_builder_add_shader(rig_ctx, "assets/shaders/skinned.vert", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(rig_ctx, "assets/shaders/mesh_inst.vert", NT_BUILD_SHADER_VERTEX);
    nt_builder_add_shader(rig_ctx, "assets/shaders/mesh_inst.frag", NT_BUILD_SHADER_FRAGMENT);
    nt_tex_opts_t solid_opts = nt_tex_opts_defaults();
    solid_opts.compress = (nt_basisu_encode_opts_t){0};
    static const uint8_t white_texture[4] = {255, 255, 255, 255};
    static const uint8_t tint_texture[4] = {110, 185, 255, 255};
    nt_builder_add_texture_raw(rig_ctx, white_texture, 1, 1, "skeletal_showcase/white.texture", &solid_opts);
    nt_builder_add_texture_raw(rig_ctx, tint_texture, 1, 1, "skeletal_showcase/tint.texture", &solid_opts);

    nt_atlas_opts_t atlas_opts = nt_atlas_opts_defaults();
    atlas_opts.shape = NT_ATLAS_SHAPE_RECT;
    atlas_opts.allowed_transforms = NT_ATLAS_TRANSFORMS_IDENTITY;
    atlas_opts.padding = 1;
    atlas_opts.margin = 1;
    atlas_opts.extrude = 1;
    atlas_opts.compress = (nt_basisu_encode_opts_t){0};
    NtAtlasBuild *atlas = nt_atlas_begin(rig_ctx, "skeletal_showcase_ui", &atlas_opts);
    static const uint8_t white[4] = {255, 255, 255, 255};
    nt_atlas_sprite_opts_t white_opts = nt_atlas_sprite_opts_defaults();
    white_opts.name = "_white";
    nt_atlas_add_raw(atlas, white, 1, 1, &white_opts);
    nt_atlas_sprite_opts_t art = nt_atlas_sprite_opts_defaults();
    art.name = "track";
    art.slice9_left = 8;
    art.slice9_right = 8;
    art.slice9_top = 8;
    art.slice9_bottom = 8;
    nt_atlas_add(atlas, "examples/ui_showcase/raw/bar_track.png", &art);
    art.name = "fill";
    nt_atlas_add(atlas, "examples/ui_showcase/raw/bar_fill_smooth.png", &art);
    art = nt_atlas_sprite_opts_defaults();
    art.name = "thumb";
    nt_atlas_add(atlas, "examples/ui_showcase/raw/bar_thumb.png", &art);
    /* Checkbox: box (off) + checkmark overlay. */
    art = nt_atlas_sprite_opts_defaults();
    art.name = "box_off";
    nt_atlas_add(atlas, "examples/ui_showcase/raw/box_off.png", &art);
    art = nt_atlas_sprite_opts_defaults();
    art.name = "checkmark";
    nt_atlas_add(atlas, "examples/ui_showcase/raw/checkmark.png", &art);
    (void)nt_atlas_commit(atlas);

    nt_builder_add_font(rig_ctx, FONT_PATH, &(nt_font_opts_t){.charset = NT_CHARSET_ASCII, .resource_name = "skeletal_showcase/font"});

    add_character(rig_ctx, clip_ctx, NULL, &k_fox);
    add_character(rig_ctx, clip_ctx, NULL, &k_cesiumman);
    add_character(rig_ctx, clip_ctx, extra_clip_ctx, &k_kaykit);

    if (!finish(rig_ctx, "skeletal_showcase.ntpack")) {
        nt_builder_free_pack(extra_clip_ctx);
        nt_builder_free_pack(clip_ctx);
        return 1;
    }
    if (!finish(clip_ctx, "skeletal_showcase_clips.ntpack")) {
        nt_builder_free_pack(extra_clip_ctx);
        return 1;
    }
    if (!finish(extra_clip_ctx, "skeletal_showcase_extra_clips.ntpack")) {
        return 1;
    }

    nt_builder_write_record(out_dir);
    (void)printf("\n=== Done ===\n");
    return 0;
}
