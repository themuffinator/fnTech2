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
 * REND-22: Clean-room, engine-only, deterministic procedural atlas synthesizer
 * for Enhanced Effects, Gore FX, PBR Wet-Blood Decals, and Multi-Variant Impact
 * Marks, parallelized via PERF-12 Jobs_ParallelFor and cached in fs_cachepath
 * (CORE-05) with loose/mod PNG/TGA override priority.
 */

#include "renderer/enhanced_fx.h"
#include "renderer/decals.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/jobs.h"
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/files.h"
#include "common/storage.h"
#include "renderer/image_codec.h"
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FX_ATLAS_CACHE_MAGIC   0x58464E46u /* 'FNFX' */
#define FX_ATLAS_CACHE_VERSION 10u

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t kind;
    uint32_t width;
    uint32_t height;
    uint32_t crc32;
} fx_atlas_cache_hdr_t;

typedef struct {
    byte    *rgba;
    int      width;
    int      height;
    uint32_t generation;
    bool     loaded;
    bool     is_mod_override;
} fx_atlas_slot_t;

static fx_atlas_slot_t fx_atlas_slots[R_FX_ATLAS_COUNT];
static uint32_t fx_atlas_gen_counter = 1u;

/* ---- Fast deterministic math & tileable noise primitives ---- */

