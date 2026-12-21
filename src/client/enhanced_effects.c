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
 * REND-22: Unified SoA Enhanced Effects simulation engine, BSE-inspired
 * organic explosion rigs, continuous trails, zero-lag attached emitters,
 * 13-family 3D weapon & monster muzzle flashes, hitscan tracers, Blood &
 * Enhanced Gore (arterial streams, ceiling drippers, gib trails, underwater
 * diffusion plumes), distortion wakes/shockwaves, and static-world impact
 * decals across all 22 id Tech 2 profiles.
 */

#include "client/enhanced_effects.h"
#include "client/gore.h"
#include "renderer/enhanced_fx.h"
#include "renderer/decals.h"
#include "renderer/liquids.h"
#include "renderer/presentation_fx.h"
#include "renderer/renderer_backend.h"
#include "common/common.h"
#include "common/jobs.h"
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "client.h"
#include "common/cmodel.h"
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FX_MAX_PARTICLES       R_FX_MAX_GPU_INSTANCES
#define FX_MAX_RIBBONS         1024u
#define FX_RIBBON_MAX_POINTS   28u
#define FX_MAX_DISTORT_RINGS   256u
#define FX_MAX_DISTORT_RIBBONS 128u
#define FX_MAX_RIGS            32u
#define FX_MAX_EMITTERS        192u
#define FX_MAX_ATTACHED        2048u
#define FX_MAX_PENDING_SHOTS   32u
#define FX_MAX_PENDING_IMPACTS 64u
#define FX_LIGHT_CACHE_SIZE    512u
#define FX_LIGHT_CACHE_CELL    64.0f
#define FX_NO_RIG              255u

enum {
    FX_PRIO_AMBIENT = 0,
    FX_PRIO_TRAIL   = 1,
    FX_PRIO_IMPACT  = 2,
    FX_PRIO_EXPLO   = 3,
    FX_PRIO_MUZZLE  = 4,
};

enum {
    FX_PHYS_NONE   = 0,
    FX_PHYS_BOUNCE = 1,
    FX_PHYS_KILL   = 2,
    FX_PHYS_BLOOD  = 3,
};

typedef struct {
    uint32_t  count;
    uint32_t  capacity;
    uint32_t  phys_active_count;
    void     *slab;
    float    *pos_x;
    float    *pos_y;
    float    *pos_z;
    float    *prev_x;
    float    *prev_y;
    float    *prev_z;
    float    *vel_x;
    float    *vel_y;
    float    *vel_z;
    float    *accel_x;
    float    *accel_y;
    float    *accel_z;
    float    *drag;
    float    *age;
    float    *inv_life;
    float    *size_start;
    float    *size_end;
    float    *roll;
    float    *roll_vel;
    float    *alpha_start;
    float    *alpha_end;
    float    *fade_in_frac;
    float    *color_r;
    float    *color_g;
    float    *color_b;
    float    *emissive_r;
    float    *emissive_g;
    float    *emissive_b;
    float    *emissive_decay;
    float    *baked_r;
    float    *baked_g;
    float    *baked_b;
    float    *aux_x;
    float    *aux_y;
    float    *aux_z;
    float    *inv_softness;
    float    *stretch_scale;
    float    *curl_amp;
    float    *restitution;
    uint16_t *flags;
    uint16_t *seed;
    uint8_t  *mode;
    uint8_t  *tile_base;
    uint8_t  *tile_count;
    uint8_t  *priority;
    uint8_t  *phys_mode;
    uint8_t  *bounces_left;
    uint8_t  *blood_flags;
    /* Per-tick kill mask (valid inside Tick only) */
    uint8_t  *killed;
} fx_particle_pool_t;

typedef struct {
    vec3_t   pos;
    vec3_t   vel;
    vec3_t   accel;
    vec3_t   aux;
    vec3_t   color;
    vec3_t   emissive;
    float    life;
    float    drag;
    float    size_start;
    float    size_end;
    float    roll;
    float    roll_vel;
    float    alpha_start;
    float    alpha_end;
    float    fade_in_frac;
    float    emissive_decay;
    float    inv_softness;
    float    stretch_scale;
    float    curl_amp;
    float    restitution;
    uint16_t flags;
    uint8_t  mode;
    uint8_t  tile_base;
    uint8_t  tile_count;
    uint8_t  priority;
    uint8_t  phys_mode;
    uint8_t  bounces;
    uint8_t  blood_flags;
} fx_particle_desc_t;

typedef struct {
    vec3_t pos;
    vec3_t vel;
    float  birth_time;
    float  u_coord;
    float  width_scale;
    float  alpha_scale;
} fx_ribbon_pt_t;

typedef struct {
    bool           active;
    int            entity_num;
    int            trail_kind;
    uint32_t       generation;
    uint16_t       head;
    uint16_t       count;
    float          total_length;
    float          last_update_time;
    float          point_life;
    float          min_sample_dist;
    float          half_width;
    float          width_end_scale;
    float          u_scale;
    float          alpha;
    vec3_t         color;
    vec3_t         emissive;
    vec3_t         baked;
    uint16_t       flags;
    uint8_t        tile;
    fx_ribbon_pt_t pts[FX_RIBBON_MAX_POINTS];
} fx_ribbon_t;

typedef struct {
    bool     active;
    vec3_t   origin;
    vec3_t   normal;
    vec3_t   sheen;
    float    birth_time;
    float    life;
    float    radius_start;
    float    radius_end;
    float    strength;
    float    roll;
    float    inv_softness;
    uint8_t  mode;
    uint16_t flags;
} fx_distort_ring_t;

typedef struct {
    bool           active;
    int            entity_num;
    uint16_t       head;
    uint16_t       count;
    float          total_length;
    float          last_update_time;
    float          point_life;
    float          half_width;
    float          width_end_scale;
    float          strength;
    float          u_scale;
    vec3_t         sheen;
    uint16_t       flags;
    fx_ribbon_pt_t pts[FX_RIBBON_MAX_POINTS];
} fx_distort_ribbon_t;

typedef enum {
    FX_EMIT_CAT_ORB = 0,
    FX_EMIT_CAT_MUZZLE,
    FX_EMIT_CAT_LIGHTNING,
    FX_EMIT_CAT_BEAM_MUZZLE,
    FX_EMIT_CAT_ENERGY_BEAM,
} fx_emitter_cat_t;

typedef struct {
    bool             active;
    fx_emitter_cat_t cat;
    int              key;
    int              owner_view;
    int              kind;
    int              flags;
    vec3_t           origin;
    vec3_t           end_pos; /* forward for muzzle, end for lightning/beam */
    vec3_t           right;
    vec3_t           local_offset;
    vec3_t           view_origin;
    vec3_t           color;
    float            scale;
    float            birth_time;
    float            life;
    float            last_touch_time;
    uint32_t         seed;
    bool             has_view_lock;
    bool             has_entity_offset;
} fx_emitter_t;

typedef struct {
    vec3_t origin;
    vec3_t forward;
    float  time;
    int    bullets_left;
    int    flags;
} fx_pending_shot_t;

typedef struct {
    vec3_t pos;
    float  time;
} fx_pending_impact_t;

typedef struct {
    vec3_t   pos;
    float    time;
    int      kind;
    uint16_t hits;
} fx_impact_cluster_t;

#define FX_MAX_IMPACT_CLUSTERS 16u

typedef struct {
    int32_t  qx, qy, qz;
    float    stamp;
    vec3_t   rgb;
    bool     valid;
} fx_light_cache_entry_t;

typedef struct {
    uint32_t key;
    uint32_t idx;
} fx_sort_item_t;

typedef struct {
    bool                        initialized;
    bool                        has_time;
    bool                        has_world_time;
    int64_t                     last_time_msec;
    float                       sim_time;
    float                       world_time_sec;
    float                       last_dt;
    uint32_t                    rng;
    uint32_t                    evict_cursor;
    uint32_t                    phys_trace_cursor;
    uint32_t                    last_traces_used;
    uint32_t                    blood_decals_this_tick;
    uint32_t                    blood_pools_this_tick;
    uint32_t                    next_ribbon_gen;
    uint32_t                    active_muzzle_count;
    uint32_t                    active_ribbon_hwm;
    uint32_t                    active_emitter_hwm;
    uint32_t                    active_distort_ring_hwm;
    uint32_t                    active_distort_ribbon_hwm;
    uint32_t                    pool_fx_cap;
    uint32_t                    pool_ribbon_cap;
    bool                        pool_has_distort;
    bool                        pool_has_blood;
    cl_fx_runtime_hooks_t       hooks;
    fx_particle_pool_t         *pool;
    fx_ribbon_t                *ribbons;
    fx_distort_ring_t          *distort_rings;
    fx_distort_ribbon_t        *distort_ribbons;
    fx_emitter_t               *emitters;
    fx_light_cache_entry_t     *light_cache;
    fx_pending_shot_t           shots[FX_MAX_PENDING_SHOTS];
    uint32_t                    shot_count;
    fx_pending_impact_t         impacts[FX_MAX_PENDING_IMPACTS];
    uint32_t                    impact_count;
    fx_impact_cluster_t         impact_clusters[FX_MAX_IMPACT_CLUSTERS];
    uint32_t                    impact_cluster_cursor;
    /* Per-frame output buffers (reused with zero per-frame allocations) */
    r_gpu_fx_instance_t        *out_fx;
    r_gpu_fx_instance_t        *scratch_fx;
    r_gpu_fx_distort_instance_t *out_distort;
    uint16_t                   *out_blood_indices;
    fx_sort_item_t             *sort_a;
    fx_sort_item_t             *sort_b;
} fx_sim_state_t;

static fx_sim_state_t g_fx;

/* ---- Fast deterministic RNG, vector & math helpers ---- */

static inline float fx_fast_sin(float x)
{
    /* Fast continuous parabolic sine approximation (max error ~0.056, branch-light, SIMD-friendly) */
    const float inv_2pi = 0.15915494309189535f;
    const float two_pi = 6.283185307179586f;
    const float pi = 3.141592653589793f;
    x -= floorf((x + pi) * inv_2pi) * two_pi;
    const float y = (1.2732395447351628f - 0.4052847345693511f * fabsf(x)) * x;
    return 0.225f * (y * fabsf(y) - y) + y;
}

static inline float fx_fast_cos(float x)
{
    return fx_fast_sin(x + 1.5707963267948966f);
}

static inline float fx_fast_exp_neg(float x)
{
    /* Stable 2nd-order Padé approximation for exp(-x), x >= 0 (<0.04% error for x <= 0.15) */
    if (x <= 0.0f) return 1.0f;
    return 1.0f / (1.0f + x + 0.5f * x * x);
}

static inline float fx_world_time_sec(void)
{
    if (g_fx.has_world_time)
        return g_fx.world_time_sec;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (cls.state == ca_active)
        return (float)cl.time * 0.001f;
#endif
    return g_fx.sim_time;
}

static bool fx_contains_nocase(const char *hay, const char *needle)
{
    if (!hay || !needle || !needle[0])
        return false;
    for (const char *h = hay; *h; h++) {
        const char *a = h;
        const char *b = needle;
        while (*a && *b) {
            char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + ('a' - 'A')) : *a;
            char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + ('a' - 'A')) : *b;
            if (ca != cb)
                break;
            a++;
            b++;
        }
        if (!*b)
            return true;
    }
    return false;
}

static inline uint32_t fx_rng_u32(void)
{
    uint32_t x = g_fx.rng ? g_fx.rng : 0x243F6A88u;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    g_fx.rng = x;
    return x;
}

static inline float fx_rand01(void)
{
    return (float)(fx_rng_u32() >> 8u) * (1.0f / 16777216.0f);
}

static inline float fx_rand_range(float lo, float hi)
{
    return lo + fx_rand01() * (hi - lo);
}

static inline float fx_rand_signed(void)
{
    return fx_rand01() * 2.0f - 1.0f;
}

static void fx_make_ortho(const vec3_t n, vec3_t out_u, vec3_t out_v)
{
    vec3_t ref = { 0.0f, 0.0f, 1.0f };
    if (fabsf(n[2]) > 0.92f)
        VectorSet(ref, 1.0f, 0.0f, 0.0f);
    CrossProduct(ref, n, out_u);
    if (VectorNormalize(out_u) < 1e-4f)
        VectorSet(out_u, 1.0f, 0.0f, 0.0f);
    CrossProduct(n, out_u, out_v);
    VectorNormalize(out_v);
}

static void fx_rand_unit_vec(vec3_t out)
{
    float z = fx_rand_signed();
    float a = fx_rand01() * (float)(2.0 * M_PI);
    float r = sqrtf(max(0.0f, 1.0f - z * z));
    out[0] = r * cosf(a);
    out[1] = r * sinf(a);
    out[2] = z;
}

/* ---- Default engine runtime hooks (overridable in unit tests) ---- */

#ifndef FNTECH2_JOBS_TEST_ONLY
static int fx_classify_surface_material(const char *surf_name, int surf_flags)
{
    if (surf_flags & (SURF_WARP | SURF_FLOWING))
        return CL_FX_MAT_WATER;
    if (surf_flags & SURF_TRANS_MASK)
        return CL_FX_MAT_GLASS;
    if (!surf_name || !surf_name[0])
        return CL_FX_MAT_DEFAULT;
    if (fx_contains_nocase(surf_name, "metal") || fx_contains_nocase(surf_name, "steel") ||
        fx_contains_nocase(surf_name, "grate") || fx_contains_nocase(surf_name, "pipe") ||
        fx_contains_nocase(surf_name, "mach")  || fx_contains_nocase(surf_name, "tech"))
        return CL_FX_MAT_METAL;
    if (fx_contains_nocase(surf_name, "wood") || fx_contains_nocase(surf_name, "crate") ||
        fx_contains_nocase(surf_name, "plank"))
        return CL_FX_MAT_WOOD;
    if (fx_contains_nocase(surf_name, "dirt") || fx_contains_nocase(surf_name, "mud") ||
        fx_contains_nocase(surf_name, "sand") || fx_contains_nocase(surf_name, "grass") ||
        fx_contains_nocase(surf_name, "snow"))
        return CL_FX_MAT_DIRT;
    if (fx_contains_nocase(surf_name, "glass") || fx_contains_nocase(surf_name, "wind"))
        return CL_FX_MAT_GLASS;
    return CL_FX_MAT_STONE;
}

static bool fx_default_trace_ray(const float start[3], const float end[3],
                                 cl_fx_trace_hit_t *out_hit)
{
    if (!out_hit || !cl.bsp || !cl.bsp->nodes)
        return false;
    trace_t tr;
    CM_BoxTrace(&tr, start, end, vec3_origin, vec3_origin, cl.bsp->nodes, MASK_SOLID, false);
    if (tr.fraction >= 1.0f || tr.startsolid || tr.allsolid)
        return false;
    if (tr.surface && (tr.surface->flags & SURF_SKY))
        return false;
    out_hit->hit = true;
    out_hit->fraction = tr.fraction;
    VectorCopy(tr.endpos, out_hit->endpos);
    VectorCopy(tr.plane.normal, out_hit->normal);
    out_hit->surface_material = tr.surface
        ? fx_classify_surface_material(tr.surface->name, tr.surface->flags)
        : CL_FX_MAT_DEFAULT;
    return true;
}

static bool fx_default_sample_light(const float origin[3], float out_rgb[3])
{
    if (!out_rgb)
        return false;
    if (cls.state == ca_active && cl.bsp) {
        R_LightPoint(origin, out_rgb);
        out_rgb[0] = Q_clipf(out_rgb[0], 0.08f, 2.0f);
        out_rgb[1] = Q_clipf(out_rgb[1], 0.08f, 2.0f);
        out_rgb[2] = Q_clipf(out_rgb[2], 0.08f, 2.0f);
        return true;
    }
    VectorSet(out_rgb, 0.72f, 0.72f, 0.74f);
    return true;
}

static uint32_t fx_default_resolve_palette(int32_t color_index)
{
    if (color_index < 0)
        return (uint32_t)color_index;
    return d_8to24table[color_index & 255];
}

static bool fx_default_is_submerged(const float origin[3])
{
    if (!origin || cls.state != ca_active || !cl.bsp)
        return false;
    return (CL_PointContents(origin) & MASK_WATER) != 0;
}

static void fx_default_spawn_blood_decal(const float origin[3], const float normal[3],
                                         const float vel[3], r_blood_decal_style_t style,
                                         uint32_t flags, float scale,
                                         const float baked_light[3])
{
    if (cls.state != ca_active || !cl.bsp)
        return;
    R_BloodDecals_Add(origin, normal, vel, style, flags, scale, fx_world_time_sec(), baked_light);
}

static void fx_default_add_ripple(const float origin[3], float radius, float strength)
{
    if (R_Liquids_WantsInteractiveRipples())
        R_LiquidRipples_Add(origin, radius, strength, fx_world_time_sec());
}
#endif

static bool fx_trace_ray(const vec3_t start, const vec3_t end, cl_fx_trace_hit_t *hit)
{
    memset(hit, 0, sizeof(*hit));
    if (g_fx.hooks.trace_ray)
        return g_fx.hooks.trace_ray(start, end, hit);
    return false;
}

static bool fx_is_submerged(const vec3_t pos)
{
    if (g_fx.hooks.is_submerged)
        return g_fx.hooks.is_submerged(pos);
    return false;
}

static void fx_sample_baked_light(const vec3_t pos, const r_effects_config_t *cfg, vec3_t out)
{
    if (!cfg->lighting_enabled || !g_fx.hooks.sample_baked_light || !g_fx.light_cache) {
        VectorSet(out, 0.78f, 0.78f, 0.80f);
        return;
    }
    int32_t qx = (int32_t)floorf(pos[0] * (1.0f / FX_LIGHT_CACHE_CELL));
    int32_t qy = (int32_t)floorf(pos[1] * (1.0f / FX_LIGHT_CACHE_CELL));
    int32_t qz = (int32_t)floorf(pos[2] * (1.0f / FX_LIGHT_CACHE_CELL));
    uint32_t h = ((uint32_t)qx * 73856093u ^ (uint32_t)qy * 19349663u ^ (uint32_t)qz * 83492791u) &
                 (FX_LIGHT_CACHE_SIZE - 1u);
    fx_light_cache_entry_t *e = &g_fx.light_cache[h];
    if (e->valid && e->qx == qx && e->qy == qy && e->qz == qz &&
        fabsf(g_fx.sim_time - e->stamp) < 0.75f) {
        VectorCopy(e->rgb, out);
        return;
    }
    if (!g_fx.hooks.sample_baked_light(pos, out)) {
        VectorSet(out, 0.78f, 0.78f, 0.80f);
    }
    e->qx = qx; e->qy = qy; e->qz = qz;
    e->stamp = g_fx.sim_time;
    VectorCopy(out, e->rgb);
    e->valid = true;
}

static void fx_unpack_palette_rgb(int32_t color, vec3_t out)
{
    uint32_t rgba = g_fx.hooks.resolve_palette_rgba
        ? g_fx.hooks.resolve_palette_rgba(color)
        : 0xFFFFFFFFu;
    out[0] = (float)(rgba & 0xFFu) * (1.0f / 255.0f);
    out[1] = (float)((rgba >> 8u) & 0xFFu) * (1.0f / 255.0f);
    out[2] = (float)((rgba >> 16u) & 0xFFu) * (1.0f / 255.0f);
}

static int fx_scale_count(int base, int min_count, const r_effects_config_t *cfg)
{
    int s = (int)lroundf((float)base * cfg->density_scale);
    return s < min_count ? min_count : s;
}

/* ---- Lazy, tier-sized pool allocation (0 B allocated when r_effects_quality == 0!) ---- */

static void fx_free_pools(void);

static size_t fx_align_up(size_t v, size_t align)
{
    return (v + (align - 1u)) & ~(align - 1u);
}

static void fx_free_particle_pool(fx_particle_pool_t *p)
{
    if (!p)
        return;
    free(p->slab);
    free(p);
}

static fx_particle_pool_t *fx_alloc_particle_pool(uint32_t cap, const fx_particle_pool_t *old_p)
{
    fx_particle_pool_t *p = (fx_particle_pool_t *)calloc(1, sizeof(*p));
    if (!p)
        return NULL;

    const size_t f_bytes   = fx_align_up((size_t)cap * sizeof(float), 16u);
    const size_t u16_bytes = fx_align_up((size_t)cap * sizeof(uint16_t), 16u);
    const size_t u8_bytes  = fx_align_up((size_t)cap * sizeof(uint8_t), 16u);
    const size_t total = f_bytes * 39u + u16_bytes * 2u + u8_bytes * 8u;
    byte *slab = (byte *)calloc(1, total);
    if (!slab) {
        free(p);
        return NULL;
    }

    size_t off = 0u;
    p->slab = slab;
    p->capacity = cap;
#define FX_BIND_F(field)   do { p->field = (float *)(slab + off);    off += f_bytes;   } while (0)
#define FX_BIND_U16(field) do { p->field = (uint16_t *)(slab + off); off += u16_bytes; } while (0)
#define FX_BIND_U8(field)  do { p->field = (uint8_t *)(slab + off);  off += u8_bytes;  } while (0)
    FX_BIND_F(pos_x); FX_BIND_F(pos_y); FX_BIND_F(pos_z);
    FX_BIND_F(prev_x); FX_BIND_F(prev_y); FX_BIND_F(prev_z);
    FX_BIND_F(vel_x); FX_BIND_F(vel_y); FX_BIND_F(vel_z);
    FX_BIND_F(accel_x); FX_BIND_F(accel_y); FX_BIND_F(accel_z);
    FX_BIND_F(drag); FX_BIND_F(age); FX_BIND_F(inv_life);
    FX_BIND_F(size_start); FX_BIND_F(size_end);
    FX_BIND_F(roll); FX_BIND_F(roll_vel);
    FX_BIND_F(alpha_start); FX_BIND_F(alpha_end); FX_BIND_F(fade_in_frac);
    FX_BIND_F(color_r); FX_BIND_F(color_g); FX_BIND_F(color_b);
    FX_BIND_F(emissive_r); FX_BIND_F(emissive_g); FX_BIND_F(emissive_b);
    FX_BIND_F(emissive_decay);
    FX_BIND_F(baked_r); FX_BIND_F(baked_g); FX_BIND_F(baked_b);
    FX_BIND_F(aux_x); FX_BIND_F(aux_y); FX_BIND_F(aux_z);
    FX_BIND_F(inv_softness); FX_BIND_F(stretch_scale);
    FX_BIND_F(curl_amp); FX_BIND_F(restitution);
    FX_BIND_U16(flags); FX_BIND_U16(seed);
    FX_BIND_U8(mode); FX_BIND_U8(tile_base); FX_BIND_U8(tile_count);
    FX_BIND_U8(priority); FX_BIND_U8(phys_mode); FX_BIND_U8(bounces_left);
    FX_BIND_U8(blood_flags); FX_BIND_U8(killed);
#undef FX_BIND_F
#undef FX_BIND_U16
#undef FX_BIND_U8
    (void)off;

    if (old_p && old_p->count > 0u) {
        const uint32_t copy_n = min(old_p->count, cap);
        p->count = copy_n;
#define FX_COPY_ARR(field) memcpy(p->field, old_p->field, (size_t)copy_n * sizeof(*(p->field)))
        FX_COPY_ARR(pos_x); FX_COPY_ARR(pos_y); FX_COPY_ARR(pos_z);
        FX_COPY_ARR(prev_x); FX_COPY_ARR(prev_y); FX_COPY_ARR(prev_z);
        FX_COPY_ARR(vel_x); FX_COPY_ARR(vel_y); FX_COPY_ARR(vel_z);
        FX_COPY_ARR(accel_x); FX_COPY_ARR(accel_y); FX_COPY_ARR(accel_z);
        FX_COPY_ARR(drag); FX_COPY_ARR(age); FX_COPY_ARR(inv_life);
        FX_COPY_ARR(size_start); FX_COPY_ARR(size_end);
        FX_COPY_ARR(roll); FX_COPY_ARR(roll_vel);
        FX_COPY_ARR(alpha_start); FX_COPY_ARR(alpha_end); FX_COPY_ARR(fade_in_frac);
        FX_COPY_ARR(color_r); FX_COPY_ARR(color_g); FX_COPY_ARR(color_b);
        FX_COPY_ARR(emissive_r); FX_COPY_ARR(emissive_g); FX_COPY_ARR(emissive_b);
        FX_COPY_ARR(emissive_decay);
        FX_COPY_ARR(baked_r); FX_COPY_ARR(baked_g); FX_COPY_ARR(baked_b);
        FX_COPY_ARR(aux_x); FX_COPY_ARR(aux_y); FX_COPY_ARR(aux_z);
        FX_COPY_ARR(inv_softness); FX_COPY_ARR(stretch_scale);
        FX_COPY_ARR(curl_amp); FX_COPY_ARR(restitution);
        FX_COPY_ARR(flags); FX_COPY_ARR(seed);
        FX_COPY_ARR(mode); FX_COPY_ARR(tile_base); FX_COPY_ARR(tile_count);
        FX_COPY_ARR(priority); FX_COPY_ARR(phys_mode); FX_COPY_ARR(bounces_left);
        FX_COPY_ARR(blood_flags); FX_COPY_ARR(killed);
#undef FX_COPY_ARR
    }
    return p;
}

static bool fx_ensure_blood_out_buf(void)
{
    if (g_fx.out_blood_indices)
        return true;
    g_fx.out_blood_indices = (uint16_t *)calloc(R_FX_MAX_BLOOD_INDICES, sizeof(*g_fx.out_blood_indices));
    g_fx.pool_has_blood = (g_fx.out_blood_indices != NULL);
    return g_fx.pool_has_blood;
}

static bool fx_ensure_distort_pools(void)
{
    if (g_fx.pool_has_distort && g_fx.distort_rings && g_fx.distort_ribbons && g_fx.out_distort)
        return true;
    if (!g_fx.distort_rings)
        g_fx.distort_rings = (fx_distort_ring_t *)calloc(FX_MAX_DISTORT_RINGS, sizeof(*g_fx.distort_rings));
    if (!g_fx.distort_ribbons)
        g_fx.distort_ribbons = (fx_distort_ribbon_t *)calloc(FX_MAX_DISTORT_RIBBONS, sizeof(*g_fx.distort_ribbons));
    if (!g_fx.out_distort)
        g_fx.out_distort = (r_gpu_fx_distort_instance_t *)calloc(R_FX_MAX_GPU_DISTORT, sizeof(*g_fx.out_distort));
    if (!g_fx.distort_rings || !g_fx.distort_ribbons || !g_fx.out_distort) {
        free(g_fx.distort_rings); g_fx.distort_rings = NULL;
        free(g_fx.distort_ribbons); g_fx.distort_ribbons = NULL;
        free(g_fx.out_distort); g_fx.out_distort = NULL;
        g_fx.pool_has_distort = false;
        return false;
    }
    g_fx.pool_has_distort = true;
    return true;
}

static bool fx_ensure_pools(void)
{
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    const uint32_t want_fx = min(max(cfg.max_particles, 2048u), (uint32_t)FX_MAX_PARTICLES);
    const uint32_t want_rib = min(max(cfg.max_ribbons, 128u), (uint32_t)FX_MAX_RIBBONS);

    if (g_fx.pool && g_fx.pool_fx_cap >= want_fx && g_fx.pool_ribbon_cap >= want_rib) {
        if (cfg.distortion_enabled && !g_fx.pool_has_distort)
            (void)fx_ensure_distort_pools();
        return true;
    }

    if (!g_fx.emitters)
        g_fx.emitters = (fx_emitter_t *)calloc(FX_MAX_EMITTERS, sizeof(*g_fx.emitters));
    if (!g_fx.light_cache)
        g_fx.light_cache = (fx_light_cache_entry_t *)calloc(FX_LIGHT_CACHE_SIZE, sizeof(*g_fx.light_cache));
    if (g_fx.pool_ribbon_cap < want_rib) {
        fx_ribbon_t *nr = (fx_ribbon_t *)calloc(want_rib, sizeof(*nr));
        if (!nr) {
            fx_free_pools();
            return false;
        }
        if (g_fx.ribbons && g_fx.pool_ribbon_cap > 0)
            memcpy(nr, g_fx.ribbons, g_fx.pool_ribbon_cap * sizeof(*nr));
        free(g_fx.ribbons);
        g_fx.ribbons = nr;
        g_fx.pool_ribbon_cap = want_rib;
    }
    if (!g_fx.pool || g_fx.pool_fx_cap < want_fx) {
        fx_particle_pool_t *np = fx_alloc_particle_pool(want_fx, g_fx.pool);
        r_gpu_fx_instance_t *nf = (r_gpu_fx_instance_t *)calloc(want_fx, sizeof(*nf));
        r_gpu_fx_instance_t *ns = (r_gpu_fx_instance_t *)calloc(want_fx, sizeof(*ns));
        fx_sort_item_t *sa = (fx_sort_item_t *)calloc(want_fx, sizeof(*sa));
        fx_sort_item_t *sb = (fx_sort_item_t *)calloc(want_fx, sizeof(*sb));
        if (!np || !nf || !ns || !sa || !sb) {
            fx_free_particle_pool(np);
            free(nf); free(ns); free(sa); free(sb);
            fx_free_pools();
            return false;
        }
        fx_free_particle_pool(g_fx.pool); g_fx.pool = np;
        free(g_fx.out_fx); g_fx.out_fx = nf;
        free(g_fx.scratch_fx); g_fx.scratch_fx = ns;
        free(g_fx.sort_a); g_fx.sort_a = sa;
        free(g_fx.sort_b); g_fx.sort_b = sb;
        g_fx.pool_fx_cap = want_fx;
    }

    if (!g_fx.pool || !g_fx.ribbons || !g_fx.emitters || !g_fx.light_cache ||
        !g_fx.out_fx || !g_fx.scratch_fx || !g_fx.sort_a || !g_fx.sort_b) {
        /* Transient OOM: free partial pools only; keep callbacks/hooks registered */
        fx_free_pools();
        return false;
    }

    if (cfg.distortion_enabled)
        (void)fx_ensure_distort_pools();
    return true;
}

static void fx_free_pools(void)
{
    fx_free_particle_pool(g_fx.pool); g_fx.pool = NULL;
    free(g_fx.ribbons); g_fx.ribbons = NULL;
    free(g_fx.distort_rings); g_fx.distort_rings = NULL;
    free(g_fx.distort_ribbons); g_fx.distort_ribbons = NULL;
    free(g_fx.emitters); g_fx.emitters = NULL;
    free(g_fx.light_cache); g_fx.light_cache = NULL;
    free(g_fx.out_fx); g_fx.out_fx = NULL;
    free(g_fx.scratch_fx); g_fx.scratch_fx = NULL;
    free(g_fx.out_distort); g_fx.out_distort = NULL;
    free(g_fx.out_blood_indices); g_fx.out_blood_indices = NULL;
    free(g_fx.sort_a); g_fx.sort_a = NULL;
    free(g_fx.sort_b); g_fx.sort_b = NULL;
    g_fx.pool_fx_cap = 0;
    g_fx.pool_ribbon_cap = 0;
    g_fx.pool_has_distort = false;
    g_fx.pool_has_blood = false;
    g_fx.active_muzzle_count = 0;
    g_fx.active_ribbon_hwm = 0;
    g_fx.active_emitter_hwm = 0;
    g_fx.active_distort_ring_hwm = 0;
    g_fx.active_distort_ribbon_hwm = 0;
}

static void fx_on_quality_changed(int old_q, int new_q)
{
    (void)old_q;
    CL_EnhancedFX_Clear();
    if (new_q == R_FX_QUALITY_CLASSIC) {
        fx_free_pools();
        R_BloodDecals_Clear();
    }
}

static void fx_swap_remove(fx_particle_pool_t *p, uint32_t idx);
static void fx_install_gore_bridge(void);

static void fx_on_gore_changed(int old_g, int new_g)
{
    (void)old_g;
    if (new_g == 0) {
        R_BloodDecals_ClearBloodOnly();
        CL_Gore_OnGoreDisabled();
        /* Purge live wet-blood particles & ribbons immediately so they never
         * render against the main FX atlas fallback after gore is disabled. */
        if (g_fx.pool && g_fx.pool->count > 0) {
            fx_particle_pool_t *p = g_fx.pool;
            for (uint32_t i = 0; i < p->count; ) {
                if (p->flags[i] & R_FX_FLAG_WET_BLOOD) {
                    fx_swap_remove(p, i);
                } else {
                    i++;
                }
            }
        }
        if (g_fx.ribbons && g_fx.pool_ribbon_cap > 0) {
            uint32_t scan = min(g_fx.active_ribbon_hwm, g_fx.pool_ribbon_cap);
            for (uint32_t i = 0; i < scan; i++) {
                if (g_fx.ribbons[i].active && (g_fx.ribbons[i].flags & R_FX_FLAG_WET_BLOOD)) {
                    g_fx.ribbons[i].active = false;
                    g_fx.ribbons[i].count = 0;
                }
            }
        }
    }
}

void CL_EnhancedFX_Init(void)
{
    if (g_fx.initialized)
        return;
    memset(&g_fx, 0, sizeof(g_fx));
    g_fx.initialized = true;
    g_fx.rng = 0x9E3779B9u;
    g_fx.last_dt = 1.0f / 60.0f;
#ifndef FNTECH2_JOBS_TEST_ONLY
    g_fx.hooks.trace_ray = fx_default_trace_ray;
    g_fx.hooks.sample_baked_light = fx_default_sample_light;
    g_fx.hooks.resolve_palette_rgba = fx_default_resolve_palette;
    g_fx.hooks.is_submerged = fx_default_is_submerged;
    g_fx.hooks.spawn_blood_decal = fx_default_spawn_blood_decal;
    g_fx.hooks.add_liquid_ripple = fx_default_add_ripple;
#endif
    fx_install_gore_bridge();
    R_EnhancedFX_SetBatchBuilder(CL_EnhancedFX_BuildViewBatch);
    R_EnhancedFX_SetQualityChangedCallback(fx_on_quality_changed);
    R_EnhancedFX_SetGoreChangedCallback(fx_on_gore_changed);
    R_EnhancedFX_SetClearCallback(CL_EnhancedFX_Clear);
}

void CL_EnhancedFX_Shutdown(void)
{
    R_EnhancedFX_SetBatchBuilder(NULL);
    R_EnhancedFX_SetQualityChangedCallback(NULL);
    R_EnhancedFX_SetGoreChangedCallback(NULL);
    R_EnhancedFX_SetClearCallback(NULL);
    CL_Gore_Clear();
    fx_free_pools();
    memset(&g_fx, 0, sizeof(g_fx));
}

