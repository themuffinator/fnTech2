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

#include "renderer/liquids.h"
#include "common/common.h"
#include "common/cvar.h"
#include "q1/q1_bsp.h"

#include <math.h>
#include <string.h>

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_liquid_lightmaps_cv;
static cvar_t *r_warp_refraction_cv;
static cvar_t *r_warp_refraction_strength_cv;
static cvar_t *r_warp_refraction_scale_cv;
static cvar_t *r_warp_refraction_speed_cv;
static cvar_t *r_warp_refraction_dispersion_cv;
static cvar_t *r_liquid_absorption_cv;
static cvar_t *r_liquid_fresnel_cv;
static cvar_t *r_liquid_foam_cv;
static cvar_t *r_liquid_flow_cv;
static cvar_t *r_liquid_cv;
static cvar_t *r_liquidRipples_cv;
#endif

typedef struct {
    bool   valid;
    bool   prev_submerged;
    bool   prev_feet_in_liquid;
    vec3_t last_wake_origin;
    float  last_wake_time;
    float  last_entry_time;
} r_liquid_camera_wake_t;

static r_liquid_camera_wake_t r_cam_wake;

static float r_liquids_clamp_finite(float v, float lo, float hi, float fallback)
{
    if (!isfinite(v))
        return fallback;
    return Q_clipf(v, lo, hi);
}

void R_Liquids_Init(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_liquid_lightmaps_cv = Cvar_Get("r_liquid_lightmaps", "1", CVAR_ARCHIVE);
    r_warp_refraction_cv = Cvar_Get("r_warp_refraction", "1", CVAR_ARCHIVE);
    r_warp_refraction_strength_cv = Cvar_Get("r_warp_refraction_strength", "1", CVAR_ARCHIVE);
    r_warp_refraction_scale_cv = Cvar_Get("r_warp_refraction_scale", "0.06", CVAR_ARCHIVE);
    r_warp_refraction_speed_cv = Cvar_Get("r_warp_refraction_speed", "1", CVAR_ARCHIVE);
    r_warp_refraction_dispersion_cv = Cvar_Get("r_warp_refraction_dispersion", "0.15", CVAR_ARCHIVE);
    r_liquid_absorption_cv = Cvar_Get("r_liquid_absorption", "1", CVAR_ARCHIVE);
    r_liquid_fresnel_cv = Cvar_Get("r_liquid_fresnel", "1", CVAR_ARCHIVE);
    r_liquid_foam_cv = Cvar_Get("r_liquid_foam", "0.65", CVAR_ARCHIVE);
    r_liquid_flow_cv = Cvar_Get("r_liquid_flow", "1", CVAR_ARCHIVE);
    r_liquid_cv = Cvar_Get("r_liquid", "0", CVAR_ARCHIVE);
    r_liquidRipples_cv = Cvar_Get("r_liquidRipples", "1", CVAR_ARCHIVE);
#endif
    R_Liquids_ResetMap();
}

void R_Liquids_ResetMap(void)
{
    memset(&r_cam_wake, 0, sizeof(r_cam_wake));
}

