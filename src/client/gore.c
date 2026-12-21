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
 * Dedicated Client Gore Simulation Sub-Engine.
 *
 * Designed for both maximum combat visceral fidelity and O(1) idle overhead:
 *   - Tracks active counts for arterial streams & ceiling drippers so steady
 *     frames execute zero loop iterations when no transient gore is airborne.
 *   - Samples baked room light ONCE per burst/gib detonation instead of once
 *     per spawned droplet.
 *   - Deduplicates soaked ceiling drippers spatially (16u) so dripping stains
 *     feed and grow real floor blood pools directly beneath them instead of
 *     cluttering the dripper table.
 *   - Differentiates light hits (TE_BLOOD), heavy arterial wounds
 *     (TE_MOREBLOOD / Q1_TE_BLOODSHOWER), explicit floor pools (KP_TE_BLOOD_POOL),
 *     and full gib detonations with budgeted 360-degree wall/floor spatter.
 */

#include "client/gore.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define GORE_MAX_STREAMS    48u
#define GORE_MAX_DRIPPERS   24u
#define GORE_MAX_GIB_LATCH  128u
#define GORE_MAX_GIB_BURSTS 32u

/* Mirror of FX_PRIO_* / FX_PHYS_* constants from enhanced_effects.c */
#define GORE_PRIO_AMBIENT   0u
#define GORE_PRIO_IMPACT    2u

#define GORE_PHYS_NONE      0u
#define GORE_PHYS_BOUNCE    1u
#define GORE_PHYS_BLOOD     3u

typedef struct {
    bool     active;
    vec3_t   pos;
    vec3_t   vel;
    float    age;
    float    life;
    float    width;
    float    decal_scale;
    uint32_t blood_flags;
    int      ribbon_idx;
    uint32_t ribbon_gen;
} gore_stream_t;

typedef struct {
    bool     active;
    vec3_t   pos;
    float    age;
    float    life;
    float    next_drip;
    uint32_t blood_flags;
    uint8_t  drips_landed;
} gore_dripper_t;

typedef struct {
    bool   active;
    int    entity_num;
    float  last_seen_time;
    vec3_t last_pos;
} gore_gib_latch_t;

typedef struct {
    bool   active;
    vec3_t origin;
    float  time;
} gore_gib_burst_t;

typedef struct {
    cl_gore_bridge_t bridge;
    bool             ready;
    gore_stream_t    streams[GORE_MAX_STREAMS];
    gore_dripper_t   drippers[GORE_MAX_DRIPPERS];
    gore_gib_latch_t gib_latch[GORE_MAX_GIB_LATCH];
    gore_gib_burst_t gib_bursts[GORE_MAX_GIB_BURSTS];
    uint32_t         active_streams;
    uint32_t         active_drippers;
    uint32_t         gib_burst_cursor;
} gore_state_t;

static gore_state_t g_gore;

/* ---- Deterministic RNG & Helpers ---- */

static inline uint32_t gore_rng_u32(void)
{
    if (g_gore.bridge.rng_u32)
        return g_gore.bridge.rng_u32();
    static uint32_t fallback = 0x71F3A2B5u;
    fallback ^= fallback << 13u;
    fallback ^= fallback >> 17u;
    fallback ^= fallback << 5u;
    return fallback;
}

static inline float gore_rand01(void)
{
    return (float)(gore_rng_u32() >> 8u) * (1.0f / 16777216.0f);
}

static inline float gore_rand_range(float lo, float hi)
{
    return lo + gore_rand01() * (hi - lo);
}

static inline float gore_rand_signed(void)
{
    return gore_rand01() * 2.0f - 1.0f;
}

static void gore_rand_unit_vec(vec3_t out)
{
    float z = gore_rand_signed();
    float a = gore_rand01() * (float)(2.0 * M_PI);
    float r = sqrtf(max(0.0f, 1.0f - z * z));
    out[0] = r * cosf(a);
    out[1] = r * sinf(a);
    out[2] = z;
}

static int gore_scale_count(int base, int min_count, const r_effects_config_t *cfg)
{
    int s = (int)lroundf((float)base * cfg->density_scale);
    return s < min_count ? min_count : s;
}

static inline float gore_sim_time(void)
{
    return g_gore.bridge.get_sim_time ? g_gore.bridge.get_sim_time() : 0.0f;
}

static inline void gore_set_blood_color(bool green, vec3_t color, vec3_t emissive,
                                        float red_r, float red_gb, float green_em)
{
    if (green) {
        VectorSet(color, 0.90f, 0.86f, 0.05f);
        VectorSet(emissive, green_em, green_em * 0.90f, 0.02f);
    } else {
        VectorSet(color, red_r, red_gb, red_gb * 0.82f);
        VectorClear(emissive);
    }
}

/* ---- Public Lifecycle ---- */

void CL_Gore_Init(const cl_gore_bridge_t *bridge)
{
    memset(&g_gore, 0, sizeof(g_gore));
    if (bridge) {
        g_gore.bridge = *bridge;
        g_gore.ready = true;
    }
}

