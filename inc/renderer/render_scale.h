/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define R_RESOLUTION_SCALE_MIN          0.1f
#define R_RESOLUTION_SCALE_MAX          2.0f
#define R_RESOLUTION_SCALE_ADAPTIVE_MAX 1.0f

enum {
    R_RESCALE_FILTER_LINEAR  = 0,
    R_RESCALE_FILTER_NEAREST = 1,
    R_RESCALE_FILTER_CAS     = 2,
};

static inline float R_ResolutionScale_Clamp(float scale)
{
    if (!isfinite(scale))
        return 1.0f;
    if (scale < R_RESOLUTION_SCALE_MIN)
        return R_RESOLUTION_SCALE_MIN;
    if (scale > R_RESOLUTION_SCALE_MAX)
        return R_RESOLUTION_SCALE_MAX;
    return scale;
}

static inline float R_ResolutionScale_ClampAdaptive(float scale)
{
    scale = R_ResolutionScale_Clamp(scale);
    if (scale > R_RESOLUTION_SCALE_ADAPTIVE_MAX)
        return R_RESOLUTION_SCALE_ADAPTIVE_MAX;
    return scale;
}

static inline int R_ResolutionScale_ClampFilter(int filter_mode)
{
    if (filter_mode <= R_RESCALE_FILTER_LINEAR)
        return R_RESCALE_FILTER_LINEAR;
    if (filter_mode == R_RESCALE_FILTER_NEAREST)
        return R_RESCALE_FILTER_NEAREST;
    return R_RESCALE_FILTER_CAS;
}

static inline void R_ResolutionScale_CalcExtent(uint32_t output_w,
                                                uint32_t output_h,
                                                float scale_w,
                                                float scale_h,
                                                uint32_t max_w,
                                                uint32_t max_h,
                                                uint32_t *out_w,
                                                uint32_t *out_h)
{
    uint32_t base_w = output_w ? output_w : 1u;
    uint32_t base_h = output_h ? output_h : 1u;
    float sw = R_ResolutionScale_Clamp(scale_w);
    float sh = R_ResolutionScale_Clamp(scale_h);

    double raw_w = (double)base_w * (double)sw + 0.5;
    double raw_h = (double)base_h * (double)sh + 0.5;
    uint32_t rw = raw_w < 1.0 ? 1u : (uint32_t)raw_w;
    uint32_t rh = raw_h < 1.0 ? 1u : (uint32_t)raw_h;

    if ((max_w > 0u && rw > max_w) || (max_h > 0u && rh > max_h)) {
        double fit = 1.0;
        if (max_w > 0u && rw > max_w) {
            double fw = (double)max_w / (double)rw;
            if (fw < fit)
                fit = fw;
        }
        if (max_h > 0u && rh > max_h) {
            double fh = (double)max_h / (double)rh;
            if (fh < fit)
                fit = fh;
        }
        rw = (uint32_t)floor((double)rw * fit);
        rh = (uint32_t)floor((double)rh * fit);
        if (rw < 1u)
            rw = 1u;
        if (rh < 1u)
            rh = 1u;
        if (max_w > 0u && rw > max_w)
            rw = max_w;
        if (max_h > 0u && rh > max_h)
            rh = max_h;
    }

    if (out_w)
        *out_w = rw;
    if (out_h)
        *out_h = rh;
}

static inline bool R_ResolutionScale_UseNearestUpscale(int filter_mode,
                                                       uint32_t render_w,
                                                       uint32_t render_h,
                                                       uint32_t output_w,
                                                       uint32_t output_h)
{
    if (R_ResolutionScale_ClampFilter(filter_mode) != R_RESCALE_FILTER_NEAREST)
        return false;
    return render_w < output_w || render_h < output_h;
}

static inline bool R_ResolutionScale_UseCasUpscale(int filter_mode,
                                                   uint32_t render_w,
                                                   uint32_t render_h,
                                                   uint32_t output_w,
                                                   uint32_t output_h)
{
    (void)render_w;
    (void)render_h;
    (void)output_w;
    (void)output_h;
    return R_ResolutionScale_ClampFilter(filter_mode) == R_RESCALE_FILTER_CAS;
}

static inline int R_Msaa_SanitizeSamples(int requested, int max_supported)
{
    if (requested < 2 || max_supported < 2)
        return 0;
    int clamped = requested < max_supported ? requested : max_supported;
    int pow2 = 2;
    while ((pow2 << 1) > 0 && (pow2 << 1) <= clamped)
        pow2 <<= 1;
    return pow2;
}

#define R_ZNEAR_MIN     0.5f
#define R_ZNEAR_MAX     8.0f
#define R_ZNEAR_DEFAULT 2.0f

static inline float R_ClampZNear(float znear)
{
    if (!isfinite(znear))
        return R_ZNEAR_DEFAULT;
    if (znear < R_ZNEAR_MIN)
        return R_ZNEAR_MIN;
    if (znear > R_ZNEAR_MAX)
        return R_ZNEAR_MAX;
    return znear;
}
