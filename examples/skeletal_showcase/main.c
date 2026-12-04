/* Skeletal poses and textured meshes through caller-owned tracks and palettes. */

// #region includes
#include "app/nt_app.h"
#include "atlas/nt_atlas.h"
#include "color/nt_color.h"
#include "core/nt_assert.h"
#include "core/nt_core.h"
#include "core/nt_platform.h"
#include "version/nt_version.h"
#ifdef NT_DEVAPI_ENABLED
#include "devapi/nt_devapi.h"
#include "devapi/nt_devapi_groups.h"
#ifdef NT_PLATFORM_WEB
#include "devapi/nt_devapi_web.h"
#else
#include "devapi/nt_devapi_net.h"
#endif
#endif
#include "drawable_comp/nt_drawable_comp.h"
#include "entity/nt_entity.h"
#include "font/nt_font.h"
#ifndef NT_PLATFORM_WEB
#include "fs/nt_fs.h"
#endif
#include "graphics/nt_gfx.h"
#include "hash/nt_hash.h"
#include "http/nt_http.h"
#include "input/nt_input.h"
#include "log/nt_log.h"
#include "material/nt_material.h"
#include "material/nt_program_ref.h"
#include "material_comp/nt_material_comp.h"
#include "math/nt_math.h"
#include "memory/nt_mem_scratch.h"
#include "mesh_comp/nt_mesh_comp.h"
#include "meshwire/nt_meshwire.h"
#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_vertex_locations.h"
#include "render/nt_render_defs.h"
#include "renderers/nt_mesh_renderer.h"
#include "renderers/nt_shape_renderer.h"
#include "renderers/nt_skinned_mesh_renderer.h"
#include "renderers/nt_sprite_renderer.h"
#include "renderers/nt_text_renderer.h"
#include "resource/nt_resource.h"
#include "skeletal/nt_skeletal.h"
#include "skeletal/nt_skeletal_assets.h"
#include "skeletal/nt_skeletal_bank.h"
#include "skeletal/nt_skeletal_gpu.h"
#include "skin_comp/nt_skin_comp.h"
#include "time/nt_time.h"
#include "transform_comp/nt_transform_comp.h"
#include "ui/nt_ui.h"
#include "ui/nt_ui_button.h"
#include "ui/nt_ui_checkbox.h"
#include "ui/nt_ui_dropdown.h"
#include "ui/nt_ui_inspector.h"
#include "ui/nt_ui_label.h"
#include "ui/nt_ui_scale.h"
#include "ui/nt_ui_scroll.h"
#include "ui/nt_ui_slider.h"
#include "ui/nt_ui_tabbar.h"
#include "window/nt_window.h"

#include "../shared/nt_example_frames.h"
#include "clay.h"
#include "skeletal_showcase.h"
#include "skeletal_showcase_clips.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "showcase_limits.h"

#ifdef NT_PLATFORM_WEB
#include "platform/web/nt_platform_web.h"
#endif

/* Frame storage budget of the UI sprite and text geometry; the first scene peaks at about 80 KB / 10 KB with the skinned instances. */
#define SKELETAL_SHOWCASE_UI_VERTEX_BYTES (128U * 1024U)
#define SKELETAL_SHOWCASE_UI_INDEX_BYTES (32U * 1024U)
/* Debug shapes of both stage views: ground grid, bones, joint spheres and axes. */
#define SKELETAL_SHOWCASE_SHAPE_VERTEX_BYTES (64U * 1024U)
// #endregion

// #region constants and state
#define HUMANOID_JOINT_COUNT 21U
#define UI_ARENA_SIZE ((size_t)2 * 1024 * 1024)
#define SCRATCH_ARENA_SIZE ((size_t)128 * 1024)
_Alignas(max_align_t) static uint8_t s_scratch_mem[SCRATCH_ARENA_SIZE];
#define STAGE_ID "skeletal_showcase/stage"
/* Camera numbers are authored for the humanoid; s_fit_scale rescales them per rig. */
#define CAMERA_MIN 3.5F
#define CAMERA_MAX 18.0F
#define CAMERA_NEAR 0.05F
#define CAMERA_FAR 50.0F
#define CAMERA_PITCH_LIMIT 1.25F
#define MIX_TRACK_COUNT 4U
#define MIX_CLIP_COUNT 7U
#define MIX_MESH_COUNT 6U
#define KNIGHT_CLOTHES_MESH_COUNT 2U
#define KNIGHT_MESH_COUNT (MIX_MESH_COUNT + KNIGHT_CLOTHES_MESH_COUNT)
#define MIX_CHARACTER_COUNT 4U
#define MIX_ENTITY_COUNT (MIX_MESH_COUNT * MIX_CHARACTER_COUNT)
#define BAKED_CROWD_MAX_NPCS 256U
#define BAKED_CROWD_DEFAULT_NPCS 36
#define BAKED_CROWD_ENTITY_COUNT (BAKED_CROWD_MAX_NPCS * KNIGHT_MESH_COUNT)
#define KNIGHT_FP16_TOLERANCE 0.005F
#define STRESS_MAX_CHARS 2048U
#define STRESS_MAX_PASSES 3U
#define STRESS_TILE 32U
#define SHOWCASE_GPU_HEIGHT 256U /* 2048 / (3*41) = 16 palettes/row -> 4096 palettes (2048 2-binding chars) */
#define SHOWCASE_ENTITY_COUNT (SKELETAL_SHOWCASE_MAX_INSTANCES + KNIGHT_MESH_COUNT + MIX_ENTITY_COUNT + BAKED_CROWD_ENTITY_COUNT)

static const float s_mix_positions[MIX_CHARACTER_COUNT][3] = {{0.0F, 0.0F, 0.0F}, {-2.2F, 0.0F, 0.0F}, {2.2F, 0.0F, 0.0F}, {0.0F, 0.0F, 2.2F}};

typedef enum {
    RIG_HUMANOID = 0,
    RIG_FOX,
    RIG_CESIUMMAN,
    RIG_KNIGHT,
    RIG_COUNT,
} rig_source_t;

static const char *const s_rig_names[RIG_COUNT] = {"Humanoid", "Fox", "CesiumMan", "Knight"};
/* The rig a clip plays on comes from its view's rig_compat_id, not from the label. */
#define KNIGHT_CLIP_FIRST 4U
static const struct {
    const char *name;
    nt_hash64_t id;
} s_clips[] = {
    {"Fox Survey", ASSET_CLIP_SKELETAL_SHOWCASE_FOX_SURVEY_NANM},
    {"Fox Walk", ASSET_CLIP_SKELETAL_SHOWCASE_FOX_WALK_NANM},
    {"Fox Run", ASSET_CLIP_SKELETAL_SHOWCASE_FOX_RUN_NANM},
    {"CesiumMan", ASSET_CLIP_SKELETAL_SHOWCASE_CESIUMMAN_NANM},
    /* Knight clips in mixing_clip_t order starting at KNIGHT_CLIP_FIRST. */
    {"Knight Idle", ASSET_CLIP_SKELETAL_SHOWCASE_KAYKIT_IDLE_NANM},
    {"Knight Walk", ASSET_CLIP_SKELETAL_SHOWCASE_KAYKIT_WALK_NANM},
    {"Knight Run", ASSET_CLIP_SKELETAL_SHOWCASE_KAYKIT_RUN_NANM},
    {"Knight Jump", ASSET_CLIP_SKELETAL_SHOWCASE_KAYKIT_JUMP_NANM},
    {"Knight Punch", ASSET_CLIP_SKELETAL_SHOWCASE_KAYKIT_PUNCH_NANM},
    {"Knight Death", ASSET_CLIP_SKELETAL_SHOWCASE_KAYKIT_DEATH_NANM},
    {"Knight Stand up", ASSET_CLIP_SKELETAL_SHOWCASE_KAYKIT_STAND_UP_NANM},
    {"Humanoid motion", {0}}, /* id 0: the code-authored s_humanoid_clip */
};
#define CLIP_COUNT ((int)(sizeof s_clips / sizeof s_clips[0]))
_Static_assert(KNIGHT_CLIP_FIRST + MIX_CLIP_COUNT < (uint32_t)CLIP_COUNT, "s_clips Knight block must cover MIX_CLIP_COUNT");
/* 3 skeletons + 4 skin bindings (incl. kaykit_clothes) + all non-procedural clips. */
#define SKELETAL_ASSET_COUNT ((uint32_t)(3U + 4U + (CLIP_COUNT - 1)))

static const char *const s_joint_names[HUMANOID_JOINT_COUNT] = {
    "pelvis",        "spine",      "chest",      "neck",      "head",      "left_clavicle", "left_upper_arm", "left_forearm", "left_hand",  "right_clavicle", "right_upper_arm",
    "right_forearm", "right_hand", "left_thigh", "left_shin", "left_foot", "left_toe",      "right_thigh",    "right_shin",   "right_foot", "right_toe",
};

static const uint16_t s_parent[HUMANOID_JOINT_COUNT] = {
    NT_SKELETAL_NO_PARENT, 0, 1, 2, 3, 2, 5, 6, 7, 2, 9, 10, 11, 0, 13, 14, 15, 0, 17, 18, 19,
};

static const uint16_t s_subtree_end[HUMANOID_JOINT_COUNT] = {
    HUMANOID_JOINT_COUNT, 13, 13, 5, 5, 9, 9, 9, 9, 13, 13, 13, 13, 17, 17, 17, 17, 21, 21, 21, 21,
};

/* Identity rest quaternions keep this rest pose easy to inspect. Offsets use
 * q_local = q_offset * q_rest, with XYZ Euler input composed Z*Y*X. */
