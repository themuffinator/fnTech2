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
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/jobs.h"
#endif
#include "q1/q1_bsp.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef FNTECH2_JOBS_TEST_ONLY
/* Primary tiered quality cvar + orthogonal user toggles */
static cvar_t *r_liquid_quality_cv;
static cvar_t *r_liquid_lightmaps_cv;
static cvar_t *r_underwater_strips_cv;
static cvar_t *r_underwater_magnitude_cv;
static cvar_t *r_underwater_speed_cv;
static cvar_t *r_underwater_spread_cv;
static cvar_t *r_skipUnderWaterFX_cv;

/* Legacy cvars kept non-archived/bridged so old configs never silently break
 * or fight `r_liquid_quality` when the user switches quality tiers. */
static cvar_t *r_liquid_cv;
static cvar_t *r_warp_refraction_cv;
static cvar_t *r_warp_refraction_strength_cv;
static cvar_t *r_warp_refraction_scale_cv;
static cvar_t *r_warp_refraction_speed_cv;
static cvar_t *r_warp_refraction_dispersion_cv;
static cvar_t *r_liquid_absorption_cv;
static cvar_t *r_liquid_fresnel_cv;
static cvar_t *r_liquid_foam_cv;
static cvar_t *r_liquid_flow_cv;
static cvar_t *r_liquid_waves_cv;
static cvar_t *r_liquidRipples_cv;
static cvar_t *r_reflectivewater_cv;
static cvar_t *r_reflectivewater_scale_cv;
static cvar_t *r_caustics_cv;
static cvar_t *r_underwater_cv;

static int r_lq_synced_mod = -1;
static int r_leg_refract_mod = 0;
static int r_leg_refract_str_mod = 0;
static int r_leg_refract_scale_mod = 0;
static int r_leg_refract_speed_mod = 0;
static int r_leg_refract_disp_mod = 0;
static int r_leg_liquid_mod = 0;
static int r_leg_reflect_mod = 0;
static int r_leg_caustics_mod = 0;
static int r_leg_underwater_mod = 0;
static int r_leg_ripples_mod = 0;
static int r_leg_waves_mod = 0;
static int r_leg_foam_mod = 0;
static int r_leg_abs_mod = 0;
static int r_leg_fresnel_mod = 0;
static int r_leg_flow_mod = 0;
#endif

typedef struct {
    bool   valid;
    bool   prev_submerged;
    bool   prev_feet_in_liquid;
    vec3_t last_wake_origin;
    float  last_wake_time;
    float  last_entry_time;
} r_liquid_camera_wake_t;

typedef struct {
    enum { LIQ_IMPACT, LIQ_BODY, LIQ_FLOW, LIQ_DIVE } kind;
    vec3_t origin, from;
    float  radius;
    float  strength;
} r_liquid_pending_impulse_t;

#define R_LIQUID_MAX_PENDING_IMPULSES 32

static r_liquid_camera_wake_t     r_cam_wake;
typedef struct {
    r_liquid_ripple_sim_t sim;
    int pool;
    uint32_t last_use;
} r_pool_tile_t;

static r_pool_tile_t r_pool_tiles[R_LIQUID_TILES];
static byte *r_pool_atlas;
static int r_pool_dim;
static uint32_t r_pool_gen, r_pool_clock;
static r_liquid_pending_impulse_t r_pending_impulses[R_LIQUID_MAX_PENDING_IMPULSES];
static int                        r_pending_impulse_count;
static r_liquid_volume_t          r_visible_volumes[R_LIQUID_MAX_VOLUMES];
static int                        r_visible_volume_count;
static r_liquid_volume_t          r_visible_lava_volumes[R_LIQUID_MAX_LAVA_VOLUMES];
static int                        r_visible_lava_count;
static r_liquid_haze_map_t        r_global_lava_haze;
static byte                      *r_procedural_atlas_cache;

static float r_liquids_clamp_finite(float v, float lo, float hi, float fallback)
{
    if (!isfinite(v))
        return fallback;
    return Q_clipf(v, lo, hi);
}

static uint32_t r_liquids_hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static float r_liquids_smoothstep(float e0, float e1, float x)
{
    if (e1 <= e0)
        return x >= e1 ? 1.0f : 0.0f;
    float t = Q_clipf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static r_liquid_config_t          r_cfg_cache;
static uint32_t                   r_cfg_cache_stamp;
static float                      r_cfg_cache_legacy;
static bool                       r_cfg_cache_valid;

static uint32_t r_liquids_all_cvar_stamp(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    uint32_t h = 2166136261u;
    const cvar_t *const cvs[] = {
        r_liquid_quality_cv, r_liquid_lightmaps_cv,
        r_warp_refraction_cv, r_warp_refraction_strength_cv,
        r_warp_refraction_scale_cv, r_warp_refraction_speed_cv,
        r_warp_refraction_dispersion_cv, r_liquid_cv,
        r_reflectivewater_cv, r_caustics_cv,
        r_underwater_cv, r_skipUnderWaterFX_cv,
        r_liquidRipples_cv, r_liquid_waves_cv,
        r_liquid_foam_cv, r_liquid_absorption_cv,
        r_liquid_fresnel_cv, r_liquid_flow_cv,
    };
    for (size_t i = 0; i < q_countof(cvs); ++i) {
        uint32_t m = cvs[i] ? (uint32_t)cvs[i]->modified_count : 0u;
        h ^= m + (uint32_t)(i * 2654435761u);
        h *= 16777619u;
    }
    return h;
#else
    return 0u;
#endif
}

static void r_liquids_sync_legacy_baselines(void)
{
    r_cfg_cache_valid = false;
    r_lq_synced_mod = r_liquid_quality_cv ? r_liquid_quality_cv->modified_count : 0;
    r_leg_refract_mod = r_warp_refraction_cv ? r_warp_refraction_cv->modified_count : 0;
    r_leg_refract_str_mod = r_warp_refraction_strength_cv ? r_warp_refraction_strength_cv->modified_count : 0;
    r_leg_refract_scale_mod = r_warp_refraction_scale_cv ? r_warp_refraction_scale_cv->modified_count : 0;
    r_leg_refract_speed_mod = r_warp_refraction_speed_cv ? r_warp_refraction_speed_cv->modified_count : 0;
    r_leg_refract_disp_mod = r_warp_refraction_dispersion_cv ? r_warp_refraction_dispersion_cv->modified_count : 0;
    r_leg_liquid_mod = r_liquid_cv ? r_liquid_cv->modified_count : 0;
    r_leg_reflect_mod = r_reflectivewater_cv ? r_reflectivewater_cv->modified_count : 0;
    r_leg_caustics_mod = r_caustics_cv ? r_caustics_cv->modified_count : 0;
    r_leg_underwater_mod = r_underwater_cv ? r_underwater_cv->modified_count : 0;
    r_leg_ripples_mod = r_liquidRipples_cv ? r_liquidRipples_cv->modified_count : 0;
    r_leg_waves_mod = r_liquid_waves_cv ? r_liquid_waves_cv->modified_count : 0;
    r_leg_foam_mod = r_liquid_foam_cv ? r_liquid_foam_cv->modified_count : 0;
    r_leg_abs_mod = r_liquid_absorption_cv ? r_liquid_absorption_cv->modified_count : 0;
    r_leg_fresnel_mod = r_liquid_fresnel_cv ? r_liquid_fresnel_cv->modified_count : 0;
    r_leg_flow_mod = r_liquid_flow_cv ? r_liquid_flow_cv->modified_count : 0;
}

static void r_liquids_quality_changed(cvar_t *self)
{
    (void)self;
    r_liquids_sync_legacy_baselines();
    R_Liquids_ResetRippleSim();
}
#endif

void R_Liquids_Init(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_liquid_quality_cv = Cvar_Get("r_liquid_quality", "2", CVAR_ARCHIVE);
    r_liquid_quality_cv->changed = r_liquids_quality_changed;
    r_liquid_lightmaps_cv = Cvar_Get("r_liquid_lightmaps", "1", CVAR_ARCHIVE);

    /* Q2REX underwater strip-wave warp parameters */
    r_underwater_strips_cv = Cvar_Get("r_underwater_strips", "240", CVAR_ARCHIVE);
    r_underwater_magnitude_cv = Cvar_Get("r_underwater_magnitude", "6", CVAR_ARCHIVE);
    r_underwater_speed_cv = Cvar_Get("r_underwater_speed", "80", CVAR_ARCHIVE);
    r_underwater_spread_cv = Cvar_Get("r_underwater_spread", "3", CVAR_ARCHIVE);
    r_skipUnderWaterFX_cv = Cvar_Get("r_skipUnderWaterFX", "0", CVAR_ARCHIVE);

    /* Legacy compatibility cvars (non-archived so fresh configs stay clean) */
    r_liquid_cv = Cvar_Get("r_liquid", "0", 0);
    r_warp_refraction_cv = Cvar_Get("r_warp_refraction", "1", 0);
    r_warp_refraction_strength_cv = Cvar_Get("r_warp_refraction_strength", "1", 0);
    r_warp_refraction_scale_cv = Cvar_Get("r_warp_refraction_scale", "0.055", 0);
    r_warp_refraction_speed_cv = Cvar_Get("r_warp_refraction_speed", "1", 0);
    r_warp_refraction_dispersion_cv = Cvar_Get("r_warp_refraction_dispersion", "0.035", 0);
    r_liquid_absorption_cv = Cvar_Get("r_liquid_absorption", "1", 0);
    r_liquid_fresnel_cv = Cvar_Get("r_liquid_fresnel", "1", 0);
    r_liquid_foam_cv = Cvar_Get("r_liquid_foam", "0.85", 0);
    r_liquid_flow_cv = Cvar_Get("r_liquid_flow", "1", 0);
    r_liquid_waves_cv = Cvar_Get("r_liquid_waves", "1", 0);
    r_liquidRipples_cv = Cvar_Get("r_liquidRipples", "1", 0);
    r_reflectivewater_cv = Cvar_Get("r_reflectivewater", "0", 0);
    r_reflectivewater_scale_cv = Cvar_Get("r_reflectivewater_scale", "0.5", 0);
    r_caustics_cv = Cvar_Get("r_caustics", "0", 0);
    r_underwater_cv = Cvar_Get("r_underwater", "0", 0);

    r_liquids_sync_legacy_baselines();
#endif
    R_Liquids_ResetMap();
}

void R_Liquids_Shutdown(void)
{
    R_Liquids_ClearScene();
    R_Liquids_ResetRippleSim();
    free(r_procedural_atlas_cache);
    r_procedural_atlas_cache = NULL;
    r_pending_impulse_count = 0;
    r_visible_volume_count = 0;
    r_visible_lava_count = 0;
    memset(&r_global_lava_haze, 0, sizeof(r_global_lava_haze));
}

void R_Liquids_ResetMap(void)
{
    R_Liquids_ClearScene();
    memset(&r_cam_wake, 0, sizeof(r_cam_wake));
    r_pending_impulse_count = 0;
    r_visible_volume_count = 0;
    r_visible_lava_count = 0;
    r_global_lava_haze.valid = false;
    r_global_lava_haze.cache_hash = 0;
    R_Liquids_ResetRippleSim();
}

void R_Liquids_BuildQualityConfig(int quality, bool liquid_lightmaps,
                                  r_liquid_config_t *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));
    const int q = Q_clip(quality, R_LIQUID_QUALITY_MIN, R_LIQUID_QUALITY_MAX);
    out->quality = q;
    out->liquid_lightmaps = liquid_lightmaps;
    out->legacy_refraction = 0.1f;
    out->refraction_strength = R_LIQUIDS_DEFAULT_STRENGTH;
    out->refraction_scale = R_LIQUIDS_DEFAULT_SCALE;
    out->refraction_speed = R_LIQUIDS_DEFAULT_SPEED;
    out->refraction_dispersion = (q >= R_LIQUID_QUALITY_MEDIUM) ? R_LIQUIDS_DEFAULT_DISPERSION : 0.0f;
    out->flow_advection = R_LIQUIDS_DEFAULT_FLOW;

    if (q == R_LIQUID_QUALITY_CLASSIC) {
        out->refraction_enabled = false;
        out->refract_mip_levels = 0;
        out->wave_octaves = 0;
        out->enhanced_liquid = false;
        return;
    }

    /* Low (1): depth-validated mip-0 refraction, 2-octave normal-map waves,
     * Beer-Lambert absorption, physical Fresnel + sky/probe IBL, softZ, lava crust/glow. */
    out->refraction_enabled = true;
    out->refract_mip_levels = 1;
    out->wave_octaves = 2;
    out->enhanced_liquid = true;
    out->ibl_enabled = true;
    out->absorption_strength = R_LIQUIDS_DEFAULT_ABSORPTION;
    out->fresnel_strength = R_LIQUIDS_DEFAULT_FRESNEL;

    if (q >= R_LIQUID_QUALITY_MEDIUM) {
        /* Medium (2): 4-octave rotated normals + distance fade, 5-mip blurred refraction,
         * GGX direct specular glints, cellular shoreline foam, dual-phase Vlachos lava +
         * out_bloom + shoreline glow, acid subsurface mud, domain-warped forward caustics,
         * smooth underwater FX. */
        out->refract_mip_levels = R_LIQUID_REFRACT_MIP_LEVELS;
        out->wave_octaves = 4;
        out->ggx_specular = true;
        out->foam_enabled = true;
        out->foam_strength = R_LIQUIDS_DEFAULT_FOAM;
        out->lava_dual_flow = true;
        out->lava_bloom = true;
        out->lava_heat_haze = true;
        out->slime_mud_enabled = true;
        out->forward_caustics = true;
        out->underwater_fx = true;
    }

    if (q >= R_LIQUID_QUALITY_HIGH) {
        /* High (3): Medium + shoreline-pinned 3D vertex waves, 4-cell animated foam
         * with foam normals, hybrid SSR + IBL + planar reflection, 128x128 shallow-water grids. */
        out->waves_3d_enabled = true;
        out->wave_strength = R_LIQUIDS_DEFAULT_WAVES;
        out->foam_4cell_normals = true;
        out->ssr_enabled = true;
        out->planar_reflect = true;
        out->ripples_enabled = true;
        out->ripple_grid_dim = R_LIQUID_RIPPLE_DIM_HIGH;
    }

    if (q >= R_LIQUID_QUALITY_ULTRA) {
        /* Ultra (4): High + 256x256 shallow-water grids with ambient flowing splashes,
         * deferred screen-space underwater caustics (world + bmodels + models),
         * 2-layer parallax acid mud caustics. */
        out->ripple_grid_dim = R_LIQUID_RIPPLE_DIM_ULTRA;
        out->ambient_flow_splashes = true;
        out->slime_mud_2layer = true;
        out->forward_caustics = false;
        out->deferred_caustics = true;
    }
}

int R_Liquids_GetQuality(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_liquid_quality_cv)
        R_Liquids_Init();
    if (r_liquid_quality_cv && r_liquid_quality_cv->modified_count != r_lq_synced_mod)
        r_liquids_sync_legacy_baselines();
    int q = r_liquid_quality_cv
        ? Q_clip(r_liquid_quality_cv->integer, R_LIQUID_QUALITY_MIN, R_LIQUID_QUALITY_MAX)
        : R_LIQUID_QUALITY_DEFAULT;
    /* Bridge explicit legacy `r_liquid 1` while at Classic into Medium */
    if (r_liquid_cv && r_liquid_cv->modified_count != r_leg_liquid_mod) {
        if (r_liquid_cv->integer > 0 && q == R_LIQUID_QUALITY_CLASSIC)
            q = R_LIQUID_QUALITY_MEDIUM;
    }
    return q;
#else
    return R_LIQUID_QUALITY_DEFAULT;
#endif
}

