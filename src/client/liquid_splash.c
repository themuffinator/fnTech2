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

/*
 * REND-22: Projectile, gib, and railgun liquid penetration splashes.
 *
 * Detects exact water/slime/lava surface crossings (including func_water
 * moving brushes and projectiles crossing into PVS-culled liquid leaves),
 * triggers Enhanced Effects splash crowns/droplets/steam/bubbles, injects
 * live impulses into liquids.c's 2D damped wave-equation ripple heightfield,
 * and plays rate-limited spatialized splash audio.
 */

#include "client/liquid_splash.h"
#include "client/enhanced_effects.h"
#include "renderer/enhanced_fx.h"
#include "renderer/liquids.h"
#include "renderer/presentation_fx.h"
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "client.h"
#include "client/sound/sound.h"
#include "common/cmodel.h"
#endif

#include <math.h>
#include <string.h>

static bool cl_contains_nocase(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !needle[0])
        return false;
    const size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i]) {
            char a = p[i];
            char b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b)
                break;
            i++;
        }
        if (i == nlen)
            return true;
    }
    return false;
}

int CL_LiquidSplash_KindFromContents(uint32_t contents)
{
    if (contents & CONTENTS_LAVA)
        return CL_LIQUID_LAVA;
    if (contents & CONTENTS_SLIME)
        return CL_LIQUID_SLIME;
    if (contents & CONTENTS_WATER)
        return CL_LIQUID_WATER;
    return CL_LIQUID_NONE;
}

bool CL_LiquidSplash_IsBrownWaterSurface(const char *surface_name)
{
    if (!surface_name || !surface_name[0])
        return false;
    return cl_contains_nocase(surface_name, "brwater") ||
           cl_contains_nocase(surface_name, "brown") ||
           cl_contains_nocase(surface_name, "sewer") ||
           cl_contains_nocase(surface_name, "murk") ||
           cl_contains_nocase(surface_name, "swamp") ||
           cl_contains_nocase(surface_name, "mud");
}

