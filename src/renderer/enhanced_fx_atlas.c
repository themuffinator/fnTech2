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
#define FX_ATLAS_CACHE_VERSION 5u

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
 * 2. Dedicated 4x4 Gore FX Atlas (16 tiles)
 * ========================================================================= */

static void fx_gen_gore_tile(int tile_idx, int ts, byte *col_tile, byte *nrm_tile,
                             float *hbuf, float *bbuf, float *abuf)
{
    const float inv_ts = 1.0f / (float)ts;
    bool periodic_x = (tile_idx == 8 || tile_idx == 9);
    float norm_strength = 6.0f;

    if (tile_idx <= 3) {
        /* 0..3: Ballistic blood mist & underwater diffusion plumes */
        norm_strength = 4.6f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float n1 = fx_fbm(u, v, 5, 5, 4, 6000u + (uint32_t)tile_idx * 17u);
                float n2 = fx_fbm(u + n1 * 0.16f, v - n1 * 0.14f, 8, 8, 3, 6100u + (uint32_t)tile_idx * 17u);
                float core = fx_smoothstep(0.88f, 0.08f, r + (n1 - 0.5f) * 0.34f);
                float alpha = fx_smoothstep(0.06f, 0.72f, core * (0.52f + 0.68f * n2)) * fx_smoothstep(0.95f, 0.65f, r);
                float thick = fx_clamp01(core * 0.72f + n2 * 0.28f);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 248; col_tile[idx * 4 + 2] = 248;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = thick * alpha; bbuf[idx] = thick; abuf[idx] = n2;
            }
        }
    } else if (tile_idx <= 7) {
        /* 4..7: Ragged liquid splash bursts & Rayleigh-Plateau globule clusters */
        int var = tile_idx - 4;
        float gx[14], gy[14], gr[14], ca[14], sa[14], el[14];
        for (int k = 0; k < 14; k++) {
            float ang = fx_hash2d(k, var, 6201u) * (float)(2.0 * M_PI);
            float dist = (k < 4) ? (0.04f + fx_hash2d(k, var, 6202u) * 0.22f)
                                 : (0.24f + fx_hash2d(k, var, 6202u) * 0.54f);
            gx[k] = cosf(ang) * dist;
            gy[k] = sinf(ang) * dist;
            gr[k] = (k < 4) ? (0.16f + fx_hash2d(k, var, 6203u) * 0.14f)
                            : (0.045f + fx_hash2d(k, var, 6203u) * 0.095f);
            el[k] = (k < 4) ? 1.25f : (1.4f + fx_hash2d(k, var, 6204u) * 1.3f);
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
        }
        norm_strength = 7.2f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float r = sqrtf(x * x + y * y);
                float n = fx_fbm(u, v, 8, 8, 3, 6250u + (uint32_t)var);
                float field = 0.0f;
                for (int k = 0; k < 14; k++) {
                    float px0 = x - gx[k], py0 = y - gy[k];
                    float along = px0 * ca[k] + py0 * sa[k];
                    float perp = -px0 * sa[k] + py0 * ca[k];
                    float d = sqrtf((along / el[k]) * (along / el[k]) + perp * perp);
                    float m = fx_clamp01(1.0f - d / gr[k]);
                    field = fx_smax(field, m, 0.16f);
                }
                field *= fx_smoothstep(0.94f, 0.76f, r);
                float alpha = fx_smoothstep(0.08f, 0.30f, field + (n - 0.5f) * 0.08f);
                float dome = sqrtf(fx_clamp01(field));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 248; col_tile[idx * 4 + 2] = 248;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = dome * alpha; bbuf[idx] = fx_clamp01(field); abuf[idx] = fx_clamp01(0.45f * n + 0.55f * field);
            }
        }
    } else if (tile_idx <= 9) {
        /* 8..9: Horizontally seamless viscous arterial blood ribbon strips
         * (organic fluid thickness without stark periodic sausage-link bulges) */
        int var = tile_idx - 8;
        norm_strength = 4.6f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float n = fx_fbm(u, v, 6, 4, 4, 6400u + (uint32_t)var * 23u);
                float n_fine = fx_fbm(u, v, 12, 8, 3, 6440u + (uint32_t)var * 19u);
                float pinch = 0.46f
                    + 0.13f * sinf(u * (float)(2.0 * M_PI) + (float)var * 1.7f)
                    + 0.08f * cosf(u * (float)(6.0 * M_PI) + (float)var * 0.9f)
                    + (n - 0.5f) * 0.24f;
                float wobble = (fx_fbm(u, 0.3f, 4, 2, 2, 6410u + (uint32_t)var) - 0.5f) * 0.24f;
                float dy = fabsf(y - wobble);
                float core = fx_clamp01(1.0f - dy / fx_clamp01(pinch + 0.12f));
                /* Fine stray mist/droplet wisps hugging the arterial filament */
                float wisp_band = fx_smoothstep(pinch + 0.34f, pinch + 0.04f, dy) *
                                  fx_smoothstep(0.56f, 0.80f, n_fine);
                float field = fx_smax(core, wisp_band * 0.62f, 0.14f);
                float alpha = fx_smoothstep(0.08f, 0.34f, field) * fx_smoothstep(0.96f, 0.78f, fabsf(y));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 246; col_tile[idx * 4 + 2] = 246;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = powf(fx_clamp01(field), 0.62f) * alpha;
                bbuf[idx] = fx_clamp01(core * 0.85f + wisp_band * 0.25f);
                abuf[idx] = fx_clamp01(0.45f * n + 0.55f * field);
            }
        }
    } else if (tile_idx <= 12) {
        /* 10..12: Wet organic torn flesh & fibrous muscle chunks (asymmetric ragged silhouettes) */
        int var = tile_idx - 10;
        norm_strength = 5.4f;
        const float sx = (var == 0) ? 1.18f : ((var == 1) ? 0.86f : 1.06f);
        const float sy = (var == 0) ? 0.84f : ((var == 1) ? 1.24f : 0.94f);
        const float rot = (float)var * 1.15f + 0.35f;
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
                float fiber = fx_fbm(u * 2.0f, v * 0.8f, 9, 4, 3, 6520u + (uint32_t)var);
                float edge_r = 0.54f
                    + 0.08f * sinf(ang * 2.0f + (float)var * 1.9f)
                    + 0.06f * cosf(ang * 3.0f - (float)var * 0.8f)
                    + 0.05f * sinf(ang * 5.0f + 0.7f)
                    + (n - 0.5f) * 0.28f;
                float alpha = fx_smoothstep(edge_r + 0.05f, edge_r - 0.04f, r) *
                              fx_smoothstep(0.95f, 0.82f, sqrtf(x * x + y * y));
                float dome = fx_clamp01(1.0f - r / (edge_r + 1e-4f));
                float r_c = 0.64f + 0.28f * fiber * (0.45f + 0.55f * dome);
                float g_c = 0.08f + 0.11f * fiber * dome;
                float b_c = 0.07f + 0.09f * fiber * dome;
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(r_c);
                col_tile[idx * 4 + 1] = fx_u8(g_c);
                col_tile[idx * 4 + 2] = fx_u8(b_c);
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = (dome * 0.74f + fiber * 0.26f) * alpha; bbuf[idx] = dome; abuf[idx] = n;
            }
        }
    } else if (tile_idx <= 14) {
        /* 13..14: Fractured ivory bone splinters */
        int var = tile_idx - 13;
        norm_strength = 6.4f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float x = u * 2.0f - 1.0f;
                float n = fx_fbm(u, v, 8, 8, 3, 6600u + (uint32_t)var * 19u);
                float half_w = (0.16f + 0.10f * (1.0f - fabsf(x))) * (var == 0 ? 1.0f : 1.15f);
                float end_jag = 0.80f - fabsf(y) * 0.55f + (n - 0.5f) * 0.12f;
                float inside = fx_smoothstep(half_w + 0.03f, half_w - 0.03f, fabsf(y + 0.08f * x * (var ? -1.0f : 1.0f))) *
                               fx_smoothstep(end_jag + 0.04f, end_jag - 0.04f, fabsf(x));
                float bevel = fx_clamp01(1.0f - fabsf(y) / (half_w + 1e-4f));
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = fx_u8(0.92f - 0.10f * (1.0f - bevel));
                col_tile[idx * 4 + 1] = fx_u8(0.87f - 0.12f * (1.0f - bevel));
                col_tile[idx * 4 + 2] = fx_u8(0.76f - 0.14f * (1.0f - bevel));
                col_tile[idx * 4 + 3] = fx_u8(inside);
                hbuf[idx] = bevel * inside; bbuf[idx] = bevel; abuf[idx] = n;
            }
        }
    } else {
        /* 15: Velocity-stretched liquid teardrop blood jet (+U head, -U tail) */
        norm_strength = 7.0f;
        for (int py = 0; py < ts; py++) {
            float v = ((float)py + 0.5f) * inv_ts;
            float y = v * 2.0f - 1.0f;
            for (int px = 0; px < ts; px++) {
                float u = ((float)px + 0.5f) * inv_ts;
                float n = fx_fbm(u, v, 8, 6, 3, 6700u);
                float head_d = sqrtf((u - 0.72f) * (u - 0.72f) * 6.5f + y * y * 3.8f);
                float head = fx_clamp01(1.0f - head_d);
                float tail_w = fx_clamp01((u - 0.08f) / 0.66f) * 0.42f;
                float tail = fx_clamp01(1.0f - fabsf(y) / (tail_w + 1e-4f)) * fx_smoothstep(0.06f, 0.24f, u) * fx_smoothstep(0.88f, 0.68f, u);
                float field = fx_smax(head, tail * 0.85f, 0.16f);
                float alpha = fx_smoothstep(0.08f, 0.28f, field);
                int idx = py * ts + px;
                col_tile[idx * 4 + 0] = 255; col_tile[idx * 4 + 1] = 248; col_tile[idx * 4 + 2] = 248;
                col_tile[idx * 4 + 3] = fx_u8(alpha);
                hbuf[idx] = sqrtf(field) * alpha; bbuf[idx] = field; abuf[idx] = fx_clamp01(0.4f * n + 0.6f * field);
            }
        }
    }

    fx_height_to_normals(hbuf, ts, norm_strength, periodic_x, nrm_tile, bbuf, abuf);
}

