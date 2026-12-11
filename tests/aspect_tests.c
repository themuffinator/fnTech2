/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "common/aspect.h"

#include <math.h>
#include <stdio.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                       \
    do {                                                                        \
        double _a = (double)(actual);                                           \
        double _e = (double)(expected);                                         \
        if (!isfinite(_a) || fabs(_a - _e) > (tol)) {                           \
            fprintf(stderr, "FAIL %s:%d: %s = %.6f, expected %.6f (tol %.6f)\n",\
                    __FILE__, __LINE__, #actual, _a, _e, (double)(tol));        \
            return 1;                                                           \
        }                                                                       \
    } while (0)

static double half_tan(float deg)
{
    return tan((double)deg * (M_PI / 360.0));
}

static int test_fov_reference_values(void)
{
    float fx = 0.0f, fy = 0.0f;
    float ref_y_90 = Aspect_CalcFov(90.0f, 4.0f, 3.0f);
    CHECK_NEAR(ref_y_90, 73.739795, 0.01);

    // 4:3 exact identity in all three modes
    for (int mode = 0; mode <= 2; mode++) {
        Aspect_CalcViewportFov(90.0f, 640.0f, 480.0f, mode, &fx, &fy);
        CHECK_NEAR(fx, 90.0, 0.01);
        CHECK_NEAR(fy, ref_y_90, 0.01);
    }

    // Wide screens in AUTO mode (Hor+): preserve 4:3 vertical FOV, expand horizontal FOV
    Aspect_CalcViewportFov(90.0f, 1920.0f, 1080.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 106.260205, 0.02);
    CHECK_NEAR(fy, ref_y_90, 0.01);

    Aspect_CalcViewportFov(90.0f, 2560.0f, 1080.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 121.2845, 0.05);
    CHECK_NEAR(fy, ref_y_90, 0.01);

    Aspect_CalcViewportFov(90.0f, 3840.0f, 1080.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 138.8879, 0.05);
    CHECK_NEAR(fy, ref_y_90, 0.01);

    // Tall / narrow / square screens in AUTO mode (Vert+): preserve horizontal FOV, expand vertical FOV
    Aspect_CalcViewportFov(90.0f, 1280.0f, 1024.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 90.0, 0.01);
    CHECK_NEAR(fy, 77.3196, 0.02);

    Aspect_CalcViewportFov(90.0f, 1080.0f, 1080.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 90.0, 0.01);
    CHECK_NEAR(fy, 90.0, 0.01);

    Aspect_CalcViewportFov(90.0f, 768.0f, 1024.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 90.0, 0.01);
    CHECK_NEAR(fy, 106.260205, 0.02);

    Aspect_CalcViewportFov(90.0f, 1080.0f, 1920.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 90.0, 0.01);
    CHECK_NEAR(fy, 121.2845, 0.05);

    Aspect_CalcViewportFov(90.0f, 1080.0f, 2560.0f, FOV_SCALE_AUTO, &fx, &fy);
    CHECK_NEAR(fx, 90.0, 0.01);
    CHECK_NEAR(fy, 134.2590, 0.05);

    // Explicit FIXED_HOR (0) reproduces retail Q2 Vert- on wide and Vert+ on tall
    Aspect_CalcViewportFov(90.0f, 1920.0f, 1080.0f, FOV_SCALE_FIXED_HOR, &fx, &fy);
    CHECK_NEAR(fx, 90.0, 0.01);
    CHECK_NEAR(fy, 58.7155, 0.02);

    Aspect_CalcViewportFov(90.0f, 1080.0f, 1920.0f, FOV_SCALE_FIXED_HOR, &fx, &fy);
    CHECK_NEAR(fx, 90.0, 0.01);
    CHECK_NEAR(fy, 121.2845, 0.05);

    // Explicit FIXED_VER (2) locks 4:3 vertical FOV unconditionally (Hor+ wide, Hor- tall)
    Aspect_CalcViewportFov(90.0f, 1920.0f, 1080.0f, FOV_SCALE_FIXED_VER, &fx, &fy);
    CHECK_NEAR(fx, 106.260205, 0.02);
    CHECK_NEAR(fy, ref_y_90, 0.01);

    Aspect_CalcViewportFov(90.0f, 1080.0f, 1920.0f, FOV_SCALE_FIXED_VER, &fx, &fy);
    CHECK_NEAR(fx, 45.7510, 0.05);
    CHECK_NEAR(fy, ref_y_90, 0.01);

    // Continuity across the 4:3 boundary in AUTO mode
    float fx_lo, fy_lo, fx_hi, fy_hi;
    Aspect_CalcViewportFov(90.0f, 1333.0f, 1000.0f, FOV_SCALE_AUTO, &fx_lo, &fy_lo);
    Aspect_CalcViewportFov(90.0f, 1334.0f, 1000.0f, FOV_SCALE_AUTO, &fx_hi, &fy_hi);
    CHECK(fabsf(fx_hi - fx_lo) < 0.1f);
    CHECK(fabsf(fy_hi - fy_lo) < 0.1f);

    return 0;
}

static int test_fov_aspect_invariants_and_clamping(void)
{
    static const struct {
        float w;
        float h;
    } viewports[] = {
        { 16384.0f, 240.0f },   // extreme wide ribbon (68.3:1)
        { 8192.0f, 240.0f },    // extreme wide ribbon (34.1:1)
        { 5760.0f, 1080.0f },   // triple 16:9 (48:9)
        { 3840.0f, 1080.0f },   // 32:9
        { 2560.0f, 1080.0f },   // 21:9
        { 1920.0f, 1080.0f },   // 16:9
        { 1920.0f, 1200.0f },   // 16:10
        { 640.0f, 480.0f },     // 4:3
        { 1280.0f, 1024.0f },   // 5:4
        { 1080.0f, 1080.0f },   // 1:1
        { 768.0f, 1024.0f },    // 3:4
        { 1080.0f, 1920.0f },   // 9:16
        { 1080.0f, 2560.0f },   // 9:21
        { 1080.0f, 3840.0f },   // 9:32
        { 320.0f, 8192.0f },    // extreme tall ribbon (1:25.6)
        { 320.0f, 16384.0f },   // extreme tall ribbon (1:51.2)
    };
    static const float fovs[] = { 1.0f, 20.0f, 60.0f, 90.0f, 110.0f, 130.0f, 160.0f };

    for (size_t i = 0; i < sizeof(viewports) / sizeof(viewports[0]); i++) {
        float w = viewports[i].w;
        float h = viewports[i].h;
        double expected_aspect = (double)w / (double)h;

        for (size_t j = 0; j < sizeof(fovs) / sizeof(fovs[0]); j++) {
            float base_fov = fovs[j];
            float ref_y = Aspect_CalcFov(base_fov, 4.0f, 3.0f);

            for (int mode = 0; mode <= 2; mode++) {
                float fx = 0.0f, fy = 0.0f;
                Aspect_CalcViewportFov(base_fov, w, h, mode, &fx, &fy);

                CHECK(isfinite(fx) && isfinite(fy));
                CHECK(fx > 0.0f && fx <= ASPECT_FOV_MAX + 0.001f);
                CHECK(fy > 0.0f && fy <= ASPECT_FOV_MAX + 0.001f);

                // Square-pixel invariant must hold even when extreme ribbons clamp one axis
                double actual_aspect = half_tan(fx) / half_tan(fy);
                double rel_err = fabs(actual_aspect - expected_aspect) / expected_aspect;
                CHECK(rel_err < 1e-3);

                // In AUTO mode, neither axis is cropped unless the other axis hit ASPECT_FOV_MAX
                if (mode == FOV_SCALE_AUTO && fx < ASPECT_FOV_MAX - 0.1f && fy < ASPECT_FOV_MAX - 0.1f) {
                    CHECK(fx >= base_fov - 0.02f);
                    CHECK(fy >= ref_y - 0.02f);
                }
            }
        }
    }

    // Player preview (1:1 reference, 90 deg, AUTO) never crops vertically on ultrawide
    float pfx = 0.0f, pfy = 0.0f;
    Aspect_CalcFovPair(90.0f, 1.0f, 1.0f, 1920.0f, 864.0f, FOV_SCALE_AUTO, &pfx, &pfy);
    CHECK_NEAR(pfy, 90.0, 0.01);
    CHECK(pfx > 125.0f);

    // Malformed inputs never crash or yield NaN/Inf
    float bad_x = 0.0f, bad_y = 0.0f;
    Aspect_CalcViewportFov(NAN, 0.0f, -10.0f, FOV_SCALE_AUTO, &bad_x, &bad_y);
    CHECK(isfinite(bad_x) && isfinite(bad_y) && bad_x > 0.0f && bad_y > 0.0f);

    Aspect_CalcViewportFov(500.0f, INFINITY, 100.0f, FOV_SCALE_AUTO, &bad_x, &bad_y);
    CHECK(isfinite(bad_x) && isfinite(bad_y) && bad_x <= ASPECT_FOV_MAX + 0.001f);

    return 0;
}

static int test_ui_auto_scale_and_clamp(void)
{
    // Exact 90-degree rotational symmetry for standard, ultrawide, 4K, and 8K displays
    static const struct {
        int w;
        int h;
        int expected_scale;
    } symmetric_modes[] = {
        { 1024, 768, 2 },
        { 1280, 720, 2 },
        { 1920, 1080, 2 },
        { 2560, 1080, 2 },
        { 3840, 1080, 2 },
        { 2560, 1440, 3 },
        { 3440, 1440, 3 },
        { 5120, 1440, 3 },
        { 3840, 2160, 4 },
        { 7680, 4320, 8 },
    };

    for (size_t i = 0; i < sizeof(symmetric_modes) / sizeof(symmetric_modes[0]); i++) {
        int w = symmetric_modes[i].w;
        int h = symmetric_modes[i].h;
        int expected = symmetric_modes[i].expected_scale;

        int landscape = Aspect_CalcAutoScale(w, h, 1);
        int portrait = Aspect_CalcAutoScale(h, w, 1);
        CHECK(landscape == expected);
        CHECK(portrait == expected);
    }

    // No discontinuity around 1:1 square aspect ratio
    CHECK(Aspect_CalcAutoScale(1080, 1080, 1) == 2);
    CHECK(Aspect_CalcAutoScale(1081, 1080, 1) == 2);
    CHECK(Aspect_CalcAutoScale(1080, 1081, 1) == 2);

    // Classic low-res stays 1x at 100% DPI
    CHECK(Aspect_CalcAutoScale(640, 480, 1) == 1);
    CHECK(Aspect_CalcAutoScale(800, 600, 1) == 1);
    CHECK(Aspect_CalcAutoScale(320, 240, 1) == 1);

    // High-DPI scales up when viewport fits >= 320x240, and caps cleanly when narrow/short
    CHECK(Aspect_CalcAutoScale(1920, 1080, 3) == 3);
    CHECK(Aspect_CalcAutoScale(1080, 1920, 3) == 3);
    CHECK(Aspect_CalcAutoScale(640, 480, 2) == 2);
    CHECK(Aspect_CalcAutoScale(320, 240, 2) == 1);
    CHECK(Aspect_CalcAutoScale(360, 640, 2) == 1);
    CHECK(Aspect_CalcAutoScale(640, 360, 2) == 1);
    CHECK(Aspect_CalcAutoScale(1920, 300, 2) == 1);
    CHECK(Aspect_CalcAutoScale(400, 1920, 2) == 1);

    // Exhaustive virtual-canvas floor guarantee across wide, tall, DPI, and manual scales
    static const struct {
        int w;
        int h;
    } ui_modes[] = {
        { 320, 240 },
        { 360, 640 },
        { 640, 360 },
        { 480, 854 },
        { 640, 480 },
        { 720, 1280 },
        { 1280, 720 },
        { 1080, 1080 },
        { 1080, 1920 },
        { 1920, 1080 },
        { 1080, 2560 },
        { 2560, 1080 },
        { 1080, 3840 },
        { 3840, 1080 },
        { 1440, 2560 },
        { 2560, 1440 },
        { 2160, 3840 },
        { 3840, 2160 },
        { 1920, 240 },
        { 320, 1920 },
    };
    static const float req_scales[] = { 0.0f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 8.0f, 10.0f };

    for (size_t i = 0; i < sizeof(ui_modes) / sizeof(ui_modes[0]); i++) {
        int w = ui_modes[i].w;
        int h = ui_modes[i].h;

        for (int dpi = 1; dpi <= 4; dpi++) {
            for (size_t r = 0; r < sizeof(req_scales) / sizeof(req_scales[0]); r++) {
                float inv = Aspect_ClampScale(w, h, dpi, req_scales[r]);
                CHECK(isfinite(inv) && inv >= 0.1f - 1e-5f && inv <= 1.0f + 1e-5f);
                float vw = w * inv;
                float vh = h * inv;
                CHECK(vw >= ASPECT_UI_MIN_WIDTH - 0.01f);
                CHECK(vh >= ASPECT_UI_MIN_HEIGHT - 0.01f);
            }
        }
    }

    // Invalid dimensions return safe 1.0f
    CHECK_NEAR(Aspect_ClampScale(0, 0, 2, 0.0f), 1.0, 1e-6);
    CHECK_NEAR(Aspect_ClampScale(-640, 480, 2, 4.0f), 1.0, 1e-6);

    return 0;
}

int main(void)
{
    if (test_fov_reference_values())
        return 1;
    if (test_fov_aspect_invariants_and_clamping())
        return 1;
    if (test_ui_auto_scale_and_clamp())
        return 1;

    printf("aspect_tests: all tests passed\n");
    return 0;
}