cl_projectile_splash_profile_t CL_LiquidSplash_ClassifyProjectile(uint64_t effects,
                                                                  uint32_t renderfx,
                                                                  const char *model_name)
{
    cl_projectile_splash_profile_t out;
    memset(&out, 0, sizeof(out));

    if ((effects & (EF_ROTATE | EF_FLAG1 | EF_FLAG2)) || (renderfx & RF_BEAM))
        return out;

    if ((effects & EF_BFG) && (effects & EF_ANIM_ALLFAST)) {
        out.active = true; out.hot_steam = true; out.heavy_sound = true;
        out.scale = 1.45f; out.ripple_strength = 1.65f; out.min_speed = 25.0f;
        return out;
    }
    if (effects & EF_ROCKET) {
        bool is_g = (effects & EF_GIB) != 0;
        out.active = true; out.hot_steam = true; out.heavy_sound = true;
        out.scale = is_g ? 1.05f : 1.18f;
        out.ripple_strength = is_g ? 1.25f : 1.40f;
        out.min_speed = 35.0f;
        return out;
    }
    if (effects & EF_GRENADE) {
        out.active = true; out.heavy_sound = true;
        out.scale = 0.96f; out.ripple_strength = 1.18f; out.min_speed = 48.0f;
        return out;
    }
    if (effects & EF_PLASMA) {
        out.active = true; out.hot_steam = true;
        out.scale = 0.88f; out.ripple_strength = 1.05f; out.min_speed = 30.0f;
        return out;
    }
    if (effects & EF_IONRIPPER) {
        out.active = true; out.hot_steam = true;
        out.scale = 0.78f; out.ripple_strength = 0.95f; out.min_speed = 30.0f;
        return out;
    }
    if (effects & (EF_BLASTER | EF_HYPERBLASTER | EF_BLUEHYPERBLASTER)) {
        bool is_b = (effects & EF_BLASTER) != 0;
        out.active = true; out.hot_steam = true;
        out.scale = is_b ? 0.72f : 0.64f;
        out.ripple_strength = is_b ? 0.88f : 0.78f;
        out.min_speed = 35.0f;
        return out;
    }
    if ((effects & EF_TRACKER) && !(effects & EF_TRACKERTRAIL)) {
        out.active = true;
        out.scale = 0.90f; out.ripple_strength = 1.05f; out.min_speed = 30.0f;
        return out;
    }
    if (effects & EF_TRAP) {
        out.active = true; out.heavy_sound = true;
        out.scale = 0.86f; out.ripple_strength = 1.05f; out.min_speed = 55.0f;
        return out;
    }
    if (effects & (EF_GIB | EF_GREENGIB)) {
        out.active = true; out.is_gib = true;
        out.scale = 0.74f; out.ripple_strength = 0.92f; out.min_speed = 90.0f;
        return out;
    }
    if (!model_name || !model_name[0] || model_name[0] == '*')
        return out;

    /* Fast prefix check eliminates ~27 substring scans on non-projectile player/monster/prop models */
    const bool is_progs = (model_name[0] == 'p' || model_name[0] == 'P') &&
                          cl_contains_nocase(model_name, "progs/");
    const bool is_models = !is_progs &&
                           (model_name[0] == 'm' || model_name[0] == 'M') &&
                           cl_contains_nocase(model_name, "models/");
    if (is_models && cl_contains_nocase(model_name, "models/paint/ball")) {
        out.active = true;
        out.scale = 0.42f; out.ripple_strength = 0.48f; out.min_speed = 45.0f;
        return out;
    }
    bool matched = false;
    if (is_progs) {
        matched = cl_contains_nocase(model_name, "progs/spike") ||
                  cl_contains_nocase(model_name, "progs/s_spike") ||
                  cl_contains_nocase(model_name, "progs/missile") ||
                  cl_contains_nocase(model_name, "progs/grenade") ||
                  cl_contains_nocase(model_name, "progs/w_spike") ||
                  cl_contains_nocase(model_name, "progs/k_spike") ||
                  cl_contains_nocase(model_name, "progs/v_spike") ||
                  cl_contains_nocase(model_name, "progs/lavaball") ||
                  cl_contains_nocase(model_name, "progs/laser") ||
                  cl_contains_nocase(model_name, "progs/gib") ||
                  cl_contains_nocase(model_name, "progs/h_");
    } else if (is_models) {
        matched = cl_contains_nocase(model_name, "models/proj/") ||
                  cl_contains_nocase(model_name, "models/projectiles/") ||
                  cl_contains_nocase(model_name, "models/we_") ||
                  cl_contains_nocase(model_name, "models/fireball") ||
                  cl_contains_nocase(model_name, "models/iceshot") ||
                  cl_contains_nocase(model_name, "models/icestaff") ||
                  cl_contains_nocase(model_name, "models/magicmis") ||
                  cl_contains_nocase(model_name, "models/boneshrd") ||
                  cl_contains_nocase(model_name, "models/acid") ||
                  cl_contains_nocase(model_name, "models/arrow") ||
                  cl_contains_nocase(model_name, "models/axe") ||
                  cl_contains_nocase(model_name, "models/meteor") ||
                  cl_contains_nocase(model_name, "models/raven") ||
                  cl_contains_nocase(model_name, "models/bolt") ||
                  cl_contains_nocase(model_name, "flechette");
    } else {
        matched = cl_contains_nocase(model_name, "flechette");
    }
    if (matched) {
        out.active = true;
        out.hot_steam = cl_contains_nocase(model_name, "missile") ||
                        cl_contains_nocase(model_name, "fireball") ||
                        cl_contains_nocase(model_name, "lavaball") ||
                        cl_contains_nocase(model_name, "meteor") ||
                        cl_contains_nocase(model_name, "laser");
        out.is_gib = is_progs && (cl_contains_nocase(model_name, "progs/gib") ||
                                  cl_contains_nocase(model_name, "progs/h_"));
        out.scale = out.hot_steam ? 0.88f : 0.65f;
        out.ripple_strength = out.hot_steam ? 1.05f : 0.78f;
        out.min_speed = out.is_gib ? 85.0f : 35.0f;
        return out;
    }
    return out;
}

