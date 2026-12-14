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
#include <limits.h>
#include <math.h>
#include <stdint.h>

/*
 * Shared era-authentic retro hardware & software rendering parameters across
 * OpenGL and Vulkan:
 *   1. 3dfx Voodoo2 (SST-2, 1998): RGB565 + 4x4/2x2 Bayer dither + symmetric
 *      22-bit 4x1 horizontal video DAC post-filter + 3dfx RAMDAC gamma lift.
 *   2. 1997 Software (ref_soft): crisp nearest virtual pixel grid + exact
 *      256-color quantization against the active game's colormap.pcx /
 *      palette.lmp via a lazily-baked 32x32x32 (1024x32) LUT + ordered dither.
 *   3. PlayStation 1 (PSX / HammerHead, 1999): GTE clip-space vertex snapping
 *      + optional noperspective affine UV swim + crisp 240p grid + 15-bit
 *      RGB555 4x4 Bayer dithering.
 *   4. Nintendo 64 (N64 / Midway, 1999): genuine 3-point barycentric texture
 *      filtering + 15-bit RGB555 Magic Square dithering + Video Interface (VI)
 *      horizontal dedither / soft anti-alias reconstruction.
 */

/* --- 3dfx Voodoo2 --- */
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

/* --- 1997 Software (ref_soft) --- */
#define R_RETRO_SOFT_DEFAULT_PALETTE     1
#define R_RETRO_SOFT_DEFAULT_DITHER      R_VOODOO_DITHER_4X4
#define R_RETRO_SOFT_DEFAULT_RES_HEIGHT  480
#define R_RETRO_SOFT_MIN_RES_HEIGHT      180
#define R_RETRO_SOFT_MAX_RES_HEIGHT      2160

#define R_RETRO_PALETTE_LUT_SIZE         32
#define R_RETRO_PALETTE_LUT_WIDTH        (R_RETRO_PALETTE_LUT_SIZE * R_RETRO_PALETTE_LUT_SIZE)
#define R_RETRO_PALETTE_LUT_HEIGHT       R_RETRO_PALETTE_LUT_SIZE
#define R_RETRO_PALETTE_LUT_BYTES        (R_RETRO_PALETTE_LUT_WIDTH * R_RETRO_PALETTE_LUT_HEIGHT * 4)

/* --- PlayStation 1 (PSX) --- */
#define R_PSX_DEFAULT_SNAP           1
#define R_PSX_DEFAULT_AFFINE         0.75f
#define R_PSX_MIN_AFFINE             0.0f
#define R_PSX_MAX_AFFINE             1.0f
#define R_PSX_DEFAULT_DITHER         1
#define R_PSX_DEFAULT_RES_HEIGHT     240
#define R_PSX_MIN_RES_HEIGHT         180
#define R_PSX_MAX_RES_HEIGHT         2160

/* --- Nintendo 64 (N64) --- */
#define R_N64_DEFAULT_3POINT         1
#define R_N64_DEFAULT_VI_BLUR        0.85f
#define R_N64_MIN_VI_BLUR            0.0f
#define R_N64_MAX_VI_BLUR            1.0f
#define R_N64_DEFAULT_DITHER         1
#define R_N64_DEFAULT_RES_HEIGHT     240
#define R_N64_MIN_RES_HEIGHT         180
#define R_N64_MAX_RES_HEIGHT         2160

typedef enum {
    R_RETRO_POST_NONE     = 0,
    R_RETRO_POST_VOODOO2  = 1,
    R_RETRO_POST_SOFTWARE = 2,
    R_RETRO_POST_PSX      = 3,
    R_RETRO_POST_N64      = 4,
} r_retro_post_mode_t;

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

typedef struct {
    float snap_x;
    float snap_y;
    float affine_strength;
    float n64_3point;
    /* Packed texture-stage control for Vulkan's ShadowPages.glowmap_tuning.w:
     *   0.0         = disabled
     *   (0.0, 1.0]  = PSX affine blend strength
     *   >= 1.5      = N64 3-point barycentric (+ optional affine in val - 2.0) */
    float packed_tex_mode;
    bool  active;
} r_retro_3d_params_t;

