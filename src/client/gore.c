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

#define GORE_MAX_STREAMS         64u
#define GORE_MAX_DRIPPERS        24u
#define GORE_MAX_GIB_LATCH       128u
#define GORE_MAX_GIB_BURSTS      32u
#define GORE_MAX_IMPACT_CLUSTERS 16u
#define GORE_MAX_PENDING_POOLS   32u
#define GORE_GRAVITY             -800.0f /* Matches Quake II sv_gravity & 3D gib physics */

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
    vec3_t   origin;
    float    time;
    uint16_t hits;
} gore_impact_cluster_t;

typedef struct {
    bool     active;
    vec3_t   pos;
    vec3_t   normal;
    float    delay;
    float    scale;
    uint32_t blood_flags;
} gore_pending_pool_t;

typedef struct {
    cl_gore_bridge_t      bridge;
    bool                  ready;
    gore_stream_t         streams[GORE_MAX_STREAMS];
    gore_dripper_t        drippers[GORE_MAX_DRIPPERS];
    gore_gib_latch_t      gib_latch[GORE_MAX_GIB_LATCH];
    gore_gib_burst_t      gib_bursts[GORE_MAX_GIB_BURSTS];
    gore_impact_cluster_t impact_clusters[GORE_MAX_IMPACT_CLUSTERS];
    gore_pending_pool_t   pending_pools[GORE_MAX_PENDING_POOLS];
    uint32_t              active_streams;
    uint32_t              active_drippers;
    uint32_t              active_pending_pools;
    uint32_t              gib_burst_cursor;
    uint32_t              impact_cluster_cursor;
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
    memset(g_gore.impact_clusters, 0, sizeof(g_gore.impact_clusters));
    memset(g_gore.pending_pools, 0, sizeof(g_gore.pending_pools));
    g_gore.active_streams = 0u;
    g_gore.active_drippers = 0u;
    g_gore.active_pending_pools = 0u;
    g_gore.gib_burst_cursor = 0u;
    g_gore.impact_cluster_cursor = 0u;
}

void CL_Gore_OnGoreDisabled(void)
{
    memset(g_gore.streams, 0, sizeof(g_gore.streams));
    memset(g_gore.drippers, 0, sizeof(g_gore.drippers));
    memset(g_gore.pending_pools, 0, sizeof(g_gore.pending_pools));
    g_gore.active_streams = 0u;
    g_gore.active_drippers = 0u;
    g_gore.active_pending_pools = 0u;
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
        gore_set_blood_color(green, d.color, d.emissive, 0.32f, 0.010f, 0.22f);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_GORE_TILE_MIST_BASE + (gore_rng_u32() & 3u));
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_NONE;
        g_gore.bridge.spawn_particle(&d, cfg, baked_light);
    }
}

static void gore_schedule_pending_pool(const vec3_t pos, const vec3_t normal,
                                       float delay, float scale, uint32_t blood_flags)
{
    gore_pending_pool_t *slot = NULL;
    gore_pending_pool_t *soonest = &g_gore.pending_pools[0];
    for (uint32_t i = 0u; i < GORE_MAX_PENDING_POOLS; i++) {
        gore_pending_pool_t *p = &g_gore.pending_pools[i];
        if (!p->active) {
            slot = p;
            break;
        }
        if (p->delay < soonest->delay)
            soonest = p;
    }
    gore_pending_pool_t *dst = slot ? slot : soonest;
    if (!dst->active)
        g_gore.active_pending_pools++;
    dst->active = true;
    VectorCopy(pos, dst->pos);
    VectorCopy(normal, dst->normal);
    dst->delay = delay;
    dst->scale = scale;
    dst->blood_flags = blood_flags;
}

static uint16_t gore_note_impact_cluster(const vec3_t origin)
{
    const float now = gore_sim_time();
    const float window = 0.06f;
    const float radius_sq = 28.0f * 28.0f;
    for (uint32_t i = 0u; i < GORE_MAX_IMPACT_CLUSTERS; i++) {
        gore_impact_cluster_t *c = &g_gore.impact_clusters[i];
        float dt_c = now - c->time;
        if (c->hits > 0u && dt_c >= 0.0f && dt_c <= window) {
            vec3_t diff;
            VectorSubtract(origin, c->origin, diff);
            if (DotProduct(diff, diff) <= radius_sq) {
                c->hits++;
                c->time = now;
                return c->hits;
            }
        }
    }
    gore_impact_cluster_t *dst =
        &g_gore.impact_clusters[g_gore.impact_cluster_cursor % GORE_MAX_IMPACT_CLUSTERS];
    g_gore.impact_cluster_cursor++;
    VectorCopy(origin, dst->origin);
    dst->time = now;
    dst->hits = 1u;
    return 1u;
}

