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
 * REND-22: Retained-Geometry PBR Wet-Blood Decal Engine.
 *
 * Architectural highlights:
 *   - 36-byte packed static vertex format (55% smaller than 80 B) stored in a
 *     retained FIFO vertex arena (zero per-frame CPU vertex rebuild; zero GPU
 *     vertex upload on steady frames when blood_vert_revision is unchanged).
 *   - L1-cache-resident SoA hot culling arrays (~56 B/decal) scanned per view
 *     with O(1) BSP PVS cluster rejection, CPU backface culling, frustum sphere
 *     culling, and sub-pixel distance LOD culling.
 *   - Per-frame output streams only painter-ordered uint16_t triangle indices
 *     (6 bytes/triangle vs 240 bytes/triangle unindexed).
 *   - 512-bucket open-chained 3D spatial hash (32u cells) providing O(1)
 *     map-wide coalescing, overdraw capping, and floor-pool re-wetting/feeding
 *     without shrink-popping already-expanded pools or drips.
 */

#include "renderer/decals.h"
#include "renderer/enhanced_fx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define R_BLOOD_DECAL_HARD_CAP   1536u
#define R_BLOOD_HASH_BUCKETS     512u
#define R_BLOOD_HASH_MASK        (R_BLOOD_HASH_BUCKETS - 1u)
#define R_BLOOD_HASH_CELL_INV    (1.0f / 32.0f)
#define R_BLOOD_SLOT_NONE        0xFFFFu
#define R_BLOOD_LIFE_MAX_SEC     600.0f

typedef struct {
    uint8_t tile_base;
    uint8_t variants;
    float   ru_min, ru_max;
    float   rv_min, rv_max;
    float   alpha;
} r_blood_style_def_t;

static const r_blood_style_def_t k_blood_styles[R_BLOOD_DECAL_STYLE_COUNT] = {
    /* BURST */   {  0u, 4u, 10.5f, 17.0f, 10.5f, 17.0f, 0.92f },
    /* STREAK */  {  4u, 3u, 16.0f, 25.5f,  8.0f, 13.0f, 0.90f },
    /* DRIP */    {  7u, 3u, 10.5f, 16.5f, 18.0f, 28.0f, 0.94f },
    /* POOL */    { 10u, 3u, 20.0f, 32.0f, 20.0f, 32.0f, 0.95f },
    /* DROPLET */ { 13u, 2u,  5.0f,  9.5f,  5.0f,  9.5f, 0.88f },
    /* SKID */    { 15u, 1u, 15.0f, 23.5f,  7.5f, 12.0f, 0.90f },
};

typedef struct {
    const bsp_t            *world;
    uint32_t                world_generation;

    /* Single contiguous backing allocation for all SoA hot arrays */
    void                   *soa_slab;
    float                  *center_x;
    float                  *center_y;
    float                  *center_z;
    float                  *cull_radius;
    float                  *normal_x;
    float                  *normal_y;
    float                  *normal_z;
    float                  *spawn_time;
    float                  *lifetime;
    float                  *alpha;
    float                  *wet_boost;
    uint32_t               *generation;
    int16_t                *leaf_cluster;
    uint16_t               *vert_offset;
    uint16_t               *hash_bucket;
    uint16_t               *hash_prev;
    uint16_t               *hash_next;
    uint8_t                *vert_count;
    uint8_t                *style;
    uint8_t                *flags;

    uint32_t                capacity;
    uint32_t                head;        /* Next write slot in [0, capacity) */
    uint32_t                tail;        /* Oldest live slot in [0, capacity) */
    uint32_t                count;       /* Live entries in [tail .. head) */
    uint32_t                paint_count;
    uint32_t                paint_generation;

    /* Retained GPU-ready 36B FIFO vertex arena */
    r_blood_decal_vertex_t *vert_arena;
    uint32_t                vert_cap;
    uint32_t                vert_head;
    uint32_t                vert_high_water;
    uint32_t                vert_revision;

    /* 512-bucket open-chained 3D spatial hash for O(1) map-wide coalescing */
    uint16_t                hash_heads[R_BLOOD_HASH_BUCKETS];

    uint32_t                rng;
} r_blood_engine_t;

static r_blood_engine_t          r_blood;
static r_blood_sky_exposure_fn_t r_blood_sky_exposure_hook = NULL;

/* ---- Deterministic RNG & Packing Helpers ---- */

static inline float blood_rand01(void)
{
    uint32_t x = r_blood.rng ? r_blood.rng : 0x51A7B3C9u;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    r_blood.rng = x;
    return (float)(x >> 8u) * (1.0f / 16777216.0f);
}

static inline uint32_t blood_hash_cell(int32_t cx, int32_t cy, int32_t cz)
{
    return ((uint32_t)cx * 73856093u ^
            (uint32_t)cy * 19349663u ^
            (uint32_t)cz * 83492791u) & R_BLOOD_HASH_MASK;
}

static inline int8_t blood_pack_snorm8(float v)
{
    int iv = (int)lroundf(Q_clipf(v, -1.0f, 1.0f) * 127.0f);
    if (iv < -127) iv = -127;
    if (iv >  127) iv =  127;
    return (int8_t)iv;
}

