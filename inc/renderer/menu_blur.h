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

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

/*
 * Shared in-game menu soft-focus Gaussian pyramid sampling plan.
 *
 * Architectural design informed by fnTech3's in-game menu soft focus
 * (https://github.com/themuffinator/fnTech3, GPL-2.0-or-later):
 *
 *  1. Two exact 2:1 box halvings (full -> 1/2 -> 1/4) average every source
 *     texel so animated scenes never shimmer or crawl.
 *  2. Four separable H+V blur passes at 1/4 resolution with linearly growing
 *     per-pass sigmas (1:2:3:4 combining in quadrature) smoothly remove high
 *     frequencies before wider taps run.
 *  3. Total sigma scales with target height (resolution-independent from 480p
 *     to 4K) and with caller strength (so fading in/out is a focus pull rather
 *     than a ghosted cross-fade).
 *  4. Both OpenGL and Vulkan execute the same 3-tap linear-sampling binomial-5
 *     kernel (weights 5/16, 6/16, 5/16 at -1.2, 0, +1.2 texels; unit variance
 *     = 2 * (5/16) * 1.2^2 = 0.9) from the same plan for exact visual parity.
 */

#ifndef RENDERER_MENU_BLUR_H
#define RENDERER_MENU_BLUR_H

#include "shared/shared.h"
#include <math.h>

#define R_MENU_BLUR_PASS_COUNT              4u
#define R_MENU_BLUR_SIGMA_FRACTION          0.013f
#define R_MENU_BLUR_LEVEL_DIVISOR           4u
#define R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3 0.9f
#define R_MENU_BLUR_LINEAR3_TAP             1.2f
#define R_MENU_BLUR_MIN_ALPHA               0.004f
#define R_MENU_BLUR_FADE_MS                 140u
#define R_MENU_BLUR_MAX_DT_MS               1000u

typedef struct {
    bool     enabled;
    uint32_t half_width;
    uint32_t half_height;
    uint32_t level_width;
    uint32_t level_height;
    uint32_t pass_count;
    float    pass_sigma[R_MENU_BLUR_PASS_COUNT];
    float    alpha;
} r_menu_blur_plan_t;

static inline uint32_t R_MenuBlur_ScaleExtent(uint32_t extent, uint32_t divisor)
{
    if (divisor == 0u || extent < divisor) {
        return 1u;
    }
    return extent / divisor;
}

static inline float R_MenuBlur_TapSpacing(float pass_sigma, float kernel_unit_variance)
{
    if (!(pass_sigma > 0.0f) || !(kernel_unit_variance > 0.0f)) {
        return 0.0f;
    }
    return pass_sigma / (float)sqrt((double)kernel_unit_variance);
}

static inline bool R_MenuBlur_Plan(float strength,
                                   uint32_t target_width,
                                   uint32_t target_height,
                                   r_menu_blur_plan_t *out_plan)
{
    if (!out_plan) {
        return false;
    }

    memset(out_plan, 0, sizeof(*out_plan));

    /* Reject NaN, non-positive, and sub-visibility strengths safely. */
    if (!(strength > R_MENU_BLUR_MIN_ALPHA)) {
        return false;
    }
    if (strength > 1.0f) {
        strength = 1.0f;
    }

    if (target_width < R_MENU_BLUR_LEVEL_DIVISOR ||
        target_height < R_MENU_BLUR_LEVEL_DIVISOR) {
        return false;
    }

    out_plan->half_width   = R_MenuBlur_ScaleExtent(target_width, 2u);
    out_plan->half_height  = R_MenuBlur_ScaleExtent(target_height, 2u);
    out_plan->level_width  = R_MenuBlur_ScaleExtent(target_width, R_MENU_BLUR_LEVEL_DIVISOR);
    out_plan->level_height = R_MenuBlur_ScaleExtent(target_height, R_MENU_BLUR_LEVEL_DIVISOR);

    float total_sigma = R_MENU_BLUR_SIGMA_FRACTION * (float)target_height * strength /
                        (float)R_MENU_BLUR_LEVEL_DIVISOR;
    if (!(total_sigma > 0.0f)) {
        memset(out_plan, 0, sizeof(*out_plan));
        return false;
    }

    float unit_sum = 0.0f;
    for (uint32_t i = 0; i < R_MENU_BLUR_PASS_COUNT; ++i) {
        float k = (float)(i + 1u);
        unit_sum += k * k;
    }
    float scale = total_sigma / (float)sqrt((double)unit_sum);
    for (uint32_t i = 0; i < R_MENU_BLUR_PASS_COUNT; ++i) {
        out_plan->pass_sigma[i] = scale * (float)(i + 1u);
    }

    out_plan->pass_count = R_MENU_BLUR_PASS_COUNT;
    out_plan->alpha      = strength;
    out_plan->enabled    = true;
    return true;
}

static inline float R_MenuBlur_StepRamp(float current,
                                        float target,
                                        uint32_t dt_ms,
                                        bool instant)
{
    if (!(target > 0.0f)) {
        target = 0.0f;
    } else if (target > 1.0f) {
        target = 1.0f;
    }

    if (!(current > 0.0f)) {
        current = 0.0f;
    } else if (current > 1.0f) {
        current = 1.0f;
    }

    if (instant) {
        return target;
    }

    if (dt_ms == 0u || dt_ms > R_MENU_BLUR_MAX_DT_MS) {
        return current;
    }

    float step = (float)dt_ms / (float)R_MENU_BLUR_FADE_MS;
    if (current < target) {
        current += step;
        if (current > target) {
            current = target;
        }
    } else if (current > target) {
        current -= step;
        if (current < target) {
            current = target;
        }
    }
    return current;
}

#endif /* RENDERER_MENU_BLUR_H */