void CL_Gore_Clear(void)
{
    memset(g_gore.streams, 0, sizeof(g_gore.streams));
    memset(g_gore.drippers, 0, sizeof(g_gore.drippers));
    memset(g_gore.gib_latch, 0, sizeof(g_gore.gib_latch));
    memset(g_gore.gib_bursts, 0, sizeof(g_gore.gib_bursts));
    g_gore.active_streams = 0u;
    g_gore.active_drippers = 0u;
    g_gore.gib_burst_cursor = 0u;
}

void CL_Gore_OnGoreDisabled(void)
{
    memset(g_gore.streams, 0, sizeof(g_gore.streams));
    memset(g_gore.drippers, 0, sizeof(g_gore.drippers));
    g_gore.active_streams = 0u;
    g_gore.active_drippers = 0u;
}

uint32_t CL_Gore_GetActiveStreamCount(void)
{
    return g_gore.active_streams;
}

uint32_t CL_Gore_GetActiveDripperCount(void)
{
    return g_gore.active_drippers;
}

/* ---- Internal Gore Primitives ---- */

void CL_Gore_RegisterCeilingDripper(const float pos[3], uint32_t blood_flags)
{
    if (!g_gore.ready || !pos)
        return;

    /* Spatially deduplicate within 16u so repeated hits on the same ceiling
     * refresh an existing dripper instead of starving other rooms. */
    gore_dripper_t *free_slot = NULL;
    gore_dripper_t *oldest = &g_gore.drippers[0];
    for (uint32_t i = 0u; i < GORE_MAX_DRIPPERS; i++) {
        gore_dripper_t *d = &g_gore.drippers[i];
        if (d->active) {
            vec3_t diff;
            VectorSubtract(pos, d->pos, diff);
            if (DotProduct(diff, diff) < (16.0f * 16.0f)) {
                d->age = 0.0f;
                d->life = gore_rand_range(7.0f, 14.0f);
                d->blood_flags = blood_flags;
                return;
            }
            if (d->age > oldest->age)
                oldest = d;
        } else if (!free_slot) {
            free_slot = d;
        }
    }

    gore_dripper_t *dst = free_slot ? free_slot : oldest;
    if (!dst->active)
        g_gore.active_drippers++;
    dst->active = true;
    VectorCopy(pos, dst->pos);
    dst->age = 0.0f;
    dst->life = gore_rand_range(6.5f, 13.5f);
    dst->next_drip = gore_rand_range(0.30f, 0.85f);
    dst->blood_flags = blood_flags;
    dst->drips_landed = 0u;
}

static void gore_spawn_stream(const vec3_t origin, const vec3_t vel, uint32_t flags,
                              float width, float decal_scale,
                              const float baked_light[3],
                              const r_effects_config_t *cfg)
{
    if (!g_gore.ready)
        return;

    gore_stream_t *free_slot = NULL;
    gore_stream_t *oldest = &g_gore.streams[0];
    for (uint32_t i = 0u; i < GORE_MAX_STREAMS; i++) {
        gore_stream_t *s = &g_gore.streams[i];
        if (!s->active) {
            free_slot = s;
            break;
        }
        if (s->age > oldest->age)
            oldest = s;
    }

    gore_stream_t *dst = free_slot ? free_slot : oldest;
    if (!dst->active)
        g_gore.active_streams++;
    dst->active = true;
    VectorCopy(origin, dst->pos);
    VectorCopy(vel, dst->vel);
    dst->age = 0.0f;
    dst->life = gore_rand_range(0.38f, 0.85f);
    dst->width = width;
    dst->decal_scale = decal_scale;
    dst->blood_flags = flags;
    dst->ribbon_idx = -1;
    dst->ribbon_gen = 0u;

    if (g_gore.bridge.alloc_ribbon) {
        bool green = (flags & R_BLOOD_FLAG_GREEN) != 0u;
        dst->ribbon_idx = g_gore.bridge.alloc_ribbon(green, width, origin, vel,
                                                     baked_light, cfg, &dst->ribbon_gen);
    }
}

static void gore_spawn_underwater_plume(const vec3_t origin, const vec3_t dir_hint,
                                        uint32_t flags, const float baked_light[3],
                                        const r_effects_config_t *cfg)
{
    if (!g_gore.bridge.spawn_particle)
        return;
    const bool green = (flags & R_BLOOD_FLAG_GREEN) != 0u;
    const int n = gore_scale_count(10, 4, cfg);
    for (int i = 0; i < n; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(origin, gore_rand_range(0.0f, 6.0f), rv, d.pos);
        VectorScale(rv, gore_rand_range(12.0f, 44.0f), d.vel);
        if (dir_hint)
            VectorMA(d.vel, gore_rand_range(10.0f, 34.0f), dir_hint, d.vel);
        VectorSet(d.accel, 0.0f, 0.0f, gore_rand_range(4.0f, 12.0f));
        d.drag = 2.6f;
        d.life = gore_rand_range(1.4f, 2.8f);
        d.size_start = gore_rand_range(5.0f, 9.0f);
        d.size_end = gore_rand_range(22.0f, 38.0f);
        d.roll = gore_rand01() * 6.283f;
        d.roll_vel = gore_rand_signed() * 0.38f;
        d.alpha_start = 0.50f;
        d.alpha_end = 0.0f;
        d.fade_in_frac = 0.16f;
        d.inv_softness = 1.0f / 18.0f;
        d.curl_amp = 10.0f;
        gore_set_blood_color(green, d.color, d.emissive, 0.50f, 0.018f, 0.25f);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_GORE_TILE_MIST_BASE + (gore_rng_u32() & 3u));
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_NONE;
        g_gore.bridge.spawn_particle(&d, cfg, baked_light);
    }
}