void R_Liquids_GetConfig(float legacy_warp_refraction, r_liquid_config_t *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));
    out->legacy_refraction = r_liquids_clamp_finite(legacy_warp_refraction, 0.0f, 2.0f, 0.1f);

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_warp_refraction_cv)
        R_Liquids_Init();

    out->refraction_enabled = !r_warp_refraction_cv || r_warp_refraction_cv->integer != 0;
    out->refraction_strength = r_warp_refraction_strength_cv
        ? r_liquids_clamp_finite(r_warp_refraction_strength_cv->value, 0.0f, 2.0f,
                                 R_LIQUIDS_DEFAULT_STRENGTH)
        : R_LIQUIDS_DEFAULT_STRENGTH;
    out->refraction_scale = r_warp_refraction_scale_cv
        ? r_liquids_clamp_finite(r_warp_refraction_scale_cv->value, 0.005f, 0.5f,
                                 R_LIQUIDS_DEFAULT_SCALE)
        : R_LIQUIDS_DEFAULT_SCALE;
    out->refraction_speed = r_warp_refraction_speed_cv
        ? r_liquids_clamp_finite(r_warp_refraction_speed_cv->value, 0.0f, 8.0f,
                                 R_LIQUIDS_DEFAULT_SPEED)
        : R_LIQUIDS_DEFAULT_SPEED;
    out->refraction_dispersion = r_warp_refraction_dispersion_cv
        ? r_liquids_clamp_finite(r_warp_refraction_dispersion_cv->value, 0.0f, 1.0f,
                                 R_LIQUIDS_DEFAULT_DISPERSION)
        : R_LIQUIDS_DEFAULT_DISPERSION;
    out->liquid_lightmaps = !r_liquid_lightmaps_cv || r_liquid_lightmaps_cv->integer != 0;
    out->enhanced_liquid = r_liquid_cv && r_liquid_cv->integer > 0;
    out->ripples_enabled = !r_liquidRipples_cv || r_liquidRipples_cv->integer > 0;
    out->absorption_strength = r_liquid_absorption_cv
        ? r_liquids_clamp_finite(r_liquid_absorption_cv->value, 0.0f, 2.0f,
                                 R_LIQUIDS_DEFAULT_ABSORPTION)
        : R_LIQUIDS_DEFAULT_ABSORPTION;
    out->fresnel_strength = r_liquid_fresnel_cv
        ? r_liquids_clamp_finite(r_liquid_fresnel_cv->value, 0.0f, 2.0f,
                                 R_LIQUIDS_DEFAULT_FRESNEL)
        : R_LIQUIDS_DEFAULT_FRESNEL;
    out->foam_strength = r_liquid_foam_cv
        ? r_liquids_clamp_finite(r_liquid_foam_cv->value, 0.0f, 2.0f,
                                 R_LIQUIDS_DEFAULT_FOAM)
        : R_LIQUIDS_DEFAULT_FOAM;
    out->flow_advection = r_liquid_flow_cv
        ? r_liquids_clamp_finite(r_liquid_flow_cv->value, 0.0f, 2.0f,
                                 R_LIQUIDS_DEFAULT_FLOW)
        : R_LIQUIDS_DEFAULT_FLOW;
#else
    out->refraction_enabled = true;
    out->refraction_strength = R_LIQUIDS_DEFAULT_STRENGTH;
    out->refraction_scale = R_LIQUIDS_DEFAULT_SCALE;
    out->refraction_speed = R_LIQUIDS_DEFAULT_SPEED;
    out->refraction_dispersion = R_LIQUIDS_DEFAULT_DISPERSION;
    out->liquid_lightmaps = true;
    out->enhanced_liquid = false;
    out->ripples_enabled = true;
    out->absorption_strength = R_LIQUIDS_DEFAULT_ABSORPTION;
    out->fresnel_strength = R_LIQUIDS_DEFAULT_FRESNEL;
    out->foam_strength = R_LIQUIDS_DEFAULT_FOAM;
    out->flow_advection = R_LIQUIDS_DEFAULT_FLOW;
#endif
}

bool R_Liquids_ConfigRefractionActive(const r_liquid_config_t *cfg)
{
    if (!cfg)
        return false;
    if (!cfg->refraction_enabled)
        return false;
    if (!(cfg->legacy_refraction > 0.0f))
        return false;
    return cfg->refraction_strength > 0.0f;
}

bool R_Liquids_RefractionActive(float legacy_warp_refraction)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(legacy_warp_refraction, &cfg);
    return R_Liquids_ConfigRefractionActive(&cfg);
}

bool R_Liquids_LiquidLightmapsEnabled(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_liquid_lightmaps_cv)
        R_Liquids_Init();
    return !r_liquid_lightmaps_cv || r_liquid_lightmaps_cv->integer != 0;
