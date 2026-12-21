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

#include "renderer/map_lights.h"
#include "renderer/sky3d.h"
#include "renderer/portals.h"
#include "renderer/light_cookies.h"
#include "renderer/hdr_params.h"
#include "renderer/image_codec.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/jobs.h"
#include "common/math.h"
#include "common/relight.h"
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "renderer/load_profiler.h"
#endif
#include "system/system.h"

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Cvars */
static cvar_t *r_lighting_mode;
static cvar_t *r_sun_auto;
static cvar_t *r_realtime_gi;
static cvar_t *r_realtime_gi_strength;
static cvar_t *r_realtime_direct_scale;
static cvar_t *r_ssao;
static cvar_t *r_ssao_strength;
static cvar_t *r_ssao_radius;
static cvar_t *r_map_lights_max;
static cvar_t *r_map_lights_cache;
static cvar_t *r_relight_atmosphere;

typedef struct {
    uint32_t index;
    float    score;
    float    style_weight;
} ml_scored_light_t;

typedef struct {
    vec3_t pos;
    vec3_t color;
    float  radius;
    bool   hit;
} ml_bounce_vpl_t;

typedef struct {
    const bsp_t    *bsp;
    const dlight_t *lights[6];
    int             light_count;
    int             rays_per_light;
    uint32_t        frame_seed;
    ml_bounce_vpl_t vpls[96];
} ml_bounce_job_t;

/* Persistent per-map extracted lighting state */
typedef struct {
    const bsp_t          *bsp;
    uint32_t              bsp_checksum;
    r_map_light_t         lights[R_MAP_LIGHTS_MAX_EXTRACTED];
    uint32_t              light_count;
    uint32_t              entity_light_count;
    uint32_t              emissive_light_count;
    uint32_t              sidecar_light_count;

    r_worldspawn_sun_t    worldspawn_sun;
    bool                  has_skybox_sun;
    vec3_t                skybox_sun_dir;
    vec3_t                skybox_sun_color;
    vec3_t                skybox_ambient;
    char                  current_sky_name[MAX_QPATH];

    bool                  has_baked_sun;
    vec3_t                baked_sun_dir;
    vec3_t                baked_sun_color;
    vec3_t                baked_sky_ambient;
    float                 baked_shadow_floor;
    float                 baked_ref_luma;

    uint32_t              sky_face_count;
    float                 sky_total_area;
    bool                  has_sky;

    uint8_t              *face_sky_exposure;
    uint8_t              *face_sky_mixed;
    int                   face_sky_count;
    uint8_t              *luxel_sky_data;
    uint32_t             *luxel_sky_ofs;
    uint16_t             *luxel_sky_w;
    uint16_t             *luxel_sky_h;
    uint32_t              luxel_sky_total_bytes;
    bool                  luxel_sky_built;
    bool                  heavy_built;
    uint32_t              sky_data_gen;

    r_gi_grid_t           gi_grid;
    float                 gi_bounce_ema[R_GI_GRID_CELLS][3];
    float                 gi_frame_bounce[R_GI_GRID_CELLS][3];
    ml_scored_light_t     scored_scratch[R_MAP_LIGHTS_MAX_EXTRACTED];
    ml_bounce_job_t       gi_bounce_job;
    uint32_t              gi_bounce_frame;
    bool                  had_dynamic_gi;
    r_map_lighting_info_t last_info;
    float                 build_ms;
} r_map_lights_runtime_t;

static r_map_lights_runtime_t g_ml;

static uint32_t ml_hash_u32(uint32_t h, uint32_t v)
{
    return (h ^ v) * 16777619u;
}

static uint32_t ml_hash_vec3(uint32_t h, const vec3_t p)
{
    for (int i = 0; i < 3; ++i) {
        int32_t q = (int32_t)llroundf(p[i] * 4.0f);
        h = ml_hash_u32(h, (uint32_t)q);
    }
    return h;
}

void R_MapLights_RegisterCvars(void)
{
    r_lighting_mode         = Cvar_Get("r_lighting_mode", "classic", CVAR_ARCHIVE);
    r_sun_auto              = Cvar_Get("r_sun_auto", "1", CVAR_ARCHIVE);
    r_realtime_gi           = Cvar_Get("r_realtime_gi", "1", CVAR_ARCHIVE);
    r_realtime_gi_strength  = Cvar_Get("r_realtime_gi_strength", "1.0", CVAR_ARCHIVE);
    r_realtime_direct_scale = Cvar_Get("r_realtime_direct_scale", "1.0", CVAR_ARCHIVE);
    r_ssao                  = Cvar_Get("r_ssao", "0", CVAR_ARCHIVE);
    r_ssao_strength         = Cvar_Get("r_ssao_strength", "0.75", CVAR_ARCHIVE);
    r_ssao_radius           = Cvar_Get("r_ssao_radius", "24.0", CVAR_ARCHIVE);
    r_map_lights_max        = Cvar_Get("r_map_lights_max", "192", CVAR_ARCHIVE);
    r_map_lights_cache      = Cvar_Get("r_map_lights_cache", "1", CVAR_ARCHIVE);
}

r_lighting_mode_t R_LightingMode_Parse(const char *str)
{
    if (!str || !*str) {
        return R_LIGHTING_CLASSIC;
    }
    if (!Q_stricmp(str, "rt_full") || !Q_stricmp(str, "full_rt") ||
        !Q_stricmp(str, "rt") || !Q_stricmp(str, "raytraced") ||
        !Q_stricmp(str, "pathtraced") || !Q_stricmp(str, "4")) {
        return R_LIGHTING_RT_FULL;
    }
    if (!Q_stricmp(str, "rt_hybrid") || !Q_stricmp(str, "hybrid_rt") ||
        !Q_stricmp(str, "rthybrid") || !Q_stricmp(str, "3")) {
        return R_LIGHTING_RT_HYBRID;
    }
    if (!Q_stricmp(str, "realtime") || !Q_stricmp(str, "2") ||
        !Q_stricmp(str, "modern")) {
        return R_LIGHTING_REALTIME;
    }
    if (!Q_stricmp(str, "hybrid") || !Q_stricmp(str, "1")) {
        return R_LIGHTING_HYBRID;
    }
    return R_LIGHTING_CLASSIC;
}

const char *R_LightingMode_Name(r_lighting_mode_t mode)
{
    switch (mode) {
    case R_LIGHTING_HYBRID:    return "hybrid";
    case R_LIGHTING_REALTIME:  return "realtime";
    case R_LIGHTING_RT_HYBRID: return "rt_hybrid";
    case R_LIGHTING_RT_FULL:   return "rt_full";
    case R_LIGHTING_CLASSIC:
    default:                   return "classic";
    }
}

const char *R_SunSource_Name(r_sun_source_t src)
{
    switch (src) {
    case R_SUN_SRC_MANUAL:           return "manual";
    case R_SUN_SRC_SIDECAR:          return "sidecar";
    case R_SUN_SRC_WORLDSPAWN:       return "worldspawn";
    case R_SUN_SRC_SKYBOX:           return "skybox";
    case R_SUN_SRC_OUTDOOR_FALLBACK: return "outdoor-fallback";
    case R_SUN_SRC_BAKED_LM:         return "baked-lightmap";
    case R_SUN_SRC_SKY3D:            return "sky3d";
    case R_SUN_SRC_NONE:
    default:                         return "disabled";
    }
}

r_lighting_mode_t R_MapLights_GetMode(void)
{
    if (!r_lighting_mode) {
        r_lighting_mode = Cvar_FindVar("r_lighting_mode");
    }
    return r_lighting_mode ? R_LightingMode_Parse(r_lighting_mode->string)
                           : R_LIGHTING_CLASSIC;
}

int R_MapLights_GetGiMode(void)
{
    if (!r_realtime_gi) {
        r_realtime_gi = Cvar_FindVar("r_realtime_gi");
    }
    return r_realtime_gi ? Q_clip(r_realtime_gi->integer, 0, 3) : 1;
}

int R_MapLights_GetSsaoMode(void)
{
    if (!r_ssao) {
        r_ssao = Cvar_FindVar("r_ssao");
    }
    return r_ssao ? Q_clip(r_ssao->integer, 0, 2) : 0;
}

static void ml_clamp_sun_dir(vec3_t dir)
{
    if (VectorLengthSquared(dir) < 1e-6f ||
        !isfinite(dir[0]) || !isfinite(dir[1]) || !isfinite(dir[2])) {
        VectorSet(dir, 0.3f, 0.5f, -1.0f);
    }
    VectorNormalize(dir);
    /* Enforce downward light travel (from sky toward ground) with >= 22 deg
     * elevation above horizon so shadows never stretch infinitely across the map. */
    if (dir[2] > -0.3746f) {
        float xy_len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1]);
        const float target_z = -0.3746f; /* -sin(22 deg) */
        const float target_xy = 0.9272f; /* cos(22 deg) */
        if (xy_len > 1e-4f) {
            dir[0] = (dir[0] / xy_len) * target_xy;
            dir[1] = (dir[1] / xy_len) * target_xy;
            dir[2] = target_z;
        } else {
            VectorSet(dir, 0.3f, 0.5f, -1.0f);
            VectorNormalize(dir);
        }
    }
}

static void ml_normalize_rgb(vec3_t c)
{
    float mx = max(c[0], max(c[1], c[2]));
    if (!isfinite(mx) || mx <= 1e-5f) {
        VectorSet(c, 1.0f, 0.96f, 0.90f);
        return;
    }
    if (mx > 1.001f) {
        float inv = 1.0f / mx;
        c[0] *= inv;
        c[1] *= inv;
        c[2] *= inv;
    }
    c[0] = Q_clipf(c[0], 0.0f, 1.0f);
    c[1] = Q_clipf(c[1], 0.0f, 1.0f);
    c[2] = Q_clipf(c[2], 0.0f, 1.0f);
}

/* =========================================================================
 * BSP entitystring parser (lights, spotlights, lightstyles, worldspawn sun)
 * ========================================================================= */

typedef struct {
    char   targetname[64];
    vec3_t origin;
} ml_target_node_t;

typedef struct {
    char   classname[64];
    char   target[64];
    char   targetname[64];
    char   sky[MAX_QPATH];
    vec3_t origin;
    bool   has_origin;
    vec3_t color;
    bool   has_color;
    float  light_val;
    bool   has_light_val;
    float  wait;
    int    delay;
    int    style;
    int    spawnflags;
    float  cone_deg;
    vec3_t mangle;
    bool   has_mangle;
    bool   is_sun_ent;
    /* worldspawn sun keys */
    vec3_t sun_mangle;
    bool   has_sun_mangle;
    vec3_t sun_vec;
    bool   has_sun_vec;
    vec3_t sun_color;
    bool   has_sun_color;
    float  sun_light;
    bool   has_sun_light;
    float  minlight;
    char   sun_target[64];
} ml_parsed_ent_t;

static const char *ml_parse_token(const char *p, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) {
        return NULL;
    }
    out[0] = '\0';
    if (!p) {
        return NULL;
    }

    for (;;) {
        while (*p && (unsigned char)*p <= ' ') {
            p++;
        }
        if (!*p) {
            return NULL;
        }
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') {
                p++;
            }
            continue;
        }
        break;
    }

    if (*p == '{' || *p == '}') {
        if (out_sz >= 2) {
            out[0] = *p;
            out[1] = '\0';
        }
        return p + 1;
    }

    size_t n = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (n + 1 < out_sz) {
                out[n++] = *p;
            }
            p++;
        }
        if (*p == '"') {
            p++;
        }
    } else {
        while (*p && (unsigned char)*p > ' ' && *p != '{' && *p != '}' && *p != '"') {
            if (n + 1 < out_sz) {
                out[n++] = *p;
            }
            p++;
        }
    }
    out[n] = '\0';
    return p;
}

static bool ml_parse_vec3_str(const char *s, vec3_t out)
{
    if (!s) {
        return false;
    }
    float x = 0.0f, y = 0.0f, z = 0.0f;
    if (sscanf(s, "%f %f %f", &x, &y, &z) != 3) {
        return false;
    }
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) {
        return false;
    }
    VectorSet(out, x, y, z);
    return true;
}

static void ml_mangle_to_dir(float yaw_deg, float pitch_deg, vec3_t out_dir)
{
    /* Quake/qrad3 _sun_mangle / _sun_angle uses (azimuth/yaw, elevation/pitch).
     * Negative elevation points down toward the ground; positive elevation in
     * worldspawn _sun_mangle (e.g. "45 -60" or "45 60") is handled by enforcing
     * downward travel after conversion. */
    float yaw = DEG2RAD(yaw_deg);
    float pitch = DEG2RAD(pitch_deg);
    float cp = cosf(pitch);
    out_dir[0] = cosf(yaw) * cp;
    out_dir[1] = sinf(yaw) * cp;
    out_dir[2] = sinf(pitch);
    if (out_dir[2] > 0.0f) {
        /* Some tools specify vector TOWARD the sun (positive elevation). */
        VectorNegate(out_dir, out_dir);
    }
    ml_clamp_sun_dir(out_dir);
}

static bool ml_is_light_classname(const char *cn)
{
    if (!cn || !*cn) {
        return false;
    }
    return Q_stricmpn(cn, "light", 5) == 0 &&
           (cn[5] == '\0' || cn[5] == '_');
}

