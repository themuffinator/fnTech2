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

#ifndef RENDERER_BLOOM_PARAMS_H
#define RENDERER_BLOOM_PARAMS_H

#include "shared/shared.h"
#include <math.h>

#define R_BLOOM_MAX_LEVELS        6
#define R_BLOOM_DEFAULT_LEVELS    5
#define R_BLOOM_DEFAULT_DOWNSCALE 2
#define R_BLOOM_MAX_DOWNSCALE     8
#define R_BLOOM_MAX_ITERATIONS    8
#define R_BLOOM_MIN_SIGMA         0.5f
#define R_BLOOM_MAX_SIGMA         25.0f
#define R_BLOOM_GAUSS_MAX_RADIUS  50
/* Symmetric bilinear-paired Gaussian: tap 0 is center (offset 0), taps 1..N-1
 * pair (2k-1, 2k) and are sampled symmetrically at +offset and -offset.
 * For radius <= 50, ceil(50 / 2) + 1 = 26 entries suffice. */
#define R_BLOOM_GAUSS_MAX_TAPS    ((R_BLOOM_GAUSS_MAX_RADIUS + 1) / 2 + 1)

typedef struct {
    uint32_t level_count;
    uint32_t width[R_BLOOM_MAX_LEVELS];
    uint32_t height[R_BLOOM_MAX_LEVELS];
} r_bloom_mip_chain_t;

typedef struct {
    float tent_radius;
    /* Hardware SRC_ALPHA blend factor for upsampling (level + 1) -> level
     * for level in [0 .. level_count - 2], solved by back-substitution from
     * normalized per-octave weights so every level count and sigma preserves
     * exact unit energy while avoiding unblurred mip-0 cutout edges. */
    float upsample_alpha[R_BLOOM_MAX_LEVELS];
    float octave_weights[R_BLOOM_MAX_LEVELS];
} r_bloom_pyramid_params_t;

typedef struct {
    int   tap_count;
    float sigma;
    float offsets[R_BLOOM_GAUSS_MAX_TAPS];
    float weights[R_BLOOM_GAUSS_MAX_TAPS];
} r_bloom_gaussian_kernel_t;

// Blendo uses a fixed long edge for the glow buffer. TFoL's target_bloomer
// sends strength in hundredths and extra additive gain in thousandths.
// Keep the two profiles distinct even when TFoL runs bundled Gravity Bone.
static inline void R_BlendoBloomParams(vec4_t params, bool standalone, int width, int height,
                                      int intensity, int alpha)
{
    Vector4Clear(params);
    if (width <= 0 || height <= 0)
        return;

    const float edge = standalone ? 128.0f : 256.0f;
    const float step = max(width, height) / edge;
    params[0] = step / width;
    params[1] = step / height;
    params[2] = standalone ? 0.2f : Q_clipf(0.3f + alpha * 0.001f, 0.0f, 1.0f);
    params[3] = standalone ? -1.0f : Q_clipf(intensity * 0.01f, 0.0f, 6.0f);
}

static inline int R_Bloom_ClampDownscale(int downscale)
{
    if (downscale < 1)
        return 1;
    if (downscale > R_BLOOM_MAX_DOWNSCALE)
        return R_BLOOM_MAX_DOWNSCALE;
    return downscale;
}

static inline int R_Bloom_ClampLevels(int levels)
{
    if (levels < 1)
        return 1;
    if (levels > R_BLOOM_MAX_LEVELS)
        return R_BLOOM_MAX_LEVELS;
    return levels;
}

static inline int R_Bloom_ClampIterations(int iterations)
{
    if (iterations < 1)
        return 1;
    if (iterations > R_BLOOM_MAX_ITERATIONS)
        return R_BLOOM_MAX_ITERATIONS;
    return iterations;
}

static inline void R_Bloom_CalcMipChain(uint32_t scene_width,
                                        uint32_t scene_height,
                                        int downscale,
                                        int requested_levels,
                                        r_bloom_mip_chain_t *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));

    uint32_t safe_w = scene_width > 0u ? scene_width : 1u;
    uint32_t safe_h = scene_height > 0u ? scene_height : 1u;
    uint32_t div = (uint32_t)R_Bloom_ClampDownscale(downscale);
    uint32_t max_levels = (uint32_t)R_Bloom_ClampLevels(requested_levels);

    uint32_t w = safe_w / div;
    uint32_t h = safe_h / div;
    if (w < 1u)
        w = 1u;
    if (h < 1u)
        h = 1u;

    out->width[0] = w;
    out->height[0] = h;
    out->level_count = 1u;

    while (out->level_count < max_levels && (w >= 2u && h >= 2u)) {
        w >>= 1;
        h >>= 1;
        if (w < 1u)
            w = 1u;
        if (h < 1u)
            h = 1u;
        out->width[out->level_count] = w;
        out->height[out->level_count] = h;
        out->level_count++;
    }
}

