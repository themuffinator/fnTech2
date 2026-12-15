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
*/

#include "renderer/motion_blur.h"
#include "renderer/taa.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/cvar.h"
#endif

#include <math.h>
#include <string.h>

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_mb_mode;
static cvar_t *r_mb_strength;
static cvar_t *r_mb_max;
static bool    r_mb_cvars_registered;
#endif

static void r_mb_set_identity(float m[16])
{
    memset(m, 0, 16 * sizeof(float));
    m[0] = 1.0f;
    m[5] = 1.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
}

static float r_mb_wrap_angle_delta(float delta)
{
    while (delta > 180.0f) {
        delta -= 360.0f;
    }
    while (delta < -180.0f) {
        delta += 360.0f;
    }
    return delta;
}

static bool r_mb_vec3_finite(const vec3_t v)
{
    return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}

static bool r_mb_mat4_finite(const float m[16])
{
    for (int i = 0; i < 16; ++i) {
        if (!isfinite(m[i])) {
            return false;
        }
    }
    return true;
}

static void r_mb_store_state(r_motion_blur_state_t *state,
                             const r_motion_blur_frame_input_t *in,
                             float vx, float vy)
{
    state->valid = true;
    state->map_gen = in->map_gen;
    state->prev_width = in->width;
    state->prev_height = in->height;
    VectorCopy(in->vieworg, state->prev_origin);
    VectorCopy(in->viewangles, state->prev_angles);
    state->prev_fov_x = in->fov_x;
    state->prev_fov_y = in->fov_y;
    if (in->cur_view_proj && r_mb_mat4_finite(in->cur_view_proj)) {
        memcpy(state->prev_view_proj, in->cur_view_proj,
               sizeof(state->prev_view_proj));
        state->prev_vp_valid = true;
    } else {
        state->prev_vp_valid = false;
    }
    state->screen_velocity[0] = vx;
    state->screen_velocity[1] = vy;
}

void R_MotionBlur_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_mb_cvars_registered) {
        return;
    }
    r_mb_mode     = Cvar_Get("r_motionBlur", "0", CVAR_ARCHIVE);
    r_mb_strength = Cvar_Get("r_motionBlurStrength", "0.65", CVAR_ARCHIVE);
    r_mb_max      = Cvar_Get("r_motionBlurMax", "0.035", CVAR_ARCHIVE);
    r_mb_cvars_registered = true;
#endif
}

int R_MotionBlur_SampleCountForQuality(int quality)
{
    switch (Q_clip(quality, R_MOTION_BLUR_OFF, R_MOTION_BLUR_HIGH)) {
    case R_MOTION_BLUR_LOW:
        return 8;
    case R_MOTION_BLUR_MEDIUM:
        return 12;
    case R_MOTION_BLUR_HIGH:
        return 16;
    case R_MOTION_BLUR_OFF:
    default:
        return 0;
    }
}

void R_MotionBlur_ResolveConfig(int raw_quality, float raw_strength,
                                float raw_max_radius,
                                r_motion_blur_config_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->quality = Q_clip(raw_quality, R_MOTION_BLUR_OFF, R_MOTION_BLUR_HIGH);
    out->strength = isfinite(raw_strength)
        ? Q_clipf(raw_strength, R_MOTION_BLUR_STRENGTH_MIN,
                  R_MOTION_BLUR_STRENGTH_MAX)
        : R_MOTION_BLUR_STRENGTH_DEFAULT;
    out->max_radius = isfinite(raw_max_radius)
        ? Q_clipf(raw_max_radius, R_MOTION_BLUR_MAX_RADIUS_MIN,
                  R_MOTION_BLUR_MAX_RADIUS_MAX)
        : R_MOTION_BLUR_MAX_RADIUS_DEFAULT;
    out->sample_count = R_MotionBlur_SampleCountForQuality(out->quality);
    out->enabled = (out->quality > R_MOTION_BLUR_OFF) && (out->strength > 0.001f);
}