void R_Liquids_GetConfig(float legacy_warp_refraction, r_liquid_config_t *out)
{
    if (!out)
        return;

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_liquid_quality_cv)
        R_Liquids_Init();
    if (r_liquid_quality_cv && r_liquid_quality_cv->modified_count != r_lq_synced_mod)
        r_liquids_sync_legacy_baselines();

    const float clamped_legacy = r_liquids_clamp_finite(legacy_warp_refraction, 0.0f, 2.0f, 0.1f);
    const uint32_t stamp = r_liquids_all_cvar_stamp();
    if (r_cfg_cache_valid && r_cfg_cache_stamp == stamp &&
        r_cfg_cache_legacy == clamped_legacy) {
        *out = r_cfg_cache;
        return;
    }

    const int q = R_Liquids_GetQuality();
    const bool lm = !r_liquid_lightmaps_cv || r_liquid_lightmaps_cv->integer != 0;
    R_Liquids_BuildQualityConfig(q, lm, out);
    out->legacy_refraction = clamped_legacy;

    /* Honor explicit legacy overrides only when modified after r_liquid_quality */
    if (r_warp_refraction_cv && r_warp_refraction_cv->modified_count != r_leg_refract_mod) {
        if (r_warp_refraction_cv->integer == 0)
            out->refraction_enabled = false;
        else if (q == R_LIQUID_QUALITY_CLASSIC)
            out->refraction_enabled = true;
    }
    if (r_warp_refraction_strength_cv &&
        r_warp_refraction_strength_cv->modified_count != r_leg_refract_str_mod) {
        out->refraction_strength = r_liquids_clamp_finite(
            r_warp_refraction_strength_cv->value, 0.0f, 2.0f, R_LIQUIDS_DEFAULT_STRENGTH);
    }
    if (r_warp_refraction_scale_cv &&
        r_warp_refraction_scale_cv->modified_count != r_leg_refract_scale_mod) {
        out->refraction_scale = r_liquids_clamp_finite(
            r_warp_refraction_scale_cv->value, 0.005f, 0.5f, R_LIQUIDS_DEFAULT_SCALE);
    }
    if (r_warp_refraction_speed_cv &&
        r_warp_refraction_speed_cv->modified_count != r_leg_refract_speed_mod) {
        out->refraction_speed = r_liquids_clamp_finite(
            r_warp_refraction_speed_cv->value, 0.0f, 8.0f, R_LIQUIDS_DEFAULT_SPEED);
    }
    if (r_warp_refraction_dispersion_cv &&
        r_warp_refraction_dispersion_cv->modified_count != r_leg_refract_disp_mod) {
        out->refraction_dispersion = r_liquids_clamp_finite(
            r_warp_refraction_dispersion_cv->value, 0.0f, 1.0f, R_LIQUIDS_DEFAULT_DISPERSION);
    }
    if (r_reflectivewater_cv && r_reflectivewater_cv->modified_count != r_leg_reflect_mod)
        out->planar_reflect = r_reflectivewater_cv->integer > 0;
    if (r_caustics_cv && r_caustics_cv->modified_count != r_leg_caustics_mod) {
        if (r_caustics_cv->value <= 0.0f) {
            out->forward_caustics = false;
            out->deferred_caustics = false;
        } else if (!out->deferred_caustics) {
            out->forward_caustics = true;
        }
    }
    if (r_underwater_cv && r_underwater_cv->modified_count != r_leg_underwater_mod)
        out->underwater_fx = r_underwater_cv->integer > 0;
    if (r_liquidRipples_cv && r_liquidRipples_cv->modified_count != r_leg_ripples_mod) {
        out->ripples_enabled = r_liquidRipples_cv->integer > 0;
        if (out->ripples_enabled && out->ripple_grid_dim <= 0)
            out->ripple_grid_dim = R_LIQUID_RIPPLE_DIM_HIGH;
    }
    if (r_liquid_waves_cv && r_liquid_waves_cv->modified_count != r_leg_waves_mod) {
        out->wave_strength = r_liquids_clamp_finite(
            r_liquid_waves_cv->value, 0.0f, 3.0f, R_LIQUIDS_DEFAULT_WAVES);
        out->waves_3d_enabled = out->wave_strength > 0.001f;
    }
    if (r_liquid_foam_cv && r_liquid_foam_cv->modified_count != r_leg_foam_mod) {
        out->foam_strength = r_liquids_clamp_finite(
            r_liquid_foam_cv->value, 0.0f, 2.0f, R_LIQUIDS_DEFAULT_FOAM);
        out->foam_enabled = out->foam_strength > 0.001f;
    }
    if (r_skipUnderWaterFX_cv && r_skipUnderWaterFX_cv->integer)
        out->underwater_fx = false;
    if (r_liquid_absorption_cv && r_liquid_absorption_cv->modified_count != r_leg_abs_mod) {
        out->absorption_strength = r_liquids_clamp_finite(
            r_liquid_absorption_cv->value, 0.0f, 2.0f, R_LIQUIDS_DEFAULT_ABSORPTION);
    }
    if (r_liquid_fresnel_cv && r_liquid_fresnel_cv->modified_count != r_leg_fresnel_mod) {
        out->fresnel_strength = r_liquids_clamp_finite(
            r_liquid_fresnel_cv->value, 0.0f, 2.0f, R_LIQUIDS_DEFAULT_FRESNEL);
    }
    if (r_liquid_flow_cv && r_liquid_flow_cv->modified_count != r_leg_flow_mod) {
        out->flow_advection = r_liquids_clamp_finite(
            r_liquid_flow_cv->value, 0.0f, 2.0f, R_LIQUIDS_DEFAULT_FLOW);
    }
    r_cfg_cache = *out;
    r_cfg_cache_stamp = stamp;
    r_cfg_cache_legacy = clamped_legacy;
    r_cfg_cache_valid = true;
#else
    R_Liquids_BuildQualityConfig(R_LIQUID_QUALITY_DEFAULT, true, out);
    out->legacy_refraction = r_liquids_clamp_finite(legacy_warp_refraction, 0.0f, 2.0f, 0.1f);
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

bool R_Liquids_WantsRefractionMips(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return R_Liquids_ConfigRefractionActive(&cfg) && cfg.refract_mip_levels > 1;
}

bool R_Liquids_Wants3DWaves(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.waves_3d_enabled && cfg.wave_strength > 0.001f;
}

bool R_Liquids_WantsInteractiveRipples(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.ripples_enabled && cfg.ripple_grid_dim > 0;
}

bool R_Liquids_WantsIBL(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.ibl_enabled;
}

bool R_Liquids_WantsSSR(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.ssr_enabled;
}

bool R_Liquids_WantsPlanarReflection(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.planar_reflect;
}

float R_Liquids_GetPlanarReflectionScale(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_liquid_quality_cv)
        R_Liquids_Init();
    const int q = R_Liquids_GetQuality();
    float def = (q >= R_LIQUID_QUALITY_ULTRA) ? 0.75f : 0.5f;
    if (r_reflectivewater_scale_cv && r_reflectivewater_scale_cv->modified_count > 0)
        return r_liquids_clamp_finite(r_reflectivewater_scale_cv->value, 0.25f, 1.0f, def);
    return def;
#else
    return 0.5f;
#endif
}

bool R_Liquids_WantsForwardCaustics(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.forward_caustics;
}

bool R_Liquids_WantsDeferredCaustics(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.deferred_caustics;
}

bool R_Liquids_WantsLavaHeatHaze(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.lava_heat_haze;
}

bool R_Liquids_WantsUnderwaterFX(void)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(0.1f, &cfg);
    return cfg.underwater_fx;
}

uint32_t R_Liquids_RefractionCvarStamp(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_liquid_quality_cv)
        R_Liquids_Init();
    uint32_t stamp = 0u;
    if (r_liquid_quality_cv)
        stamp ^= (uint32_t)r_liquid_quality_cv->modified_count * 2654435761u;
    if (r_warp_refraction_cv)
        stamp ^= (uint32_t)r_warp_refraction_cv->modified_count * 2246822519u;
    if (r_warp_refraction_strength_cv)
        stamp ^= (uint32_t)r_warp_refraction_strength_cv->modified_count * 3266489917u;
    if (r_liquid_cv)
        stamp ^= (uint32_t)r_liquid_cv->modified_count * 668265263u;
    if (r_reflectivewater_cv)
        stamp ^= (uint32_t)r_reflectivewater_cv->modified_count * 374761393u;
    if (r_caustics_cv)
        stamp ^= (uint32_t)r_caustics_cv->modified_count * 1274126177u;
    if (r_underwater_cv)
        stamp ^= (uint32_t)r_underwater_cv->modified_count * 2812528543u;
    return stamp;
#else
    return 0u;
#endif
}

bool R_Liquids_MapSupportsLightmaps(const bsp_t *bsp, int n64_surf_count)
{
    if (!bsp)
        return false;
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
        Q_stristr(texname, "sewer") || Q_stristr(texname, "sewage") ||
        Q_stristr(texname, "nukage") || Q_stristr(texname, "goop")) {
        return R_LIQUID_TYPE_SLIME;
    }

    if (Q_stristr(texname, "blood") || Q_stristr(texname, "gore") ||
        Q_stristr(texname, "ichor") || Q_stristr(texname, "crimson") ||
        Q_stristr(texname, "viscera")) {
        return R_LIQUID_TYPE_BLOOD;
    }

    if (Q_stristr(texname, "tele") || Q_stristr(texname, "slipgate") ||
        Q_stristr(texname, "portal") || Q_stristr(texname, "field")) {
        return R_LIQUID_TYPE_TELEPORTER;
    }

    return R_LIQUID_TYPE_WATER;
}