static const nt_skeletal_trs_t s_rest[HUMANOID_JOINT_COUNT] = {
    {{0.0F, 2.20F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},   {{0.0F, 0.45F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.0F, 0.45F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},   {{0.0F, 0.35F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.0F, 0.30F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},   {{-0.22F, 0.18F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{-0.70F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},  {{-0.72F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{-0.55F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},  {{0.22F, 0.18F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.70F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},   {{0.72F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.55F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},   {{-0.32F, -0.75F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.0F, -0.90F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},  {{0.0F, -0.40F, 0.18F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.0F, -0.15F, 0.30F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}}, {{0.32F, -0.75F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.0F, -0.90F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},  {{0.0F, -0.40F, 0.18F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
    {{0.0F, -0.15F, 0.30F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
};

typedef struct {
    const nt_skeletal_skeleton_t *view; /* active rig; NULL while an imported skeleton is not ready */
    rig_source_t rig_source;
    nt_skeletal_trs_t local[SKELETAL_SHOWCASE_MAX_JOINTS];
    nt_skeletal_mat34_t model[SKELETAL_SHOWCASE_MAX_JOINTS];
    float angles[SKELETAL_SHOWCASE_MAX_JOINTS][3];
    int selected_joint;
    bool show_axes;
} skeletal_pose_scene_state_t;

typedef struct {
    rig_source_t rig;
    const nt_skeletal_skeleton_t *skel; /* NULL while the imported skeleton is not ready */
    int clip;                           /* index into s_clip_resource, -1 = none */
    const nt_skeletal_clip_t *clip_view;
    nt_skeletal_track_t track; /* OCCUPIED while a clip is selected */
    float speed_mag;
    bool reverse;
    bool paused;
    bool loop;
    nt_skeletal_trs_t local[SKELETAL_SHOWCASE_MAX_JOINTS];
    nt_skeletal_mat34_t model[SKELETAL_SHOWCASE_MAX_JOINTS];
} character_player_t;

typedef struct {
    character_player_t player;
} skinned_scene_state_t;

typedef enum {
    MIX_MODE_CROSSFADE = 0,
    MIX_MODE_BLEND_SPACE,
    MIX_MODE_PARTIAL_BODY,
    MIX_MODE_OVERRIDE,
    MIX_MODE_INTERRUPTION,
    MIX_MODE_COUNT,
} mixing_mode_t;

typedef enum {
    MIX_CLIP_IDLE = 0,
    MIX_CLIP_WALK,
    MIX_CLIP_RUN,
    MIX_CLIP_JUMP,
    MIX_CLIP_PUNCH,
    MIX_CLIP_DEATH,
    MIX_CLIP_STAND_UP,
} mixing_clip_t;

typedef struct {
    nt_skeletal_track_t track;
    mixing_clip_t clip;
    float gain;
} mixing_slot_t;

typedef struct {
    const nt_skeletal_skeleton_t *skel;
    const nt_skin_binding_t *skin;
    const nt_skeletal_clip_t *clips[MIX_CLIP_COUNT];
    mixing_slot_t slots[MIX_TRACK_COUNT];
    nt_skeletal_trs_t final_pose[SKELETAL_SHOWCASE_MAX_JOINTS];
    nt_skeletal_trs_t snapshot[SKELETAL_SHOWCASE_MAX_JOINTS];
    nt_skeletal_mat34_t *draw_model[MIX_CHARACTER_COUNT];
    float upper[SKELETAL_SHOWCASE_MAX_JOINTS];
    float lower[SKELETAL_SHOWCASE_MAX_JOINTS];
    float weighted[SKELETAL_SHOWCASE_MAX_JOINTS];
    float blend;
    float base_gain_scale;
    float transition_duration;
    float transition_elapsed;
    float phase;
    float repeat_elapsed;
    float root_radius;
    uint32_t handoff_count;
    uint32_t draw_count;
    int pending_target;
    mixing_clip_t interruption_target;
    mixing_mode_t mode;
    bool paused;
    bool show_sources;
    bool three_cycles;
    bool strict_partial;
    bool using_snapshot;
    bool repeating;
} mixing_scene_state_t;

static skeletal_pose_scene_state_t s_skeleton_scene;
static skinned_scene_state_t s_skinned_scene;
static mixing_scene_state_t s_mixing_scene;
static bool s_cpu_reference;
static bool s_show_bones;
static nt_entity_t s_mesh_entities[KNIGHT_MESH_COUNT];
static nt_entity_t s_mix_entities[MIX_CHARACTER_COUNT][MIX_MESH_COUNT];
static nt_entity_t s_order_entities[SKELETAL_SHOWCASE_MAX_INSTANCES];
static nt_skeletal_track_t s_order_tracks[SKELETAL_SHOWCASE_MAX_INSTANCES];
static int s_order_count = 17;
static int s_order_mode;
static bool s_order_shared;
static bool s_order_two_passes;
static bool s_order_paused;
static const char *const s_order_names[] = {"Grouped", "Alternating meshes", "Alternating materials"};
static struct {
    uint32_t draws[2], expected[2], instances[2];
    uint32_t passes, palettes;
} s_order_stats;
static nt_resource_t s_mesh_resource[RIG_COUNT];
static nt_resource_t s_skin_resource[RIG_COUNT];
static nt_resource_t s_texture_resource[RIG_COUNT + 1];
static nt_material_t s_skin_material[RIG_COUNT + 1];
static nt_material_t s_static_material[RIG_COUNT + 1];
static nt_program_ref_t s_skin_program;
static nt_program_ref_t s_static_program;
static nt_resource_t s_knight_clothes_skin_resource;
static nt_resource_t s_mix_mesh_resource[MIX_MESH_COUNT];
static nt_resource_t s_knight_clothes_mesh_resource[KNIGHT_CLOTHES_MESH_COUNT];

typedef enum {
    STRESS_MODE_CPU = 0,
    STRESS_MODE_BAKED_FP32,
    STRESS_MODE_BAKED_FP16,
    STRESS_MODE_COUNT,
} stress_mode_t;

typedef enum {
    STRESS_LOD_OFF = 0,
    STRESS_LOD_MIXED,
    STRESS_LOD_ALL,
    STRESS_LOD_COUNT,
} stress_lod_t;

static const char *const s_stress_mode_names[STRESS_MODE_COUNT] = {"CPU", "Baked FP32", "Baked FP16"};
static const char *const s_stress_mode_cli[STRESS_MODE_COUNT] = {"cpu", "baked-fp32", "baked-fp16"};
static const char *const s_stress_lod_names[STRESS_LOD_COUNT] = {"Off (24-fetch)", "Far half (mixed)", "All (12-fetch)"};
static const char *const s_stress_lod_cli[STRESS_LOD_COUNT] = {"off", "mixed", "all"};

typedef struct {
    nt_skeletal_track_t tracks[STRESS_MAX_CHARS];
    const nt_skeletal_skeleton_t *skel;
    const nt_skin_binding_t *body_skin;
    const nt_skin_binding_t *clothes_skin;
    const nt_skeletal_clip_t *clip;
    const nt_skeletal_clip_t *clips[MIX_CLIP_COUNT];
    nt_skeletal_bank_t body_bank;
    nt_skeletal_bank_t clothes_bank;
    nt_skeletal_bank_clip_t body_bank_clips[MIX_CLIP_COUNT];
    nt_skeletal_bank_clip_t clothes_bank_clips[MIX_CLIP_COUNT];
    nt_texture_format_t baked_format;
    double bank_bake_ms;
    int init_count;
    int init_passes;
    bool init_culling;
    bool init_viewport_small;
    stress_mode_t init_mode;
    stress_lod_t init_lod;
    int count;
    int passes;
    bool culling;
    bool paused;
    bool viewport_small;
    stress_mode_t mode;
    stress_lod_t lod;
    uint32_t visible;
    uint32_t culled;
    uint32_t palettes;
    uint32_t palette_entries;
    uint32_t palette_upload_bytes;
    uint32_t instance_upload_bytes;
    uint32_t single_fetch_count;
    uint32_t dual_fetch_count;
    float occupancy_pct;
    uint32_t draws;
    uint32_t instances;
    double sample_ms;
    double fk_ms;
    double palette_ms;
    double flush_ms;
    double lookup_pack_ms;
    double frame_ms;
    double gpu_ms;
    /* Accumulators for --frames summary */
    uint32_t meas_frames;
    uint32_t vis_frames;
    double sum_sample_ns_j;
    double sum_fk_ns_j;
    double sum_pal_ns_e;
    double sum_flush_ms;
    double sum_lookup_pack_ns_c;
    double sum_gpu_ms;
    uint32_t gpu_samples;
} stress_scene_state_t;

typedef enum {
    CROWD_PLAY_BAKED = 0,
    CROWD_PLAY_CPU,
    CROWD_PLAY_MIXED,
    CROWD_PLAY_COUNT,
} crowd_play_mode_t;

static const char *const s_crowd_play_names[CROWD_PLAY_COUNT] = {"Baked", "CPU", "Mixed 50/50"};

typedef struct {
    /* Separate SoA track array so nt_skeletal_tracks_advance runs in one call. */
    nt_skeletal_track_t tracks[BAKED_CROWD_MAX_NPCS];
    uint8_t clip_slot[BAKED_CROWD_MAX_NPCS];
    bool is_cpu[BAKED_CROWD_MAX_NPCS];
    const nt_skeletal_skeleton_t *skel;
    const nt_skin_binding_t *body_skin;
    const nt_skin_binding_t *clothes_skin;
    const nt_skeletal_clip_t *clips[MIX_CLIP_COUNT];
    nt_skeletal_bank_t body_bank;
    nt_skeletal_bank_t clothes_bank;
    nt_skeletal_bank_clip_t body_clips[MIX_CLIP_COUNT];
    nt_skeletal_bank_clip_t clothes_clips[MIX_CLIP_COUNT];
    nt_texture_format_t format;
    nt_texture_format_t baked_format;
    uint32_t bake_count;
    double bank_bake_ms;
    int count;
    crowd_play_mode_t play_mode;
    bool paused;
    bool culling;
    bool npc0_cpu;
    /* Live frame telemetry */
    uint32_t visible;
    uint32_t culled;
    uint32_t baked_vis;
    uint32_t cpu_vis;
    uint32_t draws;
    uint32_t expected_draws;
    uint32_t instances;
    uint32_t palette_upload_bytes;
    uint32_t instance_upload_bytes;
    double prep_ms;
    bool ready;
} baked_crowd_scene_state_t;

static stress_scene_state_t s_stress_scene = {.init_count = 100, .init_passes = 1, .init_culling = true, .init_mode = STRESS_MODE_CPU, .init_lod = STRESS_LOD_OFF};
static baked_crowd_scene_state_t s_baked_crowd;
static nt_entity_t s_baked_crowd_entities[BAKED_CROWD_MAX_NPCS][KNIGHT_MESH_COUNT];
static nt_render_item_t s_baked_crowd_items[BAKED_CROWD_MAX_NPCS * KNIGHT_MESH_COUNT];
static uint32_t s_stress_vis_idx[STRESS_MAX_CHARS];
static nt_skeletal_gpu_t s_skeletal_gpu;
static nt_instance_layout_t s_stress_layout;
static nt_skeletal_trs_t s_stress_local[STRESS_TILE][SKELETAL_SHOWCASE_MAX_JOINTS];
static nt_skeletal_mat34_t s_stress_model[STRESS_TILE][SKELETAL_SHOWCASE_MAX_JOINTS];

typedef struct {
    uint8_t *data;   /* owned interleaved vertices and indices */
    uint8_t *output; /* last CPU-deformed vertices, retained through context loss */
    nt_mesh_desc_t mesh;
    NtStreamDesc streams[NT_MESH_MAX_STREAMS];
    uint32_t size;
    uint32_t stride;
    uint32_t position;
    uint32_t joints;
    uint32_t weights;
    nt_mesh_t reference;
    nt_skeletal_mat34_t pose[SKELETAL_SHOWCASE_MAX_JOINTS]; /* model pose of the last deformation */
} cpu_mesh_t;
#define CPU_CLOTHES RIG_COUNT
#define CPU_ORDER_CLOTHES (RIG_COUNT + 1)
#define CPU_KNIGHT_BASE (RIG_COUNT + 2)
#define CPU_SOURCE_COUNT (CPU_KNIGHT_BASE + KNIGHT_MESH_COUNT)
static cpu_mesh_t s_cpu_mesh[CPU_SOURCE_COUNT];
static nt_mesh_t s_procedural_mesh[3];
static nt_skin_binding_t s_humanoid_skin[2];
static uint16_t s_humanoid_remap[HUMANOID_JOINT_COUNT];
static nt_skeletal_mat34_t s_humanoid_inverse[2][HUMANOID_JOINT_COUNT];
static nt_skeletal_clip_t s_humanoid_clip;
static const uint16_t s_motion_joints[6] = {2, 4, 6, 10, 13, 17};
static float s_motion_blocks[49][6][4];
static bool s_independent_clothes;
static bool s_explode_knight;
static nt_skeletal_mat34_t s_clothes_model[SKELETAL_SHOWCASE_MAX_JOINTS];
static nt_skeletal_skeleton_t s_humanoid; /* the code-defined rig over the static arrays above */
static uint32_t s_humanoid_joint_ids[HUMANOID_JOINT_COUNT];
static nt_resource_t s_rig_resource[RIG_COUNT]; /* RIG_HUMANOID stays NT_RESOURCE_INVALID */
static nt_resource_t s_clip_resource[CLIP_COUNT];
static float s_humanoid_extent;
static bool s_shell_stage_drag;
static bool s_shell_stage_pan;
static nt_ui_bbox_t s_stage_bbox;
static float s_camera_yaw;
static float s_camera_pitch;
static float s_camera_distance;
static float s_camera_target[3];
static float s_fit_center[3];
static float s_fit_scale = 1.0F; /* rig extent / humanoid extent: scales the camera and the stage primitives */
static bool s_fit_pending;       /* the active scene refits the camera to its rig on its next update */
static bool s_show_controls = true;
static int s_active_scene = -1;
static bool s_skip_scene_interaction_this_frame;

static nt_ui_context_t *s_ui;
static NT_UI_DECLARE_ARENA(s_ui_arena, UI_ARENA_SIZE);
static nt_frame_uniforms_t s_frame_uniforms; /* filled each frame; stage parts set its camera */
static nt_resource_t s_atlas;
static nt_font_t s_font;
static nt_material_t s_sprite_material;
static nt_material_t s_text_material;
static nt_program_ref_t s_sprite_program;
static nt_program_ref_t s_text_program;
static bool s_atlas_bound;
static bool s_font_bound;
static uint32_t s_white_region;
static nt_ui_button_style_t s_button_style;
static nt_ui_slider_style_t s_slider_style;
static nt_ui_checkbox_style_t s_checkbox_style;
static nt_ui_scroll_style_t s_joint_scroll_style;
static nt_ui_dropdown_style_t s_joint_combo_style;
static nt_ui_dropdown_style_t s_scene_combo_style;
static nt_ui_scale_t s_ui_scale;
static float s_camera_fit_width;
static float s_camera_fit_height;

typedef struct {
    const char *title;
    const char *description;
    const char *source;
    void (*reset)(void);
    void (*update)(void);
    void (*declare_controls)(void);
    void (*prepare)(void); /* before the first pass: palettes, CPU work, item lists; NULL when nothing to do */
    void (*draw)(void);    /* inside the pass: recorded draws only */
} skeletal_scene_desc_t;

static void cancel_scene_input(void);
static void skeleton_draw(void);
static void reset_scene(void);
static void skeleton_update(void);
static void declare_properties(void);

static void skinned_reset(void);
static void skinned_update(void);
static void skinned_declare_controls(void);
static void skinned_prepare(void);
static void skinned_draw(void);
static void ordering_reset(void);
static void ordering_update(void);
static void ordering_declare_controls(void);
static void ordering_prepare(void);
static void ordering_draw(void);
static void mixing_reset(void);
static void mixing_update(void);
static void mixing_declare_controls(void);
static void mixing_prepare(void);
static void mixing_draw(void);
static void baked_crowd_reset(void);
static void baked_crowd_update(void);
static void baked_crowd_declare_controls(void);
static void baked_crowd_prepare(void);
static void baked_crowd_draw(void);
static void stress_reset(void);
static void stress_update(void);
static void stress_declare_controls(void);
static void stress_prepare(void);
static void stress_draw(void);

static const skeletal_scene_desc_t s_scene_registry[] = {
    {
        .title = "Skeleton & Pose",
        .description = "Pose a code-defined humanoid or an imported Khronos rig with forward kinematics.",
        .source = "Source: examples/skeletal_showcase/main.c",
        .reset = reset_scene,
        .update = skeleton_update,
        .declare_controls = declare_properties,
        .draw = skeleton_draw,
    },
    {
        .title = "Skinned Meshes",
        .description = "Play textured meshes or compare GPU and CPU deformation at the same pose.",
        .source = "Source: examples/skeletal_showcase/main.c",
        .reset = skinned_reset,
        .update = skinned_update,
        .declare_controls = skinned_declare_controls,
        .prepare = skinned_prepare,
        .draw = skinned_draw,
    },
    {
        .title = "Order & Instancing",
        .description = "Adjacent items batch together; palettes upload once before both views.",
        .source = "Source: examples/skeletal_showcase/main.c",
        .reset = ordering_reset,
        .update = ordering_update,
        .declare_controls = ordering_declare_controls,
        .prepare = ordering_prepare,
        .draw = ordering_draw,
    },
    {
        .title = "Mixing & Crossfades",
        .description = "Compose caller-owned tracks into crossfades, blend spaces, partial poses, overrides, and interruption-safe transitions.",
        .source = "Source: examples/skeletal_showcase/main.c",
        .reset = mixing_reset,
        .update = mixing_update,
        .declare_controls = mixing_declare_controls,
        .prepare = mixing_prepare,
        .draw = mixing_draw,
    },
    {
        .title = "Baked Crowd",
        .description = "Runtime-baked Knight crowd through skin_comp + draw_list: 1 bank per binding (7 clips), RGBA16F/RGBA32F rebake, and live Baked/CPU switching.",
        .source = "Source: examples/skeletal_showcase/main.c",
        .reset = baked_crowd_reset,
        .update = baked_crowd_update,
        .declare_controls = baked_crowd_declare_controls,
        .prepare = baked_crowd_prepare,
        .draw = baked_crowd_draw,
    },
    {
        .title = "Stress",
        .description = "CPU vs runtime-baked crowd of two-binding Knights via direct draw_skinned, multi-pass reuse, nearest LOD, and stage metrics.",
        .source = "Source: examples/skeletal_showcase/main.c",
        .reset = stress_reset,
        .update = stress_update,
        .declare_controls = stress_declare_controls,
        .prepare = stress_prepare,
        .draw = stress_draw,
    },
};
#define SKELETAL_SCENE_COUNT ((int)(sizeof s_scene_registry / sizeof s_scene_registry[0]))
static void switch_scene(int next_scene);
static void reset_active_scene(void);
// #endregion

// #region pose and camera
static void make_offset_quat(const float angles[3], float out[4]) {
    versor qx;
    versor qy;
    versor qz;
    versor tmp;
    vec3 axis_x = {1.0F, 0.0F, 0.0F};
    vec3 axis_y = {0.0F, 1.0F, 0.0F};
    vec3 axis_z = {0.0F, 0.0F, 1.0F};
    glm_quatv(qx, angles[0], axis_x);
    glm_quatv(qy, angles[1], axis_y);
    glm_quatv(qz, angles[2], axis_z);
    glm_quat_mul(qz, qy, tmp);
    glm_quat_mul(tmp, qx, out);
}

static void reset_camera(void) {
    s_camera_yaw = 0.0F;
    s_camera_pitch = 0.10F;
    s_camera_distance = 6.5F * s_fit_scale;
    memcpy(s_camera_target, s_fit_center, sizeof s_camera_target);
    s_camera_fit_width = 0.0F;
    s_camera_fit_height = 0.0F;
}

/* The scene reports what the stage shows; the shell keeps owning the camera. */
static void set_camera_fit(const float center[3], float scale) {
    memcpy(s_fit_center, center, sizeof s_fit_center);
    s_fit_scale = scale;
    reset_camera();
}

/* Borrowed view of a rig: the pointer may change on reload, so views are
 * refetched once per frame after resource_step. NULL means the imported skeleton is not ready. */
static const nt_skeletal_skeleton_t *rig_view(rig_source_t rig) {
    const nt_skeletal_skeleton_t *view = NULL;
    if (rig == RIG_HUMANOID) {
        view = &s_humanoid;
    } else if (nt_resource_is_ready(s_rig_resource[rig])) {
        view = nt_skeletal_assets_skeleton(s_rig_resource[rig]);
    }
    if (view != NULL) {
        NT_ASSERT(view->joint_count <= SKELETAL_SHOWCASE_MAX_JOINTS && "skeletal_showcase: rig exceeds SKELETAL_SHOWCASE_MAX_JOINTS");
    }
    return view;
}

static void apply_pose(void) {
    const nt_skeletal_skeleton_t *skel = s_skeleton_scene.view;
    for (uint32_t j = 0; j < skel->joint_count; ++j) {
        s_skeleton_scene.local[j] = skel->rest[j];
        versor offset;
        make_offset_quat(s_skeleton_scene.angles[j], offset);
        versor rest_q;
        memcpy(rest_q, skel->rest[j].q, sizeof rest_q);
        glm_quat_mul(offset, rest_q, s_skeleton_scene.local[j].q);
        glm_quat_normalize(s_skeleton_scene.local[j].q);
    }
    nt_skeletal_fk(skel, s_skeleton_scene.local, s_skeleton_scene.model, 0, skel->joint_count);
}

/* Centroid and extent (max joint distance from the centroid) of model[]. */
static float rig_extent(const nt_skeletal_mat34_t *model, uint16_t joint_count, float center[3]) {
    center[0] = 0.0F;
    center[1] = 0.0F;
    center[2] = 0.0F;
    for (uint32_t j = 0; j < joint_count; ++j) {
        for (int k = 0; k < 3; ++k) {
            center[k] += model[j].r[k][3];
        }
    }
    for (int k = 0; k < 3; ++k) {
        center[k] /= (float)joint_count;
    }
    float extent = 0.0F;
    for (uint32_t j = 0; j < joint_count; ++j) {
        const float d[3] = {model[j].r[0][3] - center[0], model[j].r[1][3] - center[1], model[j].r[2][3] - center[2]};
        const float dist = sqrtf((d[0] * d[0]) + (d[1] * d[1]) + (d[2] * d[2]));
        extent = dist > extent ? dist : extent;
    }
    return extent;
}

/* Frames a rig from its rest pose, scaled against the humanoid reference. */
static void fit_rig(const char *name, const nt_skeletal_skeleton_t *skel) {
    nt_skeletal_mat34_t model[SKELETAL_SHOWCASE_MAX_JOINTS];
    nt_skeletal_fk(skel, skel->rest, model, 0, skel->joint_count);
    float center[3];
    const float extent = rig_extent(model, skel->joint_count, center);
    NT_ASSERT(extent > 0.0F && "skeletal_showcase: rig joints all rest at one point");
    const float scale = extent / s_humanoid_extent;
    nt_log_info("skeletal_showcase: rig %s joints=%u centroid=(%.3f, %.3f, %.3f) extent=%.3f scale=%.3f", name, (unsigned)skel->joint_count, (double)center[0], (double)center[1], (double)center[2],
                (double)extent, (double)scale);
    set_camera_fit(center, scale);
}

static void init_humanoid(void) {
    s_humanoid.parent = s_parent;
    s_humanoid.subtree_end = s_subtree_end;
    s_humanoid.joint_id = s_humanoid_joint_ids;
    s_humanoid.rest = s_rest;
    s_humanoid.joint_count = HUMANOID_JOINT_COUNT;
    uint8_t rig_scratch[NT_SKELETAL_RIG_ID_BYTES(HUMANOID_JOINT_COUNT)];
    for (uint32_t j = 0; j < HUMANOID_JOINT_COUNT; ++j) {
        s_humanoid_joint_ids[j] = nt_hash32_str(s_joint_names[j]).value;
    }
    s_humanoid.rig_compat_id = nt_skeletal_rig_compat_id(&s_humanoid, rig_scratch, sizeof rig_scratch);
    /* The humanoid at rest is the reference every other rig is scaled against. */
    nt_skeletal_mat34_t model[HUMANOID_JOINT_COUNT];
    nt_skeletal_fk(&s_humanoid, s_rest, model, 0, HUMANOID_JOINT_COUNT);
    float center[3];
    s_humanoid_extent = rig_extent(model, HUMANOID_JOINT_COUNT, center);
}

static void skeleton_update(void) {
    if (s_skeleton_scene.view == NULL) {
        return;
    }
    apply_pose();
    if (s_fit_pending) {
        s_fit_pending = false;
        fit_rig(s_rig_names[s_skeleton_scene.rig_source], s_skeleton_scene.view);
    }
}

static void set_rest_pose(void) {
    memset(s_skeleton_scene.angles, 0, sizeof s_skeleton_scene.angles);
    apply_pose();
}

/* out[j]: j and its whole ancestor chain rest at the origin. NSKL marks no
 * wrappers, so this also covers a skin joint sitting there (Fox _rootJoint,
 * b_Root_00). Preorder: parent[j] < j. */
static void rig_at_origin(const nt_skeletal_skeleton_t *skel, bool out[SKELETAL_SHOWCASE_MAX_JOINTS]) {
    for (uint32_t j = 0; j < skel->joint_count; ++j) {
        const uint16_t p = skel->parent[j];
        const float *t = skel->rest[j].t;
        out[j] = (p == NT_SKELETAL_NO_PARENT || out[p]) && t[0] == 0.0F && t[1] == 0.0F && t[2] == 0.0F;
    }
}

static void set_test_pose(void) {
    memset(s_skeleton_scene.angles, 0, sizeof s_skeleton_scene.angles);
    if (s_skeleton_scene.rig_source == RIG_HUMANOID) {
        s_skeleton_scene.angles[6][2] = -0.65F;
        s_skeleton_scene.angles[7][2] = -0.80F;
        s_skeleton_scene.angles[10][2] = 0.20F;
        s_skeleton_scene.angles[3][1] = 0.28F;
        s_skeleton_scene.angles[14][2] = -0.45F;
        s_skeleton_scene.angles[15][2] = 0.25F;
    } else {
        /* Imported joints have no names to pick from: bend every third joint
         * that is not origin scaffolding, so the tilt lands on limbs. */
        const nt_skeletal_skeleton_t *skel = s_skeleton_scene.view;
        bool at_origin[SKELETAL_SHOWCASE_MAX_JOINTS];
        rig_at_origin(skel, at_origin);
        for (uint32_t j = 1, n = 0; j < skel->joint_count; ++j) {
            if (!at_origin[j] && (n++ % 3U) == 0U) {
                s_skeleton_scene.angles[j][2] = 0.35F;
            }
        }
    }
    apply_pose();
}

/* Angles are zeroed and the fit recomputed; the camera follows through fit_rig. */
static void select_rig(rig_source_t rig) {
    s_skeleton_scene.rig_source = rig;
    s_skeleton_scene.view = rig_view(rig);
    s_skeleton_scene.selected_joint = 0;
    s_fit_pending = true;
    memset(s_skeleton_scene.angles, 0, sizeof s_skeleton_scene.angles);
    skeleton_update();
}

static void reset_scene(void) {
    s_skeleton_scene.show_axes = false;
    select_rig(s_skeleton_scene.rig_source);
}

static void make_camera_vp(mat4 vp, float aspect, float eye[3]) {
    const float cp = cosf(s_camera_pitch);
    vec3 target = {s_camera_target[0], s_camera_target[1], s_camera_target[2]};
    eye[0] = target[0] + sinf(s_camera_yaw) * cp * s_camera_distance;
    eye[1] = target[1] + sinf(s_camera_pitch) * s_camera_distance;
    eye[2] = target[2] + cosf(s_camera_yaw) * cp * s_camera_distance;
    vec3 up = {0.0F, 1.0F, 0.0F};
    mat4 view;
    mat4 proj;
    glm_lookat((vec3){eye[0], eye[1], eye[2]}, target, up, view);
    glm_perspective(glm_rad(45.0F), aspect, CAMERA_NEAR * s_fit_scale, CAMERA_FAR * s_fit_scale, proj);
    glm_mat4_mul(proj, view, vp);
}

static bool stage_contains(float x, float y) {
    return s_stage_bbox.found && x >= s_stage_bbox.x && x <= s_stage_bbox.x + s_stage_bbox.width && y >= s_stage_bbox.y && y <= s_stage_bbox.y + s_stage_bbox.height;
}

static void fit_camera_to_stage(float stage_w, float stage_h) {
    const float vertical_fov = glm_rad(45.0F);
    const float horizontal_fov = 2.0F * atanf(tanf(vertical_fov * 0.5F) * (stage_w / stage_h));
    /* Frame the full rig with room for joint spheres and perspective at the lower edge. */
    const float span = (s_scene_registry[s_active_scene].draw == skeleton_draw ? 5.20F : 7.0F) * s_fit_scale;
    const float vertical_distance = span / (2.0F * tanf(vertical_fov * 0.5F));
    const float horizontal_distance = span / (2.0F * tanf(horizontal_fov * 0.5F));
    s_camera_distance = vertical_distance > horizontal_distance ? vertical_distance : horizontal_distance;
    if (s_camera_distance < CAMERA_MIN * s_fit_scale) {
        s_camera_distance = CAMERA_MIN * s_fit_scale;
    }
    if (s_camera_distance > CAMERA_MAX * s_fit_scale) {
        s_camera_distance = CAMERA_MAX * s_fit_scale;
    }
}

static void update_stage_camera(const nt_pointer_t *pointer, const nt_ui_scale_t *scale) {
    if (s_skip_scene_interaction_this_frame) {
        s_skip_scene_interaction_this_frame = false;
        return;
    }
    const float pointer_screen[2] = {pointer->x, pointer->y};
    float pointer_layout[2];
    nt_ui_screen_to_layout(s_ui, pointer_screen, pointer_layout);
    const bool over_stage = stage_contains(pointer_layout[0], pointer_layout[1]);
    const float dx = pointer->dx / scale->scale_x;
    const float dy = pointer->dy / scale->scale_y;
    if (s_shell_stage_drag) {
        if (pointer->buttons[NT_BUTTON_LEFT].is_down) {
            s_camera_yaw += dx * 0.008F;
            s_camera_pitch -= dy * 0.006F;
            if (s_camera_pitch > CAMERA_PITCH_LIMIT) {
                s_camera_pitch = CAMERA_PITCH_LIMIT;
            }
            if (s_camera_pitch < -CAMERA_PITCH_LIMIT) {
                s_camera_pitch = -CAMERA_PITCH_LIMIT;
            }
        } else {
            s_shell_stage_drag = false;
        }
    } else if (s_shell_stage_pan) {
        if (pointer->buttons[NT_BUTTON_RIGHT].is_down) {
            const float pan_scale = s_camera_distance * 0.0025F;
            const float right[3] = {cosf(s_camera_yaw), 0.0F, -sinf(s_camera_yaw)};
            s_camera_target[0] -= right[0] * dx * pan_scale;
            s_camera_target[1] += dy * pan_scale;
            s_camera_target[2] -= right[2] * dx * pan_scale;
        } else {
            s_shell_stage_pan = false;
        }
    } else if (pointer->buttons[NT_BUTTON_LEFT].is_pressed && over_stage && !nt_ui_wants_pointer(s_ui, 0U)) {
        s_shell_stage_drag = true;
    } else if (pointer->buttons[NT_BUTTON_RIGHT].is_pressed && over_stage && !nt_ui_wants_pointer(s_ui, 0U)) {
        s_shell_stage_pan = true;
    }
    if (over_stage && !nt_ui_wants_pointer(s_ui, 0U)) {
        s_camera_distance -= pointer->wheel_dy * 0.35F * s_fit_scale;
        if (s_camera_distance < CAMERA_MIN * s_fit_scale) {
            s_camera_distance = CAMERA_MIN * s_fit_scale;
        }
        if (s_camera_distance > CAMERA_MAX * s_fit_scale) {
            s_camera_distance = CAMERA_MAX * s_fit_scale;
        }
    }
}
// #endregion

static const nt_skeletal_clip_t *player_clip_view(int clip) {
    if (s_clips[clip].id.value == 0) {
        return &s_humanoid_clip;
    }
    return nt_resource_is_ready(s_clip_resource[clip]) ? nt_skeletal_assets_clip(s_clip_resource[clip]) : NULL;
}

/* Views are borrowed: refetched once per frame after resource_step, before the UI and the scenes read them. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void refresh_views(void) {
    character_player_t *p = &s_skinned_scene.player;
    s_skeleton_scene.view = rig_view(s_skeleton_scene.rig_source);
    p->skel = rig_view(p->rig);
    p->clip_view = p->clip >= 0 ? player_clip_view(p->clip) : NULL;
    s_mixing_scene.skel = nt_resource_is_ready(s_rig_resource[RIG_KNIGHT]) ? nt_skeletal_assets_skeleton(s_rig_resource[RIG_KNIGHT]) : NULL;
    s_mixing_scene.skin = nt_resource_is_ready(s_skin_resource[RIG_KNIGHT]) ? nt_skeletal_assets_skin_binding(s_skin_resource[RIG_KNIGHT]) : NULL;
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        const nt_resource_t clip_res = s_clip_resource[KNIGHT_CLIP_FIRST + i];
        s_mixing_scene.clips[i] = nt_resource_is_ready(clip_res) ? nt_skeletal_assets_clip(clip_res) : NULL;
    }
    s_stress_scene.skel = s_mixing_scene.skel;
    s_stress_scene.body_skin = s_mixing_scene.skin;
    s_stress_scene.clothes_skin = nt_resource_is_ready(s_knight_clothes_skin_resource) ? nt_skeletal_assets_skin_binding(s_knight_clothes_skin_resource) : NULL;
    s_stress_scene.clip = s_mixing_scene.clips[MIX_CLIP_RUN];
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        s_stress_scene.clips[i] = s_mixing_scene.clips[i];
        s_baked_crowd.clips[i] = s_mixing_scene.clips[i];
    }
    s_baked_crowd.skel = s_mixing_scene.skel;
    s_baked_crowd.body_skin = s_mixing_scene.skin;
    s_baked_crowd.clothes_skin = s_stress_scene.clothes_skin;
}

// #region playback
static void player_deselect_clip(character_player_t *p) {
    p->clip = -1;
    p->clip_view = NULL;
    memset(&p->track, 0, sizeof p->track);
}

static void player_select_clip(character_player_t *p, int clip, const nt_skeletal_clip_t *view) {
    NT_ASSERT(view->rig_compat_id.value == p->skel->rig_compat_id.value && "skeletal_showcase: clip pairs with the selected rig");
    p->clip = clip;
    p->clip_view = view;
    p->track = (nt_skeletal_track_t){.time = 0.0, .duration = view->duration, .speed = 0.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED};
    nt_log_info("skeletal_showcase: clip %s duration=%.3f samples=%u", s_clips[clip].name, view->duration, (unsigned)view->sample_count);
}

static void player_select_rig(character_player_t *p, rig_source_t rig) {
    p->rig = rig;
    p->skel = rig_view(rig);
    s_fit_pending = true;
    player_deselect_clip(p);
}

/* The clip's own sample grid: Step and the time slider move on it. */
static double clip_step(const nt_skeletal_clip_t *c) { return c->sample_count > 1 ? c->duration / (double)(c->sample_count - 1) : c->duration; }

/* Looping, the last reachable sample is the one before the wrap point. */
static int clip_last_frame(const character_player_t *p) { return (int)p->clip_view->sample_count - 1 - (p->loop && p->clip_view->sample_count > 1 ? 1 : 0); }

static void player_seek_frame(character_player_t *p, int frame) { p->track.time = (double)frame * clip_step(p->clip_view); }

/* The nearest reachable sample; the clock sits between two while playing. */
static int player_frame(const character_player_t *p) { return (int)fmin(round(p->track.time / clip_step(p->clip_view)), (double)clip_last_frame(p)); }

/* A seek to the adjacent sample in frame arithmetic: a step through advance
 * lands one ulp short of the wrap point for many clip lengths. Paused between
 * two samples, the step goes to the next one in its direction, never past it. */
static void player_step(character_player_t *p) {
    if (p->clip_view == NULL) {
        return;
    }
    p->paused = true;
    const int n = clip_last_frame(p) + 1;
    const double f = p->track.time / clip_step(p->clip_view); /* the epsilon absorbs the rounding of a grid-exact seek */
    const int next = p->reverse ? (int)ceil(f - 1e-6) - 1 : (int)floor(f + 1e-6) + 1;
    player_seek_frame(p, p->loop ? (next + n) % n : (int)fmin(fmax(next, 0), n - 1));
}

static void player_reset(character_player_t *p) {
    player_deselect_clip(p);
    p->speed_mag = 1.0F;
    p->reverse = false;
    p->paused = false;
    p->loop = true;
    s_fit_pending = true;
}

static void player_update(character_player_t *p) {
    if (p->skel == NULL) {
        return;
    }
    if (p->clip_view != NULL) {
        const float speed = p->reverse ? -p->speed_mag : p->speed_mag;
        p->track.speed = p->paused ? 0.0F : speed;
        p->track.flags = NT_SKELETAL_TRACK_OCCUPIED | (p->loop ? NT_SKELETAL_TRACK_LOOPING : 0U);
        nt_skeletal_tracks_advance(&p->track, 1, (double)g_nt_app.dt);
        nt_skeletal_sample(p->clip_view, p->track.time, p->local);
    }
    nt_skeletal_fk(p->skel, p->clip_view != NULL ? p->local : p->skel->rest, p->model, 0, p->skel->joint_count);
    if (s_fit_pending) {
        s_fit_pending = false;
        fit_rig(s_rig_names[p->rig], p->skel);
    }
}
static void skinned_reset(void) {
    s_explode_knight = false;
    player_reset(&s_skinned_scene.player);
}

static void skinned_update(void) {
    character_player_t *p = &s_skinned_scene.player;
    if (s_cpu_reference) {
        p->paused = true;
    }
    const bool fit = s_fit_pending;
    player_update(p);
    if (p->rig == RIG_HUMANOID && s_independent_clothes) {
        /* Independent clothes play the same clip 0.45 s ahead of the body. */
        nt_skeletal_trs_t local[SKELETAL_SHOWCASE_MAX_JOINTS];
        if (p->clip_view != NULL) {
            const double time = p->track.time + 0.45;
            nt_skeletal_sample(p->clip_view, p->loop ? fmod(time, p->track.duration) : fmin(time, p->track.duration), local);
        }
        nt_skeletal_fk(&s_humanoid, p->clip_view != NULL ? local : s_rest, s_clothes_model, 0, HUMANOID_JOINT_COUNT);
    }
    if (fit && !s_fit_pending) {
        if (p->rig == RIG_KNIGHT) {
            /* KayKit's stylized head and helmet extend far above the head joint; frame the full mesh. */
            set_camera_fit((float[3]){0.2F, 1.35F, 0.1F}, 1.25F);
        }
        s_camera_yaw = 0.9F;
    }
}
// #endregion

// #region mixing
static const char *const s_mixing_mode_names[MIX_MODE_COUNT] = {"Crossfade", "Blend space", "Partial body", "Override", "Interruption"};
static const char *const s_mixing_clip_names[MIX_CLIP_COUNT] = {"Idle", "Walk", "Run", "Jump", "Punch", "Death", "Stand up"};

static bool mixing_ready(void) {
    if (s_mixing_scene.skel == NULL || s_mixing_scene.skin == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        if (s_mixing_scene.clips[i] == NULL) {
            return false;
        }
    }
    return true;
}

static void mixing_release_slot(uint32_t slot) {
    NT_ASSERT(slot < MIX_TRACK_COUNT);
    memset(&s_mixing_scene.slots[slot], 0, sizeof s_mixing_scene.slots[slot]);
}

static void mixing_assign_slot(uint32_t slot, mixing_clip_t clip, bool looping) {
    NT_ASSERT(slot < MIX_TRACK_COUNT);
    NT_ASSERT((s_mixing_scene.slots[slot].track.flags & NT_SKELETAL_TRACK_OCCUPIED) == 0U && "mixing: track slot overflow");
    const nt_skeletal_clip_t *view = s_mixing_scene.clips[clip];
    NT_ASSERT(view != NULL);
    s_mixing_scene.slots[slot] = (mixing_slot_t){
        .track = {.duration = view->duration, .speed = 1.0F, .flags = NT_SKELETAL_TRACK_OCCUPIED | (looping ? NT_SKELETAL_TRACK_LOOPING : 0U)},
        .clip = clip,
    };
}

static void mixing_release_tracks(void) {
    for (uint32_t i = 0; i < MIX_TRACK_COUNT; ++i) {
        mixing_release_slot(i);
    }
}

static void mixing_pair(mixing_clip_t source, mixing_clip_t target) {
    mixing_release_tracks();
    const bool source_looping = source != MIX_CLIP_JUMP && source != MIX_CLIP_DEATH && source != MIX_CLIP_STAND_UP;
    const bool target_looping = target != MIX_CLIP_JUMP && target != MIX_CLIP_DEATH && target != MIX_CLIP_STAND_UP;
    mixing_assign_slot(0, source, source_looping);
    mixing_assign_slot(1, target, target_looping);
    s_mixing_scene.transition_elapsed = 0.0F;
    s_mixing_scene.using_snapshot = false;
}

static bool mixing_can_get_up(void) {
    return (s_mixing_scene.slots[0].track.flags & NT_SKELETAL_TRACK_OCCUPIED) != 0U && s_mixing_scene.slots[0].clip == MIX_CLIP_DEATH &&
           s_mixing_scene.slots[0].track.time >= s_mixing_scene.slots[0].track.duration && (s_mixing_scene.slots[1].track.flags & NT_SKELETAL_TRACK_OCCUPIED) == 0U;
}

static void mixing_fallen_to_stand(void) {
    mixing_pair(MIX_CLIP_DEATH, MIX_CLIP_STAND_UP);
    s_mixing_scene.slots[0].track.time = s_mixing_scene.slots[0].track.duration;
}

static void mixing_configure_mode(void) {
    if (!mixing_ready()) {
        return;
    }
    mixing_release_tracks();
    s_mixing_scene.transition_elapsed = 0.0F;
    s_mixing_scene.phase = 0.17F;
    s_mixing_scene.using_snapshot = false;
    switch (s_mixing_scene.mode) {
    case MIX_MODE_CROSSFADE:
        mixing_pair(MIX_CLIP_RUN, MIX_CLIP_DEATH);
        break;
    case MIX_MODE_BLEND_SPACE:
        mixing_assign_slot(0, MIX_CLIP_IDLE, true);
        mixing_assign_slot(1, MIX_CLIP_WALK, true);
        mixing_assign_slot(2, MIX_CLIP_RUN, true);
        break;
    case MIX_MODE_PARTIAL_BODY:
    case MIX_MODE_OVERRIDE:
        mixing_assign_slot(0, MIX_CLIP_IDLE, true);
        mixing_assign_slot(1, MIX_CLIP_RUN, true);
        mixing_assign_slot(2, MIX_CLIP_PUNCH, true);
        s_mixing_scene.transition_elapsed = s_mixing_scene.transition_duration * 0.55F;
        break;
    case MIX_MODE_INTERRUPTION:
        mixing_assign_slot(0, MIX_CLIP_IDLE, true);
        mixing_assign_slot(1, MIX_CLIP_RUN, true);
        mixing_assign_slot(2, MIX_CLIP_PUNCH, true);
        s_mixing_scene.transition_elapsed = s_mixing_scene.transition_duration * 0.35F;
        s_mixing_scene.interruption_target = MIX_CLIP_RUN;
        break;
    default:
        NT_ASSERT(false && "mixing: invalid mode");
    }
}

static void mixing_assert_compatible_assets(void) {
    NT_ASSERT(s_mixing_scene.skel != NULL);
    NT_ASSERT(s_mixing_scene.skin->rig_compat_id.value == s_mixing_scene.skel->rig_compat_id.value && "mixing: skin pairs with KayKit rig");
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        NT_ASSERT(s_mixing_scene.clips[i]->rig_compat_id.value == s_mixing_scene.skel->rig_compat_id.value && "mixing: clip pairs with KayKit rig");
    }
}

static void mixing_init_factors(void) {
    mixing_assert_compatible_assets();
    const uint32_t spine_id = nt_hash32_str("spine").value;
    uint16_t spine = s_mixing_scene.skel->joint_count;
    for (uint16_t j = 0; j < s_mixing_scene.skel->joint_count; ++j) {
        if (s_mixing_scene.skel->joint_id[j] == spine_id) {
            spine = j;
            break;
        }
    }
    NT_ASSERT(spine < s_mixing_scene.skel->joint_count && "mixing: KayKit spine joint missing");
    const uint16_t upper_end = s_mixing_scene.skel->subtree_end[spine];
    s_mixing_scene.root_radius = 0.0F;
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        s_mixing_scene.root_radius = fmaxf(s_mixing_scene.root_radius, s_mixing_scene.clips[i]->r_root);
    }
    for (uint16_t j = 0; j < s_mixing_scene.skel->joint_count; ++j) {
        const bool upper = j >= spine && j < upper_end;
        s_mixing_scene.upper[j] = upper ? 1.0F : 0.0F;
        s_mixing_scene.lower[j] = upper ? 0.0F : 1.0F;
        s_mixing_scene.weighted[j] = upper ? 3.0F : 0.25F;
    }
}

static float mixing_alpha(void) {
    if (s_mixing_scene.transition_duration <= 0.0F) {
        return 1.0F;
    }
    return fminf(s_mixing_scene.transition_elapsed / s_mixing_scene.transition_duration, 1.0F);
}

static void mixing_sample_slots(nt_skeletal_trs_t *poses[MIX_TRACK_COUNT]) {
    const uint16_t joints = s_mixing_scene.skel->joint_count;
    for (uint32_t i = 0; i < MIX_TRACK_COUNT; ++i) {
        if ((s_mixing_scene.slots[i].track.flags & NT_SKELETAL_TRACK_OCCUPIED) == 0U) {
            poses[i] = NULL;
            continue;
        }
        poses[i] = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, nt_skeletal_trs_t, joints);
        nt_skeletal_sample(s_mixing_scene.clips[s_mixing_scene.slots[i].clip], s_mixing_scene.slots[i].track.time, poses[i]);
    }
}

static void mixing_two(const nt_skeletal_trs_t *a, const nt_skeletal_trs_t *b, float alpha, nt_skeletal_trs_t *out) {
    const nt_skeletal_mix_input_t inputs[2] = {{.pose = a, .gain = 1.0F - alpha}, {.pose = b, .gain = alpha}};
    nt_skeletal_mix(inputs, 2, s_mixing_scene.skel->rest, s_mixing_scene.skel->joint_count, out);
}

static void mixing_finish_transition(nt_skeletal_trs_t *poses[MIX_TRACK_COUNT]) {
    if ((s_mixing_scene.slots[1].track.flags & NT_SKELETAL_TRACK_OCCUPIED) == 0U || mixing_alpha() < 1.0F) {
        return;
    }
    s_mixing_scene.slots[0] = s_mixing_scene.slots[1];
    mixing_release_slot(1);
    s_mixing_scene.using_snapshot = false;
    poses[0] = poses[1];
    poses[1] = NULL;
}

static void mixing_request_interruption(mixing_clip_t target) {
    const mixing_slot_t *live = (s_mixing_scene.slots[1].track.flags & NT_SKELETAL_TRACK_OCCUPIED) != 0U ? &s_mixing_scene.slots[1] : &s_mixing_scene.slots[0];
    if ((live->track.flags & NT_SKELETAL_TRACK_OCCUPIED) != 0U && live->clip == target) {
        s_mixing_scene.pending_target = -1;
        return;
    }
    s_mixing_scene.pending_target = (int)target;
}

static void mixing_compose_locomotion(nt_skeletal_trs_t *poses[MIX_TRACK_COUNT], nt_skeletal_trs_t *out) {
    const float alpha = mixing_alpha();
    if ((s_mixing_scene.slots[1].track.flags & NT_SKELETAL_TRACK_OCCUPIED) == 0U) {
        s_mixing_scene.slots[0].gain = 1.0F;
        memcpy(out, poses[0], s_mixing_scene.skel->joint_count * sizeof *out);
    } else if (s_mixing_scene.using_snapshot) {
        s_mixing_scene.slots[1].gain = alpha;
        nt_skeletal_override(s_mixing_scene.snapshot, poses[1], NULL, alpha, s_mixing_scene.skel->joint_count, out);
    } else {
        s_mixing_scene.slots[0].gain = 1.0F - alpha;
        s_mixing_scene.slots[1].gain = alpha;
        mixing_two(poses[0], poses[1], alpha, out);
    }
}

static void mixing_process_interruption(nt_skeletal_trs_t *signal) {
    if (s_mixing_scene.pending_target < 0) {
        return;
    }
    const mixing_clip_t target = (mixing_clip_t)s_mixing_scene.pending_target;
    memcpy(s_mixing_scene.snapshot, signal, s_mixing_scene.skel->joint_count * sizeof *signal);
    mixing_release_slot(0);
    mixing_release_slot(1);
    mixing_assign_slot(1, target, target != MIX_CLIP_JUMP);
    s_mixing_scene.using_snapshot = true;
    s_mixing_scene.interruption_target = target;
    s_mixing_scene.transition_elapsed = 0.0F;
    s_mixing_scene.pending_target = -1;
    ++s_mixing_scene.handoff_count;
}

static void mixing_blend_gains(float blend, bool three_cycles, float gains[3]) {
    NT_ASSERT(blend >= 0.0F && blend <= 1.0F);
    const float x = 2.0F * blend;
    gains[0] = 0.0F;
    gains[1] = 1.0F - blend;
    gains[2] = blend;
    if (three_cycles) {
        gains[0] = fmaxf(1.0F - x, 0.0F);
        gains[1] = 1.0F - fabsf(x - 1.0F);
        gains[2] = fmaxf(x - 1.0F, 0.0F);
    }
}

static void mixing_advance_tracks(double dt) {
    nt_skeletal_track_t tracks[MIX_TRACK_COUNT];
    for (uint32_t i = 0; i < MIX_TRACK_COUNT; ++i) {
        s_mixing_scene.slots[i].track.speed = s_mixing_scene.paused ? 0.0F : 1.0F;
        tracks[i] = s_mixing_scene.slots[i].track;
    }
    nt_skeletal_tracks_advance(tracks, MIX_TRACK_COUNT, dt);
    for (uint32_t i = 0; i < MIX_TRACK_COUNT; ++i) {
        s_mixing_scene.slots[i].track = tracks[i];
    }
}

static void mixing_update_blend_space(nt_skeletal_trs_t *poses[MIX_TRACK_COUNT]) {
    float gains[3];
    nt_skeletal_mix_input_t inputs[3];
    uint32_t input_count = 0;
    mixing_blend_gains(s_mixing_scene.blend, s_mixing_scene.three_cycles, gains);
    double duration = 0.0;
    for (uint32_t i = 0; i < 3; ++i) {
        s_mixing_scene.slots[i].gain = gains[i];
        duration += (double)gains[i] * s_mixing_scene.slots[i].track.duration;
    }
    if (!s_mixing_scene.paused) {
        s_mixing_scene.phase = fmodf(s_mixing_scene.phase + (g_nt_app.dt / (float)duration), 1.0F);
    }
    for (uint32_t i = 0; i < 3; ++i) {
        s_mixing_scene.slots[i].track.time = (double)s_mixing_scene.phase * s_mixing_scene.slots[i].track.duration;
        if (gains[i] == 0.0F && !s_mixing_scene.show_sources) {
            continue;
        }
        poses[i] = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, nt_skeletal_trs_t, s_mixing_scene.skel->joint_count);
        nt_skeletal_sample(s_mixing_scene.clips[s_mixing_scene.slots[i].clip], s_mixing_scene.slots[i].track.time, poses[i]);
        if (gains[i] > 0.0F) {
            inputs[input_count++] = (nt_skeletal_mix_input_t){.pose = poses[i], .gain = gains[i]};
        }
    }
    NT_ASSERT(input_count > 0U);
    nt_skeletal_mix(inputs, input_count, s_mixing_scene.skel->rest, s_mixing_scene.skel->joint_count, s_mixing_scene.final_pose);
}

static void mixing_prepare_models(nt_skeletal_trs_t *poses[MIX_TRACK_COUNT]) {
    const uint16_t joints = s_mixing_scene.skel->joint_count;
    s_mixing_scene.draw_count = s_mixing_scene.show_sources ? MIX_CHARACTER_COUNT : 1U;
    for (uint32_t i = 0; i < s_mixing_scene.draw_count; ++i) {
        const nt_skeletal_trs_t *pose = i == 0 ? s_mixing_scene.final_pose : poses[i - 1U];
        if (i == 1U && s_mixing_scene.using_snapshot) {
            pose = s_mixing_scene.snapshot;
        }
        if (pose == NULL) {
            s_mixing_scene.draw_model[i] = NULL;
            continue;
        }
        s_mixing_scene.draw_model[i] = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, nt_skeletal_mat34_t, joints);
        nt_skeletal_fk(s_mixing_scene.skel, pose, s_mixing_scene.draw_model[i], 0, joints);
    }
}

static void mixing_reset(void) {
    const mixing_mode_t mode = s_mixing_scene.mode;
    const bool show_sources = s_mixing_scene.show_sources;
    memset(&s_mixing_scene, 0, sizeof s_mixing_scene);
    s_mixing_scene.mode = mode;
    s_mixing_scene.show_sources = show_sources;
    s_mixing_scene.blend = 0.5F;
    s_mixing_scene.base_gain_scale = 1.0F;
    s_mixing_scene.transition_duration = 1.0F;
    s_mixing_scene.three_cycles = true;
    s_mixing_scene.pending_target = -1;
    refresh_views();
    if (mixing_ready()) {
        mixing_init_factors();
        mixing_configure_mode();
    }
}

static void mixing_set_mode(mixing_mode_t mode) {
    NT_ASSERT(mode < MIX_MODE_COUNT);
    s_mixing_scene.mode = mode;
    mixing_reset();
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void mixing_update(void) {
    if (!mixing_ready()) {
        return;
    }
    if ((s_mixing_scene.slots[0].track.flags & NT_SKELETAL_TRACK_OCCUPIED) == 0U && !s_mixing_scene.using_snapshot) {
        mixing_init_factors();
        mixing_configure_mode();
    }
    const double dt = s_mixing_scene.paused ? 0.0 : (double)g_nt_app.dt;
    if (s_mixing_scene.mode != MIX_MODE_BLEND_SPACE) {
        mixing_advance_tracks(dt);
        s_mixing_scene.transition_elapsed += (float)dt;
    }
    nt_skeletal_trs_t *poses[MIX_TRACK_COUNT] = {0};
    if (s_mixing_scene.mode != MIX_MODE_BLEND_SPACE) {
        mixing_sample_slots(poses);
    }
    switch (s_mixing_scene.mode) {
    case MIX_MODE_CROSSFADE:
        mixing_compose_locomotion(poses, s_mixing_scene.final_pose);
        mixing_finish_transition(poses);
        break;
    case MIX_MODE_BLEND_SPACE:
        mixing_update_blend_space(poses);
        break;
    case MIX_MODE_PARTIAL_BODY: {
        nt_skeletal_trs_t *signal = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, nt_skeletal_trs_t, s_mixing_scene.skel->joint_count);
        mixing_compose_locomotion(poses, signal);
        mixing_finish_transition(poses);
        s_mixing_scene.slots[2].gain = 1.0F;
        const nt_skeletal_mix_input_t inputs[2] = {
            {.pose = signal, .weights = s_mixing_scene.strict_partial ? s_mixing_scene.lower : NULL, .gain = 1.0F},
            {.pose = poses[2], .weights = s_mixing_scene.strict_partial ? s_mixing_scene.upper : s_mixing_scene.weighted, .gain = 1.0F},
        };
        nt_skeletal_mix(inputs, 2, s_mixing_scene.skel->rest, s_mixing_scene.skel->joint_count, s_mixing_scene.final_pose);
        break;
    }
    case MIX_MODE_OVERRIDE: {
        const float alpha = mixing_alpha();
        if ((s_mixing_scene.slots[1].track.flags & NT_SKELETAL_TRACK_OCCUPIED) != 0U) {
            s_mixing_scene.slots[0].gain = (1.0F - alpha) * s_mixing_scene.base_gain_scale;
            s_mixing_scene.slots[1].gain = alpha * s_mixing_scene.base_gain_scale;
            const nt_skeletal_mix_input_t inputs[2] = {
                {.pose = poses[0], .gain = s_mixing_scene.slots[0].gain},
                {.pose = poses[1], .gain = s_mixing_scene.slots[1].gain},
            };
            nt_skeletal_mix(inputs, 2, s_mixing_scene.skel->rest, s_mixing_scene.skel->joint_count, s_mixing_scene.final_pose);
        } else {
            s_mixing_scene.slots[0].gain = s_mixing_scene.base_gain_scale;
            memcpy(s_mixing_scene.final_pose, poses[0], s_mixing_scene.skel->joint_count * sizeof *s_mixing_scene.final_pose);
        }
        s_mixing_scene.slots[2].gain = 0.8F;
        mixing_finish_transition(poses);
        nt_skeletal_override(s_mixing_scene.final_pose, poses[2], s_mixing_scene.upper, 0.8F, s_mixing_scene.skel->joint_count, s_mixing_scene.final_pose);
        break;
    }
    case MIX_MODE_INTERRUPTION: {
        nt_skeletal_trs_t *signal = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, nt_skeletal_trs_t, s_mixing_scene.skel->joint_count);
        mixing_compose_locomotion(poses, signal);
        s_mixing_scene.slots[2].gain = 1.0F;
        const bool interrupted = s_mixing_scene.pending_target >= 0;
        mixing_process_interruption(signal);
        if (interrupted) {
            if (poses[1] == NULL) {
                poses[1] = NT_ARENA_ALLOC_ARRAY(&g_nt_mem_scratch, nt_skeletal_trs_t, s_mixing_scene.skel->joint_count);
            }
            nt_skeletal_sample(s_mixing_scene.clips[s_mixing_scene.slots[1].clip], s_mixing_scene.slots[1].track.time, poses[1]);
            mixing_compose_locomotion(poses, signal);
        }
        const nt_skeletal_mix_input_t inputs[2] = {{.pose = signal, .weights = s_mixing_scene.lower, .gain = 1.0F}, {.pose = poses[2], .weights = s_mixing_scene.upper, .gain = 1.0F}};
        nt_skeletal_mix(inputs, 2, s_mixing_scene.skel->rest, s_mixing_scene.skel->joint_count, s_mixing_scene.final_pose);
        mixing_finish_transition(poses);
        if (s_mixing_scene.repeating && !s_mixing_scene.paused) {
            s_mixing_scene.repeat_elapsed += g_nt_app.dt;
            if (s_mixing_scene.repeat_elapsed >= 0.3F) {
                const mixing_clip_t next = s_mixing_scene.interruption_target == MIX_CLIP_RUN ? MIX_CLIP_JUMP : MIX_CLIP_RUN;
                mixing_request_interruption(next);
                s_mixing_scene.repeat_elapsed = 0.0F;
            }
        }
        break;
    }
    default:
        NT_ASSERT(false && "mixing: invalid mode");
    }
    mixing_prepare_models(poses);
    if (s_fit_pending) {
        const float center[3] = {0.0F, 0.8F, 0.0F};
        set_camera_fit(center, 0.72F);
        s_camera_yaw = 0.35F;
        s_camera_pitch = 0.18F;
        s_fit_pending = false;
    }
}

// #endregion

// #region ordering
static void ordering_reset(void) {
    s_order_count = 17;
    s_order_mode = 0;
    s_order_shared = false;
    s_order_two_passes = false;
    s_order_paused = false;
    memset(&s_order_stats, 0, sizeof s_order_stats);
    for (uint32_t i = 0; i < SKELETAL_SHOWCASE_MAX_INSTANCES; ++i) {
        s_order_tracks[i] = (nt_skeletal_track_t){
            .time = fmod((double)i * 0.27, s_humanoid_clip.duration), .duration = s_humanoid_clip.duration, .speed = 1, .flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING};
    }
    s_fit_pending = true;
}

static void ordering_update(void) {
    for (int i = 0; i < s_order_count; ++i) {
        s_order_tracks[i].speed = s_order_paused ? 0 : 1;
    }
    nt_skeletal_tracks_advance(s_order_tracks, (uint32_t)s_order_count, (double)g_nt_app.dt);
    if (s_fit_pending) {
        const int columns = s_order_count < 16 ? s_order_count : 16;
        const int rows = (s_order_count + 15) / 16;
        const float center[3] = {(float)(columns - 1) * 2.5F, 1.8F, (float)(rows - 1) * 2.5F};
        set_camera_fit(center, (float)(columns > rows ? columns : rows));
        s_camera_yaw = 0.3F;
        s_camera_pitch = 0.45F;
        s_fit_pending = false;
    }
}
// #endregion

// #region baked crowd
static nt_deformation_binding_t baked_snap_nearest(nt_deformation_binding_t b) {
    if (b.alpha >= 0.5F) {
        b.x0 = b.x1;
        b.y0 = b.y1;
    }
    b.x1 = b.x0;
    b.y1 = b.y0;
    b.alpha = 0.0F;
    return b;
}

static int baked_crowd_grid_cols(int count) {
    int cols = 1;
    while (cols * cols < count) {
        ++cols;
    }
    return cols;
}

static void baked_crowd_npc_pos(uint32_t i, float out[3]) {
    const uint32_t cols = (uint32_t)baked_crowd_grid_cols(s_baked_crowd.count > 0 ? s_baked_crowd.count : BAKED_CROWD_DEFAULT_NPCS);
    const uint32_t row = i / cols;
    out[0] = (float)(i % cols) * 2.4F;
    out[1] = 0.0F;
    out[2] = (float)row * 2.4F;
}

static void baked_crowd_layout_entities(void) {
    for (uint32_t c = 0; c < BAKED_CROWD_MAX_NPCS; ++c) {
        float pos[3];
        baked_crowd_npc_pos(c, pos);
        for (uint32_t m = 0; m < KNIGHT_MESH_COUNT; ++m) {
            nt_transform_comp_set_position(s_baked_crowd_entities[c][m], pos[0], pos[1], pos[2]);
        }
    }
    nt_transform_comp_update();
}

static double stress_track_phase(uint32_t i, double dur);
static float stress_track_speed(uint32_t i);

static void baked_crowd_sync_assignments(bool preserve_phase) {
    const uint32_t count = (uint32_t)s_baked_crowd.count;
    const uint32_t half = count / 2U;
    const uint32_t flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING;
    /* All 7 Knight clips are baked into the bank; NPCs play the 5 active clips (Idle/Walk/Run/Jump/Punch). */
    const uint8_t active_clips = 5U;
    for (uint32_t i = 0; i < BAKED_CROWD_MAX_NPCS; ++i) {
        bool cpu = false;
        if (s_baked_crowd.play_mode == CROWD_PLAY_CPU) {
            cpu = true;
        } else if (s_baked_crowd.play_mode == CROWD_PLAY_MIXED) {
            cpu = (i < half);
        }
        if (i == 0U && s_baked_crowd.npc0_cpu) {
            cpu = true;
        }
        s_baked_crowd.is_cpu[i] = cpu;

        const uint8_t slot = (uint8_t)(i % active_clips);
        s_baked_crowd.clip_slot[i] = slot;
        const nt_skeletal_clip_t *clip = s_baked_crowd.clips[slot];
        const double dur = clip != NULL ? clip->duration : 0.0;
        const double time = (preserve_phase && s_baked_crowd.tracks[i].duration == dur && dur > 0.0) ? s_baked_crowd.tracks[i].time : stress_track_phase(i, dur);
        s_baked_crowd.tracks[i] = (nt_skeletal_track_t){.time = time, .duration = dur, .speed = stress_track_speed(i), .flags = flags};
    }
}

static void baked_crowd_reset(void) {
    s_baked_crowd.count = BAKED_CROWD_DEFAULT_NPCS;
    s_baked_crowd.play_mode = CROWD_PLAY_BAKED;
    s_baked_crowd.format = NT_TEXTURE_FORMAT_RGBA16F;
    s_baked_crowd.paused = false;
    s_baked_crowd.culling = true;
    s_baked_crowd.npc0_cpu = false;
    baked_crowd_layout_entities();
    baked_crowd_sync_assignments(false);
    s_fit_pending = true;
}

static void baked_crowd_update(void) {
    bool assets_loaded = s_baked_crowd.skel != NULL;
    for (uint32_t i = 0; assets_loaded && i < MIX_CLIP_COUNT; ++i) {
        assets_loaded = s_baked_crowd.clips[i] != NULL;
    }
    if (assets_loaded) {
        const uint32_t count = (uint32_t)s_baked_crowd.count;
        for (uint32_t i = 0; i < count; ++i) {
            const nt_skeletal_clip_t *clip = s_baked_crowd.clips[s_baked_crowd.clip_slot[i]];
            if (s_baked_crowd.tracks[i].duration != clip->duration) {
                s_baked_crowd.tracks[i].duration = clip->duration;
                s_baked_crowd.tracks[i].time = stress_track_phase(i, clip->duration);
            }
            s_baked_crowd.tracks[i].speed = s_baked_crowd.paused ? 0.0F : stress_track_speed(i);
            s_baked_crowd.tracks[i].flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING;
        }
        nt_skeletal_tracks_advance(s_baked_crowd.tracks, count, (double)g_nt_app.dt);
    }
    if (s_fit_pending) {
        const int cols = baked_crowd_grid_cols(s_baked_crowd.count);
        const int rows = (s_baked_crowd.count + cols - 1) / cols;
        const float center[3] = {(float)(cols - 1) * 1.2F, 1.1F, (float)(rows - 1) * 1.2F};
        const float span = (float)(cols > rows ? cols : rows) * 0.60F;
        set_camera_fit(center, span > 1.0F ? span : 1.0F);
        s_camera_yaw = 0.35F;
        s_camera_pitch = 0.42F;
        s_fit_pending = false;
    }
}
// #endregion

// #region stress
static nt_resource_t knight_mesh_resource(uint32_t index) { return index < MIX_MESH_COUNT ? s_mix_mesh_resource[index] : s_knight_clothes_mesh_resource[index - MIX_MESH_COUNT]; }

static float single_clip_cull_radius(const nt_skeletal_clip_t *clip, const nt_skin_binding_t *body_skin, const nt_skin_binding_t *clothes_skin) {
    const float reach = (clothes_skin->reach > body_skin->reach) ? clothes_skin->reach : body_skin->reach;
    /* Full-radius 4/255 margin covers interpolation arc between sub-samples and weight rounding. */
    return (clip->r_joints + (reach * clip->s_max)) * (1.0F + (4.0F / 255.0F));
}

static int stress_grid_cols(int count) {
    if (count <= 512) {
        return 16;
    }
    return count <= 1024 ? 32 : 48;
}

static void stress_char_pos(uint32_t c, int cols, float out[3]) {
    const uint32_t ucols = (uint32_t)cols;
    const uint32_t row = c / ucols;
    out[0] = (float)(c % ucols) * 2.4F;
    out[1] = 0.0F;
    out[2] = (float)row * 2.4F;
}

static double stress_track_phase(uint32_t i, double dur) {
    /* Multiplicative hash avoids 16-column row/column wave aliasing across the crowd grid. */
    const double u = (double)(((i + 1U) * 2654435761U) >> 16U) / 65536.0;
    return u * dur;
}

static float stress_track_speed(uint32_t i) {
    const float u = (float)(((i + 1U) * 2246822519U) >> 16U) / 65535.0F;
    return 0.85F + (0.30F * u);
}

static void stress_init_tracks(void) {
    const double dur = (s_stress_scene.clip != NULL && s_stress_scene.clip->duration > 0.0) ? s_stress_scene.clip->duration : 0.8;
    for (uint32_t i = 0; i < STRESS_MAX_CHARS; ++i) {
        s_stress_scene.tracks[i] = (nt_skeletal_track_t){
            .time = stress_track_phase(i, dur),
            .duration = dur,
            .speed = stress_track_speed(i),
            .flags = NT_SKELETAL_TRACK_OCCUPIED | NT_SKELETAL_TRACK_LOOPING,
        };
    }
}

static uint32_t stress_max_chars(void);

static void stress_reset(void) {
    s_stress_scene.mode = s_stress_scene.init_mode;
    s_stress_scene.lod = s_stress_scene.init_lod;
    s_stress_scene.count = s_stress_scene.init_count;
    s_stress_scene.passes = s_stress_scene.init_passes;
    s_stress_scene.culling = s_stress_scene.init_culling;
    s_stress_scene.viewport_small = s_stress_scene.init_viewport_small;
    s_stress_scene.paused = false;
    s_stress_scene.frame_ms = 0.0;
    s_stress_scene.gpu_ms = -1.0;
    s_stress_scene.meas_frames = 0;
    s_stress_scene.vis_frames = 0;
    s_stress_scene.sum_sample_ns_j = 0.0;
    s_stress_scene.sum_fk_ns_j = 0.0;
    s_stress_scene.sum_pal_ns_e = 0.0;
    s_stress_scene.sum_flush_ms = 0.0;
    s_stress_scene.sum_lookup_pack_ns_c = 0.0;
    s_stress_scene.sum_gpu_ms = 0.0;
    s_stress_scene.gpu_samples = 0;
    stress_init_tracks();
    s_fit_pending = true;
}

static void stress_update(void) {
    const double dt_ms = (double)g_nt_app.dt * 1000.0;
    if (dt_ms > 0.0) {
        s_stress_scene.frame_ms = s_stress_scene.frame_ms > 0.0 ? (s_stress_scene.frame_ms * 0.9) + (dt_ms * 0.1) : dt_ms;
    }
    const uint32_t max_chars = stress_max_chars();
    if (max_chars > 0U && s_stress_scene.count > (int)max_chars) {
        s_stress_scene.count = (int)max_chars;
        s_fit_pending = true;
    }
    const nt_skeletal_clip_t *clip = s_stress_scene.clip;
    if (clip != NULL) {
        for (int i = 0; i < s_stress_scene.count; ++i) {
            if (s_stress_scene.tracks[i].duration != clip->duration) {
                s_stress_scene.tracks[i].duration = clip->duration;
                s_stress_scene.tracks[i].time = clip->duration > 0.0 ? stress_track_phase((uint32_t)i, clip->duration) : 0.0;
            }
            s_stress_scene.tracks[i].speed = s_stress_scene.paused ? 0.0F : stress_track_speed((uint32_t)i);
        }
        nt_skeletal_tracks_advance(s_stress_scene.tracks, (uint32_t)s_stress_scene.count, (double)g_nt_app.dt);
    }
    if (s_fit_pending) {
        const int grid_cols = stress_grid_cols(s_stress_scene.count);
        const int cols = s_stress_scene.count < grid_cols ? s_stress_scene.count : grid_cols;
        const int rows = (s_stress_scene.count + grid_cols - 1) / grid_cols;
        const float center[3] = {(float)(cols - 1) * 1.2F, 1.1F, (float)(rows - 1) * 1.2F};
        const float span = (float)(cols > rows ? cols : rows) * 0.65F;
        set_camera_fit(center, span > 1.0F ? span : 1.0F);
        s_camera_yaw = 0.35F;
        s_camera_pitch = 0.42F;
        s_fit_pending = false;
    }
}
// #endregion

// #region scene meshes
/* Deformation rewrites only positions; the other streams and indices stay as copied. */
static void retain_cpu_output(cpu_mesh_t *source) {
    const uint32_t size = source->mesh.vertex_count * source->stride;
    source->output = malloc(size);
    NT_ASSERT(source->output != NULL);
    memcpy(source->output, source->data, size);
}

/* The standard MESH activator already checked structure. Decode once per publication;
 * keep exactly its packed attribute bytes for the independent scalar reference. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void copy_mesh_source(cpu_mesh_t *source, const uint8_t *wire) {
    const NtMeshAssetHeader *header = (const NtMeshAssetHeader *)wire;
    const NtStreamDesc *streams = (const NtStreamDesc *)(wire + sizeof(*header));
    const uint32_t prefix = (uint32_t)sizeof(*header) + (header->stream_count * (uint32_t)sizeof(*streams));
    const uint32_t index_size = header->index_type == 1 ? 2U : 4U;
    source->size = header->vertex_data_size + header->index_count * index_size;
    source->data = malloc(source->size);
    NT_ASSERT(source->data != NULL);
    memcpy(source->streams, streams, header->stream_count * sizeof(*streams));
    source->mesh = (nt_mesh_desc_t){.vertices = source->data,
                                    .indices = source->data + header->vertex_data_size,
                                    .streams = source->streams,
                                    .vertex_count = header->vertex_count,
                                    .index_count = header->index_count,
                                    .stream_count = header->stream_count,
                                    .index_type = header->index_type};
    uint32_t elements[NT_MESH_MAX_STREAMS];
    source->position = source->joints = source->weights = UINT32_MAX;
    for (uint32_t i = 0; i < header->stream_count; ++i) {
        elements[i] = nt_stream_type_size(streams[i].type) * streams[i].count;
        if (streams[i].location == NT_LOC_POSITION) {
            NT_ASSERT(streams[i].type == NT_STREAM_FLOAT32 && streams[i].count == 3);
            source->position = source->stride;
        }
        if (streams[i].location == NT_LOC_JOINTS) {
            NT_ASSERT(streams[i].type == NT_STREAM_UINT8 && streams[i].count == 4 && !streams[i].normalized);
            source->joints = source->stride;
        }
        if (streams[i].location == NT_LOC_WEIGHTS) {
            NT_ASSERT(streams[i].type == NT_STREAM_UINT8 && streams[i].count == 4 && streams[i].normalized);
            source->weights = source->stride;
        }
        source->stride += elements[i];
    }
    NT_ASSERT(source->position != UINT32_MAX && source->joints != UINT32_MAX && source->weights != UINT32_MAX);
    if (header->vertex_wire == NT_MESH_WIRE_VTX_SOA) {
        const bool decoded = nt_meshwire_reinterleave(source->data, wire + prefix, header->vertex_count, elements, header->stream_count);
        NT_ASSERT(decoded);
    } else {
        NT_ASSERT(header->vertex_wire == NT_MESH_WIRE_VTX_RAW && "skeletal_showcase: decode the new vertex wire like nt_gfx_activate_mesh");
        memcpy(source->data, wire + prefix, header->vertex_data_size);
    }
    const uint32_t indices = header->vertex_data_size;
    if (header->index_wire == NT_MESH_WIRE_IDX_MESHOPT) {
        const bool decoded = nt_meshwire_decode_indices(source->data + indices, header->index_count, index_size, wire + prefix + indices, header->index_data_size, header->vertex_count);
        NT_ASSERT(decoded);
    } else {
        NT_ASSERT(header->index_wire == NT_MESH_WIRE_IDX_RAW && "skeletal_showcase: decode the new index wire like nt_gfx_activate_mesh");
        memcpy(source->data + indices, wire + prefix + indices, header->index_data_size);
    }
    retain_cpu_output(source);
}

static void replace_cpu_mesh(cpu_mesh_t *source, const uint8_t *data, const char *label) {
    NT_ASSERT(data != NULL && "skeletal_showcase: packs keep their blobs");
    if (source->reference.id != 0) {
        nt_gfx_destroy_mesh(source->reference);
    }
    free(source->data);
    free(source->output);
    *source = (cpu_mesh_t){0};
    copy_mesh_source(source, data);
    nt_log_info("skeletal_showcase: copied %s MESH (%u bytes)", label, source->size);
}

/* MESH on_post_resolve: every new publication of an imported mesh replaces its copy. */
static void on_mesh_published(const uint8_t *data, uint32_t size, nt_resource_t handle, uint32_t runtime_handle, void *user_data) {
    (void)size;
    (void)runtime_handle;
    (void)user_data;
    for (uint32_t rig = RIG_FOX; rig < RIG_KNIGHT; ++rig) {
        if (handle.id == s_mesh_resource[rig].id) {
            replace_cpu_mesh(&s_cpu_mesh[rig], data, s_rig_names[rig]);
        }
    }
    for (uint32_t m = 0; m < KNIGHT_MESH_COUNT; ++m) {
        if (handle.id == knight_mesh_resource(m).id) {
            replace_cpu_mesh(&s_cpu_mesh[CPU_KNIGHT_BASE + m], data, "Knight");
        }
    }
}

/* Activated meshes are immutable, so the reference is rebuilt only when the pose changed. */
static void deform_cpu_mesh(cpu_mesh_t *source, const nt_skin_binding_t *skin, const nt_skeletal_mat34_t *model, uint16_t joint_count) {
    if (source->reference.id != 0 && memcmp(source->pose, model, joint_count * sizeof *model) == 0) {
        return;
    }
    memcpy(source->pose, model, joint_count * sizeof *model);

    nt_skeletal_mat34_t palette[SKELETAL_SHOWCASE_MAX_PALETTE];
    nt_skin_palette_build(skin, model, joint_count, palette, SKELETAL_SHOWCASE_MAX_PALETTE);
    for (uint32_t i = 0; i < source->mesh.vertex_count; ++i) {
        const uint8_t *v = source->data + ((size_t)i * source->stride);
        const float *position = (const float *)(v + source->position);
        float *out = (float *)(source->output + ((size_t)i * source->stride) + source->position);
        out[0] = out[1] = out[2] = 0.0F;
        for (uint32_t lane = 0; lane < 4; ++lane) {
            const float weight = (float)v[source->weights + lane] / 255.0F;
            const nt_skeletal_mat34_t *matrix = &palette[v[source->joints + lane]];
            for (uint32_t row = 0; row < 3; ++row) {
                out[row] += weight * (matrix->r[row][0] * position[0] + matrix->r[row][1] * position[1] + matrix->r[row][2] * position[2] + matrix->r[row][3]);
            }
        }
    }
    nt_gfx_destroy_mesh(source->reference);
    /* 0 on a lost context; drawing skips while lost and the restore remakes it. */
    nt_mesh_desc_t mesh = source->mesh;
    mesh.vertices = source->output;
    source->reference = nt_gfx_make_mesh(&mesh);
}

/* Three rings per bone include a half-weight ring, so bending exercises blending. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void make_humanoid_mesh(cpu_mesh_t *source, bool clothes, bool local_space, const nt_skeletal_mat34_t *rest_model) {
    typedef struct {
        float position[3], uv[2];
        uint8_t joints[4], weights[4];
    } vertex_t;
    const uint32_t segments = clothes ? 6U : HUMANOID_JOINT_COUNT - 1U;
    const uint32_t vertices = segments * 24U;
    const uint32_t indices = segments * 96U;
    source->stride = sizeof(vertex_t);
    source->position = offsetof(vertex_t, position);
    source->joints = offsetof(vertex_t, joints);
    source->weights = offsetof(vertex_t, weights);
    source->size = (vertices * source->stride) + (indices * (uint32_t)sizeof(uint16_t));
    source->data = calloc(1, source->size);
    NT_ASSERT(source->data != NULL);
    source->mesh = (nt_mesh_desc_t){.vertices = source->data,
                                    .indices = source->data + ((size_t)vertices * source->stride),
                                    .streams = source->streams,
                                    .vertex_count = vertices,
                                    .index_count = indices,
                                    .stream_count = 4,
                                    .index_type = 1};
    NtStreamDesc *streams = source->streams;
    streams[0] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_POSITION};
    streams[1] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 2, .location = NT_LOC_UV0};
    streams[2] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .location = NT_LOC_JOINTS};
    streams[3] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .normalized = 1, .location = NT_LOC_WEIGHTS};
    vertex_t *v = (vertex_t *)source->data;
    uint16_t *idx = (uint16_t *)(source->data + ((size_t)vertices * source->stride));
    uint32_t segment = 0;
    for (uint16_t j = 1; j < HUMANOID_JOINT_COUNT; ++j) {
        if (clothes && j != 1 && j != 2 && j != 6 && j != 7 && j != 10 && j != 11) {
            continue;
        }
        const uint16_t parent = s_parent[j];
        float a[3];
        float direction[3];
        for (uint32_t k = 0; k < 3; ++k) {
            a[k] = rest_model[parent].r[k][3];
            direction[k] = rest_model[j].r[k][3] - a[k];
        }
        float axis[3];
        float u[3];
        float w[3];
        glm_vec3_copy(direction, axis);
        glm_vec3_normalize(axis);
        glm_vec3_cross(axis, (vec3){0, 0, 1}, u);
        glm_vec3_normalize(u);
        glm_vec3_cross(axis, u, w);
        const float radius = (j <= 4 ? 0.24F : 0.10F) * (clothes ? 1.35F : 1.0F);
        for (uint32_t ring = 0; ring < 3; ++ring) {
            for (uint32_t side = 0; side < 8; ++side) {
                vertex_t *out = &v[(segment * 24U) + (ring * 8U) + side];
                const float angle = (float)side * (2.0F * GLM_PIf / 8.0F);
                const float fraction = (float)ring * 0.5F;
                for (uint32_t k = 0; k < 3; ++k) {
                    const float authored = a[k] + (fraction * direction[k]) + (radius * ((cosf(angle) * u[k]) + (sinf(angle) * w[k])));
                    const float translation[3] = {0.3F, 0.25F, -0.2F};
                    out->position[k] = local_space ? (authored - translation[k]) / 1.25F : authored;
                }
                out->uv[0] = (float)side / 8.0F;
                out->uv[1] = fraction;
                out->joints[0] = (uint8_t)parent;
                out->joints[1] = (uint8_t)j;
                out->weights[1] = ring == 2 ? 255 : (uint8_t)(ring * 128U);
                out->weights[0] = (uint8_t)(255U - out->weights[1]);
                if (ring < 2) {
                    const uint16_t base = (uint16_t)((segment * 24U) + (ring * 8U));
                    const uint16_t x = (uint16_t)(base + side);
                    const uint16_t y = (uint16_t)(base + ((side + 1U) % 8U));
                    const uint16_t face[6] = {x, y, (uint16_t)(x + 8U), y, (uint16_t)(y + 8U), (uint16_t)(x + 8U)};
                    memcpy(idx + ((size_t)segment * 96U) + ((size_t)ring * 48U) + ((size_t)side * 6U), face, sizeof face);
                }
            }
        }
        ++segment;
    }
    NT_ASSERT(segment == segments);
}

static void init_humanoid_meshes(void) {
    nt_skeletal_mat34_t model[HUMANOID_JOINT_COUNT];
    nt_skeletal_fk(&s_humanoid, s_rest, model, 0, HUMANOID_JOINT_COUNT);
    const nt_skeletal_mat34_t clothes_space = {.r = {{1.25F, 0, 0, 0.3F}, {0, 1.25F, 0, 0.25F}, {0, 0, 1.25F, -0.2F}}};
    for (uint16_t j = 0; j < HUMANOID_JOINT_COUNT; ++j) {
        s_humanoid_remap[j] = j;
        s_humanoid_inverse[0][j] = (nt_skeletal_mat34_t){.r = {{1, 0, 0, -model[j].r[0][3]}, {0, 1, 0, -model[j].r[1][3]}, {0, 0, 1, -model[j].r[2][3]}}};
        nt_skeletal_mat34_mul(&s_humanoid_inverse[0][j], &clothes_space, &s_humanoid_inverse[1][j]);
    }
    for (uint32_t i = 0; i < 2; ++i) {
        s_humanoid_skin[i] = (nt_skin_binding_t){.rig_compat_id = s_humanoid.rig_compat_id, .remap = s_humanoid_remap, .inverse_bind = s_humanoid_inverse[i], .palette_count = HUMANOID_JOINT_COUNT};
    }
    s_humanoid_clip = (nt_skeletal_clip_t){.rig_compat_id = s_humanoid.rig_compat_id,
                                           .duration = 2.0,
                                           .base = s_rest,
                                           .blocks = &s_motion_blocks[0][0][0],
                                           .q_joint = s_motion_joints,
                                           .s_max = 1,
                                           .sample_count = 49,
                                           .joint_count = HUMANOID_JOINT_COUNT,
                                           .n_q = 6};
    for (uint32_t f = 0; f < 49; ++f) {
        const float phase = (float)f * (2.0F * GLM_PIf / 48.0F);
        for (uint32_t row = 0; row < 6; ++row) {
            const float angles[3] = {sinf(phase + (float)row) * (row < 2 ? 0.17F : 0.61F), cosf(phase) * 0.14F, sinf(phase + ((float)row * 0.7F)) * 0.31F};
            make_offset_quat(angles, s_motion_blocks[f][row]);
        }
    }
    make_humanoid_mesh(&s_cpu_mesh[RIG_HUMANOID], false, false, model);
    make_humanoid_mesh(&s_cpu_mesh[CPU_CLOTHES], true, true, model);
    make_humanoid_mesh(&s_cpu_mesh[CPU_ORDER_CLOTHES], true, false, model);
    /* The ordering clothes are never deformed on the CPU. */
    retain_cpu_output(&s_cpu_mesh[RIG_HUMANOID]);
    retain_cpu_output(&s_cpu_mesh[CPU_CLOTHES]);
    const uint32_t sources[3] = {RIG_HUMANOID, CPU_CLOTHES, CPU_ORDER_CLOTHES};
    for (uint32_t i = 0; i < 3; ++i) {
        const cpu_mesh_t *source = &s_cpu_mesh[sources[i]];
        s_procedural_mesh[i] = nt_gfx_make_mesh(&source->mesh); /* INVALID on a loss; the restore path remakes it */
    }
}

static nt_material_t make_mesh_material(nt_resource_t texture) {
    nt_material_create_desc_t desc = {
        .textures = {{.name = "u_texture", .resource = texture}},
        .texture_count = 1,
        .blend = nt_blend_opaque(),
        .cull_mode = NT_CULL_NONE,
        .depth_test = true,
        .depth_write = true,
        .label = "skeletal_surface",
    };
    return nt_material_create(&desc);
}

static nt_entity_t create_skinned_entity(float x, float y, float z) {
    const nt_entity_t e = nt_entity_create();
    const bool added = nt_transform_comp_add(e) && nt_mesh_comp_add(e) && nt_material_comp_add(e) && nt_drawable_comp_add(e) && nt_skin_comp_add(e);
    NT_ASSERT(added);
    nt_transform_comp_set_position(e, x, y, z);
    return e;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void init_mesh_scene(void) {
    nt_result_t result = nt_entity_init(&(nt_entity_desc_t){.max_entities = SHOWCASE_ENTITY_COUNT});
    NT_ASSERT(result == NT_OK);
    result = nt_transform_comp_init(&(nt_transform_comp_desc_t){.capacity = SHOWCASE_ENTITY_COUNT});
    NT_ASSERT(result == NT_OK);
    result = nt_mesh_comp_init(&(nt_mesh_comp_desc_t){.capacity = SHOWCASE_ENTITY_COUNT});
    NT_ASSERT(result == NT_OK);
    result = nt_material_comp_init(&(nt_material_comp_desc_t){.capacity = SHOWCASE_ENTITY_COUNT});
    NT_ASSERT(result == NT_OK);
    result = nt_drawable_comp_init(&(nt_drawable_comp_desc_t){.capacity = SHOWCASE_ENTITY_COUNT});
    NT_ASSERT(result == NT_OK);
    result = nt_skin_comp_init(&(nt_skin_comp_desc_t){.capacity = SHOWCASE_ENTITY_COUNT});
    NT_ASSERT(result == NT_OK);
    /* Default width = min(2048, max_texture_size): 16 palettes of 41 joints per row at 2048. */
    nt_skeletal_gpu_init(&s_skeletal_gpu, &(nt_skeletal_gpu_desc_t){.width = 0, .height = SHOWCASE_GPU_HEIGHT});
    /* Static meshes are only the CPU reference: body and clothes parts. */
    nt_mesh_renderer_init();
    nt_skinned_mesh_renderer_init();
    s_stress_layout = nt_gfx_make_instance_layout(&nt_skinned_mesh_instance_layout);
    for (uint32_t i = 0; i < KNIGHT_MESH_COUNT; ++i) {
        s_mesh_entities[i] = create_skinned_entity(0.0F, 0.0F, 0.0F);
    }
    for (uint32_t i = 0; i < SKELETAL_SHOWCASE_MAX_INSTANCES; ++i) {
        const uint32_t row = i / 16U;
        s_order_entities[i] = create_skinned_entity((float)(i % 16U) * 5.0F, 0.0F, (float)row * 5.0F);
    }
    for (uint32_t c = 0; c < MIX_CHARACTER_COUNT; ++c) {
        for (uint32_t m = 0; m < MIX_MESH_COUNT; ++m) {
            s_mix_entities[c][m] = create_skinned_entity(s_mix_positions[c][0], s_mix_positions[c][1], s_mix_positions[c][2]);
        }
    }
    for (uint32_t c = 0; c < BAKED_CROWD_MAX_NPCS; ++c) {
        float pos[3];
        baked_crowd_npc_pos(c, pos);
        for (uint32_t m = 0; m < KNIGHT_MESH_COUNT; ++m) {
            s_baked_crowd_entities[c][m] = create_skinned_entity(pos[0], pos[1], pos[2]);
        }
    }
    nt_transform_comp_update();
    init_humanoid_meshes();
    s_mesh_resource[RIG_FOX] = nt_resource_request(ASSET_MESH_SKELETAL_SHOWCASE_FOX_MESH, NT_ASSET_MESH);
    s_mesh_resource[RIG_CESIUMMAN] = nt_resource_request(ASSET_MESH_SKELETAL_SHOWCASE_CESIUMMAN_MESH, NT_ASSET_MESH);
    s_skin_resource[RIG_FOX] = nt_resource_request(ASSET_SKIN_BINDING_SKELETAL_SHOWCASE_FOX_NSKN, NT_ASSET_SKIN_BINDING);
    s_skin_resource[RIG_CESIUMMAN] = nt_resource_request(ASSET_SKIN_BINDING_SKELETAL_SHOWCASE_CESIUMMAN_NSKN, NT_ASSET_SKIN_BINDING);
    s_texture_resource[RIG_HUMANOID] = nt_resource_request(ASSET_TEXTURE_SKELETAL_SHOWCASE_WHITE_TEXTURE, NT_ASSET_TEXTURE);
    s_texture_resource[RIG_FOX] = nt_resource_request(ASSET_TEXTURE_SKELETAL_SHOWCASE_FOX_TEXTURE, NT_ASSET_TEXTURE);
    s_texture_resource[RIG_CESIUMMAN] = nt_resource_request(ASSET_TEXTURE_SKELETAL_SHOWCASE_CESIUMMAN_TEXTURE, NT_ASSET_TEXTURE);
    s_texture_resource[RIG_KNIGHT] = nt_resource_request(ASSET_TEXTURE_SKELETAL_SHOWCASE_KAYKIT_TEXTURE, NT_ASSET_TEXTURE);
    s_texture_resource[RIG_COUNT] = nt_resource_request(ASSET_TEXTURE_SKELETAL_SHOWCASE_TINT_TEXTURE, NT_ASSET_TEXTURE);
    const nt_hash64_t mix_mesh_ids[MIX_MESH_COUNT] = {
        ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_ARM_LEFT_MESH, ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_ARM_RIGHT_MESH, ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_BODY_MESH,
        ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_HEAD_MESH,     ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_LEG_LEFT_MESH,  ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_LEG_RIGHT_MESH,
    };
    for (uint32_t i = 0; i < MIX_MESH_COUNT; ++i) {
        s_mix_mesh_resource[i] = nt_resource_request(mix_mesh_ids[i], NT_ASSET_MESH);
    }
    s_knight_clothes_mesh_resource[0] = nt_resource_request(ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_HELMET_MESH, NT_ASSET_MESH);
    s_knight_clothes_mesh_resource[1] = nt_resource_request(ASSET_MESH_SKELETAL_SHOWCASE_KAYKIT_CAPE_MESH, NT_ASSET_MESH);
    s_skin_resource[RIG_KNIGHT] = nt_resource_request(ASSET_SKIN_BINDING_SKELETAL_SHOWCASE_KAYKIT_NSKN, NT_ASSET_SKIN_BINDING);
    s_knight_clothes_skin_resource = nt_resource_request(ASSET_SKIN_BINDING_SKELETAL_SHOWCASE_KAYKIT_CLOTHES_NSKN, NT_ASSET_SKIN_BINDING);
    for (uint32_t i = 0; i <= RIG_COUNT; ++i) {
        s_skin_material[i] = make_mesh_material(s_texture_resource[i]);
        s_static_material[i] = make_mesh_material(s_texture_resource[i]);
    }
    s_skin_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SKINNED_VERT, NT_ASSET_SHADER_CODE);
    s_skin_program.label = "skeletal_showcase/skin";
    s_skin_program.fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_MESH_INST_FRAG, NT_ASSET_SHADER_CODE);
    s_static_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_MESH_INST_VERT, NT_ASSET_SHADER_CODE);
    s_static_program.label = "skeletal_showcase/static";
    s_static_program.fs = s_skin_program.fs;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void restore_mesh_scene(void) {
    nt_skeletal_gpu_restore_gpu(&s_skeletal_gpu);
    nt_program_ref_drop(&s_skin_program);
    nt_program_ref_drop(&s_static_program);
    const uint32_t sources[3] = {RIG_HUMANOID, CPU_CLOTHES, CPU_ORDER_CLOTHES};
    for (uint32_t i = 0; i < 3; ++i) {
        nt_gfx_destroy_mesh(s_procedural_mesh[i]);
        const cpu_mesh_t *source = &s_cpu_mesh[sources[i]];
        /* 0 on a new loss; the next restore remakes it. */
        s_procedural_mesh[i] = nt_gfx_make_mesh(&source->mesh);
    }
    for (uint32_t i = 0; i < CPU_SOURCE_COUNT; ++i) {
        cpu_mesh_t *source = &s_cpu_mesh[i];
        if (source->reference.id != 0) {
            nt_gfx_destroy_mesh(source->reference);
            nt_mesh_desc_t mesh = source->mesh;
            mesh.vertices = source->output;
            source->reference = nt_gfx_make_mesh(&mesh);
        }
    }
}

#ifndef NT_PLATFORM_WEB
static void shutdown_mesh_scene(void) {
    nt_skinned_mesh_renderer_shutdown();
    nt_mesh_renderer_shutdown();
    nt_skeletal_bank_shutdown(&s_stress_scene.body_bank);
    nt_skeletal_bank_shutdown(&s_stress_scene.clothes_bank);
    nt_skeletal_bank_shutdown(&s_baked_crowd.body_bank);
    nt_skeletal_bank_shutdown(&s_baked_crowd.clothes_bank);
    nt_skeletal_gpu_shutdown(&s_skeletal_gpu);
    for (uint32_t i = 0; i < 3; ++i) {
        nt_gfx_destroy_mesh(s_procedural_mesh[i]);
    }
    for (uint32_t i = 0; i < CPU_SOURCE_COUNT; ++i) {
        nt_gfx_destroy_mesh(s_cpu_mesh[i].reference);
        free(s_cpu_mesh[i].data);
        free(s_cpu_mesh[i].output);
    }
    for (uint32_t i = 0; i <= RIG_COUNT; ++i) {
        nt_material_destroy(s_skin_material[i]);
        nt_material_destroy(s_static_material[i]);
    }
    nt_program_ref_drop(&s_skin_program);
    nt_program_ref_drop(&s_static_program);
    nt_skin_comp_shutdown();
    nt_drawable_comp_shutdown();
    nt_material_comp_shutdown();
    nt_mesh_comp_shutdown();
    nt_transform_comp_shutdown();
    nt_entity_shutdown();
}
#endif
// #endregion

// #region resources
static void link_programs(void) {
    if (nt_program_ref_update(&s_skin_program)) {
        for (uint32_t i = 0; i <= RIG_COUNT; ++i) {
            nt_material_set_program(s_skin_material[i], s_skin_program.program);
        }
    }
    if (nt_program_ref_update(&s_static_program)) {
        for (uint32_t i = 0; i <= RIG_COUNT; ++i) {
            nt_material_set_program(s_static_material[i], s_static_program.program);
        }
    }
    if (nt_program_ref_update(&s_sprite_program)) {
        nt_material_set_program(s_sprite_material, s_sprite_program.program);
    }
    if (nt_program_ref_update(&s_text_program)) {
        nt_material_set_program(s_text_material, s_text_program.program);
    }
}

static void try_bind_resources(void) {
    if (!s_atlas_bound && nt_resource_is_ready(s_atlas)) {
        s_white_region = nt_atlas_find_region(s_atlas, ASSET_ATLAS_REGION_SKELETAL_SHOWCASE_UI__WHITE.value);
        NT_ASSERT(s_white_region != NT_ATLAS_INVALID_REGION);
        nt_ui_set_atlas_white_region(s_ui, s_atlas, s_white_region);
        s_atlas_bound = true;
    }
    if (!s_font_bound && nt_resource_pack_state(nt_hash32_str("skeletal_showcase")) == NT_PACK_STATE_READY) {
        uint32_t size = 0;
        const uint8_t *bytes = nt_resource_entry_bytes(nt_hash32_str("skeletal_showcase"), ASSET_FONT_SKELETAL_SHOWCASE_FONT, &size);
        nt_font_fill(s_font, bytes, size);
        nt_ui_set_font(s_ui, 0U, s_font);
        s_font_bound = true;
    }
}

static void init_ui_styles(void) {
    memset(&s_button_style, 0, sizeof s_button_style);
    s_button_style.idle.scale = 1.0F;
    s_button_style.idle.opacity = 1.0F;
    s_button_style.idle.bg_tint = 0xFF1C2B42U;
    s_button_style.hover = s_button_style.idle;
    s_button_style.hover.bg_tint = 0xFF2E4C6BU;
    s_button_style.hover.scale = 1.03F;
    s_button_style.pressed = s_button_style.idle;
    s_button_style.pressed.bg_tint = 0xFF3C78A8U;
    s_button_style.pressed.scale = 0.97F;
    s_button_style.disabled = s_button_style.idle;
    s_button_style.disabled.bg_tint = 0xFF1C2B42U;
    s_button_style.disabled.opacity = 0.45F;
    s_button_style.transition_speed = 10.0F;
    s_button_style.slice9_scale = 1.0F;

    s_slider_style = nt_ui_slider_style_defaults();
    s_joint_scroll_style = nt_ui_scroll_style_defaults();
    s_joint_scroll_style.scroll_x = false;
    s_joint_scroll_style.scroll_y = true;
    s_joint_combo_style = nt_ui_dropdown_style_defaults();
    s_joint_combo_style.row_height = 28U;
    s_joint_combo_style.min_width = 250U;
    s_joint_combo_style.max_visible_rows = 8U;
    s_joint_combo_style.trigger_idle.fill = 0xFF1C2B42U;
    s_joint_combo_style.trigger_hover.fill = 0xFF2E4C6BU;
    s_joint_combo_style.trigger_pressed.fill = 0xFF3C78A8U;
    s_joint_combo_style.row_idle.fill = 0xFF1C2B42U;
    s_joint_combo_style.row_hover.fill = 0xFF2E4C6BU;
    s_joint_combo_style.row_pressed.fill = 0xFF3C78A8U;
    s_joint_combo_style.row_selected.fill = 0xFF3C78A8U;
    s_joint_combo_style.panel_fill = 0xFF152238U;
    s_scene_combo_style = s_joint_combo_style;
    s_scene_combo_style.min_width = 210U;
    s_scene_combo_style.max_visible_rows = 8U;
    const nt_atlas_region_ref_t track = nt_atlas_ref(s_atlas, ASSET_ATLAS_REGION_SKELETAL_SHOWCASE_UI_TRACK.value);
    const nt_atlas_region_ref_t fill = nt_atlas_ref(s_atlas, ASSET_ATLAS_REGION_SKELETAL_SHOWCASE_UI_FILL.value);
    const nt_atlas_region_ref_t thumb = nt_atlas_ref(s_atlas, ASSET_ATLAS_REGION_SKELETAL_SHOWCASE_UI_THUMB.value);
    s_slider_style.states[0].track = track;
    s_slider_style.states[0].fill = fill;
    s_slider_style.states[0].thumb = thumb;
    s_slider_style.states[0].track_tint = 0xFFFFFFFFU;
    s_slider_style.states[0].fill_tint = 0xFF70D0FFU;
    s_slider_style.states[0].thumb_tint = 0xFFFFFFFFU;
    for (int i = 1; i < 4; ++i) {
        s_slider_style.states[i] = s_slider_style.states[0];
    }
    s_slider_style.track_w = 175.0F;
    s_slider_style.track_h = 14.0F;
    s_slider_style.thumb_w = 22.0F;
    s_slider_style.thumb_h = 22.0F;
    s_slider_style.fill_mode = NT_UI_FILL_STRETCH;
    s_slider_style.fill_direction = NT_UI_FILL_LTR;
    s_slider_style.orientation = NT_UI_SLIDER_HORIZONTAL;
    s_slider_style.state_speed = 10.0F;
    s_slider_style.value_speed = 0.0F;

    s_checkbox_style = nt_ui_checkbox_style_defaults();
    s_checkbox_style.box_w = 22.0F;
    s_checkbox_style.box_h = 22.0F;
    s_checkbox_style.overlay_w = 18.0F;
    s_checkbox_style.overlay_h = 18.0F;
    s_checkbox_style.text_base = (nt_ui_label_style_t){.font_id = 0U, .font_size = 14.0F, .color = NT_RGBA8(215, 220, 230, 255)};
    const nt_atlas_region_ref_t box = nt_atlas_ref(s_atlas, ASSET_ATLAS_REGION_SKELETAL_SHOWCASE_UI_BOX_OFF.value);
    const nt_atlas_region_ref_t check = nt_atlas_ref(s_atlas, ASSET_ATLAS_REGION_SKELETAL_SHOWCASE_UI_CHECKMARK.value);
    s_checkbox_style.unchecked[NT_UI_CB_IDLE].box = box;
    s_checkbox_style.checked[NT_UI_CB_IDLE].box = box;
    s_checkbox_style.checked[NT_UI_CB_IDLE].check = check;
    s_checkbox_style.checked[NT_UI_CB_IDLE].check_tint = 0xFF7CE08CU;
    s_checkbox_style.unchecked[NT_UI_CB_DISABLED].opacity = 0.45F;
    s_checkbox_style.checked[NT_UI_CB_DISABLED].opacity = 0.45F;
}
// #endregion

// #region ui
static const nt_ui_label_style_t *label_style(float size, uint32_t color) {
    static nt_ui_label_style_t style;
    style = (nt_ui_label_style_t){.font_id = 0U, .font_size = size, .color = color};
    return &style;
}

static bool text_button(uint32_t id, const char *text, bool active) {
    const Clay_ElementDeclaration decl = {
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(25)}, .padding = CLAY_PADDING_ALL(3), .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}};
    nt_ui_button_style_t style = s_button_style;
    const uint32_t color = active ? NT_RGBA8(100, 170, 230, 255) : NT_RGBA8(215, 220, 230, 255);
    bool clicked = false;
    nt_ui_button_begin(s_ui, NT_UI_DATA_LAYER(3), id, &style, &decl, true);
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, &(nt_ui_label_style_t){.font_id = 0U, .font_size = 14.0F, .color = color});
    clicked = nt_ui_button_end(s_ui);
    return clicked;
}

static bool text_button_fixed(uint32_t id, const char *text, bool active, float width, float height) {
    const Clay_ElementDeclaration decl = {
        .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)}, .padding = CLAY_PADDING_ALL(3), .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
    };
    nt_ui_button_style_t style = s_button_style;
    const uint32_t color = active ? NT_RGBA8(100, 170, 230, 255) : NT_RGBA8(215, 220, 230, 255);
    nt_ui_button_begin(s_ui, NT_UI_DATA_LAYER(3), id, &style, &decl, true);
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, &(nt_ui_label_style_t){.font_id = 0U, .font_size = 14.0F, .color = color});
    return nt_ui_button_end(s_ui);
}

static void cancel_scene_input(void) {
    s_shell_stage_drag = false;
    s_shell_stage_pan = false;
}

static void declare_header(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(48)},
                     .layoutDirection = CLAY_LEFT_TO_RIGHT,
                     .childGap = 8,
                     .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER},
                     .padding = CLAY_PADDING_ALL(8)},
          .backgroundColor = {25.0F, 35.0F, 54.0F, 245.0F}}) {
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Neotolis Skeletal Showcase", &(nt_ui_label_style_t){.font_id = 0U, .font_size = 22.0F, .color = NT_RGBA8(240, 246, 255, 255)});
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Scene", label_style(13.0F, NT_RGBA8(160, 180, 205, 255)));
        char scene_preview[96];
        (void)snprintf(scene_preview, sizeof scene_preview, "%s v", s_scene_registry[s_active_scene].title);
        if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("shell/scene_combo"), scene_preview, &s_scene_combo_style)) {
            for (uint32_t scene_index = 0U; scene_index < (uint32_t)SKELETAL_SCENE_COUNT; ++scene_index) {
                if (nt_ui_combo_selectable(s_ui, scene_index, s_scene_registry[scene_index].title, (int)scene_index == s_active_scene)) {
                    switch_scene((int)scene_index);
                }
            }
            nt_ui_combo_end(s_ui);
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(1, 1), CLAY_SIZING_FIXED(1)}}}) {}
        if (text_button_fixed(nt_ui_id("shell/controls"), s_show_controls ? "Hide controls" : "Show controls", false, 132.0F, 32.0F)) {
            s_show_controls = !s_show_controls;
            cancel_scene_input();
        }
    }
}

