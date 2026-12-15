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

#include "renderer/volumetrics.h"
#include "renderer/asset_residency.h"
#include "renderer/fog_params.h"
#include "common/common.h"
#include "common/cvar.h"
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/files.h"
#include "common/sidecar_pkg.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const r_vol_grid_spec_t k_vol_grid_specs[R_VOL_QUALITY_COUNT] = {
    {  80u, 45u,  48u,  8u, "low"    },
    { 120u, 68u,  64u, 12u, "medium" },
    { 160u, 90u,  96u, 14u, "high"   },
    { 160u, 90u, 128u, 16u, "ultra"  },
};

/* Shared cvars (read directly by both OpenGL and Vulkan backends) */
static cvar_t *r_volumetrics;
static cvar_t *r_volumetric_quality;
static cvar_t *r_volumetric_density;
static cvar_t *r_volumetric_intensity;
static cvar_t *r_volumetric_anisotropy;
static cvar_t *r_volumetric_sun_intensity;
static cvar_t *r_volumetric_max_distance;
static cvar_t *r_volumetric_max_lights;
static cvar_t *r_volumetric_temporal;
static cvar_t *r_volumetric_noise;
static cvar_t *r_volumetric_light_limit;
static cvar_t *r_volumetric_fill_limit;
static cvar_t *r_volumetric_total_limit;
static cvar_t *r_volumetric_debug;
static cvar_t *r_volumetric_fog_replace;

typedef struct {
    bool                    initialized;
    bool                    frame_linear_pipeline;
    bool                    frame_map_fog_enabled;
    uint32_t                map_generation;
    uint32_t                frame_index;
    bool                    prev_valid;
    vec3_t                  prev_origin;
    vec3_t                  prev_forward;
    vec3_t                  prev_right;
    vec3_t                  prev_up;
    float                   prev_tan_x;
    float                   prev_tan_y;
    float                   prev_vol_near;
    float                   prev_vol_far;
    r_vol_quality_t         prev_quality;
    r_vol_local_volume_t    local_volumes[R_VOL_MAX_LOCAL_VOLUMES];
    uint32_t                local_volume_count;
    bool                    has_world_fog_override;
    vec3_t                  world_fog_color;
    float                   world_fog_density;
    float                   world_fog_height_z;
    r_volumetric_telemetry_t telemetry;
} r_vol_state_t;

static r_vol_state_t g_vol;

static float vol_halton(uint32_t index, uint32_t base)
{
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

void R_Volumetrics_RegisterCvars(void)
{
    if (!r_volumetrics) {
        r_volumetrics = Cvar_Get("r_volumetrics", "0", CVAR_ARCHIVE);
    }
    if (!r_volumetric_quality) {
        r_volumetric_quality = Cvar_Get("r_volumetric_quality", "1", CVAR_ARCHIVE);
    }
    if (!r_volumetric_density) {
        r_volumetric_density = Cvar_Get("r_volumetric_density", "0.00055", CVAR_ARCHIVE);
    }
    if (!r_volumetric_intensity) {
        r_volumetric_intensity = Cvar_Get("r_volumetric_intensity", "1.0", CVAR_ARCHIVE);
    }
    if (!r_volumetric_anisotropy) {
        r_volumetric_anisotropy = Cvar_Get("r_volumetric_anisotropy", "0.58", CVAR_ARCHIVE);
    }
    if (!r_volumetric_sun_intensity) {
        r_volumetric_sun_intensity = Cvar_Get("r_volumetric_sun_intensity", "1.15", CVAR_ARCHIVE);
    }
    if (!r_volumetric_max_distance) {
        r_volumetric_max_distance = Cvar_Get("r_volumetric_max_distance", "2048", CVAR_ARCHIVE);
    }
    if (!r_volumetric_max_lights) {
        r_volumetric_max_lights = Cvar_Get("r_volumetric_max_lights", "16", CVAR_ARCHIVE);
    }
    if (!r_volumetric_temporal) {
        r_volumetric_temporal = Cvar_Get("r_volumetric_temporal", "1", CVAR_ARCHIVE);
    }
    if (!r_volumetric_noise) {
        r_volumetric_noise = Cvar_Get("r_volumetric_noise", "0.35", CVAR_ARCHIVE);
    }
    if (!r_volumetric_light_limit) {
        r_volumetric_light_limit = Cvar_Get("r_volumetric_light_limit", "0.65", CVAR_ARCHIVE);
    }
    if (!r_volumetric_fill_limit) {
        r_volumetric_fill_limit = Cvar_Get("r_volumetric_fill_limit", "0.22", CVAR_ARCHIVE);
    }
    if (!r_volumetric_total_limit) {
        r_volumetric_total_limit = Cvar_Get("r_volumetric_total_limit", "0.85", CVAR_ARCHIVE);
    }
    if (!r_volumetric_debug) {
        r_volumetric_debug = Cvar_Get("r_volumetric_debug", "0", 0);
    }
    if (!r_volumetric_fog_replace) {
        r_volumetric_fog_replace = Cvar_Get("r_volumetric_fog_replace", "0", CVAR_ARCHIVE);
    }
}

void R_Volumetrics_Init(void)
{
    memset(&g_vol, 0, sizeof(g_vol));
    g_vol.initialized = true;
    g_vol.frame_map_fog_enabled = true;
    R_Volumetrics_RegisterCvars();
}

void R_Volumetrics_Shutdown(void)
{
    memset(&g_vol, 0, sizeof(g_vol));
}

void R_Volumetrics_ResetHistory(void)
{
    g_vol.prev_valid = false;
    g_vol.frame_index = 0;
}

r_vol_mode_t R_Volumetrics_GetRequestedMode(void)
{
    if (!r_volumetrics) {
        return R_VOL_MODE_OFF;
    }
    int v = r_volumetrics->integer;
    if (v <= 0) {
        return R_VOL_MODE_OFF;
    }
    if (v == 1) {
        return R_VOL_MODE_RAYMARCH;
    }
    return R_VOL_MODE_FROXELS;
}

r_vol_mode_t R_Volumetrics_ResolveEffectiveMode(bool compute_3d_supported)
{
    r_vol_mode_t req = R_Volumetrics_GetRequestedMode();
    if (req == R_VOL_MODE_OFF) {
        return R_VOL_MODE_OFF;
    }
    if (req == R_VOL_MODE_FROXELS && !compute_3d_supported) {
        return R_VOL_MODE_RAYMARCH;
    }
    return req;
}

r_vol_quality_t R_Volumetrics_GetQuality(void)
{
    if (!r_volumetric_quality) {
        return R_VOL_QUALITY_MEDIUM;
    }
    int q = Q_clip(r_volumetric_quality->integer, 0, R_VOL_QUALITY_COUNT - 1);
    return (r_vol_quality_t)q;
}

r_vol_debug_t R_Volumetrics_GetDebugMode(void)
{
    if (!r_volumetric_debug) {
        return R_VOL_DEBUG_OFF;
    }
    int d = Q_clip(r_volumetric_debug->integer, 0, 2);
    return (r_vol_debug_t)d;
}

r_vol_grid_spec_t R_Volumetrics_GetGridSpec(r_vol_quality_t quality)
{
    int idx = Q_clip((int)quality, 0, R_VOL_QUALITY_COUNT - 1);
    return k_vol_grid_specs[idx];
}

bool R_Volumetrics_IsEnabled(void)
{
    return R_Volumetrics_GetRequestedMode() != R_VOL_MODE_OFF;
}

bool R_Volumetrics_ReplacesMapFog(void)
{
    return R_Volumetrics_IsEnabled() &&
           r_volumetric_fog_replace && r_volumetric_fog_replace->integer > 0;
}

void R_Volumetrics_SetFrameContext(bool linear_pipeline, bool map_fog_enabled)
{
    g_vol.frame_linear_pipeline = linear_pipeline;
    g_vol.frame_map_fog_enabled = map_fog_enabled;
}

const char *R_Volumetrics_ModeName(r_vol_mode_t mode)
{
    switch (mode) {
    case R_VOL_MODE_RAYMARCH: return "raymarch";
    case R_VOL_MODE_FROXELS:  return "froxels";
    default:                  return "off";
    }
}

/* =========================================================================
 * Oriented local fog volume entitystring parser (func_fog / fog_volume)
 * ========================================================================= */

static bool vol_parse_vec3(const char *s, vec3_t out)
{
    if (!s || !*s) {
        return false;
    }
    float a = 0.0f, b = 0.0f, c = 0.0f;
    if (sscanf(s, "%f %f %f", &a, &b, &c) != 3) {
        return false;
    }
    if (!isfinite(a) || !isfinite(b) || !isfinite(c)) {
        return false;
    }
    out[0] = a;
    out[1] = b;
    out[2] = c;
    return true;
}

static bool vol_read_quoted(const char **cursor, char *out, size_t out_size)
{
    const char *p = *cursor;
    while (*p && (unsigned char)*p <= ' ') {
        p++;
    }
    if (*p != '"') {
        *cursor = p;
        return false;
    }
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        if (n + 1 < out_size) {
            out[n++] = *p;
        }
        p++;
    }
    out[n] = '\0';
    if (*p == '"') {
        p++;
    }
    *cursor = p;
    return true;
}