static void gore_spawn_flesh_chunks(const vec3_t origin, int count, bool green,
                                    float speed_scale, const float baked_light[3],
                                    const r_effects_config_t *cfg)
{
    if (!g_gore.bridge.spawn_particle)
        return;
    const uint32_t bflags = green ? R_BLOOD_FLAG_GREEN : 0u;
    for (int i = 0; i < count; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        /* ~22% marrow-stained fractured bone splinters on red gore */
        const bool is_bone = (!green && (i % 5 == 0));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(origin, gore_rand_range(2.0f, 10.0f), rv, d.pos);
        VectorScale(rv, gore_rand_range(85.0f, 225.0f) * speed_scale, d.vel);
        d.vel[2] += gore_rand_range(55.0f, 145.0f) * speed_scale;
        VectorSet(d.accel, 0.0f, 0.0f, -720.0f);
        d.drag = 0.48f;
        d.life = gore_rand_range(1.10f, 2.05f);
        d.size_start = is_bone ? gore_rand_range(2.2f, 3.8f) : gore_rand_range(2.4f, 4.4f);
        d.size_end = d.size_start * 0.90f;
        d.roll = gore_rand01() * 6.283f;
        d.roll_vel = gore_rand_signed() * 4.5f;
        d.alpha_start = 0.96f;
        d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 6.0f;
        d.restitution = is_bone ? 0.42f : 0.28f;
        /* Meat & bone atlas tiles carry full authored albedo: keep neutral tint
         * so diffuse tissue is never double-darkened into shiny specular confetti. */
        if (is_bone) {
            VectorSet(d.color, 0.94f, 0.91f, 0.84f);
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_BONE_BASE + (gore_rng_u32() & 1u));
        } else if (green) {
            VectorSet(d.color, 0.92f, 0.90f, 0.12f);
            VectorSet(d.emissive, 0.28f, 0.25f, 0.02f);
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_MEAT_BASE + (gore_rng_u32() % 3u));
        } else {
            VectorSet(d.color, 0.92f, 0.86f, 0.86f);
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_MEAT_BASE + (gore_rng_u32() % 3u));
        }
        d.mode = R_FX_MODE_BILLBOARD;
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_BOUNCE;
        d.bounces = is_bone ? 3u : 2u;
        d.blood_flags = (uint8_t)bflags;
        g_gore.bridge.spawn_particle(&d, cfg, baked_light);
    }
}

/* ---- Impact Gore (TE_BLOOD, TE_MOREBLOOD, Q1_TE_BLOODSHOWER, KP_TE_BLOOD_POOL) ---- */

