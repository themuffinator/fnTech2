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
#include "client/input_policy.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

#define GM_PI               3.14159265358979323846f
#define GM_RAD2DEG          (180.0f / GM_PI)
#define GM_DEG2RAD          (GM_PI / 180.0f)
#define GM_STD_GRAVITY      9.80665f

static float gm_clamp(float v, float lo, float hi)
{
    v = IN_FiniteOr(v, lo);
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float gm_wrap_deg(float deg)
{
    deg = IN_FiniteOr(deg, 0.0f);
    deg = fmodf(deg + 180.0f, 360.0f);
    if (deg < 0.0f)
        deg += 360.0f;
    return deg - 180.0f;
}

static float gm_dot3(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void gm_cross3(const float a[3], const float b[3], float out[3])
{
    float x = a[1] * b[2] - a[2] * b[1];
    float y = a[2] * b[0] - a[0] * b[2];
    float z = a[0] * b[1] - a[1] * b[0];
    out[0] = x;
    out[1] = y;
    out[2] = z;
}

static float gm_len3(const float v[3])
{
    return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static bool gm_normalize3(float v[3])
{
    float len = gm_len3(v);
    if (!isfinite(len) || len <= 1e-6f)
        return false;
    float inv = 1.0f / len;
    v[0] *= inv;
    v[1] *= inv;
    v[2] *= inv;
    return true;
}

static bool gm_contains_icase(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle)
        return false;

    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen)
            return true;
    }
    return false;
}

/* ============================================================================
 * Adaptive Stick Shaping (Inner / Outer / Axial Deadzones + Outer-Rim Boost)
 * ============================================================================ */

void IN_AdaptiveStick_Reset(in_adaptive_stick_state_t *state)
{
    if (state)
        state->boost_progress = 0.0f;
}

in_adaptive_stick_out_t IN_AdaptiveStick_Update(
    in_adaptive_stick_state_t *state,
    float raw_x,
    float raw_y,
    float dt_sec,
    const in_adaptive_stick_params_t *params)
{
    in_adaptive_stick_out_t out;
    memset(&out, 0, sizeof(out));
    out.boost_multiplier = 1.0f;

    float x = gm_clamp(raw_x, -1.0f, 1.0f);
    float y = gm_clamp(raw_y, -1.0f, 1.0f);
    float dt = gm_clamp(dt_sec, 0.0f, 0.25f);

    float inner_dz = params ? gm_clamp(params->inner_deadzone, 0.0f, 0.90f) : 0.15f;
    float outer_dz = params ? gm_clamp(params->outer_deadzone, 0.0f, 0.40f) : 0.05f;
    float axial_dz = params ? gm_clamp(params->axial_deadzone, 0.0f, 0.40f) : 0.0f;
    float curve = params ? gm_clamp(params->response_curve, 0.5f, 4.0f) : 1.7f;
    float boost_mult = params ? gm_clamp(params->outer_boost_mult, 1.0f, 4.0f) : 1.0f;
    float boost_thresh = params ? gm_clamp(params->outer_boost_threshold, 0.50f, 0.99f) : 0.85f;
    float boost_ramp = params ? gm_clamp(params->outer_boost_ramp_sec, 0.0f, 1.0f) : 0.18f;

    // Optional axial deadzone snapped cleanly per axis before radial scaling
    if (axial_dz > 0.0f) {
        float ax = fabsf(x);
        float ay = fabsf(y);
        x = (ax <= axial_dz) ? 0.0f : copysignf((ax - axial_dz) / (1.0f - axial_dz), x);
        y = (ay <= axial_dz) ? 0.0f : copysignf((ay - axial_dz) / (1.0f - axial_dz), y);
    }

    float max_radius = 1.0f - outer_dz;
    if (max_radius <= inner_dz + 0.05f)
        max_radius = inner_dz + 0.05f;
    if (max_radius > 1.0f)
        max_radius = 1.0f;

    float mag = hypotf(x, y);
    if (!isfinite(mag) || mag <= inner_dz || mag <= 1e-6f) {
        if (state)
            state->boost_progress = 0.0f;
        return out;
    }

    float clamped_mag = mag > max_radius ? max_radius : mag;
    float norm = gm_clamp((clamped_mag - inner_dz) / (max_radius - inner_dz), 0.0f, 1.0f);
    float shaped = (curve == 1.0f) ? norm : powf(norm, curve);
    if (!isfinite(shaped) || shaped <= 0.0f) {
        if (state)
            state->boost_progress = 0.0f;
        return out;
    }

    // Outer-rim turn acceleration ramp (instant drop when exiting outer rim)
    float mult = 1.0f;
    if (boost_mult > 1.0f && norm >= boost_thresh) {
        out.in_outer_rim = true;
        float progress = 1.0f;
        if (state) {
            if (boost_ramp <= 1e-4f) {
                state->boost_progress = 1.0f;
            } else {
                state->boost_progress = gm_clamp(state->boost_progress + dt / boost_ramp, 0.0f, 1.0f);
            }
            progress = state->boost_progress;
        }
        // Smooth ease-in curve so initial rim touch feels natural
        float eased = progress * progress * (3.0f - 2.0f * progress);
        mult = 1.0f + (boost_mult - 1.0f) * eased;
    } else if (state) {
        state->boost_progress = 0.0f;
    }

    float scale = (shaped * mult) / mag;
    out.x = IN_FiniteOr(x * scale, 0.0f);
    out.y = IN_FiniteOr(y * scale, 0.0f);
    out.magnitude = shaped * mult;
    out.boost_multiplier = mult;
    return out;
}

/* ============================================================================
 * Native Flick Stick
 * ============================================================================ */

void IN_FlickStick_Reset(in_flick_stick_state_t *state)
{
    if (state)
        memset(state, 0, sizeof(*state));
}

static float gm_ease_out_quad(float t)
{
    t = gm_clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv;
}