static void gore_spawn_splash_crown(const vec3_t pos, const vec3_t normal,
                                    const vec3_t impact_vel, uint32_t blood_flags,
                                    int count, const float baked_light[3],
                                    const r_effects_config_t *cfg)
{
    if (!g_gore.bridge.spawn_particle || count <= 0)
        return;
    const bool green = (blood_flags & R_BLOOD_FLAG_GREEN) != 0u;
    const float vn = impact_vel ? DotProduct(impact_vel, normal) : 0.0f;
    vec3_t vt = { 0.0f, 0.0f, 0.0f };
    if (impact_vel)
        VectorMA(impact_vel, -vn, normal, vt);
    const float vt_len = VectorLength(vt);
    vec3_t tdir = { 0.0f, 0.0f, 0.0f };
    if (vt_len > 1e-3f)
        VectorScale(vt, 1.0f / vt_len, tdir);

    for (int i = 0; i < count; i++) {
        cl_gore_particle_t sp;
        memset(&sp, 0, sizeof(sp));
        vec3_t rv, tang;
        gore_rand_unit_vec(rv);
        /* Project random impulse onto impact plane + bias along incoming tangential momentum */
        VectorMA(rv, -DotProduct(rv, normal), normal, tang);
        if (vt_len > 25.0f)
            VectorMA(tang, 0.65f, tdir, tang);
        if (VectorNormalize(tang) < 1e-4f)
            gore_rand_unit_vec(tang);
        VectorMA(pos, 1.2f, normal, sp.pos);
        /* Crisp tangential splash crown with modest rebound off the struck plane */
        VectorScale(tang, gore_rand_range(0.75f, 1.0f), sp.vel);
        VectorMA(sp.vel, gore_rand_range(0.24f, 0.58f), normal, sp.vel);
        VectorNormalize(sp.vel);
        VectorScale(sp.vel, gore_rand_range(58.0f, 142.0f), sp.vel);
        VectorSet(sp.accel, 0.0f, 0.0f, GORE_GRAVITY);
        sp.drag = gore_rand_range(0.45f, 0.85f);
        sp.life = gore_rand_range(0.20f, 0.44f);
        /* Jet tile liquid fill is ~23.5% of quad height -> scale quad for crisp visible globs */
        sp.size_start = gore_rand_range(2.2f, 3.8f);
        sp.size_end = 1.0f;
        sp.stretch_scale = 0.020f;
        sp.alpha_start = 0.92f;
        sp.alpha_end = 0.0f;
        sp.inv_softness = 1.0f / 6.0f;
        gore_set_blood_color(green, sp.color, sp.emissive, 0.44f, 0.011f, 0.34f);
        sp.mode = R_FX_MODE_VELOCITY_STRETCH;
        sp.tile_base = R_FX_GORE_TILE_JET;
        sp.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
        sp.priority = GORE_PRIO_AMBIENT;
        /* Only the primary crown droplet paints secondary micro-spatter to protect trace budget */
        sp.phys_mode = (i == 0 && cfg->quality >= R_FX_QUALITY_HIGH) ? GORE_PHYS_BLOOD : GORE_PHYS_NONE;
        sp.blood_flags = (uint8_t)blood_flags;
        g_gore.bridge.spawn_particle(&sp, cfg, baked_light);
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
        /* ~25% marrow-stained fractured bone splinters on red gore */
        const bool is_bone = (!green && (i % 4 == 0));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(origin, gore_rand_range(2.0f, 10.0f), rv, d.pos);
        VectorScale(rv, gore_rand_range(85.0f, 225.0f) * speed_scale, d.vel);
        /* Energetic yet grounded ballistic arcs under -800 u/s^2 gravity */
        d.vel[2] = d.vel[2] * 0.60f + gore_rand_range(30.0f, 105.0f) * speed_scale;
        VectorSet(d.accel, 0.0f, 0.0f, GORE_GRAVITY);
        d.drag = is_bone ? 0.14f : 0.20f;
        d.life = gore_rand_range(1.60f, 2.65f);
        /* Account for atlas tile silhouette margins (meat ~56% radius, bone shaft ~13% width) */
        d.size_start = is_bone ? gore_rand_range(3.8f, 5.8f) : gore_rand_range(3.4f, 6.2f);
        d.size_end = d.size_start * 0.92f;
        d.roll = gore_rand01() * 6.283f;
        d.roll_vel = gore_rand_signed() * 4.4f;
        d.alpha_start = 0.96f;
        d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 6.0f;
        /* Soft wet meat splats with low restitution; fractured cortical bone clatters */
        d.restitution = is_bone ? 0.44f : 0.10f;
        if (is_bone) {
            VectorSet(d.color, 0.88f, 0.83f, 0.74f);
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_BONE_BASE + (gore_rng_u32() & 1u));
        } else if (green) {
            VectorSet(d.color, 0.84f, 0.82f, 0.10f);
            VectorSet(d.emissive, 0.24f, 0.22f, 0.02f);
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_MEAT_BASE + (gore_rng_u32() % 3u));
        } else {
            VectorSet(d.color, 0.84f, 0.74f, 0.74f);
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_MEAT_BASE + (gore_rng_u32() % 3u));
        }
        d.mode = R_FX_MODE_BILLBOARD;
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_BOUNCE;
        d.bounces = is_bone ? 3u : 1u;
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
                                         gore_rand_range(0.95f, 1.25f), NULL, cfg);
            } else {
                g_gore.bridge.emit_decal(origin, normal, normal, R_BLOOD_DECAL_POOL, bflags,
                                         gore_rand_range(0.95f, 1.25f), NULL, cfg);
            }
        }
        return;
    }

    const bool heavy = (subtype == 1) || (count >= 120);
    /* Coalesce multi-pellet shotgun / rapid chaingun TE_BLOOD hits in the same burst so
     * 10-20 pellets hitting one target stay punchy and readable instead of blinding the crosshair. */
    const uint16_t cluster_hits = gore_note_impact_cluster(origin);

    /* 1. Subtle, fast-clearing dark-crimson ballistic mist (never blinds the player's aim) */
    int mist_n = 0;
    if (cluster_hits == 1u) {
        int mist_base = heavy ? 4 : 2;
        mist_n = gore_scale_count(mist_base, 1, cfg);
    } else if (cluster_hits == 2u && heavy) {
        mist_n = 1;
    }
    for (int i = 0; i < mist_n; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(origin, gore_rand_range(0.0f, heavy ? 4.0f : 2.5f), rv, d.pos);
        /* Drift predominantly along the bullet exit vector (-normal) to keep crosshair clear */
        vec3_t exit_dir;
        VectorNegate(normal, exit_dir);
        VectorMA(exit_dir, 0.70f, rv, d.vel);
        VectorNormalize(d.vel);
        VectorScale(d.vel, gore_rand_range(26.0f, heavy ? 78.0f : 56.0f), d.vel);
        VectorSet(d.accel, 0.0f, 0.0f, -95.0f);
        d.drag = 5.2f;
        d.life = gore_rand_range(0.20f, heavy ? 0.38f : 0.32f);
        d.size_start = gore_rand_range(3.8f, heavy ? 6.8f : 5.5f);
        d.size_end = gore_rand_range(10.5f, heavy ? 17.5f : 14.5f);
        d.roll = gore_rand01() * 6.283f;
        d.roll_vel = gore_rand_signed() * 0.35f;
        d.alpha_start = heavy ? 0.36f : 0.28f;
        d.alpha_end = 0.0f;
        d.fade_in_frac = 0.10f;
        d.inv_softness = 1.0f / 14.0f;
        d.curl_amp = 9.0f;
        gore_set_blood_color(green, d.color, d.emissive, 0.38f, 0.009f, 0.28f);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_GORE_TILE_MIST_BASE + (gore_rng_u32() & 3u));
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_NONE;
        g_gore.bridge.spawn_particle(&d, cfg, baked);
    }

    /* 2. Terminal-ballistics droplets: ~70% forward exit cone (-normal) + ~30% subtle entry backspatter */
    int jet_n = 0;
    if (cluster_hits == 1u) {
        int jet_base = heavy ? 10 : max(count / 10, 5);
        jet_n = gore_scale_count(min(jet_base, 11), 3, cfg);
    } else if (cluster_hits <= 3u) {
        jet_n = gore_scale_count(heavy ? 4 : 3, 2, cfg);
    } else if (cluster_hits <= 6u) {
        jet_n = 1;
    }
    for (int i = 0; i < jet_n; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorCopy(origin, d.pos);
        /* In Q2/Q2RE TE_BLOOD, normal points back toward the shooter:
         * forward spatter travels along -normal (bullet momentum); entry backspatter is compact along +normal. */
        const bool is_exit = (cluster_hits > 1u) || ((i % 3) != 0);
        const bool is_splash = (cluster_hits == 1u && i == 0);
        vec3_t axis;
        if (is_exit) VectorNegate(normal, axis); else VectorCopy(normal, axis);
        VectorMA(axis, is_exit ? 0.38f : 0.42f, rv, d.vel);
        VectorNormalize(d.vel);
        if (!is_splash) {
            float spd = is_exit ? gore_rand_range(140.0f, heavy ? 305.0f : 250.0f)
                                : gore_rand_range(50.0f, heavy ? 120.0f : 96.0f);
            VectorScale(d.vel, spd, d.vel);
            VectorSet(d.accel, 0.0f, 0.0f, GORE_GRAVITY);
            d.drag = is_exit ? gore_rand_range(0.24f, 0.50f) : gore_rand_range(0.60f, 1.05f);
            d.life = gore_rand_range(0.26f, heavy ? 0.64f : 0.50f);
            d.size_start = gore_rand_range(2.2f, heavy ? 4.4f : 3.5f);
            d.size_end = 1.10f;
            d.stretch_scale = 0.020f;
            d.alpha_start = 0.94f;
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.tile_base = R_FX_GORE_TILE_JET;
            d.phys_mode = GORE_PHYS_BLOOD;
        } else {
            VectorScale(d.vel, gore_rand_range(34.0f, heavy ? 80.0f : 62.0f), d.vel);
            VectorSet(d.accel, 0.0f, 0.0f, -320.0f);
            d.drag = 4.2f;
            d.life = gore_rand_range(0.13f, 0.24f);
            d.size_start = gore_rand_range(4.2f, heavy ? 7.2f : 5.6f);
            d.size_end = gore_rand_range(8.5f, heavy ? 13.5f : 10.5f);
            d.roll = gore_rand01() * 6.283f;
            d.roll_vel = gore_rand_signed() * 1.8f;
            d.alpha_start = 0.84f;
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = (uint8_t)(R_FX_GORE_TILE_SPLASH_BASE + (gore_rng_u32() & 3u));
            d.phys_mode = GORE_PHYS_NONE;
        }
        d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 7.0f;
        gore_set_blood_color(green, d.color, d.emissive, 0.44f, 0.011f, 0.36f);
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.blood_flags = (uint8_t)bflags;
        g_gore.bridge.spawn_particle(&d, cfg, baked);
    }

    /* 3. Heavy arterial wounds (TE_MOREBLOOD / Q1_TE_BLOODSHOWER) shed 1-2 torn flesh flecks */
    if (heavy && cluster_hits == 1u) {
        int flecks = gore_scale_count(2, 1, cfg);
        gore_spawn_flesh_chunks(origin, flecks, green, 0.65f, baked, cfg);
    }

    /* 4. Pressurized arterial stream(s) on Medium+ (coalesced once per burst) */
    if (cfg->physics_enabled && cfg->quality >= R_FX_QUALITY_MEDIUM && cluster_hits == 1u) {
        const int stream_n = heavy ? 2 : 1;
        for (int s = 0; s < stream_n; s++) {
            vec3_t svel, rv;
            gore_rand_unit_vec(rv);
            vec3_t base_dir;
            /* Primary stream exits with bullet momentum (-normal); secondary spurts from entry */
            if (s == 0) VectorNegate(normal, base_dir); else VectorCopy(normal, base_dir);
            VectorMA(base_dir, 0.34f, rv, svel);
            if (svel[2] < 0.05f) svel[2] += 0.16f;
            VectorNormalize(svel);
            VectorScale(svel, gore_rand_range(170.0f, heavy ? 305.0f : 255.0f), svel);
            /* Cord occupies ~17..24% of ribbon tile height -> scale quad half-width for rich fluid arc */
            gore_spawn_stream(origin, svel, bflags,
                              gore_rand_range(2.6f, heavy ? 4.0f : 3.4f),
                              gore_rand_range(heavy ? 0.85f : 0.72f, heavy ? 1.20f : 1.05f),
                              baked, cfg);
        }
    }

    /* 5. Immediate directional exit-wound backdrop wall/floor spatter probe (-n) */
    if (g_gore.bridge.trace_ray && g_gore.bridge.emit_decal && cluster_hits <= 3u) {
        vec3_t rv, back_dir, probe_end;
        gore_rand_unit_vec(rv);
        VectorNegate(normal, back_dir);
        VectorMA(back_dir, 0.22f, rv, back_dir);
        VectorNormalize(back_dir);
        VectorMA(origin, heavy ? 148.0f : 124.0f, back_dir, probe_end);
        cl_fx_trace_hit_t hit;
        if (g_gore.bridge.trace_ray(origin, probe_end, &hit)) {
            float sin_th = fabsf(DotProduct(back_dir, hit.normal));
            r_blood_decal_style_t st = R_BLOOD_DECAL_BURST;
            if (fabsf(hit.normal[2]) < 0.45f) {
                st = (sin_th < 0.55f) ? R_BLOOD_DECAL_STREAK : R_BLOOD_DECAL_DRIP;
            } else if (hit.normal[2] < -0.55f && cfg->quality >= R_FX_QUALITY_MEDIUM) {
                CL_Gore_RegisterCeilingDripper(hit.endpos, bflags);
            } else if (sin_th < 0.52f) {
                st = R_BLOOD_DECAL_STREAK;
            }
            float dscale = gore_rand_range(heavy ? 0.88f : 0.70f, heavy ? 1.25f : 1.04f);
            g_gore.bridge.emit_decal(hit.endpos, hit.normal, back_dir, st, bflags, dscale, NULL, cfg);
        } else if (cluster_hits == 1u) {
            vec3_t floor_end = { origin[0] + back_dir[0] * 24.0f,
                                 origin[1] + back_dir[1] * 24.0f,
                                 origin[2] - 92.0f };
            if (g_gore.bridge.trace_ray(origin, floor_end, &hit)) {
                r_blood_decal_style_t fst = heavy ? R_BLOOD_DECAL_POOL
                    : (gore_rand01() < 0.45f ? R_BLOOD_DECAL_BURST : R_BLOOD_DECAL_DROPLET);
                g_gore.bridge.emit_decal(hit.endpos, hit.normal, back_dir, fst, bflags,
                                         gore_rand_range(heavy ? 0.78f : 0.62f, heavy ? 1.12f : 0.90f),
                                         NULL, cfg);
            }
        }
        /* Heavy arterial wounds also pool blood onto the floor right underneath the target */
        if (heavy && cluster_hits == 1u) {
            vec3_t down_end = { origin[0], origin[1], origin[2] - 96.0f };
            if (g_gore.bridge.trace_ray(origin, down_end, &hit) && hit.normal[2] > 0.50f) {
                g_gore.bridge.emit_decal(hit.endpos, hit.normal, back_dir, R_BLOOD_DECAL_POOL,
                                         bflags, gore_rand_range(0.85f, 1.18f), NULL, cfg);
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

    /* 1. Punchy, fast-clearing dark-crimson vapor pop (visceral frame-0 punch, zero crosshair clog) */
    const int mist_n = gore_scale_count(6, 2, cfg);
    for (int i = 0; i < mist_n; i++) {
        cl_gore_particle_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        gore_rand_unit_vec(rv);
        VectorMA(origin, gore_rand_range(2.0f, 8.5f), rv, d.pos);
        VectorScale(rv, gore_rand_range(32.0f, 92.0f), d.vel);
        d.vel[2] = d.vel[2] * 0.55f + gore_rand_range(4.0f, 26.0f);
        VectorSet(d.accel, 0.0f, 0.0f, -115.0f);
        d.drag = 4.5f;
        d.life = gore_rand_range(0.30f, 0.56f);
        d.size_start = gore_rand_range(8.0f, 13.0f);
        d.size_end = gore_rand_range(24.0f, 36.0f);
        d.roll = gore_rand01() * 6.283f;
        d.roll_vel = gore_rand_signed() * 0.42f;
        d.alpha_start = 0.46f;
        d.alpha_end = 0.0f;
        d.fade_in_frac = 0.08f;
        d.inv_softness = 1.0f / 16.0f;
        d.curl_amp = 12.0f;
        gore_set_blood_color(green, d.color, d.emissive, 0.40f, 0.009f, 0.30f);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_GORE_TILE_MIST_BASE + (gore_rng_u32() & 3u));
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE | R_FX_FLAG_WET_BLOOD);
        d.priority = GORE_PRIO_IMPACT;
        d.phys_mode = GORE_PHYS_NONE;
        g_gore.bridge.spawn_particle(&d, cfg, baked);
    }

    /* 1b. Multi-scale power-law radial ballistic blood droplet spray + core liquid crown */
    if (g_gore.bridge.spawn_particle) {
        const int drop_n = gore_scale_count(22, 8, cfg);
        for (int i = 0; i < drop_n; i++) {
            cl_gore_particle_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv;
            gore_rand_unit_vec(rv);
            /* Bias upward slightly so droplets form dramatic parabolic fountains */
            rv[2] = rv[2] * 0.72f + 0.24f;
            VectorNormalize(rv);
            VectorMA(origin, gore_rand_range(1.5f, 7.5f), rv, d.pos);

            const int tier = (i < drop_n / 4) ? 0 : ((i < (drop_n * 7) / 10) ? 1 : 2);
            float spd = (tier == 0) ? gore_rand_range(145.0f, 260.0f)
                      : (tier == 1) ? gore_rand_range(195.0f, 345.0f)
                                    : gore_rand_range(240.0f, 410.0f);
            VectorScale(rv, spd, d.vel);
            VectorSet(d.accel, 0.0f, 0.0f, GORE_GRAVITY);
            d.drag = (tier == 0) ? gore_rand_range(0.18f, 0.34f)
                   : (tier == 1) ? gore_rand_range(0.32f, 0.58f)
                                 : gore_rand_range(0.70f, 1.20f);
            d.life = (tier == 0) ? gore_rand_range(0.45f, 0.84f)
                   : (tier == 1) ? gore_rand_range(0.34f, 0.66f)
                                 : gore_rand_range(0.22f, 0.46f);
            /* Calibrated for ~23.5% liquid fill inside R_FX_GORE_TILE_JET so globs read crisply at range */
            d.size_start = (tier == 0) ? gore_rand_range(3.8f, 5.8f)
                         : (tier == 1) ? gore_rand_range(2.4f, 3.8f)
                                       : gore_rand_range(1.4f, 2.4f);
            d.size_end = d.size_start * 0.50f;
            d.stretch_scale = (tier == 2) ? 0.024f : 0.020f;
            d.alpha_start = (tier == 2) ? 0.88f : 0.96f;
            d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 7.0f;
            gore_set_blood_color(green, d.color, d.emissive, 0.48f, 0.011f, 0.40f);
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.tile_base = R_FX_GORE_TILE_JET;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
            d.priority = GORE_PRIO_IMPACT;
            /* Heavy globules & half of mid-scale drops trace BSP to coat nearby walls/floors */
            d.phys_mode = (tier == 0 || (tier == 1 && (i & 1) == 0)) ? GORE_PHYS_BLOOD : GORE_PHYS_NONE;
            d.blood_flags = (uint8_t)bflags;
            g_gore.bridge.spawn_particle(&d, cfg, baked);
        }

        /* Three crisp expanding liquid splash crowns right at the rupture core */
        for (int s = 0; s < 3; s++) {
            cl_gore_particle_t sp;
            memset(&sp, 0, sizeof(sp));
            vec3_t rv;
            gore_rand_unit_vec(rv);
            VectorMA(origin, gore_rand_range(2.0f, 8.0f), rv, sp.pos);
            VectorScale(rv, gore_rand_range(38.0f, 92.0f), sp.vel);
            VectorSet(sp.accel, 0.0f, 0.0f, -380.0f);
            sp.drag = 3.6f;
            sp.life = gore_rand_range(0.16f, 0.28f);
            sp.size_start = gore_rand_range(7.5f, 11.5f);
            sp.size_end = gore_rand_range(16.0f, 24.0f);
            sp.roll = gore_rand01() * 6.283f;
            sp.roll_vel = gore_rand_signed() * 2.2f;
            sp.alpha_start = 0.86f;
            sp.alpha_end = 0.0f;
            sp.inv_softness = 1.0f / 8.0f;
            gore_set_blood_color(green, sp.color, sp.emissive, 0.46f, 0.011f, 0.38f);
            sp.mode = R_FX_MODE_BILLBOARD;
            sp.tile_base = (uint8_t)(R_FX_GORE_TILE_SPLASH_BASE + (gore_rng_u32() & 3u));
            sp.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
            sp.priority = GORE_PRIO_IMPACT;
            sp.phys_mode = GORE_PHYS_NONE;
            sp.blood_flags = (uint8_t)bflags;
            g_gore.bridge.spawn_particle(&sp, cfg, baked);
        }
    }

    /* 2. Dramatic pressurized gravity-arced arterial ribbon streams (Medium+ physics-gated) */
    if (cfg->physics_enabled && cfg->quality >= R_FX_QUALITY_MEDIUM) {
        const int streams = (cfg->quality >= R_FX_QUALITY_HIGH) ? 5 : 4;
        const float base_yaw = gore_rand01() * (float)(2.0 * M_PI);
        for (int i = 0; i < streams; i++) {
            float yaw = base_yaw + ((float)i / (float)streams) * (float)(2.0 * M_PI) +
                        gore_rand_signed() * 0.42f;
            float elev = gore_rand_range(-0.02f, 0.58f);
            float ce = cosf(elev);
            vec3_t dir = { cosf(yaw) * ce, sinf(yaw) * ce, sinf(elev) };
            vec3_t vel;
            VectorScale(dir, gore_rand_range(165.0f, 305.0f), vel);
            gore_spawn_stream(origin, vel, bflags,
                              gore_rand_range(3.6f, 5.4f),
                              gore_rand_range(0.88f, 1.28f),
                              baked, cfg);
        }
    }

    /* 3. Grounded torn flesh chunks & marrow-stained bone splinters (complements 3D gib models) */
    const int chunks = gore_scale_count(12, 4, cfg);
    gore_spawn_flesh_chunks(origin, chunks, green, 1.05f, baked, cfg);

    /* 4. Gravity-timed primary + satellite floor blood pools + 360-degree wall/ceiling spatter */
    if (g_gore.bridge.trace_ray && g_gore.bridge.emit_decal) {
        vec3_t floor_end = { origin[0], origin[1], origin[2] - 112.0f };
        cl_fx_trace_hit_t hit;
        float primary_delay = 0.0f;
        if (g_gore.bridge.trace_ray(origin, floor_end, &hit)) {
            float drop_dist = max(origin[2] - hit.endpos[2], 0.0f);
            float pscale = gore_rand_range(1.15f, 1.55f);
            if (drop_dist > 22.0f) {
                /* Wait for falling blood/gibs to reach floor under -800 u/s^2 gravity */
                float t_fall = sqrtf(2.0f * (drop_dist - 14.0f) / 800.0f);
                primary_delay = Q_clipf(t_fall * 0.85f, 0.06f, 0.55f);
                gore_schedule_pending_pool(hit.endpos, hit.normal,
                                           primary_delay, pscale, bflags);
            } else {
                g_gore.bridge.emit_decal(hit.endpos, hit.normal, NULL, R_BLOOD_DECAL_POOL,
                                         bflags, pscale, NULL, cfg);
            }

            /* Schedule 1..2 gravity-timed offset satellite sub-pools so aftermath reads as messy runoff */
            if (cfg->quality >= R_FX_QUALITY_MEDIUM && hit.normal[2] > 0.55f) {
                const int sub_pools = (cfg->quality >= R_FX_QUALITY_HIGH) ? 2 : 1;
                const float sa0 = gore_rand01() * (float)(2.0 * M_PI);
                for (int s = 0; s < sub_pools; s++) {
                    float sang = sa0 + (float)s * (float)M_PI + gore_rand_signed() * 0.75f;
                    float srad = gore_rand_range(20.0f, 40.0f);
                    vec3_t sstart = { origin[0] + cosf(sang) * srad,
                                      origin[1] + sinf(sang) * srad,
                                      origin[2] };
                    vec3_t send = { sstart[0], sstart[1], sstart[2] - 112.0f };
                    cl_fx_trace_hit_t shit;
                    if (g_gore.bridge.trace_ray(sstart, send, &shit) && shit.normal[2] > 0.55f) {
                        gore_schedule_pending_pool(shit.endpos, shit.normal,
                                                   primary_delay + gore_rand_range(0.08f, 0.24f),
                                                   gore_rand_range(0.62f, 0.96f), bflags);
                    }
                }
            }
        }

        if (cfg->physics_enabled && cfg->quality >= R_FX_QUALITY_MEDIUM) {
            const int probes = (cfg->quality >= R_FX_QUALITY_HIGH) ? 5 : 3;
            const float a0 = gore_rand01() * (float)(2.0 * M_PI);
            for (int p = 0; p < probes; p++) {
                float ang = a0 + ((float)p / (float)probes) * (float)(2.0 * M_PI) +
                            gore_rand_signed() * 0.35f;
                vec3_t pdir = { cosf(ang), sinf(ang), gore_rand_range(-0.14f, 0.34f) };
                VectorNormalize(pdir);
                vec3_t pend;
                VectorMA(origin, 128.0f, pdir, pend);
                if (g_gore.bridge.trace_ray(origin, pend, &hit)) {
                    /* Avoid instant floor teleportation when gib detonates high above a floor */
                    if (hit.normal[2] > 0.55f && (origin[2] - hit.endpos[2]) > 22.0f)
                        continue;
                    float sin_th = fabsf(DotProduct(pdir, hit.normal));
                    r_blood_decal_style_t wst = (fabsf(hit.normal[2]) < 0.45f)
                        ? ((sin_th < 0.55f) ? R_BLOOD_DECAL_STREAK : R_BLOOD_DECAL_DRIP)
                        : R_BLOOD_DECAL_BURST;
                    if (hit.normal[2] < -0.55f)
                        CL_Gore_RegisterCeilingDripper(hit.endpos, bflags);
                    g_gore.bridge.emit_decal(hit.endpos, hit.normal, pdir, wst, bflags,
                                             gore_rand_range(0.85f, 1.25f), NULL, cfg);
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
        /* Forensic impact-angle decal selection: grazing droplets streak along velocity;
         * perpendicular impacts form crisp bursts/droplets; vertical walls form gravity drips. */
        float sin_theta = 1.0f;
        if (speed > 1e-3f) {
            sin_theta = fabsf(DotProduct(vel, normal)) / speed;
        }
        r_blood_decal_style_t st;
        float sc;
        if (is_flesh_chunk) {
            st = is_wall ? ((sin_theta < 0.50f) ? R_BLOOD_DECAL_STREAK : R_BLOOD_DECAL_DRIP)
                         : (speed > 85.0f ? R_BLOOD_DECAL_SKID : R_BLOOD_DECAL_BURST);
            sc = gore_rand_range(0.65f, 0.96f);
        } else {
            if (is_wall) {
                st = (sin_theta < 0.55f && speed > 105.0f) ? R_BLOOD_DECAL_STREAK : R_BLOOD_DECAL_DRIP;
            } else if (sin_theta < 0.50f && speed > 110.0f) {
                st = R_BLOOD_DECAL_STREAK;
            } else if (speed > 180.0f) {
                st = R_BLOOD_DECAL_BURST;
            } else {
                st = R_BLOOD_DECAL_DROPLET;
            }
            sc = gore_rand_range(0.56f, 0.92f);
        }
        g_gore.bridge.emit_decal(pos, normal, vel, st, blood_flags, sc, NULL, cfg);
    }

    /* High-velocity flesh-chunk & heavy droplet impacts erupt into tangential splash crowns */
    if (cfg->quality >= R_FX_QUALITY_MEDIUM && g_gore.bridge.spawn_particle) {
        if (is_flesh_chunk && speed > 110.0f) {
            int crown_n = (cfg->quality >= R_FX_QUALITY_HIGH) ? 3 : 2;
            gore_spawn_splash_crown(pos, normal, vel, blood_flags, crown_n, baked, cfg);
        } else if (!is_flesh_chunk && speed > 205.0f && cfg->quality >= R_FX_QUALITY_HIGH &&
                   gore_rand01() < 0.45f) {
            gore_spawn_splash_crown(pos, normal, vel, blood_flags, 2, baked, cfg);
        }
    }
}

/* ---- Per-Tick Arterial Stream & Ceiling Dripper Simulation (O(1) Idle Skip!) ---- */

void CL_Gore_Tick(float dt, const r_effects_config_t *cfg, uint32_t *io_traces_used)
{
    if (!g_gore.ready || !cfg || !cfg->gore_enabled)
        return;

    /* 1. Active arterial blood streams (0 iterations when active_streams == 0!) */
    if (g_gore.active_streams > 0u) {
        const float drag_mul = max(0.0f, 1.0f - 0.24f * dt);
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
            vec3_t prev, v0;
            VectorCopy(bs->pos, prev);
            VectorCopy(bs->vel, v0);
            bs->vel[0] *= drag_mul;
            bs->vel[1] *= drag_mul;
            bs->vel[2] = bs->vel[2] * drag_mul + GORE_GRAVITY * dt;
            /* Velocity-Verlet midpoint update for clean parabolic arcs */
            bs->pos[0] += 0.5f * (v0[0] + bs->vel[0]) * dt;
            bs->pos[1] += 0.5f * (v0[1] + bs->vel[1]) * dt;
            bs->pos[2] += 0.5f * (v0[2] + bs->vel[2]) * dt;

            if (bs->ribbon_idx >= 0 && g_gore.bridge.update_ribbon_tip) {
                float wscale = max(0.15f, 1.0f - bs->age / bs->life);
                g_gore.bridge.update_ribbon_tip(bs->ribbon_idx, bs->ribbon_gen, bs->pos, wscale);
            }

            if (g_gore.bridge.trace_ray && io_traces_used &&
                *io_traces_used < cfg->max_traces_per_tick) {
                cl_fx_trace_hit_t hit;
                (*io_traces_used)++;
                if (g_gore.bridge.trace_ray(prev, bs->pos, &hit)) {
                    float spd = VectorLength(bs->vel);
                    float sin_th = (spd > 1e-3f) ? (fabsf(DotProduct(bs->vel, hit.normal)) / spd) : 1.0f;
                    r_blood_decal_style_t st = R_BLOOD_DECAL_BURST;
                    if (fabsf(hit.normal[2]) < 0.45f)
                        st = (sin_th < 0.55f) ? R_BLOOD_DECAL_STREAK : R_BLOOD_DECAL_DRIP;
                    else if (hit.normal[2] > 0.60f)
                        st = (sin_th < 0.48f) ? R_BLOOD_DECAL_STREAK
                                              : ((bs->decal_scale > 0.96f) ? R_BLOOD_DECAL_POOL : R_BLOOD_DECAL_BURST);
                    else if (hit.normal[2] < -0.55f)
                        CL_Gore_RegisterCeilingDripper(hit.endpos, bs->blood_flags);

                    if (g_gore.bridge.emit_decal) {
                        g_gore.bridge.emit_decal(hit.endpos, hit.normal, bs->vel, st,
                                                 bs->blood_flags, bs->decal_scale, NULL, cfg);
                    }
                    if (cfg->quality >= R_FX_QUALITY_MEDIUM && g_gore.bridge.spawn_particle) {
                        vec3_t sbaked = { 0.72f, 0.72f, 0.74f };
                        if (g_gore.bridge.sample_light)
                            g_gore.bridge.sample_light(hit.endpos, cfg, sbaked);
                        int crown_n = (cfg->quality >= R_FX_QUALITY_HIGH) ? 3 : 2;
                        gore_spawn_splash_crown(hit.endpos, hit.normal, bs->vel,
                                                bs->blood_flags, crown_n, sbaked, cfg);
                    }
                    bs->active = false;
                    continue;
                }
            }
            live++;
        }
        g_gore.active_streams = live;
    }

    /* 2. Gravity-timed pending floor blood pools (0 iterations when idle) */
    if (g_gore.active_pending_pools > 0u) {
        uint32_t live = 0u;
        for (uint32_t i = 0u; i < GORE_MAX_PENDING_POOLS; i++) {
            gore_pending_pool_t *pp = &g_gore.pending_pools[i];
            if (!pp->active)
                continue;
            pp->delay -= dt;
            if (pp->delay <= 0.0f) {
                if (g_gore.bridge.emit_decal) {
                    g_gore.bridge.emit_decal(pp->pos, pp->normal, NULL, R_BLOOD_DECAL_POOL,
                                             pp->blood_flags, pp->scale, NULL, cfg);
                }
                pp->active = false;
                continue;
            }
            live++;
        }
        g_gore.active_pending_pools = live;
    }

    /* 3. Soaked ceiling drippers (0 iterations when active_drippers == 0!) */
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
                    VectorSet(d.vel, gore_rand_signed() * 4.0f, gore_rand_signed() * 4.0f, -15.0f);
                    VectorSet(d.accel, 0.0f, 0.0f, GORE_GRAVITY);
                    d.drag = 0.10f;
                    d.life = 1.4f;
                    d.size_start = 1.4f;
                    d.size_end = 1.0f;
                    d.stretch_scale = 0.015f;
                    d.alpha_start = 0.88f;
                    d.alpha_end = 0.0f;
                    d.inv_softness = 1.0f / 6.0f;
                    gore_set_blood_color(green, d.color, d.emissive, 0.42f, 0.010f, 0.32f);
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
                        g_gore.bridge.emit_decal(hit.endpos, hit.normal, NULL, R_BLOOD_DECAL_POOL,
                                                 cd->blood_flags, gore_rand_range(0.60f, 0.84f),
                                                 NULL, cfg);
                    }
                }
            }
        }
        g_gore.active_drippers = live;
    }
}
