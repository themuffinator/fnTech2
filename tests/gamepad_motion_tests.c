/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "client/gamepad_motion.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        g_failures++; \
    } \
} while (0)

#define CHECK_NEAR(actual, expected, eps) do { \
    float _a = (actual); \
    float _e = (expected); \
    if (!isfinite(_a) || fabsf(_a - _e) > (eps)) { \
        fprintf(stderr, "FAIL %s:%d: %s == %.5f (expected %.5f +/- %.5f)\n", \
                __FILE__, __LINE__, #actual, _a, _e, (float)(eps)); \
        g_failures++; \
    } \
} while (0)

static void test_gravity_space_gyro_projection_and_rws(void)
{
    in_gyro_state_t gs;
    IN_Gyro_Init(&gs);

    in_gyro_params_t p;
    memset(&p, 0, sizeof(p));
    p.space = IN_GYRO_SPACE_PLAYER;
    p.rws_yaw = 2.0f;
    p.rws_pitch = 1.5f;
    p.fov_scale = 1.0f;
    p.auto_calibrate = false;

    // 1. Upright controller: accel = (0, +9.80665, 0)
    const float accel_upright[3] = { 0.0f, 9.80665f, 0.0f };
    IN_Gyro_UpdateAccel(&gs, accel_upright, 0.01f);

    // Rotate 1 rad/s counter-clockwise around +Y (turn LEFT -> negative yaw_right_deg)
    const float turn_left[3] = { 0.0f, 1.0f, 0.0f };
    in_gyro_output_t out_upright = IN_Gyro_UpdateSample(&gs, turn_left, 0.01f, true, &p);
    float expected_yaw = -(1.0f * (180.0f / 3.14159265f) * 0.01f * 2.0f);
    CHECK_NEAR(out_upright.yaw_right_deg, expected_yaw, 0.02f);
    CHECK_NEAR(out_upright.pitch_down_deg, 0.0f, 0.02f);

    // 2. Reclined 45 deg toward player: world-up is (0, cos45, sin45)
    IN_Gyro_Init(&gs);
    const float c45 = 0.70710678f;
    const float accel_reclined[3] = { 0.0f, 9.80665f * c45, 9.80665f * c45 };
    IN_Gyro_UpdateAccel(&gs, accel_reclined, 0.01f);

    // Turning 1 rad/s left around world vertical produces omega = (0, c45, c45)
    const float turn_left_reclined[3] = { 0.0f, c45, c45 };
    in_gyro_output_t out_reclined = IN_Gyro_UpdateSample(&gs, turn_left_reclined, 0.01f, true, &p);
    CHECK_NEAR(out_reclined.yaw_right_deg, expected_yaw, 0.02f);
    CHECK_NEAR(out_reclined.pitch_down_deg, 0.0f, 0.02f);

    // 3. Flat horizontal orientation: +Z points straight up, accel = (0, 0, +9.80665)
    IN_Gyro_Init(&gs);
    const float accel_flat[3] = { 0.0f, 0.0f, 9.80665f };
    IN_Gyro_UpdateAccel(&gs, accel_flat, 0.01f);
    // Clockwise around +Z (turn RIGHT): omega_z = -1 rad/s -> positive yaw_right_deg
    const float turn_right_flat[3] = { 0.0f, 0.0f, -1.0f };
    in_gyro_output_t out_flat = IN_Gyro_UpdateSample(&gs, turn_right_flat, 0.01f, true, &p);
    CHECK_NEAR(out_flat.yaw_right_deg, -expected_yaw, 0.02f);
    CHECK_NEAR(out_flat.pitch_down_deg, 0.0f, 0.02f);

    // 4. Pitch UP (+omega_x) -> negative pitch_down_deg (look UP in Quake II)
    IN_Gyro_Init(&gs);
    IN_Gyro_UpdateAccel(&gs, accel_upright, 0.01f);
    const float pitch_up[3] = { 1.0f, 0.0f, 0.0f };
    in_gyro_output_t out_pitch = IN_Gyro_UpdateSample(&gs, pitch_up, 0.01f, true, &p);
    float expected_pitch = -(1.0f * (180.0f / 3.14159265f) * 0.01f * 1.5f);
    CHECK_NEAR(out_pitch.pitch_down_deg, expected_pitch, 0.02f);
    CHECK_NEAR(out_pitch.yaw_right_deg, 0.0f, 0.02f);

    // 5. Inactive gyro returns strictly 0 aim deltas
    in_gyro_output_t out_inactive = IN_Gyro_UpdateSample(&gs, turn_left, 0.01f, false, &p);
    CHECK_NEAR(out_inactive.yaw_right_deg, 0.0f, 1e-6f);
    CHECK_NEAR(out_inactive.pitch_down_deg, 0.0f, 1e-6f);

    // 6. Tightening suppresses tiny tremor without deadzone discontinuity
    p.tightening_dps = 10.0f;
    const float tiny_tremor[3] = { 0.0f, 0.05f, 0.0f }; // ~2.86 deg/s
    in_gyro_output_t out_tight = IN_Gyro_UpdateSample(&gs, tiny_tremor, 0.01f, true, &p);
    p.tightening_dps = 0.0f;
    in_gyro_output_t out_raw = IN_Gyro_UpdateSample(&gs, tiny_tremor, 0.01f, true, &p);
    CHECK(fabsf(out_tight.yaw_right_deg) > 0.0f);
    CHECK(fabsf(out_tight.yaw_right_deg) < fabsf(out_raw.yaw_right_deg) * 0.25f);

    // 7. NaN/Inf/jolt resilience
    const float nan_vec[3] = { NAN, INFINITY, -INFINITY };
    IN_Gyro_UpdateAccel(&gs, nan_vec, 0.01f);
    in_gyro_output_t out_nan = IN_Gyro_UpdateSample(&gs, nan_vec, 0.01f, true, &p);
    CHECK(isfinite(out_nan.yaw_right_deg) && isfinite(out_nan.pitch_down_deg));
    const float huge_jolt[3] = { 50.0f, 0.0f, 0.0f };
    float g_before_y = gs.gravity[1];
    IN_Gyro_UpdateAccel(&gs, huge_jolt, 0.01f);
    CHECK_NEAR(gs.gravity[1], g_before_y, 1e-5f);
}