float IN_FlickStick_Update(
    in_flick_stick_state_t *state,
    float raw_x,
    float raw_y,
    float dt_sec,
    const in_flick_stick_params_t *params)
{
    if (!state)
        return 0.0f;

    float x = gm_clamp(raw_x, -1.0f, 1.0f);
    float y = gm_clamp(raw_y, -1.0f, 1.0f);
    float dt = gm_clamp(dt_sec, 0.0f, 0.25f);

    float engage = params ? gm_clamp(params->engage_threshold, 0.40f, 0.95f) : 0.70f;
    float release = params ? gm_clamp(params->release_threshold, 0.20f, engage - 0.05f) : (engage - 0.15f);
    float flick_time = params ? gm_clamp(params->flick_time_sec, 0.02f, 0.40f) : 0.10f;
    float smooth_time = params ? gm_clamp(params->smooth_time_sec, 0.0f, 0.10f) : 0.02f;

    float mag = hypotf(x, y);
    float yaw_delta_deg = 0.0f;

    // 1. Advance any in-flight smooth flick snap even if stick is released early
    if (state->snap_duration_sec > 0.0f && state->snap_elapsed_sec < state->snap_duration_sec) {
        float prev_frac = gm_ease_out_quad(state->snap_elapsed_sec / state->snap_duration_sec);
        state->snap_elapsed_sec += dt;
        if (state->snap_elapsed_sec > state->snap_duration_sec)
            state->snap_elapsed_sec = state->snap_duration_sec;
        float next_frac = gm_ease_out_quad(state->snap_elapsed_sec / state->snap_duration_sec);
        float step_deg = state->snap_total_deg * (next_frac - prev_frac);
        yaw_delta_deg += step_deg;
        state->pending_snap_deg = state->snap_total_deg * (1.0f - next_frac);
        if (state->snap_elapsed_sec >= state->snap_duration_sec) {
            state->snap_total_deg = 0.0f;
            state->pending_snap_deg = 0.0f;
            state->snap_duration_sec = 0.0f;
        }
    }

    // 2. Track stick engagement and continuous sweeping
    // Screen stick convention: raw_y = -1 is UP (0 deg), raw_x = +1 is RIGHT (+90 deg),
    // raw_y = +1 is DOWN (+/-180 deg), raw_x = -1 is LEFT (-90 deg).
    if (!state->engaged) {
        if (mag >= engage) {
            float angle_deg = atan2f(x, -y) * GM_RAD2DEG;
            state->engaged = true;
            state->last_angle_deg = angle_deg;
            state->smoothed_sweep_dps = 0.0f;

            // Start smooth flick to target direction (preserving any residual snap)
            float total = state->pending_snap_deg + angle_deg;
            state->snap_total_deg = total;
            state->pending_snap_deg = total;
            state->snap_elapsed_sec = 0.0f;
            state->snap_duration_sec = flick_time;

            // Advance immediately on the engagement frame so latency is 0 frames
            if (dt > 0.0f) {
                float step_t = gm_clamp(dt / flick_time, 0.0f, 1.0f);
                float frac = gm_ease_out_quad(step_t);
                float immediate_deg = state->snap_total_deg * frac;
                yaw_delta_deg += immediate_deg;
                state->snap_elapsed_sec = dt < flick_time ? dt : flick_time;
                state->pending_snap_deg = state->snap_total_deg * (1.0f - frac);
                if (state->snap_elapsed_sec >= state->snap_duration_sec) {
                    state->snap_total_deg = 0.0f;
                    state->pending_snap_deg = 0.0f;
                    state->snap_duration_sec = 0.0f;
                }
            }
        }
    } else {
        if (mag < release) {
            state->engaged = false;
            state->smoothed_sweep_dps = 0.0f;
        } else {
            float angle_deg = atan2f(x, -y) * GM_RAD2DEG;
            float sweep_deg = gm_wrap_deg(angle_deg - state->last_angle_deg);
            state->last_angle_deg = angle_deg;

            if (smooth_time > 1e-4f && dt > 1e-5f) {
                float inst_dps = sweep_deg / dt;
                float alpha = dt / (smooth_time + dt);
                state->smoothed_sweep_dps += (inst_dps - state->smoothed_sweep_dps) * alpha;
                yaw_delta_deg += state->smoothed_sweep_dps * dt;
            } else {
                yaw_delta_deg += sweep_deg;
            }
        }
    }

    return IN_FiniteOr(yaw_delta_deg, 0.0f);
}

/* ============================================================================
 * Smooth Queued Turn (Quick-180 Turn / Horizon Reset)
 * ============================================================================ */

void IN_SmoothTurn_Reset(in_smooth_turn_t *turn)
{
    if (turn)
        memset(turn, 0, sizeof(*turn));
}

void IN_SmoothTurn_Start(in_smooth_turn_t *turn, float delta_deg, float duration_sec)
{
    if (!turn)
        return;
    delta_deg = IN_FiniteOr(delta_deg, 0.0f);
    duration_sec = gm_clamp(duration_sec, 0.01f, 2.0f);

    float total = (turn->active ? turn->remaining_deg : 0.0f) + delta_deg;
    turn->total_deg = total;
    turn->remaining_deg = total;
    turn->elapsed_sec = 0.0f;
    turn->duration_sec = duration_sec;
    turn->active = fabsf(total) > 1e-3f;
}

float IN_SmoothTurn_Step(in_smooth_turn_t *turn, float dt_sec)
{
    if (!turn || !turn->active)
        return 0.0f;

    float dt = gm_clamp(dt_sec, 0.0f, 0.25f);
    if (dt <= 0.0f)
        return 0.0f;

    float prev_frac = gm_ease_out_quad(turn->elapsed_sec / turn->duration_sec);
    turn->elapsed_sec += dt;
    if (turn->elapsed_sec >= turn->duration_sec) {
        turn->elapsed_sec = turn->duration_sec;
        turn->active = false;
    }
    float next_frac = gm_ease_out_quad(turn->elapsed_sec / turn->duration_sec);
    float step = turn->total_deg * (next_frac - prev_frac);
    turn->remaining_deg = turn->total_deg * (1.0f - next_frac);
    return IN_FiniteOr(step, 0.0f);
}

