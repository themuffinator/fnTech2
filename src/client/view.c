/*
Copyright (C) 1997-2001 Id Software, Inc.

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
// cl_view.c -- player rendering positioning

#include "client.h"
#include "client/enhanced_effects.h"
#include "client/mumble_link.h"
#include "common/aspect.h"
#include "common/comp_policy.h"
#include "common/game_profile.h"
#include "common/relight.h"
#include "renderer/fog_params.h"
#include "renderer/bloom_params.h"
#include "shared/kmq2_game.h"
#include "renderer/player_visibility.h"

//=============
//
// development tools for weapons
//
int         gun_frame;
qhandle_t   gun_model;

//=============

static cvar_t   *cl_add_particles;
static cvar_t   *r_blendo_bloom;
static cvar_t   *cl_add_lights;
static cvar_t   *cl_add_entities;
static cvar_t   *cl_add_blend;
cvar_t          *r_pickup_style;
cvar_t          *r_vwep_shading;
cvar_t          *r_pickup_shading_strength;
cvar_t          *r_vwep_shading_strength;
cvar_t          *r_pickup_icon_scale;
static cvar_t   *cl_dlight_shadowlight_priority;
static cvar_t   *cl_dlight_shadowlight_strict_pvs_priority;
static cvar_t   *cl_dlight_sticky_ms;
static cvar_t   *cl_dlight_sticky_boost;
static cvar_t   *cl_dlight_debug_requested;
static cvar_t   *cl_dlight_debug_selected;
static cvar_t   *cl_dlight_debug_cap;
static cvar_t   *cl_dlight_debug_dropped;
static cvar_t   *cl_dlight_debug_shadow_requested;
static cvar_t   *cl_dlight_debug_shadow_strict_requested;

#if USE_DEBUG
static cvar_t   *cl_testparticles;
static cvar_t   *cl_testentities;
static cvar_t   *cl_testlights;
static cvar_t   *cl_testblend;

static cvar_t   *cl_stats;
#endif

cvar_t   *cl_adjustfov;

int         r_numdlights;
dlight_t    r_dlights[MAX_DLIGHTS];
static float    r_dlight_scores[MAX_DLIGHTS];
static uint32_t r_dlight_keys[MAX_DLIGHTS];
static int      r_dlight_requested;
static int      r_dlight_dropped;
static int      r_dlight_shadow_requested;
static int      r_dlight_shadow_strict_requested;

#define DLIGHT_STICKY_SETS  128
#define DLIGHT_STICKY_WAYS  4
#define DLIGHT_STICKY_CACHE_SIZE (DLIGHT_STICKY_SETS * DLIGHT_STICKY_WAYS)
typedef struct {
    uint32_t key;
    uint32_t last_seen_ms;
} dlight_sticky_entry_t;
static dlight_sticky_entry_t r_dlight_sticky[DLIGHT_STICKY_CACHE_SIZE];
static uint32_t r_scene_now_ms;

int         r_numentities;
entity_t    r_entities[MAX_ENTITIES];
static entity_t r_entities_sorted[MAX_ENTITIES];
static int  r_next_entity_id;

int         r_numparticles;
particle_t  r_particles[MAX_PARTICLES];

lightstyle_t    r_lightstyles[MAX_LIGHTSTYLES];

void V_ResetDof(void)
{
    cl.refdef.dof_strength = 0.0f;
    cl.refdef.view_count = 1;
    cl.refdef.dof_rect_enabled = false;
    memset(&cl.refdef.dof_rect, 0, sizeof(cl.refdef.dof_rect));
}

/*
====================
V_ClearScene

Specifies the model that will be used as the world
====================
*/
static void V_ClearScene(void)
{
    r_scene_now_ms = Sys_Milliseconds();
    r_numdlights = 0;
    r_numentities = 0;
    r_numparticles = 0;
    r_next_entity_id = 0;
    memset(r_dlight_scores, 0, sizeof(r_dlight_scores));
    memset(r_dlight_keys, 0, sizeof(r_dlight_keys));
    r_dlight_requested = 0;
    r_dlight_dropped = 0;
    r_dlight_shadow_requested = 0;
    r_dlight_shadow_strict_requested = 0;
}

static inline uint32_t V_DlightHashStep(uint32_t hash, uint32_t value)
{
    hash ^= value;
    hash *= 16777619u;
    return hash;
}

static uint32_t V_DlightBuildStableKey(uint32_t domain, uint32_t a,
                                       uint32_t b, uint32_t c)
{
    uint32_t hash = 2166136261u;
    hash = V_DlightHashStep(hash, domain);
    hash = V_DlightHashStep(hash, a);
    hash = V_DlightHashStep(hash, b);
    hash = V_DlightHashStep(hash, c);
    return hash ? hash : 1u;
}

static uint32_t V_DlightBuildKey(const vec3_t origin, float radius, float intensity,
                                 int32_t color0, int32_t color1, int32_t color2,
                                 bool shadowlight, bool strict_pvs)
{
    uint32_t hash = 2166136261u;
    hash = V_DlightHashStep(hash, (uint32_t)Q_rint(origin[0] * 0.25f));
    hash = V_DlightHashStep(hash, (uint32_t)Q_rint(origin[1] * 0.25f));
    hash = V_DlightHashStep(hash, (uint32_t)Q_rint(origin[2] * 0.25f));
    hash = V_DlightHashStep(hash, (uint32_t)Q_rint(radius * 0.5f));
    hash = V_DlightHashStep(hash, (uint32_t)Q_rint(intensity * 16.0f));
    hash = V_DlightHashStep(hash, (uint32_t)color0);
    hash = V_DlightHashStep(hash, (uint32_t)color1);
    hash = V_DlightHashStep(hash, (uint32_t)color2);
    hash = V_DlightHashStep(hash, shadowlight ? 1u : 0u);
    hash = V_DlightHashStep(hash, strict_pvs ? 1u : 0u);
    return hash ? hash : 1u;
}

static float V_DlightStickyMultiplier(uint32_t key, uint32_t now_ms)
{
    if (!key || !cl_dlight_sticky_ms || !cl_dlight_sticky_boost) {
        return 1.0f;
    }

    const int sticky_ms = max(0, cl_dlight_sticky_ms->integer);
    const float sticky_boost = max(1.0f, cl_dlight_sticky_boost->value);
    if (sticky_ms <= 0 || sticky_boost <= 1.0f) {
        return 1.0f;
    }

    int base = (int)((key & (DLIGHT_STICKY_SETS - 1u)) * DLIGHT_STICKY_WAYS);
    for (int w = 0; w < DLIGHT_STICKY_WAYS; w++) {
        const dlight_sticky_entry_t *entry = &r_dlight_sticky[base + w];
        if (entry->key != key) {
            continue;
        }
        if ((uint32_t)(now_ms - entry->last_seen_ms) <= (uint32_t)sticky_ms) {
            return sticky_boost;
        }
        return 1.0f;
    }

    return 1.0f;
}