void CL_SplashSoundGate_Reset(cl_splash_sound_gate_t *gate)
{
    if (!gate)
        return;
    memset(gate, 0, sizeof(*gate));
    for (uint32_t i = 0; i < CL_SPLASH_SOUND_GATE_CAP; i++)
        gate->entries[i].time = -10.0f;
    gate->last_global_time = -10.0f;
}

bool CL_SplashSoundGate_TryConsume(cl_splash_sound_gate_t *gate,
                                   const float pos[3], float now,
                                   float min_global_dt, float min_local_dt,
                                   float local_radius)
{
    if (!gate || !pos || !isfinite(now))
        return false;
    if (now + 0.05f < gate->last_global_time)
        CL_SplashSoundGate_Reset(gate);
    if (gate->last_global_time >= 0.0f && (now - gate->last_global_time) < min_global_dt)
        return false;
    const float r2 = local_radius * local_radius;
    for (uint32_t i = 0; i < CL_SPLASH_SOUND_GATE_CAP; i++) {
        const cl_splash_sound_entry_t *e = &gate->entries[i];
        if (e->time >= 0.0f && now >= e->time && (now - e->time) < min_local_dt) {
            float dx = pos[0] - e->pos[0];
            float dy = pos[1] - e->pos[1];
            float dz = pos[2] - e->pos[2];
            if (dx * dx + dy * dy + dz * dz < r2)
                return false;
        }
    }
    cl_splash_sound_entry_t *dst = &gate->entries[gate->cursor % CL_SPLASH_SOUND_GATE_CAP];
    gate->cursor++;
    VectorCopy(pos, dst->pos);
    dst->time = now;
    gate->last_global_time = now;
    return true;
}

#ifndef FNTECH2_JOBS_TEST_ONLY

#define CL_LIQUID_TRACK_SLOTS 256u
#define CL_LIQUID_CLASS_CACHE 64u

typedef struct {
    bool                           active;
    int                            entnum;
    int                            last_frame_id;
    int                            last_liquid;
    vec3_t                         last_origin;
    vec3_t                         last_vel;
    float                          last_time;
    cl_projectile_splash_profile_t profile;
} cl_liquid_track_t;

typedef struct {
    bool                           valid;
    const char                    *model_ptr;
    uint64_t                       ef_bits;
    uint32_t                       rf_bits;
    cl_projectile_splash_profile_t prof;
} cl_liquid_class_cache_t;

static cl_liquid_track_t       cl_liquid_tracks[CL_LIQUID_TRACK_SLOTS];
static uint16_t                cl_liquid_active_idx[CL_LIQUID_TRACK_SLOTS];
static uint32_t                cl_liquid_active_count;
static cl_liquid_class_cache_t cl_liquid_class_cache[CL_LIQUID_CLASS_CACHE];
static cl_splash_sound_gate_t  cl_splash_sound_gate;
static bool                    cl_splash_inited;
static qhandle_t               cl_sfx_splash_light;
static qhandle_t               cl_sfx_splash_heavy;
static qhandle_t               cl_sfx_splash_lava;
static bool                    cl_splash_sfx_loaded;

void CL_LiquidSplash_InvalidateSounds(void)
{
    cl_sfx_splash_light = 0;
    cl_sfx_splash_heavy = 0;
    cl_sfx_splash_lava = 0;
    cl_splash_sfx_loaded = false;
}