void CL_EnhancedFX_Clear(void)
{
    if (g_fx.pool) {
        g_fx.pool->count = 0;
        g_fx.pool->phys_active_count = 0;
    }
    if (g_fx.ribbons && g_fx.pool_ribbon_cap > 0)
        memset(g_fx.ribbons, 0, g_fx.pool_ribbon_cap * sizeof(*g_fx.ribbons));
    if (g_fx.distort_rings) memset(g_fx.distort_rings, 0, FX_MAX_DISTORT_RINGS * sizeof(*g_fx.distort_rings));
    if (g_fx.distort_ribbons) memset(g_fx.distort_ribbons, 0, FX_MAX_DISTORT_RIBBONS * sizeof(*g_fx.distort_ribbons));
    if (g_fx.emitters) memset(g_fx.emitters, 0, FX_MAX_EMITTERS * sizeof(*g_fx.emitters));
    if (g_fx.light_cache) memset(g_fx.light_cache, 0, FX_LIGHT_CACHE_SIZE * sizeof(*g_fx.light_cache));
    g_fx.active_muzzle_count = 0;
    g_fx.active_ribbon_hwm = 0;
    g_fx.active_emitter_hwm = 0;
    g_fx.active_distort_ring_hwm = 0;
    g_fx.active_distort_ribbon_hwm = 0;
    g_fx.phys_trace_cursor = 0;
    g_fx.blood_decals_this_tick = 0;
    g_fx.blood_pools_this_tick = 0;
    g_fx.shot_count = 0;
    g_fx.impact_count = 0;
    memset(g_fx.impact_clusters, 0, sizeof(g_fx.impact_clusters));
    g_fx.impact_cluster_cursor = 0;
    g_fx.has_time = false;
    g_fx.has_world_time = false;
    g_fx.sim_time = 0.0f;
    g_fx.world_time_sec = 0.0f;
    CL_Gore_Clear();
    R_BloodDecals_Clear();
    R_EnhancedFX_UpdateSimStats(0, 0, 0, 0);
}

void CL_EnhancedFX_SetRuntimeHooks(const cl_fx_runtime_hooks_t *hooks)
{
    if (hooks) {
        g_fx.hooks = *hooks;
    } else {
        memset(&g_fx.hooks, 0, sizeof(g_fx.hooks));
    }
}

/* ---- SoA Particle Pool Operations ---- */

static void fx_swap_remove(fx_particle_pool_t *p, uint32_t i)
{
    if (p->phys_mode[i] != FX_PHYS_NONE && p->phys_active_count > 0u)
        p->phys_active_count--;
    uint32_t last = p->count - 1u;
    if (i != last) {
        p->pos_x[i] = p->pos_x[last]; p->pos_y[i] = p->pos_y[last]; p->pos_z[i] = p->pos_z[last];
        p->prev_x[i] = p->prev_x[last]; p->prev_y[i] = p->prev_y[last]; p->prev_z[i] = p->prev_z[last];
        p->vel_x[i] = p->vel_x[last]; p->vel_y[i] = p->vel_y[last]; p->vel_z[i] = p->vel_z[last];
        p->accel_x[i] = p->accel_x[last]; p->accel_y[i] = p->accel_y[last]; p->accel_z[i] = p->accel_z[last];
        p->drag[i] = p->drag[last]; p->age[i] = p->age[last]; p->inv_life[i] = p->inv_life[last];
        p->size_start[i] = p->size_start[last]; p->size_end[i] = p->size_end[last];
        p->roll[i] = p->roll[last]; p->roll_vel[i] = p->roll_vel[last];
        p->alpha_start[i] = p->alpha_start[last]; p->alpha_end[i] = p->alpha_end[last];
        p->fade_in_frac[i] = p->fade_in_frac[last];
        p->color_r[i] = p->color_r[last]; p->color_g[i] = p->color_g[last]; p->color_b[i] = p->color_b[last];
        p->emissive_r[i] = p->emissive_r[last]; p->emissive_g[i] = p->emissive_g[last]; p->emissive_b[i] = p->emissive_b[last];
        p->emissive_decay[i] = p->emissive_decay[last];
        p->baked_r[i] = p->baked_r[last]; p->baked_g[i] = p->baked_g[last]; p->baked_b[i] = p->baked_b[last];
        p->aux_x[i] = p->aux_x[last]; p->aux_y[i] = p->aux_y[last]; p->aux_z[i] = p->aux_z[last];
        p->inv_softness[i] = p->inv_softness[last]; p->stretch_scale[i] = p->stretch_scale[last];
        p->curl_amp[i] = p->curl_amp[last]; p->restitution[i] = p->restitution[last];
        p->flags[i] = p->flags[last]; p->seed[i] = p->seed[last]; p->mode[i] = p->mode[last];
        p->tile_base[i] = p->tile_base[last]; p->tile_count[i] = p->tile_count[last];
        p->priority[i] = p->priority[last]; p->phys_mode[i] = p->phys_mode[last];
        p->bounces_left[i] = p->bounces_left[last]; p->blood_flags[i] = p->blood_flags[last];
        p->killed[i] = p->killed[last];
    }
    p->count--;
}

static bool fx_spawn_particle_lit(const fx_particle_desc_t *d,
                                  const r_effects_config_t *cfg,
                                  const float pre_baked_rgb[3])
{
    if (!cfg->enabled || !(d->life > 0.002f) || !isfinite(d->life) ||
        !isfinite(d->pos[0]) || !isfinite(d->pos[1]) || !isfinite(d->pos[2]) ||
        !isfinite(d->size_start) || !isfinite(d->size_end) || !fx_ensure_pools())
        return false;

    fx_particle_pool_t *p = g_fx.pool;
    uint32_t cap = min(cfg->max_particles, p->capacity);
    uint32_t idx;
    if (p->count < cap) {
        idx = p->count++;
    } else {
        /* Priority-based eviction scanning a small stride window */
        uint32_t victim = UINT32_MAX;
        uint8_t best_prio = d->priority;
        float oldest_age = -1.0f;
        for (uint32_t step = 0; step < 32u && cap > 0; step++) {
            uint32_t c = (g_fx.evict_cursor + step) % cap;
            if (p->priority[c] <= best_prio) {
                if (p->priority[c] < best_prio || p->age[c] > oldest_age) {
                    best_prio = p->priority[c];
                    oldest_age = p->age[c];
                    victim = c;
                }
            }
        }
        g_fx.evict_cursor = (g_fx.evict_cursor + 32u) % max(cap, 1u);
        if (victim == UINT32_MAX)
            return false;
        if (p->phys_mode[victim] != FX_PHYS_NONE && p->phys_active_count > 0u)
            p->phys_active_count--;
        idx = victim;
    }

    vec3_t baked = { 0.8f, 0.8f, 0.82f };
    if (pre_baked_rgb) {
        VectorCopy(pre_baked_rgb, baked);
    } else if (d->flags & R_FX_FLAG_LIT) {
        fx_sample_baked_light(d->pos, cfg, baked);
    }

    if (d->flags & R_FX_FLAG_WET_BLOOD) {
        /* Cap entity-overbright light samples on airborne blood so gore matches world lighting */
        baked[0] = min(baked[0], 1.05f);
        baked[1] = min(baked[1], 1.05f);
        baked[2] = min(baked[2], 1.05f);
    }

    p->pos_x[idx] = d->pos[0]; p->pos_y[idx] = d->pos[1]; p->pos_z[idx] = d->pos[2];
    p->prev_x[idx] = d->pos[0]; p->prev_y[idx] = d->pos[1]; p->prev_z[idx] = d->pos[2];
    p->vel_x[idx] = d->vel[0]; p->vel_y[idx] = d->vel[1]; p->vel_z[idx] = d->vel[2];
    p->accel_x[idx] = d->accel[0]; p->accel_y[idx] = d->accel[1]; p->accel_z[idx] = d->accel[2];
    p->drag[idx] = d->drag;
    p->age[idx] = 0.0f;
    p->inv_life[idx] = 1.0f / d->life;
    p->size_start[idx] = d->size_start;
    p->size_end[idx] = d->size_end;
    p->roll[idx] = d->roll;
    p->roll_vel[idx] = d->roll_vel;
    p->alpha_start[idx] = d->alpha_start;
    p->alpha_end[idx] = d->alpha_end;
    p->fade_in_frac[idx] = d->fade_in_frac;
    p->color_r[idx] = d->color[0]; p->color_g[idx] = d->color[1]; p->color_b[idx] = d->color[2];
    p->emissive_r[idx] = d->emissive[0]; p->emissive_g[idx] = d->emissive[1]; p->emissive_b[idx] = d->emissive[2];
    p->emissive_decay[idx] = d->emissive_decay > 0.0f ? d->emissive_decay : 1.0f;
    p->baked_r[idx] = baked[0]; p->baked_g[idx] = baked[1]; p->baked_b[idx] = baked[2];
    p->aux_x[idx] = d->aux[0]; p->aux_y[idx] = d->aux[1]; p->aux_z[idx] = d->aux[2];
    p->inv_softness[idx] = d->inv_softness;
    p->stretch_scale[idx] = d->stretch_scale;
    p->curl_amp[idx] = d->curl_amp;
    p->restitution[idx] = d->restitution > 0.0f ? d->restitution : 0.42f;
    p->flags[idx] = d->flags;
    p->seed[idx] = (uint16_t)(fx_rng_u32() & 0xFFFFu);
    p->mode[idx] = d->mode;
    p->tile_base[idx] = d->tile_base;
    p->tile_count[idx] = d->tile_count > 0 ? d->tile_count : 1u;
    p->priority[idx] = d->priority;
    const uint8_t pm = cfg->physics_enabled ? d->phys_mode : FX_PHYS_NONE;
    p->phys_mode[idx] = pm;
    if (pm != FX_PHYS_NONE)
        p->phys_active_count++;
    p->bounces_left[idx] = d->bounces;
    p->blood_flags[idx] = d->blood_flags;
    p->killed[idx] = 0;
    return true;
}

static inline bool fx_spawn_particle(const fx_particle_desc_t *d, const r_effects_config_t *cfg)
{
    return fx_spawn_particle_lit(d, cfg, NULL);
}

/* ---- Ribbons & Distortion Helpers ---- */

static fx_ribbon_t *fx_alloc_ribbon(int entnum, int kind, const r_effects_config_t *cfg)
{
    if (!cfg->enabled || !fx_ensure_pools())
        return NULL;
    uint32_t cap = min(cfg->max_ribbons, g_fx.pool_ribbon_cap);
    fx_ribbon_t *free_slot = NULL;
    fx_ribbon_t *oldest = NULL;
    for (uint32_t i = 0; i < cap; i++) {
        fx_ribbon_t *r = &g_fx.ribbons[i];
        if (entnum > 0 && r->active && r->entity_num == entnum && r->trail_kind == kind)
            return r;
        if (!r->active && !free_slot) {
            free_slot = r;
            if (entnum <= 0)
                break;
        }
        if (r->active && (!oldest || r->last_update_time < oldest->last_update_time))
            oldest = r;
    }
    fx_ribbon_t *dst = free_slot ? free_slot : oldest;
    if (!dst)
        return NULL;
    uint32_t slot_idx = (uint32_t)(dst - g_fx.ribbons);
    if (slot_idx + 1u > g_fx.active_ribbon_hwm)
        g_fx.active_ribbon_hwm = slot_idx + 1u;
    memset(dst, 0, sizeof(*dst));
    dst->active = true;
    dst->entity_num = entnum;
    dst->trail_kind = kind;
    dst->generation = ++g_fx.next_ribbon_gen;
    dst->last_update_time = g_fx.sim_time;
    VectorSet(dst->baked, 0.8f, 0.8f, 0.82f);
    return dst;
}

static void fx_ribbon_push(fx_ribbon_t *r, const vec3_t pos, const vec3_t vel,
                           float width_scale, float alpha_scale)
{
    if (!r)
        return;
    float u_coord = 0.0f;
    if (r->count > 0) {
        uint16_t prev_idx = (uint16_t)((r->head + r->count - 1u) % FX_RIBBON_MAX_POINTS);
        vec3_t d;
        VectorSubtract(pos, r->pts[prev_idx].pos, d);
        r->total_length += VectorLength(d);
        u_coord = r->total_length * r->u_scale;
    }
    uint16_t dst_idx;
    if (r->count < FX_RIBBON_MAX_POINTS) {
        dst_idx = (uint16_t)((r->head + r->count) % FX_RIBBON_MAX_POINTS);
        r->count++;
    } else {
        dst_idx = r->head;
        r->head = (uint16_t)((r->head + 1u) % FX_RIBBON_MAX_POINTS);
    }
    fx_ribbon_pt_t *pt = &r->pts[dst_idx];
    VectorCopy(pos, pt->pos);
    if (vel) VectorCopy(vel, pt->vel); else VectorClear(pt->vel);
    pt->birth_time = g_fx.sim_time;
    pt->u_coord = u_coord;
    pt->width_scale = width_scale;
    pt->alpha_scale = alpha_scale;
    r->last_update_time = g_fx.sim_time;
}

static void fx_spawn_distort_ring(const vec3_t origin, const vec3_t normal,
                                  float r0, float r1, float life, float strength,
                                  const vec3_t sheen, uint8_t mode, uint16_t flags,
                                  const r_effects_config_t *cfg)
{
    if (!cfg->distortion_enabled || !fx_ensure_pools() || !fx_ensure_distort_pools())
        return;
    fx_distort_ring_t *dst = NULL;
    fx_distort_ring_t *oldest = &g_fx.distort_rings[0];
    for (uint32_t i = 0; i < FX_MAX_DISTORT_RINGS; i++) {
        if (!g_fx.distort_rings[i].active) { dst = &g_fx.distort_rings[i]; break; }
        if (g_fx.distort_rings[i].birth_time < oldest->birth_time)
            oldest = &g_fx.distort_rings[i];
    }
    if (!dst) dst = oldest;
    uint32_t ridx = (uint32_t)(dst - g_fx.distort_rings);
    if (ridx + 1u > g_fx.active_distort_ring_hwm)
        g_fx.active_distort_ring_hwm = ridx + 1u;
    memset(dst, 0, sizeof(*dst));
    dst->active = true;
    VectorCopy(origin, dst->origin);
    if (normal) VectorCopy(normal, dst->normal); else VectorSet(dst->normal, 0, 0, 1);
    if (sheen) VectorCopy(sheen, dst->sheen);
    dst->birth_time = g_fx.sim_time;
    dst->life = max(life, 0.05f);
    dst->radius_start = r0;
    dst->radius_end = r1;
    dst->strength = strength;
    dst->roll = fx_rand01() * (float)(2.0 * M_PI);
    dst->inv_softness = 1.0f / 14.0f;
    dst->mode = mode;
    dst->flags = (uint16_t)(flags | (cfg->distortion_chromatic ? R_FX_DISTORT_FLAG_CHROMATIC : 0u));
}

static fx_distort_ribbon_t *fx_alloc_distort_ribbon(int entnum, const r_effects_config_t *cfg)
{
    if (!cfg->distortion_enabled || !fx_ensure_pools() || !fx_ensure_distort_pools())
        return NULL;
    fx_distort_ribbon_t *free_slot = NULL;
    fx_distort_ribbon_t *oldest = &g_fx.distort_ribbons[0];
    for (uint32_t i = 0; i < FX_MAX_DISTORT_RIBBONS; i++) {
        fx_distort_ribbon_t *r = &g_fx.distort_ribbons[i];
        if (entnum > 0 && r->active && r->entity_num == entnum)
            return r;
        if (!r->active && !free_slot) {
            free_slot = r;
            if (entnum <= 0)
                break;
        }
        if (r->last_update_time < oldest->last_update_time) oldest = r;
    }
    fx_distort_ribbon_t *dst = free_slot ? free_slot : oldest;
    uint32_t dridx = (uint32_t)(dst - g_fx.distort_ribbons);
    if (dridx + 1u > g_fx.active_distort_ribbon_hwm)
        g_fx.active_distort_ribbon_hwm = dridx + 1u;
    memset(dst, 0, sizeof(*dst));
    dst->active = true;
    dst->entity_num = entnum;
    dst->last_update_time = g_fx.sim_time;
    return dst;
}

static void fx_distort_ribbon_push(fx_distort_ribbon_t *r, const vec3_t pos,
                                   const vec3_t vel, float ws, float as)
{
    if (!r)
        return;
    float u = 0.0f;
    if (r->count > 0) {
        uint16_t prev = (uint16_t)((r->head + r->count - 1u) % FX_RIBBON_MAX_POINTS);
        vec3_t d;
        VectorSubtract(pos, r->pts[prev].pos, d);
        r->total_length += VectorLength(d);
        u = r->total_length * r->u_scale;
    }
    uint16_t idx;
    if (r->count < FX_RIBBON_MAX_POINTS) {
        idx = (uint16_t)((r->head + r->count) % FX_RIBBON_MAX_POINTS);
        r->count++;
    } else {
        idx = r->head;
        r->head = (uint16_t)((r->head + 1u) % FX_RIBBON_MAX_POINTS);
    }
    VectorCopy(pos, r->pts[idx].pos);
    if (vel) VectorCopy(vel, r->pts[idx].vel); else VectorClear(r->pts[idx].vel);
    r->pts[idx].birth_time = g_fx.sim_time;
    r->pts[idx].u_coord = u;
    r->pts[idx].width_scale = ws;
    r->pts[idx].alpha_scale = as;
    r->last_update_time = g_fx.sim_time;
}

/* ---- 2-Pass O(N) 16-bit Back-to-Front Radix Sort ---- */

static void fx_radix_sort16(fx_sort_item_t *src, fx_sort_item_t *tmp, uint32_t count)
{
    if (count <= 1u)
        return;
    /* Fast small-batch insertion sort avoids 2x 1KB radix histogram clears on typical frames */
    if (count <= 24u) {
        for (uint32_t i = 1u; i < count; i++) {
            fx_sort_item_t item = src[i];
            uint32_t j = i;
            while (j > 0u && src[j - 1u].key > item.key) {
                src[j] = src[j - 1u];
                j--;
            }
            src[j] = item;
        }
        return;
    }
    uint32_t hist[256];
    /* Pass 0: low 8 bits */
    memset(hist, 0, sizeof(hist));
    for (uint32_t i = 0; i < count; i++)
        hist[src[i].key & 0xFFu]++;
    uint32_t sum = 0;
    for (int b = 0; b < 256; b++) {
        uint32_t c = hist[b];
        hist[b] = sum;
        sum += c;
    }
    for (uint32_t i = 0; i < count; i++)
        tmp[hist[src[i].key & 0xFFu]++] = src[i];
    /* Pass 1: high 8 bits */
    memset(hist, 0, sizeof(hist));
    for (uint32_t i = 0; i < count; i++)
        hist[(tmp[i].key >> 8u) & 0xFFu]++;
    sum = 0;
    for (int b = 0; b < 256; b++) {
        uint32_t c = hist[b];
        hist[b] = sum;
        sum += c;
    }
    for (uint32_t i = 0; i < count; i++)
        src[hist[(tmp[i].key >> 8u) & 0xFFu]++] = tmp[i];
}

void CL_EnhancedFX_RadixSortTest(uint32_t *keys, uint32_t *vals, uint32_t count)
{
    if (!keys || !vals || count <= 1u)
        return;
    fx_sort_item_t *a = (fx_sort_item_t *)malloc(count * sizeof(*a));
    fx_sort_item_t *b = (fx_sort_item_t *)malloc(count * sizeof(*b));
    if (!a || !b) { free(a); free(b); return; }
    for (uint32_t i = 0; i < count; i++) {
        a[i].key = keys[i] & 0xFFFFu;
        a[i].idx = vals[i];
    }
    fx_radix_sort16(a, b, count);
    for (uint32_t i = 0; i < count; i++) {
        keys[i] = a[i].key;
        vals[i] = a[i].idx;
    }
    free(a);
    free(b);
}

/* ---- Blood & Gore Runtime Bridge (connects src/client/gore.c to shared FX pools) ---- */

static void fx_emit_blood_decal_lit(const vec3_t pos, const vec3_t normal, const vec3_t vel,
                                    r_blood_decal_style_t style, uint32_t flags, float scale,
                                    const float pre_baked_light[3],
                                    const r_effects_config_t *cfg)
{
    if (!g_fx.hooks.spawn_blood_decal || fx_is_submerged(pos))
        return;
    /* Reserve a dedicated priority allowance for gib floor blood pools so
     * same-frame shotgun/chaingun TE_BLOOD hits never starve the pool. */
    if (style == R_BLOOD_DECAL_POOL) {
        if (g_fx.blood_pools_this_tick >= 4u &&
            g_fx.blood_decals_this_tick >= cfg->max_blood_decals_per_tick) {
            return;
        }
        g_fx.blood_pools_this_tick++;
    } else if (g_fx.blood_decals_this_tick >= cfg->max_blood_decals_per_tick) {
        return;
    }
    g_fx.blood_decals_this_tick++;
    vec3_t baked;
    if (pre_baked_light)
        VectorCopy(pre_baked_light, baked);
    else
        fx_sample_baked_light(pos, cfg, baked);
    g_fx.hooks.spawn_blood_decal(pos, normal, vel, style, flags, scale, baked);
}

static void fx_emit_blood_decal(const vec3_t pos, const vec3_t normal, const vec3_t vel,
                                r_blood_decal_style_t style, uint32_t flags, float scale,
                                const r_effects_config_t *cfg)
{
    fx_emit_blood_decal_lit(pos, normal, vel, style, flags, scale, NULL, cfg);
}

static bool fx_gore_bridge_spawn_particle(const cl_gore_particle_t *gd,
                                          const r_effects_config_t *cfg,
                                          const float baked_light[3])
{
    if (!gd)
        return false;
    fx_particle_desc_t d;
    memset(&d, 0, sizeof(d));
    VectorCopy(gd->pos, d.pos);
    VectorCopy(gd->vel, d.vel);
    VectorCopy(gd->accel, d.accel);
    VectorCopy(gd->color, d.color);
    VectorCopy(gd->emissive, d.emissive);
    d.life = gd->life;
    d.drag = gd->drag;
    d.size_start = gd->size_start;
    d.size_end = gd->size_end;
    d.roll = gd->roll;
    d.roll_vel = gd->roll_vel;
    d.alpha_start = gd->alpha_start;
    d.alpha_end = gd->alpha_end;
    d.fade_in_frac = gd->fade_in_frac;
    d.inv_softness = gd->inv_softness;
    d.stretch_scale = gd->stretch_scale;
    d.curl_amp = gd->curl_amp;
    d.restitution = gd->restitution;
    d.flags = gd->flags;
    d.mode = gd->mode;
    d.tile_base = gd->tile_base;
    d.tile_count = 1u;
    d.priority = gd->priority;
    d.phys_mode = gd->phys_mode;
    d.bounces = gd->bounces;
    d.blood_flags = gd->blood_flags;
    return fx_spawn_particle_lit(&d, cfg, baked_light);
}

static int fx_gore_bridge_alloc_ribbon(bool green, float width, const float origin[3],
                                       const float vel[3], const float baked_light[3],
                                       const r_effects_config_t *cfg, uint32_t *out_gen)
{
    (void)vel;
    fx_ribbon_t *r = fx_alloc_ribbon(0, CL_FX_TRAIL_GIB, cfg);
    if (!r)
        return -1;
    r->point_life = 0.34f;
    r->min_sample_dist = 4.0f;
    r->half_width = width;
    r->width_end_scale = 0.14f;
    r->u_scale = 0.028f;
    r->alpha = 0.86f;
    if (green) {
        VectorSet(r->color, 0.86f, 0.82f, 0.05f);
        VectorSet(r->emissive, 0.36f, 0.32f, 0.02f);
    } else {
        VectorSet(r->color, 0.42f, 0.011f, 0.008f);
        VectorClear(r->emissive);
    }
    r->tile = (uint8_t)(R_FX_GORE_TILE_RIBBON_BASE + (fx_rng_u32() & 1u));
    r->flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD | R_FX_FLAG_RIBBON_SCROLL);
    if (baked_light) {
        VectorCopy(baked_light, r->baked);
    } else {
        fx_sample_baked_light(origin, cfg, r->baked);
    }
    r->baked[0] = min(r->baked[0], 1.05f);
    r->baked[1] = min(r->baked[1], 1.05f);
    r->baked[2] = min(r->baked[2], 1.05f);
    /* Start tail anchored at origin (zero linear drift) so gravity sag bows the liquid arc naturally */
    fx_ribbon_push(r, origin, NULL, 1.0f, 1.0f);
    if (out_gen)
        *out_gen = r->generation;
    return (int)(r - g_fx.ribbons);
}

static void fx_gore_bridge_update_ribbon_tip(int ribbon_idx, uint32_t ribbon_gen,
                                             const float pos[3], float width_scale)
{
    if (!g_fx.ribbons || ribbon_idx < 0 || (uint32_t)ribbon_idx >= g_fx.pool_ribbon_cap)
        return;
    fx_ribbon_t *sr = &g_fx.ribbons[ribbon_idx];
    if (!sr->active || sr->generation != ribbon_gen)
        return;
    if (sr->count >= 2) {
        uint16_t last_idx = (uint16_t)((sr->head + sr->count - 1u) % FX_RIBBON_MAX_POINTS);
        uint16_t prev_idx = (uint16_t)((sr->head + sr->count - 2u) % FX_RIBBON_MAX_POINTS);
        vec3_t step_v;
        VectorSubtract(pos, sr->pts[prev_idx].pos, step_v);
        if (VectorLength(step_v) >= sr->min_sample_dist) {
            fx_ribbon_push(sr, pos, NULL, width_scale, 1.0f);
        } else {
            fx_ribbon_pt_t *tip = &sr->pts[last_idx];
            VectorCopy(pos, tip->pos);
            tip->birth_time = g_fx.sim_time;
            tip->width_scale = width_scale;
            sr->last_update_time = g_fx.sim_time;
        }
    } else {
        fx_ribbon_push(sr, pos, NULL, width_scale, 1.0f);
    }
}

static bool fx_gore_bridge_trace(const float start[3], const float end[3], cl_fx_trace_hit_t *hit)
{
    return fx_trace_ray(start, end, hit);
}

static bool fx_gore_bridge_submerged(const float pos[3])
{
    return fx_is_submerged(pos);
}

static void fx_gore_bridge_sample_light(const float pos[3], const r_effects_config_t *cfg,
                                        float out_rgb[3])
{
    fx_sample_baked_light(pos, cfg, out_rgb);
}

static void fx_gore_bridge_emit_decal(const float pos[3], const float normal[3],
                                      const float vel[3], r_blood_decal_style_t style,
                                      uint32_t flags, float scale,
                                      const float baked_light[3],
                                      const r_effects_config_t *cfg)
{
    fx_emit_blood_decal_lit(pos, normal, vel, style, flags, scale, baked_light, cfg);
}

static float fx_gore_bridge_sim_time(void)
{
    return g_fx.sim_time;
}

static void fx_install_gore_bridge(void)
{
    cl_gore_bridge_t br;
    memset(&br, 0, sizeof(br));
    br.spawn_particle = fx_gore_bridge_spawn_particle;
    br.alloc_ribbon = fx_gore_bridge_alloc_ribbon;
    br.update_ribbon_tip = fx_gore_bridge_update_ribbon_tip;
    br.trace_ray = fx_gore_bridge_trace;
    br.is_submerged = fx_gore_bridge_submerged;
    br.sample_light = fx_gore_bridge_sample_light;
    br.emit_decal = fx_gore_bridge_emit_decal;
    br.rng_u32 = fx_rng_u32;
    br.get_sim_time = fx_gore_bridge_sim_time;
    CL_Gore_Init(&br);
}

/* ---- BSE-Inspired Organic Explosion Rig with Surface Flattening ---- */