static void V_DlightStickyTouch(uint32_t key, uint32_t now_ms)
{
    if (!key) {
        return;
    }

    int base = (int)((key & (DLIGHT_STICKY_SETS - 1u)) * DLIGHT_STICKY_WAYS);
    int empty = -1;
    int oldest = base;
    uint32_t oldest_age = 0;
    for (int w = 0; w < DLIGHT_STICKY_WAYS; w++) {
        int idx = base + w;
        dlight_sticky_entry_t *entry = &r_dlight_sticky[idx];
        if (entry->key == key) {
            entry->last_seen_ms = now_ms;
            return;
        }
        if (!entry->key && empty < 0) {
            empty = idx;
            continue;
        }
        uint32_t age = now_ms - entry->last_seen_ms;
        if (age > oldest_age) {
            oldest_age = age;
            oldest = idx;
        }
    }

    int slot = (empty >= 0) ? empty : oldest;
    r_dlight_sticky[slot].key = key;
    r_dlight_sticky[slot].last_seen_ms = now_ms;
}

static float V_WeightedDlightScore(const vec3_t origin, float radius, float intensity,
                                   bool shadowlight, bool strict_pvs, uint32_t key,
                                   uint32_t now_ms)
{
    float dist2 = DistanceSquared(origin, cl.refdef.vieworg);
    float score = (max(fabsf(intensity), 0.05f) * max(radius, 1.0f)) / (dist2 + 1.0f);

    if (shadowlight) {
        if (cl_dlight_shadowlight_priority) {
            score *= max(0.01f, cl_dlight_shadowlight_priority->value);
        }
        if (strict_pvs && cl_dlight_shadowlight_strict_pvs_priority) {
            score *= max(0.01f, cl_dlight_shadowlight_strict_pvs_priority->value);
        }
    }

    score *= V_DlightStickyMultiplier(key, now_ms);
    return score;
}

static int V_ReserveDlightSlot(float score)
{
    if (r_numdlights < MAX_DLIGHTS) {
        return r_numdlights++;
    }

    int worst = 0;
    for (int i = 1; i < r_numdlights; i++) {
        if (r_dlight_scores[i] < r_dlight_scores[worst]) {
            worst = i;
        }
    }

    if (score <= r_dlight_scores[worst]) {
        return -1;
    }

    return worst;
}

/*
=====================
V_AddEntity

=====================
*/
void V_AddEntity(const entity_t *ent)
{
    entity_t *dst;

    if (r_numentities >= MAX_ENTITIES)
    {
        if (ent->flags & RF_LOW_PRIORITY)
            return;

        for (int i = 0; i < r_numentities; i++) {
            if (r_entities[i].flags & RF_LOW_PRIORITY) {
                dst = &r_entities[i];
                *dst = *ent;
                if (dst->id == 0)
                    dst->id = --r_next_entity_id;
                return;
            }
        }

        return;
    }

    dst = &r_entities[r_numentities++];
    *dst = *ent;
    if (dst->id == 0)
        dst->id = --r_next_entity_id;
}

/*
=====================
V_AddParticle

=====================
*/
void V_AddParticle(const particle_t *p)
{
    if (r_numparticles >= MAX_PARTICLES)
        return;
    r_particles[r_numparticles++] = *p;
}

static void cone_to_bounding_sphere(const vec3_t origin, const vec3_t forward, float size, float angle_radians, float c, float s, vec4_t out)
{
    // Q2RE spotlight attenuation is bounded by a spherical cap of radius `size`
    // and half-angle `angle_radians`. Wide cones (>= 90 deg) cover a full
    // hemisphere or more, so their minimal bounding sphere stays centered at
    // the light origin.
    if (angle_radians >= (float)(M_PI * 0.5)) {
        VectorCopy(origin, out);
        out[3] = size;
    } else if (angle_radians > (float)(M_PI * 0.25)) {
        VectorMA(origin, c * size, forward, out);
        out[3] = s * size;
    } else {
        float dist = size / max(2.0f * c, 1e-4f);
        VectorMA(origin, dist, forward, out);
        out[3] = dist;
    }
}

static float V_LightstyleScale(int lightstyle)
{
    if (lightstyle < 0 || lightstyle >= MAX_LIGHTSTYLES) {
        return 1.0f;
    }
    return r_lightstyles[lightstyle].white;
}

// calculate the fade distance from screen to light
static inline float fade_distance_to_light(const vec2_t fade, const vec3_t light_origin, const vec3_t org)
{
    if (fade[0] <= 1.0f && fade[1] <= 1.0f)
        return 1.0f;
    else if (fade[0] > fade[1])
        return 1.0f;

    float dist_to_light = VectorDistance(org, light_origin);
    if (fade[1] <= 0.0f)
        return 1.0f;
    if (fade[0] >= fade[1])
        return dist_to_light < fade[1] ? 1.0f : 0.0f;

    float frac_to_end = Q_clipf(dist_to_light / fade[1], 0.0f, 1.0f);
    float min_frag_dist = fade[0] / fade[1];

    if (min_frag_dist >= 1.0f)
        return dist_to_light < fade[1] ? 1.0f : 0.0f;
    if (min_frag_dist <= 0.0f)
        return 1.0f - frac_to_end;

    return 1.0f - smoothstep(min_frag_dist, 1.0f, frac_to_end);
}

