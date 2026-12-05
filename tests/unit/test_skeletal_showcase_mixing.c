#include <string.h>

#ifdef NT_DEVAPI_ENABLED
#undef NT_DEVAPI_ENABLED
#endif
#define main nt_skeletal_showcase_main
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the showcase's real game-owned controller.
#include "../../examples/skeletal_showcase/main.c"
#undef main

#include "test_helpers/nt_assert_trap.h"
#include "unity.h"

static nt_skeletal_trs_t s_test_rest[3];
static nt_skeletal_trs_t s_test_clip_base[MIX_CLIP_COUNT][3];
static uint16_t s_test_parent[3];
static uint16_t s_test_subtree_end[3];
static uint32_t s_test_joint_ids[3];
static nt_skeletal_skeleton_t s_test_skeleton;
static nt_skin_binding_t s_test_skin;
static nt_skeletal_clip_t s_test_clips[MIX_CLIP_COUNT];

void setUp(void) {
    nt_test_assert_install();
    memset(&s_mixing_scene, 0, sizeof s_mixing_scene);
    memset(s_test_rest, 0, sizeof s_test_rest);
    memset(s_test_clip_base, 0, sizeof s_test_clip_base);
    for (uint32_t j = 0; j < 3; ++j) {
        s_test_rest[j].q[3] = 1.0F;
        s_test_rest[j].s[0] = s_test_rest[j].s[1] = s_test_rest[j].s[2] = 1.0F;
        s_test_parent[j] = j == 0 ? NT_SKELETAL_NO_PARENT : (uint16_t)(j - 1U);
        s_test_subtree_end[j] = 3;
        s_test_joint_ids[j] = nt_hash32_str(j == 1 ? "spine" : "joint").value;
    }
    s_test_skeleton = (nt_skeletal_skeleton_t){.parent = s_test_parent, .subtree_end = s_test_subtree_end, .joint_id = s_test_joint_ids, .rest = s_test_rest, .joint_count = 3};
    s_mixing_scene.skel = &s_test_skeleton;
    s_test_skin = (nt_skin_binding_t){.any_pose_radius = 2.0F, .palette_count = 3};
    s_mixing_scene.skin = &s_test_skin;
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        memcpy(s_test_clip_base[i], s_test_rest, sizeof s_test_rest);
        s_test_clip_base[i][0].t[0] = (float)i;
        s_test_clip_base[i][1].t[1] = 10.0F * (float)i;
        s_test_clip_base[i][2].t[2] = 100.0F * (float)i;
        s_test_clips[i] = (nt_skeletal_clip_t){.duration = 1.0, .base = s_test_clip_base[i], .r_root = (float)i, .sample_count = 1, .joint_count = 3};
        s_mixing_scene.clips[i] = &s_test_clips[i];
    }
    s_mixing_scene.transition_duration = 1.0F;
    s_mixing_scene.pending_target = -1;
    g_nt_app.dt = 0.0F;
}

void tearDown(void) {}

static void test_blend_space_uses_adjacent_normalized_weights(void) {
    float gains[3];
    mixing_blend_gains(0.25F, true, gains);
    TEST_ASSERT_TRUE(fabsf(gains[0] - 0.5F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(gains[1] - 0.5F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(gains[2]) < 1e-6F);
    mixing_blend_gains(0.25F, false, gains);
    TEST_ASSERT_TRUE(fabsf(gains[0]) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(gains[1] - 0.75F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(gains[2] - 0.25F) < 1e-6F);
}

static void test_blend_space_skips_zero_gain_sampling_without_previews(void) {
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_WALK, true);
    mixing_assign_slot(2, MIX_CLIP_RUN, true);
    s_mixing_scene.blend = 0.25F;
    s_mixing_scene.phase = 0.5F;
    s_mixing_scene.paused = true;

    nt_skeletal_trs_t *poses[MIX_TRACK_COUNT] = {0};
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update_blend_space(poses);
    TEST_ASSERT_NULL(poses[0]);
    TEST_ASSERT_NOT_NULL(poses[1]);
    TEST_ASSERT_NOT_NULL(poses[2]);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[0].t[0] - 1.25F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[1].t[1] - 12.5F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[2].t[2] - 125.0F) < 1e-6F);

    s_mixing_scene.show_sources = true;
    for (uint32_t i = 0; i < MIX_TRACK_COUNT; ++i) {
        poses[i] = NULL;
    }
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update_blend_space(poses);
    TEST_ASSERT_NOT_NULL(poses[0]);
}