void CL_EnhancedFX_SpawnExplosion(const float origin[3],
                                  cl_fx_explosion_style_t style,
                                  float scale,
                                  const float custom_rgb[3])
{
    if (!origin)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    const float raw_sc = Q_clipf(scale > 0.0f ? scale : 1.0f, 0.25f, 4.0f);
    /* Avoid double-scaling callers that already pass > 1.35f for BIG explosions */
    const float sc = (style == CL_FX_EXPLO_BIG && raw_sc <= 1.25f) ? (raw_sc * 1.60f) : raw_sc;
    const bool underwater = (style == CL_FX_EXPLO_WATER) || fx_is_submerged(origin);

    /* Probe 6 directions (BlastSurroundings) only for styles that flatten against
     * walls/floors/ceilings or stamp paint splatters. */
    static const vec3_t k_axes[6] = {
        {  1, 0, 0 }, { -1, 0, 0 }, { 0,  1, 0 },
        {  0,-1, 0 }, {  0, 0, 1 }, { 0,  0,-1 }
    };
    float clear_dist[6] = { 96, 96, 96, 96, 96, 96 };
    cl_fx_trace_hit_t axis_hits[6];
    memset(axis_hits, 0, sizeof(axis_hits));
    vec3_t wall_normal = { 0, 0, 1 };
    bool has_surface = false;
    const bool need_surround_traces = !(style == CL_FX_EXPLO_ACID || style == CL_FX_EXPLO_FLASHBANG ||
                                        (underwater && style != CL_FX_EXPLO_BFG && style != CL_FX_EXPLO_TRACKER));
    if (need_surround_traces) {
        float nearest_frac = 2.0f;
        for (int a = 0; a < 6; a++) {
            vec3_t end;
            VectorMA(origin, 72.0f * sc, k_axes[a], end);
            if (fx_trace_ray(origin, end, &axis_hits[a])) {
                clear_dist[a] = axis_hits[a].fraction * 72.0f * sc;
                if (axis_hits[a].fraction < nearest_frac) {
                    nearest_frac = axis_hits[a].fraction;
                    VectorCopy(axis_hits[a].normal, wall_normal);
                    has_surface = true;
                }
            }
        }
    }

    const float ceil_cap = min(clear_dist[4], 96.0f * sc);
    const float floor_near = clear_dist[5] < 36.0f * sc ? 1.0f : 0.0f;
    const float rise_scale = Q_clipf(ceil_cap / (64.0f * sc), 0.30f, 1.15f);

    /* Underwater foam & bubble blast */
    if (underwater && style != CL_FX_EXPLO_BFG && style != CL_FX_EXPLO_TRACKER) {
        if (g_fx.hooks.add_liquid_ripple)
            g_fx.hooks.add_liquid_ripple(origin, 48.0f * sc, 2.2f * sc);

        int foam_n = fx_scale_count(16, 6, &cfg);
        for (int i = 0; i < foam_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv;
            fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(2.0f, 14.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(35.0f, 130.0f) * sc, d.vel);
            d.vel[2] += fx_rand_range(25.0f, 75.0f);
            VectorSet(d.accel, 0.0f, 0.0f, 42.0f);
            d.drag = 2.8f;
            d.life = fx_rand_range(0.65f, 1.45f);
            d.size_start = fx_rand_range(8.0f, 14.0f) * sc;
            d.size_end = fx_rand_range(24.0f, 44.0f) * sc;
            d.roll = fx_rand01() * 6.283f;
            d.roll_vel = fx_rand_signed() * 1.4f;
            d.alpha_start = 0.72f;
            d.alpha_end = 0.0f;
            d.fade_in_frac = 0.08f;
            d.inv_softness = 1.0f / 18.0f;
            VectorSet(d.color, 0.78f, 0.90f, 0.96f);
            VectorSet(d.emissive, 0.14f, 0.22f, 0.28f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_SMOKE_BASE;
            d.tile_count = 16u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE);
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        int bub_n = fx_scale_count(28, 10, &cfg);
        for (int i = 0; i < bub_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv;
            fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(2.0f, 20.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(40.0f, 160.0f) * sc, d.vel);
            d.vel[2] += fx_rand_range(40.0f, 100.0f);
            VectorSet(d.accel, 0.0f, 0.0f, 90.0f);
            d.drag = 2.0f;
            d.life = fx_rand_range(0.8f, 2.0f);
            d.size_start = fx_rand_range(1.6f, 4.2f) * sc;
            d.size_end = d.size_start * 1.35f;
            d.alpha_start = 0.85f;
            d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 8.0f;
            VectorSet(d.color, 0.84f, 0.95f, 1.0f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_BUBBLE;
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        vec3_t sheen = { 0.45f, 0.80f, 1.0f };
        fx_spawn_distort_ring(origin, wall_normal, 8.0f * sc, 64.0f * sc, 0.42f, 0.85f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_DOUBLE_RING, &cfg);
        return;
    }

    /* BFG Emerald Plasma Detonation */
    if (style == CL_FX_EXPLO_BFG) {
        /* Central volumetric plasma flash + electric corona */
        for (int layer = 0; layer < 2; layer++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorCopy(origin, d.pos);
            d.life = layer == 0 ? 0.58f : 0.44f;
            d.size_start = (layer == 0 ? 18.0f : 14.0f) * sc;
            d.size_end = (layer == 0 ? 78.0f : 94.0f) * sc;
            d.roll = fx_rand01() * 6.283f;
            d.roll_vel = (layer == 0 ? 2.2f : -3.4f);
            d.alpha_start = 0.92f;
            d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 20.0f;
            VectorSet(d.color, 0.08f, 0.32f, 0.10f);
            VectorSet(d.emissive, 0.42f, 2.85f, 0.58f);
            d.emissive_decay = 1.25f;
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = layer == 0 ? R_FX_TILE_PLASMA_CORE_BASE : R_FX_TILE_ELECTRIC_CORONA_BASE;
            d.tile_count = 4u;
            d.flags = (uint16_t)(R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_FLIPBOOK |
                                 (layer == 0 ? R_FX_FLAG_PLASMA_ORB : 0u));
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        /* Shockwave ring + distortion */
        {
            fx_particle_desc_t r;
            memset(&r, 0, sizeof(r));
            VectorCopy(origin, r.pos);
            VectorCopy(wall_normal, r.aux);
            r.life = 0.48f;
            r.size_start = 10.0f * sc;
            r.size_end = 112.0f * sc;
            r.alpha_start = 0.85f;
            r.alpha_end = 0.0f;
            r.inv_softness = 1.0f / 14.0f;
            VectorSet(r.emissive, 0.45f, 2.4f, 0.55f);
            r.mode = has_surface ? R_FX_MODE_SURFACE_RING : R_FX_MODE_BILLBOARD;
            r.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_RING | R_FX_FLAG_SOFT_DEPTH);
            r.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&r, &cfg);
        }
        int spk_n = fx_scale_count(36, 12, &cfg);
        for (int i = 0; i < spk_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv;
            fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(2.0f, 12.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(120.0f, 380.0f) * sc, d.vel);
            VectorSet(d.accel, 0, 0, -240.0f);
            d.drag = 1.4f;
            d.life = fx_rand_range(0.45f, 1.05f);
            d.size_start = 2.0f * sc;
            d.size_end = 0.6f * sc;
            d.alpha_start = 0.95f;
            d.alpha_end = 0.0f;
            d.stretch_scale = 0.045f;
            d.inv_softness = 1.0f / 8.0f;
            VectorSet(d.emissive, 0.65f, 3.1f, 0.75f);
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_EXPLO;
            d.phys_mode = FX_PHYS_BOUNCE;
            d.bounces = 2u;
            fx_spawn_particle(&d, &cfg);
        }
        vec3_t sheen = { 0.35f, 1.0f, 0.45f };
        fx_spawn_distort_ring(origin, wall_normal, 12.0f * sc, 118.0f * sc, 0.46f, 1.15f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_DOUBLE_RING, &cfg);
        return;
    }

    /* Dark-Matter / Antimatter Void Detonation (Rogue Tracker) */
    if (style == CL_FX_EXPLO_TRACKER) {
        int n = fx_scale_count(16, 6, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv;
            fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(4.0f, 18.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(-45.0f, 55.0f) * sc, d.vel);
            d.drag = 2.2f;
            d.life = fx_rand_range(0.55f, 1.10f);
            d.size_start = fx_rand_range(12.0f, 20.0f) * sc;
            d.size_end = fx_rand_range(30.0f, 52.0f) * sc;
            d.roll = fx_rand01() * 6.283f;
            d.roll_vel = fx_rand_signed() * 2.4f;
            d.alpha_start = 0.92f;
            d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 18.0f;
            VectorSet(d.emissive, 0.62f, 0.18f, 1.45f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_SMOKE_BASE;
            d.tile_count = 16u;
            d.flags = (uint16_t)(R_FX_FLAG_DARK_VOID | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE);
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        vec3_t sheen = { 0.65f, 0.25f, 1.0f };
        fx_spawn_distort_ring(origin, wall_normal, 10.0f * sc, 72.0f * sc, 0.38f, 1.05f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD, R_FX_DISTORT_FLAG_SOFT_DEPTH, &cfg);
        return;
    }

    /* Thermonuclear Blue-White Plasma Dome (Rogue TE_NUKEBLAST / SiN Nuke) */
    if (style == CL_FX_EXPLO_NUKE) {
        const float nsc = sc * 1.45f;
        /* Blinding white-cyan plasma core + expanding shock dome */
        for (int layer = 0; layer < 2; layer++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorCopy(origin, d.pos);
            d.life = layer == 0 ? 0.85f : 0.65f;
            d.size_start = (layer == 0 ? 28.0f : 20.0f) * nsc;
            d.size_end = (layer == 0 ? 150.0f : 185.0f) * nsc;
            d.roll = fx_rand01() * 6.283f;
            d.roll_vel = layer == 0 ? 1.2f : -2.2f;
            d.alpha_start = 0.94f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 26.0f;
            VectorSet(d.color, 0.16f, 0.32f, 0.56f);
            VectorSet(d.emissive, 2.2f, 3.0f, 4.0f);
            d.emissive_decay = 1.15f;
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = layer == 0 ? R_FX_TILE_PLASMA_CORE_BASE : R_FX_TILE_ELECTRIC_CORONA_BASE;
            d.tile_count = 4u;
            d.flags = (uint16_t)(R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_FLIPBOOK |
                                 (layer == 0 ? R_FX_FLAG_PLASMA_ORB : 0u));
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        /* Concentric ground & air plasma shock rings */
        for (int ri = 0; ri < 2; ri++) {
            fx_particle_desc_t r;
            memset(&r, 0, sizeof(r));
            VectorCopy(origin, r.pos);
            VectorCopy(wall_normal, r.aux);
            r.life = 0.68f + 0.18f * (float)ri;
            r.size_start = 18.0f * nsc;
            r.size_end = (180.0f + 55.0f * (float)ri) * nsc;
            r.alpha_start = 0.88f; r.alpha_end = 0.0f;
            r.inv_softness = 1.0f / 18.0f;
            VectorSet(r.emissive, 1.35f, 2.35f, 3.6f);
            r.mode = (ri == 0 && has_surface) ? R_FX_MODE_SURFACE_RING : R_FX_MODE_BILLBOARD;
            r.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_RING | R_FX_FLAG_SOFT_DEPTH);
            r.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&r, &cfg);
        }
        int spk_n = fx_scale_count(42, 14, &cfg);
        for (int i = 0; i < spk_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(6.0f, 26.0f) * nsc, rv, d.pos);
            VectorScale(rv, fx_rand_range(160.0f, 440.0f) * nsc, d.vel);
            d.drag = 1.2f;
            d.life = fx_rand_range(0.55f, 1.30f);
            d.size_start = 2.6f * nsc; d.size_end = 0.7f;
            d.alpha_start = 0.95f; d.alpha_end = 0.0f;
            d.stretch_scale = 0.048f; d.inv_softness = 1.0f / 10.0f;
            VectorSet(d.emissive, 1.6f, 2.6f, 3.8f);
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        vec3_t sheen = { 0.55f, 0.88f, 1.0f };
        fx_spawn_distort_ring(origin, wall_normal, 20.0f * nsc, 210.0f * nsc, 0.72f, 1.35f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_DOUBLE_RING, &cfg);
        return;
    }

    /* Multi-Spectral Widowmaker Teleport Detonation (Rogue TE_WIDOWSPLASH) */
    if (style == CL_FX_EXPLO_WIDOW) {
        static const vec3_t k_widow_cols[4] = {
            { 1.0f, 0.25f, 0.18f }, { 1.0f, 0.82f, 0.22f },
            { 0.30f, 0.85f, 1.0f }, { 0.85f, 0.30f, 1.0f }
        };
        int n = fx_scale_count(36, 12, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(8.0f, 34.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(90.0f, 280.0f) * sc, d.vel);
            d.drag = 1.5f;
            d.life = fx_rand_range(0.45f, 1.05f);
            d.size_start = fx_rand_range(3.5f, 8.5f) * sc; d.size_end = 1.2f;
            d.alpha_start = 0.94f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 10.0f;
            VectorScale(k_widow_cols[i & 3], 2.6f, d.emissive);
            d.mode = (i & 1) ? R_FX_MODE_VELOCITY_STRETCH : R_FX_MODE_BILLBOARD;
            d.stretch_scale = 0.038f;
            d.tile_base = R_FX_TILE_GLOW; d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_SOFT_DEPTH | ((i & 1) ? R_FX_FLAG_PROCEDURAL_SPARK : 0u));
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        vec3_t sheen = { 0.85f, 0.48f, 1.0f };
        fx_spawn_distort_ring(origin, wall_normal, 12.0f * sc, 118.0f * sc, 0.52f, 1.15f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_DOUBLE_RING, &cfg);
        return;
    }

    /* Shattering Arcane Ice / Cryo Detonation (Hexen II / Anachronox / Daikatana Kineticore) */
    if (style == CL_FX_EXPLO_ARCANE_ICE) {
        int n = fx_scale_count(28, 10, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(2.0f, 12.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(70.0f, 240.0f) * sc, d.vel);
            d.vel[2] += 45.0f;
            VectorSet(d.accel, 0, 0, -520.0f);
            d.drag = 0.6f;
            d.life = fx_rand_range(0.45f, 1.15f);
            d.size_start = fx_rand_range(2.4f, 5.2f) * sc; d.size_end = 1.0f;
            d.roll = fx_rand01() * 6.283f; d.roll_vel = fx_rand_signed() * 11.0f;
            d.alpha_start = 0.94f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 8.0f;
            VectorSet(d.color, 0.72f, 0.94f, 1.0f);
            VectorSet(d.emissive, 0.85f, 1.95f, 2.85f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = (uint8_t)(R_FX_TILE_DEBRIS_BASE + (fx_rng_u32() & 3u));
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_EXPLO;
            d.phys_mode = FX_PHYS_BOUNCE; d.bounces = 2u;
            fx_spawn_particle(&d, &cfg);
        }
        int mist_n = fx_scale_count(10, 4, &cfg);
        for (int i = 0; i < mist_n; i++) {
            fx_particle_desc_t m;
            memset(&m, 0, sizeof(m));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(4.0f, 16.0f) * sc, rv, m.pos);
            VectorScale(rv, fx_rand_range(18.0f, 56.0f) * sc, m.vel);
            m.vel[2] -= 10.0f; /* Cold frost sinks gently */
            m.drag = 2.2f;
            m.life = fx_rand_range(0.65f, 1.35f);
            m.size_start = 10.0f * sc; m.size_end = 34.0f * sc;
            m.alpha_start = 0.58f; m.alpha_end = 0.0f;
            m.inv_softness = 1.0f / 16.0f;
            VectorSet(m.color, 0.72f, 0.92f, 1.0f);
            VectorSet(m.emissive, 0.25f, 0.65f, 1.15f);
            m.mode = R_FX_MODE_BILLBOARD;
            m.tile_base = R_FX_TILE_SMOKE_BASE; m.tile_count = 16u;
            m.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
            m.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&m, &cfg);
        }
        vec3_t sheen = { 0.55f, 0.92f, 1.0f };
        fx_spawn_distort_ring(origin, wall_normal, 8.0f * sc, 64.0f * sc, 0.36f, 0.78f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD, R_FX_DISTORT_FLAG_SOFT_DEPTH, &cfg);
        return;
    }

    /* Corrosive Acid / Mutagen / Venom Detonation (Hexen II / Heretic II / Daikatana / SiN) */
    if (style == CL_FX_EXPLO_ACID) {
        int n = fx_scale_count(24, 8, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(2.0f, 12.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(60.0f, 210.0f) * sc, d.vel);
            d.vel[2] += 40.0f;
            VectorSet(d.accel, 0, 0, -480.0f);
            d.drag = 1.1f;
            d.life = fx_rand_range(0.35f, 0.85f);
            d.size_start = fx_rand_range(2.8f, 5.8f) * sc; d.size_end = 1.4f;
            d.alpha_start = 0.92f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 8.0f;
            VectorSet(d.color, 0.22f, 0.92f, 0.16f);
            VectorSet(d.emissive, 0.38f, 1.95f, 0.24f);
            d.mode = (i & 1) ? R_FX_MODE_VELOCITY_STRETCH : R_FX_MODE_BILLBOARD;
            d.stretch_scale = 0.035f;
            d.tile_base = (uint8_t)(R_FX_TILE_MIST_BASE + (fx_rng_u32() & 3u));
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        int fume_n = fx_scale_count(10, 4, &cfg);
        for (int i = 0; i < fume_n; i++) {
            fx_particle_desc_t m;
            memset(&m, 0, sizeof(m));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(4.0f, 18.0f) * sc, rv, m.pos);
            VectorScale(rv, fx_rand_range(16.0f, 54.0f) * sc, m.vel);
            m.vel[2] += 26.0f;
            m.drag = 2.0f;
            m.life = fx_rand_range(0.75f, 1.55f);
            m.size_start = 10.0f * sc; m.size_end = 36.0f * sc;
            m.alpha_start = 0.62f; m.alpha_end = 0.0f;
            m.inv_softness = 1.0f / 16.0f;
            VectorSet(m.color, 0.24f, 0.72f, 0.18f);
            VectorSet(m.emissive, 0.24f, 0.85f, 0.14f);
            m.mode = R_FX_MODE_BILLBOARD;
            m.tile_base = R_FX_TILE_SMOKE_BASE; m.tile_count = 16u;
            m.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
            m.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&m, &cfg);
        }
        return;
    }

    /* Blinding Magnesium Flashbang (SoF Flashpak / UFO:AI) */
    if (style == CL_FX_EXPLO_FLASHBANG) {
        fx_particle_desc_t fl;
        memset(&fl, 0, sizeof(fl));
        VectorCopy(origin, fl.pos);
        fl.life = 0.24f;
        fl.size_start = 32.0f * sc; fl.size_end = 115.0f * sc;
        fl.alpha_start = 0.96f; fl.alpha_end = 0.0f;
        fl.inv_softness = 1.0f / 22.0f;
        VectorSet(fl.emissive, 4.5f, 4.5f, 4.8f);
        fl.emissive_decay = 1.6f;
        fl.mode = R_FX_MODE_BILLBOARD;
        fl.tile_base = R_FX_TILE_FLASH_STAR; fl.tile_count = 1u;
        fl.flags = R_FX_FLAG_SOFT_DEPTH;
        fl.priority = FX_PRIO_EXPLO;
        fx_spawn_particle(&fl, &cfg);

        int sm_n = fx_scale_count(8, 3, &cfg);
        for (int i = 0; i < sm_n; i++) {
            fx_particle_desc_t sm;
            memset(&sm, 0, sizeof(sm));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorCopy(origin, sm.pos);
            VectorScale(rv, fx_rand_range(24.0f, 75.0f) * sc, sm.vel);
            sm.drag = 2.6f;
            sm.life = fx_rand_range(0.65f, 1.35f);
            sm.size_start = 8.0f * sc; sm.size_end = 34.0f * sc;
            sm.alpha_start = 0.55f; sm.alpha_end = 0.0f;
            sm.inv_softness = 1.0f / 14.0f;
            VectorSet(sm.color, 0.88f, 0.90f, 0.94f);
            sm.mode = R_FX_MODE_BILLBOARD;
            sm.tile_base = R_FX_TILE_SMOKE_BASE; sm.tile_count = 16u;
            sm.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
            sm.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&sm, &cfg);
        }
        return;
    }

    /* Non-Lethal Paintball 2 Pressurized Paint Grenade Cloud + Radial Splatters */
    if (style == CL_FX_EXPLO_PAINT_GRENADE) {
        vec3_t pcol = { 0.95f, 0.20f, 0.18f };
        if (custom_rgb) VectorCopy(custom_rgb, pcol);
        int mist_n = fx_scale_count(18, 6, &cfg);
        for (int i = 0; i < mist_n; i++) {
            fx_particle_desc_t m;
            memset(&m, 0, sizeof(m));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(2.0f, 12.0f) * sc, rv, m.pos);
            VectorScale(rv, fx_rand_range(45.0f, 165.0f) * sc, m.vel);
            m.vel[2] += fx_rand_range(15.0f, 55.0f);
            m.drag = 2.4f;
            m.life = fx_rand_range(0.45f, 1.05f);
            m.size_start = 7.0f * sc; m.size_end = 28.0f * sc;
            m.alpha_start = 0.82f; m.alpha_end = 0.0f;
            m.inv_softness = 1.0f / 14.0f;
            VectorCopy(pcol, m.color);
            m.mode = R_FX_MODE_BILLBOARD;
            m.tile_base = R_FX_TILE_SMOKE_BASE; m.tile_count = 16u;
            m.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
            m.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&m, &cfg);
        }
        int drop_n = fx_scale_count(36, 12, &cfg);
        for (int i = 0; i < drop_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorCopy(origin, d.pos);
            VectorScale(rv, fx_rand_range(95.0f, 320.0f) * sc, d.vel);
            d.vel[2] += fx_rand_range(20.0f, 90.0f);
            VectorSet(d.accel, 0, 0, -540.0f);
            d.drag = 0.85f;
            d.life = fx_rand_range(0.35f, 0.85f);
            d.size_start = fx_rand_range(2.2f, 4.8f) * sc; d.size_end = 1.2f;
            d.alpha_start = 0.96f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 6.0f;
            VectorCopy(pcol, d.color);
            d.mode = (i & 1) ? R_FX_MODE_VELOCITY_STRETCH : R_FX_MODE_BILLBOARD;
            d.stretch_scale = 0.032f;
            d.tile_base = (uint8_t)(R_FX_TILE_MIST_BASE + (fx_rng_u32() & 3u));
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        /* Stamp omnidirectional glossy paint splatters reusing the 6 surround traces */
        if (g_fx.hooks.spawn_blood_decal) {
            for (int a = 0; a < 6; a++) {
                if (axis_hits[a].hit) {
                    g_fx.hooks.spawn_blood_decal(axis_hits[a].endpos, axis_hits[a].normal, k_axes[a],
                                                 R_BLOOD_DECAL_BURST, R_BLOOD_FLAG_PAINT,
                                                 1.15f * sc, pcol);
                }
            }
        }
        return;
    }

    /* Standard / Rocket / Grenade / Big / Plasma / Tactical Dust / Custom RGB BSE Mushroom Cloud */
    const bool is_plasma = (style == CL_FX_EXPLO_PLASMA);
    const bool is_tactical = (style == CL_FX_EXPLO_TACTICAL_DUST);
    vec3_t fire_tint = { 1.0f, 1.0f, 1.0f };
    if (style == CL_FX_EXPLO_CUSTOM_RGB && custom_rgb) {
        VectorCopy(custom_rgb, fire_tint);
    } else if (is_plasma) {
        if (custom_rgb) VectorCopy(custom_rgb, fire_tint);
        else VectorSet(fire_tint, 1.0f, 0.72f, 0.30f);
    } else if (is_tactical) {
        VectorSet(fire_tint, 0.92f, 0.62f, 0.28f);
    }

    /* 1. Initial blinding core flash */
    {
        fx_particle_desc_t fl;
        memset(&fl, 0, sizeof(fl));
        VectorCopy(origin, fl.pos);
        fl.life = 0.14f;
        fl.size_start = 20.0f * sc;
        fl.size_end = 62.0f * sc;
        fl.alpha_start = 0.90f;
        fl.alpha_end = 0.0f;
        fl.inv_softness = 1.0f / 20.0f;
        VectorSet(fl.emissive, 3.2f * fire_tint[0], 2.15f * fire_tint[1], 1.15f * fire_tint[2]);
        fl.emissive_decay = 1.8f;
        fl.mode = R_FX_MODE_BILLBOARD;
        fl.tile_base = R_FX_TILE_GLOW;
        fl.tile_count = 1u;
        fl.flags = R_FX_FLAG_SOFT_DEPTH;
        fl.priority = FX_PRIO_EXPLO;
        fx_spawn_particle(&fl, &cfg);
    }

    /* 2. Multi-lobe BSE cauliflower fireball-to-smoke mushroom cap + stem */
    const bool is_grenade = (style == CL_FX_EXPLO_GRENADE);
    const float lean_x = fx_rand_signed() * 14.0f * sc;
    const float lean_y = fx_rand_signed() * 14.0f * sc;
    int core_blobs = fx_scale_count(style == CL_FX_EXPLO_PLAIN ? 10 : 18, 6, &cfg);
    for (int i = 0; i < core_blobs; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        float frac = (float)i / (float)max(core_blobs, 1);
        vec3_t rv;
        fx_rand_unit_vec(rv);
        /* Flatten vertical component if hugging floor/ceiling or rocket mushroom cap */
        if (has_surface) {
            float into = DotProduct(rv, wall_normal);
            if (into < 0.0f)
                VectorMA(rv, -into * 1.45f, wall_normal, rv);
            VectorNormalize(rv);
        }
        bool is_cap = (i % 3 != 0);
        float rad = fx_rand_range(3.0f, 15.0f) * sc;
        VectorMA(origin, rad, rv, d.pos);
        float speed = fx_rand_range(28.0f, 92.0f) * sc;
        VectorScale(rv, speed, d.vel);
        if (is_cap) {
            d.vel[0] += lean_x * 0.65f;
            d.vel[1] += lean_y * 0.65f;
            d.vel[2] = (is_grenade ? fx_rand_range(38.0f, 88.0f) : fx_rand_range(52.0f, 118.0f)) * sc * rise_scale;
        } else if (is_grenade && floor_near > 0.5f) {
            /* Ground fireball rolls outward along the floor */
            d.vel[2] = fx_rand_range(-10.0f, 12.0f);
            d.vel[0] *= 1.45f;
            d.vel[1] *= 1.45f;
        } else {
            /* Rising stem */
            d.vel[2] = fx_rand_range(18.0f, 54.0f) * sc * rise_scale;
        }
        VectorSet(d.accel, 0.0f, 0.0f, (is_cap ? 32.0f : 14.0f) * rise_scale);
        d.drag = fx_rand_range(2.0f, 3.0f);
        d.life = fx_rand_range(0.75f, 1.38f) * (0.85f + 0.30f * frac);
        d.size_start = fx_rand_range(12.0f, 20.0f) * sc;
        d.size_end = fx_rand_range(32.0f, 54.0f) * sc;
        d.roll = fx_rand01() * 6.283f;
        d.roll_vel = fx_rand_signed() * 1.35f;
        d.alpha_start = 0.94f;
        d.alpha_end = 0.0f;
        d.fade_in_frac = 0.05f;
        d.inv_softness = 1.0f / (16.0f * sc);
        d.curl_amp = (cfg.quality >= R_FX_QUALITY_ULTRA) ? 18.0f : 6.0f;
        VectorSet(d.color, 0.14f, 0.13f, 0.13f);
        VectorScale(fire_tint, fx_rand_range(1.10f, 1.55f), d.emissive);
        d.emissive_decay = 1.0f;
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = R_FX_TILE_FIRE_BASE;
        d.tile_count = 16u;
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FIRE_RAMP | R_FX_FLAG_FLIPBOOK |
                             R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_EXPLO;
        fx_spawn_particle(&d, &cfg);
    }
    if (style == CL_FX_EXPLO_PLAIN) {
        /* Compact plain blast: full multi-lobe fireball & subtle heat shimmer without giant debris shower */
        vec3_t sheen = { 1.0f * fire_tint[0], 0.62f * fire_tint[1], 0.24f * fire_tint[2] };
        fx_spawn_distort_ring(origin, wall_normal, 10.0f * sc, 62.0f * sc, 0.32f, 0.68f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD, R_FX_DISTORT_FLAG_SOFT_DEPTH, &cfg);
        return;
    }

    /* 3. Lingering dark drifting smoke billows (dusty brown-gray for D-Day/SoF tactical blasts!) */
    int smoke_n = fx_scale_count(is_tactical ? 16 : (is_plasma ? 6 : 10), 4, &cfg);
    for (int i = 0; i < smoke_n; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        fx_rand_unit_vec(rv);
        VectorMA(origin, fx_rand_range(6.0f, 22.0f) * sc, rv, d.pos);
        d.vel[0] = rv[0] * 32.0f * sc + lean_x;
        d.vel[1] = rv[1] * 32.0f * sc + lean_y;
        d.vel[2] = fx_rand_range(26.0f, is_tactical ? 86.0f : 62.0f) * sc * rise_scale;
        VectorSet(d.accel, 0.0f, 0.0f, (is_tactical ? -18.0f : 14.0f) * rise_scale);
        d.drag = 1.6f;
        d.life = fx_rand_range(1.45f, is_tactical ? 3.1f : 2.65f);
        d.size_start = fx_rand_range(16.0f, 24.0f) * sc;
        d.size_end = fx_rand_range(44.0f, is_tactical ? 82.0f : 72.0f) * sc;
        d.roll = fx_rand01() * 6.283f;
        d.roll_vel = fx_rand_signed() * 0.8f;
        d.alpha_start = is_tactical ? 0.72f : 0.56f;
        d.alpha_end = 0.0f;
        d.fade_in_frac = 0.14f;
        d.inv_softness = 1.0f / (20.0f * sc);
        d.curl_amp = (cfg.quality >= R_FX_QUALITY_ULTRA) ? 24.0f : 8.0f;
        float shade = fx_rand_range(0.14f, 0.24f);
        if (is_tactical) {
            float dust = fx_rand_range(0.28f, 0.42f);
            VectorSet(d.color, dust * 1.06f, dust * 0.94f, dust * 0.78f);
        } else {
            VectorSet(d.color, shade, shade * 0.98f, shade * 0.96f);
        }
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = R_FX_TILE_SMOKE_BASE;
        d.tile_count = 16u;
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_AMBIENT;
        fx_spawn_particle(&d, &cfg);
    }

    /* 4. Dual pressure-wave shockwave ring + refractive distortion shockwave */
    {
        fx_particle_desc_t r;
        memset(&r, 0, sizeof(r));
        VectorCopy(origin, r.pos);
        VectorCopy(wall_normal, r.aux);
        r.life = 0.34f;
        r.size_start = 10.0f * sc;
        r.size_end = 86.0f * sc;
        r.alpha_start = 0.62f;
        r.alpha_end = 0.0f;
        r.inv_softness = 1.0f / 14.0f;
        VectorSet(r.emissive, 1.55f * fire_tint[0], 0.85f * fire_tint[1], 0.32f * fire_tint[2]);
        r.mode = has_surface ? R_FX_MODE_SURFACE_RING : R_FX_MODE_BILLBOARD;
        r.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_RING | R_FX_FLAG_SOFT_DEPTH);
        r.priority = FX_PRIO_EXPLO;
        fx_spawn_particle(&r, &cfg);
    }
    {
        vec3_t sheen = { 1.0f * fire_tint[0], 0.62f * fire_tint[1], 0.24f * fire_tint[2] };
        fx_spawn_distort_ring(origin, wall_normal, 12.0f * sc, 94.0f * sc, 0.42f, 0.95f,
                              sheen, R_FX_DISTORT_MODE_RING_BILLBOARD,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_DOUBLE_RING, &cfg);
        if (cfg.quality >= R_FX_QUALITY_ULTRA) {
            /* Ultra persistent rising heat-haze distortion column above major blasts */
            vec3_t top;
            VectorCopy(origin, top);
            top[2] += 42.0f * sc * rise_scale;
            fx_spawn_distort_ring(top, wall_normal, 18.0f * sc, 64.0f * sc, 1.15f, 0.48f,
                                  sheen, R_FX_DISTORT_MODE_RING_BILLBOARD,
                                  R_FX_DISTORT_FLAG_SOFT_DEPTH, &cfg);
        }
    }

    /* 5. Bouncing sparks, hot embers & angular debris */
    int spk_n = fx_scale_count(28, 8, &cfg);
    for (int i = 0; i < spk_n; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        fx_rand_unit_vec(rv);
        if (has_surface && DotProduct(rv, wall_normal) < 0.0f)
            VectorMA(rv, -2.0f * DotProduct(rv, wall_normal), wall_normal, rv);
        VectorMA(origin, fx_rand_range(2.0f, 10.0f) * sc, rv, d.pos);
        VectorScale(rv, fx_rand_range(110.0f, 360.0f) * sc, d.vel);
        d.vel[2] += fx_rand_range(40.0f, 120.0f);
        VectorSet(d.accel, 0.0f, 0.0f, -520.0f);
        d.drag = 0.85f;
        d.life = fx_rand_range(0.45f, 1.20f);
        d.size_start = fx_rand_range(1.2f, 2.4f) * sc;
        d.size_end = 0.45f;
        d.alpha_start = 0.95f;
        d.alpha_end = 0.0f;
        d.stretch_scale = 0.042f;
        d.inv_softness = 1.0f / 6.0f;
        d.restitution = 0.52f;
        VectorSet(d.emissive, 2.8f * fire_tint[0], 1.45f * fire_tint[1], 0.42f * fire_tint[2]);
        d.mode = R_FX_MODE_VELOCITY_STRETCH;
        d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_EXPLO;
        d.phys_mode = FX_PHYS_BOUNCE;
        d.bounces = 2u;
        fx_spawn_particle(&d, &cfg);
    }

    int deb_n = fx_scale_count(10, 3, &cfg);
    for (int i = 0; i < deb_n; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        fx_rand_unit_vec(rv);
        if (has_surface && DotProduct(rv, wall_normal) < 0.0f)
            VectorMA(rv, -2.0f * DotProduct(rv, wall_normal), wall_normal, rv);
        VectorMA(origin, fx_rand_range(2.0f, 12.0f) * sc, rv, d.pos);
        VectorScale(rv, fx_rand_range(90.0f, 260.0f) * sc, d.vel);
        d.vel[2] += fx_rand_range(60.0f, 160.0f);
        VectorSet(d.accel, 0.0f, 0.0f, -680.0f);
        d.drag = 0.35f;
        d.life = fx_rand_range(0.70f, 1.50f);
        d.size_start = fx_rand_range(2.2f, 4.8f) * sc;
        d.size_end = d.size_start * 0.7f;
        d.roll = fx_rand01() * 6.283f;
        d.roll_vel = fx_rand_signed() * 9.0f;
        d.alpha_start = 0.95f;
        d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 6.0f;
        d.restitution = 0.40f;
        VectorSet(d.color, 0.24f, 0.22f, 0.20f);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_TILE_DEBRIS_BASE + (fx_rng_u32() & 3u));
        d.tile_count = 1u;
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_IMPACT;
        d.phys_mode = FX_PHYS_BOUNCE;
        d.bounces = 2u;
        fx_spawn_particle(&d, &cfg);
    }
}

/* ---- Surface-Aware Impacts & Blood/Gore Bursts ---- */