uint32_t R_Volumetrics_ParseEntities(const char *entitystring,
                                     r_vol_local_volume_t *out_volumes,
                                     uint32_t max_volumes)
{
    if (!entitystring || !*entitystring || !out_volumes || max_volumes == 0) {
        return 0;
    }

    uint32_t count = 0;
    const char *p = entitystring;

    while (*p && count < max_volumes) {
        while (*p && *p != '{') {
            p++;
        }
        if (*p != '{') {
            break;
        }
        p++;

        char classname[64] = { 0 };
        vec3_t origin = { 0.0f, 0.0f, 0.0f };
        vec3_t extents = { 192.0f, 192.0f, 128.0f };
        vec3_t mins = { 0.0f, 0.0f, 0.0f };
        vec3_t maxs = { 0.0f, 0.0f, 0.0f };
        bool has_mins = false, has_maxs = false;
        vec3_t angles = { 0.0f, 0.0f, 0.0f };
        vec3_t color = { 0.72f, 0.78f, 0.85f };
        float density = 0.0025f;
        float feather = 0.25f;
        float aniso = -2.0f;
        bool has_origin = false;
        bool has_color = false;
        bool has_explicit_extents = false;
        bool has_explicit_density = false;
        bool explicit_dark = false;

        while (*p) {
            while (*p && (unsigned char)*p <= ' ') {
                p++;
            }
            if (*p == '}' || !*p) {
                if (*p == '}') {
                    p++;
                }
                break;
            }
            char key[64], val[256];
            if (!vol_read_quoted(&p, key, sizeof(key))) {
                while (*p && *p != '\n' && *p != '}') {
                    p++;
                }
                continue;
            }
            if (!vol_read_quoted(&p, val, sizeof(val))) {
                while (*p && *p != '\n' && *p != '}') {
                    p++;
                }
                continue;
            }

            if (!Q_strcasecmp(key, "classname")) {
                Q_strlcpy(classname, val, sizeof(classname));
            } else if (!Q_strcasecmp(key, "origin")) {
                has_origin = vol_parse_vec3(val, origin);
            } else if (!Q_strcasecmp(key, "extents") || !Q_strcasecmp(key, "fog_extents")) {
                vec3_t v;
                if (vol_parse_vec3(val, v)) {
                    extents[0] = Q_clipf(fabsf(v[0]), 16.0f, 4096.0f);
                    extents[1] = Q_clipf(fabsf(v[1]), 16.0f, 4096.0f);
                    extents[2] = Q_clipf(fabsf(v[2]), 16.0f, 4096.0f);
                    has_explicit_extents = true;
                }
            } else if (!Q_strcasecmp(key, "size")) {
                vec3_t v;
                if (vol_parse_vec3(val, v)) {
                    extents[0] = Q_clipf(0.5f * fabsf(v[0]), 16.0f, 4096.0f);
                    extents[1] = Q_clipf(0.5f * fabsf(v[1]), 16.0f, 4096.0f);
                    extents[2] = Q_clipf(0.5f * fabsf(v[2]), 16.0f, 4096.0f);
                    has_explicit_extents = true;
                }
            } else if (!Q_strcasecmp(key, "mins")) {
                has_mins = vol_parse_vec3(val, mins);
            } else if (!Q_strcasecmp(key, "maxs")) {
                has_maxs = vol_parse_vec3(val, maxs);
            } else if (!Q_strcasecmp(key, "angles")) {
                vol_parse_vec3(val, angles);
            } else if (!Q_strcasecmp(key, "angle")) {
                angles[1] = (float)atof(val);
            } else if (!Q_strcasecmp(key, "color") || !Q_strcasecmp(key, "_color") ||
                       !Q_strcasecmp(key, "fog_color")) {
                vec3_t c;
                if (vol_parse_vec3(val, c)) {
                    R_Fog_NormalizeRgb(c[0], c[1], c[2], color);
                    has_color = true;
                }
            } else if (!Q_strcasecmp(key, "density") || !Q_strcasecmp(key, "fog_density")) {
                float d = (float)atof(val);
                if (isfinite(d)) {
                    has_explicit_density = true;
                    density = (d > 0.0f) ? Q_clipf(d, 0.00005f, 0.08f) : 0.0f;
                }
            } else if (!Q_strcasecmp(key, "feather") || !Q_strcasecmp(key, "fog_feather")) {
                float f = (float)atof(val);
                if (isfinite(f)) {
                    feather = Q_clipf(f, 0.05f, 1.0f);
                }
            } else if (!Q_strcasecmp(key, "anisotropy")) {
                float g = (float)atof(val);
                if (isfinite(g)) {
                    aniso = Q_clipf(g, -0.85f, 0.92f);
                }
            } else if (!Q_strcasecmp(key, "absorbing") || !Q_strcasecmp(key, "dark")) {
                explicit_dark = atoi(val) != 0;
            }
        }

        const bool is_trigger_fog = !Q_strcasecmp(classname, "trigger_fog");
        const bool is_fog_ent =
            !Q_strcasecmp(classname, "func_fog") ||
            is_trigger_fog ||
            !Q_strcasecmp(classname, "fog_volume") ||
            !Q_strcasecmp(classname, "info_fog_volume");
        if (!is_fog_ent || !has_origin) {
            continue;
        }
        if (has_mins && has_maxs) {
            for (int a = 0; a < 3; ++a) {
                extents[a] = Q_clipf(0.5f * fabsf(maxs[a] - mins[a]), 16.0f, 4096.0f);
            }
            has_explicit_extents = true;
        }
        /* Gameplay trigger_fog brush entities in Q1RE/Q2RE change player fog state
         * rather than defining a point volumetric fog box unless explicit bounds
         * are authored. Explicitly zeroed fog_density also disables the volume. */
        if (is_trigger_fog && !has_explicit_extents) {
            continue;
        }
        if (has_explicit_density && density <= 0.0f) {
            continue;
        }

        r_vol_local_volume_t *v = &out_volumes[count++];
        memset(v, 0, sizeof(*v));
        VectorCopy(origin, v->center);
        VectorCopy(extents, v->half_extents);
        v->bounding_radius = VectorLength(extents);
        v->edge_feather = feather;
        AnglesToAxis(angles, v->axis);
        VectorCopy(color, v->color);
        v->density = density;
        v->anisotropy = aniso;

        /* Exclude dark/black absorbing fog from scatter glow */
        float luma = 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2];
        v->absorbing_dark = explicit_dark || (has_color && luma < 0.045f);
    }

    return count;
}