#else
    return true;
#endif
}

uint32_t R_Liquids_RefractionCvarStamp(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_warp_refraction_cv)
        R_Liquids_Init();
    uint32_t stamp = 0u;
    if (r_warp_refraction_cv)
        stamp ^= (uint32_t)r_warp_refraction_cv->modified_count * 2654435761u;
    if (r_warp_refraction_strength_cv)
        stamp ^= (uint32_t)r_warp_refraction_strength_cv->modified_count * 2246822519u;
    if (r_liquid_cv)
        stamp ^= (uint32_t)r_liquid_cv->modified_count * 3266489917u;
    return stamp;
#else
    return 0u;
#endif
}

bool R_Liquids_MapSupportsLightmaps(const bsp_t *bsp, int n64_surf_count)
{
    if (!bsp)
        return false;
    /*
     * Classic Quake II qrad3 BSPs frequently write stale or out-of-domain
     * lightmap offsets on SURF_WARP / SURF_TRANS faces. BSPX (Q2RE / modern
     * ericw-tools), decoupled lightmaps, N64 maps, and external relight data
     * carry genuine baked lighting on liquids.
     */
    if (bsp->has_bspx || bsp->lm_decoupled || n64_surf_count > 100 || bsp->relight != NULL)
        return true;
    return false;
}

bool R_Liquids_FaceAllowsLightmap(const bsp_t *bsp, int n64_surf_count, int drawflags)
{
    if (drawflags & (SURF_SKY | SURF_NODRAW))
        return false;
    if (R_Liquids_MapSupportsLightmaps(bsp, n64_surf_count))
        return true;
    return (drawflags & SURF_COLOR_MASK) == 0;
}

r_liquid_type_t R_Liquids_ClassifyTextureName(const char *texname)
{
    if (!texname || !*texname)
        return R_LIQUID_TYPE_WATER;

    if (Q_stristr(texname, "lava") || Q_stristr(texname, "magma") ||
        Q_stristr(texname, "molten") || Q_stristr(texname, "fire") ||
        Q_stristr(texname, "hell")) {
        return R_LIQUID_TYPE_LAVA;
    }

    if (Q_stristr(texname, "slime") || Q_stristr(texname, "acid") ||
        Q_stristr(texname, "ooze") || Q_stristr(texname, "toxic") ||
        Q_stristr(texname, "sewage") || Q_stristr(texname, "nukage") ||
        Q_stristr(texname, "goop")) {
        return R_LIQUID_TYPE_SLIME;
    }

    return R_LIQUID_TYPE_WATER;
}

r_liquid_type_t R_Liquids_ClassifySurface(const bsp_t *bsp, const mface_t *face)
{
    if (!face || !face->texinfo)
        return R_LIQUID_TYPE_WATER;

    if (bsp && bsp->q1_data && bsp->q1_data->texinfo_miptex && bsp->texinfo) {
        int ti = (int)(face->texinfo - bsp->texinfo);
        if (ti >= 0 && ti < bsp->numtexinfo) {
            int mt_idx = bsp->q1_data->texinfo_miptex[ti];
            if (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex) {
                switch (bsp->q1_data->miptex[mt_idx].liquid_type) {
                case Q1_LIQUID_LAVA:
                    return R_LIQUID_TYPE_LAVA;
                case Q1_LIQUID_SLIME:
                    return R_LIQUID_TYPE_SLIME;
                case Q1_LIQUID_WATER:
                case Q1_LIQUID_TELE:
                default:
                    return R_LIQUID_TYPE_WATER;
                }
            }
        }
    }

    return R_Liquids_ClassifyTextureName(face->texinfo->name);
}