/* Imported skeletons carry only joint_id hashes; the humanoid keeps its names. */
static const char *joint_name(uint32_t j, char *buf, size_t size) {
    if (s_skeleton_scene.rig_source == RIG_HUMANOID) {
        return s_joint_names[j];
    }
    (void)snprintf(buf, size, "j%02u %08X", (unsigned)j, (unsigned)s_skeleton_scene.view->joint_id[j]);
    return buf;
}

static void declare_rig_combo(void) {
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Rig", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    char rig_preview[64];
    (void)snprintf(rig_preview, sizeof rig_preview, "%s v", s_rig_names[s_skeleton_scene.rig_source]);
    if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("skeleton/rig_combo"), rig_preview, &s_scene_combo_style)) {
        for (uint32_t rig = 0; rig < (uint32_t)RIG_COUNT; ++rig) {
            if (nt_ui_combo_selectable(s_ui, rig, s_rig_names[rig], rig == (uint32_t)s_skeleton_scene.rig_source) && rig != (uint32_t)s_skeleton_scene.rig_source) {
                select_rig((rig_source_t)rig);
            }
        }
        nt_ui_combo_end(s_ui);
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_pose_controls(const nt_skeletal_skeleton_t *skel) {
    const bool sliders_enabled = !s_skip_scene_interaction_this_frame;
    char name_buf[32];
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Pose actions", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 5}}) {
        if (text_button_fixed(nt_ui_id("skeleton/rest"), "Rest", false, 76.0F, 32.0F)) {
            set_rest_pose();
        }
        if (text_button_fixed(nt_ui_id("skeleton/test"), "Test", false, 76.0F, 32.0F)) {
            set_test_pose();
        }
    }
    if (text_button(nt_ui_id("skeleton/axes"), s_skeleton_scene.show_axes ? "Axes: on" : "Axes: off", s_skeleton_scene.show_axes)) {
        s_skeleton_scene.show_axes = !s_skeleton_scene.show_axes;
    }
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Selected joint", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    char joint_preview[64];
    (void)snprintf(joint_preview, sizeof joint_preview, "%s v", joint_name((uint32_t)s_skeleton_scene.selected_joint, name_buf, sizeof name_buf));
    if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("skeleton/joint_combo"), joint_preview, &s_joint_combo_style)) {
        for (uint32_t j = 0; j < skel->joint_count; ++j) {
            char joint_label[48];
            int depth = 0;
            uint16_t ancestor = skel->parent[j];
            while (ancestor != NT_SKELETAL_NO_PARENT) {
                ++depth;
                ancestor = skel->parent[ancestor];
            }
            (void)snprintf(joint_label, sizeof joint_label, "%*s%s", depth * 2, "", joint_name(j, name_buf, sizeof name_buf));
            if (nt_ui_combo_selectable(s_ui, j, joint_label, (int)j == s_skeleton_scene.selected_joint)) {
                s_skeleton_scene.selected_joint = (int)j;
            }
        }
        nt_ui_combo_end(s_ui);
    }
    const nt_skeletal_mat34_t *m = &s_skeleton_scene.model[s_skeleton_scene.selected_joint];
    const uint16_t parent = skel->parent[s_skeleton_scene.selected_joint];
    char buf[160];
    (void)snprintf(buf, sizeof buf, "Joint: %s", joint_name((uint32_t)s_skeleton_scene.selected_joint, name_buf, sizeof name_buf));
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), buf, label_style(18.0F, NT_RGBA8(240, 246, 255, 255)));
    (void)snprintf(buf, sizeof buf, "Parent: %s", parent == NT_SKELETAL_NO_PARENT ? "none" : joint_name(parent, name_buf, sizeof name_buf));
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), buf, label_style(13.0F, NT_RGBA8(175, 185, 205, 255)));
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Local rotation offset (degrees)", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    static const char *const axes[3] = {"X", "Y", "Z"};
    static const uint32_t angle_ids[3] = {0xD31A7E21U, 0x8C42B917U, 0xF0643AC5U};
    for (int axis = 0; axis < 3; ++axis) {
        float degrees = s_skeleton_scene.angles[s_skeleton_scene.selected_joint][axis] * 57.2957795F;
        char label[32];
        (void)snprintf(label, sizeof label, "%s %+03.0f deg", axes[axis], (double)degrees);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), label, label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
        (void)nt_ui_slider_float(s_ui, NT_UI_DATA_LAYER(3), 4, angle_ids[axis], NULL, &degrees, -180.0F, 180.0F, 1.0F, &s_slider_style,
                                 &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)}}}, sliders_enabled);
        s_skeleton_scene.angles[s_skeleton_scene.selected_joint][axis] = degrees * 0.0174532925F;
    }
    (void)snprintf(buf, sizeof buf, "Model position: (%.2f, %.2f, %.2f)", (double)m->r[0][3], (double)m->r[1][3], (double)m->r[2][3]);
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), buf, label_style(13.0F, NT_RGBA8(220, 225, 235, 255)));
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Model matrix (3x4)", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    for (int row = 0; row < 3; ++row) {
        (void)snprintf(buf, sizeof buf, "[% .3f % .3f % .3f % .3f]", (double)m->r[row][0], (double)m->r[row][1], (double)m->r[row][2], (double)m->r[row][3]);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), buf, label_style(11.0F, NT_RGBA8(190, 200, 220, 255)));
    }
}

