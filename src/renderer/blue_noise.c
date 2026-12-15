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
 * REND-18: Clean-room periodic 64x64 Void-and-Cluster blue-noise generator
 * (Ulichney 1993 toroidal Gaussian energy minimization), golden-angle
 * Vogel-disk shadow PCF math, scotopic adaptation, and 3D-in-2D strip LUTs.
 */

#include "renderer/blue_noise.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "renderer/image_codec.h"
#include "renderer/tex_lru.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define R_BN_GOLDEN_ANGLE 2.39996322972865332f /* pi * (3 - sqrt(5)) */
#define R_BN_SIGMA        1.5f
#define R_BN_KERNEL_RAD   4

static float         r_bn_table[R_BLUE_NOISE_TEXELS];
static bool          r_bn_generated;
static uint32_t      r_bn_frame_index;
static r_color_lut_t r_bn_active_lut;

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_shadow_vogel_pcf;
static cvar_t *r_shadow_vogel_taps;
static cvar_t *r_shadow_cutout_density;
static cvar_t *r_smoke_lighting;
static cvar_t *r_reactive_decals;
static cvar_t *r_hdr_scotopic;
static cvar_t *r_colorLut;
static cvar_t *r_colorLut_strength;
static bool    r_bn_cvars_registered;
static char    r_bn_loaded_lut_path[MAX_QPATH];
#endif