float R_Liquids_KindToShaderFloat(r_liquid_type_t type)
{
    switch (type) {
    case R_LIQUID_TYPE_SLIME:
        return 1.0f;
    case R_LIQUID_TYPE_LAVA:
        return 2.0f;
    case R_LIQUID_TYPE_WATER:
    default:
        return 0.0f;
    }
}

void R_Liquids_ComputeViewBounds(int target_width, int target_height,
                                 int view_x, int view_y,
                                 int view_w, int view_h,
                                 bool flip_y,
                                 vec4_t out_bounds)
{
    if (!out_bounds)
        return;

    if (target_width <= 0 || target_height <= 0) {
        out_bounds[0] = 0.0f;
        out_bounds[1] = 0.0f;
        out_bounds[2] = 1.0f;
        out_bounds[3] = 1.0f;
        return;
    }

    const float inv_w = 1.0f / (float)target_width;
    const float inv_h = 1.0f / (float)target_height;
    const float half_u = 0.5f * inv_w;
    const float half_v = 0.5f * inv_h;

    int x0 = (view_w > 0) ? Q_clip(view_x, 0, target_width) : 0;
    int x1 = (view_w > 0) ? Q_clip(view_x + view_w, 0, target_width) : target_width;
    int y0 = (view_h > 0) ? Q_clip(view_y, 0, target_height) : 0;
    int y1 = (view_h > 0) ? Q_clip(view_y + view_h, 0, target_height) : target_height;

    if (x1 <= x0) {
        x0 = 0;
        x1 = target_width;
    }
    if (y1 <= y0) {
        y0 = 0;
        y1 = target_height;
    }

    float min_u = (float)x0 * inv_w + half_u;
    float max_u = (float)x1 * inv_w - half_u;

    float min_v, max_v;
    if (flip_y) {
        /* OpenGL texture V=0 is bottom while refdef y=0 is top. */
        int gl_y0 = target_height - y1;
        int gl_y1 = target_height - y0;
        min_v = (float)gl_y0 * inv_h + half_v;
        max_v = (float)gl_y1 * inv_h - half_v;
    } else {
        min_v = (float)y0 * inv_h + half_v;
        max_v = (float)y1 * inv_h - half_v;
    }

    out_bounds[0] = min(min_u, max_u);
    out_bounds[1] = min(min_v, max_v);
    out_bounds[2] = max(min_u, max_u);
    out_bounds[3] = max(min_v, max_v);
}