static void cl_splash_ensure_sfx(void)
{
    if (cl_splash_sfx_loaded)
        return;
    cl_splash_sfx_loaded = true;
    if (Com_GameIsHexen2Family()) {
        cl_sfx_splash_light = S_RegisterSound("misc/hith2o.wav");
        cl_sfx_splash_heavy = S_RegisterSound("player/inh2o.wav");
        cl_sfx_splash_lava = S_RegisterSound("player/inlava.wav");
    } else if (Com_GameUsesQ1Runtime()) {
        cl_sfx_splash_light = S_RegisterSound("misc/h2ohit1.wav");
        cl_sfx_splash_heavy = S_RegisterSound("player/inh2o.wav");
        cl_sfx_splash_lava = S_RegisterSound("player/inlava.wav");
    } else if (Com_GameIsPaintball2() || Com_GameIsAnachronox() || Com_GameIsSoF() ||
               Com_GameIsDaikatana() || Com_GameIsHeretic2() || Com_GameIsKingpin() ||
               Com_GameIsSiN()) {
        cl_sfx_splash_light = 0;
        cl_sfx_splash_heavy = 0;
        cl_sfx_splash_lava = 0;
    } else {
        cl_sfx_splash_light = S_RegisterSound("world/water2.wav");
        cl_sfx_splash_heavy = S_RegisterSound("player/watr_in.wav");
        cl_sfx_splash_lava = S_RegisterSound("player/lava_in.wav");
    }
}

static bool cl_liquid_splash_active(void)
{
    return R_EnhancedFX_IsEnabled() || R_Liquids_WantsInteractiveRipples();
}

static void cl_emit_crossing_splash(const vec3_t pos, const vec3_t normal,
                                    const vec3_t dir, int liquid_kind,
                                    bool brown, float scale, float ripple_str,
                                    bool hot_steam, bool heavy_sound,
                                    bool exiting, float now_sec)
{
    if (R_Liquids_WantsInteractiveRipples()) {
        R_LiquidRipples_Add(pos, 18.0f + 14.0f * scale, ripple_str, now_sec);
    }
    if (R_EnhancedFX_IsEnabled()) {
        CL_EnhancedFX_SpawnLiquidSplash(pos, normal, dir, liquid_kind, brown,
                                        scale, hot_steam, exiting);
    }
    if (CL_SplashSoundGate_TryConsume(&cl_splash_sound_gate, pos, now_sec,
                                      heavy_sound ? 0.045f : 0.065f,
                                      heavy_sound ? 0.14f : 0.22f,
                                      heavy_sound ? 44.0f : 64.0f)) {
        cl_splash_ensure_sfx();
        qhandle_t sfx = (liquid_kind == CL_LIQUID_LAVA)
            ? cl_sfx_splash_lava
            : (heavy_sound ? cl_sfx_splash_heavy : cl_sfx_splash_light);
        if (sfx) {
            float vol = Q_clipf(0.32f + 0.24f * scale, 0.20f, 0.72f);
            S_StartSound(pos, 0, CHAN_AUTO, sfx, vol, ATTN_NORM, 0.0f);
        }
    }
}

static uint32_t (*cl_liquid_point_contents_hook)(const float pos[3]) = NULL;

void CL_LiquidSplash_SetPointContentsHook(uint32_t (*fn)(const float pos[3]))
{
    cl_liquid_point_contents_hook = fn;
}

static uint32_t cl_liquid_query_contents(const vec3_t pos)
{
    if (cl_liquid_point_contents_hook)
        return cl_liquid_point_contents_hook(pos);
    return (uint32_t)CL_PointContents(pos);
}