/* ============================================================================
 * Gravity-Aligned Player-Space Gyro Fusion & Calibration
 * ============================================================================ */

void IN_Gyro_Init(in_gyro_state_t *state)
{
    if (!state)
        return;
    memset(state, 0, sizeof(*state));
    state->gravity[0] = 0.0f;
    state->gravity[1] = 1.0f;
    state->gravity[2] = 0.0f;
    state->gravity_initialized = false;
}

void IN_Gyro_StartCalibration(in_gyro_state_t *state, float duration_sec)
{
    if (!state)
        return;
    state->calibrating = true;
    state->cal_elapsed_sec = 0.0f;
    state->cal_duration_sec = gm_clamp(duration_sec, 0.25f, 5.0f);
    state->cal_sum[0] = state->cal_sum[1] = state->cal_sum[2] = 0.0f;
    state->cal_sum_sq[0] = state->cal_sum_sq[1] = state->cal_sum_sq[2] = 0.0f;
    state->cal_samples = 0;
    state->cal_failed_motion = false;
}

float IN_Gyro_GetCalibrationProgress(const in_gyro_state_t *state)
{
    if (!state || !state->calibrating || state->cal_duration_sec <= 0.0f)
        return 0.0f;
    return gm_clamp(state->cal_elapsed_sec / state->cal_duration_sec, 0.0f, 1.0f);
}

void IN_Gyro_UpdateAccel(in_gyro_state_t *state, const float accel_mps2[3], float dt_sec)
{
    if (!state || !accel_mps2)
        return;

    float a[3] = {
        IN_FiniteOr(accel_mps2[0], 0.0f),
        IN_FiniteOr(accel_mps2[1], 0.0f),
        IN_FiniteOr(accel_mps2[2], 0.0f),
    };
    float mag = gm_len3(a);
    // Reject invalid readings or extreme linear shakes far from 1g
    if (!isfinite(mag) || mag < 4.5f || mag > 16.5f)
        return;

    float norm_a[3] = { a[0] / mag, a[1] / mag, a[2] / mag };
    if (!state->gravity_initialized) {
        state->gravity[0] = norm_a[0];
        state->gravity[1] = norm_a[1];
        state->gravity[2] = norm_a[2];
        state->gravity_initialized = true;
        return;
    }

    float dt = gm_clamp(dt_sec, 0.0005f, 0.1f);
    // Trust accelerometer more when magnitude is close to 1g, less during linear jolts
    float g_err = fabsf(mag - GM_STD_GRAVITY) / GM_STD_GRAVITY;
    float trust = gm_clamp(1.0f - g_err * 2.5f, 0.08f, 1.0f);
    float tau = 0.18f / trust;
    float alpha = gm_clamp(dt / (tau + dt), 0.005f, 0.50f);

    for (int i = 0; i < 3; i++) {
        state->gravity[i] += (norm_a[i] - state->gravity[i]) * alpha;
    }
    if (!gm_normalize3(state->gravity)) {
        state->gravity[0] = 0.0f;
        state->gravity[1] = 1.0f;
        state->gravity[2] = 0.0f;
    }
}

