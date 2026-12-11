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

#ifndef RENDERER_DOF_PARAMS_H
#define RENDERER_DOF_PARAMS_H

#include "shared/shared.h"

#define R_DOF_BOKEH_TAP_COUNT 22

typedef struct {
    bool     active;
    float    blur_range;
    float    focus_distance;
    float    focus_range;
    float    luma_strength;
    uint32_t resolution_divisor;
    uint32_t downsample_width;
    uint32_t downsample_height;
} r_dof_dispatch_t;

static inline uint32_t R_CalcDofResolutionDivisor(uint32_t frame_height)
{
    uint32_t divisor = (uint32_t)((double)frame_height / 400.0 + 0.5);
    return divisor > 1u ? divisor : 1u;
}

static inline void R_CalcDofDownsampleExtent(uint32_t frame_width,
                                             uint32_t frame_height,
                                             uint32_t *out_divisor,
                                             uint32_t *out_width,
                                             uint32_t *out_height)
{
    uint32_t safe_w = frame_width > 0u ? frame_width : 1u;
    uint32_t safe_h = frame_height > 0u ? frame_height : 1u;
    uint32_t divisor = R_CalcDofResolutionDivisor(safe_h);
    uint32_t down_w = safe_w / divisor;
    uint32_t down_h = safe_h / divisor;

    if (out_divisor)
        *out_divisor = divisor;
    if (out_width)
        *out_width = down_w > 0u ? down_w : 1u;
    if (out_height)
        *out_height = down_h > 0u ? down_h : 1u;
}

static inline r_dof_dispatch_t R_BuildDofDispatchParams(
    bool r_dof_enabled,
    int split_screen_count,
    float caller_intensity,
    float cvar_blur_range,
    float cvar_focus_distance,
    float cvar_focus_range,
    uint32_t frame_width,
    uint32_t frame_height)
{
    r_dof_dispatch_t out;
    memset(&out, 0, sizeof(out));

    // Gate DoF to single-view rendering (0 or 1 treated as single-view; >1 skips).
    if (!r_dof_enabled || split_screen_count > 1)
        return out;

    float intensity = caller_intensity > 0.0f ? caller_intensity : 0.0f;
    if (intensity > 1.0f)
        intensity = 1.0f;

    float blur_range = (intensity > 0.0f)
        ? (intensity * 4.0f + 2.0f)
        : cvar_blur_range;

    if (blur_range <= 0.0f)
        return out;

    float focus_distance = (cvar_focus_distance > 0.0f) ? cvar_focus_distance : 0.0f;
    float focus_range = (cvar_focus_range > 0.0f) ? cvar_focus_range : 1000.0f;
    float luma_t = blur_range / 6.0f;
    if (luma_t < 0.0f)
        luma_t = 0.0f;
    else if (luma_t > 1.0f)
        luma_t = 1.0f;
    float luma_strength = luma_t + 1.0f;

    out.active = true;
    out.blur_range = blur_range;
    out.focus_distance = focus_distance;
    out.focus_range = focus_range;
    out.luma_strength = luma_strength;
    R_CalcDofDownsampleExtent(frame_width, frame_height,
                              &out.resolution_divisor,
                              &out.downsample_width,
                              &out.downsample_height);
    return out;
}

#endif // RENDERER_DOF_PARAMS_H