void R_Liquids_PackUniformsFromConfig(const r_liquid_config_t *cfg,
                                      const refdef_t *fd,
                                      float reflect_x,
                                      int target_width, int target_height,
                                      int view_x, int view_y,
                                      int view_w, int view_h,
                                      bool flip_y,
                                      bool depth_valid,
                                      float z_far,
                                      r_liquid_uniforms_t *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));
    if (!cfg)
        return;

    const bool refract_on = R_Liquids_ConfigRefractionActive(cfg);
    const float time_sec = (fd && isfinite(fd->time)) ? fd->time : 0.0f;

    /*
     * Honor legacy gl_warp_refraction / vk_warp_refraction as an additional
     * multiplier when tuned away from its historic 0.1 default (so existing
     * configs with e.g. gl_warp_refraction 0.2 or 0.05 still respond), while
     * keeping 0.1 -> 1.0x Q2REX calibrated world amplitude (4.0 world units).
     */
    const float legacy_mult = (cfg->legacy_refraction > 0.0f)
        ? Q_clipf(cfg->legacy_refraction / 0.1f, 0.0f, 3.0f) : 0.0f;
    const float world_amp = refract_on
        ? Q_clipf(R_LIQUIDS_BASE_AMPLITUDE_WORLD * cfg->refraction_strength * legacy_mult,
                  0.0f, R_LIQUIDS_BASE_AMPLITUDE_WORLD * 3.0f)
        : 0.0f;

    out->wave[0] = time_sec;
    out->wave[1] = world_amp;
    out->wave[2] = r_liquids_clamp_finite(cfg->refraction_scale, 0.005f, 0.5f,
                                          R_LIQUIDS_DEFAULT_SCALE);
    out->wave[3] = r_liquids_clamp_finite(cfg->refraction_speed, 0.0f, 8.0f,
                                          R_LIQUIDS_DEFAULT_SPEED);

    out->optics[0] = R_LIQUIDS_MAX_SCREEN_OFFSET;
    out->optics[1] = refract_on
        ? r_liquids_clamp_finite(cfg->refraction_dispersion, 0.0f, 1.0f,
                                 R_LIQUIDS_DEFAULT_DISPERSION)
        : 0.0f;
    out->optics[2] = cfg->enhanced_liquid
        ? r_liquids_clamp_finite(cfg->absorption_strength, 0.0f, 2.0f,
                                 R_LIQUIDS_DEFAULT_ABSORPTION)
        : 0.0f;
    out->optics[3] = cfg->enhanced_liquid
        ? r_liquids_clamp_finite(cfg->fresnel_strength, 0.0f, 2.0f,
                                 R_LIQUIDS_DEFAULT_FRESNEL)
        : 0.0f;

    const float fov_x = fd ? r_liquids_clamp_finite(fd->fov_x, 1.0f, 179.0f, 90.0f) : 90.0f;
    const float fov_y = fd ? r_liquids_clamp_finite(fd->fov_y, 1.0f, 179.0f, 73.74f) : 73.74f;
    const float tan_x = max(tanf(fov_x * (M_PIf / 360.0f)), 1e-4f);
    const float tan_y = max(tanf(fov_y * (M_PIf / 360.0f)), 1e-4f);

    out->surface[0] = cfg->enhanced_liquid
        ? r_liquids_clamp_finite(cfg->foam_strength, 0.0f, 2.0f, R_LIQUIDS_DEFAULT_FOAM)
        : 0.0f;
    out->surface[1] = r_liquids_clamp_finite(cfg->flow_advection, 0.0f, 2.0f,
                                             R_LIQUIDS_DEFAULT_FLOW);
    out->surface[2] = 0.5f / tan_x;
    out->surface[3] = 0.5f / tan_y;

    R_Liquids_ComputeViewBounds(target_width, target_height,
                                view_x, view_y, view_w, view_h,
                                flip_y, out->bounds);

    out->flags[0] = depth_valid ? 1.0f : 0.0f;
    out->flags[1] = cfg->liquid_lightmaps ? 1.0f : 0.0f;
    out->flags[2] = r_liquids_clamp_finite(z_far, 256.0f, 65536.0f, 4096.0f);
    out->flags[3] = 0.0f;

    vec3_t axis[3];
    if (fd) {
        AnglesToAxis(fd->viewangles, axis);
    } else {
        VectorSet(axis[0], 1.0f, 0.0f, 0.0f);
        VectorSet(axis[1], 0.0f, 1.0f, 0.0f);
        VectorSet(axis[2], 0.0f, 0.0f, 1.0f);
    }
    const float rsign = reflect_x < 0.0f ? 1.0f : -1.0f;
    out->view_right[0] = rsign * axis[1][0];
    out->view_right[1] = rsign * axis[1][1];
    out->view_right[2] = rsign * axis[1][2];
    out->view_right[3] = 0.0f;

    out->view_up[0] = axis[2][0];
    out->view_up[1] = axis[2][1];
    out->view_up[2] = axis[2][2];
    out->view_up[3] = 0.0f;
}

void R_Liquids_PackUniforms(float legacy_warp_refraction,
                            const refdef_t *fd,
                            float reflect_x,
                            int target_width, int target_height,
                            int view_x, int view_y,
                            int view_w, int view_h,
                            bool flip_y,
                            bool depth_valid,
                            float z_far,
                            r_liquid_uniforms_t *out)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(legacy_warp_refraction, &cfg);
    R_Liquids_PackUniformsFromConfig(&cfg, fd, reflect_x,
                                     target_width, target_height,
                                     view_x, view_y, view_w, view_h,
                                     flip_y, depth_valid, z_far, out);
}

