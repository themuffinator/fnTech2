/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "shared/shared.h"
#include <math.h>
#include <stdbool.h>

/*
 * REND-06: Clean-room Single-Bounce Planar Reflection Math.
 *
 * Shared between OpenGL and Vulkan for Lazarus func_reflect mirrors and
 * opt-in Fresnel reflective water (r_reflectivewater). Uses Lengyel's
 * oblique near-plane clipping matrix so geometry behind the reflection plane
 * is clipped natively in hardware across OpenGL 3.3, GLES 3.0, and Vulkan 1.0
 * without requiring legacy glClipPlane extensions.
 */

#define R_REFLECT_SCALE_MIN     0.25f
#define R_REFLECT_SCALE_MAX     1.0f
#define R_REFLECT_SCALE_DEFAULT 0.5f

typedef struct {
    vec3_t  normal;     /* Unit plane normal pointing toward camera side */
    float   dist;       /* Plane equation: dot(normal, p) - dist = 0 */
    bool    is_mirror;  /* true = func_reflect mirror, false = water surface */
    bool    active;
} r_planar_reflect_plane_t;

static inline float R_PlanarReflect_ClampScale(float scale)
{
    if (!isfinite(scale))
        return R_REFLECT_SCALE_DEFAULT;
    if (scale < R_REFLECT_SCALE_MIN)
        return R_REFLECT_SCALE_MIN;
    if (scale > R_REFLECT_SCALE_MAX)
        return R_REFLECT_SCALE_MAX;
    return scale;
}

static inline void R_PlanarReflect_MirrorPoint(const vec3_t p,
                                               const vec3_t plane_normal,
                                               float plane_dist,
                                               vec3_t out)
{
    float d = DotProduct(p, plane_normal) - plane_dist;
    VectorMA(p, -2.0f * d, plane_normal, out);
}

static inline void R_PlanarReflect_MirrorDirection(const vec3_t dir,
                                                   const vec3_t plane_normal,
                                                   vec3_t out)
{
    float d = DotProduct(dir, plane_normal);
    VectorMA(dir, -2.0f * d, plane_normal, out);
}

/* Builds a column-major 4x4 Householder reflection matrix for plane dot(n, x) = d. */
static inline void R_PlanarReflect_BuildMatrix(const vec3_t n, float d,
                                               float out[16])
{
    const float nx = n[0], ny = n[1], nz = n[2];
    /* Column 0 */
    out[0]  = 1.0f - 2.0f * nx * nx;
    out[1]  = -2.0f * ny * nx;
    out[2]  = -2.0f * nz * nx;
    out[3]  = 0.0f;
    /* Column 1 */
    out[4]  = -2.0f * nx * ny;
    out[5]  = 1.0f - 2.0f * ny * ny;
    out[6]  = -2.0f * nz * ny;
    out[7]  = 0.0f;
    /* Column 2 */
    out[8]  = -2.0f * nx * nz;
    out[9]  = -2.0f * ny * nz;
    out[10] = 1.0f - 2.0f * nz * nz;
    out[11] = 0.0f;
    /* Column 3 */
    out[12] = 2.0f * d * nx;
    out[13] = 2.0f * d * ny;
    out[14] = 2.0f * d * nz;
    out[15] = 1.0f;
}

static inline float R_PlanarReflect_Sign(float x)
{
    if (x > 0.0f) return 1.0f;
    if (x < 0.0f) return -1.0f;
    return 0.0f;
}

/*
 * Modifies a column-major OpenGL projection matrix (NDC z in [-1, 1]) so its
 * near clip plane coincides with clip_plane_cam (in camera space, facing into
 * the reflected frustum: dot(n, p_cam) + w >= 0).
 */
static inline void R_PlanarReflect_ObliqueProjectionGL(float proj[16],
                                                       const vec4_t clip_plane_cam)
{
    /* Compute the clip-space corner opposite the clip plane. */
    float qx = (R_PlanarReflect_Sign(clip_plane_cam[0]) + proj[8]) / proj[0];
    float qy = (R_PlanarReflect_Sign(clip_plane_cam[1]) + proj[9]) / proj[5];
    float qz = -1.0f;
    float qw = (1.0f + proj[10]) / proj[14];

    float dot_pq = clip_plane_cam[0] * qx + clip_plane_cam[1] * qy +
                   clip_plane_cam[2] * qz + clip_plane_cam[3] * qw;
    if (fabsf(dot_pq) < 1e-6f)
        return;

    float scale = 2.0f / dot_pq;
    /* Replace row 2 (third row) of column-major matrix: M[2], M[6], M[10], M[14] */
    proj[2]  = clip_plane_cam[0] * scale;
    proj[6]  = clip_plane_cam[1] * scale;
    proj[10] = clip_plane_cam[2] * scale + 1.0f;
    proj[14] = clip_plane_cam[3] * scale;
}

/*
 * Modifies a column-major Vulkan projection matrix (NDC z in [0, 1]) so its
 * near clip plane coincides with clip_plane_cam (dot(n, p_cam) + w >= 0).
 */
static inline void R_PlanarReflect_ObliqueProjectionVK(float proj[16],
                                                       const vec4_t clip_plane_cam)
{
    float qx = (R_PlanarReflect_Sign(clip_plane_cam[0]) + proj[8]) / proj[0];
    float qy = (R_PlanarReflect_Sign(clip_plane_cam[1]) + proj[9]) / proj[5];
    float qz = -1.0f;
    float qw = proj[10] / proj[14];

    float dot_pq = clip_plane_cam[0] * qx + clip_plane_cam[1] * qy +
                   clip_plane_cam[2] * qz + clip_plane_cam[3] * qw;
    if (fabsf(dot_pq) < 1e-6f)
        return;

    float scale = 1.0f / dot_pq;
    proj[2]  = clip_plane_cam[0] * scale;
    proj[6]  = clip_plane_cam[1] * scale;
    proj[10] = clip_plane_cam[2] * scale;
    proj[14] = clip_plane_cam[3] * scale;
}
