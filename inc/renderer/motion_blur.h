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
 * Shared camera-only motion blur frontend for OpenGL and Vulkan.
 *
 * Computes exact per-pixel camera motion via depth reprojection
 * (prev_vp * inv(cur_vp)) with framerate-independent shutter scaling,
 * geodesic camera-cut / teleport resets, viewmodel exclusion
 * (raw depth <= 0.305), stationary fast-path skipping, and an FOV-aware
 * 2D angular fallback whenever scene depth is unavailable.
 */

#ifndef RENDERER_MOTION_BLUR_H
#define RENDERER_MOTION_BLUR_H

#include "shared/shared.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    R_MOTION_BLUR_OFF    = 0,
    R_MOTION_BLUR_LOW    = 1, /*  8 IGN-stratified taps */
    R_MOTION_BLUR_MEDIUM = 2, /* 12 IGN-stratified taps */
    R_MOTION_BLUR_HIGH   = 3, /* 16 IGN-stratified taps */
} r_motion_blur_quality_t;

#define R_MOTION_BLUR_STRENGTH_DEFAULT   0.65f
#define R_MOTION_BLUR_STRENGTH_MIN       0.0f
#define R_MOTION_BLUR_STRENGTH_MAX       2.0f

#define R_MOTION_BLUR_MAX_RADIUS_DEFAULT 0.035f
#define R_MOTION_BLUR_MAX_RADIUS_MIN     0.005f
#define R_MOTION_BLUR_MAX_RADIUS_MAX     0.080f

#define R_MOTION_BLUR_REF_FPS            60.0f
#define R_MOTION_BLUR_CADENCE_MIN        0.25f
#define R_MOTION_BLUR_CADENCE_MAX        6.0f
#define R_MOTION_BLUR_TELEPORT_DIST      192.0f
#define R_MOTION_BLUR_CUT_ANGLE_DEG      75.0f
#define R_MOTION_BLUR_MAX_DT             0.25f
#define R_MOTION_BLUR_VM_DEPTH_CUTOFF    0.305f

typedef struct {
    int   quality;      /* 0=Off, 1=Low, 2=Medium, 3=High */
    float strength;     /* 0.0..2.0 shutter exposure scale */
    float max_radius;   /* 0.005..0.08 max UV half-blur radius */
    int   sample_count; /* 0, 8, 12, or 16 */
    bool  enabled;      /* quality > 0 && strength > 0.001f */
} r_motion_blur_config_t;

typedef struct {
    bool     valid;
    bool     prev_vp_valid;
    uint32_t map_gen;
    uint32_t prev_width;
    uint32_t prev_height;
    vec3_t   prev_origin;
    vec3_t   prev_angles;
    float    prev_fov_x;
    float    prev_fov_y;
    float    prev_view_proj[16];
    vec2_t   screen_velocity; /* clamped 2D fallback UV vector (OpenGL +Y up) */
} r_motion_blur_state_t;

typedef struct {
    uint32_t     map_gen;
    uint32_t     width;
    uint32_t     height;
    vec3_t       vieworg;
    vec3_t       viewangles;
    float        fov_x;
    float        fov_y;
    float        dt;
    const float *cur_view_proj; /* optional unjittered 4x4 column-major VP */
    bool         depth_available;
} r_motion_blur_frame_input_t;

typedef struct {
    bool   active;            /* true if blur should run on this frame */
    bool   depth_reproj;      /* true if reproj_matrix + depth buffer are valid */
    bool   was_reset;         /* true on first frame, teleport, cut, resize, or map change */
    int    sample_count;      /* 0, 8, 12, or 16 */
    float  shutter_scale;     /* multiplier applied to per-pixel (uv - prev_uv) */
    float  max_radius;        /* max clamped UV half-blur radius */
    vec2_t fallback_vel;      /* FOV-aware 2D fallback UV vector (OpenGL +Y up) */
    float  reproj_matrix[16]; /* prev_vp * inv(cur_vp), identity when inactive */
} r_motion_blur_frame_output_t;

void R_MotionBlur_RegisterCvars(void);
int  R_MotionBlur_SampleCountForQuality(int quality);
void R_MotionBlur_ResolveConfig(int raw_quality, float raw_strength,
                                float raw_max_radius,
                                r_motion_blur_config_t *out);
void R_MotionBlur_GetConfig(r_motion_blur_config_t *out);
bool R_MotionBlur_IsRequested(void);

void R_MotionBlur_Reset(r_motion_blur_state_t *state);
void R_MotionBlur_EvaluateFrame(r_motion_blur_state_t *state,
                                const r_motion_blur_config_t *cfg,
                                const r_motion_blur_frame_input_t *in,
                                r_motion_blur_frame_output_t *out);

/* Backward-compatible 2D velocity entry point */
void R_MotionBlur_Update(r_motion_blur_state_t *state, uint32_t map_gen,
                         const vec3_t vieworg, const vec3_t viewangles,
                         float dt, float strength, vec2_t out_vel);

#ifdef __cplusplus
}
#endif

#endif /* RENDERER_MOTION_BLUR_H */
