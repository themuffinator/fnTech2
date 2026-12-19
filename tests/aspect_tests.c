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

    // Standalone Gravity Bone scales the angle. TFoL continues to use AUTO.
    Aspect_CalcGravityBoneFov(80, 1280, 1024, &pfx, &pfy);
    CHECK_NEAR(pfx, 80.0, 0.01);
    Aspect_CalcGravityBoneFov(80, 960, 720, &pfx, &pfy);
    CHECK_NEAR(pfx, 80.0, 0.01);
    Aspect_CalcGravityBoneFov(80, 1152, 720, &pfx, &pfy);
    CHECK_NEAR(pfx, 96.0, 0.01);
    Aspect_CalcGravityBoneFov(80, 1280, 720, &pfx, &pfy);
    CHECK_NEAR(pfx, 106.66667, 0.01);
    CHECK_NEAR(pfy, Aspect_CalcFov(pfx, 1280, 720), 0.01);
    Aspect_CalcGravityBoneFov(110, 1280, 720, &pfx, &pfy);
    CHECK_NEAR(pfx, 146.66667, 0.01);
    Aspect_CalcGravityBoneFov(80, 3840, 1080, &pfx, &pfy);
    CHECK_NEAR(pfx, 160.0, 0.01);
    Aspect_CalcGravityBoneFov(NAN, 0, 0, &pfx, &pfy);
    CHECK(isfinite(pfx) && isfinite(pfy));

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

static int test_crop_43_geometry(void)
{
    // Disabled crop is an exact identity no-op for any valid resolution
    aspect_crop_rect_t off = Aspect_CalcCrop43(1920, 1080, false);
    CHECK(!off.active);
    CHECK(off.x == 0 && off.y == 0);
    CHECK(off.width == 1920 && off.height == 1080);

    // 16:9 widescreen -> exact centered pillarbox
    aspect_crop_rect_t hd1080 = Aspect_CalcCrop43(1920, 1080, true);
    CHECK(hd1080.active);
    CHECK(hd1080.x == 240 && hd1080.y == 0);
    CHECK(hd1080.width == 1440 && hd1080.height == 1080);

    aspect_crop_rect_t hd720 = Aspect_CalcCrop43(1280, 720, true);
    CHECK(hd720.active);
    CHECK(hd720.x == 160 && hd720.y == 0);
    CHECK(hd720.width == 960 && hd720.height == 720);

    aspect_crop_rect_t qhd540 = Aspect_CalcCrop43(960, 540, true);
    CHECK(qhd540.active);
    CHECK(qhd540.x == 120 && qhd540.y == 0);
    CHECK(qhd540.width == 720 && qhd540.height == 540);

    // 16:10 widescreen (Steam Deck 1280x800) -> pillarbox
    aspect_crop_rect_t deck = Aspect_CalcCrop43(1280, 800, true);
    CHECK(deck.active);
    CHECK(deck.y == 0 && deck.height == 800);
    CHECK(deck.width == 1067);
    CHECK(deck.x == 106);

    // 21:9 & 32:9 ultrawide -> pillarbox
    aspect_crop_rect_t uw21 = Aspect_CalcCrop43(2560, 1080, true);
    CHECK(uw21.active);
    CHECK(uw21.x == 560 && uw21.y == 0);
    CHECK(uw21.width == 1440 && uw21.height == 1080);

    aspect_crop_rect_t uw32 = Aspect_CalcCrop43(3840, 1080, true);
    CHECK(uw32.active);
    CHECK(uw32.x == 1200 && uw32.y == 0);
    CHECK(uw32.width == 1440 && uw32.height == 1080);

    // Exact 4:3 resolutions -> no crop bars needed (active == false)
    static const struct { int w; int h; } exact_43[] = {
        { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1600, 1200 },
    };
    for (size_t i = 0; i < sizeof(exact_43) / sizeof(exact_43[0]); i++) {
        aspect_crop_rect_t r = Aspect_CalcCrop43(exact_43[i].w, exact_43[i].h, true);
        CHECK(!r.active);
        CHECK(r.x == 0 && r.y == 0);
        CHECK(r.width == exact_43[i].w && r.height == exact_43[i].h);
    }

    // Narrower than 4:3 (5:4, 1:1, portrait) -> exact centered letterbox
    aspect_crop_rect_t sxga = Aspect_CalcCrop43(1280, 1024, true);
    CHECK(sxga.active);
    CHECK(sxga.x == 0 && sxga.y == 32);
    CHECK(sxga.width == 1280 && sxga.height == 960);

    aspect_crop_rect_t sq = Aspect_CalcCrop43(1080, 1080, true);
    CHECK(sq.active);
    CHECK(sq.x == 0 && sq.y == 135);
    CHECK(sq.width == 1080 && sq.height == 810);

    aspect_crop_rect_t port = Aspect_CalcCrop43(600, 900, true);
    CHECK(port.active);
    CHECK(port.x == 0 && port.y == 225);
    CHECK(port.width == 600 && port.height == 450);

    // Odd / non-divisible dimensions stay strictly inside physical bounds
    aspect_crop_rect_t laptop = Aspect_CalcCrop43(1366, 768, true);
    CHECK(laptop.active);
    CHECK(laptop.x >= 0 && laptop.y == 0);
    CHECK(laptop.width == 1024 && laptop.height == 768);
    CHECK(laptop.x + laptop.width <= 1366);

    // Degenerate / non-positive dimensions stay safe
    aspect_crop_rect_t zero = Aspect_CalcCrop43(0, 0, true);
    CHECK(!zero.active && zero.x == 0 && zero.y == 0);
    CHECK(zero.width == 0 && zero.height == 0);

    aspect_crop_rect_t neg = Aspect_CalcCrop43(-1920, 1080, true);
    CHECK(!neg.active && neg.x == 0 && neg.y == 0);
    CHECK(neg.width == 0 && neg.height == 0);

    return 0;
}

