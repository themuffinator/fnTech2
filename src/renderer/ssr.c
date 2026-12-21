/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-14: Shared Forward+ Hi-Z SSR & Screen-Space Contact Shadows helpers.
 */

#include "renderer/ssr.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/cvar.h"
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

static r_ssr_stats_t r_ssr_stats;

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_ssr;
static cvar_t *r_ssr_max_roughness;
static cvar_t *r_ssr_thickness;
static cvar_t *r_contact_shadows;
static cvar_t *r_contact_shadows_strength;
static cvar_t *r_contact_shadows_distance;
static bool    r_ssr_cvars_registered;
#endif

void R_SSR_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_ssr_cvars_registered) {
        return;
    }
    r_ssr                      = Cvar_Get("r_ssr", "0", CVAR_ARCHIVE);
    r_ssr_max_roughness        = Cvar_Get("r_ssr_max_roughness", "0.55", CVAR_ARCHIVE);
    r_ssr_thickness            = Cvar_Get("r_ssr_thickness", "12.0", CVAR_ARCHIVE);
    r_contact_shadows          = Cvar_Get("r_contact_shadows", "0", CVAR_ARCHIVE);
    r_contact_shadows_strength = Cvar_Get("r_contact_shadows_strength", "0.75", CVAR_ARCHIVE);
    r_contact_shadows_distance = Cvar_Get("r_contact_shadows_distance", "48.0", CVAR_ARCHIVE);
    r_ssr_cvars_registered = true;
#endif
}

int R_SSR_GetRequestedMode(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_ssr_cvars_registered) {
        R_SSR_RegisterCvars();
    }
    return r_ssr ? Q_clip(r_ssr->integer, 0, R_SSR_MODE_RT) : 0;
#else
    return 0;
#endif
}

int R_SSR_ResolveEffectiveMode(int requested_mode, r_render_tier_t active_tier)
{
    int req = Q_clip(requested_mode, 0, R_SSR_MODE_RT);
    if (req <= 0) {
        return 0;
    }
    /* Tier 0/1 GPUs cleanly fall back to REND-10 probes with 0 B SSR VRAM */
    if (active_tier < R_TIER_MODERN) {
        return 0;
    }
    return req;
}

void R_SSR_GetFrameParams(r_render_tier_t active_tier, r_ssr_frame_params_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->ssr_max_roughness = 0.55f;
    out->ssr_thickness = 12.0f;
    out->contact_shadows_strength = 0.75f;
    out->contact_shadows_distance = 48.0f;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_ssr_cvars_registered) {
        R_SSR_RegisterCvars();
    }
    out->ssr_requested = r_ssr ? Q_clip(r_ssr->integer, 0, R_SSR_MODE_RT) : 0;
    out->ssr_effective = R_SSR_ResolveEffectiveMode(out->ssr_requested, active_tier);
    out->ssr_max_roughness = r_ssr_max_roughness
                                 ? Q_clipf(r_ssr_max_roughness->value, 0.05f, 0.95f)
                                 : 0.55f;
    out->ssr_thickness = r_ssr_thickness
                             ? Q_clipf(r_ssr_thickness->value, 1.0f, 64.0f)
                             : 12.0f;
    out->contact_shadows = r_contact_shadows && (r_contact_shadows->integer != 0);
    out->contact_shadows_strength = r_contact_shadows_strength
                                        ? Q_clipf(r_contact_shadows_strength->value, 0.0f, 1.0f)
                                        : 0.75f;
    out->contact_shadows_distance = r_contact_shadows_distance
                                        ? Q_clipf(r_contact_shadows_distance->value, 8.0f, R_CONTACT_SHADOW_MAX_DIST)
                                        : 48.0f;
#else
    (void)active_tier;
#endif
}

static inline float r_ssr_sign_not_zero(float v)
{
    return (v >= 0.0f) ? 1.0f : -1.0f;
}

void R_SSR_EncodeOctNormal(const vec3_t normal, float *out_x, float *out_y)
{
    if (!out_x || !out_y) {
        return;
    }
    float nx = normal[0], ny = normal[1], nz = normal[2];
    if (!isfinite(nx) || !isfinite(ny) || !isfinite(nz)) {
        *out_x = 0.0f;
        *out_y = 0.0f;
        return;
    }
    float len = sqrtf(nx * nx + ny * ny + nz * nz);
    if (!isfinite(len) || len < 1e-6f) {
        *out_x = 0.0f;
        *out_y = 0.0f;
        return;
    }
    nx /= len;
    ny /= len;
    nz /= len;

    float l1 = fabsf(nx) + fabsf(ny) + fabsf(nz);
    float px = nx / l1;
    float py = ny / l1;
    if (nz < 0.0f) {
        float ox = (1.0f - fabsf(py)) * r_ssr_sign_not_zero(px);
        float oy = (1.0f - fabsf(px)) * r_ssr_sign_not_zero(py);
        px = ox;
        py = oy;
    }
    *out_x = Q_clipf(px, -1.0f, 1.0f);
    *out_y = Q_clipf(py, -1.0f, 1.0f);
}