void CL_EnhancedFX_SpawnImpact(const float origin[3], const float dir[3],
                               cl_fx_impact_kind_t kind, int32_t color,
                               int count, int subtype)
{
    if (!origin)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    vec3_t n = { 0, 0, 1 };
    if (dir) {
        VectorCopy(dir, n);
        if (VectorNormalize(n) < 1e-4f)
            VectorSet(n, 0, 0, 1);
    }

    if (kind == CL_FX_IMPACT_GUNSHOT || kind == CL_FX_IMPACT_SHOTGUN) {
        /* Record for bullet-tracer fuzzy linking */
        if (g_fx.impact_count < FX_MAX_PENDING_IMPACTS) {
            VectorCopy(origin, g_fx.impacts[g_fx.impact_count].pos);
            g_fx.impacts[g_fx.impact_count].time = g_fx.sim_time;
            g_fx.impact_count++;
        }
    }

    /* Paintball 2 paint splatter override (non-gore vivid glossy paint + persistent decals!) */
    if (kind == CL_FX_IMPACT_PAINT) {
        vec3_t pcol;
        fx_unpack_palette_rgb(color, pcol);
        int sp = fx_scale_count(max(count / 2, 10), 4, &cfg);
        for (int i = 0; i < sp; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv;
            fx_rand_unit_vec(rv);
            VectorMA(n, 0.78f, rv, d.vel);
            VectorNormalize(d.vel);
            VectorScale(d.vel, fx_rand_range(55.0f, 195.0f), d.vel);
            VectorCopy(origin, d.pos);
            VectorSet(d.accel, 0, 0, -500.0f);
            d.drag = 1.4f;
            d.life = fx_rand_range(0.28f, 0.62f);
            d.size_start = fx_rand_range(2.2f, 5.2f);
            d.size_end = d.size_start * 1.25f;
            d.alpha_start = 0.95f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 8.0f;
            VectorCopy(pcol, d.color);
            d.mode = (i & 1) ? R_FX_MODE_VELOCITY_STRETCH : R_FX_MODE_BILLBOARD;
            d.stretch_scale = 0.032f;
            d.tile_base = (uint8_t)(R_FX_TILE_MIST_BASE + (fx_rng_u32() & 3u));
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_IMPACT;
            fx_spawn_particle(&d, &cfg);
        }
        /* Stamp persistent glossy colored paint splatter decal on the impacted wall/floor */
        if (g_fx.hooks.spawn_blood_decal) {
            vec3_t p0, p1;
            VectorMA(origin, 4.0f, n, p0);
            VectorMA(origin, -10.0f, n, p1);
            cl_fx_trace_hit_t hit;
            if (fx_trace_ray(p0, p1, &hit)) {
                r_blood_decal_style_t pst = (fabsf(hit.normal[2]) < 0.45f && fx_rand01() < 0.25f)
                    ? R_BLOOD_DECAL_DRIP : R_BLOOD_DECAL_BURST;
                g_fx.hooks.spawn_blood_decal(hit.endpos, hit.normal, n,
                                             pst, R_BLOOD_FLAG_PAINT,
                                             fx_rand_range(0.62f, 0.95f), pcol);
            }
        }
        return;
    }

    /* Blood & Enhanced Gore Impacts (delegated to dedicated src/client/gore.c) */
    if (kind == CL_FX_IMPACT_BLOOD || kind == CL_FX_IMPACT_GREENBLOOD) {
#ifndef FNTECH2_JOBS_TEST_ONLY
        if (Com_GameIsPaintball2() || Com_GameIsAnachronox())
            return;
#endif
        if (!cfg.gore_enabled)
            return;
        CL_Gore_SpawnImpact(origin, n, kind == CL_FX_IMPACT_GREENBLOOD, count, subtype, &cfg);
        return;
    }

    /* Probe surface material for solid weapon impacts (skip non-wall kinds & Low quality) */
    int mat = CL_FX_MAT_DEFAULT;
    if (cfg.max_traces_per_tick > 0 &&
        kind != CL_FX_IMPACT_SHIELD && kind != CL_FX_IMPACT_SPLASH && kind != CL_FX_IMPACT_SPARKS) {
        vec3_t p0, p1;
        VectorMA(origin, 4.0f, n, p0);
        VectorMA(origin, -8.0f, n, p1);
        cl_fx_trace_hit_t hit;
        if (fx_trace_ray(p0, p1, &hit)) {
            mat = hit.surface_material;
            VectorCopy(hit.normal, n);
        }
    }

    vec3_t base_rgb = { 1.0f, 0.72f, 0.25f };
    const bool has_custom_color = (color != 0 && color != 0xe0);
    if (kind == CL_FX_IMPACT_BLASTER || kind == CL_FX_IMPACT_SHIELD ||
        kind == CL_FX_IMPACT_SPLASH || kind == CL_FX_IMPACT_GENERIC ||
        kind == CL_FX_IMPACT_FLECHETTE ||
        ((kind == CL_FX_IMPACT_SPARKS || kind == CL_FX_IMPACT_WELDING) && has_custom_color)) {
        fx_unpack_palette_rgb(color, base_rgb);
        /* Avoid pitch-black emissive if caller passed index 0 for generic/shield */
        if (base_rgb[0] + base_rgb[1] + base_rgb[2] < 0.08f) {
            if (kind == CL_FX_IMPACT_SHIELD) VectorSet(base_rgb, 0.32f, 0.78f, 1.0f);
            else if (kind == CL_FX_IMPACT_FLECHETTE) VectorSet(base_rgb, 0.58f, 0.76f, 0.96f);
            else VectorSet(base_rgb, 1.0f, 0.72f, 0.25f);
        }
    }
    const bool use_colored_emissive = (kind == CL_FX_IMPACT_BLASTER || kind == CL_FX_IMPACT_SHIELD ||
                                       kind == CL_FX_IMPACT_FLECHETTE || kind == CL_FX_IMPACT_GENERIC ||
                                       ((kind == CL_FX_IMPACT_SPARKS || kind == CL_FX_IMPACT_WELDING) && has_custom_color));
    const bool is_tunnel_up = (kind == CL_FX_IMPACT_SPARKS && subtype == 3);

    /* Spatial/temporal coalescing for multi-pellet shotgun & rapid spark bursts so
     * 12-20 pellets hitting behind/on an enemy never explode into 60+ blinding yellow lasers. */
    uint16_t cluster_hits = 1u;
    if (!is_tunnel_up &&
        (kind == CL_FX_IMPACT_SHOTGUN || kind == CL_FX_IMPACT_GUNSHOT || kind == CL_FX_IMPACT_SPARKS)) {
        const float now = g_fx.sim_time;
        const float radius_sq = (kind == CL_FX_IMPACT_SHOTGUN) ? (34.0f * 34.0f) : (24.0f * 24.0f);
        const float window = 0.055f;
        fx_impact_cluster_t *found = NULL;
        for (uint32_t ci = 0u; ci < FX_MAX_IMPACT_CLUSTERS; ci++) {
            fx_impact_cluster_t *c = &g_fx.impact_clusters[ci];
            float dt_c = now - c->time;
            if (c->hits > 0u && c->kind == (int)kind && dt_c >= 0.0f && dt_c <= window) {
                vec3_t diff;
                VectorSubtract(origin, c->pos, diff);
                if (DotProduct(diff, diff) <= radius_sq) {
                    found = c;
                    break;
                }
            }
        }
        if (found) {
            found->hits++;
            found->time = now;
            cluster_hits = found->hits;
        } else {
            fx_impact_cluster_t *dst = &g_fx.impact_clusters[g_fx.impact_cluster_cursor % FX_MAX_IMPACT_CLUSTERS];
            g_fx.impact_cluster_cursor++;
            VectorCopy(origin, dst->pos);
            dst->time = now;
            dst->kind = (int)kind;
            dst->hits = 1u;
        }
    }

    /* Surface impact flash (emitted once per cluster so multi-pellet hits never white-out) */
    if ((kind == CL_FX_IMPACT_BLASTER || kind == CL_FX_IMPACT_GUNSHOT || kind == CL_FX_IMPACT_SHOTGUN ||
         kind == CL_FX_IMPACT_SHIELD || kind == CL_FX_IMPACT_SPARKS || kind == CL_FX_IMPACT_WELDING ||
         kind == CL_FX_IMPACT_FLECHETTE) && cluster_hits == 1u) {
        fx_particle_desc_t fl;
        memset(&fl, 0, sizeof(fl));
        VectorMA(origin, 1.5f, n, fl.pos);
        fl.life = (kind == CL_FX_IMPACT_BLASTER) ? 0.13f : 0.065f;
        fl.size_start = (kind == CL_FX_IMPACT_BLASTER) ? 9.5f :
                        (kind == CL_FX_IMPACT_SHOTGUN ? 4.2f :
                         (kind == CL_FX_IMPACT_SPARKS ? 4.8f : 6.2f));
        fl.size_end = fl.size_start * 1.50f;
        fl.alpha_start = (kind == CL_FX_IMPACT_SHOTGUN || kind == CL_FX_IMPACT_SPARKS) ? 0.65f : 0.84f;
        fl.alpha_end = 0.0f;
        fl.inv_softness = 1.0f / 8.0f;
        if (use_colored_emissive)
            VectorScale(base_rgb, 2.25f, fl.emissive);
        else if (kind == CL_FX_IMPACT_SHOTGUN || kind == CL_FX_IMPACT_SPARKS)
            VectorSet(fl.emissive, 1.75f, 1.12f, 0.42f);
        else
            VectorSet(fl.emissive, 2.15f, 1.38f, 0.56f);
        fl.mode = R_FX_MODE_BILLBOARD;
        fl.tile_base = R_FX_TILE_GLOW;
        fl.tile_count = 1u;
        fl.flags = R_FX_FLAG_SOFT_DEPTH;
        fl.priority = FX_PRIO_IMPACT;
        fx_spawn_particle(&fl, &cfg);
    }

    /* Material-aware directional sparks (metal/blaster/welding/shield spark; stone/wood/dirt
     * emit dust chips instead of welding showers, and multi-pellet bursts coalesce cleanly). */
    int spk_base = 0;
    if (kind == CL_FX_IMPACT_SHOTGUN) {
        if (mat == CL_FX_MAT_METAL)
            spk_base = (cluster_hits == 1u) ? 3 : ((cluster_hits <= 3u) ? 1 : 0);
        else if (mat == CL_FX_MAT_WOOD || mat == CL_FX_MAT_DIRT)
            spk_base = 0;
        else
            spk_base = (cluster_hits == 1u) ? 1 : 0;
    } else if (kind == CL_FX_IMPACT_GUNSHOT) {
        if (mat == CL_FX_MAT_METAL)
            spk_base = (cluster_hits == 1u) ? 6 : ((cluster_hits <= 2u) ? 3 : 1);
        else if (mat == CL_FX_MAT_WOOD || mat == CL_FX_MAT_DIRT)
            spk_base = 0;
        else
            spk_base = (cluster_hits == 1u) ? 2 : 0;
    } else if (kind == CL_FX_IMPACT_SPARKS && !is_tunnel_up) {
        if (cluster_hits == 1u)
            spk_base = Q_clip(count / 3, 4, 8);
        else if (cluster_hits == 2u)
            spk_base = 2;
        else
            spk_base = 0;
    } else if (kind == CL_FX_IMPACT_BLASTER) {
        spk_base = 10;
    } else if (kind == CL_FX_IMPACT_WELDING) {
        spk_base = 12;
    } else {
        spk_base = (count > 24) ? 10 : 6;
    }
    int spk_n = (spk_base > 0) ? fx_scale_count(spk_base, 1, &cfg) : 0;
    for (int i = 0; i < spk_n; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        fx_rand_unit_vec(rv);
        VectorMA(origin, 1.0f, n, d.pos);
        VectorMA(n, 0.78f, rv, d.vel);
        VectorNormalize(d.vel);
        VectorScale(d.vel, fx_rand_range(75.0f, 215.0f), d.vel);
        VectorSet(d.accel, 0, 0, is_tunnel_up ? 140.0f : -800.0f);
        d.drag = 0.72f;
        d.life = fx_rand_range(0.14f, 0.34f);
        d.size_start = fx_rand_range(0.55f, 1.05f);
        d.size_end = 0.25f;
        d.stretch_scale = 0.018f;
        d.alpha_start = 0.90f; d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 6.0f;
        d.restitution = 0.52f;
        if (use_colored_emissive)
            VectorScale(base_rgb, 2.45f, d.emissive);
        else
            VectorSet(d.emissive, 2.15f, 1.35f, 0.42f);
        d.mode = R_FX_MODE_VELOCITY_STRETCH;
        d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_IMPACT;
        d.phys_mode = FX_PHYS_BOUNCE;
        d.bounces = 1u;
        fx_spawn_particle(&d, &cfg);
    }
    if (kind == CL_FX_IMPACT_SHIELD) {
        fx_spawn_distort_ring(origin, n, 4.0f, 28.0f, 0.24f, 0.65f,
                              base_rgb, R_FX_DISTORT_MODE_SURFACE_RING,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH, &cfg);
    }

    /* Dust / smoke puff on stone, dirt, wood, gunshot, shotgun, flechette (material-aware & coalesced) */
    if ((kind == CL_FX_IMPACT_GUNSHOT || kind == CL_FX_IMPACT_SHOTGUN ||
         kind == CL_FX_IMPACT_FLECHETTE || kind == CL_FX_IMPACT_BLASTER) &&
        (kind != CL_FX_IMPACT_SHOTGUN || cluster_hits <= 2u) &&
        (mat != CL_FX_MAT_METAL || cluster_hits == 1u)) {
        int puff_base = (mat == CL_FX_MAT_METAL) ? 1 : (kind == CL_FX_IMPACT_SHOTGUN ? 1 : 3);
        int puff_n = fx_scale_count(puff_base, 1, &cfg);
        if (mat == CL_FX_MAT_METAL)
            puff_n = 1;
        for (int i = 0; i < puff_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv;
            fx_rand_unit_vec(rv);
            VectorMA(origin, 2.0f, n, d.pos);
            VectorMA(n, 0.6f, rv, d.vel);
            VectorScale(d.vel, fx_rand_range(16.0f, 48.0f), d.vel);
            d.vel[2] += 10.0f;
            d.drag = 3.1f;
            d.life = fx_rand_range(0.24f, 0.54f);
            d.size_start = fx_rand_range(3.5f, 5.8f);
            d.size_end = fx_rand_range(10.0f, 17.5f);
            d.roll = fx_rand01() * 6.283f;
            d.roll_vel = fx_rand_signed() * 1.6f;
            d.alpha_start = (mat == CL_FX_MAT_METAL) ? 0.24f :
                            ((kind == CL_FX_IMPACT_SHOTGUN) ? 0.34f : 0.46f);
            d.alpha_end = 0.0f;
            d.fade_in_frac = 0.08f;
            d.inv_softness = 1.0f / 10.0f;
            if (mat == CL_FX_MAT_WOOD) VectorSet(d.color, 0.52f, 0.40f, 0.28f);
            else if (mat == CL_FX_MAT_DIRT) VectorSet(d.color, 0.44f, 0.36f, 0.26f);
            else if (mat == CL_FX_MAT_METAL) VectorSet(d.color, 0.40f, 0.40f, 0.42f);
            else VectorSet(d.color, 0.48f, 0.46f, 0.44f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_SMOKE_BASE;
            d.tile_count = 16u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_IMPACT;
            fx_spawn_particle(&d, &cfg);
        }
    }
    (void)subtype;
}

/* ---- Layered Liquid Penetration Splash ---- */

void CL_EnhancedFX_SpawnLiquidSplash(const float origin[3], const float normal[3],
                                     const float incoming_dir[3], int liquid_kind,
                                     bool brown_water, float scale, bool hot_steam,
                                     bool exiting)
{
    if (!origin)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    vec3_t n = { 0, 0, 1 };
    if (normal) {
        VectorCopy(normal, n);
        if (VectorNormalize(n) < 1e-4f) VectorSet(n, 0, 0, 1);
    }
    float sc = Q_clipf(scale, 0.35f, 2.2f);
    vec3_t col, emis = { 0, 0, 0 };
    if (liquid_kind == 3) {
        VectorSet(col, 0.95f, 0.32f, 0.05f);
        VectorSet(emis, 2.4f, 0.78f, 0.10f);
    } else if (liquid_kind == 2) {
        VectorSet(col, 0.30f, 0.85f, 0.18f);
        VectorSet(emis, 0.35f, 1.15f, 0.14f);
    } else if (brown_water) {
        VectorSet(col, 0.56f, 0.50f, 0.38f);
    } else {
        VectorSet(col, 0.78f, 0.90f, 0.98f);
    }

    /* Concentric surface ripple ring */
    {
        fx_particle_desc_t r;
        memset(&r, 0, sizeof(r));
        VectorMA(origin, 0.6f, n, r.pos);
        VectorCopy(n, r.aux);
        r.life = 0.52f;
        r.size_start = 4.0f * sc;
        r.size_end = 28.0f * sc;
        r.alpha_start = 0.65f; r.alpha_end = 0.0f;
        r.inv_softness = 1.0f / 8.0f;
        VectorCopy(col, r.color);
        VectorCopy(emis, r.emissive);
        r.mode = R_FX_MODE_SURFACE_RING;
        r.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_RING | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_LIT);
        r.priority = FX_PRIO_IMPACT;
        fx_spawn_particle(&r, &cfg);
    }

    /* Momentum-angled splash crown & arcing droplets / lava sparks */
    int drops = fx_scale_count(14, 5, &cfg);
    for (int i = 0; i < drops; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        vec3_t rv;
        fx_rand_unit_vec(rv);
        VectorMA(origin, fx_rand_range(0.0f, 4.0f) * sc, rv, d.pos);
        VectorScale(n, fx_rand_range(75.0f, 175.0f) * sc, d.vel);
        VectorMA(d.vel, fx_rand_range(35.0f, 95.0f) * sc, rv, d.vel);
        if (incoming_dir)
            VectorMA(d.vel, (exiting ? 55.0f : -28.0f) * sc, incoming_dir, d.vel);
        VectorSet(d.accel, 0, 0, -520.0f);
        d.drag = 0.9f;
        d.life = fx_rand_range(0.35f, 0.78f);
        d.size_start = fx_rand_range(1.6f, 3.6f) * sc;
        d.size_end = d.size_start * 0.5f;
        d.stretch_scale = 0.032f;
        d.alpha_start = 0.85f; d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 8.0f;
        VectorCopy(col, d.color);
        VectorCopy(emis, d.emissive);
        d.mode = (liquid_kind == 3 || (i & 1)) ? R_FX_MODE_VELOCITY_STRETCH : R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_TILE_MIST_BASE + (fx_rng_u32() & 3u));
        d.tile_count = 1u;
        d.flags = (uint16_t)((liquid_kind == 3 ? R_FX_FLAG_PROCEDURAL_SPARK : R_FX_FLAG_LIT) | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_IMPACT;
        fx_spawn_particle(&d, &cfg);
    }

    /* Hot-projectile rising steam puff when hitting water */
    if (hot_steam && liquid_kind == 1) {
        int st_n = fx_scale_count(5, 2, &cfg);
        for (int i = 0; i < st_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorMA(origin, 2.0f, n, d.pos);
            VectorSet(d.vel, fx_rand_signed() * 20.0f, fx_rand_signed() * 20.0f, fx_rand_range(28.0f, 64.0f));
            d.drag = 2.0f;
            d.life = fx_rand_range(0.55f, 1.15f);
            d.size_start = 5.0f * sc;
            d.size_end = 18.0f * sc;
            d.alpha_start = 0.48f; d.alpha_end = 0.0f;
            d.fade_in_frac = 0.14f;
            d.inv_softness = 1.0f / 14.0f;
            VectorSet(d.color, 0.90f, 0.94f, 0.98f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_STEAM;
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE);
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
    }

    /* Underwater cavitation bubbles */
    if (liquid_kind != 3) {
        int bub_n = fx_scale_count(6, 2, &cfg);
        for (int i = 0; i < bub_n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorMA(origin, -fx_rand_range(4.0f, 14.0f), n, d.pos);
            d.pos[0] += fx_rand_signed() * 6.0f * sc;
            d.pos[1] += fx_rand_signed() * 6.0f * sc;
            VectorSet(d.vel, fx_rand_signed() * 14.0f, fx_rand_signed() * 14.0f, fx_rand_range(16.0f, 44.0f));
            d.drag = 1.8f;
            d.life = fx_rand_range(0.55f, 1.20f);
            d.size_start = fx_rand_range(1.2f, 2.8f) * sc;
            d.size_end = d.size_start * 1.2f;
            d.alpha_start = 0.78f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 6.0f;
            VectorCopy(col, d.color);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_BUBBLE;
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
    }
}

void CL_EnhancedFX_SpawnGlassImpact(const float origin[3], const float normal[3],
                                    float scale, bool energy_scorch,
                                    const float tint_rgb[3])
{
    if (!origin || !normal)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    vec3_t col = { 0.85f, 0.94f, 1.0f };
    if (tint_rgb)
        VectorCopy(tint_rgb, col);
    float s = Q_clipf(scale, 0.25f, 4.0f);
    int n = fx_scale_count(10, 4, &cfg);
    for (int i = 0; i < n; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        VectorCopy(origin, d.pos);
        vec3_t rnd;
        fx_rand_unit_vec(rnd);
        for (int k = 0; k < 3; k++)
            d.vel[k] = (normal[k] * 0.7f + rnd[k] * 0.85f) * fx_rand_range(60.0f, 190.0f) * s;
        VectorSet(d.accel, 0.0f, 0.0f, -580.0f);
        d.life = fx_rand_range(0.35f, 0.95f);
        d.size_start = fx_rand_range(1.4f, 3.2f) * s;
        d.size_end = d.size_start * 0.8f;
        d.roll = fx_rand01() * 6.283f;
        d.roll_vel = fx_rand_signed() * 10.0f;
        d.alpha_start = 0.90f;
        d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 6.0f;
        VectorCopy(col, d.color);
        VectorScale(col, energy_scorch ? 1.4f : 0.45f, d.emissive);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_TILE_DEBRIS_BASE + (fx_rng_u32() & 3u));
        d.tile_count = 1u;
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_IMPACT;
        d.phys_mode = FX_PHYS_BOUNCE;
        d.bounces = 2u;
        fx_spawn_particle(&d, &cfg);
    }
    if (energy_scorch) {
        fx_particle_desc_t fl;
        memset(&fl, 0, sizeof(fl));
        VectorCopy(origin, fl.pos);
        fl.life = 0.14f;
        fl.size_start = 6.0f * s;
        fl.size_end = 15.0f * s;
        fl.alpha_start = 0.92f;
        fl.alpha_end = 0.0f;
        fl.inv_softness = 1.0f / 8.0f;
        VectorCopy(col, fl.color);
        VectorScale(col, 2.2f, fl.emissive);
        fl.mode = R_FX_MODE_BILLBOARD;
        fl.tile_base = R_FX_TILE_FLASH_STAR;
        fl.tile_count = 1u;
        fl.flags = R_FX_FLAG_SOFT_DEPTH;
        fl.priority = FX_PRIO_IMPACT;
        fx_spawn_particle(&fl, &cfg);
    }
}

void CL_EnhancedFX_SpawnGlassShatter(const float mins[3], const float maxs[3],
                                     const float blast_origin[3],
                                     const float tint_rgb[3])
{
    if (!mins || !maxs)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;
    vec3_t col = { 0.85f, 0.95f, 1.0f };
    if (tint_rgb) VectorCopy(tint_rgb, col);
    int n = fx_scale_count(28, 10, &cfg);
    for (int i = 0; i < n; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        d.pos[0] = fx_rand_range(mins[0], maxs[0]);
        d.pos[1] = fx_rand_range(mins[1], maxs[1]);
        d.pos[2] = fx_rand_range(mins[2], maxs[2]);
        if (blast_origin) {
            VectorSubtract(d.pos, blast_origin, d.vel);
            VectorNormalize(d.vel);
            VectorScale(d.vel, fx_rand_range(80.0f, 220.0f), d.vel);
        } else {
            fx_rand_unit_vec(d.vel);
            VectorScale(d.vel, fx_rand_range(40.0f, 140.0f), d.vel);
        }
        VectorSet(d.accel, 0, 0, -620.0f);
        d.life = fx_rand_range(0.8f, 1.8f);
        d.size_start = fx_rand_range(2.2f, 5.2f);
        d.size_end = d.size_start;
        d.roll = fx_rand01() * 6.283f;
        d.roll_vel = fx_rand_signed() * 11.0f;
        d.alpha_start = 0.92f; d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 6.0f;
        VectorCopy(col, d.color);
        VectorScale(col, 0.55f, d.emissive);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = (uint8_t)(R_FX_TILE_DEBRIS_BASE + (fx_rng_u32() & 3u));
        d.tile_count = 1u;
        d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
        d.priority = FX_PRIO_IMPACT;
        d.phys_mode = FX_PHYS_BOUNCE;
        d.bounces = 2u;
        fx_spawn_particle(&d, &cfg);
    }
}

void CL_EnhancedFX_SpawnForcefieldImpact(const float origin[3], const float normal[3],
                                         int field_kind, float scale, bool energy_weapon)
{
    (void)energy_weapon;
    int32_t col = field_kind == 1 ? 0xE8 : (field_kind == 2 ? 0xE0 : 0x74);
    CL_EnhancedFX_SpawnImpact(origin, normal, CL_FX_IMPACT_SHIELD, col, (int)(12.0f * scale), 0);
}

void CL_EnhancedFX_SpawnForcefieldSurge(const float mins[3], const float maxs[3],
                                        int field_kind, bool activating)
{
    if (!mins || !maxs) return;
    vec3_t mid, n = { 0, 0, 1 };
    VectorAvg(mins, maxs, mid);
    CL_EnhancedFX_SpawnForcefieldImpact(mid, n, field_kind, activating ? 1.2f : 1.5f, true);
}

/* ---- Q4-Inspired Railgun Trail + Cylindrical Refractive Air Wake ---- */

void CL_EnhancedFX_SpawnRailTrail(const float start[3], const float end[3],
                                  bool rail2, const float team_color[3])
{
    if (!start || !end)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    vec3_t delta, dir, u_axis, v_axis;
    VectorSubtract(end, start, delta);
    float total_len = VectorLength(delta);
    if (total_len < 2.0f)
        return;
    VectorScale(delta, 1.0f / total_len, dir);
    fx_make_ortho(dir, u_axis, v_axis);

    vec3_t primary = { 0.22f, 0.58f, 1.0f };
    if (team_color && (team_color[0] + team_color[1] + team_color[2]) > 0.01f) {
        VectorCopy(team_color, primary);
    } else if (rail2) {
        VectorSet(primary, 0.95f, 0.28f, 0.14f);
    }

    const float life_mult = rail2 ? 1.45f : 1.0f;
    const int segs = Q_clip((int)(total_len / 64.0f) + 2, 2, (int)FX_RIBBON_MAX_POINTS - 1);

    /* 1. Searing white-cored analytic beam ribbon */
    fx_ribbon_t *core = fx_alloc_ribbon(0, CL_FX_TRAIL_PLASMA, &cfg);
    if (core) {
        core->point_life = 0.52f * life_mult;
        core->half_width = 3.2f;
        core->width_end_scale = 0.35f;
        core->u_scale = 0.025f;
        core->alpha = 0.96f;
        VectorScale(primary, 0.45f, core->color);
        VectorScale(primary, 2.85f, core->emissive);
        core->tile = R_FX_TILE_RIBBON_ENERGY;
        core->flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_BEAM | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
        for (int i = 0; i <= segs; i++) {
            float t = (float)i / (float)segs;
            vec3_t p;
            VectorMA(start, t * total_len, dir, p);
            fx_ribbon_push(core, p, NULL, 1.0f, 1.0f);
        }
    }

    /* 2. Surging ionized outer energy sheath + lingering vapour line */
    fx_ribbon_t *vapour = fx_alloc_ribbon(0, CL_FX_TRAIL_ROCKET, &cfg);
    if (vapour) {
        vapour->point_life = 1.25f * life_mult;
        vapour->half_width = 5.5f;
        vapour->width_end_scale = 2.1f;
        vapour->u_scale = 0.014f;
        vapour->alpha = 0.38f;
        VectorSet(vapour->color, 0.72f, 0.80f, 0.90f);
        VectorScale(primary, 0.35f, vapour->emissive);
        vapour->tile = R_FX_TILE_RIBBON_SMOKE;
        vapour->flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_RIBBON_SCROLL);
        fx_sample_baked_light(start, &cfg, vapour->baked);
        for (int i = 0; i <= segs; i++) {
            float t = (float)i / (float)segs;
            vec3_t p, v_up = { 0, 0, 14.0f };
            VectorMA(start, t * total_len, dir, p);
            fx_ribbon_push(vapour, p, v_up, 1.0f, 1.0f);
        }
    }

    /* 3. Outward-blooming unravelling spiral + ionized wisps */
    float step = max(total_len / (float)fx_scale_count(54, 18, &cfg), 10.0f);
    float angle = 0.0f;
    for (float d = 12.0f; d < total_len - 4.0f; d += step) {
        angle += 0.65f;
        float ca = cosf(angle), sa = sinf(angle);
        vec3_t rad_dir, p;
        for (int k = 0; k < 3; k++)
            rad_dir[k] = u_axis[k] * ca + v_axis[k] * sa;
        VectorMA(start, d, dir, p);
        VectorMA(p, 3.2f, rad_dir, p);

        fx_particle_desc_t sp;
        memset(&sp, 0, sizeof(sp));
        VectorCopy(p, sp.pos);
        VectorScale(rad_dir, fx_rand_range(10.0f, 24.0f), sp.vel);
        sp.vel[2] += fx_rand_range(4.0f, 12.0f);
        sp.drag = 2.2f;
        sp.life = fx_rand_range(0.75f, 1.25f) * life_mult;
        sp.size_start = 2.8f;
        sp.size_end = 5.4f;
        sp.alpha_start = 0.78f; sp.alpha_end = 0.0f;
        sp.inv_softness = 1.0f / 10.0f;
        VectorScale(primary, 0.5f, sp.color);
        VectorScale(primary, 2.15f, sp.emissive);
        sp.emissive_decay = 1.35f;
        sp.mode = R_FX_MODE_BILLBOARD;
        sp.tile_base = R_FX_TILE_GLOW;
        sp.tile_count = 1u;
        sp.flags = R_FX_FLAG_SOFT_DEPTH;
        sp.priority = FX_PRIO_TRAIL;
        fx_spawn_particle(&sp, &cfg);
    }

    /* 4. Screen-space cylindrical refractive air wake + shockwave rings */
    if (cfg.distortion_enabled) {
        fx_distort_ribbon_t *dr = fx_alloc_distort_ribbon(0, &cfg);
        if (dr) {
            dr->point_life = 0.72f * life_mult;
            dr->half_width = 11.0f;
            dr->width_end_scale = 2.0f;
            dr->strength = 1.15f;
            dr->u_scale = 0.022f;
            VectorCopy(primary, dr->sheen);
            dr->flags = (uint16_t)(R_FX_DISTORT_FLAG_SOFT_DEPTH |
                                   (cfg.distortion_chromatic ? R_FX_DISTORT_FLAG_CHROMATIC : 0u));
            for (int i = 0; i <= segs; i++) {
                float t = (float)i / (float)segs;
                vec3_t p, rise = { 0, 0, 12.0f };
                VectorMA(start, t * total_len, dir, p);
                fx_distort_ribbon_push(dr, p, rise, 1.0f, 1.0f);
            }
        }
        /* Expanding shockwave ripples along the trail + surface pressure wave at impact */
        int rings = min((int)(total_len / 220.0f) + 1, 4);
        for (int i = 1; i <= rings; i++) {
            float t = (float)i / (float)(rings + 1);
            vec3_t rp;
            VectorMA(start, t * total_len, dir, rp);
            fx_spawn_distort_ring(rp, dir, 4.0f, 26.0f, 0.36f * life_mult, 0.72f,
                                  primary, R_FX_DISTORT_MODE_RING_BILLBOARD,
                                  R_FX_DISTORT_FLAG_SOFT_DEPTH, &cfg);
        }
        vec3_t neg_dir;
        VectorNegate(dir, neg_dir);
        fx_spawn_distort_ring(end, neg_dir, 6.0f, 38.0f, 0.42f * life_mult, 0.95f,
                              primary, R_FX_DISTORT_MODE_SURFACE_RING,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_DOUBLE_RING, &cfg);
    }
}

/* ---- Continuous Entity Trails (Rocket, Grenade, Blaster, Hyperblaster, Ion Ripper, Gibs) ---- */

void CL_EnhancedFX_UpdateEntityTrail(int entity_num,
                                     const float start[3], const float end[3],
                                     cl_fx_trail_kind_t kind, int32_t color,
                                     float trailcount_ratio,
                                     const float team_color[3])
{
    if (!start || !end)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    vec3_t delta;
    VectorSubtract(end, start, delta);
    float dist = VectorLength(delta);
    if (dist < 0.25f)
        return;

    vec3_t tint = { 1.0f, 0.78f, 0.28f };
    if (team_color && (team_color[0] + team_color[1] + team_color[2]) > 0.01f) {
        VectorCopy(team_color, tint);
    } else if (kind == CL_FX_TRAIL_HYPERBLASTER || kind == CL_FX_TRAIL_BLASTER ||
               kind == CL_FX_TRAIL_FLAG || kind == CL_FX_TRAIL_TAG ||
               kind == CL_FX_TRAIL_MAGIC) {
        fx_unpack_palette_rgb(color, tint);
        if (tint[0] + tint[1] + tint[2] < 0.08f)
            VectorSet(tint, 1.0f, 0.78f, 0.28f);
    } else if (kind == CL_FX_TRAIL_IONRIPPER) {
        VectorSet(tint, 1.0f, 0.76f, 0.26f);
    } else if (kind == CL_FX_TRAIL_BFG) {
        VectorSet(tint, 0.32f, 1.0f, 0.38f);
    } else if (kind == CL_FX_TRAIL_PLASMA) {
        if (color != 0) fx_unpack_palette_rgb(color, tint);
        else VectorSet(tint, 1.0f, 0.56f, 0.18f); /* Phalanx warm solar-orange plasma */
    } else if (kind == CL_FX_TRAIL_TRACKER) {
        VectorSet(tint, 0.58f, 0.16f, 1.0f);
    } else if (kind == CL_FX_TRAIL_FIREBALL) {
        VectorSet(tint, 1.0f, 0.48f, 0.12f);
    }

    if ((kind == CL_FX_TRAIL_GIB || kind == CL_FX_TRAIL_GREENGIB) && !cfg.gore_enabled)
        return;

    fx_ribbon_t *r = fx_alloc_ribbon(entity_num, (int)kind, &cfg);
    if (r) {
        if (r->count == 0) {
            if (kind == CL_FX_TRAIL_ROCKET) {
                r->point_life = 0.22f; r->min_sample_dist = 8.0f;
                r->half_width = 2.6f; r->width_end_scale = 0.40f; r->u_scale = 0.022f;
                r->alpha = 0.46f;
                VectorSet(r->color, 0.52f, 0.46f, 0.40f);
                VectorSet(r->emissive, 1.55f, 0.68f, 0.14f);
                r->tile = R_FX_TILE_RIBBON_SMOKE;
                r->flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_RIBBON_SCROLL);
            } else if (kind == CL_FX_TRAIL_GRENADE) {
                r->point_life = 0.28f; r->min_sample_dist = 8.0f;
                r->half_width = 1.9f; r->width_end_scale = 0.45f; r->u_scale = 0.024f;
                r->alpha = 0.36f;
                VectorSet(r->color, 0.58f, 0.58f, 0.60f);
                VectorClear(r->emissive);
                r->tile = R_FX_TILE_RIBBON_SMOKE;
                r->flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_RIBBON_SCROLL);
            } else if (kind == CL_FX_TRAIL_HYPERBLASTER || kind == CL_FX_TRAIL_BLASTER) {
                /* Short smoothly tapered energy streak */
                r->point_life = (kind == CL_FX_TRAIL_HYPERBLASTER) ? 0.075f : 0.11f;
                r->min_sample_dist = 4.0f;
                r->half_width = (kind == CL_FX_TRAIL_HYPERBLASTER) ? 2.1f : 2.6f;
                r->width_end_scale = 0.08f; r->u_scale = 0.04f;
                r->alpha = 0.86f;
                VectorScale(tint, 0.4f, r->color);
                VectorScale(tint, 2.35f, r->emissive);
                r->tile = R_FX_TILE_RIBBON_ENERGY;
                r->flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_BEAM | R_FX_FLAG_SOFT_DEPTH);
            } else if (kind == CL_FX_TRAIL_IONRIPPER) {
                /* Layered white-gold plasma wake */
                r->point_life = 0.28f; r->min_sample_dist = 6.0f;
                r->half_width = 4.6f; r->width_end_scale = 0.22f; r->u_scale = 0.032f;
                r->alpha = 0.90f;
                VectorScale(tint, 0.4f, r->color);
                VectorScale(tint, 2.55f, r->emissive);
                r->tile = R_FX_TILE_RIBBON_ENERGY;
                r->flags = (uint16_t)(R_FX_FLAG_RIBBON_SCROLL | R_FX_FLAG_SOFT_DEPTH);
            } else if (kind == CL_FX_TRAIL_GIB || kind == CL_FX_TRAIL_GREENGIB) {
                bool green = (kind == CL_FX_TRAIL_GREENGIB);
                r->point_life = 0.34f; r->min_sample_dist = 4.5f;
                r->half_width = 3.0f; r->width_end_scale = 0.14f; r->u_scale = 0.028f;
                r->alpha = cfg.gore_enabled ? 0.88f : 0.0f;
                if (green) {
                    VectorSet(r->color, 0.86f, 0.82f, 0.05f);
                    VectorSet(r->emissive, 0.32f, 0.28f, 0.02f);
                } else {
                    VectorSet(r->color, 0.46f, 0.011f, 0.008f);
                }
                r->tile = (uint8_t)(R_FX_GORE_TILE_RIBBON_BASE + ((uint32_t)entity_num & 1u));
                r->flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
            } else {
                r->point_life = 0.32f; r->min_sample_dist = 7.0f;
                r->half_width = 3.4f; r->width_end_scale = 0.40f; r->u_scale = 0.028f;
                r->alpha = 0.78f;
                VectorScale(tint, 0.45f, r->color);
                VectorScale(tint, 2.0f, r->emissive);
                r->tile = R_FX_TILE_RIBBON_ENERGY;
                r->flags = (uint16_t)(R_FX_FLAG_RIBBON_SCROLL | R_FX_FLAG_SOFT_DEPTH);
            }
            fx_sample_baked_light(end, &cfg, r->baked);
            vec3_t init_drift = { 0, 0, (kind == CL_FX_TRAIL_GRENADE || kind == CL_FX_TRAIL_ROCKET) ? 14.0f : 0.0f };
            fx_ribbon_push(r, start, init_drift, 1.0f, 0.0f);
        }

        /* Check discontinuity / teleport / Ion Ripper wall ricochet */
        uint16_t last_idx = (uint16_t)((r->head + r->count - 1u) % FX_RIBBON_MAX_POINTS);
        vec3_t jump;
        VectorSubtract(end, r->pts[last_idx].pos, jump);
        float jump_len = VectorLength(jump);
        if (jump_len > 360.0f) {
            r->count = 0; r->head = 0; r->total_length = 0.0f;
            vec3_t init_drift = { 0, 0, (kind == CL_FX_TRAIL_GRENADE || kind == CL_FX_TRAIL_ROCKET) ? 14.0f : 0.0f };
            fx_ribbon_push(r, start, init_drift, 1.0f, 0.0f);
        }
        if (jump_len >= r->min_sample_dist) {
            vec3_t drift = { 0, 0, (kind == CL_FX_TRAIL_GRENADE || kind == CL_FX_TRAIL_ROCKET) ? 14.0f : 0.0f };
            fx_ribbon_push(r, end, drift, 1.0f, 1.0f);
        } else if (r->count >= 2) {
            /* Keep live tip pinned to projectile at high FPS so trail never detaches */
            fx_ribbon_pt_t *tip = &r->pts[last_idx];
            VectorCopy(end, tip->pos);
            tip->birth_time = g_fx.sim_time;
            r->last_update_time = g_fx.sim_time;
        }
    }

    /* Normalize secondary trail particle density by world distance traveled so
     * smoke/ember/skid density stays consistent from 30 FPS to 360+ FPS. */
    const float trail_step_fast = Q_clipf(dist * (1.0f / 11.0f), 0.04f, 1.4f);
    const float trail_step_slow = Q_clipf(dist * (1.0f / 6.0f),  0.04f, 1.4f);

    /* Volumetric rolling cauliflower smoke & flame puffs for rocket, grenade & fireball trails */
    if ((kind == CL_FX_TRAIL_ROCKET || kind == CL_FX_TRAIL_GRENADE || kind == CL_FX_TRAIL_FIREBALL) &&
        fx_rand01() < (kind == CL_FX_TRAIL_GRENADE ? (0.55f * trail_step_slow) : (0.85f * trail_step_fast)) * cfg.density_scale) {
        const bool is_fire = (kind == CL_FX_TRAIL_FIREBALL);
        fx_particle_desc_t sm;
        memset(&sm, 0, sizeof(sm));
        VectorCopy(end, sm.pos);
        sm.pos[0] += fx_rand_signed() * 2.5f;
        sm.pos[1] += fx_rand_signed() * 2.5f;
        sm.pos[2] += fx_rand_signed() * 2.5f;
        VectorSet(sm.vel, fx_rand_signed() * 14.0f, fx_rand_signed() * 14.0f, fx_rand_range(10.0f, 24.0f));
        sm.drag = 2.2f;
        sm.curl_amp = 18.0f;
        sm.life = (kind == CL_FX_TRAIL_GRENADE) ? fx_rand_range(0.45f, 0.80f) : fx_rand_range(0.55f, 0.95f);
        sm.size_start = is_fire ? 5.6f : ((kind == CL_FX_TRAIL_ROCKET) ? 4.2f : 3.2f);
        sm.size_end = is_fire ? 18.0f : ((kind == CL_FX_TRAIL_ROCKET) ? 16.5f : 12.0f);
        sm.roll = fx_rand01() * 6.283f;
        sm.roll_vel = fx_rand_signed() * 1.4f;
        sm.alpha_start = is_fire ? 0.72f : ((kind == CL_FX_TRAIL_ROCKET) ? 0.42f : 0.34f);
        sm.alpha_end = 0.0f;
        sm.fade_in_frac = 0.14f;
        sm.inv_softness = 1.0f / 14.0f;
        VectorSet(sm.color, is_fire ? 0.25f : 0.58f, is_fire ? 0.22f : 0.56f, is_fire ? 0.20f : 0.54f);
        if (is_fire) {
            VectorSet(sm.emissive, 1.85f, 0.75f, 0.14f);
            sm.emissive_decay = 1.8f;
            sm.tile_base = R_FX_TILE_FIRE_BASE;
            sm.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FIRE_RAMP | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
        } else {
            if (kind == CL_FX_TRAIL_ROCKET) {
                VectorSet(sm.emissive, 0.85f, 0.36f, 0.06f);
                sm.emissive_decay = 3.2f;
            }
            sm.tile_base = R_FX_TILE_SMOKE_BASE;
            sm.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
        }
        sm.mode = R_FX_MODE_BILLBOARD;
        sm.tile_count = 16u;
        sm.priority = FX_PRIO_TRAIL;
        fx_spawn_particle(&sm, &cfg);
    }

    /* Arcane / elemental sparkle motes along magic trails */
    if (kind == CL_FX_TRAIL_MAGIC && fx_rand01() < 0.65f * trail_step_slow * cfg.density_scale) {
        fx_particle_desc_t sp;
        memset(&sp, 0, sizeof(sp));
        VectorCopy(end, sp.pos);
        VectorSet(sp.vel, fx_rand_signed() * 22.0f, fx_rand_signed() * 22.0f, fx_rand_range(-10.0f, 24.0f));
        sp.drag = 2.0f;
        sp.life = fx_rand_range(0.32f, 0.68f);
        sp.size_start = fx_rand_range(2.2f, 4.4f); sp.size_end = 0.6f;
        sp.alpha_start = 0.88f; sp.alpha_end = 0.0f;
        sp.inv_softness = 1.0f / 8.0f;
        VectorScale(tint, 2.35f, sp.emissive);
        sp.mode = R_FX_MODE_BILLBOARD;
        sp.tile_base = R_FX_TILE_GLOW; sp.tile_count = 1u;
        sp.flags = R_FX_FLAG_SOFT_DEPTH;
        sp.priority = FX_PRIO_TRAIL;
        fx_spawn_particle(&sp, &cfg);
    }

    /* Rocket slowly falling gold embers */
    if (kind == CL_FX_TRAIL_ROCKET && fx_rand01() < 0.55f * trail_step_fast * cfg.density_scale) {
        fx_particle_desc_t em;
        memset(&em, 0, sizeof(em));
        VectorCopy(end, em.pos);
        VectorSet(em.vel, fx_rand_signed() * 24.0f, fx_rand_signed() * 24.0f, fx_rand_range(-12.0f, 16.0f));
        VectorSet(em.accel, 0, 0, -90.0f);
        em.drag = 1.6f;
        em.life = fx_rand_range(0.45f, 0.95f);
        em.size_start = 1.3f; em.size_end = 0.4f;
        em.alpha_start = 0.95f; em.alpha_end = 0.0f;
        em.inv_softness = 1.0f / 6.0f;
        VectorSet(em.emissive, 2.8f, 1.65f, 0.32f);
        em.mode = R_FX_MODE_BILLBOARD;
        em.tile_base = R_FX_TILE_GLOW; em.tile_count = 1u;
        em.flags = R_FX_FLAG_SOFT_DEPTH;
        em.priority = FX_PRIO_TRAIL;
        fx_spawn_particle(&em, &cfg);
    }

    /* Ion Ripper thermal distortion wake + swept sparks */
    if (kind == CL_FX_TRAIL_IONRIPPER && cfg.distortion_enabled) {
        fx_distort_ribbon_t *dr = fx_alloc_distort_ribbon(entity_num, &cfg);
        if (dr) {
            if (dr->count == 0) {
                dr->point_life = 0.24f; dr->half_width = 7.5f; dr->width_end_scale = 1.4f;
                dr->strength = 0.65f; dr->u_scale = 0.03f;
                VectorCopy(tint, dr->sheen);
                dr->flags = R_FX_DISTORT_FLAG_SOFT_DEPTH;
                fx_distort_ribbon_push(dr, start, NULL, 1.0f, 1.0f);
            }
            uint16_t dlast = (uint16_t)((dr->head + dr->count - 1u) % FX_RIBBON_MAX_POINTS);
            vec3_t djump;
            VectorSubtract(end, dr->pts[dlast].pos, djump);
            float dlen = VectorLength(djump);
            if (dlen > 360.0f) {
                dr->count = 0; dr->head = 0; dr->total_length = 0.0f;
                fx_distort_ribbon_push(dr, start, NULL, 1.0f, 1.0f);
                fx_distort_ribbon_push(dr, end, NULL, 1.0f, 1.0f);
            } else if (dlen >= 6.0f) {
                fx_distort_ribbon_push(dr, end, NULL, 1.0f, 1.0f);
            } else if (dr->count >= 2) {
                VectorCopy(end, dr->pts[dlast].pos);
                dr->pts[dlast].birth_time = g_fx.sim_time;
                dr->last_update_time = g_fx.sim_time;
            }
        }
    }

    /* Tumbling 3D gib centrifugal blood droplet shedding + floor/wall smear decals */
    if ((kind == CL_FX_TRAIL_GIB || kind == CL_FX_TRAIL_GREENGIB) && cfg.gore_enabled) {
        const bool green = (kind == CL_FX_TRAIL_GREENGIB);
        const uint32_t bf = green ? R_BLOOD_FLAG_GREEN : 0u;
        if (dist > 2.0f && fx_rand01() < 0.65f * trail_step_slow * cfg.density_scale) {
            fx_particle_desc_t bd;
            memset(&bd, 0, sizeof(bd));
            VectorCopy(end, bd.pos);
            vec3_t rv;
            fx_rand_unit_vec(rv);
            float inv_dt = 1.0f / max(g_fx.last_dt, 0.008f);
            float gib_spd = min(dist * inv_dt, 420.0f);
            vec3_t gib_dir;
            VectorScale(delta, 1.0f / max(dist, 1e-3f), gib_dir);
            VectorScale(gib_dir, gib_spd * fx_rand_range(0.32f, 0.68f), bd.vel);
            VectorMA(bd.vel, fx_rand_range(28.0f, 88.0f), rv, bd.vel);
            VectorSet(bd.accel, 0.0f, 0.0f, -800.0f);
            bd.drag = 0.38f;
            bd.life = fx_rand_range(0.26f, 0.58f);
            bd.size_start = fx_rand_range(2.2f, 3.8f);
            bd.size_end = 1.0f;
            bd.stretch_scale = 0.020f;
            bd.alpha_start = 0.92f;
            bd.alpha_end = 0.0f;
            bd.inv_softness = 1.0f / 6.0f;
            if (green) {
                VectorSet(bd.color, 0.90f, 0.86f, 0.05f);
                VectorSet(bd.emissive, 0.34f, 0.30f, 0.02f);
            } else {
                VectorSet(bd.color, 0.48f, 0.011f, 0.008f);
            }
            bd.mode = R_FX_MODE_VELOCITY_STRETCH;
            bd.tile_base = R_FX_GORE_TILE_JET;
            bd.tile_count = 1u;
            bd.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_WET_BLOOD);
            bd.priority = FX_PRIO_TRAIL;
            bd.phys_mode = (cfg.quality >= R_FX_QUALITY_MEDIUM) ? FX_PHYS_BLOOD : FX_PHYS_NONE;
            bd.blood_flags = (uint8_t)bf;
            fx_spawn_particle(&bd, &cfg);
        }
        if (cfg.quality >= R_FX_QUALITY_MEDIUM && fx_rand01() < 0.42f * trail_step_slow) {
            vec3_t down_end = { end[0], end[1], end[2] - 16.0f };
            cl_fx_trace_hit_t hit;
            if (fx_trace_ray(end, down_end, &hit)) {
                fx_emit_blood_decal(hit.endpos, hit.normal, delta, R_BLOOD_DECAL_SKID, bf,
                                    fx_rand_range(0.95f, 1.28f), &cfg);
            } else if (dist > 5.0f) {
                vec3_t ahead;
                VectorMA(end, 16.0f / dist, delta, ahead);
                if (fx_trace_ray(end, ahead, &hit) && fabsf(hit.normal[2]) < 0.55f) {
                    fx_emit_blood_decal(hit.endpos, hit.normal, delta, R_BLOOD_DECAL_STREAK, bf,
                                        fx_rand_range(0.85f, 1.15f), &cfg);
                }
            }
        }
    }
    (void)trailcount_ratio;
}