/* Source-texel step multiplier for the 13-tap Jimenez prefilter downsample:
 * - downscale == 1: 0.0 (exact 1:1 per-pixel prefilter)
 * - downscale 2..4: 1.0 (inner +/-1 taps cover the 2x2..4x4 source block,
 *                        outer +/-2 taps provide smooth anti-aliased overlap)
 * - downscale 5..8: downscale * 0.25 (scales cleanly across the 8x8 block) */
static inline float R_Bloom_CalcPrefilterSampleStep(int downscale)
{
    int d = R_Bloom_ClampDownscale(downscale);
    if (d <= 1)
        return 0.0f;
    if (d <= 4)
        return 1.0f;
    return (float)d * 0.25f;
}

/* Maps public sigma [0.5..25.0] and active level count to progressive pyramid
 * per-level hardware blend factors and isotropic source-texel tent radius.
 * Because mip 0 is an unblurred prefilter level while mips 1..N-1 represent
 * progressively wider optical scattering octaves, we assign normalized target
 * octave weights (keeping mip 0 small so emitters do not exhibit hard cutout
 * edges) and solve the exact hardware SRC_ALPHA convex blend factors
 *   upsample_alpha[k] = sum_{j=k+1..N-1} w[j] / sum_{j=k..N-1} w[j]
 * by back-substitution. Uniform fields preserve exact unit energy across all
 * level counts and sigma values. */
static inline r_bloom_pyramid_params_t R_Bloom_CalcPyramidParams(
    float cvar_sigma, uint32_t level_count)
{
    r_bloom_pyramid_params_t params;
    memset(&params, 0, sizeof(params));

    float s = cvar_sigma;
    if (!isfinite(s) || s < R_BLOOM_MIN_SIGMA)
        s = R_BLOOM_MIN_SIGMA;
    if (s > R_BLOOM_MAX_SIGMA)
        s = R_BLOOM_MAX_SIGMA;

    float u = (s - R_BLOOM_MIN_SIGMA) / (R_BLOOM_MAX_SIGMA - R_BLOOM_MIN_SIGMA);
    if (u < 0.0f)
        u = 0.0f;
    else if (u > 1.0f)
        u = 1.0f;
    float curve = sqrtf(u);

    params.tent_radius = 0.85f + 0.65f * curve;

    uint32_t n = level_count;
    if (n < 1u)
        n = 1u;
    if (n > R_BLOOM_MAX_LEVELS)
        n = R_BLOOM_MAX_LEVELS;

    if (n == 1u) {
        params.octave_weights[0] = 1.0f;
        return params;
    }

    float raw[R_BLOOM_MAX_LEVELS];
    float one_minus = 1.0f - curve;
    raw[0] = 0.25f * one_minus * one_minus + 0.02f;
    float ratio = 0.40f + 0.95f * curve;
    float power = 1.0f;
    float sum = raw[0];
    for (uint32_t j = 1u; j < n; j++) {
        raw[j] = power;
        sum += power;
        power *= ratio;
    }

    float inv_sum = 1.0f / (sum > 1e-6f ? sum : 1.0f);
    for (uint32_t j = 0u; j < n; j++) {
        params.octave_weights[j] = raw[j] * inv_sum;
    }

    float accum = params.octave_weights[n - 1u];
    for (int lvl = (int)n - 2; lvl >= 0; lvl--) {
        float next_accum = accum + params.octave_weights[lvl];
        params.upsample_alpha[lvl] =
            next_accum > 1e-6f ? (accum / next_accum) : 0.5f;
        accum = next_accum;
    }
    return params;
}

/* Effective pixel-space Gaussian sigma for single-level mode (levels == 1),
 * normalized to scene height (not swapchain height) so resolution scaling
 * maintains identical screen-space bloom radius. */
