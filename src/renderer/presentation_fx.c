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

#include "renderer/presentation_fx.h"
#include "renderer/light_cookies.h"
#include "renderer/liquids.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/portals.h"
#include "renderer/volumetrics.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/sidecar_pkg.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
static SRWLOCK r_ripples_lock = SRWLOCK_INIT;
#define RIPPLES_LOCK()   AcquireSRWLockExclusive(&r_ripples_lock)
#define RIPPLES_UNLOCK() ReleaseSRWLockExclusive(&r_ripples_lock)
#else
#include <pthread.h>
static pthread_mutex_t r_ripples_lock = PTHREAD_MUTEX_INITIALIZER;
#define RIPPLES_LOCK()   pthread_mutex_lock(&r_ripples_lock)
#define RIPPLES_UNLOCK() pthread_mutex_unlock(&r_ripples_lock)
#endif

static r_liquid_ripple_t  r_ripples[R_LIQUID_MAX_RIPPLES];
static uint32_t           r_ripple_cursor;
static r_underwater_state_t r_uw_state;
static r_map_light_set_t  r_map_lights;

void R_PresentationFX_Init(void)
{
    R_LiquidRipples_Clear();
    R_Underwater_Reset();
    R_Liquids_Init();
    memset(&r_map_lights, 0, sizeof(r_map_lights));
}

void R_LiquidRipples_Clear(void)
{
    RIPPLES_LOCK();
    memset(r_ripples, 0, sizeof(r_ripples));
    r_ripple_cursor = 0;
    RIPPLES_UNLOCK();
    R_Liquids_ResetRippleSim();
}

void R_LiquidRipples_Add(const vec3_t origin, float radius, float strength, float now_time)
{
    if (!origin)
        return;

    /* Feed the 2D damped wave-equation ripple solver directly */
    R_Liquids_InjectRippleImpulse(origin, radius, strength);

    RIPPLES_LOCK();
    /* Avoid spamming duplicate ripples at the exact same position within 0.08s */
    for (int i = 0; i < R_LIQUID_MAX_RIPPLES; ++i) {
        if (!r_ripples[i].active)
            continue;
        float age = now_time - r_ripples[i].birth_time;
        if (age >= 0.0f && age < 0.08f &&
            DistanceSquared(r_ripples[i].origin, origin) < (16.0f * 16.0f)) {
            if (strength > r_ripples[i].strength)
                r_ripples[i].strength = Q_clipf(strength, 0.05f, 2.0f);
            RIPPLES_UNLOCK();
            return;
        }
    }

    r_liquid_ripple_t *slot = &r_ripples[r_ripple_cursor % R_LIQUID_MAX_RIPPLES];
    r_ripple_cursor++;
    VectorCopy(origin, slot->origin);
    slot->birth_time = now_time;
    slot->duration = 1.6f;
    slot->radius = Q_clipf(radius, 16.0f, 320.0f);
    slot->strength = Q_clipf(strength, 0.05f, 2.0f);
    slot->active = true;
    RIPPLES_UNLOCK();
}

void R_LiquidRipples_PackUniforms(const vec3_t vieworg, float now_time,
                                  r_liquid_ripple_uniforms_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));

    int best_idx[R_LIQUID_SHADER_RIPPLES];
    float best_score[R_LIQUID_SHADER_RIPPLES];
    int best_count = 0;

    RIPPLES_LOCK();
    for (int i = 0; i < R_LIQUID_MAX_RIPPLES; ++i) {
        r_liquid_ripple_t *r = &r_ripples[i];
        if (!r->active)
            continue;
        float age = now_time - r->birth_time;
        if (age < 0.0f || age >= r->duration) {
            r->active = false;
            continue;
        }
        float dist = vieworg ? VectorDistance(vieworg, r->origin) : 0.0f;
        float fade = 1.0f - (age / r->duration);
        float score = (r->strength * fade) / (1.0f + dist * 0.005f);

        if (best_count < R_LIQUID_SHADER_RIPPLES) {
            best_idx[best_count] = i;
            best_score[best_count] = score;
            best_count++;
        } else {
            int worst = 0;
            for (int k = 1; k < R_LIQUID_SHADER_RIPPLES; ++k) {
                if (best_score[k] < best_score[worst])
                    worst = k;
            }
            if (score > best_score[worst]) {
                best_idx[worst] = i;
                best_score[worst] = score;
            }
        }
    }

    for (int k = 0; k < best_count; ++k) {
        const r_liquid_ripple_t *r = &r_ripples[best_idx[k]];
        float age = max(now_time - r->birth_time, 0.0f);
        out->pos_time[k][0] = r->origin[0];
        out->pos_time[k][1] = r->origin[1];
        out->pos_time[k][2] = r->origin[2];
        out->pos_time[k][3] = age;
        out->params[k][0] = r->radius;
        out->params[k][1] = r->strength;
        out->params[k][2] = 1.0f / max(r->duration, 0.05f);
        out->params[k][3] = 1.0f;
    }
    RIPPLES_UNLOCK();
}