void CL_EnhancedFX_NoteGibEvent(int entity_num, const float origin[3], bool green)
{
    if (!origin)
        return;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (Com_GameIsPaintball2() || Com_GameIsAnachronox())
        return;
#endif
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !cfg.gore_enabled || !fx_ensure_pools())
        return;
    CL_Gore_NoteGibEvent(entity_num, origin, green, &cfg);
}

void CL_EnhancedFX_SpawnBubbleTrail(const float start[3], const float end[3], bool fast_bubble2)
{
    if (!start || !end) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools()) return;

    vec3_t delta, dir;
    VectorSubtract(end, start, delta);
    float len = VectorLength(delta);
    if (len < 2.0f) return;
    VectorScale(delta, 1.0f / len, dir);
    float step = fast_bubble2 ? 12.0f : 20.0f;
    for (float d = 0.0f; d < len; d += step) {
        fx_particle_desc_t b;
        memset(&b, 0, sizeof(b));
        VectorMA(start, d, dir, b.pos);
        b.pos[0] += fx_rand_signed() * 2.5f;
        b.pos[1] += fx_rand_signed() * 2.5f;
        VectorSet(b.vel, fx_rand_signed() * 10.0f, fx_rand_signed() * 10.0f, fx_rand_range(16.0f, 36.0f));
        b.life = fx_rand_range(0.55f, 1.25f);
        b.size_start = fx_rand_range(1.2f, 2.8f);
        b.size_end = b.size_start * 1.15f;
        b.alpha_start = 0.80f; b.alpha_end = 0.0f;
        b.inv_softness = 1.0f / 6.0f;
        VectorSet(b.color, 0.84f, 0.94f, 1.0f);
        b.mode = R_FX_MODE_BILLBOARD;
        b.tile_base = R_FX_TILE_BUBBLE; b.tile_count = 1u;
        b.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
        b.priority = FX_PRIO_AMBIENT;
        fx_spawn_particle(&b, &cfg);
    }
}

void CL_EnhancedFX_SpawnTeleporter(const float origin[3], cl_fx_teleport_kind_t kind)
{
    if (!origin) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools()) return;

    vec3_t col = { 0.42f, 0.82f, 1.0f };
    if (kind == CL_FX_TELEPORT_LOGIN) VectorSet(col, 0.30f, 1.0f, 0.45f);
    else if (kind == CL_FX_TELEPORT_LOGOUT) VectorSet(col, 1.0f, 0.35f, 0.25f);
    else if (kind == CL_FX_TELEPORT_RESPAWN || kind == CL_FX_TELEPORT_ITEM_RESPAWN) VectorSet(col, 1.0f, 0.85f, 0.30f);

    const bool is_boss = (kind == CL_FX_TELEPORT_BOSS);
    const bool is_pad = (kind == CL_FX_TELEPORT_PAD || kind == CL_FX_TELEPORT_PAD2);
    static const vec3_t k_boss_cols[4] = {
        { 0.35f, 0.88f, 1.0f }, { 1.0f, 0.78f, 0.25f },
        { 0.95f, 0.32f, 0.92f }, { 0.35f, 1.0f, 0.55f }
    };
    int n = fx_scale_count(is_boss ? 72 : (is_pad ? 8 : 24), 4, &cfg);
    for (int i = 0; i < n; i++) {
        fx_particle_desc_t d;
        memset(&d, 0, sizeof(d));
        float a = fx_rand01() * 6.283f;
        float r = is_boss ? fx_rand_range(8.0f, 56.0f) : fx_rand_range(4.0f, 22.0f);
        d.pos[0] = origin[0] + cosf(a) * r;
        d.pos[1] = origin[1] + sinf(a) * r;
        d.pos[2] = origin[2] + (is_boss ? fx_rand_range(-24.0f, 64.0f) : fx_rand_range(-16.0f, 24.0f));
        VectorSet(d.vel, cosf(a) * (is_boss ? 54.0f : 18.0f), sinf(a) * (is_boss ? 54.0f : 18.0f),
                  is_boss ? fx_rand_range(50.0f, 160.0f) : fx_rand_range(30.0f, 80.0f));
        d.drag = 1.5f;
        d.life = is_boss ? fx_rand_range(0.65f, 1.45f) : fx_rand_range(0.35f, 0.78f);
        d.size_start = is_boss ? fx_rand_range(4.2f, 9.5f) : fx_rand_range(2.2f, 5.2f);
        d.size_end = 0.8f;
        d.alpha_start = 0.90f; d.alpha_end = 0.0f;
        d.inv_softness = 1.0f / 10.0f;
        const vec3_t *pcol = is_boss ? &k_boss_cols[i & 3] : &col;
        VectorScale(*pcol, is_boss ? 2.65f : 2.2f, d.emissive);
        d.mode = R_FX_MODE_BILLBOARD;
        d.tile_base = R_FX_TILE_GLOW; d.tile_count = 1u;
        d.flags = R_FX_FLAG_SOFT_DEPTH;
        d.priority = FX_PRIO_IMPACT;
        fx_spawn_particle(&d, &cfg);
    }
    if (!is_pad) {
        vec3_t up = { 0, 0, 1 };
        fx_spawn_distort_ring(origin, up, is_boss ? 16.0f : 6.0f, is_boss ? 148.0f : 56.0f,
                              is_boss ? 0.85f : 0.40f, is_boss ? 1.25f : 0.82f,
                              col, R_FX_DISTORT_MODE_RING_BILLBOARD,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | (is_boss ? R_FX_DISTORT_FLAG_DOUBLE_RING : 0u), &cfg);
    }
}

/* ---- 13-Family 3D Weapon & Monster Muzzle Flashes + Hitscan Tracers ---- */

cl_fx_muzzle_style_t CL_EnhancedFX_MuzzleStyleForPlayerFlash(int weapon_mz)
{
    int w = weapon_mz & ~MZ_SILENCED;
    switch (w) {
    case MZ_BLASTER:
    case MZ_BLASTER2:
    case MZ_HYPERBLASTER:
    case MZ_BLUEHYPERBLASTER:
    case 40: /* KMQ2_MZ_BLUEBLASTER */
    case 41: /* KMQ2_MZ_GREENHYPERBLASTER */
    case 42: /* KMQ2_MZ_REDBLASTER */
    case 43: /* KMQ2_MZ_REDHYPERBLASTER */
        return CL_FX_MUZZLE_BLASTER;
    case MZ_MACHINEGUN:
    case MZ_CHAINGUN1:
    case MZ_CHAINGUN2:
    case MZ_CHAINGUN3:
        return (weapon_mz & MZ_SILENCED) ? CL_FX_MUZZLE_SILENCED : CL_FX_MUZZLE_BULLET;
    case MZ_SHOTGUN:
        return (weapon_mz & MZ_SILENCED) ? CL_FX_MUZZLE_SILENCED : CL_FX_MUZZLE_SHOTGUN;
    case MZ_SHOTGUN2:
        return (weapon_mz & MZ_SILENCED) ? CL_FX_MUZZLE_SILENCED : CL_FX_MUZZLE_SHOTGUN;
    case MZ_SSHOTGUN:
        return (weapon_mz & MZ_SILENCED) ? CL_FX_MUZZLE_SILENCED : CL_FX_MUZZLE_SUPER_SHOTGUN;
    case MZ_ROCKET:
        return CL_FX_MUZZLE_ROCKET;
    case MZ_GRENADE:
    case MZ_PROX:
        return CL_FX_MUZZLE_GRENADE;
    case MZ_RAILGUN:
        return CL_FX_MUZZLE_RAIL;
    case MZ_BFG:
    case MZ_BFG2:
        return CL_FX_MUZZLE_BFG;
    case MZ_HEATBEAM:
        return CL_FX_MUZZLE_HEATBEAM;
    case MZ_TRACKER:
        return CL_FX_MUZZLE_DISRUPTOR;
    case MZ_ETF_RIFLE:
        return CL_FX_MUZZLE_FLECHETTE;
    case MZ_IONRIPPER:
        return CL_FX_MUZZLE_RIPPER;
    case MZ_PHALANX:
    case MZ_PHALANX2:
        return CL_FX_MUZZLE_PHALANX;
    default:
        return CL_FX_MUZZLE_NONE;
    }
}

static fx_emitter_t *fx_alloc_emitter(fx_emitter_cat_t cat, int key, bool allow_reuse)
{
    if (!fx_ensure_pools())
        return NULL;
    const bool req_protected = (cat == FX_EMIT_CAT_MUZZLE || cat == FX_EMIT_CAT_ORB);
    fx_emitter_t *free_slot = NULL;
    fx_emitter_t *oldest_same_or_unprot = NULL;
    fx_emitter_t *oldest_any = &g_fx.emitters[0];
    for (uint32_t i = 0; i < FX_MAX_EMITTERS; i++) {
        fx_emitter_t *e = &g_fx.emitters[i];
        if (allow_reuse && e->active && e->cat == cat && e->key == key)
            return e;
        if (!e->active && !free_slot) {
            free_slot = e;
            if (!allow_reuse)
                break;
        }
        if (e->last_touch_time < oldest_any->last_touch_time)
            oldest_any = e;
        const bool e_protected = (e->cat == FX_EMIT_CAT_MUZZLE || e->cat == FX_EMIT_CAT_ORB);
        if (req_protected ? (e->cat == cat || !e_protected) : !e_protected) {
            if (!oldest_same_or_unprot || e->last_touch_time < oldest_same_or_unprot->last_touch_time)
                oldest_same_or_unprot = e;
        }
    }
    fx_emitter_t *dst = free_slot ? free_slot : (oldest_same_or_unprot ? oldest_same_or_unprot : oldest_any);
    uint32_t eidx = (uint32_t)(dst - g_fx.emitters);
    if (eidx + 1u > g_fx.active_emitter_hwm)
        g_fx.active_emitter_hwm = eidx + 1u;
    if (dst->active && dst->cat == FX_EMIT_CAT_MUZZLE && g_fx.active_muzzle_count > 0)
        g_fx.active_muzzle_count--;
    memset(dst, 0, sizeof(*dst));
    dst->active = true;
    dst->cat = cat;
    dst->key = key;
    dst->birth_time = g_fx.sim_time;
    dst->last_touch_time = g_fx.sim_time;
    dst->seed = fx_rng_u32();
    if (cat == FX_EMIT_CAT_MUZZLE)
        g_fx.active_muzzle_count++;
    return dst;
}

static void fx_muzzle_default_color(cl_fx_muzzle_style_t style, vec3_t out)
{
    switch (style) {
    case CL_FX_MUZZLE_RAIL:           VectorSet(out, 0.35f, 0.72f, 1.0f); break;
    case CL_FX_MUZZLE_BFG:            VectorSet(out, 0.32f, 1.0f,  0.38f); break;
    case CL_FX_MUZZLE_DISRUPTOR:      VectorSet(out, 0.65f, 0.22f, 1.0f); break;
    case CL_FX_MUZZLE_HEATBEAM:       VectorSet(out, 1.0f,  0.86f, 0.36f); break;
    case CL_FX_MUZZLE_RIPPER:         VectorSet(out, 1.0f,  0.74f, 0.22f); break;
    case CL_FX_MUZZLE_PHALANX:        VectorSet(out, 1.0f,  0.48f, 0.16f); break;
    case CL_FX_MUZZLE_BLASTER:        VectorSet(out, 1.0f,  0.80f, 0.22f); break;
    case CL_FX_MUZZLE_CO2_PUFF:       VectorSet(out, 0.88f, 0.94f, 1.0f); break;
    case CL_FX_MUZZLE_SILENCED:       VectorSet(out, 0.72f, 0.56f, 0.34f); break;
    case CL_FX_MUZZLE_FLAME:          VectorSet(out, 1.0f,  0.54f, 0.14f); break;
    case CL_FX_MUZZLE_MAGIC:          VectorSet(out, 0.48f, 0.82f, 1.0f); break;
    case CL_FX_MUZZLE_NAILGUN:        VectorSet(out, 1.0f,  0.78f, 0.30f); break;
    case CL_FX_MUZZLE_LAVA_NAIL:      VectorSet(out, 1.0f,  0.38f, 0.08f); break;
    case CL_FX_MUZZLE_LIGHTNING:      VectorSet(out, 0.50f, 0.88f, 1.0f); break;
    case CL_FX_MUZZLE_PLASMA:         VectorSet(out, 0.36f, 0.78f, 1.0f); break;
    case CL_FX_MUZZLE_LASER:          VectorSet(out, 1.0f,  0.32f, 0.14f); break;
    case CL_FX_MUZZLE_TRIPLE_SHOTGUN: VectorSet(out, 1.0f,  0.72f, 0.24f); break;
    default:                          VectorSet(out, 1.0f,  0.72f, 0.28f); break;
    }
}

void CL_EnhancedFX_SpawnMuzzleFlash(int entity_num, int owner_view,
                                    const float origin[3], const float forward[3],
                                    cl_fx_muzzle_style_t style,
                                    const float tint[3], float scale, int flags)
{
    if (!origin || !forward || style == CL_FX_MUZZLE_NONE)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    fx_emitter_t *e = fx_alloc_emitter(FX_EMIT_CAT_MUZZLE, entity_num, true);
    if (!e)
        return;
    e->owner_view = owner_view;
    e->kind = (int)style;
    e->flags = flags;
    e->scale = Q_clipf(scale > 0.0f ? scale : 1.0f, 0.25f, 3.0f);
    e->birth_time = g_fx.sim_time;
    e->last_touch_time = g_fx.sim_time;
    if (style == CL_FX_MUZZLE_BFG || style == CL_FX_MUZZLE_RAIL ||
        style == CL_FX_MUZZLE_PLASMA || style == CL_FX_MUZZLE_LIGHTNING) {
        e->life = 0.115f;
    } else if (style == CL_FX_MUZZLE_ROCKET || style == CL_FX_MUZZLE_SUPER_SHOTGUN ||
               style == CL_FX_MUZZLE_TRIPLE_SHOTGUN || style == CL_FX_MUZZLE_MAGIC) {
        e->life = 0.095f;
    } else if (style == CL_FX_MUZZLE_NAILGUN || style == CL_FX_MUZZLE_LAVA_NAIL ||
               style == CL_FX_MUZZLE_LASER) {
        e->life = 0.068f;
    } else {
        e->life = 0.080f;
    }
    e->seed = fx_rng_u32();
    e->has_view_lock = false;
    e->has_entity_offset = false;
    VectorCopy(origin, e->origin);
    VectorCopy(forward, e->end_pos);
    if (VectorNormalize(e->end_pos) < 1e-4f)
        VectorSet(e->end_pos, 1, 0, 0);
    vec3_t u_tmp;
    fx_make_ortho(e->end_pos, e->right, u_tmp);
    /* Sanitize negative dlight colors (e.g. Q2 MZ_TRACKER uses {-1,-1,-1}) */
    if (tint && (tint[0] > 0.01f || tint[1] > 0.01f || tint[2] > 0.01f)) {
        e->color[0] = max(tint[0], 0.0f);
        e->color[1] = max(tint[1], 0.0f);
        e->color[2] = max(tint[2], 0.0f);
    } else {
        fx_muzzle_default_color(style, e->color);
    }

    /* Non-lethal CO2 compressed gas puff for Paintball 2 markers (zero fire!) */
    if (style == CL_FX_MUZZLE_CO2_PUFF) {
        int pn = fx_scale_count(3, 1, &cfg);
        for (int i = 0; i < pn; i++) {
            fx_particle_desc_t sm;
            memset(&sm, 0, sizeof(sm));
            VectorMA(origin, (4.0f + 2.0f * (float)i) * e->scale, e->end_pos, sm.pos);
            VectorScale(e->end_pos, fx_rand_range(55.0f, 110.0f), sm.vel);
            sm.vel[0] += fx_rand_signed() * 14.0f;
            sm.vel[1] += fx_rand_signed() * 14.0f;
            sm.vel[2] += fx_rand_range(4.0f, 16.0f);
            sm.drag = 4.2f;
            sm.life = fx_rand_range(0.18f, 0.34f);
            sm.size_start = 2.4f * e->scale;
            sm.size_end = 9.5f * e->scale;
            sm.alpha_start = 0.42f; sm.alpha_end = 0.0f;
            sm.fade_in_frac = 0.10f;
            sm.inv_softness = 1.0f / 10.0f;
            VectorSet(sm.color, 0.90f, 0.95f, 1.0f);
            sm.mode = R_FX_MODE_BILLBOARD;
            sm.tile_base = R_FX_TILE_STEAM; sm.tile_count = 1u;
            sm.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE);
            sm.priority = FX_PRIO_MUZZLE;
            fx_spawn_particle(&sm, &cfg);
        }
        return;
    }

    const bool is_energy_style = (style == CL_FX_MUZZLE_BLASTER || style == CL_FX_MUZZLE_RAIL ||
                                  style == CL_FX_MUZZLE_BFG || style == CL_FX_MUZZLE_HEATBEAM ||
                                  style == CL_FX_MUZZLE_DISRUPTOR || style == CL_FX_MUZZLE_RIPPER ||
                                  style == CL_FX_MUZZLE_PHALANX || style == CL_FX_MUZZLE_LIGHTNING ||
                                  style == CL_FX_MUZZLE_PLASMA || style == CL_FX_MUZZLE_LASER ||
                                  style == CL_FX_MUZZLE_MAGIC);
    const bool is_heavy_ballistic = (style == CL_FX_MUZZLE_SUPER_SHOTGUN ||
                                     style == CL_FX_MUZZLE_TRIPLE_SHOTGUN ||
                                     style == CL_FX_MUZZLE_ROCKET ||
                                     style == CL_FX_MUZZLE_GRENADE);

    /* Gun barrel smoke wisp released once for ballistic / propellant / molten weapons */
    if (!is_energy_style || style == CL_FX_MUZZLE_RAIL) {
        const int smoke_n = (is_heavy_ballistic && cfg.quality >= R_FX_QUALITY_MEDIUM) ? 2 : 1;
        for (int si = 0; si < smoke_n; si++) {
            fx_particle_desc_t sm;
            memset(&sm, 0, sizeof(sm));
            VectorMA(origin, (6.0f + 3.5f * (float)si) * e->scale, e->end_pos, sm.pos);
            if (smoke_n > 1) {
                VectorMA(sm.pos, (si == 0 ? -1.8f : 1.8f) * e->scale, e->right, sm.pos);
            }
            VectorScale(e->end_pos, fx_rand_range(28.0f, 62.0f), sm.vel);
            sm.vel[0] += fx_rand_signed() * 12.0f;
            sm.vel[1] += fx_rand_signed() * 12.0f;
            sm.vel[2] += fx_rand_range(12.0f, 26.0f);
            sm.drag = 3.2f;
            sm.life = fx_rand_range(0.32f, 0.60f);
            sm.size_start = (style == CL_FX_MUZZLE_SILENCED ? 1.8f : (is_heavy_ballistic ? 3.8f : 2.8f)) * e->scale;
            sm.size_end = (style == CL_FX_MUZZLE_SILENCED ? 6.5f : (is_heavy_ballistic ? 14.5f : 10.5f)) * e->scale;
            sm.roll = fx_rand01() * 6.283f;
            sm.roll_vel = fx_rand_signed() * 1.6f;
            sm.alpha_start = (style == CL_FX_MUZZLE_SILENCED) ? 0.20f :
                             (style == CL_FX_MUZZLE_RAIL ? 0.22f : (is_heavy_ballistic ? 0.38f : 0.30f));
            sm.alpha_end = 0.0f;
            sm.fade_in_frac = 0.12f;
            sm.inv_softness = 1.0f / 10.0f;
            if (style == CL_FX_MUZZLE_RAIL) {
                VectorCopy(e->color, sm.color);
                VectorScale(e->color, 0.45f, sm.emissive);
                sm.emissive_decay = 2.4f;
            } else if (style == CL_FX_MUZZLE_LAVA_NAIL || style == CL_FX_MUZZLE_ROCKET || style == CL_FX_MUZZLE_FLAME) {
                VectorSet(sm.color, 0.62f, 0.54f, 0.48f);
                VectorScale(e->color, 0.35f, sm.emissive);
                sm.emissive_decay = 3.2f;
            } else {
                VectorSet(sm.color, 0.72f, 0.72f, 0.75f);
            }
            sm.mode = R_FX_MODE_BILLBOARD;
            sm.tile_base = R_FX_TILE_SMOKE_BASE; sm.tile_count = 16u;
            sm.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
            sm.priority = FX_PRIO_MUZZLE;
            fx_spawn_particle(&sm, &cfg);
        }
    }

    /* Weapon-matched fleeting muzzle sparks, molten embers, or arcane motes */
    if (style != CL_FX_MUZZLE_SILENCED) {
        int base_sparks = 0;
        if (style == CL_FX_MUZZLE_SUPER_SHOTGUN || style == CL_FX_MUZZLE_TRIPLE_SHOTGUN ||
            style == CL_FX_MUZZLE_ROCKET) {
            base_sparks = 6;
        } else if (style == CL_FX_MUZZLE_SHOTGUN || style == CL_FX_MUZZLE_LAVA_NAIL ||
                   style == CL_FX_MUZZLE_LIGHTNING || style == CL_FX_MUZZLE_PLASMA ||
                   style == CL_FX_MUZZLE_MAGIC || style == CL_FX_MUZZLE_FLAME) {
            base_sparks = 4;
        } else if (style == CL_FX_MUZZLE_NAILGUN || style == CL_FX_MUZZLE_LASER ||
                   style == CL_FX_MUZZLE_GRENADE || style == CL_FX_MUZZLE_BULLET ||
                   style == CL_FX_MUZZLE_FLECHETTE) {
            base_sparks = 3;
        }
        int spk_n = (base_sparks > 0) ? fx_scale_count(base_sparks, 1, &cfg) : 0;
        for (int i = 0; i < spk_n; i++) {
            fx_particle_desc_t sp;
            memset(&sp, 0, sizeof(sp));
            VectorMA(origin, fx_rand_range(3.0f, 8.0f) * e->scale, e->end_pos, sp.pos);
            float spread = (style == CL_FX_MUZZLE_SUPER_SHOTGUN || style == CL_FX_MUZZLE_TRIPLE_SHOTGUN ||
                            style == CL_FX_MUZZLE_MAGIC) ? 0.55f : 0.34f;
            vec3_t dir;
            VectorCopy(e->end_pos, dir);
            VectorMA(dir, fx_rand_signed() * spread, e->right, dir);
            VectorMA(dir, fx_rand_signed() * spread, u_tmp, dir);
            VectorNormalize(dir);

            if (style == CL_FX_MUZZLE_MAGIC) {
                VectorScale(dir, fx_rand_range(38.0f, 95.0f), sp.vel);
                sp.vel[2] += fx_rand_range(6.0f, 22.0f);
                sp.drag = 3.0f;
                sp.life = fx_rand_range(0.18f, 0.36f);
                sp.size_start = fx_rand_range(1.8f, 3.4f) * e->scale;
                sp.size_end = 0.4f;
                sp.alpha_start = 0.90f; sp.alpha_end = 0.0f;
                sp.inv_softness = 1.0f / 6.0f;
                VectorScale(e->color, 2.35f, sp.emissive);
                sp.emissive_decay = 1.6f;
                sp.mode = R_FX_MODE_BILLBOARD;
                sp.tile_base = R_FX_TILE_GLOW; sp.tile_count = 1u;
                sp.flags = (uint16_t)(R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
            } else {
                const bool is_molten = (style == CL_FX_MUZZLE_LAVA_NAIL || style == CL_FX_MUZZLE_ROCKET ||
                                        style == CL_FX_MUZZLE_FLAME);
                float spd = is_energy_style ? fx_rand_range(130.0f, 260.0f)
                                            : fx_rand_range(110.0f, 240.0f);
                VectorScale(dir, spd, sp.vel);
                VectorSet(sp.accel, 0.0f, 0.0f, is_energy_style ? -90.0f : (is_molten ? -360.0f : -280.0f));
                sp.drag = is_energy_style ? 3.5f : 2.2f;
                sp.life = is_molten ? fx_rand_range(0.16f, 0.34f) : fx_rand_range(0.08f, 0.19f);
                sp.size_start = fx_rand_range(0.75f, 1.45f) * e->scale;
                sp.size_end = 0.22f;
                sp.stretch_scale = is_energy_style ? 0.030f : 0.024f;
                sp.alpha_start = 0.92f; sp.alpha_end = 0.0f;
                sp.inv_softness = 1.0f / 6.0f;
                VectorScale(e->color, is_energy_style ? 2.65f : 2.45f, sp.emissive);
                sp.emissive_decay = 1.5f;
                sp.mode = R_FX_MODE_VELOCITY_STRETCH;
                sp.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
            }
            sp.priority = FX_PRIO_MUZZLE;
            fx_spawn_particle(&sp, &cfg);
        }
    }

    /* Subtle muzzle-blast air refraction pulse at High/Ultra on heavy or high-energy blasts */
    if (cfg.distortion_enabled &&
        (style == CL_FX_MUZZLE_SUPER_SHOTGUN || style == CL_FX_MUZZLE_TRIPLE_SHOTGUN ||
         style == CL_FX_MUZZLE_ROCKET || style == CL_FX_MUZZLE_BFG ||
         style == CL_FX_MUZZLE_RAIL || style == CL_FX_MUZZLE_PLASMA ||
         style == CL_FX_MUZZLE_LIGHTNING || (style == CL_FX_MUZZLE_MAGIC && e->scale >= 1.15f))) {
        vec3_t rp;
        VectorMA(origin, 10.0f * e->scale, e->end_pos, rp);
        fx_spawn_distort_ring(rp, e->end_pos, 3.0f * e->scale, 16.0f * e->scale,
                              0.14f, 0.42f, e->color,
                              R_FX_DISTORT_MODE_RING_BILLBOARD,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_NO_NEAR_FADE, &cfg);
    }
}

void CL_EnhancedFX_SpawnEntityMuzzleFlash(int entity_num,
                                          const float origin[3], const float forward[3],
                                          const float local_offset[3],
                                          cl_fx_muzzle_style_t style,
                                          const float tint[3], float scale)
{
    if (!origin || !forward || style == CL_FX_MUZZLE_NONE)
        return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools())
        return;

    /* Allow simultaneous multi-barrel monster flashes without overwriting */
    fx_emitter_t *e = fx_alloc_emitter(FX_EMIT_CAT_MUZZLE, entity_num, false);
    if (!e)
        return;
    e->owner_view = -1;
    e->kind = (int)style;
    e->flags = CL_FX_MUZZLE_THIRD_PERSON;
    e->scale = Q_clipf(scale > 0.0f ? scale : 1.0f, 0.30f, 3.0f);
    e->birth_time = g_fx.sim_time;
    e->last_touch_time = g_fx.sim_time;
    e->life = 0.085f;
    VectorCopy(origin, e->origin);
    VectorCopy(forward, e->end_pos);
    if (VectorNormalize(e->end_pos) < 1e-4f)
        VectorSet(e->end_pos, 1, 0, 0);
    if (local_offset) {
        VectorCopy(local_offset, e->local_offset);
        e->has_entity_offset = true;
    }
    vec3_t u_tmp;
    fx_make_ortho(e->end_pos, e->right, u_tmp);
    if (tint && tint[0] >= 0.0f && tint[1] >= 0.0f && tint[2] >= 0.0f &&
        (tint[0] + tint[1] + tint[2]) > 0.01f) {
        VectorCopy(tint, e->color);
    } else {
        fx_muzzle_default_color(style, e->color);
    }
}