uint32_t R_MapLights_ParseEntityString(const char *entitystring,
                                       bool is_q1_profile,
                                       r_map_light_t *out_lights,
                                       uint32_t max_lights,
                                       r_worldspawn_sun_t *out_sun)
{
    if (out_sun) {
        memset(out_sun, 0, sizeof(*out_sun));
        VectorSet(out_sun->sun_dir, 0.3f, 0.5f, -1.0f);
        VectorNormalize(out_sun->sun_dir);
        VectorSet(out_sun->sun_color, 1.0f, 0.95f, 0.86f);
        out_sun->sun_intensity = 1.0f;
        VectorSet(out_sun->sky_ambient, 0.24f, 0.28f, 0.36f);
    }
    if (!entitystring || !*entitystring) {
        return 0;
    }

    /* Pass 1: collect targetnames (for spotlight direction & _sun target lookup)
     * and parse all light / worldspawn entities into a dynamic scratch buffer. */
    ml_target_node_t *targets = NULL;
    uint32_t target_count = 0;
    uint32_t target_cap = 0;

    ml_parsed_ent_t *ents = NULL;
    uint32_t ent_count = 0;
    uint32_t ent_cap = 0;

    char tok[256];
    char val[256];
    const char *p = entitystring;

    while ((p = ml_parse_token(p, tok, sizeof(tok))) != NULL) {
        if (tok[0] != '{') {
            continue;
        }
        ml_parsed_ent_t e;
        memset(&e, 0, sizeof(e));
        e.wait = 1.0f;
        e.light_val = is_q1_profile ? 200.0f : 300.0f;
        e.cone_deg = 25.0f;
        VectorSet(e.color, 1.0f, 0.95f, 0.88f);
        VectorSet(e.sun_color, 1.0f, 0.95f, 0.86f);

        while ((p = ml_parse_token(p, tok, sizeof(tok))) != NULL) {
            if (tok[0] == '}') {
                break;
            }
            p = ml_parse_token(p, val, sizeof(val));
            if (!p) {
                break;
            }
            if (!Q_stricmp(tok, "classname")) {
                Q_strlcpy(e.classname, val, sizeof(e.classname));
            } else if (!Q_stricmp(tok, "origin")) {
                e.has_origin = ml_parse_vec3_str(val, e.origin);
            } else if (!Q_stricmp(tok, "target")) {
                Q_strlcpy(e.target, val, sizeof(e.target));
            } else if (!Q_stricmp(tok, "targetname")) {
                Q_strlcpy(e.targetname, val, sizeof(e.targetname));
            } else if (!Q_stricmp(tok, "sky")) {
                Q_strlcpy(e.sky, val, sizeof(e.sky));
            } else if (!Q_stricmp(tok, "_color") || !Q_stricmp(tok, "color")) {
                if (ml_parse_vec3_str(val, e.color)) {
                    ml_normalize_rgb(e.color);
                    e.has_color = true;
                }
            } else if (!Q_stricmp(tok, "light") || !Q_stricmp(tok, "_light")) {
                float a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f;
                int cnt = sscanf(val, "%f %f %f %f", &a, &b, &c, &d);
                if (cnt == 4 && isfinite(a) && isfinite(b) && isfinite(c) && isfinite(d)) {
                    VectorSet(e.color, a, b, c);
                    ml_normalize_rgb(e.color);
                    e.has_color = true;
                    e.light_val = fabsf(d);
                    e.has_light_val = true;
                } else if (cnt >= 1 && isfinite(a)) {
                    e.light_val = fabsf(a);
                    e.has_light_val = true;
                }
            } else if (!Q_stricmp(tok, "wait")) {
                float w = strtof(val, NULL);
                if (isfinite(w) && w > 0.01f) {
                    e.wait = Q_clipf(w, 0.05f, 16.0f);
                }
            } else if (!Q_stricmp(tok, "delay") || !Q_stricmp(tok, "_falloff")) {
                e.delay = atoi(val);
            } else if (!Q_stricmp(tok, "style")) {
                e.style = Q_clip(atoi(val), 0, MAX_LIGHTSTYLES - 1);
            } else if (!Q_stricmp(tok, "spawnflags")) {
                e.spawnflags = atoi(val);
            } else if (!Q_stricmp(tok, "_cone") || !Q_stricmp(tok, "angle")) {
                float cd = strtof(val, NULL);
                if (isfinite(cd) && cd > 1.0f && cd < 170.0f) {
                    e.cone_deg = cd;
                }
            } else if (!Q_stricmp(tok, "mangle")) {
                float y = 0.0f, pt = 0.0f, r = 0.0f;
                int cnt = sscanf(val, "%f %f %f", &y, &pt, &r);
                if (cnt >= 2 && isfinite(y) && isfinite(pt)) {
                    VectorSet(e.mangle, y, pt, r);
                    e.has_mangle = true;
                }
            } else if (!Q_stricmp(tok, "_sun")) {
                if (atoi(val) != 0) {
                    e.is_sun_ent = true;
                } else if (val[0]) {
                    Q_strlcpy(e.sun_target, val, sizeof(e.sun_target));
                }
            } else if (!Q_stricmp(tok, "_sun_mangle") || !Q_stricmp(tok, "_sunlight_mangle") ||
                       !Q_stricmp(tok, "_sun_angle") || !Q_stricmp(tok, "_sun_angles") ||
                       !Q_stricmp(tok, "sun_angles")) {
                float y = 0.0f, pt = 0.0f, r = 0.0f;
                int cnt = sscanf(val, "%f %f %f", &y, &pt, &r);
                if (cnt >= 2 && isfinite(y) && isfinite(pt)) {
                    VectorSet(e.sun_mangle, y, pt, r);
                    e.has_sun_mangle = true;
                }
            } else if (!Q_stricmp(tok, "_sun_vector") || !Q_stricmp(tok, "_sun_direction") ||
                       !Q_stricmp(tok, "sun_direction")) {
                if (ml_parse_vec3_str(val, e.sun_vec)) {
                    e.has_sun_vec = true;
                }
            } else if (!Q_stricmp(tok, "_sun_color") || !Q_stricmp(tok, "sun_color") ||
                       !Q_stricmp(tok, "_sunlight_color")) {
                if (ml_parse_vec3_str(val, e.sun_color)) {
                    ml_normalize_rgb(e.sun_color);
                    e.has_sun_color = true;
                }
            } else if (!Q_stricmp(tok, "_sun_light") || !Q_stricmp(tok, "_sunlight") ||
                       !Q_stricmp(tok, "sunlight") || !Q_stricmp(tok, "_sun_intensity")) {
                float sl = strtof(val, NULL);
                if (isfinite(sl) && sl > 0.0f) {
                    e.sun_light = sl;
                    e.has_sun_light = true;
                }
            } else if (!Q_stricmp(tok, "_minlight") || !Q_stricmp(tok, "_ambient") ||
                       !Q_stricmp(tok, "ambient")) {
                float ml = strtof(val, NULL);
                if (isfinite(ml) && ml > 0.0f) {
                    e.minlight = Q_clipf(ml / 255.0f, 0.0f, 0.6f);
                }
            }
        }

        if (e.targetname[0] && e.has_origin) {
            if (target_count >= target_cap) {
                uint32_t nc = target_cap ? target_cap * 2u : 64u;
                ml_target_node_t *grown = realloc(targets, (size_t)nc * sizeof(*grown));
                if (grown) {
                    targets = grown;
                    target_cap = nc;
                }
            }
            if (target_count < target_cap) {
                Q_strlcpy(targets[target_count].targetname, e.targetname,
                          sizeof(targets[target_count].targetname));
                VectorCopy(e.origin, targets[target_count].origin);
                target_count++;
            }
        }

        if (!Q_stricmp(e.classname, "worldspawn") || ml_is_light_classname(e.classname)) {
            if (ent_count >= ent_cap) {
                uint32_t nc = ent_cap ? ent_cap * 2u : 128u;
                ml_parsed_ent_t *grown = realloc(ents, (size_t)nc * sizeof(*grown));
                if (grown) {
                    ents = grown;
                    ent_cap = nc;
                }
            }
            if (ent_count < ent_cap) {
                ents[ent_count++] = e;
            }
        }
    }

    /* Pass 2: resolve worldspawn sun keys + light entities into output lights */
    uint32_t out_count = 0;
    for (uint32_t i = 0; i < ent_count; ++i) {
        const ml_parsed_ent_t *e = &ents[i];
        if (!Q_stricmp(e->classname, "worldspawn")) {
            if (out_sun) {
                if (e->sky[0]) {
                    Q_strlcpy(out_sun->sky_name, e->sky, sizeof(out_sun->sky_name));
                }
                if (e->minlight > 0.0f) {
                    out_sun->minlight = e->minlight;
                }
                if (e->has_sun_vec) {
                    VectorCopy(e->sun_vec, out_sun->sun_dir);
                    if (out_sun->sun_dir[2] > 0.0f) {
                        VectorNegate(out_sun->sun_dir, out_sun->sun_dir);
                    }
                    ml_clamp_sun_dir(out_sun->sun_dir);
                    out_sun->has_sun = true;
                    out_sun->has_sun_dir = true;
                } else if (e->has_sun_mangle) {
                    ml_mangle_to_dir(e->sun_mangle[0], e->sun_mangle[1], out_sun->sun_dir);
                    out_sun->has_sun = true;
                    out_sun->has_sun_dir = true;
                }
                if (e->has_sun_color) {
                    VectorCopy(e->sun_color, out_sun->sun_color);
                    out_sun->has_sun_color = true;
                }
                if (e->has_sun_light) {
                    /* Normalize qrad3/ericw sunlight values (typically 100..400) or scalar [0.1..4] */
                    out_sun->sun_intensity = (e->sun_light > 10.0f)
                        ? Q_clipf(e->sun_light / 220.0f, 0.35f, 2.2f)
                        : Q_clipf(e->sun_light, 0.1f, 4.0f);
                    out_sun->has_sun = true;
                }
            }
            continue;
        }

        if (!e->has_origin) {
            continue;
        }

        /* Resolve optional spotlight target origin */
        bool has_target_dir = false;
        vec3_t target_dir = { 0.0f, 0.0f, -1.0f };
        if (e->target[0]) {
            for (uint32_t t = 0; t < target_count; ++t) {
                if (!Q_stricmp(targets[t].targetname, e->target)) {
                    VectorSubtract(targets[t].origin, e->origin, target_dir);
                    if (VectorLengthSquared(target_dir) > 1e-4f) {
                        VectorNormalize(target_dir);
                        has_target_dir = true;
                    }
                    break;
                }
            }
        } else if (e->has_mangle) {
            ml_mangle_to_dir(e->mangle[0], e->mangle[1], target_dir);
            has_target_dir = true;
        }

        /* Light entity flagged _sun 1 defines a map-wide directional sun */
        if (e->is_sun_ent) {
            if (out_sun) {
                if (has_target_dir) {
                    VectorCopy(target_dir, out_sun->sun_dir);
                    ml_clamp_sun_dir(out_sun->sun_dir);
                    out_sun->has_sun_dir = true;
                }
                if (e->has_color) {
                    VectorCopy(e->color, out_sun->sun_color);
                    out_sun->has_sun_color = true;
                }
                if (e->has_light_val) {
                    out_sun->sun_intensity = Q_clipf(e->light_val / 250.0f, 0.35f, 2.2f);
                }
                out_sun->has_sun = true;
            }
            continue;
        }

        if (!out_lights || out_count >= max_lights) {
            continue;
        }

        /* Skip permanent START_OFF lights with default static style 0 */
        const bool start_off = (e->spawnflags & 1) != 0;
        if (start_off && e->style == 0) {
            continue;
        }

        r_map_light_t lt;
        memset(&lt, 0, sizeof(lt));
        VectorCopy(e->origin, lt.origin);

        /* Warm flame/torch defaults for Quake 1 specialized light entities */
        if (!e->has_color) {
            if (Q_strcasestr(e->classname, "torch") || Q_strcasestr(e->classname, "flame")) {
                if (Q_strcasestr(e->classname, "white")) {
                    VectorSet(lt.color, 1.0f, 0.96f, 0.88f);
                } else {
                    VectorSet(lt.color, 1.0f, 0.68f, 0.32f);
                }
            } else if (Q_strcasestr(e->classname, "fluoro")) {
                VectorSet(lt.color, 0.82f, 0.92f, 1.0f);
            } else {
                VectorSet(lt.color, 1.0f, 0.95f, 0.86f);
            }
        } else {
            VectorCopy(e->color, lt.color);
        }

        const float base_l = max(e->light_val, 32.0f);
        float rad = base_l / max(e->wait, 0.15f);
        if (e->delay == 1) {
            rad *= 0.85f; /* inverse distance */
        } else if (e->delay == 2) {
            rad *= 0.75f; /* inverse square */
        }
        lt.radius = Q_clipf(rad * 1.15f, 128.0f, 720.0f);
        lt.intensity = Q_clipf(base_l / 240.0f, 0.40f, 2.20f);
        lt.lightstyle = (uint8_t)Q_clip(e->style, 0, MAX_LIGHTSTYLES - 1);
        lt.start_off = start_off;
        lt.source = R_MAPLIGHT_ENTITY;
        lt.cast_shadow = (lt.radius >= 160.0f && lt.intensity >= 0.45f);
        lt.leaf_cluster = -1;

        if (has_target_dir) {
            lt.is_spot = true;
            VectorCopy(target_dir, lt.direction);
            float half_deg = Q_clipf(e->cone_deg, 8.0f, 82.0f);
            lt.cone_cos = cosf(DEG2RAD(half_deg));
            lt.radius = Q_clipf(lt.radius * 1.25f, 128.0f, 1280.0f);
        } else {
            VectorSet(lt.direction, 0.0f, 0.0f, -1.0f);
            lt.cone_cos = 0.0f;
        }

        uint32_t h = 2166136261u;
        h = ml_hash_u32(h, 0x454E544Cu); /* 'ENTL' */
        h = ml_hash_vec3(h, lt.origin);
        h = ml_hash_u32(h, (uint32_t)lt.lightstyle);
        lt.stable_id = h ? h : 1u;

        out_lights[out_count++] = lt;
    }

    free(targets);
    free(ents);
    return out_count;
}

/* =========================================================================
 * Automatic SURF_LIGHT & emissive face coalescing
 * ========================================================================= */

static bool ml_face_is_emissive(const mface_t *face, float *out_emit_val, vec3_t out_tint)
{
    if (!face || !face->texinfo) {
        return false;
    }
    const mtexinfo_t *ti = face->texinfo;
    const int flags = ti->c.flags | face->drawflags;

    if (flags & (SURF_SKY | SURF_NODRAW)) {
        return false;
    }

    if ((flags & SURF_LIGHT) && ti->c.value >= 50) {
        *out_emit_val = (float)ti->c.value;
        /* Infer tint from common texture names when pixel data is unavailable */
        if (Q_strcasestr(ti->name, "lava") || Q_strcasestr(ti->name, "red") ||
            Q_strcasestr(ti->name, "fire")) {
            VectorSet(out_tint, 1.0f, 0.42f, 0.16f);
        } else if (Q_strcasestr(ti->name, "slime") || Q_strcasestr(ti->name, "green")) {
            VectorSet(out_tint, 0.42f, 1.0f, 0.34f);
        } else if (Q_strcasestr(ti->name, "blue") || Q_strcasestr(ti->name, "tech") ||
                   Q_strcasestr(ti->name, "comp")) {
            VectorSet(out_tint, 0.68f, 0.86f, 1.0f);
        } else {
            VectorSet(out_tint, 1.0f, 0.90f, 0.74f);
        }
        return true;
    }

    /* Q1 / classic emissive lava / teleporter / light textures */
    if (ti->name[0]) {
        if (Q_strcasestr(ti->name, "lava")) {
            *out_emit_val = 280.0f;
            VectorSet(out_tint, 1.0f, 0.38f, 0.12f);
            return true;
        }
        if (Q_strcasestr(ti->name, "slime")) {
            *out_emit_val = 140.0f;
            VectorSet(out_tint, 0.38f, 0.95f, 0.28f);
            return true;
        }
        if (Q_strcasestr(ti->name, "teleport")) {
            *out_emit_val = 220.0f;
            VectorSet(out_tint, 0.75f, 0.62f, 1.0f);
            return true;
        }
    }
    return false;
}

static bool ml_compute_face_geom(const bsp_t *bsp, const mface_t *face,
                                 vec3_t out_center, vec3_t out_normal, float *out_area)
{
    if (!bsp || !face || !face->plane || !face->firstsurfedge ||
        !bsp->edges || !bsp->vertices || face->numsurfedges < 3) {
        return false;
    }

    VectorClear(out_center);
    vec3_t v0 = { 0.0f, 0.0f, 0.0f };
    vec3_t prev = { 0.0f, 0.0f, 0.0f };
    float area = 0.0f;
    int vcnt = 0;

    for (int k = 0; k < face->numsurfedges; ++k) {
        const msurfedge_t *se = &face->firstsurfedge[k];
        if ((int)se->edge >= bsp->numedges) {
            return false;
        }
        uint32_t vidx = bsp->edges[se->edge].v[se->vert];
        if ((int)vidx >= bsp->numvertices) {
            return false;
        }
        const vec_t *pt = bsp->vertices[vidx].point;
        VectorAdd(out_center, pt, out_center);
        if (vcnt == 0) {
            VectorCopy(pt, v0);
        } else if (vcnt >= 2) {
            vec3_t e1, e2, cr;
            VectorSubtract(prev, v0, e1);
            VectorSubtract(pt, v0, e2);
            CrossProduct(e1, e2, cr);
            area += 0.5f * VectorLength(cr);
        }
        VectorCopy(pt, prev);
        vcnt++;
    }
    if (vcnt < 3 || area < 1.0f) {
        return false;
    }

    VectorScale(out_center, 1.0f / (float)vcnt, out_center);
    if (face->drawflags & DSURF_PLANEBACK) {
        VectorNegate(face->plane->normal, out_normal);
    } else {
        VectorCopy(face->plane->normal, out_normal);
    }
    if (VectorNormalize(out_normal) < 1e-4f) {
        VectorSet(out_normal, 0.0f, 0.0f, 1.0f);
    }
    *out_area = area;
    return true;
}

uint32_t R_MapLights_ExtractEmissiveSurfaces(const bsp_t *bsp,
                                             r_map_light_t *out_lights,
                                             uint32_t max_lights)
{
    if (!bsp || !out_lights || max_lights == 0 || !bsp->faces || bsp->numfaces <= 0) {
        return 0;
    }

    uint32_t count = 0;
    for (int i = 0; i < bsp->numfaces; ++i) {
        const mface_t *face = &bsp->faces[i];
        float emit_val = 0.0f;
        vec3_t tint;
        if (!ml_face_is_emissive(face, &emit_val, tint)) {
            continue;
        }

        vec3_t center, normal;
        float area = 0.0f;
        if (!ml_compute_face_geom(bsp, face, center, normal, &area)) {
            continue;
        }

        /* Offset safely along outward surface normal (6 units) to prevent self-shadowing */
        vec3_t pos;
        VectorMA(center, 6.0f, normal, pos);

        /* Spatially coalesce coplanar / adjacent emissive faces within 96 units */
        bool merged = false;
        for (uint32_t j = 0; j < count; ++j) {
            r_map_light_t *dst = &out_lights[j];
            if (DotProduct(dst->direction, normal) > 0.7f &&
                DistanceSquared(dst->origin, pos) < (96.0f * 96.0f)) {
                const float total_area = dst->area + area;
                const float w_old = dst->area / max(total_area, 1.0f);
                const float w_new = area / max(total_area, 1.0f);
                for (int c = 0; c < 3; ++c) {
                    dst->origin[c] = dst->origin[c] * w_old + pos[c] * w_new;
                    dst->direction[c] = dst->direction[c] * w_old + normal[c] * w_new;
                    dst->color[c] = dst->color[c] * w_old + tint[c] * w_new;
                }
                VectorNormalize(dst->direction);
                dst->area = total_area;
                float power = sqrtf(emit_val * sqrtf(min(total_area, 16384.0f)));
                dst->radius = Q_clipf(power * 2.0f, 88.0f, 320.0f);
                dst->intensity = Q_clipf(emit_val / 600.0f + sqrtf(total_area) * 0.003f,
                                         0.20f, 1.05f);
                merged = true;
                break;
            }
        }
        if (merged) {
            continue;
        }
        if (count >= max_lights) {
            continue;
        }

        r_map_light_t lt;
        memset(&lt, 0, sizeof(lt));
        VectorCopy(pos, lt.origin);
        VectorCopy(tint, lt.color);
        VectorCopy(normal, lt.direction);
        lt.area = area;
        lt.is_hemisphere = true;
        lt.is_spot = false;
        lt.cone_cos = 0.0f;
        float power = sqrtf(emit_val * sqrtf(min(area, 16384.0f)));
        lt.radius = Q_clipf(power * 2.0f, 88.0f, 320.0f);
        lt.intensity = Q_clipf(emit_val / 600.0f + sqrtf(area) * 0.003f,
                               0.20f, 1.05f);
        lt.lightstyle = 0;
        lt.cast_shadow = (area >= 512.0f && emit_val >= 200.0f);
        lt.source = R_MAPLIGHT_EMISSIVE;
        lt.leaf_cluster = -1;

        uint32_t h = 2166136261u;
        h = ml_hash_u32(h, 0x454D4953u); /* 'EMIS' */
        h = ml_hash_vec3(h, lt.origin);
        lt.stable_id = h ? h : 1u;

        out_lights[count++] = lt;
    }
    return count;
}

/* =========================================================================
 * Thread-safe iterative BSP ray-to-sky visibility tracer
 * ========================================================================= */

static bool ml_point_in_face(const bsp_t *bsp, const mface_t *face, const vec3_t pt)
{
    if (!bsp || !face || !face->plane || !face->firstsurfedge ||
        face->numsurfedges < 3 || !bsp->edges || !bsp->vertices) {
        return false;
    }
    vec3_t n;
    if (face->drawflags & DSURF_PLANEBACK) {
        VectorNegate(face->plane->normal, n);
    } else {
        VectorCopy(face->plane->normal, n);
    }

    /* Check signed distance to each edge inward plane (CW winding in Quake BSP) */
    for (int i = 0; i < face->numsurfedges; ++i) {
        const msurfedge_t *se = &face->firstsurfedge[i];
        if ((int)se->edge >= bsp->numedges) {
            return false;
        }
        const medge_t *ed = &bsp->edges[se->edge];
        uint32_t v0_i = ed->v[se->vert];
        uint32_t v1_i = ed->v[se->vert ^ 1];
        if ((int)v0_i >= bsp->numvertices || (int)v1_i >= bsp->numvertices) {
            return false;
        }
        const vec_t *v0 = bsp->vertices[v0_i].point;
        const vec_t *v1 = bsp->vertices[v1_i].point;
        vec3_t edge_dir, to_pt, edge_inward;
        VectorSubtract(v1, v0, edge_dir);
        CrossProduct(n, edge_dir, edge_inward);
        VectorSubtract(pt, v0, to_pt);
        /* Small 0.5u tolerance covers edge cracks between adjacent brushes.
         * Fast-path: when dot >= 0, point is strictly on the inside side of the edge
         * so no sqrt/length computation is needed. */
        float dot = DotProduct(to_pt, edge_inward);
        if (dot < 0.0f) {
            float len_sq = VectorLengthSquared(edge_inward);
            if (len_sq > 1e-10f && (dot * dot) > 0.25f * len_sq) {
                return false;
            }
        }
    }
    return true;
}

typedef struct {
    const mnode_t *node;
    vec3_t         p1;
    vec3_t         p2;
} ml_ray_stack_t;

typedef struct {
    vec3_t mins;
    vec3_t maxs;
    vec3_t center;
    vec3_t normal;
    float  area;
    bool   valid;
} ml_face_geom_t;

typedef struct {
    const bsp_t    *bsp;
    ml_face_geom_t *geoms;
} ml_geom_job_ctx_t;

static void ml_build_face_geom_job(void *user, uint32_t begin, uint32_t end,
                                   job_exec_ctx_t *ctx)
{
    ml_geom_job_ctx_t *j = (ml_geom_job_ctx_t *)user;
    const bsp_t *bsp = j->bsp;
    (void)ctx;

    for (uint32_t fi = begin; fi < end; ++fi) {
        ml_face_geom_t *fg = &j->geoms[fi];
        fg->valid = false;
        const mface_t *face = &bsp->faces[fi];
        if (!face->plane || !face->firstsurfedge || face->numsurfedges < 3 ||
            !bsp->edges || !bsp->vertices) {
            continue;
        }
        vec3_t mins = {  FLT_MAX,  FLT_MAX,  FLT_MAX };
        vec3_t maxs = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        vec3_t center = { 0.0f, 0.0f, 0.0f };
        vec3_t v0 = { 0.0f, 0.0f, 0.0f };
        vec3_t prev = { 0.0f, 0.0f, 0.0f };
        float area = 0.0f;
        int vcnt = 0;
        bool bad = false;

        for (int k = 0; k < face->numsurfedges; ++k) {
            const msurfedge_t *se = &face->firstsurfedge[k];
            if ((int)se->edge >= bsp->numedges) {
                bad = true;
                break;
            }
            uint32_t vidx = bsp->edges[se->edge].v[se->vert];
            if ((int)vidx >= bsp->numvertices) {
                bad = true;
                break;
            }
            const vec_t *pt = bsp->vertices[vidx].point;
            if (pt[0] < mins[0]) mins[0] = pt[0];
            if (pt[1] < mins[1]) mins[1] = pt[1];
            if (pt[2] < mins[2]) mins[2] = pt[2];
            if (pt[0] > maxs[0]) maxs[0] = pt[0];
            if (pt[1] > maxs[1]) maxs[1] = pt[1];
            if (pt[2] > maxs[2]) maxs[2] = pt[2];
            VectorAdd(center, pt, center);
            if (vcnt == 0) {
                VectorCopy(pt, v0);
            } else if (vcnt >= 2) {
                vec3_t e1, e2, cr;
                VectorSubtract(prev, v0, e1);
                VectorSubtract(pt, v0, e2);
                CrossProduct(e1, e2, cr);
                area += 0.5f * VectorLength(cr);
            }
            VectorCopy(pt, prev);
            vcnt++;
        }
        if (bad || vcnt < 3) {
            continue;
        }
        VectorCopy(mins, fg->mins);
        VectorCopy(maxs, fg->maxs);
        VectorScale(center, 1.0f / (float)vcnt, fg->center);
        if (face->drawflags & DSURF_PLANEBACK) {
            VectorNegate(face->plane->normal, fg->normal);
        } else {
            VectorCopy(face->plane->normal, fg->normal);
        }
        if (VectorNormalize(fg->normal) < 1e-4f) {
            VectorSet(fg->normal, 0.0f, 0.0f, 1.0f);
        }
        fg->area = area;
        fg->valid = (area >= 1.0f);
    }
}

