/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-19: Contrast-Adaptive Sharpening upscale & strictly opt-in
 * Halton-jittered TAA / Temporal Upscaling helpers.
 */

#include "renderer/taa.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/cvar.h"
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

static r_taa_stats_t r_taa_stats;

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_taa;
static cvar_t *r_taa_sharpness;
static cvar_t *r_resolutionscale_sharpness;
static bool    r_taa_cvars_registered;
#endif

void R_TAA_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_taa_cvars_registered) {
        return;
    }
    r_taa                       = Cvar_Get("r_taa", "0", CVAR_ARCHIVE);
    r_taa_sharpness             = Cvar_Get("r_taa_sharpness", "0.35", CVAR_ARCHIVE);
    r_resolutionscale_sharpness = Cvar_Get("r_resolutionscale_sharpness", "0.5", CVAR_ARCHIVE);
    r_taa_cvars_registered = true;
#endif
}

void R_TAA_ResetHistory(r_taa_history_state_t *st)
{
    if (!st) {
        return;
    }
    st->valid = false;
    st->prev_scene_w = 0;
    st->prev_scene_h = 0;
    st->reset_count++;
}

float R_TAA_Halton(uint32_t index, uint32_t base)
{
    if (base < 2u) {
        return 0.0f;
    }
    float f = 1.0f;
    float r = 0.0f;
    uint32_t i = index;
    while (i > 0u) {
        f /= (float)base;
        r += f * (float)(i % base);
        i /= base;
    }
    return r;
}

void R_TAA_HaltonJitter(uint32_t frame_index, float *out_jx, float *out_jy)
{
    const uint32_t sample = (frame_index % R_TAA_HALTON_COUNT) + 1u;
    const float jx = R_TAA_Halton(sample, 2u) - 0.5f;
    const float jy = R_TAA_Halton(sample, 3u) - 0.5f;
    if (out_jx) *out_jx = jx;
    if (out_jy) *out_jy = jy;
}

void R_TAA_ApplyProjectionJitter(float proj[16], float jitter_ndc_x, float jitter_ndc_y)
{
    if (!proj) {
        return;
    }
    /* Column-major clip-space translation via column 2 (multiplies z_eye -> w_clip = -z_eye) */
    proj[8] += jitter_ndc_x;
    proj[9] += jitter_ndc_y;
}

void R_TAA_UnjitterProjection(float proj[16], float jitter_ndc_x, float jitter_ndc_y)
{
    if (!proj) {
        return;
    }
    proj[8] -= jitter_ndc_x;
    proj[9] -= jitter_ndc_y;
}

static float r_taa_angle_delta_deg(float a, float b)
{
    float d = fmodf(a - b + 540.0f, 360.0f) - 180.0f;
    return fabsf(d);
}

bool R_TAA_ShouldResetHistory(const r_taa_history_state_t *st,
                              const vec3_t vieworg,
                              const vec3_t viewangles,
                              uint32_t scene_w,
                              uint32_t scene_h)
{
    if (!st || !st->valid) {
        return true;
    }
    if (st->prev_scene_w != scene_w || st->prev_scene_h != scene_h) {
        return true;
    }
    vec3_t delta;
    VectorSubtract(vieworg, st->prev_vieworg, delta);
    /* Teleport / respawn / camera-cut jump threshold (> 128 units in one frame) */
    if (VectorLengthSquared(delta) > 128.0f * 128.0f) {
        return true;
    }
    /* Extreme instantaneous orientation cut (> 75 deg in a single frame) */
    if (r_taa_angle_delta_deg(viewangles[0], st->prev_viewangles[0]) > 75.0f ||
        r_taa_angle_delta_deg(viewangles[1], st->prev_viewangles[1]) > 75.0f) {
        return true;
    }
    return false;
}

void R_TAA_BeginFrame(r_taa_history_state_t *st,
                      r_render_tier_t active_tier,
                      const vec3_t vieworg,
                      const vec3_t viewangles,
                      uint32_t scene_w,
                      uint32_t scene_h,
                      int upscale_filter_mode,
                      r_taa_frame_params_t *out_params)
{
    if (!out_params) {
        return;
    }
    memset(out_params, 0, sizeof(*out_params));
    out_params->upscale_filter = Q_clip(upscale_filter_mode, 0, 2);
    out_params->cas_sharpness = 0.5f;
    out_params->taa_sharpness = 0.35f;

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_taa_cvars_registered) {
        R_TAA_RegisterCvars();
    }
    out_params->cas_sharpness = r_resolutionscale_sharpness
                                    ? Q_clipf(r_resolutionscale_sharpness->value, 0.0f, 1.0f)
                                    : 0.5f;
    out_params->taa_requested = r_taa && (r_taa->integer != 0);
    out_params->taa_sharpness = r_taa_sharpness
                                    ? Q_clipf(r_taa_sharpness->value, 0.0f, 1.0f)
                                    : 0.35f;
