/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "vk_local.h"

bool VK_PBR_Init(vk_context_t *ctx);
void VK_PBR_Shutdown(vk_context_t *ctx);
void VK_PBR_OnSkyChanged(const char *sky_name);
void VK_PBR_UpdateSkyIblFromFaces(const byte *const faces_rgba[6],
                                  const int face_w[6],
                                  const int face_h[6]);
void VK_PBR_BeginFrame(float time_sec);

VkImageView VK_PBR_GetFlatNormalView(void);
VkImageView VK_PBR_GetDefaultOrmView(void);
VkImageView VK_PBR_GetDefaultDeluxeView(void);
VkImageView VK_PBR_GetBrdfLutView(void);
VkImageView VK_PBR_GetIblEnvView(void);
VkImageView VK_PBR_GetCookieAtlasView(void);
VkImageView VK_PBR_GetLiquidAtlasView(void);
VkImageView VK_PBR_GetDummyRippleView(void);

VkSampler   VK_PBR_GetLinearRepeatSampler(void);
VkSampler   VK_PBR_GetLinearClampSampler(void);
VkSampler   VK_PBR_GetIblSampler(void);

VkBuffer    VK_PBR_GetProbesBuffer(uint32_t frame_index, VkDeviceSize *out_size);
uint32_t    VK_PBR_GetResourceGeneration(void);

void VK_PBR_BeginUploadBatch(void);
void VK_PBR_FlushUploadBatch(void);
bool VK_PBR_UploadImage2D(const void *pixels, int width, int height,
                          VkFormat format, uint32_t bpp, bool generate_mips,
                          VkImage *out_image, VkDeviceMemory *out_memory,
                          VkImageView *out_view);
void VK_PBR_DestroyImage(VkImage *image, VkDeviceMemory *memory, VkImageView *view);
