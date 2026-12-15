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

/*
 * REND-18: Clean-room periodic 64x64 Void-and-Cluster blue-noise generator,
 * golden-angle Vogel-disk shadow PCF math, perforated cutout shadow dithering,
 * environment-aware lit/absorbing smoke, physically reactive combat decals,
 * scotopic dark adaptation, and 3D-in-2D color-grading strip LUTs.
 */

#pragma once

#include "shared/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_BLUE_NOISE_SIZE       64
#define R_BLUE_NOISE_TEXELS     (R_BLUE_NOISE_SIZE * R_BLUE_NOISE_SIZE)
#define R_COLOR_LUT_MAX_DIM     64

typedef struct {
    bool  vogel_pcf;           /* r_shadow_vogel_pcf (0/1) */
    int   vogel_taps;          /* 5..9 taps (default 8) */
    float cutout_density;      /* r_shadow_cutout_density (0=off, 0.01..1.0) */
    bool  smoke_lighting;      /* r_smoke_lighting (0/1) */
    bool  reactive_decals;     /* r_reactive_decals (0/1) */
    float scotopic_strength;   /* r_hdr_scotopic (0.0..1.0) */
    bool  color_lut_active;    /* true when r_colorLut is loaded and strength > 0 */
    float color_lut_strength;  /* r_colorLut_strength (0.0..1.0) */
    int   color_lut_dim;       /* N for N*N x N strip LUT (e.g. 16 or 32) */
    uint32_t frame_index;      /* temporal golden-ratio phase index */
} r_rend18_params_t;

typedef struct {
    int   dim;                 /* cube edge N (2..64), strip width = N*N, height = N */
    int   width;
    int   height;
    byte *rgba;                /* width * height * 4 linear/sRGB strip texels */
    uint32_t generation;
    char  path[MAX_QPATH];
} r_color_lut_t;

/* Lifecycle & cvars */
void R_BlueNoise_RegisterCvars(void);
void R_BlueNoise_Init(void);
void R_BlueNoise_Shutdown(void);
void R_BlueNoise_AdvanceFrame(void);
void R_BlueNoise_GetParams(r_rend18_params_t *out);

/* Deterministic 64x64 periodic Void-and-Cluster blue noise [0, 1].
 * Primary channel (channel 0) and decorrelated secondary channel (channel 1,
 * toroidal offset by (23, 41)) are cached once on first request. */
const float *R_BlueNoise_GetTable64(void);
float        R_BlueNoise_Sample(int x, int y, int channel);

/* Pack tiled 64x64 blue-noise into unused .b/.a channels of an existing
 * RGBA32F BRDF LUT (e.g. 128x128) so OpenGL stays strictly <= 16 TMUs. */
void R_BlueNoise_PackIntoBrdfLut(float *brdf_rgba32f, int size);

/* Golden-angle Vogel-disk PCF tap offset in unit disk [-1, 1]^2. */
void R_BlueNoise_VogelDiskSample(int sample_index, int sample_count,
                                 float rotation_radians,
                                 float *out_x, float *out_y);

/* Clean-room 3D-in-2D color-grading strip LUT helpers (PNG/TGA/KTX2 + .cube). */
bool R_ColorLut_ValidateDims(int width, int height, int *out_dim);
bool R_ColorLut_GenerateIdentity(int dim, r_color_lut_t *out);
bool R_ColorLut_ParseCubeBuffer(const char *text, r_color_lut_t *out);
void R_ColorLut_Free(r_color_lut_t *lut);
void R_ColorLut_SampleTrilinear(const r_color_lut_t *lut,
                                const vec3_t rgb_in, vec3_t rgb_out);
const r_color_lut_t *R_ColorLut_GetActive(void);

/* Pure math helpers for unit verification & parity */
void R_Rend18_ApplyScotopic(const vec3_t linear_rgb, float adapted_luma,
                            float strength, float blue_noise_val,
                            vec3_t out_rgb);
bool R_Rend18_IsSmokeParticle(int particle_color_index, int style_hint);
void R_Rend18_ReactiveDecalMaterial(int decal_type, float alpha,
                                    float *io_roughness, float *io_metallic,
                                    float *out_clearcoat);

#ifdef __cplusplus
}
#endif