static bool vol_parse_fog_sidecar(const char *text)
{
    if (!text || !*text)
        return false;

    vec3_t col = { 0.72f, 0.78f, 0.85f };
    float density = 0.0f;
    float height_z = 0.0f;
    bool got_density = false;

    const char *p = text;
    while (*p) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
            p++;
        if (!*p)
            break;
        if (*p == '#' || (*p == '/' && p[1] == '/')) {
            while (*p && *p != '\n')
                p++;
            continue;
        }
        char key[32] = { 0 };
        size_t ki = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '=' && *p != ':' && *p != '\r' && *p != '\n') {
            if (*p != '"' && ki + 1 < sizeof(key))
                key[ki++] = (char)tolower((unsigned char)*p);
            p++;
        }
        key[ki] = '\0';
        while (*p && (*p == ' ' || *p == '\t' || *p == '=' || *p == ':'))
            p++;
        const char *val_start = p;
        while (*p && *p != '\r' && *p != '\n' && *p != ',' && *p != '}')
            p++;

        char val[128] = { 0 };
        size_t vi = 0;
        for (const char *q = val_start; q < p && vi + 1 < sizeof(val); q++) {
            if (*q != '"' && *q != '[' && *q != ']')
                val[vi++] = *q;
        }
        val[vi] = '\0';

        if (strcmp(key, "color") == 0) {
            float r = 0.0f, g = 0.0f, b = 0.0f;
            if (sscanf(val, "%f %f %f", &r, &g, &b) == 3 &&
                isfinite(r) && isfinite(g) && isfinite(b)) {
                if (r > 1.0f || g > 1.0f || b > 1.0f) {
                    r /= 255.0f; g /= 255.0f; b /= 255.0f;
                }
                col[0] = Q_clipf(r, 0.0f, 1.0f);
                col[1] = Q_clipf(g, 0.0f, 1.0f);
                col[2] = Q_clipf(b, 0.0f, 1.0f);
            }
        } else if (strcmp(key, "density") == 0) {
            float d = (float)atof(val);
            if (isfinite(d) && d > 0.0f) {
                density = Q_clipf(d, 0.00001f, 0.05f);
                got_density = true;
            }
        } else if (strcmp(key, "height") == 0 || strcmp(key, "height_z") == 0) {
            float hz = (float)atof(val);
            if (isfinite(hz))
                height_z = hz;
        }
        if (*p)
            p++;
    }

    if (!got_density)
        return false;
    VectorCopy(col, g_vol.world_fog_color);
    g_vol.world_fog_density = density;
    g_vol.world_fog_height_z = height_z;
    g_vol.has_world_fog_override = true;
    return true;
}

