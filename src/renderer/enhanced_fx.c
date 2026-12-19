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

#include "renderer/enhanced_fx.h"
#include "common/common.h"
#include "common/cvar.h"
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/cmd.h"
#include "renderer/asset_residency.h"
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef FNTECH2_JOBS_TEST_ONLY
/* Primary archived tiered cvar + orthogonal user toggles */
static cvar_t *r_effects_quality_cv;
static cvar_t *r_effects_gore_cv;
static cvar_t *r_effects_gore_lifetime_cv;
static cvar_t *r_team_weapon_colors_cv;

/* Non-archived Q2REX compatibility bridges (never fight r_effects_quality) */
static cvar_t *r_enhanced_effects_cv;
static cvar_t *r_enhanced_effects_gore_cv;
static cvar_t *r_enhanced_effects_gore_lifetime_cv;
static cvar_t *r_enhanced_effects_softness_cv;
static cvar_t *r_enhanced_effects_lighting_cv;
static cvar_t *r_enhanced_effects_physics_cv;
static cvar_t *r_enhanced_effects_density_cv;

static int r_fx_synced_quality_mod = -1;
static int r_fx_leg_level_mod = 0;
static int r_fx_leg_gore_mod = 0;
static int r_fx_leg_gore_life_mod = 0;
static int r_fx_leg_softness_mod = 0;
static int r_fx_leg_lighting_mod = 0;
static int r_fx_leg_physics_mod = 0;
static int r_fx_leg_density_mod = 0;
static int r_fx_last_quality = R_FX_QUALITY_DEFAULT;
static int r_fx_last_gore = 1;
static bool r_fx_cmds_registered = false;
#endif

static r_fx_build_batch_fn_t   r_fx_batch_builder = NULL;
static r_fx_state_changed_fn_t r_fx_quality_cb = NULL;
static r_fx_state_changed_fn_t r_fx_gore_cb = NULL;
static r_fx_clear_fn_t         r_fx_clear_cb = NULL;

static float r_fx_vm_fov_x = 0.0f;
static float r_fx_vm_fov_y = 0.0f;
static bool  r_fx_has_vm_fov = false;

static r_fx_telemetry_t r_fx_telemetry;

static float r_fx_clamp_finite(float v, float lo, float hi, float fallback)
{
    if (!isfinite(v))
        return fallback;
    return Q_clipf(v, lo, hi);
}