static bool cl_find_liquid_crossing(const vec3_t a, const vec3_t b,
                                    int want_liquid, bool exiting, vec3_t out_pos,
                                    vec3_t out_normal, bool *out_brown)
{
    /* Trace against liquid brushes first for exact surface plane & texture name (Q2/Q2RE).
     * When exiting liquid (a inside, b outside), trace backwards (b -> a) to avoid startsolid. */
    if (!cl_liquid_point_contents_hook && cl.bsp && cl.bsp->nodes) {
        trace_t tr;
        const float *t_start = exiting ? b : a;
        const float *t_end = exiting ? a : b;
        CM_BoxTrace(&tr, t_start, t_end, vec3_origin, vec3_origin, cl.bsp->nodes,
                    MASK_WATER, cl.csr.extended);
        if (tr.fraction < 1.0f && !tr.startsolid) {
            VectorCopy(tr.endpos, out_pos);
            if (VectorLength(tr.plane.normal) > 0.1f) {
                VectorCopy(tr.plane.normal, out_normal);
            } else {
                VectorSet(out_normal, 0.0f, 0.0f, 1.0f);
            }
            if (out_brown) {
                *out_brown = (tr.surface && CL_LiquidSplash_IsBrownWaterSurface(tr.surface->name));
            }
            return true;
        }
    }

    /* Binary refinement fallback (handles exiting liquid, func_water, and Q1/Hexen II hulls) */
    vec3_t lo, hi, mid;
    VectorCopy(a, lo);
    VectorCopy(b, hi);
    int lo_liq = CL_LiquidSplash_KindFromContents(cl_liquid_query_contents(lo));
    for (int iter = 0; iter < 6; iter++) {
        VectorAvg(lo, hi, mid);
        int mid_liq = CL_LiquidSplash_KindFromContents(cl_liquid_query_contents(mid));
        if (mid_liq == lo_liq) {
            VectorCopy(mid, lo);
        } else {
            VectorCopy(mid, hi);
        }
    }
    (void)want_liquid;
    VectorAvg(lo, hi, out_pos);
    VectorSet(out_normal, 0.0f, 0.0f, 1.0f);
    if (out_brown)
        *out_brown = false;
    return true;
}

void CL_LiquidSplash_Reset(void)
{
    memset(cl_liquid_tracks, 0, sizeof(cl_liquid_tracks));
    memset(cl_liquid_class_cache, 0, sizeof(cl_liquid_class_cache));
    cl_liquid_active_count = 0;
    CL_SplashSoundGate_Reset(&cl_splash_sound_gate);
    cl_splash_inited = true;
    cl_splash_sfx_loaded = false;
}

static cl_projectile_splash_profile_t cl_classify_cached(uint64_t effects, uint32_t renderfx,
                                                         const char *model_name)
{
    static const uint64_t k_ef_mask = EF_ROTATE | EF_FLAG1 | EF_FLAG2 | EF_BFG | EF_ANIM_ALLFAST |
                                      EF_ROCKET | EF_GIB | EF_GREENGIB | EF_GRENADE | EF_PLASMA |
                                      EF_IONRIPPER | EF_BLASTER | EF_HYPERBLASTER | EF_BLUEHYPERBLASTER |
                                      EF_TRACKER | EF_TRACKERTRAIL | EF_TRAP;
    const uint64_t ef_bits = effects & k_ef_mask;
    const uint32_t rf_bits = renderfx & RF_BEAM;
    uintptr_t mp = (uintptr_t)model_name;
    uint32_t h = (uint32_t)((mp >> 4) ^ (mp >> 11) ^ (uint32_t)ef_bits ^ ((uint32_t)(ef_bits >> 32) * 31u) ^ rf_bits);
    cl_liquid_class_cache_t *ce = &cl_liquid_class_cache[h & (CL_LIQUID_CLASS_CACHE - 1u)];
    if (ce->valid && ce->model_ptr == model_name && ce->ef_bits == ef_bits && ce->rf_bits == rf_bits)
        return ce->prof;
    cl_projectile_splash_profile_t p = CL_LiquidSplash_ClassifyProjectile(effects, renderfx, model_name);
    ce->valid = true;
    ce->model_ptr = model_name;
    ce->ef_bits = ef_bits;
    ce->rf_bits = rf_bits;
    ce->prof = p;
    return p;
}