bool CL_EnhancedFX_TrackEntityMuzzleFlashes(int entity_num,
                                            const float entity_origin[3],
                                            const float entity_angles[3],
                                            float entity_scale,
                                            float out_last_muzzle[3])
{
    if (!g_fx.emitters || g_fx.active_muzzle_count == 0 || !entity_origin || !entity_angles)
        return false;
    float sc = entity_scale > 0.0f ? entity_scale : 1.0f;
    vec3_t f = { 0 }, r = { 0 }, u = { 0 };
    bool have_basis = false;
    bool updated = false;
    for (uint32_t i = 0; i < FX_MAX_EMITTERS; i++) {
        fx_emitter_t *e = &g_fx.emitters[i];
        if (!e->active || e->cat != FX_EMIT_CAT_MUZZLE || e->key != entity_num || !e->has_entity_offset)
            continue;
        if (!have_basis) {
            AngleVectors(entity_angles, f, r, u);
            have_basis = true;
        }
        for (int k = 0; k < 3; k++) {
            e->origin[k] = entity_origin[k] +
                           f[k] * e->local_offset[0] * sc +
                           r[k] * e->local_offset[1] * sc +
                           u[k] * e->local_offset[2] * sc;
        }
        VectorCopy(f, e->end_pos);
        VectorCopy(r, e->right);
        if (out_last_muzzle) VectorCopy(e->origin, out_last_muzzle);
        updated = true;
    }
    return updated;
}

void CL_EnhancedFX_TrackViewMuzzleFlash(int entity_num,
                                        const float view_origin[3],
                                        const float forward[3],
                                        const float right[3],
                                        const float world_origin[3])
{
    if (!g_fx.emitters || g_fx.active_muzzle_count == 0 || !view_origin || !forward)
        return;
    for (uint32_t i = 0; i < FX_MAX_EMITTERS; i++) {
        fx_emitter_t *e = &g_fx.emitters[i];
        if (!e->active || e->cat != FX_EMIT_CAT_MUZZLE || e->key != entity_num)
            continue;
        if (!(e->flags & CL_FX_MUZZLE_FIRST_PERSON))
            continue;
        VectorCopy(view_origin, e->view_origin);
        if (world_origin) VectorCopy(world_origin, e->origin);
        VectorCopy(forward, e->end_pos);
        if (right) VectorCopy(right, e->right);
        e->has_view_lock = true;
    }
}

void CL_EnhancedFX_UpdateBeamMuzzle(int key, const float start[3],
                                    const float end[3], int32_t palette_color,
                                    float scale, bool heatbeam, int flags)
{
    if (!start || !end) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled) return;
    fx_emitter_t *e = fx_alloc_emitter(FX_EMIT_CAT_BEAM_MUZZLE, key, true);
    if (!e) return;
    VectorCopy(start, e->origin);
    VectorSubtract(end, start, e->end_pos);
    if (VectorNormalize(e->end_pos) < 1e-4f) VectorSet(e->end_pos, 1, 0, 0);
    fx_unpack_palette_rgb(palette_color, e->color);
    e->scale = Q_clipf(scale > 0.0f ? scale : 1.0f, 0.3f, 2.5f);
    e->kind = heatbeam ? 1 : 0;
    e->flags = flags;
    e->owner_view = (flags & CL_FX_MUZZLE_FIRST_PERSON) ? 0 : -1;
    e->life = 0.08f;
    e->last_touch_time = g_fx.sim_time;
}

void CL_EnhancedFX_NoteBulletShot(const float origin[3], const float forward[3],
                                  int bullets, int flags)
{
    if (!origin || !forward) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || cfg.quality < R_FX_QUALITY_MEDIUM) return;
    if (g_fx.shot_count >= FX_MAX_PENDING_SHOTS) return;
    fx_pending_shot_t *s = &g_fx.shots[g_fx.shot_count++];
    VectorCopy(origin, s->origin);
    VectorCopy(forward, s->forward);
    if (VectorNormalize(s->forward) < 1e-4f) VectorSet(s->forward, 1, 0, 0);
    s->time = g_fx.sim_time;
    s->bullets_left = max(bullets, 1);
    s->flags = flags;
}

static void fx_resolve_tracers(const r_effects_config_t *cfg)
{
    if (g_fx.shot_count == 0 && g_fx.impact_count == 0)
        return;
    uint32_t kept_imp = 0;
    for (uint32_t ii = 0; ii < g_fx.impact_count; ii++) {
        const fx_pending_impact_t *imp = &g_fx.impacts[ii];
        if ((g_fx.sim_time - imp->time) > 0.08f)
            continue;
        int best_si = -1;
        float best_dot = 0.88f;
        for (uint32_t si = 0; si < g_fx.shot_count; si++) {
            fx_pending_shot_t *sh = &g_fx.shots[si];
            if (sh->bullets_left <= 0 || fabsf(imp->time - sh->time) > 0.06f)
                continue;
            vec3_t to_imp;
            VectorSubtract(imp->pos, sh->origin, to_imp);
            float dist = VectorLength(to_imp);
            if (dist < 48.0f || dist > 4096.0f)
                continue;
            float dp;
            if (sh->flags & CL_FX_SHOT_YAW_ONLY) {
                float d2 = sqrtf(to_imp[0] * to_imp[0] + to_imp[1] * to_imp[1]);
                float f2 = sqrtf(sh->forward[0] * sh->forward[0] + sh->forward[1] * sh->forward[1]);
                if (d2 < 1e-3f || f2 < 1e-3f)
                    continue;
                dp = (to_imp[0] * sh->forward[0] + to_imp[1] * sh->forward[1]) / (d2 * f2);
            } else {
                dp = DotProduct(to_imp, sh->forward) / dist;
            }
            if (dp > best_dot) {
                best_dot = dp;
                best_si = (int)si;
            }
        }
        if (best_si >= 0) {
            fx_pending_shot_t *sh = &g_fx.shots[best_si];
            sh->bullets_left--;
            fx_ribbon_t *tr = fx_alloc_ribbon(0, CL_FX_TRAIL_BLASTER, cfg);
            if (tr) {
                vec3_t start_p;
                LerpVector(sh->origin, imp->pos, 0.12f, start_p);
                tr->point_life = 0.065f;
                tr->half_width = 0.55f;
                tr->width_end_scale = 0.45f;
                tr->u_scale = 0.01f;
                tr->alpha = 0.48f;
                VectorSet(tr->color, 1.0f, 0.85f, 0.55f);
                VectorSet(tr->emissive, 2.2f, 1.65f, 0.82f);
                tr->flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_BEAM | R_FX_FLAG_SOFT_DEPTH);
                fx_ribbon_push(tr, start_p, NULL, 1.0f, 0.25f);
                fx_ribbon_push(tr, imp->pos, NULL, 1.0f, 1.0f);
            }
        } else {
            g_fx.impacts[kept_imp++] = *imp;
        }
    }
    g_fx.impact_count = kept_imp;

    uint32_t kept_sh = 0;
    for (uint32_t si = 0; si < g_fx.shot_count; si++) {
        if (g_fx.shots[si].bullets_left > 0 && (g_fx.sim_time - g_fx.shots[si].time) <= 0.08f)
            g_fx.shots[kept_sh++] = g_fx.shots[si];
    }
    g_fx.shot_count = kept_sh;
}

void CL_EnhancedFX_UpdateEntityEmitter(int entity_num, const float origin[3],
                                       cl_fx_emitter_kind_t kind, const float color[3])
{
    if (!origin) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled) return;
    fx_emitter_t *e = fx_alloc_emitter(FX_EMIT_CAT_ORB, entity_num * 8 + (int)kind, true);
    if (!e) return;
    VectorCopy(origin, e->origin);
    e->kind = (int)kind;
    e->life = 0.12f;
    e->last_touch_time = g_fx.sim_time;
    if (color) {
        VectorCopy(color, e->color);
    } else if (kind == CL_FX_EMITTER_BFG_ORB) {
        VectorSet(e->color, 0.30f, 1.0f, 0.36f);
    } else if (kind == CL_FX_EMITTER_PHALANX_ORB) {
        VectorSet(e->color, 1.0f, 0.52f, 0.18f);
    } else if (kind == CL_FX_EMITTER_TRAP_VORTEX) {
        VectorSet(e->color, 0.45f, 0.86f, 1.0f);
    } else if (kind == CL_FX_EMITTER_IONRIPPER_GLOW) {
        VectorSet(e->color, 1.0f, 0.78f, 0.26f);
    } else {
        VectorSet(e->color, 1.0f, 0.72f, 0.24f);
    }
}

void CL_EnhancedFX_UpdateLightningBeam(int key, const float start[3], const float end[3])
{
    static const vec3_t k_tesla = { 0.45f, 0.85f, 1.0f };
    CL_EnhancedFX_UpdateColoredLightningBeam(key, start, end, k_tesla);
}

void CL_EnhancedFX_UpdateColoredLightningBeam(int key, const float start[3],
                                              const float end[3], const float rgb[3])
{
    if (!start || !end) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled) return;
    fx_emitter_t *e = fx_alloc_emitter(FX_EMIT_CAT_LIGHTNING, key, true);
    if (!e) return;
    VectorCopy(start, e->origin);
    VectorCopy(end, e->end_pos);
    if (rgb) VectorCopy(rgb, e->color); else VectorSet(e->color, 0.45f, 0.85f, 1.0f);
    e->life = 0.08f;
    e->last_touch_time = g_fx.sim_time;
}

void CL_EnhancedFX_UpdateEnergyBeam(int key, const float start[3],
                                    const float end[3], const float rgb[3],
                                    float half_width, bool distortion)
{
    if (!start || !end) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled) return;
    fx_emitter_t *e = fx_alloc_emitter(FX_EMIT_CAT_ENERGY_BEAM, key, true);
    if (!e) return;
    VectorCopy(start, e->origin);
    VectorCopy(end, e->end_pos);
    if (rgb) VectorCopy(rgb, e->color); else VectorSet(e->color, 1.0f, 0.82f, 0.32f);
    e->scale = Q_clipf(half_width > 0.0f ? half_width : 3.2f, 0.5f, 24.0f);
    e->flags = distortion ? 1 : 0;
    e->life = 0.08f;
    e->last_touch_time = g_fx.sim_time;
}