r_liquid_type_t R_Liquids_ClassifySurface(const bsp_t *bsp, const mface_t *face)
{
    if (!face || !face->texinfo)
        return R_LIQUID_TYPE_WATER;

    if (bsp && bsp->q1_data && bsp->q1_data->texinfo_miptex && bsp->texinfo) {
        ptrdiff_t ti = face->texinfo - bsp->texinfo;
        if (ti >= 0 && ti < bsp->numtexinfo) {
            int mt_idx = bsp->q1_data->texinfo_miptex[ti];
            if (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex) {
                switch (bsp->q1_data->miptex[mt_idx].liquid_type) {
                case Q1_LIQUID_LAVA:
                    return R_LIQUID_TYPE_LAVA;
                case Q1_LIQUID_SLIME:
                    return R_LIQUID_TYPE_SLIME;
                case Q1_LIQUID_TELE:
                    return R_LIQUID_TYPE_TELEPORTER;
                case Q1_LIQUID_WATER:
                default:
                    return R_Liquids_ClassifyTextureName(bsp->q1_data->miptex[mt_idx].name);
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
    case R_LIQUID_TYPE_BLOOD:
        return 3.0f;
    case R_LIQUID_TYPE_TELEPORTER:
        return 4.0f;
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
        Vector4Set(out_bounds, 0.0f, 0.0f, 1.0f, 1.0f);
        return;
    }

    const int vx = Q_clip(view_x, 0, target_width - 1);
    const int vy = Q_clip(view_y, 0, target_height - 1);
    const int vw = Q_clip(view_w > 0 ? view_w : (target_width - vx), 1, target_width - vx);
    const int vh = Q_clip(view_h > 0 ? view_h : (target_height - vy), 1, target_height - vy);

    const int y0 = flip_y ? (target_height - (vy + vh)) : vy;
    const int y1 = flip_y ? (target_height - vy) : (vy + vh);

    const float inv_w = 1.0f / (float)target_width;
    const float inv_h = 1.0f / (float)target_height;

    float min_u = ((float)vx + 0.5f) * inv_w;
    float max_u = ((float)(vx + vw) - 0.5f) * inv_w;
    float min_v = ((float)y0 + 0.5f) * inv_h;
    float max_v = ((float)y1 - 0.5f) * inv_h;

    if (min_u > max_u) {
        float mid = 0.5f * (min_u + max_u);
        min_u = max_u = mid;
    }
    if (min_v > max_v) {
        float mid = 0.5f * (min_v + max_v);
        min_v = max_v = mid;
    }

    out_bounds[0] = Q_clipf(min_u, 0.0f, 1.0f);
    out_bounds[1] = Q_clipf(min_v, 0.0f, 1.0f);
    out_bounds[2] = Q_clipf(max_u, 0.0f, 1.0f);
    out_bounds[3] = Q_clipf(max_v, 0.0f, 1.0f);
}

void R_Liquids_PackUniformsFromConfig(const r_liquid_config_t *cfg,
                                      const refdef_t *fd,
                                      float reflect_x,
                                      int target_width, int target_height,
                                      int view_x, int view_y,
                                      int view_w, int view_h,
                                      bool flip_y,
                                      bool depth_valid,
                                      float z_near,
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
    /* optics.w carries exact quality tier float (0..4) for clean shader dispatch */
    out->optics[3] = (float)Q_clip(cfg->quality, R_LIQUID_QUALITY_MIN, R_LIQUID_QUALITY_MAX);

    const float fov_x = fd ? r_liquids_clamp_finite(fd->fov_x, 1.0f, 179.0f, 90.0f) : 90.0f;
    const float fov_y = fd ? r_liquids_clamp_finite(fd->fov_y, 1.0f, 179.0f, 73.74f) : 73.74f;
    const float tan_x = max(tanf(fov_x * (M_PIf / 360.0f)), 1e-4f);
    const float tan_y = max(tanf(fov_y * (M_PIf / 360.0f)), 1e-4f);

    out->surface[0] = (cfg->enhanced_liquid && cfg->foam_enabled)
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
    const float wave_h = (cfg->enhanced_liquid && cfg->waves_3d_enabled)
        ? R_LIQUIDS_BASE_WAVE_HEIGHT_WORLD *
              r_liquids_clamp_finite(cfg->wave_strength, 0.0f, 3.0f,
                                     R_LIQUIDS_DEFAULT_WAVES)
        : 0.0f;

    const float rsign = reflect_x < 0.0f ? 1.0f : -1.0f;
    out->view_right[0] = rsign * axis[1][0];
    out->view_right[1] = rsign * axis[1][1];
    out->view_right[2] = rsign * axis[1][2];
    out->view_right[3] = wave_h;

    out->view_up[0] = axis[2][0];
    out->view_up[1] = axis[2][1];
    out->view_up[2] = axis[2][2];
    out->view_up[3] = (cfg->refract_mip_levels > 1) ? (float)(cfg->refract_mip_levels - 1) : 0.0f;

    out->aux_params[0] = r_liquids_clamp_finite(z_near, 0.5f, 64.0f, 4.0f);
    out->aux_params[1] = cfg->forward_caustics ? 1.0f : 0.0f;
    out->aux_params[2] = cfg->ssr_enabled ? 1.0f : 0.0f;
    out->aux_params[3] = cfg->ibl_enabled
        ? r_liquids_clamp_finite(cfg->fresnel_strength, 0.0f, 2.0f, R_LIQUIDS_DEFAULT_FRESNEL)
        : 0.0f;

    out->texel_info[0] = (target_width > 0) ? (1.0f / (float)target_width) : (1.0f / 1280.0f);
    out->texel_info[1] = (target_height > 0) ? (1.0f / (float)target_height) : (1.0f / 720.0f);
    out->texel_info[2] = cfg->planar_reflect ? 1.0f : 0.0f;
    out->texel_info[3] = cfg->foam_4cell_normals ? 1.0f : 0.0f;
}

void R_Liquids_PackUniforms(float legacy_warp_refraction,
                            const refdef_t *fd,
                            float reflect_x,
                            int target_width, int target_height,
                            int view_x, int view_y,
                            int view_w, int view_h,
                            bool flip_y,
                            bool depth_valid,
                            float z_near,
                            float z_far,
                            r_liquid_uniforms_t *out)
{
    r_liquid_config_t cfg;
    R_Liquids_GetConfig(legacy_warp_refraction, &cfg);
    R_Liquids_PackUniformsFromConfig(&cfg, fd, reflect_x,
                                     target_width, target_height,
                                     view_x, view_y, view_w, view_h,
                                     flip_y, depth_valid, z_near, z_far, out);
}

/* =========================================================================
 * Renderer-Synthesized Procedural Liquid Texture Atlas (4 x 256x256 RGBA8)
 * ========================================================================= */

static float r_liq_periodic_worley(float u, float v, int cells, uint32_t seed,
                                   float *out_f2_minus_f1)
{
    const float gx = u * (float)cells;
    const float gy = v * (float)cells;
    const int ix = (int)floorf(gx);
    const int iy = (int)floorf(gy);
    const float fx = gx - (float)ix;
    const float fy = gy - (float)iy;

    float d1 = 1e9f;
    float d2 = 1e9f;
    for (int oy = -1; oy <= 1; ++oy) {
        int cy = (iy + oy) % cells;
        if (cy < 0) cy += cells;
        for (int ox = -1; ox <= 1; ++ox) {
            int cx = (ix + ox) % cells;
            if (cx < 0) cx += cells;
            uint32_t h = r_liquids_hash32((uint32_t)(cx * 73856093u ^ cy * 19349663u ^ seed));
            float rx = (float)(h & 0xFFFFu) * (1.0f / 65535.0f);
            float ry = (float)((h >> 16) & 0xFFFFu) * (1.0f / 65535.0f);
            float dx = (float)ox + rx - fx;
            float dy = (float)oy + ry - fy;
            float d = sqrtf(dx * dx + dy * dy);
            if (d < d1) {
                d2 = d1;
                d1 = d;
            } else if (d < d2) {
                d2 = d;
            }
        }
    }
    if (out_f2_minus_f1)
        *out_f2_minus_f1 = max(d2 - d1, 0.0f);
    return d1;
}

static float r_liq_periodic_value_noise(float u, float v, int period, uint32_t seed)
{
    const float gx = u * (float)period;
    const float gy = v * (float)period;
    const int ix0 = ((int)floorf(gx) % period + period) % period;
    const int iy0 = ((int)floorf(gy) % period + period) % period;
    const int ix1 = (ix0 + 1) % period;
    const int iy1 = (iy0 + 1) % period;
    float tx = gx - floorf(gx);
    float ty = gy - floorf(gy);
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);

    const float v00 = (float)(r_liquids_hash32((uint32_t)(ix0 * 374761393u + iy0 * 668265263u + seed)) & 0xFFFFu) / 65535.0f;
    const float v10 = (float)(r_liquids_hash32((uint32_t)(ix1 * 374761393u + iy0 * 668265263u + seed)) & 0xFFFFu) / 65535.0f;
    const float v01 = (float)(r_liquids_hash32((uint32_t)(ix0 * 374761393u + iy1 * 668265263u + seed)) & 0xFFFFu) / 65535.0f;
    const float v11 = (float)(r_liquids_hash32((uint32_t)(ix1 * 374761393u + iy1 * 668265263u + seed)) & 0xFFFFu) / 65535.0f;
    const float a = v00 + (v10 - v00) * tx;
    const float b = v01 + (v11 - v01) * tx;
    return a + (b - a) * ty;
}

static inline byte r_liq_pack_u8(float v)
{
    if (!(v > 0.0f))
        return 0;
    if (v >= 1.0f)
        return 255;
    return (byte)(int)(v * 255.0f + 0.5f);
}

static bool r_liq_build_layer0(byte *out_rgba, int dim)
{
    const size_t plane_px = (size_t)dim * (size_t)dim;
    float *hbuf = (float *)malloc(plane_px * sizeof(float));
    if (!hbuf)
        return false;

    const float inv_dim = 1.0f / (float)dim;
    const float two_pi = 2.0f * M_PIf;

    static const struct { int kx, ky; float amp, phase; } waves[24] = {
        {  1,  2, 0.24f, 0.31f }, { -2,  1, 0.22f, 1.47f }, {  3, -1, 0.18f, 2.83f },
        {  2,  3, 0.16f, 4.12f }, { -3,  2, 0.15f, 0.92f }, {  4,  1, 0.13f, 5.18f },
        { -1,  4, 0.12f, 2.04f }, {  3,  4, 0.11f, 3.66f }, { -4, -3, 0.10f, 1.15f },
        {  5, -2, 0.09f, 4.88f }, { -2,  6, 0.085f, 0.57f }, {  6,  3, 0.075f, 2.91f },
        { -5,  5, 0.070f, 5.44f }, {  7, -3, 0.062f, 1.72f }, { -3, -7, 0.058f, 3.38f },
        {  8,  4, 0.052f, 0.19f }, { -7,  6, 0.048f, 4.52f }, {  9, -5, 0.044f, 2.27f },
        { -6, -9, 0.040f, 5.79f }, { 11,  4, 0.036f, 1.03f }, { -9, 10, 0.032f, 3.95f },
        { 13, -7, 0.028f, 0.64f }, { -12, -9, 0.025f, 4.71f }, { 15, 11, 0.022f, 2.13f },
    };

    /* Precompute 1D X trig tables: sin(A+B) = sinA*cosB + cosA*sinB (24*dim vs 24*dim^2 trig calls) */
    float *sin_x = (float *)malloc((size_t)24 * (size_t)dim * sizeof(float));
    float *cos_x = (float *)malloc((size_t)24 * (size_t)dim * sizeof(float));
    if (sin_x && cos_x) {
        for (int w = 0; w < 24; ++w) {
            const float fkx = (float)waves[w].kx;
            for (int x = 0; x < dim; ++x) {
                const float a = ((float)x * inv_dim * two_pi) * fkx;
                sin_x[(size_t)w * (size_t)dim + (size_t)x] = sinf(a);
                cos_x[(size_t)w * (size_t)dim + (size_t)x] = cosf(a);
            }
        }
    }

    float hmin = 1e9f, hmax = -1e9f;
    for (int y = 0; y < dim; ++y) {
        const float ty = (float)y * inv_dim * two_pi;
        float sin_y[24], cos_y[24];
        if (sin_x && cos_x) {
            for (int w = 0; w < 24; ++w) {
                const float b = ty * (float)waves[w].ky + waves[w].phase;
                sin_y[w] = sinf(b) * waves[w].amp;
                cos_y[w] = cosf(b) * waves[w].amp;
            }
        }
        for (int x = 0; x < dim; ++x) {
            float h = 0.0f;
            if (sin_x && cos_x) {
                for (int w = 0; w < 24; ++w) {
                    const size_t idx = (size_t)w * (size_t)dim + (size_t)x;
                    h += sin_x[idx] * cos_y[w] + cos_x[idx] * sin_y[w];
                }
            } else {
                const float tx = (float)x * inv_dim * two_pi;
                for (int w = 0; w < 24; ++w) {
                    h += waves[w].amp * sinf(tx * (float)waves[w].kx +
                                             ty * (float)waves[w].ky + waves[w].phase);
                }
            }
            h += 0.035f * (r_liq_periodic_value_noise((float)x * inv_dim, (float)y * inv_dim, 24, 101u) - 0.5f);
            h += 0.018f * (r_liq_periodic_value_noise((float)x * inv_dim, (float)y * inv_dim, 48, 202u) - 0.5f);
            hbuf[y * dim + x] = h;
            if (h < hmin) hmin = h;
            if (h > hmax) hmax = h;
        }
    }
    free(sin_x);
    free(cos_x);

    const float hinv = 1.0f / max(hmax - hmin, 1e-4f);
    byte *dst = out_rgba + (size_t)R_LIQUID_ATLAS_WAVE_NORMAL * plane_px * 4u;
    const float n_gain = 1.85f * ((float)dim / 256.0f);
    for (int y = 0; y < dim; ++y) {
        const int ym = (y + dim - 1) % dim;
        const int yp = (y + 1) % dim;
        for (int x = 0; x < dim; ++x) {
            const int xm = (x + dim - 1) % dim;
            const int xp = (x + 1) % dim;
            const float dx = (hbuf[y * dim + xp] - hbuf[y * dim + xm]) * n_gain;
            const float dy = (hbuf[yp * dim + x] - hbuf[ym * dim + x]) * n_gain;
            vec3_t n = { -dx, -dy, 1.0f };
            VectorNormalize(n);
            byte *px = dst + (size_t)(y * dim + x) * 4u;
            px[0] = r_liq_pack_u8(n[0] * 0.5f + 0.5f);
            px[1] = r_liq_pack_u8(n[1] * 0.5f + 0.5f);
            px[2] = r_liq_pack_u8(n[2] * 0.5f + 0.5f);
            px[3] = r_liq_pack_u8((hbuf[y * dim + x] - hmin) * hinv);
        }
    }
    free(hbuf);
    return true;
}

static bool r_liq_build_layer1(byte *out_rgba, int dim)
{
    const size_t plane_px = (size_t)dim * (size_t)dim;
    float *hbuf = (float *)malloc(plane_px * sizeof(float));
    float *aux  = (float *)malloc(plane_px * sizeof(float));
    if (!hbuf || !aux) {
        free(hbuf);
        free(aux);
        return false;
    }

    const float inv_dim = 1.0f / (float)dim;
    for (int y = 0; y < dim; ++y) {
        const float v = (float)y * inv_dim;
        for (int x = 0; x < dim; ++x) {
            const float u = (float)x * inv_dim;
            float e1 = 0.0f, e2 = 0.0f;
            r_liq_periodic_worley(u, v, 10, 0x13579BDFu, &e1);
            r_liq_periodic_worley(u + 0.17f, v + 0.31f, 22, 0x2468ACE0u, &e2);
            const float n_lo = r_liq_periodic_value_noise(u, v, 8, 701u);
            const float n_hi = r_liq_periodic_value_noise(u, v, 20, 709u);
            const float patch = n_lo * 0.65f + n_hi * 0.35f;

            const float web1 = powf(1.0f - r_liquids_smoothstep(0.01f, 0.24f, e1), 1.45f);
            const float web2 = powf(1.0f - r_liquids_smoothstep(0.01f, 0.28f, e2), 1.35f);
            const float foam_web = Q_clipf((web1 * 0.72f + web2 * 0.45f) * (0.45f + 0.75f * patch), 0.0f, 1.0f);
            const float soft_froth = Q_clipf(patch * (0.55f + 0.45f * web2), 0.0f, 1.0f);
            hbuf[y * dim + x] = foam_web;
            aux[y * dim + x] = soft_froth;
        }
    }
    byte *dst = out_rgba + (size_t)R_LIQUID_ATLAS_FOAM * plane_px * 4u;
    for (int y = 0; y < dim; ++y) {
        const int ym = (y + dim - 1) % dim;
        const int yp = (y + 1) % dim;
        for (int x = 0; x < dim; ++x) {
            const int xm = (x + dim - 1) % dim;
            const int xp = (x + 1) % dim;
            const float dx = (hbuf[y * dim + xp] - hbuf[y * dim + xm]) * 2.2f;
            const float dy = (hbuf[yp * dim + x] - hbuf[ym * dim + x]) * 2.2f;
            vec3_t n = { -dx, -dy, 1.0f };
            VectorNormalize(n);
            byte *px = dst + (size_t)(y * dim + x) * 4u;
            px[0] = r_liq_pack_u8(hbuf[y * dim + x]);
            px[1] = r_liq_pack_u8(aux[y * dim + x]);
            px[2] = r_liq_pack_u8(n[0] * 0.5f + 0.5f);
            px[3] = r_liq_pack_u8(n[1] * 0.5f + 0.5f);
        }
    }
    free(hbuf);
    free(aux);
    return true;
}

static bool r_liq_build_layer2(byte *out_rgba, int dim)
{
    const size_t plane_px = (size_t)dim * (size_t)dim;
    float *aux  = (float *)calloc(plane_px, sizeof(float));
    float *aux2 = (float *)malloc(plane_px * sizeof(float));
    if (!aux || !aux2) {
        free(aux);
        free(aux2);
        return false;
    }

    const float inv_dim = 1.0f / (float)dim;
    const float two_pi = 2.0f * M_PIf;

    static const struct { int kx, ky; float amp, phase; } cw[14] = {
        {  2,  1, 0.28f, 0.4f }, { -1,  3, 0.24f, 1.9f }, {  3, -2, 0.21f, 3.2f },
        {  2,  3, 0.18f, 5.1f }, { -4,  1, 0.16f, 0.8f }, {  1, -4, 0.15f, 2.5f },
        {  4,  3, 0.13f, 4.4f }, { -3, -4, 0.12f, 1.3f }, {  5, -2, 0.10f, 3.7f },
        { -2,  5, 0.095f, 5.6f }, {  6,  2, 0.08f, 2.1f }, { -5,  4, 0.075f, 0.2f },
        {  4, -6, 0.065f, 4.9f }, { -6, -3, 0.06f, 3.0f },
    };
    const float refract_throw = 7.5f * ((float)dim / 256.0f);
    const int ss = 2;
    const int ss_dim = dim * ss;
    const float inv_ss_dim = 1.0f / (float)ss_dim;
    const float photon_w = 1.0f / (float)(ss * ss);

    /* Precompute 1D X trig tables: cos(A+B) = cosA*cosB - sinA*sinB (eliminates 3.67M cosf calls) */
    float *cos_x = (float *)malloc((size_t)14 * (size_t)ss_dim * sizeof(float));
    float *sin_x = (float *)malloc((size_t)14 * (size_t)ss_dim * sizeof(float));
    if (cos_x && sin_x) {
        for (int w = 0; w < 14; ++w) {
            const float fkx = (float)cw[w].kx;
            for (int sx = 0; sx < ss_dim; ++sx) {
                const float a = (((float)sx + 0.5f) * inv_ss_dim * two_pi) * fkx;
                cos_x[(size_t)w * (size_t)ss_dim + (size_t)sx] = cosf(a);
                sin_x[(size_t)w * (size_t)ss_dim + (size_t)sx] = sinf(a);
            }
        }
    }

    for (int sy = 0; sy < ss_dim; ++sy) {
        const float v = ((float)sy + 0.5f) * inv_ss_dim;
        const float ty = v * two_pi;
        float cy_c[14], cy_s[14];
        if (cos_x && sin_x) {
            for (int w = 0; w < 14; ++w) {
                const float b = ty * (float)cw[w].ky + cw[w].phase;
                cy_c[w] = cosf(b) * cw[w].amp;
                cy_s[w] = sinf(b) * cw[w].amp;
            }
        }
        for (int sx = 0; sx < ss_dim; ++sx) {
            const float u = ((float)sx + 0.5f) * inv_ss_dim;
            float gx = 0.0f, gy = 0.0f;
            if (cos_x && sin_x) {
                for (int w = 0; w < 14; ++w) {
                    const size_t idx = (size_t)w * (size_t)ss_dim + (size_t)sx;
                    const float c = cos_x[idx] * cy_c[w] - sin_x[idx] * cy_s[w];
                    gx += c * (float)cw[w].kx;
                    gy += c * (float)cw[w].ky;
                }
            } else {
                const float tx = u * two_pi;
                for (int w = 0; w < 14; ++w) {
                    const float c = cosf(tx * (float)cw[w].kx + ty * (float)cw[w].ky + cw[w].phase) * cw[w].amp;
                    gx += c * (float)cw[w].kx;
                    gy += c * (float)cw[w].ky;
                }
            }
            float px = fmodf(u * (float)dim + gx * refract_throw, (float)dim);
            float py = fmodf(v * (float)dim + gy * refract_throw, (float)dim);
            if (px < 0.0f) px += (float)dim;
            if (py < 0.0f) py += (float)dim;
            const int x0 = (int)floorf(px) % dim;
            const int y0 = (int)floorf(py) % dim;
            const int x1 = (x0 + 1) % dim;
            const int y1 = (y0 + 1) % dim;
            const float fx = px - floorf(px);
            const float fy = py - floorf(py);
            aux[y0 * dim + x0] += photon_w * (1.0f - fx) * (1.0f - fy);
            aux[y0 * dim + x1] += photon_w * fx * (1.0f - fy);
            aux[y1 * dim + x0] += photon_w * (1.0f - fx) * fy;
            aux[y1 * dim + x1] += photon_w * fx * fy;
        }
    }
    free(cos_x);
    free(sin_x);

    for (int y = 0; y < dim; ++y) {
        const int ym = (y + dim - 1) % dim;
        const int yp = (y + 1) % dim;
        for (int x = 0; x < dim; ++x) {
            const int xm = (x + dim - 1) % dim;
            const int xp = (x + 1) % dim;
            float s = aux[ym * dim + xm] + 2.0f * aux[ym * dim + x] + aux[ym * dim + xp]
                    + 2.0f * aux[y * dim + xm] + 4.0f * aux[y * dim + x] + 2.0f * aux[y * dim + xp]
                    + aux[yp * dim + xm] + 2.0f * aux[yp * dim + x] + aux[yp * dim + xp];
            aux2[y * dim + x] = s * (1.0f / 16.0f);
        }
    }
    byte *dst = out_rgba + (size_t)R_LIQUID_ATLAS_CAUSTIC * plane_px * 4u;
    for (int y = 0; y < dim; ++y) {
        const float ty = (float)y * inv_dim * two_pi;
        for (int x = 0; x < dim; ++x) {
            const float tx = (float)x * inv_dim * two_pi;
            const float raw_c = aux[y * dim + x];
            const float halo_c = aux2[y * dim + x];
            const float sharp = Q_clipf(powf(Q_clipf((raw_c - 0.55f) * 0.42f, 0.0f, 1.0f), 1.25f), 0.0f, 1.0f);
            const float soft  = Q_clipf((halo_c - 0.50f) * 0.55f, 0.0f, 1.0f);
            const float wx = 0.5f + 0.5f * (0.6f * sinf(tx * 2.0f + ty * 3.0f) + 0.4f * cosf(tx * 4.0f - ty * 2.0f));
            const float wy = 0.5f + 0.5f * (0.6f * cosf(tx * 3.0f - ty * 2.0f) + 0.4f * sinf(-tx * 2.0f + ty * 4.0f));
            byte *px = dst + (size_t)(y * dim + x) * 4u;
            px[0] = r_liq_pack_u8(sharp);
            px[1] = r_liq_pack_u8(soft);
            px[2] = r_liq_pack_u8(wx);
            px[3] = r_liq_pack_u8(wy);
        }
    }
    free(aux);
    free(aux2);
    return true;
}

static bool r_liq_build_layer3(byte *out_rgba, int dim)
{
    const size_t plane_px = (size_t)dim * (size_t)dim;
    float *hbuf = (float *)malloc(plane_px * sizeof(float));
    float *aux  = (float *)malloc(plane_px * sizeof(float));
    float *aux2 = (float *)malloc(plane_px * sizeof(float));
    if (!hbuf || !aux || !aux2) {
        free(hbuf);
        free(aux);
        free(aux2);
        return false;
    }

    const float inv_dim = 1.0f / (float)dim;
    for (int y = 0; y < dim; ++y) {
        const float v = (float)y * inv_dim;
        for (int x = 0; x < dim; ++x) {
            const float u = (float)x * inv_dim;
            float edge_big = 0.0f, edge_sub = 0.0f;
            r_liq_periodic_worley(u, v, 7, 0xCAFEBABEu, &edge_big);
            r_liq_periodic_worley(u + 0.23f, v + 0.41f, 16, 0xDEADBEEFu, &edge_sub);

            const float rock1 = r_liq_periodic_value_noise(u, v, 12, 911u);
            const float rock2 = r_liq_periodic_value_noise(u, v, 28, 919u);
            const float rock3 = r_liq_periodic_value_noise(u, v, 56, 929u);
            const float rock_fbm = rock1 * 0.52f + rock2 * 0.32f + rock3 * 0.16f;

            const float plate_big = r_liquids_smoothstep(0.045f, 0.21f, edge_big + (rock1 - 0.5f) * 0.07f);
            const float plate_sub = r_liquids_smoothstep(0.025f, 0.14f, edge_sub);
            const float crust_mask = Q_clipf(plate_big * (0.68f + 0.32f * plate_sub), 0.0f, 1.0f);
            const float crust_h = crust_mask * (0.45f + 0.55f * rock_fbm);
            const float heat_noise = Q_clipf(
                0.50f * r_liq_periodic_value_noise(u, v, 6, 941u) +
                0.32f * r_liq_periodic_value_noise(u, v, 14, 947u) +
                0.18f * (1.0f - plate_sub), 0.0f, 1.0f);

            hbuf[y * dim + x] = crust_h;
            aux[y * dim + x]  = crust_mask;
            aux2[y * dim + x] = heat_noise;
        }
    }
    byte *dst = out_rgba + (size_t)R_LIQUID_ATLAS_LAVA_CRUST * plane_px * 4u;
    const float n_gain = 3.2f * ((float)dim / 256.0f);
    for (int y = 0; y < dim; ++y) {
        const int ym = (y + dim - 1) % dim;
        const int yp = (y + 1) % dim;
        for (int x = 0; x < dim; ++x) {
            const int xm = (x + dim - 1) % dim;
            const int xp = (x + 1) % dim;
            const float dx = (hbuf[y * dim + xp] - hbuf[y * dim + xm]) * n_gain;
            const float dy = (hbuf[yp * dim + x] - hbuf[ym * dim + x]) * n_gain;
            vec3_t n = { -dx, -dy, 1.0f };
            VectorNormalize(n);
            byte *px = dst + (size_t)(y * dim + x) * 4u;
            px[0] = r_liq_pack_u8(n[0] * 0.5f + 0.5f);
            px[1] = r_liq_pack_u8(n[1] * 0.5f + 0.5f);
            px[2] = r_liq_pack_u8(aux[y * dim + x]);
            px[3] = r_liq_pack_u8(aux2[y * dim + x]);
        }
    }
    free(hbuf);
    free(aux);
    free(aux2);
    return true;
}

static bool (*const r_liq_atlas_builders[])(byte *, int) = {
    r_liq_build_layer0, r_liq_build_layer1, r_liq_build_layer2, r_liq_build_layer3
};
_Static_assert(q_countof(r_liq_atlas_builders) == R_LIQUID_ATLAS_LAYERS, "Missing liquid atlas layer");

#ifndef FNTECH2_JOBS_TEST_ONLY
typedef struct {
    byte *out_rgba;
    int   dim;
    bool  completed[R_LIQUID_ATLAS_LAYERS];
} r_liq_atlas_job_t;

static void r_liq_atlas_layer_job(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    r_liq_atlas_job_t *j = user;
    (void)ctx;
    for (uint32_t layer = begin; layer < end; ++layer)
        j->completed[layer] = r_liq_atlas_builders[layer](j->out_rgba, j->dim);
}
#endif

bool R_Liquids_BuildProceduralAtlas(byte *out_rgba, int dim, int layers)
{
    if (!out_rgba || dim < 16 || dim > 512 || layers < R_LIQUID_ATLAS_LAYERS)
        return false;

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (Jobs_IsThreaded() && dim >= 64) {
        r_liq_atlas_job_t job = { .out_rgba = out_rgba, .dim = dim };
        Jobs_ParallelFor("liquid_atlas", R_LIQUID_ATLAS_LAYERS, 1u, JOB_PRIORITY_HIGH,
                         r_liq_atlas_layer_job, &job, NULL);
        for (int i = 0; i < R_LIQUID_ATLAS_LAYERS; ++i)
            if (!job.completed[i])
                return false;
        return true;
    }
#endif
    for (int i = 0; i < R_LIQUID_ATLAS_LAYERS; ++i)
        if (!r_liq_atlas_builders[i](out_rgba, dim))
            return false;
    return true;
}

const byte *R_Liquids_GetProceduralAtlasRgba(int *out_dim, int *out_layers)
{
    if (!r_procedural_atlas_cache) {
        const size_t bytes = (size_t)R_LIQUID_ATLAS_DIM * R_LIQUID_ATLAS_DIM *
                             R_LIQUID_ATLAS_LAYERS * 4u;
        byte *buf = malloc(bytes);
        if (buf) {
            if (R_Liquids_BuildProceduralAtlas(buf, R_LIQUID_ATLAS_DIM, R_LIQUID_ATLAS_LAYERS)) {
                r_procedural_atlas_cache = buf;
            } else {
                free(buf);
            }
        }
    }
    if (out_dim)
        *out_dim = r_procedural_atlas_cache ? R_LIQUID_ATLAS_DIM : 0;
    if (out_layers)
        *out_layers = r_procedural_atlas_cache ? R_LIQUID_ATLAS_LAYERS : 0;
    return r_procedural_atlas_cache;
}

/* =========================================================================
 * Shallow-water tile lifecycle, publication and scene inputs
 * ========================================================================= */

static void r_liq_ripple_pack_rgba(r_liquid_ripple_sim_t *sim)
{
    if (!sim || !sim->rgba_out || !sim->h_curr || !sim->motion || sim->dim < 4)
        return;

    const int n = sim->dim;
    const float border_fade = max((float)n * 0.06f, 3.0f);
    float edge_w[R_LIQUID_RIPPLE_MAX_DIM];
    for (int i = 0; i < n; ++i) {
        const float e = min((float)i, (float)(n - 1 - i));
        edge_w[i] = r_liquids_smoothstep(0.0f, border_fade, e);
    }
    const float inv_cell_gain = 0.85f / sim->cell_size;
    const uint8_t *obs = sim->obstacle;
    const float *hc = sim->h_curr;
    const r_liquid_motion_t *mot = sim->motion;

    for (int y = 0; y < n; ++y) {
        const float wy = edge_w[y];
        const int row_base = y * n;
        const int ym_base = max(y - 1, 0) * n;
        const int yp_base = min(y + 1, n - 1) * n;
        byte *row_px = sim->rgba_out + (size_t)row_base * 4u;
        for (int x = 0; x < n; ++x) {
            const int idx = row_base + x;
            byte *px = row_px + (size_t)x * 4u;
            if (obs[idx]) {
                px[0] = 128;
                px[1] = 128;
                px[2] = 128;
                px[3] = 0;
                continue;
            }
            const float w = wy * edge_w[x];
            const int xm = max(x - 1, 0);
            const int xp = min(x + 1, n - 1);
            const float h = hc[idx] * (w * (1.0f / 3.0f));
            // A reflecting bank has zero normal slope on the dry side.
            const float gain = inv_cell_gain * w;
            const float dx = (!obs[row_base + xp] && !obs[row_base + xm])
                ? (hc[row_base + xp] - hc[row_base + xm]) * gain : 0.0f;
            const float dy = (!obs[yp_base + x] && !obs[ym_base + x])
                ? (hc[yp_base + x] - hc[ym_base + x]) * gain : 0.0f;
            const float nx = Q_clipf(-dx, -1.0f, 1.0f);
            const float ny = Q_clipf(-dy, -1.0f, 1.0f);
            px[0] = r_liq_pack_u8(nx * 0.5f + 0.5f);
            px[1] = r_liq_pack_u8(ny * 0.5f + 0.5f);
            px[2] = r_liq_pack_u8(Q_clipf(h, -1.0f, 1.0f) * 0.5f + 0.5f);
            px[3] = r_liq_pack_u8(mot[idx].foam * w);
        }
    }
}

static void r_liq_ripple_probe_obstacles_rect(r_liquid_ripple_sim_t *sim,
                                              const bsp_t *bsp,
                                              int x0, int y0, int x1, int y1)
{
    if (!sim || !sim->obstacle)
        return;
    const int n = sim->dim;
    x0 = Q_clip(x0, 0, n);
    x1 = Q_clip(x1, 0, n);
    y0 = Q_clip(y0, 0, n);
    y1 = Q_clip(y1, 0, n);

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (bsp && bsp->nodes && isfinite(sim->water_z)) {
        const float min_wx = (float)sim->origin_ix * sim->cell_size;
        const float min_wy = (float)sim->origin_iy * sim->cell_size;
        for (int y = y0; y < y1; ++y) {
            const float wy = min_wy + ((float)y + 0.5f) * sim->cell_size;
            for (int x = x0; x < x1; ++x) {
                const float wx = min_wx + ((float)x + 0.5f) * sim->cell_size;
                vec3_t p_lo = { wx, wy, sim->water_z - 4.0f };
                vec3_t p_hi = { wx, wy, sim->water_z + 4.0f };
                const mleaf_t *l0 = BSP_PointLeaf(bsp->nodes, p_lo);
                const mleaf_t *l1 = BSP_PointLeaf(bsp->nodes, p_hi);
                const bool solid = (l0 && (l0->contents[0] & CONTENTS_SOLID)) ||
                                   (l1 && (l1->contents[0] & CONTENTS_SOLID));
                sim->obstacle[y * n + x] = solid ? 1u : 0u;
            }
        }
        return;
    }
#else
    (void)bsp;
#endif
    for (int y = y0; y < y1; ++y) {
        memset(sim->obstacle + (size_t)y * (size_t)n + (size_t)x0, 0, (size_t)(x1 - x0));
    }
}

bool R_Liquids_RippleSim_Init(r_liquid_ripple_sim_t *sim, int dim, float world_size)
{
    if (!sim || dim < 16 || dim > R_LIQUID_RIPPLE_MAX_DIM ||
        !isfinite(world_size) || world_size < 32.0f)
        return false;

    R_Liquids_RippleSim_Shutdown(sim);
    const size_t cells = (size_t)dim * (size_t)dim;
    sim->h_curr   = calloc(cells, sizeof(float));
    sim->motion   = calloc(cells, sizeof(*sim->motion));
    sim->next     = calloc(cells, sizeof(*sim->next));
    sim->flow_scale = 1.0f;
    sim->obstacle = calloc(cells, sizeof(uint8_t));
    sim->rgba_out = malloc(cells * 4u);
    if (!sim->h_curr || !sim->motion || !sim->next || !sim->obstacle || !sim->rgba_out) {
        R_Liquids_RippleSim_Shutdown(sim);
        return false;
    }

    sim->dim = dim;
    sim->world_size = world_size;
    sim->cell_size = world_size / (float)dim;
    sim->generation = 1u;
    sim->initialized = false;
    r_liq_ripple_pack_rgba(sim);
    return true;
}

void R_Liquids_RippleSim_Shutdown(r_liquid_ripple_sim_t *sim)
{
    if (!sim)
        return;
    free(sim->h_curr);
    free(sim->motion);
    free(sim->next);
    free(sim->drive);
    free(sim->columns);
    free(sim->volume);
    free(sim->obstacle);
    free(sim->rgba_out);
    memset(sim, 0, sizeof(*sim));
}

void R_Liquids_RippleSim_Reset(r_liquid_ripple_sim_t *sim)
{
    if (!sim || sim->dim <= 0)
        return;
    const size_t cells = (size_t)sim->dim * (size_t)sim->dim;
    if (sim->h_curr)   memset(sim->h_curr, 0, cells * sizeof(float));
    if (sim->motion)   memset(sim->motion, 0, cells * sizeof(*sim->motion));
    if (sim->next)     memset(sim->next, 0, cells * sizeof(*sim->next));
    free(sim->drive);
    sim->drive = NULL;
    free(sim->columns);
    free(sim->volume);
    sim->columns = NULL;
    sim->volume = NULL;
    sim->tick = 0;
    sim->flow_scale = 1.0f;
    if (sim->obstacle) memset(sim->obstacle, 0, cells * sizeof(uint8_t));
    sim->initialized = false;
    sim->active = false;
    sim->dirty = false;
    sim->accum_dt = 0.0f;
    sim->generation++;
    if (!sim->generation)
        sim->generation = 1u;
    r_liq_ripple_pack_rgba(sim);
}

void R_Liquids_RippleSim_SetObstacle(r_liquid_ripple_sim_t *sim, int x, int y, bool solid)
{
    if (!sim || !sim->obstacle || x < 0 || x >= sim->dim || y < 0 || y >= sim->dim)
        return;
    const int idx = y * sim->dim + x;
    sim->obstacle[idx] = solid ? 1u : 0u;
    if (solid) {
        sim->dirty |= sim->active;
        sim->h_curr[idx] = 0.0f;
        sim->motion[idx] = (r_liquid_motion_t){0};
        if (x > 0) sim->motion[idx - 1].u = 0.0f;
        if (y > 0) sim->motion[idx - sim->dim].v = 0.0f;
        if (sim->drive) sim->drive[idx] = (r_liquid_drive_t){0};
    }
}

void R_Liquids_RippleSim_Inject(r_liquid_ripple_sim_t *sim, const vec3_t world_pos,
                                float radius, float strength)
{
    if (!sim || !sim->h_curr || !world_pos || sim->dim <= 0 ||
        !isfinite(radius) || !isfinite(strength) || radius <= 0.0f || strength == 0.0f)
        return;

    const float min_wx = (float)sim->origin_ix * sim->cell_size;
    const float min_wy = (float)sim->origin_iy * sim->cell_size;
    const float gx = (world_pos[0] - min_wx) / sim->cell_size;
    const float gy = (world_pos[1] - min_wy) / sim->cell_size;
    const float rad_cells = Q_clipf(radius / max(sim->cell_size, 0.5f), 1.5f, (float)sim->dim * 0.12f);
    if (!isfinite(gx) || !isfinite(gy) || gx < -rad_cells || gy < -rad_cells ||
        gx > sim->dim + rad_cells || gy > sim->dim + rad_cells)
        return;
    const int r_i = (int)ceilf(rad_cells);
    const int cx = (int)floorf(gx);
    const int cy = (int)floorf(gy);

    const float amp = Q_clipf(strength * 1.48f, -2.1f, 2.1f);
    const int y0 = max(cy - r_i, 1);
    const int y1 = min(cy + r_i, sim->dim - 2);
    const int x0 = max(cx - r_i, 1);
    const int x1 = min(cx + r_i, sim->dim - 2);
    const float inv_r2 = 1.0f / max(rad_cells * rad_cells, 1.0f);

    for (int y = y0; y <= y1; ++y) {
        const float dy = ((float)y + 0.5f) - gy;
        for (int x = x0; x <= x1; ++x) {
            const int idx = y * sim->dim + x;
            if (sim->obstacle && sim->obstacle[idx])
                continue;
            const float dx = ((float)x + 0.5f) - gx;
            const float d2 = (dx * dx + dy * dy) * inv_r2;
            if (d2 >= 1.0f)
                continue;
            // Move water from the centre to a compensating rim. The
            // pressure gradient launches the wave on the next fixed tick.
            float w = (1.0f - d2) * (1.0f - d2) * (1.0f - 4.0f * d2);
            sim->h_curr[idx] = Q_clipf(sim->h_curr[idx] - amp * w, -2.4f, 2.4f);
            float froth = fabsf(amp) * (1.0f - d2) * d2 * .92f;
            sim->motion[idx].foam = min(1.0f, sim->motion[idx].foam + froth);
            sim->active = sim->dirty = true;
        }
    }
}

static void r_liq_ripple_scroll(r_liquid_ripple_sim_t *sim, const bsp_t *bsp,
                                int new_ix, int new_iy, float water_z)
{
    const int n = sim->dim;
    const int dx = new_ix - sim->origin_ix;
    const int dy = new_iy - sim->origin_iy;
    const bool z_changed = fabsf(water_z - sim->water_z) > 12.0f;

    if (dx || dy || z_changed) {
        free(sim->columns);
        free(sim->volume);
        sim->columns = NULL;
        sim->volume = NULL;
    }
    if (!sim->initialized || z_changed || abs(dx) >= n || abs(dy) >= n) {
        sim->dirty |= sim->active;
        sim->active = false;
        sim->accum_dt = 0.0;
        sim->origin_ix = new_ix;
        sim->origin_iy = new_iy;
        sim->water_z = water_z;
        sim->initialized = true;
        memset(sim->h_curr, 0, (size_t)n * (size_t)n * sizeof(float));
        memset(sim->motion, 0, (size_t)n * n * sizeof(*sim->motion));
        memset(sim->next, 0, (size_t)n * n * sizeof(*sim->next));
        free(sim->drive);
        sim->drive = NULL;
        sim->tick = 0;
        r_liq_ripple_probe_obstacles_rect(sim, bsp, 0, 0, n, n);
        return;
    }

    if (dx == 0 && dy == 0)
        return;
    sim->dirty |= sim->active;

    /* Shift all persistent fields by integer (-dx, -dy). */
    const int y_start = (dy >= 0) ? 0 : (n - 1);
    const int y_end   = (dy >= 0) ? n : -1;
    const int y_step  = (dy >= 0) ? 1 : -1;
    const int x_start = (dx >= 0) ? 0 : (n - 1);
    const int x_end   = (dx >= 0) ? n : -1;
    const int x_step  = (dx >= 0) ? 1 : -1;

    for (int y = y_start; y != y_end; y += y_step) {
        const int sy = y + dy;
        for (int x = x_start; x != x_end; x += x_step) {
            const int sx = x + dx;
            const int dst = y * n + x;
            if (x > 0 && y > 0 && x < n-1 && y < n-1 &&
                sx > 0 && sx < n-1 && sy > 0 && sy < n-1) {
                const int src = sy * n + sx;
                sim->h_curr[dst]   = sim->h_curr[src];
                sim->motion[dst] = sim->motion[src];
                if (sim->drive) sim->drive[dst] = sim->drive[src];
                sim->obstacle[dst] = sim->obstacle[src];
            } else {
                sim->h_curr[dst]   = 0.0f;
                sim->motion[dst] = (r_liquid_motion_t){0};
                if (sim->drive) sim->drive[dst] = (r_liquid_drive_t){0};
                sim->obstacle[dst] = 0u;
            }
        }
    }

    sim->origin_ix = new_ix;
    sim->origin_iy = new_iy;
    sim->water_z = water_z;

    if (dx > 0)
        r_liq_ripple_probe_obstacles_rect(sim, bsp, n - dx, 0, n, n);
    else if (dx < 0)
        r_liq_ripple_probe_obstacles_rect(sim, bsp, 0, 0, -dx, n);
    if (dy > 0)
        r_liq_ripple_probe_obstacles_rect(sim, bsp, 0, n - dy, n, n);
    else if (dy < 0)
        r_liq_ripple_probe_obstacles_rect(sim, bsp, 0, 0, n, -dy);
}

static const double ripple_tick = 1.0 / 60.0;

static bool r_liq_ripple_center(r_liquid_ripple_sim_t *sim, const bsp_t *bsp,
                                const vec3_t center, float water_z)
{
    if (!isfinite(water_z))
        return false;
    if (center) {
        const float half_w = sim->world_size * 0.5f;
        const float ix = floorf((center[0] - half_w) / sim->cell_size);
        const float iy = floorf((center[1] - half_w) / sim->cell_size);
        // Leave enough headroom for signed grid deltas on a teleport.
        if (!isfinite(ix) || !isfinite(iy) || fabsf(ix) > INT_MAX / 4 || fabsf(iy) > INT_MAX / 4)
            return false;
        r_liq_ripple_scroll(sim, bsp, (int)ix, (int)iy, water_z);
    } else if (!sim->initialized) {
        sim->initialized = true;
        sim->water_z = water_z;
    }
    return true;
}

void R_Liquids_RippleSim_Step(r_liquid_ripple_sim_t *sim, const bsp_t *bsp,
                              const vec3_t center_xy, float water_z,
                              float dt)
{
    if (!sim || !sim->h_curr || !r_liq_ripple_center(sim, bsp, center_xy, water_z))
        return;

    // Retain fractional ticks across draws. Limit hitch recovery to four
    // ticks, and publish edits immediately even on a sub-tick frame.
    if (isfinite(dt) && dt > 0.0f)
        sim->accum_dt += min((double)dt, 4.0 * ripple_tick);
    while (sim->accum_dt + 1e-9 >= ripple_tick) {
        sim->accum_dt -= ripple_tick;
        if (sim->active)
            R_Liquids_FlowStep(sim, (float)ripple_tick);
    }

    if (!sim->dirty)
        return;
    sim->dirty = false;
    r_liq_ripple_pack_rgba(sim);
    sim->generation++;
    if (!sim->generation)
        sim->generation = 1u;
}

void R_Liquids_RippleSim_GetUniform(const r_liquid_ripple_sim_t *sim, vec4_t out_grid)
{
    if (!out_grid)
        return;
    if (!sim || !sim->initialized || sim->dim <= 0 || sim->world_size <= 0.0f) {
        Vector4Clear(out_grid);
        return;
    }
    out_grid[0] = (float)sim->origin_ix * sim->cell_size;
    out_grid[1] = (float)sim->origin_iy * sim->cell_size;
    out_grid[2] = 1.0f / sim->world_size;
    out_grid[3] = sim->active ? 1.0f : 0.0f;
}

void R_Liquids_ResetRippleSim(void)
{
    r_pending_impulse_count = 0;
    for (int i = 0; i < R_LIQUID_TILES; ++i)
        R_Liquids_RippleSim_Shutdown(&r_pool_tiles[i].sim);
    memset(r_pool_tiles, 0, sizeof(r_pool_tiles));
    r_pool_clock = 0;
    free(r_pool_atlas);
    r_pool_atlas = NULL;
    r_pool_dim = 0;
}

static r_liquid_pending_impulse_t *queue_liquid_event(const vec3_t pos)
{
    if (!pos || !isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]) ||
        r_pending_impulse_count >= R_LIQUID_MAX_PENDING_IMPULSES)
        return NULL;
    r_liquid_pending_impulse_t *imp = &r_pending_impulses[r_pending_impulse_count++];
    *imp = (r_liquid_pending_impulse_t){0};
    VectorCopy(pos, imp->origin);
    return imp;
}