static void declare_properties(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 8}}) {
        declare_rig_combo();
        if (s_skeleton_scene.view != NULL) {
            declare_pose_controls(s_skeleton_scene.view);
        } else {
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "loading...", label_style(14.0F, NT_RGBA8(255, 200, 120, 255)));
        }
    }
}

static void declare_player_rig_combo(skinned_scene_state_t *scene) {
    character_player_t *p = &scene->player;
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Character", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    char rig_preview[64];
    (void)snprintf(rig_preview, sizeof rig_preview, "%s v", s_rig_names[p->rig]);
    if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("player/rig_combo"), rig_preview, &s_scene_combo_style)) {
        for (uint32_t rig = RIG_HUMANOID; rig < (uint32_t)RIG_COUNT; ++rig) {
            if (nt_ui_combo_selectable(s_ui, rig, s_rig_names[rig], rig == (uint32_t)p->rig) && rig != (uint32_t)p->rig) {
                player_select_rig(p, (rig_source_t)rig);
            }
        }
        nt_ui_combo_end(s_ui);
    }
}

/* Lists the loaded clips made for the selected rig. */
static void declare_player_clip_combo(skinned_scene_state_t *scene) {
    character_player_t *p = &scene->player;
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Clip", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    char clip_preview[64];
    (void)snprintf(clip_preview, sizeof clip_preview, "%s v", p->clip >= 0 ? s_clips[p->clip].name : "none");
    if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("player/clip_combo"), clip_preview, &s_joint_combo_style)) {
        for (int i = 0; i < CLIP_COUNT; ++i) {
            const nt_skeletal_clip_t *view = player_clip_view(i);
            if (view == NULL) {
                continue;
            }
            if (view->rig_compat_id.value != p->skel->rig_compat_id.value) {
                continue;
            }
            if (nt_ui_combo_selectable(s_ui, (uint32_t)i, s_clips[i].name, i == p->clip) && i != p->clip) {
                player_select_clip(p, i, view);
            }
        }
        nt_ui_combo_end(s_ui);
    }
}

