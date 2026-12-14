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

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
===============================================================================
PURE GAMEPAD MOTION AIMING, ADAPTIVE STICKS, FLICK STICK & HAPTICS MATH

Side-effect-free, deterministic module shared by src/client/gamepad.c,
src/client/sound/mem.c (offline SFX haptic energy analysis), and unit tests.
===============================================================================
*/

typedef enum {
    IN_GYRO_MODE_OFF            = 0,
    IN_GYRO_MODE_ALWAYS_ON      = 1,
    IN_GYRO_MODE_HOLD_ENABLE    = 2,
    IN_GYRO_MODE_HOLD_DISABLE   = 3, // Ratchet (active unless ratchet button held)
    IN_GYRO_MODE_TOGGLE         = 4,
} in_gyro_mode_t;

typedef enum {
    IN_GYRO_SPACE_PLAYER        = 0, // Gravity-aligned world vertical yaw
    IN_GYRO_SPACE_LOCAL         = 1, // Controller-local yaw/pitch
} in_gyro_space_t;

typedef enum {
    IN_STICK_LAYOUT_MODERN      = 0, // Left: Move, Right: Look
    IN_STICK_LAYOUT_SOUTHPAW    = 1, // Left: Look, Right: Move
    IN_STICK_LAYOUT_LEGACY      = 2, // Left: Forward+Yaw, Right: Strafe+Pitch
    IN_STICK_LAYOUT_FLICK_STICK = 3, // Left: Move, Right: Flick Stick (+ Gyro)
} in_stick_layout_t;

typedef enum {
    IN_HAPTIC_EVENT_MUZZLE      = 0,
    IN_HAPTIC_EVENT_EXPLOSION   = 1,
    IN_HAPTIC_EVENT_DAMAGE      = 2,
    IN_HAPTIC_EVENT_LANDING     = 3,
    IN_HAPTIC_EVENT_AUDIO       = 4,
    IN_HAPTIC_EVENT_TEST        = 5,
} in_haptic_event_type_t;

/* ---- Adaptive Stick Shaping (Inner/Outer/Axial Deadzones + Outer Boost) ---- */

typedef struct {
    float   inner_deadzone;         // Radial inner deadzone [0.00..0.90]
    float   outer_deadzone;         // Radial outer margin [0.00..0.40] (1 - outer = max)
    float   axial_deadzone;         // Optional per-axis deadzone [0.00..0.40]
    float   response_curve;         // Power curve [0.5..4.0]
    float   outer_boost_mult;       // Turn multiplier at outer rim [1.0..4.0]
    float   outer_boost_threshold;  // Normalized radius to start boost [0.50..0.99]
    float   outer_boost_ramp_sec;   // Seconds to ramp to full boost [0.0..1.0]
} in_adaptive_stick_params_t;

typedef struct {
    float   boost_progress;         // [0..1] current ramp state
} in_adaptive_stick_state_t;

typedef struct {
    float   x;
    float   y;
    float   magnitude;
    float   boost_multiplier;
    bool    in_outer_rim;
} in_adaptive_stick_out_t;

void IN_AdaptiveStick_Reset(in_adaptive_stick_state_t *state);
in_adaptive_stick_out_t IN_AdaptiveStick_Update(
    in_adaptive_stick_state_t *state,
    float raw_x,
    float raw_y,
    float dt_sec,
    const in_adaptive_stick_params_t *params);

/* ---- Native Flick Stick ---- */

typedef struct {
    float   engage_threshold;       // Radius to begin flick [0.40..0.95], default 0.70
    float   release_threshold;      // Hysteresis release radius [0.20..0.85], default 0.55
    float   flick_time_sec;         // Smooth snap duration [0.02..0.40], default 0.10
    float   smooth_time_sec;        // Micro-jitter sweep smoothing [0.0..0.10], default 0.02
} in_flick_stick_params_t;

typedef struct {
    bool    engaged;
    float   last_angle_deg;
    float   pending_snap_deg;       // Remaining snap yaw degrees (+ = right)
    float   snap_total_deg;
    float   snap_elapsed_sec;
    float   snap_duration_sec;
    float   smoothed_sweep_dps;
} in_flick_stick_state_t;

void IN_FlickStick_Reset(in_flick_stick_state_t *state);

/*
 * Updates Flick Stick state for one frame and returns incremental yaw delta in
 * degrees (+ = turn right, - = turn left).
 */