static ml_face_geom_t *ml_build_face_geoms_parallel(const bsp_t *bsp)
{
    if (!bsp || !bsp->faces || bsp->numfaces <= 0) {
        return NULL;
    }
    ml_face_geom_t *geoms = (ml_face_geom_t *)calloc((size_t)bsp->numfaces, sizeof(*geoms));
    if (!geoms) {
        return NULL;
    }
    ml_geom_job_ctx_t job = { .bsp = bsp, .geoms = geoms };
    if (Jobs_IsThreaded() && bsp->numfaces >= 256) {
        Jobs_ParallelFor("map_face_geom", (uint32_t)bsp->numfaces, 256u,
                         JOB_PRIORITY_HIGH, ml_build_face_geom_job, &job, NULL);
    } else {
        ml_build_face_geom_job(&job, 0u, (uint32_t)bsp->numfaces, NULL);
    }
    return geoms;
}

static bool ml_ray_hits_sky_fast(const bsp_t *bsp,
                                 const ml_face_geom_t *geoms,
                                 const vec3_t start,
                                 const vec3_t dir,
                                 float max_dist)
{
    if (!bsp || !bsp->nodes || !start || !dir || max_dist <= 1.0f) {
        return false;
    }

    vec3_t end;
    VectorMA(start, max_dist, dir, end);

    /* Iterative front-to-back BSP segment traversal (no recursion, 100% thread-safe).
     * Each split pushes the far child first and descends into the near child;
     * when returning past a split plane we test node->firstface on the exact
     * plane crossing point! To preserve exact front-to-back hit order iteratively,
     * we tag plane-test frames with is_split=true on the stack. */
    typedef struct {
        const mnode_t *node;
        vec3_t         p1;
        vec3_t         p2;
        bool           test_faces;
    } ml_seg_frame_t;

    ml_seg_frame_t stack[256];
    int sp = 0;

    stack[sp].node = bsp->nodes;
    VectorCopy(start, stack[sp].p1);
    VectorCopy(end, stack[sp].p2);
    stack[sp].test_faces = false;
    sp++;

    while (sp > 0) {
        ml_seg_frame_t cur = stack[--sp];
        const mnode_t *node = cur.node;
        if (!node) {
            continue;
        }

        if (cur.test_faces) {
            /* Test split-plane faces at cur.p1 (the crossing point) */
            for (int i = 0; i < node->numfaces; ++i) {
                const mface_t *f = &node->firstface[i];
                if (!f->texinfo) {
                    continue;
                }
                const int flags = f->texinfo->c.flags | f->drawflags;
                if (flags & SURF_NODRAW) {
                    continue;
                }
                const bool is_sky = (flags & SURF_SKY) != 0;
                /* Translucent windows / alpha-tested grates allow light through */
                if (!is_sky && (flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_ALPHATEST | SURF_WARP))) {
                    continue;
                }
                if (geoms && bsp->faces) {
                    const ptrdiff_t fi = f - bsp->faces;
                    if (fi >= 0 && fi < bsp->numfaces) {
                        const ml_face_geom_t *fg = &geoms[fi];
                        if (cur.p1[0] < fg->mins[0] - 0.6f || cur.p1[0] > fg->maxs[0] + 0.6f ||
                            cur.p1[1] < fg->mins[1] - 0.6f || cur.p1[1] > fg->maxs[1] + 0.6f ||
                            cur.p1[2] < fg->mins[2] - 0.6f || cur.p1[2] > fg->maxs[2] + 0.6f) {
                            continue;
                        }
                    }
                }
                if (ml_point_in_face(bsp, f, cur.p1)) {
                    return is_sky;
                }
            }
            continue;
        }

        while (node && node->plane) {
            float d1 = PlaneDiffFast(cur.p1, node->plane);
            float d2 = PlaneDiffFast(cur.p2, node->plane);
            int side = (d1 < 0.0f) ? 1 : 0;

            if ((d2 < 0.0f ? 1 : 0) == side) {
                node = node->children[side];
                continue;
            }

            float denom = d1 - d2;
            float frac = (fabsf(denom) > 1e-6f) ? Q_clipf(d1 / denom, 0.0f, 1.0f) : 0.5f;
            vec3_t mid;
            LerpVector(cur.p1, cur.p2, frac, mid);

            /* Push far child, then plane face test, then descend into near child */
            if (sp + 2 < (int)q_countof(stack)) {
                stack[sp].node = node->children[side ^ 1];
                VectorCopy(mid, stack[sp].p1);
                VectorCopy(cur.p2, stack[sp].p2);
                stack[sp].test_faces = false;
                sp++;

                if (node->numfaces > 0) {
                    stack[sp].node = node;
                    VectorCopy(mid, stack[sp].p1);
                    VectorCopy(mid, stack[sp].p2);
                    stack[sp].test_faces = true;
                    sp++;
                }
            }

            VectorCopy(mid, cur.p2);
            node = node->children[side];
        }

        /* Leaf reached: if it has sky brush contents (Q2) return true; solid stops */
        if (node) {
            const mleaf_t *leaf = (const mleaf_t *)node;
            if (leaf->numleafbrushes > 0 && leaf->firstleafbrush) {
                for (int b = 0; b < leaf->numleafbrushes; ++b) {
                    const mbrush_t *br = leaf->firstleafbrush[b];
                    if (!br || !br->firstbrushside) {
                        continue;
                    }
                    for (int s = 0; s < br->numsides; ++s) {
                        const mbrushside_t *bs = &br->firstbrushside[s];
                        if (bs->texinfo && (bs->texinfo->c.flags & SURF_SKY)) {
                            return true;
                        }
                    }
                }
            }
            if (leaf->contents[0] & CONTENTS_SOLID) {
                return false;
            }
        }
    }
    return false;
}

bool R_MapLights_RayHitsSky(const bsp_t *bsp,
                            const vec3_t start,
                            const vec3_t dir,
                            float max_dist)
{
    return ml_ray_hits_sky_fast(bsp, NULL, start, dir, max_dist);
}

/* =========================================================================
 * Skybox cubemap luminance-centroid sun & sky ambient inference
 * ========================================================================= */

static const int8_t k_sky_st_to_vec[6][3] = {
    {  3, -1,  2 }, /* rt */
    { -3,  1,  2 }, /* lf */
    {  1,  3,  2 }, /* bk */
    { -1, -3,  2 }, /* ft */
    { -2, -1,  3 }, /* up */
    {  2, -1, -3 }, /* dn */
};

bool R_MapLights_AnalyzeSkyboxFaces(const uint8_t *const face_rgba[6],
                                    const int face_w[6],
                                    const int face_h[6],
                                    vec3_t out_sun_dir,
                                    vec3_t out_sun_color,
                                    vec3_t out_sky_ambient)
{
    if (!face_rgba || !face_w || !face_h) {
        return false;
    }

    double dir_acc[3] = { 0.0, 0.0, 0.0 };
    double dir_w = 0.0;
    double amb_acc[3] = { 0.0, 0.0, 0.0 };
    double amb_w = 0.0;
    double sun_col_acc[3] = { 0.0, 0.0, 0.0 };
    double sun_col_w = 0.0;
    int valid_faces = 0;

    for (int f = 0; f < 6; ++f) {
        const uint8_t *px = face_rgba[f];
        int w = face_w[f];
        int h = face_h[f];
        if (!px || w <= 0 || h <= 0) {
            continue;
        }
        valid_faces++;

        const int step_x = max(w / 32, 1);
        const int step_y = max(h / 32, 1);

        for (int y = step_y / 2; y < h; y += step_y) {
            float v_tex = ((float)y + 0.5f) / (float)h;
            float t = (1.0f - v_tex) * 2.0f - 1.0f;
            for (int x = step_x / 2; x < w; x += step_x) {
                float u_tex = ((float)x + 0.5f) / (float)w;
                float s = u_tex * 2.0f - 1.0f;

                float b[3] = { s, t, 1.0f };
                vec3_t world_dir;
                for (int j = 0; j < 3; ++j) {
                    int k = k_sky_st_to_vec[f][j];
                    world_dir[j] = (k < 0) ? -b[-k - 1] : b[k - 1];
                }
                float inv_r2 = 1.0f / max(DotProduct(world_dir, world_dir), 1e-4f);
                float solid_angle = powf(inv_r2, 1.5f);
                VectorNormalize(world_dir);

                if (world_dir[2] <= 0.05f) {
                    continue; /* Upper hemisphere only for sun & sky ambient */
                }

                const uint8_t *p = px + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                float lr = R_Hdr_SrgbToLinear((float)p[0] * (1.0f / 255.0f));
                float lg = R_Hdr_SrgbToLinear((float)p[1] * (1.0f / 255.0f));
                float lb = R_Hdr_SrgbToLinear((float)p[2] * (1.0f / 255.0f));
                float lum = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;

                amb_acc[0] += (double)lr * (double)solid_angle;
                amb_acc[1] += (double)lg * (double)solid_angle;
                amb_acc[2] += (double)lb * (double)solid_angle;
                amb_w += (double)solid_angle;

                /* Exclude bright horizon glow/fog bands (elevation <= ~17.5 deg)
                 * from the solar centroid and favor higher-elevation sky domes so
                 * horizon haze never drags the inferred sun into courtyard walls. */
                if (world_dir[2] > 0.30f) {
                    double elev_w = (double)(world_dir[2] * world_dir[2]);
                    double w_sun = (double)(lum * lum * lum) * (double)solid_angle * elev_w;
                    if (w_sun > 1e-9) {
                        dir_acc[0] += (double)world_dir[0] * w_sun;
                        dir_acc[1] += (double)world_dir[1] * w_sun;
                        dir_acc[2] += (double)world_dir[2] * w_sun;
                        dir_w += w_sun;

                        sun_col_acc[0] += (double)lr * w_sun;
                        sun_col_acc[1] += (double)lg * w_sun;
                        sun_col_acc[2] += (double)lb * w_sun;
                        sun_col_w += w_sun;
                    }
                }
            }
        }
    }

    if (valid_faces == 0 || dir_w <= 1e-9) {
        return false;
    }

    vec3_t to_sun = {
        (float)(dir_acc[0] / dir_w),
        (float)(dir_acc[1] / dir_w),
        (float)(dir_acc[2] / dir_w),
    };
    if (VectorLengthSquared(to_sun) < 1e-5f) {
        return false;
    }
    VectorNormalize(to_sun);
    /* Enforce >= 35 deg minimum elevation on skybox-inferred sun */
    if (to_sun[2] < 0.5736f) {
        float xy_len = sqrtf(to_sun[0] * to_sun[0] + to_sun[1] * to_sun[1]);
        if (xy_len > 1e-4f) {
            to_sun[0] = (to_sun[0] / xy_len) * 0.8192f;
            to_sun[1] = (to_sun[1] / xy_len) * 0.8192f;
            to_sun[2] = 0.5736f;
        } else {
            VectorSet(to_sun, -0.25f, -0.35f, 0.90f);
            VectorNormalize(to_sun);
        }
    }
    /* sun_dir points FROM sun TOWARD ground */
    VectorNegate(to_sun, out_sun_dir);
    ml_clamp_sun_dir(out_sun_dir);

    if (out_sun_color) {
        if (sun_col_w > 1e-9) {
            out_sun_color[0] = (float)(sun_col_acc[0] / sun_col_w);
            out_sun_color[1] = (float)(sun_col_acc[1] / sun_col_w);
            out_sun_color[2] = (float)(sun_col_acc[2] / sun_col_w);
            /* Lift toward warm white so tinted skyboxes don't turn sun monochrome */
            float mx = max(out_sun_color[0], max(out_sun_color[1], out_sun_color[2]));
            if (mx > 1e-4f) {
                VectorScale(out_sun_color, 1.0f / mx, out_sun_color);
            }
            for (int c = 0; c < 3; ++c) {
                out_sun_color[c] = Q_clipf(out_sun_color[c] * 0.65f + 0.35f, 0.2f, 1.0f);
            }
        } else {
            VectorSet(out_sun_color, 1.0f, 0.95f, 0.86f);
        }
    }

    if (out_sky_ambient) {
        if (amb_w > 1e-9) {
            for (int c = 0; c < 3; ++c) {
                float lin = (float)(amb_acc[c] / amb_w);
                out_sky_ambient[c] = Q_clipf(R_Hdr_LinearToSrgb(lin), 0.12f, 0.75f);
            }
        } else {
            VectorSet(out_sky_ambient, 0.26f, 0.30f, 0.38f);
        }
    }

    return true;
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static bool ml_decode_pcx_rgba(const byte *data, size_t len,
                               int *out_w, int *out_h, byte **out_rgba)
{
    if (!data || len < 128 + 769) {
        return false;
    }
    if (data[0] != 0x0a || data[2] != 1 || data[3] != 8 || data[65] != 1) {
        return false;
    }
    if (data[len - 769] != 0x0c) {
        return false;
    }
    int xmin = data[4] | (data[5] << 8);
    int ymin = data[6] | (data[7] << 8);
    int xmax = data[8] | (data[9] << 8);
    int ymax = data[10] | (data[11] << 8);
    int w = xmax - xmin + 1;
    int h = ymax - ymin + 1;
    int bpl = data[66] | (data[67] << 8);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || bpl < w) {
        return false;
    }

    byte *rgba = malloc((size_t)w * (size_t)h * 4u);
    if (!rgba) {
        return false;
    }

    const byte *pal = data + (len - 768);
    const byte *src = data + 128;
    const byte *src_end = data + (len - 769);
    byte *row = calloc(1, (size_t)bpl);
    if (!row) {
        free(rgba);
        return false;
    }

    for (int y = 0; y < h; ++y) {
        int x = 0;
        while (x < bpl && src < src_end) {
            byte b = *src++;
            int run = 1;
            if ((b & 0xc0) == 0xc0) {
                run = b & 0x3f;
                if (src >= src_end) {
                    break;
                }
                b = *src++;
            }
            while (run-- > 0 && x < bpl) {
                row[x++] = b;
            }
        }
        byte *dst = rgba + (size_t)y * (size_t)w * 4u;
        for (int i = 0; i < w; ++i) {
            const byte *rgb = pal + (size_t)row[i] * 3u;
            dst[i * 4 + 0] = rgb[0];
            dst[i * 4 + 1] = rgb[1];
            dst[i * 4 + 2] = rgb[2];
            dst[i * 4 + 3] = 255;
        }
    }

    free(row);
    *out_w = w;
    *out_h = h;
    *out_rgba = rgba;
    return true;
}

static bool ml_load_sky_face_rgba(const char *sky_name, const char *suf,
                                  byte **out_rgba, int *out_w, int *out_h)
{
    static const char *const prefixes[] = { "env/", "gfx/env/", "env/32bit/" };
    static const char *const exts[]     = { ".tga", ".png", ".jpg", ".pcx", ".dds" };

    for (size_t p = 0; p < q_countof(prefixes); ++p) {
        for (int sep = 0; sep < 2; ++sep) {
            const char *mid = sep ? "_" : "";
            for (size_t e = 0; e < q_countof(exts); ++e) {
                char path[MAX_QPATH];
                if (Q_snprintf(path, sizeof(path), "%s%s%s%s%s",
                               prefixes[p], sky_name, mid, suf, exts[e]) >= sizeof(path)) {
                    continue;
                }
                void *raw = NULL;
                int len = FS_LoadFile(path, &raw);
                if (len <= 0 || !raw) {
                    continue;
                }
                bool ok = false;
                if (!Q_stricmp(exts[e], ".pcx")) {
                    ok = ml_decode_pcx_rgba((const byte *)raw, (size_t)len,
                                            out_w, out_h, out_rgba);
                } else {
                    ok = R_ImageCodec_DecodeMemoryMalloc(
                        (const byte *)raw, (size_t)len, exts[e] + 1,
                        out_w, out_h, out_rgba, NULL);
                }
                FS_FreeFile(raw);
                if (ok) {
                    return true;
                }
            }
        }
    }
    return false;
}
#endif

void R_MapLights_OnSkyChanged(const char *sky_name)
{
    if (!sky_name || !*sky_name) {
        g_ml.current_sky_name[0] = '\0';
        g_ml.has_skybox_sun = false;
        return;
    }
    if (!Q_stricmp(g_ml.current_sky_name, sky_name) && g_ml.has_skybox_sun) {
        return;
    }
    Q_strlcpy(g_ml.current_sky_name, sky_name, sizeof(g_ml.current_sky_name));
    g_ml.has_skybox_sun = false;

#ifndef FNTECH2_JOBS_TEST_ONLY
    byte *faces[6] = { NULL };
    int   ws[6] = { 0 };
    int   hs[6] = { 0 };
    int   loaded = 0;
    for (int i = 0; i < 6; ++i) {
        if (ml_load_sky_face_rgba(sky_name, com_env_suf[i], &faces[i], &ws[i], &hs[i])) {
            loaded++;
        }
    }
    if (loaded > 0) {
        const uint8_t *const_faces[6] = {
            faces[0], faces[1], faces[2], faces[3], faces[4], faces[5]
        };
        g_ml.has_skybox_sun = R_MapLights_AnalyzeSkyboxFaces(
            const_faces, ws, hs,
            g_ml.skybox_sun_dir, g_ml.skybox_sun_color, g_ml.skybox_ambient);
    }
    for (int i = 0; i < 6; ++i) {
        free(faces[i]);
    }
#endif
}

/* =========================================================================
 * Parallel per-face sky-dome openness & baked-lightmap sun extraction
 * ========================================================================= */

/* Sun-independent 9-ray upper-hemisphere sky-dome basis (dx, dy, dz, weight).
 * Weights sum to 1.0. Because sky openness does not depend on sun azimuth,
 * adjacent coplanar BSP faces stay completely free of polygonal lightmap seams
 * and remain valid regardless of when R_SetSky arrives. */
static const float k_sky_dome_rays[9][4] = {
    {  0.0000f,  0.0000f, 1.0000f, 0.24f }, /* zenith (90 deg) */
    {  0.5736f,  0.0000f, 0.8192f, 0.11f }, /* +X (55 deg) */
    { -0.5736f,  0.0000f, 0.8192f, 0.11f }, /* -X (55 deg) */
    {  0.0000f,  0.5736f, 0.8192f, 0.11f }, /* +Y (55 deg) */
    {  0.0000f, -0.5736f, 0.8192f, 0.11f }, /* -Y (55 deg) */
    {  0.5792f,  0.5792f, 0.5736f, 0.08f }, /* +X+Y (35 deg) */
    { -0.5792f,  0.5792f, 0.5736f, 0.08f }, /* -X+Y (35 deg) */
    {  0.5792f, -0.5792f, 0.5736f, 0.08f }, /* +X-Y (35 deg) */
    { -0.5792f, -0.5792f, 0.5736f, 0.08f }, /* -X-Y (35 deg) */
};

static float ml_eval_sky_dome_point_fast(const bsp_t *bsp,
                                         const ml_face_geom_t *geoms,
                                         const vec3_t point,
                                         const vec3_t normal)
{
    if (!bsp || !bsp->nodes || !point) {
        return 0.0f;
    }

    const bool has_normal = (normal && VectorLengthSquared(normal) > 1e-4f);
    if (has_normal && normal[2] < -0.70f) {
        /* Downward-facing indoor ceilings never receive direct sky light */
        return 0.0f;
    }

    vec3_t start;
    VectorCopy(point, start);
    if (has_normal) {
        VectorMA(start, 3.0f, normal, start);
    } else {
        start[2] += 3.0f;
    }

    float hit_w = 0.0f;
    float total_w = 0.0f;
    for (int k = 0; k < 9; ++k) {
        const vec3_t ray = {
            k_sky_dome_rays[k][0],
            k_sky_dome_rays[k][1],
            k_sky_dome_rays[k][2],
        };
        /* Skip rays entering behind the surface plane so vertical courtyard
         * walls measure openness across their front hemisphere cleanly. */
        if (has_normal && DotProduct(ray, normal) < -0.05f) {
            continue;
        }
        const float w = k_sky_dome_rays[k][3];
        total_w += w;
        if (ml_ray_hits_sky_fast(bsp, geoms, start, ray, 8192.0f)) {
            hit_w += w;
        }
    }
    return (total_w > 1e-4f) ? Q_clipf(hit_w / total_w, 0.0f, 1.0f) : 0.0f;
}