static inline float fx_clamp01(float x)
{
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

static inline float fx_lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

static inline float fx_fade(float t)
{
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

static inline float fx_smoothstep(float e0, float e1, float x)
{
    float d = e1 - e0;
    if (fabsf(d) < 1e-6f)
        return x >= e1 ? 1.0f : 0.0f;
    float t = fx_clamp01((x - e0) / d);
    return t * t * (3.0f - 2.0f * t);
}

static inline float fx_smax(float a, float b, float k)
{
    float hard = a > b ? a : b;
    if (k <= 1e-6f)
        return hard;
    float h = fx_clamp01((k - fabsf(a - b)) / k);
    float both = fx_smoothstep(0.0f, k * 0.45f, a) * fx_smoothstep(0.0f, k * 0.45f, b);
    return hard + (0.25f * k) * (h * h) * both;
}

static inline uint32_t fx_hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static inline float fx_hash2d(int x, int y, uint32_t seed)
{
    uint32_t h = fx_hash32((uint32_t)x * 374761393u ^ (uint32_t)y * 668265263u ^ (seed * 1274126177u));
    return (float)(h & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

static inline float fx_wrap01(float v)
{
    v -= floorf(v);
    return v < 0.0f ? v + 1.0f : v;
}

static float fx_pnoise(float u, float v, int px, int py, uint32_t seed)
{
    float fx = fx_wrap01(u) * (float)px;
    float fy = fx_wrap01(v) * (float)py;
    int x0 = (int)fx;
    int y0 = (int)fy;
    if (x0 >= px) x0 = px - 1;
    if (y0 >= py) y0 = py - 1;
    int x1 = (x0 + 1 < px) ? (x0 + 1) : 0;
    int y1 = (y0 + 1 < py) ? (y0 + 1) : 0;
    float tx = fx_fade(fx - (float)x0);
    float ty = fx_fade(fy - (float)y0);
    float c00 = fx_hash2d(x0, y0, seed);
    float c10 = fx_hash2d(x1, y0, seed);
    float c01 = fx_hash2d(x0, y1, seed);
    float c11 = fx_hash2d(x1, y1, seed);
    return fx_lerp(fx_lerp(c00, c10, tx), fx_lerp(c01, c11, tx), ty);
}

static float fx_fbm(float u, float v, int base_px, int base_py, int octaves, uint32_t seed)
{
    float total = 0.0f;
    float amp = 0.5f;
    float norm = 0.0f;
    int px = base_px;
    int py = base_py;
    for (int o = 0; o < octaves; o++) {
        total += amp * fx_pnoise(u, v, px, py, seed + (uint32_t)o * 101u);
        norm += amp;
        amp *= 0.5f;
        px *= 2;
        py *= 2;
    }
    return total / (norm > 1e-6f ? norm : 1.0f);
}

static inline byte fx_u8(float v)
{
    int iv = (int)(fx_clamp01(v) * 255.0f + 0.5f);
    return (byte)(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
}

static void fx_height_to_normals(const float *h, int ts, float strength,
                                 bool periodic_x, byte *nrm_tile_rgba,
                                 const float *b_chan, const float *a_chan)
{
    if (!nrm_tile_rgba)
        return;
    /* Scale gradient strength proportionally to tile resolution so 512px, 1024px,
     * and 2048px atlases produce identical physical normal-map slope relief. */
    const float eff_strength = strength * ((float)ts * (1.0f / 128.0f));
    for (int py = 0; py < ts; py++) {
        int ym = py > 0 ? py - 1 : 0;
        int yp = py + 1 < ts ? py + 1 : ts - 1;
        const float *row_m = h + ym * ts;
        const float *row_0 = h + py * ts;
        const float *row_p = h + yp * ts;
        for (int px = 0; px < ts; px++) {
            int xm = periodic_x ? ((px - 1 + ts) % ts) : (px > 0 ? px - 1 : 0);
            int xp = periodic_x ? ((px + 1) % ts) : (px + 1 < ts ? px + 1 : ts - 1);
            /* 3x3 Sobel derivative for crisp, noise-free meniscus and droplet normals */
            float gx = (row_m[xp] + 2.0f * row_0[xp] + row_p[xp] -
                        row_m[xm] - 2.0f * row_0[xm] - row_p[xm]) * 0.125f;
            float gy = (row_p[xm] + 2.0f * row_p[px] + row_p[xp] -
                        row_m[xm] - 2.0f * row_m[px] - row_m[xp]) * 0.125f;
            float nx = -gx * eff_strength;
            float ny = -gy * eff_strength;
            float nz = 1.0f;
            float inv = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz + 1e-8f);
            int idx = py * ts + px;
            byte *dst = nrm_tile_rgba + idx * 4;
            dst[0] = fx_u8(nx * inv * 0.5f + 0.5f);
            dst[1] = fx_u8(ny * inv * 0.5f + 0.5f);
            dst[2] = fx_u8(b_chan ? b_chan[idx] : h[idx]);
            dst[3] = fx_u8(a_chan ? a_chan[idx] : 1.0f);
        }
    }
}

static void fx_blit_tile(byte *atlas, int atlas_dim, int grid_dim, int tile_idx,
                         const byte *tile_rgba)
{
    int ts = atlas_dim / grid_dim;
    int col = tile_idx % grid_dim;
    int row = tile_idx / grid_dim;
    int x0 = col * ts;
    int y0 = row * ts;
    for (int py = 0; py < ts; py++) {
        memcpy(atlas + ((y0 + py) * atlas_dim + x0) * 4,
               tile_rgba + py * ts * 4,
               (size_t)ts * 4u);
    }
}

/* =========================================================================
 * 1. Main 8x8 VFX Atlas (64 tiles)
 * ========================================================================= */

static void fx_gen_main_tile(int tile_idx, int ts, byte *col_tile, byte *nrm_tile,
                             float *hbuf, float *bbuf, float *abuf)
{
    const float inv_ts = 1.0f / (float)ts;
    bool periodic_x = false;
    float norm_strength = 5.0f;

    if (tile_idx < 16) {
        /* 0..15: 16-frame 5-lobe cauliflower volumetric smoke flipbook */
        float t = (float)tile_idx / 15.0f;
        float ang0 = t * 0.72f;
        float spread = 0.24f + 0.11f * t;
        float lx[5] = { 0.0f, spread * cosf(ang0 + 0.2f), spread * cosf(ang0 + 1.8f),
                        spread * cosf(ang0 + 3.4f), spread * cosf(ang0 + 5.0f) };
        float ly[5] = { 0.0f, spread * sinf(ang0 + 0.2f), spread * sinf(ang0 + 1.8f),
                        spread * sinf(ang0 + 3.4f), spread * sinf(ang0 + 5.0f) };
        float lr[5] = { 0.54f + 0.10f * t, 0.40f + 0.04f * t, 0.38f + 0.04f * t,
                        0.39f + 0.04f * t, 0.37f + 0.04f * t };
        float lw[5] = { 1.00f, 0.84f, 0.80f, 0.82f, 0.78f };
        norm_strength = 6.4f;

        const float u_shift = 0.08f * sinf(t * (float)M_PI);
        const float uv_scale = 0.94f - 0.16f * t;
        const float v_shift = -0.18f * t;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            float dv = (v - 0.5f) * uv_scale + 0.5f + v_shift;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float du = (u - 0.5f) * uv_scale + 0.5f + u_shift;
                float wx = fx_fbm(du, dv, 4, 4, 3, 1001u) - 0.5f;
                float wy = fx_fbm(du + 0.37f, dv + 0.19f, 4, 4, 3, 1002u) - 0.5f;
                float wu = fx_wrap01(du + wx * (0.18f + 0.09f * t));
                float wv = fx_wrap01(dv + wy * (0.18f + 0.09f * t));
                float turb = fx_fbm(wu, wv, 4, 4, 4, 1100u) * 0.62f +
                             fx_fbm(wu + 0.21f * t, wv - 0.17f * t, 6, 6, 3, 1101u) * 0.38f;
                float r = sqrtf(x * x + y * y);
                float lmask = 0.0f, lheight = 0.0f;
                for (int k = 0; k < 5; k++) {
                    float d = sqrtf((x - lx[k]) * (x - lx[k]) + (y - ly[k]) * (y - ly[k]));
                    float m = fx_smoothstep(lr[k] + 0.24f, 0.0f, d) * lw[k];
                    float dr = d / (lr[k] + 0.12f);
                    float lh = fx_clamp01(1.0f - dr * dr) * lw[k];
                    if (m > lmask) lmask = m;
                    if (lh > lheight) lheight = lh;
                }
                float guard = fx_smoothstep(0.94f, 0.44f, r);
                float density = fx_clamp01((lmask * (0.36f + 0.96f * turb) - 0.14f) * 1.42f) * guard;
                float alpha = fx_smoothstep(0.03f, 0.74f, density) * (0.68f + 0.32f * turb);
                float dome = fx_clamp01(1.0f - r * r * 1.12f);
                float height = (dome * 0.24f + lheight * 0.44f + density * 0.36f + turb * 0.32f * alpha) * guard;
                float alb = fx_clamp01(0.68f + 0.32f * height);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(alb);
                col_tile[idx * 4 + 1] = fx_u8(alb);
                col_tile[idx * 4 + 2] = fx_u8(alb);
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = height;
                bbuf[idx] = fx_clamp01(density * 0.75f + lheight * 0.25f);
                abuf[idx] = fx_clamp01(turb * 0.70f + lheight * 0.30f);
            }
        }
    } else if (tile_idx < 32) {
        /* 16..31: 16-frame channel-packed Q4 BSE-inspired fireball flipbook */
        int frame = tile_idx - 16;
        float t = (float)frame / 15.0f;
        float inv_scale = 1.0f / (0.62f + 0.40f * t);
        float ang0 = t * 0.95f + 0.35f;
        float spread = 0.16f + 0.22f * sinf(fx_clamp01(t * 1.25f) * (float)M_PI * 0.5f);
        float lx[6], ly[6], lr[6], lw[6];
        lx[0] = 0.0f; ly[0] = 0.0f; lr[0] = 0.52f + 0.14f * t; lw[0] = 1.0f;
        const float offs[5] = { 0.0f, 1.25f, 2.51f, 3.77f, 5.02f };
        const float rads[5] = { 0.38f, 0.36f, 0.39f, 0.35f, 0.37f };
        const float wts[5]  = { 0.90f, 0.86f, 0.88f, 0.84f, 0.85f };
        for (int k = 0; k < 5; k++) {
            lx[k + 1] = spread * cosf(ang0 + offs[k]);
            ly[k + 1] = spread * sinf(ang0 + offs[k]);
            lr[k + 1] = rads[k] + 0.06f * t;
            lw[k + 1] = wts[k];
        }
        float soot_pres = 0.38f + 0.62f * fx_smoothstep(0.08f, 0.58f, t);
        norm_strength = 6.4f;

        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float su = fx_wrap01((u - 0.5f) * inv_scale + 0.5f);
                float sv = fx_wrap01((v - 0.5f) * inv_scale + 0.5f - 0.14f * t);
                float wx = fx_fbm(su, sv, 5, 5, 3, 2001u) - 0.5f;
                float wy = fx_fbm(su + 0.41f, sv + 0.29f, 5, 5, 3, 2002u) - 0.5f;
                float wu = fx_wrap01(su + wx * (0.22f + 0.10f * t));
                float wv = fx_wrap01(sv + wy * (0.22f + 0.10f * t));
                float billow = fx_fbm(wu, wv, 5, 5, 4, 2100u);
                float fine = fx_fbm(wu, wv, 12, 12, 3, 2101u);
                float ridge = 1.0f - fabsf(fine * 2.0f - 1.0f);
                ridge *= ridge;
                float crevice = 1.0f - fabsf(billow * 2.0f - 1.0f);
                crevice *= crevice;

                float lmask = 0.0f, lheight = 0.0f;
                for (int k = 0; k < 6; k++) {
                    float d = sqrtf((x - lx[k]) * (x - lx[k]) + (y - ly[k]) * (y - ly[k]));
                    float m = fx_smoothstep(lr[k] + 0.22f, 0.0f, d) * lw[k];
                    float dr = d / (lr[k] + 0.10f);
                    float lh = fx_clamp01(1.0f - dr * dr) * lw[k];
                    if (m > lmask) lmask = m;
                    if (lh > lheight) lheight = lh;
                }
                float guard = fx_smoothstep(0.96f, 0.46f, r);
                float core_env = fx_smoothstep(0.76f + 0.16f * t, 0.0f, r);
                float soot = fx_clamp01((lmask * (0.48f + 0.74f * billow) * soot_pres - 0.10f) * 1.65f) * guard;
                float fissure = fx_clamp01(ridge * 0.65f + crevice * 0.55f - billow * (0.18f + 0.38f * t));
                float early_core = core_env * (1.0f - 0.55f * t) * (0.68f + 0.42f * ridge);
                float mid_fiss = lmask * (0.35f + 0.95f * fissure) * (1.0f - 0.30f * t);
                float heat_raw = early_core > mid_fiss ? early_core : mid_fiss;
                float heat = fx_clamp01((heat_raw - 0.06f) * 1.72f) * guard;
                float enoise = fx_fbm(u + 0.15f * t, v - 0.23f * t, 16, 16, 2, 2200u + (uint32_t)frame);
                float embers = fx_smoothstep(0.70f, 0.86f, enoise) * fx_smoothstep(0.94f, 0.14f, r) * (0.55f + 0.45f * fissure);
                float hm = heat * 0.98f > soot ? heat * 0.98f : soot;
                float alpha = fx_smoothstep(0.02f, 0.42f, hm) * guard;
                float height = (fx_clamp01(1.0f - r * r) * 0.22f + lheight * 0.42f + soot * 0.36f + ridge * 0.22f) * guard;
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(heat);
                col_tile[idx * 4 + 1] = fx_u8(soot);
                col_tile[idx * 4 + 2] = fx_u8(embers);
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = height;
                bbuf[idx] = fx_clamp01(soot * 0.72f + lheight * 0.28f);
                abuf[idx] = fx_clamp01(billow * 0.58f + lheight * 0.22f + ridge * 0.20f);
            }
        }
    } else if (tile_idx >= 32 && tile_idx <= 35) {
        /* 32..35: Mist & satellite droplet splatter */
        int var = tile_idx - 32;
        float dx_d[12], dy_d[12], dr_d[12], ca_d[12], sa_d[12], el_d[12];
        for (int k = 0; k < 12; k++) {
            float ang = fx_hash2d(k, var, 3201u) * (float)(2.0 * M_PI);
            float dist = 0.08f + fx_hash2d(k, var, 3202u) * 0.56f;
            dx_d[k] = cosf(ang) * dist;
            dy_d[k] = sinf(ang) * dist;
            dr_d[k] = 0.05f + fx_hash2d(k, var, 3203u) * 0.11f;
            el_d[k] = 1.0f + fx_hash2d(k, var, 3204u) * 1.0f;
            ca_d[k] = cosf(ang);
            sa_d[k] = sinf(ang);
        }
        norm_strength = 5.5f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float n = fx_fbm(u, v, 6, 6, 4, 3300u + (uint32_t)var);
                float mist = fx_smoothstep(0.72f, 0.0f, r) * (0.45f + 0.65f * n);
                float drops = 0.0f;
                for (int k = 0; k < 12; k++) {
                    float px0 = x - dx_d[k], py0 = y - dy_d[k];
                    float along = px0 * ca_d[k] + py0 * sa_d[k];
                    float perp = -px0 * sa_d[k] + py0 * ca_d[k];
                    float dd = sqrtf((along / el_d[k]) * (along / el_d[k]) + perp * perp);
                    float dm = fx_smoothstep(dr_d[k], dr_d[k] * 0.25f, dd);
                    if (dm > drops) drops = dm;
                }
                float guard = fx_smoothstep(0.92f, 0.72f, r);
                float comb = fx_clamp01((mist * 0.72f > drops * 0.95f ? mist * 0.72f : drops * 0.95f)) * guard;
                float alpha = fx_smoothstep(0.05f, 0.48f, comb);
                float alb = fx_clamp01(0.84f + 0.16f * drops);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(alb);
                col_tile[idx * 4 + 1] = fx_u8(alb);
                col_tile[idx * 4 + 2] = fx_u8(alb);
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = comb * 0.85f + drops * 0.35f;
                bbuf[idx] = comb;
                abuf[idx] = fx_clamp01(n * 0.6f + drops * 0.4f);
            }
        }
    } else if (tile_idx == R_FX_TILE_GLOW) {
        norm_strength = 0.0f;
        for (int py = 0; py < ts; py++) {
            float y = (((float)py + 0.5f) * inv_ts) * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float x = (((float)px + 0.5f) * inv_ts) * 2.0f - 1.0f;
                float r2 = x * x + y * y;
                float r = sqrtf(r2);
                float g = fx_clamp01((expf(-r2 * 4.5f) * 0.78f + expf(-r2 * 18.0f) * 0.42f) * fx_smoothstep(0.96f, 0.72f, r));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(g);
                hbuf[idx] = g; bbuf[idx] = g; abuf[idx] = g;
            }
        }
    } else if (tile_idx == R_FX_TILE_SPARK) {
        norm_strength = 0.0f;
        for (int py = 0; py < ts; py++) {
            float y = (((float)py + 0.5f) * inv_ts) * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float x = (((float)px + 0.5f) * inv_ts) * 2.0f - 1.0f;
                float s = expf(-(x * x * 4.2f + y * y * 14.0f)) * 0.92f +
                          expf(-((x - 0.32f) * (x - 0.32f) * 14.0f + y * y * 24.0f)) * 0.65f;
                s = fx_clamp01(s) * fx_smoothstep(0.98f, 0.70f, fabsf(x)) * fx_smoothstep(0.92f, 0.45f, fabsf(y));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(s);
                hbuf[idx] = s; bbuf[idx] = s; abuf[idx] = s;
            }
        }
    } else if (tile_idx == R_FX_TILE_RING) {
        norm_strength = 3.0f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float n = fx_fbm(u, v, 8, 8, 3, 3800u);
                float d = (r - 0.68f) / 0.14f;
                float ring = expf(-d * d * 2.6f) * (0.78f + 0.22f * n) * fx_smoothstep(0.96f, 0.80f, r);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(ring);
                hbuf[idx] = ring; bbuf[idx] = ring; abuf[idx] = n;
            }
        }
    } else if (tile_idx == R_FX_TILE_BUBBLE) {
        norm_strength = 5.0f;
        for (int py = 0; py < ts; py++) {
            float y = (((float)py + 0.5f) * inv_ts) * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float x = (((float)px + 0.5f) * inv_ts) * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float rim = fx_smoothstep(0.90f, 0.72f, r) * fx_smoothstep(0.42f, 0.78f, r);
                float spec = expf(-((x + 0.28f) * (x + 0.28f) + (y + 0.30f) * (y + 0.30f)) * 22.0f);
                float fill = fx_smoothstep(0.86f, 0.0f, r) * 0.14f;
                float a = fx_clamp01(rim * 0.78f + spec * 0.95f + fill);
                float dome = sqrtf(fx_clamp01(1.0f - r * r * 1.25f));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(0.84f + 0.16f * spec);
                col_tile[idx * 4 + 1] = fx_u8(0.94f + 0.06f * spec);
                col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(a);
                hbuf[idx] = dome; bbuf[idx] = a; abuf[idx] = a;
            }
        }
    } else if (tile_idx >= R_FX_TILE_DEBRIS_BASE && tile_idx <= R_FX_TILE_DEBRIS_BASE + 3) {
        /* 40..43: Angular faceted rock/metal debris shards */
        int var = tile_idx - R_FX_TILE_DEBRIS_BASE;
        int sides = 5 + (var % 3);
        float phase = (float)var * 0.73f;
        norm_strength = 6.0f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float ang = atan2f(y, x) + phase;
                float poly = 0.62f + 0.14f * cosf(ang * (float)sides) +
                             0.08f * sinf(ang * (float)(sides - 2) + 1.1f);
                float n = fx_fbm(u, v, 8, 8, 3, 4000u + (uint32_t)var);
                float edge = fx_smoothstep(poly + 0.05f, poly - 0.05f, r);
                float bevel = fx_clamp01((poly - r) / (poly + 1e-4f));
                float shade = 0.58f + 0.34f * bevel + 0.18f * (n - 0.5f);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(shade);
                col_tile[idx * 4 + 1] = fx_u8(shade * 0.97f);
                col_tile[idx * 4 + 2] = fx_u8(shade * 0.94f);
                col_tile[idx * 4 + 3] = fx_u8(edge);
                hbuf[idx] = bevel * (0.75f + 0.25f * n) * edge;
                bbuf[idx] = edge;
                abuf[idx] = n;
            }
        }
    } else if (tile_idx >= R_FX_TILE_RIBBON_SMOKE && tile_idx <= R_FX_TILE_RIBBON_ARC) {
        /* 44..46: Horizontally seamless tileable ribbon strips */
        periodic_x = true;
        norm_strength = tile_idx == R_FX_TILE_RIBBON_SMOKE ? 5.2f : 2.5f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                int idx = py * ts + px;
                float env = fx_smoothstep(1.0f, 0.18f, fabsf(y));
                if (tile_idx == R_FX_TILE_RIBBON_SMOKE) {
                    float n = fx_fbm(u, v, 4, 4, 4, 4400u);
                    float w = fx_fbm(u + 0.31f, v + n * 0.15f, 6, 4, 3, 4401u);
                    float a = fx_clamp01(env * (0.45f + 0.75f * w));
                    float alb = 0.72f + 0.28f * n;
                    col_tile[idx * 4 + 0] = fx_u8(alb);
                    col_tile[idx * 4 + 1] = fx_u8(alb);
                    col_tile[idx * 4 + 2] = fx_u8(alb);
                    col_tile[idx * 4 + 3] = fx_u8(a);
                    hbuf[idx] = a * (0.6f + 0.4f * n);
                    bbuf[idx] = a;
                    abuf[idx] = w;
                } else if (tile_idx == R_FX_TILE_RIBBON_ENERGY) {
                    float n = fx_fbm(u, v, 6, 4, 3, 4500u);
                    float core = expf(-y * y * 10.0f);
                    float sd = y - (n - 0.5f) * 0.75f;
                    float strand = expf(-(sd * sd) * 26.0f);
                    float a = fx_clamp01((core * 0.75f + strand * 0.65f) * env);
                    col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                    col_tile[idx * 4 + 3] = fx_u8(a);
                    hbuf[idx] = a; bbuf[idx] = a; abuf[idx] = n;
                } else {
                    float jag1 = (fx_fbm(u, 0.25f, 12, 2, 3, 4600u) - 0.5f) * 0.85f;
                    float jag2 = (fx_fbm(u + 0.5f, 0.75f, 16, 2, 2, 4601u) - 0.5f) * 0.95f;
                    float d1 = (y - jag1) * 7.5f;
                    float d2 = (y - jag2) * 11.0f;
                    float b1 = expf(-(d1 * d1));
                    float b2 = expf(-(d2 * d2)) * 0.55f;
                    float a = fx_clamp01((b1 + b2) * env);
                    col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                    col_tile[idx * 4 + 3] = fx_u8(a);
                    hbuf[idx] = a; bbuf[idx] = a; abuf[idx] = a;
                }
            }
        }
    } else if (tile_idx == R_FX_TILE_STEAM) {
        norm_strength = 4.5f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float n = fx_fbm(u, v, 5, 5, 4, 4700u);
                float r = sqrtf(x * x * 1.4f + y * y * 0.85f);
                float a = fx_smoothstep(0.90f, 0.12f, r) * (0.45f + 0.65f * n);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 245; col_tile[idx * 4 + 1] = 248; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(a);
                hbuf[idx] = a * n; bbuf[idx] = a; abuf[idx] = n;
            }
        }
    } else if (tile_idx == R_FX_TILE_FLASH_STAR || tile_idx == R_FX_TILE_FLASH_STAR_B ||
               tile_idx == R_FX_TILE_MUZZLE_PLASMA || tile_idx == R_FX_TILE_ELECTRIC_NODE) {
        /* Down-the-barrel organic muzzle crowns, plasma corona & electric star */
        bool is_b = (tile_idx == R_FX_TILE_FLASH_STAR_B);
        bool is_plasma = (tile_idx == R_FX_TILE_MUZZLE_PLASMA);
        bool is_elec = (tile_idx == R_FX_TILE_ELECTRIC_NODE);
        int spikes = is_elec ? 9 : (is_plasma ? 6 : (is_b ? 7 : 5));
        norm_strength = 0.0f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float ang = atan2f(y, x) + (is_plasma ? r * 2.2f : 0.0f);
                float n = fx_fbm(u, v, 6, 6, 3, 4800u + (uint32_t)tile_idx);
                float star = 0.5f + 0.5f * cosf(ang * (float)spikes + (is_b ? 0.6f : 0.0f) + (n - 0.5f) * 1.4f);
                star = powf(star, is_elec ? 4.5f : 2.2f);
                float reach = 0.34f + 0.56f * star * (0.75f + 0.25f * n);
                float core = expf(-r * r * 12.0f);
                float body = fx_smoothstep(reach, 0.04f, r) * (0.55f + 0.45f * star);
                float a = fx_clamp01((core * 0.92f + body * 0.85f) * fx_smoothstep(0.96f, 0.72f, r));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(a);
                hbuf[idx] = a; bbuf[idx] = a; abuf[idx] = n;
            }
        }
    } else if (tile_idx == R_FX_TILE_FLAME_JET || tile_idx == R_FX_TILE_FLAME_JET_B ||
               tile_idx == R_FX_TILE_MUZZLE_ARC) {
        /* Barrel-anchored axial muzzle flame plumes / energy lance (bore at u=0) */
        bool wide = (tile_idx == R_FX_TILE_FLAME_JET_B);
        bool lance = (tile_idx == R_FX_TILE_MUZZLE_ARC);
        norm_strength = 0.0f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float n = fx_fbm(u * 1.4f, v * 1.4f, 6, 6, 3, 4900u + (uint32_t)tile_idx);
                float bore_taper = fx_smoothstep(0.02f, 0.28f, u);
                float env_u = bore_taper * fx_smoothstep(0.96f, 0.22f, u);
                float width_profile = lance
                    ? (0.06f + 0.26f * bore_taper * (1.0f - u * 0.85f))
                    : (wide ? (0.08f + 0.58f * sinf(powf(u, 0.72f) * (float)M_PI))
                            : (0.06f + 0.46f * sinf(powf(u, 0.65f) * (float)M_PI)));
                float fork = wide ? (0.14f * u * sinf(y * 5.0f)) : 0.0f;
                float dy = fabsf(y + fork + (n - 0.5f) * 0.22f * u);
                float jet = fx_smoothstep(width_profile, 0.0f, dy) * env_u;
                float cy = y / (lance ? 0.12f : 0.18f);
                float core = expf(-(cy * cy)) *
                             fx_smoothstep(0.78f, 0.08f, u) * fx_smoothstep(0.03f, 0.22f, u);
                float a = fx_clamp01((jet * (0.72f + 0.38f * n) + core * 0.85f) *
                                     fx_smoothstep(0.96f, 0.76f, fabsf(y)));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(a);
                hbuf[idx] = a; bbuf[idx] = a; abuf[idx] = n;
            }
        }
    } else if (tile_idx >= R_FX_TILE_PLASMA_CORE_BASE && tile_idx <= R_FX_TILE_PLASMA_CORE_BASE + 3) {
        /* 50..53: 4-frame channel-packed 3D spherical volumetric plasma orb */
        int f = tile_idx - R_FX_TILE_PLASMA_CORE_BASE;
        float ph = (float)f * 0.25f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r2 = x * x + y * y;
                float r = sqrtf(r2);
                float nz = sqrtf(fx_clamp01(1.0f - r2 * 1.15f));
                /* Spherical unwrap so plasma bands curve naturally over the 3D sphere */
                float su = fx_wrap01(u * (0.72f + 0.28f * nz) + ph);
                float sv = fx_wrap01(v * (0.72f + 0.28f * nz) - ph * 0.7f);
                float swirl = fx_fbm(su, sv, 5, 5, 4, 5000u + (uint32_t)f);
                float fine = fx_fbm(su + swirl * 0.35f, sv - swirl * 0.25f, 12, 12, 3, 5010u + (uint32_t)f);
                float ridge = 1.0f - fabsf(fine * 2.0f - 1.0f);
                ridge = ridge * ridge * ridge;
                float edge = fx_smoothstep(0.93f, 0.64f, r + (swirl - 0.5f) * 0.10f);
                float energy = fx_clamp01((expf(-r2 * 3.8f) * 0.85f + ridge * 0.75f * (0.4f + 0.6f * nz)) * edge);
                float body = fx_clamp01((0.35f + 0.65f * swirl) * fx_smoothstep(0.92f, 0.25f, r) * edge);
                float elec = fx_clamp01(powf(ridge, 2.2f) * fx_smoothstep(0.94f, 0.30f, r) * (0.5f + 0.5f * (1.0f - nz)));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(energy);
                col_tile[idx * 4 + 1] = fx_u8(body);
                col_tile[idx * 4 + 2] = fx_u8(elec);
                col_tile[idx * 4 + 3] = fx_u8(edge);
                /* Exact 3D spherical normals directly into normal tile (when requested) */
                if (nrm_tile) {
                    nrm_tile[idx * 4 + 0] = fx_u8(x * 0.88f * 0.5f + 0.5f);
                    nrm_tile[idx * 4 + 1] = fx_u8(y * 0.88f * 0.5f + 0.5f);
                    nrm_tile[idx * 4 + 2] = fx_u8(nz * edge);
                    nrm_tile[idx * 4 + 3] = fx_u8(swirl);
                }
            }
        }
        return; /* Spherical normals already written directly */
    } else if (tile_idx >= R_FX_TILE_ELECTRIC_CORONA_BASE && tile_idx <= R_FX_TILE_ELECTRIC_CORONA_BASE + 3) {
        /* 54..57: 4-frame jagged electric corona ring */
        int f = tile_idx - R_FX_TILE_ELECTRIC_CORONA_BASE;
        norm_strength = 0.0f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float ang = atan2f(y, x);
                float jag = fx_fbm(fx_wrap01(ang / (float)(2.0 * M_PI)), 0.5f, 12, 2, 3, 5400u + (uint32_t)f);
                float target_r = 0.55f + (jag - 0.5f) * 0.36f;
                float arc = expf(-powf((r - target_r) * 14.0f, 2.0f)) * fx_smoothstep(0.96f, 0.72f, r);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(arc);
                hbuf[idx] = arc; bbuf[idx] = arc; abuf[idx] = jag;
            }
        }
    } else {
        /* 58 (ENERGY_SHELL) fallback: crisp spherical Fresnel rim */
        norm_strength = 0.0f;
        for (int py = 0; py < ts; py++) {
            float y = (((float)py + 0.5f) * inv_ts) * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float x = (((float)px + 0.5f) * inv_ts) * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float rim = powf(fx_clamp01(r / 0.88f), 2.8f) * fx_smoothstep(0.95f, 0.74f, r);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 255; col_tile[idx * 4 + 2] = 255;
                col_tile[idx * 4 + 3] = fx_u8(rim);
                hbuf[idx] = rim; bbuf[idx] = rim; abuf[idx] = rim;
            }
        }
    }

    fx_height_to_normals(hbuf, ts, norm_strength, periodic_x, nrm_tile, bbuf, abuf);
}