static void test_zero_gain_track_stays_occupied_and_advances(void) {
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_WALK, true);
    s_mixing_scene.slots[0].gain = 1.0F;
    s_mixing_scene.slots[1].gain = 0.0F;
    mixing_advance_tracks(0.25);
    TEST_ASSERT_TRUE(fabs(s_mixing_scene.slots[0].time - 0.25) < 1e-12);
    TEST_ASSERT_TRUE(fabs(s_mixing_scene.slots[1].time - 0.25) < 1e-12);
    TEST_ASSERT_TRUE(s_mixing_scene.slots[1].occupied);
}

static void test_assigning_an_occupied_slot_asserts(void) {
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    NT_TEST_EXPECT_ASSERT(mixing_assign_slot(0, MIX_CLIP_RUN, true));
}

static void test_interruption_captures_exact_signal_before_reuse(void) {
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    nt_skeletal_trs_t signal[3];
    memcpy(signal, s_test_rest, sizeof signal);
    signal[0].t[0] = 7.25F;
    signal[1].q[2] = 0.25F;
    signal[1].q[3] = sqrtf(1.0F - (0.25F * 0.25F));
    s_mixing_scene.pending_target = MIX_CLIP_JUMP;
    mixing_process_interruption(signal);
    TEST_ASSERT_EQUAL_MEMORY(signal, s_mixing_scene.snapshot, sizeof signal);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[0].occupied);
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_JUMP, s_mixing_scene.slots[1].clip);
    TEST_ASSERT_TRUE(s_mixing_scene.using_snapshot);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.transition_elapsed) < 1e-6F);

    nt_skeletal_trs_t top[3];
    nt_skeletal_trs_t out[3];
    memcpy(top, s_test_rest, sizeof top);
    top[0].t[0] = -4.0F;
    nt_skeletal_override(s_mixing_scene.snapshot, top, NULL, 0.0F, 3, out);
    TEST_ASSERT_EQUAL_MEMORY(signal, out, sizeof signal);
}

static void test_repeated_interruptions_reuse_one_snapshot(void) {
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    nt_skeletal_trs_t signal[3];
    memcpy(signal, s_test_rest, sizeof signal);
    nt_skeletal_trs_t *const snapshot_address = s_mixing_scene.snapshot;
    for (uint32_t i = 0; i < 64; ++i) {
        signal[0].t[0] = (float)i;
        s_mixing_scene.pending_target = (i & 1U) != 0U ? MIX_CLIP_RUN : MIX_CLIP_JUMP;
        mixing_process_interruption(signal);
    }
    TEST_ASSERT_TRUE(snapshot_address == s_mixing_scene.snapshot);
    TEST_ASSERT_EQUAL_UINT32(64, s_mixing_scene.handoff_count);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.snapshot[0].t[0] - 63.0F) < 1e-6F);
}

static void test_masks_and_composed_bound_come_from_the_loaded_rig(void) {
    mixing_init_factors();
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.upper[0]) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.lower[0] - 1.0F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.weighted[0] - 0.25F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.upper[1] - 1.0F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.lower[1]) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.weighted[1] - 3.0F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.root_radius - 6.0F) < 1e-6F);
}

static void test_fallen_to_stand_starts_from_the_final_death_pose(void) {
    mixing_fallen_to_stand();
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_DEATH, s_mixing_scene.slots[0].clip);
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_STAND_UP, s_mixing_scene.slots[1].clip);
    TEST_ASSERT_TRUE(s_mixing_scene.slots[0].time == s_mixing_scene.slots[0].duration);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[0].looping);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[1].looping);

    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[0].t[0] - (float)MIX_CLIP_DEATH) < 1e-6F);

    s_mixing_scene.transition_elapsed = s_mixing_scene.transition_duration;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_STAND_UP, s_mixing_scene.slots[0].clip);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[1].occupied);
}

static void test_get_up_requires_a_completed_death(void) {
    TEST_ASSERT_FALSE(mixing_can_get_up());
    mixing_pair(MIX_CLIP_RUN, MIX_CLIP_DEATH);
    TEST_ASSERT_FALSE(mixing_can_get_up());

    s_mixing_scene.slots[1].time = s_mixing_scene.slots[1].duration;
    s_mixing_scene.transition_elapsed = s_mixing_scene.transition_duration;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_TRUE(mixing_can_get_up());

    mixing_fallen_to_stand();
    TEST_ASSERT_FALSE(mixing_can_get_up());
}

static void test_crossfade_defaults_to_the_high_contrast_death_target(void) {
    s_mixing_scene.mode = MIX_MODE_CROSSFADE;
    mixing_configure_mode();
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_RUN, s_mixing_scene.slots[0].clip);
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_DEATH, s_mixing_scene.slots[1].clip);
}