static float ml_eval_sky_dome_point(const bsp_t *bsp,
                                    const vec3_t point,
                                    const vec3_t normal)
{
    return ml_eval_sky_dome_point_fast(bsp, NULL, point, normal);
}

float R_MapLights_EvalPointSkyExposure(const bsp_t *bsp,
                                       const vec3_t point,
                                       const vec3_t normal)
{
    if (!bsp || !bsp->nodes || !point || !g_ml.has_sky) {
        return 0.0f;
    }
    return ml_eval_sky_dome_point(bsp, point, normal);
}

typedef struct {
    const bsp_t          *bsp;
    const ml_face_geom_t *geoms;
    uint8_t              *face_sky;
    uint8_t              *face_mixed;
} ml_sky_job_ctx_t;

static void ml_sky_exposure_job(void *user, uint32_t begin, uint32_t end,
                                job_exec_ctx_t *ctx)
{
    ml_sky_job_ctx_t *j = (ml_sky_job_ctx_t *)user;
    (void)ctx;

    for (uint32_t fi = begin; fi < end; ++fi) {
        const mface_t *face = &j->bsp->faces[fi];
        j->face_sky[fi] = 0;
        j->face_mixed[fi] = 0;

        if (!face->plane || !face->texinfo || face->numsurfedges < 3) {
            continue;
        }
        const int flags = face->texinfo->c.flags | face->drawflags;
        if (flags & SURF_SKY) {
            j->face_sky[fi] = 255;
            continue;
        }
        if (flags & SURF_NODRAW) {
            continue;
        }

        vec3_t center, normal;
        if (j->geoms) {
            if (!j->geoms[fi].valid) {
                continue;
            }
            VectorCopy(j->geoms[fi].center, center);
            VectorCopy(j->geoms[fi].normal, normal);
        } else {
            float area = 0.0f;
            if (!ml_compute_face_geom(j->bsp, face, center, normal, &area)) {
                continue;
            }
        }
        if (normal[2] < -0.70f) {
            continue;
        }

        /* Sample center + up to 4 inset polygon vertices to detect any
         * overhang/doorway/courtyard transition requiring per-luxel sky mask. */
        vec3_t samples[5];
        int sample_count = 0;
        VectorCopy(center, samples[sample_count]);
        sample_count++;

        int vstep = max(face->numsurfedges / 4, 1);
        for (int e = 0; e < face->numsurfedges && sample_count < 5; e += vstep) {
            const msurfedge_t *se = &face->firstsurfedge[e];
            if ((int)se->edge < j->bsp->numedges) {
                uint32_t vi = j->bsp->edges[se->edge].v[se->vert];
                if ((int)vi < j->bsp->numvertices) {
                    vec3_t p;
                    /* Pull 10% inward from edge toward center to avoid corner walls */
                    LerpVector(j->bsp->vertices[vi].point, center, 0.10f, p);
                    VectorCopy(p, samples[sample_count]);
                    sample_count++;
                }
            }
        }

        float min_exp = 1.0f;
        float max_exp = 0.0f;
        float sum_exp = 0.0f;
        for (int s = 0; s < sample_count; ++s) {
            float e_val = ml_eval_sky_dome_point_fast(j->bsp, j->geoms, samples[s], normal);
            min_exp = min(min_exp, e_val);
            max_exp = max(max_exp, e_val);
            sum_exp += e_val;
        }

        float avg = (sample_count > 0) ? (sum_exp / (float)sample_count) : 0.0f;
        j->face_sky[fi] = (uint8_t)Q_clipf(avg * 255.0f + 0.5f, 0.0f, 255.0f);
        /* Only mark faces with an actual spatial sky-openness gradient across
         * the polygon as mixed; uniformly half-open vertical walls do not need
         * per-luxel sky raytracing. */
        if (max_exp - min_exp >= 0.12f) {
            j->face_mixed[fi] = 1;
        }
    }
}

static bool ml_read_face_luxel_rgb(const mface_t *face, int idx, float out_rgb[3])
{
    if (face->lightmap) {
        const byte *rgb = face->lightmap + (size_t)idx * 3u;
        out_rgb[0] = (float)rgb[0] * (1.0f / 255.0f);
        out_rgb[1] = (float)rgb[1] * (1.0f / 255.0f);
        out_rgb[2] = (float)rgb[2] * (1.0f / 255.0f);
        return true;
    }
    if (face->lightmap_hdr) {
        uint32_t v = face->lightmap_hdr[idx];
        int exp = (int)((v >> 27) & 31u) - 15 - 9;
        float scale = ldexpf(1.0f, exp);
        out_rgb[0] = Q_clipf((float)(v & 0x1ffu) * scale, 0.0f, 4.0f);
        out_rgb[1] = Q_clipf((float)((v >> 9) & 0x1ffu) * scale, 0.0f, 4.0f);
        out_rgb[2] = Q_clipf((float)((v >> 18) & 0x1ffu) * scale, 0.0f, 4.0f);
        return true;
    }
    return false;
}

static bool ml_hist_percentile(const double hist_w[64],
                               const double hist_rgb[64][3],
                               double total_w,
                               double frac,
                               float *out_luma,
                               float out_rgb[3])
{
    if (total_w <= 1e-6) {
        return false;
    }
    double target = total_w * frac;
    double acc = 0.0;
    for (int b = 0; b < 64; ++b) {
        acc += hist_w[b];
        if (acc >= target || b == 63) {
            /* Average a narrow 3-bin neighborhood around the percentile bin
             * for clean, noise-free color & luminance estimates. */
            double nb_w = 0.0;
            double nb_rgb[3] = { 0.0, 0.0, 0.0 };
            for (int d = -1; d <= 1; ++d) {
                int k = Q_clip(b + d, 0, 63);
                nb_w += hist_w[k];
                nb_rgb[0] += hist_rgb[k][0];
                nb_rgb[1] += hist_rgb[k][1];
                nb_rgb[2] += hist_rgb[k][2];
            }
            if (nb_w <= 1e-6) {
                float lum = ((float)b + 0.5f) * (1.5f / 64.0f);
                if (out_luma) *out_luma = lum;
                if (out_rgb) { out_rgb[0] = out_rgb[1] = out_rgb[2] = lum; }
                return true;
            }
            float r = (float)(nb_rgb[0] / nb_w);
            float g = (float)(nb_rgb[1] / nb_w);
            float bl = (float)(nb_rgb[2] / nb_w);
            if (out_rgb) {
                out_rgb[0] = r;
                out_rgb[1] = g;
                out_rgb[2] = bl;
            }
            if (out_luma) {
                *out_luma = 0.2126f * r + 0.7152f * g + 0.0722f * bl;
            }
            return true;
        }
    }
    return false;
}

bool R_MapLights_AnalyzeBakedSun(const bsp_t *bsp,
                                 const uint8_t *face_sky_exposure,
                                 int face_sky_count,
                                 vec3_t out_sun_dir,
                                 vec3_t out_sun_color,
                                 vec3_t out_sky_ambient,
                                 float *out_shadow_floor,
                                 float *out_ref_luma)
{
    if (!bsp || !bsp->faces || bsp->numfaces <= 0 ||
        !face_sky_exposure || face_sky_count <= 0) {
        return false;
    }

    double floor_hist_w[64];
    double floor_hist_rgb[64][3];
    double all_hist_w[64];
    double all_hist_rgb[64][3];
    memset(floor_hist_w, 0, sizeof(floor_hist_w));
    memset(floor_hist_rgb, 0, sizeof(floor_hist_rgb));
    memset(all_hist_w, 0, sizeof(all_hist_w));
    memset(all_hist_rgb, 0, sizeof(all_hist_rgb));
    double floor_total_w = 0.0;
    double all_total_w = 0.0;

    double wall_bin_lum[8] = { 0.0 };
    double wall_bin_w[8] = { 0.0 };
    double floor_lum_sum = 0.0;
    double floor_lum_w = 0.0;

    int count = min(bsp->numfaces, face_sky_count);
    int sky_faces_used = 0;

    for (int fi = 0; fi < count; ++fi) {
        const float sky_exp = (float)face_sky_exposure[fi] * (1.0f / 255.0f);
        if (sky_exp < 0.35f) {
            continue;
        }
        const mface_t *face = &bsp->faces[fi];
        if (!face->plane || !face->texinfo || face->numsurfedges < 3) {
            continue;
        }
        if ((!face->lightmap && !face->lightmap_hdr) ||
            face->lm_width == 0 || face->lm_height == 0) {
            continue;
        }
        if (face->numstyles > 0 && face->styles[0] != 0) {
            continue;
        }
        const int flags = face->texinfo->c.flags | face->drawflags;
        if (flags & (SURF_SKY | SURF_LIGHT | SURF_WARP | SURF_NODRAW |
                     SURF_TRANS33 | SURF_TRANS66)) {
            continue;
        }

        vec3_t center, normal;
        float area = 0.0f;
        if (!ml_compute_face_geom(bsp, face, center, normal, &area)) {
            continue;
        }
        if (area < 64.0f || normal[2] < -0.15f) {
            continue;
        }

        const int n_lux = (int)face->lm_width * (int)face->lm_height;
        const int step = max(n_lux / 48, 1);
        const double face_w = (double)min(area, 8192.0f) * (double)sky_exp;
        double f_lum_acc = 0.0;
        int f_cnt = 0;
        const bool is_floor = (normal[2] > 0.65f && sky_exp >= 0.60f);

        for (int l = 0; l < n_lux; l += step) {
            float rgb[3];
            if (!ml_read_face_luxel_rgb(face, l, rgb)) {
                continue;
            }
            float lum = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
            if (!isfinite(lum) || lum <= 0.02f) {
                continue;
            }
            f_lum_acc += (double)lum;
            f_cnt++;

            int bin = Q_clip((int)(lum * (64.0f / 1.5f)), 0, 63);
            double lw = face_w / (double)max((n_lux + step - 1) / step, 1);
            all_hist_w[bin] += lw;
            all_hist_rgb[bin][0] += (double)rgb[0] * lw;
            all_hist_rgb[bin][1] += (double)rgb[1] * lw;
            all_hist_rgb[bin][2] += (double)rgb[2] * lw;
            all_total_w += lw;

            if (is_floor) {
                floor_hist_w[bin] += lw;
                floor_hist_rgb[bin][0] += (double)rgb[0] * lw;
                floor_hist_rgb[bin][1] += (double)rgb[1] * lw;
                floor_hist_rgb[bin][2] += (double)rgb[2] * lw;
                floor_total_w += lw;
            }
        }

        if (f_cnt <= 0) {
            continue;
        }
        sky_faces_used++;
        double mean_face_lum = f_lum_acc / (double)f_cnt;

        if (normal[2] > 0.65f) {
            floor_lum_sum += mean_face_lum * face_w;
            floor_lum_w += face_w;
        } else {
            float xy_len = sqrtf(normal[0] * normal[0] + normal[1] * normal[1]);
            if (xy_len > 0.35f) {
                float ang = atan2f(normal[1], normal[0]);
                int bi = (int)floorf((ang + (float)M_PI) / ((float)M_PI * 0.25f)) & 7;
                wall_bin_lum[bi] += mean_face_lum * face_w;
                wall_bin_w[bi] += face_w;
            }
        }
    }

    if (sky_faces_used < 2 || all_total_w <= 1e-3) {
        return false;
    }

    const bool use_floor_hist = (floor_total_w >= all_total_w * 0.12);
    float p15_luma = 0.30f, p85_luma = 0.72f;
    float p15_rgb[3] = { 0.30f, 0.28f, 0.26f };
    float p85_rgb[3] = { 1.00f, 0.94f, 0.82f };

    if (use_floor_hist) {
        ml_hist_percentile(floor_hist_w, floor_hist_rgb, floor_total_w, 0.18,
                           &p15_luma, p15_rgb);
        ml_hist_percentile(floor_hist_w, floor_hist_rgb, floor_total_w, 0.85,
                           &p85_luma, p85_rgb);
    } else {
        ml_hist_percentile(all_hist_w, all_hist_rgb, all_total_w, 0.18,
                           &p15_luma, p15_rgb);
        ml_hist_percentile(all_hist_w, all_hist_rgb, all_total_w, 0.85,
                           &p85_luma, p85_rgb);
    }

    float ref_luma = Q_clipf(p85_luma, 0.28f, 1.35f);
    float shadow_floor = (ref_luma > 0.08f)
        ? Q_clipf(p15_luma / ref_luma, 0.28f, 0.68f)
        : 0.42f;

    /* Geometry-unbiased 8-octant horizontal wall irradiance gradient */
    double wall_means[8] = { 0.0 };
    double wall_mean_acc = 0.0;
    int pop_bins = 0;
    for (int b = 0; b < 8; ++b) {
        if (wall_bin_w[b] > 1e-3) {
            wall_means[b] = wall_bin_lum[b] / wall_bin_w[b];
            wall_mean_acc += wall_means[b];
            pop_bins++;
        }
    }
    double avg_wall = (pop_bins > 0) ? (wall_mean_acc / (double)pop_bins) : (double)ref_luma * 0.6;
    double dx = 0.0, dy = 0.0;
    for (int b = 0; b < 8; ++b) {
        if (wall_bin_w[b] <= 1e-3) {
            continue;
        }
        double ang = -(double)M_PI + ((double)b + 0.5) * ((double)M_PI * 0.25);
        double delta = wall_means[b] - avg_wall;
        dx += cos(ang) * delta;
        dy += sin(ang) * delta;
    }

    float horiz_mag = (float)hypot(dx, dy);
    float aniso = horiz_mag / max((float)avg_wall, 0.08f);

    /* Determine solar elevation from directional anisotropy:
     * - Low anisotropy (overhead sky radiosity like q2dm1): ~65..72 deg
     *   so sunlight reaches courtyard floors & stairs naturally.
     * - Strong directional wall anisotropy: ~38..58 deg matching baked shadows. */
    float elev_deg = Q_clipf(70.0f - aniso * 48.0f, 38.0f, 72.0f);
    if (floor_lum_w > 1e-3 && pop_bins >= 3) {
        float floor_avg = (float)(floor_lum_sum / floor_lum_w);
        if (floor_avg > (float)avg_wall * 1.10f) {
            elev_deg = max(elev_deg, 58.0f);
        }
    }

    float az_x = 0.35f, az_y = 0.25f;
    if (horiz_mag > 1e-4f && aniso >= 0.05f) {
        az_x = (float)(dx / (double)horiz_mag);
        az_y = (float)(dy / (double)horiz_mag);
    } else if (g_ml.has_skybox_sun) {
        float sx = -g_ml.skybox_sun_dir[0];
        float sy = -g_ml.skybox_sun_dir[1];
        float sl = sqrtf(sx * sx + sy * sy);
        if (sl > 1e-4f) {
            az_x = sx / sl;
            az_y = sy / sl;
        }
    } else {
        float sl = sqrtf(az_x * az_x + az_y * az_y);
        az_x /= sl;
        az_y /= sl;
    }

    float elev_rad = DEG2RAD(elev_deg);
    float cos_e = cosf(elev_rad);
    float sin_e = sinf(elev_rad);
    vec3_t to_sun = { az_x * cos_e, az_y * cos_e, sin_e };
    VectorNormalize(to_sun);

    if (out_sun_dir) {
        /* sun_dir points FROM sun TOWARD ground (z < 0) */
        VectorNegate(to_sun, out_sun_dir);
        ml_clamp_sun_dir(out_sun_dir);
    }
    if (out_sun_color) {
        vec3_t sc = { p85_rgb[0], p85_rgb[1], p85_rgb[2] };
        float mx = max(sc[0], max(sc[1], sc[2]));
        if (mx > 1e-4f) {
            VectorScale(sc, 1.0f / mx, sc);
            /* Preserve map's baked warmth/coolness while keeping clean white headroom */
            for (int c = 0; c < 3; ++c) {
                out_sun_color[c] = Q_clipf(sc[c] * 0.82f + 0.18f, 0.25f, 1.0f);
            }
        } else {
            VectorSet(out_sun_color, 1.0f, 0.95f, 0.86f);
        }
    }
    if (out_sky_ambient) {
        for (int c = 0; c < 3; ++c) {
            out_sky_ambient[c] = Q_clipf(p15_rgb[c], 0.10f, 0.65f);
        }
    }
    if (out_shadow_floor) {
        *out_shadow_floor = shadow_floor;
    }
    if (out_ref_luma) {
        *out_ref_luma = ref_luma;
    }
    return true;
}

/* =========================================================================
 * Automatic 3D Indirect GI Irradiance Grid (16x16x8, 2048 cells = 32 KiB)
 * ========================================================================= */