/*
=====================
V_AddLightEx

=====================
*/
void V_AddLightExVis(cl_shadow_light_t *light, bool strict_pvs)
{
    dlight_t    *dl;

    if (!light || light->radius <= 0.0f || !isfinite(light->radius))
        return;

    if (!isfinite(light->intensity) || light->intensity <= 1e-4f)
        return;

    float fade = fade_distance_to_light((const vec2_t) { light->fade_start, light->fade_end }, light->origin, cl.refdef.vieworg);

    if (fade <= 0.0f)
        return;

    float intensity = light->intensity * V_LightstyleScale(light->lightstyle) * fade;
    if (!isfinite(intensity) || intensity < 0.0f)
        intensity = 0.0f;

    const bool shadowlight =
        light->radius > 0.0f && cl_shadowlights && cl_shadowlights->integer;
    const uint32_t now_ms = r_scene_now_ms ? r_scene_now_ms : Sys_Milliseconds();
    const bool has_stable_shadow_source =
        shadowlight && light->dynamic_shadow &&
        (light->owner_entity > 0 || light->source_index >= 0);
    const uint32_t stable_shadow_id = has_stable_shadow_source
        ? V_DlightBuildStableKey(0x45584c54u, (uint32_t)light->owner_entity,
                                 (uint32_t)light->source_index,
                                 (uint32_t)light->resolution)
        : 0u;
    uint32_t key = has_stable_shadow_source
        ? stable_shadow_id
        : (light->source_index >= 0
            ? V_DlightBuildStableKey(0x43534c54u, (uint32_t)light->source_index,
                                     (uint32_t)light->owner_entity, 0u)
            : V_DlightBuildKey(light->origin, light->radius, light->intensity,
                               (int32_t)light->color.r, (int32_t)light->color.g,
                               (int32_t)light->color.b, shadowlight, strict_pvs));
    float score = V_WeightedDlightScore(light->origin, light->radius, intensity,
                                        shadowlight, strict_pvs, key, now_ms);

    r_dlight_requested++;
    if (shadowlight) {
        r_dlight_shadow_requested++;
        if (strict_pvs)
            r_dlight_shadow_strict_requested++;
    }

    int slot = V_ReserveDlightSlot(score);
    if (slot < 0) {
        r_dlight_dropped++;
        return;
    }

    dl = &r_dlights[slot];
    memset(dl, 0, sizeof(*dl));
    r_dlight_scores[slot] = score;
    r_dlight_keys[slot] = key;

    VectorCopy(light->origin, dl->origin);
    dl->radius = light->radius;
    dl->intensity = intensity;
    dl->color[0] = light->color.r / 255.f;
    dl->color[1] = light->color.g / 255.f;
    dl->color[2] = light->color.b / 255.f;

    if (light->coneangle > 0.0f) {
        float cone_deg = Q_clipf(light->coneangle, 1.0f, 179.0f);
        float cone_rad = DEG2RAD(cone_deg);
        dl->light_type = DLIGHT_SPOT;
        VectorCopy(light->conedirection, dl->cone);
        if (VectorLengthSquared(dl->cone) < 1e-6f)
            VectorSet(dl->cone, 0.0f, 0.0f, -1.0f);
        else
            VectorNormalize(dl->cone);
        dl->cone[3] = cone_rad;
        dl->conecos = cosf(cone_rad);
        cone_to_bounding_sphere(dl->origin, dl->cone, dl->radius, cone_rad, dl->conecos, sinf(cone_rad), dl->sphere);

        dl->spot.emission_profile = DLIGHT_SPOT_EMISSION_PROFILE_FALLOFF;
        VectorCopy(dl->cone, dl->spot.direction);
        dl->spot.cos_total_width = dl->conecos;
        dl->spot.cos_falloff_start = cosf(cone_rad * 0.8f);
    } else {
        dl->light_type = DLIGHT_SPHERE;
        dl->conecos = 0.0f;
        VectorCopy(dl->origin, dl->sphere);
        dl->sphere[3] = dl->radius;
    }

    dl->fade[0] = light->fade_start;
    dl->fade[1] = light->fade_end;
    dl->shadow_resolution = light->resolution;
    dl->shadow_lightstyle = light->lightstyle;
    dl->shadow_owner_entity = light->owner_entity;
    dl->shadow_source_index = light->source_index;
    dl->shadow_stable_id = stable_shadow_id;
    dl->shadow_strict_pvs = strict_pvs;
    dl->shadow_ignore_owner_casters = light->ignore_owner_casters;
    dl->shadow = DL_SHADOW_NONE;
    if (shadowlight) {
        dl->shadow = light->dynamic_shadow ? DL_SHADOW_DYNAMIC : DL_SHADOW_LIGHT;
    }

    V_DlightStickyTouch(key, now_ms);
}

void V_AddLightEx(cl_shadow_light_t *light)
{
    V_AddLightExVis(light, true);
}

/*
=====================
V_AddLight

=====================
*/
void V_AddLightWithKey(const vec3_t org, float intensity, float r, float g, float b, uint32_t stable_key)
{
    dlight_t    *dl;

    if (!isfinite(intensity) || intensity <= 0.0f)
        return;

    const uint32_t now_ms = r_scene_now_ms ? r_scene_now_ms : Sys_Milliseconds();
    const uint32_t key = stable_key
        ? V_DlightBuildStableKey(0x53494d50u, stable_key, 0u, 0u)
        : V_DlightBuildKey(org, intensity, 1.0f,
                           Q_rint(r * 255.0f), Q_rint(g * 255.0f),
                           Q_rint(b * 255.0f), false, true);
    float score = V_WeightedDlightScore(org, intensity, 1.0f, false, true, key,
                                        now_ms);
    r_dlight_requested++;
    int slot = V_ReserveDlightSlot(score);
    if (slot < 0) {
        r_dlight_dropped++;
        return;
    }

    dl = &r_dlights[slot];
    memset(dl, 0, sizeof(*dl));
    r_dlight_scores[slot] = score;
    r_dlight_keys[slot] = key;

    VectorCopy(org, dl->origin);
    dl->radius = intensity;
    dl->intensity = 1.0f;
    dl->color[0] = r;
    dl->color[1] = g;
    dl->color[2] = b;
    dl->conecos = 0.0f;
    dl->fade[0] = dl->fade[1] = 0.0f;
    dl->shadow_resolution = 0;
    dl->shadow_lightstyle = -1;
    dl->shadow_owner_entity = 0;
    dl->shadow_source_index = -1;
    dl->shadow_stable_id = stable_key;
    dl->shadow_strict_pvs = true;
    dl->shadow_ignore_owner_casters = false;
    VectorCopy(dl->origin, dl->sphere);
    dl->sphere[3] = dl->radius;
    dl->shadow = DL_SHADOW_DYNAMIC;
    dl->light_type = DLIGHT_SPHERE;

    V_DlightStickyTouch(key, now_ms);
}

void V_AddLight(const vec3_t org, float intensity, float r, float g, float b)
{
    V_AddLightWithKey(org, intensity, r, g, b, 0);
}

/*
=====================
V_AddLightStyle

=====================
*/
void V_AddLightStyle(int style, float value)
{
    lightstyle_t    *ls;

    Q_assert(style >= 0 && style < MAX_LIGHTSTYLES);
    ls = &r_lightstyles[style];
    ls->white = value;
}

#if USE_DEBUG

/*
================
V_TestParticles

If cl_testparticles is set, create 4096 particles in the view
================
*/
static void V_TestParticles(void)
{
    particle_t  *p;
    int         i, j;
    float       d, r, u;

    r_numparticles = MAX_PARTICLES;
    memset(r_particles, 0, sizeof(r_particles));
    for (i = 0; i < r_numparticles; i++) {
        d = i * 0.25f;
        r = 4 * ((i & 7) - 3.5f);
        u = 4 * (((i >> 3) & 7) - 3.5f);
        p = &r_particles[i];

        for (j = 0; j < 3; j++)
            p->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j] * d +
                           cl.v_right[j] * r + cl.v_up[j] * u;

        p->color = 8;
        p->alpha = 1;
    }
}