static void test_gyro_manual_and_auto_calibration(void)
{
    in_gyro_state_t gs;
    IN_Gyro_Init(&gs);

    in_gyro_params_t p;
    memset(&p, 0, sizeof(p));
    p.space = IN_GYRO_SPACE_LOCAL;
    p.rws_yaw = 2.0f;
    p.rws_pitch = 2.0f;
    p.fov_scale = 1.0f;
    p.auto_calibrate = false;

    const float constant_drift[3] = { 0.04f, -0.06f, 0.02f };

    // Manual one-click calibration (1.0 s)
    IN_Gyro_StartCalibration(&gs, 1.0f);
    CHECK(gs.calibrating);
    for (int i = 0; i < 105; i++) {
        in_gyro_output_t o = IN_Gyro_UpdateSample(&gs, constant_drift, 0.01f, true, &p);
        CHECK_NEAR(o.yaw_right_deg, 0.0f, 1e-5f);
    }
    CHECK(!gs.calibrating);
    CHECK(gs.bias_valid);
    CHECK_NEAR(gs.bias[0], 0.04f, 0.002f);
    CHECK_NEAR(gs.bias[1], -0.06f, 0.002f);
    CHECK_NEAR(gs.bias[2], 0.02f, 0.002f);

    // After calibration, sitting at constant drift yields ~0 output
    in_gyro_output_t after_cal = IN_Gyro_UpdateSample(&gs, constant_drift, 0.01f, true, &p);
    CHECK_NEAR(after_cal.yaw_right_deg, 0.0f, 0.005f);
    CHECK_NEAR(after_cal.pitch_down_deg, 0.0f, 0.005f);

    // Motion during manual calibration resets progress cleanly
    IN_Gyro_StartCalibration(&gs, 1.0f);
    for (int i = 0; i < 20; i++)
        IN_Gyro_UpdateSample(&gs, constant_drift, 0.01f, true, &p);
    CHECK(IN_Gyro_GetCalibrationProgress(&gs) > 0.15f);
    const float violent_shake[3] = { 0.0f, 3.0f, 0.0f };
    IN_Gyro_UpdateSample(&gs, violent_shake, 0.01f, true, &p);
    CHECK(gs.cal_failed_motion);
    CHECK(IN_Gyro_GetCalibrationProgress(&gs) < 0.05f);

    // Automatic stationary drift calibration converges without manual trigger
    IN_Gyro_Init(&gs);
    p.auto_calibrate = true;
    for (int i = 0; i < 140; i++) {
        IN_Gyro_UpdateSample(&gs, constant_drift, 0.01f, true, &p);
    }
    CHECK(gs.bias_valid);
    CHECK_NEAR(gs.bias[1], -0.06f, 0.01f);
}