in_gyro_output_t IN_Gyro_UpdateSample(
    in_gyro_state_t *state,
    const float gyro_rads[3],
    float dt_sec,
    bool active,
    const in_gyro_params_t *params)
{
    in_gyro_output_t out;
    memset(&out, 0, sizeof(out));

    if (!state || !gyro_rads)
        return out;

    float dt = gm_clamp(dt_sec, 0.0f, 0.10f);
    if (dt <= 0.0f)
        return out;

    float raw[3] = {
        IN_FiniteOr(gyro_rads[0], 0.0f),
        IN_FiniteOr(gyro_rads[1], 0.0f),
        IN_FiniteOr(gyro_rads[2], 0.0f),
    };

    // 1. One-click manual calibration window
    if (state->calibrating) {
        // Compute deviation from running mean (if we have samples) to catch movement
        if (state->cal_samples >= 4) {
            float mean[3] = {
                state->cal_sum[0] / (float)state->cal_samples,
                state->cal_sum[1] / (float)state->cal_samples,
                state->cal_sum[2] / (float)state->cal_samples,
            };
            float diff[3] = { raw[0] - mean[0], raw[1] - mean[1], raw[2] - mean[2] };
            float diff_dps = gm_len3(diff) * GM_RAD2DEG;
            if (diff_dps > 12.0f) {
                // Controller moved noticeably during calibration; restart stillness window
                state->cal_elapsed_sec = 0.0f;
                state->cal_sum[0] = state->cal_sum[1] = state->cal_sum[2] = 0.0f;
                state->cal_sum_sq[0] = state->cal_sum_sq[1] = state->cal_sum_sq[2] = 0.0f;
                state->cal_samples = 0;
                state->cal_failed_motion = true;
            }
        }

        for (int i = 0; i < 3; i++) {
            state->cal_sum[i] += raw[i];
            state->cal_sum_sq[i] += raw[i] * raw[i];
        }
        state->cal_samples++;
        state->cal_elapsed_sec += dt;

        // Live stability estimate (RMS spread in deg/s)
        if (state->cal_samples >= 2) {
            float var_sum = 0.0f;
            float inv_n = 1.0f / (float)state->cal_samples;
            for (int i = 0; i < 3; i++) {
                float mean = state->cal_sum[i] * inv_n;
                float var = state->cal_sum_sq[i] * inv_n - mean * mean;
                if (var > 0.0f)
                    var_sum += var;
            }
            state->stability_dps = sqrtf(var_sum) * GM_RAD2DEG;
        }

        if (state->cal_elapsed_sec >= state->cal_duration_sec && state->cal_samples > 0) {
            float inv_n = 1.0f / (float)state->cal_samples;
            for (int i = 0; i < 3; i++) {
                state->bias[i] = state->cal_sum[i] * inv_n;
            }
            state->bias_valid = true;
            state->calibrating = false;
            state->cal_failed_motion = false;
        }
        state->last_yaw_dps = 0.0f;
        state->last_pitch_dps = 0.0f;
        state->last_active_dps = 0.0f;
        return out;
    }

    // 2. Subtract calibrated bias
    float omega[3] = {
        raw[0] - state->bias[0],
        raw[1] - state->bias[1],
        raw[2] - state->bias[2],
    };

    float speed_dps = gm_len3(omega) * GM_RAD2DEG;
    // Track smooth stability readout (low-pass of current angular rate)
    float stab_alpha = gm_clamp(dt / (0.15f + dt), 0.05f, 0.50f);
    state->stability_dps += (speed_dps - state->stability_dps) * stab_alpha;

    // 3. Automatic stationary drift calibration
    bool auto_cal = params ? params->auto_calibrate : true;
    if (auto_cal) {
        // Stillness window: raw speed relative to current bias < 3.5 deg/s
        // (or raw magnitude < 8.0 deg/s before initial bias lock)
        float raw_dps = gm_len3(raw) * GM_RAD2DEG;
        bool is_still = state->bias_valid ? (speed_dps < 3.5f) : (raw_dps < 8.0f);
        if (is_still) {
            state->still_sec += dt;
            for (int i = 0; i < 3; i++)
                state->still_sum[i] += raw[i];
            state->still_samples++;

            if (state->still_sec >= 0.60f && state->still_samples >= 8) {
                float inv_n = 1.0f / (float)state->still_samples;
                float blend = state->bias_valid ? 0.25f : 0.80f;
                for (int i = 0; i < 3; i++) {
                    float avg = state->still_sum[i] * inv_n;
                    state->bias[i] += (avg - state->bias[i]) * blend;
                }
                state->bias_valid = true;
                state->still_sec = 0.0f;
                state->still_sum[0] = state->still_sum[1] = state->still_sum[2] = 0.0f;
                state->still_samples = 0;

                // Recompute bias-corrected omega immediately
                for (int i = 0; i < 3; i++)
                    omega[i] = raw[i] - state->bias[i];
                speed_dps = gm_len3(omega) * GM_RAD2DEG;
            }
        } else {
            state->still_sec = 0.0f;
            state->still_sum[0] = state->still_sum[1] = state->still_sum[2] = 0.0f;
            state->still_samples = 0;
        }
    }

    // 4. Advance tracked gravity vector in controller-local space:
    //    dg/dt = -omega x g
    if (state->gravity_initialized) {
        float cross[3];
        gm_cross3(omega, state->gravity, cross);
        state->gravity[0] -= cross[0] * dt;
        state->gravity[1] -= cross[1] * dt;
        state->gravity[2] -= cross[2] * dt;
        if (!gm_normalize3(state->gravity)) {
            state->gravity[0] = 0.0f;
            state->gravity[1] = 1.0f;
            state->gravity[2] = 0.0f;
        }
    }

    // 5. Project angular velocity onto player-space yaw (+right) and pitch (+down)
    int space = params ? params->space : IN_GYRO_SPACE_PLAYER;
    float yaw_right_rads = 0.0f;
    float pitch_down_rads = 0.0f;

    if (space == IN_GYRO_SPACE_PLAYER && state->gravity_initialized) {
        const float *up = state->gravity;
        // Positive omega around world-up = turning LEFT; negate for +right convention
        yaw_right_rads = -gm_dot3(omega, up);

        // Orthogonalize controller +X pitch axis against world-up so slight roll
        // never leaks yaw into vertical aim.
        float pitch_axis[3] = {
            1.0f - up[0] * up[0],
            -up[1] * up[0],
            -up[2] * up[0],
        };
        if (gm_normalize3(pitch_axis)) {
            pitch_down_rads = -gm_dot3(omega, pitch_axis);
        } else {
            pitch_down_rads = -omega[0];
        }
    } else {
        // Local-space fallback (or when controller has gyro without accelerometer)
        yaw_right_rads = -omega[1];
        pitch_down_rads = -omega[0];
    }

    float yaw_dps = yaw_right_rads * GM_RAD2DEG;
    float pitch_dps = pitch_down_rads * GM_RAD2DEG;
    float proj_speed_dps = hypotf(yaw_dps, pitch_dps);

    state->last_yaw_dps = yaw_dps;
    state->last_pitch_dps = pitch_dps;
    state->last_active_dps = active ? proj_speed_dps : 0.0f;

    if (!active)
        return out;

    // 6. Apply tremor tightening (smooth cubic attenuation below threshold, zero hard deadzone)
    float tight_scale = 1.0f;
    float tightening = params ? gm_clamp(params->tightening_dps, 0.0f, 30.0f) : 0.0f;
    if (tightening > 0.0f && proj_speed_dps < tightening) {
        float frac = proj_speed_dps / tightening;
        tight_scale = frac * frac;
    }

    // 7. Optional gyro acceleration for fast flicks
    float accel_scale = 1.0f;
    float accel_mult = params ? gm_clamp(params->accel_mult, 0.0f, 3.0f) : 0.0f;
    if (accel_mult > 0.0f) {
        float thresh = params ? gm_clamp(params->accel_threshold_dps, 5.0f, 200.0f) : 40.0f;
        float max_mult = params ? gm_clamp(params->accel_max_mult, 1.0f, 5.0f) : 2.0f;
        if (proj_speed_dps > thresh) {
            float excess = (proj_speed_dps - thresh) / 100.0f;
            accel_scale = gm_clamp(1.0f + excess * accel_mult, 1.0f, max_mult);
        }
    }

    // 8. Real-World Scale (RWS) output degrees
    float rws_yaw = params ? gm_clamp(params->rws_yaw, 0.0f, 20.0f) : 2.0f;
    float rws_pitch = params ? gm_clamp(params->rws_pitch, 0.0f, 20.0f) : 1.5f;
    float fov_scale = params ? gm_clamp(params->fov_scale, 0.05f, 4.0f) : 1.0f;

    float scale = tight_scale * accel_scale * fov_scale;
    float dyaw = yaw_dps * dt * rws_yaw * scale;
    float dpitch = pitch_dps * dt * rws_pitch * scale;

    if (params && params->invert_yaw)
        dyaw = -dyaw;
    if (params && params->invert_pitch)
        dpitch = -dpitch;

    out.yaw_right_deg = IN_FiniteOr(dyaw, 0.0f);
    out.pitch_down_deg = IN_FiniteOr(dpitch, 0.0f);
    out.yaw_dps = IN_FiniteOr(yaw_dps, 0.0f);
    out.pitch_dps = IN_FiniteOr(pitch_dps, 0.0f);
    out.speed_dps = IN_FiniteOr(proj_speed_dps, 0.0f);
    return out;
}