void R_MotionBlur_GetConfig(r_motion_blur_config_t *out)
{
    if (!out) {
        return;
    }
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_mb_cvars_registered) {
        R_MotionBlur_RegisterCvars();
    }
    const int q = r_mb_mode ? r_mb_mode->integer : R_MOTION_BLUR_OFF;
    const float s = r_mb_strength ? r_mb_strength->value
                                  : R_MOTION_BLUR_STRENGTH_DEFAULT;
    const float m = r_mb_max ? r_mb_max->value
                             : R_MOTION_BLUR_MAX_RADIUS_DEFAULT;
    R_MotionBlur_ResolveConfig(q, s, m, out);
#else
    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_OFF,
                               R_MOTION_BLUR_STRENGTH_DEFAULT,
                               R_MOTION_BLUR_MAX_RADIUS_DEFAULT, out);
#endif
}

bool R_MotionBlur_IsRequested(void)
{
    r_motion_blur_config_t cfg;
    R_MotionBlur_GetConfig(&cfg);
    return cfg.enabled;
}

void R_MotionBlur_Reset(r_motion_blur_state_t *state)
{
    if (!state) {
        return;
    }
    memset(state, 0, sizeof(*state));
}

void R_MotionBlur_EvaluateFrame(r_motion_blur_state_t *state,
                                const r_motion_blur_config_t *cfg,
                                const r_motion_blur_frame_input_t *in,
                                r_motion_blur_frame_output_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    r_mb_set_identity(out->reproj_matrix);

    if (!state || !cfg || !in) {
        return;
    }

    if (!cfg->enabled || cfg->sample_count <= 0) {
        R_MotionBlur_Reset(state);
        out->was_reset = true;
        return;
    }

    if (!r_mb_vec3_finite(in->vieworg) || !r_mb_vec3_finite(in->viewangles) ||
        !isfinite(in->fov_x) || !isfinite(in->fov_y) ||
        in->fov_x <= 1.0f || in->fov_x >= 179.0f ||
        in->fov_y <= 1.0f || in->fov_y >= 179.0f) {
        R_MotionBlur_Reset(state);
        out->was_reset = true;
        return;
    }

    vec3_t cur_fwd, cur_right, cur_up;
    AngleVectors(in->viewangles, cur_fwd, cur_right, cur_up);

    bool reset = !state->valid ||
                 state->map_gen != in->map_gen ||
                 state->prev_width != in->width ||
                 state->prev_height != in->height ||
                 !isfinite(in->dt) || in->dt <= 0.0f ||
                 in->dt > R_MOTION_BLUR_MAX_DT;

    vec3_t prev_fwd = { 1.0f, 0.0f, 0.0f };
    float fwd_dot = 1.0f;
    float droll = 0.0f;
    float dist2 = 0.0f;

    if (!reset) {
        dist2 = DistanceSquared(in->vieworg, state->prev_origin);
        if (dist2 > (R_MOTION_BLUR_TELEPORT_DIST * R_MOTION_BLUR_TELEPORT_DIST)) {
            reset = true; /* instant snap on teleport / respawn */
        }
    }

    if (!reset) {
        AngleVectors(state->prev_angles, prev_fwd, NULL, NULL);
        fwd_dot = DotProduct(prev_fwd, cur_fwd);
        droll = r_mb_wrap_angle_delta(in->viewangles[ROLL] - state->prev_angles[ROLL]);
        /* Geodesic forward-vector dot product avoids gimbal-lock false resets near +/-90 pitch. */
        const float cut_cos = cosf(DEG2RAD(R_MOTION_BLUR_CUT_ANGLE_DEG));
        if (!isfinite(fwd_dot) || fwd_dot < cut_cos ||
            fabsf(droll) > R_MOTION_BLUR_CUT_ANGLE_DEG) {
            reset = true;
        }
    }

    if (reset) {
        r_mb_store_state(state, in, 0.0f, 0.0f);
        out->was_reset = true;
        return;
    }

    /* Fast-path skip when the camera did not move, rotate, or zoom. */
    const float fov_delta = fabsf(in->fov_x - state->prev_fov_x) +
                            fabsf(in->fov_y - state->prev_fov_y);
    if (dist2 < 1e-6f && fwd_dot > 0.9999998f &&
        fabsf(droll) < 1e-4f && fov_delta < 1e-4f) {
        r_mb_store_state(state, in, 0.0f, 0.0f);
        return;
    }

    /* Normalize against 60 Hz shutter reference so 60/144/240/360 Hz match. */
    const float cadence = Q_clipf((1.0f / R_MOTION_BLUR_REF_FPS) / max(in->dt, 1e-4f),
                                  R_MOTION_BLUR_CADENCE_MIN,
                                  R_MOTION_BLUR_CADENCE_MAX);
    const float shutter_scale = 0.25f * cfg->strength * cadence;

    /* FOV-aware spherical angular + subtle lateral translation fallback (OpenGL +Y up). */
    const float safe_dot = max(fwd_dot, 1e-4f);
    const float horiz_rad = atan2f(DotProduct(prev_fwd, cur_right), safe_dot);
    const float vert_rad = atan2f(DotProduct(prev_fwd, cur_up), safe_dot);

    vec3_t delta_org;
    VectorSubtract(in->vieworg, state->prev_origin, delta_org);
    const float fov_x_rad = DEG2RAD(Q_clipf(in->fov_x, 10.0f, 170.0f));
    const float fov_y_rad = DEG2RAD(Q_clipf(in->fov_y, 10.0f, 170.0f));
    const float lat_x = DotProduct(delta_org, cur_right) / 512.0f;
    const float lat_y = DotProduct(delta_org, cur_up) / 512.0f;

    float vx = ((horiz_rad - lat_x) / fov_x_rad) * shutter_scale;
    float vy = ((vert_rad - lat_y) / fov_y_rad) * shutter_scale;
    const float mag = sqrtf(vx * vx + vy * vy);
    if (!isfinite(mag) || mag < 0.00025f) {
        vx = 0.0f;
        vy = 0.0f;
    } else if (mag > cfg->max_radius) {
        const float s = cfg->max_radius / mag;
        vx *= s;
        vy *= s;
    }

    bool depth_reproj = false;
    if (in->depth_available && in->cur_view_proj &&
        r_mb_mat4_finite(in->cur_view_proj) && state->prev_vp_valid) {
        if (R_TAA_ComputeReprojMatrix(in->cur_view_proj, state->prev_view_proj,
                                      out->reproj_matrix)) {
            depth_reproj = true;
        }
    }

    out->depth_reproj = depth_reproj;
    out->sample_count = cfg->sample_count;
    out->shutter_scale = shutter_scale;
    out->max_radius = cfg->max_radius;
    out->fallback_vel[0] = vx;
    out->fallback_vel[1] = vy;
    out->active = depth_reproj || (vx * vx + vy * vy > 0.0f);

    r_mb_store_state(state, in, vx, vy);
}