typedef struct {
    int   dim;
    int   grid;
    byte *col;
    byte *nrm;
    int   kind; /* 0 = main, 1 = gore, 2 = blood, 3 = impact decal */
} fx_atlas_job_t;

/* =========================================================================
 * 2. Dedicated 4x4 Gore FX Atlas (16 tiles, v6 anatomical/ballistic overhaul)
 * ========================================================================= */

static void fx_gen_gore_tile(int tile_idx, int ts, byte *col_tile, byte *nrm_tile,
                             float *hbuf, float *bbuf, float *abuf)
{
    const float inv_ts = 1.0f / (float)ts;
    bool periodic_x = (tile_idx == 8 || tile_idx == 9);
    float norm_strength = 5.6f;

    if (tile_idx <= 3) {
        /* 0..3: Pure silky volumetric blood aerosol vapor clouds (zero painted dots,
         * soft low-frequency core-weighted dissipation so mist never fragments into confetti) */
        norm_strength = 1.4f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r2 = x * x + y * y;
                float r = sqrtf(r2);
                /* Smooth multi-octave domain-warped cloud billows (no sharp polka-dots or high-freq grit) */
                float n0 = fx_fbm(u, v, 3, 3, 3, 6000u + (uint32_t)tile_idx * 17u);
                float n1 = fx_fbm(u + (n0 - 0.5f) * 0.28f, v - (n0 - 0.5f) * 0.26f,
                                  5, 5, 3, 6050u + (uint32_t)tile_idx * 17u);
                float n2 = fx_fbm(u - (n1 - 0.5f) * 0.16f, v + (n1 - 0.5f) * 0.16f,
                                  7, 7, 2, 6100u + (uint32_t)tile_idx * 17u);
                float gauss = expf(-r2 * 2.45f) * fx_smoothstep(0.92f, 0.34f, r);
                float edge_wisp = fx_smoothstep(0.88f, 0.12f, r + (n0 - 0.5f) * 0.36f);
                float cloud = (0.48f + 0.52f * n1) * (0.78f + 0.22f * n2);
                float alpha = fx_clamp01(gauss * edge_wisp * cloud * 1.45f);
                float thick = fx_clamp01(gauss * (0.55f + 0.45f * n1));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 248; col_tile[idx * 4 + 2] = 248;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = fx_clamp01(gauss * (0.72f + 0.28f * n1)) * alpha;
                bbuf[idx] = thick;
                /* Smooth radial-core-first dissolve field: vapor thins gently from edges inward */
                abuf[idx] = fx_clamp01(gauss * 0.62f + n1 * 0.38f);
            }
        }
    } else if (tile_idx <= 7) {
        /* 4..7: Rayleigh-Plateau liquid splash bursts with slender stretched ligaments + flung drops */
        int var = tile_idx - 4;
        float lx[22], ly[22], lr[22], ca[22], sa[22], el[22], inv_el[22], inv_lr[22], lr2[22];
        float sang[7], slen[7], swid[7];
        for (int s = 0; s < 7; s++) {
            sang[s] = ((float)s / 7.0f) * (float)(2.0 * M_PI) + (fx_hash2d(s, var, 6211u) - 0.5f) * 0.58f;
            slen[s] = 0.34f + fx_hash2d(s, var, 6212u) * 0.44f;
            swid[s] = 0.032f + fx_hash2d(s, var, 6213u) * 0.036f;
        }
        for (int k = 0; k < 22; k++) {
            float ang = (k < 7) ? sang[k] : (fx_hash2d(k, var, 6201u) * (float)(2.0 * M_PI));
            float dist;
            if (k < 3) {
                dist = 0.02f + fx_hash2d(k, var, 6202u) * 0.14f;
                lr[k] = 0.16f + fx_hash2d(k, var, 6203u) * 0.10f;
                el[k] = 1.15f + fx_hash2d(k, var, 6204u) * 0.35f;
            } else if (k < 10) {
                /* Tip beads flung right off the ends of the ligaments */
                int si = k - 3;
                ang = sang[si] + (fx_hash2d(k, var, 6205u) - 0.5f) * 0.14f;
                dist = slen[si] + 0.05f + fx_hash2d(k, var, 6202u) * 0.12f;
                lr[k] = 0.032f + fx_hash2d(k, var, 6203u) * 0.044f;
                el[k] = 1.65f + fx_hash2d(k, var, 6204u) * 1.15f;
            } else {
                /* Fine power-law flung satellite droplets */
                dist = 0.24f + fx_hash2d(k, var, 6202u) * 0.56f;
                lr[k] = 0.018f + powf(fx_hash2d(k, var, 6203u), 1.6f) * 0.052f;
                el[k] = 1.35f + fx_hash2d(k, var, 6204u) * 1.15f;
            }
            lx[k] = cosf(ang) * dist;
            ly[k] = sinf(ang) * dist;
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
            inv_el[k] = 1.0f / el[k];
            inv_lr[k] = 1.0f / (lr[k] + 1e-4f);
            lr2[k] = (lr[k] + 1e-4f) * (lr[k] + 1e-4f);
        }
        norm_strength = 6.2f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                int idx = py * ts + px;
                if (r >= 0.94f) {
                    col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 248;
                    col_tile[idx * 4 + 2] = 248; col_tile[idx * 4 + 3] = 0;
                    hbuf[idx] = 0.0f; bbuf[idx] = 0.0f; abuf[idx] = 0.0f;
                    continue;
                }
                float n = fx_fbm(u, v, 8, 8, 3, 6250u + (uint32_t)var);
                float field = 0.0f;
                /* Stretched radial fluid ligaments pinching outward from central core */
                for (int s = 0; s < 7; s++) {
                    float cs = cosf(sang[s]), sn = sinf(sang[s]);
                    float along = x * cs + y * sn;
                    if (along < 0.04f || along > slen[s] + 0.04f)
                        continue;
                    float perp = fabsf(-x * sn + y * cs);
                    float t = fx_clamp01(along / slen[s]);
                    /* Pinch near middle, slightly beaded near tip (Rayleigh-Plateau) */
                    float w = swid[s] * (1.15f - 0.72f * t + 0.35f * fx_smoothstep(0.68f, 0.96f, t));
                    if (perp < w) {
                        float lm = (1.0f - perp / (w + 1e-4f)) * fx_smoothstep(1.04f, 0.86f, t);
                        field = fx_smax(field, lm * 0.88f, 0.12f);
                    }
                }
                for (int k = 0; k < 22; k++) {
                    float px0 = x - lx[k], py0 = y - ly[k];
                    float along = (px0 * ca[k] + py0 * sa[k]) * inv_el[k];
                    float perp = -px0 * sa[k] + py0 * ca[k];
                    float d2 = along * along + perp * perp;
                    if (d2 >= lr2[k]) continue;
                    float m = 1.0f - sqrtf(d2) * inv_lr[k];
                    field = fx_smax(field, m, (k < 3) ? 0.15f : 0.07f);
                }
                field = fx_clamp01(field + (n - 0.5f) * 0.07f * fx_smoothstep(0.02f, 0.25f, field));
                field *= fx_smoothstep(0.93f, 0.80f, r);
                float alpha = fx_smoothstep(0.08f, 0.20f, field);
                float et = fx_clamp01((field - 0.08f) / 0.30f);
                float dome = powf(sinf(et * (float)(0.5 * M_PI)), 0.72f);
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 248; col_tile[idx * 4 + 2] = 248;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = dome * alpha;
                bbuf[idx] = fx_clamp01(field);
                abuf[idx] = fx_clamp01(0.45f * n + 0.55f * field);
            }
        }
    } else if (tile_idx <= 9) {
        /* 8..9: Sleek horizontally-seamless arterial liquid cords with twisting secondary filament
         * and detached orbital spray droplets (kept well within vertical margins, zero wall-of-red) */
        int var = tile_idx - 8;
        norm_strength = 5.4f;
        float dx_d[16], dy_d[16], dr_d[16];
        for (int k = 0; k < 16; k++) {
            dx_d[k] = fx_hash2d(k, var, 6461u);
            float side = (k & 1) ? 1.0f : -1.0f;
            dy_d[k] = side * (0.26f + fx_hash2d(k, var, 6462u) * 0.34f);
            dr_d[k] = 0.020f + fx_hash2d(k, var, 6463u) * 0.032f;
        }
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            float v_guard = fx_smoothstep(0.86f, 0.68f, fabsf(y));
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float n = fx_fbm(u, v, 6, 4, 3, 6400u + (uint32_t)var * 23u);
                float tau = u * (float)(2.0 * M_PI);
                /* Primary sleek pressurized cord (half-width ~0.13..0.24) */
                float c1_y = 0.09f * sinf(tau + (float)var * 1.4f) +
                             0.05f * cosf(tau * 2.0f - (float)var * 0.9f) + (n - 0.5f) * 0.07f;
                float c1_w = 0.17f + 0.055f * sinf(tau * 2.0f + 0.7f + (float)var) +
                             0.035f * cosf(tau * 3.0f - 1.1f) + (n - 0.5f) * 0.06f;
                float d1 = fabsf(y - c1_y);
                float cord1 = fx_clamp01(1.0f - d1 / (c1_w + 1e-4f));

                /* Secondary slender weaving helical filament */
                float c2_y = -0.18f * sinf(tau * 2.0f + 0.8f + (float)var * 1.9f) +
                             0.06f * cosf(tau + 0.4f);
                float c2_w = 0.065f + 0.025f * sinf(tau * 3.0f + 1.5f);
                float d2 = fabsf(y - c2_y);
                float cord2 = fx_clamp01(1.0f - d2 / (c2_w + 1e-4f)) * 0.86f;

                float field = fx_smax(cord1, cord2, 0.10f);

                /* Detached orbital spray micro-droplets wrapping seamlessly in U */
                for (int k = 0; k < 16; k++) {
                    float du = u - dx_d[k];
                    if (du >  0.5f) du -= 1.0f;
                    if (du < -0.5f) du += 1.0f;
                    float rx = du * 0.85f; /* slightly velocity-elongated along U */
                    float ry = y - dy_d[k];
                    float rk = dr_d[k];
                    float dd2 = rx * rx + ry * ry;
                    if (dd2 < rk * rk) {
                        float dm = 1.0f - sqrtf(dd2) / rk;
                        field = fx_smax(field, dm * 0.90f, 0.05f);
                    }
                }
                field *= v_guard;
                float alpha = fx_smoothstep(0.08f, 0.24f, field);
                float et = fx_clamp01((field - 0.08f) / 0.36f);
                float dome = powf(sinf(et * (float)(0.5 * M_PI)), 0.70f);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 246; col_tile[idx * 4 + 2] = 246;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = dome * alpha;
                bbuf[idx] = fx_clamp01(cord1 * 0.88f + cord2 * 0.35f);
                abuf[idx] = fx_clamp01(0.40f * n + 0.60f * field);
            }
        }
    } else if (tile_idx <= 12) {
        /* 10..12: Wet torn anatomical flesh & striated dark muscle chunks */
        int var = tile_idx - 10;
        norm_strength = 6.8f;
        const float sx = (var == 0) ? 1.24f : ((var == 1) ? 0.84f : 1.12f);
        const float sy = (var == 0) ? 0.82f : ((var == 1) ? 1.28f : 0.90f);
        const float rot = (float)var * 1.22f + 0.42f;
        const float cr = cosf(rot), sr = sinf(rot);
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float rx = (x * cr - y * sr) * sx;
                float ry = (x * sr + y * cr) * sy;
                float r = sqrtf(rx * rx + ry * ry);
                float ang = atan2f(ry, rx);
                float n = fx_fbm(u, v, 6, 6, 4, 6500u + (uint32_t)var * 31u);
                float n_fine = fx_fbm(u, v, 14, 14, 3, 6540u + (uint32_t)var * 29u);
                /* Anisotropic muscle fiber bundles + connective fascia crevices */
                float fu = (rx * 0.5f + 0.5f) + (n - 0.5f) * 0.14f;
                float fv = (ry * 0.5f + 0.5f) + (n - 0.5f) * 0.14f;
                float fiber = fx_fbm(fu * 2.4f, fv * 0.7f, 10, 4, 3, 6520u + (uint32_t)var);
                float crevice = fabsf(fx_fbm(u, v, 8, 8, 3, 6570u + (uint32_t)var) - 0.5f) * 2.0f;
                float edge_r = 0.56f
                    + 0.10f * sinf(ang * 2.0f + (float)var * 2.1f)
                    + 0.08f * cosf(ang * 3.0f - (float)var * 0.9f)
                    + 0.06f * sinf(ang * 5.0f + 0.8f)
                    + 0.04f * cosf(ang * 7.0f - 1.3f)
                    + (n - 0.5f) * 0.30f;
                float alpha = fx_smoothstep(edge_r + 0.035f, edge_r - 0.030f, r) *
                              fx_smoothstep(0.94f, 0.82f, sqrtf(x * x + y * y));
                float dome = fx_clamp01(1.0f - r / (edge_r + 1e-4f));
                float bulk = powf(dome, 0.62f);
                /* Realistic dark visceral muscle tissue + wet fascia ridges (matches Q2 3D gibs) */
                float sinew = fx_smoothstep(0.62f, 0.90f, fiber) * bulk;
                float dark_seam = fx_smoothstep(0.18f, 0.02f, crevice) * 0.65f;
                float r_c = (0.26f + 0.24f * fiber * (0.4f + 0.6f * bulk) + 0.10f * sinew) * (1.0f - 0.36f * dark_seam);
                float g_c = (0.024f + 0.044f * fiber * bulk + 0.085f * sinew) * (1.0f - 0.38f * dark_seam);
                float b_c = (0.020f + 0.036f * fiber * bulk + 0.072f * sinew) * (1.0f - 0.38f * dark_seam);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(r_c);
                col_tile[idx * 4 + 1] = fx_u8(g_c);
                col_tile[idx * 4 + 2] = fx_u8(b_c);
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = fx_clamp01(bulk * 0.70f + fiber * 0.20f + n_fine * 0.10f - dark_seam * 0.16f) * alpha;
                bbuf[idx] = bulk;
                abuf[idx] = n;
            }
        }
    } else if (tile_idx <= 14) {
        /* 13..14: Jagged fractured cortical bone shards with blood-soaked snapped marrow ends */
        int var = tile_idx - 13;
        norm_strength = 6.8f;
        const float tilt = var ? -0.18f : 0.14f;
        const float ct = cosf(tilt), st = sinf(tilt);
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y0 = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x0 = u * 2.0f - 1.0f;
                float x = x0 * ct - y0 * st;
                float y = x0 * st + y0 * ct;
                float n = fx_fbm(u, v, 8, 8, 3, 6600u + (uint32_t)var * 19u);
                float grain = fx_fbm(u * 3.0f, v * 0.8f, 12, 4, 3, 6640u + (uint32_t)var * 23u);

                /* Organic slightly curved cortical bone shaft + flared knuckle on one side */
                float curve = (var ? -0.09f : 0.10f) * x * x + (n - 0.5f) * 0.05f;
                float yc = y - curve;
                float flare = var ? fx_smoothstep(-0.20f, -0.78f, x) : fx_smoothstep(0.20f, 0.78f, x);
                float half_w = 0.105f + 0.085f * flare + 0.030f * sinf(x * 5.2f + (float)var * 1.6f) +
                               (n - 0.5f) * 0.045f;
                /* Diagonal jagged snapped fracture ends comfortably inside tile margins (zero border clip) */
                float jag_l = -0.62f + (yc * (var ? 0.70f : -0.78f)) +
                              0.07f * sinf(yc * 28.0f + 0.6f) + (n - 0.5f) * 0.12f;
                float jag_r =  0.60f + (yc * (var ? -0.74f : 0.65f)) +
                              0.07f * cosf(yc * 24.0f - 0.4f) + (n - 0.5f) * 0.12f;
                float in_y = fx_smoothstep(half_w + 0.022f, half_w - 0.022f, fabsf(yc));
                float in_x = fx_smoothstep(jag_l - 0.025f, jag_l + 0.025f, x) *
                             fx_smoothstep(jag_r + 0.025f, jag_r - 0.025f, x);
                float margin_guard = fx_smoothstep(0.86f, 0.74f, max(fabsf(x0), fabsf(y0)));
                float inside = in_y * in_x * margin_guard;
                float cyl = sqrtf(fx_clamp01(1.0f - (yc * yc) / (half_w * half_w + 1e-4f)));
                /* Blood staining on snapped ends & recessed marrow fracture channel */
                float end_prox = max(fx_smoothstep(jag_l + 0.36f, jag_l + 0.02f, x),
                                     fx_smoothstep(jag_r - 0.36f, jag_r - 0.02f, x));
                float blood_stain = fx_clamp01(end_prox * (0.68f + 0.52f * n) +
                                               fx_smoothstep(0.68f, 0.88f, grain) * 0.22f);
                float marrow_dip = end_prox * fx_smoothstep(0.45f, 0.90f, cyl) * 0.42f;
                float iv_r = 0.86f - 0.12f * (1.0f - cyl) - 0.08f * grain;
                float iv_g = 0.80f - 0.14f * (1.0f - cyl) - 0.09f * grain;
                float iv_b = 0.68f - 0.16f * (1.0f - cyl) - 0.08f * grain;
                float r_c = fx_lerp(iv_r, 0.36f, blood_stain);
                float g_c = fx_lerp(iv_g, 0.032f, blood_stain);
                float b_c = fx_lerp(iv_b, 0.026f, blood_stain);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(r_c);
                col_tile[idx * 4 + 1] = fx_u8(g_c);
                col_tile[idx * 4 + 2] = fx_u8(b_c);
                col_tile[idx * 4 + 3] = fx_u8(inside);
                hbuf[idx] = fx_clamp01(cyl * 0.82f + grain * 0.18f - marrow_dip) * inside;
                bbuf[idx] = cyl * inside;
                abuf[idx] = n;
            }
        }
    } else {
        /* 15: Streamlined ballistic liquid teardrop streak (+U head with clean margin, pinched wake + trailing beads) */
        norm_strength = 6.6f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float n = fx_fbm(u, v, 8, 6, 3, 6700u);
                /* Compact glossy leading meniscus head centered at u=0.73, zero right-edge clip */
                float hx = (u - 0.73f) / 0.135f;
                float hy = y / 0.235f;
                float head = fx_clamp01(1.0f - sqrtf(hx * hx + hy * hy));
                /* Slender pinched aerodynamic wake tapering cleanly from u=0.72 back to u=0.18 */
                float tw_t = fx_clamp01((u - 0.16f) / 0.56f);
                float pinch = 0.022f + 0.165f * powf(tw_t, 1.45f) * (0.88f + 0.12f * sinf(u * 26.0f));
                float tail = fx_clamp01(1.0f - fabsf(y) / (pinch + 1e-4f)) *
                             fx_smoothstep(0.14f, 0.24f, u) * fx_smoothstep(0.84f, 0.70f, u);
                /* Two tiny detached trailing Rayleigh beads in the wake */
                float b1 = fx_clamp01(1.0f - sqrtf(((u - 0.13f) / 0.042f) * ((u - 0.13f) / 0.042f) +
                                                   ((y - 0.02f) / 0.055f) * ((y - 0.02f) / 0.055f)));
                float b2 = fx_clamp01(1.0f - sqrtf(((u - 0.29f) / 0.032f) * ((u - 0.29f) / 0.032f) +
                                                   ((y + 0.16f) / 0.042f) * ((y + 0.16f) / 0.042f)));
                float field = fx_smax(head, tail * 0.92f, 0.14f);
                field = fx_smax(field, max(b1 * 0.85f, b2 * 0.72f), 0.05f);
                field *= fx_smoothstep(0.95f, 0.86f, u) * fx_smoothstep(0.05f, 0.10f, u);
                float alpha = fx_smoothstep(0.08f, 0.22f, field);
                float et = fx_clamp01((field - 0.08f) / 0.34f);
                float dome = powf(sinf(et * (float)(0.5 * M_PI)), 0.70f);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 248; col_tile[idx * 4 + 2] = 248;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = dome * alpha;
                bbuf[idx] = fx_clamp01(field);
                abuf[idx] = fx_clamp01(0.35f * n + 0.65f * field);
            }
        }
    }

    fx_height_to_normals(hbuf, ts, norm_strength, periodic_x, nrm_tile, bbuf, abuf);
}