/*
================
V_TestEntities

If cl_testentities is set, create 32 player models
================
*/
static void V_TestEntities(void)
{
    int         i, j;
    float       f, r;
    entity_t    *ent;

    r_numentities = 32;
    memset(r_entities, 0, sizeof(r_entities));

    for (i = 0; i < r_numentities; i++) {
        ent = &r_entities[i];

        r = 64 * ((i % 4) - 1.5f);
        f = 64 * (i / 4) + 128;

        for (j = 0; j < 3; j++)
            ent->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j] * f +
                             cl.v_right[j] * r;

        ent->model = cl.baseclientinfo.model;
        ent->skin = cl.baseclientinfo.skin;
    }
}

/*
================
V_TestLights

If cl_testlights is set, create 32 lights models
================
*/
static void V_TestLights(void)
{
    int         i, j;
    float       f, r;
    dlight_t    *dl;

    if (cl_testlights->integer != 1) {
        dl = &r_dlights[0];
        memset(dl, 0, sizeof(*dl));
        r_numdlights = 1;

        VectorMA(cl.refdef.vieworg, 256, cl.v_forward, dl->origin);
        if (cl_testlights->integer == -1)
            VectorSet(dl->color, -1, -1, -1);
        else
            VectorSet(dl->color, 1, 1, 1);
        dl->radius = 256;
        dl->intensity = 1.0f;
        VectorCopy(dl->origin, dl->sphere);
        dl->sphere[3] = dl->radius;
        dl->shadow = DL_SHADOW_DYNAMIC;
        dl->shadow_lightstyle = -1;
        dl->shadow_source_index = -1;
        dl->shadow_stable_id = 0x54455354u;
        dl->light_type = DLIGHT_SPHERE;
        return;
    }

    r_numdlights = MAX_DLIGHTS;
    memset(r_dlights, 0, sizeof(r_dlights));

    for (i = 0; i < r_numdlights; i++) {
        dl = &r_dlights[i];

        r = 64 * ((i % 4) - 1.5f);
        f = 64 * (i / 4) + 128;

        for (j = 0; j < 3; j++)
            dl->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j] * f +
                            cl.v_right[j] * r;
        dl->color[0] = ((i % 6) + 1) & 1;
        dl->color[1] = (((i % 6) + 1) & 2) >> 1;
        dl->color[2] = (((i % 6) + 1) & 4) >> 2;
        dl->radius = 200;
        dl->intensity = 1.0f;
        VectorCopy(dl->origin, dl->sphere);
        dl->sphere[3] = dl->radius;
        dl->shadow = DL_SHADOW_DYNAMIC;
        dl->shadow_lightstyle = -1;
        dl->shadow_source_index = -1;
        dl->shadow_stable_id = 0x54455300u + (uint32_t)i;
        dl->light_type = DLIGHT_SPHERE;
    }
}

#endif

//===================================================================

void CL_UpdateBlendSetting(void)
{
    if (cls.netchan.protocol < PROTOCOL_VERSION_R1Q2) {
        return;
    }

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_NOBLEND;
    message.setting.value = !cl_add_blend->integer;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

//============================================================================

// gun frame debugging functions
static void V_Gun_Next_f(void)
{
    gun_frame++;
    Com_Printf("frame %i\n", gun_frame);
}

static void V_Gun_Prev_f(void)
{
    gun_frame--;
    if (gun_frame < 0)
        gun_frame = 0;
    Com_Printf("frame %i\n", gun_frame);
}

static void V_Gun_Model_f(void)
{
    char    name[MAX_QPATH];

    if (Cmd_Argc() != 2) {
        gun_model = 0;
        return;
    }
    Q_concat(name, sizeof(name), "models/", Cmd_Argv(1), "/tris.md2");
    gun_model = R_RegisterModel(name);
}

//============================================================================

typedef struct {
    qhandle_t   model;
    qhandle_t   skin;
    float       dist2;
    uint16_t    index;
    uint8_t     trans;
    uint8_t     shell;
} r_entity_sort_key_t;

static r_entity_sort_key_t r_entity_sort_keys[MAX_ENTITIES];

// renderer will iterate the list backwards, so sorting order must be reversed
static int entitykeycmpfnc(const void *_a, const void *_b)
{
    const r_entity_sort_key_t *a = (const r_entity_sort_key_t *)_a;
    const r_entity_sort_key_t *b = (const r_entity_sort_key_t *)_b;

    if (a->trans != b->trans)
        return (int)b->trans - (int)a->trans;
    if (a->trans) {
        if (a->dist2 > b->dist2)
            return 1;
        if (a->dist2 < b->dist2)
            return -1;
    }

    if (a->shell != b->shell)
        return (int)b->shell - (int)a->shell;

    if (a->model > b->model)
        return -1;
    if (a->model < b->model)
        return 1;

    if (a->skin > b->skin)
        return -1;
    if (a->skin < b->skin)
        return 1;

    return 0;
}

static void V_SetLightLevel(void)
{
    vec3_t shadelight;

    // save off light value for server to look at (BIG HACK!)
    R_LightPoint(cl.refdef.vieworg, shadelight);

    // pick the greatest component, which should be the same
    // as the mono value returned by software
    float max_component = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (isfinite(shadelight[i]) && shadelight[i] > max_component)
            max_component = shadelight[i];
    }
    cl.lightlevel = (byte)Q_clipf(150.0f * max_component, 0.0f, 255.0f);
}

/*
====================
V_CalcFov
====================
*/
float V_CalcFov(float fov_x, float width, float height)
{
    if (fov_x < 0.75f || fov_x > 179)
        Com_Error(ERR_DROP, "%s: bad fov: %f", __func__, fov_x);

    return Aspect_CalcFov(fov_x, width, height);
}

static void V_SetViewportFov(void)
{
    if (Com_GameIsGravityBone() && cl_adjustfov->integer == FOV_SCALE_AUTO) {
        Aspect_CalcGravityBoneFov(cl.fov_x, cl.refdef.width, cl.refdef.height,
                                  &cl.refdef.fov_x, &cl.refdef.fov_y);
    } else {
        Aspect_CalcViewportFov(cl.fov_x, cl.refdef.width, cl.refdef.height,
                               cl_adjustfov->integer, &cl.refdef.fov_x, &cl.refdef.fov_y);
    }
}

/*
====================
CL_ServerTime
====================
*/
int CL_ServerTime(void)
{
    return cl.servertime;
}