/* ============================================================================
 * Haptic Mixer (Dual-Motor + Impulse Triggers + Gyro Dampening)
 * ============================================================================ */

void IN_Haptic_Reset(in_haptic_mixer_t *mixer)
{
    if (mixer)
        memset(mixer, 0, sizeof(*mixer));
}

void IN_Haptic_Push(
    in_haptic_mixer_t *mixer,
    in_haptic_event_type_t type,
    float low_motor,
    float high_motor,
    float left_trigger,
    float right_trigger,
    unsigned duration_ms)
{
    if (!mixer || duration_ms == 0)
        return;

    low_motor = gm_clamp(low_motor, 0.0f, 1.0f);
    high_motor = gm_clamp(high_motor, 0.0f, 1.0f);
    left_trigger = gm_clamp(left_trigger, 0.0f, 1.0f);
    right_trigger = gm_clamp(right_trigger, 0.0f, 1.0f);

    if (low_motor <= 0.005f && high_motor <= 0.005f &&
        left_trigger <= 0.005f && right_trigger <= 0.005f)
        return;

    if (duration_ms > 2000u)
        duration_ms = 2000u;

    // Suppress automatic audio fallback briefly after explicit combat events so
    // stock weapon fire / explosions never double-trigger on the same frame.
    if (type == IN_HAPTIC_EVENT_MUZZLE ||
        type == IN_HAPTIC_EVENT_EXPLOSION ||
        type == IN_HAPTIC_EVENT_DAMAGE ||
        type == IN_HAPTIC_EVENT_LANDING) {
        if (mixer->combat_suppress_sec < 0.09f)
            mixer->combat_suppress_sec = 0.09f;
    } else if (type == IN_HAPTIC_EVENT_AUDIO && mixer->combat_suppress_sec > 0.0f) {
        return;
    }

    // Find a free slot or steal the quietest / oldest active voice
    int slot = -1;
    float lowest_score = 1e9f;
    for (int i = 0; i < IN_HAPTIC_MAX_VOICES; i++) {
        if (!mixer->voices[i].active) {
            slot = i;
            break;
        }
        float rem = 1.0f - (mixer->voices[i].elapsed_sec / mixer->voices[i].duration_sec);
        float energy = (mixer->voices[i].low_motor + mixer->voices[i].high_motor) * rem;
        if (mixer->voices[i].type == IN_HAPTIC_EVENT_AUDIO)
            energy *= 0.5f;
        if (energy < lowest_score) {
            lowest_score = energy;
            slot = i;
        }
    }

    if (slot < 0)
        return;

    in_haptic_voice_t *v = &mixer->voices[slot];
    v->active = true;
    v->type = type;
    v->low_motor = low_motor;
    v->high_motor = high_motor;
    v->left_trigger = left_trigger;
    v->right_trigger = right_trigger;
    v->elapsed_sec = 0.0f;
    v->duration_sec = (float)duration_ms * 0.001f;
}