typedef struct {
    r_retro_post_mode_t mode;
    /* x = mode (0..4), y = dither mode, z = filter/palette flag, w = 1/gamma */
    float controls[4];
    /* x = virt width, y = virt height, z = inv virt width, w = inv virt height */
    float grid[4];
    bool  active;
    bool  uses_palette_lut;
} r_retro_post_params_t;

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

static inline int R_Retro_ClampResHeightRange(int res_height, int min_h, int max_h)
{
    if (res_height <= 0)
        return 0;
    if (res_height < min_h)
        return min_h;
    if (res_height > max_h)
        return max_h;
    return res_height;
}

static inline int R_Voodoo_ClampResHeight(int res_height)
{
    return R_Retro_ClampResHeightRange(res_height, R_VOODOO_MIN_RES_HEIGHT,
                                       R_VOODOO_MAX_RES_HEIGHT);
}

static inline float R_Psx_ClampAffine(float affine)
{
    return R_Voodoo_SanitizeFloat(affine, R_PSX_DEFAULT_AFFINE,
                                  R_PSX_MIN_AFFINE, R_PSX_MAX_AFFINE);
}

static inline float R_N64_ClampViBlur(float blur)
{
    return R_Voodoo_SanitizeFloat(blur, R_N64_DEFAULT_VI_BLUR,
                                  R_N64_MIN_VI_BLUR, R_N64_MAX_VI_BLUR);
}