/*
==================
V_RenderView

==================
*/
static void V_EvalFogAtTime(int time_ms, cl_fog_params_t *out)
{
    if (cl.fog.lerp_time <= 0 || time_ms >= cl.fog.lerp_time_start + cl.fog.lerp_time) {
        *out = cl.fog.end;
        return;
    }
    if (time_ms <= cl.fog.lerp_time_start) {
        *out = cl.fog.start;
        return;
    }

    float fog_frontlerp = Q_clipf((time_ms - cl.fog.lerp_time_start) / (float)cl.fog.lerp_time, 0.0f, 1.0f);
    float fog_backlerp = 1.0f - fog_frontlerp;

#define Q_FP(p) \
    out->linear.p = LERP2(cl.fog.start.linear.p, cl.fog.end.linear.p, fog_backlerp, fog_frontlerp)
#define Q_HFP(p) \
    out->height.p = LERP2(cl.fog.start.height.p, cl.fog.end.height.p, fog_backlerp, fog_frontlerp)

    Q_FP(color[0]);
    Q_FP(color[1]);
    Q_FP(color[2]);
    Q_FP(density);
    Q_FP(sky_factor);

    Q_HFP(start.color[0]);
    Q_HFP(start.color[1]);
    Q_HFP(start.color[2]);
    Q_HFP(start.dist);

    Q_HFP(end.color[0]);
    Q_HFP(end.color[1]);
    Q_HFP(end.color[2]);
    Q_HFP(end.dist);

    Q_HFP(density);
    Q_HFP(falloff);

#undef Q_FP
#undef Q_HFP
}

void V_FogParamsChanged(unsigned bits, unsigned color_bits, unsigned hf_start_color_bits, unsigned hf_end_color_bits, const cl_fog_params_t *params, int time)
{
    if (time != 0) {
        // Capture current interpolated fog values so re-triggering mid-fade never snaps
        V_EvalFogAtTime(cl.time, &cl.fog.start);
        cl.fog.lerp_time = time;
        cl.fog.lerp_time_start = cl.time;
    } else {
        // no lerp, just disable lerp entirely
        cl.fog.lerp_time = 0;
    }

    cl_fog_params_t *cur = &cl.fog.end;

    // fill in updated values in end
    if (bits & Q2P_FOG_DENSITY_SKYFACTOR) {
        cur->linear.density = params->linear.density; // Kex divides the density by 64, prob because of exp2
        cur->linear.sky_factor = params->linear.sky_factor;
    }

    if (color_bits & BIT(0))
        cur->linear.color[0] = params->linear.color[0];
    if (color_bits & BIT(1))
        cur->linear.color[1] = params->linear.color[1];
    if (color_bits & BIT(2))
        cur->linear.color[2] = params->linear.color[2];
    
    if (bits & Q2P_HEIGHTFOG_FALLOFF)
        cur->height.falloff = params->height.falloff;
    if (bits & Q2P_HEIGHTFOG_DENSITY)
        cur->height.density = params->height.density;
    if (hf_start_color_bits & BIT(0))
        cur->height.start.color[0] = params->height.start.color[0];
    if (hf_start_color_bits & BIT(1))
        cur->height.start.color[1] = params->height.start.color[1];
    if (hf_start_color_bits & BIT(2))
        cur->height.start.color[2] = params->height.start.color[2];
    if (bits & Q2P_HEIGHTFOG_START_DIST)
        cur->height.start.dist = params->height.start.dist;
    if (hf_end_color_bits & BIT(0))
        cur->height.end.color[0] = params->height.end.color[0];
    if (hf_end_color_bits & BIT(1))
        cur->height.end.color[1] = params->height.end.color[1];
    if (hf_end_color_bits & BIT(2))
        cur->height.end.color[2] = params->height.end.color[2];
    if (bits & Q2P_HEIGHTFOG_END_DIST)
        cur->height.end.dist = params->height.end.dist;
}

