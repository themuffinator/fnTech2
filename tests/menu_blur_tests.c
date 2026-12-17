/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "renderer/menu_blur.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

static bool near_f(float a, float b, float eps)
{
    return fabsf(a - b) <= eps;
}

static int test_rejected_inputs(void)
{
    r_menu_blur_plan_t plan;

    CHECK(!R_MenuBlur_Plan(1.0f, 1920, 1080, NULL));
    CHECK(!R_MenuBlur_Plan(0.0f, 1920, 1080, &plan) && !plan.enabled);
    CHECK(!R_MenuBlur_Plan(-0.5f, 1920, 1080, &plan) && !plan.enabled);
    CHECK(!R_MenuBlur_Plan(R_MENU_BLUR_MIN_ALPHA, 1920, 1080, &plan) && !plan.enabled);
    CHECK(!R_MenuBlur_Plan(NAN, 1920, 1080, &plan) && !plan.enabled);
    CHECK(!R_MenuBlur_Plan(1.0f, 0, 1080, &plan) && !plan.enabled);
    CHECK(!R_MenuBlur_Plan(1.0f, 1920, 0, &plan) && !plan.enabled);
    CHECK(!R_MenuBlur_Plan(1.0f, 3, 1080, &plan) && !plan.enabled);
    CHECK(!R_MenuBlur_Plan(1.0f, 1920, 3, &plan) && !plan.enabled);

    return 0;
}

static int test_pyramid_extents_and_sigma_quadrature(void)
{
    r_menu_blur_plan_t p1080, p1080_wide, p4k, pmin;

    CHECK(R_MenuBlur_Plan(1.0f, 1920, 1080, &p1080));
    CHECK(p1080.enabled);
    CHECK(p1080.half_width == 960u && p1080.half_height == 540u);
    CHECK(p1080.level_width == 480u && p1080.level_height == 270u);
    CHECK(p1080.pass_count == R_MENU_BLUR_PASS_COUNT);
    CHECK(near_f(p1080.alpha, 1.0f, 1e-6f));

    /* Per-pass sigmas grow as 1:2:3:4 and combine in quadrature to total_sigma. */
    float expected_total = R_MENU_BLUR_SIGMA_FRACTION * 1080.0f /
                           (float)R_MENU_BLUR_LEVEL_DIVISOR;
    float sum_sq = 0.0f;
    for (uint32_t i = 0; i < p1080.pass_count; ++i) {
        CHECK(near_f(p1080.pass_sigma[i], p1080.pass_sigma[0] * (float)(i + 1u), 1e-5f));
        sum_sq += p1080.pass_sigma[i] * p1080.pass_sigma[i];
    }
    CHECK(near_f(sqrtf(sum_sq), expected_total, 1e-4f));

    /* Width does not change total sigma (ultrawide matches 16:9 at same height). */
    CHECK(R_MenuBlur_Plan(1.0f, 3440, 1080, &p1080_wide));
    for (uint32_t i = 0; i < R_MENU_BLUR_PASS_COUNT; ++i) {
        CHECK(near_f(p1080_wide.pass_sigma[i], p1080.pass_sigma[i], 1e-6f));
    }

    /* 4K doubles sigma relative to 1080p so screen-fraction softness stays constant. */
    CHECK(R_MenuBlur_Plan(1.0f, 3840, 2160, &p4k));
    CHECK(p4k.half_width == 1920u && p4k.half_height == 1080u);
    CHECK(p4k.level_width == 960u && p4k.level_height == 540u);
    CHECK(near_f(p4k.pass_sigma[0], p1080.pass_sigma[0] * 2.0f, 1e-5f));

    /* Minimum 4x4 target never collapses to zero extents. */
    CHECK(R_MenuBlur_Plan(1.0f, 4, 4, &pmin));
    CHECK(pmin.half_width == 2u && pmin.half_height == 2u);
    CHECK(pmin.level_width == 1u && pmin.level_height == 1u);

    return 0;
}