void R_SSR_DecodeOctNormal(float ox, float oy, vec3_t out_normal)
{
    if (!out_normal) {
        return;
    }
    if (!isfinite(ox) || !isfinite(oy)) {
        VectorSet(out_normal, 0.0f, 0.0f, 1.0f);
        return;
    }
    float x = Q_clipf(ox, -1.0f, 1.0f);
    float y = Q_clipf(oy, -1.0f, 1.0f);
    float z = 1.0f - fabsf(x) - fabsf(y);
    if (z < 0.0f) {
        float fx = (1.0f - fabsf(y)) * r_ssr_sign_not_zero(x);
        float fy = (1.0f - fabsf(x)) * r_ssr_sign_not_zero(y);
        x = fx;
        y = fy;
    }
    float len = sqrtf(x * x + y * y + z * z);
    if (len < 1e-6f) {
        VectorSet(out_normal, 0.0f, 0.0f, 1.0f);
        return;
    }
    out_normal[0] = x / len;
    out_normal[1] = y / len;
    out_normal[2] = z / len;
}

float R_SSR_EvalHitConfidence(float hit_u, float hit_v,
                              float roughness, float max_roughness,
                              float ray_view_z, float hit_step_frac)
{
    if (!isfinite(hit_u) || !isfinite(hit_v) || !isfinite(roughness) ||
        !isfinite(max_roughness) || !isfinite(ray_view_z) || !isfinite(hit_step_frac)) {
        return 0.0f;
    }
    if (hit_u <= 0.0f || hit_u >= 1.0f || hit_v <= 0.0f || hit_v >= 1.0f) {
        return 0.0f;
    }
    const float mr = Q_clipf(max_roughness, 0.05f, 0.95f);
    if (roughness >= mr) {
        return 0.0f;
    }

    /* Smooth screen border fade (10% margin) */
    const float ex = min(hit_u, 1.0f - hit_u) / 0.10f;
    const float ey = min(hit_v, 1.0f - hit_v) / 0.10f;
    const float edge_fade = Q_clipf(min(ex, ey), 0.0f, 1.0f);

    /* Smooth roughness fade near max_roughness */
    const float r_start = mr * 0.65f;
    float rough_fade = 1.0f;
    if (roughness > r_start) {
        float t = Q_clipf((roughness - r_start) / max(mr - r_start, 0.01f), 0.0f, 1.0f);
        rough_fade = 1.0f - t * t * (3.0f - 2.0f * t);
    }

    /* Fade rays pointing back toward the camera (ray_view_z > 0 in -Z forward view space) */
    const float dir_fade = Q_clipf(1.0f - max(ray_view_z, 0.0f) * 1.4f, 0.0f, 1.0f);

    /* Gentle travel-distance attenuation near end of march */
    const float dist_fade = Q_clipf(1.0f - Q_clipf(hit_step_frac, 0.0f, 1.0f) * 0.35f, 0.0f, 1.0f);

    return Q_clipf(edge_fade * rough_fade * dir_fade * dist_fade, 0.0f, 1.0f);
}

float R_SSR_EvalContactShadowGate(float raw_depth, float ndotl,
                                  float sky_or_direct_mask,
                                  float dist_from_cam, float max_dist)
{
    /* Strictly exclude first-person viewmodels (depth range [0, 0.3]) and sky */
    if (!isfinite(raw_depth) || !isfinite(ndotl) || !isfinite(sky_or_direct_mask) ||
        !isfinite(dist_from_cam) || !isfinite(max_dist)) {
        return 0.0f;
    }
    if (raw_depth <= R_CONTACT_SHADOW_VM_DEPTH_CUTOFF || raw_depth >= 0.9999f) {
        return 0.0f;
    }
    if (ndotl <= 0.04f || sky_or_direct_mask <= 0.02f) {
        return 0.0f;
    }
    const float md = Q_clipf(max_dist, 8.0f, R_CONTACT_SHADOW_MAX_DIST);
    const float near_fade = Q_clipf((dist_from_cam - 4.0f) / 16.0f, 0.0f, 1.0f);
    const float far_fade  = 1.0f - Q_clipf((dist_from_cam - md * 6.0f) / max(md * 4.0f, 32.0f), 0.0f, 1.0f);
    const float nl_fade   = Q_clipf((ndotl - 0.04f) / 0.20f, 0.0f, 1.0f);
    return Q_clipf(sky_or_direct_mask * nl_fade * near_fade * far_fade, 0.0f, 1.0f);
}

void R_SSR_SetRuntimeStats(const r_ssr_stats_t *stats)
{
    if (stats) {
        r_ssr_stats = *stats;
    } else {
        memset(&r_ssr_stats, 0, sizeof(r_ssr_stats));
    }
}

void R_SSR_GetRuntimeStats(r_ssr_stats_t *out)
{
    if (out) {
        *out = r_ssr_stats;
    }
}

size_t R_SSR_FormatTelemetryJson(char *buf, size_t buf_size)
{
    if (!buf || !buf_size) {
        return 0;
    }
    int n = Q_snprintf(buf, buf_size,
                       "{\"mode\":%d,\"contact_shadows\":%d,\"w\":%u,\"h\":%u,"
                       "\"vram_bytes\":%llu,\"gpu_ms\":%.3f}",
                       r_ssr_stats.ssr_mode,
                       r_ssr_stats.contact_shadows ? 1 : 0,
                       r_ssr_stats.target_width,
                       r_ssr_stats.target_height,
                       (unsigned long long)r_ssr_stats.vram_bytes,
                       r_ssr_stats.gpu_ms);
    return (n > 0) ? (size_t)min(n, (int)buf_size - 1) : 0;
}