in_haptic_output_t IN_Haptic_Step(
    in_haptic_mixer_t *mixer,
    float dt_sec,
    bool gyro_active,
    float gyro_speed_dps,
    const in_haptic_params_t *params)
{
    in_haptic_output_t out;
    memset(&out, 0, sizeof(out));
    out.gyro_dampen_factor = 1.0f;

    if (!mixer)
        return out;

    float dt = gm_clamp(dt_sec, 0.0f, 0.25f);
    if (mixer->combat_suppress_sec > 0.0f) {
        mixer->combat_suppress_sec -= dt;
        if (mixer->combat_suppress_sec < 0.0f)
            mixer->combat_suppress_sec = 0.0f;
    }

    bool enabled = params ? params->enabled : true;
    float master = params ? gm_clamp(params->master_scale, 0.0f, 2.0f) : 1.0f;
    float audio_scale = params ? gm_clamp(params->audio_scale, 0.0f, 1.0f) : 0.55f;
    bool allow_audio = params ? params->audio_fallback_enabled : true;
    bool allow_trig = params ? params->trigger_rumble_enabled : true;
    float gyro_dampen = params ? gm_clamp(params->gyro_dampen, 0.0f, 1.0f) : 0.25f;

    float sum_low = 0.0f;
    float sum_high = 0.0f;
    float sum_lt = 0.0f;
    float sum_rt = 0.0f;

    for (int i = 0; i < IN_HAPTIC_MAX_VOICES; i++) {
        in_haptic_voice_t *v = &mixer->voices[i];
        if (!v->active)
            continue;

        float t = v->duration_sec > 1e-4f ? (v->elapsed_sec / v->duration_sec) : 1.0f;
        if (t >= 1.0f) {
            v->active = false;
            continue;
        }

        // Fast attack, smooth quadratic tail decay for punchy physical motors
        float env = (1.0f - t);
        env = env * env;

        float voice_scale = 1.0f;
        if (v->type == IN_HAPTIC_EVENT_AUDIO) {
            if (!allow_audio)
                voice_scale = 0.0f;
            else
                voice_scale = audio_scale;
        }

        // Blend overlapping impulses using probabilistic union (a + b - a*b)
        // so simultaneous gunfire + explosions feel distinct without harsh clipping.
        float lo = gm_clamp(v->low_motor * env * voice_scale, 0.0f, 1.0f);
        float hi = gm_clamp(v->high_motor * env * voice_scale, 0.0f, 1.0f);
        float lt = gm_clamp(v->left_trigger * env * voice_scale, 0.0f, 1.0f);
        float rt = gm_clamp(v->right_trigger * env * voice_scale, 0.0f, 1.0f);

        sum_low = sum_low + lo - sum_low * lo;
        sum_high = sum_high + hi - sum_high * hi;
        sum_lt = sum_lt + lt - sum_lt * lt;
        sum_rt = sum_rt + rt - sum_rt * rt;

        v->elapsed_sec += dt;
        if (v->elapsed_sec >= v->duration_sec)
            v->active = false;
    }

    if (!enabled || master <= 0.0f) {
        mixer->last_output = out;
        return out;
    }

    // Gyro-active rumble dampening:
    // Whenever gyro aiming is enabled, automatically dampen chassis vibration so
    // motor rumble does not shake the IMU sensor; dampen smoothly toward
    // `gyro_dampen` as gyro aims (even at rest while gyro is active, apply at
    // least half dampening so fine crosshair holds stay rock-steady).
    float dampen = 1.0f;
    if (gyro_active) {
        float motion_blend = gm_clamp(fabsf(IN_FiniteOr(gyro_speed_dps, 0.0f)) / 12.0f, 0.0f, 1.0f);
        // Base hold dampening = midpoint between 1 and gyro_dampen; active aim = full gyro_dampen
        float hold_dampen = 0.5f * (1.0f + gyro_dampen);
        dampen = hold_dampen + (gyro_dampen - hold_dampen) * motion_blend;
        // If user set gyro_dampen == 0 (full suppress), fully silence while gyro is armed
        if (gyro_dampen <= 0.001f)
            dampen = 0.0f;
    }

    out.gyro_dampen_factor = dampen;
    out.low_motor = gm_clamp(sum_low * master * dampen, 0.0f, 1.0f);
    out.high_motor = gm_clamp(sum_high * master * dampen, 0.0f, 1.0f);
    if (allow_trig) {
        // Trigger motors sit away from the IMU core and are lighter, so dampen slightly less
        float trig_dampen = gyro_active ? (0.5f + 0.5f * dampen) : 1.0f;
        if (gyro_active && gyro_dampen <= 0.001f)
            trig_dampen = 0.0f;
        out.left_trigger = gm_clamp(sum_lt * master * trig_dampen, 0.0f, 1.0f);
        out.right_trigger = gm_clamp(sum_rt * master * trig_dampen, 0.0f, 1.0f);
    }

    out.active = (out.low_motor > 0.005f || out.high_motor > 0.005f ||
                  out.left_trigger > 0.005f || out.right_trigger > 0.005f);
    mixer->last_output = out;
    return out;
}

void IN_Haptic_ComputeDirectionalDamage(
    float damage_amount,
    float right_dot,
    float *out_low,
    float *out_high,
    float *out_left_trig,
    float *out_right_trig,
    unsigned *out_duration_ms)
{
    float dmg = gm_clamp(damage_amount, 1.0f, 100.0f);
    float severity = gm_clamp(sqrtf(dmg / 45.0f), 0.20f, 1.0f);
    float side = gm_clamp(right_dot, -1.0f, 1.0f);

    float low = gm_clamp(0.28f + 0.67f * severity, 0.0f, 1.0f);
    float high = gm_clamp(0.20f + 0.60f * severity, 0.0f, 1.0f);

    // Directional impulse-trigger bias: hit from left -> stronger left trigger;
    // hit from right -> stronger right trigger; center/front/back -> balanced.
    float left_bias = gm_clamp(0.55f - 0.45f * side, 0.10f, 1.0f);
    float right_bias = gm_clamp(0.55f + 0.45f * side, 0.10f, 1.0f);

    if (out_low) *out_low = low;
    if (out_high) *out_high = high;
    if (out_left_trig) *out_left_trig = gm_clamp(severity * left_bias * 0.85f, 0.0f, 1.0f);
    if (out_right_trig) *out_right_trig = gm_clamp(severity * right_bias * 0.85f, 0.0f, 1.0f);
    if (out_duration_ms) *out_duration_ms = (unsigned)(110.0f + 220.0f * severity);
}

/* ============================================================================
 * Offline PCM Audio-Envelope Analyzer (for mod-universal haptic fallback)
 * ============================================================================ */