static void ml_build_gi_grid(const bsp_t *bsp, const vec3_t sky_ambient)
{
    r_gi_grid_t *g = &g_ml.gi_grid;
    memset(g, 0, sizeof(*g));
    if (!bsp || !bsp->nodes || bsp->numnodes <= 0) {
        return;
    }

    vec3_t mins, maxs;
    VectorCopy(bsp->nodes[0].mins, mins);
    VectorCopy(bsp->nodes[0].maxs, maxs);
    for (int i = 0; i < 3; ++i) {
        if (!isfinite(mins[i]) || !isfinite(maxs[i]) || maxs[i] <= mins[i] + 1.0f) {
            mins[i] = -2048.0f;
            maxs[i] =  2048.0f;
        }
        mins[i] -= 32.0f;
        maxs[i] += 32.0f;
        g->mins[i] = mins[i];
        g->maxs[i] = maxs[i];
        g->inv_size[i] = 1.0f / max(maxs[i] - mins[i], 1.0f);
    }

    float *weights = (float *)calloc(R_GI_GRID_CELLS, sizeof(*weights));
    if (!weights) {
        return;
    }

    /* 1. Harvest baked face lightmap averages into enclosing GI cells */
    if (bsp->faces && bsp->numfaces > 0) {
        for (int f = 0; f < bsp->numfaces; ++f) {
            const mface_t *face = &bsp->faces[f];
            if ((!face->lightmap && !face->lightmap_hdr) ||
                face->lm_width == 0 || face->lm_height == 0) {
                continue;
            }
            vec3_t center, normal;
            float area = 0.0f;
            if (!ml_compute_face_geom(bsp, face, center, normal, &area)) {
                continue;
            }
            vec3_t sample_pos;
            VectorMA(center, 16.0f, normal, sample_pos);

            /* Average style-0 lightmap color for low-frequency bounce */
            const int n_lux = (int)face->lm_width * (int)face->lm_height;
            const int step = max(n_lux / 16, 1);
            float lr = 0.0f, lg = 0.0f, lb = 0.0f;
            int cnt = 0;
            if (face->lightmap_hdr) {
                for (int l = 0; l < n_lux; l += step) {
                    const uint32_t packed = face->lightmap_hdr[l];
                    const int exp = (int)((packed >> 27) & 0x1fu) - 15 - 9;
                    const float scale = ldexpf(1.0f, exp);
                    lr += (float)(packed & 0x1ffu) * scale;
                    lg += (float)((packed >> 9) & 0x1ffu) * scale;
                    lb += (float)((packed >> 18) & 0x1ffu) * scale;
                    cnt++;
                }
            } else {
                for (int l = 0; l < n_lux; l += step) {
                    const byte *rgb = face->lightmap + l * 3;
                    lr += (float)rgb[0] * (1.0f / 255.0f);
                    lg += (float)rgb[1] * (1.0f / 255.0f);
                    lb += (float)rgb[2] * (1.0f / 255.0f);
                    cnt++;
                }
            }
            if (cnt <= 0) {
                continue;
            }
            lr /= (float)cnt;
            lg /= (float)cnt;
            lb /= (float)cnt;

            int gx = Q_clip((int)((sample_pos[0] - g->mins[0]) * g->inv_size[0] * (float)R_GI_GRID_X),
                            0, (int)R_GI_GRID_X - 1);
            int gy = Q_clip((int)((sample_pos[1] - g->mins[1]) * g->inv_size[1] * (float)R_GI_GRID_Y),
                            0, (int)R_GI_GRID_Y - 1);
            int gz = Q_clip((int)((sample_pos[2] - g->mins[2]) * g->inv_size[2] * (float)R_GI_GRID_Z),
                            0, (int)R_GI_GRID_Z - 1);
            uint32_t idx = (uint32_t)gx + (uint32_t)gy * R_GI_GRID_X +
                           (uint32_t)gz * (R_GI_GRID_X * R_GI_GRID_Y);
            float w = Q_clipf(sqrtf(area) * 0.05f, 0.25f, 8.0f);
            float sky_e = (f < g_ml.face_sky_count && g_ml.face_sky_exposure)
                ? ((float)g_ml.face_sky_exposure[f] * (1.0f / 255.0f))
                : 0.0f;

            g->base_cells[idx][0] += lr * w;
            g->base_cells[idx][1] += lg * w;
            g->base_cells[idx][2] += lb * w;
            g->base_cells[idx][3] += sky_e * w;
            weights[idx] += w;
        }
    }

    /* 2. Normalize populated cells and incorporate LIGHTGRID_OCTREE when present */
    for (uint32_t gz = 0; gz < R_GI_GRID_Z; ++gz) {
        for (uint32_t gy = 0; gy < R_GI_GRID_Y; ++gy) {
            for (uint32_t gx = 0; gx < R_GI_GRID_X; ++gx) {
                uint32_t idx = gx + gy * R_GI_GRID_X + gz * (R_GI_GRID_X * R_GI_GRID_Y);
                if (weights[idx] > 1e-4f) {
                    float inv = 1.0f / weights[idx];
                    for (int c = 0; c < 4; ++c) {
                        g->base_cells[idx][c] *= inv;
                    }
                }
#ifndef FNTECH2_JOBS_TEST_ONLY
                if (bsp->lightgrid.numnodes > 0 && bsp->lightgrid.samples) {
                    vec3_t cell_pos;
                    cell_pos[0] = g->mins[0] + (((float)gx + 0.5f) / (float)R_GI_GRID_X) *
                                               (g->maxs[0] - g->mins[0]);
                    cell_pos[1] = g->mins[1] + (((float)gy + 0.5f) / (float)R_GI_GRID_Y) *
                                               (g->maxs[1] - g->mins[1]);
                    cell_pos[2] = g->mins[2] + (((float)gz + 0.5f) / (float)R_GI_GRID_Z) *
                                               (g->maxs[2] - g->mins[2]);
                    uint32_t lg_pt[3];
                    bool in_lg = true;
                    for (int a = 0; a < 3; ++a) {
                        float v = (cell_pos[a] - bsp->lightgrid.mins[a]) * bsp->lightgrid.scale[a];
                        if (v < 0.0f || v >= (float)bsp->lightgrid.size[a]) {
                            in_lg = false;
                            break;
                        }
                        lg_pt[a] = (uint32_t)v;
                    }
                    if (in_lg) {
                        const lightgrid_sample_t *s = BSP_LookupLightgrid(&bsp->lightgrid, lg_pt);
                        if (s && s->style != LIGHTGRID_STYLE_OCCLUDED &&
                            s->style != LIGHTGRID_STYLE_UNLIT) {
                            float sr = (float)s->rgb[0] * (1.0f / 255.0f);
                            float sg = (float)s->rgb[1] * (1.0f / 255.0f);
                            float sb = (float)s->rgb[2] * (1.0f / 255.0f);
                            if (weights[idx] > 1e-4f) {
                                g->base_cells[idx][0] = g->base_cells[idx][0] * 0.5f + sr * 0.5f;
                                g->base_cells[idx][1] = g->base_cells[idx][1] * 0.5f + sg * 0.5f;
                                g->base_cells[idx][2] = g->base_cells[idx][2] * 0.5f + sb * 0.5f;
                            } else {
                                g->base_cells[idx][0] = sr;
                                g->base_cells[idx][1] = sg;
                                g->base_cells[idx][2] = sb;
                                weights[idx] = 1.0f;
                            }
                        }
                    }
                }
#endif
            }
        }
    }

    /* 3. Two Jacobi diffusion passes propagate smooth bounce into air & corner cells */
    float (*scratch)[4] = (float (*)[4])malloc(R_GI_GRID_CELLS * sizeof(*scratch));
    float *next_w = (float *)malloc(R_GI_GRID_CELLS * sizeof(*next_w));
    if (scratch && next_w) {
        for (int pass = 0; pass < 2; ++pass) {
            memcpy(scratch, g->base_cells, R_GI_GRID_CELLS * sizeof(*scratch));
            memcpy(next_w, weights, R_GI_GRID_CELLS * sizeof(*next_w));
            for (int gz = 0; gz < (int)R_GI_GRID_Z; ++gz) {
                for (int gy = 0; gy < (int)R_GI_GRID_Y; ++gy) {
                    for (int gx = 0; gx < (int)R_GI_GRID_X; ++gx) {
                        uint32_t idx = (uint32_t)gx + (uint32_t)gy * R_GI_GRID_X +
                                       (uint32_t)gz * (R_GI_GRID_X * R_GI_GRID_Y);
                        float acc[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                        float wsum = 0.0f;
                        if (weights[idx] > 1e-4f) {
                            for (int c = 0; c < 4; ++c) {
                                acc[c] += g->base_cells[idx][c] * 2.0f;
                            }
                            wsum += 2.0f;
                        }
                        static const int dirs[6][3] = {
                            { 1, 0, 0 }, {-1, 0, 0 },
                            { 0, 1, 0 }, { 0,-1, 0 },
                            { 0, 0, 1 }, { 0, 0,-1 },
                        };
                        for (int d = 0; d < 6; ++d) {
                            int nx = gx + dirs[d][0];
                            int ny = gy + dirs[d][1];
                            int nz = gz + dirs[d][2];
                            if (nx < 0 || nx >= (int)R_GI_GRID_X ||
                                ny < 0 || ny >= (int)R_GI_GRID_Y ||
                                nz < 0 || nz >= (int)R_GI_GRID_Z) {
                                continue;
                            }
                            uint32_t nidx = (uint32_t)nx + (uint32_t)ny * R_GI_GRID_X +
                                            (uint32_t)nz * (R_GI_GRID_X * R_GI_GRID_Y);
                            if (weights[nidx] > 1e-4f) {
                                for (int c = 0; c < 4; ++c) {
                                    acc[c] += g->base_cells[nidx][c];
                                }
                                wsum += 1.0f;
                            }
                        }
                        if (wsum > 1e-4f) {
                            float inv = 1.0f / wsum;
                            for (int c = 0; c < 4; ++c) {
                                scratch[idx][c] = acc[c] * inv;
                            }
                            next_w[idx] = max(weights[idx], 0.5f);
                        }
                    }
                }
            }
            memcpy(g->base_cells, scratch, R_GI_GRID_CELLS * sizeof(*scratch));
            memcpy(weights, next_w, R_GI_GRID_CELLS * sizeof(*next_w));
        }
    }
    free(scratch);
    free(next_w);

    /* 4. Add subtle sky ambient floor to empty or sky-exposed cells */
    const float amb_floor_r = max(g_ml.worldspawn_sun.minlight, 0.04f);
    for (uint32_t i = 0; i < R_GI_GRID_CELLS; ++i) {
        if (weights[i] <= 1e-4f) {
            g->base_cells[i][0] = amb_floor_r;
            g->base_cells[i][1] = amb_floor_r;
            g->base_cells[i][2] = amb_floor_r;
        }
        float sw = Q_clipf(g->base_cells[i][3], 0.0f, 1.0f);
        if (sw > 0.01f && sky_ambient) {
            g->base_cells[i][0] = max(g->base_cells[i][0], sky_ambient[0] * sw * 0.45f);
            g->base_cells[i][1] = max(g->base_cells[i][1], sky_ambient[1] * sw * 0.45f);
            g->base_cells[i][2] = max(g->base_cells[i][2], sky_ambient[2] * sw * 0.45f);
        }
        for (int c = 0; c < 3; ++c) {
            g->base_cells[i][c] = Q_clipf(g->base_cells[i][c], 0.02f, 2.0f);
        }
        g->base_cells[i][3] = sw;
    }

    free(weights);
    memcpy(g->dynamic_cells, g->base_cells, sizeof(g->dynamic_cells));
    g->valid = true;
    g->generation++;
    if (g->generation == 0) {
        g->generation = 1;
    }
}

static void ml_free_sky_caches(void)
{
    free(g_ml.face_sky_exposure);
    free(g_ml.face_sky_mixed);
    free(g_ml.luxel_sky_data);
    free(g_ml.luxel_sky_ofs);
    free(g_ml.luxel_sky_w);
    free(g_ml.luxel_sky_h);
    g_ml.face_sky_exposure = NULL;
    g_ml.face_sky_mixed = NULL;
    g_ml.luxel_sky_data = NULL;
    g_ml.luxel_sky_ofs = NULL;
    g_ml.luxel_sky_w = NULL;
    g_ml.luxel_sky_h = NULL;
    g_ml.face_sky_count = 0;
    g_ml.luxel_sky_total_bytes = 0;
    g_ml.luxel_sky_built = false;
}

static bool ml_compute_face_luxel_sky_raw_ex(const bsp_t *bsp,
                                             const ml_face_geom_t *geoms,
                                             int face_index,
                                             const mface_t *surf,
                                             uint8_t *out_sky,
                                             int width,
                                             int height);

typedef struct {
    const bsp_t          *bsp;
    const ml_face_geom_t *geoms;
    const int            *mixed_indices;
    uint32_t              mixed_count;
    const uint32_t       *ofs;
    const uint16_t       *w;
    const uint16_t       *h;
    uint8_t              *data;
} ml_luxel_sky_job_ctx_t;

static void ml_luxel_sky_job(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    ml_luxel_sky_job_ctx_t *j = (ml_luxel_sky_job_ctx_t *)user;
    (void)ctx;
    for (uint32_t idx = begin; idx < end; ++idx) {
        int fi = j->mixed_indices[idx];
        const mface_t *surf = &j->bsp->faces[fi];
        uint32_t o = j->ofs[fi];
        uint16_t fw = j->w[fi];
        uint16_t fh = j->h[fi];
        if (o != UINT32_MAX && fw > 0 && fh > 0) {
            ml_compute_face_luxel_sky_raw_ex(j->bsp, j->geoms, fi, surf,
                                             j->data + o, (int)fw, (int)fh);
        }
    }
}

static void ml_precompute_luxel_sky_parallel(const bsp_t *bsp,
                                             const ml_face_geom_t *geoms)
{
    if (!bsp || !bsp->faces || bsp->numfaces <= 0 || !g_ml.has_sky || !g_ml.face_sky_mixed) {
        return;
    }

    int *mixed_indices = (int *)malloc((size_t)bsp->numfaces * sizeof(int));
    uint32_t *ofs = (uint32_t *)malloc((size_t)bsp->numfaces * sizeof(uint32_t));
    uint16_t *ws = (uint16_t *)calloc((size_t)bsp->numfaces, sizeof(uint16_t));
    uint16_t *hs = (uint16_t *)calloc((size_t)bsp->numfaces, sizeof(uint16_t));
    if (!mixed_indices || !ofs || !ws || !hs) {
        free(mixed_indices);
        free(ofs);
        free(ws);
        free(hs);
        return;
    }

    uint32_t mixed_count = 0;
    size_t total_bytes = 0;
    for (int i = 0; i < bsp->numfaces; ++i) {
        ofs[i] = UINT32_MAX;
        if (!g_ml.face_sky_mixed[i]) {
            continue;
        }
        const mface_t *surf = &bsp->faces[i];
        int w = (int)surf->lm_width;
        int h = (int)surf->lm_height;
        if (!surf->plane || w <= 0 || h <= 0 || w > 65535 || h > 65535) {
            continue;
        }
        size_t sz = (size_t)w * (size_t)h;
        if (total_bytes > UINT32_MAX - sz) {
            break;
        }
        ofs[i] = (uint32_t)total_bytes;
        ws[i] = (uint16_t)w;
        hs[i] = (uint16_t)h;
        total_bytes += sz;
        mixed_indices[mixed_count++] = i;
    }

    if (mixed_count == 0 || total_bytes == 0) {
        free(mixed_indices);
        free(ofs);
        free(ws);
        free(hs);
        g_ml.luxel_sky_built = true;
        return;
    }

    uint8_t *data = (uint8_t *)malloc(total_bytes);
    if (!data) {
        free(mixed_indices);
        free(ofs);
        free(ws);
        free(hs);
        return;
    }

    ml_luxel_sky_job_ctx_t job = {
        .bsp = bsp,
        .geoms = geoms,
        .mixed_indices = mixed_indices,
        .mixed_count = mixed_count,
        .ofs = ofs,
        .w = ws,
        .h = hs,
        .data = data,
    };
    if (Jobs_IsThreaded() && mixed_count >= 16u) {
        Jobs_ParallelFor("map_luxel_sky", mixed_count, 8u, JOB_PRIORITY_HIGH,
                         ml_luxel_sky_job, &job, NULL);
    } else {
        ml_luxel_sky_job(&job, 0u, mixed_count, NULL);
    }

    free(mixed_indices);
    g_ml.luxel_sky_data = data;
    g_ml.luxel_sky_ofs = ofs;
    g_ml.luxel_sky_w = ws;
    g_ml.luxel_sky_h = hs;
    g_ml.luxel_sky_total_bytes = (uint32_t)total_bytes;
    g_ml.luxel_sky_built = true;
}

#if USE_CLIENT && !defined(FNTECH2_JOBS_TEST_ONLY)
#define ML_CACHE_MAGIC   0x32434C4Du /* 'MLC2' */
#define ML_CACHE_VERSION 2u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t bsp_checksum;
    uint32_t numfaces;
    uint32_t sky_face_count;
    uint32_t key_hash;
    uint32_t gi_cell_count;
    uint32_t luxel_total_bytes;
    uint8_t  has_sky;
    uint8_t  has_baked_sun;
    uint8_t  lm_decoupled;
    uint8_t  has_luxel_data;
    float    baked_sun_dir[3];
    float    baked_sun_color[3];
    float    baked_sky_ambient[3];
    float    baked_shadow_floor;
    float    baked_ref_luma;
    float    gi_mins[3];
    float    gi_maxs[3];
    float    gi_inv_size[3];
} ml_heavy_cache_hdr_t;

static uint32_t ml_compute_cache_key_hash(const bsp_t *bsp, const vec3_t amb_hint)
{
    uint32_t h = 2166136261u;
    h = ml_hash_u32(h, (uint32_t)bsp->numfaces);
    h = ml_hash_u32(h, (uint32_t)bsp->numnodes);
    h = ml_hash_u32(h, (uint32_t)bsp->numvertices);
    h = ml_hash_u32(h, bsp->lm_decoupled ? 1u : 0u);
    h = ml_hash_u32(h, bsp->relight ? 1u : 0u);
    if (bsp->relight && bsp->relight->atmosphere.present) {
        h = ml_hash_vec3(h, bsp->relight->atmosphere.sun_direction);
        h = ml_hash_vec3(h, bsp->relight->atmosphere.sun_color);
    }
    h = ml_hash_vec3(h, amb_hint);
    h = ml_hash_u32(h, (uint32_t)llroundf(g_ml.worldspawn_sun.minlight * 100.0f));
    return h;
}

static bool ml_build_cache_path(const bsp_t *bsp, char *out, size_t out_size)
{
    char rel[128];
    if (Q_snprintf(rel, sizeof(rel), "maplights/ml_%08x_%d.bin",
                   bsp->checksum, bsp->numfaces) >= sizeof(rel)) {
        return false;
    }
    return FS_Storage_BuildCacheFilePath(rel, out, out_size);
}

static bool ml_try_load_heavy_cache(const bsp_t *bsp, uint32_t key_hash)
{
    if (!bsp || !bsp->faces || bsp->numfaces <= 0 ||
        (r_map_lights_cache && !r_map_lights_cache->integer)) {
        return false;
    }
    char path[MAX_OSPATH];
    if (!ml_build_cache_path(bsp, path, sizeof(path))) {
        return false;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return false;
    }

    ml_heavy_cache_hdr_t hdr;
    bool ok = false;
    uint8_t *face_sky = NULL;
    uint8_t *face_mixed = NULL;
    uint32_t *lux_ofs = NULL;
    uint16_t *lux_w = NULL;
    uint16_t *lux_h = NULL;
    uint8_t *lux_data = NULL;

    if (fread(&hdr, sizeof(hdr), 1, fp) != 1) {
        goto fail;
    }
    if (hdr.magic != ML_CACHE_MAGIC ||
        hdr.version != ML_CACHE_VERSION ||
        hdr.bsp_checksum != bsp->checksum ||
        hdr.numfaces != (uint32_t)bsp->numfaces ||
        hdr.sky_face_count != g_ml.sky_face_count ||
        hdr.key_hash != key_hash ||
        hdr.gi_cell_count != R_GI_GRID_CELLS ||
        hdr.has_sky != (g_ml.has_sky ? 1u : 0u) ||
        hdr.lm_decoupled != (bsp->lm_decoupled ? 1u : 0u) ||
        hdr.luxel_total_bytes > 64u * 1024u * 1024u) {
        goto fail;
    }

    const size_t nf = (size_t)bsp->numfaces;
    face_sky = (uint8_t *)malloc(nf);
    face_mixed = (uint8_t *)malloc(nf);
    if (!face_sky || !face_mixed) {
        goto fail;
    }
    if (fread(face_sky, 1, nf, fp) != nf ||
        fread(face_mixed, 1, nf, fp) != nf) {
        goto fail;
    }

    if (hdr.has_luxel_data && hdr.luxel_total_bytes > 0) {
        lux_ofs = (uint32_t *)malloc(nf * sizeof(uint32_t));
        lux_w = (uint16_t *)malloc(nf * sizeof(uint16_t));
        lux_h = (uint16_t *)malloc(nf * sizeof(uint16_t));
        lux_data = (uint8_t *)malloc(hdr.luxel_total_bytes);
        if (!lux_ofs || !lux_w || !lux_h || !lux_data) {
            goto fail;
        }
        if (fread(lux_ofs, sizeof(uint32_t), nf, fp) != nf ||
            fread(lux_w, sizeof(uint16_t), nf, fp) != nf ||
            fread(lux_h, sizeof(uint16_t), nf, fp) != nf ||
            fread(lux_data, 1, hdr.luxel_total_bytes, fp) != hdr.luxel_total_bytes) {
            goto fail;
        }
        /* Validate every cached luxel range against buffer bounds */
        for (size_t i = 0; i < nf; ++i) {
            if (lux_ofs[i] != UINT32_MAX) {
                uint64_t end = (uint64_t)lux_ofs[i] + (uint64_t)lux_w[i] * (uint64_t)lux_h[i];
                if (end > (uint64_t)hdr.luxel_total_bytes) {
                    goto fail;
                }
            }
        }
    }

    r_gi_grid_t *g = &g_ml.gi_grid;
    if (fread(g->base_cells, sizeof(g->base_cells), 1, fp) != 1) {
        goto fail;
    }

    g_ml.face_sky_exposure = face_sky;
    g_ml.face_sky_mixed = face_mixed;
    g_ml.face_sky_count = bsp->numfaces;
    g_ml.has_baked_sun = (hdr.has_baked_sun != 0);
    VectorCopy(hdr.baked_sun_dir, g_ml.baked_sun_dir);
    VectorCopy(hdr.baked_sun_color, g_ml.baked_sun_color);
    VectorCopy(hdr.baked_sky_ambient, g_ml.baked_sky_ambient);
    g_ml.baked_shadow_floor = hdr.baked_shadow_floor;
    g_ml.baked_ref_luma = hdr.baked_ref_luma;

    g_ml.luxel_sky_ofs = lux_ofs;
    g_ml.luxel_sky_w = lux_w;
    g_ml.luxel_sky_h = lux_h;
    g_ml.luxel_sky_data = lux_data;
    g_ml.luxel_sky_total_bytes = hdr.luxel_total_bytes;
    g_ml.luxel_sky_built = true;

    VectorCopy(hdr.gi_mins, g->mins);
    VectorCopy(hdr.gi_maxs, g->maxs);
    VectorCopy(hdr.gi_inv_size, g->inv_size);
    memcpy(g->dynamic_cells, g->base_cells, sizeof(g->dynamic_cells));
    g->valid = true;
    g->generation++;
    if (g->generation == 0) {
        g->generation = 1;
    }

    ok = true;
    fclose(fp);
    return ok;

fail:
    fclose(fp);
    free(face_sky);
    free(face_mixed);
    free(lux_ofs);
    free(lux_w);
    free(lux_h);
    free(lux_data);
    return false;
}

