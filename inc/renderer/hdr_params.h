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

#ifndef RENDERER_HDR_PARAMS_H
#define RENDERER_HDR_PARAMS_H

#include "shared/shared.h"
#include <math.h>

typedef enum {
    R_HDR_TONEMAP_ACES = 0,
    R_HDR_TONEMAP_AGX = 1,
    R_HDR_TONEMAP_PBR_NEUTRAL = 2,
    R_HDR_TONEMAP_REINHARD = 3,
    R_HDR_TONEMAP_MAX = 3,
} r_hdr_tonemap_t;

#define R_HDR_DEFAULT_WHITE          4.0f
#define R_HDR_DEFAULT_GAMMA          2.2f
#define R_HDR_MIN_WHITE              0.1f
#define R_HDR_MAX_WHITE              20.0f
#define R_HDR_MIN_GAMMA              1.0f
#define R_HDR_MAX_GAMMA              3.0f
#define R_HDR_MIN_EXPOSURE           0.0f
#define R_HDR_MAX_EXPOSURE           10.0f

/* Photographic 18% linear middle-gray key value for calibrated auto-exposure. */
#define R_HDR_AUTO_KEY_VALUE         0.18f
#define R_HDR_AUTO_MIN_EXPOSURE      0.05f
#define R_HDR_AUTO_MAX_EXPOSURE      16.0f
#define R_HDR_AUTO_MAX_DT            0.5f
/* Eye adaptation darkens faster on sudden bright flashes than it recovers in darkness. */
#define R_HDR_AUTO_DARKEN_RATE_SCALE 1.5f

#define R_GAMMA_MIN                  0.3f
#define R_GAMMA_MAX                  3.0f
#define R_GAMMA_DEFAULT              1.0f

static inline int R_Hdr_ClampTonemap(int mode)
{
    if (mode < R_HDR_TONEMAP_ACES)
        return R_HDR_TONEMAP_ACES;
    if (mode > R_HDR_TONEMAP_MAX)
        return R_HDR_TONEMAP_MAX;
    return mode;
}

static inline float R_Hdr_ClampExposure(float exposure)
{
    if (!isfinite(exposure))
        return 1.0f;
    return Q_clipf(exposure, R_HDR_MIN_EXPOSURE, R_HDR_MAX_EXPOSURE);
}

static inline float R_Hdr_ClampWhite(float white_point)
{
    if (!isfinite(white_point))
        return R_HDR_DEFAULT_WHITE;
    return Q_clipf(white_point, R_HDR_MIN_WHITE, R_HDR_MAX_WHITE);
}

static inline float R_Hdr_ClampGamma(float gamma)
{
    if (!isfinite(gamma))
        return R_HDR_DEFAULT_GAMMA;
    return Q_clipf(gamma, R_HDR_MIN_GAMMA, R_HDR_MAX_GAMMA);
}

/* Exact IEC 61966-2-1 sRGB transfer functions with safe non-negative clamping. */
static inline float R_Hdr_SrgbToLinear(float c)
{
    if (!isfinite(c) || c <= 0.0f)
        return 0.0f;
    return (c <= 0.04045f) ? (c / 12.92f) : powf((c + 0.055f) / 1.055f, 2.4f);
}

static inline float R_Hdr_LinearToSrgb(float c)
{
    if (!isfinite(c) || c <= 0.0f)
        return 0.0f;
    return (c <= 0.0031308f)
               ? (c * 12.92f)
               : (1.055f * powf(c, 1.0f / 2.4f) - 0.055f);
}

/* Scene linearization / display encoding matching the GL & VK shaders:
 * default gamma (2.2) uses exact IEC 61966-2-1 sRGB EOTF/OETF (extended
 * cleanly above 1.0 for HDR highlights); custom overrides honor pow(c, g). */