void R_Underwater_Reset(void)
{
    memset(&r_uw_state, 0, sizeof(r_uw_state));
}

void R_Underwater_Update(bool submerged, r_liquid_type_t type, float dt,
                         r_underwater_state_t *out)
{
    const float safe_dt = (isfinite(dt) && dt > 0.0f) ? Q_clipf(dt, 0.0f, 0.1f) : (1.0f / 60.0f);
    const float rate = 5.0f; /* 200ms smooth transition (1 / 0.2s) */
    const float target = submerged ? 1.0f : 0.0f;

    if (submerged) {
        r_uw_state.liquid_type = (type != R_LIQUID_TYPE_NONE) ? type : R_LIQUID_TYPE_WATER;
    }
    if (r_uw_state.blend < target) {
        r_uw_state.blend = min(r_uw_state.blend + safe_dt * rate, 1.0f);
    } else if (r_uw_state.blend > target) {
        r_uw_state.blend = max(r_uw_state.blend - safe_dt * rate, 0.0f);
    }

    switch (r_uw_state.liquid_type) {
    case R_LIQUID_TYPE_SLIME:
        VectorSet(r_uw_state.absorption_rgb, 0.24f, 0.62f, 0.16f);
        r_uw_state.dispersion = 0.0040f;
        r_uw_state.vignette = 0.34f;
        break;
    case R_LIQUID_TYPE_LAVA:
        VectorSet(r_uw_state.absorption_rgb, 0.88f, 0.26f, 0.06f);
        r_uw_state.dispersion = 0.0055f;
        r_uw_state.vignette = 0.42f;
        break;
    case R_LIQUID_TYPE_BLOOD:
        VectorSet(r_uw_state.absorption_rgb, 0.68f, 0.08f, 0.06f);
        r_uw_state.dispersion = 0.0028f;
        r_uw_state.vignette = 0.36f;
        break;
    case R_LIQUID_TYPE_WATER:
    default:
        VectorSet(r_uw_state.absorption_rgb, 0.12f, 0.38f, 0.56f);
        r_uw_state.dispersion = 0.0032f;
        r_uw_state.vignette = 0.26f;
        break;
    }

    if (out)
        *out = r_uw_state;
}

void R_MotionBlur_Reset(r_motion_blur_state_t *state)
{
    if (!state)
        return;
    memset(state, 0, sizeof(*state));
}

static float R_WrapAngleDelta(float delta)
{
    if (!isfinite(delta))
        return 0.0f;
    delta = fmodf(delta, 360.0f);
    if (delta > 180.0f)
        delta -= 360.0f;
    else if (delta < -180.0f)
        delta += 360.0f;
    return delta;
}

