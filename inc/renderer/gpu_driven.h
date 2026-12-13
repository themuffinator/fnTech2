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
 * Shared GPU-driven rendering structures & CPU reference culling (PERF-09).
 *
 * Used by both OpenGL (GL_ARB_bindless_texture + glMultiDrawElementsIndirect +
 * compute culling) and Vulkan (VK_EXT_descriptor_indexing +
 * vkCmdDrawIndexedIndirect[Count] + compute culling) with exact fallback parity.
 */

#pragma once

#include "shared/shared.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Standard 20-byte DrawElementsIndirectCommand / VkDrawIndexedIndirectCommand */
typedef struct {
    uint32_t index_count;
    uint32_t instance_count;
    uint32_t first_index;
    int32_t  vertex_offset;
    uint32_t first_instance;
} r_draw_indexed_indirect_cmd_t;

_Static_assert(sizeof(r_draw_indexed_indirect_cmd_t) == 20,
               "Indirect indexed draw command must be 20 bytes");

/* 64-byte std430 surface/batch cull descriptor fed into GPU compute culler */
typedef struct {
    float    bounds_min[4]; /* xyz = world AABB min, w = first_index (as uint bits) */
    float    bounds_max[4]; /* xyz = world AABB max, w = index_count (as uint bits) */
    float    plane[4];      /* xyz = plane normal (if single-plane backface cull), w = plane dist */
    uint32_t material_index;/* bindless texture/material index */
    uint32_t draw_flags;    /* BIT(0)=backface_cull, BIT(1)=cutout, BIT(2)=force_visible, BIT(3)=animated */
    int32_t  vertex_offset;
    uint32_t batch_id;
} r_gpu_cull_surface_t;

_Static_assert(sizeof(r_gpu_cull_surface_t) == 64,
               "r_gpu_cull_surface_t must be 64-byte std430 aligned");

/* 192-byte std140/std430 compute cull uniform header */
typedef struct {
    float    frustum_planes[6][4]; /* inward-pointing normalized clip planes */
    float    view_proj[16];        /* combined view_proj matrix for Hi-Z NDC projection */
    float    view_origin[4];       /* xyz = camera origin, w = cull_mode (0=off,1=frustum+bf,2=+hiz) */
    uint32_t surface_count;
    uint32_t hiz_width;
    uint32_t hiz_height;
    uint32_t hiz_mip_count;
} r_gpu_cull_uniform_t;

_Static_assert(sizeof(r_gpu_cull_uniform_t) == 192,
               "r_gpu_cull_uniform_t must be 192 bytes");

#define R_GPU_CULL_FLAG_BACKFACE     (1u << 0)
#define R_GPU_CULL_FLAG_CUTOUT       (1u << 1)
#define R_GPU_CULL_FLAG_FORCE_VIS    (1u << 2)
#define R_GPU_CULL_FLAG_ANIMATED     (1u << 3)

/* Extract 6 normalized inward-facing frustum planes from column-major view_proj */
void R_GpuCull_ExtractFrustumPlanes(const float view_proj[16], float out_planes[6][4]);

/* CPU reference implementation mirroring vk_world_cull.comp / GL compute culler:
   evaluates frustum AABB, optional backface plane, and optional conservative Hi-Z
   occlusion test, outputting compacted indirect draw commands. */
uint32_t R_GpuCull_EvaluateCpu(const r_gpu_cull_uniform_t *u,
                               const r_gpu_cull_surface_t *surfaces,
                               const float *hiz_mip0, /* optional depth pyramid [hiz_width * hiz_height] */
                               r_draw_indexed_indirect_cmd_t *out_cmds,
                               uint32_t max_cmds);

/* Opaque entity sort key for grouping repeated models/skins/pipelines for GPU instancing */
typedef struct {
    uint64_t sort_key;
    uint32_t original_index;
} r_entity_sort_entry_t;

void R_SortEntityKeys(r_entity_sort_entry_t *entries, uint32_t count);

#ifdef __cplusplus
}
#endif