float IN_FlickStick_Update(
    in_flick_stick_state_t *state,
    float raw_x,
    float raw_y,
    float dt_sec,
    const in_flick_stick_params_t *params);

/* ---- Smooth Queued Turn (e.g. Quick-180 Turn / Horizon Reset) ---- */

typedef struct {
    float   remaining_deg;
    float   total_deg;
    float   elapsed_sec;
    float   duration_sec;
    bool    active;
} in_smooth_turn_t;

void IN_SmoothTurn_Reset(in_smooth_turn_t *turn);
void IN_SmoothTurn_Start(in_smooth_turn_t *turn, float delta_deg, float duration_sec);
float IN_SmoothTurn_Step(in_smooth_turn_t *turn, float dt_sec);

/* ---- Gravity-Aligned Player-Space Gyro Fusion & Calibration ---- */

typedef struct {
    int     space;                  // in_gyro_space_t
    float   rws_yaw;                // Real-World Scale yaw multiplier (default 2.0)
    float   rws_pitch;              // Real-World Scale pitch multiplier (default 1.5)
    float   tightening_dps;         // Tremor tightening threshold deg/s (0 = off)
    float   accel_mult;             // Optional fast-turn accel multiplier (0 = off)
    float   accel_threshold_dps;    // Speed deg/s where accel starts (default 40)
    float   accel_max_mult;         // Max total sensitivity multiplier (default 2.0)
    bool    invert_yaw;
    bool    invert_pitch;
    bool    auto_calibrate;
    float   fov_scale;              // 1.0 when autosens disabled
} in_gyro_params_t;

typedef struct {
    float   gravity[3];             // Normalized tracked world-up vector in controller space
    bool    gravity_initialized;
    float   bias[3];                // Estimated stationary gyro drift (rad/s)
    bool    bias_valid;

    // Auto-calibration stillness tracker
    float   still_sec;
    float   still_sum[3];
    int     still_samples;

    // One-click manual calibration state
    bool    calibrating;
    float   cal_elapsed_sec;
    float   cal_duration_sec;
    float   cal_sum[3];
    float   cal_sum_sq[3];
    int     cal_samples;
    bool    cal_failed_motion;

    // Live diagnostics for UI / console
    float   stability_dps;          // Recent angular jitter/magnitude in deg/s
    float   last_yaw_dps;           // Last projected player-space yaw rate (+ right)
    float   last_pitch_dps;         // Last projected pitch rate (+ down)
    float   last_active_dps;        // Combined speed for gyro-dampening haptics
} in_gyro_state_t;

typedef struct {
    float   yaw_right_deg;          // Incremental yaw delta (+ = turn right)
    float   pitch_down_deg;         // Incremental pitch delta (+ = look down)
    float   yaw_dps;
    float   pitch_dps;
    float   speed_dps;
} in_gyro_output_t;

void IN_Gyro_Init(in_gyro_state_t *state);
void IN_Gyro_StartCalibration(in_gyro_state_t *state, float duration_sec);
float IN_Gyro_GetCalibrationProgress(const in_gyro_state_t *state);

/*
 * Feed one accelerometer reading (m/s^2, SDL3 axis convention) into the
 * gravity tracker.
 */
void IN_Gyro_UpdateAccel(in_gyro_state_t *state, const float accel_mps2[3], float dt_sec);

/*
 * Feed one gyroscope reading (rad/s, SDL3 axis convention) and compute
 * resolution/FOV-independent RWS look deltas. When `active` is false, gravity
 * tracking and calibration still run cleanly while returned aim deltas are 0.
 */
in_gyro_output_t IN_Gyro_UpdateSample(
    in_gyro_state_t *state,
    const float gyro_rads[3],
    float dt_sec,
    bool active,
    const in_gyro_params_t *params);

/* ---- Haptic Mixer (Dual-Motor + Impulse Triggers + Gyro Dampening) ---- */

#define IN_HAPTIC_MAX_VOICES    12

typedef struct {
    bool                    active;
    in_haptic_event_type_t  type;
    float                   low_motor;
    float                   high_motor;
    float                   left_trigger;
    float                   right_trigger;
    float                   elapsed_sec;
    float                   duration_sec;
} in_haptic_voice_t;