static void test_partial_body_uses_joint_weights_and_releases_the_source(void) {
    s_mixing_scene.mode = MIX_MODE_PARTIAL_BODY;
    mixing_init_factors();
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    mixing_assign_slot(2, MIX_CLIP_PUNCH, true);
    s_mixing_scene.transition_elapsed = 0.5F;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[0].t[0] - 1.6F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[1].t[1] - 32.5F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[2].t[2] - 325.0F) < 1e-6F);

    s_mixing_scene.transition_elapsed = s_mixing_scene.transition_duration;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_RUN, s_mixing_scene.slots[0].clip);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[1].occupied);
}

static void test_override_strength_is_independent_of_base_gain_and_releases_the_source(void) {
    s_mixing_scene.mode = MIX_MODE_OVERRIDE;
    mixing_init_factors();
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    mixing_assign_slot(2, MIX_CLIP_PUNCH, true);
    s_mixing_scene.transition_elapsed = 0.5F;
    s_mixing_scene.base_gain_scale = 0.25F;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    nt_skeletal_trs_t first[3];
    memcpy(first, s_mixing_scene.final_pose, sizeof first);
    TEST_ASSERT_TRUE(fabsf(first[0].t[0] - 1.0F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(first[1].t[1] - 34.0F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(first[2].t[2] - 340.0F) < 1e-6F);

    s_mixing_scene.base_gain_scale = 2.0F;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_EQUAL_MEMORY(first, s_mixing_scene.final_pose, sizeof first);

    s_mixing_scene.transition_elapsed = s_mixing_scene.transition_duration;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_RUN, s_mixing_scene.slots[0].clip);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[1].occupied);
}

static void test_interruption_controller_preserves_the_visible_pose_at_handoff(void) {
    s_mixing_scene.mode = MIX_MODE_INTERRUPTION;
    mixing_init_factors();
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    mixing_assign_slot(2, MIX_CLIP_PUNCH, true);
    s_mixing_scene.transition_elapsed = 0.35F;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    nt_skeletal_trs_t before[3];
    memcpy(before, s_mixing_scene.final_pose, sizeof before);

    s_mixing_scene.pending_target = MIX_CLIP_JUMP;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_EQUAL_MEMORY(before, s_mixing_scene.final_pose, sizeof before);
    TEST_ASSERT_TRUE(s_mixing_scene.using_snapshot);
    TEST_ASSERT_TRUE(fabsf(mixing_alpha()) < 1e-6F);
    TEST_ASSERT_EQUAL_UINT32(1U, s_mixing_scene.handoff_count);
}

static void test_loading_configuration_preserves_a_queued_idle_interruption(void) {
    s_mixing_scene.mode = MIX_MODE_INTERRUPTION;
    mixing_request_interruption(MIX_CLIP_IDLE);
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_IDLE, s_mixing_scene.pending_target);
    mixing_init_factors();
    mixing_configure_mode();
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_IDLE, s_mixing_scene.pending_target);

    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_EQUAL_INT(-1, s_mixing_scene.pending_target);
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_IDLE, s_mixing_scene.slots[1].clip);
    TEST_ASSERT_EQUAL_UINT32(1U, s_mixing_scene.handoff_count);
}

static void test_requesting_the_live_clip_cancels_a_queued_interruption(void) {
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    s_mixing_scene.pending_target = MIX_CLIP_JUMP;
    mixing_request_interruption(MIX_CLIP_RUN);
    TEST_ASSERT_EQUAL_INT(-1, s_mixing_scene.pending_target);
}

static void test_zero_duration_interruption_displays_new_target_immediately(void) {
    s_mixing_scene.mode = MIX_MODE_INTERRUPTION;
    s_mixing_scene.show_sources = true;
    mixing_init_factors();
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    mixing_assign_slot(2, MIX_CLIP_PUNCH, true);
    s_mixing_scene.transition_duration = 0.0F;
    s_mixing_scene.transition_elapsed = 0.35F;
    s_mixing_scene.pending_target = MIX_CLIP_JUMP;
    g_nt_app.dt = 0.0F;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[0].t[0] - (float)MIX_CLIP_JUMP) < 1e-6F);
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_JUMP, s_mixing_scene.slots[0].clip);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[1].occupied);
    TEST_ASSERT_FALSE(s_mixing_scene.using_snapshot);
    TEST_ASSERT_NOT_NULL(s_mixing_scene.draw_model[1]);
    TEST_ASSERT_NULL(s_mixing_scene.draw_model[2]);
}

