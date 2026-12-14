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