/* =========================================================================
 * 3. Dedicated 4x4 PBR Wet-Blood Decal Atlas (16 tiles, v6 glassy meniscus)
 *    blood_atlas:  R=thickness, G=mottle, B=arrival(0..1), A=alpha
 *    blood_normal: RG=glassy meniscus normal, B=gloss/dome, A=edge-dry-first
 * ========================================================================= */

#define FX_BLOOD_MAX_DROPS  44
#define FX_BLOOD_MAX_SPINES 14

static void fx_gen_blood_decal_tile(int tile_idx, int ts, byte *col_tile, byte *nrm_tile,
                                    float *hbuf, float *bbuf, float *abuf)
{
    const float inv_ts = 1.0f / (float)ts;
    /* Calibrated for ts=128 baseline; fx_height_to_normals scales by ts/128 */
    const float norm_strength = 4.9f;

    float lx[FX_BLOOD_MAX_DROPS], ly[FX_BLOOD_MAX_DROPS], lr[FX_BLOOD_MAX_DROPS];
    float ca[FX_BLOOD_MAX_DROPS], sa[FX_BLOOD_MAX_DROPS], inv_el[FX_BLOOD_MAX_DROPS];
    float inv_lr[FX_BLOOD_MAX_DROPS], lr_sq[FX_BLOOD_MAX_DROPS];
    float bbx0[FX_BLOOD_MAX_DROPS], bbx1[FX_BLOOD_MAX_DROPS];
    float bby0[FX_BLOOD_MAX_DROPS], bby1[FX_BLOOD_MAX_DROPS];
    int lcount = 0;

    float sp_ang[FX_BLOOD_MAX_SPINES], sp_len[FX_BLOOD_MAX_SPINES], sp_w[FX_BLOOD_MAX_SPINES];
    float sp_cs[FX_BLOOD_MAX_SPINES], sp_sn[FX_BLOOD_MAX_SPINES];
    float sp_ox[FX_BLOOD_MAX_SPINES], sp_oy[FX_BLOOD_MAX_SPINES];
    int sp_count = 0;

    /* Gravity wall drip rivulet descriptors (tiles 7..9) */
    float dr_x0[5], dr_y0[5], dr_y1[5], dr_w[5], dr_phase[5], dr_amp[5], dr_spd[5];
    int dr_count = 0;

    /* Gib-skid fibrous swipe channel descriptors (tile 15) */
    float sk_y[6], sk_w[6], sk_len[6], sk_ph[6];
    int sk_count = 0;

    const bool is_burst   = (tile_idx <= 3);
    const bool is_streak  = (tile_idx >= 4 && tile_idx <= 6);
    const bool is_drip    = (tile_idx >= 7 && tile_idx <= 9);
    const bool is_pool    = (tile_idx >= 10 && tile_idx <= 12);
    const bool is_droplet = (tile_idx >= 13 && tile_idx <= 14);
    const bool is_skid    = (tile_idx == 15);

    if (is_burst) {
        /* 0..3: Organic high-velocity arterial spatter: ragged warped core + 6 asymmetric splash tongues + droplets */
        sp_count = 6;
        for (int s = 0; s < sp_count; s++) {
            float a = ((float)s / (float)sp_count) * (float)(2.0 * M_PI) +
                      (fx_hash2d(s, tile_idx, 7011u) - 0.5f) * 0.72f;
            sp_ang[s] = a;
            sp_cs[s] = cosf(a);
            sp_sn[s] = sinf(a);
            sp_ox[s] = sp_cs[s] * 0.06f + (fx_hash2d(s, tile_idx, 7014u) - 0.5f) * 0.08f;
            sp_oy[s] = sp_sn[s] * 0.06f + (fx_hash2d(s, tile_idx, 7015u) - 0.5f) * 0.08f;
            sp_len[s] = 0.24f + powf(fx_hash2d(s, tile_idx, 7012u), 0.80f) * 0.42f;
            sp_w[s]   = 0.042f + fx_hash2d(s, tile_idx, 7013u) * 0.048f;
        }
        lcount = 38;
        for (int k = 0; k < lcount; k++) {
            float ang, dist, rad, el;
            if (k < 9) {
                ang = fx_hash2d(k, tile_idx, 7001u) * (float)(2.0 * M_PI);
                dist = (k == 0) ? 0.0f : (0.05f + fx_hash2d(k, tile_idx, 7002u) * 0.20f);
                rad = (k == 0) ? 0.25f : (0.10f + fx_hash2d(k, tile_idx, 7003u) * 0.13f);
                el = 1.08f + fx_hash2d(k, tile_idx, 7004u) * 0.45f;
            } else if (k < 15) {
                int si = k - 9;
                ang = sp_ang[si] + (fx_hash2d(k, tile_idx, 7005u) - 0.5f) * 0.16f;
                dist = sp_len[si] + 0.04f + fx_hash2d(k, tile_idx, 7002u) * 0.14f;
                rad = 0.024f + fx_hash2d(k, tile_idx, 7003u) * 0.040f;
                el = 1.65f + fx_hash2d(k, tile_idx, 7004u) * 1.15f;
            } else {
                ang = fx_hash2d(k, tile_idx, 7001u) * (float)(2.0 * M_PI);
                dist = 0.26f + powf(fx_hash2d(k, tile_idx, 7002u), 0.72f) * 0.58f;
                rad = 0.014f + powf(fx_hash2d(k, tile_idx, 7003u), 2.0f) * 0.052f;
                el = 1.20f + fx_hash2d(k, tile_idx, 7004u) * 1.15f;
            }
            lx[k] = cosf(ang) * dist;
            ly[k] = sinf(ang) * dist;
            lr[k] = rad;
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
            inv_el[k] = 1.0f / el;
            inv_lr[k] = 1.0f / (rad + 1e-4f);
            lr_sq[k] = (rad + 1e-4f) * (rad + 1e-4f);
            float br = rad * el + 0.02f;
            bbx0[k] = lx[k] - br; bbx1[k] = lx[k] + br;
            bby0[k] = ly[k] - br; bby1[k] = ly[k] + br;
        }
    } else if (is_streak) {
        /* 4..6: Directional exit-wound cast-off spray (+U): ragged wet head + 5 organic splash tongues + scattered comets */
        sp_count = 5;
        for (int s = 0; s < sp_count; s++) {
            float spread = (fx_hash2d(s, tile_idx, 7111u) - 0.5f) * 0.68f;
            sp_ang[s] = spread;
            sp_cs[s] = cosf(spread);
            sp_sn[s] = sinf(spread);
            sp_ox[s] = -0.56f + fx_hash2d(s, tile_idx, 7112u) * 0.26f;
            sp_oy[s] = (fx_hash2d(s, tile_idx, 7113u) - 0.5f) * 0.30f;
            sp_len[s] = 0.42f + fx_hash2d(s, tile_idx, 7114u) * 0.72f;
            sp_w[s]   = 0.042f + fx_hash2d(s, tile_idx, 7115u) * 0.052f;
        }
        lcount = 36;
        for (int k = 0; k < lcount; k++) {
            float rad, el, ang;
            if (k < 8) {
                /* Dense ragged impact head at -U */
                float t0 = fx_hash2d(k, tile_idx, 7101u);
                lx[k] = -0.56f + t0 * 0.34f;
                ly[k] = (fx_hash2d(k, tile_idx, 7102u) - 0.5f) * 0.34f;
                rad = 0.095f + fx_hash2d(k, tile_idx, 7103u) * 0.085f;
                el = 1.55f + fx_hash2d(k, tile_idx, 7104u) * 0.75f;
                ang = (ly[k]) * 0.35f;
            } else {
                /* Velocity-sheared exclamation drops & chaotic spray fanning toward +U */
                float t0 = fx_hash2d(k, tile_idx, 7101u);
                lx[k] = -0.36f + t0 * 1.18f;
                ly[k] = (fx_hash2d(k, tile_idx, 7102u) - 0.5f) * (0.30f + 0.72f * t0);
                rad = (0.016f + powf(fx_hash2d(k, tile_idx, 7103u), 1.85f) * 0.050f) * (1.15f - 0.40f * t0);
                el = 1.65f + fx_hash2d(k, tile_idx, 7104u) * 1.85f;
                ang = atan2f(ly[k], lx[k] + 0.70f);
            }
            lr[k] = rad;
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
            inv_el[k] = 1.0f / el;
            inv_lr[k] = 1.0f / (rad + 1e-4f);
            lr_sq[k] = (rad + 1e-4f) * (rad + 1e-4f);
            float br = rad * el + 0.02f;
            bbx0[k] = lx[k] - br; bbx1[k] = lx[k] + br;
            bby0[k] = ly[k] - br; bby1[k] = ly[k] + br;
        }
    } else if (is_drip) {
        /* 7..9: Ragged warped wall-impact splatter crown + 2..3 slender sinuous gravity rivulets with bulbous teardrop tips */
        const float crown_cx = (fx_hash2d(0, tile_idx, 7220u) - 0.5f) * 0.16f;
        const float crown_cy = -0.58f;
        /* Ragged splatter crown lobes + micro-satellites around impact point */
        lcount = 26;
        for (int k = 0; k < lcount; k++) {
            float ang = fx_hash2d(k, tile_idx, 7221u) * (float)(2.0 * M_PI);
            float rad, el;
            if (k < 9) {
                float d = (k == 0) ? 0.0f : (0.04f + fx_hash2d(k, tile_idx, 7222u) * 0.22f);
                lx[k] = crown_cx + cosf(ang) * d * 1.38f;
                ly[k] = crown_cy + sinf(ang) * d * 0.70f;
                rad = (k == 0) ? 0.135f : (0.048f + fx_hash2d(k, tile_idx, 7223u) * 0.075f);
                el = 1.25f + fx_hash2d(k, tile_idx, 7224u) * 0.70f;
            } else {
                float d = 0.16f + fx_hash2d(k, tile_idx, 7222u) * 0.38f;
                lx[k] = crown_cx + cosf(ang) * d * 1.40f;
                ly[k] = crown_cy + sinf(ang) * d * 0.75f;
                rad = 0.012f + powf(fx_hash2d(k, tile_idx, 7223u), 1.85f) * 0.032f;
                el = 1.30f + fx_hash2d(k, tile_idx, 7224u) * 1.15f;
            }
            lr[k] = rad;
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
            inv_el[k] = 1.0f / el;
            inv_lr[k] = 1.0f / (rad + 1e-4f);
            lr_sq[k] = (rad + 1e-4f) * (rad + 1e-4f);
            float br = rad * el + 0.02f;
            bbx0[k] = lx[k] - br; bbx1[k] = lx[k] + br;
            bby0[k] = ly[k] - br; bby1[k] = ly[k] + br;
        }
        /* 2..3 organically rooted slender rivulets emerging directly from thick crown lobes */
        dr_count = (tile_idx == 8) ? 3 : 2;
        for (int k = 0; k < dr_count; k++) {
            float slot = ((float)k + 0.5f) / (float)dr_count - 0.5f;
            dr_x0[k] = crown_cx + slot * 0.36f + (fx_hash2d(k, tile_idx, 7201u) - 0.5f) * 0.10f;
            dr_y0[k] = crown_cy + 0.02f + fx_hash2d(k, tile_idx, 7206u) * 0.06f;
            bool primary = (k == (tile_idx % dr_count));
            dr_y1[k] = primary ? (0.66f + fx_hash2d(k, tile_idx, 7202u) * 0.18f)
                               : (0.08f + fx_hash2d(k, tile_idx, 7202u) * 0.44f);
            dr_w[k]  = primary ? (0.028f + fx_hash2d(k, tile_idx, 7203u) * 0.014f)
                               : (0.016f + fx_hash2d(k, tile_idx, 7203u) * 0.012f);
            dr_phase[k] = fx_hash2d(k, tile_idx, 7204u) * 6.283f;
            dr_amp[k]   = 0.018f + fx_hash2d(k, tile_idx, 7205u) * 0.028f;
            dr_spd[k]   = primary ? 0.96f : (0.76f + fx_hash2d(k, tile_idx, 7207u) * 0.22f);
        }
    } else if (is_pool) {
        /* 10..12: Asymmetric multi-lobed creeping viscous floor puddles (no neat circular pancakes!) */
        lcount = 28;
        const float bias_ang = fx_hash2d(0, tile_idx, 7299u) * (float)(2.0 * M_PI);
        for (int k = 0; k < lcount; k++) {
            float ang, dist, rad, el;
            if (k == 0) {
                /* Offset primary core so pool never reads as a centered oval stamp */
                ang = bias_ang;
                dist = 0.06f;
                rad = 0.33f;
                el = 1.26f;
            } else if (k < 7) {
                /* 6 irregular directional creeping runoff fingers */
                ang = bias_ang + ((float)(k - 1) / 6.0f) * (float)(2.0 * M_PI) +
                      (fx_hash2d(k, tile_idx, 7301u) - 0.5f) * 0.72f;
                dist = 0.17f + fx_hash2d(k, tile_idx, 7302u) * 0.34f;
                rad = 0.14f + fx_hash2d(k, tile_idx, 7303u) * 0.16f;
                el = 1.42f + fx_hash2d(k, tile_idx, 7304u) * 0.88f;
            } else if (k < 14) {
                /* Secondary uneven pools & bridging lobes */
                ang = fx_hash2d(k, tile_idx, 7301u) * (float)(2.0 * M_PI);
                dist = 0.10f + fx_hash2d(k, tile_idx, 7302u) * 0.39f;
                rad = 0.10f + fx_hash2d(k, tile_idx, 7303u) * 0.13f;
                el = 1.18f + fx_hash2d(k, tile_idx, 7304u) * 0.65f;
            } else {
                /* Fine stray splash droplets around the puddle perimeter */
                ang = fx_hash2d(k, tile_idx, 7301u) * (float)(2.0 * M_PI);
                dist = 0.50f + fx_hash2d(k, tile_idx, 7302u) * 0.34f;
                rad = 0.016f + powf(fx_hash2d(k, tile_idx, 7303u), 1.80f) * 0.042f;
                el = 1.15f + fx_hash2d(k, tile_idx, 7304u) * 0.58f;
            }
            lx[k] = cosf(ang) * dist;
            ly[k] = sinf(ang) * dist;
            lr[k] = rad;
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
            inv_el[k] = 1.0f / el;
            inv_lr[k] = 1.0f / (rad + 1e-4f);
            lr_sq[k] = (rad + 1e-4f) * (rad + 1e-4f);
            float br = rad * el + 0.02f;
            bbx0[k] = lx[k] - br; bbx1[k] = lx[k] + br;
            bby0[k] = ly[k] - br; bby1[k] = ly[k] + br;
        }
    } else if (is_droplet) {
        /* 13..14: Power-law spatter fallout (4 medium, 12 small, 24 pinpoint micro-droplets) */
        lcount = 40;
        for (int k = 0; k < lcount; k++) {
            float ang = fx_hash2d(k, tile_idx, 7401u) * (float)(2.0 * M_PI);
            float dist = 0.05f + powf(fx_hash2d(k, tile_idx, 7402u), 0.68f) * 0.74f;
            float rad = (k < 4)  ? (0.048f + fx_hash2d(k, tile_idx, 7403u) * 0.032f)
                      : (k < 16) ? (0.024f + fx_hash2d(k, tile_idx, 7403u) * 0.022f)
                                 : (0.012f + fx_hash2d(k, tile_idx, 7403u) * 0.014f);
            float el = 1.08f + fx_hash2d(k, tile_idx, 7404u) * 0.48f;
            lx[k] = cosf(ang) * dist;
            ly[k] = sinf(ang) * dist;
            lr[k] = rad;
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
            inv_el[k] = 1.0f / el;
            inv_lr[k] = 1.0f / (rad + 1e-4f);
            lr_sq[k] = (rad + 1e-4f) * (rad + 1e-4f);
            float br = rad * el + 0.02f;
            bbx0[k] = lx[k] - br; bbx1[k] = lx[k] + br;
            bby0[k] = ly[k] - br; bby1[k] = ly[k] + br;
        }
    } else {
        /* 15: Organic single-body gib-skid wet contact smear (+U): heavy touchdown heel + wide uneven drag wipe + micro-spatter */
        sk_count = 3;
        sk_y[0] =  0.00f; sk_w[0] = 0.21f; sk_len[0] = 1.38f; sk_ph[0] = 0.4f;
        sk_y[1] = -0.09f; sk_w[1] = 0.13f; sk_len[1] = 1.05f; sk_ph[1] = 2.1f;
        sk_y[2] =  0.11f; sk_w[2] = 0.11f; sk_len[2] = 0.92f; sk_ph[2] = 4.3f;
        lcount = 20;
        for (int k = 0; k < lcount; k++) {
            if (k < 6) {
                /* Messy wet touchdown blotch at -U heel */
                float t0 = fx_hash2d(k, 15, 7461u);
                lx[k] = -0.62f + t0 * 0.24f;
                ly[k] = (fx_hash2d(k, 15, 7462u) - 0.5f) * 0.30f;
                float rad = 0.085f + fx_hash2d(k, 15, 7463u) * 0.075f;
                float el = 1.35f + fx_hash2d(k, 15, 7464u) * 0.65f;
                lr[k] = rad; ca[k] = 1.0f; sa[k] = 0.0f;
                inv_el[k] = 1.0f / el; inv_lr[k] = 1.0f / (rad + 1e-4f);
                lr_sq[k] = (rad + 1e-4f) * (rad + 1e-4f);
                float br = rad * el + 0.02f;
                bbx0[k] = lx[k] - br; bbx1[k] = lx[k] + br;
                bby0[k] = ly[k] - br; bby1[k] = ly[k] + br;
            } else {
                float t0 = fx_hash2d(k, 15, 7461u);
                lx[k] = -0.58f + t0 * 1.36f;
                ly[k] = (fx_hash2d(k, 15, 7462u) - 0.5f) * 0.68f;
                float rad = 0.014f + powf(fx_hash2d(k, 15, 7463u), 1.9f) * 0.032f;
                float el = 1.45f + fx_hash2d(k, 15, 7464u) * 1.50f;
                lr[k] = rad; ca[k] = 1.0f; sa[k] = 0.0f;
                inv_el[k] = 1.0f / el; inv_lr[k] = 1.0f / (rad + 1e-4f);
                lr_sq[k] = (rad + 1e-4f) * (rad + 1e-4f);
                float br = rad * el + 0.02f;
                bbx0[k] = lx[k] - br; bbx1[k] = lx[k] + br;
                bby0[k] = ly[k] - br; bby1[k] = ly[k] + br;
            }
        }
    }

    const float smax_k = is_pool ? 0.20f : 0.09f;

    for (int py = 0; py < ts; py++) {
        float v = ((float)py + 0.5f) * inv_ts;
        float y = v * 2.0f - 1.0f;
        float y2 = y * y;
        float edge_y_guard = fx_smoothstep(0.96f, 0.86f, fabsf(y));

        /* Hoist per-row gravity drip rivulet parameters */
        float drip_cx[5], drip_tip[5], drip_inv_w[5], drip_cap[5], drip_bead_y[5], drip_bead_r[5];
        if (is_drip) {
            for (int k = 0; k < dr_count; k++) {
                float span = max(dr_y1[k] - dr_y0[k], 0.10f);
                float t = fx_clamp01((y - dr_y0[k]) / span);
                drip_cx[k] = dr_x0[k] + sinf((y - dr_y0[k]) * 7.2f + dr_phase[k]) * dr_amp[k] *
                             fx_smoothstep(0.0f, 0.25f, t);
                drip_tip[k] = t;
                /* Subtle capillary pinch in mid-stem, heavy glossy teardrop swell at tip */
                float tip_bulge = fx_smoothstep(0.72f, 0.96f, t) * 0.78f;
                float neck_pinch = 1.0f - 0.28f * sinf(t * (float)M_PI);
                float w_here = dr_w[k] * (neck_pinch + tip_bulge);
                drip_inv_w[k] = 1.0f / (w_here + 1e-4f);
                drip_cap[k] = fx_smoothstep(dr_y0[k] - 0.05f, dr_y0[k] + 0.06f, y) *
                              fx_smoothstep(dr_y1[k] + dr_w[k] * 1.65f, dr_y1[k] - dr_w[k] * 0.25f, y);
                drip_bead_y[k] = dr_y1[k];
                drip_bead_r[k] = dr_w[k] * 1.88f;
            }
        }

        for (int px = 0; px < ts; px++) {
            float u = ((float)px + 0.5f) * inv_ts;
            float x = u * 2.0f - 1.0f;
            float r2 = x * x + y2;
            int idx = py * ts + px;

            if (!is_drip && !is_streak && !is_skid && r2 >= 0.9216f) {
                col_tile[idx * 4 + 0] = 0; col_tile[idx * 4 + 1] = 128;
                col_tile[idx * 4 + 2] = 255; col_tile[idx * 4 + 3] = 0;
                hbuf[idx] = 0.0f; bbuf[idx] = 0.0f; abuf[idx] = 1.0f;
                continue;
            }

            float r = sqrtf(r2);
            /* Low-frequency organic contour warp + fine coagulation mottle (for color/dry, NOT bumpy height!) */
            float n = fx_fbm(u, v, 5, 5, 3, 7500u + (uint32_t)tile_idx * 37u);
            float mottle = fx_fbm(u, v, 14, 14, 3, 7600u + (uint32_t)tile_idx * 37u);

            float field = 0.0f;
            float arrival = 0.10f;
            float pool_wx = x, pool_wy = y;

            if (is_pool || is_burst || is_drip) {
                /* 2-octave smooth domain warp breaks circle symmetry into organic liquid contours */
                const float wamp = is_pool ? 0.34f : (is_drip ? 0.16f : 0.20f);
                float wx = (fx_fbm(u, v, 4, 4, 2, 7710u + (uint32_t)tile_idx * 19u) - 0.5f) * wamp;
                float wy = (fx_fbm(u, v, 4, 4, 2, 7740u + (uint32_t)tile_idx * 19u) - 0.5f) * wamp;
                pool_wx = x + wx;
                pool_wy = y + wy;
            }

            if (is_drip) {
                /* Ragged domain-warped wall-impact crown + micro-satellites */
                float crown = 0.0f;
                for (int k = 0; k < lcount; k++) {
                    float tx = (k < 9) ? pool_wx : x;
                    float ty = (k < 9) ? pool_wy : y;
                    if (tx < bbx0[k] || tx > bbx1[k] || ty < bby0[k] || ty > bby1[k])
                        continue;
                    float px0 = tx - lx[k], py0 = ty - ly[k];
                    float along = (px0 * ca[k] + py0 * sa[k]) * inv_el[k];
                    float perp = -px0 * sa[k] + py0 * ca[k];
                    float d2 = along * along + perp * perp;
                    if (d2 >= lr_sq[k]) continue;
                    float m = 1.0f - sqrtf(d2) * inv_lr[k];
                    crown = fx_smax(crown, m, (k < 9) ? 0.14f : 0.05f);
                }
                crown = fx_clamp01(crown + (n - 0.5f) * 0.12f * fx_smoothstep(0.02f, 0.25f, crown));
                /* Monotonic downward arrival background prevents bilinear ghost outlines below tips */
                float bg_ramp = fx_lerp(0.14f, 0.99f, fx_clamp01((y + 0.58f) / 1.48f));
                float crown_arr = 0.08f * fx_clamp01(fabsf(y + 0.58f) * 2.2f);
                field = crown;
                arrival = fx_lerp(bg_ramp, crown_arr, fx_smoothstep(0.04f, 0.24f, crown));

                /* Sinuous rooted gravity rivulets + rounded teardrop tip beads */
                for (int k = 0; k < dr_count; k++) {
                    float riv = 0.0f;
                    if (drip_cap[k] > 1e-4f) {
                        float dx = fabsf(x - drip_cx[k]);
                        riv = fx_clamp01(1.0f - dx * drip_inv_w[k]) * drip_cap[k];
                    }
                    /* Explicit spherical teardrop bead at the tip of each rivulet */
                    float bdx = (x - drip_cx[k]) / (drip_bead_r[k] + 1e-4f);
                    float bdy = (y - drip_bead_y[k]) / (drip_bead_r[k] * 1.28f + 1e-4f);
                    float bd2 = bdx * bdx + bdy * bdy;
                    if (bd2 < 1.0f) {
                        float bead = 1.0f - sqrtf(bd2);
                        riv = fx_smax(riv, bead, 0.10f);
                    }
                    if (riv > field) {
                        arrival = fx_lerp(0.14f, 0.98f, fx_clamp01(drip_tip[k] / dr_spd[k]));
                    }
                    field = fx_smax(field, riv, 0.10f);
                }
                field *= fx_smoothstep(0.95f, 0.84f, fabsf(x)) * edge_y_guard;
            } else if (is_skid) {
                /* Organic single-body wet gib smear (+U) with dry-brush tail break-up (zero parallel claw lines) */
                float streak_noise = fx_fbm(u * 0.8f, v * 3.8f, 4, 14, 3, 7850u);
                float edge_noise = (fx_fbm(u * 2.2f, v * 2.2f, 6, 6, 2, 7860u) - 0.5f) * 0.12f;
                float start_env = fx_smoothstep(-0.76f, -0.52f, x);
                for (int k = 0; k < sk_count; k++) {
                    float yc = sk_y[k] + sinf((x + 0.65f) * 2.4f + sk_ph[k]) * 0.05f + edge_noise;
                    float dy = fabsf(y - yc);
                    float t_along = fx_clamp01((x + 0.68f) / sk_len[k]);
                    if (t_along >= 1.0f) continue;
                    float w = sk_w[k] * (1.12f - 0.72f * powf(t_along, 0.85f));
                    if (dy < w) {
                        /* Smooth wet contact in heel; streaky dry-brush break-up toward tapering tail */
                        float breakup = fx_smoothstep(0.10f + 0.56f * t_along, 0.74f, streak_noise);
                        float ch = (1.0f - dy / (w + 1e-4f)) * start_env *
                                   fx_smoothstep(1.0f, 0.58f, t_along) *
                                   fx_lerp(1.0f, breakup, fx_smoothstep(0.26f, 0.88f, t_along));
                        field = fx_smax(field, ch, 0.14f);
                    }
                }
                for (int k = 0; k < lcount; k++) {
                    if (x < bbx0[k] || x > bbx1[k] || y < bby0[k] || y > bby1[k]) continue;
                    float px0 = x - lx[k], py0 = y - ly[k];
                    float along = (px0 * ca[k] + py0 * sa[k]) * inv_el[k];
                    float perp = -px0 * sa[k] + py0 * ca[k];
                    float d2 = along * along + perp * perp;
                    if (d2 >= lr_sq[k]) continue;
                    field = fx_smax(field, 1.0f - sqrtf(d2) * inv_lr[k], (k < 6) ? 0.15f : 0.05f);
                }
                field = fx_clamp01(field + (n - 0.5f) * 0.09f * fx_smoothstep(0.02f, 0.25f, field));
                field *= fx_smoothstep(0.95f, 0.82f, fabsf(x)) * edge_y_guard;
                arrival = fx_clamp01(0.05f + u * 0.90f);
            } else {
                /* Organic curved splash tongues for BURST & STREAK */
                for (int s = 0; s < sp_count; s++) {
                    float sx0 = x - sp_ox[s], sy0 = y - sp_oy[s];
                    float along = sx0 * sp_cs[s] + sy0 * sp_sn[s];
                    if (along < 0.0f || along > sp_len[s])
                        continue;
                    float t = along / sp_len[s];
                    float bend = sinf(t * 4.5f + (float)s * 1.7f) * 0.032f * t + (n - 0.5f) * 0.045f * t;
                    float perp = fabsf(-sx0 * sp_sn[s] + sy0 * sp_cs[s] + bend);
                    float w = sp_w[s] * (1.0f - 0.78f * powf(t, 0.78f));
                    if (perp < w) {
                        float sm = (1.0f - perp / (w + 1e-4f)) * fx_smoothstep(1.0f, 0.70f, t);
                        field = fx_smax(field, sm * 0.94f, 0.10f);
                    }
                }
                /* Lobes & power-law satellite droplets */
                for (int k = 0; k < lcount; k++) {
                    bool use_warp = (is_pool && k < 14) || (is_burst && k < 9);
                    float tx = use_warp ? pool_wx : x;
                    float ty = use_warp ? pool_wy : y;
                    if (tx < bbx0[k] || tx > bbx1[k] || ty < bby0[k] || ty > bby1[k])
                        continue;
                    float px0 = tx - lx[k], py0 = ty - ly[k];
                    float along = (px0 * ca[k] + py0 * sa[k]) * inv_el[k];
                    float perp = -px0 * sa[k] + py0 * ca[k];
                    float d2 = along * along + perp * perp;
                    if (d2 >= lr_sq[k])
                        continue;
                    float m = 1.0f - sqrtf(d2) * inv_lr[k];
                    float sk = (is_pool && k >= 14) ? 0.05f : (is_droplet ? 0.04f : (use_warp ? 0.16f : smax_k));
                    field = fx_smax(field, m, sk);
                }

                float perturb = (n - 0.5f) * (is_pool ? 0.09f : (is_droplet ? 0.04f : 0.08f));
                field = fx_clamp01(field + perturb * fx_smoothstep(0.02f, 0.20f, field));
                if (is_streak)
                    field *= fx_smoothstep(0.95f, 0.84f, fabsf(x)) * edge_y_guard;
                else
                    field *= fx_smoothstep(0.93f, 0.82f, r);

                if (is_pool) {
                    /* Domain-warped organic outward ooze along creeping fingers */
                    float wr = sqrtf(pool_wx * pool_wx + pool_wy * pool_wy);
                    arrival = fx_clamp01(0.06f + wr * 0.90f + (n - 0.5f) * 0.16f);
                } else if (is_streak) {
                    arrival = fx_clamp01(0.05f + u * 0.90f);
                } else {
                    arrival = fx_clamp01(0.06f + r * 0.86f);
                }
            }

            /* Porous-feathered capillary liquid perimeter + sessile-drop glassy meniscus dome!
             * Pools feather subtly at the soaked outer rim while droplets/splashes stay crisp. */
            float alpha = is_pool ? fx_smoothstep(0.055f, 0.190f, field)
                                  : fx_smoothstep(0.075f, 0.155f, field);
            float thickness = (field > 1e-4f) ? fx_clamp01(powf(field, is_pool ? 0.72f : 0.65f) * (0.86f + 0.28f * n)) : 0.0f;
            float edge_t = fx_clamp01((field - (is_pool ? 0.055f : 0.075f)) / 0.26f);
            float meniscus = powf(sinf(edge_t * (float)(0.5 * M_PI)), 0.70f);
            float cap_rim = 0.068f * sinf(edge_t * (float)M_PI) * fx_smoothstep(0.05f, 0.18f, edge_t);
            float dome = fx_clamp01((meniscus + cap_rim) * (0.985f + 0.015f * n));
            float dry_first = fx_clamp01(1.0f - thickness * 0.88f + (mottle - 0.5f) * 0.24f);

            col_tile[idx * 4 + 0] = fx_u8(thickness);
            col_tile[idx * 4 + 1] = fx_u8(mottle);
            col_tile[idx * 4 + 2] = fx_u8(arrival);
            col_tile[idx * 4 + 3] = fx_u8(alpha);
            hbuf[idx] = dome * alpha;
            bbuf[idx] = fx_clamp01(meniscus * 0.82f + thickness * 0.18f);
            abuf[idx] = dry_first;
        }
    }

    fx_height_to_normals(hbuf, ts, norm_strength, false, nrm_tile, bbuf, abuf);
}