void CL_LiquidSplash_TrackEntity(int entnum, uint64_t effects, uint32_t renderfx,
                                 const char *model_name, const vec3_t cur_origin,
                                 int frame_id, float now_sec)
{
    if (!cl_liquid_splash_active() || !cur_origin || entnum <= 0)
        return;
    if (!cl_splash_inited)
        CL_LiquidSplash_Reset();

    cl_projectile_splash_profile_t prof = cl_classify_cached(effects, renderfx, model_name);
    if (!prof.active)
        return;

    /* Open-addressed hash probe keyed on entnum (O(1) steady-state) */
    const uint32_t base = (uint32_t)entnum & (CL_LIQUID_TRACK_SLOTS - 1u);
    int slot_idx = -1;
    int free_idx = -1;
    for (uint32_t probe = 0; probe < 16u; probe++) {
        uint32_t idx = (base + probe) & (CL_LIQUID_TRACK_SLOTS - 1u);
        if (cl_liquid_tracks[idx].active && cl_liquid_tracks[idx].entnum == entnum) {
            slot_idx = (int)idx;
            break;
        }
        if (free_idx < 0 && !cl_liquid_tracks[idx].active)
            free_idx = (int)idx;
    }

    const int cur_liq = CL_LiquidSplash_KindFromContents(cl_liquid_query_contents(cur_origin));

    if (slot_idx < 0) {
        uint32_t dst_idx = (free_idx >= 0) ? (uint32_t)free_idx : base;
        cl_liquid_track_t *slot = &cl_liquid_tracks[dst_idx];
        const bool was_active = slot->active;
        memset(slot, 0, sizeof(*slot));
        slot->active = true;
        slot->entnum = entnum;
        slot->last_frame_id = frame_id;
        slot->last_liquid = cur_liq;
        VectorCopy(cur_origin, slot->last_origin);
        slot->last_time = now_sec;
        slot->profile = prof;
        if (!was_active && cl_liquid_active_count < CL_LIQUID_TRACK_SLOTS)
            cl_liquid_active_idx[cl_liquid_active_count++] = (uint16_t)dst_idx;
        return;
    }

    cl_liquid_track_t *slot = &cl_liquid_tracks[slot_idx];

    vec3_t delta;
    VectorSubtract(cur_origin, slot->last_origin, delta);
    float dist = VectorLength(delta);
    float dt = now_sec - slot->last_time;
    if (dt < 0.0f || dt > 0.5f || dist > 1024.0f) {
        /* Discontinuous reuse or teleport: re-anchor cleanly */
        slot->last_liquid = cur_liq;
        VectorCopy(cur_origin, slot->last_origin);
        VectorClear(slot->last_vel);
        slot->last_time = now_sec;
        slot->last_frame_id = frame_id;
        slot->profile = prof;
        return;
    }

    float speed;
    if (dt > 0.0005f) {
        VectorScale(delta, 1.0f / dt, slot->last_vel);
        speed = dist / dt;
    } else {
        /* Sub-millisecond frame (>1000 FPS): keep prior velocity magnitude so crossings aren't dropped */
        speed = VectorLength(slot->last_vel);
    }

    if (cur_liq != slot->last_liquid && speed >= prof.min_speed && dist > 1.0f) {
        const bool exiting = (cur_liq == CL_LIQUID_NONE);
        const int liq_kind = exiting ? slot->last_liquid : cur_liq;
        vec3_t cross_pos, cross_n, dir;
        bool brown = false;
        VectorScale(delta, 1.0f / dist, dir);
        if (cl_find_liquid_crossing(slot->last_origin, cur_origin, liq_kind, exiting,
                                    cross_pos, cross_n, &brown)) {
            cl_emit_crossing_splash(cross_pos, cross_n, dir, liq_kind, brown,
                                    prof.scale * (exiting ? 0.78f : 1.0f),
                                    prof.ripple_strength, prof.hot_steam && !exiting,
                                    prof.heavy_sound && !exiting, exiting, now_sec);
        }
    }

    slot->last_liquid = cur_liq;
    VectorCopy(cur_origin, slot->last_origin);
    slot->last_time = now_sec;
    slot->last_frame_id = frame_id;
    slot->profile = prof;
}

