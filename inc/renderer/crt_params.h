/*
Copyright (C) 2026 fnTech2 contributors

Adapted from fnTech3's final-pass CRT emulation (GPL-2.0-or-later):
https://github.com/themuffinator/fnTech3

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#ifndef RENDERER_CRT_PARAMS_H
#define RENDERER_CRT_PARAMS_H

#include "shared/shared.h"
#include <math.h>

#define R_CRT_DEFAULT_AMOUNT            1.0f
#define R_CRT_MIN_AMOUNT                0.0f
#define R_CRT_MAX_AMOUNT                1.0f
#define R_CRT_ACTIVE_AMOUNT_EPS         0.001f

#define R_CRT_DEFAULT_SCANLINE_STRENGTH 0.55f
#define R_CRT_MIN_SCANLINE_STRENGTH     0.0f
#define R_CRT_MAX_SCANLINE_STRENGTH     1.0f

#define R_CRT_DEFAULT_MASK_STRENGTH     0.35f
#define R_CRT_MIN_MASK_STRENGTH         0.0f
#define R_CRT_MAX_MASK_STRENGTH         1.0f

#define R_CRT_DEFAULT_CURVATURE         0.01f
#define R_CRT_MIN_CURVATURE             0.0f
#define R_CRT_MAX_CURVATURE             0.25f

#define R_CRT_DEFAULT_CHROMATIC         1.35f
#define R_CRT_MIN_CHROMATIC             0.0f
#define R_CRT_MAX_CHROMATIC             8.0f

#define R_CRT_TIME_WRAP_SECONDS         86400.0f

typedef struct {
    float amount;
    float scanline_strength;
    float mask_strength;
    float curvature;
    float chromatic;
    float time_seconds;
    float inv_width;
    float inv_height;
    float width;
    float height;
    bool  active;
} r_crt_params_t;

static inline float R_Crt_SanitizeFloat(float value, float fallback,
                                        float min_val, float max_val)
{
    if (!isfinite(value))
        value = fallback;
    if (value < min_val)
        return min_val;
    if (value > max_val)
        return max_val;
    return value;
}

static inline float R_Crt_ClampAmount(float amount)
{
    return R_Crt_SanitizeFloat(amount, R_CRT_DEFAULT_AMOUNT,
                               R_CRT_MIN_AMOUNT, R_CRT_MAX_AMOUNT);
}

static inline float R_Crt_ClampScanlineStrength(float strength)
{
    return R_Crt_SanitizeFloat(strength, R_CRT_DEFAULT_SCANLINE_STRENGTH,
                               R_CRT_MIN_SCANLINE_STRENGTH,
                               R_CRT_MAX_SCANLINE_STRENGTH);
}

static inline float R_Crt_ClampMaskStrength(float strength)
{
    return R_Crt_SanitizeFloat(strength, R_CRT_DEFAULT_MASK_STRENGTH,
                               R_CRT_MIN_MASK_STRENGTH,
                               R_CRT_MAX_MASK_STRENGTH);
}

static inline float R_Crt_ClampCurvature(float curvature)
{
    return R_Crt_SanitizeFloat(curvature, R_CRT_DEFAULT_CURVATURE,
                               R_CRT_MIN_CURVATURE, R_CRT_MAX_CURVATURE);
}

static inline float R_Crt_ClampChromatic(float chromatic)
{
    return R_Crt_SanitizeFloat(chromatic, R_CRT_DEFAULT_CHROMATIC,
                               R_CRT_MIN_CHROMATIC, R_CRT_MAX_CHROMATIC);
}

static inline float R_Crt_WrapTime(float time_seconds)
{
    if (!isfinite(time_seconds) || time_seconds <= 0.0f)
        return 0.0f;
    float wrapped = fmodf(time_seconds, R_CRT_TIME_WRAP_SECONDS);
    return (wrapped >= 0.0f && isfinite(wrapped)) ? wrapped : 0.0f;
}

static inline r_crt_params_t R_Crt_BuildParams(
    bool enabled, float amount, float scanline_strength, float mask_strength,
    float curvature, float chromatic, float time_seconds, int width, int height)
{
    r_crt_params_t out;
    int safe_w = width > 0 ? width : 1;
    int safe_h = height > 0 ? height : 1;

    out.amount = R_Crt_ClampAmount(amount);
    out.scanline_strength = R_Crt_ClampScanlineStrength(scanline_strength);
    out.mask_strength = R_Crt_ClampMaskStrength(mask_strength);
    out.curvature = R_Crt_ClampCurvature(curvature);
    out.chromatic = R_Crt_ClampChromatic(chromatic);
    out.time_seconds = R_Crt_WrapTime(time_seconds);
    out.width = (float)safe_w;
    out.height = (float)safe_h;
    out.inv_width = 1.0f / out.width;
    out.inv_height = 1.0f / out.height;
    out.active = enabled && (out.amount > R_CRT_ACTIVE_AMOUNT_EPS);
    return out;
}

#endif /* RENDERER_CRT_PARAMS_H */