/* Deterministic SplitMix64 PRNG for repeatable initial binary seed pattern */
static uint64_t r_bn_splitmix64(uint64_t *state)
{
    uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static void r_bn_splat_gaussian(float *energy, const float *kernel,
                                int cx, int cy, float sign)
{
    const int N = R_BLUE_NOISE_SIZE;
    const int mask = N - 1;
    const int kdim = R_BN_KERNEL_RAD * 2 + 1;
    for (int dy = -R_BN_KERNEL_RAD; dy <= R_BN_KERNEL_RAD; ++dy) {
        const int y = (cy + dy) & mask;
        const int row = y * N;
        const int krow = (dy + R_BN_KERNEL_RAD) * kdim;
        for (int dx = -R_BN_KERNEL_RAD; dx <= R_BN_KERNEL_RAD; ++dx) {
            const int x = (cx + dx) & mask;
            energy[row + x] += sign * kernel[krow + (dx + R_BN_KERNEL_RAD)];
        }
    }
}

/*
 * Clean-room periodic Void-and-Cluster dither array generator (64x64).
 * Uses a fast toroidal 9x9 Gaussian kernel (sigma = 1.5) to incrementally
 * maintain cluster/void energy in O(K^2) per step instead of O(N^4), running
 * deterministically in < 2 ms on CPU with zero external asset files.
 */
static void r_bn_generate_64(void)
{
    if (r_bn_generated) {
        return;
    }

    const int N = R_BLUE_NOISE_SIZE;
    const int total = R_BLUE_NOISE_TEXELS;
    const int kdim = R_BN_KERNEL_RAD * 2 + 1;
    float kernel[(R_BN_KERNEL_RAD * 2 + 1) * (R_BN_KERNEL_RAD * 2 + 1)];
    const float inv_2s2 = 1.0f / (2.0f * R_BN_SIGMA * R_BN_SIGMA);

    for (int dy = -R_BN_KERNEL_RAD; dy <= R_BN_KERNEL_RAD; ++dy) {
        for (int dx = -R_BN_KERNEL_RAD; dx <= R_BN_KERNEL_RAD; ++dx) {
            float d2 = (float)(dx * dx + dy * dy);
            kernel[(dy + R_BN_KERNEL_RAD) * kdim + (dx + R_BN_KERNEL_RAD)] =
                expf(-d2 * inv_2s2);
        }
    }

    uint8_t *pattern = (uint8_t *)calloc((size_t)total, sizeof(uint8_t));
    uint8_t *proto   = (uint8_t *)calloc((size_t)total, sizeof(uint8_t));
    int     *rank    = (int *)calloc((size_t)total, sizeof(int));
    float   *energy  = (float *)calloc((size_t)total, sizeof(float));
    float   *energy2 = (float *)calloc((size_t)total, sizeof(float));

    if (!pattern || !proto || !rank || !energy || !energy2) {
        /* Safe deterministic IGN fallback on OOM */
        for (int y = 0; y < N; ++y) {
            for (int x = 0; x < N; ++x) {
                float v = fmodf(52.9829189f * fmodf(0.06711056f * (float)x +
                                                    0.00583715f * (float)y, 1.0f), 1.0f);
                r_bn_table[y * N + x] = v;
            }
        }
        free(pattern);
        free(proto);
        free(rank);
        free(energy);
        free(energy2);
        r_bn_generated = true;
        return;
    }

    /* Step 1: Seed ~10% initial minority pixels (410 / 4096) via stratified shuffle */
    const int init_ones = total / 10;
    uint64_t rng = 0x666E546563683255ULL; /* "fnTech2U" */
    int placed = 0;
    while (placed < init_ones) {
        int idx = (int)(r_bn_splitmix64(&rng) % (uint64_t)total);
        if (!pattern[idx]) {
            pattern[idx] = 1;
            r_bn_splat_gaussian(energy, kernel, idx & (N - 1), idx / N, 1.0f);
            placed++;
        }
    }

    /* Relax initial prototype by swapping tightest cluster with largest void */
    for (int iter = 0; iter < 512; ++iter) {
        int tight_idx = -1;
        float tight_e = -1.0f;
        for (int i = 0; i < total; ++i) {
            if (pattern[i] && energy[i] > tight_e) {
                tight_e = energy[i];
                tight_idx = i;
            }
        }
        if (tight_idx < 0) {
            break;
        }
        pattern[tight_idx] = 0;
        r_bn_splat_gaussian(energy, kernel, tight_idx & (N - 1), tight_idx / N, -1.0f);

        int void_idx = -1;
        float void_e = 1e30f;
        for (int i = 0; i < total; ++i) {
            if (!pattern[i] && energy[i] < void_e) {
                void_e = energy[i];
                void_idx = i;
            }
        }
        if (void_idx < 0 || void_idx == tight_idx) {
            pattern[tight_idx] = 1;
            r_bn_splat_gaussian(energy, kernel, tight_idx & (N - 1), tight_idx / N, 1.0f);
            break;
        }
        pattern[void_idx] = 1;
        r_bn_splat_gaussian(energy, kernel, void_idx & (N - 1), void_idx / N, 1.0f);
    }

    memcpy(proto, pattern, (size_t)total);
    memcpy(energy2, energy, (size_t)total * sizeof(float));

    /* Phase 1: Remove initial ones from tightest cluster downward (ranks init_ones-1 .. 0) */
    for (int r = init_ones - 1; r >= 0; --r) {
        int best = -1;
        float best_e = -1.0f;
        for (int i = 0; i < total; ++i) {
            if (pattern[i] && energy[i] > best_e) {
                best_e = energy[i];
                best = i;
            }
        }
        if (best < 0) {
            break;
        }
        pattern[best] = 0;
        rank[best] = r;
        r_bn_splat_gaussian(energy, kernel, best & (N - 1), best / N, -1.0f);
    }

    /* Phase 2: Insert into largest voids from init_ones up to total/2 */
    memcpy(pattern, proto, (size_t)total);
    memcpy(energy, energy2, (size_t)total * sizeof(float));
    const int half = total / 2;
    for (int r = init_ones; r < half; ++r) {
        int best = -1;
        float best_e = 1e30f;
        for (int i = 0; i < total; ++i) {
            if (!pattern[i] && energy[i] < best_e) {
                best_e = energy[i];
                best = i;
            }
        }
        if (best < 0) {
            break;
        }
        pattern[best] = 1;
        rank[best] = r;
        r_bn_splat_gaussian(energy, kernel, best & (N - 1), best / N, 1.0f);
    }

    /* Phase 3: Invert energy for remaining majority zeros (ranks half .. total-1) */
    memset(energy, 0, (size_t)total * sizeof(float));
    for (int i = 0; i < total; ++i) {
        if (!pattern[i]) {
            r_bn_splat_gaussian(energy, kernel, i & (N - 1), i / N, 1.0f);
        }
    }
    for (int r = half; r < total; ++r) {
        int best = -1;
        float best_e = -1.0f;
        for (int i = 0; i < total; ++i) {
            if (!pattern[i] && energy[i] > best_e) {
                best_e = energy[i];
                best = i;
            }
        }
        if (best < 0) {
            break;
        }
        pattern[best] = 1;
        rank[best] = r;
        r_bn_splat_gaussian(energy, kernel, best & (N - 1), best / N, -1.0f);
    }

    const float inv_total = 1.0f / (float)total;
    for (int i = 0; i < total; ++i) {
        r_bn_table[i] = ((float)rank[i] + 0.5f) * inv_total;
    }

    free(pattern);
    free(proto);
    free(rank);
    free(energy);
    free(energy2);
    r_bn_generated = true;
}

void R_BlueNoise_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_bn_cvars_registered) {
        return;
    }
    r_shadow_vogel_pcf      = Cvar_Get("r_shadow_vogel_pcf", "0", CVAR_ARCHIVE);
    r_shadow_vogel_taps     = Cvar_Get("r_shadow_vogel_taps", "8", CVAR_ARCHIVE);
    r_shadow_cutout_density = Cvar_Get("r_shadow_cutout_density", "0", CVAR_ARCHIVE);
    r_smoke_lighting        = Cvar_Get("r_smoke_lighting", "0", CVAR_ARCHIVE);
    r_reactive_decals       = Cvar_Get("r_reactive_decals", "0", CVAR_ARCHIVE);
    r_hdr_scotopic          = Cvar_Get("r_hdr_scotopic", "0", CVAR_ARCHIVE);
    r_colorLut              = Cvar_Get("r_colorLut", "", CVAR_ARCHIVE);
    r_colorLut_strength     = Cvar_Get("r_colorLut_strength", "1.0", CVAR_ARCHIVE);
    r_bn_cvars_registered = true;
