/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "vk_local.h"

bool VK_EnhancedFX_Init(vk_context_t *ctx);
void VK_EnhancedFX_Shutdown(vk_context_t *ctx);
bool VK_EnhancedFX_CreateSwapchainResources(vk_context_t *ctx);
void VK_EnhancedFX_DestroySwapchainResources(vk_context_t *ctx);

/* Called each frame before VK_UI_RecordUploads so lazy atlases upload in-flight. */
void VK_EnhancedFX_PrepareFrame(vk_context_t *ctx,
                                const refdef_t *fd,
                                const float view_proj[16],
                                float znear, float zfar,
                                const VkExtent2D *extent,
                                bool vol_active);

/* Returns whether the current frame has active Enhanced FX work. */
bool VK_EnhancedFX_HasBloodDecals(void);
bool VK_EnhancedFX_HasDistortion(void);
bool VK_EnhancedFX_HasParticles(void);
bool VK_EnhancedFX_NeedsSceneDepthCopy(void);

/* Updates UBO and bindings 6/7 (scene color & scene depth) once before render passes. */
void VK_EnhancedFX_BindSceneViews(vk_context_t *ctx,
                                  uint32_t frame_slot,
                                  VkImageView scene_color_view,
                                  VkImageView scene_depth_view,
                                  bool depth_ok,
                                  bool vol_active);

/* Render passes */
void VK_EnhancedFX_RecordBloodDecals(VkCommandBuffer cmd,
                                     const VkExtent2D *extent);
void VK_EnhancedFX_RecordDistortion(VkCommandBuffer cmd,
                                    const VkExtent2D *extent);
void VK_EnhancedFX_RecordFX(VkCommandBuffer cmd,
                            const VkExtent2D *extent);
void VK_EnhancedFX_RecordReflection(VkCommandBuffer cmd,
                                    const VkExtent2D *extent,
                                    const float reflect_vp[16],
                                    const vec3_t cam_org,
                                    const vec3_t cam_angles,
                                    float fov_x, float fov_y);

/* Shared impact decal atlas handle for VK_World_RecordDecals (lazy, 0 B when unused). */
VkDescriptorSet VK_EnhancedFX_GetImpactDecalAtlasSet(void);
