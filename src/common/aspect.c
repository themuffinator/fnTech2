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

#include <ctype.h>
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline double deg_to_half_rad(double deg)
{
    return deg * (M_PI / 360.0);
}

static inline double half_rad_to_deg(double rad)
{
    return rad * (360.0 / M_PI);
}

static inline double clamp_double(double v, double lo, double hi)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

float Aspect_CalcFov(float fov_from, float from_dim, float to_dim)
{
    if (!isfinite(fov_from))
        fov_from = 90.0f;

    double clamped = clamp_double((double)fov_from, ASPECT_FOV_MIN, ASPECT_FOV_MAX);

    if (!isfinite(from_dim) || !isfinite(to_dim) || from_dim <= 0.0f || to_dim <= 0.0f)
        return (float)clamped;

    double ratio = (double)to_dim / (double)from_dim;
    double tan_to = tan(deg_to_half_rad(clamped)) * ratio;
    double out_deg = half_rad_to_deg(atan(tan_to));

    return (float)clamp_double(out_deg, 0.01, ASPECT_FOV_MAX);
}

static float aspect_pixel_aspect = 1.0f;

void Aspect_SetPixelAspect(float par)
{
    if (!isfinite(par) || par <= 0.0f) {
        aspect_pixel_aspect = 1.0f;
        return;
    }
    aspect_pixel_aspect = (float)clamp_double((double)par, 0.5, 2.0);
}

float Aspect_GetPixelAspect(void)
{
    return aspect_pixel_aspect;
}

void Aspect_CalcFovPairPAR(float base_fov_x,
                           float ref_width, float ref_height,
                           float width, float height,
                           float pixel_aspect,
                           fov_scale_mode_t mode,
                           float *out_fov_x, float *out_fov_y)
{
    if (!isfinite(ref_width) || !isfinite(ref_height) || ref_width <= 0.0f || ref_height <= 0.0f) {
        ref_width = ASPECT_REF_WIDTH;
        ref_height = ASPECT_REF_HEIGHT;
    }

    if (!isfinite(width) || !isfinite(height) || width <= 0.0f || height <= 0.0f) {
        width = ref_width;
        height = ref_height;
    }

    if (!isfinite(base_fov_x))
        base_fov_x = 90.0f;

    double par = (!isfinite(pixel_aspect) || pixel_aspect <= 0.0f)
        ? 1.0 : clamp_double((double)pixel_aspect, 0.5, 2.0);

    double clamped_base = clamp_double((double)base_fov_x, ASPECT_FOV_MIN, ASPECT_FOV_MAX);
    double ref_aspect = (double)ref_width / (double)ref_height;
    /* Effective physical display aspect ratio = (width / height) / par for tall pixels
     * (e.g. DOS 320x200 with PAR=1.2 => pixel height = 1.2 * pixel width => display 4:3). */
    double aspect = ((double)width / (double)height) / par;

    double base_tan_x = tan(deg_to_half_rad(clamped_base));
    double base_tan_y = base_tan_x / ref_aspect;

    double tan_x, tan_y;

    switch (mode) {
    case FOV_SCALE_FIXED_HOR:
        tan_x = base_tan_x;
        tan_y = tan_x / aspect;
        break;
    case FOV_SCALE_FIXED_VER:
        tan_y = base_tan_y;
        tan_x = tan_y * aspect;
        break;
    case FOV_SCALE_AUTO:
    default:
        if (aspect >= ref_aspect) {
            tan_y = base_tan_y;
            tan_x = tan_y * aspect;
        } else {
            tan_x = base_tan_x;
            tan_y = tan_x / aspect;
        }
        break;
    }

    double max_tan = tan(deg_to_half_rad(ASPECT_FOV_MAX));
    if (tan_x > max_tan) {
        tan_x = max_tan;
        tan_y = tan_x / aspect;
    }
    if (tan_y > max_tan) {
        tan_y = max_tan;
        tan_x = tan_y * aspect;
    }

    const double min_tan = 1e-5;
    if (tan_x < min_tan) {
        tan_x = min_tan;
        tan_y = clamp_double(tan_x / aspect, min_tan, max_tan);
    }
    if (tan_y < min_tan) {
        tan_y = min_tan;
        tan_x = clamp_double(tan_y * aspect, min_tan, max_tan);
    }

    if (out_fov_x)
        *out_fov_x = (float)half_rad_to_deg(atan(tan_x));
    if (out_fov_y)
        *out_fov_y = (float)half_rad_to_deg(atan(tan_y));
}