void R_Liquids_InjectRippleImpulse(const vec3_t world_pos, float radius, float strength)
{
    if (!isfinite(radius) || !isfinite(strength))
        return;
    r_liquid_pending_impulse_t *imp = queue_liquid_event(world_pos);
    if (imp) {
        imp->radius = Q_clipf(radius, 8.0f, 256.0f);
        imp->strength = Q_clipf(strength, -2.0f, 2.0f);
    }
}

void R_Liquids_DisplaceBody(const vec3_t from, const vec3_t to, float radius, float draft)
{
    if (!from || !isfinite(from[0]) || !isfinite(from[1]) ||
        !isfinite(radius) || !isfinite(draft))
        return;
    r_liquid_pending_impulse_t *imp = queue_liquid_event(to);
    if (imp) {
        imp->kind = LIQ_BODY;
        VectorCopy(from, imp->from);
        imp->radius = radius;
        imp->strength = draft;
    }
}

void R_Liquids_Swim(const vec3_t from, const vec3_t to, float radius)
{
    if (!from || !to || !(radius > 0 && radius <= 64) || !(DistanceSquared(from, to) <= 96*96))
        return;
    r_liquid_pending_impulse_t *imp = queue_liquid_event(to);
    if (imp) {
        imp->kind = LIQ_DIVE;
        VectorCopy(from, imp->from);
        imp->radius = radius;
    }
}