/* =========================================================================
 * 4. Upgraded 4x4 Multi-Variant Impact Mark Atlas (16 tiles)
 *    0..3 bullet holes, 4..7 blast scorches, 8..9 blaster burns,
 *    10..11 rail molten spatters, 12 radial hot glow, 13..15 pellet/flechette chips
 * ========================================================================= */

static void fx_gen_impact_decal_tile(int tile_idx, int ts, byte *col_tile)
{
    const float inv_ts = 1.0f / (float)ts;
    for (int py = 0; py < ts; py++) {
        float v = ((float)py + 0.5f) * inv_ts;
        float y = v * 2.0f - 1.0f;
        for (int px = 0; px < ts; px++) {
            float u = ((float)px + 0.5f) * inv_ts;
            float x = u * 2.0f - 1.0f;
            float r = sqrtf(x * x + y * y);
            float ang = atan2f(y, x);
            float n1 = fx_fbm(u, v, 6, 6, 4, 8000u + (uint32_t)tile_idx * 41u);
            float n2 = fx_fbm(u * 2.0f, v * 2.0f, 12, 12, 3, 8100u + (uint32_t)tile_idx * 41u);
            float guard = fx_smoothstep(0.95f, 0.82f, r);
            float cr = 0.0f, cg = 0.0f, cb = 0.0f, ca = 0.0f;

            if (tile_idx <= 3) {
                /* 0..3: Bullet crater + chipped rim + radial cracks */
                float jag = r + (n1 - 0.5f) * 0.18f;
                float hole = fx_smoothstep(0.30f, 0.14f, jag);
                float chip = fx_smoothstep(0.58f, 0.24f, jag) * (1.0f - hole * 0.7f);
                float cracks = powf(fabsf(sinf(ang * (4.0f + (float)(tile_idx % 3)) + n1 * 3.0f)), 10.0f) *
                               fx_smoothstep(0.86f, 0.18f, r);
                ca = fx_clamp01(hole * 0.96f + chip * 0.52f + cracks * 0.42f) * guard;
                float shade = 0.04f + chip * (0.28f + 0.14f * n2) - cracks * 0.05f;
                cr = fx_clamp01(shade);
                cg = fx_clamp01(shade * 0.96f);
                cb = fx_clamp01(shade * 0.92f);
            } else if (tile_idx <= 7) {
                /* 4..7: Blast scorch cloud with streaked soot rays & debris pepper */
                float rays = 0.5f + 0.5f * sinf(ang * (6.0f + (float)(tile_idx - 4)) + n1 * 4.5f);
                float rad = r / (0.68f + n1 * 0.26f + rays * 0.10f);
                float fall = fx_clamp01(1.0f - rad);
                float pepper = fx_smoothstep(0.76f, 0.90f, n2) * fx_smoothstep(0.88f, 0.25f, r);
                ca = fx_clamp01(powf(fall, 1.30f) * 0.90f + pepper * 0.35f) * guard;
                float soot = 0.03f + (1.0f - fall) * 0.08f + pepper * 0.06f;
                cr = soot * 1.05f; cg = soot * 0.96f; cb = soot * 0.88f;
            } else if (tile_idx <= 9) {
                /* 8..9: Blaster molten burn (charred outer ring + slag pit) */
                float rad = r + (n1 - 0.5f) * 0.16f;
                float outer = fx_smoothstep(0.84f, 0.12f, rad);
                float pit = fx_smoothstep(0.36f, 0.08f, rad);
                ca = fx_clamp01(powf(outer, 1.15f) * 0.92f) * guard;
                float rim = (0.10f + 0.16f * n2) * (1.0f - pit);
                cr = rim + pit * 0.26f; cg = rim * 0.85f + pit * 0.14f; cb = rim * 0.72f + pit * 0.06f;
            } else if (tile_idx <= 11) {
                /* 10..11: Railgun molten spatter scar */
                float rad = r + (n1 - 0.5f) * 0.20f;
                float spatter = powf(fabsf(sinf(ang * 9.0f + n2 * 4.0f)), 4.0f) * fx_smoothstep(0.90f, 0.25f, r);
                float core = fx_smoothstep(0.38f, 0.08f, rad);
                float outer = fx_smoothstep(0.84f, 0.18f, rad);
                ca = fx_clamp01(outer * 0.92f + spatter * 0.45f) * guard;
                cr = 0.06f + core * 0.22f + spatter * 0.10f;
                cg = 0.08f + core * 0.26f + spatter * 0.12f;
                cb = 0.10f + core * 0.32f + spatter * 0.14f;
            } else if (tile_idx == 12) {
                /* 12: Smooth radial hot-ember glow overlay */
                float g = expf(-r * r * 5.2f) * guard;
                cr = 1.0f; cg = 1.0f; cb = 1.0f; ca = g;
            } else {
                /* 13..15: Shotgun pellet / flechette crisp puncture chips */
                float jag = r + (n1 - 0.5f) * 0.14f;
                float hole = fx_smoothstep(0.26f, 0.10f, jag);
                float chip = fx_smoothstep(0.52f, 0.18f, jag);
                ca = fx_clamp01(hole * 0.94f + chip * 0.45f) * guard;
                float shade = 0.05f + chip * (1.0f - hole) * 0.26f;
                cr = shade; cg = shade * 0.97f; cb = shade * 0.93f;
            }

            int idx = py * ts + px;
            col_tile[idx * 4 + 0] = fx_u8(cr);
            col_tile[idx * 4 + 1] = fx_u8(cg);
            col_tile[idx * 4 + 2] = fx_u8(cb);
            col_tile[idx * 4 + 3] = fx_u8(ca);
        }
    }
}