void CL_Gore_SpawnImpact(const float origin[3], const float normal[3],
                         bool green, int count, int subtype,
                         const r_effects_config_t *cfg)
{
    if (!g_gore.ready || !origin || !normal || !cfg || !cfg->gore_enabled)
        return;

    const uint32_t bflags = green ? R_BLOOD_FLAG_GREEN : 0u;
    vec3_t baked = { 0.72f, 0.72f, 0.74f };
    if (g_gore.bridge.sample_light)
        g_gore.bridge.sample_light(origin, cfg, baked);

    if (g_gore.bridge.is_submerged && g_gore.bridge.is_submerged(origin)) {
        gore_spawn_underwater_plume(origin, normal, bflags, baked, cfg);
        return;
    }

    /* subtype == 2: Explicit expanding floor pool (e.g., Kingpin KP_TE_BLOOD_POOL) */
    if (subtype == 2) {
        if (g_gore.bridge.trace_ray && g_gore.bridge.emit_decal) {
            vec3_t p0, p1;
            VectorMA(origin, 6.0f, normal, p0);
            VectorMA(origin, -28.0f, normal, p1);
            cl_fx_trace_hit_t hit;
            if (g_gore.bridge.trace_ray(p0, p1, &hit)) {
                r_blood_decal_style_t st = (hit.normal[2] > 0.55f)
                    ? R_BLOOD_DECAL_POOL
                    : (fabsf(hit.normal[2]) < 0.45f ? R_BLOOD_DECAL_DRIP : R_BLOOD_DECAL_BURST);
                g_gore.bridge.emit_decal(hit.endpos, hit.normal, normal, st, bflags,
                                         gore_rand_range(1.05f, 1.40f), baked, cfg);
            } else {
                g_gore.bridge.emit_decal(origin, normal, normal, R_BLOOD_DECAL_POOL, bflags,
                                         gore_rand_range(1.05f, 1.40f), baked, cfg);
            }
        }
        return;
    }

    const bool heavy = (subtype == 1) || (count >= 120);

    /* 1. Soft translucent backlit arterial mist puffs (silky vapor, zero confetti) */
    const int mist_base = heavy ? 8 : max(count / 10, 3);
    const int mist_n = gore_scale_count(min(mist_base, 10), 2, cfg);
    for (int i = 0; i < mist_n; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(origin, gore_rand_range(0.0f, heavy ? 5.0f : 3.0f), rv, d.pos);
        VectorMA(normal, 0.75f, rv, d.vel);
        VectorScale(d.vel, gore_rand_range(24.0f, heavy ? 92.0f : 70.0f), d.vel);
        VectorSet(d.accel, 0.0f, 0.0f, -65.0f);
        d.drag = 3.8f;
        d.life = gore_rand_range(0.32f, heavy ? 0.66f : 0.52f);
        d.size_start = gore_rand_range(4.8f, heavy ? 9.0f : 7.4f);
        d.size_end = gore_rand_range(14.0f, heavy ? 25.0f : 19.5f);
        d.roll = gore_rand01() * 6.283f;
        d.roll_vel = gore_rand_signed() * 0.45f;
        d.alpha_start = heavy ? 0.54f : 0.46f;
        d.alpha_end = 0.0f;
        d.fade_in_frac = 0.12f;
        d.inv_softness = 1.0f / 16.0f;
        d.curl_amp = 12.0f;
        gore_set_blood_color(green, d.color, d.emissive, 0.54f, 0.018f, 0.38f);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_GORE_TILE_MIST_BASE + (gore_rng_u32() & 3u));
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_NONE;
        g_gore.bridge.spawn_particle(&d, cfg, baked);
    }

    /* 2. Predominantly velocity-stretched ballistic teardrop jets + tight wound-exit bursts */
    const int jet_base = heavy ? 18 : max(count / 5, 5);
    const int jet_n = gore_scale_count(min(jet_base, 22), 3, cfg);
    for (int i = 0; i < jet_n; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorCopy(origin, d.pos);
        /* Split jets between entry splash (+n) and high-velocity exit spray (-n on heavy hits) */
        const bool exit_spray = heavy && ((i & 3) == 0);
        const bool is_jet = ((i & 3) != 0); /* 75% sleek velocity-stretched jets, 25% fast wound splashes */
        vec3_t axis;
        if (exit_spray) VectorNegate(normal, axis); else VectorCopy(normal, axis);
        VectorMA(axis, 0.64f, rv, d.vel);
        VectorNormalize(d.vel);
        if (is_jet) {
            VectorScale(d.vel, gore_rand_range(95.0f, heavy ? 285.0f : 230.0f), d.vel);
            VectorSet(d.accel, 0.0f, 0.0f, -580.0f);
            d.drag = 0.80f;
            d.life = gore_rand_range(0.26f, heavy ? 0.68f : 0.54f);
            d.size_start = gore_rand_range(1.6f, heavy ? 3.5f : 2.9f);
            d.size_end = 0.9f;
            d.stretch_scale = 0.036f;
            d.alpha_start = 0.92f;
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.tile_base = R_FX_GORE_TILE_JET;
            d.phys_mode = GORE_PHYS_BLOOD;
        } else {
            VectorScale(d.vel, gore_rand_range(38.0f, heavy ? 115.0f : 88.0f), d.vel);
            VectorSet(d.accel, 0.0f, 0.0f, -240.0f);
            d.drag = 3.2f;
            d.life = gore_rand_range(0.14f, 0.28f);
            d.size_start = gore_rand_range(2.6f, heavy ? 4.6f : 3.8f);
            d.size_end = gore_rand_range(5.2f, heavy ? 8.6f : 7.0f);
            d.roll = gore_rand01() * 6.283f;
            d.roll_vel = gore_rand_signed() * 2.2f;
            d.alpha_start = 0.80f;
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_SPLASH_BASE + (gore_rng_u32() & 3u));
            d.phys_mode = GORE_PHYS_NONE;
        }
        d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 8.0f;
        gore_set_blood_color(green, d.color, d.emissive, 0.48f, 0.015f, 0.44f);
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.blood_flags = (uint8_t)bflags;
        g_gore.bridge.spawn_particle(&d, cfg, baked);
    }

    /* 3. Heavy arterial wounds (TE_MOREBLOOD / Q1_TE_BLOODSHOWER) shed a few torn flesh flecks */
    if (heavy) {
        int flecks = gore_scale_count(3, 1, cfg);
        gore_spawn_flesh_chunks(origin, flecks, green, 0.72f, baked, cfg);
    }

    /* 4. Pressurized arterial stream(s) on Medium+ (physics-gated) */
    if (cfg->physics_enabled && cfg->quality >= R_FX_QUALITY_MEDIUM) {
        const int stream_n = heavy ? (cfg->quality >= R_FX_QUALITY_HIGH ? 3 : 2) : 1;
        for (int s = 0; s < stream_n; s++) {
            vec3_t svel, rv;
            gore_rand_unit_vec(rv);
            vec3_t base_dir;
            if (s == 1) VectorNegate(normal, base_dir); else VectorCopy(normal, base_dir);
            VectorMA(base_dir, 0.48f, rv, svel);
            if (svel[2] < 0.10f) svel[2] += 0.25f;
            VectorNormalize(svel);
            VectorScale(svel, gore_rand_range(145.0f, heavy ? 290.0f : 255.0f), svel);
            gore_spawn_stream(origin, svel, bflags,
                              gore_rand_range(1.6f, heavy ? 2.5f : 2.2f),
                              gore_rand_range(heavy ? 0.90f : 0.72f, heavy ? 1.30f : 1.12f),
                              baked, cfg);
        }
    }

    /* 5. Immediate directional exit-wound backdrop wall/floor spatter probe (-n) */
    if (g_gore.bridge.trace_ray && g_gore.bridge.emit_decal) {
        vec3_t rv, back_dir, probe_end;
        gore_rand_unit_vec(rv);
        VectorNegate(normal, back_dir);
        VectorMA(back_dir, 0.24f, rv, back_dir);
        VectorNormalize(back_dir);
        VectorMA(origin, heavy ? 136.0f : 112.0f, back_dir, probe_end);
        cl_fx_trace_hit_t hit;
        if (g_gore.bridge.trace_ray(origin, probe_end, &hit)) {
            r_blood_decal_style_t st = R_BLOOD_DECAL_BURST;
            if (fabsf(hit.normal[2]) < 0.45f) {
                st = (gore_rand01() < 0.52f) ? R_BLOOD_DECAL_DRIP : R_BLOOD_DECAL_STREAK;
            } else if (hit.normal[2] < -0.55f && cfg->quality >= R_FX_QUALITY_MEDIUM) {
                CL_Gore_RegisterCeilingDripper(hit.endpos, bflags);
            }
            float dscale = gore_rand_range(heavy ? 0.95f : 0.75f, heavy ? 1.42f : 1.18f);
            g_gore.bridge.emit_decal(hit.endpos, hit.normal, back_dir, st, bflags, dscale, baked, cfg);
        } else {
            vec3_t floor_end = { origin[0] + back_dir[0] * 24.0f,
                                 origin[1] + back_dir[1] * 24.0f,
                                 origin[2] - 92.0f };
            if (g_gore.bridge.trace_ray(origin, floor_end, &hit)) {
                r_blood_decal_style_t fst = heavy ? R_BLOOD_DECAL_POOL
                    : (gore_rand01() < 0.55f ? R_BLOOD_DECAL_BURST : R_BLOOD_DECAL_DROPLET);
                g_gore.bridge.emit_decal(hit.endpos, hit.normal, back_dir, fst, bflags,
                                         gore_rand_range(heavy ? 0.85f : 0.68f, heavy ? 1.25f : 1.05f),
                                         baked, cfg);
            }
        }
        /* Heavy wounds also pool blood onto the floor right underneath the target */
        if (heavy) {
            vec3_t down_end = { origin[0], origin[1], origin[2] - 96.0f };
            if (g_gore.bridge.trace_ray(origin, down_end, &hit) && hit.normal[2] > 0.50f) {
                g_gore.bridge.emit_decal(hit.endpos, hit.normal, back_dir, R_BLOOD_DECAL_POOL,
                                         bflags, gore_rand_range(0.85f, 1.22f), baked, cfg);
            }
        }
    }
}