/*
==================
V_RenderView

==================
*/
void V_RenderView(void)
{
    float dof_strength = 0.0f;

    // an invalid frame will just use the exact previous refdef
    // we can't use the old frame if the video mode has changed, though...
    if (cl.frame.valid) {
        V_ClearScene();

        // build a refresh entity list and calc cl.sim*
        // this also calls CL_CalcViewValues which loads
        // v_forward, etc.
        CL_AddEntities();

        // Inject SlopStudio RLIT realtime (and hybrid stationary) entity lights
        if (cl_add_lights->integer && cl.bsp && cl.bsp->relight &&
            cl.bsp->relight->has_entity_lights && cl.bsp->relight->lights) {
            const bsp_relight_t *rl = cl.bsp->relight;
            const bool emit_stationary = RLIT_UseIndirectLightmaps();
            for (uint32_t li = 0; li < rl->num_lights && r_numdlights < MAX_DLIGHTS; li++) {
                const rlit_light_def_t *ld = &rl->lights[li];
                if (ld->bake_mode != RLIT_BAKE_REALTIME &&
                    !(emit_stationary && ld->bake_mode == RLIT_BAKE_STATIONARY)) {
                    continue;
                }
                if (ld->kind == RLIT_LIGHT_SUN || ld->kind == RLIT_LIGHT_SURFACE) {
                    continue;
                }
                float rad = (ld->radius > 1.0f) ? ld->radius : fabsf(ld->intensity);
                if (rad <= 1.0f) {
                    continue;
                }
                float style_w = 1.0f;
                if (ld->style >= 0 && ld->style < MAX_LIGHTSTYLES) {
                    style_w = r_lightstyles[ld->style].white;
                }
                if (style_w <= 0.001f) {
                    continue;
                }
                float eff_int = style_w * (ld->negative ? -1.0f : 1.0f);
                uint32_t key = V_DlightBuildStableKey(0x524C4954u, li, (uint32_t)ld->style, 0u);
                float score = V_WeightedDlightScore(ld->origin, rad, fabsf(eff_int), true, false,
                                                    key, r_scene_now_ms ? r_scene_now_ms : Sys_Milliseconds());
                int slot = V_ReserveDlightSlot(score);
                if (slot < 0) {
                    continue;
                }
                dlight_t *dl = &r_dlights[slot];
                memset(dl, 0, sizeof(*dl));
                r_dlight_scores[slot] = score;
                r_dlight_keys[slot] = key;
                VectorCopy(ld->origin, dl->origin);
                VectorCopy(ld->color, dl->color);
                dl->radius = rad;
                dl->intensity = eff_int;
                if (ld->kind == RLIT_LIGHT_SPOT && ld->has_direction && ld->cone_outer_deg > 0.5f) {
                    float outer_deg = Q_clipf(ld->cone_outer_deg, 1.0f, 179.0f);
                    float inner_deg = (ld->cone_inner_deg > 0.0f && ld->cone_inner_deg < outer_deg)
                                    ? ld->cone_inner_deg : (outer_deg * 0.8f);
                    float outer_rad = DEG2RAD(outer_deg * 0.5f);
                    float inner_rad = DEG2RAD(inner_deg * 0.5f);
                    dl->light_type = DLIGHT_SPOT;
                    VectorCopy(ld->direction, dl->cone);
                    dl->cone[3] = outer_rad;
                    dl->conecos = cosf(outer_rad);
                    cone_to_bounding_sphere(dl->origin, dl->cone, dl->radius, outer_rad,
                                            dl->conecos, sinf(outer_rad), dl->sphere);
                    VectorCopy(ld->direction, dl->spot.direction);
                    qhandle_t cookie_tex = 0;
                    if (ld->cookie[0]) {
                        uint32_t epoch = cls.ref_registration_epoch ? cls.ref_registration_epoch : 1u;
                        if (ld->cookie_reg_epoch != epoch) {
                            ((rlit_light_def_t *)ld)->cookie_handle =
                                R_RegisterImage(ld->cookie, IT_PIC, IF_OPTIONAL);
                            ((rlit_light_def_t *)ld)->cookie_reg_epoch = epoch;
                        }
                        cookie_tex = ld->cookie_handle;
                    }
                    if (cookie_tex) {
                        dl->spot.emission_profile = DLIGHT_SPOT_EMISSION_PROFILE_AXIS_ANGLE_TEXTURE;
                        dl->spot.total_width = outer_rad;
                        dl->spot.texture = cookie_tex;
                    } else {
                        dl->spot.emission_profile = DLIGHT_SPOT_EMISSION_PROFILE_FALLOFF;
                        dl->spot.cos_total_width = dl->conecos;
                        dl->spot.cos_falloff_start = cosf(inner_rad);
                    }
                } else {
                    dl->light_type = DLIGHT_SPHERE;
                    VectorCopy(dl->origin, dl->sphere);
                    dl->sphere[3] = dl->radius;
                }
                dl->shadow = (cl_shadowlights && cl_shadowlights->integer && !ld->negative)
                           ? DL_SHADOW_LIGHT : DL_SHADOW_NONE;
                dl->shadow_lightstyle = ld->style;
                dl->shadow_stable_id = key;
            }
        }

#if USE_DEBUG
        if (cl_testparticles->integer)
            V_TestParticles();
        if (cl_testentities->integer)
            V_TestEntities();
        if (cl_testlights->integer)
            V_TestLights();
        if (cl_testblend->integer & 1)
            Vector4Set(cl.refdef.screen_blend, 1, 0.5f, 0.25f, 0.5f);
        if (cl_testblend->integer & 2)
            Vector4Set(cl.refdef.damage_blend, 0.25f, 0.5f, 0.7f, 0.5f);
#endif

        // never let it sit exactly on a node line, because a water plane can
        // disappear when viewed with the eye exactly on it.
        // the server protocol only specifies to 1/8 pixel, so add 1/16 in each axis
        cl.refdef.vieworg[0] += 1.0f / 16;
        cl.refdef.vieworg[1] += 1.0f / 16;
        cl.refdef.vieworg[2] += 1.0f / 16;

        cl.refdef.x = scr.vrect.x;
        cl.refdef.y = scr.vrect.y;
        cl.refdef.width = scr.vrect.width;
        cl.refdef.height = scr.vrect.height;

        // adjust for non-4/3 screens (wide and tall)
        V_SetViewportFov();

        cl.refdef.frametime = cls.frametime;
        cl.refdef.time = cl.time * 0.001f;

        dof_strength = CL_Wheel_DofIntensity();

        if (cl.frame.areabytes) {
            cl.refdef.areabits = cl.frame.areabits;
        } else {
            cl.refdef.areabits = NULL;
        }

        if (!cl_add_entities->integer)
            r_numentities = 0;
        if (!cl_add_particles->integer)
            r_numparticles = 0;
        if (!cl_add_lights->integer)
            r_numdlights = 0;
        if (!cl_add_blend->integer) {
            Vector4Clear(cl.refdef.screen_blend);
            Vector4Clear(cl.refdef.damage_blend);
        }

        cl.refdef.num_entities = r_numentities;
        cl.refdef.entities = r_entities;
        cl.refdef.num_particles = r_numparticles;
        cl.refdef.particles = r_particles;
        cl.refdef.num_dlights = r_numdlights;
        cl.refdef.dlights = r_dlights;
        cl.refdef.lightstyles = r_lightstyles;
        cl.refdef.rdflags = cl.frame.ps.rdflags | cl.predicted_rdflags;
        cl.refdef.extended = cl.csr.extended;

        // sort compact 16-byte entity keys then scatter once instead of swapping 152-byte entity_t structs
        if (cl.refdef.num_entities > 1) {
            for (int i = 0; i < cl.refdef.num_entities; i++) {
                const entity_t *e = &r_entities[i];
                uint8_t trans = (e->flags & RF_TRANSLUCENT) ? 1u : 0u;
                r_entity_sort_keys[i].model = e->model;
                r_entity_sort_keys[i].skin = e->skin;
                r_entity_sort_keys[i].dist2 = trans ? DistanceSquared(e->origin, cl.refdef.vieworg) : 0.0f;
                r_entity_sort_keys[i].index = (uint16_t)i;
                r_entity_sort_keys[i].trans = trans;
                r_entity_sort_keys[i].shell = (e->flags & RF_SHELL_MASK) ? 1u : 0u;
            }
            qsort(r_entity_sort_keys, cl.refdef.num_entities, sizeof(r_entity_sort_keys[0]), entitykeycmpfnc);
            for (int i = 0; i < cl.refdef.num_entities; i++) {
                r_entities_sorted[i] = r_entities[r_entity_sort_keys[i].index];
            }
            cl.refdef.entities = r_entities_sorted;
        }

        {
            cl_fog_params_t eval_fog;
            V_EvalFogAtTime(cl.time, &eval_fog);
            cl.refdef.fog = eval_fog.linear;
            cl.refdef.heightfog = eval_fog.height;
        }

        // Q2RE fog is attenuated by Euclidean eye distance and also covers
        // in-place sky brush faces (black-box observation of the Q2RE/Q2REX
        // renderer, docs/fntech2/2026-12-14-q2re-fog-model-parity.md). Other
        // profiles keep the classic q2repro planar-depth fog.
        cl.refdef.fog_radial = Com_GameIsQ2RE();
        cl.refdef.fog_sky_brush = Com_GameIsQ2RE();

        // Apply SlopStudio RLIT submerged liquid_fog when camera is inside water/slime/lava
        if (RLIT_AtmosphereEnabled() && cl.bsp && cl.bsp->relight &&
            cl.bsp->relight->atmosphere.present && cl.bsp->models && cl.bsp->nummodels > 0) {
            const rlit_atmosphere_t *atm = &cl.bsp->relight->atmosphere;
            if (atm->water_fog.present || atm->slime_fog.present || atm->lava_fog.present) {
                const mleaf_t *leaf = BSP_PointLeaf(cl.bsp->models[0].headnode, cl.refdef.vieworg);
                int contents = leaf ? leaf->contents[0] : 0;
                const rlit_liquid_fog_t *lf = NULL;
                if ((contents & CONTENTS_LAVA) && atm->lava_fog.present)         lf = &atm->lava_fog;
                else if ((contents & CONTENTS_SLIME) && atm->slime_fog.present)  lf = &atm->slime_fog;
                else if ((contents & CONTENTS_WATER) && atm->water_fog.present)  lf = &atm->water_fog;
                if (lf && lf->density > 0.0f) {
                    VectorCopy(lf->color, cl.refdef.fog.color);
                    cl.refdef.fog.density = lf->density;
                    cl.refdef.fog.sky_factor = 1.0f;
                }
            }
        }
    } else {
        if (cl.fov_x > 0.0f &&
            (cl.refdef.x != scr.vrect.x ||
             cl.refdef.y != scr.vrect.y ||
             cl.refdef.width != scr.vrect.width ||
             cl.refdef.height != scr.vrect.height)) {
            cl.refdef.x = scr.vrect.x;
            cl.refdef.y = scr.vrect.y;
            cl.refdef.width = scr.vrect.width;
            cl.refdef.height = scr.vrect.height;
            V_SetViewportFov();
        }
    }

    cl.refdef.view_count = 1;
    cl.refdef.dof_rect_enabled = false;
    memset(&cl.refdef.dof_rect, 0, sizeof(cl.refdef.dof_rect));
    cl.refdef.dof_strength = Q_clipf(dof_strength, 0.0f, 1.0f);

    if (cl_dlight_debug_requested)
        Cvar_SetInteger(cl_dlight_debug_requested, r_dlight_requested, FROM_CODE);
    if (cl_dlight_debug_selected)
        Cvar_SetInteger(cl_dlight_debug_selected, r_numdlights, FROM_CODE);
    if (cl_dlight_debug_cap)
        Cvar_SetInteger(cl_dlight_debug_cap, MAX_DLIGHTS, FROM_CODE);
    if (cl_dlight_debug_dropped)
        Cvar_SetInteger(cl_dlight_debug_dropped, r_dlight_dropped, FROM_CODE);
    if (cl_dlight_debug_shadow_requested)
        Cvar_SetInteger(cl_dlight_debug_shadow_requested, r_dlight_shadow_requested, FROM_CODE);
    if (cl_dlight_debug_shadow_strict_requested)
        Cvar_SetInteger(cl_dlight_debug_shadow_strict_requested, r_dlight_shadow_strict_requested, FROM_CODE);

    if (cl_gunfov && cl_gunfov->value > 0.0f) {
        float gun_base = Cvar_ClampValue(cl_gunfov, 30.0f, 160.0f);
        float gun_fov_x = cl.refdef.fov_x, gun_fov_y = cl.refdef.fov_y;
        float vw = cl.refdef.width > 0 ? (float)cl.refdef.width : ASPECT_REF_WIDTH;
        float vh = cl.refdef.height > 0 ? (float)cl.refdef.height : ASPECT_REF_HEIGHT;
        Aspect_CalcViewportFov(gun_base, vw, vh, cl_adjustfov->integer,
                               &gun_fov_x, &gun_fov_y);
        R_EnhancedFX_SetViewModelFov(gun_fov_x, gun_fov_y);
    } else {
        R_EnhancedFX_SetViewModelFov(cl.refdef.fov_x, cl.refdef.fov_y);
    }
    CL_EnhancedFX_Tick(cl.time, sv_paused->integer != 0);

    Vector4Clear(cl.refdef.blendo_bloom);
    if (r_blendo_bloom && r_blendo_bloom->integer)
        R_BlendoBloomParams(cl.refdef.blendo_bloom, Com_GameIsGravityBone(),
                            cl.refdef.width, cl.refdef.height,
                            cl.frame.ps.stats[KMQ2_STAT_BLOOMINTENSITY],
                            cl.frame.ps.stats[KMQ2_STAT_BLOOMALPHA]);

    {
        const bool spectating = (cl.frame.ps.stats[STAT_SPECTATOR] != 0) ||
                                (cl.frame.ps.pmove.pm_type == PM_SPECTATOR);
        const bool live_mp_player = (cls.state == ca_active && !cls.demo.playback &&
                                     cl.maxclients > 1 && !spectating);
        R_DrawFlat_SetPolicyAllowed(
            CompPolicy_ClientAllows(COMP_ALLOW_DRAWFLAT, live_mp_player));
    }

    R_RenderFrame(&cl.refdef);
    MumbleLink_Update(cl.refdef.vieworg, cl.v_forward, cl.v_up,
                      info_name ? info_name->string : "player",
                      cls.servername[0] ? cls.servername : cl.mapname);
#if USE_DEBUG
    if (cl_stats->integer)
        Com_Printf("ent:%i  lt:%i  part:%i\n", r_numentities, r_numdlights, r_numparticles);
#endif

    V_SetLightLevel();
}