static void fx_atlas_worker(void *user, uint32_t begin, uint32_t end,
                            job_exec_ctx_t *ctx)
{
    (void)ctx;
    const fx_atlas_job_t *job = (const fx_atlas_job_t *)user;
    const int ts = job->dim / job->grid;
    const size_t px_count = (size_t)ts * (size_t)ts;
    const bool need_hbuf = (job->kind <= 2);
    byte *col_tile = (byte *)malloc(px_count * 4u);
    byte *nrm_tile = job->nrm ? (byte *)malloc(px_count * 4u) : NULL;
    float *hbuf = need_hbuf ? (float *)malloc(px_count * sizeof(float)) : NULL;
    float *bbuf = need_hbuf ? (float *)malloc(px_count * sizeof(float)) : NULL;
    float *abuf = need_hbuf ? (float *)malloc(px_count * sizeof(float)) : NULL;
    if (!col_tile || (job->nrm && !nrm_tile) || (need_hbuf && (!hbuf || !bbuf || !abuf))) {
        free(col_tile); free(nrm_tile); free(hbuf); free(bbuf); free(abuf);
        return;
    }

    for (uint32_t t = begin; t < end; t++) {
        if (job->kind == 0) {
            fx_gen_main_tile((int)t, ts, col_tile, nrm_tile, hbuf, bbuf, abuf);
        } else if (job->kind == 1) {
            fx_gen_gore_tile((int)t, ts, col_tile, nrm_tile, hbuf, bbuf, abuf);
        } else if (job->kind == 2) {
            fx_gen_blood_decal_tile((int)t, ts, col_tile, nrm_tile, hbuf, bbuf, abuf);
        } else {
            fx_gen_impact_decal_tile((int)t, ts, col_tile);
        }
        if (job->col)
            fx_blit_tile(job->col, job->dim, job->grid, (int)t, col_tile);
        if (job->nrm)
            fx_blit_tile(job->nrm, job->dim, job->grid, (int)t, nrm_tile);
    }

    free(col_tile);
    free(nrm_tile);
    free(hbuf);
    free(bbuf);
    free(abuf);
}