void Aspect_CalcFovPair(float base_fov_x,
                        float ref_width, float ref_height,
                        float width, float height,
                        fov_scale_mode_t mode,
                        float *out_fov_x, float *out_fov_y)
{
    Aspect_CalcFovPairPAR(base_fov_x, ref_width, ref_height,
                          width, height, aspect_pixel_aspect,
                          mode, out_fov_x, out_fov_y);
}

void Aspect_CalcViewportFov(float base_fov_x,
                            float width, float height,
                            int adjust_mode,
                            float *out_fov_x, float *out_fov_y)
{
    fov_scale_mode_t mode;

    if (adjust_mode == FOV_SCALE_FIXED_HOR)
        mode = FOV_SCALE_FIXED_HOR;
    else if (adjust_mode == FOV_SCALE_FIXED_VER)
        mode = FOV_SCALE_FIXED_VER;
    else
        mode = FOV_SCALE_AUTO;

    Aspect_CalcFovPair(base_fov_x,
                       ASPECT_REF_WIDTH, ASPECT_REF_HEIGHT,
                       width, height,
                       mode,
                       out_fov_x, out_fov_y);
}

void Aspect_CalcGravityBoneFov(float base_fov_x, float width, float height,
                               float *out_fov_x, float *out_fov_y)
{
    // Retail card-width sweeps at 4:3, 16:10 and 16:9 show linear angle
    // scaling. Bound extreme ultrawide projections to the game's FOV limit.
    if (isfinite(base_fov_x) && base_fov_x > 0.0f && isfinite(width) && width > 0.0f &&
        isfinite(height) && height > 0.0f) {
        double ratio = ((double)width * ASPECT_REF_HEIGHT) /
                       ((double)height * Aspect_GetPixelAspect() * ASPECT_REF_WIDTH);
        if (ratio > 1.0)
            base_fov_x = (float)fmin((double)base_fov_x * ratio, 160.0);
    }
    Aspect_CalcViewportFov(base_fov_x, width, height, FOV_SCALE_FIXED_HOR, out_fov_x, out_fov_y);
}

int Aspect_CalcAutoScale(int width, int height, int dpi_scale)
{
    if (width < 1 || height < 1)
        return 1;

    int short_dim = width < height ? width : height;
    int scale = 1;

    if (short_dim >= 2160)
        scale = short_dim / 540;
    else if (short_dim >= 1440)
        scale = 3;
    else if (short_dim >= 720)
        scale = 2;

    if (dpi_scale > scale)
        scale = dpi_scale;

    int max_scale_x = width / ASPECT_UI_MIN_WIDTH;
    int max_scale_y = height / ASPECT_UI_MIN_HEIGHT;
    int max_scale = max_scale_x < max_scale_y ? max_scale_x : max_scale_y;
    if (max_scale < 1)
        max_scale = 1;

    if (scale > max_scale)
        scale = max_scale;

    if (scale < 1)
        scale = 1;
    else if (scale > 10)
        scale = 10;

    return scale;
}