static void ml_save_heavy_cache(const bsp_t *bsp, uint32_t key_hash)
{
    if (!bsp || !bsp->faces || bsp->numfaces <= 0 ||
        !g_ml.face_sky_exposure || !g_ml.face_sky_mixed || !g_ml.gi_grid.valid ||
        (r_map_lights_cache && !r_map_lights_cache->integer)) {
        return;
    }
    char path[MAX_OSPATH];
    char tmp_path[MAX_OSPATH];
    if (!ml_build_cache_path(bsp, path, sizeof(path)) ||
        Q_snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path) >= sizeof(tmp_path)) {
        return;
    }
    FS_CreatePath(path);
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        return;
    }

    const bool has_lux = g_ml.luxel_sky_data && g_ml.luxel_sky_ofs &&
                         g_ml.luxel_sky_w && g_ml.luxel_sky_h &&
                         g_ml.luxel_sky_total_bytes > 0;
    ml_heavy_cache_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = ML_CACHE_MAGIC;
    hdr.version = ML_CACHE_VERSION;
    hdr.bsp_checksum = bsp->checksum;
    hdr.numfaces = (uint32_t)bsp->numfaces;
    hdr.sky_face_count = g_ml.sky_face_count;
    hdr.key_hash = key_hash;
    hdr.gi_cell_count = R_GI_GRID_CELLS;
    hdr.luxel_total_bytes = has_lux ? g_ml.luxel_sky_total_bytes : 0u;
    hdr.has_sky = g_ml.has_sky ? 1u : 0u;
    hdr.has_baked_sun = g_ml.has_baked_sun ? 1u : 0u;
    hdr.lm_decoupled = bsp->lm_decoupled ? 1u : 0u;
    hdr.has_luxel_data = has_lux ? 1u : 0u;
    VectorCopy(g_ml.baked_sun_dir, hdr.baked_sun_dir);
    VectorCopy(g_ml.baked_sun_color, hdr.baked_sun_color);
    VectorCopy(g_ml.baked_sky_ambient, hdr.baked_sky_ambient);
    hdr.baked_shadow_floor = g_ml.baked_shadow_floor;
    hdr.baked_ref_luma = g_ml.baked_ref_luma;
    VectorCopy(g_ml.gi_grid.mins, hdr.gi_mins);
    VectorCopy(g_ml.gi_grid.maxs, hdr.gi_maxs);
    VectorCopy(g_ml.gi_grid.inv_size, hdr.gi_inv_size);

    const size_t nf = (size_t)bsp->numfaces;
    bool ok = (fwrite(&hdr, sizeof(hdr), 1, fp) == 1) &&
              (fwrite(g_ml.face_sky_exposure, 1, nf, fp) == nf) &&
              (fwrite(g_ml.face_sky_mixed, 1, nf, fp) == nf);
    if (ok && has_lux) {
        ok = (fwrite(g_ml.luxel_sky_ofs, sizeof(uint32_t), nf, fp) == nf) &&
             (fwrite(g_ml.luxel_sky_w, sizeof(uint16_t), nf, fp) == nf) &&
             (fwrite(g_ml.luxel_sky_h, sizeof(uint16_t), nf, fp) == nf) &&
             (fwrite(g_ml.luxel_sky_data, 1, hdr.luxel_total_bytes, fp) == hdr.luxel_total_bytes);
    }
    if (ok) {
        ok = (fwrite(g_ml.gi_grid.base_cells, sizeof(g_ml.gi_grid.base_cells), 1, fp) == 1);
    }
    if (fclose(fp) != 0) {
        ok = false;
    }
    if (ok) {
        (void)remove(path);
        if (rename(tmp_path, path) != 0) {
            (void)remove(tmp_path);
        }
    } else {
        (void)remove(tmp_path);
    }
}
#endif

static bool ml_needs_heavy_lighting(void)
{
    if (R_MapLights_GetMode() != R_LIGHTING_CLASSIC) {
        return true;
    }
    cvar_t *sun_cv = Cvar_FindVar("r_shadow_sun");
    if (sun_cv && sun_cv->integer != 0) {
        return true;
    }
    return false;
}

static void ml_build_heavy_lighting(const bsp_t *bsp)
{
    if (!bsp || g_ml.heavy_built) {
        return;
    }
    const uint64_t t0 = Sys_Microseconds();
#ifndef FNTECH2_JOBS_TEST_ONLY
    const uint64_t t_perf = R_LoadPerf_BeginStage();
#endif
    g_ml.heavy_built = true;

    /* 2. Pull any sidecar lights already parsed by R_PresentationFX_ResetMap */
    const r_map_light_set_t *sidecar = R_MapLights_GetCurrent();
    if (sidecar && sidecar->count > 0) {
        for (uint32_t i = 0; i < sidecar->count && g_ml.light_count < R_MAP_LIGHTS_MAX_EXTRACTED; ++i) {
            const r_map_static_light_t *sl = &sidecar->lights[i];
            if (!sl->from_sidecar) {
                continue;
            }
            r_map_light_t lt;
            memset(&lt, 0, sizeof(lt));
            VectorCopy(sl->origin, lt.origin);
            VectorCopy(sl->color, lt.color);
            lt.radius = sl->radius;
            lt.intensity = sl->intensity;
            lt.is_spot = sl->is_spot;
            VectorCopy(sl->spot_dir, lt.direction);
            lt.cone_cos = sl->spot_cone_cos;
            lt.cast_shadow = sl->cast_shadow;
            lt.source = R_MAPLIGHT_SIDECAR;
            lt.stable_id = 0x53430000u | (i & 0xFFFFu);
            lt.leaf_cluster = -1;
            lt.cookie_rotation = sl->cookie_rotation;
            if (sl->cookie_path[0]) {
                int slot = R_LightCookies_RegisterCustom(sl->cookie_path, sl->cookie_is_ies);
                lt.cookie_index = (slot > 0 && slot < R_LIGHT_COOKIE_MAX_LAYERS)
                    ? (uint8_t)slot : sl->cookie_index;
            } else {
                lt.cookie_index = sl->cookie_index;
            }
            g_ml.lights[g_ml.light_count++] = lt;
            g_ml.sidecar_light_count++;
        }
    }

    /* 3b. Extract BSP entitystring lights & worldspawn sun keys */
    if (bsp->entitystring && bsp->entitystring[0]) {
        const bool is_q1 = (bsp->q1_data != NULL);
        uint32_t avail = R_MAP_LIGHTS_MAX_EXTRACTED - g_ml.light_count;
        uint32_t added = R_MapLights_ParseEntityString(
            bsp->entitystring, is_q1,
            g_ml.lights + g_ml.light_count, avail,
            &g_ml.worldspawn_sun);
        g_ml.light_count += added;
        g_ml.entity_light_count = added;
    }

    /* 4. If worldspawn specifies a skybox name, analyze it right now */
    if (g_ml.has_sky && g_ml.worldspawn_sun.sky_name[0]) {
        R_MapLights_OnSkyChanged(g_ml.worldspawn_sun.sky_name);
    }

    /* 5. Extract & spatially coalesce SURF_LIGHT / emissive faces */
    if (g_ml.light_count < R_MAP_LIGHTS_MAX_EXTRACTED) {
        uint32_t avail = min(R_MAP_LIGHTS_MAX_EXTRACTED - g_ml.light_count, 256u);
        uint32_t added = R_MapLights_ExtractEmissiveSurfaces(
            bsp, g_ml.lights + g_ml.light_count, avail);
        g_ml.light_count += added;
        g_ml.emissive_light_count = added;
    }

    /* 6. Cache leaf clusters for fast PVS culling of extracted map lights */
    if (bsp->nodes) {
        for (uint32_t i = 0; i < g_ml.light_count; ++i) {
            const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, g_ml.lights[i].origin);
            g_ml.lights[i].leaf_cluster = leaf ? leaf->cluster : -1;
        }
    }

    vec3_t pre_amb_hint = { 0.24f, 0.28f, 0.36f };
    if (g_ml.has_skybox_sun) {
        VectorCopy(g_ml.skybox_ambient, pre_amb_hint);
    } else if (g_ml.worldspawn_sun.has_sun) {
        VectorCopy(g_ml.worldspawn_sun.sky_ambient, pre_amb_hint);
    }

    bool cache_hit = false;
#if USE_CLIENT && !defined(FNTECH2_JOBS_TEST_ONLY)
    const uint32_t cache_key_hash = ml_compute_cache_key_hash(bsp, pre_amb_hint);
    cache_hit = ml_try_load_heavy_cache(bsp, cache_key_hash);
#endif

    if (!cache_hit) {
        /* 7. Compute sun-independent per-face sky-dome openness in parallel via Jobs_ParallelFor */
        ml_face_geom_t *geoms = (g_ml.has_sky && bsp->faces && bsp->numfaces > 0)
            ? ml_build_face_geoms_parallel(bsp) : NULL;

        if (bsp->faces && bsp->numfaces > 0) {
            g_ml.face_sky_exposure = calloc((size_t)bsp->numfaces, sizeof(uint8_t));
            g_ml.face_sky_mixed = calloc((size_t)bsp->numfaces, sizeof(uint8_t));
            if (g_ml.face_sky_exposure && g_ml.face_sky_mixed) {
                g_ml.face_sky_count = bsp->numfaces;
                if (g_ml.has_sky) {
                    ml_sky_job_ctx_t job;
                    job.bsp = bsp;
                    job.geoms = geoms;
                    job.face_sky = g_ml.face_sky_exposure;
                    job.face_mixed = g_ml.face_sky_mixed;

                    if (Jobs_IsThreaded() && bsp->numfaces >= 128) {
                        Jobs_ParallelFor("map_sky_exposure", (uint32_t)bsp->numfaces, 64u,
                                         JOB_PRIORITY_HIGH, ml_sky_exposure_job, &job, NULL);
                    } else {
                        ml_sky_exposure_job(&job, 0u, (uint32_t)bsp->numfaces, NULL);
                    }

                    /* 7b. Extract natural sun direction, color, ambient bounce, and
                     * baked shadow floor directly from sky-exposed baked lightmaps. */
                    g_ml.has_baked_sun = R_MapLights_AnalyzeBakedSun(
                        bsp, g_ml.face_sky_exposure, g_ml.face_sky_count,
                        g_ml.baked_sun_dir, g_ml.baked_sun_color,
                        g_ml.baked_sky_ambient,
                        &g_ml.baked_shadow_floor, &g_ml.baked_ref_luma);

                    /* 7c. Precompute per-luxel sky masks for mixed faces ONCE in parallel
                     * so CPU + GPU lightmap uploaders never trace them serially twice. */
                    ml_precompute_luxel_sky_parallel(bsp, geoms);
                }
            }
        }
        free(geoms);

        /* 8. Synthesize automatic indirect GI bounce grid from baked lightmaps / LIGHTGRID_OCTREE */
        vec3_t amb_hint = { 0.24f, 0.28f, 0.36f };
        if (g_ml.has_baked_sun) {
            VectorCopy(g_ml.baked_sky_ambient, amb_hint);
        } else {
            VectorCopy(pre_amb_hint, amb_hint);
        }
        ml_build_gi_grid(bsp, amb_hint);

#if USE_CLIENT && !defined(FNTECH2_JOBS_TEST_ONLY)
        ml_save_heavy_cache(bsp, cache_key_hash);
#endif
    }

    g_ml.sky_data_gen++;
    if (g_ml.sky_data_gen == 0) {
        g_ml.sky_data_gen = 1;
    }

    const uint64_t t1 = Sys_Microseconds();
    g_ml.build_ms += (float)(t1 >= t0 ? (t1 - t0) : 0ULL) * 0.001f;
#ifndef FNTECH2_JOBS_TEST_ONLY
    R_LoadPerf_EndStage(LOAD_STAGE_MAP_LIGHTS, t_perf);
#endif
}

void R_MapLights_Init(void)
{
    ml_free_sky_caches();
    memset(&g_ml, 0, sizeof(g_ml));
    R_MapLights_RegisterCvars();
}

void R_MapLights_Shutdown(void)
{
    ml_free_sky_caches();
    memset(&g_ml, 0, sizeof(g_ml));
}

void R_MapLights_BuildForBsp(const bsp_t *bsp, const char *map_name)
{
    const uint64_t t0 = Sys_Microseconds();
    (void)map_name;

    uint32_t prev_gen = g_ml.sky_data_gen;
    ml_free_sky_caches();
    g_ml.light_count = 0;
    g_ml.entity_light_count = 0;
    g_ml.emissive_light_count = 0;
    g_ml.sidecar_light_count = 0;
    g_ml.sky_face_count = 0;
    g_ml.sky_total_area = 0.0f;
    g_ml.has_sky = false;
    g_ml.bsp = bsp;
    g_ml.bsp_checksum = bsp ? bsp->checksum : 0u;
    g_ml.has_baked_sun = false;
    g_ml.baked_shadow_floor = 0.42f;
    g_ml.baked_ref_luma = 0.72f;
    g_ml.heavy_built = false;
    g_ml.sky_data_gen = prev_gen + 1u;
    if (g_ml.sky_data_gen == 0) {
        g_ml.sky_data_gen = 1;
    }
    memset(&g_ml.worldspawn_sun, 0, sizeof(g_ml.worldspawn_sun));
    memset(&g_ml.gi_grid, 0, sizeof(g_ml.gi_grid));
    memset(&g_ml.gi_bounce_ema, 0, sizeof(g_ml.gi_bounce_ema));
    g_ml.gi_bounce_frame = 0;
    g_ml.build_ms = 0.0f;

    if (!bsp) {
        return;
    }

    /* 1. Count SURF_SKY faces so purely indoor maps auto-disable Sun CSM */
    if (bsp->faces && bsp->numfaces > 0) {
        for (int i = 0; i < bsp->numfaces; ++i) {
            const mface_t *face = &bsp->faces[i];
            if (!face->texinfo) {
                continue;
            }
            const int flags = face->texinfo->c.flags | face->drawflags;
            if (flags & SURF_SKY) {
                g_ml.sky_face_count++;
                vec3_t c, n;
                float area = 0.0f;
                if (ml_compute_face_geom(bsp, face, c, n, &area)) {
                    g_ml.sky_total_area += area;
                }
            }
        }
        g_ml.has_sky = (g_ml.sky_face_count > 0);
    }

    /* 3a. Always extract portal/camera targets even in classic lighting mode */
    R_Portals_ClearMapTargets();
    if (bsp->entitystring && bsp->entitystring[0]) {
        R_Portals_ParseMapEntities(bsp->entitystring);
    }

    const uint64_t t1 = Sys_Microseconds();
    g_ml.build_ms = (float)(t1 >= t0 ? (t1 - t0) : 0ULL) * 0.001f;

    /* Defer heavy sky-dome raytracing, luxel sky baking, baked-sun analysis,
     * and GI grid synthesis until hybrid/realtime lighting or sun shadows are active. */
    if (ml_needs_heavy_lighting()) {
        ml_build_heavy_lighting(bsp);
    }
}

uint32_t R_MapLights_GetSkyDataGeneration(void)
{
    return g_ml.sky_data_gen;
}

float R_MapLights_GetFaceSkyExposure(int face_index)
{
    if (!g_ml.face_sky_exposure || face_index < 0 || face_index >= g_ml.face_sky_count) {
        return g_ml.has_sky ? 0.0f : 0.0f;
    }
    return (float)g_ml.face_sky_exposure[face_index] * (1.0f / 255.0f);
}

bool R_MapLights_IsFaceSkyMixed(int face_index)
{
    if (!g_ml.face_sky_mixed || face_index < 0 || face_index >= g_ml.face_sky_count) {
        return false;
    }
    return g_ml.face_sky_mixed[face_index] != 0;
}