void R_Volumetrics_BuildForBsp(const bsp_t *bsp, const char *map_name)
{
    g_vol.map_generation++;
    g_vol.prev_valid = false;
    g_vol.local_volume_count = 0;
    g_vol.has_world_fog_override = false;

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (map_name && *map_name) {
        char bare[MAX_QPATH];
        COM_StripExtension(bare, map_name, sizeof(bare));
        const char *slash = strrchr(bare, '/');
        const char *short_name = slash ? (slash + 1) : bare;
        char fog_path[MAX_QPATH];
        if (Q_snprintf(fog_path, sizeof(fog_path), "maps/%s.fog", short_name) < sizeof(fog_path)) {
            void *buf = NULL;
            int len = FS_LoadFile(fog_path, &buf);
            if (len > 0 && buf) {
                vol_parse_fog_sidecar((const char *)buf);
                FS_FreeFile(buf);
            } else {
                if (buf)
                    FS_FreeFile(buf);
                void *sc_buf = NULL;
                size_t sc_len = 0;
                if (FS_SidecarPkg_LoadFile(fog_path, &sc_buf, &sc_len) && sc_buf && sc_len > 0) {
                    vol_parse_fog_sidecar((const char *)sc_buf);
                }
                FS_SidecarPkg_Free(sc_buf);
            }
        }
    }
#else
    (void)map_name;
    (void)vol_parse_fog_sidecar;
#endif

    if (!bsp || !bsp->entitystring || !bsp->entitystring[0]) {
        return;
    }

    g_vol.local_volume_count = R_Volumetrics_ParseEntities(
        bsp->entitystring, g_vol.local_volumes, R_VOL_MAX_LOCAL_VOLUMES);
}

/* =========================================================================
 * Portable Tier 1 LRU viewport target pool (zero per-frame reallocations)
 * ========================================================================= */

void R_Vol_LruPool_Reset(r_vol_lru_pool_t *pool)
{
    if (!pool) {
        return;
    }
    memset(pool, 0, sizeof(*pool));
}

int R_Vol_LruPool_Acquire(r_vol_lru_pool_t *pool, uint32_t width, uint32_t height,
                          bool *out_allocated)
{
    if (out_allocated) {
        *out_allocated = false;
    }
    if (!pool || width == 0 || height == 0) {
        return -1;
    }

    pool->frame_counter++;

    /* 1. Exact viewport extent hit */
    for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
        if (pool->slots[i].occupied &&
            pool->slots[i].width == width &&
            pool->slots[i].height == height) {
            pool->slots[i].last_used_frame = pool->frame_counter;
            pool->hits++;
            return i;
        }
    }

    /* 2. Free slot available */
    int target_slot = -1;
    for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
        if (!pool->slots[i].occupied) {
            target_slot = i;
            break;
        }
    }

    /* 3. Evict least-recently-used slot */
    if (target_slot < 0) {
        target_slot = 0;
        uint64_t oldest = pool->slots[0].last_used_frame;
        for (int i = 1; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
            if (pool->slots[i].last_used_frame < oldest) {
                oldest = pool->slots[i].last_used_frame;
                target_slot = i;
            }
        }
        pool->evictions++;
    }

    pool->slots[target_slot].occupied = true;
    pool->slots[target_slot].width = width;
    pool->slots[target_slot].height = height;
    pool->slots[target_slot].last_used_frame = pool->frame_counter;
    pool->allocations++;
    if (out_allocated) {
        *out_allocated = true;
    }
    return target_slot;
}

/* =========================================================================
 * Exposure-preserving radiometry & frustum geometry helpers
 * ========================================================================= */

float R_Vol_NearRamp(float dist)
{
    if (dist <= 0.0f) {
        return 0.0f;
    }
    if (dist >= R_VOL_NEAR_RAMP_DIST) {
        return 1.0f;
    }
    float t = dist / R_VOL_NEAR_RAMP_DIST;
    return t * t * (3.0f - 2.0f * t);
}

float R_Vol_SoftCeiling(float value, float limit)
{
    if (value <= 0.0f || limit <= 1e-5f) {
        return 0.0f;
    }
    return limit * (1.0f - expf(-value / limit));
}

void R_Vol_SoftCeilingRGB(const vec3_t in_rgb, float limit, vec3_t out_rgb)
{
    out_rgb[0] = R_Vol_SoftCeiling(in_rgb[0], limit);
    out_rgb[1] = R_Vol_SoftCeiling(in_rgb[1], limit);
    out_rgb[2] = R_Vol_SoftCeiling(in_rgb[2], limit);
}

float R_Vol_MultiScatterTransmittance(float optical_depth)
{
    if (optical_depth <= 0.0f) {
        return 1.0f;
    }
    /* Two-octave multi-scattering transmittance keeps dense fog luminous */
    return 0.65f * expf(-optical_depth) + 0.35f * expf(-0.25f * optical_depth);
}

float R_Vol_HenyeyGreenstein(float cos_theta, float g)
{
    float gc = Q_clipf(g, -0.95f, 0.95f);
    float ct = Q_clipf(cos_theta, -1.0f, 1.0f);
    float g2 = gc * gc;
    float denom = max(1.0f + g2 - 2.0f * gc * ct, 1e-4f);
    return (1.0f - g2) / (4.0f * (float)M_PI * denom * sqrtf(denom));
}

void R_Vol_BeerLambertSegment(const vec3_t scatter_rgb, float sigma_t, float ds,
                              vec3_t out_inscattered, float *out_transmittance)
{
    const float safe_ds = max(ds, 0.0f);
    const float safe_sigma = max(sigma_t, 0.0f);
    const float tau = safe_sigma * safe_ds;
    const float trans = expf(-tau);
    const float integ_w = (safe_sigma > 1e-5f)
        ? ((1.0f - trans) / safe_sigma)
        : safe_ds;

    if (out_inscattered) {
        out_inscattered[0] = max(scatter_rgb[0], 0.0f) * integ_w;
        out_inscattered[1] = max(scatter_rgb[1], 0.0f) * integ_w;
        out_inscattered[2] = max(scatter_rgb[2], 0.0f) * integ_w;
    }
    if (out_transmittance) {
        *out_transmittance = trans;
    }
}

float R_Vol_SliceDepth(float slice_norm, float z_near, float z_far)
{
    const float zn = max(z_near, 1.0f);
    const float zf = max(z_far, zn + 16.0f);
    const float t = Q_clipf(slice_norm, 0.0f, 1.0f);
    return zn * powf(zf / zn, t);
}

float R_Vol_DepthToSlice(float linear_depth, float z_near, float z_far)
{
    const float zn = max(z_near, 1.0f);
    const float zf = max(z_far, zn + 16.0f);
    const float d = Q_clipf(linear_depth, zn, zf);
    return log2f(d / zn) / max(log2f(zf / zn), 1e-5f);
}