void CL_LiquidSplash_FinishFrame(int frame_id, float now_sec)
{
    if (!cl_splash_inited || cl_liquid_active_count == 0 || !cl_liquid_splash_active())
        return;
    uint32_t kept = 0;
    for (uint32_t k = 0; k < cl_liquid_active_count; k++) {
        uint16_t idx = cl_liquid_active_idx[k];
        cl_liquid_track_t *s = &cl_liquid_tracks[idx];
        if (!s->active)
            continue;
        if (s->last_frame_id == frame_id) {
            cl_liquid_active_idx[kept++] = idx;
            continue;
        }
        /* Sweeps airborne projectiles that disappeared into a PVS-culled liquid leaf */
        if (s->last_liquid == CL_LIQUID_NONE && !cl_liquid_point_contents_hook && cl.bsp && cl.bsp->nodes) {
            float spd = VectorLength(s->last_vel);
            if (spd >= s->profile.min_speed) {
                vec3_t ext;
                VectorMA(s->last_origin, 0.12f, s->last_vel, ext);
                trace_t tr_solid, tr_liq;
                CM_BoxTrace(&tr_solid, s->last_origin, ext, vec3_origin, vec3_origin,
                            cl.bsp->nodes, MASK_SOLID, cl.csr.extended);
                CM_BoxTrace(&tr_liq, s->last_origin, ext, vec3_origin, vec3_origin,
                            cl.bsp->nodes, MASK_WATER, cl.csr.extended);
                if (tr_liq.fraction < 1.0f && !tr_liq.startsolid &&
                    tr_liq.fraction <= tr_solid.fraction) {
                    int lk = CL_LiquidSplash_KindFromContents((uint32_t)tr_liq.contents);
                    if (lk != CL_LIQUID_NONE) {
                        vec3_t dir;
                        VectorScale(s->last_vel, 1.0f / spd, dir);
                        bool brown = tr_liq.surface &&
                                     CL_LiquidSplash_IsBrownWaterSurface(tr_liq.surface->name);
                        cl_emit_crossing_splash(tr_liq.endpos, tr_liq.plane.normal, dir,
                                                lk, brown, s->profile.scale,
                                                s->profile.ripple_strength,
                                                s->profile.hot_steam,
                                                s->profile.heavy_sound, false, now_sec);
                    }
                }
            }
        }
        s->active = false;
    }
    cl_liquid_active_count = kept;
}