/* ---- Visceral Gib Detonation (EF_GIB / EF_GREENGIB) ---- */

void CL_Gore_NoteGibEvent(int entity_num, const float origin[3], bool green,
                          const r_effects_config_t *cfg)
{
    if (!g_gore.ready || !origin || !cfg || !cfg->gore_enabled)
        return;

    const float now = gore_sim_time();
    if (entity_num > 0) {
        /* Live presence latch: EF_GIB / EF_GREENGIB stays set on severed heads
         * and resting gib corpses for their entire lifetime (often forever in SP).
         * Refresh last_seen_time on every frame so an active corpse NEVER
         * re-triggers after a cooldown, and also suppress stationary corpses
         * that leave and re-enter PVS in the same spot. */
        gore_gib_latch_t *found = NULL;
        gore_gib_latch_t *free_slot = NULL;
        gore_gib_latch_t *oldest = &g_gore.gib_latch[0];
        for (uint32_t i = 0u; i < GORE_MAX_GIB_LATCH; i++) {
            gore_gib_latch_t *l = &g_gore.gib_latch[i];
            if (l->active && l->entity_num == entity_num) {
                found = l;
                break;
            }
            if (!l->active) {
                if (!free_slot)
                    free_slot = l;
            } else if (l->last_seen_time < oldest->last_seen_time) {
                oldest = l;
            }
        }
        if (found) {
            const float dt_seen = now - found->last_seen_time;
            vec3_t moved;
            VectorSubtract(origin, found->last_pos, moved);
            const float moved_sq = DotProduct(moved, moved);
            found->last_seen_time = now;
            VectorCopy(origin, found->last_pos);
            if ((dt_seen >= 0.0f && dt_seen < 1.50f) || moved_sq < (24.0f * 24.0f)) {
                return;
            }
        } else {
            gore_gib_latch_t *dst = free_slot ? free_slot : oldest;
            dst->active = true;
            dst->entity_num = entity_num;
            dst->last_seen_time = now;
            VectorCopy(origin, dst->last_pos);
        }
    }

    /* Spatial burst coalescer: a single gibbed enemy spawns ThrowHead + 6..10
     * ThrowGib entities at once with distinct entity numbers. Fire ONE crisp
     * detonation per body rather than stacking 8x overlapping bursts (while all
     * sibling entity_nums are already latched above so none fire later). */
    for (uint32_t i = 0u; i < GORE_MAX_GIB_BURSTS; i++) {
        const gore_gib_burst_t *b = &g_gore.gib_bursts[i];
        if (!b->active)
            continue;
        float dt_burst = now - b->time;
        if (dt_burst >= 0.0f && dt_burst < 0.75f) {
            vec3_t diff;
            VectorSubtract(origin, b->origin, diff);
            if (DotProduct(diff, diff) < (56.0f * 56.0f)) {
                return;
            }
        }
    }
    {
        gore_gib_burst_t *b = &g_gore.gib_bursts[g_gore.gib_burst_cursor % GORE_MAX_GIB_BURSTS];
        g_gore.gib_burst_cursor++;
        b->active = true;
        VectorCopy(origin, b->origin);
        b->time = now;
    }

    const uint32_t bflags = green ? R_BLOOD_FLAG_GREEN : 0u;
    vec3_t baked = { 0.72f, 0.72f, 0.74f };
    if (g_gore.bridge.sample_light)
        g_gore.bridge.sample_light(origin, cfg, baked);

    if (g_gore.bridge.is_submerged && g_gore.bridge.is_submerged(origin)) {
        gore_spawn_underwater_plume(origin, NULL, bflags, baked, cfg);
        return;
    }

    /* 1. Soft billowing crimson vapor cloud (translucent aerosol mist, zero confetti) */
    const int mist_n = gore_scale_count(6, 3, cfg);
    for (int i = 0; i < mist_n; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(origin, gore_rand_range(2.0f, 8.0f), rv, d.pos);
        VectorScale(rv, gore_rand_range(28.0f, 88.0f), d.vel);
        d.vel[2] += gore_rand_range(10.0f, 34.0f);
        VectorSet(d.accel, 0.0f, 0.0f, -55.0f);
        d.drag = 3.6f;
        d.life = gore_rand_range(0.36f, 0.68f);
        d.size_start = gore_rand_range(7.0f, 12.0f);
        d.size_end = gore_rand_range(20.0f, 32.0f);
        d.roll = gore_rand01() * 6.283f;
        d.roll_vel = gore_rand_signed() * 0.45f;
        d.alpha_start = 0.56f;
        d.alpha_end = 0.0f;
        d.fade_in_frac = 0.10f;
        d.inv_softness = 1.0f / 18.0f;
        d.curl_amp = 14.0f;
        gore_set_blood_color(green, d.color, d.emissive, 0.52f, 0.017f, 0.40f);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_GORE_TILE_MIST_BASE + (gore_rng_u32() & 3u));
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_NONE;
        g_gore.bridge.spawn_particle(&d, cfg, baked);
    }

    /* 2. 360-degree pressurized arterial streams (Medium+ physics-gated) */
    if (cfg->physics_enabled && cfg->quality >= R_FX_QUALITY_MEDIUM) {
        const int streams = (cfg->quality >= R_FX_QUALITY_ULTRA) ? 6 :
                            (cfg->quality >= R_FX_QUALITY_HIGH)  ? 5 : 3;
        const float base_yaw = gore_rand01() * (float)(2.0 * M_PI);
        for (int i = 0; i < streams; i++) {
            /* Distribute azimuth evenly around 360 deg with jitter for balanced cinematic spray */
            float yaw = base_yaw + ((float)i / (float)streams) * (float)(2.0 * M_PI) +
                        gore_rand_signed() * 0.36f;
            float elev = gore_rand_range(0.25f, 0.78f);
            float ce = cosf(elev);
            vec3_t dir = { cosf(yaw) * ce, sinf(yaw) * ce, sinf(elev) };
            vec3_t vel;
            VectorScale(dir, gore_rand_range(135.0f, 275.0f), vel);
            gore_spawn_stream(origin, vel, bflags,
                              gore_rand_range(1.6f, 2.5f),
                              gore_rand_range(0.95f, 1.38f),
                              baked, cfg);
        }
    }

    /* 3. Grounded torn flesh chunks & marrow-stained bone splinters (complements 3D gib models) */
    const int chunks = gore_scale_count(10, 4, cfg);
    gore_spawn_flesh_chunks(origin, chunks, green, 1.0f, baked, cfg);

    /* 4. Immediate expanding floor blood pool + budgeted surrounding wall spatter coating */
    if (g_gore.bridge.trace_ray && g_gore.bridge.emit_decal) {
        vec3_t floor_end = { origin[0], origin[1], origin[2] - 96.0f };
        cl_fx_trace_hit_t hit;
        if (g_gore.bridge.trace_ray(origin, floor_end, &hit)) {
            g_gore.bridge.emit_decal(hit.endpos, hit.normal, NULL, R_BLOOD_DECAL_POOL,
                                     bflags, gore_rand_range(1.22f, 1.52f), baked, cfg);
        }

        if (cfg->physics_enabled && cfg->quality >= R_FX_QUALITY_MEDIUM) {
            const int probes = (cfg->quality >= R_FX_QUALITY_HIGH) ? 3 : 2;
            const float a0 = gore_rand01() * (float)(2.0 * M_PI);
            for (int p = 0; p < probes; p++) {
                float ang = a0 + ((float)p / (float)probes) * (float)(2.0 * M_PI) +
                            gore_rand_signed() * 0.35f;
                vec3_t pdir = { cosf(ang), sinf(ang), gore_rand_range(-0.18f, 0.32f) };
                VectorNormalize(pdir);
                vec3_t pend;
                VectorMA(origin, 96.0f, pdir, pend);
                if (g_gore.bridge.trace_ray(origin, pend, &hit)) {
                    r_blood_decal_style_t wst = (fabsf(hit.normal[2]) < 0.45f)
                        ? ((gore_rand01() < 0.58f) ? R_BLOOD_DECAL_DRIP : R_BLOOD_DECAL_STREAK)
                        : R_BLOOD_DECAL_BURST;
                    if (hit.normal[2] < -0.55f)
                        CL_Gore_RegisterCeilingDripper(hit.endpos, bflags);
                    g_gore.bridge.emit_decal(hit.endpos, hit.normal, pdir, wst, bflags,
                                             gore_rand_range(0.88f, 1.32f), baked, cfg);
                }
            }
        }
    }
}