in_sfx_haptic_profile_t IN_AnalyzePcmHaptics(
    const void *pcm_data,
    int sample_count,
    int sample_rate,
    int sample_width_bytes,
    int channels)
{
    in_sfx_haptic_profile_t prof;
    memset(&prof, 0, sizeof(prof));

    if (!pcm_data || sample_count <= 0 || sample_rate < 4000 ||
        (sample_width_bytes != 1 && sample_width_bytes != 2) ||
        (channels != 1 && channels != 2)) {
        return prof;
    }

    // Analyze up to the first 0.45 s (transient attack & bass punch)
    int max_analyze = (int)((int64_t)sample_rate * 45 / 100);
    if (max_analyze > sample_count)
        max_analyze = sample_count;
    if (max_analyze < 1)
        return prof;

    // 1-pole IIR low-pass cutoff at ~220 Hz to separate bass thump from crisp snap
    float rc = 1.0f / (2.0f * GM_PI * 220.0f);
    float dt = 1.0f / (float)sample_rate;
    float alpha = dt / (rc + dt);

    float lp = 0.0f;
    double low_sq = 0.0;
    double high_sq = 0.0;
    float peak_low = 0.0f;

    const uint8_t *u8 = (const uint8_t *)pcm_data;
    const int16_t *s16 = (const int16_t *)pcm_data;

#define HAPTIC_STEP(MONO_EXPR) \
    do { \
        float mono = (MONO_EXPR); \
        lp += alpha * (mono - lp); \
        float hp = mono - lp; \
        low_sq += (double)lp * (double)lp; \
        high_sq += (double)hp * (double)hp; \
        float al = fabsf(lp); \
        if (al > peak_low) peak_low = al; \
    } while (0)

    if (sample_width_bytes == 1) {
        if (channels == 1) {
            for (int i = 0; i < max_analyze; i++)
                HAPTIC_STEP(((float)u8[i] - 128.0f) * (1.0f / 128.0f));
        } else {
            for (int i = 0; i < max_analyze; i++)
                HAPTIC_STEP(((float)(u8[i * 2] + u8[i * 2 + 1]) - 256.0f) * (1.0f / 256.0f));
        }
    } else {
        if (channels == 1) {
            for (int i = 0; i < max_analyze; i++)
                HAPTIC_STEP((float)s16[i] * (1.0f / 32768.0f));
        } else {
            for (int i = 0; i < max_analyze; i++)
                HAPTIC_STEP((float)(s16[i * 2] + s16[i * 2 + 1]) * (1.0f / 65536.0f));
        }
    }
#undef HAPTIC_STEP

    float rms_low = sqrtf((float)(low_sq / (double)max_analyze));
    float rms_high = sqrtf((float)(high_sq / (double)max_analyze));

    // Gate out quiet ambience/footsteps (< 0.10 bass RMS) so controllers only rumble on punchy sounds
    float punch_low = gm_clamp((rms_low * 1.85f + peak_low * 0.35f - 0.16f) * 1.4f, 0.0f, 1.0f);
    float punch_high = gm_clamp((rms_high * 1.45f - 0.18f) * 1.25f, 0.0f, 1.0f);

    if (punch_low < 0.08f && punch_high < 0.12f)
        return prof;

    unsigned total_ms = (unsigned)(((int64_t)sample_count * 1000) / sample_rate);
    if (total_ms < 55u) total_ms = 55u;
    if (total_ms > 320u) total_ms = 320u;

    prof.low_energy = punch_low;
    prof.high_energy = punch_high;
    prof.duration_ms = total_ms;
    return prof;
}

/* ============================================================================
 * Friendly Names & Prompt Family Detection
 * ============================================================================ */

const char *IN_StickLayout_Name(in_stick_layout_t layout)
{
    switch (layout) {
    case IN_STICK_LAYOUT_SOUTHPAW:    return "Southpaw";
    case IN_STICK_LAYOUT_LEGACY:      return "Legacy";
    case IN_STICK_LAYOUT_FLICK_STICK: return "Flick Stick";
    case IN_STICK_LAYOUT_MODERN:
    default:                          return "Modern";
    }
}

const char *IN_GyroMode_Name(in_gyro_mode_t mode)
{
    switch (mode) {
    case IN_GYRO_MODE_ALWAYS_ON:    return "Always On";
    case IN_GYRO_MODE_HOLD_ENABLE:  return "Hold to Enable";
    case IN_GYRO_MODE_HOLD_DISABLE: return "Hold to Disable (Ratchet)";
    case IN_GYRO_MODE_TOGGLE:       return "Toggle";
    case IN_GYRO_MODE_OFF:
    default:                        return "Off";
    }
}

/*
 * Maps SDL_GamepadType integer values (from SDL3 SDL_gamepad.h) plus controller
 * name heuristics onto fnTech2's RmlUi prompt family strings.
 * SDL_GAMEPAD_TYPE_* values:
 *   2 = XBOX360, 3 = XBOXONE, 4 = PS3, 5 = PS4, 6 = PS5,
 *   7 = SWITCH_PRO, 8 = JOYCON_L, 9 = JOYCON_R, 10 = JOYCON_PAIR,
 *   11 = GAMECUBE, 12 = STEAM
 */
const char *IN_MapGamepadNameToPromptFamily(const char *device_name, int sdl_gamepad_type)
{
    if (device_name && device_name[0]) {
        if (gm_contains_icase(device_name, "Steam Deck") ||
            gm_contains_icase(device_name, "Neptune")) {
            return "deck";
        }
    }

    switch (sdl_gamepad_type) {
    case 4: // PS3
    case 5: // PS4
    case 6: // PS5
        return "playstation";
    case 7:  // Nintendo Switch Pro
    case 8:  // Joy-Con Left
    case 9:  // Joy-Con Right
    case 10: // Joy-Con Pair
    case 11: // GameCube
        return "nintendo";
    case 12: // Steam Controller / Steam Deck
        return "deck";
    case 2: // Xbox 360
    case 3: // Xbox One / Series
        return "xbox";
    default:
        break;
    }

    if (device_name && device_name[0]) {
        if (gm_contains_icase(device_name, "DualSense") ||
            gm_contains_icase(device_name, "DualShock") ||
            gm_contains_icase(device_name, "PlayStation") ||
            gm_contains_icase(device_name, "PS5") ||
            gm_contains_icase(device_name, "PS4") ||
            gm_contains_icase(device_name, "PS3") ||
            gm_contains_icase(device_name, "Sony")) {
            return "playstation";
        }
        if (gm_contains_icase(device_name, "Switch") ||
            gm_contains_icase(device_name, "Nintendo") ||
            gm_contains_icase(device_name, "Joy-Con") ||
            gm_contains_icase(device_name, "Pro Controller")) {
            return "nintendo";
        }
        if (gm_contains_icase(device_name, "Steam")) {
            return "deck";
        }
    }

    return "xbox";
}