static inline float R_Bloom_CalcEffectiveSigma(float cvar_sigma,
                                               uint32_t scene_height,
                                               int downscale)
{
    float s = cvar_sigma;
    if (!isfinite(s) || s < R_BLOOM_MIN_SIGMA)
        s = R_BLOOM_MIN_SIGMA;
    if (s > R_BLOOM_MAX_SIGMA)
        s = R_BLOOM_MAX_SIGMA;

    float h = (float)(scene_height > 0u ? scene_height : 1u);
    float d = (float)R_Bloom_ClampDownscale(downscale);
    float eff = s * (h / 2160.0f) * (4.0f / d);
    if (eff < R_BLOOM_MIN_SIGMA)
        eff = R_BLOOM_MIN_SIGMA;
    if (eff > R_BLOOM_MAX_SIGMA)
        eff = R_BLOOM_MAX_SIGMA;
    return eff;
}

/* Exact C1-continuous quadratic soft-knee highlight curve:
 *   k = threshold * knee
 *   soft = clamp(brightness - threshold + k, 0, 2k)^2 / (4k)
 *   contribution = max(brightness - threshold, soft)
 * Used in shaders and verified by C unit tests. */
static inline float R_Bloom_EvalSoftKnee(float brightness,
                                         float threshold,
                                         float knee_param)
{
    if (!isfinite(brightness) || brightness <= 0.0f)
        return 0.0f;
    float t = (isfinite(threshold) && threshold > 0.0f) ? threshold : 0.0f;
    float kp = isfinite(knee_param) ? Q_clipf(knee_param, 0.0f, 1.0f) : 0.0f;
    float k = t * kp;
    float soft = 0.0f;
    if (k > 1e-5f) {
        float rq = Q_clipf(brightness - t + k, 0.0f, 2.0f * k);
        soft = (rq * rq) / (4.0f * k);
    }
    float hard = brightness - t;
    return hard > soft ? hard : soft;
}

/* Builds an exact symmetric bilinear-paired 1D Gaussian kernel using the true
 * Gaussian distribution exp(-i^2 / (2 * sigma^2)).
 * - tap 0: offset = 0, weight = w[0] (sampled once at tc)
 * - tap k >= 1: sampled at BOTH tc + dir * offset[k] AND tc - dir * offset[k]
 *   with weight weights[k], so total weight = weights[0] + 2 * sum_{k>=1} weights[k] == 1. */
static inline void R_Bloom_BuildSymmetricGaussian(float sigma,
                                                  int max_radius,
                                                  r_bloom_gaussian_kernel_t *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));

    if (!isfinite(sigma) || sigma < R_BLOOM_MIN_SIGMA)
        sigma = R_BLOOM_MIN_SIGMA;
    if (sigma > R_BLOOM_MAX_SIGMA)
        sigma = R_BLOOM_MAX_SIGMA;

    int clamped_max_r = max_radius;
    if (clamped_max_r < 1)
        clamped_max_r = 1;
    if (clamped_max_r > R_BLOOM_GAUSS_MAX_RADIUS)
        clamped_max_r = R_BLOOM_GAUSS_MAX_RADIUS;

    int radius = (int)(sigma * 2.5f + 0.5f);
    if (radius < 1)
        radius = 1;
    if (radius > clamped_max_r)
        radius = clamped_max_r;

    float raw[R_BLOOM_GAUSS_MAX_RADIUS + 1];
    float inv_two_sigma2 = 1.0f / (2.0f * sigma * sigma);
    raw[0] = 1.0f;
    float sum = 1.0f;
    for (int i = 1; i <= radius; i++) {
        float w = expf(-(float)(i * i) * inv_two_sigma2);
        raw[i] = w;
        sum += 2.0f * w;
    }

    float inv_sum = 1.0f / (sum > 1e-6f ? sum : 1.0f);
    out->sigma = sigma;
    out->offsets[0] = 0.0f;
    out->weights[0] = raw[0] * inv_sum;

    int tap = 1;
    for (int i = 1; i <= radius && tap < R_BLOOM_GAUSS_MAX_TAPS; i += 2, tap++) {
        if (i == radius) {
            out->offsets[tap] = (float)i;
            out->weights[tap] = raw[i] * inv_sum;
        } else {
            float w0 = raw[i];
            float w1 = raw[i + 1];
            float w = w0 + w1;
            out->offsets[tap] = (w > 1e-12f) ? ((float)i + w1 / w) : (float)i;
            out->weights[tap] = w * inv_sum;
        }
    }
    out->tap_count = tap;
}

#endif // RENDERER_BLOOM_PARAMS_H