#endif
}

void R_BlueNoise_Init(void)
{
    R_BlueNoise_RegisterCvars();
    r_bn_generate_64();
    r_bn_frame_index = 0;
}

void R_BlueNoise_Shutdown(void)
{
    R_ColorLut_Free(&r_bn_active_lut);
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_bn_loaded_lut_path[0] = '\0';
#endif
}

void R_BlueNoise_AdvanceFrame(void)
{
    r_bn_frame_index++;
}

const float *R_BlueNoise_GetTable64(void)
{
    if (!r_bn_generated) {
        r_bn_generate_64();
    }
    return r_bn_table;
}

float R_BlueNoise_Sample(int x, int y, int channel)
{
    const float *tbl = R_BlueNoise_GetTable64();
    const int ox = (channel & 1) ? 23 : 0;
    const int oy = (channel & 1) ? 41 : 0;
    const int sx = (x + ox) & (R_BLUE_NOISE_SIZE - 1);
    const int sy = (y + oy) & (R_BLUE_NOISE_SIZE - 1);
    return tbl[sy * R_BLUE_NOISE_SIZE + sx];
}

void R_BlueNoise_PackIntoBrdfLut(float *brdf_rgba32f, int size)
{
    if (!brdf_rgba32f || size <= 0) {
        return;
    }
    if (!r_bn_generated) {
        r_bn_generate_64();
    }
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float *dst = brdf_rgba32f + ((size_t)y * (size_t)size + (size_t)x) * 4u;
            dst[2] = R_BlueNoise_Sample(x, y, 0);
            dst[3] = R_BlueNoise_Sample(x, y, 1);
        }
    }
}

void R_BlueNoise_VogelDiskSample(int sample_index, int sample_count,
                                 float rotation_radians,
                                 float *out_x, float *out_y)
{
    if (!out_x || !out_y) {
        return;
    }
    const int n = max(sample_count, 1);
    const int i = Q_clip(sample_index, 0, n - 1);
    const float r = sqrtf(((float)i + 0.5f) / (float)n);
    const float theta = (float)i * R_BN_GOLDEN_ANGLE + rotation_radians;
    *out_x = r * cosf(theta);
    *out_y = r * sinf(theta);
}