void R_Liquids_ActivateFlow(const vec3_t point)
{
    r_liquid_pending_impulse_t *imp = queue_liquid_event(point);
    if (imp)
        imp->kind = LIQ_FLOW;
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

    if (DistanceSquared(vieworg, r_cam_wake.last_wake_origin) > (256.0f * 256.0f)) {
        VectorCopy(vieworg, r_cam_wake.last_wake_origin);
        r_cam_wake.prev_submerged = submerged;
        r_cam_wake.prev_feet_in_liquid = feet_in_liquid;
        r_cam_wake.last_wake_time = time_sec;
        return;
    }

    const bool surface_crossed = (submerged != r_cam_wake.prev_submerged) ||
        (!submerged && feet_in_liquid != r_cam_wake.prev_feet_in_liquid);
    if (surface_crossed && (time_sec - r_cam_wake.last_entry_time) >= 0.22f) {
        vec3_t ring_pos = { vieworg[0], vieworg[1], vieworg[2] - (submerged ? 4.0f : 22.0f) };
        R_LiquidRipples_Add(ring_pos, 32.0f, 1.15f, time_sec);
        r_cam_wake.last_entry_time = time_sec;
        VectorCopy(vieworg, r_cam_wake.last_wake_origin);
        r_cam_wake.last_wake_time = time_sec;
    } else if (feet_in_liquid && time_sec > r_cam_wake.last_wake_time &&
               (submerged ? DistanceSquared(vieworg, r_cam_wake.last_wake_origin) : horiz_dist2) >= 4.0f) {
        vec3_t wake_pos = {vieworg[0], vieworg[1], vieworg[2] - (submerged ? 0.0f : 20.0f)};
        if (submerged)
            R_Liquids_Swim(r_cam_wake.last_wake_origin, wake_pos, 24);
        if (!submerged || R_Liquids_PoolAbove(wake_pos, 16.0f, NULL, NULL) >= 0)
            R_Liquids_DisplaceBody(r_cam_wake.last_wake_origin, wake_pos, 14.0f, 1.35f);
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
        vec3_t feet = { vieworg[0], vieworg[1], vieworg[2] - 28.0f };
        const mleaf_t *feet_leaf = BSP_PointLeaf(bsp->nodes, feet);
        feet_in_liquid = feet_leaf && (feet_leaf->contents[0] & MASK_WATER) != 0;
    }
#else
    (void)bsp;
#endif
    R_Liquids_UpdateCameraRipplesState(vieworg, submerged, feet_in_liquid, time_sec);
}

// A tile stays in world space when the view changes height. Only a new
// disturbance in the same connected body can scroll it. Allocate on demand
// and recycle sleeping tiles first, then the least recently disturbed one.
static int r_pool_slot(int pool, int count, unsigned used)
{
    int pick = -1;
    for (int i = 0; i < count; ++i) {
        const r_pool_tile_t *t = &r_pool_tiles[i];
        if (t->pool == pool && t->sim.initialized)
            return i;
        if (used & (1u << i))
            continue;
        if (pick < 0 || (!t->sim.active && r_pool_tiles[pick].sim.active) ||
            (t->sim.active == r_pool_tiles[pick].sim.active &&
             r_pool_clock - t->last_use > r_pool_clock - r_pool_tiles[pick].last_use))
            pick = i;
    }
    return pick;
}

static void r_pool_publish(int slot, const r_liquid_ripple_sim_t *sim)
{
    int n = sim->dim;
    int x = (slot & 1) * n, y = (slot >> 1) * n;
    for (int row = 0; row < n; ++row)
        memcpy(r_pool_atlas + ((row + y) * 2 * n + x) * 4,
               sim->rgba_out + row * n * 4, (size_t)n * 4);
    if (!++r_pool_gen)
        ++r_pool_gen;
}

void R_Liquids_UpdateRippleSim(const bsp_t *bsp, const refdef_t *fd,
                               const r_liquid_config_t *cfg, r_liquid_banks_t *out)
{
    if (!out)
        return;
    out->info[1] = 0;
    memset(out->grids, 0, sizeof(out->grids));
    if (!cfg || !fd)
        return;
    const int n = cfg->ripple_grid_dim;
    if (cfg->quality == R_LIQUID_QUALITY_CLASSIC || !cfg->ripples_enabled ||
        (n != R_LIQUID_RIPPLE_DIM_HIGH && n != R_LIQUID_RIPPLE_DIM_ULTRA)) {
        if (r_pool_dim)
            R_Liquids_ResetRippleSim();
        r_pending_impulse_count = 0;
        return;
    }
    const bool ultra = n == R_LIQUID_RIPPLE_DIM_ULTRA;
    const int count = ultra ? R_LIQUID_TILES : 2;
    const float width = ultra ? R_LIQUID_RIPPLE_WORLD_ULTRA : R_LIQUID_RIPPLE_WORLD_HIGH;
    if (r_pool_dim && r_pool_dim != n) {
        int pending = r_pending_impulse_count;
        R_Liquids_ResetRippleSim();
        r_pending_impulse_count = pending;
    }
    unsigned used = 0;
    for (int i = 0; i < r_pending_impulse_count; ++i) {
        const r_liquid_pending_impulse_t *imp = &r_pending_impulses[i];
        if (DistanceSquared(imp->origin, fd->vieworg) > 1050.0f * 1050.0f)
            continue;
        float z;
        r_liquid_type_t type;
        float reach = Q_clipf(imp->radius, 32.0f, 96.0f);
        int pool = imp->kind == LIQ_DIVE ? R_Liquids_PoolAbove(imp->origin, width*(6.0f/32), &z, &type)
                                         : R_Liquids_FindPool(imp->origin, reach, &z, &type);
        if (pool < 0 && imp->kind == LIQ_DIVE)
            continue;
        if (pool < 0 && !R_Liquids_HasStaticPools()) {
            // Conservative fallback on maps without static pool polygons.
            // A merged volume must never fill a dry gap in a known pool.
            for (int j = 0; j < r_visible_volume_count; ++j) {
                const r_liquid_volume_t *v = &r_visible_volumes[j];
                if (imp->origin[0] < v->mins[0] || imp->origin[0] > v->maxs[0] ||
                    imp->origin[1] < v->mins[1] || imp->origin[1] > v->maxs[1] ||
                    fabsf(imp->origin[2] - v->maxs[2]) > reach)
                    continue;
                z = v->maxs[2];
                reach = fabsf(imp->origin[2] - z);
                type = v->type;
                pool = -2 - j;
            }
        }
        if (pool == -1 || type == R_LIQUID_TYPE_LAVA)
            continue;
        int slot = r_pool_slot(pool, count, used);
        if (slot < 0)
            continue;
        if (!r_pool_atlas) {
            size_t size = (size_t)n * n * 16;
            r_pool_atlas = malloc(size);
            if (!r_pool_atlas)
                break;
            memset(r_pool_atlas, 128, size);
            for (size_t j = 3; j < size; j += 4)
                r_pool_atlas[j] = 0;
            r_pool_dim = n;
        }
        r_pool_tile_t *tile = &r_pool_tiles[slot];
        r_liquid_ripple_sim_t *sim = &tile->sim;
        if (!sim->h_curr && !R_Liquids_RippleSim_Init(sim, n, width))
            continue;
        if (sim->initialized && (tile->pool != pool || fabsf(z - sim->water_z) > 1.0f))
            R_Liquids_RippleSim_Reset(sim);
        tile->pool = pool;
        sim->viscous = type == R_LIQUID_TYPE_SLIME || type == R_LIQUID_TYPE_BLOOD;
        float dx = imp->origin[0] - sim->origin_ix * sim->cell_size - width * 0.5f;
        float dy = imp->origin[1] - sim->origin_iy * sim->cell_size - width * 0.5f;
        // Flow events follow the local disturbances in the queue. Never
        // scroll the camera's wake away to recenter a distant source.
        if (imp->kind == LIQ_FLOW && (used & (1u << slot)))
            continue;
        if (!sim->initialized || max(fabsf(dx), fabsf(dy)) > width * 0.34f) {
            if (!r_liq_ripple_center(sim, pool >= 0 ? NULL : bsp, imp->origin, z))
                continue;
            if (pool >= 0) {
                R_Liquids_MaskPool(pool, sim);
                R_Liquids_BuildVolume(sim, bsp);
            }
        }
        if (imp->kind == LIQ_FLOW && sim->drive)
            sim->active = true;
        else if (imp->kind == LIQ_DIVE)
            R_Liquids_SubmergedWake(sim, imp->from, imp->origin, imp->radius);
        else if (imp->kind == LIQ_BODY)
            R_Liquids_RippleSim_Displace(sim, imp->from, imp->origin, imp->radius, imp->strength);
        else if (imp->kind == LIQ_IMPACT)
            R_Liquids_RippleSim_Inject(sim, imp->origin, imp->radius, imp->strength);
        tile->last_use = ++r_pool_clock;
        used |= 1u << slot;
    }
    r_pending_impulse_count = 0;
    for (int i = 0; i < count; ++i) {
        r_liquid_ripple_sim_t *sim = &r_pool_tiles[i].sim;
        if (!sim->initialized || (!sim->active && !sim->dirty))
            continue;
        // Stop feeding unobserved sources but let existing wakes drain
        // normally. Turning off mapped flow must not discard body motion.
        sim->flow_scale = (used & (1u << i)) ? cfg->flow_advection : 0;
        R_Liquids_ApplyBodies(sim, r_pool_tiles[i].pool);
        uint32_t gen = sim->generation;
        R_Liquids_RippleSim_Step(sim, NULL, NULL, sim->water_z, fd->frametime);
        if (sim->generation != gen)
            r_pool_publish(i, sim);
        if (sim->active) {
            R_Liquids_RippleSim_GetUniform(sim, out->grids[i]);
            out->grids[i][3] = sim->water_z;
            out->info[1] += 1.0f;
        }
    }
}