static inline float R_Hdr_SceneToLinear(float c, float hdr_gamma)
{
    if (!isfinite(c) || c <= 0.0f)
        return 0.0f;
    float g = R_Hdr_ClampGamma(hdr_gamma);
    if (g <= 1.0001f)
        return min(c, 65000.0f);
    if (fabsf(g - R_HDR_DEFAULT_GAMMA) < 0.005f)
        return min(R_Hdr_SrgbToLinear(c), 65000.0f);
    return min(powf(c, g), 65000.0f);
}

static inline float R_Hdr_LinearToDisplay(float c, float hdr_gamma)
{
    if (!isfinite(c) || c <= 0.0f)
        return 0.0f;
    float clamped = Q_clipf(c, 0.0f, 1.0f);
    float g = R_Hdr_ClampGamma(hdr_gamma);
    if (g <= 1.0001f)
        return clamped;
    if (fabsf(g - R_HDR_DEFAULT_GAMMA) < 0.005f)
        return Q_clipf(R_Hdr_LinearToSrgb(clamped), 0.0f, 1.0f);
    return Q_clipf(powf(clamped, 1.0f / g), 0.0f, 1.0f);
}

/* Photographic log-average linear luminance (Reinhard 2002 key luminance)
 * matching the 16x16 -> 1x1 GPU auto-exposure reduction. */
static inline float R_Hdr_EvalLogAvgLuma(const float *linear_lumas, size_t count,
                                         float min_luma, float max_luma)
{
    float lo_clamp = (isfinite(min_luma) && min_luma > 1e-4f) ? min_luma : 1e-4f;
    float hi_clamp = (isfinite(max_luma) && max_luma >= lo_clamp) ? max_luma : lo_clamp;
    if (!linear_lumas || count == 0)
        return lo_clamp;

    float sample_lo = max(lo_clamp * 0.25f, 1e-4f);
    float sample_hi = max(hi_clamp * 4.0f, 1.0f);
    double log_sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        float l = (isfinite(linear_lumas[i]) && linear_lumas[i] > 0.0f)
                      ? linear_lumas[i]
                      : sample_lo;
        l = Q_clipf(l, sample_lo, sample_hi);
        log_sum += log((double)l);
    }
    float avg = (float)exp(log_sum / (double)count);
    return Q_clipf(avg, lo_clamp, hi_clamp);
}

/* Deterministic IEEE-754 binary32 -> binary16 (FP16) conversion with
 * round-to-nearest-even and safe saturation for HDR lightmaps and textures. */
static inline uint16_t R_FloatToHalf(float value)
{
    if (!isfinite(value))
        return 0u;
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    const uint16_t sign = (uint16_t)((bits >> 16) & 0x8000u);
    const uint32_t abs_bits = bits & 0x7fffffffu;

    if (abs_bits >= 0x477fe000u) {
        return (uint16_t)(sign | 0x7bffu); /* saturate at max finite FP16 (65504) */
    }
    if (abs_bits < 0x38800000u) {
        /* Subnormal or zero in binary16. */
        const uint32_t exp = abs_bits >> 23;
        if (exp < 102u)
            return sign;
        const uint32_t mant = (abs_bits & 0x007fffffu) | 0x00800000u;
        const uint32_t shift = 126u - exp;
        const uint32_t round_bit = 1u << (shift - 1u);
        const uint32_t lower_mask = (1u << shift) - 1u;
        uint32_t half_mant = mant >> shift;
        if ((mant & lower_mask) > round_bit ||
            ((mant & lower_mask) == round_bit && (half_mant & 1u))) {
            half_mant++;
        }
        return (uint16_t)(sign | half_mant);
    }

    const uint32_t exp = ((abs_bits >> 23) - 112u) << 10;
    const uint32_t mant = abs_bits & 0x007fffffu;
    const uint32_t round_mask = 0x00001fffu;
    const uint32_t round_half = 0x00001000u;
    uint32_t half_bits = exp | (mant >> 13);
    if ((mant & round_mask) > round_half ||
        ((mant & round_mask) == round_half && (half_bits & 1u))) {
        half_bits++;
    }
    return (uint16_t)(sign | half_bits);
}