static void declare_player_transport(character_player_t *p) {
    const bool enabled = !s_skip_scene_interaction_this_frame;
    char buf[96];
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Transport", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
    CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 5}}) {
        if (!s_cpu_reference && text_button_fixed(nt_ui_id("player/play"), p->paused ? "Play" : "Pause", !p->paused, 76.0F, 32.0F)) {
            p->paused = !p->paused;
        }
        if (text_button_fixed(nt_ui_id("player/step"), "Step", false, 76.0F, 32.0F)) {
            player_step(p);
        }
    }
    (void)snprintf(buf, sizeof buf, "%s  %.3f / %.3f s", p->clip >= 0 ? s_clips[p->clip].name : "no clip", p->track.time, p->track.duration);
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), buf, label_style(14.0F, NT_RGBA8(240, 246, 255, 255)));
    /* The slider scrubs sample indices; a drag pauses so the clock and the drag do not fight. */
    const int last_frame = p->clip_view != NULL ? clip_last_frame(p) : 0;
    int frame = p->clip_view != NULL ? player_frame(p) : 0;
    if (nt_ui_slider_int(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("player/time"), NULL, &frame, 0, last_frame > 0 ? last_frame : 1, 1, &s_slider_style,
                         &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)}}}, enabled && last_frame > 0)) {
        p->paused = true;
        player_seek_frame(p, frame);
    }
    (void)snprintf(buf, sizeof buf, "Speed x%.2f", (double)p->speed_mag);
    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), buf, label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
    (void)nt_ui_slider_float(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("player/speed"), NULL, &p->speed_mag, 0.0F, 2.0F, 0.05F, &s_slider_style,
                             &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)}}}, enabled);
    const Clay_ElementDeclaration check_row = {.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(30)}}};
    CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 16}}) {
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("player/loop"), "Loop", &p->loop, &s_checkbox_style, &check_row, enabled);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("player/reverse"), "Reverse", &p->reverse, &s_checkbox_style, &check_row, enabled);
    }
}

static void skinned_declare_controls(void) {
    character_player_t *p = &s_skinned_scene.player;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 8}}) {
        declare_player_rig_combo(&s_skinned_scene);
        if (p->skel != NULL) {
            declare_player_clip_combo(&s_skinned_scene);
            declare_player_transport(p);
        }
        const Clay_ElementDeclaration row = {.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(30)}}};
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("skinned/reference"), "CPU reference (pauses)", &s_cpu_reference, &s_checkbox_style, &row, true);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("skinned/bones"), p->rig == RIG_HUMANOID ? "Bones & marker" : "Bones", &s_show_bones, &s_checkbox_style, &row, true);
        if (p->rig == RIG_HUMANOID) {
            (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("skinned/independent"), "Independent clothes", &s_independent_clothes, &s_checkbox_style, &row, true);
        }
        if (p->rig == RIG_KNIGHT) {
            (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("skinned/explode"), "Explode 8 meshes", &s_explode_knight, &s_checkbox_style, &row, true);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "2 bindings (6 body + 2 clothes) on 1 pose", label_style(11.0F, NT_RGBA8(160, 180, 205, 255)));
        }
    }
}

static void ordering_declare_controls(void) {
    char text[128];
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 8}}) {
        (void)snprintf(text, sizeof text, "Instances: %d", s_order_count);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(14, NT_RGBA8(145, 215, 255, 255)));
        if (nt_ui_slider_int(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("ordering/count"), NULL, &s_order_count, 1, SKELETAL_SHOWCASE_MAX_INSTANCES, 1, &s_slider_style,
                             &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)}}}, !s_skip_scene_interaction_this_frame)) {
            s_fit_pending = true;
        }
        if (nt_ui_combo_begin(s_ui, NULL, 4, nt_ui_id("ordering/mode"), s_order_names[s_order_mode], &s_joint_combo_style)) {
            for (uint32_t i = 0; i < 3; ++i) {
                if (nt_ui_combo_selectable(s_ui, i, s_order_names[i], i == (uint32_t)s_order_mode)) {
                    s_order_mode = (int)i;
                }
            }
            nt_ui_combo_end(s_ui);
        }
        const Clay_ElementDeclaration row = {.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(30)}}};
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("ordering/shared"), "Shared binding", &s_order_shared, &s_checkbox_style, &row, true);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("ordering/passes"), "Two passes", &s_order_two_passes, &s_checkbox_style, &row, true);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("ordering/paused"), "Pause", &s_order_paused, &s_checkbox_style, &row, true);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Last completed frame", label_style(14, NT_RGBA8(145, 215, 255, 255)));
        for (uint32_t pass = 0; pass < s_order_stats.passes; ++pass) {
            (void)snprintf(text, sizeof text, "Pass %u: draws %u / expected %u", pass + 1U, s_order_stats.draws[pass], s_order_stats.expected[pass]);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12, NT_RGBA8(240, 246, 255, 255)));
            (void)snprintf(text, sizeof text, "Instances drawn: %u", s_order_stats.instances[pass]);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12, NT_RGBA8(190, 205, 225, 255)));
        }
        (void)snprintf(text, sizeof text, "Palette builds: %u", s_order_stats.palettes);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12, NT_RGBA8(190, 205, 225, 255)));
        (void)snprintf(text, sizeof text, "Palette bytes: %u", s_order_stats.palettes * HUMANOID_JOINT_COUNT * 48U);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12, NT_RGBA8(190, 205, 225, 255)));
        const uint32_t gpu_w = (uint32_t)s_skeletal_gpu.width;
        const uint32_t palettes_per_row = gpu_w / (3U * HUMANOID_JOINT_COUNT);
        const uint32_t palette_rows = (palettes_per_row > 0U) ? ((s_order_stats.palettes + palettes_per_row - 1U) / palettes_per_row) : 0U;
        (void)snprintf(text, sizeof text, "Upload bytes: %u", palette_rows * gpu_w * 16U);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12, NT_RGBA8(190, 205, 225, 255)));
    }
}

static uint32_t stress_max_chars_for_gpu(void) {
    if (s_skeletal_gpu.staging == NULL || s_stress_scene.body_skin == NULL || s_stress_scene.clothes_skin == NULL) {
        return STRESS_MAX_CHARS;
    }
    const uint32_t max_p = (s_stress_scene.body_skin->palette_count > s_stress_scene.clothes_skin->palette_count) ? (uint32_t)s_stress_scene.body_skin->palette_count
                                                                                                                  : (uint32_t)s_stress_scene.clothes_skin->palette_count;
    const uint32_t fpr = (max_p > 0U) ? ((uint32_t)s_skeletal_gpu.width / (3U * max_p)) : 0U;
    const uint32_t cap = (fpr * (uint32_t)s_skeletal_gpu.height) / 2U;
    return cap < STRESS_MAX_CHARS ? cap : STRESS_MAX_CHARS;
}

static uint32_t stress_max_chars(void) { return s_stress_scene.mode == STRESS_MODE_CPU ? stress_max_chars_for_gpu() : STRESS_MAX_CHARS; }

static uint32_t bank_texture_bytes(const nt_skeletal_bank_t *bank, nt_texture_format_t format) {
    const uint32_t bpt = format == NT_TEXTURE_FORMAT_RGBA16F ? 8U : 16U;
    return (uint32_t)bank->width * (uint32_t)bank->height * bpt;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void baked_crowd_declare_controls(void) {
    char text[160];
    const bool enabled = !s_skip_scene_interaction_this_frame;
    const Clay_ElementDeclaration row = {.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(28)}}};
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 8}}) {
        (void)snprintf(text, sizeof text, "NPCs: %d (Knight 8 meshes)", s_baked_crowd.count);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(145, 215, 255, 255)));
        if (nt_ui_slider_int(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("baked_crowd/count"), NULL, &s_baked_crowd.count, 1, (int)BAKED_CROWD_MAX_NPCS, 1, &s_slider_style,
                             &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(28)}}}, enabled)) {
            baked_crowd_layout_entities();
            baked_crowd_sync_assignments(true);
            s_fit_pending = true;
        }
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Path (preserves phase)", label_style(12.0F, NT_RGBA8(145, 215, 255, 255)));
        if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("baked_crowd/mode"), s_crowd_play_names[s_baked_crowd.play_mode], &s_joint_combo_style)) {
            for (uint32_t i = 0; i < CROWD_PLAY_COUNT; ++i) {
                if (nt_ui_combo_selectable(s_ui, i, s_crowd_play_names[i], i == (uint32_t)s_baked_crowd.play_mode) && i != (uint32_t)s_baked_crowd.play_mode) {
                    s_baked_crowd.play_mode = (crowd_play_mode_t)i;
                    baked_crowd_sync_assignments(true);
                }
            }
            nt_ui_combo_end(s_ui);
        }
        const bool is_fp16 = s_baked_crowd.format == NT_TEXTURE_FORMAT_RGBA16F;
        if (text_button_fixed(nt_ui_id("baked_crowd/format"), is_fp16 ? "Format: RGBA16F" : "Format: RGBA32F", is_fp16, 148.0F, 30.0F)) {
            s_baked_crowd.format = is_fp16 ? NT_TEXTURE_FORMAT_RGBA32F : NT_TEXTURE_FORMAT_RGBA16F;
        }
        if (nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("baked_crowd/npc0_cpu"), "NPC #0 on CPU", &s_baked_crowd.npc0_cpu, &s_checkbox_style, &row, enabled)) {
            baked_crowd_sync_assignments(true);
        }
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("baked_crowd/culling"), "Radius culling", &s_baked_crowd.culling, &s_checkbox_style, &row, enabled);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("baked_crowd/paused"), "Pause", &s_baked_crowd.paused, &s_checkbox_style, &row, enabled);

        const uint32_t bank_bytes = bank_texture_bytes(&s_baked_crowd.body_bank, s_baked_crowd.baked_format) + bank_texture_bytes(&s_baked_crowd.clothes_bank, s_baked_crowd.baked_format);
        const uint32_t bank_frames = s_baked_crowd.body_bank.frame_count + s_baked_crowd.clothes_bank.frame_count;
        const bool ready = nt_gfx_texture_ready(s_baked_crowd.body_bank.texture) && nt_gfx_texture_ready(s_baked_crowd.clothes_bank.texture);
        const char *fmt_label = "NONE";
        if (s_baked_crowd.baked_format == NT_TEXTURE_FORMAT_RGBA16F) {
            fmt_label = "RGBA16F";
        } else if (s_baked_crowd.baked_format == NT_TEXTURE_FORMAT_RGBA32F) {
            fmt_label = "RGBA32F";
        }
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Bank (2x7 clips)", label_style(13.0F, NT_RGBA8(145, 215, 255, 255)));
        (void)snprintf(text, sizeof text, "Fmt: %s  Ready: %s", fmt_label, ready ? "yes" : "no");
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(240, 246, 255, 255)));
        (void)snprintf(text, sizeof text, "VRAM: %.1f KiB  Frames: %u", (double)bank_bytes / 1024.0, bank_frames);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
        if (!nt_example_frames_on()) {
            (void)snprintf(text, sizeof text, "Bake: %.2f ms  Prep: %.3f ms", s_baked_crowd.bank_bake_ms, s_baked_crowd.prep_ms);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
        }
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Crowd Metrics", label_style(13.0F, NT_RGBA8(145, 215, 255, 255)));
        (void)snprintf(text, sizeof text, "Visible: %u (Baked %u / CPU %u)", s_baked_crowd.visible, s_baked_crowd.baked_vis, s_baked_crowd.cpu_vis);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(240, 246, 255, 255)));
        (void)snprintf(text, sizeof text, "Culled: %u  Draws: %u  Inst: %u", s_baked_crowd.culled, s_baked_crowd.draws, s_baked_crowd.instances);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
        (void)snprintf(text, sizeof text, "Palette up: %.1f KiB  Inst up: %.1f KiB", (double)s_baked_crowd.palette_upload_bytes / 1024.0, (double)s_baked_crowd.instance_upload_bytes / 1024.0);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
    }
}