bool R_ColorLut_ValidateDims(int width, int height, int *out_dim)
{
    if (height < 2 || height > R_COLOR_LUT_MAX_DIM) {
        return false;
    }
    if (width != height * height) {
        return false;
    }
    if (out_dim) {
        *out_dim = height;
    }
    return true;
}

bool R_ColorLut_GenerateIdentity(int dim, r_color_lut_t *out)
{
    if (!out || dim < 2 || dim > R_COLOR_LUT_MAX_DIM) {
        return false;
    }
    const int w = dim * dim;
    const int h = dim;
    byte *rgba = (byte *)malloc((size_t)w * (size_t)h * 4u);
    if (!rgba) {
        return false;
    }
    const float inv = 1.0f / (float)(dim - 1);
    for (int b = 0; b < dim; ++b) {
        for (int g = 0; g < dim; ++g) {
            for (int r = 0; r < dim; ++r) {
                const int x = b * dim + r;
                const int y = g;
                byte *px = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                px[0] = (byte)Q_clip((int)lroundf((float)r * inv * 255.0f), 0, 255);
                px[1] = (byte)Q_clip((int)lroundf((float)g * inv * 255.0f), 0, 255);
                px[2] = (byte)Q_clip((int)lroundf((float)b * inv * 255.0f), 0, 255);
                px[3] = 255;
            }
        }
    }
    memset(out, 0, sizeof(*out));
    out->dim = dim;
    out->width = w;
    out->height = h;
    out->rgba = rgba;
    out->generation = 1u;
    Q_strlcpy(out->path, "<identity>", sizeof(out->path));
    return true;
}

void R_ColorLut_Free(r_color_lut_t *lut)
{
    if (!lut) {
        return;
    }
    free(lut->rgba);
    lut->rgba = NULL;
    lut->dim = 0;
    lut->width = 0;
    lut->height = 0;
    lut->path[0] = '\0';
}

static void r_lut_fetch_slice(const r_color_lut_t *lut, int b_slice,
                              float r_f, float g_f, vec3_t out)
{
    const int N = lut->dim;
    const int w = lut->width;
    const int b = Q_clip(b_slice, 0, N - 1);

    const float rx = isfinite(r_f) ? Q_clipf(r_f, 0.0f, (float)(N - 1)) : 0.0f;
    const float gy = isfinite(g_f) ? Q_clipf(g_f, 0.0f, (float)(N - 1)) : 0.0f;
    const int r0 = Q_clip((int)floorf(rx), 0, N - 1);
    const int r1 = min(r0 + 1, N - 1);
    const int g0 = Q_clip((int)floorf(gy), 0, N - 1);
    const int g1 = min(g0 + 1, N - 1);
    const float fr = Q_clipf(rx - (float)r0, 0.0f, 1.0f);
    const float fg = Q_clipf(gy - (float)g0, 0.0f, 1.0f);

    const byte *p00 = lut->rgba + ((size_t)g0 * (size_t)w + (size_t)(b * N + r0)) * 4u;
    const byte *p10 = lut->rgba + ((size_t)g0 * (size_t)w + (size_t)(b * N + r1)) * 4u;
    const byte *p01 = lut->rgba + ((size_t)g1 * (size_t)w + (size_t)(b * N + r0)) * 4u;
    const byte *p11 = lut->rgba + ((size_t)g1 * (size_t)w + (size_t)(b * N + r1)) * 4u;

    const float inv255 = 1.0f / 255.0f;
    for (int c = 0; c < 3; ++c) {
        float c0 = (float)p00[c] * (1.0f - fr) + (float)p10[c] * fr;
        float c1 = (float)p01[c] * (1.0f - fr) + (float)p11[c] * fr;
        out[c] = (c0 * (1.0f - fg) + c1 * fg) * inv255;
    }
}

