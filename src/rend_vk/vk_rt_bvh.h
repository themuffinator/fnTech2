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

/*
 * Clean-room 12-bin Surface Area Heuristic (SAH) binary BVH builder for
 * fnTech2's Vulkan compute ray-tracing backend (fallback on non-HW-RT GPUs
 * and 32-bit x86 builds where drivers omit hardware RT extensions).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VK_RT_BVH_MAX_TRIS   (1u << 22)
#define VK_RT_BVH_STACK_MAX  48u

/* Packed 32-byte BVH node matching GLSL std430 (two vec4s: bmin_first, bmax_count).
 * When tri_count == 0, first_child_or_tri is the left child node index (right is +1).
 * When tri_count > 0, first_child_or_tri is the first index into vk_rt_bvh_tri_t[]. */
typedef struct {
    float    bmin[3];
    uint32_t first_child_or_tri;
    float    bmax[3];
    uint32_t tri_count;
} vk_rt_bvh_node_t;

/* Packed 48-byte Möller-Trumbore triangle matching GLSL std430 (three vec4s).
 * v0 = (p0.xyz, floatBits(tri_index))
 * v1 = (e1.xyz, floatBits(flags))
 * v2 = (e2.xyz, floatBits(mat_id)) */
typedef struct {
    float    p0[3];
    uint32_t tri_index;
    float    e1[3];
    uint32_t flags;
    float    e2[3];
    uint32_t mat_id;
} vk_rt_bvh_tri_t;

typedef struct {
    float    p0[3];
    float    p1[3];
    float    p2[3];
    uint32_t tri_index;
    uint32_t mat_id;
    uint32_t flags;
} vk_rt_bvh_input_tri_t;

typedef struct {
    vk_rt_bvh_node_t *nodes;
    vk_rt_bvh_tri_t  *tris;
    void             *scratch_prims;
    uint32_t          num_nodes;
    uint32_t          num_tris;
    uint32_t          node_capacity;
    uint32_t          tri_capacity;
    uint32_t          scratch_prim_cap;
    uint32_t          max_depth;
    float             root_bmin[3];
    float             root_bmax[3];
} vk_rt_bvh_t;

typedef struct {
    bool     hit;
    float    t;
    float    u;
    float    v;
    bool     front_face;
    uint32_t tri_index;
    uint32_t mat_id;
    uint32_t flags;
} vk_rt_bvh_hit_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(vk_rt_bvh_node_t) == 32, "vk_rt_bvh_node_t must match 32-byte std430 layout");
_Static_assert(sizeof(vk_rt_bvh_tri_t) == 48, "vk_rt_bvh_tri_t must match 48-byte std430 layout");
#endif

void VK_RT_BvhInit(vk_rt_bvh_t *bvh);
void VK_RT_BvhFree(vk_rt_bvh_t *bvh);
bool VK_RT_BvhBuild(vk_rt_bvh_t *bvh, const vk_rt_bvh_input_tri_t *input_tris, uint32_t tri_count);
bool VK_RT_BvhBuildFast(vk_rt_bvh_t *bvh, const vk_rt_bvh_input_tri_t *input_tris, uint32_t tri_count);

/* Reference CPU traversal matching shaders/vk_rt_trace.glsl (used in unit tests). */
bool VK_RT_BvhTraceRay(const vk_rt_bvh_t *bvh,
                       const float origin[3],
                       const float dir[3],
                       float t_min,
                       float t_max,
                       bool any_hit,
                       vk_rt_bvh_hit_t *out_hit);

#ifdef __cplusplus
}
#endif