bool R_Vol_ClipRayToFrustum6(const vec3_t ray_origin, const vec3_t ray_dir,
                             float t_min, float t_max,
                             const vec4_t planes[6],
                             float *out_t0, float *out_t1)
{
    if (!ray_origin || !ray_dir || !planes || t_max <= t_min) {
        return false;
    }
    float t0 = t_min;
    float t1 = t_max;

    /* Inward-pointing plane convention: dot(n, P) + d >= 0 is inside frustum */
    for (int i = 0; i < 6; ++i) {
        const float num = planes[i][0] * ray_origin[0] +
                          planes[i][1] * ray_origin[1] +
                          planes[i][2] * ray_origin[2] +
                          planes[i][3];
        const float den = planes[i][0] * ray_dir[0] +
                          planes[i][1] * ray_dir[1] +
                          planes[i][2] * ray_dir[2];

        if (fabsf(den) < 1e-6f) {
            if (num < 0.0f) {
                return false;
            }
            continue;
        }

        const float t = -num / den;
        if (den > 0.0f) {
            if (t > t0) {
                t0 = t;
            }
        } else {
            if (t < t1) {
                t1 = t;
            }
        }
        if (t0 >= t1) {
            return false;
        }
    }

    if (out_t0) {
        *out_t0 = t0;
    }
    if (out_t1) {
        *out_t1 = t1;
    }
    return t1 > t0;
}

/* =========================================================================
 * Per-frame UBO builder & temporal camera history management
 * ========================================================================= */