static int test_pixel_aspect_ratio_crt(void)
{
    /* #94: DOS 320x200 / 640x400 with r_pixel_aspect = 1.2 yields exact 4:3 FOV */
    float fx_43 = 0.0f, fy_43 = 0.0f;
    Aspect_CalcFovPairPAR(90.0f, 4.0f, 3.0f, 640.0f, 480.0f, 1.0f, FOV_SCALE_AUTO, &fx_43, &fy_43);

    float fx_dos = 0.0f, fy_dos = 0.0f;
    Aspect_CalcFovPairPAR(90.0f, 4.0f, 3.0f, 320.0f, 200.0f, 1.2f, FOV_SCALE_AUTO, &fx_dos, &fy_dos);
    CHECK_NEAR(fx_dos, fx_43, 0.01);
    CHECK_NEAR(fy_dos, fy_43, 0.01);

    /* Global setter clamps invalid values safely and restores to 1.0 */
    Aspect_SetPixelAspect(1.2f);
    CHECK_NEAR(Aspect_GetPixelAspect(), 1.2, 1e-5);
    float fx_glob = 0.0f, fy_glob = 0.0f;
    Aspect_CalcViewportFov(90.0f, 640.0f, 400.0f, FOV_SCALE_AUTO, &fx_glob, &fy_glob);
    CHECK_NEAR(fx_glob, fx_43, 0.01);
    CHECK_NEAR(fy_glob, fy_43, 0.01);

    Aspect_SetPixelAspect(-3.0f);
    CHECK_NEAR(Aspect_GetPixelAspect(), 1.0, 1e-5);
    Aspect_SetPixelAspect(99.0f);
    CHECK_NEAR(Aspect_GetPixelAspect(), 2.0, 1e-5);
    Aspect_SetPixelAspect(1.0f);
    CHECK_NEAR(Aspect_GetPixelAspect(), 1.0, 1e-5);

    return 0;
}