static inline void R_Retro_CalcVirtualDimsRange(int res_height, int min_h,
                                                int max_h, int out_w, int out_h,
                                                float *virt_w, float *virt_h)
{
    const int safe_w = out_w > 0 ? out_w : 1;
    const int safe_h = out_h > 0 ? out_h : 1;
    const int clamped_h = R_Retro_ClampResHeightRange(res_height, min_h, max_h);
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

static inline void R_Voodoo_CalcVirtualDims(int res_height, int out_w, int out_h,
                                            float *virt_w, float *virt_h)
{
    R_Retro_CalcVirtualDimsRange(res_height, R_VOODOO_MIN_RES_HEIGHT,
                                 R_VOODOO_MAX_RES_HEIGHT, out_w, out_h,
                                 virt_w, virt_h);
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

static inline r_retro_3d_params_t R_Retro_Build3DParams(
    bool allow_3d,
    bool psx_enabled, bool psx_snap, float psx_affine, int psx_res_height,
    bool n64_enabled, bool n64_3point,
    int out_w, int out_h)
{
    r_retro_3d_params_t out;
    out.snap_x = 0.0f;
    out.snap_y = 0.0f;
    out.affine_strength = 0.0f;
    out.n64_3point = 0.0f;
    out.packed_tex_mode = 0.0f;
    out.active = false;

    if (!allow_3d)
        return out;

    if (psx_enabled) {
        if (psx_snap) {
            /* Default to 240p GTE snap grid even when post-res is native (0). */
            const int snap_h = psx_res_height > 0 ? psx_res_height
                                                  : R_PSX_DEFAULT_RES_HEIGHT;
            R_Retro_CalcVirtualDimsRange(snap_h, R_PSX_MIN_RES_HEIGHT,
                                         R_PSX_MAX_RES_HEIGHT, out_w, out_h,
                                         &out.snap_x, &out.snap_y);
        }
        out.affine_strength = R_Psx_ClampAffine(psx_affine);
    }

    if (n64_enabled && n64_3point) {
        out.n64_3point = 1.0f;
    }

    out.packed_tex_mode =
        (out.n64_3point > 0.5f ? 2.0f : 0.0f) + out.affine_strength;
    out.active = (out.snap_x > 0.5f) || (out.affine_strength > 0.001f) ||
                 (out.n64_3point > 0.5f);
    return out;
}

static inline r_retro_post_params_t R_Retro_BuildPostParams(
    bool allow_world_postfx,
    bool soft_enabled, bool soft_palette, int soft_dither, int soft_res_height,
    bool psx_enabled, int psx_dither, int psx_res_height,
    bool n64_enabled, float n64_vi_blur, int n64_dither, int n64_res_height,
    bool voodoo_enabled, int voodoo_dither, float voodoo_filter,
    float voodoo_gamma, int voodoo_res_height,
    int out_w, int out_h)
{
    r_retro_post_params_t out;
    const float safe_w = (float)(out_w > 0 ? out_w : 1);
    const float safe_h = (float)(out_h > 0 ? out_h : 1);

    out.mode = R_RETRO_POST_NONE;
    out.controls[0] = 0.0f;
    out.controls[1] = 0.0f;
    out.controls[2] = 0.0f;
    out.controls[3] = 1.0f;
    out.grid[0] = safe_w;
    out.grid[1] = safe_h;
    out.grid[2] = 1.0f / safe_w;
    out.grid[3] = 1.0f / safe_h;
    out.active = false;
    out.uses_palette_lut = false;

    if (!allow_world_postfx)
        return out;

    if (soft_enabled) {
        float vw = safe_w, vh = safe_h;
        R_Retro_CalcVirtualDimsRange(soft_res_height,
                                     R_RETRO_SOFT_MIN_RES_HEIGHT,
                                     R_RETRO_SOFT_MAX_RES_HEIGHT,
                                     out_w, out_h, &vw, &vh);
        out.mode = R_RETRO_POST_SOFTWARE;
        out.controls[0] = (float)R_RETRO_POST_SOFTWARE;
        out.controls[1] = (float)R_Voodoo_ClampDitherMode(soft_dither);
        out.controls[2] = soft_palette ? 1.0f : 0.0f;
        out.controls[3] = 1.0f;
        out.grid[0] = vw;
        out.grid[1] = vh;
        out.grid[2] = 1.0f / vw;
        out.grid[3] = 1.0f / vh;
        out.active = true;
        out.uses_palette_lut = soft_palette;
        return out;
    }

    if (psx_enabled) {
        float vw = safe_w, vh = safe_h;
        R_Retro_CalcVirtualDimsRange(psx_res_height, R_PSX_MIN_RES_HEIGHT,
                                     R_PSX_MAX_RES_HEIGHT, out_w, out_h,
                                     &vw, &vh);
        out.mode = R_RETRO_POST_PSX;
        out.controls[0] = (float)R_RETRO_POST_PSX;
        out.controls[1] = psx_dither ? 1.0f : 0.0f;
        out.controls[2] = 0.0f;
        out.controls[3] = 1.0f;
        out.grid[0] = vw;
        out.grid[1] = vh;
        out.grid[2] = 1.0f / vw;
        out.grid[3] = 1.0f / vh;
        out.active = true;
        return out;
    }

    if (n64_enabled) {
        float vw = safe_w, vh = safe_h;
        R_Retro_CalcVirtualDimsRange(n64_res_height, R_N64_MIN_RES_HEIGHT,
                                     R_N64_MAX_RES_HEIGHT, out_w, out_h,
                                     &vw, &vh);
        out.mode = R_RETRO_POST_N64;
        out.controls[0] = (float)R_RETRO_POST_N64;
        out.controls[1] = n64_dither ? 1.0f : 0.0f;
        out.controls[2] = R_N64_ClampViBlur(n64_vi_blur);
        out.controls[3] = 1.0f;
        out.grid[0] = vw;
        out.grid[1] = vh;
        out.grid[2] = 1.0f / vw;
        out.grid[3] = 1.0f / vh;
        out.active = true;
        return out;
    }

    if (voodoo_enabled) {
        const r_voodoo_params_t v = R_Voodoo_BuildParams(
            true, voodoo_dither, voodoo_filter, voodoo_gamma,
            voodoo_res_height, out_w, out_h);
        out.mode = R_RETRO_POST_VOODOO2;
        out.controls[0] = (float)R_RETRO_POST_VOODOO2;
        out.controls[1] = v.dither_mode;
        out.controls[2] = v.filter_strength;
        out.controls[3] = v.gamma_inv;
        out.grid[0] = v.virt_width;
        out.grid[1] = v.virt_height;
        out.grid[2] = v.inv_virt_width;
        out.grid[3] = v.inv_virt_height;
        out.active = true;
        return out;
    }

    return out;
}

static inline uint64_t R_Retro_HashPalette(const uint32_t palette[256])
{
    uint64_t h = UINT64_C(14695981039346656037);
    if (!palette)
        return h;
    for (int i = 0; i < 255; ++i) {
        const color_t c = COLOR_U32(palette[i]);
        h ^= (uint64_t)c.r; h *= UINT64_C(1099511628211);
        h ^= (uint64_t)c.g; h *= UINT64_C(1099511628211);
        h ^= (uint64_t)c.b; h *= UINT64_C(1099511628211);
    }
    return h ? h : 1u;
}

/*
 * Bake a 32x32x32 nearest-palette-color lookup table laid out as a 1024x32
 * RGBA8 horizontal strip (x = b * 32 + r, y = g) from the active game's
 * 256-color palette (indices 0..254; index 255 is transparency).
 * Uses the CompuPhase redmean perceptual RGB distance metric.
 */
static inline void R_Retro_BuildPaletteLut32(const uint32_t palette[256],
                                             uint8_t *out_rgba)
{
    if (!palette || !out_rgba)
        return;

    int pal_r[255], pal_g[255], pal_b[255];
    for (int i = 0; i < 255; ++i) {
        const color_t c = COLOR_U32(palette[i]);
        pal_r[i] = (int)c.r;
        pal_g[i] = (int)c.g;
        pal_b[i] = (int)c.b;
    }

    for (int b = 0; b < R_RETRO_PALETTE_LUT_SIZE; ++b) {
        const int tb = (b * 255 + 15) / 31;
        for (int g = 0; g < R_RETRO_PALETTE_LUT_SIZE; ++g) {
            const int tg = (g * 255 + 15) / 31;
            uint8_t *row = out_rgba +
                ((size_t)g * (size_t)R_RETRO_PALETTE_LUT_WIDTH +
                 (size_t)b * (size_t)R_RETRO_PALETTE_LUT_SIZE) * 4u;
            for (int r = 0; r < R_RETRO_PALETTE_LUT_SIZE; ++r) {
                const int tr = (r * 255 + 15) / 31;
                int best_idx = 0;
                int best_dist = INT_MAX;
                for (int i = 0; i < 255; ++i) {
                    const int dr = tr - pal_r[i];
                    const int dg = tg - pal_g[i];
                    const int db = tb - pal_b[i];
                    const int rmean = (tr + pal_r[i]) >> 1;
                    const int dist = (((512 + rmean) * dr * dr) >> 8) +
                                     4 * dg * dg +
                                     (((767 - rmean) * db * db) >> 8);
                    if (dist < best_dist) {
                        best_dist = dist;
                        best_idx = i;
                        if (dist == 0)
                            break;
                    }
                }
                row[r * 4 + 0] = (uint8_t)pal_r[best_idx];
                row[r * 4 + 1] = (uint8_t)pal_g[best_idx];
                row[r * 4 + 2] = (uint8_t)pal_b[best_idx];
                row[r * 4 + 3] = 255u;
            }
        }
    }
}

static inline uint64_t R_Retro_HashColormap(const uint8_t *colormap)
{
    uint64_t h = UINT64_C(14695981039346656037);
    if (!colormap)
        return 0u;
    for (int i = 0; i < 16384; i += 17) {
        h ^= (uint64_t)colormap[i];
        h *= UINT64_C(1099511628211);
    }
    return h ? h : 1u;
}

/*
 * Bake a 32x32x32 software-emulation LUT guided by Quake 1's 64x256 gfx/colormap.lmp
 * shade ramps (#73). Constrains shaded dark tones onto authentic colormap shade entries
 * rather than stray fullbright/off-ramp palette indices (preventing red/magenta noise in
 * dark brown/copper gradients).
 */
static inline void R_Retro_BuildColormapLut32(const uint32_t palette[256],
                                              const uint8_t colormap[16384],
                                              uint8_t *out_rgba)
{
    if (!palette || !out_rgba)
        return;
    if (!colormap) {
        R_Retro_BuildPaletteLut32(palette, out_rgba);
        return;
    }

    int pal_r[255], pal_g[255], pal_b[255];
    bool is_fullbright[255];
    for (int i = 0; i < 255; ++i) {
        const color_t c = COLOR_U32(palette[i]);
        pal_r[i] = (int)c.r;
        pal_g[i] = (int)c.g;
        pal_b[i] = (int)c.b;
        is_fullbright[i] = ((pal_r[i] | pal_g[i] | pal_b[i]) != 0) &&
                           (colormap[0 * 256 + i] == (uint8_t)i) &&
                           (colormap[32 * 256 + i] == (uint8_t)i) &&
                           (colormap[63 * 256 + i] == (uint8_t)i);
    }

    /* Precompute distinct palette indices produced at each dark/mid/bright band
     * by colormap.lmp so dark cells stay strictly on valid shaded ramp outputs. */
    uint8_t band_used[4][255];
    memset(band_used, 0, sizeof(band_used));
    for (int row = 0; row < 64; ++row) {
        int band = row >> 4; /* 0 = bright (0..15), 3 = dark (48..63) */
        for (int i = 0; i < 255; ++i) {
            if (is_fullbright[i] && row >= 16)
                continue; /* Fullbrights are unshaded; exclude from shaded dark bands */
            uint8_t mapped = colormap[row * 256 + i];
            if (mapped < 255)
                band_used[band][mapped] = 1;
        }
    }

    for (int b = 0; b < R_RETRO_PALETTE_LUT_SIZE; ++b) {
        const int tb = (b * 255 + 15) / 31;
        for (int g = 0; g < R_RETRO_PALETTE_LUT_SIZE; ++g) {
            const int tg = (g * 255 + 15) / 31;
            uint8_t *row_out = out_rgba +
                ((size_t)g * (size_t)R_RETRO_PALETTE_LUT_WIDTH +
                 (size_t)b * (size_t)R_RETRO_PALETTE_LUT_SIZE) * 4u;
            for (int r = 0; r < R_RETRO_PALETTE_LUT_SIZE; ++r) {
                const int tr = (r * 255 + 15) / 31;
                const int vmax = (tr > tg ? (tr > tb ? tr : tb) : (tg > tb ? tg : tb));
                const int shade_band = (vmax < 64) ? 3 : ((vmax < 128) ? 2 : ((vmax < 192) ? 1 : 0));

                int best_idx = 0;
                int best_dist = INT_MAX;
                for (int i = 0; i < 255; ++i) {
                    if (shade_band >= 2 && is_fullbright[i])
                        continue;
                    if (shade_band == 3 && !band_used[3][i] && !band_used[2][i])
                        continue;
                    const int dr = tr - pal_r[i];
                    const int dg = tg - pal_g[i];
                    const int db = tb - pal_b[i];
                    const int rmean = (tr + pal_r[i]) >> 1;
                    int dist = (((512 + rmean) * dr * dr) >> 8) +
                               4 * dg * dg +
                               (((767 - rmean) * db * db) >> 8);
                    /* Slight preference for indices directly reachable in this colormap band */
                    if (!band_used[shade_band][i]) {
                        dist += 128;
                    }
                    if (dist < best_dist) {
                        best_dist = dist;
                        best_idx = i;
                        if (dist == 0)
                            break;
                    }
                }
                row_out[r * 4 + 0] = (uint8_t)pal_r[best_idx];
                row_out[r * 4 + 1] = (uint8_t)pal_g[best_idx];
                row_out[r * 4 + 2] = (uint8_t)pal_b[best_idx];
                row_out[r * 4 + 3] = 255u;
            }
        }
    }
}

#endif /* RENDERER_RETRO_PARAMS_H */