void R_MotionBlur_Update(r_motion_blur_state_t *state, uint32_t map_gen,
                         const vec3_t vieworg, const vec3_t viewangles,
                         float dt, float strength, vec2_t out_vel)
{
    if (out_vel) {
        out_vel[0] = 0.0f;
        out_vel[1] = 0.0f;
    }
    if (!state || !vieworg || !viewangles)
        return;

    const float clamped_strength = isfinite(strength) ? Q_clipf(strength, 0.0f, 2.0f) : 0.0f;
    bool reset = !state->valid || state->map_gen != map_gen || !isfinite(dt) || dt <= 0.0f || dt > 0.25f;
    if (!reset) {
        const float dist2 = DistanceSquared(vieworg, state->prev_origin);
        if (dist2 > (192.0f * 192.0f)) {
            reset = true; /* instant reset on teleport / respawn */
        }
    }

    if (reset || clamped_strength <= 0.001f) {
        state->valid = true;
        state->map_gen = map_gen;
        VectorCopy(vieworg, state->prev_origin);
        VectorCopy(viewangles, state->prev_angles);
        state->screen_velocity[0] = 0.0f;
        state->screen_velocity[1] = 0.0f;
        return;
    }

    const float dyaw = R_WrapAngleDelta(viewangles[YAW] - state->prev_angles[YAW]);
    const float dpitch = R_WrapAngleDelta(viewangles[PITCH] - state->prev_angles[PITCH]);

    /* Normalize against 60Hz shutter cadence and clamp fast-turn flicks to <= 0.032 UV */
    const float cadence = Q_clipf((1.0f / 60.0f) / max(dt, 1e-4f), 0.25f, 3.0f);
    float vx = -dyaw * (0.0011f * clamped_strength * cadence);
    float vy = dpitch * (0.0011f * clamped_strength * cadence);
    const float mag = sqrtf(vx * vx + vy * vy);
    const float max_blur = 0.032f * min(clamped_strength, 1.5f);
    if (mag > max_blur && mag > 1e-6f) {
        const float s = max_blur / mag;
        vx *= s;
        vy *= s;
    }
    /* Tiny deadzone prevents micro-jitter at rest */
    if (mag < 0.0005f) {
        vx = 0.0f;
        vy = 0.0f;
    }

    state->screen_velocity[0] = vx;
    state->screen_velocity[1] = vy;
    VectorCopy(vieworg, state->prev_origin);
    VectorCopy(viewangles, state->prev_angles);
    if (out_vel) {
        out_vel[0] = vx;
        out_vel[1] = vy;
    }
}