/* ---- Particle BSP Collision Response (Droplets & Flesh Chunks) ---- */

void CL_Gore_OnBloodParticleHit(const float pos[3], const float normal[3],
                                const float vel[3], uint32_t blood_flags,
                                bool is_flesh_chunk,
                                const r_effects_config_t *cfg)
{
    if (!g_gore.ready || !pos || !normal || !vel || !cfg || !cfg->gore_enabled)
        return;

    const float speed = VectorLength(vel);
    const bool is_wall = (fabsf(normal[2]) < 0.45f);
    const bool is_ceil = (normal[2] < -0.55f);

    if (is_ceil && cfg->quality >= R_FX_QUALITY_MEDIUM)
        CL_Gore_RegisterCeilingDripper(pos, blood_flags);

    vec3_t baked = { 0.72f, 0.72f, 0.74f };
    if (g_gore.bridge.sample_light)
        g_gore.bridge.sample_light(pos, cfg, baked);

    if (g_gore.bridge.emit_decal) {
        r_blood_decal_style_t st;
        float sc;
        if (is_flesh_chunk) {
            st = is_wall ? R_BLOOD_DECAL_DRIP
                         : (speed > 95.0f ? R_BLOOD_DECAL_SKID : R_BLOOD_DECAL_DROPLET);
            sc = gore_rand_range(0.68f, 0.96f);
        } else {
            st = is_wall ? R_BLOOD_DECAL_DRIP
                         : (speed > 210.0f ? R_BLOOD_DECAL_BURST : R_BLOOD_DECAL_DROPLET);
            sc = gore_rand_range(0.72f, 1.00f);
        }
        g_gore.bridge.emit_decal(pos, normal, vel, st, blood_flags, sc, baked, cfg);
    }

    /* High-velocity flesh-chunk impacts shed 1..2 tiny secondary blood droplets on High+ */
    if (is_flesh_chunk && speed > 135.0f && cfg->quality >= R_FX_QUALITY_HIGH &&
        g_gore.bridge.spawn_particle && gore_rand01() < 0.45f) {
        const bool green = (blood_flags & R_BLOOD_FLAG_GREEN) != 0u;
        cl_gore_particle_t sp;
        memset(&sp, 0, sizeof(sp));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(pos, 1.0f, normal, sp.pos);
        VectorMA(normal, 0.85f, rv, sp.vel);
        VectorNormalize(sp.vel);
        VectorScale(sp.vel, gore_rand_range(45.0f, 110.0f), sp.vel);
        VectorSet(sp.accel, 0.0f, 0.0f, -560.0f);
        sp.drag = 0.9f;
        sp.life = gore_rand_range(0.20f, 0.42f);
        sp.size_start = gore_rand_range(1.4f, 2.4f);
        sp.size_end = 0.8f;
        sp.stretch_scale = 0.032f;
        sp.alpha_start = 0.88f;
        sp.alpha_end = 0.0f;
        sp.inv_softness = 1.0f / 6.0f;
        gore_set_blood_color(green, sp.color, sp.emissive, 0.44f, 0.014f, 0.38f);
        sp.mode = R_FX_MODE_VELOCITY_STRETCH;
        sp.tile_base = R_FX_GORE_TILE_JET;
        sp.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
        sp.priority = GORE_PRIO_AMBIENT;
        sp.phys_mode = GORE_PHYS_NONE;
        g_gore.bridge.spawn_particle(&sp, cfg, baked);
    }
}