static inline float R_HalfToFloat(uint16_t h)
{
    const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1fu;
    const uint32_t mant = h & 0x03ffu;
    uint32_t bits;

    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            float f = ldexpf((float)mant, -24);
            return sign ? -f : f;
        }
    } else if (exp == 31u) {
        bits = sign | 0x7f800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

static inline float R_Hdr_AcesCurve(float x)
{
    if (!isfinite(x) || x <= 0.0f)
        return 0.0f;
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;
    return Q_clipf((x * (a * x + b)) / (x * (c * x + d) + e), 0.0f, 1.0f);
}

static inline float R_Hdr_CalcAcesInvWhite(float white_point)
{
    float w = R_Hdr_ClampWhite(white_point);
    float mapped = R_Hdr_AcesCurve(w);
    return 1.0f / max(mapped, 1e-4f);
}

static inline void R_Hdr_TonemapAces(const float in[3], float white_point,
                                     float out[3])
{
    float inv_white = R_Hdr_CalcAcesInvWhite(white_point);
    for (int i = 0; i < 3; i++) {
        out[i] = Q_clipf(R_Hdr_AcesCurve(in[i]) * inv_white, 0.0f, 1.0f);
    }
}

/* Troy Sobotka / Benjamin Wrensch real-time AgX approximation returning linear
 * [0, 1] RGB so the caller's display gamma / EOTF stage remains uniform across
 * all tone mappers. */
static inline void R_Hdr_TonemapAgx(const float in[3], float out[3])
{
    float r = (isfinite(in[0]) && in[0] > 0.0f) ? in[0] : 0.0f;
    float g = (isfinite(in[1]) && in[1] > 0.0f) ? in[1] : 0.0f;
    float b = (isfinite(in[2]) && in[2] > 0.0f) ? in[2] : 0.0f;

    /* Inset matrix (linear sRGB -> AgX working primaries) */
    float ir = 0.842479062253094f * r + 0.0784335999999992f * g + 0.0792237451477643f * b;
    float ig = 0.0423282422610123f * r + 0.878468636469772f  * g + 0.0791661274605434f * b;
    float ib = 0.0423756549057051f * r + 0.0784336f          * g + 0.879142973793104f  * b;

    const float min_ev = -12.47393f;
    const float max_ev = 4.026069f;
    const float inv_range = 1.0f / (max_ev - min_ev);
    float v[3] = { ir, ig, ib };
    for (int i = 0; i < 3; i++) {
        float lv = log2f(max(v[i], 1e-10f));
        float x = Q_clipf((lv - min_ev) * inv_range, 0.0f, 1.0f);
        float x2 = x * x;
        float x4 = x2 * x2;
        v[i] = 15.5f * x4 * x2
             - 40.14f * x4 * x
             + 31.96f * x4
             - 6.868f * x2 * x
             + 0.4298f * x2
             + 0.1191f * x
             - 0.00232f;
    }

    /* Outset matrix (AgX working primaries -> display-encoded sRGB) */
    float or_ =  1.19687900512017f   * v[0] - 0.0980208811401368f * v[1] - 0.0990297440797205f * v[2];
    float og_ = -0.0528968517574562f * v[0] + 1.15190312990417f   * v[1] - 0.0989611768448433f * v[2];
    float ob_ = -0.0529716355144438f * v[0] - 0.0980434501171241f * v[1] + 1.15107367264116f   * v[2];

    /* AgX sigmoid output is display-encoded sRGB; convert back to exact
     * linear [0, 1] via IEC 61966-2-1 EOTF for the shared output-gamma stage. */
    out[0] = R_Hdr_SrgbToLinear(Q_clipf(or_, 0.0f, 1.0f));
    out[1] = R_Hdr_SrgbToLinear(Q_clipf(og_, 0.0f, 1.0f));
    out[2] = R_Hdr_SrgbToLinear(Q_clipf(ob_, 0.0f, 1.0f));
}

/* Khronos PBR Neutral tone mapper: preserves base colors verbatim below 0.76
 * while compressing and gently desaturating bright highlights toward white. */
static inline void R_Hdr_TonemapPbrNeutral(const float in[3], float out[3])
{
    float r = (isfinite(in[0]) && in[0] > 0.0f) ? in[0] : 0.0f;
    float g = (isfinite(in[1]) && in[1] > 0.0f) ? in[1] : 0.0f;
    float b = (isfinite(in[2]) && in[2] > 0.0f) ? in[2] : 0.0f;

    const float start_compression = 0.8f - 0.04f;
    const float desaturation = 0.15f;

    float x = min(r, min(g, b));
    float offset = x < 0.08f ? (x - 6.25f * x * x) : 0.04f;
    r -= offset;
    g -= offset;
    b -= offset;

    float peak = max(r, max(g, b));
    if (peak >= start_compression) {
        const float d = 1.0f - start_compression;
        float new_peak = 1.0f - (d * d) / (peak + d - start_compression);
        float scale = new_peak / max(peak, 1e-6f);
        r *= scale;
        g *= scale;
        b *= scale;
        float g_desat = 1.0f / (desaturation * (peak - new_peak) + 1.0f);
        r = new_peak + (r - new_peak) * g_desat;
        g = new_peak + (g - new_peak) * g_desat;
        b = new_peak + (b - new_peak) * g_desat;
    }

    out[0] = Q_clipf(r, 0.0f, 1.0f);
    out[1] = Q_clipf(g, 0.0f, 1.0f);
    out[2] = Q_clipf(b, 0.0f, 1.0f);
}

/* Analytic Extended Reinhard: maps white_point exactly to 1.0. */
static inline void R_Hdr_TonemapReinhard(const float in[3], float white_point,
                                         float out[3])
{
    float w = R_Hdr_ClampWhite(white_point);
    float inv_w2 = 1.0f / max(w * w, 1e-4f);
    for (int i = 0; i < 3; i++) {
        float x = (isfinite(in[i]) && in[i] > 0.0f) ? in[i] : 0.0f;
        out[i] = Q_clipf((x * (1.0f + x * inv_w2)) / (1.0f + x), 0.0f, 1.0f);
    }
}

static inline void R_Hdr_Tonemap(int mode, const float in[3], float white_point,
                                 float out[3])
{
    switch (R_Hdr_ClampTonemap(mode)) {
    case R_HDR_TONEMAP_AGX:
        R_Hdr_TonemapAgx(in, out);
        return;
    case R_HDR_TONEMAP_PBR_NEUTRAL:
        R_Hdr_TonemapPbrNeutral(in, out);
        return;
    case R_HDR_TONEMAP_REINHARD:
        R_Hdr_TonemapReinhard(in, white_point, out);
        return;
    case R_HDR_TONEMAP_ACES:
    default:
        R_Hdr_TonemapAces(in, white_point, out);
        return;
    }
}

static inline float R_Hdr_CalcAutoExposureAlpha(float speed, float frametime)
{
    if (!isfinite(speed) || speed <= 0.0f)
        return 1.0f;
    float s = Q_clipf(speed, 0.0f, 60.0f);
    float dt = (isfinite(frametime) && frametime > 0.0f)
                   ? Q_clipf(frametime, 0.0f, R_HDR_AUTO_MAX_DT)
                   : 0.0f;
    return Q_clipf(1.0f - expf(-s * dt), 0.0f, 1.0f);
}

static inline float R_Hdr_EvalAutoExposureTarget(float linear_luma,
                                                 float exposure_bias,
                                                 float min_luma,
                                                 float max_luma)
{
    float lo = (isfinite(min_luma) && min_luma > 1e-4f) ? min_luma : 1e-4f;
    float hi = (isfinite(max_luma) && max_luma >= lo) ? max_luma : lo;
    float lum = (isfinite(linear_luma) && linear_luma > 0.0f) ? linear_luma : lo;
    lum = Q_clipf(lum, lo, hi);
    float bias = R_Hdr_ClampExposure(exposure_bias);
    float target = (R_HDR_AUTO_KEY_VALUE * bias) / max(lum, 1e-4f);
    return Q_clipf(target, R_HDR_AUTO_MIN_EXPOSURE, R_HDR_AUTO_MAX_EXPOSURE);
}

static inline float R_Hdr_EvalAutoExposureStep(float prev_exposure,
                                               float linear_luma,
                                               float exposure_bias,
                                               float min_luma,
                                               float max_luma,
                                               float speed,
                                               float frametime,
                                               bool snap_immediate)
{
    float target = R_Hdr_EvalAutoExposureTarget(linear_luma, exposure_bias,
                                                min_luma, max_luma);
    if (snap_immediate || !isfinite(prev_exposure) || prev_exposure <= 0.0f)
        return target;

    float safe_prev = Q_clipf(prev_exposure,
                              R_HDR_AUTO_MIN_EXPOSURE, R_HDR_AUTO_MAX_EXPOSURE);
    float rate = (target < safe_prev)
                     ? (speed * R_HDR_AUTO_DARKEN_RATE_SCALE)
                     : speed;
    float alpha = R_Hdr_CalcAutoExposureAlpha(rate, frametime);
    return safe_prev + (target - safe_prev) * alpha;
}

/* Display gamma helpers (Quake II convention: lower gamma = brighter image,
 * applied directly as pow(c, gamma)). */
static inline float R_Gamma_Clamp(float gamma)
{
    if (!isfinite(gamma))
        return R_GAMMA_DEFAULT;
    return Q_clipf(gamma, R_GAMMA_MIN, R_GAMMA_MAX);
}

static inline bool R_Gamma_IsIdentity(float gamma)
{
    return fabsf(R_Gamma_Clamp(gamma) - 1.0f) <= 1e-4f;
}

static inline byte R_Gamma_EvalByte(byte value, float gamma, int overbright_bits)
{
    float g = R_Gamma_Clamp(gamma);
    int shift = overbright_bits > 0 ? overbright_bits : 0;
    int v;
    if (R_Gamma_IsIdentity(g)) {
        v = (int)value;
    } else {
        double normalized = (double)value / 255.0;
        v = (int)(255.0 * pow(normalized, (double)g) + 0.5);
    }
    v <<= shift;
    if (v < 0)
        v = 0;
    if (v > 255)
        v = 255;
    return (byte)v;
}

static inline void R_Gamma_BuildTable8(float gamma, int overbright_bits,
                                       byte out[256])
{
    if (!out)
        return;
    for (int i = 0; i < 256; i++) {
        out[i] = R_Gamma_EvalByte((byte)i, gamma, overbright_bits);
    }
}

/* Full 16-bit precision hardware gamma ramp [0..65535] avoiding 8-bit truncation
 * and 65280 white-ceiling clamping. */
static inline void R_Gamma_BuildRamp16(float gamma, int overbright_bits,
                                       uint16_t out[256])
{
    if (!out)
        return;
    float g = R_Gamma_Clamp(gamma);
    int shift = overbright_bits > 0 ? overbright_bits : 0;
    for (int i = 0; i < 256; i++) {
        int v;
        if (R_Gamma_IsIdentity(g)) {
            v = i * 257;
        } else {
            double normalized = (double)i / 255.0;
            v = (int)(65535.0 * pow(normalized, (double)g) + 0.5);
        }
        v <<= shift;
        if (v < 0)
            v = 0;
        if (v > 65535)
            v = 65535;
        out[i] = (uint16_t)v;
    }
}

#endif /* RENDERER_HDR_PARAMS_H */