static void fx_dispatch_atlas_tiles(const char *name, fx_atlas_job_t *job, uint32_t tile_count)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (Jobs_IsInitialized()) {
        Jobs_ParallelFor(name, tile_count, 2u, JOB_PRIORITY_NORMAL, fx_atlas_worker, job, NULL);
        return;
    }
#else
    (void)name;
#endif
    fx_atlas_worker(job, 0u, tile_count, NULL);
}

void R_EnhancedFX_GenerateMainAtlasRGBA(int dim, byte *color_out, byte *normal_out)
{
    if (dim < 64 || (!color_out && !normal_out))
        return;
    fx_atlas_job_t job = { dim, (int)R_FX_ATLAS_GRID_DIM, color_out, normal_out, 0 };
    fx_dispatch_atlas_tiles("fx_main_atlas", &job, R_FX_ATLAS_GRID_DIM * R_FX_ATLAS_GRID_DIM);
}

void R_EnhancedFX_GenerateGoreAtlasRGBA(int dim, byte *color_out, byte *normal_out)
{
    if (dim < 32 || (!color_out && !normal_out))
        return;
    fx_atlas_job_t job = { dim, (int)R_FX_GORE_GRID_DIM, color_out, normal_out, 1 };
    fx_dispatch_atlas_tiles("fx_gore_atlas", &job, R_FX_GORE_GRID_DIM * R_FX_GORE_GRID_DIM);
}

void R_EnhancedFX_GenerateBloodAtlasRGBA(int dim, byte *color_out, byte *normal_out)
{
    if (dim < 32 || (!color_out && !normal_out))
        return;
    fx_atlas_job_t job = { dim, (int)R_FX_BLOOD_GRID_DIM, color_out, normal_out, 2 };
    fx_dispatch_atlas_tiles("fx_blood_atlas", &job, R_FX_BLOOD_GRID_DIM * R_FX_BLOOD_GRID_DIM);
}

void R_EnhancedFX_GenerateImpactDecalAtlasRGBA(int dim, byte *color_out)
{
    if (dim < 32 || !color_out)
        return;
    fx_atlas_job_t job = { dim, (int)R_FX_DECAL_GRID_DIM, color_out, NULL, 3 };
    fx_dispatch_atlas_tiles("fx_decal_atlas", &job, R_FX_DECAL_GRID_DIM * R_FX_DECAL_GRID_DIM);
}

/* ---- Mod override + fs_cachepath binary cache loader ---- */

#ifndef FNTECH2_JOBS_TEST_ONLY
static const char *const k_mod_primary_paths[R_FX_ATLAS_COUNT] = {
    "textures/fntech2/fx/fx_atlas_color.png",
    "textures/fntech2/fx/fx_atlas_normal.png",
    "textures/fntech2/fx/gore_fx_color.png",
    "textures/fntech2/fx/gore_fx_normal.png",
    "textures/fntech2/decals/blood_atlas.png",
    "textures/fntech2/decals/blood_normal.png",
    "textures/fntech2/decals/decal_atlas.png",
};