/*
=============
V_Viewpos_f
=============
*/
static void V_Viewpos_f(void)
{
    Com_Printf("%s : %.f\n", vtos(cl.refdef.vieworg), cl.refdef.viewangles[YAW]);
}

static void V_Fog_f(void)
{
    int argc = Cmd_Argc();
    if (argc < 2) {
        cl_fog_params_t cur;
        V_EvalFogAtTime(cl.time, &cur);
        Com_Printf("fog: rgb=(%.3f %.3f %.3f) density=%.4f sky_factor=%.3f\n",
                   cur.linear.color[0], cur.linear.color[1], cur.linear.color[2],
                   cur.linear.density, cur.linear.sky_factor);
        Com_Printf("heightfog: density=%.4f falloff=%.4f start=(%.3f %.3f %.3f @ %.1f) end=(%.3f %.3f %.3f @ %.1f)\n",
                   cur.height.density, cur.height.falloff,
                   cur.height.start.color[0], cur.height.start.color[1], cur.height.start.color[2], cur.height.start.dist,
                   cur.height.end.color[0], cur.height.end.color[1], cur.height.end.color[2], cur.height.end.dist);
        Com_Printf("Usage: fog <r> <g> <b> <density> [sky_factor] [time_ms]  |  fog 0\n");
        return;
    }

    cl_fog_params_t p;
    memset(&p, 0, sizeof(p));
    if (argc == 2) {
        p.linear.density = max((float)atof(Cmd_Argv(1)), 0.0f);
        p.linear.sky_factor = 0.0f;
        V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, 0, 0, 0, &p, 0);
        return;
    }

    R_Fog_NormalizeRgb((float)atof(Cmd_Argv(1)), (float)atof(Cmd_Argv(2)),
                       (float)atof(Cmd_Argv(3)), p.linear.color);
    p.linear.density = max((float)atof(Cmd_Argv(4)), 0.0f);
    p.linear.sky_factor = (argc >= 6) ? Q_clipf((float)atof(Cmd_Argv(5)), 0.0f, 1.0f) : 0.0f;
    int time = (argc >= 7) ? max(atoi(Cmd_Argv(6)), 0) : 0;

    V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, BIT(0) | BIT(1) | BIT(2), 0, 0, &p, time);
}