/* =========================================================================
 * 3. Dedicated 4x4 PBR Wet-Blood Decal Atlas (16 tiles)
 *    blood_atlas:  R=thickness, G=mottle, B=arrival(0..1), A=alpha
 *    blood_normal: RG=meniscus normal, B=gloss/dome, A=edge-dry-first mask
 * ========================================================================= */

static void fx_gen_blood_decal_tile(int tile_idx, int ts, byte *col_tile, byte *nrm_tile,
                                    float *hbuf, float *bbuf, float *abuf)
{
    const float inv_ts = 1.0f / (float)ts;
    /* Calibrated for ts=128 baseline; fx_height_to_normals scales by ts/128 for 512/1024/2048px parity */
    const float norm_strength = 4.6f;

    /* Precompute per-tile stochastic lobes / drops / rivulets */
    float lx[16], ly[16], lr[16], ca[16], sa[16], el[16];
    int lcount = 0;
    if (tile_idx <= 3) {
        /* 0..3: Arterial burst spatters with pinched radial fingers & satellite drops */
        lcount = 16;
        for (int k = 0; k < lcount; k++) {
            float ang = fx_hash2d(k, tile_idx, 7001u) * (float)(2.0 * M_PI);
            float dist = (k < 4) ? (0.03f + fx_hash2d(k, tile_idx, 7002u) * 0.16f)
                                 : (0.20f + fx_hash2d(k, tile_idx, 7002u) * 0.56f);
            lx[k] = cosf(ang) * dist;
            ly[k] = sinf(ang) * dist;
            lr[k] = (k < 4) ? (0.22f + fx_hash2d(k, tile_idx, 7003u) * 0.14f)
                            : (0.045f + fx_hash2d(k, tile_idx, 7003u) * 0.09f);
            el[k] = (k < 4) ? 1.15f : (1.5f + fx_hash2d(k, tile_idx, 7004u) * 1.4f);
            ca[k] = cosf(ang);
            sa[k] = sinf(ang);
        }
    } else if (tile_idx <= 6 || tile_idx == 15) {
        /* 4..6: Directional velocity streaks (+U) | 15: Gib-skid smear (+U) */
        lcount = 14;
        for (int k = 0; k < lcount; k++) {
            float t0 = fx_hash2d(k, tile_idx, 7101u);
            lx[k] = -0.62f + t0 * 1.22f;
            ly[k] = (fx_hash2d(k, tile_idx, 7102u) - 0.5f) * (0.22f + 0.54f * t0);
            lr[k] = (0.14f - 0.08f * t0) + fx_hash2d(k, tile_idx, 7103u) * 0.06f;
            el[k] = 2.0f + fx_hash2d(k, tile_idx, 7104u) * 1.6f;
            ca[k] = 1.0f; sa[k] = (ly[k] * 0.25f);
            float inv = 1.0f / sqrtf(ca[k] * ca[k] + sa[k] * sa[k]);
            ca[k] *= inv; sa[k] *= inv;
        }
    } else if (tile_idx <= 9) {
        /* 7..9: Creeping gravity wall drips (+V downward rivulets) */
        lcount = 5;
        for (int k = 0; k < lcount; k++) {
            lx[k] = -0.44f + (float)k * 0.22f + (fx_hash2d(k, tile_idx, 7201u) - 0.5f) * 0.10f;
            ly[k] = 0.22f + fx_hash2d(k, tile_idx, 7202u) * 0.58f; /* rivulet bottom Y */
            lr[k] = 0.045f + fx_hash2d(k, tile_idx, 7203u) * 0.045f; /* rivulet half-width */
            el[k] = 0.7f + fx_hash2d(k, tile_idx, 7204u) * 1.4f; /* sinuous phase */
            ca[k] = fx_hash2d(k, tile_idx, 7205u) * 0.06f; /* wiggle amp */
            sa[k] = 0.0f;
        }
    } else if (tile_idx <= 12) {
        /* 10..12: Multi-lobed metaball floor pools */
        lcount = 9;
        for (int k = 0; k < lcount; k++) {
            float ang = fx_hash2d(k, tile_idx, 7301u) * (float)(2.0 * M_PI);
            float dist = (k == 0) ? 0.0f : (0.14f + fx_hash2d(k, tile_idx, 7302u) * 0.34f);
            lx[k] = cosf(ang) * dist;
            ly[k] = sinf(ang) * dist;
            lr[k] = (k == 0) ? 0.44f : (0.18f + fx_hash2d(k, tile_idx, 7303u) * 0.22f);
            el[k] = 1.0f + fx_hash2d(k, tile_idx, 7304u) * 0.35f;
            ca[k] = cosf(ang); sa[k] = sinf(ang);
        }
    } else {
        /* 13..14: Scattered droplet clusters */
        lcount = 16;
        for (int k = 0; k < lcount; k++) {
            float ang = fx_hash2d(k, tile_idx, 7401u) * (float)(2.0 * M_PI);
            float dist = 0.08f + fx_hash2d(k, tile_idx, 7402u) * 0.68f;
            lx[k] = cosf(ang) * dist;
            ly[k] = sinf(ang) * dist;
            lr[k] = 0.055f + fx_hash2d(k, tile_idx, 7403u) * 0.095f;
            el[k] = 1.0f + fx_hash2d(k, tile_idx, 7404u) * 0.35f;
            ca[k] = cosf(ang); sa[k] = sinf(ang);
        }
    }

    float inv_el[16], inv_lr[16], lr_sq[16];
    for (int k = 0; k < lcount; k++) {
        inv_el[k] = 1.0f / (el[k] > 1e-4f ? el[k] : 1.0f);
        inv_lr[k] = 1.0f / (lr[k] + 1e-4f);
        lr_sq[k] = (lr[k] + 1e-4f) * (lr[k] + 1e-4f);
    }
    const bool is_drip = (tile_idx >= 7 && tile_idx <= 9);
    const bool is_pool = (tile_idx >= 10 && tile_idx <= 12);
    const float smax_k = is_pool ? 0.22f : 0.14f;

    for (int py = 0; py < ts; py++) {
        float v = ((float)py + 0.5f) * inv_ts;
        float y = v * 2.0f - 1.0f;
        float y2 = y * y;
        /* Hoist per-row drip rivulet parameters out of the inner px loop */
        float drip_cx[16], drip_tip[16], drip_inv_w[16], drip_cap[16];
        float drip_y_env = is_drip ? fx_smoothstep(-0.62f, -0.45f, y) : 0.0f;
        if (is_drip && y >= -0.58f) {
            for (int k = 0; k < lcount; k++) {
                drip_cx[k] = lx[k] + sinf((y + 0.56f) * 6.5f + el[k]) * ca[k];
                drip_tip[k] = fx_clamp01((y + 0.56f) / (ly[k] + 0.56f + 1e-4f));
                float w_here = lr[k] * (0.85f + 0.35f * fx_smoothstep(0.75f, 1.0f, drip_tip[k]));
                drip_inv_w[k] = 1.0f / (w_here + 1e-4f);
                drip_cap[k] = fx_smoothstep(ly[k] + w_here, ly[k] - w_here * 0.35f, y) * drip_y_env;
            }
        }
        float edge_y_guard = is_drip ? fx_smoothstep(0.95f, 0.84f, fabsf(y)) : 1.0f;
        for (int px = 0; px < ts; px++) {
            float u = ((float)px + 0.5f) * inv_ts;
            float x = u * 2.0f - 1.0f;
            float r2 = x * x + y2;
            int idx = py * ts + px;
            if (!is_drip && r2 >= 0.9216f) {
                col_tile[idx * 4 + 0] = 0; col_tile[idx * 4 + 1] = 128;
                col_tile[idx * 4 + 2] = 255; col_tile[idx * 4 + 3] = 0;
                hbuf[idx] = 0.0f; bbuf[idx] = 0.0f; abuf[idx] = 1.0f;
                continue;
            }
            float r = sqrtf(r2);
            float n = fx_fbm(u, v, 6, 6, 4, 7500u + (uint32_t)tile_idx * 37u);
            float mottle = fx_fbm(u, v, 16, 16, 3, 7600u + (uint32_t)tile_idx * 37u);

            float field = 0.0f;
            float arrival = 0.10f;

            if (is_drip) {
                /* Upper impact splash crown (y near -0.58) + sinuous gravity rivulets (+V).
                 * Keep background arrival strictly monotonic downward so bilinear taps
                 * across the alpha boundary of lower rivulets never dip below prog and
                 * create premature ghost outlines. */
                float crown_d = sqrtf(x * x * 1.15f + (y + 0.56f) * (y + 0.56f) * 2.6f);
                float crown = fx_clamp01(1.0f - crown_d / (0.48f + (n - 0.5f) * 0.16f));
                float bg_ramp = fx_lerp(0.14f, 0.99f, fx_clamp01((y + 0.56f) / 1.44f));
                float crown_arr = 0.08f * fx_clamp01(crown_d / 0.52f);
                field = crown;
                arrival = fx_lerp(bg_ramp, crown_arr, fx_smoothstep(0.02f, 0.28f, crown));

                if (y >= -0.58f) {
                    for (int k = 0; k < lcount; k++) {
                        if (drip_cap[k] <= 1e-4f)
                            continue;
                        float dx = fabsf(x - drip_cx[k]);
                        float riv = fx_clamp01(1.0f - dx * drip_inv_w[k]) * drip_cap[k];
                        if (riv > field)
                            arrival = fx_lerp(0.16f, 0.98f, drip_tip[k]);
                        field = fx_smax(field, riv, 0.12f);
                    }
                }
                field *= fx_smoothstep(0.95f, 0.84f, fabsf(x)) * edge_y_guard;
            } else {
                for (int k = 0; k < lcount; k++) {
                    float px0 = x - lx[k], py0 = y - ly[k];
                    float along = (px0 * ca[k] + py0 * sa[k]) * inv_el[k];
                    float perp = -px0 * sa[k] + py0 * ca[k];
                    float d2 = along * along + perp * perp;
                    if (d2 >= lr_sq[k])
                        continue;
                    float m = 1.0f - sqrtf(d2) * inv_lr[k];
                    field = fx_smax(field, m, smax_k);
                }
                float perturb = (n - 0.5f) * (is_pool ? 0.18f : 0.14f);
                field = fx_clamp01(field + perturb * fx_smoothstep(0.02f, 0.25f, field));
                field *= fx_smoothstep(0.93f, 0.80f, r);

                if (is_pool) {
                    /* Floor pool: domain-warped outward flow arrival 0.08..0.98 */
                    arrival = fx_clamp01(0.08f + r * 0.92f + (n - 0.5f) * 0.22f);
                } else if ((tile_idx >= 4 && tile_idx <= 6) || tile_idx == 15) {
                    /* Directional streak/skid: whips along +U */
                    arrival = fx_clamp01(0.05f + u * 0.90f);
                } else {
                    arrival = fx_clamp01(0.06f + r * 0.86f);
                }
            }

            float alpha = fx_smoothstep(0.06f, 0.24f, field);
            float thickness = (field > 1e-4f) ? fx_clamp01(powf(field, 0.72f)) : 0.0f;
            /* Flat-topped meniscus dome height for realistic liquid rim catchlights */
            float dome = fx_smoothstep(0.06f, 0.48f, field) * (0.78f + 0.22f * mottle);
            float dry_first = fx_clamp01(1.0f - thickness * 0.85f + (n - 0.5f) * 0.22f);

            col_tile[idx * 4 + 0] = fx_u8(thickness);
            col_tile[idx * 4 + 1] = fx_u8(mottle);
            col_tile[idx * 4 + 2] = fx_u8(arrival);
            col_tile[idx * 4 + 3] = fx_u8(alpha);
            hbuf[idx] = dome * alpha;
            bbuf[idx] = fx_clamp01(dome * 0.85f + thickness * 0.15f);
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