static void format_stress_gpu_time(char *text, size_t capacity) {
#if !NT_GFX_GPU_TIMING_ENABLED
    (void)snprintf(text, capacity, "off (build flag)");
#else
    if (!nt_gfx_is_gpu_timing_supported()) {
        (void)snprintf(text, capacity, "unsupported");
    } else if (s_stress_scene.gpu_ms < 0.0) {
        (void)snprintf(text, capacity, "pending");
    } else {
        (void)snprintf(text, capacity, "%.3f ms", s_stress_scene.gpu_ms);
    }
#endif
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void stress_declare_controls(void) {
    char text[128];
    const bool enabled = !s_skip_scene_interaction_this_frame;
    const Clay_ElementDeclaration row = {.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(28)}}};
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 6}}) {
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Path", label_style(12.0F, NT_RGBA8(145, 215, 255, 255)));
        if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("stress/mode"), s_stress_mode_names[s_stress_scene.mode], &s_joint_combo_style)) {
            for (uint32_t i = 0; i < STRESS_MODE_COUNT; ++i) {
                if (nt_ui_combo_selectable(s_ui, i, s_stress_mode_names[i], i == (uint32_t)s_stress_scene.mode) && i != (uint32_t)s_stress_scene.mode) {
                    s_stress_scene.mode = (stress_mode_t)i;
                    const int next_max = (int)stress_max_chars();
                    if (next_max > 0 && s_stress_scene.count > next_max) {
                        s_stress_scene.count = next_max;
                        s_fit_pending = true;
                    }
                }
            }
            nt_ui_combo_end(s_ui);
        }
        const bool is_baked = s_stress_scene.mode != STRESS_MODE_CPU;
        const int max_chars = (int)stress_max_chars();
        if (max_chars > 0 && s_stress_scene.count > max_chars) {
            s_stress_scene.count = max_chars;
            s_fit_pending = true;
        }
        if (is_baked) {
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Nearest LOD", label_style(12.0F, NT_RGBA8(145, 215, 255, 255)));
            if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("stress/lod"), s_stress_lod_names[s_stress_scene.lod], &s_joint_combo_style)) {
                for (uint32_t i = 0; i < STRESS_LOD_COUNT; ++i) {
                    if (nt_ui_combo_selectable(s_ui, i, s_stress_lod_names[i], i == (uint32_t)s_stress_scene.lod) && i != (uint32_t)s_stress_scene.lod) {
                        s_stress_scene.lod = (stress_lod_t)i;
                    }
                }
                nt_ui_combo_end(s_ui);
            }
        }
        (void)snprintf(text, sizeof text, "Characters: %d / %d", s_stress_scene.count, max_chars);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(145, 215, 255, 255)));
        if (nt_ui_slider_int(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("stress/count"), NULL, &s_stress_scene.count, 1, max_chars > 1 ? max_chars : 2, 1, &s_slider_style,
                             &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)}}}, enabled && max_chars > 1)) {
            s_fit_pending = true;
        }
        /* Exact count presets make WebGL2 and phone runs reproducible without CLI flags. */
        static const int k_presets[6] = {100, 256, 512, 1024, 1536, 2048};
        static const char *const k_preset_labels[6] = {"100", "256", "512", "1024", "1536", "2048"};
        for (int r = 0; r < 2; ++r) {
            CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 4}}) {
                for (int c = 0; c < 3; ++c) {
                    const int idx = (r * 3) + c;
                    const int v = k_presets[idx];
                    if (v <= max_chars && text_button_fixed(nt_ui_fmix_id(nt_ui_id("stress/preset"), (uint32_t)idx), k_preset_labels[idx], s_stress_scene.count == v, 78.0F, 24.0F)) {
                        s_stress_scene.count = v;
                        s_fit_pending = true;
                    }
                }
            }
        }
        (void)snprintf(text, sizeof text, "Passes: %d", s_stress_scene.passes);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(145, 215, 255, 255)));
        (void)nt_ui_slider_int(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("stress/passes"), NULL, &s_stress_scene.passes, 1, (int)STRESS_MAX_PASSES, 1, &s_slider_style,
                               &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)}}}, enabled);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("stress/culling"), "Radius culling", &s_stress_scene.culling, &s_checkbox_style, &row, enabled);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("stress/paused"), "Pause", &s_stress_scene.paused, &s_checkbox_style, &row, enabled);
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("stress/vp16"), "16x16 viewport", &s_stress_scene.viewport_small, &s_checkbox_style, &row, enabled);

        (void)snprintf(text, sizeof text, "Metrics (%s)", s_stress_mode_names[s_stress_scene.mode]);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(13.0F, NT_RGBA8(145, 215, 255, 255)));
        (void)snprintf(text, sizeof text, "Visible: %u  Culled: %u", s_stress_scene.visible, s_stress_scene.culled);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(240, 246, 255, 255)));
        /* Hide live wall-clock timings under --frames so pixel checksums stay deterministic. */
        if (!nt_example_frames_on()) {
            const double fps = s_stress_scene.frame_ms > 0.0 ? 1000.0 / s_stress_scene.frame_ms : 0.0;
            (void)snprintf(text, sizeof text, "Frame:  %.1f ms (%.0f FPS)", s_stress_scene.frame_ms, fps);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(240, 246, 255, 255)));
            if (!is_baked) {
                const double joints_total = (double)s_stress_scene.visible * (s_stress_scene.skel != NULL ? (double)s_stress_scene.skel->joint_count : 41.0);
                const double entries_total = (double)s_stress_scene.palette_entries;
                const double sample_ns = joints_total > 0.0 ? (s_stress_scene.sample_ms * 1e6) / joints_total : 0.0;
                const double fk_ns = joints_total > 0.0 ? (s_stress_scene.fk_ms * 1e6) / joints_total : 0.0;
                const double pal_ns = entries_total > 0.0 ? (s_stress_scene.palette_ms * 1e6) / entries_total : 0.0;
                (void)snprintf(text, sizeof text, "Sample: %.3f ms (%.1f ns/j)", s_stress_scene.sample_ms, sample_ns);
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
                (void)snprintf(text, sizeof text, "FK:     %.3f ms (%.1f ns/j)", s_stress_scene.fk_ms, fk_ns);
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
                (void)snprintf(text, sizeof text, "Palette+pack: %.3f ms (%.1f ns/e)", s_stress_scene.palette_ms, pal_ns);
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
                (void)snprintf(text, sizeof text, "Flush:  %.3f ms", s_stress_scene.flush_ms);
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
            } else {
                const double lookup_ns = s_stress_scene.visible > 0U ? (s_stress_scene.lookup_pack_ms * 1e6) / (double)s_stress_scene.visible : 0.0;
                (void)snprintf(text, sizeof text, "Lookup+pack: %.3f ms (%.0f ns/c)", s_stress_scene.lookup_pack_ms, lookup_ns);
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
                (void)snprintf(text, sizeof text, "Bank bake (2x7 clips): %.2f ms", s_stress_scene.bank_bake_ms);
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
            }
            char gpu_buf[48];
            format_stress_gpu_time(gpu_buf, sizeof gpu_buf);
            (void)snprintf(text, sizeof text, "GPU timer: %s", gpu_buf);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
        }
        (void)snprintf(text, sizeof text, "Draws: %u  Instances: %u", s_stress_scene.draws, s_stress_scene.instances);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
        (void)snprintf(text, sizeof text, "Palette up: %.1f KiB  Inst up: %.1f KiB", (double)s_stress_scene.palette_upload_bytes / 1024.0, (double)s_stress_scene.instance_upload_bytes / 1024.0);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
        if (!is_baked) {
            (void)snprintf(text, sizeof text, "Palettes: %u  Row occ: %.1f%%", s_stress_scene.palettes, (double)s_stress_scene.occupancy_pct);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
            const uint32_t gpu_buf_bytes = (uint32_t)s_skeletal_gpu.width * (uint32_t)s_skeletal_gpu.height * 16U;
            (void)snprintf(text, sizeof text, "Resident CPU+GPU: %.1f MiB", (double)(gpu_buf_bytes * 2U) / (1024.0 * 1024.0));
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(160, 180, 205, 255)));
        } else {
            (void)snprintf(text, sizeof text, "Fetch 1x: %u  2x: %u", s_stress_scene.single_fetch_count, s_stress_scene.dual_fetch_count);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(190, 205, 225, 255)));
            const uint32_t b_bytes = bank_texture_bytes(&s_stress_scene.body_bank, s_stress_scene.baked_format) + bank_texture_bytes(&s_stress_scene.clothes_bank, s_stress_scene.baked_format);
            (void)snprintf(text, sizeof text, "Resident 2 banks: %.1f KiB (0 CPU)", (double)b_bytes / 1024.0);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(160, 180, 205, 255)));
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void mixing_declare_controls(void) {
    char text[160];
    const bool enabled = !s_skip_scene_interaction_this_frame;
    const Clay_ElementDeclaration row = {.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(30)}}};
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 8}}) {
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Mode", label_style(13.0F, NT_RGBA8(120, 205, 255, 255)));
        if (nt_ui_combo_begin(s_ui, NULL, 4U, nt_ui_id("mixing/mode"), s_mixing_mode_names[s_mixing_scene.mode], &s_joint_combo_style)) {
            for (uint32_t i = 0; i < MIX_MODE_COUNT; ++i) {
                if (nt_ui_combo_selectable(s_ui, i, s_mixing_mode_names[i], i == (uint32_t)s_mixing_scene.mode) && i != (uint32_t)s_mixing_scene.mode) {
                    mixing_set_mode((mixing_mode_t)i);
                }
            }
            nt_ui_combo_end(s_ui);
        }
        CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 5}}) {
            if (text_button_fixed(nt_ui_id("mixing/play"), s_mixing_scene.paused ? "Play" : "Pause", !s_mixing_scene.paused, 76.0F, 32.0F)) {
                s_mixing_scene.paused = !s_mixing_scene.paused;
            }
            if (text_button_fixed(nt_ui_id("mixing/reset"), "Reset demo", false, 102.0F, 32.0F)) {
                mixing_reset();
            }
        }
        (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("mixing/sources"), "Show sources", &s_mixing_scene.show_sources, &s_checkbox_style, &row, enabled);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), s_mixing_scene.show_sources ? "Sources: on" : "Sources: off", label_style(11.0F, NT_RGBA8(160, 180, 205, 255)));
        (void)snprintf(text, sizeof text, "Transition %.2f s", (double)s_mixing_scene.transition_duration);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
        (void)nt_ui_slider_float(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("mixing/duration"), NULL, &s_mixing_scene.transition_duration, 0.0F, 2.0F, 0.05F, &s_slider_style,
                                 &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)}}}, enabled);
        switch (s_mixing_scene.mode) {
        case MIX_MODE_CROSSFADE:
            CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 5}}) {
                if (text_button_fixed(nt_ui_id("mixing/run_jump"), "Run -> Jump", false, 106.0F, 32.0F) && mixing_ready()) {
                    mixing_pair(MIX_CLIP_RUN, MIX_CLIP_JUMP);
                }
                if (text_button_fixed(nt_ui_id("mixing/idle_run"), "Idle -> Run", false, 100.0F, 32.0F) && mixing_ready()) {
                    mixing_pair(MIX_CLIP_IDLE, MIX_CLIP_RUN);
                }
            }
            CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 5}}) {
                if (text_button_fixed(nt_ui_id("mixing/run_death"), "Run -> Death", false, 106.0F, 32.0F) && mixing_ready()) {
                    mixing_pair(MIX_CLIP_RUN, MIX_CLIP_DEATH);
                }
                const bool can_get_up = mixing_ready() && mixing_can_get_up();
                if (text_button_fixed(nt_ui_id("mixing/get_up"), "Get up", can_get_up, 100.0F, 32.0F) && can_get_up) {
                    mixing_fallen_to_stand();
                }
            }
            break;
        case MIX_MODE_BLEND_SPACE:
            (void)snprintf(text, sizeof text, "Speed %.2f", (double)s_mixing_scene.blend);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
            (void)nt_ui_slider_float(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("mixing/blend"), NULL, &s_mixing_scene.blend, 0.0F, 1.0F, 0.01F, &s_slider_style,
                                     &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)}}}, enabled);
            (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("mixing/three_cycles"), "Idle / walk / run", &s_mixing_scene.three_cycles, &s_checkbox_style, &row, enabled);
            (void)snprintf(text, sizeof text, "phase %.8f", (double)s_mixing_scene.phase);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
            break;
        case MIX_MODE_PARTIAL_BODY:
            (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("mixing/strict"), "Strict upper-body isolation", &s_mixing_scene.strict_partial, &s_checkbox_style, &row, enabled);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), s_mixing_scene.strict_partial ? "Lower 0 / upper 1 action" : "Action weight: lower 0.25 / upper 3",
                        label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
            break;
        case MIX_MODE_OVERRIDE:
            (void)snprintf(text, sizeof text, "Base gain scale %.2f", (double)s_mixing_scene.base_gain_scale);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
            (void)nt_ui_slider_float(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("mixing/base_gain"), NULL, &s_mixing_scene.base_gain_scale, 0.25F, 2.0F, 0.05F, &s_slider_style,
                                     &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)}}}, enabled);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Upper-body override alpha: 0.80", label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
            break;
        case MIX_MODE_INTERRUPTION:
            CLAY({.layout = {.layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 5}}) {
                if (text_button_fixed(nt_ui_id("mixing/to_idle"), "Idle", false, 62.0F, 32.0F)) {
                    mixing_request_interruption(MIX_CLIP_IDLE);
                }
                if (text_button_fixed(nt_ui_id("mixing/to_run"), "Run", false, 62.0F, 32.0F)) {
                    mixing_request_interruption(MIX_CLIP_RUN);
                }
                if (text_button_fixed(nt_ui_id("mixing/to_jump"), "Jump", false, 62.0F, 32.0F)) {
                    mixing_request_interruption(MIX_CLIP_JUMP);
                }
            }
            (void)nt_ui_checkbox(s_ui, NT_UI_DATA_LAYER(3), 4, nt_ui_id("mixing/repeat"), "Interrupt every 0.3 s", &s_mixing_scene.repeating, &s_checkbox_style, &row, enabled);
            (void)snprintf(text, sizeof text, "%s source; handoffs %u", s_mixing_scene.using_snapshot ? "Frozen snapshot" : "Live", s_mixing_scene.handoff_count);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(190, 205, 225, 255)));
            break;
        default:
            break;
        }
        uint32_t occupied = 0;
        for (uint32_t i = 0; i < MIX_TRACK_COUNT; ++i) {
            if ((s_mixing_scene.slots[i].track.flags & NT_SKELETAL_TRACK_OCCUPIED) != 0U) {
                ++occupied;
            }
        }
        (void)snprintf(text, sizeof text, "alpha %.2f | slots %u/%u", (double)mixing_alpha(), occupied, MIX_TRACK_COUNT);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(12.0F, NT_RGBA8(240, 246, 255, 255)));
        (void)snprintf(text, sizeof text, "snapshot %zu B | scene state %zu B", sizeof s_mixing_scene.snapshot, sizeof s_mixing_scene);
        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(160, 180, 205, 255)));
        for (uint32_t i = 0; i < MIX_TRACK_COUNT; ++i) {
            if ((s_mixing_scene.slots[i].track.flags & NT_SKELETAL_TRACK_OCCUPIED) == 0U) {
                continue;
            }
            (void)snprintf(text, sizeof text, "%s t=%.2f g=%.2f", s_mixing_clip_names[s_mixing_scene.slots[i].clip], s_mixing_scene.slots[i].track.time, (double)s_mixing_scene.slots[i].gain);
            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), text, label_style(11.0F, NT_RGBA8(160, 180, 205, 255)));
        }
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void declare_ui(const nt_ui_scale_t *scale) {
    nt_ui_begin(s_ui, &(nt_ui_frame_desc_t){.layout_w = scale->logical_w,
                                            .layout_h = scale->logical_h,
                                            .dt = g_nt_app.dt,
                                            .pointers = &g_nt_input.pointers[g_nt_input.primary],
                                            .pointer_count = 1,
                                            .viewport = nt_ui_viewport_from_scale(scale, g_nt_window.dpr)});
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 10, .padding = CLAY_PADDING_ALL(10)}}) {
        declare_header();
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childGap = 10}}) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 5, .padding = CLAY_PADDING_ALL(12)}}) {
                const skeletal_scene_desc_t *scene = &s_scene_registry[s_active_scene];
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), scene->title, label_style(18.0F, NT_RGBA8(145, 215, 255, 255)));
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), scene->description, label_style(13.0F, NT_RGBA8(165, 180, 200, 255)));
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Camera: LMB orbit, RMB pan, wheel zoom", label_style(12.0F, NT_RGBA8(150, 170, 195, 255)));
                nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), scene->source, label_style(11.0F, NT_RGBA8(120, 170, 205, 255)));
                if (s_order_two_passes && scene->draw == ordering_draw) {
                    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .layoutDirection = CLAY_LEFT_TO_RIGHT}}) {
                        CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(0.5F), CLAY_SIZING_FIT(0)}}}) {
                            nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Pass 1", label_style(13, NT_RGBA8(145, 215, 255, 255)));
                        }
                        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Pass 2: one tint material", label_style(13, NT_RGBA8(145, 215, 255, 255)));
                    }
                }
                if (scene->draw == mixing_draw && s_mixing_scene.show_sources) {
                    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Active previews: result center | source left | target right | action front", label_style(12.0F, NT_RGBA8(145, 215, 255, 255)));
                }
#ifdef NT_DEVAPI_ENABLED
                if (scene->draw == baked_crowd_draw) {
                    const uint32_t b_bytes = bank_texture_bytes(&s_baked_crowd.body_bank, s_baked_crowd.baked_format) + bank_texture_bytes(&s_baked_crowd.clothes_bank, s_baked_crowd.baked_format);
                    const bool b_ready = nt_gfx_texture_ready(s_baked_crowd.body_bank.texture) && nt_gfx_texture_ready(s_baked_crowd.clothes_bank.texture);
                    const char *fmt_s = "NONE";
                    if (s_baked_crowd.baked_format == NT_TEXTURE_FORMAT_RGBA16F) {
                        fmt_s = "FP16";
                    } else if (s_baked_crowd.baked_format == NT_TEXTURE_FORMAT_RGBA32F) {
                        fmt_s = "FP32";
                    }
                    /* Keep each label under 63 chars so devapi UI text inspection never truncates fields. */
                    char status1[96];
                    char status2[96];
                    (void)snprintf(status1, sizeof status1, "crowd1 draws=%u/%u pal=%u inst=%u %s r=%d", s_baked_crowd.draws, s_baked_crowd.expected_draws, s_baked_crowd.palette_upload_bytes,
                                   s_baked_crowd.instance_upload_bytes, fmt_s, b_ready ? 1 : 0);
                    (void)snprintf(status2, sizeof status2, "crowd2 bytes=%u baked=%u cpu=%u bk=%u t0=%.3f", b_bytes, s_baked_crowd.baked_vis, s_baked_crowd.cpu_vis, s_baked_crowd.bake_count,
                                   s_baked_crowd.tracks[0].time);
                    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), status1, label_style(11.0F, NT_RGBA8(145, 215, 255, 255)));
                    nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), status2, label_style(11.0F, NT_RGBA8(145, 215, 255, 255)));
                }
#endif
                CLAY({.id = CLAY_ID(STAGE_ID), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
            }
            if (s_show_controls) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(290), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 8, .padding = CLAY_PADDING_ALL(12)},
                      .backgroundColor = {25.0F, 35.0F, 54.0F, 245.0F}}) {
                    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(32)}, .layoutDirection = CLAY_LEFT_TO_RIGHT, .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}}) {
                        nt_ui_label(s_ui, NT_UI_DATA_LAYER(4), "Controls", label_style(16.0F, NT_RGBA8(145, 215, 255, 255)));
                        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}}}) {}
                        if (text_button_fixed(nt_ui_id("shell/reset"), "Reset", false, 76.0F, 32.0F)) {
                            reset_active_scene();
                        }
                    }
                    const uint32_t controls_scroll_id = nt_ui_fmix_id(nt_ui_id("shell/controls_scroll"), (uint32_t)s_active_scene);
                    nt_ui_scroll_begin(s_ui, NULL, controls_scroll_id, &s_joint_scroll_style, &(const Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}});
                    s_scene_registry[s_active_scene].declare_controls();
                    nt_ui_scroll_end(s_ui);
                }
            }
        }
    }
    nt_ui_end(s_ui);
}
// #endregion

// #region stage rendering
static void draw_ground(float scale) {
    const uint32_t grid = NT_RGBA8(41, 56, 77, 255);
    const float cell = 0.6F * scale;
    const float half_x = 3.4F * scale;
    const float half_z = 3.0F * scale;
    for (int i = -5; i <= 5; ++i) {
        const float p = (float)i * cell;
        nt_shape_renderer_line((float[3]){-half_x, 0.0F, p}, (float[3]){half_x, 0.0F, p}, 0.02F * scale, grid);
        nt_shape_renderer_line((float[3]){p, 0.0F, -half_z}, (float[3]){p, 0.0F, half_z}, 0.02F * scale, grid);
    }
}

static bool in_selected_subtree(const nt_skeletal_skeleton_t *skel, int selected, uint32_t j) { return selected >= 0 && j >= (uint32_t)selected && j < (uint32_t)skel->subtree_end[selected]; }

static const uint32_t s_scaffold_color = NT_RGBA8(115, 128, 148, 255);

/* Parent->child links whose parent is (or is not) origin scaffolding: those
 * draw thin and grey, real bones in the subtree colours. */
static void draw_links(const nt_skeletal_skeleton_t *skel, const nt_skeletal_mat34_t *model, const bool at_origin[SKELETAL_SHOWCASE_MAX_JOINTS], int selected_joint, bool scaffold_pass, float scale) {
    static const uint32_t bone_colors[2] = {NT_RGBA8(89, 179, 242, 255), NT_RGBA8(255, 166, 46, 255)};
    const float width = (scaffold_pass ? 0.006F : 0.02F) * scale;
    for (uint32_t j = 0; j < skel->joint_count; ++j) {
        const uint16_t p = skel->parent[j];
        if (p == NT_SKELETAL_NO_PARENT || at_origin[p] != scaffold_pass) {
            continue;
        }
        const float a[3] = {model[p].r[0][3], model[p].r[1][3], model[p].r[2][3]};
        const float b[3] = {model[j].r[0][3], model[j].r[1][3], model[j].r[2][3]};
        const uint32_t color = scaffold_pass ? s_scaffold_color : bone_colors[in_selected_subtree(skel, selected_joint, j) ? 1 : 0];
        nt_shape_renderer_line(a, b, width, color);
    }
}

/* Bones and joint spheres of model[]; selected_joint < 0 highlights nothing. */
static void draw_skeleton(const nt_skeletal_skeleton_t *skel, const nt_skeletal_mat34_t *model, int selected_joint, bool show_axes, float scale) {
    static const uint32_t joint_colors[3] = {
        NT_RGBA8(255, 230, 51, 255),
        NT_RGBA8(255, 140, 38, 255),
        NT_RGBA8(77, 217, 242, 255),
    };
    /* The link from origin scaffolding up to the first translated joint would
     * read as a limb, so those joints and links draw thin and grey. */
    bool at_origin[SKELETAL_SHOWCASE_MAX_JOINTS];
    rig_at_origin(skel, at_origin);
    draw_links(skel, model, at_origin, selected_joint, true, scale);
    draw_links(skel, model, at_origin, selected_joint, false, scale);
    for (uint32_t j = 0; j < skel->joint_count; ++j) {
        const float p[3] = {model[j].r[0][3], model[j].r[1][3], model[j].r[2][3]};
        uint32_t color;
        float radius = 0.075F;
        if ((int)j == selected_joint) {
            color = joint_colors[0];
            radius = 0.105F;
        } else if (at_origin[j]) {
            color = s_scaffold_color;
            radius = 0.04F;
        } else if (in_selected_subtree(skel, selected_joint, j)) {
            color = joint_colors[1];
        } else {
            color = joint_colors[2];
        }
        nt_shape_renderer_sphere(p, radius * scale, NULL, color);
        if (show_axes) {
            const uint32_t axis_colors[3] = {NT_RGBA8(255, 51, 51, 255), NT_RGBA8(51, 255, 77, 255), NT_RGBA8(51, 128, 255, 255)};
            const float axis_len = 0.23F * scale;
            for (int axis = 0; axis < 3; ++axis) {
                const float end[3] = {p[0] + (model[j].r[0][axis] * axis_len), p[1] + (model[j].r[1][axis] * axis_len), p[2] + (model[j].r[2][axis] * axis_len)};
                nt_shape_renderer_line(p, end, 0.02F * scale, axis_colors[axis]);
            }
        }
    }
}

static void skeleton_draw(void) {
    const nt_skeletal_skeleton_t *skel = s_skeleton_scene.view;
    if (skel == NULL) {
        return;
    }
    draw_ground(s_fit_scale);
    draw_skeleton(skel, s_skeleton_scene.model, s_skeleton_scene.selected_joint, s_skeleton_scene.show_axes, s_fit_scale);
}

/* Part `part` of `count` equal side-by-side stage rectangles (GL bottom-left x, y, w, h), all with
 * the same camera and one projection for their aspect ratio: writes s_frame_uniforms.view_proj. */
static void stage_camera(uint32_t part, uint32_t count, int rect[4]) {
    const nt_ui_viewport_t viewport = nt_ui_viewport_from_scale(&s_ui_scale, g_nt_window.dpr);
    const int stage_width = (int)(s_stage_bbox.width * s_ui_scale.scale_x) / (int)count;
    const int stage_height = (int)(s_stage_bbox.height * s_ui_scale.scale_y);
    const int width = stage_width > 0 ? stage_width : 1; /* a collapsed stage still gets a finite projection */
    const int height = stage_height > 0 ? stage_height : 1;
    const int x = (int)(viewport.x + (s_stage_bbox.x * s_ui_scale.scale_x)) + ((int)part * width);
    const int y = (int)g_nt_window.fb_height - (int)(viewport.y + ((s_stage_bbox.y + s_stage_bbox.height) * s_ui_scale.scale_y));
    rect[0] = x;
    rect[1] = y;
    rect[2] = width;
    rect[3] = height;
    mat4 vp;
    make_camera_vp(vp, (float)width / (float)height, s_frame_uniforms.camera_pos);
    memcpy(s_frame_uniforms.view_proj, vp, sizeof vp);
}

/* The shell restores the full UI viewport. */
static void stage_viewport(uint32_t part, uint32_t count) {
    int rect[4];
    stage_camera(part, count, rect);
    nt_gfx_set_viewport(rect[0], rect[1], rect[2], rect[3]);
    nt_gfx_set_scissor(rect[0], rect[1], rect[2], rect[3]);
    nt_gfx_bind_uniform_block(NT_GFX_SLOT_GLOBALS, &s_frame_uniforms, sizeof s_frame_uniforms);
    nt_shape_renderer_set_vp(s_frame_uniforms.view_proj);
}

typedef struct {
    float p[6][4]; /* normalized plane equations ax + by + cz + d >= -r */
} stage_frustum_t;

static void stage_extract_frustum(stage_frustum_t *out) {
    const float *m = s_frame_uniforms.view_proj;
    const float raw[6][4] = {
        {m[3] + m[0], m[7] + m[4], m[11] + m[8], m[15] + m[12]}, {m[3] - m[0], m[7] - m[4], m[11] - m[8], m[15] - m[12]},  {m[3] + m[1], m[7] + m[5], m[11] + m[9], m[15] + m[13]},
        {m[3] - m[1], m[7] - m[5], m[11] - m[9], m[15] - m[13]}, {m[3] + m[2], m[7] + m[6], m[11] + m[10], m[15] + m[14]}, {m[3] - m[2], m[7] - m[6], m[11] - m[10], m[15] - m[14]},
    };
    for (uint32_t i = 0; i < 6U; ++i) {
        const float len = sqrtf((raw[i][0] * raw[i][0]) + (raw[i][1] * raw[i][1]) + (raw[i][2] * raw[i][2]));
        const float inv = len > 0.0F ? (1.0F / len) : 0.0F;
        out->p[i][0] = raw[i][0] * inv;
        out->p[i][1] = raw[i][1] * inv;
        out->p[i][2] = raw[i][2] * inv;
        out->p[i][3] = raw[i][3] * inv;
    }
}

static bool stage_frustum_sphere_visible(const stage_frustum_t *f, const float center[3], float radius) {
    for (uint32_t i = 0; i < 6U; ++i) {
        const float distance = (f->p[i][0] * center[0]) + (f->p[i][1] * center[1]) + (f->p[i][2] * center[2]) + f->p[i][3];
        if (distance < -radius) {
            return false;
        }
    }
    return true;
}

static bool stage_sphere_visible(const float center[3], float radius) {
    stage_frustum_t frustum;
    stage_extract_frustum(&frustum);
    return stage_frustum_sphere_visible(&frustum, center, radius);
}

/* What skinned_prepare leaves for skinned_draw in this frame. */
static struct {
    nt_render_item_t items[KNIGHT_MESH_COUNT];
    uint32_t count;
    bool cpu;
    bool ready;
} s_skinned_frame;

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void skinned_prepare(void) {
    s_skinned_frame.ready = false;
    const character_player_t *p = &s_skinned_scene.player;
    const bool humanoid = p->rig == RIG_HUMANOID;
    const bool knight = p->rig == RIG_KNIGHT;
    if (p->skel == NULL || (!humanoid && !nt_resource_is_ready(s_skin_resource[p->rig])) || (knight && !nt_resource_is_ready(s_knight_clothes_skin_resource)) || g_nt_gfx.context_lost ||
        s_stage_bbox.height <= 1.0F) {
        return;
    }
    const nt_skin_binding_t *body_skin = humanoid ? &s_humanoid_skin[0] : nt_skeletal_assets_skin_binding(s_skin_resource[p->rig]);
    const nt_skin_binding_t *clothes_skin = NULL;
    uint32_t count = 1U;
    if (humanoid) {
        clothes_skin = &s_humanoid_skin[1];
        count = 2U;
    } else if (knight) {
        clothes_skin = nt_skeletal_assets_skin_binding(s_knight_clothes_skin_resource);
        count = KNIGHT_MESH_COUNT;
    }

    const float world_pos[3] = {(humanoid || knight) ? 0.2F : 0.0F, 0.0F, (humanoid || knight) ? 0.1F : 0.0F};
    const float angle = (humanoid || knight) ? 0.3F : 0.0F;
    const float world_scale = (humanoid || knight) ? 1.05F : 1.0F;

    cpu_mesh_t *sources[KNIGHT_MESH_COUNT];
    const nt_skin_binding_t *skins[KNIGHT_MESH_COUNT];
    const nt_skeletal_mat34_t *models[KNIGHT_MESH_COUNT];
    uint32_t textures[KNIGHT_MESH_COUNT];
    for (uint32_t i = 0; i < count; ++i) {
        if (knight) {
            sources[i] = &s_cpu_mesh[CPU_KNIGHT_BASE + i];
            skins[i] = (i < MIX_MESH_COUNT) ? body_skin : clothes_skin;
            models[i] = p->model;
            textures[i] = (uint32_t)RIG_KNIGHT;
        } else {
            sources[i] = (i == 0U) ? &s_cpu_mesh[p->rig] : &s_cpu_mesh[CPU_CLOTHES];
            skins[i] = (i == 0U) ? body_skin : clothes_skin;
            models[i] = (i == 1U && s_independent_clothes) ? s_clothes_model : p->model;
            textures[i] = (i == 0U) ? (uint32_t)p->rig : (uint32_t)RIG_COUNT;
        }
    }
    for (uint32_t i = 0; i < CPU_SOURCE_COUNT; ++i) {
        cpu_mesh_t *source = &s_cpu_mesh[i];
        bool keep = false;
        for (uint32_t k = 0; k < count && !keep; ++k) {
            keep = (source == sources[k]);
        }
        if (!keep && source->reference.id != 0) {
            nt_gfx_destroy_mesh(source->reference);
            source->reference = NT_MESH_INVALID;
        }
    }
    static const float k_knight_explode[KNIGHT_MESH_COUNT][3] = {
        {0.55F, 0.05F, 0.0F},   /* arm left (+X) */
        {-0.55F, 0.05F, 0.0F},  /* arm right (-X) */
        {0.0F, 0.0F, 0.0F},     /* body */
        {0.0F, 0.38F, 0.0F},    /* head (+Y) */
        {0.25F, -0.35F, 0.0F},  /* leg left (+X, -Y) */
        {-0.25F, -0.35F, 0.0F}, /* leg right (-X, -Y) */
        {0.0F, 0.85F, 0.0F},    /* helmet (binding 1, +Y) */
        {0.0F, 0.10F, -0.60F},  /* cape (binding 1, -Z) */
    };
    const bool cpu = s_cpu_reference;
    const float q[4] = {0, sinf(angle * 0.5F), 0, cosf(angle * 0.5F)};
    const float cos_a = cosf(angle);
    const float sin_a = sinf(angle);
    for (uint32_t i = 0; i < count; ++i) {
        if (cpu && sources[i]->data != NULL) {
            deform_cpu_mesh(sources[i], skins[i], models[i], p->skel->joint_count);
        }
        const nt_entity_t e = s_mesh_entities[i];
        float px = world_pos[0];
        float py = world_pos[1];
        float pz = world_pos[2];
        if (knight && s_explode_knight) {
            const float ox = k_knight_explode[i][0];
            const float oz = k_knight_explode[i][2];
            px += (ox * cos_a) + (oz * sin_a);
            py += k_knight_explode[i][1];
            pz += (-ox * sin_a) + (oz * cos_a);
        }
        nt_transform_comp_set_rotation(e, q);
        nt_transform_comp_set_position(e, px, py, pz);
        nt_transform_comp_set_scale(e, world_scale, world_scale, world_scale);
        nt_drawable_comp_set_color(e, (knight && s_explode_knight && i >= MIX_MESH_COUNT) ? NT_RGBA8(155, 225, 255, 255) : 0xFFFFFFFFU);
    }
    nt_transform_comp_update();
    uint32_t ready = 0;
    if (!cpu) {
        nt_skeletal_gpu_begin_frame(&s_skeletal_gpu);
    }
    nt_deformation_binding_t knight_bindings[2] = {{0}, {0}};
    bool knight_binding_built[2] = {false, false};
    for (uint32_t i = 0; i < count; ++i) {
        const nt_resource_t mesh_res = knight ? knight_mesh_resource(i) : s_mesh_resource[p->rig];
        const nt_mesh_t gpu_mesh = humanoid ? s_procedural_mesh[i] : (nt_mesh_t){nt_resource_get(mesh_res)};
        const nt_mesh_t mesh = cpu ? sources[i]->reference : gpu_mesh;
        const nt_material_t material = cpu ? s_static_material[textures[i]] : s_skin_material[textures[i]];
        if ((!cpu && !humanoid && !nt_resource_is_ready(mesh_res)) || mesh.id == 0 || !nt_resource_is_ready(s_texture_resource[textures[i]]) ||
            !nt_gfx_program_ready(nt_material_get_info(material)->program)) {
            continue;
        }
        const nt_entity_t e = s_mesh_entities[i];
        *nt_mesh_comp_handle(e) = mesh;
        *nt_material_comp_handle(e) = material;
        s_skinned_frame.items[ready++] = (nt_render_item_t){.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
        if (!cpu) {
            if (knight) {
                const uint32_t slot = (i < MIX_MESH_COUNT) ? 0U : 1U;
                if (!knight_binding_built[slot]) {
                    nt_skeletal_mat34_t *palette = nt_skeletal_gpu_reserve(&s_skeletal_gpu, skins[i]->palette_count, &knight_bindings[slot]);
                    nt_skin_palette_build(skins[i], models[i], p->skel->joint_count, palette, skins[i]->palette_count);
                    knight_binding_built[slot] = true;
                }
                *nt_skin_comp_handle(e) = knight_bindings[slot];
            } else {
                nt_skeletal_mat34_t *palette = nt_skeletal_gpu_reserve(&s_skeletal_gpu, skins[i]->palette_count, nt_skin_comp_handle(e));
                nt_skin_palette_build(skins[i], models[i], p->skel->joint_count, palette, skins[i]->palette_count);
            }
        }
    }
    if (!cpu) {
        nt_skeletal_gpu_flush(&s_skeletal_gpu);
    }
    s_skinned_frame.count = ready;
    s_skinned_frame.cpu = cpu;
    s_skinned_frame.ready = true;
}

/* Bones overlay: most joints sit inside the mesh. */
static void draw_skinned_bones(void) {
    const character_player_t *p = &s_skinned_scene.player;
    nt_shape_renderer_set_depth(false);
    nt_skeletal_mat34_t world;
    nt_skeletal_mat34_t bones[SKELETAL_SHOWCASE_MAX_JOINTS];
    nt_skeletal_mat34_from_mat4(nt_transform_comp_world_matrix(s_mesh_entities[0]), &world);
    for (uint16_t j = 0; j < p->skel->joint_count; ++j) {
        nt_skeletal_mat34_mul(&world, &p->model[j], &bones[j]);
    }
    draw_skeleton(p->skel, bones, -1, false, s_fit_scale);
    if (p->rig == RIG_HUMANOID) {
        const float point[3] = {0.2F, 0.1F, 0.15F};
        nt_skeletal_mat34_t socket;
        nt_skeletal_mat34_mul(&world, &p->model[8], &socket);
        float marker[3];
        for (uint32_t r = 0; r < 3; ++r) {
            marker[r] = socket.r[r][3];
            for (uint32_t k = 0; k < 3; ++k) {
                marker[r] += socket.r[r][k] * point[k];
            }
        }
        nt_shape_renderer_sphere(marker, 0.11F, NULL, NT_RGBA8(255, 51, 51, 255));
    }
}

static void skinned_draw(void) {
    if (!s_skinned_frame.ready) {
        return;
    }
    if (s_skinned_frame.cpu) {
        nt_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, s_skinned_frame.items, s_skinned_frame.count);
    } else {
        nt_skinned_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, s_skinned_frame.items, s_skinned_frame.count);
    }
    if (s_show_bones) {
        draw_skinned_bones();
    }
}