static bool r_fx_is_32bit_host(void)
{
    return sizeof(void *) <= 4u;
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static void r_fx_sync_legacy_baselines(void)
{
    r_fx_synced_quality_mod = r_effects_quality_cv ? r_effects_quality_cv->modified_count : 0;
    r_fx_leg_level_mod = r_enhanced_effects_cv ? r_enhanced_effects_cv->modified_count : 0;
    r_fx_leg_gore_mod = r_enhanced_effects_gore_cv ? r_enhanced_effects_gore_cv->modified_count : 0;
    r_fx_leg_gore_life_mod = r_enhanced_effects_gore_lifetime_cv ? r_enhanced_effects_gore_lifetime_cv->modified_count : 0;
    r_fx_leg_softness_mod = r_enhanced_effects_softness_cv ? r_enhanced_effects_softness_cv->modified_count : 0;
    r_fx_leg_lighting_mod = r_enhanced_effects_lighting_cv ? r_enhanced_effects_lighting_cv->modified_count : 0;
    r_fx_leg_physics_mod = r_enhanced_effects_physics_cv ? r_enhanced_effects_physics_cv->modified_count : 0;
    r_fx_leg_density_mod = r_enhanced_effects_density_cv ? r_enhanced_effects_density_cv->modified_count : 0;
}

static void r_fx_quality_changed(cvar_t *self)
{
    int next_q = self ? Q_clip(self->integer, R_FX_QUALITY_MIN, R_FX_QUALITY_MAX) : 0;
    int prev_q = r_fx_last_quality;
    r_fx_last_quality = next_q;
    r_fx_sync_legacy_baselines();
    if (next_q == R_FX_QUALITY_CLASSIC) {
        R_EnhancedFX_Atlas_Shutdown();
        R_Decals_FallbackToLegacyAtlas();
        r_fx_telemetry.atlas_ram_bytes = 0;
        r_fx_telemetry.atlas_vram_bytes = 0;
    }
    if (r_fx_quality_cb && prev_q != next_q) {
        r_fx_quality_cb(prev_q, next_q);
    }
}

static void r_fx_gore_changed(cvar_t *self)
{
    int next_g = (self && self->integer != 0) ? 1 : 0;
    int prev_g = r_fx_last_gore;
    r_fx_last_gore = next_g;
    if (r_enhanced_effects_gore_cv)
        r_fx_leg_gore_mod = r_enhanced_effects_gore_cv->modified_count;
    if (r_fx_gore_cb && prev_g != next_g) {
        r_fx_gore_cb(prev_g, next_g);
    }
}

static void r_fx_legacy_level_changed(cvar_t *self)
{
    if (!self || !r_effects_quality_cv)
        return;
    /* Q2REX r_enhanced_effects 0..3 maps directly into r_effects_quality 0..3 (or 4). */
    int q = Q_clip(self->integer, R_FX_QUALITY_MIN, R_FX_QUALITY_MAX);
    if (r_effects_quality_cv->integer != q) {
        Cvar_SetInteger(r_effects_quality_cv, q, FROM_CODE);
    }
}

static void r_fx_legacy_gore_changed(cvar_t *self)
{
    if (!self || !r_effects_gore_cv)
        return;
    int g = self->integer != 0 ? 1 : 0;
    if (r_effects_gore_cv->integer != g) {
        Cvar_SetInteger(r_effects_gore_cv, g, FROM_CODE);
    }
}

static void r_fx_legacy_gore_life_changed(cvar_t *self)
{
    if (!self || !r_effects_gore_lifetime_cv)
        return;
    float v = r_fx_clamp_finite(self->value, 5.0f, 600.0f, 60.0f);
    if (fabsf(r_effects_gore_lifetime_cv->value - v) > 0.01f) {
        Cvar_SetValue(r_effects_gore_lifetime_cv, v, FROM_CODE);
    }
}

static void R_EnhancedFX_Stats_f(void)
{
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    static const char *const k_names[] = { "Classic", "Low", "Medium", "High", "Ultra" };
    Com_Printf("Enhanced Effects: quality=%d (%s) gore=%d lifetime=%.0fs team_colors=%d\n",
               cfg.quality, k_names[Q_clip(cfg.quality, 0, 4)],
               cfg.gore_enabled ? 1 : 0, cfg.gore_lifetime,
               cfg.team_weapon_colors ? 1 : 0);
    Com_Printf("  Caps: particles=%u ribbons=%u distort=%u traces/tick=%u blood_decals=%u\n",
               cfg.max_particles, cfg.max_ribbons, cfg.max_distort_instances,
               cfg.max_traces_per_tick, cfg.max_blood_decals);
    Com_Printf("  Active: particles=%u ribbons=%u blood_decals=%u traces=%u\n",
               r_fx_telemetry.active_particles, r_fx_telemetry.active_ribbons,
               r_fx_telemetry.active_blood_decals, r_fx_telemetry.last_traces_used);
    Com_Printf("  Submitted: fx=%u distort=%u blood_verts=%u | Atlas RAM=%.2f MiB VRAM=%.2f MiB\n",
               r_fx_telemetry.submitted_fx_instances,
               r_fx_telemetry.submitted_distort_instances,
               r_fx_telemetry.submitted_blood_verts,
               (double)r_fx_telemetry.atlas_ram_bytes / (1024.0 * 1024.0),
               (double)r_fx_telemetry.atlas_vram_bytes / (1024.0 * 1024.0));
}

static void R_EnhancedFX_Clear_f(void)
{
    if (r_fx_clear_cb) {
        r_fx_clear_cb();
    }
    Com_Printf("Enhanced Effects pools cleared.\n");
}
#endif

#ifndef FNTECH2_JOBS_TEST_ONLY
static bool               r_fx_cfg_cache_valid;
static uint32_t           r_fx_cfg_cache_stamp;
static r_effects_config_t r_fx_cfg_cache;
#endif

void R_EnhancedFX_Init(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_fx_cfg_cache_valid = false;
    r_effects_quality_cv = Cvar_Get("r_effects_quality", "2", CVAR_ARCHIVE);
    r_effects_quality_cv->changed = r_fx_quality_changed;

    r_effects_gore_cv = Cvar_Get("r_effects_gore", "1", CVAR_ARCHIVE);
    r_effects_gore_cv->changed = r_fx_gore_changed;

    r_effects_gore_lifetime_cv = Cvar_Get("r_effects_gore_lifetime", "60", CVAR_ARCHIVE);
    r_team_weapon_colors_cv = Cvar_Get("r_team_weapon_colors", "0", CVAR_ARCHIVE);

    /* Non-archived Q2REX compatibility bridges */
    r_enhanced_effects_cv = Cvar_Get("r_enhanced_effects", "2", 0);
    r_enhanced_effects_cv->changed = r_fx_legacy_level_changed;
    r_enhanced_effects_gore_cv = Cvar_Get("r_enhanced_effects_gore", "1", 0);
    r_enhanced_effects_gore_cv->changed = r_fx_legacy_gore_changed;
    r_enhanced_effects_gore_lifetime_cv = Cvar_Get("r_enhanced_effects_gore_lifetime", "60", 0);
    r_enhanced_effects_gore_lifetime_cv->changed = r_fx_legacy_gore_life_changed;
    r_enhanced_effects_softness_cv = Cvar_Get("r_enhanced_effects_softness", "1", 0);
    r_enhanced_effects_lighting_cv = Cvar_Get("r_enhanced_effects_lighting", "1", 0);
    r_enhanced_effects_physics_cv = Cvar_Get("r_enhanced_effects_physics", "1", 0);
    r_enhanced_effects_density_cv = Cvar_Get("r_enhanced_effects_density", "1", 0);

    r_fx_last_quality = Q_clip(r_effects_quality_cv->integer, R_FX_QUALITY_MIN, R_FX_QUALITY_MAX);
    r_fx_last_gore = r_effects_gore_cv->integer != 0 ? 1 : 0;
    r_fx_sync_legacy_baselines();

    if (!r_fx_cmds_registered) {
        Cmd_AddCommand("fx_stats", R_EnhancedFX_Stats_f);
        Cmd_AddCommand("fx_clear", R_EnhancedFX_Clear_f);
        r_fx_cmds_registered = true;
    }
#endif
    memset(&r_fx_telemetry, 0, sizeof(r_fx_telemetry));
    r_fx_has_vm_fov = false;
}

void R_EnhancedFX_Shutdown(void)
{
    R_EnhancedFX_Atlas_Shutdown();
    memset(&r_fx_telemetry, 0, sizeof(r_fx_telemetry));
    r_fx_has_vm_fov = false;
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_fx_cfg_cache_valid = false;
    if (r_fx_cmds_registered) {
        Cmd_RemoveCommand("fx_stats");
        Cmd_RemoveCommand("fx_clear");
        r_fx_cmds_registered = false;
    }
#endif
}

void R_EnhancedFX_ResetMap(void)
{
    if (r_fx_clear_cb) {
        r_fx_clear_cb();
    }
    r_fx_telemetry.active_particles = 0;
    r_fx_telemetry.active_ribbons = 0;
    r_fx_telemetry.active_blood_decals = 0;
    r_fx_telemetry.submitted_fx_instances = 0;
    r_fx_telemetry.submitted_distort_instances = 0;
    r_fx_telemetry.submitted_blood_verts = 0;
    r_fx_telemetry.last_traces_used = 0;
}

void R_EnhancedFX_BuildQualityConfig(int quality,
                                     bool gore_enabled,
                                     float gore_lifetime,
                                     bool team_weapon_colors,
                                     bool is_32bit,
                                     r_effects_config_t *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));
    const int q = Q_clip(quality, R_FX_QUALITY_MIN, R_FX_QUALITY_MAX);
    out->quality = q;
    out->gore_lifetime = r_fx_clamp_finite(gore_lifetime, 5.0f, 600.0f, 60.0f);
    out->team_weapon_colors = team_weapon_colors;
    out->softness_scale = 1.0f;

    if (q == R_FX_QUALITY_CLASSIC) {
        out->enabled = false;
        out->gore_enabled = false;
        out->density_scale = 0.0f;
        return;
    }

    out->enabled = true;
    out->gore_enabled = gore_enabled;
    out->lighting_enabled = true;

    /* Atlas dimensions auto-scaled for 32-bit VA safety */
    out->fx_atlas_dim = is_32bit ? 512 : 1024;
    out->gore_atlas_dim = is_32bit ? 512 : 1024;
    out->decal_atlas_dim = is_32bit ? 512 : 1024;
    out->blood_atlas_dim = (q >= R_FX_QUALITY_ULTRA && !is_32bit) ? 2048 : 1024;

    switch (q) {
    case R_FX_QUALITY_LOW:
        out->lighting_tier = 0;
        out->physics_enabled = false;
        out->distortion_enabled = false;
        out->distortion_chromatic = false;
        out->bloom_mrt_enabled = false;
        out->volumetric_fog_enabled = false;
        out->shadow_occlusion_enabled = false;
        out->dynamic_gi_enabled = false;
        out->ibl_blood_enabled = false;
        out->rain_dilution_enabled = false;
        out->parallel_sim_enabled = false;
        out->density_scale = 0.50f;
        out->max_particles = 2048u;
        out->max_ribbons = 128u;
        out->max_distort_instances = 0u;
        out->max_traces_per_tick = 0u;
        out->max_blood_decals = 192u;
        out->max_blood_decals_per_tick = 2u;
        break;

    case R_FX_QUALITY_MEDIUM:
        out->lighting_tier = 1;
        out->physics_enabled = true;
        out->distortion_enabled = true;
        out->distortion_chromatic = false;
        out->bloom_mrt_enabled = true;
        out->volumetric_fog_enabled = false;
        out->shadow_occlusion_enabled = false;
        out->dynamic_gi_enabled = false;
        out->ibl_blood_enabled = false;
        out->rain_dilution_enabled = false;
        out->parallel_sim_enabled = false;
        out->density_scale = 0.78f;
        out->max_particles = 4096u;
        out->max_ribbons = 256u;
        out->max_distort_instances = 512u;
        out->max_traces_per_tick = 64u;
        out->max_blood_decals = 384u;
        out->max_blood_decals_per_tick = 3u;
        break;

    case R_FX_QUALITY_HIGH:
        out->lighting_tier = 2;
        out->physics_enabled = true;
        out->distortion_enabled = true;
        out->distortion_chromatic = true;
        out->bloom_mrt_enabled = true;
        out->volumetric_fog_enabled = true;
        out->shadow_occlusion_enabled = false;
        out->dynamic_gi_enabled = false;
        out->ibl_blood_enabled = true;
        out->rain_dilution_enabled = false;
        out->parallel_sim_enabled = true;
        out->density_scale = 1.00f;
        out->max_particles = 8192u;
        out->max_ribbons = 512u;
        out->max_distort_instances = 1024u;
        out->max_traces_per_tick = 160u;
        out->max_blood_decals = 768u;
        out->max_blood_decals_per_tick = 5u;
        break;

    case R_FX_QUALITY_ULTRA:
    default:
        out->lighting_tier = 3;
        out->physics_enabled = true;
        out->distortion_enabled = true;
        out->distortion_chromatic = true;
        out->bloom_mrt_enabled = true;
        out->volumetric_fog_enabled = true;
        out->shadow_occlusion_enabled = true;
        out->dynamic_gi_enabled = true;
        out->ibl_blood_enabled = true;
        out->rain_dilution_enabled = true;
        out->parallel_sim_enabled = true;
        out->density_scale = is_32bit ? 1.05f : 1.25f;
        out->max_particles = is_32bit ? 8192u : R_FX_MAX_GPU_INSTANCES;
        out->max_ribbons = is_32bit ? 512u : 1024u;
        out->max_distort_instances = is_32bit ? 1024u : R_FX_MAX_GPU_DISTORT;
        out->max_traces_per_tick = is_32bit ? 160u : 256u;
        out->max_blood_decals = is_32bit ? 768u : 1536u;
        out->max_blood_decals_per_tick = is_32bit ? 6u : 10u;
        break;
    }

    if (!gore_enabled) {
        out->gore_atlas_dim = 0;
        out->blood_atlas_dim = 0;
        out->max_blood_decals = 0u;
        out->max_blood_decals_per_tick = 0u;
        out->ibl_blood_enabled = false;
        out->rain_dilution_enabled = false;
    }
}