void R_ColorLut_SampleTrilinear(const r_color_lut_t *lut,
                                const vec3_t rgb_in, vec3_t rgb_out)
{
    if (!lut || !lut->rgba || lut->dim < 2) {
        VectorCopy(rgb_in, rgb_out);
        return;
    }
    const float scale = (float)(lut->dim - 1);
    const float r = (isfinite(rgb_in[0]) ? Q_clipf(rgb_in[0], 0.0f, 1.0f) : 0.0f) * scale;
    const float g = (isfinite(rgb_in[1]) ? Q_clipf(rgb_in[1], 0.0f, 1.0f) : 0.0f) * scale;
    const float b = (isfinite(rgb_in[2]) ? Q_clipf(rgb_in[2], 0.0f, 1.0f) : 0.0f) * scale;

    const int b0 = Q_clip((int)floorf(b), 0, lut->dim - 1);
    const int b1 = min(b0 + 1, lut->dim - 1);
    const float fb = Q_clipf(b - (float)b0, 0.0f, 1.0f);

    vec3_t s0, s1;
    r_lut_fetch_slice(lut, b0, r, g, s0);
    r_lut_fetch_slice(lut, b1, r, g, s1);
    for (int c = 0; c < 3; ++c) {
        rgb_out[c] = s0[c] * (1.0f - fb) + s1[c] * fb;
    }
}