/* ---- Per-Tick Arterial Stream & Ceiling Dripper Simulation (O(1) Idle Skip!) ---- */

void CL_Gore_Tick(float dt, const r_effects_config_t *cfg, uint32_t *io_traces_used)
{
    if (!g_gore.ready || !cfg || !cfg->gore_enabled)
        return;

    /* 1. Active arterial blood streams (0 iterations when active_streams == 0!) */
    if (g_gore.active_streams > 0u) {
        const float drag_mul = max(0.0f, 1.0f - 0.55f * dt);
        uint32_t live = 0u;
        for (uint32_t i = 0u; i < GORE_MAX_STREAMS; i++) {
            gore_stream_t *bs = &g_gore.streams[i];
            if (!bs->active)
                continue;
            bs->age += dt;
            if (bs->age >= bs->life) {
                bs->active = false;
                continue;
            }
            vec3_t prev;
            VectorCopy(bs->pos, prev);
            bs->vel[0] *= drag_mul;
            bs->vel[1] *= drag_mul;
            bs->vel[2] = bs->vel[2] * drag_mul - 580.0f * dt;
            VectorMA(bs->pos, dt, bs->vel, bs->pos);

            if (bs->ribbon_idx >= 0 && g_gore.bridge.update_ribbon_tip) {
                float wscale = max(0.15f, 1.0f - bs->age / bs->life);
                g_gore.bridge.update_ribbon_tip(bs->ribbon_idx, bs->ribbon_gen, bs->pos, wscale);
            }

            if (g_gore.bridge.trace_ray && io_traces_used &&
                *io_traces_used < cfg->max_traces_per_tick) {
                cl_fx_trace_hit_t hit;
                (*io_traces_used)++;
                if (g_gore.bridge.trace_ray(prev, bs->pos, &hit)) {
                    r_blood_decal_style_t st = R_BLOOD_DECAL_BURST;
                    if (fabsf(hit.normal[2]) < 0.45f)
                        st = (gore_rand01() < 0.58f) ? R_BLOOD_DECAL_DRIP : R_BLOOD_DECAL_STREAK;
                    else if (hit.normal[2] > 0.60f)
                        st = (bs->decal_scale > 1.02f) ? R_BLOOD_DECAL_POOL : R_BLOOD_DECAL_BURST;
                    else if (hit.normal[2] < -0.55f)
                        CL_Gore_RegisterCeilingDripper(hit.endpos, bs->blood_flags);

                    if (g_gore.bridge.emit_decal) {
                        vec3_t baked = { 0.72f, 0.72f, 0.74f };
                        if (g_gore.bridge.sample_light)
                            g_gore.bridge.sample_light(hit.endpos, cfg, baked);
                        g_gore.bridge.emit_decal(hit.endpos, hit.normal, bs->vel, st,
                                                 bs->blood_flags, bs->decal_scale, baked, cfg);
                    }
                    bs->active = false;
                    continue;
                }
            }
            live++;
        }
        g_gore.active_streams = live;
    }

    /* 2. Soaked ceiling drippers (0 iterations when active_drippers == 0!) */
    if (g_gore.active_drippers > 0u) {
        uint32_t live = 0u;
        for (uint32_t i = 0u; i < GORE_MAX_DRIPPERS; i++) {
            gore_dripper_t *cd = &g_gore.drippers[i];
            if (!cd->active)
                continue;
            cd->age += dt;
            if (cd->age >= cd->life) {
                cd->active = false;
                continue;
            }
            live++;
            if (cd->age >= cd->next_drip) {
                /* Gradually slow drip cadence as the ceiling stain drains */
                float drain = cd->age / max(cd->life, 1.0f);
                cd->next_drip = cd->age + gore_rand_range(0.45f + 0.65f * drain,
                                                          1.15f + 1.20f * drain);
                if (g_gore.bridge.spawn_particle) {
                    const bool green = (cd->blood_flags & R_BLOOD_FLAG_GREEN) != 0u;
                    cl_gore_particle_t d;
                    memset(&d, 0, sizeof(d));
                    VectorCopy(cd->pos, d.pos);
                    d.pos[0] += gore_rand_signed() * 2.5f;
                    d.pos[1] += gore_rand_signed() * 2.5f;
                    d.pos[2] -= 1.5f;
                    VectorSet(d.vel, gore_rand_signed() * 5.0f, gore_rand_signed() * 5.0f, -20.0f);
                    VectorSet(d.accel, 0.0f, 0.0f, -560.0f);
                    d.life = 1.6f;
                    d.size_start = 1.9f;
                    d.size_end = 1.3f;
                    d.stretch_scale = 0.030f;
                    d.alpha_start = 0.92f;
                    d.alpha_end = 0.0f;
                    d.inv_softness = 1.0f / 6.0f;
                    gore_set_blood_color(green, d.color, d.emissive, 0.44f, 0.014f, 0.36f);
                    d.mode = R_FX_MODE_VELOCITY_STRETCH;
                    d.tile_base = R_FX_GORE_TILE_JET;
                    d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
                    d.priority = GORE_PRIO_AMBIENT;
                    d.phys_mode = GORE_PHYS_BLOOD;
                    d.blood_flags = (uint8_t)cd->blood_flags;
                    g_gore.bridge.spawn_particle(&d, cfg, NULL);
                }
                /* On the 2nd drip from a soaked ceiling, seed an expanding floor puddle
                 * underneath so subsequent drops feed & re-wet it via spatial coalescing! */
                cd->drips_landed++;
                if (cd->drips_landed == 2u && g_gore.bridge.trace_ray && g_gore.bridge.emit_decal &&
                    io_traces_used && *io_traces_used < cfg->max_traces_per_tick) {
                    vec3_t floor_end = { cd->pos[0], cd->pos[1], cd->pos[2] - 280.0f };
                    cl_fx_trace_hit_t hit;
                    (*io_traces_used)++;
                    if (g_gore.bridge.trace_ray(cd->pos, floor_end, &hit) && hit.normal[2] > 0.65f) {
                        vec3_t baked = { 0.72f, 0.72f, 0.74f };
                        if (g_gore.bridge.sample_light)
                            g_gore.bridge.sample_light(hit.endpos, cfg, baked);
                        g_gore.bridge.emit_decal(hit.endpos, hit.normal, NULL, R_BLOOD_DECAL_POOL,
                                                 cd->blood_flags, gore_rand_range(0.62f, 0.88f),
                                                 baked, cfg);
                    }
                }
            }
        }
        g_gore.active_drippers = live;
    }
}