int R_EnhancedFX_GetQuality(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_effects_quality_cv)
        return R_FX_QUALITY_CLASSIC;
    if (r_effects_quality_cv->modified_count != r_fx_synced_quality_mod)
        r_fx_sync_legacy_baselines();
    return Q_clip(r_effects_quality_cv->integer, R_FX_QUALITY_MIN, R_FX_QUALITY_MAX);
#else
    return R_FX_QUALITY_CLASSIC;
#endif
}

bool R_EnhancedFX_IsEnabled(void)
{
    return R_EnhancedFX_GetQuality() > R_FX_QUALITY_CLASSIC;
}

bool R_EnhancedFX_GoreEnabled(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!R_EnhancedFX_IsEnabled())
        return false;
    return !r_effects_gore_cv || (r_effects_gore_cv->integer != 0);
#else
    return false;
#endif
}

float R_EnhancedFX_GoreLifetime(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_effects_gore_lifetime_cv)
        return 60.0f;
    return r_fx_clamp_finite(r_effects_gore_lifetime_cv->value, 5.0f, 600.0f, 60.0f);
#else
    return 60.0f;
#endif
}

bool R_EnhancedFX_TeamWeaponColors(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    return r_team_weapon_colors_cv && (r_team_weapon_colors_cv->integer != 0);
#else
    return false;
#endif
}