static float mixing_culling_radius(void) {
    /* The packed MESH has four normalized UINT8 weight lanes, each within 1/255 of its source weight. */
    const float weight_margin = s_mixing_scene.skin->any_pose_radius * (4.0F / 255.0F);
    return s_mixing_scene.skin->any_pose_radius + s_mixing_scene.root_radius + weight_margin;
}

/* What mixing_prepare leaves for mixing_draw in this frame. */
static struct {
    nt_render_item_t items[MIX_ENTITY_COUNT];
    uint32_t count;
    bool ready;
} s_mixing_frame;

static void mixing_prepare(void) {
    s_mixing_frame.ready = false;
    if (!mixing_ready() || s_mixing_scene.draw_model[0] == NULL || g_nt_gfx.context_lost || s_stage_bbox.height <= 1.0F || !nt_resource_is_ready(s_texture_resource[RIG_KNIGHT]) ||
        !nt_gfx_program_ready(s_skin_program.program)) {
        return;
    }
    for (uint32_t mesh = 0; mesh < MIX_MESH_COUNT; ++mesh) {
        if (!nt_resource_is_ready(s_mix_mesh_resource[mesh])) {
            return;
        }
    }
    int rect[4];
    stage_camera(0, 1, rect); /* culling reads the stage camera */
    const float radius = mixing_culling_radius();
    bool visible[MIX_CHARACTER_COUNT] = {false};
    uint32_t ready = 0;
    nt_skeletal_gpu_begin_frame(&s_skeletal_gpu);
    for (uint32_t character = 0; character < s_mixing_scene.draw_count; ++character) {
        if (s_mixing_scene.draw_model[character] == NULL || !stage_sphere_visible(s_mix_positions[character], radius)) {
            continue;
        }
        visible[character] = true;
        const nt_entity_t binding_entity = s_mix_entities[character][0];
        nt_skeletal_mat34_t *palette = nt_skeletal_gpu_reserve(&s_skeletal_gpu, s_mixing_scene.skin->palette_count, nt_skin_comp_handle(binding_entity));
        nt_skin_palette_build(s_mixing_scene.skin, s_mixing_scene.draw_model[character], s_mixing_scene.skel->joint_count, palette, s_mixing_scene.skin->palette_count);
    }
    for (uint32_t mesh = 0; mesh < MIX_MESH_COUNT; ++mesh) {
        for (uint32_t character = 0; character < s_mixing_scene.draw_count; ++character) {
            if (!visible[character]) {
                continue;
            }
            const nt_entity_t e = s_mix_entities[character][mesh];
            *nt_mesh_comp_handle(e) = (nt_mesh_t){nt_resource_get(s_mix_mesh_resource[mesh])};
            *nt_material_comp_handle(e) = s_skin_material[RIG_KNIGHT];
            if (mesh > 0) {
                *nt_skin_comp_handle(e) = *nt_skin_comp_handle(s_mix_entities[character][0]);
            }
            s_mixing_frame.items[ready++] = (nt_render_item_t){.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(s_skin_material[RIG_KNIGHT], *nt_mesh_comp_handle(e))};
        }
    }
    nt_skeletal_gpu_flush(&s_skeletal_gpu);
    s_mixing_frame.count = ready;
    s_mixing_frame.ready = true;
}

static void mixing_draw(void) {
    if (!s_mixing_frame.ready) {
        return;
    }
    draw_ground(s_fit_scale);
    nt_skinned_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, s_mixing_frame.items, s_mixing_frame.count);
}

static bool ordering_ready(void) {
    return !g_nt_gfx.context_lost && s_stage_bbox.height > 1.0F && nt_resource_is_ready(s_texture_resource[RIG_HUMANOID]) && nt_resource_is_ready(s_texture_resource[RIG_COUNT]) &&
           nt_gfx_program_ready(s_skin_program.program);
}

static bool s_ordering_prepared; /* palettes of this frame are flushed */

static void ordering_prepare(void) {
    s_ordering_prepared = ordering_ready();
    if (!s_ordering_prepared) {
        return;
    }
    const uint32_t count = (uint32_t)s_order_count;
    const uint32_t passes = s_order_two_passes ? 2U : 1U;
    s_order_stats.passes = passes;
    s_order_stats.palettes = 0;
    nt_skeletal_gpu_begin_frame(&s_skeletal_gpu);
    for (uint32_t i = 0; i < count; ++i) {
        nt_deformation_binding_t *binding = nt_skin_comp_handle(s_order_entities[i]);
        if (s_order_shared && i > 0) {
            *binding = *nt_skin_comp_handle(s_order_entities[0]);
        } else {
            nt_skeletal_trs_t local[HUMANOID_JOINT_COUNT];
            nt_skeletal_mat34_t model[HUMANOID_JOINT_COUNT];
            nt_skeletal_sample(&s_humanoid_clip, s_order_tracks[i].time, local);
            nt_skeletal_fk(&s_humanoid, local, model, 0, HUMANOID_JOINT_COUNT);
            nt_skeletal_mat34_t *palette = nt_skeletal_gpu_reserve(&s_skeletal_gpu, HUMANOID_JOINT_COUNT, binding);
            nt_skin_palette_build(&s_humanoid_skin[0], model, HUMANOID_JOINT_COUNT, palette, HUMANOID_JOINT_COUNT);
            ++s_order_stats.palettes;
        }
    }
    nt_skeletal_gpu_flush(&s_skeletal_gpu);
}

static void ordering_draw(void) {
    if (!s_ordering_prepared) {
        return;
    }
    const uint32_t count = (uint32_t)s_order_count;
    const uint32_t passes = s_order_stats.passes;
    /* draw_list reads the bindings at the call, so each pass rebinds the entities' materials just before its list. */
    for (uint32_t pass = 0; pass < passes; ++pass) {
        if (passes > 1U) {
            stage_viewport(pass, passes); /* one pass draws in the shell's full stage view */
        }
        nt_render_item_t items[SKELETAL_SHOWCASE_MAX_INSTANCES];
        for (uint32_t i = 0; i < count; ++i) {
            const nt_entity_t e = s_order_entities[i];
            const nt_mesh_t mesh = s_procedural_mesh[s_order_mode == 1 && (i % 2U) != 0U ? 2 : 0];
            const nt_material_t material = s_skin_material[pass == 1 || (s_order_mode == 2 && (i % 2U) != 0U) ? RIG_COUNT : RIG_HUMANOID];
            *nt_mesh_comp_handle(e) = mesh;
            *nt_material_comp_handle(e) = material;
            items[i] = (nt_render_item_t){.entity = e.id, .batch_key = nt_mesh_renderer_batch_key(material, mesh)};
        }
        const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
        const uint64_t instances_before = g_nt_gfx.counters.instances;
        nt_skinned_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, items, count);
        s_order_stats.draws[pass] = nt_gfx_draw_calls(&g_nt_gfx.counters) - draws_before;
        s_order_stats.instances[pass] = (uint32_t)(g_nt_gfx.counters.instances - instances_before);
        s_order_stats.expected[pass] = s_order_mode == 0 || (pass == 1 && s_order_mode == 2) ? 1U : count;
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT macro expansions inflate the score.
static bool baked_crowd_assets_ready(void) {
    if (s_baked_crowd.skel == NULL || s_baked_crowd.body_skin == NULL || s_baked_crowd.clothes_skin == NULL || g_nt_gfx.context_lost || s_stage_bbox.height <= 1.0F ||
        !nt_resource_is_ready(s_texture_resource[RIG_KNIGHT]) || !nt_gfx_program_ready(s_skin_program.program)) {
        return false;
    }
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        if (s_baked_crowd.clips[i] == NULL) {
            return false;
        }
    }
    for (uint32_t m = 0; m < KNIGHT_MESH_COUNT; ++m) {
        if (!nt_resource_is_ready(knight_mesh_resource(m))) {
            return false;
        }
    }
    const nt_skeletal_skeleton_t *skel = s_baked_crowd.skel;
    NT_ASSERT(skel->joint_count <= SKELETAL_SHOWCASE_MAX_JOINTS && "baked_crowd: skeleton exceeds pose buffer capacity");
    NT_ASSERT(s_baked_crowd.body_skin->rig_compat_id.value == skel->rig_compat_id.value && s_baked_crowd.clothes_skin->rig_compat_id.value == skel->rig_compat_id.value &&
              "baked_crowd: skin binding does not match skeleton");
    return true;
}

static bool baked_crowd_banks_ready(void) { return nt_gfx_texture_ready(s_baked_crowd.body_bank.texture) && nt_gfx_texture_ready(s_baked_crowd.clothes_bank.texture); }

static bool baked_crowd_ready(void) { return baked_crowd_assets_ready() && baked_crowd_banks_ready(); }

static void baked_crowd_ensure_banks(void) {
    const bool need_bake = s_baked_crowd.baked_format != s_baked_crowd.format || !baked_crowd_banks_ready();
    if (!need_bake) {
        return;
    }
    const double t0 = nt_time_now();
    nt_skeletal_bank_bake(&s_baked_crowd.body_bank, &(nt_skeletal_bank_desc_t){
                                                        .skeleton = s_baked_crowd.skel,
                                                        .binding = s_baked_crowd.body_skin,
                                                        .clips = s_baked_crowd.clips,
                                                        .clip_storage = s_baked_crowd.body_clips,
                                                        .clip_count = MIX_CLIP_COUNT,
                                                        .format = s_baked_crowd.format,
                                                        .fp16_tolerance = KNIGHT_FP16_TOLERANCE,
                                                        .label = "crowd_body",
                                                    });
    nt_skeletal_bank_bake(&s_baked_crowd.clothes_bank, &(nt_skeletal_bank_desc_t){
                                                           .skeleton = s_baked_crowd.skel,
                                                           .binding = s_baked_crowd.clothes_skin,
                                                           .clips = s_baked_crowd.clips,
                                                           .clip_storage = s_baked_crowd.clothes_clips,
                                                           .clip_count = MIX_CLIP_COUNT,
                                                           .format = s_baked_crowd.format,
                                                           .fp16_tolerance = KNIGHT_FP16_TOLERANCE,
                                                           .label = "crowd_clothes",
                                                       });
    s_baked_crowd.bank_bake_ms = (nt_time_now() - t0) * 1000.0;
    s_baked_crowd.baked_format = s_baked_crowd.format;
    ++s_baked_crowd.bake_count;
}

static uint32_t s_baked_crowd_vis_idx[BAKED_CROWD_MAX_NPCS];

static void baked_crowd_prepare(void) {
    s_baked_crowd.ready = false;
    if (!baked_crowd_assets_ready()) {
        return;
    }
    baked_crowd_ensure_banks();
    if (!baked_crowd_banks_ready()) {
        return;
    }
    int rect[4];
    stage_camera(0, 1, rect);
    stage_frustum_t frustum;
    if (s_baked_crowd.culling) {
        stage_extract_frustum(&frustum);
    }
    const nt_skeletal_skeleton_t *skel = s_baked_crowd.skel;
    const nt_skin_binding_t *body_skin = s_baked_crowd.body_skin;
    const nt_skin_binding_t *clothes_skin = s_baked_crowd.clothes_skin;
    const uint32_t count = (uint32_t)s_baked_crowd.count;

    uint32_t visible = 0U;
    uint32_t culled = 0U;
    bool any_cpu = false;
    for (uint32_t i = 0; i < count; ++i) {
        float pos[3];
        baked_crowd_npc_pos(i, pos);
        if (s_baked_crowd.culling) {
            const nt_skeletal_clip_t *c0 = s_baked_crowd.clips[s_baked_crowd.clip_slot[i]];
            const float radius = single_clip_cull_radius(c0, body_skin, clothes_skin);
            if (!stage_frustum_sphere_visible(&frustum, pos, radius)) {
                ++culled;
                continue;
            }
        }
        s_baked_crowd_vis_idx[visible++] = i;
        if (s_baked_crowd.is_cpu[i]) {
            any_cpu = true;
        }
    }

    const double t0 = nt_time_now();
    if (any_cpu) {
        nt_skeletal_gpu_begin_frame(&s_skeletal_gpu);
    }

    uint32_t baked_vis = 0U;
    uint32_t cpu_vis = 0U;
    nt_skeletal_trs_t local[SKELETAL_SHOWCASE_MAX_JOINTS];
    nt_skeletal_mat34_t model[SKELETAL_SHOWCASE_MAX_JOINTS];

    for (uint32_t k = 0; k < visible; ++k) {
        const uint32_t i = s_baked_crowd_vis_idx[k];
        const uint8_t slot0 = s_baked_crowd.clip_slot[i];
        nt_deformation_binding_t body_b;
        nt_deformation_binding_t clothes_b;
        if (s_baked_crowd.is_cpu[i]) {
            nt_skeletal_sample(s_baked_crowd.clips[slot0], s_baked_crowd.tracks[i].time, local);
            nt_skeletal_fk(skel, local, model, 0U, skel->joint_count);
            nt_skeletal_mat34_t *body_pal = nt_skeletal_gpu_reserve(&s_skeletal_gpu, body_skin->palette_count, &body_b);
            nt_skin_palette_build(body_skin, model, skel->joint_count, body_pal, body_skin->palette_count);
            nt_skeletal_mat34_t *clothes_pal = nt_skeletal_gpu_reserve(&s_skeletal_gpu, clothes_skin->palette_count, &clothes_b);
            nt_skin_palette_build(clothes_skin, model, skel->joint_count, clothes_pal, clothes_skin->palette_count);
            ++cpu_vis;
        } else {
            const double t_primary = s_baked_crowd.tracks[i].time;
            body_b = nt_skeletal_bank_lookup(&s_baked_crowd.body_bank, slot0, t_primary);
            clothes_b = nt_skeletal_bank_lookup(&s_baked_crowd.clothes_bank, slot0, t_primary);
            ++baked_vis;
        }
        /* Refresh every visible entity binding each frame (even while paused) so rebaked textures propagate. */
        for (uint32_t m = 0; m < MIX_MESH_COUNT; ++m) {
            *nt_skin_comp_handle(s_baked_crowd_entities[i][m]) = body_b;
        }
        for (uint32_t m = MIX_MESH_COUNT; m < KNIGHT_MESH_COUNT; ++m) {
            *nt_skin_comp_handle(s_baked_crowd_entities[i][m]) = clothes_b;
        }
    }

    uint32_t pal_upload_bytes = 0U;
    if (any_cpu) {
        nt_skeletal_gpu_flush(&s_skeletal_gpu);
        const uint32_t rows = (uint32_t)s_skeletal_gpu.cursor_y + (s_skeletal_gpu.cursor_x > 0U ? 1U : 0U);
        pal_upload_bytes = rows * (uint32_t)s_skeletal_gpu.width * 16U;
    }

    s_baked_crowd.prep_ms = (nt_time_now() - t0) * 1000.0;
    s_baked_crowd.visible = visible;
    s_baked_crowd.culled = culled;
    s_baked_crowd.baked_vis = baked_vis;
    s_baked_crowd.cpu_vis = cpu_vis;
    s_baked_crowd.palette_upload_bytes = pal_upload_bytes;
    s_baked_crowd.instance_upload_bytes = visible * KNIGHT_MESH_COUNT * (uint32_t)sizeof(nt_skinned_mesh_instance_t);
    s_baked_crowd.ready = true;
}

static void baked_crowd_draw(void) {
    if (!s_baked_crowd.ready) {
        return;
    }
    const uint32_t visible = s_baked_crowd.visible;
    uint32_t item_count = 0U;
    uint32_t expected_runs = 0U;
    for (uint32_t m = 0; m < KNIGHT_MESH_COUNT; ++m) {
        const nt_mesh_t mesh = (nt_mesh_t){nt_resource_get(knight_mesh_resource(m))};
        const nt_material_t mat = s_skin_material[RIG_KNIGHT];
        const uint32_t batch_key = nt_mesh_renderer_batch_key(mat, mesh);
        uint32_t prev_tex = 0U;
        for (uint32_t k = 0; k < visible; ++k) {
            const uint32_t npc = s_baked_crowd_vis_idx[k];
            const nt_entity_t e = s_baked_crowd_entities[npc][m];
            *nt_mesh_comp_handle(e) = mesh;
            *nt_material_comp_handle(e) = mat;
            const uint32_t tex_id = nt_skin_comp_handle(e)->texture.id;
            if (k == 0U || tex_id != prev_tex) {
                ++expected_runs;
                prev_tex = tex_id;
            }
            s_baked_crowd_items[item_count++] = (nt_render_item_t){.entity = e.id, .batch_key = batch_key};
        }
    }
    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    const uint64_t instances_before = g_nt_gfx.counters.instances;
    nt_skinned_mesh_renderer_draw_list(NT_GFX_FRAME_VERTEX, s_baked_crowd_items, item_count);
    s_baked_crowd.draws = nt_gfx_draw_calls(&g_nt_gfx.counters) - draws_before;
    s_baked_crowd.expected_draws = expected_runs;
    s_baked_crowd.instances = (uint32_t)(g_nt_gfx.counters.instances - instances_before);
}

static struct {
    uint32_t body_offset;
    uint32_t clothes_offset;
    uint32_t visible;
    bool ready;
} s_stress_frame;

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- NT_ASSERT macro expansions inflate the score.
static bool stress_ready(void) {
    if (s_stress_scene.skel == NULL || s_stress_scene.body_skin == NULL || s_stress_scene.clothes_skin == NULL || s_stress_scene.clip == NULL || g_nt_gfx.context_lost || s_stage_bbox.height <= 1.0F ||
        !nt_resource_is_ready(s_texture_resource[RIG_KNIGHT]) || !nt_gfx_program_ready(s_skin_program.program)) {
        return false;
    }
    if (s_stress_scene.mode != STRESS_MODE_CPU) {
        for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
            if (s_stress_scene.clips[i] == NULL) {
                return false;
            }
        }
    }
    for (uint32_t m = 0; m < KNIGHT_MESH_COUNT; ++m) {
        if (!nt_resource_is_ready(knight_mesh_resource(m))) {
            return false;
        }
    }
    const nt_skeletal_skeleton_t *skel = s_stress_scene.skel;
    const nt_skeletal_clip_t *clip = s_stress_scene.clip;
    const nt_skin_binding_t *body_skin = s_stress_scene.body_skin;
    const nt_skin_binding_t *clothes_skin = s_stress_scene.clothes_skin;
    /* Loaded assets must match rig_compat_id and fit the fixed tile buffers; fail loudly instead of stalling --frames. */
    NT_ASSERT(skel->joint_count <= SKELETAL_SHOWCASE_MAX_JOINTS && "stress: skeleton exceeds pose buffer capacity");
    NT_ASSERT(clip->joint_count == skel->joint_count && clip->rig_compat_id.value == skel->rig_compat_id.value && "stress: clip does not match skeleton");
    NT_ASSERT(body_skin->rig_compat_id.value == skel->rig_compat_id.value && clothes_skin->rig_compat_id.value == skel->rig_compat_id.value && "stress: skin binding does not match skeleton");
    return true;
}

static void stress_ensure_banks(void) {
    const nt_texture_format_t target_fmt = (s_stress_scene.mode == STRESS_MODE_BAKED_FP16) ? NT_TEXTURE_FORMAT_RGBA16F : NT_TEXTURE_FORMAT_RGBA32F;
    if (s_stress_scene.baked_format == target_fmt && nt_gfx_texture_ready(s_stress_scene.body_bank.texture) && nt_gfx_texture_ready(s_stress_scene.clothes_bank.texture)) {
        return;
    }
    const double t0 = nt_time_now();
    nt_skeletal_bank_bake(&s_stress_scene.body_bank, &(nt_skeletal_bank_desc_t){
                                                         .skeleton = s_stress_scene.skel,
                                                         .binding = s_stress_scene.body_skin,
                                                         .clips = s_stress_scene.clips,
                                                         .clip_storage = s_stress_scene.body_bank_clips,
                                                         .clip_count = MIX_CLIP_COUNT,
                                                         .format = target_fmt,
                                                         .fp16_tolerance = KNIGHT_FP16_TOLERANCE,
                                                         .label = "stress_body_bank",
                                                     });
    nt_skeletal_bank_bake(&s_stress_scene.clothes_bank, &(nt_skeletal_bank_desc_t){
                                                            .skeleton = s_stress_scene.skel,
                                                            .binding = s_stress_scene.clothes_skin,
                                                            .clips = s_stress_scene.clips,
                                                            .clip_storage = s_stress_scene.clothes_bank_clips,
                                                            .clip_count = MIX_CLIP_COUNT,
                                                            .format = target_fmt,
                                                            .fp16_tolerance = KNIGHT_FP16_TOLERANCE,
                                                            .label = "stress_clothes_bank",
                                                        });
    s_stress_scene.bank_bake_ms = (nt_time_now() - t0) * 1000.0;
    s_stress_scene.baked_format = target_fmt;
}

static void stress_pack_instance(nt_skinned_mesh_instance_t *dst, const float pos[3], const nt_deformation_binding_t *b) {
    *dst = (nt_skinned_mesh_instance_t){
        .world_rows = {{1.0F, 0.0F, 0.0F, pos[0]}, {0.0F, 1.0F, 0.0F, pos[1]}, {0.0F, 0.0F, 1.0F, pos[2]}},
        .skin_origins = {b->x0, b->y0, b->x1, b->y1},
        .skin_alpha = b->alpha,
        .color = 0xFFFFFFFFU,
    };
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void stress_prepare(void) {
    s_stress_frame.ready = false;
    if (!stress_ready()) {
        return;
    }
    const bool is_baked = s_stress_scene.mode != STRESS_MODE_CPU;
    if (is_baked) {
        stress_ensure_banks();
        if (!nt_gfx_texture_ready(s_stress_scene.body_bank.texture) || !nt_gfx_texture_ready(s_stress_scene.clothes_bank.texture)) {
            return;
        }
    }
    int rect[4];
    stage_camera(0, 1, rect);
    const nt_skeletal_skeleton_t *skel = s_stress_scene.skel;
    const nt_skin_binding_t *body_skin = s_stress_scene.body_skin;
    const nt_skin_binding_t *clothes_skin = s_stress_scene.clothes_skin;
    const nt_skeletal_clip_t *clip = s_stress_scene.clip;
    const uint32_t max_chars = stress_max_chars();
    uint32_t char_count = (uint32_t)s_stress_scene.count;
    if (char_count > max_chars) {
        char_count = max_chars;
    }
    const int grid_cols = stress_grid_cols((int)char_count);
    const float radius = single_clip_cull_radius(clip, body_skin, clothes_skin);

    stage_frustum_t frustum;
    if (s_stress_scene.culling) {
        stage_extract_frustum(&frustum);
    }

    uint32_t visible = 0;
    uint32_t culled = 0;
    for (uint32_t c = 0; c < char_count; ++c) {
        float pos[3];
        stress_char_pos(c, grid_cols, pos);
        if (s_stress_scene.culling && !stage_frustum_sphere_visible(&frustum, pos, radius)) {
            ++culled;
            continue;
        }
        s_stress_vis_idx[visible++] = c;
    }

    /* Direct instancing: 6 body meshes share one visible-character instance block, and 2 clothes meshes share a second, packed once for all passes. */
    nt_skinned_mesh_instance_t *body_inst = NULL;
    nt_skinned_mesh_instance_t *clothes_inst = NULL;
    const uint32_t block_bytes = visible * (uint32_t)sizeof(nt_skinned_mesh_instance_t);
    if (visible > 0U) {
        body_inst = (nt_skinned_mesh_instance_t *)nt_gfx_frame_alloc(NT_GFX_FRAME_VERTEX, block_bytes * 2U, 4U, &s_stress_frame.body_offset);
        clothes_inst = body_inst + visible;
        s_stress_frame.clothes_offset = s_stress_frame.body_offset + block_bytes;
    }

    s_stress_scene.visible = visible;
    s_stress_scene.culled = culled;
    s_stress_scene.instance_upload_bytes = block_bytes * 2U;

    if (!is_baked) {
        nt_skeletal_gpu_begin_frame(&s_skeletal_gpu);
        double sample_sec = 0.0;
        double fk_sec = 0.0;
        double pal_sec = 0.0;
        /* Tiled stage loops keep working poses in L2 (132 KiB vs 2.06 MiB BSS) with 4 timer calls per 32-char tile. */
        for (uint32_t base = 0; base < visible; base += STRESS_TILE) {
            const uint32_t n = (visible - base < STRESS_TILE) ? (visible - base) : STRESS_TILE;
            const double t0 = nt_time_now();
            for (uint32_t i = 0; i < n; ++i) {
                nt_skeletal_sample(clip, s_stress_scene.tracks[s_stress_vis_idx[base + i]].time, s_stress_local[i]);
            }
            const double t1 = nt_time_now();
            for (uint32_t i = 0; i < n; ++i) {
                nt_skeletal_fk(skel, s_stress_local[i], s_stress_model[i], 0U, skel->joint_count);
            }
            const double t2 = nt_time_now();
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t c = s_stress_vis_idx[base + i];
                float pos[3];
                stress_char_pos(c, grid_cols, pos);
                nt_deformation_binding_t body_b;
                nt_deformation_binding_t clothes_b;
                nt_skeletal_mat34_t *body_pal = nt_skeletal_gpu_reserve(&s_skeletal_gpu, body_skin->palette_count, &body_b);
                nt_skin_palette_build(body_skin, s_stress_model[i], skel->joint_count, body_pal, body_skin->palette_count);
                nt_skeletal_mat34_t *clothes_pal = nt_skeletal_gpu_reserve(&s_skeletal_gpu, clothes_skin->palette_count, &clothes_b);
                nt_skin_palette_build(clothes_skin, s_stress_model[i], skel->joint_count, clothes_pal, clothes_skin->palette_count);
                stress_pack_instance(&body_inst[base + i], pos, &body_b);
                stress_pack_instance(&clothes_inst[base + i], pos, &clothes_b);
            }
            const double t3 = nt_time_now();
            sample_sec += t1 - t0;
            fk_sec += t2 - t1;
            pal_sec += t3 - t2;
        }
        const double tf0 = nt_time_now();
        nt_skeletal_gpu_flush(&s_skeletal_gpu);
        const double tf1 = nt_time_now();

        const uint32_t rows = (uint32_t)s_skeletal_gpu.cursor_y + (s_skeletal_gpu.cursor_x > 0U ? 1U : 0U);
        const uint32_t uploaded_texels = rows * (uint32_t)s_skeletal_gpu.width;
        const uint32_t palette_entries = visible * ((uint32_t)body_skin->palette_count + (uint32_t)clothes_skin->palette_count);
        s_stress_scene.palettes = visible * 2U;
        s_stress_scene.palette_entries = palette_entries;
        s_stress_scene.palette_upload_bytes = uploaded_texels * 16U;
        s_stress_scene.occupancy_pct = uploaded_texels > 0U ? (100.0F * (float)(palette_entries * 3U) / (float)uploaded_texels) : 0.0F;
        s_stress_scene.single_fetch_count = visible;
        s_stress_scene.dual_fetch_count = 0U;
        s_stress_scene.sample_ms = sample_sec * 1000.0;
        s_stress_scene.fk_ms = fk_sec * 1000.0;
        s_stress_scene.palette_ms = pal_sec * 1000.0;
        s_stress_scene.flush_ms = (tf1 - tf0) * 1000.0;
        s_stress_scene.lookup_pack_ms = 0.0;
    } else {
        /* Baked path touches no pose buffers and never calls skeletal_gpu_begin_frame/reserve/flush. */
        const uint32_t mixed_split = visible / 2U;
        uint32_t single_fetch = 0U;
        uint32_t dual_fetch = 0U;
        const double t0 = nt_time_now();
        for (uint32_t i = 0; i < visible; ++i) {
            const uint32_t c = s_stress_vis_idx[i];
            float pos[3];
            stress_char_pos(c, grid_cols, pos);
            const double t = s_stress_scene.tracks[c].time;
            nt_deformation_binding_t body_b = nt_skeletal_bank_lookup(&s_stress_scene.body_bank, MIX_CLIP_RUN, t);
            nt_deformation_binding_t clothes_b = nt_skeletal_bank_lookup(&s_stress_scene.clothes_bank, MIX_CLIP_RUN, t);
            /* Grid rows grow toward +Z (toward default camera), so i < mixed_split is the far half. */
            if (s_stress_scene.lod == STRESS_LOD_ALL || (s_stress_scene.lod == STRESS_LOD_MIXED && i < mixed_split)) {
                body_b = baked_snap_nearest(body_b);
                clothes_b = baked_snap_nearest(clothes_b);
            }
            if (body_b.alpha == 0.0F) {
                ++single_fetch;
            } else {
                ++dual_fetch;
            }
            stress_pack_instance(&body_inst[i], pos, &body_b);
            stress_pack_instance(&clothes_inst[i], pos, &clothes_b);
        }
        const double t1 = nt_time_now();
        s_stress_scene.palettes = 0U;
        s_stress_scene.palette_entries = 0U;
        s_stress_scene.palette_upload_bytes = 0U;
        s_stress_scene.occupancy_pct = 0.0F;
        s_stress_scene.single_fetch_count = single_fetch;
        s_stress_scene.dual_fetch_count = dual_fetch;
        s_stress_scene.sample_ms = 0.0;
        s_stress_scene.fk_ms = 0.0;
        s_stress_scene.palette_ms = 0.0;
        s_stress_scene.flush_ms = 0.0;
        s_stress_scene.lookup_pack_ms = (t1 - t0) * 1000.0;
    }

    s_stress_frame.visible = visible;
    s_stress_frame.ready = true;
}