bool R_Liquids_WaterVelocity(int pool, const vec3_t pos, vec3_t out)
{
    for (int i = 0; i < R_LIQUID_TILES; i++) {
        const r_pool_tile_t *t = &r_pool_tiles[i];
        if (t->pool == pool && t->sim.active && R_Liquids_SampleVelocity(&t->sim, pos, out))
            return true;
    }
    return false;
}

const byte *R_Liquids_GetRippleTextureData(int *out_dim, uint32_t *out_gen)
{
    if (out_dim) *out_dim = r_pool_dim * 2;
    if (out_gen) *out_gen = r_pool_gen;
    return r_pool_atlas;
}

void R_Liquids_BeginFrameVolumes(void)
{
    r_visible_volume_count = 0;
    r_visible_lava_count = 0;
}

void R_Liquids_AddVisibleVolume(const vec3_t mins, const vec3_t maxs,
                                r_liquid_type_t type, bool flowing)
{
    if (!mins || !maxs)
        return;

    if (type == R_LIQUID_TYPE_LAVA) {
        const float z_plane = maxs[2];
        /* Merge coplanar adjacent lava faces to keep the list compact */
        for (int i = 0; i < r_visible_lava_count; ++i) {
            r_liquid_volume_t *v = &r_visible_lava_volumes[i];
            if (fabsf(v->maxs[2] - z_plane) <= 2.0f &&
                mins[0] <= v->maxs[0] + 8.0f && maxs[0] >= v->mins[0] - 8.0f &&
                mins[1] <= v->maxs[1] + 8.0f && maxs[1] >= v->mins[1] - 8.0f) {
                if (mins[0] < v->mins[0]) v->mins[0] = mins[0];
                if (mins[1] < v->mins[1]) v->mins[1] = mins[1];
                if (maxs[0] > v->maxs[0]) v->maxs[0] = maxs[0];
                if (maxs[1] > v->maxs[1]) v->maxs[1] = maxs[1];
                if (z_plane > v->maxs[2]) v->maxs[2] = z_plane;
                v->mins[2] = v->maxs[2] - 64.0f;
                v->flowing = v->flowing || flowing;
                return;
            }
        }
        if (r_visible_lava_count < R_LIQUID_MAX_LAVA_VOLUMES) {
            r_liquid_volume_t *v = &r_visible_lava_volumes[r_visible_lava_count++];
            v->mins[0] = mins[0];
            v->mins[1] = mins[1];
            v->mins[2] = z_plane - 64.0f;
            v->maxs[0] = maxs[0];
            v->maxs[1] = maxs[1];
            v->maxs[2] = z_plane;
            v->type = R_LIQUID_TYPE_LAVA;
            v->flowing = flowing;
        }
        return;
    }

    if (type != R_LIQUID_TYPE_WATER && type != R_LIQUID_TYPE_SLIME &&
        type != R_LIQUID_TYPE_BLOOD)
        return;

    const float z_plane = maxs[2];
    const float floor_z = R_Liquids_FindPoolFloorZ(mins, maxs, type) - 4.0f;
    /* Merge with an existing coplanar/adjacent volume of the same type */
    for (int i = 0; i < r_visible_volume_count; ++i) {
        r_liquid_volume_t *v = &r_visible_volumes[i];
        if (v->type == type && fabsf(v->maxs[2] - z_plane) <= 4.0f &&
            mins[0] <= v->maxs[0] + 16.0f && maxs[0] >= v->mins[0] - 16.0f &&
            mins[1] <= v->maxs[1] + 16.0f && maxs[1] >= v->mins[1] - 16.0f) {
            if (mins[0] < v->mins[0]) v->mins[0] = mins[0];
            if (mins[1] < v->mins[1]) v->mins[1] = mins[1];
            if (maxs[0] > v->maxs[0]) v->maxs[0] = maxs[0];
            if (maxs[1] > v->maxs[1]) v->maxs[1] = maxs[1];
            if (z_plane > v->maxs[2]) v->maxs[2] = z_plane;
            if (floor_z < v->mins[2]) v->mins[2] = floor_z;
            v->flowing = v->flowing || flowing;
            return;
        }
    }

    if (r_visible_volume_count < R_LIQUID_MAX_VOLUMES) {
        r_liquid_volume_t *v = &r_visible_volumes[r_visible_volume_count++];
        v->mins[0] = mins[0];
        v->mins[1] = mins[1];
        v->mins[2] = floor_z;
        v->maxs[0] = maxs[0];
        v->maxs[1] = maxs[1];
        v->maxs[2] = z_plane;
        v->type = type;
        v->flowing = flowing;
    }
}

const r_liquid_volume_t *R_Liquids_GetVisibleVolumes(int *out_count)
{
    if (out_count)
        *out_count = r_visible_volume_count;
    return r_visible_volumes;
}

bool R_Liquids_HasVisibleLava(void)
{
    return r_visible_lava_count > 0;
}

static uint64_t r_liq_fnv1a_u32(uint64_t h, uint32_t v)
{
    h ^= (uint64_t)v;
    h *= UINT64_C(1099511628211);
    return h;
}

static uint64_t r_liq_fnv1a_float_q(uint64_t h, float v)
{
    int32_t q = (int32_t)floorf(v * 0.5f + 0.5f);
    return r_liq_fnv1a_u32(h, (uint32_t)q);
}

bool R_Liquids_BuildLavaHazeMap(const bsp_t *bsp,
                                const r_liquid_volume_t *lava_vols,
                                int lava_count,
                                const vec3_t vieworg,
                                r_liquid_haze_map_t *out)
{
    if (!out || !lava_vols || lava_count <= 0) {
        if (out)
            out->valid = false;
        return false;
    }

    const int dim = R_LIQUID_HAZE_GRID_DIM;
    const float max_h = R_LIQUID_HAZE_MAX_HEIGHT;
    const float cam_range = 1152.0f;

    /* Select visible lava volumes within camera range (falling back to all) */
    float min_x = 1e30f, min_y = 1e30f, max_x = -1e30f, max_y = -1e30f;
    int used_indices[R_LIQUID_MAX_LAVA_VOLUMES];
    int used_count = 0;

    for (int pass = 0; pass < 2 && used_count == 0; ++pass) {
        const bool filter_cam = (pass == 0 && vieworg != NULL);
        for (int i = 0; i < lava_count && used_count < R_LIQUID_MAX_LAVA_VOLUMES; ++i) {
            const r_liquid_volume_t *v = &lava_vols[i];
            if (v->type != R_LIQUID_TYPE_LAVA)
                continue;
            if (filter_cam) {
                const float cx = Q_clipf(vieworg[0], v->mins[0], v->maxs[0]);
                const float cy = Q_clipf(vieworg[1], v->mins[1], v->maxs[1]);
                const float cz = Q_clipf(vieworg[2], v->maxs[2], v->maxs[2] + max_h);
                const float dx = cx - vieworg[0];
                const float dy = cy - vieworg[1];
                const float dz = cz - vieworg[2];
                if (dx * dx + dy * dy + dz * dz > cam_range * cam_range)
                    continue;
            }
            used_indices[used_count++] = i;
            if (v->mins[0] < min_x) min_x = v->mins[0];
            if (v->mins[1] < min_y) min_y = v->mins[1];
            if (v->maxs[0] > max_x) max_x = v->maxs[0];
            if (v->maxs[1] > max_y) max_y = v->maxs[1];
        }
    }

    if (used_count <= 0) {
        out->valid = false;
        return false;
    }

    /* Pad by 24 world units so soft horizontal falloff stays strictly inside UV [0, 1] */
    min_x -= 24.0f;
    min_y -= 24.0f;
    max_x += 24.0f;
    max_y += 24.0f;

    float span = max(max_x - min_x, max_y - min_y);
    if (vieworg && span > 1536.0f) {
        /* Center high-resolution window around the camera when lava spans huge arenas */
        const float half_win = 768.0f;
        min_x = max(min_x, vieworg[0] - half_win);
        max_x = min(max_x, vieworg[0] + half_win);
        min_y = max(min_y, vieworg[1] - half_win);
        max_y = min(max_y, vieworg[1] + half_win);
        span = max(max_x - min_x, max_y - min_y);
    }
    span = Q_clipf(span, 64.0f, 1536.0f);

    float cell = ceilf((span / (float)dim) / 4.0f) * 4.0f;
    if (cell < 8.0f)
        cell = 8.0f;
    const float world_sz = cell * (float)dim;
    const float grid_min_x = floorf((0.5f * (min_x + max_x) - 0.5f * world_sz) / cell) * cell;
    const float grid_min_y = floorf((0.5f * (min_y + max_y) - 0.5f * world_sz) / cell) * cell;

    /* Deterministic cache hash so stationary/smooth frames do zero BSP work */
    uint64_t h = UINT64_C(14695981039346656037);
    h = r_liq_fnv1a_u32(h, (uint32_t)((uintptr_t)bsp & 0xFFFFFFFFu));
    h = r_liq_fnv1a_u32(h, (uint32_t)used_count);
    h = r_liq_fnv1a_float_q(h, grid_min_x);
    h = r_liq_fnv1a_float_q(h, grid_min_y);
    h = r_liq_fnv1a_float_q(h, cell);
    for (int u = 0; u < used_count; ++u) {
        const r_liquid_volume_t *v = &lava_vols[used_indices[u]];
        h = r_liq_fnv1a_float_q(h, v->mins[0]);
        h = r_liq_fnv1a_float_q(h, v->mins[1]);
        h = r_liq_fnv1a_float_q(h, v->maxs[0]);
        h = r_liq_fnv1a_float_q(h, v->maxs[1]);
        h = r_liq_fnv1a_float_q(h, v->maxs[2]);
    }
    if (out->valid && out->dim == dim && out->cache_hash == h) {
        return true;
    }

    static float cell_base_z[R_LIQUID_HAZE_GRID_DIM * R_LIQUID_HAZE_GRID_DIM];
    static float cell_height[R_LIQUID_HAZE_GRID_DIM * R_LIQUID_HAZE_GRID_DIM];
    static uint8_t cell_active[R_LIQUID_HAZE_GRID_DIM * R_LIQUID_HAZE_GRID_DIM];
    static uint8_t cell_has_lava_cont[R_LIQUID_HAZE_GRID_DIM * R_LIQUID_HAZE_GRID_DIM];
    memset(cell_base_z, 0, sizeof(cell_base_z));
    memset(cell_height, 0, sizeof(cell_height));
    memset(cell_active, 0, sizeof(cell_active));
    memset(cell_has_lava_cont, 0, sizeof(cell_has_lava_cont));

    const float inv_cell = 1.0f / cell;
    for (int u = 0; u < used_count; ++u) {
        const r_liquid_volume_t *v = &lava_vols[used_indices[u]];
        const float z_surf = v->maxs[2];
        bool vol_has_lava_contents = false;
        if (bsp && bsp->nodes) {
            vec3_t cp = {
                0.5f * (v->mins[0] + v->maxs[0]),
                0.5f * (v->mins[1] + v->maxs[1]),
                z_surf - 1.5f
            };
            const mleaf_t *cl = BSP_PointLeaf(bsp->nodes, cp);
            if (cl && (cl->contents[0] & CONTENTS_LAVA)) {
                vol_has_lava_contents = true;
            }
        }

        int x0 = (int)floorf((v->mins[0] - grid_min_x) * inv_cell);
        int x1 = (int)floorf((v->maxs[0] - grid_min_x) * inv_cell);
        int y0 = (int)floorf((v->mins[1] - grid_min_y) * inv_cell);
        int y1 = (int)floorf((v->maxs[1] - grid_min_y) * inv_cell);
        if (x1 < 0 || x0 >= dim || y1 < 0 || y0 >= dim)
            continue;
        x0 = Q_clip(x0, 0, dim - 1);
        x1 = Q_clip(x1, 0, dim - 1);
        y0 = Q_clip(y0, 0, dim - 1);
        y1 = Q_clip(y1, 0, dim - 1);

        for (int iy = y0; iy <= y1; ++iy) {
            const float wy = grid_min_y + ((float)iy + 0.5f) * cell;
            if (wy < v->mins[1] - 0.5f * cell || wy > v->maxs[1] + 0.5f * cell)
                continue;
            for (int ix = x0; ix <= x1; ++ix) {
                const float wx = grid_min_x + ((float)ix + 0.5f) * cell;
                if (wx < v->mins[0] - 0.5f * cell || wx > v->maxs[0] + 0.5f * cell)
                    continue;
                const int idx = iy * dim + ix;
                if (!cell_active[idx] || z_surf > cell_base_z[idx]) {
                    cell_active[idx] = 1u;
                    cell_base_z[idx] = z_surf;
                    cell_has_lava_cont[idx] = vol_has_lava_contents ? 1u : 0u;
                }
            }
        }
    }

    /* Probe BSP solid geometry upward from every lava cell to clamp rising
     * thermal plumes strictly beneath ceilings, bridges, walls, and pillars. */
    float z_min = 1e30f;
    float z_max = -1e30f;
    int valid_cells = 0;

    for (int iy = 0; iy < dim; ++iy) {
        const float wy = grid_min_y + ((float)iy + 0.5f) * cell;
        for (int ix = 0; ix < dim; ++ix) {
            const int idx = iy * dim + ix;
            if (!cell_active[idx])
                continue;
            const float wx = grid_min_x + ((float)ix + 0.5f) * cell;
            const float bz = cell_base_z[idx];
            float plume_h = max_h;

            if (bsp && bsp->nodes) {
                vec3_t p_above = { wx, wy, bz + 3.0f };
                const mleaf_t *la = BSP_PointLeaf(bsp->nodes, p_above);
                if (la && (la->contents[0] & CONTENTS_SOLID)) {
                    cell_active[idx] = 0u;
                    continue;
                }
                if (cell_has_lava_cont[idx]) {
                    vec3_t p_below = { wx, wy, bz - 1.5f };
                    const mleaf_t *lb = BSP_PointLeaf(bsp->nodes, p_below);
                    if (lb && (lb->contents[0] & CONTENTS_SOLID) &&
                        !(lb->contents[0] & CONTENTS_LAVA)) {
                        cell_active[idx] = 0u;
                        continue;
                    }
                }

                for (float dz = 6.0f; dz <= max_h; dz += 6.0f) {
                    vec3_t p_up = { wx, wy, bz + dz };
                    const mleaf_t *lu = BSP_PointLeaf(bsp->nodes, p_up);
                    if (lu && (lu->contents[0] & CONTENTS_SOLID)) {
                        vec3_t p_mid = { wx, wy, bz + dz - 3.0f };
                        const mleaf_t *lm = BSP_PointLeaf(bsp->nodes, p_mid);
                        plume_h = (lm && (lm->contents[0] & CONTENTS_SOLID))
                            ? max(dz - 4.0f, 0.0f)
                            : max(dz - 1.0f, 0.0f);
                        break;
                    }
                }
            }

            if (plume_h < 4.0f) {
                cell_active[idx] = 0u;
                continue;
            }

            cell_height[idx] = plume_h;
            if (bz < z_min) z_min = bz;
            if (bz > z_max) z_max = bz;
            valid_cells++;
        }
    }

    if (valid_cells <= 0) {
        out->valid = false;
        out->cache_hash = h;
        return false;
    }

    const float z_span = max(z_max - z_min, 1.0f);
    const float inv_z_span = 1.0f / z_span;
    const float inv_max_h = 1.0f / max_h;

    /* Pack RGBA8:
     *   R = normalized base_z (flooded into 1-ring inactive neighbors so linear
     *       filtering never interpolates lava surface Z toward z_min at edges)
     *   G = normalized BSP-clamped plume height (0 = no lava or solid-blocked)
     *   B = soft horizontal coverage weight (feathers open-air plume sides)
     *   A = 255 for active unblocked columns, 0 otherwise
     */
    for (int iy = 0; iy < dim; ++iy) {
        for (int ix = 0; ix < dim; ++ix) {
            const int idx = iy * dim + ix;
            byte *px = &out->rgba[idx * 4];
            if (cell_active[idx]) {
                int nbr_active = 0;
                for (int oy = -1; oy <= 1; ++oy) {
                    const int ny = iy + oy;
                    if (ny < 0 || ny >= dim)
                        continue;
                    for (int ox = -1; ox <= 1; ++ox) {
                        const int nx = ix + ox;
                        if (nx < 0 || nx >= dim)
                            continue;
                        if (cell_active[ny * dim + nx])
                            nbr_active++;
                    }
                }
                const float cov = Q_clipf(0.42f + 0.58f * ((float)nbr_active / 9.0f), 0.0f, 1.0f);
                const float r_n = Q_clipf((cell_base_z[idx] - z_min) * inv_z_span, 0.0f, 1.0f);
                const float g_n = Q_clipf(cell_height[idx] * inv_max_h, 0.0f, 1.0f);
                px[0] = (byte)Q_clip((int)lroundf(r_n * 255.0f), 0, 255);
                px[1] = (byte)Q_clip((int)lroundf(g_n * 255.0f), 0, 255);
                px[2] = (byte)Q_clip((int)lroundf(cov * 255.0f), 0, 255);
                px[3] = 255u;
            } else {
                float sum_z = 0.0f;
                int cnt_z = 0;
                for (int oy = -1; oy <= 1; ++oy) {
                    const int ny = iy + oy;
                    if (ny < 0 || ny >= dim)
                        continue;
                    for (int ox = -1; ox <= 1; ++ox) {
                        const int nx = ix + ox;
                        if (nx < 0 || nx >= dim)
                            continue;
                        const int nidx = ny * dim + nx;
                        if (cell_active[nidx]) {
                            sum_z += cell_base_z[nidx];
                            cnt_z++;
                        }
                    }
                }
                const float r_n = (cnt_z > 0)
                    ? Q_clipf(((sum_z / (float)cnt_z) - z_min) * inv_z_span, 0.0f, 1.0f)
                    : 0.0f;
                px[0] = (byte)Q_clip((int)lroundf(r_n * 255.0f), 0, 255);
                px[1] = 0u;
                px[2] = 0u;
                px[3] = 0u;
            }
        }
    }

    out->dim = dim;
    out->grid_min_x = grid_min_x;
    out->grid_min_y = grid_min_y;
    out->world_size_x = world_sz;
    out->world_size_y = world_sz;
    out->z_min = z_min;
    out->z_span = z_span;
    out->max_height = max_h;
    out->cache_hash = h;
    out->generation++;
    out->valid = true;
    return true;
}

