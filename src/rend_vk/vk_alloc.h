/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "vk_local.h"

bool VK_Alloc_Init(vk_context_t *ctx);
void VK_Alloc_Shutdown(vk_context_t *ctx);

bool VK_Alloc_Memory(vk_context_t *ctx,
                     const VkMemoryRequirements *requirements,
                     VkMemoryPropertyFlags properties,
                     bool is_image,
                     vk_allocation_t *out_alloc,
                     const char *what);
void VK_Alloc_Free(vk_context_t *ctx, vk_allocation_t *alloc);

bool VK_Alloc_BindBuffer(vk_context_t *ctx,
                         VkBuffer buffer,
                         VkMemoryPropertyFlags properties,
                         vk_allocation_t *out_alloc,
                         void **out_mapped,
                         const char *what);
bool VK_Alloc_BindImage(vk_context_t *ctx,
                        VkImage image,
                        VkMemoryPropertyFlags properties,
                        vk_allocation_t *out_alloc,
                        const char *what);

bool VK_Alloc_BindBufferTracked(vk_context_t *ctx,
                                VkBuffer buffer,
                                VkMemoryPropertyFlags properties,
                                VkDeviceMemory *out_memory,
                                void **out_mapped,
                                const char *what);
void VK_Alloc_FreeBuffer(vk_context_t *ctx, VkBuffer buffer);

bool VK_Alloc_BindImageTracked(vk_context_t *ctx,
                               VkImage image,
                               VkMemoryPropertyFlags properties,
                               VkDeviceMemory *out_memory,
                               const char *what);
void VK_Alloc_FreeImage(vk_context_t *ctx, VkImage image);

uint32_t VK_Alloc_Trim(vk_context_t *ctx);

uint32_t VK_Alloc_GetTotalVkAllocations(const vk_context_t *ctx);
uint32_t VK_Alloc_GetLiveVkBlocks(const vk_context_t *ctx);
uint64_t VK_Alloc_GetLiveAllocatedBytes(const vk_context_t *ctx);
uint32_t VK_Alloc_GetOomFallbackCount(const vk_context_t *ctx);
uint32_t VK_Alloc_ReclaimIdleBlocks(vk_context_t *ctx, uint64_t now_ms, uint64_t idle_timeout_ms);
uint64_t VK_Alloc_GetDeviceSlabBytes(const vk_context_t *ctx);
uint64_t VK_Alloc_GetHostSlabBytes(const vk_context_t *ctx);