static void V_HeightFog_f(void)
{
    int argc = Cmd_Argc();
    if (argc < 2) {
        cl_fog_params_t cur;
        V_EvalFogAtTime(cl.time, &cur);
        Com_Printf("heightfog: density=%.4f falloff=%.4f start=(%.3f %.3f %.3f @ %.1f) end=(%.3f %.3f %.3f @ %.1f)\n",
                   cur.height.density, cur.height.falloff,
                   cur.height.start.color[0], cur.height.start.color[1], cur.height.start.color[2], cur.height.start.dist,
                   cur.height.end.color[0], cur.height.end.color[1], cur.height.end.color[2], cur.height.end.dist);
        Com_Printf("Usage: heightfog <density> <falloff> <sr> <sg> <sb> <sdist> <er> <eg> <eb> <edist> [time_ms]  |  heightfog 0\n");
        return;
    }

    cl_fog_params_t p;
    memset(&p, 0, sizeof(p));
    float d = max((float)atof(Cmd_Argv(1)), 0.0f);
    if (argc == 2 && d <= 0.0f) {
        V_FogParamsChanged(Q2P_HEIGHTFOG_DENSITY | Q2P_HEIGHTFOG_FALLOFF, 0, 0, 0, &p, 0);
        return;
    }
    if (argc < 11) {
        Com_Printf("Usage: heightfog <density> <falloff> <sr> <sg> <sb> <sdist> <er> <eg> <eb> <edist> [time_ms]\n");
        return;
    }

    p.height.density = d;
    p.height.falloff = max((float)atof(Cmd_Argv(2)), 0.0f);
    R_Fog_NormalizeRgb((float)atof(Cmd_Argv(3)), (float)atof(Cmd_Argv(4)),
                       (float)atof(Cmd_Argv(5)), p.height.start.color);
    p.height.start.dist = (float)atof(Cmd_Argv(6));
    R_Fog_NormalizeRgb((float)atof(Cmd_Argv(7)), (float)atof(Cmd_Argv(8)),
                       (float)atof(Cmd_Argv(9)), p.height.end.color);
    p.height.end.dist = (float)atof(Cmd_Argv(10));
    int time = (argc >= 12) ? max(atoi(Cmd_Argv(11)), 0) : 0;

    V_FogParamsChanged(Q2P_HEIGHTFOG_DENSITY | Q2P_HEIGHTFOG_FALLOFF |
                       Q2P_HEIGHTFOG_START_DIST | Q2P_HEIGHTFOG_END_DIST,
                       0, BIT(0) | BIT(1) | BIT(2), BIT(0) | BIT(1) | BIT(2), &p, time);
}

static const cmdreg_t v_cmds[] = {
    { "gun_next", V_Gun_Next_f },
    { "gun_prev", V_Gun_Prev_f },
    { "gun_model", V_Gun_Model_f },
    { "viewpos", V_Viewpos_f },
    { "fog", V_Fog_f },
    { "heightfog", V_HeightFog_f },
    { NULL }
};

static void cl_add_blend_changed(cvar_t *self)
{
    CL_UpdateBlendSetting();
}

/*
=============
V_Init
=============
*/
void V_Init(void)
{
    Cmd_Register(v_cmds);

#if USE_DEBUG
    cl_testblend = Cvar_Get("cl_testblend", "0", 0);
    cl_testparticles = Cvar_Get("cl_testparticles", "0", 0);
    cl_testentities = Cvar_Get("cl_testentities", "0", 0);
    cl_testlights = Cvar_Get("cl_testlights", "0", CVAR_CHEAT);

    cl_stats = Cvar_Get("cl_stats", "0", 0);
#endif

    cl_add_lights = Cvar_Get("cl_lights", "1", 0);
    if (Com_GameIsBlendo())
        r_blendo_bloom = Cvar_Get("r_blendo_bloom", "1", CVAR_ARCHIVE);
    cl_add_particles = Cvar_Get("cl_particles", "1", 0);
    cl_add_entities = Cvar_Get("cl_entities", "1", 0);
    cl_add_blend = Cvar_Get("cl_blend", "1", 0);
    cl_add_blend->changed = cl_add_blend_changed;

    cl_dlight_shadowlight_priority = Cvar_Get("cl_dlight_shadowlight_priority", "1.5", CVAR_ARCHIVE);
    cl_dlight_shadowlight_strict_pvs_priority = Cvar_Get("cl_dlight_shadowlight_strict_pvs_priority", "1.25", CVAR_ARCHIVE);
    cl_dlight_sticky_ms = Cvar_Get("cl_dlight_sticky_ms", "350", CVAR_ARCHIVE);
    cl_dlight_sticky_boost = Cvar_Get("cl_dlight_sticky_boost", "1.25", CVAR_ARCHIVE);
    cl_dlight_debug_requested = Cvar_Get("cl_dlight_debug_requested", "0", CVAR_NOARCHIVE);
    cl_dlight_debug_selected = Cvar_Get("cl_dlight_debug_selected", "0", CVAR_NOARCHIVE);
    cl_dlight_debug_cap = Cvar_Get("cl_dlight_debug_cap", "0", CVAR_NOARCHIVE);
    cl_dlight_debug_dropped = Cvar_Get("cl_dlight_debug_dropped", "0", CVAR_NOARCHIVE);
    cl_dlight_debug_shadow_requested = Cvar_Get("cl_dlight_debug_shadow_requested", "0", CVAR_NOARCHIVE);
    cl_dlight_debug_shadow_strict_requested = Cvar_Get("cl_dlight_debug_shadow_strict_requested", "0", CVAR_NOARCHIVE);

    cl_adjustfov = Cvar_Get("cl_adjustfov", "1", CVAR_ARCHIVE);

    /* REND-08: Competitive & accessibility player highlights + view shake scale */
    Cvar_Get("cl_viewShake", "1", CVAR_ARCHIVE);
    R_PlayerVis_RegisterCvars();

    /* Multiplayer & readability colored pickups, simple item icons, and held weapons (q1/q1re/q2/q2re) */
    r_pickup_style = Cvar_Get("r_pickup_style", "0", CVAR_ARCHIVE);
    r_vwep_shading = Cvar_Get("r_vwep_shading", "0", CVAR_ARCHIVE);
    r_pickup_shading_strength = Cvar_Get("r_pickup_shading_strength", "1.0", CVAR_ARCHIVE);
    r_vwep_shading_strength = Cvar_Get("r_vwep_shading_strength", "1.0", CVAR_ARCHIVE);
    r_pickup_icon_scale = Cvar_Get("r_pickup_icon_scale", "1.0", CVAR_ARCHIVE);
}

void V_Shutdown(void)
{
    Cmd_Deregister(v_cmds);
}