void R_EnhancedFX_GetConfig(r_effects_config_t *out)
{
    if (!out)
        return;

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_effects_quality_cv && r_effects_quality_cv->modified_count != r_fx_synced_quality_mod)
        r_fx_sync_legacy_baselines();
    const uint32_t stamp = R_EnhancedFX_ConfigStamp();
    if (r_fx_cfg_cache_valid && r_fx_cfg_cache_stamp == stamp) {
        *out = r_fx_cfg_cache;
        return;
    }

    int q = R_EnhancedFX_GetQuality();
    bool gore = !r_effects_gore_cv || (r_effects_gore_cv->integer != 0);
    float gore_life = R_EnhancedFX_GoreLifetime();
    bool team_col = R_EnhancedFX_TeamWeaponColors();
    R_EnhancedFX_BuildQualityConfig(q, gore, gore_life, team_col, r_fx_is_32bit_host(), out);

    if (out->enabled) {
        /* Honor explicit Q2REX bridge overrides only if modified after r_effects_quality */
        if (r_enhanced_effects_softness_cv &&
            r_enhanced_effects_softness_cv->modified_count != r_fx_leg_softness_mod) {
            out->softness_scale = r_fx_clamp_finite(r_enhanced_effects_softness_cv->value, 0.0f, 2.0f, 1.0f);
        }
        if (r_enhanced_effects_lighting_cv &&
            r_enhanced_effects_lighting_cv->modified_count != r_fx_leg_lighting_mod) {
            out->lighting_enabled = (r_enhanced_effects_lighting_cv->integer != 0);
        }
        if (r_enhanced_effects_physics_cv &&
            r_enhanced_effects_physics_cv->modified_count != r_fx_leg_physics_mod) {
            out->physics_enabled = (r_enhanced_effects_physics_cv->integer != 0);
            if (!out->physics_enabled)
                out->max_traces_per_tick = 0u;
        }
        if (r_enhanced_effects_density_cv &&
            r_enhanced_effects_density_cv->modified_count != r_fx_leg_density_mod) {
            float mul = r_fx_clamp_finite(r_enhanced_effects_density_cv->value, 0.25f, 2.0f, 1.0f);
            out->density_scale = Q_clipf(out->density_scale * mul, 0.20f, 2.0f);
        }
    }

    r_fx_cfg_cache = *out;
    r_fx_cfg_cache_stamp = stamp;
    r_fx_cfg_cache_valid = true;