bool R_ColorLut_ParseCubeBuffer(const char *text, r_color_lut_t *out)
{
    if (!text || !text[0] || !out) {
        return false;
    }
    int dim = 0;
    const char *p = text;
    /* Pass 1: locate LUT_3D_SIZE header */
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (*p == '#') {
            while (*p && *p != '\n') p++;
            continue;
        }
        if (!Q_strncasecmp(p, "LUT_3D_SIZE", 11) && (p[11] == ' ' || p[11] == '\t')) {
            int n = atoi(p + 12);
            if (n < 2 || n > R_COLOR_LUT_MAX_DIM) {
                return false;
            }
            dim = n;
            break;
        }
        while (*p && *p != '\n') p++;
    }
    if (dim < 2) {
        return false;
    }

    const int w = dim * dim;
    const int h = dim;
    byte *rgba = (byte *)calloc((size_t)w * (size_t)h * 4u, 1u);
    if (!rgba) {
        return false;
    }

    /* Pass 2: parse dim^3 RGB triplets (standard .cube order: R fastest, then G, then B) */
    const int total = dim * dim * dim;
    int idx = 0;
    p = text;
    while (*p && idx < total) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (*p == '#' || isalpha((unsigned char)*p)) {
            while (*p && *p != '\n') p++;
            continue;
        }
        char *ep = NULL;
        float rf = strtof(p, &ep);
        if (!ep || ep == p || !isfinite(rf)) { free(rgba); return false; }
        p = ep;
        float gf = strtof(p, &ep);
        if (!ep || ep == p || !isfinite(gf)) { free(rgba); return false; }
        p = ep;
        float bf = strtof(p, &ep);
        if (!ep || ep == p || !isfinite(bf)) { free(rgba); return false; }
        p = ep;

        int r_i = idx % dim;
        int g_i = (idx / dim) % dim;
        int b_i = idx / (dim * dim);
        byte *dst = rgba + ((size_t)g_i * (size_t)w + (size_t)(b_i * dim + r_i)) * 4u;
        dst[0] = (byte)Q_clip((int)lroundf(Q_clipf(rf, 0.0f, 1.0f) * 255.0f), 0, 255);
        dst[1] = (byte)Q_clip((int)lroundf(Q_clipf(gf, 0.0f, 1.0f) * 255.0f), 0, 255);
        dst[2] = (byte)Q_clip((int)lroundf(Q_clipf(bf, 0.0f, 1.0f) * 255.0f), 0, 255);
        dst[3] = 255;
        idx++;
    }

    if (idx != total) {
        free(rgba);
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->dim = dim;
    out->width = w;
    out->height = h;
    out->rgba = rgba;
    out->generation = 1u;
    return true;
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static uint64_t r_bn_loaded_lut_fs_gen = 0;

static void r_bn_refresh_lut_from_cvar(void)
{
    if (!r_colorLut) {
        return;
    }
    const char *want = r_colorLut->string ? r_colorLut->string : "";
    uint64_t fs_gen = (uint64_t)R_TexLru_GetFsGeneration();
    if (!strcmp(want, r_bn_loaded_lut_path) && fs_gen == r_bn_loaded_lut_fs_gen) {
        return;
    }
    Q_strlcpy(r_bn_loaded_lut_path, want, sizeof(r_bn_loaded_lut_path));
    r_bn_loaded_lut_fs_gen = fs_gen;

    if (!want[0] || !Q_stricmp(want, "none") || !Q_stricmp(want, "0")) {
        R_ColorLut_Free(&r_bn_active_lut);
        r_bn_active_lut.generation++;
        return;
    }

    if (!Q_stricmp(want, "identity") || !Q_stricmp(want, "neutral")) {
        uint32_t prev_gen = r_bn_active_lut.generation;
        R_ColorLut_Free(&r_bn_active_lut);
        if (R_ColorLut_GenerateIdentity(16, &r_bn_active_lut)) {
            r_bn_active_lut.generation = prev_gen + 1u;
        }
        return;
    }

    /* Built-in procedural cinema/cool/warm presets when named directly */
    if (!Q_stricmp(want, "film") || !Q_stricmp(want, "cool") || !Q_stricmp(want, "warm")) {
        uint32_t prev_gen = r_bn_active_lut.generation;
        R_ColorLut_Free(&r_bn_active_lut);
        if (R_ColorLut_GenerateIdentity(16, &r_bn_active_lut)) {
            r_bn_active_lut.generation = prev_gen + 1u;
            const int cnt = r_bn_active_lut.width * r_bn_active_lut.height;
            for (int i = 0; i < cnt; ++i) {
                byte *px = r_bn_active_lut.rgba + (size_t)i * 4u;
                float r = (float)px[0] / 255.0f;
                float g = (float)px[1] / 255.0f;
                float b = (float)px[2] / 255.0f;
                if (!Q_stricmp(want, "film")) {
                    /* Subtle S-curve contrast + warm highlights / cool shadows */
                    r = Q_clipf(r + 0.04f * r * (1.0f - r) * (2.0f * r - 0.6f), 0.0f, 1.0f);
                    g = Q_clipf(g + 0.02f * g * (1.0f - g) * (2.0f * g - 0.9f), 0.0f, 1.0f);
                    b = Q_clipf(b + 0.04f * (1.0f - b) * (0.65f - b), 0.0f, 1.0f);
                } else if (!Q_stricmp(want, "cool")) {
                    r = Q_clipf(r * 0.92f, 0.0f, 1.0f);
                    b = Q_clipf(b * 1.06f + 0.02f * (1.0f - b), 0.0f, 1.0f);
                } else {
                    r = Q_clipf(r * 1.06f + 0.02f * (1.0f - r), 0.0f, 1.0f);
                    b = Q_clipf(b * 0.90f, 0.0f, 1.0f);
                }
                px[0] = (byte)Q_clip((int)lroundf(r * 255.0f), 0, 255);
                px[1] = (byte)Q_clip((int)lroundf(g * 255.0f), 0, 255);
                px[2] = (byte)Q_clip((int)lroundf(b * 255.0f), 0, 255);
            }
            Q_strlcpy(r_bn_active_lut.path, want, sizeof(r_bn_active_lut.path));
        }
        return;
    }

    char candidate[MAX_QPATH];
    char loaded_path[MAX_QPATH];
    loaded_path[0] = '\0';
    byte *raw = NULL;
    int len = FS_LoadFile(want, (void **)&raw);
    if (len > 0 && raw) {
        Q_strlcpy(loaded_path, want, sizeof(loaded_path));
    } else if (!strchr(want, '/')) {
        if (Q_snprintf(candidate, sizeof(candidate), "luts/%s", want) < sizeof(candidate)) {
            len = FS_LoadFile(candidate, (void **)&raw);
            if (len > 0 && raw) Q_strlcpy(loaded_path, candidate, sizeof(loaded_path));
        }
        if (len <= 0 && Q_snprintf(candidate, sizeof(candidate), "luts/%s.png", want) < sizeof(candidate)) {
            len = FS_LoadFile(candidate, (void **)&raw);
            if (len > 0 && raw) Q_strlcpy(loaded_path, candidate, sizeof(loaded_path));
        }
        if (len <= 0 && Q_snprintf(candidate, sizeof(candidate), "luts/%s.cube", want) < sizeof(candidate)) {
            len = FS_LoadFile(candidate, (void **)&raw);
            if (len > 0 && raw) Q_strlcpy(loaded_path, candidate, sizeof(loaded_path));
        }
    }
    if (len <= 0 || !raw) {
        R_ColorLut_Free(&r_bn_active_lut);
        r_bn_active_lut.generation++;
        return;
    }

    const char *ext = COM_FileExtension(loaded_path);
    if (ext && *ext == '.') {
        ext++;
    }
    if (!ext || !ext[0]) {
        ext = "png";
    }
    if (!Q_stricmp(ext, "cube")) {
        char *txt = (char *)malloc((size_t)len + 1u);
        r_color_lut_t parsed;
        bool cube_ok = false;
        if (txt) {
            memcpy(txt, raw, (size_t)len);
            txt[len] = '\0';
            cube_ok = R_ColorLut_ParseCubeBuffer(txt, &parsed);
            free(txt);
        }
        FS_FreeFile(raw);
        uint32_t prev_gen = r_bn_active_lut.generation;
        R_ColorLut_Free(&r_bn_active_lut);
        if (!cube_ok) {
            r_bn_active_lut.generation = prev_gen + 1u;
            return;
        }
        r_bn_active_lut = parsed;
        r_bn_active_lut.generation = prev_gen + 1u;
        Q_strlcpy(r_bn_active_lut.path, want, sizeof(r_bn_active_lut.path));
        return;
    }

    int w = 0, h = 0;
    byte *rgba = NULL;
    bool ok = R_ImageCodec_DecodeMemoryMalloc(raw, (size_t)len, ext, &w, &h, &rgba, NULL);
    FS_FreeFile(raw);

    int dim = 0;
    if (!ok || !rgba || !R_ColorLut_ValidateDims(w, h, &dim)) {
        free(rgba);
        R_ColorLut_Free(&r_bn_active_lut);
        r_bn_active_lut.generation++;
        return;
    }

    R_ColorLut_Free(&r_bn_active_lut);
    r_bn_active_lut.dim = dim;
    r_bn_active_lut.width = w;
    r_bn_active_lut.height = h;
    r_bn_active_lut.rgba = rgba;
    r_bn_active_lut.generation++;
    Q_strlcpy(r_bn_active_lut.path, want, sizeof(r_bn_active_lut.path));
}
#endif

const r_color_lut_t *R_ColorLut_GetActive(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_bn_refresh_lut_from_cvar();
#endif
    return (r_bn_active_lut.rgba && r_bn_active_lut.dim >= 2) ? &r_bn_active_lut : NULL;
}

void R_BlueNoise_GetParams(r_rend18_params_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->vogel_taps = 8;
    out->frame_index = r_bn_frame_index;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_bn_cvars_registered) {
        R_BlueNoise_RegisterCvars();
    }
    out->vogel_pcf = r_shadow_vogel_pcf && (r_shadow_vogel_pcf->integer != 0);
    out->vogel_taps = r_shadow_vogel_taps ? Q_clip(r_shadow_vogel_taps->integer, 5, 9) : 8;
    out->cutout_density = r_shadow_cutout_density
                              ? Q_clipf(r_shadow_cutout_density->value, 0.0f, 1.0f)
                              : 0.0f;
    out->smoke_lighting = r_smoke_lighting && (r_smoke_lighting->integer != 0);
    out->reactive_decals = r_reactive_decals && (r_reactive_decals->integer != 0);
    out->scotopic_strength = r_hdr_scotopic
                                 ? Q_clipf(r_hdr_scotopic->value, 0.0f, 1.0f)
                                 : 0.0f;
    const r_color_lut_t *lut = R_ColorLut_GetActive();
    float lut_str = r_colorLut_strength ? Q_clipf(r_colorLut_strength->value, 0.0f, 1.0f) : 1.0f;
    if (lut && lut_str > 0.001f) {
        out->color_lut_active = true;
        out->color_lut_strength = lut_str;
        out->color_lut_dim = lut->dim;
    }
#endif
}