static inline uint8_t blood_pack_unorm8(float v)
{
    int iv = (int)(Q_clipf(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    if (iv <   0) iv =   0;
    if (iv > 255) iv = 255;
    return (uint8_t)iv;
}

static inline uint16_t blood_pack_unorm16(float v)
{
    int iv = (int)(Q_clipf(v, 0.0f, 1.0f) * 65535.0f + 0.5f);
    if (iv <     0) iv =     0;
    if (iv > 65535) iv = 65535;
    return (uint16_t)iv;
}

static inline uint16_t blood_pack_life_u16(float life_sec)
{
    if (life_sec <= 0.0f)
        return 0u; /* 0 => persistent until evicted */
    float norm = Q_clipf(life_sec * (1.0f / R_BLOOD_LIFE_MAX_SEC), 0.0f, 1.0f);
    int iv = (int)(norm * 65535.0f + 0.5f);
    if (iv <     1) iv =     1;
    if (iv > 65535) iv = 65535;
    return (uint16_t)iv;
}

static inline void blood_bump_revision(void)
{
    r_blood.vert_revision++;
    if (r_blood.vert_revision == 0u)
        r_blood.vert_revision = 1u;
}

static inline const mleaf_t *blood_point_leaf(const mnode_t *node, const vec3_t p)
{
    if (!node)
        return NULL;
    while (node->plane) {
        const cplane_t *pl = node->plane;
        float d = (pl->type < 3) ? (p[pl->type] - pl->dist)
                                 : (DotProduct(p, pl->normal) - pl->dist);
        node = node->children[d < 0.0f ? 1 : 0];
        if (!node)
            return NULL;
    }
    return (const mleaf_t *)node;
}

/* ---- Spatial Hash Link / Unlink ---- */

static void blood_hash_reset(void)
{
    for (uint32_t i = 0; i < R_BLOOD_HASH_BUCKETS; i++)
        r_blood.hash_heads[i] = R_BLOOD_SLOT_NONE;
}

static void blood_hash_unlink(uint32_t slot)
{
    if (!r_blood.hash_bucket || slot >= r_blood.capacity)
        return;
    uint16_t b = r_blood.hash_bucket[slot];
    if (b == R_BLOOD_SLOT_NONE)
        return;
    uint16_t prev = r_blood.hash_prev[slot];
    uint16_t next = r_blood.hash_next[slot];
    if (prev != R_BLOOD_SLOT_NONE)
        r_blood.hash_next[prev] = next;
    else
        r_blood.hash_heads[b] = next;
    if (next != R_BLOOD_SLOT_NONE)
        r_blood.hash_prev[next] = prev;
    r_blood.hash_bucket[slot] = R_BLOOD_SLOT_NONE;
    r_blood.hash_prev[slot] = R_BLOOD_SLOT_NONE;
    r_blood.hash_next[slot] = R_BLOOD_SLOT_NONE;
}

static void blood_hash_link(uint32_t slot, const vec3_t pos)
{
    int32_t cx = (int32_t)floorf(pos[0] * R_BLOOD_HASH_CELL_INV);
    int32_t cy = (int32_t)floorf(pos[1] * R_BLOOD_HASH_CELL_INV);
    int32_t cz = (int32_t)floorf(pos[2] * R_BLOOD_HASH_CELL_INV);
    uint16_t b = (uint16_t)blood_hash_cell(cx, cy, cz);
    uint16_t old_head = r_blood.hash_heads[b];
    r_blood.hash_bucket[slot] = b;
    r_blood.hash_prev[slot] = R_BLOOD_SLOT_NONE;
    r_blood.hash_next[slot] = old_head;
    if (old_head != R_BLOOD_SLOT_NONE)
        r_blood.hash_prev[old_head] = (uint16_t)slot;
    r_blood.hash_heads[b] = (uint16_t)slot;
}

/* ---- Allocation, Eviction & FIFO Vertex Arena ---- */

static size_t blood_align_up(size_t v, size_t align)
{
    return (v + (align - 1u)) & ~(align - 1u);
}

static void blood_free_storage(void)
{
    free(r_blood.soa_slab);
    free(r_blood.vert_arena);
    r_blood.soa_slab = NULL;
    r_blood.vert_arena = NULL;
    r_blood.center_x = NULL; r_blood.center_y = NULL; r_blood.center_z = NULL;
    r_blood.cull_radius = NULL;
    r_blood.normal_x = NULL; r_blood.normal_y = NULL; r_blood.normal_z = NULL;
    r_blood.spawn_time = NULL; r_blood.lifetime = NULL;
    r_blood.alpha = NULL; r_blood.wet_boost = NULL;
    r_blood.generation = NULL; r_blood.leaf_cluster = NULL;
    r_blood.vert_offset = NULL;
    r_blood.hash_bucket = NULL; r_blood.hash_prev = NULL; r_blood.hash_next = NULL;
    r_blood.vert_count = NULL; r_blood.style = NULL; r_blood.flags = NULL;
    r_blood.capacity = 0;
    r_blood.head = 0;
    r_blood.tail = 0;
    r_blood.count = 0;
    r_blood.paint_count = 0;
    r_blood.vert_cap = 0;
    r_blood.vert_head = 0;
    r_blood.vert_high_water = 0;
    blood_hash_reset();
    blood_bump_revision();
}

static void blood_ensure_capacity(uint32_t cap)
{
    if (cap > R_BLOOD_DECAL_HARD_CAP)
        cap = R_BLOOD_DECAL_HARD_CAP;
    if (cap == r_blood.capacity && r_blood.soa_slab && r_blood.vert_arena)
        return;

    blood_free_storage();
    if (cap == 0u)
        return;

    /* Allocate all SoA hot arrays in one cache-aligned contiguous slab */
    size_t off = 0;
    const size_t f_bytes  = blood_align_up((size_t)cap * sizeof(float), 16u);
    const size_t u32_bytes = blood_align_up((size_t)cap * sizeof(uint32_t), 16u);
    const size_t u16_bytes = blood_align_up((size_t)cap * sizeof(uint16_t), 16u);
    const size_t u8_bytes  = blood_align_up((size_t)cap * sizeof(uint8_t), 16u);

    const size_t total_slab = f_bytes * 11u + u32_bytes * 1u + u16_bytes * 5u + u8_bytes * 3u;
    byte *slab = (byte *)calloc(1, total_slab);
    const uint32_t vcap = min(max(cap * 10u, 2048u), (uint32_t)R_FX_MAX_BLOOD_VERTICES);
    r_blood_decal_vertex_t *varena = (r_blood_decal_vertex_t *)calloc(vcap, sizeof(*varena));
    if (!slab || !varena) {
        free(slab);
        free(varena);
        return;
    }

    r_blood.soa_slab = slab;
    r_blood.center_x     = (float *)(slab + off); off += f_bytes;
    r_blood.center_y     = (float *)(slab + off); off += f_bytes;
    r_blood.center_z     = (float *)(slab + off); off += f_bytes;
    r_blood.cull_radius  = (float *)(slab + off); off += f_bytes;
    r_blood.normal_x     = (float *)(slab + off); off += f_bytes;
    r_blood.normal_y     = (float *)(slab + off); off += f_bytes;
    r_blood.normal_z     = (float *)(slab + off); off += f_bytes;
    r_blood.spawn_time   = (float *)(slab + off); off += f_bytes;
    r_blood.lifetime     = (float *)(slab + off); off += f_bytes;
    r_blood.alpha        = (float *)(slab + off); off += f_bytes;
    r_blood.wet_boost    = (float *)(slab + off); off += f_bytes;
    r_blood.generation   = (uint32_t *)(slab + off); off += u32_bytes;
    r_blood.leaf_cluster = (int16_t *)(slab + off); off += u16_bytes;
    r_blood.vert_offset  = (uint16_t *)(slab + off); off += u16_bytes;
    r_blood.hash_bucket  = (uint16_t *)(slab + off); off += u16_bytes;
    r_blood.hash_prev    = (uint16_t *)(slab + off); off += u16_bytes;
    r_blood.hash_next    = (uint16_t *)(slab + off); off += u16_bytes;
    r_blood.vert_count   = (uint8_t *)(slab + off); off += u8_bytes;
    r_blood.style        = (uint8_t *)(slab + off); off += u8_bytes;
    r_blood.flags        = (uint8_t *)(slab + off); off += u8_bytes;
    (void)off;

    for (uint32_t i = 0; i < cap; i++) {
        r_blood.hash_bucket[i] = R_BLOOD_SLOT_NONE;
        r_blood.hash_prev[i]   = R_BLOOD_SLOT_NONE;
        r_blood.hash_next[i]   = R_BLOOD_SLOT_NONE;
        r_blood.leaf_cluster[i] = -1;
    }

    r_blood.vert_arena = varena;
    r_blood.vert_cap = vcap;
    r_blood.capacity = cap;
    r_blood.head = 0;
    r_blood.tail = 0;
    r_blood.count = 0;
    r_blood.paint_count = 0;
    r_blood.vert_head = 0;
    r_blood.vert_high_water = 0;
    blood_hash_reset();
    blood_bump_revision();
}

static void blood_evict_tail_one(void)
{
    if (r_blood.count == 0u || !r_blood.capacity)
        return;
    uint32_t s = r_blood.tail;
    blood_hash_unlink(s);
    if (r_blood.generation[s] == r_blood.world_generation &&
        r_blood.vert_count[s] >= 3u &&
        (r_blood.flags[s] & R_BLOOD_FLAG_PAINT) &&
        r_blood.paint_count > 0u) {
        r_blood.paint_count--;
    }
    r_blood.generation[s] = 0u;
    r_blood.vert_count[s] = 0u;
    r_blood.flags[s] = 0u;
    r_blood.tail = (r_blood.tail + 1u) % r_blood.capacity;
    r_blood.count--;
}

static bool blood_alloc_slot_and_verts(uint32_t nv, uint32_t *out_slot, uint16_t *out_voff)
{
    if (!r_blood.soa_slab || !r_blood.vert_arena || nv < 3u || nv > R_DECAL_MAX_VERTS_PER_POLY ||
        nv > r_blood.vert_cap) {
        return false;
    }

    /* Evict oldest decal if ring buffer is full */
    if (r_blood.count >= r_blood.capacity)
        blood_evict_tail_one();

    /* Wrap FIFO vertex arena cleanly when remaining tail space is insufficient */
    uint32_t vstart = r_blood.vert_head;
    if (vstart + nv > r_blood.vert_cap) {
        /* Evict any oldest decals that still reside in [vstart, vert_cap) before wrapping */
        while (r_blood.count > 0u) {
            uint32_t ts = r_blood.tail;
            uint32_t tv0 = r_blood.vert_offset[ts];
            uint32_t tv1 = tv0 + r_blood.vert_count[ts];
            if (r_blood.vert_count[ts] == 0u || tv1 > vstart)
                blood_evict_tail_one();
            else
                break;
        }
        vstart = 0u;
    }

    /* Evict any oldest decals whose retained vertices overlap [vstart, vstart + nv) */
    uint32_t vend = vstart + nv;
    while (r_blood.count > 0u) {
        uint32_t ts = r_blood.tail;
        if (r_blood.vert_count[ts] == 0u) {
            blood_evict_tail_one();
            continue;
        }
        uint32_t tv0 = r_blood.vert_offset[ts];
        uint32_t tv1 = tv0 + r_blood.vert_count[ts];
        if (tv0 < vend && tv1 > vstart)
            blood_evict_tail_one();
        else
            break;
    }

    uint32_t slot = r_blood.head;
    r_blood.head = (r_blood.head + 1u) % r_blood.capacity;
    r_blood.count++;

    r_blood.vert_head = vend;
    if (vend > r_blood.vert_high_water)
        r_blood.vert_high_water = vend;

    *out_slot = slot;
    *out_voff = (uint16_t)vstart;
    return true;
}

/* ---- In-Place Coalesce & Pool Feeding (Zero Shrink-Pop!) ---- */

static void blood_rewet_slot_inplace(uint32_t slot, float now_time, float cfg_lifetime,
                                     float alpha_add, float wet_add)
{
    const uint8_t st = r_blood.style[slot];
    /* Preserve expansion progress on already-grown pools & drips so re-wetting
     * never snaps an existing puddle back to a tiny dot and re-grows it! */
    const float expand_floor = (st == R_BLOOD_DECAL_POOL) ? 2.6f :
                               (st == R_BLOOD_DECAL_DRIP) ? 4.2f : 0.14f;
    float cur_age = now_time - r_blood.spawn_time[slot];
    float new_spawn = r_blood.spawn_time[slot];
    if (cur_age > expand_floor) {
        new_spawn = now_time - expand_floor;
    }
    float new_age = max(now_time - new_spawn, 0.0f);
    float new_life = min(R_BLOOD_LIFE_MAX_SEC, max(r_blood.lifetime[slot], new_age + cfg_lifetime));
    float new_alpha = min(r_blood.alpha[slot] + alpha_add, 0.97f);
    float new_wet = min(r_blood.wet_boost[slot] + wet_add, 1.0f);

    r_blood.spawn_time[slot] = new_spawn;
    r_blood.lifetime[slot] = new_life;
    r_blood.alpha[slot] = new_alpha;
    r_blood.wet_boost[slot] = new_wet;

    const uint16_t voff = r_blood.vert_offset[slot];
    const uint8_t vcnt = r_blood.vert_count[slot];
    const uint16_t life_u16 = blood_pack_life_u16(new_life);
    const int8_t wet_i8 = blood_pack_snorm8(new_wet);
    const uint8_t alpha_u8 = blood_pack_unorm8(new_alpha);

    if (r_blood.vert_arena && (uint32_t)voff + (uint32_t)vcnt <= r_blood.vert_cap) {
        r_blood_decal_vertex_t *v = &r_blood.vert_arena[voff];
        for (uint8_t k = 0; k < vcnt; k++) {
            v[k].pos_spawn[3] = new_spawn;
            v[k].uv_life_meta[2] = life_u16;
            v[k].tangent_wet[3] = wet_i8;
            v[k].light_alpha[3] = alpha_u8;
        }
        blood_bump_revision();
    }
}

static bool blood_spatial_try_coalesce(const vec3_t origin, const vec3_t normal,
                                       r_blood_decal_style_t style, uint32_t flags,
                                       float now_time, float cfg_lifetime)
{
    if (r_blood.count == 0u || !r_blood.soa_slab)
        return false;

    const uint32_t type_mask = R_BLOOD_FLAG_GREEN | R_BLOOD_FLAG_PAINT;
    const uint32_t req_type = flags & type_mask;
    const bool is_floor_like = (normal[2] > 0.55f);
    const float min_sep = (style == R_BLOOD_DECAL_POOL) ? 20.0f :
                          (style == R_BLOOD_DECAL_DRIP) ? 9.5f : 8.5f;
    const float min_sep2 = min_sep * min_sep;
    const float pool_feed_r2 = 22.0f * 22.0f;

    /* 2x2x2 rounded cell neighborhood covers every point within 16u with only 8 bucket walks */
    const int32_t bx0 = (int32_t)floorf(origin[0] * R_BLOOD_HASH_CELL_INV - 0.5f);
    const int32_t by0 = (int32_t)floorf(origin[1] * R_BLOOD_HASH_CELL_INV - 0.5f);
    const int32_t bz0 = (int32_t)floorf(origin[2] * R_BLOOD_HASH_CELL_INV - 0.5f);

    uint32_t nearby_same = 0u;
    uint32_t closest_same = R_BLOOD_SLOT_NONE;
    float closest_same_d2 = min_sep2;

    uint32_t feed_pool_slot = R_BLOOD_SLOT_NONE;
    float feed_pool_d2 = pool_feed_r2;

    for (int32_t dz = 0; dz <= 1; dz++) {
        for (int32_t dy = 0; dy <= 1; dy++) {
            for (int32_t dx = 0; dx <= 1; dx++) {
                uint32_t b = blood_hash_cell(bx0 + dx, by0 + dy, bz0 + dz);
                uint16_t s = r_blood.hash_heads[b];
                uint32_t guard = 0u;
                while (s != R_BLOOD_SLOT_NONE && guard++ < 64u) {
                    uint16_t next_s = r_blood.hash_next[s];
                    if (r_blood.generation[s] == r_blood.world_generation &&
                        r_blood.vert_count[s] >= 3u &&
                        (r_blood.flags[s] & type_mask) == req_type) {
                        float age = now_time - r_blood.spawn_time[s];
                        if (r_blood.lifetime[s] <= 0.0f || age < r_blood.lifetime[s]) {
                            float ndot = r_blood.normal_x[s] * normal[0] +
                                         r_blood.normal_y[s] * normal[1] +
                                         r_blood.normal_z[s] * normal[2];
                            if (ndot >= 0.90f) {
                                float ex = origin[0] - r_blood.center_x[s];
                                float ey = origin[1] - r_blood.center_y[s];
                                float ez = origin[2] - r_blood.center_z[s];
                                float d2 = ex * ex + ey * ey + ez * ez;

                                /* Floor droplets & bursts landing inside a floor pool feed & re-wet it */
                                if (is_floor_like &&
                                    (style == R_BLOOD_DECAL_DROPLET || style == R_BLOOD_DECAL_BURST) &&
                                    r_blood.style[s] == R_BLOOD_DECAL_POOL &&
                                    d2 < feed_pool_d2) {
                                    feed_pool_d2 = d2;
                                    feed_pool_slot = s;
                                }

                                if (((style == R_BLOOD_DECAL_POOL) == (r_blood.style[s] == R_BLOOD_DECAL_POOL)) &&
                                    d2 < min_sep2) {
                                    nearby_same++;
                                    if (d2 <= closest_same_d2) {
                                        closest_same_d2 = d2;
                                        closest_same = s;
                                    }
                                }
                            }
                        }
                    }
                    s = next_s;
                }
            }
        }
    }

    /* Ceiling drops landing inside a floor pool directly feed & re-wet the puddle */
    if (feed_pool_slot != R_BLOOD_SLOT_NONE) {
        blood_rewet_slot_inplace(feed_pool_slot, now_time, cfg_lifetime, 0.05f, 0.35f);
        return true;
    }

    /* Allow up to 2 overlapping spatters for organic layering; coalesce 3rd+ into a re-wet refresh */
    if (nearby_same >= 2u && closest_same != R_BLOOD_SLOT_NONE) {
        blood_rewet_slot_inplace(closest_same, now_time, cfg_lifetime, 0.08f, 0.40f);
        return true;
    }

    return false;
}

/* ---- Public Lifecycle & Hooks ---- */

void R_BloodDecals_SetSkyExposureHook(r_blood_sky_exposure_fn_t fn)
{
    r_blood_sky_exposure_hook = fn;
}

void R_BloodDecals_SetWorld(const bsp_t *bsp, uint32_t world_generation)
{
    r_blood.world = bsp;
    r_blood.world_generation = world_generation;
    R_BloodDecals_Clear();
}

void R_BloodDecals_Clear(void)
{
    if (r_blood.soa_slab && r_blood.capacity > 0u) {
        for (uint32_t i = 0; i < r_blood.capacity; i++) {
            r_blood.generation[i] = 0u;
            r_blood.vert_count[i] = 0u;
            r_blood.flags[i] = 0u;
            r_blood.hash_bucket[i] = R_BLOOD_SLOT_NONE;
            r_blood.hash_prev[i] = R_BLOOD_SLOT_NONE;
            r_blood.hash_next[i] = R_BLOOD_SLOT_NONE;
            r_blood.leaf_cluster[i] = -1;
        }
    }
    blood_hash_reset();
    r_blood.head = 0u;
    r_blood.tail = 0u;
    r_blood.count = 0u;
    r_blood.paint_count = 0u;
    r_blood.vert_head = 0u;
    r_blood.vert_high_water = 0u;
    blood_bump_revision();
    if (!R_EnhancedFX_IsEnabled())
        blood_free_storage();
}

void R_BloodDecals_ClearBloodOnly(void)
{
    if (!r_blood.soa_slab || r_blood.count == 0u)
        return;
    const uint32_t cap = r_blood.capacity;
    uint32_t paint_kept = 0u;
    for (uint32_t i = 0; i < r_blood.count; i++) {
        uint32_t slot = (r_blood.tail + i) % cap;
        if (r_blood.generation[slot] == r_blood.world_generation && r_blood.vert_count[slot] >= 3u) {
            if (r_blood.flags[slot] & R_BLOOD_FLAG_PAINT) {
                paint_kept++;
            } else {
                blood_hash_unlink(slot);
                r_blood.vert_count[slot] = 0u;
                r_blood.generation[slot] = 0u;
                r_blood.flags[slot] = 0u;
            }
        }
    }
    r_blood.paint_count = paint_kept;
    if (paint_kept == 0u) {
        r_blood.head = 0u;
        r_blood.tail = 0u;
        r_blood.count = 0u;
        r_blood.vert_head = 0u;
        r_blood.vert_high_water = 0u;
    }
    blood_bump_revision();
}

uint32_t R_BloodDecals_GetActiveCount(void)
{
    return r_blood.count;
}

uint32_t R_BloodDecals_GetVertexArenaCount(void)
{
    return r_blood.vert_high_water;
}

bool R_BloodDecals_HasPaint(void)
{
    return r_blood.paint_count > 0u &&
           r_blood.count > 0u &&
           r_blood.paint_generation == r_blood.world_generation;
}

/* ---- Per-Vertex Exact BSP Face Lightmap Sampling ---- */

static void blood_read_luxel_rgb(const mface_t *face, int idx, vec3_t out)
{
    if (face->lightmap_hdr) {
        uint32_t v = face->lightmap_hdr[idx];
        int exp = (int)((v >> 27) & 31u) - 15 - 9;
        float sc = ldexpf(1.0f, exp);
        out[0] = Q_clipf((float)(v & 0x1ffu) * sc, 0.0f, 2.0f);
        out[1] = Q_clipf((float)((v >> 9) & 0x1ffu) * sc, 0.0f, 2.0f);
        out[2] = Q_clipf((float)((v >> 18) & 0x1ffu) * sc, 0.0f, 2.0f);
        return;
    }
    const byte *rgb = face->lightmap + (size_t)idx * 3u;
    out[0] = (float)rgb[0] * (1.0f / 255.0f);
    out[1] = (float)rgb[1] * (1.0f / 255.0f);
    out[2] = (float)rgb[2] * (1.0f / 255.0f);
}

static bool blood_sample_face_lightmap(const mface_t *face, const vec3_t pos, vec3_t out_rgb)
{
    if (!face || (!face->lightmap && !face->lightmap_hdr) ||
        face->lm_width < 1u || face->lm_height < 1u) {
        return false;
    }
    const int smax = (int)face->lm_width;
    const int tmax = (int)face->lm_height;
    float s = DotProduct(pos, face->lm_axis[0]) + face->lm_offset[0];
    float t = DotProduct(pos, face->lm_axis[1]) + face->lm_offset[1];
    if (!isfinite(s) || !isfinite(t))
        return false;
    s = Q_clipf(s, 0.0f, (float)(smax - 1));
    t = Q_clipf(t, 0.0f, (float)(tmax - 1));

    const int s0 = (int)floorf(s);
    const int t0 = (int)floorf(t);
    const int s1 = min(s0 + 1, smax - 1);
    const int t1 = min(t0 + 1, tmax - 1);
    const float fu = s - (float)s0;
    const float fv = t - (float)t0;
    const float w00 = (1.0f - fu) * (1.0f - fv);
    const float w10 = fu * (1.0f - fv);
    const float w11 = fu * fv;
    const float w01 = (1.0f - fu) * fv;

    vec3_t c00, c10, c11, c01;
    blood_read_luxel_rgb(face, t0 * smax + s0, c00);
    blood_read_luxel_rgb(face, t0 * smax + s1, c10);
    blood_read_luxel_rgb(face, t1 * smax + s1, c11);
    blood_read_luxel_rgb(face, t1 * smax + s0, c01);

    out_rgb[0] = Q_clipf(w00 * c00[0] + w10 * c10[0] + w11 * c11[0] + w01 * c01[0], 0.02f, 1.5f);
    out_rgb[1] = Q_clipf(w00 * c00[1] + w10 * c10[1] + w11 * c11[1] + w01 * c01[1], 0.02f, 1.5f);
    out_rgb[2] = Q_clipf(w00 * c00[2] + w10 * c10[2] + w11 * c11[2] + w01 * c01[2], 0.02f, 1.5f);
    return true;
}

/* ---- BSP Face Collection & Clipping into Retained Arena ---- */

static void blood_collect_node_faces(const bsp_t *bsp, const mnode_t *node,
                                     const vec3_t origin, const vec3_t normal,
                                     const vec3_t tan_u, const vec3_t bitan_v,
                                     float ru, float rv, uint8_t tile,
                                     r_blood_decal_style_t style, uint32_t flags,
                                     float alpha, float now_time, float lifetime,
                                     float blood_tile_dim, int16_t origin_cluster,
                                     const vec3_t baked_light, int *emitted,
                                     int emitted_faces[6])
{
    if (!node || *emitted >= 6)
        return;

    const float max_r = max(ru, rv);
    if (!node->plane) {
        const mleaf_t *leaf = (const mleaf_t *)node;
        if (!leaf->firstleafface || leaf->numleaffaces <= 0)
            return;

        const float pad = max_r + 4.0f;
        for (int i = 0; i < leaf->numleaffaces && *emitted < 6; i++) {
            const mface_t *face = leaf->firstleafface[i];
            if (!R_Decals_FaceEligible(face))
                continue;

            int face_idx = (int)(face - bsp->faces);
            if (face_idx < 0 || face_idx >= bsp->numfaces)
                continue;

            /* Deduplicate BSP faces spanning multiple leaves BEFORE vertex extraction */
            bool dup = false;
            for (int k = 0; k < *emitted; k++) {
                if (emitted_faces[k] == face_idx) {
                    dup = true;
                    break;
                }
            }
            if (dup)
                continue;

            /* Fast plane alignment & distance cull BEFORE extracting vertices */
            vec3_t fn;
            float fd;
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorNegate(face->plane->normal, fn);
                fd = -face->plane->dist;
            } else {
                VectorCopy(face->plane->normal, fn);
                fd = face->plane->dist;
            }
            if (DotProduct(fn, normal) < 0.25f)
                continue;
            const float plane_delta = DotProduct(origin, fn) - fd;
            if (fabsf(plane_delta) > max_r * 0.75f + 2.5f)
                continue;

            vec3_t face_verts[64];
            if (face->numsurfedges > (int)q_countof(face_verts))
                continue;

            /* Extract vertices and compute face AABB simultaneously for rapid rejection */
            vec3_t fmin = {  1e9f,  1e9f,  1e9f };
            vec3_t fmax = { -1e9f, -1e9f, -1e9f };
            bool ok = true;
            for (int v = 0; v < face->numsurfedges; v++) {
                const msurfedge_t *se = &face->firstsurfedge[v];
                if ((int)se->edge >= bsp->numedges) { ok = false; break; }
                uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                if ((int)vidx >= bsp->numvertices) { ok = false; break; }
                const vec_t *pt = bsp->vertices[vidx].point;
                VectorCopy(pt, face_verts[v]);
                if (pt[0] < fmin[0]) fmin[0] = pt[0];
                if (pt[1] < fmin[1]) fmin[1] = pt[1];
                if (pt[2] < fmin[2]) fmin[2] = pt[2];
                if (pt[0] > fmax[0]) fmax[0] = pt[0];
                if (pt[1] > fmax[1]) fmax[1] = pt[1];
                if (pt[2] > fmax[2]) fmax[2] = pt[2];
            }
            if (!ok)
                continue;

            if (fmax[0] < origin[0] - pad || fmin[0] > origin[0] + pad ||
                fmax[1] < origin[1] - pad || fmin[1] > origin[1] + pad ||
                fmax[2] < origin[2] - pad || fmin[2] > origin[2] + pad) {
                continue;
            }

            vec3_t clipped_pos[R_DECAL_MAX_VERTS_PER_POLY];
            vec2_t clipped_uv[R_DECAL_MAX_VERTS_PER_POLY];
            int clipped_count = 0;
            if (!R_Decal_ClipToConvexFaceAniso(origin, normal, tan_u, bitan_v, ru, rv,
                                               fn, fd, face_verts, face->numsurfedges,
                                               clipped_pos, clipped_uv,
                                               R_DECAL_MAX_VERTS_PER_POLY,
                                               &clipped_count)) {
                continue;
            }

            if (r_blood.paint_generation != r_blood.world_generation) {
                r_blood.paint_count = 0u;
                r_blood.paint_generation = r_blood.world_generation;
            }

            uint32_t slot = 0u;
            uint16_t voff = 0u;
            if (!blood_alloc_slot_and_verts((uint32_t)clipped_count, &slot, &voff))
                continue;

            /* Orthonormalize tangent against actual BSP face normal */
            vec3_t face_t, face_b, cross_nt;
            VectorMA(tan_u, -DotProduct(tan_u, fn), fn, face_t);
            if (VectorNormalize(face_t) < 1e-4f) {
                R_Decal_MakeBasis(fn, 0.0f, face_t, face_b);
            } else {
                VectorMA(bitan_v, -DotProduct(bitan_v, fn), fn, face_b);
                VectorMA(face_b, -DotProduct(face_b, face_t), face_t, face_b);
                if (VectorNormalize(face_b) < 1e-4f) {
                    CrossProduct(fn, face_t, face_b);
                    VectorNormalize(face_b);
                }
            }
            CrossProduct(fn, face_t, cross_nt);
            float sign = (DotProduct(cross_nt, face_b) < 0.0f) ? -1.0f : 1.0f;

            uint32_t out_flags = flags;
            if (fn[2] > 0.35f && r_blood_sky_exposure_hook) {
                float sky_exp = r_blood_sky_exposure_hook(face_idx);
                if (sky_exp > 0.15f)
                    out_flags |= R_BLOOD_FLAG_OUTDOOR;
            }

            uint8_t seed = (uint8_t)(blood_rand01() * 255.0f);
            const bool is_paint_flag = (out_flags & R_BLOOD_FLAG_PAINT) != 0u;
            vec3_t bl_fallback;
            if (baked_light) {
                if (is_paint_flag) {
                    VectorCopy(baked_light, bl_fallback);
                } else {
                    bl_fallback[0] = Q_clipf(baked_light[0], 0.02f, 1.0f);
                    bl_fallback[1] = Q_clipf(baked_light[1], 0.02f, 1.0f);
                    bl_fallback[2] = Q_clipf(baked_light[2], 0.02f, 1.0f);
                }
            } else {
                VectorSet(bl_fallback, 0.45f, 0.45f, 0.45f);
            }

            /* Store hot SoA culling data */
            r_blood.generation[slot] = r_blood.world_generation;
            r_blood.center_x[slot] = origin[0];
            r_blood.center_y[slot] = origin[1];
            r_blood.center_z[slot] = origin[2];
            r_blood.cull_radius[slot] = max_r + 6.0f;
            r_blood.normal_x[slot] = fn[0];
            r_blood.normal_y[slot] = fn[1];
            r_blood.normal_z[slot] = fn[2];
            r_blood.spawn_time[slot] = now_time;
            r_blood.lifetime[slot] = lifetime;
            r_blood.alpha[slot] = alpha;
            r_blood.wet_boost[slot] = 0.0f;
            r_blood.leaf_cluster[slot] = (origin_cluster >= 0) ? origin_cluster
                                                               : (int16_t)leaf->cluster;
            r_blood.vert_offset[slot] = voff;
            r_blood.vert_count[slot] = (uint8_t)clipped_count;
            r_blood.style[slot] = (uint8_t)style;
            r_blood.flags[slot] = (uint8_t)(out_flags & 0xF0u);
            if (r_blood.flags[slot] & R_BLOOD_FLAG_PAINT)
                r_blood.paint_count++;

            blood_hash_link(slot, origin);

            /* Pre-pack immutable 36-byte GPU vertices directly into the retained arena ONCE */
            const uint16_t life_u16 = blood_pack_life_u16(lifetime);
            const uint16_t meta_u16 = R_BloodDecals_PackMeta16((uint32_t)style, out_flags, seed);
            const int8_t nx_i8 = blood_pack_snorm8(fn[0]);
            const int8_t ny_i8 = blood_pack_snorm8(fn[1]);
            const int8_t nz_i8 = blood_pack_snorm8(fn[2]);
            const int8_t sg_i8 = (sign < 0.0f) ? -127 : 127;
            const int8_t tx_i8 = blood_pack_snorm8(face_t[0]);
            const int8_t ty_i8 = blood_pack_snorm8(face_t[1]);
            const int8_t tz_i8 = blood_pack_snorm8(face_t[2]);
            const uint8_t la_u8 = blood_pack_unorm8(alpha);

            r_blood_decal_vertex_t *dst_v = &r_blood.vert_arena[voff];
            for (int v = 0; v < clipped_count; v++) {
                float au = 0.0f, av = 0.0f;
                R_Decal_Grid4x4TileUV(tile, clipped_uv[v][0], clipped_uv[v][1],
                                      2.0f, blood_tile_dim, &au, &av);
                /* Sample exact per-vertex BSP face lightmap so blood decals inherit exact
                 * floor/wall shadows rather than a single stale mid-air entity light point. */
                vec3_t vbl;
                if (is_paint_flag || !blood_sample_face_lightmap(face, clipped_pos[v], vbl)) {
                    VectorCopy(bl_fallback, vbl);
                }
                dst_v[v].pos_spawn[0] = clipped_pos[v][0] + fn[0] * 0.10f;
                dst_v[v].pos_spawn[1] = clipped_pos[v][1] + fn[1] * 0.10f;
                dst_v[v].pos_spawn[2] = clipped_pos[v][2] + fn[2] * 0.10f;
                dst_v[v].pos_spawn[3] = now_time;
                dst_v[v].uv_life_meta[0] = blood_pack_unorm16(au);
                dst_v[v].uv_life_meta[1] = blood_pack_unorm16(av);
                dst_v[v].uv_life_meta[2] = life_u16;
                dst_v[v].uv_life_meta[3] = meta_u16;
                dst_v[v].normal_sign[0] = nx_i8;
                dst_v[v].normal_sign[1] = ny_i8;
                dst_v[v].normal_sign[2] = nz_i8;
                dst_v[v].normal_sign[3] = sg_i8;
                dst_v[v].tangent_wet[0] = tx_i8;
                dst_v[v].tangent_wet[1] = ty_i8;
                dst_v[v].tangent_wet[2] = tz_i8;
                dst_v[v].tangent_wet[3] = 0;
                dst_v[v].light_alpha[0] = blood_pack_unorm8(vbl[0] * 0.5f);
                dst_v[v].light_alpha[1] = blood_pack_unorm8(vbl[1] * 0.5f);
                dst_v[v].light_alpha[2] = blood_pack_unorm8(vbl[2] * 0.5f);
                dst_v[v].light_alpha[3] = la_u8;
            }
            blood_bump_revision();
            emitted_faces[(*emitted)++] = face_idx;
        }
        return;
    }

    const float dist = DotProduct(origin, node->plane->normal) - node->plane->dist;
    if (dist > -max_r - 4.0f) {
        blood_collect_node_faces(bsp, node->children[0], origin, normal,
                                 tan_u, bitan_v, ru, rv, tile, style, flags,
                                 alpha, now_time, lifetime, blood_tile_dim,
                                 origin_cluster, baked_light, emitted, emitted_faces);
    }
    if (dist < max_r + 4.0f) {
        blood_collect_node_faces(bsp, node->children[1], origin, normal,
                                 tan_u, bitan_v, ru, rv, tile, style, flags,
                                 alpha, now_time, lifetime, blood_tile_dim,
                                 origin_cluster, baked_light, emitted, emitted_faces);
    }
}

bool R_BloodDecals_Add(const vec3_t origin, const vec3_t normal,
                       const vec3_t spray_dir, r_blood_decal_style_t style,
                       uint32_t flags, float scale, float now_time,
                       const vec3_t baked_light_rgb)
{
    if (!origin || !normal || style < 0 || style >= R_BLOOD_DECAL_STYLE_COUNT)
        return false;
    if (!r_blood.world || !r_blood.world->nodes)
        return false;

    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    const bool is_paint = (flags & R_BLOOD_FLAG_PAINT) != 0u;
    if (!cfg.gore_enabled && !is_paint)
        return false;

    uint32_t cap = cfg.max_blood_decals;
    if (cap == 0u && is_paint) {
        static const uint32_t k_paint_caps[5] = { 0u, 128u, 256u, 512u, 1024u };
        int q = Q_clip(cfg.quality, 0, 4);
        cap = k_paint_caps[q];
        if (sizeof(void *) <= 4u && cap > 512u)
            cap = 512u;
        if (cap == 0u)
            cap = 192u;
    }
    if (cap == 0u)
        cap = 192u;
    blood_ensure_capacity(cap);
    if (!r_blood.soa_slab || !r_blood.vert_arena || !r_blood.capacity)
        return false;

    vec3_t n;
    VectorCopy(normal, n);
    if (VectorNormalize(n) < 1e-4f)
        return false;

    /* O(1) map-wide spatial hash coalescing + floor pool feeding */
    if (blood_spatial_try_coalesce(origin, n, style, flags, now_time, cfg.gore_lifetime))
        return true;

    const r_blood_style_def_t *st = &k_blood_styles[style];
    const float sc = Q_clipf(scale, 0.35f, 2.5f);
    float ru = (st->ru_min + blood_rand01() * (st->ru_max - st->ru_min)) * sc;
    float rv = (st->rv_min + blood_rand01() * (st->rv_max - st->rv_min)) * sc;
    /* Forensic impact-angle elongation for directional streaks */
    if (style == R_BLOOD_DECAL_STREAK && spray_dir) {
        float sp_len = VectorLength(spray_dir);
        if (sp_len > 1e-3f) {
            float sin_th = Q_clipf(fabsf(DotProduct(spray_dir, n)) / sp_len, 0.30f, 1.0f);
            float elong = Q_clipf(0.82f / sin_th, 0.90f, 1.45f);
            ru *= elong;
            rv *= (1.0f / sqrtf(elong));
        }
    }

    vec3_t tan_u, bitan_v;
    if (style == R_BLOOD_DECAL_DRIP) {
        /* Align +V strictly downward along projected world gravity (-Z) */
        vec3_t down = { 0.0f, 0.0f, -1.0f };
        VectorMA(down, -DotProduct(down, n), n, bitan_v);
        if (VectorNormalize(bitan_v) < 1e-4f) {
            R_Decal_MakeBasis(n, blood_rand01() * (float)(2.0 * M_PI), tan_u, bitan_v);
        } else {
            CrossProduct(bitan_v, n, tan_u);
            VectorNormalize(tan_u);
        }
    } else if ((style == R_BLOOD_DECAL_STREAK || style == R_BLOOD_DECAL_SKID) && spray_dir) {
        /* Align +U along projected velocity direction */
        VectorMA(spray_dir, -DotProduct(spray_dir, n), n, tan_u);
        if (VectorNormalize(tan_u) < 1e-4f) {
            R_Decal_MakeBasis(n, blood_rand01() * (float)(2.0 * M_PI), tan_u, bitan_v);
        } else {
            CrossProduct(n, tan_u, bitan_v);
            VectorNormalize(bitan_v);
        }
    } else {
        R_Decal_MakeBasis(n, blood_rand01() * (float)(2.0 * M_PI), tan_u, bitan_v);
    }

    /* Resolve air leaf cluster immediately in front of the decal for O(1) PVS culling */
    int16_t origin_cluster = -1;
    {
        vec3_t probe;
        VectorMA(origin, 2.0f, n, probe);
        const mleaf_t *ol = blood_point_leaf(r_blood.world->nodes, probe);
        if (ol && ol->cluster >= 0)
            origin_cluster = (int16_t)ol->cluster;
    }

    uint8_t tile = (uint8_t)(st->tile_base + (uint32_t)(blood_rand01() * (float)st->variants) % st->variants);
    const float blood_tile_dim = cfg.blood_atlas_dim > 0 ? ((float)cfg.blood_atlas_dim * 0.25f) : 256.0f;
    int emitted = 0;
    int emitted_faces[6];
    blood_collect_node_faces(r_blood.world, r_blood.world->nodes,
                             origin, n, tan_u, bitan_v, ru, rv, tile, style,
                             flags, st->alpha, now_time, cfg.gore_lifetime,
                             blood_tile_dim, origin_cluster, baked_light_rgb,
                             &emitted, emitted_faces);
    return emitted > 0;
}

/* ---- Ultra-Fast L1-Cache Culled Indexed Batch Builder ---- */

uint32_t R_BloodDecals_BuildIndexedBatch(const r_fx_view_frustum_t *view,
                                         const r_blood_decal_vertex_t **out_verts,
                                         uint32_t *out_vert_count,
                                         uint32_t *out_revision,
                                         uint16_t *out_indices,
                                         uint32_t max_indices)
{
    if (out_verts) *out_verts = NULL;
    if (out_vert_count) *out_vert_count = 0u;
    if (out_revision) *out_revision = r_blood.vert_revision;

    if (!view || !out_indices || max_indices < 3u ||
        !r_blood.soa_slab || !r_blood.vert_arena || r_blood.count == 0u ||
        r_blood.vert_high_water == 0u) {
        return 0u;
    }

    /* Optional O(1) BSP PVS visibility row for the camera cluster */
    const byte *pvs_row = NULL;
    int pvs_num_clusters = 0;
    if (r_blood.world && r_blood.world->nodes && r_blood.world->pvs_matrix &&
        r_blood.world->vis && r_blood.world->visrowsize > 0) {
        const mleaf_t *cam_leaf = blood_point_leaf(r_blood.world->nodes, view->origin);
        if (cam_leaf && cam_leaf->cluster >= 0 && cam_leaf->cluster < r_blood.world->vis->numclusters) {
            pvs_row = r_blood.world->pvs_matrix +
                      (size_t)cam_leaf->cluster * (size_t)r_blood.world->visrowsize;
            pvs_num_clusters = r_blood.world->vis->numclusters;
        }
    }

    const uint32_t cap = r_blood.capacity;
    const uint32_t count = r_blood.count;
    const uint32_t world_gen = r_blood.world_generation;
    const float now = view->time_seconds;
    const float ox = view->origin[0], oy = view->origin[1], oz = view->origin[2];
    const float fx = view->forward[0], fy = view->forward[1], fz = view->forward[2];
    const float rx = view->right[0],   ry = view->right[1],   rz = view->right[2];
    const float ux = view->up[0],      uy = view->up[1],      uz = view->up[2];
    const float near_z = view->near_z;
    const float far_z = view->far_z;
    const float tan_x = view->tan_half_fov_x;
    const float tan_y = view->tan_half_fov_y;
    const float min_px_ratio = (view->viewport_height > 0.0f)
        ? (2.0f * tan_y / view->viewport_height) : 0.0f;

    /* Pass 1: Scan L1-hot SoA arrays newest-to-oldest (modulo-free wrap, depth-first cull) */
    uint16_t draw_slots[R_BLOOD_DECAL_HARD_CAP];
    uint32_t draw_count = 0u;
    uint32_t reserved_indices = 0u;
    uint32_t slot = (r_blood.head > 0u) ? (r_blood.head - 1u) : (cap - 1u);

    for (uint32_t i = 0u; i < count && draw_count < R_BLOOD_DECAL_HARD_CAP; i++) {
        const uint32_t cur = slot;
        slot = (slot > 0u) ? (slot - 1u) : (cap - 1u);

        const uint8_t vc = r_blood.vert_count[cur];
        if (vc < 3u || r_blood.generation[cur] != world_gen)
            continue;

        const float life = r_blood.lifetime[cur];
        if (life > 0.0f) {
            float age = now - r_blood.spawn_time[cur];
            if (age >= life)
                continue;
        }

        /* O(1) BSP PVS cluster rejection */
        if (pvs_row) {
            int16_t cl = r_blood.leaf_cluster[cur];
            if (cl >= 0 && cl < pvs_num_clusters) {
                if (!(pvs_row[cl >> 3] & (1u << (cl & 7))))
                    continue;
            }
        }

        const float rad = r_blood.cull_radius[cur];
        const float dx = r_blood.center_x[cur] - ox;
        const float dy = r_blood.center_y[cur] - oy;
        const float dz = r_blood.center_z[cur] - oz;

        /* Frustum depth cull FIRST (skips loading normal_x/y/z cache lines for behind-camera decals) */
        const float z = dx * fx + dy * fy + dz * fz;
        if (z + rad < near_z || z - rad > far_z)
            continue;

        /* Sub-pixel projected size LOD cull for distant tiny droplets (< 2 px total span) */
        const float visual_rad = (rad > 6.0f) ? (rad - 6.0f) : 1.0f;
        if (z > 144.0f && min_px_ratio > 0.0f && visual_rad < z * min_px_ratio)
            continue;

        /* CPU Backface cull: reject decals on walls/ceilings facing away from camera */
        const float ndot = r_blood.normal_x[cur] * dx +
                           r_blood.normal_y[cur] * dy +
                           r_blood.normal_z[cur] * dz;
        if (ndot > rad + 2.0f)
            continue;

        const float z_pos = (z > 0.0f) ? z : 0.0f;
        const float rad_pad = rad * 1.45f;
        const float x = dx * rx + dy * ry + dz * rz;
        if (fabsf(x) > z_pos * tan_x + rad_pad)
            continue;

        const float y = dx * ux + dy * uy + dz * uz;
        if (fabsf(y) > z_pos * tan_y + rad_pad)
            continue;

        const uint32_t tri_idx = (uint32_t)(vc - 2u) * 3u;
        if (reserved_indices + tri_idx > max_indices)
            break;

        draw_slots[draw_count++] = (uint16_t)cur;
        reserved_indices += tri_idx;
    }

    if (draw_count == 0u)
        return 0u;

    /* Pass 2: Emit uint16_t triangle fan indices oldest-to-newest (painter's order) */
    uint32_t written = 0u;
    for (uint32_t j = draw_count; j > 0u; j--) {
        const uint32_t slot = draw_slots[j - 1u];
        const uint16_t v0 = r_blood.vert_offset[slot];
        const uint8_t vc = r_blood.vert_count[slot];
        for (uint8_t t = 1u; t + 1u < vc; t++) {
            out_indices[written++] = v0;
            out_indices[written++] = (uint16_t)(v0 + t);
            out_indices[written++] = (uint16_t)(v0 + t + 1u);
        }
    }

    if (out_verts) *out_verts = r_blood.vert_arena;
    if (out_vert_count) *out_vert_count = r_blood.vert_high_water;
    if (out_revision) *out_revision = r_blood.vert_revision;
    return written;
}

uint32_t R_BloodDecals_BuildPbrVertices(const r_fx_view_frustum_t *view,
                                        r_blood_decal_vertex_t *out_verts,
                                        uint32_t max_verts)
{
    if (!view || !out_verts || max_verts < 3u)
        return 0u;
    uint16_t stack_idx[4096];
    uint16_t *idx_buf = stack_idx;
    const uint32_t cap = min(max_verts, (uint32_t)R_FX_MAX_BLOOD_INDICES);
    if (cap > q_countof(stack_idx)) {
        idx_buf = (uint16_t *)malloc((size_t)cap * sizeof(*idx_buf));
        if (!idx_buf)
            return 0u;
    }
    const r_blood_decal_vertex_t *arena = NULL;
    uint32_t vcnt = 0u, rev = 0u;
    uint32_t icnt = R_BloodDecals_BuildIndexedBatch(view, &arena, &vcnt, &rev, idx_buf, cap);
    if (arena && icnt > 0u) {
        for (uint32_t i = 0u; i < icnt; i++)
            out_verts[i] = arena[idx_buf[i]];
    }
    if (idx_buf != stack_idx)
        free(idx_buf);
    return icnt;
}