static void test_crossfade_uses_source_and_target_in_the_declared_order(void) {
    s_mixing_scene.mode = MIX_MODE_CROSSFADE;
    mixing_init_factors();
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    s_mixing_scene.transition_elapsed = 0.25F;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[0].t[0] - 0.5F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[1].t[1] - 5.0F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.final_pose[2].t[2] - 50.0F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.slots[0].gain - 0.75F) < 1e-6F);
    TEST_ASSERT_TRUE(fabsf(s_mixing_scene.slots[1].gain - 0.25F) < 1e-6F);
}

static void test_completed_crossfade_shows_only_live_source(void) {
    s_mixing_scene.mode = MIX_MODE_CROSSFADE;
    s_mixing_scene.show_sources = true;
    mixing_init_factors();
    mixing_assign_slot(0, MIX_CLIP_IDLE, true);
    mixing_assign_slot(1, MIX_CLIP_RUN, true);
    s_mixing_scene.transition_elapsed = s_mixing_scene.transition_duration;
    g_nt_app.dt = 0.0F;
    nt_arena_reset(&g_nt_mem_scratch);
    mixing_update();
    TEST_ASSERT_EQUAL_INT(MIX_CLIP_RUN, s_mixing_scene.slots[0].clip);
    TEST_ASSERT_FALSE(s_mixing_scene.slots[1].occupied);
    TEST_ASSERT_NOT_NULL(s_mixing_scene.draw_model[1]);
    TEST_ASSERT_NULL(s_mixing_scene.draw_model[2]);
}

static void test_culling_radius_pads_normalized_uint8_weights(void) {
    s_mixing_scene.root_radius = 3.0F;
    const float unpadded = s_test_skin.any_pose_radius + s_mixing_scene.root_radius;
    const float margin = s_test_skin.any_pose_radius * (4.0F / 255.0F);
    TEST_ASSERT_TRUE(fabsf(mixing_culling_radius() - (unpadded + margin)) < 1e-6F);
    memset(s_frame_uniforms.view_proj, 0, sizeof s_frame_uniforms.view_proj);
    /* Scale rows by 2 so unnormalized plane extraction (len == 2) fails the boundary check. */
    s_frame_uniforms.view_proj[0] = 2.0F;
    s_frame_uniforms.view_proj[5] = 2.0F;
    s_frame_uniforms.view_proj[10] = 2.0F;
    s_frame_uniforms.view_proj[15] = 2.0F;
    const float center_x[3] = {1.0F + unpadded + (0.5F * margin), 0.0F, 0.0F};
    const float center_ny[3] = {0.0F, -(1.0F + unpadded + (0.5F * margin)), 0.0F};
    const float center_nz[3] = {0.0F, 0.0F, -(1.0F + unpadded + (0.5F * margin))};
    TEST_ASSERT_FALSE(stage_sphere_visible(center_x, unpadded));
    TEST_ASSERT_TRUE(stage_sphere_visible(center_x, mixing_culling_radius()));
    TEST_ASSERT_FALSE(stage_sphere_visible(center_ny, unpadded));
    TEST_ASSERT_TRUE(stage_sphere_visible(center_ny, mixing_culling_radius()));
    TEST_ASSERT_FALSE(stage_sphere_visible(center_nz, unpadded));
    TEST_ASSERT_TRUE(stage_sphere_visible(center_nz, mixing_culling_radius()));
}