void R_Rend18_ApplyScotopic(const vec3_t linear_rgb, float adapted_luma,
                            float strength, float blue_noise_val,
                            vec3_t out_rgb)
{
    const float s = Q_clipf(strength, 0.0f, 1.0f);
    if (s <= 1e-4f) {
        VectorCopy(linear_rgb, out_rgb);
        return;
    }
    /* Purkinje rod-vision shift in dark adapted scenes (low adapted_luma & pixel luma) */
    const float lum = max(0.2126f * linear_rgb[0] + 0.7152f * linear_rgb[1] + 0.0722f * linear_rgb[2], 0.0f);
    const float rod_luma = max(0.058f * linear_rgb[0] + 0.562f * linear_rgb[1] + 0.380f * linear_rgb[2], 0.0f);
    const float adapt_dark = 1.0f - Q_clipf((adapted_luma - 0.02f) / 0.24f, 0.0f, 1.0f);
    const float pix_dark   = 1.0f - Q_clipf((lum - 0.01f) / 0.16f, 0.0f, 1.0f);
    const float mix_w = Q_clipf(s * adapt_dark * pix_dark * 0.72f, 0.0f, 0.85f);

    /* Cool scotopic tint + subtle blue-noise low-light grain */
    const float grain = (blue_noise_val - 0.5f) * (0.018f * s * adapt_dark);
    const float tint[3] = { 0.78f, 0.90f, 1.14f };
    for (int i = 0; i < 3; ++i) {
        float rod_c = rod_luma * tint[i];
        out_rgb[i] = max(linear_rgb[i] * (1.0f - mix_w) + rod_c * mix_w + grain, 0.0f);
    }
}