bool R_Liquids_UpdateLavaHeatHaze(const bsp_t *bsp, const vec3_t vieworg)
{
    if (!R_Liquids_WantsLavaHeatHaze() || r_visible_lava_count <= 0) {
        r_global_lava_haze.valid = false;
        return false;
    }
    return R_Liquids_BuildLavaHazeMap(bsp, r_visible_lava_volumes,
                                      r_visible_lava_count, vieworg,
                                      &r_global_lava_haze);
}

const byte *R_Liquids_GetLavaHeatHazeData(int *out_dim, uint32_t *out_gen,
                                          vec4_t out_grid, vec4_t out_params)
{
    const int q = R_Liquids_GetQuality();
    const bool ok = r_global_lava_haze.valid && q >= R_LIQUID_QUALITY_MEDIUM;
    if (out_dim)
        *out_dim = ok ? r_global_lava_haze.dim : 0;
    if (out_gen)
        *out_gen = r_global_lava_haze.generation;
    if (out_grid) {
        if (ok && r_global_lava_haze.world_size_x > 1.0f &&
            r_global_lava_haze.world_size_y > 1.0f) {
            out_grid[0] = r_global_lava_haze.grid_min_x;
            out_grid[1] = r_global_lava_haze.grid_min_y;
            out_grid[2] = 1.0f / r_global_lava_haze.world_size_x;
            out_grid[3] = 1.0f / r_global_lava_haze.world_size_y;
        } else {
            Vector4Clear(out_grid);
        }
    }
    if (out_params) {
        if (ok) {
            out_params[0] = r_global_lava_haze.z_min;
            out_params[1] = r_global_lava_haze.z_span;
            out_params[2] = r_global_lava_haze.max_height;
            out_params[3] = (q >= R_LIQUID_QUALITY_HIGH) ? 1.0f : 0.72f;
        } else {
            Vector4Clear(out_params);
        }
    }
    return ok ? r_global_lava_haze.rgba : NULL;
}

/* =========================================================================
 * Q2REX Underwater Strip-Wave Warp Parameters
 * ========================================================================= */

void R_Liquids_ComputeUnderwaterWarp(bool waterwarp_enabled, bool skip_uw_fx,
                                     int strips, float magnitude, float speed_deg,
                                     int spread, int view_w, int view_h,
                                     r_liquid_uw_warp_t *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));
    if (!waterwarp_enabled || skip_uw_fx)
        return;

    const int cl_strips = Q_clip(strips, 16, 768);
    const float cl_mag = r_liquids_clamp_finite(magnitude, 0.0f, 24.0f,
                                                R_LIQUIDS_DEFAULT_UW_MAGNITUDE);
    const float cl_speed = r_liquids_clamp_finite(speed_deg, 1.0f, 400.0f,
                                                  R_LIQUIDS_DEFAULT_UW_SPEED);
    const int cl_spread = Q_clip(spread, 0, 32);

    if (cl_mag <= 0.001f)
        return;

    const float aspect = (view_w > 0 && view_h > 0)
        ? ((float)view_h / (float)view_w)
        : (9.0f / 16.0f);
    const float amp_x = Q_clipf((cl_mag / 240.0f) * aspect, 0.0f, 0.045f);
    const float deg2rad = M_PIf / 180.0f;

    out->enabled = true;
    out->amp_x = amp_x;
    out->amp_y = amp_x * 0.45f;
    out->phase_x = max((float)(cl_spread * cl_strips) * deg2rad, 2.0f * M_PIf);
    out->phase_y = out->phase_x * 0.65f;
    out->speed_rad = cl_speed * deg2rad;
}

void R_Liquids_GetUnderwaterWarp(bool waterwarp_enabled, int view_w, int view_h,
                                 r_liquid_uw_warp_t *out)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_underwater_strips_cv)
        R_Liquids_Init();
    const bool skip = r_skipUnderWaterFX_cv && r_skipUnderWaterFX_cv->integer != 0;
    const int strips = r_underwater_strips_cv ? r_underwater_strips_cv->integer : R_LIQUIDS_DEFAULT_UW_STRIPS;
    const float mag = r_underwater_magnitude_cv ? r_underwater_magnitude_cv->value : R_LIQUIDS_DEFAULT_UW_MAGNITUDE;
    const float spd = r_underwater_speed_cv ? r_underwater_speed_cv->value : R_LIQUIDS_DEFAULT_UW_SPEED;
    const int spr = r_underwater_spread_cv ? r_underwater_spread_cv->integer : R_LIQUIDS_DEFAULT_UW_SPREAD;
    R_Liquids_ComputeUnderwaterWarp(waterwarp_enabled, skip, strips, mag, spd, spr,
                                    view_w, view_h, out);
#else
    R_Liquids_ComputeUnderwaterWarp(waterwarp_enabled, false,
                                    R_LIQUIDS_DEFAULT_UW_STRIPS,
                                    R_LIQUIDS_DEFAULT_UW_MAGNITUDE,
                                    R_LIQUIDS_DEFAULT_UW_SPEED,
                                    R_LIQUIDS_DEFAULT_UW_SPREAD,
                                    view_w, view_h, out);
#endif
}

/* =========================================================================
 * World-Aligned Shoreline-Pinned Horizontal SURF_WARP Polygon Subdivision
 * ========================================================================= */

static int r_liquids_clip_poly_axis(const vec3_t *in_pts, int in_n,
                                    int axis, float plane_val, bool keep_ge,
                                    vec3_t *out_pts, int max_out)
{
    if (in_n < 3 || !in_pts || !out_pts || max_out < 3)
        return 0;

    int out_n = 0;
    for (int i = 0; i < in_n; i++) {
        const vec_t *a = in_pts[i];
        const vec_t *b = in_pts[(i + 1) % in_n];
        const float da = keep_ge ? (a[axis] - plane_val) : (plane_val - a[axis]);
        const float db = keep_ge ? (b[axis] - plane_val) : (plane_val - b[axis]);
        const bool in_a = (da >= -1e-4f);
        const bool in_b = (db >= -1e-4f);

        if (in_a) {
            if (out_n < max_out) {
                VectorCopy(a, out_pts[out_n]);
                out_n++;
            }
            if (!in_b && (da - db) > 1e-6f && out_n < max_out) {
                const float t = Q_clipf(da / (da - db), 0.0f, 1.0f);
                out_pts[out_n][0] = a[0] + (b[0] - a[0]) * t;
                out_pts[out_n][1] = a[1] + (b[1] - a[1]) * t;
                out_pts[out_n][2] = a[2] + (b[2] - a[2]) * t;
                out_pts[out_n][axis] = plane_val;
                out_n++;
            }
        } else if (in_b) {
            if ((db - da) > 1e-6f && out_n < max_out) {
                const float t = Q_clipf(-da / (db - da), 0.0f, 1.0f);
                out_pts[out_n][0] = a[0] + (b[0] - a[0]) * t;
                out_pts[out_n][1] = a[1] + (b[1] - a[1]) * t;
                out_pts[out_n][2] = a[2] + (b[2] - a[2]) * t;
                out_pts[out_n][axis] = plane_val;
                out_n++;
            }
        }
    }
    return out_n;
}

static float r_liquids_point_to_poly_edge_dist2d(const vec3_t p,
                                                 const vec3_t *poly, int n)
{
    float best2 = 1e18f;
    for (int i = 0; i < n; i++) {
        const vec_t *a = poly[i];
        const vec_t *b = poly[(i + 1) % n];
        const float ex = b[0] - a[0];
        const float ey = b[1] - a[1];
        const float len2 = ex * ex + ey * ey;
        float t = 0.0f;
        if (len2 > 1e-6f) {
            t = Q_clipf(((p[0] - a[0]) * ex + (p[1] - a[1]) * ey) / len2, 0.0f, 1.0f);
        }
        const float dx = p[0] - (a[0] + ex * t);
        const float dy = p[1] - (a[1] + ey * t);
        const float d2 = dx * dx + dy * dy;
        if (d2 < best2)
            best2 = d2;
    }
    return sqrtf(best2);
}

static float r_liquids_vertex_wave_weight(const vec3_t pos,
                                          const vec3_t face_normal,
                                          const vec3_t *poly_pts, int num_pts,
                                          const bsp_t *bsp, bool is_worldspawn,
                                          float grid_step)
{
    const float edge_d = r_liquids_point_to_poly_edge_dist2d(pos, poly_pts, num_pts);

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (is_worldspawn && bsp && bsp->nodes && grid_step <= 32.0f) {
        static const float dirs[8][2] = {
            {  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
            {  0.70710678f,  0.70710678f }, { -0.70710678f,  0.70710678f },
            {  0.70710678f, -0.70710678f }, { -0.70710678f, -0.70710678f }
        };
        static const float radii[3] = { 4.0f, 14.0f, 28.0f };
        const float nz_sign = (face_normal[2] >= 0.0f) ? 1.0f : -1.0f;
        const float z_in = pos[2] - 4.0f * nz_sign;
        const float z_out = pos[2] + 4.0f * nz_sign;
        const float z_floor = pos[2] - 12.0f * nz_sign;

        vec3_t probe = { pos[0], pos[1], z_floor };
        const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, probe);
        if (leaf && (leaf->contents[0] & CONTENTS_SOLID))
            return 0.0f;

        float solid_d = 32.0f;
        for (int ri = 0; ri < 3; ri++) {
            const float r = radii[ri];
            if (r >= solid_d)
                break;
            for (int di = 0; di < 8; di++) {
                probe[0] = pos[0] + dirs[di][0] * r;
                probe[1] = pos[1] + dirs[di][1] * r;
                probe[2] = z_in;
                leaf = BSP_PointLeaf(bsp->nodes, probe);
                if (leaf && (leaf->contents[0] & CONTENTS_SOLID)) {
                    solid_d = r;
                    break;
                }
                probe[2] = z_out;
                leaf = BSP_PointLeaf(bsp->nodes, probe);
                if (leaf && (leaf->contents[0] & CONTENTS_SOLID)) {
                    solid_d = r;
                    break;
                }
            }
        }
        return r_liquids_smoothstep(4.0f, 30.0f, solid_d);
    }
#else
    (void)face_normal;
    (void)bsp;
    (void)is_worldspawn;
    (void)grid_step;
#endif

    return r_liquids_smoothstep(2.0f, 28.0f, edge_d);
}