static void test_flick_stick_and_smooth_turn(void)
{
    in_flick_stick_state_t fs;
    IN_FlickStick_Reset(&fs);

    in_flick_stick_params_t fp = {
        .engage_threshold = 0.70f,
        .release_threshold = 0.55f,
        .flick_time_sec = 0.10f,
        .smooth_time_sec = 0.0f,
    };

    // Neutral stick produces 0
    CHECK_NEAR(IN_FlickStick_Update(&fs, 0.1f, 0.1f, 0.01f, &fp), 0.0f, 1e-6f);
    CHECK(!fs.engaged);

    // Flick RIGHT (+1, 0) -> total snap = +90 deg over 0.10s
    float total_yaw = 0.0f;
    for (int i = 0; i < 12; i++) {
        total_yaw += IN_FlickStick_Update(&fs, 1.0f, 0.0f, 0.01f, &fp);
    }
    CHECK(fs.engaged);
    CHECK_NEAR(total_yaw, 90.0f, 0.1f);

    // Sweep smoothly clockwise from RIGHT (+90) -> DOWN (+180) -> LEFT (-90) -> UP (0)
    // Total sweep should be +270 deg across the +/-180 seam with zero wrap glitch!
    float sweep_total = 0.0f;
    for (int step = 1; step <= 27; step++) {
        float deg = 90.0f + (float)step * 10.0f;
        float rad = deg * (3.14159265f / 180.0f);
        float rx = sinf(rad);
        float ry = -cosf(rad);
        sweep_total += IN_FlickStick_Update(&fs, rx, ry, 0.01f, &fp);
    }
    CHECK_NEAR(sweep_total, 270.0f, 0.5f);

    // Releasing below release_threshold disengages with 0 snap-back
    float release_delta = IN_FlickStick_Update(&fs, 0.0f, 0.0f, 0.01f, &fp);
    CHECK(!fs.engaged);
    CHECK_NEAR(release_delta, 0.0f, 1e-5f);

    // Flick DOWN (0, +1) -> +/-180 deg snap
    float back_total = 0.0f;
    for (int i = 0; i < 12; i++) {
        back_total += IN_FlickStick_Update(&fs, 0.0f, 1.0f, 0.01f, &fp);
    }
    CHECK_NEAR(fabsf(back_total), 180.0f, 0.1f);

    // Smooth quick-180 turn
    in_smooth_turn_t turn;
    IN_SmoothTurn_Reset(&turn);
    IN_SmoothTurn_Start(&turn, 180.0f, 0.18f);
    float sum180 = 0.0f;
    for (int i = 0; i < 20; i++) {
        sum180 += IN_SmoothTurn_Step(&turn, 0.01f);
    }
    CHECK(!turn.active);
    CHECK_NEAR(sum180, 180.0f, 0.05f);
}

static void test_adaptive_stick_deadzones_and_outer_boost(void)
{
    in_adaptive_stick_state_t st;
    IN_AdaptiveStick_Reset(&st);

    in_adaptive_stick_params_t p = {
        .inner_deadzone = 0.15f,
        .outer_deadzone = 0.05f,
        .axial_deadzone = 0.10f,
        .response_curve = 1.7f,
        .outer_boost_mult = 2.0f,
        .outer_boost_threshold = 0.85f,
        .outer_boost_ramp_sec = 0.20f,
    };

    // Inside inner deadzone -> 0
    in_adaptive_stick_out_t o0 = IN_AdaptiveStick_Update(&st, 0.10f, 0.08f, 0.016f, &p);
    CHECK_NEAR(o0.magnitude, 0.0f, 1e-6f);
    CHECK(!o0.in_outer_rim);

    // Axial deadzone snaps small off-axis drift to pure horizontal
    in_adaptive_stick_out_t o_ax = IN_AdaptiveStick_Update(&st, 0.60f, 0.07f, 0.016f, &p);
    CHECK(o_ax.x > 0.1f);
    CHECK_NEAR(o_ax.y, 0.0f, 1e-6f);
    CHECK(!o_ax.in_outer_rim);
    CHECK_NEAR(o_ax.boost_multiplier, 1.0f, 1e-5f);

    // Outer deadzone (0.95 reaches 1.0 normalized) + outer-rim boost ramps to 2.0x over 0.20s
    in_adaptive_stick_out_t o_rim = { 0 };
    for (int i = 0; i < 25; i++) {
        o_rim = IN_AdaptiveStick_Update(&st, 0.96f, 0.0f, 0.01f, &p);
    }
    CHECK(o_rim.in_outer_rim);
    CHECK_NEAR(o_rim.boost_multiplier, 2.0f, 0.01f);
    CHECK_NEAR(o_rim.x, 2.0f, 0.01f);

    // Pulling back below 0.85 resets boost immediately
    in_adaptive_stick_out_t o_back = IN_AdaptiveStick_Update(&st, 0.50f, 0.0f, 0.01f, &p);
    CHECK(!o_back.in_outer_rim);
    CHECK_NEAR(o_back.boost_multiplier, 1.0f, 1e-5f);
    CHECK_NEAR(st.boost_progress, 0.0f, 1e-5f);
}