bool R_Rend18_IsSmokeParticle(int particle_color_index, int style_hint)
{
    /* Style hint 1 = explicit smoke/steam/dust; keep fire/plasma/sparks emissive */
    if (style_hint == 1) {
        return true;
    }
    if (style_hint > 1) {
        return false;
    }
    /* Classic Q2/Q1 grayscale smoke palette bands (0x00..0x0f dark/mid grey) */
    const int idx = particle_color_index & 0xFF;
    return (idx >= 0x00 && idx <= 0x0F);
}

void R_Rend18_ReactiveDecalMaterial(int decal_type, float alpha,
                                    float *io_roughness, float *io_metallic,
                                    float *out_clearcoat)
{
    const float a = Q_clipf(alpha, 0.0f, 1.0f);
    float r = io_roughness ? *io_roughness : 0.75f;
    float m = io_metallic  ? *io_metallic  : 0.0f;
    float cc = 0.0f;

    /* R_DECAL_BLOOD (= 4): wet glossy Fresnel blood sheen;
     * R_DECAL_SCORCH/BULLET/BLASTER/RAIL (0..3): rough carbon/grime masking metal */
    if (decal_type == 4) {
        r = r * (1.0f - a) + 0.12f * a;
        m = m * (1.0f - a * 0.85f);
        cc = 0.78f * a;
    } else {
        r = r * (1.0f - a) + 0.92f * a;
        m = m * (1.0f - a * 0.90f);
        cc = 0.0f;
    }

    if (io_roughness) *io_roughness = Q_clipf(r, 0.04f, 1.0f);
    if (io_metallic)  *io_metallic  = Q_clipf(m, 0.0f, 1.0f);
    if (out_clearcoat) *out_clearcoat = Q_clipf(cc, 0.0f, 1.0f);
}