float Aspect_ClampScale(int width, int height, int dpi_scale, float requested_scale)
{
    if (width < 1 || height < 1)
        return 1.0f;

    float max_scale_x = (float)width / (float)ASPECT_UI_MIN_WIDTH;
    float max_scale_y = (float)height / (float)ASPECT_UI_MIN_HEIGHT;
    float max_scale = max_scale_x < max_scale_y ? max_scale_x : max_scale_y;
    if (max_scale < 1.0f)
        max_scale = 1.0f;
    else if (max_scale > 10.0f)
        max_scale = 10.0f;

    if (isfinite(requested_scale) && requested_scale > 0.0f) {
        float scale = requested_scale;
        if (scale < 1.0f)
            scale = 1.0f;
        else if (scale > 10.0f)
            scale = 10.0f;
        if (scale > max_scale)
            scale = max_scale;
        return 1.0f / scale;
    }

    return 1.0f / (float)Aspect_CalcAutoScale(width, height, dpi_scale);
}

aspect_crop_rect_t Aspect_CalcCrop43(int phys_w, int phys_h, bool enable_43)
{
    aspect_crop_rect_t out = { 0, 0, 0, 0, false };
    if (phys_w <= 0 || phys_h <= 0) {
        return out;
    }

    out.width = phys_w;
    out.height = phys_h;
    if (!enable_43) {
        return out;
    }

    const long long lhs = (long long)phys_w * 3LL;
    const long long rhs = (long long)phys_h * 4LL;
    if (lhs > rhs) {
        /* Widescreen -> centered 4:3 pillarbox */
        int w = (int)((rhs + 1LL) / 3LL);
        if (w < 1) {
            w = 1;
        }
        if (w > phys_w) {
            w = phys_w;
        }
        out.width = w;
        out.height = phys_h;
        out.x = (phys_w - w) / 2;
        out.y = 0;
        out.active = (w < phys_w);
    } else if (lhs < rhs) {
        /* Portrait / tall -> centered 4:3 letterbox */
        int h = (int)((lhs + 2LL) / 4LL);
        if (h < 1) {
            h = 1;
        }
        if (h > phys_h) {
            h = phys_h;
        }
        out.width = phys_w;
        out.height = h;
        out.x = 0;
        out.y = (phys_h - h) / 2;
        out.active = (h < phys_h);
    }

    return out;
}