bool R_Volumetrics_BuildFrameUniforms(const refdef_t *fd,
                                      const r_map_lighting_info_t *ml_info,
                                      const r_underwater_state_t *uw_state,
                                      uint32_t scene_w, uint32_t scene_h,
                                      float scene_z_near, float scene_z_far,
                                      float uv_y_sign,
                                      bool compute_3d_supported,
                                      r_volumetric_ubo_t *out_ubo)
{
    if (!out_ubo) {
        return false;
    }
    memset(out_ubo, 0, sizeof(*out_ubo));

    const r_vol_mode_t req_mode = R_Volumetrics_GetRequestedMode();
    const r_vol_mode_t eff_mode = R_Volumetrics_ResolveEffectiveMode(compute_3d_supported);
    const r_vol_quality_t quality = R_Volumetrics_GetQuality();
    const r_vol_debug_t debug_mode = R_Volumetrics_GetDebugMode();
    const r_vol_grid_spec_t spec = R_Volumetrics_GetGridSpec(quality);

    g_vol.telemetry.requested_mode = (int)req_mode;
    g_vol.telemetry.effective_mode = (int)eff_mode;
    g_vol.telemetry.quality = (int)quality;
    g_vol.telemetry.debug_mode = (int)debug_mode;
    g_vol.telemetry.grid_w = (eff_mode == R_VOL_MODE_FROXELS) ? spec.width : 0u;
    g_vol.telemetry.grid_h = (eff_mode == R_VOL_MODE_FROXELS) ? spec.height : 0u;
    g_vol.telemetry.grid_d = (eff_mode == R_VOL_MODE_FROXELS) ? spec.depth : 0u;
    g_vol.telemetry.raymarch_steps = (eff_mode == R_VOL_MODE_RAYMARCH) ? spec.raymarch_steps : 0u;
    g_vol.telemetry.local_volumes = g_vol.local_volume_count;

    if (eff_mode == R_VOL_MODE_OFF || !fd || (fd->rdflags & RDF_NOWORLDMODEL)) {
        g_vol.telemetry.temporal_active = false;
        g_vol.telemetry.sun_active = false;
        g_vol.telemetry.underwater_active = false;
        return false;
    }

    vec3_t fwd, right, up;
    AngleVectors(fd->viewangles, fwd, right, up);
    const float raw_fov_x = (isfinite(fd->fov_x) && fd->fov_x > 1.0f) ? fd->fov_x : 90.0f;
    const float raw_fov_y = (isfinite(fd->fov_y) && fd->fov_y > 1.0f) ? fd->fov_y : 75.0f;
    const float fov_x = Q_clipf(raw_fov_x, 10.0f, 170.0f);
    const float fov_y = Q_clipf(raw_fov_y, 10.0f, 170.0f);
    const float tan_hx = tanf(DEG2RAD(fov_x * 0.5f));
    const float tan_hy = tanf(DEG2RAD(fov_y * 0.5f));

    const float safe_near = isfinite(scene_z_near) ? scene_z_near : 4.0f;
    const float safe_far = isfinite(scene_z_far) ? scene_z_far : 4096.0f;
    const float vol_near = max(safe_near, 4.0f);
    const float max_dist_cvar = (r_volumetric_max_distance && isfinite(r_volumetric_max_distance->value))
        ? Q_clipf(r_volumetric_max_distance->value, 256.0f, 8192.0f) : 2048.0f;
    const float vol_far = min(max(vol_near + 128.0f, max_dist_cvar),
                              max(safe_far, 512.0f));
    const float log_ratio = max(log2f(vol_far / vol_near), 1e-4f);
    const float log_scale = 1.0f / log_ratio;
    const float log_bias = -log2f(vol_near) * log_scale;

    /* Detect teleport / huge snap / frustum or quality change so temporal history resets cleanly */
    bool temporal_want = (!r_volumetric_temporal || r_volumetric_temporal->integer != 0) &&
                         (eff_mode == R_VOL_MODE_FROXELS) &&
                         (debug_mode == R_VOL_DEBUG_OFF);
    bool temporal_ok = temporal_want && g_vol.prev_valid;
    if (temporal_ok) {
        float move_d2 = DistanceSquared(fd->vieworg, g_vol.prev_origin);
        float fwd_dot = DotProduct(fwd, g_vol.prev_forward);
        if (!isfinite(move_d2) || !isfinite(fwd_dot) ||
            move_d2 > (192.0f * 192.0f) || fwd_dot < 0.5f ||
            g_vol.prev_quality != quality ||
            fabsf(g_vol.prev_vol_near - vol_near) > 0.01f ||
            fabsf(g_vol.prev_vol_far - vol_far) > 0.5f) {
            temporal_ok = false;
        }
    }

    g_vol.frame_index++;
    const uint32_t halton_idx = (g_vol.frame_index & 63u) + 1u;
    const float jx = temporal_want ? (vol_halton(halton_idx, 2u) - 0.5f) : 0.0f;
    const float jy = temporal_want ? (vol_halton(halton_idx, 3u) - 0.5f) : 0.0f;
    const float jz = temporal_want ? (vol_halton(halton_idx, 5u) - 0.5f) : 0.0f;

    out_ubo->grid_dims[0] = (float)spec.width;
    out_ubo->grid_dims[1] = (float)spec.height;
    out_ubo->grid_dims[2] = (float)spec.depth;
    out_ubo->grid_dims[3] = (float)(g_vol.frame_index & 0xFFFFu);

    out_ubo->depth_params[0] = vol_near;
    out_ubo->depth_params[1] = vol_far;
    out_ubo->depth_params[2] = log_scale;
    out_ubo->depth_params[3] = log_bias;

    VectorCopy(fd->vieworg, out_ubo->view_origin);
    out_ubo->view_origin[3] = (debug_mode == R_VOL_DEBUG_OFF) ? fd->time : 0.0f;

    VectorCopy(fwd, out_ubo->view_forward);
    out_ubo->view_forward[3] = R_VOL_NEAR_RAMP_DIST;

    VectorCopy(right, out_ubo->view_right);
    out_ubo->view_right[3] = tan_hx;

    VectorCopy(up, out_ubo->view_up);
    out_ubo->view_up[3] = tan_hy;

    if (temporal_ok) {
        VectorCopy(g_vol.prev_origin, out_ubo->prev_origin);
        VectorCopy(g_vol.prev_forward, out_ubo->prev_forward);
        VectorCopy(g_vol.prev_right, out_ubo->prev_right);
        VectorCopy(g_vol.prev_up, out_ubo->prev_up);
        out_ubo->prev_right[3] = g_vol.prev_tan_x;
        out_ubo->prev_up[3] = g_vol.prev_tan_y;
        out_ubo->prev_forward[3] = 0.85f;
    } else {
        VectorCopy(fd->vieworg, out_ubo->prev_origin);
        VectorCopy(fwd, out_ubo->prev_forward);
        VectorCopy(right, out_ubo->prev_right);
        VectorCopy(up, out_ubo->prev_up);
        out_ubo->prev_right[3] = tan_hx;
        out_ubo->prev_up[3] = tan_hy;
        out_ubo->prev_forward[3] = 0.0f;
    }
    out_ubo->prev_origin[3] = uv_y_sign;

    out_ubo->jitter_params[0] = jx;
    out_ubo->jitter_params[1] = jy;
    out_ubo->jitter_params[2] = jz;
    out_ubo->jitter_params[3] = temporal_ok ? 1.0f : 0.0f;

    /* Unified Fog Media:
     *  (1) Layered mode (r_volumetric_fog_replace 0): forward analytical global &
     *      height fog stay 100% faithful to Q1RE/Q2RE maps while volumetrics adds
     *      physical light shafts, local BSP volumes, and underwater optical beams.
     *  (2) Volumetric Replacement mode (r_volumetric_fog_replace 1): converts
     *      Q1RE/Q2RE global fog & height-graded height fog directly into 3D
     *      volumetric media with calibrated extinction, equilibrium ambient
     *      in-scattering, shadowed godrays, and seamless far-tail continuation.
     *  (3) Linear HDR parity: all fog & volumetric colors are converted once per
     *      frame on the CPU via IEC 61966-2-1 when the linear pipeline is active. */
    const bool linear_pipe = g_vol.frame_linear_pipeline;
    const bool map_fog_enabled = g_vol.frame_map_fog_enabled;
    const float base_density = r_volumetric_density
        ? Q_clipf(r_volumetric_density->value, 0.0f, 0.05f) : 0.00055f;
    const float vol_intensity = r_volumetric_intensity
        ? Q_clipf(r_volumetric_intensity->value, 0.0f, 4.0f) : 1.0f;
    const float vol_aniso = r_volumetric_anisotropy
        ? Q_clipf(r_volumetric_anisotropy->value, -0.85f, 0.92f) : 0.58f;
    const float vol_sun_int = r_volumetric_sun_intensity
        ? Q_clipf(r_volumetric_sun_intensity->value, 0.0f, 4.0f) : 1.15f;
    const float vol_noise = r_volumetric_noise
        ? Q_clipf(r_volumetric_noise->value, 0.0f, 1.0f) : 0.35f;

    const bool has_map_global = map_fog_enabled && (fd->fog.density > 0.0f);
    const bool has_map_height = map_fog_enabled &&
                                (fd->heightfog.density > 0.0f && fd->heightfog.falloff > 0.0f);
    const bool replace_active = R_Volumetrics_ReplacesMapFog() &&
                                (has_map_global || has_map_height);

    vec3_t global_col_srgb = { 0.85f, 0.88f, 0.92f };
    if (ml_info && ml_info->sun_active) {
        VectorSet(global_col_srgb,
                  0.55f * ml_info->sky_ambient[0] + 0.45f * ml_info->sun_color[0],
                  0.55f * ml_info->sky_ambient[1] + 0.45f * ml_info->sun_color[1],
                  0.55f * ml_info->sky_ambient[2] + 0.45f * ml_info->sun_color[2]);
    }
    float global_dens = base_density;
    float map_global_sigma = 0.0f;

    if (replace_active) {
        if (has_map_global) {
            VectorCopy(fd->fog.color, global_col_srgb);
            /* Exact 1/e visibility range match to EXP2 (d/64 * L = 1 at L = 64/d). */
            map_global_sigma = Q_clipf(fd->fog.density * (1.0f / 64.0f), 0.0f, 0.06f);
            global_dens = map_global_sigma;
        } else {
            /* Heightfog-only map (e.g., mgu2m2, mgu5trial): do not inject spurious
             * base global haze on top of the authored heightfog medium. */
            global_dens = 0.0f;
            if (fd->fog.sky_factor > 0.0f) {
                VectorCopy(fd->fog.color, global_col_srgb);
            }
        }
    } else if (has_map_global) {
        /* Layered mode: keep subtle shaft base density tinted by map atmosphere
         * while analytical forward fog renders the map's exact global/height fog. */
        VectorCopy(fd->fog.color, global_col_srgb);
    } else if (g_vol.has_world_fog_override && g_vol.world_fog_density > 0.0f && map_fog_enabled) {
        VectorCopy(g_vol.world_fog_color, global_col_srgb);
        global_dens = max(global_dens, g_vol.world_fog_density);
    }

    R_Fog_ColorToPipeline(global_col_srgb, linear_pipe, out_ubo->media_global);
    out_ubo->media_global[3] = global_dens;

    /* Height-graded exponential height fog (start_color @ start_dist -> end_color @ end_dist).
     * Keep endpoints in authored sRGB so the height gradient mixes in sRGB space
     * before IEC linearizing in vol_eval_media() when linear_pipe is active. */
    if (replace_active && has_map_height) {
        R_Fog_ColorToPipeline(fd->heightfog.start.color, false, out_ubo->media_height);
        out_ubo->media_height[3] = Q_clipf(fd->heightfog.density, 0.0f, 0.08f);
        out_ubo->media_height2[0] = fd->heightfog.start.dist;
        out_ubo->media_height2[1] = Q_clipf(fd->heightfog.falloff, 0.0001f, 0.25f);
        R_Fog_ColorToPipeline(fd->heightfog.end.color, false, out_ubo->media_height_end);
        out_ubo->media_height_end[3] = fd->heightfog.end.dist;
    } else if (!has_map_height && map_fog_enabled &&
               g_vol.has_world_fog_override && g_vol.world_fog_density > 0.0f &&
               g_vol.world_fog_height_z != 0.0f) {
        /* Honor optional height_z from maps/<map>.fog sidecar files */
        R_Fog_ColorToPipeline(g_vol.world_fog_color, false, out_ubo->media_height);
        out_ubo->media_height[3] = Q_clipf(g_vol.world_fog_density, 0.0f, 0.05f);
        out_ubo->media_height2[0] = g_vol.world_fog_height_z;
        out_ubo->media_height2[1] = 0.006f;
        VectorCopy(out_ubo->media_height, out_ubo->media_height_end);
        out_ubo->media_height_end[3] = g_vol.world_fog_height_z + 256.0f;
    } else {
        VectorSet(out_ubo->media_height, 0.0f, 0.0f, 0.0f);
        out_ubo->media_height[3] = 0.0f;
        out_ubo->media_height2[0] = 0.0f;
        out_ubo->media_height2[1] = 0.0f;
        VectorSet(out_ubo->media_height_end, 0.0f, 0.0f, 0.0f);
        out_ubo->media_height_end[3] = 0.0f;
    }
    out_ubo->media_height2[2] = vol_noise;
    out_ubo->media_height2[3] = 0.0045f; /* ~220u world turbulence scale */

    out_ubo->map_fog_params[0] = replace_active ? 1.0f : 0.0f;
    out_ubo->map_fog_params[1] = map_global_sigma;
    out_ubo->map_fog_params[2] = map_fog_enabled ? Q_clipf(fd->fog.sky_factor, 0.0f, 1.0f) : 0.0f;
    out_ubo->map_fog_params[3] = map_fog_enabled ? (linear_pipe ? 2.0f : 1.0f) : 0.0f;

    /* Underwater optical profiles: water (cool shafts), slime (green), lava (amber/ember) */
    const bool uw_active = uw_state && uw_state->blend > 0.005f;
    if (uw_active) {
        vec3_t uw_col = { 0.18f, 0.52f, 0.68f };
        float uw_dens = 0.0032f;
        if (uw_state->liquid_type == R_LIQUID_TYPE_SLIME) {
            VectorSet(uw_col, 0.24f, 0.62f, 0.16f);
            uw_dens = 0.0048f;
        } else if (uw_state->liquid_type == R_LIQUID_TYPE_LAVA) {
            VectorSet(uw_col, 0.92f, 0.34f, 0.08f);
            uw_dens = 0.0065f;
        }
        R_Fog_ColorToPipeline(uw_col, linear_pipe, out_ubo->media_underwater);
        out_ubo->media_underwater[3] = Q_clipf(uw_state->blend, 0.0f, 1.0f);
        out_ubo->media_underwater2[0] = uw_dens;
        out_ubo->media_underwater2[1] = (float)uw_state->liquid_type;
    } else {
        VectorClear(out_ubo->media_underwater);
        out_ubo->media_underwater[3] = 0.0f;
        out_ubo->media_underwater2[0] = 0.0f;
        out_ubo->media_underwater2[1] = 0.0f;
    }
    out_ubo->media_underwater2[2] = vol_intensity;
    out_ubo->media_underwater2[3] = vol_aniso;

    /* Sun & Sky ambient */
    const bool sun_active = ml_info && ml_info->sun_active && vol_sun_int > 0.001f;
    if (sun_active) {
        VectorCopy(ml_info->sun_dir, out_ubo->sun_dir_int);
        out_ubo->sun_dir_int[3] = ml_info->sun_intensity * vol_sun_int;
        R_Fog_ColorToPipeline(ml_info->sun_color, linear_pipe, out_ubo->sun_color_active);
        out_ubo->sun_color_active[3] = 1.0f;
        R_Fog_ColorToPipeline(ml_info->sky_ambient, linear_pipe, out_ubo->sky_ambient_pad);
        out_ubo->sky_ambient_pad[3] = 0.14f;
    } else {
        vec3_t def_sun = { 1.0f, 0.95f, 0.86f };
        vec3_t def_amb = { 0.14f, 0.16f, 0.20f };
        VectorSet(out_ubo->sun_dir_int, 0.26f, 0.43f, -0.86f);
        out_ubo->sun_dir_int[3] = 0.0f;
        R_Fog_ColorToPipeline(def_sun, linear_pipe, out_ubo->sun_color_active);
        out_ubo->sun_color_active[3] = 0.0f;
        R_Fog_ColorToPipeline(def_amb, linear_pipe, out_ubo->sky_ambient_pad);
        out_ubo->sky_ambient_pad[3] = 0.08f;
    }

    /* Exposure-preserving radiometry limits & debug mode */
    out_ubo->limits_debug[0] = r_volumetric_light_limit
        ? Q_clipf(r_volumetric_light_limit->value, 0.05f, 4.0f) : 0.65f;
    out_ubo->limits_debug[1] = r_volumetric_fill_limit
        ? Q_clipf(r_volumetric_fill_limit->value, 0.02f, 2.0f) : 0.22f;
    out_ubo->limits_debug[2] = r_volumetric_total_limit
        ? Q_clipf(r_volumetric_total_limit->value, 0.10f, 4.0f) : 0.85f;
    out_ubo->limits_debug[3] = (float)debug_mode;

    const int max_lights = r_volumetric_max_lights
        ? Q_clip(r_volumetric_max_lights->integer, 0, 64) : 16;
    out_ubo->counts_params[0] = (float)max_lights;
    out_ubo->counts_params[1] = (float)g_vol.local_volume_count;
    out_ubo->counts_params[2] = (float)spec.raymarch_steps;
    out_ubo->counts_params[3] = (float)eff_mode;

    out_ubo->viewport_depth[0] = (float)max(scene_w, 1u);
    out_ubo->viewport_depth[1] = (float)max(scene_h, 1u);
    out_ubo->viewport_depth[2] = max(scene_z_near, 0.5f);
    out_ubo->viewport_depth[3] = max(scene_z_far, scene_z_near + 16.0f);

    /* Pack oriented local fog volumes */
    for (uint32_t i = 0; i < g_vol.local_volume_count && i < R_VOL_MAX_LOCAL_VOLUMES; ++i) {
        const r_vol_local_volume_t *src = &g_vol.local_volumes[i];
        r_vol_local_volume_gpu_t *dst = &out_ubo->volumes[i];
        VectorCopy(src->center, dst->center_radius);
        dst->center_radius[3] = src->bounding_radius;
        VectorCopy(src->half_extents, dst->half_extents_pad);
        dst->half_extents_pad[3] = src->edge_feather;
        VectorCopy(src->axis[0], dst->axis_x_density);
        dst->axis_x_density[3] = src->density;
        VectorCopy(src->axis[1], dst->axis_y_flags);
        dst->axis_y_flags[3] = src->absorbing_dark ? 1.0f : 0.0f;
        VectorCopy(src->axis[2], dst->axis_z_aniso);
        dst->axis_z_aniso[3] = src->anisotropy;
        R_Fog_ColorToPipeline(src->color, linear_pipe, dst->color_scatter);
        /* Dark/black absorbing fog contributes extinction only, zero scatter glow */
        dst->color_scatter[3] = src->absorbing_dark ? 0.0f : 1.0f;
    }

    /* Persist camera basis for next frame's temporal reprojection */
    VectorCopy(fd->vieworg, g_vol.prev_origin);
    VectorCopy(fwd, g_vol.prev_forward);
    VectorCopy(right, g_vol.prev_right);
    VectorCopy(up, g_vol.prev_up);
    g_vol.prev_tan_x = tan_hx;
    g_vol.prev_tan_y = tan_hy;
    g_vol.prev_vol_near = vol_near;
    g_vol.prev_vol_far = vol_far;
    g_vol.prev_quality = quality;
    g_vol.prev_valid = true;

    g_vol.telemetry.temporal_active = temporal_ok;
    g_vol.telemetry.sun_active = sun_active;
    g_vol.telemetry.underwater_active = uw_active;
    g_vol.telemetry.fog_replace_active = replace_active;
    return true;
}