void R_MotionBlur_Update(r_motion_blur_state_t *state, uint32_t map_gen,
                         const vec3_t vieworg, const vec3_t viewangles,
                         float dt, float strength, vec2_t out_vel)
{
    if (out_vel) {
        out_vel[0] = 0.0f;
        out_vel[1] = 0.0f;
    }
    if (!state || !vieworg || !viewangles) {
        return;
    }

    r_motion_blur_config_t cfg;
    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_MEDIUM, strength,
                               R_MOTION_BLUR_MAX_RADIUS_DEFAULT, &cfg);

    r_motion_blur_frame_input_t in;
    memset(&in, 0, sizeof(in));
    in.map_gen = map_gen;
    in.width = 1920u;
    in.height = 1080u;
    VectorCopy(vieworg, in.vieworg);
    VectorCopy(viewangles, in.viewangles);
    in.fov_x = 90.0f;
    in.fov_y = 60.0f;
    in.dt = dt;
    in.cur_view_proj = NULL;
    in.depth_available = false;

    r_motion_blur_frame_output_t out;
    R_MotionBlur_EvaluateFrame(state, &cfg, &in, &out);
    if (out_vel && out.active) {
        out_vel[0] = out.fallback_vel[0];
        out_vel[1] = out.fallback_vel[1];
    }
}