/* Minimal, strict, dependency-free JSON helpers for maps/<map>.lights.json */
static const char *json_skip_ws(const char *p)
{
    while (p && *p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
        p++;
    return p;
}

static const char *json_parse_float_array(const char *p, float *out, int count)
{
    p = json_skip_ws(p);
    if (!p || *p != '[')
        return NULL;
    p++;
    for (int i = 0; i < count; ++i) {
        p = json_skip_ws(p);
        char *end = NULL;
        float v = strtof(p, &end);
        if (end == p)
            return NULL;
        out[i] = isfinite(v) ? v : 0.0f;
        p = json_skip_ws(end);
        if (i + 1 < count) {
            if (*p != ',')
                return NULL;
            p++;
        }
    }
    p = json_skip_ws(p);
    if (*p != ']')
        return NULL;
    return p + 1;
}

static bool json_find_key_in_object(const char *obj_start, const char *obj_end,
                                    const char *key, const char **out_val)
{
    const size_t klen = strlen(key);
    const char *p = obj_start;
    int depth = 0;
    while (p < obj_end) {
        if (*p == '"') {
            const char *s = p + 1;
            const char *e = s;
            while (e < obj_end && *e != '"') {
                if (*e == '\\' && e + 1 < obj_end)
                    e++;
                e++;
            }
            if (depth == 1 && (size_t)(e - s) == klen && !strncmp(s, key, klen)) {
                const char *after = json_skip_ws(e + 1);
                if (after < obj_end && *after == ':') {
                    *out_val = json_skip_ws(after + 1);
                    return true;
                }
            }
            p = (e < obj_end) ? (e + 1) : obj_end;
            continue;
        }
        if (*p == '{' || *p == '[')
            depth++;
        else if (*p == '}' || *p == ']')
            depth--;
        p++;
    }
    return false;
}

static const char *json_find_matching_brace(const char *open_brace)
{
    if (!open_brace || *open_brace != '{')
        return NULL;
    int depth = 0;
    bool in_str = false;
    for (const char *p = open_brace; *p; ++p) {
        if (*p == '"') {
            in_str = !in_str;
        } else if (in_str) {
            if (*p == '\\' && p[1])
                p++;
        } else if (*p == '{') {
            depth++;
        } else if (*p == '}') {
            depth--;
            if (depth == 0)
                return p + 1;
        }
    }
    return NULL;
}

bool R_MapLights_ParseJson(const char *json_text, r_map_light_set_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!json_text)
        return false;
    const char *root = strchr(json_text, '{');
    if (!root)
        return false;
    const char *root_end = json_find_matching_brace(root);
    if (!root_end)
        return false;

    const char *val = NULL;
    if (json_find_key_in_object(root, root_end, "sun", &val) && *val == '{') {
        const char *sun_end = json_find_matching_brace(val);
        if (sun_end) {
            const char *sv = NULL;
            vec3_t sdir = { 0.3f, 0.5f, -1.0f };
            vec3_t scol = { 1.0f, 0.96f, 0.88f };
            float sint = 1.0f;
            if (json_find_key_in_object(val, sun_end, "direction", &sv) ||
                json_find_key_in_object(val, sun_end, "dir", &sv))
                json_parse_float_array(sv, sdir, 3);
            if (json_find_key_in_object(val, sun_end, "color", &sv))
                json_parse_float_array(sv, scol, 3);
            if (json_find_key_in_object(val, sun_end, "intensity", &sv))
                sint = Q_clipf(strtof(sv, NULL), 0.0f, 16.0f);
            if (VectorLength(sdir) > 1e-4f) {
                VectorNormalize(sdir);
                VectorCopy(sdir, out->sun_dir);
                VectorCopy(scol, out->sun_color);
                out->sun_intensity = sint;
                out->has_sun_override = true;
            }
        }
    }

    if (json_find_key_in_object(root, root_end, "weather_wetness", &val)) {
        out->weather_wetness = Q_clipf(strtof(val, NULL), 0.0f, 1.0f);
    }

    if (json_find_key_in_object(root, root_end, "lights", &val) && *val == '[') {
        const char *p = val + 1;
        while (*p && *p != ']' && out->count < R_MAP_STATIC_LIGHTS_MAX) {
            p = json_skip_ws(p);
            if (*p == '{') {
                const char *end = json_find_matching_brace(p);
                if (!end)
                    break;
                r_map_static_light_t lt;
                memset(&lt, 0, sizeof(lt));
                VectorSet(lt.color, 1.0f, 0.95f, 0.85f);
                lt.radius = 256.0f;
                lt.intensity = 1.0f;
                lt.cast_shadow = true;
                lt.from_sidecar = true;

                const char *lv = NULL;
                bool has_origin = false;
                if (json_find_key_in_object(p, end, "origin", &lv))
                    has_origin = (json_parse_float_array(lv, lt.origin, 3) != NULL);
                if (json_find_key_in_object(p, end, "color", &lv))
                    json_parse_float_array(lv, lt.color, 3);
                if (json_find_key_in_object(p, end, "radius", &lv))
                    lt.radius = Q_clipf(strtof(lv, NULL), 32.0f, 2048.0f);
                if (json_find_key_in_object(p, end, "intensity", &lv))
                    lt.intensity = Q_clipf(strtof(lv, NULL), 0.05f, 8.0f);
                if (json_find_key_in_object(p, end, "shadow", &lv))
                    lt.cast_shadow = (*lv == 't' || *lv == '1');
                if (json_find_key_in_object(p, end, "direction", &lv)) {
                    if (json_parse_float_array(lv, lt.spot_dir, 3) && VectorLength(lt.spot_dir) > 1e-4f) {
                        VectorNormalize(lt.spot_dir);
                        lt.is_spot = true;
                        lt.spot_cone_cos = 0.7071f;
                    }
                }
                if (lt.is_spot && json_find_key_in_object(p, end, "cone", &lv)) {
                    float deg = Q_clipf(strtof(lv, NULL), 10.0f, 170.0f);
                    lt.spot_cone_cos = cosf(DEG2RAD(deg * 0.5f));
                }
                if (json_find_key_in_object(p, end, "cookie", &lv) && *lv == '"') {
                    const char *cs = lv + 1;
                    const char *ce = strchr(cs, '"');
                    if (ce && ce < end) {
                        size_t cl = min((size_t)(ce - cs), sizeof(lt.cookie_path) - 1u);
                        memcpy(lt.cookie_path, cs, cl);
                        lt.cookie_path[cl] = '\0';
                        lt.cookie_is_ies = false;
                    }
                } else if (json_find_key_in_object(p, end, "ies", &lv) && *lv == '"') {
                    const char *cs = lv + 1;
                    const char *ce = strchr(cs, '"');
                    if (ce && ce < end) {
                        size_t cl = min((size_t)(ce - cs), sizeof(lt.cookie_path) - 1u);
                        memcpy(lt.cookie_path, cs, cl);
                        lt.cookie_path[cl] = '\0';
                        lt.cookie_is_ies = true;
                    }
                }
                if (json_find_key_in_object(p, end, "cookie_rotation", &lv)) {
                    lt.cookie_rotation = strtof(lv, NULL);
                }

                if (has_origin) {
                    out->lights[out->count++] = lt;
                }
                p = end;
            } else {
                p++;
            }
        }
    }

    return out->count > 0 || out->has_sun_override;
}