void R_MapLights_ResolveFrameState(const bsp_t *bsp,
                                   const vec3_t manual_sun_dir,
                                   bool manual_sun_enabled,
                                   r_map_lighting_info_t *out_info)
{
    r_map_lighting_info_t info;
    memset(&info, 0, sizeof(info));

    info.mode = R_MapLights_GetMode();
    if (!g_ml.heavy_built && g_ml.bsp &&
        (info.mode != R_LIGHTING_CLASSIC || manual_sun_enabled)) {
        ml_build_heavy_lighting(g_ml.bsp);
    }
    info.gi_mode = R_MapLights_GetGiMode();
    info.gi_strength = r_realtime_gi_strength
        ? Q_clipf(r_realtime_gi_strength->value, 0.0f, 2.0f) : 1.0f;
    info.direct_scale = r_realtime_direct_scale
        ? Q_clipf(r_realtime_direct_scale->value, 0.1f, 4.0f) : 1.0f;
    info.ssao_mode = R_MapLights_GetSsaoMode();
    info.ssao_strength = r_ssao_strength
        ? Q_clipf(r_ssao_strength->value, 0.0f, 2.0f) : 0.75f;
    info.ssao_radius = r_ssao_radius
        ? Q_clipf(r_ssao_radius->value, 4.0f, 96.0f) : 24.0f;
    info.entity_light_count = g_ml.entity_light_count;
    info.emissive_light_count = g_ml.emissive_light_count;
    info.sidecar_light_count = g_ml.sidecar_light_count;
    info.injected_light_count = g_ml.last_info.injected_light_count;
    info.sky_face_count = g_ml.sky_face_count;
    info.has_sky = g_ml.has_sky;
    info.build_ms = g_ml.build_ms;

    VectorSet(info.sun_dir, 0.3f, 0.5f, -1.0f);
    VectorNormalize(info.sun_dir);
    VectorSet(info.sun_color, 1.0f, 0.95f, 0.86f);
    info.sun_intensity = 1.0f;
    VectorSet(info.sky_ambient, 0.24f, 0.28f, 0.36f);
    info.sun_shadow_floor = g_ml.has_baked_sun ? g_ml.baked_shadow_floor : 0.42f;
    info.sun_ref_luma = g_ml.has_baked_sun ? g_ml.baked_ref_luma : 0.72f;
    if (g_ml.has_baked_sun) {
        VectorCopy(g_ml.baked_sky_ambient, info.sky_ambient);
    } else if (g_ml.has_skybox_sun) {
        VectorCopy(g_ml.skybox_ambient, info.sky_ambient);
    }

    const bool auto_sun = (!r_sun_auto || r_sun_auto->integer != 0);
    const bool mode_wants_sun = (info.mode != R_LIGHTING_CLASSIC);
    const bool want_sun = manual_sun_enabled || (mode_wants_sun && auto_sun);

    if (!want_sun) {
        info.sun_active = false;
        info.sun_source = R_SUN_SRC_NONE;
    } else if (auto_sun && !g_ml.has_sky && !manual_sun_enabled) {
        /* 0-sky indoor map: automatically disable directional Sun CSM */
        info.sun_active = false;
        info.sun_source = R_SUN_SRC_NONE;
    } else {
        info.sun_active = true;
        const r_map_light_set_t *sidecar = R_MapLights_GetCurrent();
        bool relight_sun = false;
        if (bsp && bsp->relight && bsp->relight->atmosphere.present &&
            bsp->relight->atmosphere.has_sun) {
            if (!r_relight_atmosphere) {
                r_relight_atmosphere = Cvar_FindVar("r_relight_atmosphere");
            }
            if (!r_relight_atmosphere || r_relight_atmosphere->integer != 0) {
                relight_sun = true;
            }
        }

        if (!auto_sun) {
            if (manual_sun_dir && VectorLengthSquared(manual_sun_dir) > 1e-5f) {
                VectorCopy(manual_sun_dir, info.sun_dir);
                VectorNormalize(info.sun_dir);
            }
            info.sun_source = R_SUN_SRC_MANUAL;
        } else if (sidecar && sidecar->has_sun_override) {
            VectorCopy(sidecar->sun_dir, info.sun_dir);
            ml_clamp_sun_dir(info.sun_dir);
            VectorCopy(sidecar->sun_color, info.sun_color);
            info.sun_intensity = max(sidecar->sun_intensity, 0.1f);
            info.sun_source = R_SUN_SRC_SIDECAR;
        } else if (relight_sun) {
            VectorCopy(bsp->relight->atmosphere.sun_direction, info.sun_dir);
            ml_clamp_sun_dir(info.sun_dir);
            VectorCopy(bsp->relight->atmosphere.sun_color, info.sun_color);
            info.sun_source = R_SUN_SRC_SIDECAR;
        } else {
            vec3_t s3d_dir, s3d_col, s3d_amb;
            float s3d_int = 1.0f;
            bool s3d_override = false;
            const bool have_s3d_sun = R_Sky3D_GetWorldSun(
                s3d_dir, s3d_col, &s3d_int, s3d_amb, &s3d_override);
            if (have_s3d_sun && s3d_override) {
                VectorCopy(s3d_dir, info.sun_dir);
                ml_clamp_sun_dir(info.sun_dir);
                VectorCopy(s3d_col, info.sun_color);
                VectorCopy(s3d_amb, info.sky_ambient);
                info.sun_intensity = s3d_int;
                info.sun_source = R_SUN_SRC_SKY3D;
            } else if (g_ml.worldspawn_sun.has_sun_dir) {
                VectorCopy(g_ml.worldspawn_sun.sun_dir, info.sun_dir);
                ml_clamp_sun_dir(info.sun_dir);
                if (g_ml.worldspawn_sun.has_sun_color) {
                    VectorCopy(g_ml.worldspawn_sun.sun_color, info.sun_color);
                } else if (g_ml.has_baked_sun) {
                    VectorCopy(g_ml.baked_sun_color, info.sun_color);
                }
                info.sun_intensity = max(g_ml.worldspawn_sun.sun_intensity, 0.25f);
                info.sun_source = R_SUN_SRC_WORLDSPAWN;
            } else if (have_s3d_sun) {
                VectorCopy(s3d_dir, info.sun_dir);
                ml_clamp_sun_dir(info.sun_dir);
                VectorCopy(s3d_col, info.sun_color);
                VectorCopy(s3d_amb, info.sky_ambient);
                info.sun_intensity = s3d_int;
                info.sun_source = R_SUN_SRC_SKY3D;
            } else if (g_ml.has_baked_sun) {
                VectorCopy(g_ml.baked_sun_dir, info.sun_dir);
                if (g_ml.worldspawn_sun.has_sun_color) {
                    VectorCopy(g_ml.worldspawn_sun.sun_color, info.sun_color);
                } else {
                    VectorCopy(g_ml.baked_sun_color, info.sun_color);
                }
                VectorCopy(g_ml.baked_sky_ambient, info.sky_ambient);
                info.sun_intensity = g_ml.worldspawn_sun.has_sun
                    ? max(g_ml.worldspawn_sun.sun_intensity, 0.55f) : 1.0f;
                info.sun_source = R_SUN_SRC_BAKED_LM;
            } else if (g_ml.worldspawn_sun.has_sun) {
                VectorCopy(g_ml.worldspawn_sun.sun_dir, info.sun_dir);
                ml_clamp_sun_dir(info.sun_dir);
                VectorCopy(g_ml.worldspawn_sun.sun_color, info.sun_color);
                info.sun_intensity = max(g_ml.worldspawn_sun.sun_intensity, 0.25f);
                info.sun_source = R_SUN_SRC_WORLDSPAWN;
            } else if (g_ml.has_skybox_sun) {
                VectorCopy(g_ml.skybox_sun_dir, info.sun_dir);
                VectorCopy(g_ml.skybox_sun_color, info.sun_color);
                VectorCopy(g_ml.skybox_ambient, info.sky_ambient);
                info.sun_intensity = 1.0f;
                info.sun_source = R_SUN_SRC_SKYBOX;
            } else if (g_ml.has_sky) {
                if (manual_sun_dir && VectorLengthSquared(manual_sun_dir) > 1e-5f) {
                    VectorCopy(manual_sun_dir, info.sun_dir);
                    ml_clamp_sun_dir(info.sun_dir);
                }
                info.sun_source = R_SUN_SRC_OUTDOOR_FALLBACK;
            } else {
                /* User forced manual r_shadow_sun 1 on an indoor map */
                if (manual_sun_dir && VectorLengthSquared(manual_sun_dir) > 1e-5f) {
                    VectorCopy(manual_sun_dir, info.sun_dir);
                    VectorNormalize(info.sun_dir);
                }
                info.sun_source = R_SUN_SRC_MANUAL;
            }
        }
    }

    g_ml.last_info = info;
    if (out_info) {
        *out_info = info;
    }
}

static int ml_cmp_scored_desc(const void *a, const void *b)
{
    const ml_scored_light_t *la = (const ml_scored_light_t *)a;
    const ml_scored_light_t *lb = (const ml_scored_light_t *)b;
    if (lb->score > la->score) return 1;
    if (lb->score < la->score) return -1;
    return (la->index < lb->index) ? -1 : ((la->index > lb->index) ? 1 : 0);
}

int R_MapLights_GatherFrameLights(const bsp_t *bsp,
                                  const refdef_t *fd,
                                  bool include_sidecar,
                                  bool include_surface_proxies,
                                  dlight_t *out_dlights,
                                  int max_dlights)
{
    if (!fd || !out_dlights || max_dlights <= 0) {
        return 0;
    }

    int base_n = (fd->dlights && fd->num_dlights > 0)
        ? min(fd->num_dlights, max_dlights) : 0;
    if (base_n > 0) {
        memcpy(out_dlights, fd->dlights, (size_t)base_n * sizeof(dlight_t));
    }

    const r_lighting_mode_t mode = R_MapLights_GetMode();
    if (mode != R_LIGHTING_CLASSIC && !g_ml.heavy_built && g_ml.bsp) {
        ml_build_heavy_lighting(g_ml.bsp);
    }
    if (mode == R_LIGHTING_CLASSIC) {
        /* Preserve exact REND-08 classic behavior & byte-identical zero-cost rollback */
        int total_n = R_MapLights_AppendToDlights(
            fd->vieworg, include_sidecar, include_surface_proxies,
            out_dlights, base_n, max_dlights);
        g_ml.last_info.injected_light_count = (uint32_t)max(total_n - base_n, 0);
        return total_n;
    }

    if (g_ml.light_count == 0 || base_n >= max_dlights) {
        g_ml.last_info.injected_light_count = 0;
        return base_n;
    }

    const int user_cap = r_map_lights_max
        ? Q_clip(r_map_lights_max->integer, 0, max_dlights) : 192;
    const int mode_cap = (mode == R_LIGHTING_HYBRID)
        ? min(user_cap, min(max_dlights - base_n, 24))
        : min(user_cap, max_dlights - base_n);
    if (mode_cap <= 0) {
        g_ml.last_info.injected_light_count = 0;
        return base_n;
    }

    /* 1-hop PVS filter around camera leaf so lights behind solid walls do not bleed */
    visrow_t cam_pvs;
    bool has_pvs = false;
    if (bsp && bsp->vis && bsp->nodes) {
        const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, fd->vieworg);
        if (leaf && leaf->cluster >= 0) {
            BSP_ClusterVis(bsp, &cam_pvs, leaf->cluster, DVIS_PVS);
            has_pvs = true;
        }
    }

    ml_scored_light_t *scored = g_ml.scored_scratch;
    uint32_t scored_count = 0;
    const bool full_light_mode = (mode == R_LIGHTING_REALTIME ||
                                  mode == R_LIGHTING_RT_HYBRID ||
                                  mode == R_LIGHTING_RT_FULL);
    const float max_dist = full_light_mode ? 2400.0f : 1400.0f;
    const float max_dist2 = max_dist * max_dist;

    for (uint32_t i = 0; i < g_ml.light_count; ++i) {
        const r_map_light_t *ml = &g_ml.lights[i];
        if (ml->source == R_MAPLIGHT_EMISSIVE && mode == R_LIGHTING_HYBRID &&
            !include_surface_proxies) {
            continue;
        }

        /* Evaluate live lightstyle from fd->lightstyles[] */
        float style_w = 1.0f;
        if (fd->lightstyles && (unsigned)ml->lightstyle < MAX_LIGHTSTYLES) {
            style_w = fd->lightstyles[ml->lightstyle].white;
            if (!isfinite(style_w)) {
                style_w = 1.0f;
            }
            if (style_w <= 0.01f) {
                continue;
            }
            style_w = Q_clipf(style_w, 0.0f, 3.0f);
        } else if (ml->start_off) {
            continue;
        }

        float dist2 = DistanceSquared(fd->vieworg, ml->origin);
        if (dist2 > max_dist2) {
            continue;
        }

        if (has_pvs && ml->leaf_cluster >= 0 &&
            (ml->leaf_cluster >> 3) < bsp->visrowsize &&
            !Q_IsBitSet(cam_pvs.b, ml->leaf_cluster)) {
            continue;
        }

        /* Deduplicate against existing game dlights (e.g. q2re CS_SHADOWLIGHTS) */
        bool dup = false;
        for (int k = 0; k < base_n; ++k) {
            if (DistanceSquared(out_dlights[k].origin, ml->origin) < (40.0f * 40.0f)) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }

        float dist = sqrtf(max(dist2, 1.0f));
        float score = (ml->intensity * style_w * (ml->radius + 64.0f)) / (dist + 64.0f);
        if (ml->source == R_MAPLIGHT_SIDECAR) {
            score *= 1.5f;
        } else if (ml->cast_shadow) {
            score *= 1.25f;
        }

        scored[scored_count].index = i;
        scored[scored_count].score = score;
        scored[scored_count].style_weight = style_w;
        scored_count++;
    }

    if (scored_count > 1) {
        qsort(scored, scored_count, sizeof(scored[0]), ml_cmp_scored_desc);
    }

    int out_count = base_n;
    const float mode_scale = (mode == R_LIGHTING_HYBRID) ? 0.25f : 0.85f;
    const int limit = min(base_n + mode_cap, max_dlights);

    for (uint32_t s = 0; s < scored_count && out_count < limit; ++s) {
        const r_map_light_t *ml = &g_ml.lights[scored[s].index];
        dlight_t *dl = &out_dlights[out_count++];
        memset(dl, 0, sizeof(*dl));
        VectorCopy(ml->origin, dl->origin);
        VectorCopy(ml->origin, dl->sphere);
        VectorCopy(ml->color, dl->color);
        dl->radius = ml->radius;
        dl->sphere[3] = ml->radius;
        dl->intensity = ml->intensity * scored[s].style_weight * mode_scale;
        dl->shadow_stable_id = ml->stable_id;
        dl->shadow_source_index = -1;
        dl->shadow_lightstyle = ml->lightstyle;
        const bool hero_hybrid_shadow =
            (mode == R_LIGHTING_HYBRID) && ml->cast_shadow &&
            ml->radius >= 180.0f && ml->intensity >= 0.50f;
        dl->shadow = (ml->cast_shadow && (full_light_mode ||
                      ml->source == R_MAPLIGHT_SIDECAR || hero_hybrid_shadow))
            ? DL_SHADOW_LIGHT : DL_SHADOW_NONE;
        if (ml->is_spot) {
            dl->light_type = DLIGHT_SPOT;
            VectorCopy(ml->direction, dl->cone);
            dl->cone[3] = ml->cone_cos;
            dl->conecos = ml->cone_cos;
            VectorCopy(ml->direction, dl->spot.direction);
            dl->spot.cos_total_width = ml->cone_cos;
            dl->spot.cos_falloff_start = min(ml->cone_cos + 0.12f, 0.999f);
        } else {
            dl->light_type = DLIGHT_SPHERE;
        }
        dl->cookie_index = ml->cookie_index;
        dl->cookie_rotation = ml->cookie_rotation;
    }

    g_ml.last_info.injected_light_count = (uint32_t)(out_count - base_n);
    return out_count;
}

/* REND-15: Thread-safe iterative first-hit BSP ray trace for multi-bounce GI. */
static bool ml_trace_first_hit(const bsp_t *bsp,
                               const vec3_t start,
                               const vec3_t dir,
                               float max_dist,
                               vec3_t out_hit_pos,
                               vec3_t out_hit_normal,
                               vec3_t out_albedo)
{
    if (!bsp || !bsp->nodes || !start || !dir || max_dist <= 1.0f) {
        return false;
    }

    vec3_t end;
    VectorMA(start, max_dist, dir, end);

    typedef struct {
        const mnode_t *node;
        vec3_t         p1;
        vec3_t         p2;
        bool           test_faces;
    } ml_bounce_seg_t;

    ml_bounce_seg_t stack[192];
    int sp = 0;
    stack[sp].node = bsp->nodes;
    VectorCopy(start, stack[sp].p1);
    VectorCopy(end, stack[sp].p2);
    stack[sp].test_faces = false;
    sp++;

    while (sp > 0) {
        ml_bounce_seg_t cur = stack[--sp];
        const mnode_t *node = cur.node;
        if (!node) {
            continue;
        }
        if (cur.test_faces) {
            for (int i = 0; i < node->numfaces; ++i) {
                const mface_t *f = &node->firstface[i];
                if (!f->texinfo) {
                    continue;
                }
                const int flags = f->texinfo->c.flags | f->drawflags;
                if (flags & (SURF_NODRAW | SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_ALPHATEST)) {
                    continue;
                }
                if (!ml_point_in_face(bsp, f, cur.p1)) {
                    continue;
                }
                VectorCopy(cur.p1, out_hit_pos);
                if (f->plane) {
                    VectorCopy(f->plane->normal, out_hit_normal);
                    if (DotProduct(out_hit_normal, dir) > 0.0f) {
                        VectorNegate(out_hit_normal, out_hit_normal);
                    }
                } else {
                    VectorNegate(dir, out_hit_normal);
                }
                if (flags & SURF_WARP) {
                    VectorSet(out_albedo, 0.72f, 0.44f, 0.28f);
                } else {
                    /* Approximate diffuse bounce reflectance with warm/cool variation */
                    const char *tname = f->texinfo->name;
                    if (tname && (strstr(tname, "lava") || strstr(tname, "rust") || strstr(tname, "red"))) {
                        VectorSet(out_albedo, 0.72f, 0.36f, 0.24f);
                    } else if (tname && (strstr(tname, "slime") || strstr(tname, "green"))) {
                        VectorSet(out_albedo, 0.34f, 0.68f, 0.30f);
                    } else if (tname && (strstr(tname, "water") || strstr(tname, "blue") || strstr(tname, "tech"))) {
                        VectorSet(out_albedo, 0.44f, 0.54f, 0.66f);
                    } else {
                        VectorSet(out_albedo, 0.58f, 0.55f, 0.50f);
                    }
                }
                return true;
            }
            continue;
        }

        while (node && node->plane) {
            float d1 = PlaneDiffFast(cur.p1, node->plane);
            float d2 = PlaneDiffFast(cur.p2, node->plane);
            int side = (d1 < 0.0f) ? 1 : 0;
            if ((d2 < 0.0f ? 1 : 0) == side) {
                node = node->children[side];
                continue;
            }
            float denom = d1 - d2;
            float frac = (fabsf(denom) > 1e-6f) ? Q_clipf(d1 / denom, 0.0f, 1.0f) : 0.5f;
            vec3_t mid;
            LerpVector(cur.p1, cur.p2, frac, mid);
            if (sp + 2 < (int)q_countof(stack)) {
                stack[sp].node = node->children[side ^ 1];
                VectorCopy(mid, stack[sp].p1);
                VectorCopy(cur.p2, stack[sp].p2);
                stack[sp].test_faces = false;
                sp++;
                if (node->numfaces > 0) {
                    stack[sp].node = node;
                    VectorCopy(mid, stack[sp].p1);
                    VectorCopy(mid, stack[sp].p2);
                    stack[sp].test_faces = true;
                    sp++;
                }
            }
            VectorCopy(mid, cur.p2);
            node = node->children[side];
        }
    }
    return false;
}

static void ml_bounce_ray_worker(void *userdata, uint32_t start, uint32_t end,
                                 job_exec_ctx_t *ctx)
{
    (void)ctx;
    ml_bounce_job_t *job = (ml_bounce_job_t *)userdata;
    const float golden_ang = 2.399963229728653f;
    for (uint32_t r = start; r < end; ++r) {
        job->vpls[r].hit = false;
        int li = (int)(r / (uint32_t)job->rays_per_light);
        int ri = (int)(r % (uint32_t)job->rays_per_light);
        if (li >= job->light_count) {
            continue;
        }
        const dlight_t *dl = job->lights[li];
        /* Stratified Fibonacci sphere rotated temporally by golden ratio */
        float y = 1.0f - 2.0f * (((float)ri + 0.5f) / (float)job->rays_per_light);
        float rad = sqrtf(max(0.0f, 1.0f - y * y));
        float theta = golden_ang * (float)(ri + (int)((job->frame_seed + (uint32_t)li * 13u) & 63u));
        vec3_t dir = { cosf(theta) * rad, sinf(theta) * rad, y };
        if (dl->light_type == DLIGHT_SPOT && VectorLengthSquared(dl->spot.direction) > 0.25f) {
            if (DotProduct(dir, dl->spot.direction) < max(dl->spot.cos_total_width - 0.1f, -0.5f)) {
                /* Bias ray into spotlight cone */
                VectorMA(dl->spot.direction, 0.35f, dir, dir);
                VectorNormalize(dir);
            }
        }
        vec3_t start_p;
        VectorMA(dl->origin, 4.0f, dir, start_p);
        vec3_t hit_p, hit_n, albedo;
        float max_d = min(dl->radius * 1.15f, 512.0f);
        if (!ml_trace_first_hit(job->bsp, start_p, dir, max_d, hit_p, hit_n, albedo)) {
            continue;
        }
        float dist = VectorDistance(dl->origin, hit_p);
        float att = Q_clipf(1.0f - dist / max(dl->radius, 32.0f), 0.0f, 1.0f);
        float energy = att * att * Q_clipf(dl->intensity, 0.1f, 3.0f) *
                       (2.2f / (float)job->rays_per_light);
        if (energy <= 0.002f) {
            continue;
        }
        VectorMA(hit_p, 14.0f, hit_n, job->vpls[r].pos);
        job->vpls[r].color[0] = max(dl->color[0], 0.0f) * albedo[0] * energy;
        job->vpls[r].color[1] = max(dl->color[1], 0.0f) * albedo[1] * energy;
        job->vpls[r].color[2] = max(dl->color[2], 0.0f) * albedo[2] * energy;
        job->vpls[r].radius = Q_clipf(dl->radius * 0.72f, 96.0f, 360.0f);
        job->vpls[r].hit = true;
    }
}