typedef struct {
    float   master_scale;           // [0..2], default 1.0
    float   gyro_dampen;            // [0..1] scale applied while gyro is active (0.25 default)
    float   audio_scale;            // [0..1] scale for audio-envelope fallback
    bool    enabled;
    bool    trigger_rumble_enabled;
    bool    audio_fallback_enabled;
} in_haptic_params_t;

typedef struct {
    float   low_motor;              // [0..1]
    float   high_motor;             // [0..1]
    float   left_trigger;           // [0..1]
    float   right_trigger;          // [0..1]
    float   gyro_dampen_factor;     // Effective multiplier applied this frame
    bool    active;
} in_haptic_output_t;

typedef struct {
    in_haptic_voice_t   voices[IN_HAPTIC_MAX_VOICES];
    float               combat_suppress_sec; // Suppresses audio fallback right after explicit combat event
    in_haptic_output_t  last_output;
} in_haptic_mixer_t;

void IN_Haptic_Reset(in_haptic_mixer_t *mixer);
void IN_Haptic_Push(
    in_haptic_mixer_t *mixer,
    in_haptic_event_type_t type,
    float low_motor,
    float high_motor,
    float left_trigger,
    float right_trigger,
    unsigned duration_ms);
in_haptic_output_t IN_Haptic_Step(
    in_haptic_mixer_t *mixer,
    float dt_sec,
    bool gyro_active,
    float gyro_speed_dps,
    const in_haptic_params_t *params);

/*
 * Directional damage haptic calculator: biases left/right impulse triggers
 * from right-axis dot product (`right_dot` in [-1 left .. +1 right]).
 */
void IN_Haptic_ComputeDirectionalDamage(
    float damage_amount,
    float right_dot,
    float *out_low,
    float *out_high,
    float *out_left_trig,
    float *out_right_trig,
    unsigned *out_duration_ms);

/*
 * Offline PCM audio-envelope analyzer (1-pole low-pass ~220 Hz vs transient
 * high-frequency energy) called once per loaded SFX in S_LoadSound().
 */
typedef struct {
    float       low_energy;     // [0..1] sub-bass/impact punch
    float       high_energy;    // [0..1] crisp transient snap
    unsigned    duration_ms;    // Recommended rumble envelope duration
} in_sfx_haptic_profile_t;

in_sfx_haptic_profile_t IN_AnalyzePcmHaptics(
    const void *pcm_data,
    int sample_count,
    int sample_rate,
    int sample_width_bytes,
    int channels);

/* ---- Stick Layout Preset & Prompt Family Helpers ---- */

const char *IN_StickLayout_Name(in_stick_layout_t layout);
const char *IN_GyroMode_Name(in_gyro_mode_t mode);
const char *IN_MapGamepadNameToPromptFamily(const char *device_name, int sdl_gamepad_type);

/* ---- DualSense Adaptive Trigger HID Report Builder (#92) ---- */

#define IN_DUALSENSE_EFFECT_REPORT_SIZE 47

typedef enum {
    IN_TRIGGER_EFFECT_OFF = 0,
    IN_TRIGGER_EFFECT_RESISTANCE,   // Continuous resistance from start_pos
    IN_TRIGGER_EFFECT_WEAPON,       // Crisp mechanical break-point [start_pos..end_pos]
    IN_TRIGGER_EFFECT_VIBRATION,    // Automatic/rapid-fire trigger buzz
} in_trigger_effect_mode_t;

typedef struct {
    in_trigger_effect_mode_t mode;
    uint8_t                  start_pos;  // [0..9]
    uint8_t                  end_pos;    // [0..9]
    uint8_t                  force;      // [0..255]
    uint8_t                  frequency;  // Hz [1..60] for VIBRATION mode
} in_trigger_effect_t;

/* Build the 47-byte DualSense output payload passed to SDL_SendGamepadEffect(). */
bool IN_DualSense_BuildTriggerReport(const in_trigger_effect_t *left,
                                     const in_trigger_effect_t *right,
                                     uint8_t out_report[IN_DUALSENSE_EFFECT_REPORT_SIZE]);

/* Choose ergonomic trigger resistance profiles for Q1/Q1RE or Q2 weapons. */
void IN_DualSense_ProfileForWeapon(bool is_q1, int active_weapon, float strength,
                                   in_trigger_effect_t *out_left,
                                   in_trigger_effect_t *out_right);

#ifdef __cplusplus
}
#endif