static void stress_draw(void) {
    if (!s_stress_frame.ready) {
        return;
    }
    if (s_stress_scene.viewport_small) {
        nt_gfx_set_viewport(0, 0, 16, 16);
        nt_gfx_set_scissor(0, 0, 16, 16);
    }
    const uint32_t draws_before = nt_gfx_draw_calls(&g_nt_gfx.counters);
    const uint64_t instances_before = g_nt_gfx.counters.instances;
    /* Distinct measured segment keeps warm-up GPU queries out of --frames averages. */
    nt_gfx_begin_segment(nt_example_frames_measuring() ? "stress_skinned_meas" : "stress_skinned");
    if (s_stress_frame.visible > 0U) {
        const nt_buffer_t buf = nt_gfx_frame_buffer(NT_GFX_FRAME_VERTEX);
        const bool is_baked = s_stress_scene.mode != STRESS_MODE_CPU;
        const nt_texture_t body_tex = is_baked ? s_stress_scene.body_bank.texture : s_skeletal_gpu.texture;
        const nt_texture_t clothes_tex = is_baked ? s_stress_scene.clothes_bank.texture : s_skeletal_gpu.texture;
        for (int pass = 0; pass < s_stress_scene.passes; ++pass) {
            for (uint32_t m = 0; m < KNIGHT_MESH_COUNT; ++m) {
                const nt_mesh_t mesh = (nt_mesh_t){nt_resource_get(knight_mesh_resource(m))};
                const bool is_body = m < MIX_MESH_COUNT;
                const uint32_t offset = is_body ? s_stress_frame.body_offset : s_stress_frame.clothes_offset;
                const nt_texture_t def_tex = is_body ? body_tex : clothes_tex;
                nt_mesh_renderer_draw_skinned(mesh, s_skin_material[RIG_KNIGHT], def_tex, s_stress_layout, buf, offset, s_stress_frame.visible);
            }
        }
    }
    nt_gfx_end_segment();
    s_stress_scene.draws = nt_gfx_draw_calls(&g_nt_gfx.counters) - draws_before;
    s_stress_scene.instances = (uint32_t)(g_nt_gfx.counters.instances - instances_before);
}

static void end_stage(void) {
    nt_shape_renderer_flush();
    nt_gfx_set_scissor_enabled(false);
    nt_gfx_set_viewport(0, 0, (int)g_nt_window.fb_width, (int)g_nt_window.fb_height);
}
// #endregion

// #region scene registry callbacks

static void switch_scene(int next_scene) {
    if (next_scene == s_active_scene) {
        return;
    }
    NT_ASSERT(next_scene >= 0 && next_scene < SKELETAL_SCENE_COUNT && "switch_scene: invalid scene index");
    cancel_scene_input();
    reset_camera();
    s_active_scene = next_scene;
    s_fit_pending = true;

    s_skip_scene_interaction_this_frame = true;
}

static void reset_active_scene(void) {
    s_scene_registry[s_active_scene].reset();
    reset_camera();
    cancel_scene_input();
    s_skip_scene_interaction_this_frame = true;
}
// #endregion

// #region frame and init
/* Both packs come from the same CDN folder or the local assets dir. */
static void mount_pack(const char *name) {
    char path[256];
#ifdef NT_CDN_URL
    const int len = snprintf(path, sizeof path, "%s/skeletal_showcase/%s.ntpack", NT_CDN_URL, name);
#else
    const int len = snprintf(path, sizeof path, "assets/%s.ntpack", name);
#endif
    NT_ASSERT(len > 0 && len < (int)sizeof path && "skeletal_showcase: pack path truncated");
    const nt_hash32_t pack_id = nt_hash32_str(name);
    (void)nt_resource_mount(pack_id, 100);
    (void)nt_resource_load_auto(pack_id, path);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static void frame(void) {
    nt_window_poll();
    nt_example_frames_begin();
#ifdef NT_DEVAPI_ENABLED
    nt_devapi_update();
#endif
    nt_gfx_begin_frame();
    if (g_nt_gfx.context_restored) {
        nt_resource_invalidate(NT_ASSET_TEXTURE);
        nt_resource_invalidate(NT_ASSET_MESH);
        restore_mesh_scene();
        nt_shape_renderer_restore_gpu();
        nt_program_ref_drop(&s_sprite_program);
        nt_program_ref_drop(&s_text_program);
        nt_resource_invalidate(NT_ASSET_SHADER_CODE);
        s_atlas_bound = false;
    }
    if (!nt_example_frames_on()) {
        nt_input_poll();
    }
    nt_arena_reset(&g_nt_mem_scratch);
    nt_resource_step();
    refresh_views();
    link_programs();
    try_bind_resources();

    const float fb_w = (float)(g_nt_window.fb_width > 0 ? g_nt_window.fb_width : 800);
    const float fb_h = (float)(g_nt_window.fb_height > 0 ? g_nt_window.fb_height : 600);
    s_frame_uniforms = (nt_frame_uniforms_t){
        .resolution = {fb_w, fb_h, 1.0F / fb_w, 1.0F / fb_h},
        .time = {0.0F, g_nt_app.dt},
        .near_far = {CAMERA_NEAR * s_fit_scale, CAMERA_FAR * s_fit_scale},
    };

    nt_font_step();
    const bool render_enabled = nt_app_render_enabled();

    const nt_material_info_t *sprite_info = nt_material_get_info(s_sprite_material);
    const nt_material_info_t *text_info = nt_material_get_info(s_text_material);
    const bool ready = s_atlas_bound && s_font_bound && sprite_info != NULL && text_info != NULL && nt_gfx_program_ready(sprite_info->program) && nt_gfx_program_ready(text_info->program);
    if (ready) {
        const float css_w = g_nt_window.width > 0U ? (float)g_nt_window.width : fb_w;
        const float css_h = g_nt_window.height > 0U ? (float)g_nt_window.height : fb_h;
        nt_ui_scale_desc_t scale_desc = {.ref_w = 800.0F, .ref_h = 600.0F, .mode = NT_UI_SCALE_EXPAND};
        s_ui_scale = nt_ui_compute_scale(&scale_desc, css_w, css_h);
        const float dpr_x = css_w > 0.0F ? fb_w / css_w : 1.0F;
        const float dpr_y = css_h > 0.0F ? fb_h / css_h : 1.0F;
        s_ui_scale.scale_x *= dpr_x;
        s_ui_scale.scale_y *= dpr_y;
        s_ui_scale.fb_w = fb_w;
        s_ui_scale.fb_h = fb_h;
        declare_ui(&s_ui_scale);
    }
    /* After nt_ui_begin, which fixed this frame's keyboard owner: a key the UI takes is no hotkey. */
    if (!nt_ui_wants_keyboard(s_ui) && nt_input_key_is_pressed(NT_KEY_R)) {
        reset_active_scene();
    }
#ifndef NT_PLATFORM_WEB
    if (!nt_ui_wants_keyboard(s_ui) && nt_input_key_is_pressed(NT_KEY_ESCAPE)) {
        nt_app_quit();
    }
#endif
    const skeletal_scene_desc_t *scene = &s_scene_registry[s_active_scene];
    scene->update();
    const bool split = s_order_two_passes && scene->draw == ordering_draw;
    if (ready) {
        s_stage_bbox = nt_ui_get_bbox(s_ui, nt_ui_id(STAGE_ID));
        const float camera_width = s_stage_bbox.width / (split ? 2.0F : 1.0F);
        const bool stage_resized = fabsf(s_camera_fit_width - camera_width) > 0.5F || fabsf(s_camera_fit_height - s_stage_bbox.height) > 0.5F;
        if (stage_resized && s_stage_bbox.found && s_stage_bbox.height > 1.0F) {
            fit_camera_to_stage(camera_width, s_stage_bbox.height);
            s_camera_fit_width = camera_width;
            s_camera_fit_height = s_stage_bbox.height;
        }
        update_stage_camera(&g_nt_input.pointers[g_nt_input.primary], &s_ui_scale);
    }
    const bool draw_stage = ready && render_enabled;
    if (draw_stage && scene->prepare != NULL) {
        scene->prepare();
    }
    if (render_enabled) {
        nt_gfx_begin_pass(&(nt_pass_desc_t){.clear_color = {0.035F, 0.05F, 0.08F, 1.0F}, .clear_depth = 1.0F});
    }
    if (draw_stage) {
        nt_gfx_set_scissor_enabled(true);
        nt_shape_renderer_set_depth(true);
        if (!split) {
            stage_viewport(0, 1);
        }
        scene->draw();
        end_stage();

        nt_ui_make_screen_view_proj(s_ui_scale.logical_w, s_ui_scale.logical_h, s_frame_uniforms.view_proj);
        nt_gfx_bind_uniform_block(NT_GFX_SLOT_GLOBALS, &s_frame_uniforms, sizeof s_frame_uniforms);
        nt_ui_target_t target = nt_ui_scale_make_target(&s_ui_scale);
        nt_ui_walk(s_ui, &target);
    }
    if (render_enabled) {
        nt_gfx_end_pass();
    }
    nt_gfx_end_frame();
    const bool stress_active = s_scene_registry[s_active_scene].draw == stress_draw;
    const bool baked_crowd_active = s_scene_registry[s_active_scene].draw == baked_crowd_draw;
    if (stress_active) {
        uint64_t gpu_ns = 0;
        bool got = false;
        while (nt_gfx_poll_segment_time_ns("stress_skinned", &gpu_ns)) {
            s_stress_scene.gpu_ms = (double)gpu_ns / 1000000.0;
            got = true;
        }
        if (!got && !nt_gfx_is_gpu_timing_supported()) {
            s_stress_scene.gpu_ms = -1.0;
        }
    }
    bool scene_ready = ordering_ready();
    if (stress_active) {
        scene_ready = stress_ready() && s_stress_frame.ready;
    } else if (baked_crowd_active) {
        scene_ready = baked_crowd_ready() && s_baked_crowd.ready;
    }
    const bool frames_ready = draw_stage && scene_ready;
#ifndef NT_PLATFORM_WEB
    const bool stress_meas = stress_active && frames_ready && nt_example_frames_measuring();
    const bool stress_meas_last = stress_meas && nt_example_frames_is_last();
    if (stress_meas) {
        uint64_t gpu_ns = 0;
        while (nt_gfx_poll_segment_time_ns("stress_skinned_meas", &gpu_ns)) {
            const double gpu_ms = (double)gpu_ns / 1000000.0;
            s_stress_scene.gpu_ms = gpu_ms;
            s_stress_scene.sum_gpu_ms += gpu_ms;
            ++s_stress_scene.gpu_samples;
        }
        if (s_stress_scene.mode == STRESS_MODE_CPU) {
            const double joints_total = (double)s_stress_scene.visible * (double)s_stress_scene.skel->joint_count;
            const double entries_total = (double)s_stress_scene.palette_entries;
            if (joints_total > 0.0 && entries_total > 0.0) {
                s_stress_scene.sum_sample_ns_j += (s_stress_scene.sample_ms * 1e6) / joints_total;
                s_stress_scene.sum_fk_ns_j += (s_stress_scene.fk_ms * 1e6) / joints_total;
                s_stress_scene.sum_pal_ns_e += (s_stress_scene.palette_ms * 1e6) / entries_total;
                ++s_stress_scene.vis_frames;
            }
            s_stress_scene.sum_flush_ms += s_stress_scene.flush_ms;
        } else if (s_stress_scene.visible > 0U) {
            s_stress_scene.sum_lookup_pack_ns_c += (s_stress_scene.lookup_pack_ms * 1e6) / (double)s_stress_scene.visible;
            ++s_stress_scene.vis_frames;
        }
        ++s_stress_scene.meas_frames;
    }
#endif
    nt_example_frames_end(frames_ready);
#ifndef NT_PLATFORM_WEB
    if (stress_meas_last) {
        /* Poll again after nt_example_frames_end's readback retires in-flight GPU queries (including --frames 1). */
        uint64_t gpu_ns = 0;
        while (nt_gfx_poll_segment_time_ns("stress_skinned_meas", &gpu_ns)) {
            const double gpu_ms = (double)gpu_ns / 1000000.0;
            s_stress_scene.gpu_ms = gpu_ms;
            s_stress_scene.sum_gpu_ms += gpu_ms;
            ++s_stress_scene.gpu_samples;
        }
        const double mf = (double)s_stress_scene.meas_frames;
        const double vf = s_stress_scene.vis_frames > 0U ? (double)s_stress_scene.vis_frames : 1.0;
        const double gpu_avg = s_stress_scene.gpu_samples > 0U ? s_stress_scene.sum_gpu_ms / (double)s_stress_scene.gpu_samples : -1.0;
        const uint32_t bank_bytes = s_stress_scene.mode != STRESS_MODE_CPU
                                        ? (bank_texture_bytes(&s_stress_scene.body_bank, s_stress_scene.baked_format) + bank_texture_bytes(&s_stress_scene.clothes_bank, s_stress_scene.baked_format))
                                        : 0U;
        (void)printf("[stress] mode=%s lod=%s chars=%d passes=%d cull=%d small_vp=%d visible=%u culled=%u draws=%u instances=%u palettes=%u pal_up=%u inst_up=%u bank_bytes=%u occ=%.1f%% "
                     "sample_ns_j=%.2f fk_ns_j=%.2f pal_pack_ns_e=%.2f flush_ms=%.3f lookup_pack_ns_c=%.1f f1=%u f2=%u gpu_ms=%.3f gpu_samples=%u\n",
                     s_stress_mode_cli[s_stress_scene.mode], s_stress_lod_cli[s_stress_scene.lod], s_stress_scene.count, s_stress_scene.passes, (int)s_stress_scene.culling,
                     (int)s_stress_scene.viewport_small, s_stress_scene.visible, s_stress_scene.culled, s_stress_scene.draws, s_stress_scene.instances, s_stress_scene.palettes,
                     s_stress_scene.palette_upload_bytes, s_stress_scene.instance_upload_bytes, bank_bytes, (double)s_stress_scene.occupancy_pct, s_stress_scene.sum_sample_ns_j / vf,
                     s_stress_scene.sum_fk_ns_j / vf, s_stress_scene.sum_pal_ns_e / vf, s_stress_scene.sum_flush_ms / mf, s_stress_scene.sum_lookup_pack_ns_c / vf, s_stress_scene.single_fetch_count,
                     s_stress_scene.dual_fetch_count, gpu_avg, s_stress_scene.gpu_samples);
        (void)fflush(stdout);
    }
#endif
    if (render_enabled) {
#ifdef NT_DEVAPI_ENABLED
        nt_devapi_frame_rendered();
#endif
        nt_window_swap_buffers();
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static int select_initial_scene_from_cli(int argc, char *argv[]) {
    bool cli_stress = false;
    bool cli_baked_crowd = false;
    for (int i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--scene") == 0) {
            if (strcmp(argv[i + 1], "stress") == 0) {
                cli_stress = true;
                cli_baked_crowd = false;
            } else if (strcmp(argv[i + 1], "baked_crowd") == 0) {
                cli_baked_crowd = true;
                cli_stress = false;
            }
        } else if (strcmp(argv[i], "--mode") == 0) {
            bool matched = false;
            for (int m = 0; m < STRESS_MODE_COUNT; ++m) {
                if (strcmp(argv[i + 1], s_stress_mode_cli[m]) == 0) {
                    s_stress_scene.init_mode = (stress_mode_t)m;
                    matched = true;
                }
            }
            if (!matched) {
                nt_log_warn("skeletal_showcase: unknown --mode '%s' (expected cpu|baked-fp32|baked-fp16)", argv[i + 1]);
            }
        } else if (strcmp(argv[i], "--lod") == 0) {
            bool matched = false;
            for (int l = 0; l < STRESS_LOD_COUNT; ++l) {
                if (strcmp(argv[i + 1], s_stress_lod_cli[l]) == 0) {
                    s_stress_scene.init_lod = (stress_lod_t)l;
                    matched = true;
                }
            }
            if (!matched) {
                nt_log_warn("skeletal_showcase: unknown --lod '%s' (expected off|mixed|all)", argv[i + 1]);
            }
        }
    }
    if (cli_stress) {
        const uint32_t max_chars = STRESS_MAX_CHARS;
        uint32_t chars = nt_example_arg_u32(argc, argv, "--chars", 100U);
        uint32_t passes = nt_example_arg_u32(argc, argv, "--passes", 1U);
        if (chars < 1U) {
            chars = 1U;
        } else if (chars > max_chars) {
            chars = max_chars;
        }
        if (passes < 1U) {
            passes = 1U;
        } else if (passes > STRESS_MAX_PASSES) {
            passes = STRESS_MAX_PASSES;
        }
        s_stress_scene.init_count = (int)chars;
        s_stress_scene.init_passes = (int)passes;
        s_stress_scene.init_culling = nt_example_arg_u32(argc, argv, "--cull", 1U) != 0U;
        s_stress_scene.init_viewport_small = nt_example_arg_u32(argc, argv, "--viewport-small", 0U) != 0U;
    }
    stress_reset();
    /* --frames defaults to Order & Instancing unless --scene stress or --scene baked_crowd is passed. */
    void (*target_draw)(void) = NULL;
    if (cli_stress) {
        target_draw = stress_draw;
    } else if (cli_baked_crowd) {
        target_draw = baked_crowd_draw;
    } else if (nt_example_frames_on()) {
        target_draw = ordering_draw;
    }
    for (int i = 0; i < SKELETAL_SCENE_COUNT; ++i) {
        if (target_draw != NULL && s_scene_registry[i].draw == target_draw) {
            return i;
        }
    }
    return 0;
}

int main(int argc, char *argv[]) {
    nt_engine_config_t config = {.app_name = "skeletal_showcase"};
    if (nt_engine_init(&config) != NT_OK) {
        return 1;
    }
    nt_log_info("engine %s", nt_version_engine());
    g_nt_window.width = 1280;
    g_nt_window.height = 800;
    nt_window_init();
    nt_example_frames_init(argc, argv);
    nt_input_init();
    nt_gfx_desc_t gfx_desc = nt_gfx_desc_defaults();
#ifdef NT_DEVAPI_GROUP_GFX
    gfx_desc.capture_capacity = 16384;               /* gfx.record: records of one frame */
    gfx_desc.capture_string_capacity = 512U * 1024U; /* gfx.record: string bytes of one frame */
#endif
    gfx_desc.depth = true;
    gfx_desc.max_meshes = 32;
    gfx_desc.max_vertex_inputs = 160;
    gfx_desc.max_shaders = 32;
    gfx_desc.max_programs = 16;
    gfx_desc.max_pipelines = 32;
    gfx_desc.max_buffers = 128;
    gfx_desc.max_textures = 32;
    /* Worst frame: Stress direct instancing (2 bindings * STRESS_MAX_CHARS = 256 KiB, reused across passes). */
    gfx_desc.frame_capacity[NT_GFX_FRAME_VERTEX] = (STRESS_MAX_CHARS * 2U * (uint32_t)sizeof(nt_skinned_mesh_instance_t)) + SKELETAL_SHOWCASE_UI_VERTEX_BYTES + SKELETAL_SHOWCASE_SHAPE_VERTEX_BYTES;
    gfx_desc.frame_capacity[NT_GFX_FRAME_INDEX] = SKELETAL_SHOWCASE_UI_INDEX_BYTES;
    nt_gfx_init(&gfx_desc);
    nt_http_init();
#ifndef NT_PLATFORM_WEB
    nt_fs_init();
#endif
    nt_resource_init(&(nt_resource_desc_t){0});
    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof s_scratch_mem);
    nt_resource_register_type(NT_ASSET_TEXTURE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_texture, .deactivate = nt_gfx_deactivate_texture});
    nt_resource_register_type(NT_ASSET_MESH, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_mesh, .deactivate = nt_gfx_deactivate_mesh, .on_post_resolve = on_mesh_published});
    nt_resource_register_type(NT_ASSET_SHADER_CODE, &(nt_resource_type_desc_t){.activate = nt_gfx_activate_shader, .deactivate = nt_gfx_deactivate_shader});
    /* Capacity counts every skeletal asset of the mounted packs: an NSKL and an NSKN per imported rig plus the clips. */
    nt_skeletal_assets_init(SKELETAL_ASSET_COUNT);
    nt_resource_register_type(NT_ASSET_SKELETON, &(nt_resource_type_desc_t){.activate = nt_skeletal_assets_activate_skeleton, .deactivate = nt_skeletal_assets_deactivate});
    nt_resource_register_type(NT_ASSET_SKIN_BINDING, &(nt_resource_type_desc_t){.activate = nt_skeletal_assets_activate_skin_binding, .deactivate = nt_skeletal_assets_deactivate});
    nt_resource_register_type(NT_ASSET_CLIP, &(nt_resource_type_desc_t){.activate = nt_skeletal_assets_activate_clip, .deactivate = nt_skeletal_assets_deactivate});
    nt_atlas_init();
    nt_material_init(&(nt_material_desc_t){.max_materials = 24});
    nt_font_init(&(nt_font_desc_t){.max_fonts = 1});
    nt_shape_renderer_init();
    nt_ui_module_init();
    nt_ui_create_desc_t ui_desc = nt_ui_create_desc_defaults();
    ui_desc.max_elements = 1024;
    s_ui = nt_ui_create_context(s_ui_arena, sizeof s_ui_arena, &ui_desc);
    NT_ASSERT(s_ui != NULL);

    mount_pack("skeletal_showcase");
    mount_pack("skeletal_showcase_clips");
    s_sprite_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_VERT, NT_ASSET_SHADER_CODE);
    s_sprite_program.label = "skeletal_showcase/sprite";
    s_sprite_program.fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SPRITE_FRAG, NT_ASSET_SHADER_CODE);
    s_text_program.vs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_VERT, NT_ASSET_SHADER_CODE);
    s_text_program.label = "skeletal_showcase/text";
    s_text_program.fs = nt_resource_request(ASSET_SHADER_ASSETS_SHADERS_SLUG_TEXT_FRAG, NT_ASSET_SHADER_CODE);
    s_atlas = nt_resource_request(ASSET_ATLAS_SKELETAL_SHOWCASE_UI, NT_ASSET_ATLAS);

    s_rig_resource[RIG_FOX] = nt_resource_request(ASSET_SKELETON_SKELETAL_SHOWCASE_FOX_NSKL, NT_ASSET_SKELETON);
    s_rig_resource[RIG_CESIUMMAN] = nt_resource_request(ASSET_SKELETON_SKELETAL_SHOWCASE_CESIUMMAN_NSKL, NT_ASSET_SKELETON);
    s_rig_resource[RIG_KNIGHT] = nt_resource_request(ASSET_SKELETON_SKELETAL_SHOWCASE_KAYKIT_NSKL, NT_ASSET_SKELETON);
    for (int i = 0; i < CLIP_COUNT; ++i) {
        if (s_clips[i].id.value != 0) {
            s_clip_resource[i] = nt_resource_request(s_clips[i].id, NT_ASSET_CLIP);
        }
    }
    s_sprite_material = nt_material_create(&(nt_material_create_desc_t){.blend = nt_blend_alpha_premultiplied(), .cull_mode = NT_CULL_NONE, .label = "skeletal_showcase_sprite"});
    s_text_material = nt_material_create(&(nt_material_create_desc_t){.blend = nt_blend_alpha_premultiplied(), .cull_mode = NT_CULL_NONE, .label = "skeletal_showcase_text"});
    s_font = nt_font_create(&(nt_font_create_desc_t){.max_glyphs = 256, .measure_cache_size = 256});
    nt_ui_set_sprite_material(s_ui, s_sprite_material);
    nt_ui_set_text_material(s_ui, s_text_material);

#ifdef NT_DEVAPI_ENABLED
    if (nt_devapi_init() != NT_OK) {
        nt_log_error("skeletal_showcase: devapi init failed");
        return 1;
    }
    nt_devapi_register_default();
#ifdef NT_DEVAPI_GROUP_UI
    static nt_devapi_ui_context s_ui_ctxs[1];
    s_ui_ctxs[0] = (nt_devapi_ui_context){.name = "showcase", .ctx = s_ui};
    nt_devapi_ui_set_contexts(s_ui_ctxs, NT_COUNTOF(s_ui_ctxs));
#endif
#ifndef NT_PLATFORM_WEB
    uint16_t devapi_port = 0;
    if (!nt_devapi_net_port_from_env(NT_DEVAPI_DEFAULT_PORT, &devapi_port) || !nt_devapi_net_start(devapi_port)) {
        nt_log_error("skeletal_showcase: devapi server did not start");
        nt_devapi_shutdown();
        return 1;
    }
#else
    nt_devapi_web_install_shim();
#endif
#endif

    init_humanoid();
    init_mesh_scene();
    ordering_reset();
    init_ui_styles();
    s_skinned_scene.player.rig = RIG_FOX;
    skinned_reset();
    mixing_reset();
    baked_crowd_reset();
    switch_scene(select_initial_scene_from_cli(argc, argv));
#ifdef NT_PLATFORM_WEB
    nt_platform_web_loading_complete();
#endif
    nt_app_run(frame);

#ifndef NT_PLATFORM_WEB
#ifdef NT_DEVAPI_ENABLED
    nt_devapi_net_stop();
    nt_devapi_shutdown();
#endif
    nt_ui_destroy_context(s_ui);
    nt_ui_module_shutdown();
    nt_text_renderer_shutdown();
    nt_sprite_renderer_shutdown();
    nt_shape_renderer_shutdown();
    nt_font_destroy(s_font);
    nt_font_shutdown();
    shutdown_mesh_scene();
    nt_material_destroy(s_sprite_material);
    nt_material_destroy(s_text_material);
    nt_material_shutdown();
    nt_resource_shutdown();
    nt_skeletal_assets_shutdown();
    nt_fs_shutdown();
    nt_http_shutdown();
    nt_hash_shutdown();
    nt_gfx_shutdown();
    nt_input_shutdown();
    nt_window_shutdown();
    nt_engine_shutdown();
#endif
    return 0;
}
// #endregion
