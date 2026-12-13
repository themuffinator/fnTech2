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

#ifndef RENDERER_RETRO_PARAMS_H
#define RENDERER_RETRO_PARAMS_H

#include "shared/shared.h"
#include <math.h>

/*
 * 3dfx Voodoo2 (SST-2, 1998) presentation model shared across OpenGL and
 * Vulkan final post-process stages:
 *   - 16-bit RGB565 quantization with hardware-style ordered dithering:
 *       0 = off (nearest RGB565)
 *       1 = 4x4 SST-2 Bayer matrix (default)
 *       2 = 2x2 coarse matrix
 *   - 22-bit 4x1 horizontal video DAC post-filter reconstruction
 *     (symmetric 5-tap [1/8, 1/4, 1/4, 1/4, 1/8] preserving phase and
 *      giving each of the 4 Bayer columns exact 1/4 weight)
 *   - 3dfx RAMDAC hardware gamma lift (default 1.3, matching SSTV2_GAMMA)
 *   - Aspect-preserving virtual pixel grid (default 600p for 800x600 Voodoo2;
 *     0 = native, 480 = 640x480 classic, 600 = 800x600 Voodoo2,
 *     768 = 1024x768 SLI)
 */

#define R_VOODOO_DITHER_OFF          0
#define R_VOODOO_DITHER_4X4          1
#define R_VOODOO_DITHER_2X2          2
#define R_VOODOO_DEFAULT_DITHER      R_VOODOO_DITHER_4X4

#define R_VOODOO_DEFAULT_FILTER      1.0f
#define R_VOODOO_MIN_FILTER          0.0f
#define R_VOODOO_MAX_FILTER          1.0f

#define R_VOODOO_DEFAULT_GAMMA       1.3f
#define R_VOODOO_MIN_GAMMA           1.0f
#define R_VOODOO_MAX_GAMMA           2.0f

#define R_VOODOO_DEFAULT_RES_HEIGHT  600
#define R_VOODOO_MIN_RES_HEIGHT      240
#define R_VOODOO_MAX_RES_HEIGHT      2160

typedef struct {
    float enabled;
    float dither_mode;
    float filter_strength;
    float gamma_inv;
    float virt_width;
    float virt_height;
    float inv_virt_width;
    float inv_virt_height;
    float gamma;
    int   res_height;
    bool  active;
} r_voodoo_params_t;

static inline float R_Voodoo_SanitizeFloat(float value, float fallback,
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

static inline int R_Voodoo_ClampDitherMode(int mode)
{
    if (mode < R_VOODOO_DITHER_OFF)
        return R_VOODOO_DITHER_OFF;
    if (mode > R_VOODOO_DITHER_2X2)
        return R_VOODOO_DITHER_2X2;
    return mode;
}

static inline float R_Voodoo_ClampFilter(float strength)
{
    return R_Voodoo_SanitizeFloat(strength, R_VOODOO_DEFAULT_FILTER,
                                  R_VOODOO_MIN_FILTER, R_VOODOO_MAX_FILTER);
}

static inline float R_Voodoo_ClampGamma(float gamma)
{
    return R_Voodoo_SanitizeFloat(gamma, R_VOODOO_DEFAULT_GAMMA,
                                  R_VOODOO_MIN_GAMMA, R_VOODOO_MAX_GAMMA);
}

static inline int R_Voodoo_ClampResHeight(int res_height)
{
    if (res_height <= 0)
        return 0;
    if (res_height < R_VOODOO_MIN_RES_HEIGHT)
        return R_VOODOO_MIN_RES_HEIGHT;
    if (res_height > R_VOODOO_MAX_RES_HEIGHT)
        return R_VOODOO_MAX_RES_HEIGHT;
    return res_height;
}

static inline void R_Voodoo_CalcVirtualDims(int res_height, int out_w, int out_h,
                                            float *virt_w, float *virt_h)
{
    const int safe_w = out_w > 0 ? out_w : 1;
    const int safe_h = out_h > 0 ? out_h : 1;
    const int clamped_h = R_Voodoo_ClampResHeight(res_height);
    int vw = safe_w;
    int vh = safe_h;

    if (clamped_h > 0 && clamped_h < safe_h) {
        vh = clamped_h;
        vw = (int)lroundf((float)vh * ((float)safe_w / (float)safe_h));
        if (vw < 1)
            vw = 1;
        if (vw > safe_w)
            vw = safe_w;
    }

    if (virt_w)
        *virt_w = (float)vw;
    if (virt_h)
        *virt_h = (float)vh;
}

static inline r_voodoo_params_t R_Voodoo_BuildParams(
    bool enabled, int dither_mode, float filter_strength, float gamma,
    int res_height, int out_w, int out_h)
{
    r_voodoo_params_t out;
    const int clamped_dither = R_Voodoo_ClampDitherMode(dither_mode);
    const float clamped_filter = R_Voodoo_ClampFilter(filter_strength);
    const float clamped_gamma = R_Voodoo_ClampGamma(gamma);
    const int clamped_res = R_Voodoo_ClampResHeight(res_height);
    float vw = 1.0f;
    float vh = 1.0f;

    R_Voodoo_CalcVirtualDims(enabled ? clamped_res : 0, out_w, out_h, &vw, &vh);

    out.active = enabled;
    out.enabled = enabled ? 1.0f : 0.0f;
    out.dither_mode = enabled ? (float)clamped_dither : 0.0f;
    out.filter_strength = enabled ? clamped_filter : 0.0f;
    out.gamma = clamped_gamma;
    out.gamma_inv = enabled ? (1.0f / clamped_gamma) : 1.0f;
    out.res_height = clamped_res;
    out.virt_width = vw;
    out.virt_height = vh;
    out.inv_virt_width = 1.0f / vw;
    out.inv_virt_height = 1.0f / vh;
    return out;
}

#endif /* RENDERER_RETRO_PARAMS_H */