void R_MapLights_UpdateDynamicGiEx(const bsp_t *bsp,
                                   const dlight_t *dlights,
                                   int num_dlights,
                                   r_render_tier_t active_tier)
{
    r_gi_grid_t *g = &g_ml.gi_grid;
    if (!g->valid) {
        return;
    }

    memcpy(g->dynamic_cells, g->base_cells, sizeof(g->dynamic_cells));
    int gi_mode = R_MapLights_GetGiMode();
    if (gi_mode >= 3 && active_tier < R_TIER_MODERN) {
        gi_mode = 2;
    }
    if (gi_mode < 2 || !dlights || num_dlights <= 0) {
        if (g_ml.had_dynamic_gi) {
            memset(g_ml.gi_bounce_ema, 0, sizeof(g_ml.gi_bounce_ema));
            g_ml.had_dynamic_gi = false;
            g->generation++;
            if (g->generation == 0) {
                g->generation = 1;
            }
        }
        return;
    }

    /* REND-15: Tier 2/3 dynamic visibility-aware multi-bounce GI (r_realtime_gi 3). */
    if (gi_mode >= 3 && bsp && bsp->nodes) {
        ml_bounce_job_t *job = &g_ml.gi_bounce_job;
        memset(job, 0, sizeof(*job));
        job->bsp = bsp;
        job->frame_seed = ++g_ml.gi_bounce_frame;

        /* Pick up to 6 brightest active lights (moving hero lights, explosions, flashlights, lava) */
        const int scan_n = min(num_dlights, 64);
        float best_scores[6] = { 0 };
        for (int i = 0; i < scan_n; ++i) {
            const dlight_t *dl = &dlights[i];
            if (!isfinite(dl->radius) || dl->radius < 48.0f || dl->intensity <= 0.05f) {
                continue;
            }
            float luma = 0.2126f * max(dl->color[0], 0.0f) +
                         0.7152f * max(dl->color[1], 0.0f) +
                         0.0722f * max(dl->color[2], 0.0f);
            float score = dl->radius * dl->intensity * max(luma, 0.1f);
            if (dl->shadow != DL_SHADOW_LIGHT || dl->shadow_lightstyle != 0) {
                score *= 1.65f; /* prioritize dynamic/moving & flickering sources */
            }
            int worst = 0;
            for (int k = 1; k < 6; ++k) {
                if (best_scores[k] < best_scores[worst]) {
                    worst = k;
                }
            }
            if (score > best_scores[worst]) {
                best_scores[worst] = score;
                job->lights[worst] = dl;
            }
        }
        for (int k = 0; k < 6; ++k) {
            if (job->lights[k]) {
                job->lights[job->light_count++] = job->lights[k];
            }
        }

        if (job->light_count > 0) {
            job->rays_per_light = min(96 / job->light_count, 16);
            uint32_t total_rays = (uint32_t)(job->light_count * job->rays_per_light);
            if (Jobs_IsThreaded() && total_rays >= 16u) {
                Jobs_ParallelFor("gi_bounce", total_rays, 8u,
                                 JOB_PRIORITY_HIGH, ml_bounce_ray_worker, job, NULL);
            } else {
                ml_bounce_ray_worker(job, 0u, total_rays, NULL);
            }

            float (*frame_bounce)[3] = g_ml.gi_frame_bounce;
            memset(frame_bounce, 0, sizeof(g_ml.gi_frame_bounce));

            for (uint32_t r = 0; r < total_rays; ++r) {
                const ml_bounce_vpl_t *vpl = &job->vpls[r];
                if (!vpl->hit) {
                    continue;
                }
                float br = vpl->radius;
                float br2 = br * br;
                int x0 = Q_clip((int)((vpl->pos[0] - br - g->mins[0]) * g->inv_size[0] * (float)R_GI_GRID_X), 0, (int)R_GI_GRID_X - 1);
                int x1 = Q_clip((int)((vpl->pos[0] + br - g->mins[0]) * g->inv_size[0] * (float)R_GI_GRID_X), 0, (int)R_GI_GRID_X - 1);
                int y0 = Q_clip((int)((vpl->pos[1] - br - g->mins[1]) * g->inv_size[1] * (float)R_GI_GRID_Y), 0, (int)R_GI_GRID_Y - 1);
                int y1 = Q_clip((int)((vpl->pos[1] + br - g->mins[1]) * g->inv_size[1] * (float)R_GI_GRID_Y), 0, (int)R_GI_GRID_Y - 1);
                int z0 = Q_clip((int)((vpl->pos[2] - br - g->mins[2]) * g->inv_size[2] * (float)R_GI_GRID_Z), 0, (int)R_GI_GRID_Z - 1);
                int z1 = Q_clip((int)((vpl->pos[2] + br - g->mins[2]) * g->inv_size[2] * (float)R_GI_GRID_Z), 0, (int)R_GI_GRID_Z - 1);
                for (int gz = z0; gz <= z1; ++gz) {
                    float cz = g->mins[2] + (((float)gz + 0.5f) / (float)R_GI_GRID_Z) * (g->maxs[2] - g->mins[2]);
                    float dz = cz - vpl->pos[2];
                    for (int gy = y0; gy <= y1; ++gy) {
                        float cy = g->mins[1] + (((float)gy + 0.5f) / (float)R_GI_GRID_Y) * (g->maxs[1] - g->mins[1]);
                        float dy = cy - vpl->pos[1];
                        for (int gx = x0; gx <= x1; ++gx) {
                            float cx = g->mins[0] + (((float)gx + 0.5f) / (float)R_GI_GRID_X) * (g->maxs[0] - g->mins[0]);
                            float dx = cx - vpl->pos[0];
                            float d2 = dx * dx + dy * dy + dz * dz;
                            if (d2 >= br2) {
                                continue;
                            }
                            float t = 1.0f - sqrtf(d2) / br;
                            float w = t * t;
                            uint32_t idx = (uint32_t)gx + (uint32_t)gy * R_GI_GRID_X +
                                           (uint32_t)gz * (R_GI_GRID_X * R_GI_GRID_Y);
                            frame_bounce[idx][0] += vpl->color[0] * w;
                            frame_bounce[idx][1] += vpl->color[1] * w;
                            frame_bounce[idx][2] += vpl->color[2] * w;
                        }
                    }
                }
            }

            const float ema = 0.22f;
            for (uint32_t idx = 0; idx < R_GI_GRID_CELLS; ++idx) {
                for (int c = 0; c < 3; ++c) {
                    g_ml.gi_bounce_ema[idx][c] =
                        g_ml.gi_bounce_ema[idx][c] * (1.0f - ema) +
                        min(frame_bounce[idx][c], 1.75f) * ema;
                    g->dynamic_cells[idx][c] =
                        min(g->dynamic_cells[idx][c] + g_ml.gi_bounce_ema[idx][c], 2.5f);
                }
            }
            g_ml.had_dynamic_gi = true;
            g->generation++;
            if (g->generation == 0) {
                g->generation = 1;
            }
            return;
        }
    }

    /* Fast 1-bounce dynamic light injection into the coarse 16x16x8 irradiance grid */
    const int limit = min(num_dlights, 64);
    bool any_injected = false;
    for (int i = 0; i < limit; ++i) {
        const dlight_t *dl = &dlights[i];
        if (!isfinite(dl->radius) || dl->radius < 48.0f || dl->intensity <= 0.05f) {
            continue;
        }
        /* Only inject dynamic/moving lights (projectiles, flashlights, switchables) */
        if (dl->shadow == DL_SHADOW_LIGHT && dl->shadow_lightstyle == 0) {
            continue;
        }

        const float bounce_r = min(dl->radius * 1.35f, 512.0f);
        const float bounce_r2 = bounce_r * bounce_r;
        const float strength = Q_clipf(dl->intensity * 0.28f, 0.02f, 0.85f);

        int x0 = Q_clip((int)((dl->origin[0] - bounce_r - g->mins[0]) * g->inv_size[0] * (float)R_GI_GRID_X),
                        0, (int)R_GI_GRID_X - 1);
        int x1 = Q_clip((int)((dl->origin[0] + bounce_r - g->mins[0]) * g->inv_size[0] * (float)R_GI_GRID_X),
                        0, (int)R_GI_GRID_X - 1);
        int y0 = Q_clip((int)((dl->origin[1] - bounce_r - g->mins[1]) * g->inv_size[1] * (float)R_GI_GRID_Y),
                        0, (int)R_GI_GRID_Y - 1);
        int y1 = Q_clip((int)((dl->origin[1] + bounce_r - g->mins[1]) * g->inv_size[1] * (float)R_GI_GRID_Y),
                        0, (int)R_GI_GRID_Y - 1);
        int z0 = Q_clip((int)((dl->origin[2] - bounce_r - g->mins[2]) * g->inv_size[2] * (float)R_GI_GRID_Z),
                        0, (int)R_GI_GRID_Z - 1);
        int z1 = Q_clip((int)((dl->origin[2] + bounce_r - g->mins[2]) * g->inv_size[2] * (float)R_GI_GRID_Z),
                        0, (int)R_GI_GRID_Z - 1);

        for (int gz = z0; gz <= z1; ++gz) {
            float cz = g->mins[2] + (((float)gz + 0.5f) / (float)R_GI_GRID_Z) * (g->maxs[2] - g->mins[2]);
            float dz = cz - dl->origin[2];
            for (int gy = y0; gy <= y1; ++gy) {
                float cy = g->mins[1] + (((float)gy + 0.5f) / (float)R_GI_GRID_Y) * (g->maxs[1] - g->mins[1]);
                float dy = cy - dl->origin[1];
                for (int gx = x0; gx <= x1; ++gx) {
                    float cx = g->mins[0] + (((float)gx + 0.5f) / (float)R_GI_GRID_X) * (g->maxs[0] - g->mins[0]);
                    float dx = cx - dl->origin[0];
                    float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 >= bounce_r2) {
                        continue;
                    }
                    float t = 1.0f - sqrtf(d2) / bounce_r;
                    float att = t * t * strength;
                    uint32_t idx = (uint32_t)gx + (uint32_t)gy * R_GI_GRID_X +
                                   (uint32_t)gz * (R_GI_GRID_X * R_GI_GRID_Y);
                    g->dynamic_cells[idx][0] = min(g->dynamic_cells[idx][0] + max(dl->color[0], 0.0f) * att, 2.5f);
                    g->dynamic_cells[idx][1] = min(g->dynamic_cells[idx][1] + max(dl->color[1], 0.0f) * att, 2.5f);
                    g->dynamic_cells[idx][2] = min(g->dynamic_cells[idx][2] + max(dl->color[2], 0.0f) * att, 2.5f);
                    any_injected = true;
                }
            }
        }
    }

    if (any_injected) {
        g_ml.had_dynamic_gi = true;
        g->generation++;
        if (g->generation == 0) {
            g->generation = 1;
        }
    } else if (g_ml.had_dynamic_gi) {
        memset(g_ml.gi_bounce_ema, 0, sizeof(g_ml.gi_bounce_ema));
        g_ml.had_dynamic_gi = false;
        g->generation++;
        if (g->generation == 0) {
            g->generation = 1;
        }
    }
}

void R_MapLights_UpdateDynamicGi(const dlight_t *dlights, int num_dlights)
{
    R_MapLights_UpdateDynamicGiEx(NULL, dlights, num_dlights, R_TIER_MODERN);
}

const r_map_light_t *R_MapLights_GetExtractedLights(uint32_t *out_count)
{
    if (!g_ml.heavy_built && g_ml.bsp && ml_needs_heavy_lighting()) {
        ml_build_heavy_lighting(g_ml.bsp);
    }
    if (out_count) {
        *out_count = g_ml.light_count;
    }
    return g_ml.lights;
}

const r_gi_grid_t *R_MapLights_GetGiGrid(void)
{
    if (!g_ml.heavy_built && g_ml.bsp && ml_needs_heavy_lighting()) {
        ml_build_heavy_lighting(g_ml.bsp);
    }
    return &g_ml.gi_grid;
}

const r_map_lighting_info_t *R_MapLights_GetLastInfo(void)
{
    return &g_ml.last_info;
}

void R_MapLights_SampleGiGridCpu(const r_gi_grid_t *grid,
                                 const vec3_t pos,
                                 vec3_t out_rgb,
                                 float *out_sky)
{
    if (out_rgb) {
        VectorSet(out_rgb, 0.1f, 0.1f, 0.1f);
    }
    if (out_sky) {
        *out_sky = 0.0f;
    }
    if (!grid || !grid->valid || !pos) {
        return;
    }

    float fx = Q_clipf((pos[0] - grid->mins[0]) * grid->inv_size[0] * (float)R_GI_GRID_X - 0.5f,
                       0.0f, (float)(R_GI_GRID_X - 1));
    float fy = Q_clipf((pos[1] - grid->mins[1]) * grid->inv_size[1] * (float)R_GI_GRID_Y - 0.5f,
                       0.0f, (float)(R_GI_GRID_Y - 1));
    float fz = Q_clipf((pos[2] - grid->mins[2]) * grid->inv_size[2] * (float)R_GI_GRID_Z - 0.5f,
                       0.0f, (float)(R_GI_GRID_Z - 1));

    int x0 = (int)floorf(fx), x1 = min(x0 + 1, (int)R_GI_GRID_X - 1);
    int y0 = (int)floorf(fy), y1 = min(y0 + 1, (int)R_GI_GRID_Y - 1);
    int z0 = (int)floorf(fz), z1 = min(z0 + 1, (int)R_GI_GRID_Z - 1);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;
    float tz = fz - (float)z0;

    float res[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    for (int dz = 0; dz < 2; ++dz) {
        float wz = dz ? tz : (1.0f - tz);
        int z = dz ? z1 : z0;
        for (int dy = 0; dy < 2; ++dy) {
            float wy = dy ? ty : (1.0f - ty);
            int y = dy ? y1 : y0;
            for (int dx = 0; dx < 2; ++dx) {
                float wx = dx ? tx : (1.0f - tx);
                int x = dx ? x1 : x0;
                uint32_t idx = (uint32_t)x + (uint32_t)y * R_GI_GRID_X +
                               (uint32_t)z * (R_GI_GRID_X * R_GI_GRID_Y);
                float w = wx * wy * wz;
                for (int c = 0; c < 4; ++c) {
                    res[c] += grid->dynamic_cells[idx][c] * w;
                }
            }
        }
    }

    if (out_rgb) {
        VectorSet(out_rgb, res[0], res[1], res[2]);
    }
    if (out_sky) {
        *out_sky = res[3];
    }
}

static bool ml_compute_face_luxel_sky_raw_ex(const bsp_t *bsp,
                                             const ml_face_geom_t *geoms,
                                             int face_index,
                                             const mface_t *surf,
                                             uint8_t *out_sky,
                                             int width,
                                             int height)
{
    const float face_sky = R_MapLights_GetFaceSkyExposure(face_index);
    const uint8_t face_u8 = (uint8_t)Q_clip((int)(face_sky * 255.0f + 0.5f), 0, 255);

    if (!bsp || !surf || !surf->plane || !R_MapLights_IsFaceSkyMixed(face_index)) {
        memset(out_sky, face_u8, (size_t)width * (size_t)height);
        return false;
    }

    /* Exact 3x3 linear inverse: dot(P, A0)+off0 = s, dot(P, A1)+off1 = t, dot(P, N) = D */
    vec3_t c0, c1, c2;
    CrossProduct(surf->lm_axis[1], surf->plane->normal, c0);
    CrossProduct(surf->plane->normal, surf->lm_axis[0], c1);
    CrossProduct(surf->lm_axis[0], surf->lm_axis[1], c2);
    const float det = DotProduct(surf->lm_axis[0], c0);
    if (fabsf(det) < 1e-10f) {
        memset(out_sky, face_u8, (size_t)width * (size_t)height);
        return false;
    }

    const float inv_det = 1.0f / det;
    vec3_t origin00, step_s, step_t, face_normal;
    VectorScale(c0, inv_det, step_s);
    VectorScale(c1, inv_det, step_t);
    for (int k = 0; k < 3; ++k) {
        origin00[k] = (-surf->lm_offset[0] * c0[k]
                       - surf->lm_offset[1] * c1[k]
                       + surf->plane->dist * c2[k]) * inv_det;
    }
    VectorCopy(surf->plane->normal, face_normal);
    if (surf->drawflags & DSURF_PLANEBACK) {
        VectorInverse(face_normal);
    }

    const int total = width * height;
    int stride = 1;
    while ((width + stride - 1) / stride * ((height + stride - 1) / stride) > 64) {
        stride <<= 1;
    }

    if (stride == 1) {
        for (int t = 0; t < height; ++t) {
            vec3_t row_pos;
            VectorMA(origin00, (float)t, step_t, row_pos);
            for (int s = 0; s < width; ++s) {
                vec3_t p;
                VectorMA(row_pos, (float)s, step_s, p);
                float e = ml_eval_sky_dome_point_fast(bsp, geoms, p, face_normal);
                out_sky[t * width + s] = (uint8_t)Q_clip((int)(e * 255.0f + 0.5f), 0, 255);
            }
        }
        return true;
    }

    const int gw = (width + stride - 1) / stride + 1;
    const int gh = (height + stride - 1) / stride + 1;
    float coarse[2048];
    if (gw * gh > (int)q_countof(coarse)) {
        memset(out_sky, face_u8, (size_t)total);
        return false;
    }
    for (int gy = 0; gy < gh; ++gy) {
        const float ft = (float)min(gy * stride, height - 1);
        vec3_t row_pos;
        VectorMA(origin00, ft, step_t, row_pos);
        for (int gx = 0; gx < gw; ++gx) {
            const float fs = (float)min(gx * stride, width - 1);
            vec3_t p;
            VectorMA(row_pos, fs, step_s, p);
            coarse[gy * gw + gx] = ml_eval_sky_dome_point_fast(bsp, geoms, p, face_normal);
        }
    }
    const float inv_stride = 1.0f / (float)stride;
    for (int t = 0; t < height; ++t) {
        const int gy0 = min(t / stride, gh - 1);
        const int gy1 = min(gy0 + 1, gh - 1);
        const float ty = (float)(t - gy0 * stride) * inv_stride;
        for (int s = 0; s < width; ++s) {
            const int gx0 = min(s / stride, gw - 1);
            const int gx1 = min(gx0 + 1, gw - 1);
            const float tx = (float)(s - gx0 * stride) * inv_stride;
            const float v00 = coarse[gy0 * gw + gx0];
            const float v10 = coarse[gy0 * gw + gx1];
            const float v01 = coarse[gy1 * gw + gx0];
            const float v11 = coarse[gy1 * gw + gx1];
            const float v0 = v00 + (v10 - v00) * tx;
            const float v1 = v01 + (v11 - v01) * tx;
            const float e = v0 + (v1 - v0) * ty;
            out_sky[t * width + s] = (uint8_t)Q_clip((int)(e * 255.0f + 0.5f), 0, 255);
        }
    }
    return true;
}

bool R_MapLights_BuildFaceLuxelSky(const bsp_t *bsp,
                                   int face_index,
                                   const mface_t *surf,
                                   uint8_t *out_sky,
                                   int width,
                                   int height)
{
    if (!out_sky || width <= 0 || height <= 0) {
        return false;
    }

    if (g_ml.luxel_sky_built && g_ml.luxel_sky_data && g_ml.luxel_sky_ofs &&
        bsp == g_ml.bsp && face_index >= 0 && face_index < g_ml.face_sky_count) {
        uint32_t ofs = g_ml.luxel_sky_ofs[face_index];
        if (ofs != UINT32_MAX &&
            (int)g_ml.luxel_sky_w[face_index] == width &&
            (int)g_ml.luxel_sky_h[face_index] == height) {
            memcpy(out_sky, g_ml.luxel_sky_data + ofs, (size_t)width * (size_t)height);
            return true;
        }
    }

    return ml_compute_face_luxel_sky_raw_ex(bsp, NULL, face_index, surf, out_sky, width, height);
}
