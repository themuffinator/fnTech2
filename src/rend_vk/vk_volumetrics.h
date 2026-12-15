/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "vk_local.h"
#include "renderer/map_lights.h"
#include "renderer/presentation_fx.h"
#include "renderer/volumetrics.h"

bool VK_Volumetrics_Init(vk_context_t *ctx);
void VK_Volumetrics_Shutdown(vk_context_t *ctx);
void VK_Volumetrics_OnSwapchainRecreated(void);

bool VK_Volumetrics_NeedsSafeResourceUpdate(void);
void VK_Volumetrics_SyncResources(vk_context_t *ctx);

void VK_Volumetrics_PrepareFrame(const refdef_t *fd,
                                 const r_map_lighting_info_t *ml_info,
                                 const r_underwater_state_t *uw_state,
                                 uint32_t scene_w, uint32_t scene_h,
                                 float z_near, float z_far);

bool VK_Volumetrics_IsActive(void);
r_vol_mode_t VK_Volumetrics_EffectiveMode(void);

void VK_Volumetrics_EnsureDummiesTransitioned(VkCommandBuffer cmd);
void VK_Volumetrics_RecordCompute(VkCommandBuffer cmd, uint32_t frame_index);
void VK_Volumetrics_RecordRaymarch(VkCommandBuffer cmd, uint32_t frame_index,
                                   VkImageView scene_depth_view);

VkImageView VK_Volumetrics_GetFroxelImageView(void);
VkImageView VK_Volumetrics_GetRaymarchImageView(void);
VkSampler VK_Volumetrics_GetLinearSampler(void);
uint32_t VK_Volumetrics_GetResourceGeneration(void);

void VK_Volumetrics_FillUniforms(float out_vol[4], float out_vol2[4]);
void VK_Volumetrics_Report_f(void);
