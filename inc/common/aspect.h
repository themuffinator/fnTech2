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

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ASPECT_REF_WIDTH        4.0f
#define ASPECT_REF_HEIGHT       3.0f

#define ASPECT_FOV_MIN          0.75f
#define ASPECT_FOV_MAX          179.0f

#define ASPECT_UI_MIN_WIDTH     320
#define ASPECT_UI_MIN_HEIGHT    240

typedef enum {
    FOV_SCALE_FIXED_HOR = 0,    // Fixed horizontal FOV (Vert- on wide, Vert+ on tall)
    FOV_SCALE_AUTO      = 1,    // Hor+ when aspect >= ref, Vert+ when aspect < ref
    FOV_SCALE_FIXED_VER = 2,    // Fixed reference vertical FOV (Hor+ on wide, Hor- on tall)
} fov_scale_mode_t;

// Convert a field of view along `from_dim` to the matching field of view along `to_dim`
// preserving square pixels: tan(out/2) / tan(in/2) = to_dim / from_dim.
float Aspect_CalcFov(float fov_from, float from_dim, float to_dim);

// Compute a distortion-free (fov_x, fov_y) pair for viewport (width, height) from a
// horizontal FOV authored at reference aspect (ref_width : ref_height).
// Guarantees tan(fov_x/2) / tan(fov_y/2) == width / height and clamps extreme ribbons
// without stretching either axis.
void Aspect_CalcFovPair(float base_fov_x,
                        float ref_width, float ref_height,
                        float width, float height,
                        fov_scale_mode_t mode,
                        float *out_fov_x, float *out_fov_y);

// Convenience wrapper for Quake II's 4:3 authored reference aspect ratio.
void Aspect_CalcViewportFov(float base_fov_x,
                            float width, float height,
                            int adjust_mode,
                            float *out_fov_x, float *out_fov_y);

// Gravity Bone widens the horizontal angle itself above 4:3.
void Aspect_CalcGravityBoneFov(float base_fov_x, float width, float height,
                               float *out_fov_x, float *out_fov_y);

// Compute rotationally symmetric integer UI auto-scale factor (pixel multiplier >= 1)
// for a physical framebuffer of (width, height) and display DPI multiplier dpi_scale.
// Never shrinks the virtual canvas below ASPECT_UI_MIN_WIDTH x ASPECT_UI_MIN_HEIGHT.
int Aspect_CalcAutoScale(int width, int height, int dpi_scale);

// Compute the renderer's 2D inverse scale factor (virtual_coord = physical_coord * scale).
// If requested_scale <= 0, uses Aspect_CalcAutoScale. Otherwise honors requested_scale
// (clamped to [1, 10]) while capping the effective scale so the virtual canvas remains
// at least ASPECT_UI_MIN_WIDTH x ASPECT_UI_MIN_HEIGHT.
float Aspect_ClampScale(int width, int height, int dpi_scale, float requested_scale);

typedef struct {
    int  x;
    int  y;
    int  width;
    int  height;
    bool active;
} aspect_crop_rect_t;

// Optional pixel aspect ratio (PAR) for non-square CRT displays (e.g. 1.2 for
// DOS 320x200 / 640x400 stretched to 4:3; #94). Default is 1.0 (square pixels).
void  Aspect_SetPixelAspect(float par);
float Aspect_GetPixelAspect(void);

// Compute a distortion-free (fov_x, fov_y) pair with explicit pixel aspect ratio.
void Aspect_CalcFovPairPAR(float base_fov_x,
                           float ref_width, float ref_height,
                           float width, float height,
                           float pixel_aspect,
                           fov_scale_mode_t mode,
                           float *out_fov_x, float *out_fov_y);

// Compute a centered 4:3 active viewport rectangle inside a physical drawable of
// (phys_w, phys_h). Pillarboxes widescreen displays (aspect > 4:3), letterboxes
// tall/portrait displays (aspect < 4:3), and leaves exact 4:3 or disabled modes
// uncropped with active == false.
aspect_crop_rect_t Aspect_CalcCrop43(int phys_w, int phys_h, bool enable_43);

// Compute a centered HUD safe-anchor rectangle for ultrawide/surround displays
// (`scr_hud_aspect`: "auto", "4:3", "16:9", "21:9", "full").
// 3D world rendering remains full-width; only HUD elements anchor inside this rect.
aspect_crop_rect_t Aspect_CalcHudViewportRect(int width, int height, const char *mode);

// Compute classic HUD number placement with optional 4+ digit auto-squeeze
// (`cl_hud_squeezedigits`) so large values fit cleanly inside a fixed slot width.
void Aspect_CalcHudDigitLayout(int digit_count, int slot_width, int digit_width,
                               bool squeeze, int *out_draw_count,
                               int *out_draw_w, int *out_step_x, int *out_offset_x);

// Compute logical HUD icon dimensions so high-resolution replacement icons
// (e.g. 128x128 HD packs) scale cleanly to classic logical HUD sizes (e.g. 24x24).
bool Aspect_CalcHdHudIconSize(int raw_w, int raw_h, int logical_target,
                              int *out_w, int *out_h);

// Quake 3 / KMQuake2 `^0`-`^9` color-code palette and visible-character length helper
// (`^^` produces one literal `^`).
bool   Aspect_ColorCodePalette(char digit, uint8_t out_rgb[3]);
size_t Aspect_VisibleStringLength(const char *s, size_t maxlen);
size_t Aspect_VisibleStringLengthEx(const char *s, size_t maxlen, bool pb2_codes);

#ifdef __cplusplus
}
#endif