static void test_haptics_mixer_dampening_directional_and_pcm(void)
{
    in_haptic_mixer_t mix;
    IN_Haptic_Reset(&mix);

    in_haptic_params_t hp = {
        .master_scale = 1.0f,
        .gyro_dampen = 0.25f,
        .audio_scale = 0.60f,
        .enabled = true,
        .trigger_rumble_enabled = true,
        .audio_fallback_enabled = true,
    };

    // 1. Combat event suppresses redundant audio fallback immediately afterward
    IN_Haptic_Push(&mix, IN_HAPTIC_EVENT_MUZZLE, 0.80f, 0.40f, 0.0f, 0.70f, 100);
    IN_Haptic_Push(&mix, IN_HAPTIC_EVENT_AUDIO, 1.0f, 1.0f, 0.5f, 0.5f, 100);

    in_haptic_output_t o_nog = IN_Haptic_Step(&mix, 0.01f, false, 0.0f, &hp);
    CHECK(o_nog.active);
    CHECK_NEAR(o_nog.low_motor, 0.80f, 0.02f);
    CHECK_NEAR(o_nog.right_trigger, 0.70f, 0.02f);
    CHECK_NEAR(o_nog.left_trigger, 0.0f, 0.02f); // audio fallback was suppressed!

    // 2. Gyro-active rumble dampening scales output down cleanly during motion aim
    IN_Haptic_Reset(&mix);
    IN_Haptic_Push(&mix, IN_HAPTIC_EVENT_EXPLOSION, 1.0f, 0.8f, 0.6f, 0.6f, 200);
    in_haptic_output_t o_gyro = IN_Haptic_Step(&mix, 0.01f, true, 30.0f, &hp);
    CHECK_NEAR(o_gyro.gyro_dampen_factor, 0.25f, 0.02f);
    CHECK_NEAR(o_gyro.low_motor, 0.25f, 0.02f);

    // Full silence when gyro_dampen == 0.0
    hp.gyro_dampen = 0.0f;
    IN_Haptic_Reset(&mix);
    IN_Haptic_Push(&mix, IN_HAPTIC_EVENT_EXPLOSION, 1.0f, 0.8f, 0.6f, 0.6f, 200);
    in_haptic_output_t o_silent = IN_Haptic_Step(&mix, 0.01f, true, 0.0f, &hp);
    CHECK(!o_silent.active);
    CHECK_NEAR(o_silent.low_motor, 0.0f, 1e-5f);
    CHECK_NEAR(o_silent.left_trigger, 0.0f, 1e-5f);

    // 3. Audio fallback works when no explicit combat event is suppressing it
    hp.gyro_dampen = 0.25f;
    IN_Haptic_Reset(&mix);
    IN_Haptic_Push(&mix, IN_HAPTIC_EVENT_AUDIO, 0.80f, 0.40f, 0.20f, 0.20f, 100);
    in_haptic_output_t o_aud = IN_Haptic_Step(&mix, 0.01f, false, 0.0f, &hp);
    CHECK(o_aud.active);
    CHECK_NEAR(o_aud.low_motor, 0.80f * 0.60f, 0.02f);

    // 4. Directional damage trigger bias
    float lo = 0, hi = 0, lt = 0, rt = 0;
    unsigned ms = 0;
    IN_Haptic_ComputeDirectionalDamage(35.0f, -1.0f, &lo, &hi, &lt, &rt, &ms);
    CHECK(lt > rt * 2.0f);
    CHECK(ms >= 150u);
    IN_Haptic_ComputeDirectionalDamage(35.0f, +1.0f, &lo, &hi, &lt, &rt, &ms);
    CHECK(rt > lt * 2.0f);

    // 5. Offline PCM analyzer distinguishes bass punch vs treble vs silence
    int16_t bass[4410];
    int16_t treble[4410];
    int16_t silence[4410];
    memset(silence, 0, sizeof(silence));
    for (int i = 0; i < 4410; i++) {
        float t = (float)i / 22050.0f;
        bass[i] = (int16_t)(sinf(2.0f * 3.14159265f * 80.0f * t) * 28000.0f);
        treble[i] = (int16_t)(sinf(2.0f * 3.14159265f * 4000.0f * t) * 28000.0f);
    }
    in_sfx_haptic_profile_t p_bass = IN_AnalyzePcmHaptics(bass, 4410, 22050, 2, 1);
    in_sfx_haptic_profile_t p_treble = IN_AnalyzePcmHaptics(treble, 4410, 22050, 2, 1);
    in_sfx_haptic_profile_t p_sil = IN_AnalyzePcmHaptics(silence, 4410, 22050, 2, 1);
    CHECK(p_bass.low_energy > 0.5f);
    CHECK(p_bass.low_energy > p_bass.high_energy);
    CHECK(p_treble.high_energy > p_treble.low_energy);
    CHECK_NEAR(p_sil.low_energy, 0.0f, 1e-6f);
    CHECK_NEAR(p_sil.high_energy, 0.0f, 1e-6f);
    CHECK(p_sil.duration_ms == 0u);
}