static bool aspect_strieq(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

aspect_crop_rect_t Aspect_CalcHudViewportRect(int width, int height, const char *mode)
{
    aspect_crop_rect_t out = { 0, 0, 0, 0, false };
    if (width <= 0 || height <= 0)
        return out;

    out.width = width;
    out.height = height;

    if (!mode || !*mode || aspect_strieq(mode, "full") || aspect_strieq(mode, "0") ||
        aspect_strieq(mode, "off")) {
        return out;
    }

    double target_aspect = 0.0;
    bool auto_mode = aspect_strieq(mode, "auto");
    if (auto_mode) {
        double cur_aspect = (double)width / (double)height;
        /* In auto mode, leave displays up to 16:9 full-width; constrain 21:9/32:9/surround to centered 16:9 */
        if (cur_aspect <= (16.0 / 9.0) + 0.02)
            return out;
        target_aspect = 16.0 / 9.0;
    } else if (aspect_strieq(mode, "4:3") || aspect_strieq(mode, "4x3")) {
        target_aspect = 4.0 / 3.0;
    } else if (aspect_strieq(mode, "16:9") || aspect_strieq(mode, "16x9")) {
        target_aspect = 16.0 / 9.0;
    } else if (aspect_strieq(mode, "21:9") || aspect_strieq(mode, "21x9")) {
        target_aspect = 21.0 / 9.0;
    } else {
        return out;
    }

    int target_w = (int)llround((double)height * target_aspect);
    if (width >= ASPECT_UI_MIN_WIDTH && target_w < ASPECT_UI_MIN_WIDTH)
        target_w = ASPECT_UI_MIN_WIDTH;
    if (target_w >= width || target_w <= 0)
        return out;

    out.x = (width - target_w) / 2;
    out.y = 0;
    out.width = target_w;
    out.height = height;
    out.active = true;
    return out;
}

void Aspect_CalcHudDigitLayout(int digit_count, int slot_width, int digit_width,
                               bool squeeze, int *out_draw_count,
                               int *out_draw_w, int *out_step_x, int *out_offset_x)
{
    if (slot_width < 1)
        slot_width = 1;
    if (digit_width < 1)
        digit_width = 16;
    if (digit_count < 0)
        digit_count = 0;

    int draw_count = digit_count;
    int draw_w = digit_width;
    int step_x = digit_width;
    int offset_x = 0;

    if (squeeze && digit_count > slot_width && digit_count > 0) {
        int slot_px = slot_width * digit_width;
        draw_w = slot_px / digit_count;
        if (draw_w < 6)
            draw_w = 6;
        step_x = draw_w;
        int total_w = step_x * digit_count;
        offset_x = (slot_px > total_w) ? (slot_px - total_w) : 0;
    } else {
        if (draw_count > slot_width)
            draw_count = slot_width;
        offset_x = digit_width * (slot_width - draw_count);
    }

    if (out_draw_count) *out_draw_count = draw_count;
    if (out_draw_w)     *out_draw_w     = draw_w;
    if (out_step_x)     *out_step_x     = step_x;
    if (out_offset_x)   *out_offset_x   = offset_x;
}

bool Aspect_CalcHdHudIconSize(int raw_w, int raw_h, int logical_target,
                              int *out_w, int *out_h)
{
    if (raw_w <= 0 || raw_h <= 0 || logical_target <= 0)
        return false;

    /* Auto-scale square/near-square HD HUD icons (>= 64px, <= 512px) down to
     * their classic logical box (e.g. 128x128 -> 24x24) preserving aspect ratio. */
    int max_dim = raw_w > raw_h ? raw_w : raw_h;
    int min_dim = raw_w < raw_h ? raw_w : raw_h;
    if (max_dim < 64 || max_dim > 512 || min_dim * 2 < max_dim)
        return false;

    double scale = (double)logical_target / (double)max_dim;
    int w = (int)llround((double)raw_w * scale);
    int h = (int)llround((double)raw_h * scale);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return true;
}

bool Aspect_ColorCodePalette(char digit, uint8_t out_rgb[3])
{
    static const uint8_t kPalette[10][3] = {
        {  36,  42,  52 }, /* ^0 dark charcoal (readable on dark HUD) */
        { 239,  68,  68 }, /* ^1 red */
        {  74, 222, 128 }, /* ^2 green */
        { 250, 204,  21 }, /* ^3 yellow */
        {  96, 165, 250 }, /* ^4 blue */
        {  56, 189, 248 }, /* ^5 cyan */
        { 232, 121, 249 }, /* ^6 magenta */
        { 255, 255, 255 }, /* ^7 white */
        { 251, 146,  60 }, /* ^8 orange */
        { 148, 163, 184 }, /* ^9 gray */
    };
    if (digit < '0' || digit > '9')
        return false;
    if (out_rgb) {
        int idx = digit - '0';
        out_rgb[0] = kPalette[idx][0];
        out_rgb[1] = kPalette[idx][1];
        out_rgb[2] = kPalette[idx][2];
    }
    return true;
}

size_t Aspect_VisibleStringLengthEx(const char *s, size_t maxlen, bool pb2_codes)
{
    if (!s || maxlen == 0)
        return 0;

    size_t visible = 0;
    size_t i = 0;
    while (i < maxlen && s[i] != '\0') {
        if (pb2_codes) {
            unsigned char uc = (unsigned char)s[i];
            if (uc == 136u) {
                i++;
                if (i < maxlen && s[i] != '\0')
                    i++;
                continue;
            }
            if (uc == 133u || uc == 134u || uc == 135u) {
                i++;
                continue;
            }
        }
        if (s[i] == '^' && (i + 1) < maxlen && s[i + 1] != '\0') {
            char next = s[i + 1];
            if ((next >= '0' && next <= '9') || next == '^') {
                if (next == '^')
                    visible++;
                i += 2;
                continue;
            }
        }
        visible++;
        i++;
    }
    return visible;
}

size_t Aspect_VisibleStringLength(const char *s, size_t maxlen)
{
    return Aspect_VisibleStringLengthEx(s, maxlen, false);
}