#endif

    out_params->taa_effective = out_params->taa_requested && (active_tier >= R_TIER_MODERN);
    if (!out_params->taa_effective || scene_w == 0 || scene_h == 0) {
        if (st) {
            st->valid = false;
        }
        return;
    }

    uint32_t frame_idx = st ? st->frame_index : 0u;
    out_params->frame_index = frame_idx;
    out_params->reset_history = R_TAA_ShouldResetHistory(st, vieworg, viewangles, scene_w, scene_h);
    if (st && out_params->reset_history) {
        st->reset_count++;
    }

    float jx = 0.0f, jy = 0.0f;
    R_TAA_HaltonJitter(frame_idx, &jx, &jy);
    out_params->jitter_x = jx;
    out_params->jitter_y = jy;
    out_params->jitter_ndc_x = (2.0f * jx) / (float)scene_w;
    out_params->jitter_ndc_y = (2.0f * jy) / (float)scene_h;
}

void R_TAA_CommitFrame(r_taa_history_state_t *st,
                       const vec3_t vieworg,
                       const vec3_t viewangles,
                       uint32_t scene_w,
                       uint32_t scene_h,
                       const float unjittered_view_proj[16])
{
    if (!st) {
        return;
    }
    VectorCopy(vieworg, st->prev_vieworg);
    VectorCopy(viewangles, st->prev_viewangles);
    st->prev_scene_w = scene_w;
    st->prev_scene_h = scene_h;
    if (unjittered_view_proj) {
        memcpy(st->prev_view_proj, unjittered_view_proj, sizeof(st->prev_view_proj));
    }
    st->valid = true;
    st->frame_index++;
}

static bool r_taa_project_uv(const vec3_t pos, const float vp[16], float *u, float *v)
{
    const float x = pos[0], y = pos[1], z = pos[2];
    const float cx = vp[0] * x + vp[4] * y + vp[8]  * z + vp[12];
    const float cy = vp[1] * x + vp[5] * y + vp[9]  * z + vp[13];
    const float cw = vp[3] * x + vp[7] * y + vp[11] * z + vp[15];
    if (fabsf(cw) < 1e-6f) {
        return false;
    }
    *u = (cx / cw) * 0.5f + 0.5f;
    *v = (cy / cw) * 0.5f + 0.5f;
    return isfinite(*u) && isfinite(*v);
}

bool R_TAA_ProjectVelocity(const vec3_t world_pos,
                           const float cur_vp[16],
                           const float prev_vp[16],
                           float *out_vel_u,
                           float *out_vel_v)
{
    if (!cur_vp || !prev_vp || !out_vel_u || !out_vel_v) {
        return false;
    }
    float cu = 0.0f, cv = 0.0f, pu = 0.0f, pv = 0.0f;
    if (!r_taa_project_uv(world_pos, cur_vp, &cu, &cv) ||
        !r_taa_project_uv(world_pos, prev_vp, &pu, &pv)) {
        *out_vel_u = 0.0f;
        *out_vel_v = 0.0f;
        return false;
    }
    *out_vel_u = Q_clipf(cu - pu, -1.0f, 1.0f);
    *out_vel_v = Q_clipf(cv - pv, -1.0f, 1.0f);
    return true;
}

void R_TAA_RgbToYCoCg(const vec3_t rgb, vec3_t ycocg)
{
    const float r = rgb[0], g = rgb[1], b = rgb[2];
    ycocg[0] =  0.25f * r + 0.50f * g + 0.25f * b;
    ycocg[1] =  0.50f * r             - 0.50f * b;
    ycocg[2] = -0.25f * r + 0.50f * g - 0.25f * b;
}

void R_TAA_YCoCgToRgb(const vec3_t ycocg, vec3_t rgb)
{
    const float y = ycocg[0], co = ycocg[1], cg = ycocg[2];
    const float tmp = y - cg;
    rgb[0] = tmp + co;
    rgb[1] = y + cg;
    rgb[2] = tmp - co;
}

void R_TAA_SetRuntimeStats(const r_taa_stats_t *stats)
{
    if (stats) {
        r_taa_stats = *stats;
    } else {
        memset(&r_taa_stats, 0, sizeof(r_taa_stats));
    }
}

void R_TAA_GetRuntimeStats(r_taa_stats_t *out)
{
    if (out) {
        *out = r_taa_stats;
    }
}

size_t R_TAA_FormatTelemetryJson(char *buf, size_t buf_size)
{
    if (!buf || !buf_size) {
        return 0;
    }
    int n = Q_snprintf(buf, buf_size,
                       "{\"active\":%d,\"cas\":%d,\"w\":%u,\"h\":%u,"
                       "\"vram_bytes\":%llu,\"resets\":%u,\"gpu_ms\":%.3f}",
                       r_taa_stats.active ? 1 : 0,
                       r_taa_stats.cas_active ? 1 : 0,
                       r_taa_stats.scene_w,
                       r_taa_stats.scene_h,
                       (unsigned long long)r_taa_stats.vram_bytes,
                       r_taa_stats.resets,
                       r_taa_stats.gpu_ms);
    return (n > 0) ? (size_t)min(n, (int)buf_size - 1) : 0;
}