static const char *const k_mod_q2rex_paths[R_FX_ATLAS_COUNT] = {
    "textures/q2rex/fx/fx_atlas_color.png",
    "textures/q2rex/fx/fx_atlas_normal.png",
    "textures/q2rex/fx/gore_fx_color.png",
    "textures/q2rex/fx/gore_fx_normal.png",
    "textures/q2rex/decals/blood_atlas.png",
    "textures/q2rex/decals/blood_normal.png",
    "textures/q2rex/decals/decal_atlas.png",
};

static bool fx_try_load_mod_override(r_fx_atlas_kind_t kind, byte **out_rgba, int *out_w, int *out_h)
{
    const char *candidates[2] = { k_mod_primary_paths[kind], k_mod_q2rex_paths[kind] };
    for (int i = 0; i < 2; i++) {
        void *file_data = NULL;
        int file_len = FS_LoadFile(candidates[i], &file_data);
        if (file_len <= 0 || !file_data)
            continue;
        int w = 0, h = 0;
        byte *rgba = NULL;
        bool ok = R_ImageCodec_DecodeMemoryMalloc((const byte *)file_data, (size_t)file_len,
                                                  "png", &w, &h, &rgba, NULL);
        FS_FreeFile(file_data);
        if (ok && rgba && w >= 64 && h >= 64 && w <= 4096 && h <= 4096) {
            *out_rgba = rgba;
            *out_w = w;
            *out_h = h;
            return true;
        }
        free(rgba);
    }
    return false;
}

static bool fx_build_cache_path(r_fx_atlas_kind_t kind, int dim, char *out, size_t out_size)
{
    char sub[64];
    Q_snprintf(sub, sizeof(sub), "fx_atlas_k%d_d%d_v%u.bin", (int)kind, dim, FX_ATLAS_CACHE_VERSION);
    return FS_Storage_BuildCacheFilePath(sub, out, out_size);
}

static bool fx_try_load_disk_cache(r_fx_atlas_kind_t kind, int dim, byte **out_rgba)
{
    char path[MAX_OSPATH];
    if (!fx_build_cache_path(kind, dim, path, sizeof(path)))
        return false;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;
    fx_atlas_cache_hdr_t hdr;
    if (fread(&hdr, sizeof(hdr), 1, fp) != 1 ||
        hdr.magic != FX_ATLAS_CACHE_MAGIC ||
        hdr.version != FX_ATLAS_CACHE_VERSION ||
        hdr.kind != (uint32_t)kind ||
        hdr.width != (uint32_t)dim ||
        hdr.height != (uint32_t)dim) {
        fclose(fp);
        return false;
    }
    size_t bytes = (size_t)dim * (size_t)dim * 4u;
    byte *buf = (byte *)malloc(bytes);
    if (!buf) {
        fclose(fp);
        return false;
    }
    if (fread(buf, 1, bytes, fp) != bytes) {
        free(buf);
        fclose(fp);
        return false;
    }
    fclose(fp);
    if (CRC_Block(buf, bytes) != hdr.crc32) {
        free(buf);
        return false;
    }
    *out_rgba = buf;
    return true;
}

static void fx_save_disk_cache(r_fx_atlas_kind_t kind, int dim, const byte *rgba)
{
    if (!rgba)
        return;
    char path[MAX_OSPATH];
    if (!fx_build_cache_path(kind, dim, path, sizeof(path)))
        return;
    if (FS_CreatePath(path) < 0)
        return;
    char tmp_path[MAX_OSPATH];
    if (Q_snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path) >= (int)sizeof(tmp_path))
        return;
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp)
        return;
    size_t bytes = (size_t)dim * (size_t)dim * 4u;
    fx_atlas_cache_hdr_t hdr = {
        .magic   = FX_ATLAS_CACHE_MAGIC,
        .version = FX_ATLAS_CACHE_VERSION,
        .kind    = (uint32_t)kind,
        .width   = (uint32_t)dim,
        .height  = (uint32_t)dim,
        .crc32   = CRC_Block(rgba, bytes),
    };
    bool ok = (fwrite(&hdr, sizeof(hdr), 1, fp) == 1) &&
              (fwrite(rgba, 1, bytes, fp) == bytes);
    if (fclose(fp) != 0)
        ok = false;
    if (ok) {
        (void)remove(path);
        if (rename(tmp_path, path) != 0)
            (void)remove(tmp_path);
    } else {
        (void)remove(tmp_path);
    }
}
#endif

static void fx_store_slot(r_fx_atlas_kind_t kind, byte *rgba, int w, int h, bool is_mod)
{
    fx_atlas_slot_t *s = &fx_atlas_slots[kind];
    free(s->rgba);
    s->rgba = rgba;
    s->width = w;
    s->height = h;
    s->generation = ++fx_atlas_gen_counter;
    s->loaded = (rgba != NULL);
    s->is_mod_override = is_mod && (rgba != NULL);
}

const byte *R_EnhancedFX_Atlas_Acquire(r_fx_atlas_kind_t kind,
                                       int requested_dim,
                                       int *out_width,
                                       int *out_height,
                                       uint32_t *out_generation)
{
    if (kind < 0 || kind >= R_FX_ATLAS_COUNT)
        return NULL;
    if (!R_EnhancedFX_IsEnabled())
        return NULL;
    if ((kind == R_FX_ATLAS_GORE_COLOR || kind == R_FX_ATLAS_GORE_NORMAL) &&
        !R_EnhancedFX_GoreEnabled())
        return NULL;
    if ((kind == R_FX_ATLAS_BLOOD_COLOR || kind == R_FX_ATLAS_BLOOD_NORMAL) &&
        !R_EnhancedFX_GoreEnabled() && !R_BloodDecals_HasPaint())
        return NULL;

    const int grid = (kind == R_FX_ATLAS_MAIN_COLOR || kind == R_FX_ATLAS_MAIN_NORMAL)
        ? (int)R_FX_ATLAS_GRID_DIM : (int)R_FX_BLOOD_GRID_DIM;
    int dim = Q_clip(requested_dim, 128, 2048);
    dim = (dim / grid) * grid;
    fx_atlas_slot_t *slot = &fx_atlas_slots[kind];
    if (slot->loaded && slot->rgba && (slot->is_mod_override || slot->width == dim)) {
        if (out_width) *out_width = slot->width;
        if (out_height) *out_height = slot->height;
        if (out_generation) *out_generation = slot->generation;
        return slot->rgba;
    }

#ifndef FNTECH2_JOBS_TEST_ONLY
    /* 1. Mod / loose override always wins */
    byte *mod_rgba = NULL;
    int mw = 0, mh = 0;
    if (fx_try_load_mod_override(kind, &mod_rgba, &mw, &mh)) {
        fx_store_slot(kind, mod_rgba, mw, mh, true);
        if (out_width) *out_width = slot->width;
        if (out_height) *out_height = slot->height;
        if (out_generation) *out_generation = slot->generation;
        return slot->rgba;
    }

    /* 2. Deterministic fs_cachepath binary cache */
    byte *cached = NULL;
    if (fx_try_load_disk_cache(kind, dim, &cached)) {
        fx_store_slot(kind, cached, dim, dim, false);
        if (out_width) *out_width = slot->width;
        if (out_height) *out_height = slot->height;
        if (out_generation) *out_generation = slot->generation;
        return slot->rgba;
    }
#endif

    /* 3. Clean-room parallel procedural synthesis (preserve any loaded single-slot mod override!) */
    size_t bytes = (size_t)dim * (size_t)dim * 4u;
    if (kind == R_FX_ATLAS_MAIN_COLOR || kind == R_FX_ATLAS_MAIN_NORMAL) {
        byte *c = (byte *)malloc(bytes);
        byte *n = (byte *)malloc(bytes);
        if (!c || !n) { free(c); free(n); return NULL; }
        R_EnhancedFX_GenerateMainAtlasRGBA(dim, c, n);
#ifndef FNTECH2_JOBS_TEST_ONLY
        fx_save_disk_cache(R_FX_ATLAS_MAIN_COLOR, dim, c);
        fx_save_disk_cache(R_FX_ATLAS_MAIN_NORMAL, dim, n);
#endif
        if (!fx_atlas_slots[R_FX_ATLAS_MAIN_COLOR].is_mod_override)
            fx_store_slot(R_FX_ATLAS_MAIN_COLOR, c, dim, dim, false);
        else
            free(c);
        if (!fx_atlas_slots[R_FX_ATLAS_MAIN_NORMAL].is_mod_override)
            fx_store_slot(R_FX_ATLAS_MAIN_NORMAL, n, dim, dim, false);
        else
            free(n);
    } else if (kind == R_FX_ATLAS_GORE_COLOR || kind == R_FX_ATLAS_GORE_NORMAL) {
        byte *c = (byte *)malloc(bytes);
        byte *n = (byte *)malloc(bytes);
        if (!c || !n) { free(c); free(n); return NULL; }
        R_EnhancedFX_GenerateGoreAtlasRGBA(dim, c, n);
#ifndef FNTECH2_JOBS_TEST_ONLY
        fx_save_disk_cache(R_FX_ATLAS_GORE_COLOR, dim, c);
        fx_save_disk_cache(R_FX_ATLAS_GORE_NORMAL, dim, n);
#endif
        if (!fx_atlas_slots[R_FX_ATLAS_GORE_COLOR].is_mod_override)
            fx_store_slot(R_FX_ATLAS_GORE_COLOR, c, dim, dim, false);
        else
            free(c);
        if (!fx_atlas_slots[R_FX_ATLAS_GORE_NORMAL].is_mod_override)
            fx_store_slot(R_FX_ATLAS_GORE_NORMAL, n, dim, dim, false);
        else
            free(n);
    } else if (kind == R_FX_ATLAS_BLOOD_COLOR || kind == R_FX_ATLAS_BLOOD_NORMAL) {
        byte *c = (byte *)malloc(bytes);
        byte *n = (byte *)malloc(bytes);
        if (!c || !n) { free(c); free(n); return NULL; }
        R_EnhancedFX_GenerateBloodAtlasRGBA(dim, c, n);
#ifndef FNTECH2_JOBS_TEST_ONLY
        fx_save_disk_cache(R_FX_ATLAS_BLOOD_COLOR, dim, c);
        fx_save_disk_cache(R_FX_ATLAS_BLOOD_NORMAL, dim, n);
#endif
        if (!fx_atlas_slots[R_FX_ATLAS_BLOOD_COLOR].is_mod_override)
            fx_store_slot(R_FX_ATLAS_BLOOD_COLOR, c, dim, dim, false);
        else
            free(c);
        if (!fx_atlas_slots[R_FX_ATLAS_BLOOD_NORMAL].is_mod_override)
            fx_store_slot(R_FX_ATLAS_BLOOD_NORMAL, n, dim, dim, false);
        else
            free(n);
    } else {
        byte *c = (byte *)malloc(bytes);
        if (!c) return NULL;
        R_EnhancedFX_GenerateImpactDecalAtlasRGBA(dim, c);
        fx_store_slot(R_FX_ATLAS_DECAL_COLOR, c, dim, dim, false);
#ifndef FNTECH2_JOBS_TEST_ONLY
        fx_save_disk_cache(R_FX_ATLAS_DECAL_COLOR, dim, c);
#endif
    }

    if (out_width) *out_width = slot->width;
    if (out_height) *out_height = slot->height;
    if (out_generation) *out_generation = slot->generation;
    return slot->rgba;
}

uint32_t R_EnhancedFX_Atlas_PeekGeneration(r_fx_atlas_kind_t kind, int requested_dim)
{
    if (kind < 0 || kind >= R_FX_ATLAS_COUNT)
        return 0u;
    const int grid = (kind == R_FX_ATLAS_MAIN_COLOR || kind == R_FX_ATLAS_MAIN_NORMAL)
        ? (int)R_FX_ATLAS_GRID_DIM : (int)R_FX_BLOOD_GRID_DIM;
    int dim = Q_clip(requested_dim, 128, 2048);
    dim = (dim / grid) * grid;
    const fx_atlas_slot_t *slot = &fx_atlas_slots[kind];
    if (slot->generation != 0u && (slot->is_mod_override || slot->width == dim))
        return slot->generation;
    return 0u;
}

void R_EnhancedFX_Atlas_ReleaseCpuPixels(void)
{
    /* Free uncompressed CPU RGBA copies after GPU upload (up to 52 MiB saved on 64-bit,
     * 13 MiB of VA saved on 32-bit); live renderer switches reload fast from fs_cachepath.
     * Keep width/height/generation/is_mod_override intact so PeekGeneration avoids reloads. */
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
        free(fx_atlas_slots[i].rgba);
        fx_atlas_slots[i].rgba = NULL;
        fx_atlas_slots[i].loaded = false;
    }
}

void R_EnhancedFX_Atlas_Invalidate(void)
{
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
        free(fx_atlas_slots[i].rgba);
        fx_atlas_slots[i].rgba = NULL;
        fx_atlas_slots[i].width = 0;
        fx_atlas_slots[i].height = 0;
        fx_atlas_slots[i].loaded = false;
        fx_atlas_slots[i].is_mod_override = false;
        fx_atlas_slots[i].generation = ++fx_atlas_gen_counter;
    }
}

void R_EnhancedFX_Atlas_Shutdown(void)
{
    R_EnhancedFX_Atlas_Invalidate();
}

uint64_t R_EnhancedFX_Atlas_GetRamBytes(void)
{
    uint64_t total = 0u;
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
        if (fx_atlas_slots[i].rgba) {
            total += (uint64_t)fx_atlas_slots[i].width * (uint64_t)fx_atlas_slots[i].height * 4u;
        }
    }
    return total;
}