void R_MapLights_ExtractSurfaceProxies(const bsp_t *bsp, r_map_light_set_t *out,
                                       uint32_t max_proxies)
{
    if (!bsp || !out || !bsp->faces || !bsp->edges || !bsp->vertices || max_proxies == 0)
        return;

    const uint32_t limit = min(out->count + max_proxies, (uint32_t)R_MAP_STATIC_LIGHTS_MAX);
    for (int i = 0; i < bsp->numfaces && out->count < limit; ++i) {
        const mface_t *face = &bsp->faces[i];
        if (!face->plane || !face->texinfo || face->numsurfedges < 3)
            continue;
        if (!(face->texinfo->c.flags & SURF_LIGHT) || face->texinfo->c.value < 80)
            continue;

        vec3_t center = { 0.0f, 0.0f, 0.0f };
        int vcnt = 0;
        for (int k = 0; k < face->numsurfedges; ++k) {
            const msurfedge_t *se = &face->firstsurfedge[k];
            if ((int)se->edge < bsp->numedges) {
                uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                if ((int)vidx < bsp->numvertices) {
                    VectorAdd(center, bsp->vertices[vidx].point, center);
                    vcnt++;
                }
            }
        }
        if (vcnt < 3)
            continue;
        VectorScale(center, 1.0f / (float)vcnt, center);

        vec3_t normal;
        if (face->drawflags & DSURF_PLANEBACK) {
            VectorNegate(face->plane->normal, normal);
        } else {
            VectorCopy(face->plane->normal, normal);
        }
        VectorMA(center, 8.0f, normal, center);

        /* Coalesce nearby SURF_LIGHT faces within 96 units */
        bool merged = false;
        for (uint32_t j = 0; j < out->count; ++j) {
            if (!out->lights[j].from_sidecar &&
                DistanceSquared(out->lights[j].origin, center) < (96.0f * 96.0f)) {
                VectorAdd(out->lights[j].origin, center, out->lights[j].origin);
                VectorScale(out->lights[j].origin, 0.5f, out->lights[j].origin);
                merged = true;
                break;
            }
        }
        if (merged)
            continue;

        r_map_static_light_t lt;
        memset(&lt, 0, sizeof(lt));
        VectorCopy(center, lt.origin);
        /* Warm tungsten tint scaled by surface emission value */
        VectorSet(lt.color, 1.0f, 0.90f, 0.74f);
        const float val = (float)face->texinfo->c.value;
        lt.radius = Q_clipf(sqrtf(val) * 14.0f, 110.0f, 384.0f);
        lt.intensity = Q_clipf(val / 600.0f, 0.25f, 1.15f);
        lt.cast_shadow = false;
        lt.from_sidecar = false;
        out->lights[out->count++] = lt;
    }
}

