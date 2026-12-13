/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define R_LIGHT_CLUSTER_X 16u
#define R_LIGHT_CLUSTER_Y 8u
#define R_LIGHT_CLUSTER_Z 24u
#define R_LIGHT_CLUSTER_COUNT \
    (R_LIGHT_CLUSTER_X * R_LIGHT_CLUSTER_Y * R_LIGHT_CLUSTER_Z)

#define R_LIGHT_CLUSTER_WORKGROUP_X 8u
#define R_LIGHT_CLUSTER_WORKGROUP_Y 4u
#define R_LIGHT_CLUSTER_WORKGROUP_Z 2u
#define R_LIGHT_CLUSTER_DISPATCH_X (R_LIGHT_CLUSTER_X / R_LIGHT_CLUSTER_WORKGROUP_X)
#define R_LIGHT_CLUSTER_DISPATCH_Y (R_LIGHT_CLUSTER_Y / R_LIGHT_CLUSTER_WORKGROUP_Y)
#define R_LIGHT_CLUSTER_DISPATCH_Z (R_LIGHT_CLUSTER_Z / R_LIGHT_CLUSTER_WORKGROUP_Z)

// 64-bit (uvec2) bitmask per cluster covers MAX_DLIGHTS (64) on Tier 1 UBO.
// Tier 2+ SSBO path expands to 256-bit (uvec4[2]) masks for up to 256 lights
// with zero atomics and zero per-cluster list overflow.
#define R_LIGHT_CLUSTER_MAX_LIGHTS_UBO   64u
#define R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO  256u
#define R_LIGHT_CLUSTER_MASK_WORDS_SSBO  8u
#define R_LIGHT_CLUSTER_BUFFER_BYTES \
    ((size_t)R_LIGHT_CLUSTER_COUNT * 2u * sizeof(uint32_t))
#define R_LIGHT_CLUSTER_BUFFER_BYTES_SSBO \
    ((size_t)R_LIGHT_CLUSTER_COUNT * R_LIGHT_CLUSTER_MASK_WORDS_SSBO * sizeof(uint32_t))

// std140-compatible 96-byte uniform block shared by both the OpenGL and Vulkan
// light-clustering compute shaders and receiver fragment shaders.
typedef struct {
    // xyz = view-space right axis (signed for reflect_x), w = tan(fov_x / 2)
    float view_right[4];
    // xyz = view-space up axis, w = tan(fov_y / 2)
    float view_up[4];
    // xyz = view-space forward axis, w = y_flip (1.0 Vulkan top-down, 0.0 GL bottom-up)
    float view_forward[4];
    // xyz = camera world origin, w = enabled (1.0 clustered active, 0.0 UBO loop)
    float view_origin[4];
    // x = vp_x, y = vp_y, z = 1 / vp_w, w = 1 / vp_h
    float viewport[4];
    // x = z_near, y = z_far, z = log_scale, w = log_bias
    float depth_params[4];
} renderer_light_cluster_uniform_t;

_Static_assert(sizeof(renderer_light_cluster_uniform_t) == 96,
               "clustered light uniform block must be 6 std140 vec4s");

void R_BuildLightClusterUniform(const refdef_t *fd,
                                float znear, float zfar,
                                float vp_x, float vp_y,
                                float vp_w, float vp_h,
                                float reflect_x,
                                bool y_flip_vulkan,
                                bool enabled,
                                renderer_light_cluster_uniform_t *out);

int R_BuildStressDlights(const refdef_t *fd, int stress_target,
                         dlight_t *out_dlights, int max_dlights);

// CPU reference implementation mirroring vk_light_cluster.comp and the GLSL 430
// OpenGL compute shader for deterministic unit-test verification.
void R_LightClusterComputeCpu(const renderer_light_cluster_uniform_t *u,
                              const float (*light_pos_radius)[4],
                              int num_lights,
                              uint32_t out_masks[R_LIGHT_CLUSTER_COUNT][2]);

// Tier 2+ 256-light SSBO CPU reference (low 2 words match R_LightClusterComputeCpu
// bit-for-bit when num_lights <= 64).
void R_LightClusterComputeCpu256(const renderer_light_cluster_uniform_t *u,
                                 const float (*light_pos_radius)[4],
                                 int num_lights,
                                 uint32_t out_masks[R_LIGHT_CLUSTER_COUNT][R_LIGHT_CLUSTER_MASK_WORDS_SSBO]);