static int test_uxln08_hud_aspect_digits_icons_and_colors(void)
{
    /* Ultrawide HUD anchoring (`scr_hud_aspect`) */
    aspect_crop_rect_t r169 = Aspect_CalcHudViewportRect(1920, 1080, "auto");
    CHECK(!r169.active && r169.x == 0 && r169.width == 1920 && r169.height == 1080);

    aspect_crop_rect_t r219_auto = Aspect_CalcHudViewportRect(3440, 1440, "auto");
    CHECK(r219_auto.active && r219_auto.width == 2560 && r219_auto.x == 440 && r219_auto.height == 1440);

    aspect_crop_rect_t r329_auto = Aspect_CalcHudViewportRect(5120, 1440, "auto");
    CHECK(r329_auto.active && r329_auto.width == 2560 && r329_auto.x == 1280);

    aspect_crop_rect_t r329_219 = Aspect_CalcHudViewportRect(5120, 1440, "21:9");
    CHECK(r329_219.active && r329_219.width == 3360 && r329_219.x == 880);

    aspect_crop_rect_t r169_43 = Aspect_CalcHudViewportRect(1920, 1080, "4:3");
    CHECK(r169_43.active && r169_43.width == 1440 && r169_43.x == 240);

    aspect_crop_rect_t r329_full = Aspect_CalcHudViewportRect(5120, 1440, "full");
    CHECK(!r329_full.active && r329_full.x == 0 && r329_full.width == 5120);

    /* 4-digit HUD auto-squeeze (`cl_hud_squeezedigits`) */
    int cnt = 0, dw = 0, sx = 0, ox = 0;
    Aspect_CalcHudDigitLayout(3, 3, 16, true, &cnt, &dw, &sx, &ox);
    CHECK(cnt == 3 && dw == 16 && sx == 16 && ox == 0);

    Aspect_CalcHudDigitLayout(4, 3, 16, true, &cnt, &dw, &sx, &ox);
    CHECK(cnt == 4 && dw == 12 && sx == 12 && (cnt * sx + ox) <= 48);

    Aspect_CalcHudDigitLayout(5, 3, 16, true, &cnt, &dw, &sx, &ox);
    CHECK(cnt == 5 && dw == 9 && sx == 9 && (cnt * sx + ox) <= 48);

    Aspect_CalcHudDigitLayout(4, 3, 16, false, &cnt, &dw, &sx, &ox);
    CHECK(cnt == 3 && dw == 16 && sx == 16 && ox == 0);

    /* HD HUD icon logical auto-scaling (128x128 -> 24x24, classic untouched) */
    int iw = 0, ih = 0;
    CHECK(Aspect_CalcHdHudIconSize(128, 128, 24, &iw, &ih) && iw == 24 && ih == 24);
    CHECK(Aspect_CalcHdHudIconSize(256, 256, 24, &iw, &ih) && iw == 24 && ih == 24);
    CHECK(Aspect_CalcHdHudIconSize(128, 96, 24, &iw, &ih) && iw == 24 && ih == 18);
    CHECK(!Aspect_CalcHdHudIconSize(24, 24, 24, &iw, &ih));
    CHECK(!Aspect_CalcHdHudIconSize(32, 32, 24, &iw, &ih));
    CHECK(!Aspect_CalcHdHudIconSize(320, 64, 24, &iw, &ih)); /* non-icon wide banner */

    /* ^0-^9 colored text & visible length */
    uint8_t rgb[3] = { 0, 0, 0 };
    for (char c = '0'; c <= '9'; ++c) {
        CHECK(Aspect_ColorCodePalette(c, rgb));
    }
    CHECK(!Aspect_ColorCodePalette('a', rgb));
    CHECK(Aspect_VisibleStringLength("^1Red ^2Green ^3Yellow", 64) == 16);
    CHECK(Aspect_VisibleStringLength("100^^ ^7OK", 64) == 7);
    CHECK(Aspect_VisibleStringLength("plain", 64) == 5);

    /* Paintball 2 inline formatting codes (136+code, 133 end, 134/135 style) */
    const char pb2_colored[] = "\x88" "RRed\x85" "Normal";
    CHECK(Aspect_VisibleStringLengthEx(pb2_colored, 64, true) == 9);
    CHECK(Aspect_VisibleStringLengthEx(pb2_colored, 64, false) == 12);
    const char pb2_styled[] = "\x86" "U\x87" "I\x85" "X";
    CHECK(Aspect_VisibleStringLengthEx(pb2_styled, 64, true) == 3);
    const char pb2_trunc[] = "Hi\x88";
    CHECK(Aspect_VisibleStringLengthEx(pb2_trunc, 64, true) == 2);
    CHECK(Aspect_VisibleStringLengthEx(pb2_colored, 2, true) == 0);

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
    if (test_crop_43_geometry())
        return 1;
    if (test_pixel_aspect_ratio_crt())
        return 1;
    if (test_uxln08_hud_aspect_digits_icons_and_colors())
        return 1;

    printf("aspect_tests: all tests passed\n");
    return 0;
}