#else
    R_EnhancedFX_BuildQualityConfig(R_FX_QUALITY_CLASSIC, false, 60.0f, false, r_fx_is_32bit_host(), out);
#endif
}

uint32_t R_EnhancedFX_ConfigStamp(void)
{
    uint32_t stamp = 0x811c9dc5u;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_effects_quality_cv)
        stamp ^= (uint32_t)r_effects_quality_cv->modified_count * 2654435761u;
    if (r_effects_gore_cv)
        stamp ^= (uint32_t)r_effects_gore_cv->modified_count * 2246822519u;
    if (r_effects_gore_lifetime_cv)
        stamp ^= (uint32_t)r_effects_gore_lifetime_cv->modified_count * 3266489917u;
    if (r_team_weapon_colors_cv)
        stamp ^= (uint32_t)r_team_weapon_colors_cv->modified_count * 668265263u;
    if (r_enhanced_effects_softness_cv)
        stamp ^= (uint32_t)r_enhanced_effects_softness_cv->modified_count * 374761393u;
    if (r_enhanced_effects_lighting_cv)
        stamp ^= (uint32_t)r_enhanced_effects_lighting_cv->modified_count * 1597334677u;
    if (r_enhanced_effects_physics_cv)
        stamp ^= (uint32_t)r_enhanced_effects_physics_cv->modified_count * 2869860233u;
    if (r_enhanced_effects_density_cv)
        stamp ^= (uint32_t)r_enhanced_effects_density_cv->modified_count * 3812015801u;