void CL_LiquidSplash_RailSegment(const vec3_t start, const vec3_t end, float now_sec)
{
    if (!start || !end || !cl_liquid_splash_active())
        return;
    if (!cl_liquid_point_contents_hook && (!cl.bsp || !cl.bsp->nodes))
        return;
    if (!cl_splash_inited)
        CL_LiquidSplash_Reset();

    vec3_t delta, dir;
    VectorSubtract(end, start, delta);
    float total_len = VectorLength(delta);
    if (total_len < 4.0f)
        return;
    VectorScale(delta, 1.0f / total_len, dir);

    if (cl_liquid_point_contents_hook) {
        /* Step-sample along segment for Q1/Hexen II hulls (every 24u, up to 3 crossings) */
        int prev_liq = CL_LiquidSplash_KindFromContents(cl_liquid_query_contents(start));
        vec3_t prev_p;
        VectorCopy(start, prev_p);
        int crossings = 0;
        for (float d = 24.0f; crossings < 3; ) {
            const float sample_d = (d < total_len) ? d : total_len;
            vec3_t cur_p;
            VectorMA(start, sample_d, dir, cur_p);
            int cur_liq = CL_LiquidSplash_KindFromContents(cl_liquid_query_contents(cur_p));
            if (cur_liq != prev_liq) {
                const bool exiting = (cur_liq == CL_LIQUID_NONE);
                const int lk = exiting ? prev_liq : cur_liq;
                vec3_t cp, cn;
                bool brown = false;
                if (cl_find_liquid_crossing(prev_p, cur_p, lk, exiting, cp, cn, &brown)) {
                    cl_emit_crossing_splash(cp, cn, dir, lk, brown,
                                            exiting ? 0.80f : 1.05f, 1.15f,
                                            !exiting, !exiting, exiting, now_sec);
                }
                crossings++;
            }
            VectorCopy(cur_p, prev_p);
            prev_liq = cur_liq;
            if (sample_d >= total_len)
                break;
            d += 24.0f;
        }
        return;
    }

    /* Walk along the railgun segment up to 3 liquid entries/exits */
    vec3_t cur;
    VectorCopy(start, cur);
    int cur_liq = CL_LiquidSplash_KindFromContents(cl_liquid_query_contents(cur));
    int crossings = 0;

    for (float d = 0.0f; d < total_len && crossings < 3; ) {
        if (cur_liq == CL_LIQUID_NONE) {
            trace_t tr;
            CM_BoxTrace(&tr, cur, end, vec3_origin, vec3_origin, cl.bsp->nodes, MASK_WATER, cl.csr.extended);
            if (tr.fraction >= 1.0f || tr.startsolid)
                break;
            int lk = CL_LiquidSplash_KindFromContents((uint32_t)tr.contents);
            if (lk != CL_LIQUID_NONE) {
                bool brown = tr.surface && CL_LiquidSplash_IsBrownWaterSurface(tr.surface->name);
                cl_emit_crossing_splash(tr.endpos, tr.plane.normal, dir, lk, brown,
                                        1.30f, 1.45f, true, true, false, now_sec);
                crossings++;
            }
            float step = max(tr.fraction * (total_len - d) + 4.0f, 8.0f);
            d += step;
            VectorMA(start, min(d, total_len), dir, cur);
            cur_liq = CL_LiquidSplash_KindFromContents((uint32_t)CL_PointContents(cur));
        } else {
            /* Advance through liquid in 24-unit steps to detect exit */
            float next_d = min(d + 24.0f, total_len);
            vec3_t nxt;
            VectorMA(start, next_d, dir, nxt);
            int next_liq = CL_LiquidSplash_KindFromContents((uint32_t)CL_PointContents(nxt));
            if (next_liq == CL_LIQUID_NONE) {
                vec3_t cpos, cn;
                bool brown = false;
                if (cl_find_liquid_crossing(cur, nxt, cur_liq, true, cpos, cn, &brown)) {
                    cl_emit_crossing_splash(cpos, cn, dir, cur_liq, brown,
                                            1.05f, 1.25f, false, false, true, now_sec);
                    crossings++;
                }
            }
            d = next_d;
            VectorCopy(nxt, cur);
            cur_liq = next_liq;
        }
    }
}

void CL_LiquidSplash_PlayHitscanSound(const vec3_t pos, int splash_subtype,
                                      int particle_count, float now_sec)
{
    if (!pos || !cl_liquid_splash_active())
        return;
    if (!cl_splash_inited)
        CL_LiquidSplash_Reset();

    int lk = CL_LIQUID_WATER;
    if (splash_subtype == SPLASH_SLIME)
        lk = CL_LIQUID_SLIME;
    else if (splash_subtype == SPLASH_LAVA)
        lk = CL_LIQUID_LAVA;
    else if (splash_subtype != SPLASH_BLUE_WATER && splash_subtype != SPLASH_BROWN_WATER)
        return;

    if (R_Liquids_WantsInteractiveRipples()) {
        float str = Q_clipf(0.35f + (float)particle_count * 0.012f, 0.30f, 0.90f);
        R_LiquidRipples_Add(pos, 16.0f, str, now_sec);
    }

    if (CL_SplashSoundGate_TryConsume(&cl_splash_sound_gate, pos, now_sec,
                                      0.06f, 0.18f, 52.0f)) {
        cl_splash_ensure_sfx();
        qhandle_t sfx = (lk == CL_LIQUID_LAVA) ? cl_sfx_splash_lava : cl_sfx_splash_light;
        if (sfx) {
            S_StartSound(pos, 0, CHAN_AUTO, sfx, 0.34f, ATTN_NORM, 0.0f);
        }
    }
}

#endif /* !FNTECH2_JOBS_TEST_ONLY */