static void test_baked_crowd_slot_assignment_gates_baked_on_bank_and_allows_cpu(void) {
    memset(&s_baked_crowd, 0, sizeof s_baked_crowd);
    memset(&s_knight_banks, 0, sizeof s_knight_banks);
    s_baked_crowd.count = 12;
    s_baked_crowd.skel = &s_test_skeleton;
    for (uint32_t i = 0; i < MIX_CLIP_COUNT; ++i) {
        s_baked_crowd.clips[i] = &s_test_clips[i];
    }
    nt_skeletal_clip_t extra_clip = s_test_clips[0];
    extra_clip.duration = 2.5;
    s_baked_crowd.extra_clip = &extra_clip;
    s_baked_crowd.want_extra_bank = true;

    /* 7-clip bank (e.g. after a failed 8-clip swap): Baked NPCs must NOT receive slot 7. */
    s_knight_banks.clip_count = MIX_CLIP_COUNT;
    s_baked_crowd.play_mode = CROWD_PLAY_BAKED;
    baked_crowd_sync_assignments(true);
    for (uint32_t i = 0; i < (uint32_t)s_baked_crowd.count; ++i) {
        TEST_ASSERT_FALSE(s_baked_crowd.is_cpu[i]);
        TEST_ASSERT_LESS_THAN_UINT8(MIX_CLIP_COUNT, s_baked_crowd.clip_slot[i]);
    }

    /* CPU mode with the same 7-clip bank: CPU NPCs immediately receive slot 7 (Cheer). */
    s_baked_crowd.play_mode = CROWD_PLAY_CPU;
    baked_crowd_sync_assignments(true);
    TEST_ASSERT_EQUAL_UINT8(KNIGHT_EXTRA_BANK_SLOT, s_baked_crowd.clip_slot[0]);
    TEST_ASSERT_EQUAL_UINT8(KNIGHT_EXTRA_BANK_SLOT, s_baked_crowd.clip_slot[6]);

    /* Mixed 50/50 with 7-clip bank: CPU half gets slot 7, baked half stays < 7. */
    s_baked_crowd.play_mode = CROWD_PLAY_MIXED;
    baked_crowd_sync_assignments(true);
    TEST_ASSERT_TRUE(s_baked_crowd.is_cpu[0]);
    TEST_ASSERT_EQUAL_UINT8(KNIGHT_EXTRA_BANK_SLOT, s_baked_crowd.clip_slot[0]);
    TEST_ASSERT_FALSE(s_baked_crowd.is_cpu[6]);
    TEST_ASSERT_LESS_THAN_UINT8(MIX_CLIP_COUNT, s_baked_crowd.clip_slot[6]);

    /* Once both banks hold 8 clips, baked NPCs receive slot 7 too. */
    s_knight_banks.clip_count = KNIGHT_MAX_BANK_CLIPS;
    s_baked_crowd.play_mode = CROWD_PLAY_BAKED;
    baked_crowd_sync_assignments(true);
    TEST_ASSERT_EQUAL_UINT8(KNIGHT_EXTRA_BANK_SLOT, s_baked_crowd.clip_slot[0]);
    TEST_ASSERT_EQUAL_UINT8(KNIGHT_EXTRA_BANK_SLOT, s_baked_crowd.clip_slot[6]);
}

#if NT_ASSERT_MODE == NT_ASSERT_FULL
static void test_validate_clip_for_rig_traps_on_mismatch(void) {
    nt_skeletal_clip_t bad_id = s_test_clips[0];
    bad_id.rig_compat_id.value = 12345ULL;
    NT_TEST_EXPECT_ASSERT(validate_clip_for_rig(&s_test_skeleton, &bad_id));

    nt_skeletal_clip_t bad_joints = s_test_clips[0];
    bad_joints.joint_count = 99U;
    NT_TEST_EXPECT_ASSERT(validate_clip_for_rig(&s_test_skeleton, &bad_joints));
}
#endif

int main(void) {
    nt_arena_init(&g_nt_mem_scratch, s_scratch_mem, sizeof s_scratch_mem); /* the showcase's buffer */
    UNITY_BEGIN();
    RUN_TEST(test_blend_space_uses_adjacent_normalized_weights);
    RUN_TEST(test_blend_space_skips_zero_gain_sampling_without_previews);
    RUN_TEST(test_zero_gain_track_stays_occupied_and_advances);
    RUN_TEST(test_assigning_an_occupied_slot_asserts);
    RUN_TEST(test_interruption_captures_exact_signal_before_reuse);
    RUN_TEST(test_repeated_interruptions_reuse_one_snapshot);
    RUN_TEST(test_masks_and_composed_bound_come_from_the_loaded_rig);
    RUN_TEST(test_fallen_to_stand_starts_from_the_final_death_pose);
    RUN_TEST(test_get_up_requires_a_completed_death);
    RUN_TEST(test_crossfade_defaults_to_the_high_contrast_death_target);
    RUN_TEST(test_partial_body_uses_joint_weights_and_releases_the_source);
    RUN_TEST(test_override_strength_is_independent_of_base_gain_and_releases_the_source);
    RUN_TEST(test_interruption_controller_preserves_the_visible_pose_at_handoff);
    RUN_TEST(test_loading_configuration_preserves_a_queued_idle_interruption);
    RUN_TEST(test_requesting_the_live_clip_cancels_a_queued_interruption);
    RUN_TEST(test_zero_duration_interruption_displays_new_target_immediately);
    RUN_TEST(test_crossfade_uses_source_and_target_in_the_declared_order);
    RUN_TEST(test_completed_crossfade_shows_only_live_source);
    RUN_TEST(test_culling_radius_pads_normalized_uint8_weights);
    RUN_TEST(test_baked_crowd_slot_assignment_gates_baked_on_bank_and_allows_cpu);
#if NT_ASSERT_MODE == NT_ASSERT_FULL
    RUN_TEST(test_validate_clip_for_rig_traps_on_mismatch);
#endif
    const int result = UNITY_END();
    return result;
}