void R_PresentationFX_ResetMap(const bsp_t *bsp, const char *map_name)
{
    R_LiquidRipples_Clear();
    R_Liquids_ResetMap();
    memset(&r_map_lights, 0, sizeof(r_map_lights));

    if (map_name && *map_name) {
#ifndef FNTECH2_JOBS_TEST_ONLY
        char bare[MAX_QPATH];
        COM_StripExtension(bare, map_name, sizeof(bare));
        const char *slash = strrchr(bare, '/');
        const char *short_name = slash ? (slash + 1) : bare;

        char sidecar_path[MAX_QPATH];
        Q_snprintf(sidecar_path, sizeof(sidecar_path), "maps/%s.lights.json", short_name);
        void *buf = NULL;
        int len = FS_LoadFile(sidecar_path, &buf);
        if (len > 0 && buf) {
            R_MapLights_ParseJson((const char *)buf, &r_map_lights);
            FS_FreeFile(buf);
        } else {
            if (buf)
                FS_FreeFile(buf);
            void *sc_buf = NULL;
            size_t sc_len = 0;
            if (FS_SidecarPkg_LoadFile(sidecar_path, &sc_buf, &sc_len) && sc_buf && sc_len > 0) {
                R_MapLights_ParseJson((const char *)sc_buf, &r_map_lights);
            }
            FS_SidecarPkg_Free(sc_buf);
        }
#endif
    }

    if (bsp) {
        R_MapLights_ExtractSurfaceProxies(bsp, &r_map_lights, 24u);
    }
    R_LightCookies_ResetForMap();
    R_Material_ResetForMap();
    R_Portals_ParseMapEntities(bsp ? bsp->entitystring : NULL);
    R_Material_SetMapWeatherWetness(r_map_lights.weather_wetness);
    R_MapLights_BuildForBsp(bsp, map_name);
    R_Volumetrics_BuildForBsp(bsp, map_name);
    R_Material_BuildProbesForBsp(bsp);
}

const r_map_light_set_t *R_MapLights_GetCurrent(void)
{
    return &r_map_lights;
}

int R_MapLights_AppendToDlights(const vec3_t vieworg, bool include_sidecar,
                                bool include_surface_proxies,
                                dlight_t *dlights, int num_dlights, int max_dlights)
{
    if (!dlights || num_dlights >= max_dlights || r_map_lights.count == 0)
        return num_dlights;
    if (!include_sidecar && !include_surface_proxies)
        return num_dlights;

    int out_count = num_dlights;
    for (uint32_t i = 0; i < r_map_lights.count && out_count < max_dlights; ++i) {
        const r_map_static_light_t *sl = &r_map_lights.lights[i];
        if (sl->from_sidecar && !include_sidecar)
            continue;
        if (!sl->from_sidecar && !include_surface_proxies)
            continue;
        if (vieworg && DistanceSquared(vieworg, sl->origin) > (1600.0f * 1600.0f))
            continue;

        /* Avoid duplicating an active game dlight at the same spot */
        bool dup = false;
        for (int k = 0; k < num_dlights; ++k) {
            if (DistanceSquared(dlights[k].origin, sl->origin) < (32.0f * 32.0f)) {
                dup = true;
                break;
            }
        }
        if (dup)
            continue;

        dlight_t *dl = &dlights[out_count++];
        memset(dl, 0, sizeof(*dl));
        VectorCopy(sl->origin, dl->origin);
        VectorCopy(sl->color, dl->color);
        dl->radius = sl->radius;
        dl->intensity = sl->intensity;
        dl->shadow_stable_id = 0x534C0000u | (i & 0xFFFFu);
        dl->shadow = sl->cast_shadow ? DL_SHADOW_LIGHT : DL_SHADOW_NONE;
        if (sl->is_spot) {
            dl->light_type = DLIGHT_SPOT;
            VectorCopy(sl->spot_dir, dl->cone);
            dl->cone[3] = sl->spot_cone_cos;
            VectorCopy(sl->spot_dir, dl->spot.direction);
            dl->spot.cos_total_width = sl->spot_cone_cos;
            dl->spot.cos_falloff_start = min(sl->spot_cone_cos + 0.12f, 0.999f);
        } else {
            dl->light_type = DLIGHT_SPHERE;
        }
    }
    return out_count;
}
