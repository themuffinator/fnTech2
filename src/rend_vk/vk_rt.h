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
 * Unified Vulkan Ray Tracing subsystem supporting both Hybrid Raytracing
 * (r_lighting_mode rt_hybrid) and Full Multi-Bounce Path Tracing
 * (r_lighting_mode rt_full) on top of Hardware VK_KHR_ray_query +
 * VK_KHR_acceleration_structure with automatic Compute-Shader Binned-SAH BVH
 * fallback for non-HW-RT GPUs and Win32 x86 builds.
 *
 * Strictly zero GPU allocations and zero frame overhead when r_lighting_mode
 * is classic, hybrid, or realtime.
 */

#pragma once

#include "vk_local.h"
#include "renderer/map_lights.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    VK_RT_MODE_OFF         = 0,
    VK_RT_MODE_HYBRID      = 1,
    VK_RT_MODE_FULL        = 2,
    VK_RT_MODE_REFLECTIONS = 3,
} vk_rt_mode_t;

typedef enum {
    VK_RT_BACKEND_NONE     = 0,
    VK_RT_BACKEND_HARDWARE = 1,
    VK_RT_BACKEND_COMPUTE  = 2,
} vk_rt_backend_t;

typedef struct {
    vk_rt_mode_t    requested_mode;
    vk_rt_mode_t    active_mode;
    vk_rt_backend_t active_backend;
    bool            hw_supported;
    bool            compute_supported;
    bool            resources_allocated;
    bool            world_ready;
    uint32_t        world_tris;
    uint32_t        dyn_tris;
    uint32_t        light_count;
    uint32_t        material_count;
    uint32_t        texture_count;
    uint32_t        world_bvh_nodes;
    uint32_t        dyn_bvh_nodes;
    uint32_t        still_frames;
    int             bounces;
    int             denoise_iterations;
    uint64_t        vram_bytes;
} vk_rt_stats_t;

void VK_RT_RegisterCvars(void);
bool VK_RT_Init(vk_context_t *ctx);
void VK_RT_Shutdown(vk_context_t *ctx);
void VK_RT_CreateSwapchainResources(vk_context_t *ctx);
void VK_RT_DestroySwapchainResources(vk_context_t *ctx);
void VK_RT_OnMapChanged(const bsp_t *bsp);
void VK_RT_OnSkyChanged(void);

vk_rt_mode_t VK_RT_RequestedMode(void);
bool VK_RT_WillBeActive(void);
bool VK_RT_WillReplaceLighting(void);
bool VK_RT_IsActive(void);
bool VK_RT_IsLightingActive(void);
bool VK_RT_IsHybridActive(void);
bool VK_RT_IsFullActive(void);
bool VK_RT_IsReflectionsOnlyActive(void);
bool VK_RT_TracedLiquidsActive(void);
bool VK_RT_WillHaveLiquidReflections(void);
bool VK_RT_HasLiquidReflections(void);
VkImageView VK_RT_GetLiquidReflectionView(void);
const char *VK_RT_BackendName(vk_rt_backend_t backend);
const char *VK_RT_ModeName(vk_rt_mode_t mode);

void VK_RT_PrepareFrame(const refdef_t *fd,
                        const bsp_t *bsp,
                        const float view_proj[16],
                        float z_near,
                        float z_far,
                        const r_map_lighting_info_t *ml_info,
                        bool linear_scene,
                        bool post_hdr_active,
                        bool fog_active,
                        const float fog_color[3],
                        float fog_density);

bool VK_RT_RecordFrame(VkCommandBuffer cmd,
                       uint32_t frame_index,
                       VkImage target_image,
                       VkImageView raster_color_view,
                       VkImageView raster_depth_view,
                       VkFormat target_format,
                       VkExtent2D target_extent,
                       bool target_is_swapchain,
                       bool trace_liquid_refl);

void VK_RT_GetStats(vk_rt_stats_t *out_stats);
void VK_RT_Report_f(void);