static int test_strength_scaling_and_tap_spacing(void)
{
    r_menu_blur_plan_t half, full, over;

    CHECK(R_MenuBlur_Plan(0.5f, 1280, 720, &half));
    CHECK(R_MenuBlur_Plan(1.0f, 1280, 720, &full));
    CHECK(R_MenuBlur_Plan(2.5f, 1280, 720, &over));

    CHECK(half.pass_count == full.pass_count);
    CHECK(near_f(half.alpha, 0.5f, 1e-6f));
    CHECK(near_f(over.alpha, 1.0f, 1e-6f));
    for (uint32_t i = 0; i < R_MENU_BLUR_PASS_COUNT; ++i) {
        CHECK(near_f(half.pass_sigma[i], full.pass_sigma[i] * 0.5f, 1e-5f));
        CHECK(near_f(over.pass_sigma[i], full.pass_sigma[i], 1e-6f));
    }

    /* Linear-3 kernel variance identity: 2 * (5/16) * 1.2^2 == 0.9 */
    float expected_var = 2.0f * (5.0f / 16.0f) *
                         R_MENU_BLUR_LINEAR3_TAP * R_MENU_BLUR_LINEAR3_TAP;
    CHECK(near_f(expected_var, R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3, 1e-6f));

    float spacing = R_MenuBlur_TapSpacing(full.pass_sigma[2],
                                          R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3);
    CHECK(spacing > 0.0f);
    CHECK(near_f(spacing * sqrtf(R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3),
                 full.pass_sigma[2], 1e-5f));

    CHECK(R_MenuBlur_TapSpacing(0.0f, R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3) == 0.0f);
    CHECK(R_MenuBlur_TapSpacing(-1.0f, R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3) == 0.0f);
    CHECK(R_MenuBlur_TapSpacing(1.0f, 0.0f) == 0.0f);
    CHECK(R_MenuBlur_TapSpacing(NAN, R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3) == 0.0f);

    return 0;
}

static int test_wall_clock_ramp(void)
{
    /* Normal 140ms fade in and out */
    float s = R_MenuBlur_StepRamp(0.0f, 1.0f, 70u, false);
    CHECK(near_f(s, 0.5f, 1e-5f));
    s = R_MenuBlur_StepRamp(s, 1.0f, 70u, false);
    CHECK(near_f(s, 1.0f, 1e-5f));
    s = R_MenuBlur_StepRamp(s, 0.0f, 70u, false);
    CHECK(near_f(s, 0.5f, 1e-5f));
    s = R_MenuBlur_StepRamp(s, 0.0f, 140u, false);
    CHECK(near_f(s, 0.0f, 1e-5f));

    /* Instant snap for reduced motion */
    CHECK(near_f(R_MenuBlur_StepRamp(0.0f, 0.75f, 0u, true), 0.75f, 1e-6f));
    CHECK(near_f(R_MenuBlur_StepRamp(0.75f, 0.0f, 0u, true), 0.0f, 1e-6f));

    /* Hitch / alt-tab dt > 1000ms does not jump */
    CHECK(near_f(R_MenuBlur_StepRamp(0.25f, 1.0f, 1500u, false), 0.25f, 1e-6f));
    CHECK(near_f(R_MenuBlur_StepRamp(0.25f, 1.0f, 0u, false), 0.25f, 1e-6f));

    /* NaN / out-of-range sanitization */
    CHECK(near_f(R_MenuBlur_StepRamp(NAN, 1.0f, 70u, false), 0.5f, 1e-5f));
    CHECK(near_f(R_MenuBlur_StepRamp(0.5f, NAN, 70u, false), 0.0f, 1e-5f));

    return 0;
}

int main(void)
{
    if (test_rejected_inputs() != 0) return 1;
    if (test_pyramid_extents_and_sigma_quadrature() != 0) return 1;
    if (test_strength_scaling_and_tap_spacing() != 0) return 1;
    if (test_wall_clock_ramp() != 0) return 1;
    printf("menu_blur_tests: OK\n");
    return 0;
}