void CL_EnhancedFX_SpawnSpecial(const float origin[3], const float aux_vec[3],
                                cl_fx_special_kind_t kind, int32_t color,
                                int count, float magnitude, float param_f)
{
    if (!origin) return;
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !fx_ensure_pools()) return;

    vec3_t col = { 1.0f, 0.78f, 0.30f };
    if (color != 0) {
        fx_unpack_palette_rgb(color, col);
        if (col[0] + col[1] + col[2] < 0.06f)
            VectorSet(col, 0.82f, 0.85f, 0.88f);
    }

    if (kind == CL_FX_SPECIAL_NUKEBLAST) {
        CL_EnhancedFX_SpawnExplosion(origin, CL_FX_EXPLO_NUKE, magnitude > 0.1f ? magnitude : 1.0f, NULL);
        return;
    }
    if (kind == CL_FX_SPECIAL_WIDOW_SPLASH) {
        CL_EnhancedFX_SpawnExplosion(origin, CL_FX_EXPLO_WIDOW, magnitude > 0.1f ? magnitude : 1.15f, NULL);
        return;
    }
    if (kind == CL_FX_SPECIAL_LAVASPLASH) {
        vec3_t up = { 0, 0, 1 };
        CL_EnhancedFX_SpawnLiquidSplash(origin, up, NULL, 3, false, magnitude > 0.1f ? magnitude : 1.6f, false, false);
        return;
    }
    if (kind == CL_FX_SPECIAL_STEAM || kind == CL_FX_SPECIAL_CHAINFIST_SMOKE || kind == CL_FX_SPECIAL_BARREL_VENT) {
        int n = fx_scale_count(max(count / 4, 4), 2, &cfg);
        vec3_t dir = { 0, 0, 1 };
        if (aux_vec) { VectorCopy(aux_vec, dir); if (VectorNormalize(dir) < 1e-4f) VectorSet(dir, 0, 0, 1); }
        float mag = magnitude > 1.0f ? magnitude : 60.0f;
        const bool is_hot = (color == 0xE0 || color == 0xE8 || kind == CL_FX_SPECIAL_BARREL_VENT);
        vec3_t scol = { 0.82f, 0.85f, 0.88f };
        if (color != 0) VectorCopy(col, scol);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorCopy(origin, d.pos);
            VectorScale(dir, mag * fx_rand_range(0.7f, 1.25f), d.vel);
            d.vel[0] += fx_rand_signed() * 18.0f;
            d.vel[1] += fx_rand_signed() * 18.0f;
            d.drag = 2.0f;
            d.life = fx_rand_range(0.45f, 0.95f);
            d.size_start = 4.0f; d.size_end = 16.0f;
            d.alpha_start = 0.52f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 12.0f;
            VectorCopy(scol, d.color);
            if (is_hot) {
                VectorScale(scol, 1.25f, d.emissive);
                d.emissive_decay = 2.4f;
            }
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_STEAM; d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_DISSOLVE);
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_HEATBEAM_SPARKS) {
        vec3_t dir = { 0, 0, 1 };
        if (aux_vec) { VectorCopy(aux_vec, dir); if (VectorNormalize(dir) < 1e-4f) VectorSet(dir, 0, 0, 1); }
        int n = fx_scale_count(max(count / 3, 10), 4, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorCopy(origin, d.pos);
            VectorMA(dir, 0.85f, rv, d.vel);
            VectorNormalize(d.vel);
            VectorScale(d.vel, fx_rand_range(90.0f, 240.0f), d.vel);
            VectorSet(d.accel, 0, 0, -420.0f);
            d.drag = 1.2f;
            d.life = fx_rand_range(0.16f, 0.42f);
            d.size_start = fx_rand_range(1.1f, 2.2f); d.size_end = 0.35f;
            d.stretch_scale = 0.042f;
            d.alpha_start = 0.95f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 6.0f;
            VectorSet(d.emissive, 3.2f, 2.8f, 1.9f);
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_IMPACT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_BFG_BEAM && aux_vec) {
        vec3_t em = { 0.35f, 1.0f, 0.42f };
        CL_EnhancedFX_UpdateColoredLightningBeam((int)(fx_rng_u32() & 0x7FFF), origin, aux_vec, em);
        return;
    }
    if ((kind == CL_FX_SPECIAL_HEATBEAM || kind == CL_FX_SPECIAL_ENERGY_BEAM) && aux_vec) {
        vec3_t bcol = { 1.0f, 0.84f, 0.34f };
        if (color != 0) VectorCopy(col, bcol);
        CL_EnhancedFX_UpdateEnergyBeam((int)(fx_rng_u32() & 0x7FFF), origin, aux_vec, bcol,
                                       magnitude > 0.2f ? magnitude : 3.2f, param_f > 0.5f);
        return;
    }
    if (kind == CL_FX_SPECIAL_FORCEWALL && aux_vec) {
        vec3_t delta;
        VectorSubtract(aux_vec, origin, delta);
        float len = VectorLength(delta);
        if (len < 2.0f) return;
        int steps = fx_scale_count(Q_clip((int)(len / 18.0f), 6, 36), 4, &cfg);
        for (int i = 0; i < steps; i++) {
            float frac = fx_rand01();
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorMA(origin, frac, delta, d.pos);
            d.pos[0] += fx_rand_signed() * 2.0f;
            d.pos[1] += fx_rand_signed() * 2.0f;
            VectorSet(d.vel, 0.0f, 0.0f, fx_rand_range(-85.0f, -35.0f));
            d.life = fx_rand_range(0.35f, 0.72f);
            d.size_start = 2.6f; d.size_end = 1.6f;
            d.stretch_scale = 0.08f;
            d.alpha_start = 0.72f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 8.0f;
            VectorScale(col, 2.2f, d.emissive);
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_BERSERK_SLAM) {
        vec3_t up = { 0, 0, 1 };
        if (aux_vec) { VectorCopy(aux_vec, up); if (VectorNormalize(up) < 1e-4f) VectorSet(up, 0, 0, 1); }
        vec3_t bcol = { 0.35f, 0.78f, 1.0f };
        if (color != 0) VectorCopy(col, bcol);
        /* Ground electric shockwave ring + distortion (shader applies +2.2u surface lift) */
        fx_particle_desc_t r;
        memset(&r, 0, sizeof(r));
        VectorCopy(origin, r.pos);
        VectorCopy(up, r.aux);
        r.life = 0.42f;
        r.size_start = 8.0f; r.size_end = 96.0f;
        r.alpha_start = 0.92f; r.alpha_end = 0.0f;
        r.inv_softness = 1.0f / 12.0f;
        VectorScale(bcol, 2.8f, r.emissive);
        r.mode = R_FX_MODE_SURFACE_RING;
        r.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_RING | R_FX_FLAG_SOFT_DEPTH);
        r.priority = FX_PRIO_EXPLO;
        fx_spawn_particle(&r, &cfg);

        vec3_t t1, t2;
        fx_make_ortho(up, t1, t2);
        int spk = fx_scale_count(28, 10, &cfg);
        for (int i = 0; i < spk; i++) {
            float a = (float)i / (float)spk * 6.283185f + fx_rand_signed() * 0.2f;
            float ca = cosf(a), sa = sinf(a);
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorMA(origin, 4.0f, up, d.pos);
            float spd = fx_rand_range(140.0f, 320.0f);
            float up_spd = fx_rand_range(40.0f, 120.0f);
            for (int k = 0; k < 3; k++)
                d.vel[k] = (t1[k] * ca + t2[k] * sa) * spd + up[k] * up_spd;
            VectorSet(d.accel, 0, 0, -480.0f);
            d.drag = 1.4f;
            d.life = fx_rand_range(0.28f, 0.65f);
            d.size_start = 2.0f; d.size_end = 0.5f;
            d.stretch_scale = 0.042f;
            d.alpha_start = 0.95f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 6.0f;
            VectorScale(bcol, 3.0f, d.emissive);
            d.mode = R_FX_MODE_VELOCITY_STRETCH;
            d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&d, &cfg);
        }
        fx_spawn_distort_ring(origin, up, 10.0f, 92.0f, 0.38f, 0.95f, bcol,
                              R_FX_DISTORT_MODE_SURFACE_RING,
                              R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_DOUBLE_RING, &cfg);
        return;
    }
    if (kind == CL_FX_SPECIAL_WIDOW_BEAMOUT) {
        static const vec3_t k_wcols[4] = {
            { 1.0f, 0.25f, 0.20f }, { 1.0f, 0.80f, 0.22f },
            { 0.30f, 0.86f, 1.0f }, { 0.88f, 0.34f, 1.0f }
        };
        vec3_t up = { 0, 0, 1 };
        for (int ring = 0; ring < 3; ring++) {
            fx_particle_desc_t r;
            memset(&r, 0, sizeof(r));
            VectorCopy(origin, r.pos);
            r.pos[2] += (float)(ring - 1) * 14.0f;
            VectorCopy(up, r.aux);
            r.life = 0.55f + 0.12f * (float)ring;
            r.size_start = 12.0f; r.size_end = 96.0f + 24.0f * (float)ring;
            r.alpha_start = 0.82f; r.alpha_end = 0.0f;
            r.inv_softness = 1.0f / 12.0f;
            VectorScale(k_wcols[ring & 3], 2.5f, r.emissive);
            r.mode = R_FX_MODE_SURFACE_RING;
            r.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_RING | R_FX_FLAG_SOFT_DEPTH);
            r.priority = FX_PRIO_EXPLO;
            fx_spawn_particle(&r, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_TRACKER_SHELL) {
        int n = fx_scale_count(6, 2, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(10.0f, 22.0f), rv, d.pos);
            VectorScale(rv, -28.0f, d.vel);
            d.life = fx_rand_range(0.18f, 0.34f);
            d.size_start = 5.5f; d.size_end = 2.0f;
            d.alpha_start = 0.88f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 10.0f;
            VectorSet(d.emissive, 0.52f, 0.14f, 1.35f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_SMOKE_BASE; d.tile_count = 16u;
            d.flags = (uint16_t)(R_FX_FLAG_DARK_VOID | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_HOLOGRAM_SHELL) {
        int n = fx_scale_count(5, 2, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            d.pos[0] = origin[0] + fx_rand_signed() * 14.0f;
            d.pos[1] = origin[1] + fx_rand_signed() * 14.0f;
            d.pos[2] = origin[2] + fx_rand_range(-20.0f, 28.0f);
            VectorSet(d.vel, 0, 0, fx_rand_range(12.0f, 36.0f));
            d.life = fx_rand_range(0.14f, 0.32f);
            d.size_start = 2.0f; d.size_end = 0.8f;
            d.alpha_start = 0.72f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 8.0f;
            VectorSet(d.emissive, 0.32f, 0.92f, 1.85f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_GLOW; d.tile_count = 1u;
            d.flags = R_FX_FLAG_SOFT_DEPTH;
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_FLIES) {
        /* Subtle dark buzzing fly specks orbiting corpses (never bright orange sparks!) */
        if (fx_rand01() > 0.35f * cfg.density_scale)
            return;
        int n = fx_scale_count(2, 1, &cfg);
        for (int i = 0; i < n; i++) {
            float a = g_fx.sim_time * 5.0f + fx_rand01() * 6.283f;
            float r = fx_rand_range(8.0f, 22.0f);
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            d.pos[0] = origin[0] + cosf(a) * r;
            d.pos[1] = origin[1] + sinf(a) * r;
            d.pos[2] = origin[2] + fx_rand_range(4.0f, 26.0f);
            VectorSet(d.vel, -sinf(a) * 24.0f, cosf(a) * 24.0f, fx_rand_signed() * 14.0f);
            d.life = fx_rand_range(0.22f, 0.42f);
            d.size_start = 1.1f; d.size_end = 0.9f;
            d.alpha_start = 0.85f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 4.0f;
            VectorSet(d.color, 0.06f, 0.06f, 0.05f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_DEBRIS_BASE; d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_MONSTER_PLASMA) {
        int n = fx_scale_count(8, 3, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(6.0f, 18.0f), rv, d.pos);
            VectorScale(rv, -22.0f, d.vel);
            d.life = fx_rand_range(0.16f, 0.34f);
            d.size_start = 3.2f; d.size_end = 1.2f;
            d.alpha_start = 0.85f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 8.0f;
            VectorSet(d.emissive, 2.4f, 1.85f, 0.55f);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_GLOW; d.tile_count = 1u;
            d.flags = R_FX_FLAG_SOFT_DEPTH;
            d.priority = FX_PRIO_IMPACT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_POWER_SPLASH_LINKED || kind == CL_FX_SPECIAL_POWER_SPLASH_SHELL) {
        vec3_t pcol = { 0.32f, 0.92f, 0.52f };
        if (color != 0) VectorCopy(col, pcol);
        const float sc = (magnitude > 0.1f) ? Q_clipf(magnitude, 0.35f, 3.0f) : 1.0f;
        if (kind == CL_FX_SPECIAL_POWER_SPLASH_LINKED && aux_vec) {
            CL_EnhancedFX_UpdateEnergyBeam((int)(fx_rng_u32() & 0x7FFF), origin, aux_vec, pcol, 4.0f * sc, true);
        }
        int n = fx_scale_count(18, 6, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorMA(origin, fx_rand_range(4.0f, 20.0f) * sc, rv, d.pos);
            VectorScale(rv, fx_rand_range(45.0f, 140.0f) * sc, d.vel);
            d.drag = 2.0f;
            d.life = fx_rand_range(0.28f, 0.58f);
            d.size_start = 3.4f * sc; d.size_end = 1.0f * sc;
            d.alpha_start = 0.90f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 10.0f;
            VectorScale(pcol, 2.5f, d.emissive);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_GLOW; d.tile_count = 1u;
            d.flags = R_FX_FLAG_SOFT_DEPTH;
            d.priority = FX_PRIO_IMPACT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_FLAME_STREAM) {
        /* Volumetric billowing flamethrower / firewall / torch flame stream.
         * Callers may pass magnitude as a visual scale (0.1..8.0 with param_f<=0.1)
         * or as an explicit velocity (>8.0 u/s) with param_f as scale. */
        vec3_t dir = { 0, 0, 1 };
        if (aux_vec) { VectorCopy(aux_vec, dir); if (VectorNormalize(dir) < 1e-4f) VectorSet(dir, 0, 0, 1); }
        float sc, mag;
        if (magnitude > 0.05f && magnitude <= 8.0f && param_f <= 0.1f) {
            sc = Q_clipf(magnitude, 0.25f, 3.5f);
            mag = 95.0f * sc;
        } else {
            mag = magnitude > 8.0f ? magnitude : 180.0f;
            sc = param_f > 0.1f ? Q_clipf(param_f, 0.25f, 3.5f) : 1.0f;
        }
        int n = fx_scale_count(max(count, 4), 2, &cfg);
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            VectorCopy(origin, d.pos);
            d.pos[0] += fx_rand_signed() * 3.0f * sc;
            d.pos[1] += fx_rand_signed() * 3.0f * sc;
            d.pos[2] += fx_rand_signed() * 3.0f * sc;
            VectorScale(dir, mag * fx_rand_range(0.75f, 1.18f), d.vel);
            d.vel[0] += fx_rand_signed() * 24.0f * sc;
            d.vel[1] += fx_rand_signed() * 24.0f * sc;
            d.vel[2] += fx_rand_range(16.0f, 44.0f) * sc;
            VectorSet(d.accel, 0, 0, 38.0f * sc);
            d.drag = 2.2f;
            d.life = fx_rand_range(0.32f, 0.72f);
            d.size_start = 5.5f * sc; d.size_end = 22.0f * sc;
            d.roll = fx_rand01() * 6.283f; d.roll_vel = fx_rand_signed() * 2.2f;
            d.alpha_start = 0.88f; d.alpha_end = 0.0f;
            d.fade_in_frac = 0.08f;
            d.inv_softness = 1.0f / (14.0f * sc);
            d.curl_amp = 16.0f;
            VectorSet(d.color, 0.16f, 0.14f, 0.13f);
            if (color != 0) VectorScale(col, 1.55f, d.emissive);
            else VectorSet(d.emissive, 1.65f, 1.15f, 0.65f);
            d.emissive_decay = 1.15f;
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_FIRE_BASE; d.tile_count = 16u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_FIRE_RAMP | R_FX_FLAG_FLIPBOOK |
                                 R_FX_FLAG_DISSOLVE | R_FX_FLAG_SOFT_DEPTH);
            d.priority = FX_PRIO_IMPACT;
            fx_spawn_particle(&d, &cfg);
        }
        if (cfg.distortion_enabled && fx_rand01() < 0.35f) {
            vec3_t sheen = { 1.0f, 0.58f, 0.22f };
            fx_spawn_distort_ring(origin, dir, 4.0f * sc, 24.0f * sc, 0.32f, 0.52f,
                                  sheen, R_FX_DISTORT_MODE_RING_BILLBOARD, R_FX_DISTORT_FLAG_SOFT_DEPTH, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_ARCANE_RING) {
        /* Heretic II Ring of Repulsion / Shrine Aura / Anachronox Heal / Daikatana Hammer */
        vec3_t up = { 0, 0, 1 };
        if (aux_vec) { VectorCopy(aux_vec, up); if (VectorNormalize(up) < 1e-4f) VectorSet(up, 0, 0, 1); }
        float rmax = (magnitude > 4.0f) ? magnitude
                   : ((magnitude > 0.05f) ? (72.0f * magnitude) : 72.0f);
        fx_particle_desc_t r;
        memset(&r, 0, sizeof(r));
        VectorCopy(origin, r.pos);
        VectorCopy(up, r.aux);
        r.life = param_f > 0.05f ? param_f : 0.48f;
        r.size_start = 8.0f; r.size_end = rmax;
        r.alpha_start = 0.88f; r.alpha_end = 0.0f;
        r.inv_softness = 1.0f / 12.0f;
        VectorScale(col, 2.45f, r.emissive);
        r.mode = R_FX_MODE_SURFACE_RING;
        r.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_RING | R_FX_FLAG_SOFT_DEPTH);
        r.priority = FX_PRIO_IMPACT;
        fx_spawn_particle(&r, &cfg);

        int motes = fx_scale_count(max(count, 10), 4, &cfg);
        for (int i = 0; i < motes; i++) {
            float a = fx_rand01() * 6.283f;
            float rad = fx_rand_range(4.0f, rmax * 0.45f);
            fx_particle_desc_t m;
            memset(&m, 0, sizeof(m));
            m.pos[0] = origin[0] + cosf(a) * rad;
            m.pos[1] = origin[1] + sinf(a) * rad;
            m.pos[2] = origin[2] + fx_rand_range(-4.0f, 16.0f);
            VectorSet(m.vel, cosf(a) * 24.0f, sinf(a) * 24.0f, fx_rand_range(28.0f, 72.0f));
            m.drag = 1.6f;
            m.life = fx_rand_range(0.38f, 0.85f);
            m.size_start = fx_rand_range(2.2f, 4.6f); m.size_end = 0.6f;
            m.alpha_start = 0.90f; m.alpha_end = 0.0f;
            m.inv_softness = 1.0f / 8.0f;
            VectorScale(col, 2.3f, m.emissive);
            m.mode = R_FX_MODE_BILLBOARD;
            m.tile_base = R_FX_TILE_GLOW; m.tile_count = 1u;
            m.flags = R_FX_FLAG_SOFT_DEPTH;
            m.priority = FX_PRIO_IMPACT;
            fx_spawn_particle(&m, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_GRAVITY_WELL) {
        /* Swirling vortex funnel (Hexen II Gravity Well / Xatrix Trap) */
        int n = fx_scale_count(max(count, 10), 4, &cfg);
        float rad = magnitude > 4.0f ? magnitude : 36.0f;
        for (int i = 0; i < n; i++) {
            float a = fx_rand01() * 6.283f;
            float r = fx_rand_range(rad * 0.35f, rad);
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            d.pos[0] = origin[0] + cosf(a) * r;
            d.pos[1] = origin[1] + sinf(a) * r;
            d.pos[2] = origin[2] + fx_rand_range(-16.0f, 36.0f);
            VectorSet(d.vel, (-cosf(a) * 45.0f - sinf(a) * 65.0f),
                             (-sinf(a) * 45.0f + cosf(a) * 65.0f), fx_rand_range(-18.0f, 24.0f));
            d.life = fx_rand_range(0.28f, 0.58f);
            d.size_start = 3.2f; d.size_end = 1.0f;
            d.alpha_start = 0.85f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 10.0f;
            VectorScale(col, 2.2f, d.emissive);
            d.mode = R_FX_MODE_BILLBOARD;
            d.tile_base = R_FX_TILE_GLOW; d.tile_count = 1u;
            d.flags = R_FX_FLAG_SOFT_DEPTH;
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_MATERIAL_CHUNKS) {
        /* Typed physical material chunks (glass/stone/wood/metal/flesh/ice/bone/leaves/acid/meteor) */
        const int mtype = (int)lroundf(param_f);
        vec3_t dir = { 0, 0, 1 };
        if (aux_vec) { VectorCopy(aux_vec, dir); if (VectorNormalize(dir) < 1e-4f) VectorSet(dir, 0, 0, 1); }
        if (mtype == 0) {
            CL_EnhancedFX_SpawnGlassImpact(origin, dir, magnitude > 0.1f ? magnitude : 1.0f, false, color != 0 ? col : NULL);
            return;
        }
        if (mtype == 4 || mtype == 10) {
            CL_EnhancedFX_SpawnImpact(origin, dir, mtype == 10 ? CL_FX_IMPACT_GREENBLOOD : CL_FX_IMPACT_BLOOD,
                                      mtype == 10 ? 0xdf : 0xe8, max(count * 3, 18), 0);
            return;
        }
        if (mtype == 3) {
            CL_EnhancedFX_SpawnImpact(origin, dir, CL_FX_IMPACT_SPARKS, color != 0 ? color : 0xe0, max(count * 2, 12), 0);
        }
        int n = fx_scale_count(max(count, 8), 3, &cfg);
        float sc = magnitude > 0.1f ? magnitude : 1.0f;
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            vec3_t rv; fx_rand_unit_vec(rv);
            VectorCopy(origin, d.pos);
            VectorMA(dir, 0.85f, rv, d.vel);
            VectorNormalize(d.vel);
            VectorScale(d.vel, fx_rand_range(75.0f, 225.0f) * sc, d.vel);
            d.vel[2] += fx_rand_range(35.0f, 110.0f);
            VectorSet(d.accel, 0, 0, (mtype == 7 || mtype == 11) ? -140.0f : -620.0f);
            d.drag = (mtype == 7 || mtype == 11) ? 2.4f : 0.4f;
            d.life = fx_rand_range(0.55f, 1.45f);
            d.size_start = fx_rand_range(2.2f, 4.8f) * sc; d.size_end = d.size_start * 0.8f;
            d.roll = fx_rand01() * 6.283f; d.roll_vel = fx_rand_signed() * 10.0f;
            d.alpha_start = 0.94f; d.alpha_end = 0.0f;
            d.inv_softness = 1.0f / 6.0f;
            if (mtype == 5) { VectorSet(d.color, 0.72f, 0.94f, 1.0f); VectorSet(d.emissive, 0.65f, 1.45f, 2.2f); }
            else if (mtype == 6) { VectorSet(d.color, 0.94f, 0.90f, 0.80f); }
            else if (mtype == 2) { VectorSet(d.color, 0.56f, 0.38f, 0.22f); }
            else if (mtype == 7) { VectorSet(d.color, 0.34f, 0.52f, 0.24f); }
            else if (mtype == 8) { VectorSet(d.color, 0.24f, 0.92f, 0.18f); VectorSet(d.emissive, 0.35f, 1.45f, 0.22f); }
            else if (mtype == 9) { VectorSet(d.color, 0.32f, 0.22f, 0.18f); VectorSet(d.emissive, 2.2f, 0.95f, 0.20f); }
            else if (mtype == 11) { VectorSet(d.color, 0.88f, 0.88f, 0.90f); }
            else if (color != 0) { VectorCopy(col, d.color); }
            else { VectorSet(d.color, 0.45f, 0.44f, 0.42f); }
            d.mode = R_FX_MODE_BILLBOARD;
            const bool use_bone_tile = (mtype == 6 && cfg.gore_enabled);
            d.tile_base = use_bone_tile ? R_FX_GORE_TILE_BONE_BASE
                                        : (uint8_t)(R_FX_TILE_DEBRIS_BASE + (fx_rng_u32() & 3u));
            d.tile_count = 1u;
            d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH |
                                 (use_bone_tile ? R_FX_FLAG_WET_BLOOD : 0u));
            d.priority = FX_PRIO_IMPACT;
            d.phys_mode = FX_PHYS_BOUNCE; d.bounces = 2u;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_WEATHER_DROP) {
        /* Stretched night rain streak or softly drifting snow / ash flake (param_f >= 0.5 -> snow) */
        const bool is_snow = (param_f >= 0.5f);
        int n = fx_scale_count(max(count, 4), 2, &cfg);
        vec3_t ext = { 96.0f, 96.0f, 32.0f };
        if (aux_vec && (fabsf(aux_vec[0]) + fabsf(aux_vec[1]) + fabsf(aux_vec[2])) > 1.0f) {
            VectorCopy(aux_vec, ext);
        }
        for (int i = 0; i < n; i++) {
            fx_particle_desc_t d;
            memset(&d, 0, sizeof(d));
            d.pos[0] = origin[0] + fx_rand_signed() * ext[0];
            d.pos[1] = origin[1] + fx_rand_signed() * ext[1];
            d.pos[2] = origin[2] + fx_rand_signed() * ext[2];
            if (is_snow) {
                VectorSet(d.vel, fx_rand_signed() * 24.0f, fx_rand_signed() * 24.0f, fx_rand_range(-58.0f, -30.0f));
                d.curl_amp = 14.0f;
                d.life = fx_rand_range(1.6f, 3.2f);
                d.size_start = fx_rand_range(1.4f, 2.8f); d.size_end = d.size_start;
                d.alpha_start = 0.72f; d.alpha_end = 0.0f;
                if (color != 0) VectorCopy(col, d.color);
                else VectorSet(d.color, 0.92f, 0.95f, 1.0f);
                d.mode = R_FX_MODE_BILLBOARD;
                d.tile_base = R_FX_TILE_MIST_BASE; d.tile_count = 1u;
                d.flags = (uint16_t)(R_FX_FLAG_LIT | R_FX_FLAG_SOFT_DEPTH);
            } else {
                VectorSet(d.vel, fx_rand_signed() * 14.0f, fx_rand_signed() * 14.0f, fx_rand_range(-520.0f, -380.0f));
                d.life = fx_rand_range(0.45f, 0.95f);
                d.size_start = 0.75f; d.size_end = 0.65f;
                d.stretch_scale = 0.032f;
                d.alpha_start = 0.42f; d.alpha_end = 0.0f;
                if (color != 0) {
                    VectorCopy(col, d.color);
                    VectorScale(col, 0.22f, d.emissive);
                } else {
                    VectorSet(d.color, 0.76f, 0.84f, 0.92f);
                    VectorSet(d.emissive, 0.14f, 0.18f, 0.24f);
                }
                d.mode = R_FX_MODE_VELOCITY_STRETCH;
                d.flags = (uint16_t)(R_FX_FLAG_PROCEDURAL_SPARK | R_FX_FLAG_SOFT_DEPTH);
            }
            d.inv_softness = 1.0f / 8.0f;
            d.priority = FX_PRIO_AMBIENT;
            fx_spawn_particle(&d, &cfg);
        }
        return;
    }
    if (kind == CL_FX_SPECIAL_DEBUG_TRAIL && aux_vec) {
        CL_EnhancedFX_UpdateEnergyBeam((int)(fx_rng_u32() & 0x7FFF), origin, aux_vec, col, 1.4f, false);
        return;
    }
    CL_EnhancedFX_SpawnImpact(origin, aux_vec, CL_FX_IMPACT_GENERIC, color, max(count, 6), 0);
}

void CL_EnhancedFX_SpawnBoxShell(const float origin[3], const float mins[3],
                                 const float maxs[3], const float angles[3],
                                 cl_fx_special_kind_t kind)
{
    (void)angles;
    if (!origin || !mins || !maxs) return;
    vec3_t center;
    center[0] = origin[0] + 0.5f * (mins[0] + maxs[0]);
    center[1] = origin[1] + 0.5f * (mins[1] + maxs[1]);
    center[2] = origin[2] + 0.5f * (mins[2] + maxs[2]);
    CL_EnhancedFX_SpawnTeleporter(center, kind == CL_FX_SPECIAL_TRACKER_SHELL
                                              ? CL_FX_TELEPORT_LOGOUT : CL_FX_TELEPORT_ITEM_RESPAWN);
}

/* ---- Static-World Re-Traced Combat Impact Decals ---- */

void CL_EnhancedFX_StampImpactDecal(const float pos[3], const float dir[3],
                                    r_impact_decal_kind_t kind, const float *glow_rgb)
{
    if (!pos || !R_Decals_Enabled())
        return;
    cl_fx_trace_hit_t hit;
    memset(&hit, 0, sizeof(hit));
    if (dir) {
        vec3_t n;
        VectorCopy(dir, n);
        if (VectorNormalize(n) >= 1e-4f) {
            vec3_t p0, p1;
            VectorMA(pos, 4.0f, n, p0);
            VectorMA(pos, -8.0f, n, p1);
            if (fx_trace_ray(p0, p1, &hit)) {
                R_Decals_AddImpact(hit.endpos, hit.normal, kind, glow_rgb, fx_world_time_sec());
                return;
            }
        }
    }
    /* 6-axis proximity probe fallback (essential for Q1/QW/H2/HW impacts with no normal!) */
    static const vec3_t k_axes[6] = {
        { 1, 0, 0 }, {-1, 0, 0 }, { 0, 1, 0 }, { 0,-1, 0 }, { 0, 0,-1 }, { 0, 0, 1 }
    };
    cl_fx_trace_hit_t best;
    memset(&best, 0, sizeof(best));
    best.fraction = 2.0f;
    for (int i = 0; i < 6; i++) {
        vec3_t p0, p1;
        VectorMA(pos, -4.0f, k_axes[i], p0);
        VectorMA(pos, 14.0f, k_axes[i], p1);
        if (fx_trace_ray(p0, p1, &hit) && hit.fraction < best.fraction)
            best = hit;
    }
    if (best.hit) {
        R_Decals_AddImpact(best.endpos, best.normal, kind, glow_rgb, fx_world_time_sec());
    }
}

void CL_EnhancedFX_StampExplosionDecal(const float pos[3],
                                       r_impact_decal_kind_t kind, const float *glow_rgb)
{
    if (!pos || !R_Decals_Enabled() || fx_is_submerged(pos))
        return;
    const float reach = (kind == R_IMPACT_DECAL_BIG_EXPLOSION) ? 96.0f : 48.0f;
    static const vec3_t k_probes[14] = {
        { 0, 0,-1 }, { 0, 0, 1 }, { 1, 0, 0 }, {-1, 0, 0 }, { 0, 1, 0 }, { 0,-1, 0 },
        { 0.577f, 0.577f, 0.577f }, { 0.577f, 0.577f,-0.577f },
        { 0.577f,-0.577f, 0.577f }, { 0.577f,-0.577f,-0.577f },
        {-0.577f, 0.577f, 0.577f }, {-0.577f, 0.577f,-0.577f },
        {-0.577f,-0.577f, 0.577f }, {-0.577f,-0.577f,-0.577f },
    };
    /* Stamp up to 3 distinct orthogonal surfaces (e.g., floor + corner walls)
     * instead of only the single closest plane. */
    cl_fx_trace_hit_t hits[14];
    int hit_count = 0;
    for (int i = 0; i < 14; i++) {
        vec3_t end;
        VectorMA(pos, reach, k_probes[i], end);
        cl_fx_trace_hit_t hit;
        if (fx_trace_ray(pos, end, &hit)) {
            hits[hit_count++] = hit;
        }
    }
    if (hit_count > 0) {
        /* Sort hits closest-first (tiny insertion sort on <= 14 items) */
        for (int i = 1; i < hit_count; i++) {
            cl_fx_trace_hit_t key = hits[i];
            int j = i - 1;
            while (j >= 0 && hits[j].fraction > key.fraction) {
                hits[j + 1] = hits[j];
                j--;
            }
            hits[j + 1] = key;
        }
        vec3_t stamped_normals[3];
        int stamped = 0;
        const float max_secondary_frac = 0.82f;
        for (int i = 0; i < hit_count && stamped < 3; i++) {
            if (stamped > 0 && hits[i].fraction > max_secondary_frac)
                break;
            bool dup_plane = false;
            for (int k = 0; k < stamped; k++) {
                if (DotProduct(hits[i].normal, stamped_normals[k]) > 0.55f) {
                    dup_plane = true;
                    break;
                }
            }
            if (dup_plane)
                continue;
            VectorCopy(hits[i].normal, stamped_normals[stamped++]);
            R_Decals_AddImpact(hits[i].endpos, hits[i].normal, kind, glow_rgb, fx_world_time_sec());
        }
    }
}

void CL_EnhancedFX_StampRailDecal(const float start[3], const float end[3], const float *glow_rgb)
{
    if (!start || !end || !R_Decals_Enabled())
        return;
    vec3_t delta;
    VectorSubtract(end, start, delta);
    if (VectorNormalize(delta) < 1e-4f)
        return;
    vec3_t p0, p1;
    VectorMA(end, -8.0f, delta, p0);
    VectorMA(end, 8.0f, delta, p1);
    cl_fx_trace_hit_t hit;
    if (fx_trace_ray(p0, p1, &hit)) {
        R_Decals_AddImpact(hit.endpos, hit.normal, R_IMPACT_DECAL_RAIL, glow_rgb, fx_world_time_sec());
    }
}

/* ---- Simulation Tick (with PERF-12 Parallel SoA Integration at High/Ultra) ---- */

typedef struct {
    fx_particle_pool_t *p;
    float               dt;
    float               sim_time;
} fx_integrate_job_t;

static void fx_integrate_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    (void)ctx;
    const fx_integrate_job_t *j = (const fx_integrate_job_t *)user;
    fx_particle_pool_t *p = j->p;
    const float dt = j->dt;
    const float st = j->sim_time;

    for (uint32_t i = begin; i < end; i++) {
        p->killed[i] = 0;

        p->age[i] += dt * p->inv_life[i];
        if (p->age[i] >= 1.0f) {
            p->killed[i] = 1;
            continue;
        }

        p->prev_x[i] = p->pos_x[i];
        p->prev_y[i] = p->pos_y[i];
        p->prev_z[i] = p->pos_z[i];

        const float vx0 = p->vel_x[i];
        const float vy0 = p->vel_y[i];
        const float vz0 = p->vel_z[i];

        float vx = vx0 + p->accel_x[i] * dt;
        float vy = vy0 + p->accel_y[i] * dt;
        float vz = vz0 + p->accel_z[i] * dt;

        float drag = p->drag[i];
        if (drag > 0.0f) {
            float damp = fx_fast_exp_neg(drag * dt);
            vx *= damp; vy *= damp; vz *= damp;
        }

        /* Divergence-free pseudo-curl turbulence for organic billowing smoke */
        float curl = p->curl_amp[i];
        if (curl > 0.01f) {
            float ph = (float)p->seed[i] * 0.013f + st * 1.9f;
            float cdt = curl * dt;
            vx += fx_fast_sin(p->pos_y[i] * 0.045f + ph) * cdt;
            vy += fx_fast_cos(p->pos_x[i] * 0.045f - ph * 1.13f) * cdt;
            vz += fx_fast_sin((p->pos_x[i] + p->pos_y[i]) * 0.035f + ph * 0.77f) * (0.5f * cdt);
        }

        /* Velocity-Verlet midpoint integration: frame-rate independent parabolic arcs */
        p->vel_x[i] = vx; p->vel_y[i] = vy; p->vel_z[i] = vz;
        p->pos_x[i] += 0.5f * (vx0 + vx) * dt;
        p->pos_y[i] += 0.5f * (vy0 + vy) * dt;
        p->pos_z[i] += 0.5f * (vz0 + vz) * dt;
        p->roll[i] += p->roll_vel[i] * dt;
    }
}

void CL_EnhancedFX_Tick(int64_t client_time_msec, bool paused)
{
    if (!g_fx.initialized)
        CL_EnhancedFX_Init();

    g_fx.world_time_sec = (float)client_time_msec * 0.001f;
    g_fx.has_world_time = true;

    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled || !g_fx.pool) {
        R_EnhancedFX_UpdateSimStats(0, 0, R_BloodDecals_GetActiveCount(), 0);
        return;
    }

    if (!g_fx.has_time) {
        g_fx.last_time_msec = client_time_msec;
        g_fx.has_time = true;
        return;
    }

    int64_t delta_ms = client_time_msec - g_fx.last_time_msec;
    g_fx.last_time_msec = client_time_msec;
    if (paused || delta_ms <= 0)
        return;
    if (delta_ms > 200)
        delta_ms = 50;

    const float dt = (float)delta_ms * 0.001f;
    g_fx.last_dt = dt;
    g_fx.sim_time += dt;
    g_fx.last_traces_used = 0;
    g_fx.blood_decals_this_tick = 0;
    g_fx.blood_pools_this_tick = 0;

    fx_resolve_tracers(&cfg);

    /* 1. Integrate SoA particle pool (parallel on High/Ultra when count >= 512) */
    fx_particle_pool_t *p = g_fx.pool;
    if (p->count > 0) {
        fx_integrate_job_t job = { p, dt, g_fx.sim_time };
#ifndef FNTECH2_JOBS_TEST_ONLY
        if (cfg.parallel_sim_enabled && p->count >= 512u && Jobs_IsInitialized()) {
            Jobs_ParallelFor("fx_sim_tick", p->count, 256u, JOB_PRIORITY_NORMAL,
                             fx_integrate_range, &job, NULL);
        } else
#endif
        {
            fx_integrate_range(&job, 0, p->count, NULL);
        }

        /* Budgeted BSP collision pass on main thread (safe for CM_BoxTrace) using
         * a rotating round-robin cursor so older particles never starve newer ones.
         * Defer secondary gore spawns until after collision + compaction so the
         * active pool pointer and count are never mutated mid-iteration. */
        typedef struct {
            vec3_t  pos;
            vec3_t  normal;
            vec3_t  vel;
            uint8_t blood_flags;
            bool    is_flesh;
        } cl_fx_blood_hit_event_t;
        cl_fx_blood_hit_event_t deferred_hits[128];
        uint32_t num_deferred_hits = 0u;

        const uint32_t trace_budget = cfg.max_traces_per_tick;
        const uint32_t orig_count = p->count;
        if (trace_budget > 0u && orig_count > 0u && p->phys_active_count > 0u) {
            uint32_t start_idx = g_fx.phys_trace_cursor % orig_count;
            uint32_t scanned = 0u;
            for (uint32_t step = 0; step < orig_count; step++) {
                uint32_t i = (start_idx + step) % orig_count;
                scanned = step + 1u;
                if (p->killed[i] || p->phys_mode[i] == FX_PHYS_NONE)
                    continue;
                if (g_fx.last_traces_used >= trace_budget)
                    break;
                vec3_t a = { p->prev_x[i], p->prev_y[i], p->prev_z[i] };
                vec3_t b = { p->pos_x[i], p->pos_y[i], p->pos_z[i] };
                cl_fx_trace_hit_t hit;
                g_fx.last_traces_used++;
                if (fx_trace_ray(a, b, &hit)) {
                    if (p->phys_mode[i] == FX_PHYS_BLOOD) {
                        if (num_deferred_hits < q_countof(deferred_hits)) {
                            cl_fx_blood_hit_event_t *ev = &deferred_hits[num_deferred_hits++];
                            VectorCopy(hit.endpos, ev->pos);
                            VectorCopy(hit.normal, ev->normal);
                            VectorSet(ev->vel, p->vel_x[i], p->vel_y[i], p->vel_z[i]);
                            ev->blood_flags = p->blood_flags[i];
                            ev->is_flesh = false;
                        }
                        p->killed[i] = 1;
                    } else if (p->phys_mode[i] == FX_PHYS_BOUNCE) {
                        vec3_t vel = { p->vel_x[i], p->vel_y[i], p->vel_z[i] };
                        const bool is_wet_meat =
                            (p->flags[i] & R_FX_FLAG_WET_BLOOD) &&
                            p->tile_base[i] >= R_FX_GORE_TILE_MEAT_BASE &&
                            p->tile_base[i] < R_FX_GORE_TILE_BONE_BASE;
                        /* Wet torn flesh chunks smear/splatter blood decals & secondary droplets on contact */
                        if (cfg.gore_enabled && is_wet_meat &&
                            num_deferred_hits < q_countof(deferred_hits)) {
                            cl_fx_blood_hit_event_t *ev = &deferred_hits[num_deferred_hits++];
                            VectorCopy(hit.endpos, ev->pos);
                            VectorCopy(hit.normal, ev->normal);
                            VectorCopy(vel, ev->vel);
                            ev->blood_flags = p->blood_flags[i];
                            ev->is_flesh = true;
                        }
                        const float push_out = is_wet_meat ? 0.8f : 0.5f;
                        VectorMA(hit.endpos, push_out, hit.normal, b);
                        p->pos_x[i] = b[0]; p->pos_y[i] = b[1]; p->pos_z[i] = b[2];
                        p->prev_x[i] = b[0]; p->prev_y[i] = b[1]; p->prev_z[i] = b[2];

                        /* Decompose velocity into normal bounce + material tangential slide friction */
                        const float vn = DotProduct(vel, hit.normal);
                        vec3_t vt;
                        VectorMA(vel, -vn, hit.normal, vt);
                        const float rest = is_wet_meat ? min(p->restitution[i], 0.16f) : p->restitution[i];
                        const float tang_keep = is_wet_meat ? 0.48f : 0.78f;
                        const bool is_floor = (hit.normal[2] > 0.55f);

                        if (vn < 0.0f) {
                            const float out_vn = -vn * rest;
                            p->vel_x[i] = vt[0] * tang_keep + hit.normal[0] * out_vn;
                            p->vel_y[i] = vt[1] * tang_keep + hit.normal[1] * out_vn;
                            p->vel_z[i] = vt[2] * tang_keep + hit.normal[2] * out_vn;
                        } else {
                            p->vel_x[i] = vt[0] * tang_keep;
                            p->vel_y[i] = vt[1] * tang_keep;
                            p->vel_z[i] = vt[2] * tang_keep;
                        }
                        p->roll_vel[i] *= is_wet_meat ? 0.35f : 0.65f;
                        if (p->bounces_left[i] > 0u)
                            p->bounces_left[i]--;

                        /* Only settle on walkable floors; wall/ceiling hits deflect and keep falling! */
                        const float sp2 = p->vel_x[i] * p->vel_x[i] +
                                          p->vel_y[i] * p->vel_y[i] +
                                          p->vel_z[i] * p->vel_z[i];
                        if (is_floor && (p->bounces_left[i] == 0u || sp2 < (36.0f * 36.0f))) {
                            p->vel_x[i] = 0.0f; p->vel_y[i] = 0.0f; p->vel_z[i] = 0.0f;
                            p->accel_x[i] = 0.0f; p->accel_y[i] = 0.0f; p->accel_z[i] = 0.0f;
                            p->roll_vel[i] = 0.0f;
                            if (p->phys_mode[i] != FX_PHYS_NONE && p->phys_active_count > 0u)
                                p->phys_active_count--;
                            p->phys_mode[i] = FX_PHYS_NONE;
                            /* Let settled flesh & bone chunks linger visibly inside blood pools */
                            if (p->flags[i] & R_FX_FLAG_WET_BLOOD) {
                                p->age[i] = min(p->age[i], 0.15f);
                                p->inv_life[i] = 1.0f / fx_rand_range(4.2f, 6.8f);
                                p->alpha_start[i] = 0.96f;
                            }
                        }
                    } else {
                        p->killed[i] = 1;
                    }
                }
            }
            g_fx.phys_trace_cursor = (start_idx + scanned) % orig_count;
        }

        /* Swap-with-last compaction (shrink dead tail first to avoid wasted copies) */
        for (uint32_t i = 0; i < p->count; ) {
            if (p->killed[i]) {
                while (p->count > i && p->killed[p->count - 1u]) {
                    if (p->phys_mode[p->count - 1u] != FX_PHYS_NONE && p->phys_active_count > 0u)
                        p->phys_active_count--;
                    p->count--;
                }
                if (i < p->count)
                    fx_swap_remove(p, i);
            } else {
                i++;
            }
        }

        for (uint32_t h = 0; h < num_deferred_hits; h++) {
            const cl_fx_blood_hit_event_t *ev = &deferred_hits[h];
            CL_Gore_OnBloodParticleHit(ev->pos, ev->normal, ev->vel,
                                       ev->blood_flags, ev->is_flesh, &cfg);
        }
    }

    /* 2. Tick dedicated gore engine (O(1) zero-iteration skip when idle) */
    CL_Gore_Tick(dt, &cfg, &g_fx.last_traces_used);

    /* 3. Tick ribbons, distortion volumes, and attached emitters (HWM-bounded) */
    uint32_t active_ribbons = 0;
    uint32_t new_rib_hwm = 0;
    const uint32_t rib_scan = min(g_fx.active_ribbon_hwm, g_fx.pool_ribbon_cap);
    const float wet_rib_drag = max(0.0f, 1.0f - 1.15f * dt);
    const float wet_rib_grav = -360.0f * dt;
    for (uint32_t i = 0; i < rib_scan; i++) {
        fx_ribbon_t *r = &g_fx.ribbons[i];
        if (!r->active) continue;
        if (r->flags & R_FX_FLAG_WET_BLOOD) {
            /* Real fluid gravity sag: airborne arterial ropes & gib ribbons bow downward */
            for (uint16_t k = 0; k < r->count; k++) {
                fx_ribbon_pt_t *pt = &r->pts[(r->head + k) % FX_RIBBON_MAX_POINTS];
                pt->vel[0] *= wet_rib_drag;
                pt->vel[1] *= wet_rib_drag;
                pt->vel[2] = pt->vel[2] * wet_rib_drag + wet_rib_grav;
                VectorMA(pt->pos, dt, pt->vel, pt->pos);
            }
        } else {
            for (uint16_t k = 0; k < r->count; k++) {
                fx_ribbon_pt_t *pt = &r->pts[(r->head + k) % FX_RIBBON_MAX_POINTS];
                VectorMA(pt->pos, dt, pt->vel, pt->pos);
            }
        }
        while (r->count > 0 && (g_fx.sim_time - r->pts[r->head].birth_time) >= r->point_life) {
            r->head = (uint16_t)((r->head + 1u) % FX_RIBBON_MAX_POINTS);
            r->count--;
        }
        if (r->count < 2 && (g_fx.sim_time - r->last_update_time) >= r->point_life) {
            r->active = false;
        } else {
            active_ribbons++;
            new_rib_hwm = i + 1u;
        }
    }
    g_fx.active_ribbon_hwm = new_rib_hwm;
    if (g_fx.distort_rings && g_fx.active_distort_ring_hwm > 0u) {
        uint32_t new_dr_hwm = 0u;
        const uint32_t dr_scan = min(g_fx.active_distort_ring_hwm, (uint32_t)FX_MAX_DISTORT_RINGS);
        for (uint32_t i = 0; i < dr_scan; i++) {
            if (!g_fx.distort_rings[i].active) continue;
            if ((g_fx.sim_time - g_fx.distort_rings[i].birth_time) >= g_fx.distort_rings[i].life) {
                g_fx.distort_rings[i].active = false;
            } else {
                new_dr_hwm = i + 1u;
            }
        }
        g_fx.active_distort_ring_hwm = new_dr_hwm;
    }
    if (g_fx.distort_ribbons && g_fx.active_distort_ribbon_hwm > 0u) {
        uint32_t new_drib_hwm = 0u;
        const uint32_t drib_scan = min(g_fx.active_distort_ribbon_hwm, (uint32_t)FX_MAX_DISTORT_RIBBONS);
        for (uint32_t i = 0; i < drib_scan; i++) {
            fx_distort_ribbon_t *r = &g_fx.distort_ribbons[i];
            if (!r->active) continue;
            for (uint16_t k = 0; k < r->count; k++) {
                fx_ribbon_pt_t *pt = &r->pts[(r->head + k) % FX_RIBBON_MAX_POINTS];
                VectorMA(pt->pos, dt, pt->vel, pt->pos);
            }
            while (r->count > 0 && (g_fx.sim_time - r->pts[r->head].birth_time) >= r->point_life) {
                r->head = (uint16_t)((r->head + 1u) % FX_RIBBON_MAX_POINTS);
                r->count--;
            }
            if (r->count < 2 && (g_fx.sim_time - r->last_update_time) >= r->point_life)
                r->active = false;
            else
                new_drib_hwm = i + 1u;
        }
        g_fx.active_distort_ribbon_hwm = new_drib_hwm;
    }
    uint32_t muzzle_cnt = 0;
    if (g_fx.emitters && g_fx.active_emitter_hwm > 0u) {
        uint32_t new_em_hwm = 0u;
        const uint32_t em_scan = min(g_fx.active_emitter_hwm, (uint32_t)FX_MAX_EMITTERS);
        for (uint32_t i = 0; i < em_scan; i++) {
            fx_emitter_t *e = &g_fx.emitters[i];
            if (!e->active) continue;
            float ref_t = (e->cat == FX_EMIT_CAT_MUZZLE) ? e->birth_time : e->last_touch_time;
            if ((g_fx.sim_time - ref_t) >= e->life) {
                e->active = false;
            } else {
                new_em_hwm = i + 1u;
                if (e->cat == FX_EMIT_CAT_MUZZLE)
                    muzzle_cnt++;
            }
        }
        g_fx.active_emitter_hwm = new_em_hwm;
    }
    g_fx.active_muzzle_count = muzzle_cnt;

    R_EnhancedFX_UpdateSimStats(p->count, active_ribbons,
                                R_BloodDecals_GetActiveCount(), g_fx.last_traces_used);
}

/* ---- Per-View Frustum Culling, Attached Geometry & Radix-Sorted Packing ---- */

static bool fx_cull_sphere(const r_fx_view_frustum_t *v, const vec3_t pos, float radius,
                           float *out_depth)
{
    vec3_t rel;
    VectorSubtract(pos, v->origin, rel);
    float z = DotProduct(rel, v->forward);
    if (z + radius < v->near_z * 0.5f || z - radius > v->far_z)
        return false;
    float x = DotProduct(rel, v->right);
    float y = DotProduct(rel, v->up);
    float max_x = max(z, 0.0f) * v->tan_half_fov_x + radius * 1.45f;
    float max_y = max(z, 0.0f) * v->tan_half_fov_y + radius * 1.45f;
    if (fabsf(x) > max_x || fabsf(y) > max_y)
        return false;
    *out_depth = z;
    return true;
}

static inline uint32_t fx_depth_sort_key_inv(float depth, float inv_far_65535)
{
    float s = depth * inv_far_65535;
    if (s <= 0.0f) return 65535u;
    if (s >= 65535.0f) return 0u;
    /* Back-to-front: larger depth -> smaller sort key */
    return 65535u - (uint32_t)(s + 0.5f);
}

static void fx_emit_attached_inst(const r_gpu_fx_instance_t *inst,
                                  float depth,
                                  float inv_far_65535,
                                  uint32_t *io_count,
                                  uint32_t max_count)
{
    if (*io_count >= max_count)
        return;
    uint32_t idx = (*io_count)++;
    g_fx.scratch_fx[idx] = *inst;
    g_fx.sort_a[idx].key = fx_depth_sort_key_inv(depth, inv_far_65535);
    g_fx.sort_a[idx].idx = idx;
}

static void fx_build_attached_emitters(const r_fx_view_frustum_t *v,
                                       const r_effects_config_t *cfg,
                                       float inv_far_65535,
                                       uint32_t *io_count, uint32_t max_count,
                                       uint32_t *io_dist_count, uint32_t dist_cap)
{
    const uint32_t em_scan = min(g_fx.active_emitter_hwm, (uint32_t)FX_MAX_EMITTERS);
    for (uint32_t i = 0; i < em_scan; i++) {
        const fx_emitter_t *e = &g_fx.emitters[i];
        if (!e->active) continue;

        if (e->cat == FX_EMIT_CAT_ORB) {
            float depth = 0.0f;
            float rad = (e->kind == CL_FX_EMITTER_BFG_ORB) ? 24.0f :
                        (e->kind == CL_FX_EMITTER_PHALANX_ORB) ? 14.0f :
                        (e->kind == CL_FX_EMITTER_TRAP_VORTEX) ? 16.0f : 9.0f;
            if (!fx_cull_sphere(v, e->origin, rad * 1.4f, &depth))
                continue;
            float t = g_fx.sim_time;
            if (e->kind == CL_FX_EMITTER_BFG_ORB) {
                /* 3D volumetric plasma sphere + electric corona + containment shell + core glow */
                uint32_t f0 = (uint32_t)(t * 14.0f) & 3u;
                uint32_t f1 = (f0 + 1u) & 3u;
                float blend = (t * 14.0f) - floorf(t * 14.0f);
                r_gpu_fx_instance_t inst;
                memset(&inst, 0, sizeof(inst));
                VectorCopy(e->origin, inst.p0_s0); inst.p0_s0[3] = 17.5f;
                VectorSet(inst.color0, 0.06f, 0.24f, 0.08f); inst.color0[3] = 0.92f;
                VectorScale(e->color, 2.35f, inst.emissive_fade); inst.emissive_fade[3] = blend;
                inst.meta[0] = t * 1.6f; inst.meta[1] = 1.0f / 14.0f; inst.meta[2] = 0.5f + 0.5f * fx_fast_sin(t * 12.0f);
                inst.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, R_FX_TILE_PLASMA_CORE_BASE + f0,
                                                     R_FX_TILE_PLASMA_CORE_BASE + f1,
                                                     R_FX_FLAG_PLASMA_ORB | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_SOFT_DEPTH);
                fx_emit_attached_inst(&inst, depth, inv_far_65535, io_count, max_count);

                /* High/Ultra crackling electric corona layer */
                if (cfg->quality >= R_FX_QUALITY_MEDIUM) {
                    inst.p0_s0[3] = 24.0f;
                    inst.color0[3] = 0.20f;
                    VectorScale(e->color, 1.85f, inst.emissive_fade);
                    inst.meta[0] = -t * 3.8f;
                    inst.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, R_FX_TILE_ELECTRIC_CORONA_BASE + f0,
                                                         R_FX_TILE_ELECTRIC_CORONA_BASE + f1,
                                                         R_FX_FLAG_FLIPBOOK | R_FX_FLAG_SOFT_DEPTH);
                    fx_emit_attached_inst(&inst, depth - 0.5f, inv_far_65535, io_count, max_count);
                }
            } else if (e->kind == CL_FX_EMITTER_PHALANX_ORB) {
                uint32_t f0 = (uint32_t)(t * 12.0f) & 3u;
                uint32_t f1 = (f0 + 1u) & 3u;
                float blend = (t * 12.0f) - floorf(t * 12.0f);
                r_gpu_fx_instance_t inst;
                memset(&inst, 0, sizeof(inst));
                VectorCopy(e->origin, inst.p0_s0); inst.p0_s0[3] = rad;
                VectorScale(e->color, 0.28f, inst.color0); inst.color0[3] = 0.72f;
                VectorScale(e->color, 2.25f, inst.emissive_fade); inst.emissive_fade[3] = blend;
                inst.meta[0] = t * 2.5f; inst.meta[1] = 1.0f / 10.0f; inst.meta[2] = 0.5f + 0.5f * fx_fast_sin(t * 10.0f);
                inst.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, R_FX_TILE_PLASMA_CORE_BASE + f0,
                                                     R_FX_TILE_PLASMA_CORE_BASE + f1,
                                                     R_FX_FLAG_PLASMA_ORB | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_SOFT_DEPTH);
                fx_emit_attached_inst(&inst, depth, inv_far_65535, io_count, max_count);
            } else {
                r_gpu_fx_instance_t inst;
                memset(&inst, 0, sizeof(inst));
                VectorCopy(e->origin, inst.p0_s0); inst.p0_s0[3] = rad;
                VectorScale(e->color, 0.25f, inst.color0); inst.color0[3] = 0.25f;
                VectorScale(e->color, 2.1f, inst.emissive_fade);
                inst.meta[0] = t * 2.5f; inst.meta[1] = 1.0f / 10.0f; inst.meta[2] = 0.25f;
                uint32_t tile = (e->kind == CL_FX_EMITTER_TRAP_VORTEX) ? R_FX_TILE_MUZZLE_PLASMA : R_FX_TILE_GLOW;
                inst.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, tile, tile, R_FX_FLAG_SOFT_DEPTH);
                fx_emit_attached_inst(&inst, depth, inv_far_65535, io_count, max_count);
            }
        } else if (e->cat == FX_EMIT_CAT_LIGHTNING) {
            /* Flickering jagged multi-segment lightning bolt */
            vec3_t delta, u_ax, v_ax;
            VectorSubtract(e->end_pos, e->origin, delta);
            float len = VectorLength(delta);
            if (len < 2.0f) continue;
            vec3_t dir; VectorScale(delta, 1.0f / len, dir);
            fx_make_ortho(dir, u_ax, v_ax);
            int segs = Q_clip((int)(len / 34.0f) + 2, 3, 12);
            uint32_t flicker_seed = (uint32_t)(g_fx.sim_time * 32.0f) ^ (uint32_t)(e->key * 7919);
            vec3_t prev;
            VectorCopy(e->origin, prev);
            const float packed_bolt = R_EnhancedFX_PackMeta(R_FX_MODE_RIBBON_SEGMENT, R_FX_TILE_RIBBON_ARC,
                                                            R_FX_TILE_RIBBON_ARC,
                                                            R_FX_FLAG_PROCEDURAL_BEAM | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
            for (int s = 1; s <= segs; s++) {
                float t = (float)s / (float)segs;
                vec3_t cur;
                VectorMA(e->origin, t * len, dir, cur);
                if (s < segs) {
                    flicker_seed = flicker_seed * 1664525u + 1013904223u;
                    float j1 = ((float)((flicker_seed >> 8) & 0xFFFFu) / 32768.0f - 1.0f) * 9.0f;
                    flicker_seed = flicker_seed * 1664525u + 1013904223u;
                    float j2 = ((float)((flicker_seed >> 8) & 0xFFFFu) / 32768.0f - 1.0f) * 9.0f;
                    VectorMA(cur, j1, u_ax, cur);
                    VectorMA(cur, j2, v_ax, cur);
                }
                vec3_t mid; VectorAvg(prev, cur, mid);
                float seg_r = 0.5f * (fabsf(cur[0] - prev[0]) + fabsf(cur[1] - prev[1]) + fabsf(cur[2] - prev[2])) + 16.0f;
                float depth = 0.0f;
                if (fx_cull_sphere(v, mid, seg_r, &depth)) {
                    r_gpu_fx_instance_t inst;
                    memset(&inst, 0, sizeof(inst));
                    VectorCopy(prev, inst.p0_s0); inst.p0_s0[3] = 3.2f;
                    VectorCopy(cur, inst.p1_s1); inst.p1_s1[3] = 3.2f;
                    VectorScale(e->color, 0.35f, inst.color0); inst.color0[3] = 0.90f;
                    VectorScale(e->color, 2.95f, inst.emissive_fade); inst.emissive_fade[3] = 0.90f;
                    inst.meta[0] = (float)(s - 1); inst.meta[1] = (float)s; inst.meta[2] = 0.2f;
                    inst.meta[3] = packed_bolt;
                    fx_emit_attached_inst(&inst, depth, inv_far_65535, io_count, max_count);
                }
                VectorCopy(cur, prev);
            }
        } else if (e->cat == FX_EMIT_CAT_ENERGY_BEAM) {
            /* Continuous smooth luminous energy / laser / heatbeam / Sunstaff / MPG ribbon */
            vec3_t delta, mid;
            VectorSubtract(e->end_pos, e->origin, delta);
            float len = VectorLength(delta);
            if (len < 2.0f) continue;
            VectorAvg(e->origin, e->end_pos, mid);
            float depth = 0.0f;
            if (fx_cull_sphere(v, mid, len * 0.55f + 16.0f, &depth)) {
                const float hw = e->scale > 0.2f ? e->scale : 3.2f;
                /* Outer glowing energy sheath */
                r_gpu_fx_instance_t inst;
                memset(&inst, 0, sizeof(inst));
                VectorCopy(e->origin, inst.p0_s0); inst.p0_s0[3] = hw;
                VectorCopy(e->end_pos, inst.p1_s1); inst.p1_s1[3] = hw;
                VectorScale(e->color, 0.35f, inst.color0); inst.color0[3] = 0.85f;
                VectorScale(e->color, 2.75f, inst.emissive_fade); inst.emissive_fade[3] = 0.85f;
                inst.meta[0] = g_fx.sim_time * 8.0f;
                inst.meta[1] = g_fx.sim_time * 8.0f + len * 0.025f;
                inst.meta[2] = 0.2f;
                inst.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_RIBBON_SEGMENT, R_FX_TILE_RIBBON_ENERGY,
                                                     R_FX_TILE_RIBBON_ENERGY,
                                                     R_FX_FLAG_PROCEDURAL_BEAM | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                fx_emit_attached_inst(&inst, depth, inv_far_65535, io_count, max_count);
                /* White-hot inner core */
                inst.p0_s0[3] = hw * 0.38f;
                inst.p1_s1[3] = hw * 0.38f;
                VectorSet(inst.emissive_fade, 1.8f + e->color[0] * 1.4f,
                                              1.8f + e->color[1] * 1.4f,
                                              1.8f + e->color[2] * 1.4f);
                fx_emit_attached_inst(&inst, max(depth - 0.5f, 1.0f), inv_far_65535, io_count, max_count);
                /* Optional refractive heat/microwave wake along energy beam */
                if ((e->flags & 1) && cfg->distortion_enabled && g_fx.out_distort &&
                    io_dist_count && *io_dist_count < dist_cap) {
                    r_gpu_fx_distort_instance_t *dst = &g_fx.out_distort[(*io_dist_count)++];
                    VectorCopy(e->origin, dst->p0_s0); dst->p0_s0[3] = hw * 2.2f;
                    VectorCopy(e->end_pos, dst->p1_s1); dst->p1_s1[3] = hw * 2.2f;
                    dst->params[0] = 0.52f;
                    dst->params[1] = 0.25f;
                    dst->params[2] = g_fx.sim_time * 5.0f;
                    dst->params[3] = g_fx.sim_time * 5.0f + len * 0.02f;
                    VectorCopy(e->color, dst->tint_meta);
                    uint32_t dflags = R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_NO_NEAR_FADE |
                                      (cfg->distortion_chromatic ? R_FX_DISTORT_FLAG_CHROMATIC : 0u);
                    dst->tint_meta[3] = R_FxDistortion_PackMeta(R_FX_DISTORT_MODE_RIBBON, 0.72f, 0.72f, dflags);
                }
            }
        } else if (e->cat == FX_EMIT_CAT_BEAM_MUZZLE) {
            /* Multi-layered 3D beam / Thunderbolt / Mjolnir / Sunstaff / Heatbeam muzzle */
            const bool has_view_flags = (e->flags & (CL_FX_MUZZLE_FIRST_PERSON | CL_FX_MUZZLE_THIRD_PERSON)) != 0;
            const bool want_fp = (e->flags & CL_FX_MUZZLE_FIRST_PERSON) &&
                                 (e->owner_view == v->view_index) && !v->is_mirror_subview;
            const bool want_tp = (!has_view_flags) ||
                                 ((e->flags & CL_FX_MUZZLE_THIRD_PERSON) &&
                                  (v->is_mirror_subview || e->owner_view != v->view_index));
            if (!want_fp && !want_tp)
                continue;

            float depth = 8.0f;
            if (!want_fp && !fx_cull_sphere(v, e->origin, 22.0f * e->scale, &depth))
                continue;

            const uint32_t vm = want_fp ? R_FX_FLAG_VIEW_MODEL : 0u;
            const float t = g_fx.sim_time;
            const uint32_t f0 = (uint32_t)(t * 18.0f) & 3u;
            const uint32_t f1 = (f0 + 1u) & 3u;
            const float fblend = (t * 18.0f) - floorf(t * 18.0f);

            /* 1. Swirling plasma or crackling electric muzzle corona */
            r_gpu_fx_instance_t inst;
            memset(&inst, 0, sizeof(inst));
            VectorCopy(e->origin, inst.p0_s0); inst.p0_s0[3] = 7.4f * e->scale;
            VectorScale(e->color, 0.24f, inst.color0); inst.color0[3] = 0.24f;
            VectorScale(e->color, 1.65f, inst.emissive_fade);
            inst.emissive_fade[3] = e->kind ? 0.0f : fblend;
            inst.meta[0] = t * (e->kind ? 4.5f : -7.5f);
            inst.meta[1] = 1.0f / 8.0f;
            inst.meta[2] = 0.2f;
            if (e->kind) {
                inst.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, R_FX_TILE_MUZZLE_PLASMA,
                                                     R_FX_TILE_MUZZLE_PLASMA,
                                                     vm | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
            } else {
                inst.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD,
                                                     R_FX_TILE_ELECTRIC_CORONA_BASE + f0,
                                                     R_FX_TILE_ELECTRIC_CORONA_BASE + f1,
                                                     vm | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
            }
            fx_emit_attached_inst(&inst, depth, inv_far_65535, io_count, max_count);

            /* 2. Crisp bore ignition core (compact so electric tendrils stay sharp under Linear HDR) */
            r_gpu_fx_instance_t core;
            memset(&core, 0, sizeof(core));
            VectorCopy(e->origin, core.p0_s0); core.p0_s0[3] = 2.8f * e->scale;
            VectorSet(core.color0, 0.85f, 0.90f, 1.0f); core.color0[3] = 0.22f;
            VectorSet(core.emissive_fade,
                      0.95f + e->color[0] * 0.95f,
                      0.95f + e->color[1] * 0.95f,
                      0.95f + e->color[2] * 0.95f);
            core.meta[1] = 1.0f / 6.0f;
            core.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, R_FX_TILE_GLOW, R_FX_TILE_GLOW,
                                                 vm | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
            fx_emit_attached_inst(&core, max(depth - 0.25f, 1.0f), inv_far_65535, io_count, max_count);

            /* 3. Two crossed forward-projecting energy muzzle lances along the beam axis */
            for (int c = 0; c < 2; c++) {
                r_gpu_fx_instance_t lance;
                memset(&lance, 0, sizeof(lance));
                VectorCopy(e->origin, lance.p0_s0); lance.p0_s0[3] = 11.5f * e->scale;
                VectorCopy(e->end_pos, lance.p1_s1); lance.p1_s1[3] = 2.6f * e->scale;
                VectorScale(e->color, 0.18f, lance.color0); lance.color0[3] = 0.18f;
                VectorScale(e->color, 1.55f, lance.emissive_fade);
                lance.meta[0] = t * 9.0f + (float)c * 1.5708f;
                lance.meta[1] = 1.0f / 8.0f;
                lance.meta[2] = 0.15f;
                lance.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_AXIS_CARD, R_FX_TILE_MUZZLE_ARC,
                                                      R_FX_TILE_MUZZLE_ARC,
                                                      vm | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                fx_emit_attached_inst(&lance, depth, inv_far_65535, io_count, max_count);
            }
        } else if (e->cat == FX_EMIT_CAT_MUZZLE) {
            if (e->kind == CL_FX_MUZZLE_CO2_PUFF)
                continue; /* CO2 gas puff is purely particle-based, zero fire cards! */
            /* 3D weapon-shaped muzzle flash (cross-axial flame/arc cards + crown + bore core + side jets) */
            const bool want_fp = (e->flags & CL_FX_MUZZLE_FIRST_PERSON) &&
                                 (e->owner_view == v->view_index) && !v->is_mirror_subview;
            const bool want_tp = (e->flags & CL_FX_MUZZLE_THIRD_PERSON) &&
                                 (v->is_mirror_subview || e->owner_view != v->view_index);
            if (!want_fp && !want_tp)
                continue;

            const vec3_t *base_ptr = (want_fp && e->has_view_lock) ? &e->view_origin : &e->origin;
            float age = Q_clipf((g_fx.sim_time - e->birth_time) / max(e->life, 0.01f), 0.0f, 1.0f);
            float fade = (1.0f - age) * (1.0f - age);
            if (fade <= 0.02f)
                continue;

            float depth = 8.0f;
            if (!want_fp && !fx_cull_sphere(v, *base_ptr, 28.0f * e->scale, &depth))
                continue;

            const uint32_t vm_flag = want_fp ? R_FX_FLAG_VIEW_MODEL : 0u;
            const bool is_silenced  = (e->kind == CL_FX_MUZZLE_SILENCED);
            const bool is_lightning = (e->kind == CL_FX_MUZZLE_LIGHTNING);
            const bool is_plasma    = (e->kind == CL_FX_MUZZLE_PLASMA);
            const bool is_laser     = (e->kind == CL_FX_MUZZLE_LASER);
            const bool is_magic     = (e->kind == CL_FX_MUZZLE_MAGIC);
            const bool is_energy    = (e->kind == CL_FX_MUZZLE_BLASTER || e->kind == CL_FX_MUZZLE_RAIL ||
                                       e->kind == CL_FX_MUZZLE_BFG || e->kind == CL_FX_MUZZLE_HEATBEAM ||
                                       e->kind == CL_FX_MUZZLE_DISRUPTOR || e->kind == CL_FX_MUZZLE_RIPPER ||
                                       e->kind == CL_FX_MUZZLE_PHALANX || is_magic || is_lightning ||
                                       is_plasma || is_laser);
            const bool is_triple    = (e->kind == CL_FX_MUZZLE_TRIPLE_SHOTGUN);
            const bool is_twin      = (!is_triple && (e->kind == CL_FX_MUZZLE_SUPER_SHOTGUN ||
                                                      e->kind == CL_FX_MUZZLE_PHALANX ||
                                                      (e->flags & CL_FX_MUZZLE_TWIN) != 0));
            const bool has_vents    = (e->kind == CL_FX_MUZZLE_BULLET ||
                                       e->kind == CL_FX_MUZZLE_NAILGUN ||
                                       e->kind == CL_FX_MUZZLE_LAVA_NAIL);
            const float em_mult     = is_silenced ? 0.45f : (is_lightning ? 0.68f : ((is_plasma || is_magic) ? 0.80f : 1.0f));
            const float len         = is_silenced ? 5.5f :
                                      is_laser ? 17.5f :
                                      (e->kind == CL_FX_MUZZLE_ROCKET || e->kind == CL_FX_MUZZLE_BFG ||
                                       e->kind == CL_FX_MUZZLE_FLAME) ? 16.5f :
                                      is_lightning ? 11.5f :
                                      is_plasma ? 13.5f :
                                      (e->kind == CL_FX_MUZZLE_SHOTGUN || is_twin || is_triple) ? 14.0f :
                                      (e->kind == CL_FX_MUZZLE_NAILGUN || e->kind == CL_FX_MUZZLE_LAVA_NAIL) ? 9.8f :
                                      is_magic ? 12.2f : 11.5f;
            const float hw          = is_silenced ? 2.2f :
                                      is_laser ? 2.9f :
                                      (e->kind == CL_FX_MUZZLE_ROCKET || e->kind == CL_FX_MUZZLE_FLAME) ? 5.4f :
                                      (e->kind == CL_FX_MUZZLE_SHOTGUN || is_twin || is_triple) ? 5.0f :
                                      is_lightning ? 3.5f :
                                      (is_plasma || is_magic) ? 4.2f :
                                      (e->kind == CL_FX_MUZZLE_NAILGUN || e->kind == CL_FX_MUZZLE_LAVA_NAIL) ? 3.2f : 3.8f;
            const int barrels       = is_triple ? 3 : (is_twin ? 2 : 1);
            const float twin_sep    = is_laser ? 3.0f : (e->kind == CL_FX_MUZZLE_SUPER_SHOTGUN ? 1.55f : 2.15f);
            const uint32_t lf0      = (uint32_t)(g_fx.sim_time * 24.0f + (float)(e->seed & 3u)) & 3u;
            const uint32_t lf1      = (lf0 + 1u) & 3u;
            const float lf_blend    = (g_fx.sim_time * 24.0f) - floorf(g_fx.sim_time * 24.0f);

            for (int b = 0; b < barrels; b++) {
                vec3_t bore;
                VectorCopy(*base_ptr, bore);
                if (is_triple) {
                    float side_off = (b == 0 ? -2.0f : (b == 2 ? 2.0f : 0.0f)) * e->scale;
                    VectorMA(bore, side_off, e->right, bore);
                } else if (is_twin) {
                    float side_off = (b == 0 ? -twin_sep : twin_sep) * e->scale;
                    VectorMA(bore, side_off, e->right, bore);
                }
                /* 3 crossed axial flame/arc cards rotated 60 degrees around the barrel axis */
                float base_roll = (float)(e->seed & 255u) * 0.0245f + (float)b * 0.42f;
                for (int c = 0; c < 3; c++) {
                    r_gpu_fx_instance_t card;
                    memset(&card, 0, sizeof(card));
                    VectorCopy(bore, card.p0_s0);
                    card.p0_s0[3] = len * e->scale * (0.75f + 0.35f * (1.0f - age));
                    VectorCopy(e->end_pos, card.p1_s1);
                    card.p1_s1[3] = hw * e->scale;
                    VectorScale(e->color, 0.22f * em_mult, card.color0); card.color0[3] = 0.22f * fade * em_mult;
                    VectorScale(e->color, 2.20f * fade * em_mult, card.emissive_fade);
                    card.meta[0] = base_roll + (float)c * 1.0472f;
                    card.meta[1] = 1.0f / 8.0f;
                    card.meta[2] = age;
                    uint32_t tile = is_energy ? R_FX_TILE_MUZZLE_ARC
                                              : ((c & 1) ? R_FX_TILE_FLAME_JET_B : R_FX_TILE_FLAME_JET);
                    card.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_AXIS_CARD, tile, tile,
                                                         vm_flag | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                    fx_emit_attached_inst(&card, depth, inv_far_65535, io_count, max_count);
                }

                /* Down-the-barrel organic muzzle crown disc (crackling electric corona on lightning) */
                r_gpu_fx_instance_t crown;
                memset(&crown, 0, sizeof(crown));
                VectorMA(bore, 1.5f * e->scale, e->end_pos, crown.p0_s0);
                crown.p0_s0[3] = hw * (is_lightning ? 1.65f : 1.45f) * e->scale;
                VectorCopy(e->end_pos, crown.p1_s1);
                crown.p1_s1[3] = 0.0f; /* free-floating disc mode */
                VectorScale(e->color, 0.25f * em_mult, crown.color0); crown.color0[3] = 0.25f * fade * em_mult;
                VectorScale(e->color, 2.65f * fade * em_mult, crown.emissive_fade);
                crown.emissive_fade[3] = is_lightning ? lf_blend : 0.0f;
                crown.meta[0] = base_roll;
                crown.meta[1] = 1.0f / 8.0f;
                crown.meta[2] = age;
                if (is_lightning) {
                    crown.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_SURFACE_RING,
                                                          R_FX_TILE_ELECTRIC_CORONA_BASE + lf0,
                                                          R_FX_TILE_ELECTRIC_CORONA_BASE + lf1,
                                                          vm_flag | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                } else {
                    uint32_t ctile = is_energy ? R_FX_TILE_MUZZLE_PLASMA
                                               : ((e->seed & 1u) ? R_FX_TILE_FLASH_STAR_B : R_FX_TILE_FLASH_STAR);
                    crown.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_SURFACE_RING, ctile, ctile,
                                                          vm_flag | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                }
                fx_emit_attached_inst(&crown, depth, inv_far_65535, io_count, max_count);

                /* White-hot inner bore ignition core (fast cubic decay for crisp frame-0 punch) */
                if (!is_silenced) {
                    const float core_fade = fade * (1.0f - age);
                    if (core_fade > 0.03f) {
                        r_gpu_fx_instance_t core;
                        memset(&core, 0, sizeof(core));
                        VectorMA(bore, 0.9f * e->scale, e->end_pos, core.p0_s0);
                        core.p0_s0[3] = hw * (is_lightning ? 0.52f : 0.78f) * e->scale;
                        VectorSet(core.color0, 0.95f, 0.96f, 1.0f);
                        core.color0[3] = 0.22f * core_fade * em_mult;
                        VectorSet(core.emissive_fade,
                                  (1.10f + e->color[0] * 1.05f) * core_fade * em_mult,
                                  (1.10f + e->color[1] * 1.05f) * core_fade * em_mult,
                                  (1.10f + e->color[2] * 1.05f) * core_fade * em_mult);
                        core.meta[1] = 1.0f / 6.0f;
                        core.meta[2] = age;
                        core.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, R_FX_TILE_GLOW, R_FX_TILE_GLOW,
                                                             vm_flag | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                        fx_emit_attached_inst(&core, max(depth - 0.25f, 1.0f), inv_far_65535, io_count, max_count);
                    }
                }

                /* Counter-rotating outer energy halo for Lightning, Plasma, and Arcane Magic */
                if ((is_lightning || is_plasma || is_magic) && cfg->quality >= R_FX_QUALITY_MEDIUM) {
                    r_gpu_fx_instance_t halo;
                    memset(&halo, 0, sizeof(halo));
                    VectorMA(bore, 2.4f * e->scale, e->end_pos, halo.p0_s0);
                    halo.p0_s0[3] = hw * 1.40f * e->scale * (0.85f + 0.35f * age);
                    VectorScale(e->color, 0.14f, halo.color0); halo.color0[3] = 0.14f * fade * em_mult;
                    VectorScale(e->color, 1.35f * fade * em_mult, halo.emissive_fade);
                    halo.emissive_fade[3] = is_lightning ? lf_blend : 0.0f;
                    halo.meta[0] = -base_roll - age * 2.4f;
                    halo.meta[1] = 1.0f / 8.0f;
                    halo.meta[2] = age;
                    if (is_lightning) {
                        halo.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD,
                                                             R_FX_TILE_ELECTRIC_CORONA_BASE + lf0,
                                                             R_FX_TILE_ELECTRIC_CORONA_BASE + lf1,
                                                             vm_flag | R_FX_FLAG_FLIPBOOK | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                    } else {
                        halo.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_BILLBOARD, R_FX_TILE_MUZZLE_PLASMA,
                                                             R_FX_TILE_MUZZLE_PLASMA,
                                                             vm_flag | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                    }
                    fx_emit_attached_inst(&halo, depth, inv_far_65535, io_count, max_count);
                }

                /* Compensator angled side jets on machinegun / chaingun / nailguns */
                if (has_vents) {
                    const float vent_len = (e->kind == CL_FX_MUZZLE_BULLET) ? 8.5f : 6.4f;
                    const float vent_hw  = (e->kind == CL_FX_MUZZLE_BULLET) ? 3.2f : 2.3f;
                    for (int s = -1; s <= 1; s += 2) {
                        vec3_t vdir;
                        VectorScale(e->end_pos, 0.35f, vdir);
                        VectorMA(vdir, (float)s * 0.94f, e->right, vdir);
                        VectorNormalize(vdir);
                        r_gpu_fx_instance_t vent;
                        memset(&vent, 0, sizeof(vent));
                        VectorMA(bore, 1.2f * e->scale, e->end_pos, vent.p0_s0);
                        vent.p0_s0[3] = vent_len * e->scale;
                        VectorCopy(vdir, vent.p1_s1);
                        vent.p1_s1[3] = vent_hw * e->scale;
                        VectorScale(e->color, 0.2f * em_mult, vent.color0); vent.color0[3] = 0.22f * fade * em_mult;
                        VectorScale(e->color, 2.3f * fade * em_mult, vent.emissive_fade);
                        vent.meta[0] = base_roll + 0.5f;
                        vent.meta[1] = 1.0f / 6.0f; vent.meta[2] = age;
                        vent.meta[3] = R_EnhancedFX_PackMeta(R_FX_MODE_AXIS_CARD, R_FX_TILE_FLAME_JET,
                                                             R_FX_TILE_FLAME_JET,
                                                             vm_flag | R_FX_FLAG_SOFT_DEPTH | R_FX_FLAG_NO_NEAR_FADE);
                        fx_emit_attached_inst(&vent, depth, inv_far_65535, io_count, max_count);
                    }
                }
            }
        }
    }
}

void CL_EnhancedFX_BuildViewBatch(const r_fx_view_frustum_t *view,
                                  r_fx_frame_batch_t *out_batch)
{
    if (!view || !out_batch)
        return;
    memset(out_batch, 0, sizeof(*out_batch));

    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled)
        return;

    /* Allow PBR blood/paint decals to render even if no particles have initialized g_fx.pool yet */
    if (!g_fx.pool || !g_fx.out_fx || !g_fx.scratch_fx) {
        if ((cfg.gore_enabled || R_BloodDecals_HasPaint()) && R_BloodDecals_GetActiveCount() > 0 &&
            fx_ensure_blood_out_buf()) {
            out_batch->blood_index_count = R_BloodDecals_BuildIndexedBatch(
                view,
                &out_batch->blood_verts,
                &out_batch->blood_vert_count,
                &out_batch->blood_vert_revision,
                g_fx.out_blood_indices,
                R_FX_MAX_BLOOD_INDICES);
            out_batch->blood_indices = g_fx.out_blood_indices;
        }
        return;
    }

    uint32_t fx_count = 0;
    uint32_t dist_count = 0;
    const uint32_t fx_cap = min(cfg.max_particles, g_fx.pool_fx_cap);
    const uint32_t dist_cap = (cfg.distortion_enabled && g_fx.out_distort)
        ? min(cfg.max_distort_instances, (uint32_t)R_FX_MAX_GPU_DISTORT) : 0u;
    const float inv_far_65535 = 65535.0f / max(view->far_z, 64.0f);
    bool has_lit = false;

    /* 1. Pack high-priority zero-lag attached emitters FIRST (muzzle flashes, beams, orbs)
     * so particle floods never drop first-person weapon flashes or active lightning beams. */
    fx_build_attached_emitters(view, &cfg, inv_far_65535, &fx_count, fx_cap, &dist_count, dist_cap);

    /* 2. Pack active continuous ribbon segments */
    const uint32_t rib_scan = min(g_fx.active_ribbon_hwm, g_fx.pool_ribbon_cap);
    for (uint32_t ri = 0; ri < rib_scan && fx_count < fx_cap; ri++) {
        const fx_ribbon_t *r = &g_fx.ribbons[ri];
        if (!r->active || r->count < 2)
            continue;
        const float inv_life = 1.0f / max(r->point_life, 0.01f);
        const float cr = r->color[0] * r->baked[0];
        const float cg = r->color[1] * r->baked[1];
        const float cb = r->color[2] * r->baked[2];
        const float packed_meta = R_EnhancedFX_PackMeta(R_FX_MODE_RIBBON_SEGMENT, r->tile, r->tile, r->flags);
        const bool rib_lit = (r->flags & R_FX_FLAG_LIT) != 0;
        for (uint16_t s = 0; s + 1u < r->count && fx_count < fx_cap; s++) {
            const fx_ribbon_pt_t *p0 = &r->pts[(r->head + s) % FX_RIBBON_MAX_POINTS];
            const fx_ribbon_pt_t *p1 = &r->pts[(r->head + s + 1u) % FX_RIBBON_MAX_POINTS];
            float age0 = Q_clipf((g_fx.sim_time - p0->birth_time) * inv_life, 0.0f, 1.0f);
            float age1 = Q_clipf((g_fx.sim_time - p1->birth_time) * inv_life, 0.0f, 1.0f);
            float a0 = (1.0f - age0) * r->alpha * p0->alpha_scale;
            float a1 = (1.0f - age1) * r->alpha * p1->alpha_scale;
            if (a0 <= 0.004f && a1 <= 0.004f)
                continue;
            vec3_t mid; VectorAvg(p0->pos, p1->pos, mid);
            float w0 = r->half_width * (1.0f + (r->width_end_scale - 1.0f) * age0) * p0->width_scale;
            float w1 = r->half_width * (1.0f + (r->width_end_scale - 1.0f) * age1) * p1->width_scale;
            float seg_half = 0.5f * (fabsf(p1->pos[0] - p0->pos[0]) +
                                     fabsf(p1->pos[1] - p0->pos[1]) +
                                     fabsf(p1->pos[2] - p0->pos[2]));
            float depth = 0.0f;
            if (!fx_cull_sphere(view, mid, max(w0, w1) + seg_half + 12.0f, &depth))
                continue;

            uint32_t idx = fx_count++;
            r_gpu_fx_instance_t *inst = &g_fx.scratch_fx[idx];
            VectorCopy(p0->pos, inst->p0_s0); inst->p0_s0[3] = w0;
            VectorCopy(p1->pos, inst->p1_s1); inst->p1_s1[3] = w1;
            inst->color0[0] = cr;
            inst->color0[1] = cg;
            inst->color0[2] = cb;
            inst->color0[3] = a0;
            float avg_age = 0.5f * (age0 + age1);
            float em_fade = 1.0f - avg_age;
            inst->emissive_fade[0] = r->emissive[0] * em_fade;
            inst->emissive_fade[1] = r->emissive[1] * em_fade;
            inst->emissive_fade[2] = r->emissive[2] * em_fade;
            inst->emissive_fade[3] = a1;
            inst->meta[0] = p0->u_coord;
            inst->meta[1] = p1->u_coord;
            inst->meta[2] = avg_age;
            inst->meta[3] = packed_meta;
            g_fx.sort_a[idx].key = fx_depth_sort_key_inv(depth, inv_far_65535);
            g_fx.sort_a[idx].idx = idx;
            if (rib_lit) has_lit = true;
        }
    }

    /* 3. Frustum cull & pack active SoA particles directly into scratch_fx */
    const fx_particle_pool_t *p = g_fx.pool;
    for (uint32_t i = 0; i < p->count && fx_count < fx_cap; i++) {
        float t = Q_clipf(p->age[i], 0.0f, 1.0f);
        float size = p->size_start[i] + (p->size_end[i] - p->size_start[i]) * t;
        vec3_t pos = { p->pos_x[i], p->pos_y[i], p->pos_z[i] };
        float depth = 0.0f;
        if (!fx_cull_sphere(view, pos, size * 1.35f + 4.0f, &depth))
            continue;

        float alpha = p->alpha_start[i] + (p->alpha_end[i] - p->alpha_start[i]) * t;
        if (p->fade_in_frac[i] > 0.001f && t < p->fade_in_frac[i]) {
            alpha *= t / p->fade_in_frac[i];
        }
        if (alpha <= 0.003f)
            continue;

        const uint16_t flags = p->flags[i];
        uint32_t t0 = p->tile_base[i];
        uint32_t t1 = t0;
        float flip_blend = 0.0f;
        if ((flags & R_FX_FLAG_FLIPBOOK) && p->tile_count[i] > 1u) {
            float ff = t * (float)(p->tile_count[i] - 1u);
            uint32_t fi = (uint32_t)ff;
            if (fi >= p->tile_count[i] - 1u) {
                t0 = p->tile_base[i] + p->tile_count[i] - 1u;
                t1 = t0;
            } else {
                t0 = p->tile_base[i] + fi;
                t1 = t0 + 1u;
                flip_blend = ff - (float)fi;
            }
        }

        const float er = p->emissive_r[i], eg = p->emissive_g[i], eb = p->emissive_b[i];
        float em_scale = 0.0f;
        if (er > 0.0f || eg > 0.0f || eb > 0.0f) {
            float rem = 1.0f - t;
            float dec = p->emissive_decay[i];
            if (dec == 1.0f) em_scale = rem;
            else if (dec == 2.0f) em_scale = rem * rem;
            else em_scale = (rem > 0.0f) ? powf(rem, dec) : 0.0f;
        }

        uint32_t idx = fx_count++;
        r_gpu_fx_instance_t *inst = &g_fx.scratch_fx[idx];
        inst->p0_s0[0] = pos[0]; inst->p0_s0[1] = pos[1]; inst->p0_s0[2] = pos[2]; inst->p0_s0[3] = size;
        if (p->mode[i] == R_FX_MODE_VELOCITY_STRETCH) {
            float ss = p->stretch_scale[i];
            inst->p1_s1[0] = p->vel_x[i] * ss;
            inst->p1_s1[1] = p->vel_y[i] * ss;
            inst->p1_s1[2] = p->vel_z[i] * ss;
            inst->p1_s1[3] = 1.8f;
        } else {
            inst->p1_s1[0] = p->aux_x[i]; inst->p1_s1[1] = p->aux_y[i]; inst->p1_s1[2] = p->aux_z[i];
            inst->p1_s1[3] = 1.0f;
        }
        inst->color0[0] = p->color_r[i] * p->baked_r[i];
        inst->color0[1] = p->color_g[i] * p->baked_g[i];
        inst->color0[2] = p->color_b[i] * p->baked_b[i];
        inst->color0[3] = alpha;
        inst->emissive_fade[0] = er * em_scale;
        inst->emissive_fade[1] = eg * em_scale;
        inst->emissive_fade[2] = eb * em_scale;
        inst->emissive_fade[3] = flip_blend;
        inst->meta[0] = p->roll[i];
        inst->meta[1] = p->inv_softness[i];
        inst->meta[2] = t;
        inst->meta[3] = R_EnhancedFX_PackMeta(p->mode[i], t0, t1, flags);
        g_fx.sort_a[idx].key = fx_depth_sort_key_inv(depth, inv_far_65535);
        g_fx.sort_a[idx].idx = idx;
        if (flags & R_FX_FLAG_LIT) has_lit = true;
    }

    /* 4. O(N) back-to-front 16-bit radix sort into out_fx */
    if (fx_count > 1u) {
        fx_radix_sort16(g_fx.sort_a, g_fx.sort_b, fx_count);
    }
    for (uint32_t i = 0; i < fx_count; i++) {
        g_fx.out_fx[i] = g_fx.scratch_fx[g_fx.sort_a[i].idx];
    }
    out_batch->fx_instances = g_fx.out_fx;
    out_batch->fx_count = fx_count;
    out_batch->has_lit_fx = has_lit;

    /* 5. Pack distortion batch (HWM-bounded; returns 0 when none visible -> 0 scene-copy cost!) */
    if (dist_cap > 0 && g_fx.distort_rings && g_fx.distort_ribbons) {
        const uint32_t dr_scan = min(g_fx.active_distort_ring_hwm, (uint32_t)FX_MAX_DISTORT_RINGS);
        for (uint32_t i = 0; i < dr_scan && dist_count < dist_cap; i++) {
            const fx_distort_ring_t *d = &g_fx.distort_rings[i];
            if (!d->active) continue;
            float age = Q_clipf((g_fx.sim_time - d->birth_time) / max(d->life, 0.01f), 0.0f, 1.0f);
            float rad = d->radius_start + (d->radius_end - d->radius_start) * sqrtf(age);
            float depth = 0.0f;
            if (!fx_cull_sphere(view, d->origin, rad + 4.0f, &depth))
                continue;
            float fade = (1.0f - age) * (1.0f - age);
            r_gpu_fx_distort_instance_t *dst = &g_fx.out_distort[dist_count++];
            VectorCopy(d->origin, dst->p0_s0); dst->p0_s0[3] = rad;
            VectorCopy(d->normal, dst->p1_s1); dst->p1_s1[3] = rad;
            dst->params[0] = d->strength;
            dst->params[1] = age;
            dst->params[2] = d->roll;
            dst->params[3] = d->inv_softness;
            VectorCopy(d->sheen, dst->tint_meta);
            dst->tint_meta[3] = R_FxDistortion_PackMeta(d->mode, fade, fade, d->flags);
        }
        const uint32_t drib_scan = min(g_fx.active_distort_ribbon_hwm, (uint32_t)FX_MAX_DISTORT_RIBBONS);
        for (uint32_t ri = 0; ri < drib_scan && dist_count < dist_cap; ri++) {
            const fx_distort_ribbon_t *r = &g_fx.distort_ribbons[ri];
            if (!r->active || r->count < 2) continue;
            const float inv_life = 1.0f / max(r->point_life, 0.01f);
            for (uint16_t s = 0; s + 1u < r->count && dist_count < dist_cap; s++) {
                const fx_ribbon_pt_t *p0 = &r->pts[(r->head + s) % FX_RIBBON_MAX_POINTS];
                const fx_ribbon_pt_t *p1 = &r->pts[(r->head + s + 1u) % FX_RIBBON_MAX_POINTS];
                float age0 = Q_clipf((g_fx.sim_time - p0->birth_time) * inv_life, 0.0f, 1.0f);
                float age1 = Q_clipf((g_fx.sim_time - p1->birth_time) * inv_life, 0.0f, 1.0f);
                float a0 = (1.0f - age0) * p0->alpha_scale;
                float a1 = (1.0f - age1) * p1->alpha_scale;
                if (a0 <= 0.01f && a1 <= 0.01f) continue;
                vec3_t mid; VectorAvg(p0->pos, p1->pos, mid);
                float w0 = r->half_width * (1.0f + (r->width_end_scale - 1.0f) * age0);
                float w1 = r->half_width * (1.0f + (r->width_end_scale - 1.0f) * age1);
                float seg_half = 0.5f * (fabsf(p1->pos[0] - p0->pos[0]) +
                                         fabsf(p1->pos[1] - p0->pos[1]) +
                                         fabsf(p1->pos[2] - p0->pos[2]));
                float depth = 0.0f;
                if (!fx_cull_sphere(view, mid, max(w0, w1) + seg_half + 12.0f, &depth)) continue;
                r_gpu_fx_distort_instance_t *dst = &g_fx.out_distort[dist_count++];
                VectorCopy(p0->pos, dst->p0_s0); dst->p0_s0[3] = w0;
                VectorCopy(p1->pos, dst->p1_s1); dst->p1_s1[3] = w1;
                dst->params[0] = r->strength;
                dst->params[1] = 0.5f * (age0 + age1);
                dst->params[2] = p0->u_coord;
                dst->params[3] = p1->u_coord;
                VectorCopy(r->sheen, dst->tint_meta);
                dst->tint_meta[3] = R_FxDistortion_PackMeta(R_FX_DISTORT_MODE_RIBBON, a0, a1, r->flags);
            }
        }
    }
    out_batch->distort_instances = g_fx.out_distort;
    out_batch->distort_count = dist_count;

    /* 6. Build culled uint16_t index batch for retained 36B PBR blood/paint vertex arena */
    if ((cfg.gore_enabled || R_BloodDecals_HasPaint()) && R_BloodDecals_GetActiveCount() > 0 &&
        fx_ensure_blood_out_buf()) {
        out_batch->blood_index_count = R_BloodDecals_BuildIndexedBatch(
            view,
            &out_batch->blood_verts,
            &out_batch->blood_vert_count,
            &out_batch->blood_vert_revision,
            g_fx.out_blood_indices,
            R_FX_MAX_BLOOD_INDICES);
        out_batch->blood_indices = g_fx.out_blood_indices;
    }
}