#endif
    return stamp;
}

void R_EnhancedFX_SetBatchBuilder(r_fx_build_batch_fn_t fn)
{
    r_fx_batch_builder = fn;
}

void R_EnhancedFX_SetQualityChangedCallback(r_fx_state_changed_fn_t fn)
{
    r_fx_quality_cb = fn;
}

void R_EnhancedFX_SetGoreChangedCallback(r_fx_state_changed_fn_t fn)
{
    r_fx_gore_cb = fn;
}

void R_EnhancedFX_SetClearCallback(r_fx_clear_fn_t fn)
{
    r_fx_clear_cb = fn;
}

void R_EnhancedFX_SetViewModelFov(float fov_x, float fov_y)
{
    if (isfinite(fov_x) && isfinite(fov_y) && fov_x > 1.0f && fov_y > 1.0f) {
        r_fx_vm_fov_x = Q_clipf(fov_x, 20.0f, 160.0f);
        r_fx_vm_fov_y = Q_clipf(fov_y, 20.0f, 160.0f);
        r_fx_has_vm_fov = true;
    } else {
        r_fx_has_vm_fov = false;
    }
}

bool R_EnhancedFX_GetViewModelFov(float *out_fov_x, float *out_fov_y)
{
    if (!r_fx_has_vm_fov)
        return false;
    if (out_fov_x)
        *out_fov_x = r_fx_vm_fov_x;
    if (out_fov_y)
        *out_fov_y = r_fx_vm_fov_y;
    return true;
}

void R_EnhancedFX_BuildViewBatch(const refdef_t *fd,
                                 float z_near, float z_far,
                                 int view_index, bool is_mirror_subview,
                                 r_fx_frame_batch_t *out_batch)
{
    if (!out_batch)
        return;
    memset(out_batch, 0, sizeof(*out_batch));

    if (!fd || !r_fx_batch_builder || !R_EnhancedFX_IsEnabled() ||
        (fd->rdflags & RDF_NOWORLDMODEL)) {
        return;
    }

    r_fx_view_frustum_t frust;
    memset(&frust, 0, sizeof(frust));
    VectorCopy(fd->vieworg, frust.origin);
    AngleVectors(fd->viewangles, frust.forward, frust.right, frust.up);
    frust.tan_half_fov_x = tanf(DEG2RAD(Q_clipf(fd->fov_x, 10.0f, 170.0f) * 0.5f));
    frust.tan_half_fov_y = tanf(DEG2RAD(Q_clipf(fd->fov_y, 10.0f, 170.0f) * 0.5f));
    frust.near_z = max(z_near, 0.5f);
    frust.far_z = max(z_far, 64.0f);
    frust.viewport_height = (float)max(fd->height, 1);
    frust.time_seconds = fd->time;
    frust.view_index = view_index;
    frust.is_mirror_subview = is_mirror_subview;

    r_fx_batch_builder(&frust, out_batch);
    if (r_fx_has_vm_fov) {
        out_batch->viewmodel_fov_x = r_fx_vm_fov_x;
        out_batch->viewmodel_fov_y = r_fx_vm_fov_y;
        out_batch->has_viewmodel_fov = true;
    } else {
        out_batch->viewmodel_fov_x = fd->fov_x;
        out_batch->viewmodel_fov_y = fd->fov_y;
        out_batch->has_viewmodel_fov = false;
    }
}