void R_Liquids_UpdateCameraRipplesState(const vec3_t vieworg, bool submerged,
                                        bool feet_in_liquid, float time_sec)
{
    if (!vieworg || !isfinite(time_sec))
        return;

    if (!r_cam_wake.valid || time_sec < r_cam_wake.last_wake_time - 0.5f) {
        r_cam_wake.valid = true;
        r_cam_wake.prev_submerged = submerged;
        r_cam_wake.prev_feet_in_liquid = feet_in_liquid;
        VectorCopy(vieworg, r_cam_wake.last_wake_origin);
        r_cam_wake.last_wake_time = time_sec;
        r_cam_wake.last_entry_time = time_sec - 1.0f;
        return;
    }

    const float dx = vieworg[0] - r_cam_wake.last_wake_origin[0];
    const float dy = vieworg[1] - r_cam_wake.last_wake_origin[1];
    const float horiz_dist2 = dx * dx + dy * dy;

    /* Ignore teleports / map transitions */
    if (DistanceSquared(vieworg, r_cam_wake.last_wake_origin) > (256.0f * 256.0f)) {
        VectorCopy(vieworg, r_cam_wake.last_wake_origin);
        r_cam_wake.prev_submerged = submerged;
        r_cam_wake.prev_feet_in_liquid = feet_in_liquid;
        r_cam_wake.last_wake_time = time_sec;
        return;
    }

    /* Entry / exit splash ring at the waterline */
    const bool surface_crossed = (submerged != r_cam_wake.prev_submerged) ||
        (!submerged && feet_in_liquid != r_cam_wake.prev_feet_in_liquid);
    if (surface_crossed && (time_sec - r_cam_wake.last_entry_time) >= 0.25f) {
        vec3_t ring_pos = { vieworg[0], vieworg[1], vieworg[2] - (submerged ? 4.0f : 22.0f) };
        R_LiquidRipples_Add(ring_pos, 72.0f, 0.95f, time_sec);
        r_cam_wake.last_entry_time = time_sec;
        VectorCopy(vieworg, r_cam_wake.last_wake_origin);
        r_cam_wake.last_wake_time = time_sec;
    } else if (feet_in_liquid && !submerged &&
               horiz_dist2 >= (18.0f * 18.0f) &&
               (time_sec - r_cam_wake.last_wake_time) >= 0.16f) {
        /* Trailing wading wake ring */
        vec3_t wake_pos = { vieworg[0], vieworg[1], vieworg[2] - 20.0f };
        R_LiquidRipples_Add(wake_pos, 48.0f, 0.55f, time_sec);
        VectorCopy(vieworg, r_cam_wake.last_wake_origin);
        r_cam_wake.last_wake_time = time_sec;
    }

    r_cam_wake.prev_submerged = submerged;
    r_cam_wake.prev_feet_in_liquid = feet_in_liquid;
}

void R_Liquids_UpdateCameraRipples(const bsp_t *bsp, const vec3_t vieworg,
                                   bool submerged, float time_sec)
{
    if (!vieworg || !isfinite(time_sec))
        return;

    bool feet_in_liquid = submerged;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (bsp && bsp->nodes) {
        /* Probe player torso/feet below the eye to detect wading and surface entry. */
        vec3_t feet = { vieworg[0], vieworg[1], vieworg[2] - 28.0f };
        const mleaf_t *feet_leaf = BSP_PointLeaf(bsp->nodes, feet);
        feet_in_liquid = feet_leaf && (feet_leaf->contents[0] & MASK_WATER) != 0;
    }
#else
    (void)bsp;
#endif
    R_Liquids_UpdateCameraRipplesState(vieworg, submerged, feet_in_liquid, time_sec);
}