static void test_prompt_family_detection(void)
{
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("DualSense Wireless Controller", 6), "playstation") == 0);
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("PS4 Controller", 5), "playstation") == 0);
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("Nintendo Switch Pro Controller", 7), "nintendo") == 0);
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("Steam Deck Controller", 12), "deck") == 0);
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("Steam Deck", 0), "deck") == 0);
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("Xbox Wireless Controller", 3), "xbox") == 0);
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("Sony Interactive DualSense", 0), "playstation") == 0);
    CHECK(strcmp(IN_MapGamepadNameToPromptFamily("Generic Pad", 0), "xbox") == 0);
}

static void test_dualsense_adaptive_triggers(void)
{
    /* #92: DualSense 47-byte SDL_SendGamepadEffect payload encoding */
    uint8_t report[IN_DUALSENSE_EFFECT_REPORT_SIZE];
    CHECK(IN_DualSense_BuildTriggerReport(NULL, NULL, report));
    CHECK(report[0] == 0x0Cu);
    CHECK(report[10] == 0x05u && report[21] == 0x05u); /* Both triggers OFF */

    in_trigger_effect_t left_fx, right_fx;
    IN_DualSense_ProfileForWeapon(true, 2 /* Super Shotgun */, 0.8f, &left_fx, &right_fx);
    CHECK(right_fx.mode == IN_TRIGGER_EFFECT_WEAPON && right_fx.force > 100);
    CHECK(IN_DualSense_BuildTriggerReport(&left_fx, &right_fx, report));
    CHECK(report[10] == 0x02u && report[13] == right_fx.force);
    CHECK(report[21] == 0x01u);

    IN_DualSense_ProfileForWeapon(true, 64 /* Thunderbolt */, 0.7f, &left_fx, &right_fx);
    CHECK(right_fx.mode == IN_TRIGGER_EFFECT_VIBRATION && right_fx.frequency == 50);
    CHECK(IN_DualSense_BuildTriggerReport(&left_fx, &right_fx, report));
    CHECK(report[10] == 0x06u && report[11] == 50u);

    IN_DualSense_ProfileForWeapon(true, 4096 /* Axe */, 0.7f, &left_fx, &right_fx);
    CHECK(right_fx.mode == IN_TRIGGER_EFFECT_RESISTANCE);
}

int main(void)
{
    test_gravity_space_gyro_projection_and_rws();
    test_gyro_manual_and_auto_calibration();
    test_flick_stick_and_smooth_turn();
    test_adaptive_stick_deadzones_and_outer_boost();
    test_haptics_mixer_dampening_directional_and_pcm();
    test_prompt_family_detection();
    test_dualsense_adaptive_triggers();

    if (g_failures > 0) {
        fprintf(stderr, "gamepad_motion_tests: %d failure(s)\n", g_failures);
        return 1;
    }

    printf("gamepad_motion_tests: all tests passed.\n");
    return 0;
}