void R_EnhancedFX_UpdateSimStats(uint32_t active_particles,
                                 uint32_t active_ribbons,
                                 uint32_t active_blood_decals,
                                 uint32_t last_traces_used)
{
    r_fx_telemetry.quality = R_EnhancedFX_GetQuality();
    r_fx_telemetry.active_particles = active_particles;
    r_fx_telemetry.active_ribbons = active_ribbons;
    r_fx_telemetry.active_blood_decals = active_blood_decals;
    r_fx_telemetry.last_traces_used = last_traces_used;
    r_fx_telemetry.atlas_ram_bytes = R_EnhancedFX_Atlas_GetRamBytes();
}

void R_EnhancedFX_UpdateRenderStats(uint32_t fx_instances,
                                    uint32_t distort_instances,
                                    uint32_t blood_verts,
                                    float gpu_fx_ms,
                                    float gpu_distort_ms,
                                    float gpu_blood_ms)
{
    r_fx_telemetry.submitted_fx_instances = fx_instances;
    r_fx_telemetry.submitted_distort_instances = distort_instances;
    r_fx_telemetry.submitted_blood_verts = blood_verts;
    r_fx_telemetry.gpu_fx_ms = gpu_fx_ms;
    r_fx_telemetry.gpu_distort_ms = gpu_distort_ms;
    r_fx_telemetry.gpu_blood_ms = gpu_blood_ms;
}

void R_EnhancedFX_UpdatePassStat(int pass_kind, uint32_t count, float ms)
{
    if (pass_kind == 0) {
        r_fx_telemetry.submitted_fx_instances = count;
        r_fx_telemetry.gpu_fx_ms = ms;
    } else if (pass_kind == 1) {
        r_fx_telemetry.submitted_distort_instances = count;
        r_fx_telemetry.gpu_distort_ms = ms;
    } else if (pass_kind == 2) {
        r_fx_telemetry.submitted_blood_verts = count;
        r_fx_telemetry.gpu_blood_ms = ms;
    }
}

void R_EnhancedFX_ReportAtlasVram(uint64_t vram_bytes)
{
    r_fx_telemetry.atlas_vram_bytes = vram_bytes;
}

void R_EnhancedFX_GetTelemetry(r_fx_telemetry_t *out)
{
    if (!out)
        return;
    r_fx_telemetry.quality = R_EnhancedFX_GetQuality();
    r_fx_telemetry.atlas_ram_bytes = R_EnhancedFX_Atlas_GetRamBytes();
    *out = r_fx_telemetry;
}

size_t R_EnhancedFX_FormatTelemetryJson(char *buf, size_t buf_size)
{
    if (!buf || buf_size == 0)
        return 0;

    r_fx_telemetry_t t;
    R_EnhancedFX_GetTelemetry(&t);
    int n = Q_snprintf(
        buf, buf_size,
        "\"enhanced_fx\":{\"quality\":%d,\"active_particles\":%u,\"active_ribbons\":%u,"
        "\"active_blood_decals\":%u,\"fx_instances\":%u,\"distort_instances\":%u,"
        "\"blood_verts\":%u,\"traces_used\":%u,\"atlas_ram_bytes\":%llu,"
        "\"atlas_vram_bytes\":%llu,\"gpu_fx_ms\":%.3f,\"gpu_distort_ms\":%.3f,"
        "\"gpu_blood_ms\":%.3f}",
        t.quality, t.active_particles, t.active_ribbons,
        t.active_blood_decals, t.submitted_fx_instances,
        t.submitted_distort_instances, t.submitted_blood_verts,
        t.last_traces_used,
        (unsigned long long)t.atlas_ram_bytes,
        (unsigned long long)t.atlas_vram_bytes,
        (double)t.gpu_fx_ms, (double)t.gpu_distort_ms, (double)t.gpu_blood_ms);
    if (n < 0)
        return 0;
    return (size_t)min((size_t)n, buf_size - 1);
}