void R_Volumetrics_UpdateBackendStats(const r_vol_lru_pool_t *lru_pool,
                                      uint64_t vram_bytes)
{
    g_vol.telemetry.vram_bytes = vram_bytes;
    if (lru_pool) {
        uint32_t used = 0;
        for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
            if (lru_pool->slots[i].occupied) {
                used++;
            }
        }
        g_vol.telemetry.lru_slots_used = used;
        g_vol.telemetry.lru_allocations = lru_pool->allocations;
        g_vol.telemetry.lru_hits = lru_pool->hits;
        g_vol.telemetry.lru_evictions = lru_pool->evictions;
    } else {
        g_vol.telemetry.lru_slots_used = 0;
        g_vol.telemetry.lru_allocations = 0;
        g_vol.telemetry.lru_hits = 0;
        g_vol.telemetry.lru_evictions = 0;
    }
    R_AssetResidency_SetCategory(
        R_ASSET_CAT_VOLUMETRICS, 0, vram_bytes,
        vram_bytes > 0 ? max(g_vol.telemetry.lru_slots_used, 1u) : 0u,
        g_vol.telemetry.lru_evictions, 0);
}

const r_volumetric_telemetry_t *R_Volumetrics_GetTelemetry(void)
{
    return &g_vol.telemetry;
}