/* ---- DualSense Adaptive Trigger HID Report Builder (#92) ---- */

static void in_dualsense_encode_trigger(const in_trigger_effect_t *fx, uint8_t dst[11])
{
    memset(dst, 0, 11);
    if (!fx || fx->mode == IN_TRIGGER_EFFECT_OFF || fx->force == 0) {
        dst[0] = 0x05; // Sony DualSense "Off" effect mode
        return;
    }

    uint8_t start = (fx->start_pos > 9u) ? 9u : fx->start_pos;
    uint8_t end   = (fx->end_pos > 9u) ? 9u : fx->end_pos;
    if (end <= start) {
        end = (start < 9u) ? (uint8_t)(start + 1u) : 9u;
    }

    switch (fx->mode) {
    case IN_TRIGGER_EFFECT_RESISTANCE:
        dst[0] = 0x01; // Continuous resistance
        dst[1] = (uint8_t)(start * 28u);
        dst[2] = fx->force;
        break;
    case IN_TRIGGER_EFFECT_WEAPON:
        dst[0] = 0x02; // Section / weapon trigger break-point
        dst[1] = (uint8_t)(start * 28u);
        dst[2] = (uint8_t)(end * 28u);
        dst[3] = fx->force;
        break;
    case IN_TRIGGER_EFFECT_VIBRATION:
        dst[0] = 0x06; // Vibration pulse
        dst[1] = (uint8_t)(fx->frequency ? fx->frequency : 25u);
        dst[2] = fx->force;
        dst[3] = (uint8_t)(start * 28u);
        break;
    default:
        dst[0] = 0x05;
        break;
    }
}

bool IN_DualSense_BuildTriggerReport(const in_trigger_effect_t *left,
                                     const in_trigger_effect_t *right,
                                     uint8_t out_report[IN_DUALSENSE_EFFECT_REPORT_SIZE])
{
    if (!out_report) {
        return false;
    }
    memset(out_report, 0, IN_DUALSENSE_EFFECT_REPORT_SIZE);
    /* DualSense SDL_SendGamepadEffect 47-byte payload layout:
     *   [0] enable_bits1: 0x04 = right trigger, 0x08 = left trigger
     *   [10..20] right trigger effect block (11 bytes)
     *   [21..31] left trigger effect block (11 bytes) */
    out_report[0] = 0x04u | 0x08u;
    in_dualsense_encode_trigger(right, out_report + 10);
    in_dualsense_encode_trigger(left, out_report + 21);
    return true;
}

void IN_DualSense_ProfileForWeapon(bool is_q1, int active_weapon, float strength,
                                   in_trigger_effect_t *out_left,
                                   in_trigger_effect_t *out_right)
{
    if (out_left)  memset(out_left, 0, sizeof(*out_left));
    if (out_right) memset(out_right, 0, sizeof(*out_right));

    float s = gm_clamp(strength, 0.0f, 1.0f);
    if (s <= 0.0f || !out_right) {
        return;
    }

    uint8_t light  = (uint8_t)gm_clamp(95.0f * s, 24.0f, 255.0f);
    uint8_t med    = (uint8_t)gm_clamp(165.0f * s, 32.0f, 255.0f);
    uint8_t heavy  = (uint8_t)gm_clamp(230.0f * s, 48.0f, 255.0f);

    if (is_q1) {
        /* Quake 1 IT_* weapon bitmasks */
        if (active_weapon == 4096) { // Q1_IT_AXE
            out_right->mode = IN_TRIGGER_EFFECT_RESISTANCE;
            out_right->start_pos = 3;
            out_right->force = light;
        } else if (active_weapon == 1 || active_weapon == 2) { // Shotgun / Super Shotgun
            out_right->mode = IN_TRIGGER_EFFECT_WEAPON;
            out_right->start_pos = 2;
            out_right->end_pos = 6;
            out_right->force = (active_weapon == 2) ? heavy : med;
        } else if (active_weapon == 4 || active_weapon == 8) { // Nailgun / Super Nailgun
            out_right->mode = IN_TRIGGER_EFFECT_VIBRATION;
            out_right->start_pos = 2;
            out_right->force = (active_weapon == 8) ? heavy : med;
            out_right->frequency = (active_weapon == 8) ? 35 : 22;
        } else if (active_weapon == 16 || active_weapon == 32) { // Grenade / Rocket Launcher
            out_right->mode = IN_TRIGGER_EFFECT_WEAPON;
            out_right->start_pos = 2;
            out_right->end_pos = 7;
            out_right->force = heavy;
        } else if (active_weapon == 64) { // Thunderbolt / Lightning
            out_right->mode = IN_TRIGGER_EFFECT_VIBRATION;
            out_right->start_pos = 1;
            out_right->force = med;
            out_right->frequency = 50;
        } else {
            out_right->mode = IN_TRIGGER_EFFECT_WEAPON;
            out_right->start_pos = 2;
            out_right->end_pos = 6;
            out_right->force = med;
        }
    } else {
        /* Default crisp weapon break-point for Q2 / id Tech 2 firearms */
        out_right->mode = IN_TRIGGER_EFFECT_WEAPON;
        out_right->start_pos = 2;
        out_right->end_pos = 6;
        out_right->force = med;
    }

    if (out_left) {
        out_left->mode = IN_TRIGGER_EFFECT_RESISTANCE;
        out_left->start_pos = 4;
        out_left->force = (uint8_t)(light / 2u);
    }
}