bool R_Liquids_SubdividePoly(const vec3_t *poly_pts, int num_pts,
                             const vec3_t face_normal,
                             const bsp_t *bsp, bool is_worldspawn,
                             r_liquid_subdiv_mesh_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));

    if (!poly_pts || !face_normal || num_pts < 3 || num_pts > 64)
        return false;
    if (fabsf(face_normal[2]) <= 0.70f)
        return false;

    float min_x = poly_pts[0][0], max_x = poly_pts[0][0];
    float min_y = poly_pts[0][1], max_y = poly_pts[0][1];
    for (int i = 1; i < num_pts; i++) {
        if (poly_pts[i][0] < min_x) min_x = poly_pts[i][0];
        if (poly_pts[i][0] > max_x) max_x = poly_pts[i][0];
        if (poly_pts[i][1] < min_y) min_y = poly_pts[i][1];
        if (poly_pts[i][1] > max_y) max_y = poly_pts[i][1];
    }

    const float span_x = max_x - min_x;
    const float span_y = max_y - min_y;
    if (span_x < 20.0f && span_y < 20.0f)
        return false;

    static const float steps[4] = { 32.0f, 64.0f, 128.0f, 256.0f };
    float step = 256.0f;
    int ix0 = 0, ix1 = 0, iy0 = 0, iy1 = 0;
    for (int si = 0; si < 4; si++) {
        const float s = steps[si];
        const int tx0 = (int)floorf(min_x / s);
        const int tx1 = (int)ceilf(max_x / s);
        const int ty0 = (int)floorf(min_y / s);
        const int ty1 = (int)ceilf(max_y / s);
        const int nx = max(tx1 - tx0, 1);
        const int ny = max(ty1 - ty0, 1);
        if (nx * ny <= 256 || si == 3) {
            step = s;
            ix0 = tx0;
            ix1 = max(tx1, tx0 + 1);
            iy0 = ty0;
            iy1 = max(ty1, ty0 + 1);
            break;
        }
    }

    if ((ix1 - ix0) * (iy1 - iy0) > 1024)
        return false;

    uint32_t vcap = 128u;
    uint32_t icap = 384u;
    r_liquid_subdiv_vert_t *verts = malloc((size_t)vcap * sizeof(*verts));
    uint32_t *indices = malloc((size_t)icap * sizeof(*indices));
    if (!verts || !indices) {
        free(verts);
        free(indices);
        return false;
    }
    uint32_t vcnt = 0u;
    uint32_t icnt = 0u;

    /* Spatial hash for O(1) vertex deduplication (replaces O(V^2) linear scan).
     * Cell size 0.125u >= 2*0.0625u so checking 2x2x2 neighboring cells is exact. */
    enum { R_LIQ_VHASH_BITS = 12, R_LIQ_VHASH_SIZE = (1u << R_LIQ_VHASH_BITS) };
    int32_t *vhash_head = (int32_t *)malloc((size_t)R_LIQ_VHASH_SIZE * sizeof(int32_t));
    int32_t *vhash_next = (int32_t *)malloc((size_t)vcap * sizeof(int32_t));
    if (!vhash_head || !vhash_next) {
        free(vhash_head);
        free(vhash_next);
        free(verts);
        free(indices);
        return false;
    }
    memset(vhash_head, -1, (size_t)R_LIQ_VHASH_SIZE * sizeof(int32_t));

    vec3_t buf_a[80];
    vec3_t buf_b[80];
    vec3_t buf_c[80];

    for (int iy = iy0; iy < iy1; iy++) {
        const float gy0 = (float)iy * step;
        const float gy1 = (float)(iy + 1) * step;
        int n_row = r_liquids_clip_poly_axis(poly_pts, num_pts, 1, gy0, true, buf_a, 80);
        if (n_row < 3)
            continue;
        n_row = r_liquids_clip_poly_axis(buf_a, n_row, 1, gy1, false, buf_b, 80);
        if (n_row < 3)
            continue;

        for (int ix = ix0; ix < ix1; ix++) {
            const float gx0 = (float)ix * step;
            const float gx1 = (float)(ix + 1) * step;
            int n_cell = r_liquids_clip_poly_axis(buf_b, n_row, 0, gx0, true, buf_a, 80);
            if (n_cell < 3)
                continue;
            n_cell = r_liquids_clip_poly_axis(buf_a, n_cell, 0, gx1, false, buf_c, 80);
            if (n_cell < 3)
                continue;

            float area2 = 0.0f;
            for (int k = 1; k + 1 < n_cell; k++) {
                const float ux = buf_c[k][0] - buf_c[0][0];
                const float uy = buf_c[k][1] - buf_c[0][1];
                const float vx = buf_c[k + 1][0] - buf_c[0][0];
                const float vy = buf_c[k + 1][1] - buf_c[0][1];
                area2 += ux * vy - uy * vx;
            }
            if (fabsf(area2) < 0.25f)
                continue;

            uint32_t cell_v[80];
            for (int k = 0; k < n_cell; k++) {
                uint32_t found = UINT32_MAX;
                const int cx = (int)floorf(buf_c[k][0] * 8.0f);
                const int cy = (int)floorf(buf_c[k][1] * 8.0f);
                const int cz = (int)floorf(buf_c[k][2] * 8.0f);
                const int dx_off = ((buf_c[k][0] * 8.0f - (float)cx) < 0.5f) ? -1 : 1;
                const int dy_off = ((buf_c[k][1] * 8.0f - (float)cy) < 0.5f) ? -1 : 1;
                const int dz_off = ((buf_c[k][2] * 8.0f - (float)cz) < 0.5f) ? -1 : 1;
                const int xs[2] = { cx, cx + dx_off };
                const int ys[2] = { cy, cy + dy_off };
                const int zs[2] = { cz, cz + dz_off };
                for (int ox = 0; ox < 2 && found == UINT32_MAX; ox++) {
                    for (int oy = 0; oy < 2 && found == UINT32_MAX; oy++) {
                        for (int oz = 0; oz < 2 && found == UINT32_MAX; oz++) {
                            uint32_t h = ((uint32_t)xs[ox] * 73856093u) ^
                                         ((uint32_t)ys[oy] * 19349663u) ^
                                         ((uint32_t)zs[oz] * 83492791u);
                            uint32_t b = h & (R_LIQ_VHASH_SIZE - 1u);
                            for (int32_t vi = vhash_head[b]; vi >= 0; vi = vhash_next[vi]) {
                                if (fabsf(verts[vi].pos[0] - buf_c[k][0]) <= 0.0625f &&
                                    fabsf(verts[vi].pos[1] - buf_c[k][1]) <= 0.0625f &&
                                    fabsf(verts[vi].pos[2] - buf_c[k][2]) <= 0.0625f) {
                                    found = (uint32_t)vi;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (found == UINT32_MAX) {
                    if (vcnt >= vcap) {
                        uint32_t ncap = vcap * 2u;
                        r_liquid_subdiv_vert_t *nv = realloc(verts, (size_t)ncap * sizeof(*nv));
                        int32_t *nn = realloc(vhash_next, (size_t)ncap * sizeof(int32_t));
                        if (!nv || !nn) {
                            free(nv ? nv : verts);
                            free(nn ? nn : vhash_next);
                            free(vhash_head);
                            free(indices);
                            return false;
                        }
                        verts = nv;
                        vhash_next = nn;
                        vcap = ncap;
                    }
                    VectorCopy(buf_c[k], verts[vcnt].pos);
                    verts[vcnt].wave_weight = 0.0f;
                    uint32_t h = ((uint32_t)cx * 73856093u) ^
                                 ((uint32_t)cy * 19349663u) ^
                                 ((uint32_t)cz * 83492791u);
                    uint32_t b = h & (R_LIQ_VHASH_SIZE - 1u);
                    vhash_next[vcnt] = vhash_head[b];
                    vhash_head[b] = (int32_t)vcnt;
                    found = vcnt++;
                }
                cell_v[k] = found;
            }

            const uint32_t need_idx = (uint32_t)(n_cell - 2) * 3u;
            if (icnt + need_idx > icap) {
                uint32_t ncap = max(icap * 2u, icnt + need_idx);
                uint32_t *ni = realloc(indices, (size_t)ncap * sizeof(*ni));
                if (!ni) {
                    free(vhash_head);
                    free(vhash_next);
                    free(verts);
                    free(indices);
                    return false;
                }
                indices = ni;
                icap = ncap;
            }
            for (int k = 1; k + 1 < n_cell; k++) {
                if (cell_v[0] == cell_v[k] || cell_v[0] == cell_v[k + 1] ||
                    cell_v[k] == cell_v[k + 1])
                    continue;
                indices[icnt++] = cell_v[0];
                indices[icnt++] = cell_v[k];
                indices[icnt++] = cell_v[k + 1];
            }
        }
    }

    free(vhash_head);
    free(vhash_next);

    if (vcnt <= (uint32_t)num_pts || icnt < 3u) {
        free(verts);
        free(indices);
        return false;
    }

    for (uint32_t vi = 0; vi < vcnt; vi++) {
        verts[vi].wave_weight = r_liquids_vertex_wave_weight(
            verts[vi].pos, face_normal, poly_pts, num_pts,
            bsp, is_worldspawn, step);
    }

    out->verts = verts;
    out->num_verts = vcnt;
    out->indices = indices;
    out->num_indices = icnt;
    return true;
}

// Reuse the convex polygon clipper in the sheet's own (span, fall)
// plane. Retain the third component so a sloping face reconstructs
// exactly. Every original boundary stays pinned, including split faces.
bool R_Liquids_SubdivideFall(const vec3_t *points, int count, const vec3_t normal,
                            r_liquid_subdiv_mesh_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!points || !normal || count < 3 || count > 64 || !isfinite(normal[2]) ||
        fabsf(normal[2]) > .70f)
        return false;
    float len = sqrtf(normal[0]*normal[0] + normal[1]*normal[1]);
    if (!isfinite(len) || len < .01f)
        return false;
    float nx = normal[0]/len, ny = normal[1]/len;
    const vec3_t up = {0,0,1};
    vec3_t local[64];
    for (int i = 0; i < count; i++) {
        const float *p = points[i];
        for (int k = 0; k < 3; k++)
            if (!isfinite(p[k]) || fabsf(p[k]) > 1048576)
                return false;
        VectorSet(local[i], 3*(p[1]*nx - p[0]*ny), 3*p[2], p[0]*nx + p[1]*ny);
    }
    if (!R_Liquids_SubdividePoly(local, count, up, NULL, false, out))
        return false;
    for (uint32_t i = 0; i < out->num_verts; i++) {
        float *p = out->verts[i].pos;
        float span = p[0]/3, z = p[1]/3, offset = p[2];
        VectorSet(p, offset*nx-span*ny, offset*ny+span*nx, z);
    }
    // Keep the original fan as a prefix. A quality switch can now bypass
    // the deformed triangles without rebuilding the world vertex buffer.
    size_t total = (size_t)out->num_verts + count;
    if (out->num_indices < (uint32_t)(count-2)*3) {
        R_Liquids_FreeSubdivMesh(out);
        return false;
    }
    r_liquid_subdiv_vert_t *verts = realloc(out->verts, total * sizeof(*verts));
    if (!verts) {
        R_Liquids_FreeSubdivMesh(out);
        return false;
    }
    memmove(verts+count, verts, out->num_verts * sizeof(*verts));
    for (int i = 0; i < count; i++) {
        VectorCopy(points[i], verts[i].pos);
        verts[i].wave_weight = 0;
    }
    for (uint32_t i = 0; i < out->num_indices; i++)
        out->indices[i] += count;
    out->verts = verts;
    out->num_verts = (uint32_t)total;
    return true;
}

void R_Liquids_FreeSubdivMesh(r_liquid_subdiv_mesh_t *mesh)
{
    if (!mesh)
        return;
    free(mesh->verts);
    free(mesh->indices);
    memset(mesh, 0, sizeof(*mesh));
}

void R_Liquids_EnsureCameraUnderwaterVolume(const bsp_t *bsp, const vec3_t vieworg,
                                            bool submerged)
{
    if (!bsp || !bsp->nodes || !vieworg)
        return;

    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, vieworg);
    const int contents = leaf ? leaf->contents[0] : 0;
    if (!submerged && !(contents & MASK_WATER))
        return;

    /* Check if an existing visible volume already covers the camera XY/Z */
    for (int i = 0; i < r_visible_volume_count; ++i) {
        const r_liquid_volume_t *v = &r_visible_volumes[i];
        if (vieworg[0] >= v->mins[0] - 16.0f && vieworg[0] <= v->maxs[0] + 16.0f &&
            vieworg[1] >= v->mins[1] - 16.0f && vieworg[1] <= v->maxs[1] + 16.0f &&
            vieworg[2] <= v->maxs[2] + 8.0f && vieworg[2] >= v->mins[2]) {
            return;
        }
    }

    r_liquid_type_t type = R_LIQUID_TYPE_WATER;
    if (contents & CONTENTS_LAVA)
        type = R_LIQUID_TYPE_LAVA;
    else if (contents & CONTENTS_SLIME)
        type = R_LIQUID_TYPE_SLIME;
    if (type == R_LIQUID_TYPE_LAVA)
        return;

    /* Walk upward to estimate the overhead water surface Z */
    float surf_z = vieworg[2] + 96.0f;
    for (float dz = 4.0f; dz <= 512.0f; dz += 8.0f) {
        vec3_t p = { vieworg[0], vieworg[1], vieworg[2] + dz };
        const mleaf_t *pl = BSP_PointLeaf(bsp->nodes, p);
        if (!pl || !(pl->contents[0] & MASK_WATER)) {
            surf_z = vieworg[2] + dz - 2.0f;
            break;
        }
    }

    vec3_t mins = { vieworg[0] - 1024.0f, vieworg[1] - 1024.0f, surf_z - 512.0f };
    vec3_t maxs = { vieworg[0] + 1024.0f, vieworg[1] + 1024.0f, surf_z };
    R_Liquids_AddVisibleVolume(mins, maxs, type, false);
}

bool R_Liquids_InvertMat4(const float m[16], float out_inv[16])
{
    if (!m || !out_inv)
        return false;

    double inv[16];
    inv[0] = (double)m[5]  * m[10] * m[15] - (double)m[5]  * m[11] * m[14] -
             (double)m[9]  * m[6]  * m[15] + (double)m[9]  * m[7]  * m[14] +
             (double)m[13] * m[6]  * m[11] - (double)m[13] * m[7]  * m[10];
    inv[4] = -(double)m[4]  * m[10] * m[15] + (double)m[4]  * m[11] * m[14] +
              (double)m[8]  * m[6]  * m[15] - (double)m[8]  * m[7]  * m[14] -
              (double)m[12] * m[6]  * m[11] + (double)m[12] * m[7]  * m[10];
    inv[8] = (double)m[4]  * m[9]  * m[15] - (double)m[4]  * m[11] * m[13] -
             (double)m[8]  * m[5]  * m[15] + (double)m[8]  * m[7]  * m[13] +
             (double)m[12] * m[5]  * m[11] - (double)m[12] * m[7]  * m[9];
    inv[12] = -(double)m[4]  * m[9]  * m[14] + (double)m[4]  * m[10] * m[13] +
               (double)m[8]  * m[5]  * m[14] - (double)m[8]  * m[6]  * m[13] -
               (double)m[12] * m[5]  * m[10] + (double)m[12] * m[6]  * m[9];

    inv[1] = -(double)m[1]  * m[10] * m[15] + (double)m[1]  * m[11] * m[14] +
              (double)m[9]  * m[2]  * m[15] - (double)m[9]  * m[3]  * m[14] -
              (double)m[13] * m[2]  * m[11] + (double)m[13] * m[3]  * m[10];
    inv[5] = (double)m[0]  * m[10] * m[15] - (double)m[0]  * m[11] * m[14] -
             (double)m[8]  * m[2]  * m[15] + (double)m[8]  * m[3]  * m[14] +
             (double)m[12] * m[2]  * m[11] - (double)m[12] * m[3]  * m[10];
    inv[9] = -(double)m[0]  * m[9]  * m[15] + (double)m[0]  * m[11] * m[13] +
              (double)m[8]  * m[1]  * m[15] - (double)m[8]  * m[3]  * m[13] -
              (double)m[12] * m[1]  * m[11] + (double)m[12] * m[3]  * m[9];
    inv[13] = (double)m[0]  * m[9]  * m[14] - (double)m[0]  * m[10] * m[13] -
              (double)m[8]  * m[1]  * m[14] + (double)m[8]  * m[2]  * m[13] +
              (double)m[12] * m[1]  * m[10] - (double)m[12] * m[2]  * m[9];

    inv[2] = (double)m[1]  * m[6] * m[15] - (double)m[1]  * m[7] * m[14] -
             (double)m[5]  * m[2] * m[15] + (double)m[5]  * m[3] * m[14] +
             (double)m[13] * m[2] * m[7]  - (double)m[13] * m[3] * m[6];
    inv[6] = -(double)m[0]  * m[6] * m[15] + (double)m[0]  * m[7] * m[14] +
              (double)m[4]  * m[2] * m[15] - (double)m[4]  * m[3] * m[14] -
              (double)m[12] * m[2] * m[7]  + (double)m[12] * m[3] * m[6];
    inv[10] = (double)m[0]  * m[5] * m[15] - (double)m[0]  * m[7] * m[13] -
              (double)m[4]  * m[1] * m[15] + (double)m[4]  * m[3] * m[13] +
              (double)m[12] * m[1] * m[7]  - (double)m[12] * m[3] * m[5];
    inv[14] = -(double)m[0]  * m[5] * m[14] + (double)m[0]  * m[6] * m[13] +
               (double)m[4]  * m[1] * m[14] - (double)m[4]  * m[2] * m[13] -
               (double)m[12] * m[1] * m[6]  + (double)m[12] * m[2] * m[5];

    inv[3] = -(double)m[1] * m[6] * m[11] + (double)m[1] * m[7] * m[10] +
              (double)m[5] * m[2] * m[11] - (double)m[5] * m[3] * m[10] -
              (double)m[9] * m[2] * m[7]  + (double)m[9] * m[3] * m[6];
    inv[7] = (double)m[0] * m[6] * m[11] - (double)m[0] * m[7] * m[10] -
             (double)m[4] * m[2] * m[11] + (double)m[4] * m[3] * m[10] +
             (double)m[8] * m[2] * m[7]  - (double)m[8] * m[3] * m[6];
    inv[11] = -(double)m[0] * m[5] * m[11] + (double)m[0] * m[7] * m[9] +
               (double)m[4] * m[1] * m[11] - (double)m[4] * m[3] * m[9] -
               (double)m[8] * m[1] * m[7]  + (double)m[8] * m[3] * m[5];
    inv[15] = (double)m[0] * m[5] * m[10] - (double)m[0] * m[6] * m[9] -
              (double)m[4] * m[1] * m[10] + (double)m[4] * m[2] * m[9] +
              (double)m[8] * m[1] * m[6]  - (double)m[8] * m[2] * m[5];

    double det = (double)m[0] * inv[0] + (double)m[1] * inv[4] +
                 (double)m[2] * inv[8] + (double)m[3] * inv[12];
    if (fabs(det) < 1e-12)
        return false;

    const double inv_det = 1.0 / det;
    for (int i = 0; i < 16; ++i)
        out_inv[i] = (float)(inv[i] * inv_det);
    return true;
}