void R_Volumetrics_PrintReport(const char *backend_name)
{
    const r_volumetric_telemetry_t *t = &g_vol.telemetry;
    const r_vol_grid_spec_t spec = R_Volumetrics_GetGridSpec((r_vol_quality_t)t->quality);
    Com_Printf("==== REND-12 Volumetrics Report ====\n");
    Com_Printf("backend=%s requested=%s(%d) effective=%s(%d) quality=%s(%d) debug=%d\n",
               backend_name ? backend_name : "unknown",
               R_Volumetrics_ModeName((r_vol_mode_t)t->requested_mode), t->requested_mode,
               R_Volumetrics_ModeName((r_vol_mode_t)t->effective_mode), t->effective_mode,
               spec.label, t->quality, t->debug_mode);
    Com_Printf("froxels=%ux%ux%u raymarch_steps=%u temporal=%d sun=%d underwater=%d fog_replace=%d local_vols=%u\n",
               t->grid_w, t->grid_h, t->grid_d, t->raymarch_steps,
               t->temporal_active ? 1 : 0, t->sun_active ? 1 : 0,
               t->underwater_active ? 1 : 0, t->fog_replace_active ? 1 : 0,
               t->local_volumes);
    Com_Printf("lru_pool slots=%u/%u allocs=%llu hits=%llu evictions=%llu vram=%.2f MiB\n",
               t->lru_slots_used, (unsigned)R_VOL_LRU_POOL_CAPACITY,
               (unsigned long long)t->lru_allocations,
               (unsigned long long)t->lru_hits,
               (unsigned long long)t->lru_evictions,
               (double)t->vram_bytes / (1024.0 * 1024.0));
    Com_Printf("====================================\n");
}
