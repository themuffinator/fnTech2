/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-10: Vulkan PBR global resource manager — 1x1 neutral fallback views,
 * precomputed 128x128 RGBA16F split-sum BRDF LUT, 128x64 5-mip RGBA16F
 * skybox GGX prefiltered IBL, and box-parallax reflection probes SSBO.
 */

#include "vk_pbr.h"
#include "vk_alloc.h"
#include "vk_shadow.h"
#include "vk_ui.h"

#include "common/files.h"
#include "system/system.h"
#include "renderer/blue_noise.h"
#include "renderer/image_codec.h"
#include "renderer/light_cookies.h"
#include "renderer/liquids.h"
#include "renderer/material.h"
#include "renderer/ssr.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float               header[4]; /* x = probe_count, y = has_deluxemap, z = ext_mat_count, w = pad */
    r_pbr_probe_gpu_t   probes[R_PBR_MAX_PROBES];
    r_pbr_ext_mat_gpu_t ext_mats[R_PBR_MAX_EXT_MATS];
} vk_pbr_probes_ssbo_t;

typedef struct {
    vk_context_t *ctx;
    bool          initialized;
    bool          sky_dirty;
    bool          active_resources_ready;
    int           last_mode;
    uint32_t      probes_gen[VK_MAX_FRAMES_IN_FLIGHT];
    uint32_t      ext_mats_gen[VK_MAX_FRAMES_IN_FLIGHT];
    uint32_t      resource_generation;
    char          sky_name[MAX_QPATH];

    VkSampler     linear_repeat_sampler;
    VkSampler     linear_clamp_sampler;
    VkSampler     ibl_sampler;

    /* Always-valid 1x1 neutral fallbacks (zero VRAM bloat when r_pbr 0) */
    VkImage        flat_normal_img;
    VkDeviceMemory flat_normal_mem;
    VkImageView    flat_normal_view;

    VkImage        default_orm_img;
    VkDeviceMemory default_orm_mem;
    VkImageView    default_orm_view;

    VkImage        default_deluxe_img;
    VkDeviceMemory default_deluxe_mem;
    VkImageView    default_deluxe_view;

    VkImage        dummy_brdf_img;
    VkDeviceMemory dummy_brdf_mem;
    VkImageView    dummy_brdf_view;

    VkImage        dummy_ibl_img;
    VkDeviceMemory dummy_ibl_mem;
    VkImageView    dummy_ibl_view;

    VkImage        dummy_cookie_img;
    VkDeviceMemory dummy_cookie_mem;
    VkImageView    dummy_cookie_view;

    VkImage        dummy_liquid_atlas_img;
    VkDeviceMemory dummy_liquid_atlas_mem;
    VkImageView    dummy_liquid_atlas_view;

    VkImage        dummy_ripple_img;
    VkDeviceMemory dummy_ripple_mem;
    VkImageView    dummy_ripple_view;

    /* Procedural 4-layer mipmapped liquid atlas (lazy on r_liquid_quality > 0) */
    VkImage        liquid_atlas_img;
    VkDeviceMemory liquid_atlas_mem;
    VkImageView    liquid_atlas_view;

    /* Active PBR resources (allocated lazily when r_pbr > 0, freed on r_pbr 0) */
    VkImage        brdf_img;
    VkDeviceMemory brdf_mem;
    VkImageView    brdf_view;

    VkImage        ibl_img;
    VkDeviceMemory ibl_mem;
    VkImageView    ibl_view;

    /* REND-15: Lazy single-TMU cookie/gobo/IES 2D array atlas (0 B when off) */
    VkImage        cookie_img;
    VkDeviceMemory cookie_mem;
    VkImageView    cookie_view;
    uint32_t       cookie_gen;
    uint32_t       cookie_failed_gen;
    int            cookie_layers;

    VkBuffer       probes_buf[VK_MAX_FRAMES_IN_FLIGHT];
    VkDeviceMemory probes_mem[VK_MAX_FRAMES_IN_FLIGHT];
    void          *probes_mapped[VK_MAX_FRAMES_IN_FLIGHT];
    bool           ibl_upload_failed;
    bool           brdf_upload_failed;
    bool           liquid_atlas_upload_failed;

    /* Batched staging upload ring for PBR material textures during map registration */
    bool            batch_active;
    uint32_t        batch_depth;
    VkBuffer        batch_staging;
    VkDeviceMemory  batch_staging_mem;
    void           *batch_staging_mapped;
    VkDeviceSize    batch_staging_size;
    VkDeviceSize    batch_staging_used;
    VkCommandBuffer batch_cmd;
    uint32_t        batch_count;
} vk_pbr_state_t;

static vk_pbr_state_t vk_pbr;

static void vk_pbr_bump_generation(void)
{
    vk_pbr.resource_generation++;
    if (!vk_pbr.resource_generation) {
        vk_pbr.resource_generation = 1u;
    }
}

static uint16_t vk_pbr_float_to_half(float f)
{
    uint32_t x = 0;
    memcpy(&x, &f, sizeof(x));
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = (int32_t)((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = x & 0x7FFFFFu;
    if (exp <= 0) {
        if (exp < -10) {
            return (uint16_t)sign;
        }
        mant = (mant | 0x800000u) >> (1 - exp);
        return (uint16_t)(sign | ((mant + 0x1000u) >> 13));
    }
    if (exp >= 31) {
        return (uint16_t)(sign | 0x7BFFu);
    }
    uint32_t bits = ((uint32_t)exp << 10) + ((mant + 0x1000u) >> 13);
    if (bits > 0x7BFFu) {
        bits = 0x7BFFu;
    }
    return (uint16_t)(sign | bits);
}

static uint32_t vk_pbr_calc_mip_levels(int w, int h)
{
    uint32_t m = 1;
    int d = max(w, h);
    while (d > 1) {
        d >>= 1;
        m++;
    }
    return m;
}

static bool vk_pbr_begin_oneshot(VkCommandBuffer *out_cmd)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device || !vk_pbr.ctx->command_pool) {
        return false;
    }
    VkCommandBufferAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk_pbr.ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if (vkAllocateCommandBuffers(vk_pbr.ctx->device, &alloc_info, out_cmd) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vkBeginCommandBuffer(*out_cmd, &begin_info) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk_pbr.ctx->device, vk_pbr.ctx->command_pool, 1, out_cmd);
        *out_cmd = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static bool vk_pbr_end_oneshot(VkCommandBuffer cmd)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device || !cmd) {
        return false;
    }
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk_pbr.ctx->device, vk_pbr.ctx->command_pool, 1, &cmd);
        return false;
    }
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fence_info = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(vk_pbr.ctx->device, &fence_info, NULL, &fence) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk_pbr.ctx->device, vk_pbr.ctx->command_pool, 1, &cmd);
        return false;
    }
    VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    bool ok = (vkQueueSubmit(vk_pbr.ctx->graphics_queue, 1, &submit, fence) == VK_SUCCESS);
    if (ok) {
        vkWaitForFences(vk_pbr.ctx->device, 1, &fence, VK_TRUE, UINT64_MAX);
    }
    vkDestroyFence(vk_pbr.ctx->device, fence, NULL);
    vkFreeCommandBuffers(vk_pbr.ctx->device, vk_pbr.ctx->command_pool, 1, &cmd);
    return ok;
}

void VK_PBR_DestroyImage(VkImage *image, VkDeviceMemory *memory, VkImageView *view)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device) {
        if (view) *view = VK_NULL_HANDLE;
        if (image) *image = VK_NULL_HANDLE;
        if (memory) *memory = VK_NULL_HANDLE;
        return;
    }
    if (view && *view) {
        vkDestroyImageView(vk_pbr.ctx->device, *view, NULL);
        *view = VK_NULL_HANDLE;
    }
    if (image && *image) {
        VkImage handle = *image;
        vkDestroyImage(vk_pbr.ctx->device, handle, NULL);
        VK_Alloc_FreeImage(vk_pbr.ctx, handle);
        *image = VK_NULL_HANDLE;
    }
    if (memory) {
        *memory = VK_NULL_HANDLE;
    }
}

static bool vk_pbr_upload_image_2d_array(const void *pixels, int width, int height,
                                         int layers, VkFormat format, uint32_t bpp,
                                         bool generate_mips,
                                         VkImage *out_image, VkDeviceMemory *out_memory,
                                         VkImageView *out_view)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device || !pixels || width <= 0 || height <= 0 ||
        layers <= 0 || !out_image || !out_memory || !out_view) {
        return false;
    }
    *out_image = VK_NULL_HANDLE;
    *out_memory = VK_NULL_HANDLE;
    *out_view = VK_NULL_HANDLE;

    uint32_t mip_levels = generate_mips ? vk_pbr_calc_mip_levels(width, height) : 1u;
    if (mip_levels > 1u) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(vk_pbr.ctx->physical_device, format, &props);
        if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) ||
            !(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
            !(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
            mip_levels = 1u;
        }
    }

    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = { (uint32_t)width, (uint32_t)height, 1u },
        .mipLevels = mip_levels,
        .arrayLayers = (uint32_t)layers,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 (mip_levels > 1u ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImage(vk_pbr.ctx->device, &img_info, NULL, &img) != VK_SUCCESS) {
        return false;
    }
    if (!VK_Alloc_BindImageTracked(vk_pbr.ctx, img, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &mem, "pbr_2d_array")) {
        vkDestroyImage(vk_pbr.ctx->device, img, NULL);
        return false;
    }

    const VkDeviceSize byte_size =
        (VkDeviceSize)width * (VkDeviceSize)height * (VkDeviceSize)layers * (VkDeviceSize)bpp;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void *mapped = NULL;
    VkBufferCreateInfo buf_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = byte_size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(vk_pbr.ctx->device, &buf_info, NULL, &staging) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(vk_pbr.ctx, staging,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &staging_mem, &mapped, "pbr_2d_array_staging") ||
        !mapped) {
        if (staging) {
            vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
            VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
        }
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }
    memcpy(mapped, pixels, (size_t)byte_size);

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!vk_pbr_begin_oneshot(&cmd)) {
        vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
        VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }

    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels, 0, (uint32_t)layers },
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);

    VkBufferImageCopy region = {
        .bufferOffset = 0,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, (uint32_t)layers },
        .imageExtent = { (uint32_t)width, (uint32_t)height, 1u },
    };
    vkCmdCopyBufferToImage(cmd, staging, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    if (mip_levels > 1u) {
        int32_t mw = width;
        int32_t mh = height;
        for (uint32_t m = 1u; m < mip_levels; ++m) {
            VkImageMemoryBarrier src_b = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = img,
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m - 1u, 1u, 0, (uint32_t)layers },
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 0, NULL, 0, NULL, 1, &src_b);

            int32_t nw = max(1, mw >> 1);
            int32_t nh = max(1, mh >> 1);
            VkImageBlit blit = {
                .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m - 1u, 0, (uint32_t)layers },
                .srcOffsets = { { 0, 0, 0 }, { mw, mh, 1 } },
                .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, (uint32_t)layers },
                .dstOffsets = { { 0, 0, 0 }, { nw, nh, 1 } },
            };
            vkCmdBlitImage(cmd,
                           img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &blit, VK_FILTER_LINEAR);

            src_b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            src_b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            src_b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            src_b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                                 0, NULL, 0, NULL, 1, &src_b);
            mw = nw;
            mh = nh;
        }
        VkImageMemoryBarrier last_b = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = img,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mip_levels - 1u, 1u, 0, (uint32_t)layers },
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                             0, NULL, 0, NULL, 1, &last_b);
    } else {
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                             0, NULL, 0, NULL, 1, &barrier);
    }

    bool ok = vk_pbr_end_oneshot(cmd);
    vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
    VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
    if (!ok) {
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }

    VkImageViewCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        .format = format,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels, 0, (uint32_t)layers },
    };
    if (vkCreateImageView(vk_pbr.ctx->device, &vinfo, NULL, &view) != VK_SUCCESS) {
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }
    *out_image = img;
    *out_memory = mem;
    *out_view = view;
    return true;
}

#define VK_PBR_UPLOAD_BATCH_STAGING_BYTES (8u * 1024u * 1024u)

static bool vk_pbr_flush_batch_keep_active(void)
{
    if (!vk_pbr.batch_cmd || !vk_pbr.batch_count) {
        return true;
    }
    bool ok = vk_pbr_end_oneshot(vk_pbr.batch_cmd);
    vk_pbr.batch_cmd = VK_NULL_HANDLE;
    vk_pbr.batch_count = 0;
    vk_pbr.batch_staging_used = 0;
    return ok;
}

void VK_PBR_BeginUploadBatch(void)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device) {
        return;
    }
    vk_pbr.batch_depth++;
    vk_pbr.batch_active = true;
}

void VK_PBR_FlushUploadBatch(void)
{
    if (vk_pbr.batch_depth > 1u) {
        vk_pbr.batch_depth--;
        return;
    }
    (void)vk_pbr_flush_batch_keep_active();
    vk_pbr.batch_depth = 0;
    vk_pbr.batch_active = false;
}

static bool vk_pbr_ensure_batch_staging(void)
{
    if (vk_pbr.batch_staging && vk_pbr.batch_staging_mapped) {
        return true;
    }
    if (!vk_pbr.ctx || !vk_pbr.ctx->device) {
        return false;
    }
    VkBufferCreateInfo buf_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = VK_PBR_UPLOAD_BATCH_STAGING_BYTES,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(vk_pbr.ctx->device, &buf_info, NULL, &vk_pbr.batch_staging) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(vk_pbr.ctx, vk_pbr.batch_staging,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &vk_pbr.batch_staging_mem, &vk_pbr.batch_staging_mapped,
                                    "pbr_batch_staging") ||
        !vk_pbr.batch_staging_mapped) {
        if (vk_pbr.batch_staging) {
            vkDestroyBuffer(vk_pbr.ctx->device, vk_pbr.batch_staging, NULL);
            VK_Alloc_FreeBuffer(vk_pbr.ctx, vk_pbr.batch_staging);
            vk_pbr.batch_staging = VK_NULL_HANDLE;
            vk_pbr.batch_staging_mem = VK_NULL_HANDLE;
            vk_pbr.batch_staging_mapped = NULL;
        }
        return false;
    }
    vk_pbr.batch_staging_size = VK_PBR_UPLOAD_BATCH_STAGING_BYTES;
    vk_pbr.batch_staging_used = 0;
    return true;
}

bool VK_PBR_UploadImage2D(const void *pixels, int width, int height,
                          VkFormat format, uint32_t bpp, bool generate_mips,
                          VkImage *out_image, VkDeviceMemory *out_memory,
                          VkImageView *out_view)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device || !pixels || width <= 0 || height <= 0 ||
        !out_image || !out_memory || !out_view) {
        return false;
    }
    *out_image = VK_NULL_HANDLE;
    *out_memory = VK_NULL_HANDLE;
    *out_view = VK_NULL_HANDLE;

    uint32_t mip_levels = generate_mips ? vk_pbr_calc_mip_levels(width, height) : 1u;
    if (mip_levels > 1u) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(vk_pbr.ctx->physical_device, format, &props);
        if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) ||
            !(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
            !(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
            mip_levels = 1u;
        }
    }

    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = { (uint32_t)width, (uint32_t)height, 1u },
        .mipLevels = mip_levels,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 (mip_levels > 1u ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImage(vk_pbr.ctx->device, &img_info, NULL, &img) != VK_SUCCESS) {
        return false;
    }
    if (!VK_Alloc_BindImageTracked(vk_pbr.ctx, img, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &mem, "pbr_image")) {
        vkDestroyImage(vk_pbr.ctx->device, img, NULL);
        return false;
    }

    const VkDeviceSize byte_size = (VkDeviceSize)width * (VkDeviceSize)height * (VkDeviceSize)bpp;
    const VkDeviceSize aligned_size = (byte_size + 15u) & ~(VkDeviceSize)15u;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void *mapped = NULL;
    VkDeviceSize staging_offset = 0;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    bool using_batch = false;

    if (vk_pbr.batch_active && aligned_size <= VK_PBR_UPLOAD_BATCH_STAGING_BYTES &&
        vk_pbr_ensure_batch_staging()) {
        if (vk_pbr.batch_staging_used + aligned_size > vk_pbr.batch_staging_size) {
            if (!vk_pbr_flush_batch_keep_active()) {
                VK_PBR_DestroyImage(&img, &mem, &view);
                return false;
            }
        }
        if (!vk_pbr.batch_cmd) {
            if (!vk_pbr_begin_oneshot(&vk_pbr.batch_cmd)) {
                VK_PBR_DestroyImage(&img, &mem, &view);
                return false;
            }
        }
        staging = vk_pbr.batch_staging;
        staging_offset = vk_pbr.batch_staging_used;
        memcpy((byte *)vk_pbr.batch_staging_mapped + staging_offset, pixels, (size_t)byte_size);
        vk_pbr.batch_staging_used += aligned_size;
        vk_pbr.batch_count++;
        cmd = vk_pbr.batch_cmd;
        using_batch = true;
    } else {
        VkBufferCreateInfo buf_info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = byte_size,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (vkCreateBuffer(vk_pbr.ctx->device, &buf_info, NULL, &staging) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(vk_pbr.ctx, staging,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        &staging_mem, &mapped, "pbr_staging") ||
            !mapped) {
            if (staging) {
                vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
                VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
            }
            VK_PBR_DestroyImage(&img, &mem, &view);
            return false;
        }
        memcpy(mapped, pixels, (size_t)byte_size);

        if (!vk_pbr_begin_oneshot(&cmd)) {
            vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
            VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
            VK_PBR_DestroyImage(&img, &mem, &view);
            return false;
        }
    }

    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels, 0, 1 },
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);

    VkBufferImageCopy region = {
        .bufferOffset = staging_offset,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { (uint32_t)width, (uint32_t)height, 1u },
    };
    vkCmdCopyBufferToImage(cmd, staging, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    int32_t mip_w = width;
    int32_t mip_h = height;
    for (uint32_t m = 1; m < mip_levels; ++m) {
        barrier.subresourceRange.baseMipLevel = m - 1;
        barrier.subresourceRange.levelCount = 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, NULL, 0, NULL, 1, &barrier);

        int32_t next_w = max(mip_w >> 1, 1);
        int32_t next_h = max(mip_h >> 1, 1);
        VkImageBlit blit = {
            .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1 },
            .srcOffsets = { { 0, 0, 0 }, { mip_w, mip_h, 1 } },
            .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1 },
            .dstOffsets = { { 0, 0, 0 }, { next_w, next_h, 1 } },
        };
        vkCmdBlitImage(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);

        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, NULL, 0, NULL, 1, &barrier);
        mip_w = next_w;
        mip_h = next_h;
    }

    barrier.subresourceRange.baseMipLevel = mip_levels - 1;
    barrier.subresourceRange.levelCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);

    if (!using_batch) {
        bool ok = vk_pbr_end_oneshot(cmd);
        vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
        VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
        if (!ok) {
            VK_PBR_DestroyImage(&img, &mem, &view);
            return false;
        }
    }

    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels, 0, 1 },
    };
    if (vkCreateImageView(vk_pbr.ctx->device, &view_info, NULL, &view) != VK_SUCCESS) {
        if (using_batch) {
            (void)vk_pbr_flush_batch_keep_active();
        }
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }

    *out_image = img;
    *out_memory = mem;
    *out_view = view;
    return true;
}

static bool vk_pbr_upload_mip_chain_rgba16f(const float *rgba_floats, int base_w, int base_h,
                                            int mips, VkImage *out_img,
                                            VkDeviceMemory *out_mem, VkImageView *out_view)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device || !rgba_floats || base_w <= 0 || base_h <= 0 || mips <= 0) {
        return false;
    }
    size_t total_floats = R_IBL_CalcEnvMipFloats(base_w, base_h, mips);
    uint16_t *half_buf = (uint16_t *)malloc(total_floats * sizeof(uint16_t));
    if (!half_buf) {
        return false;
    }
    for (size_t i = 0; i < total_floats; ++i) {
        half_buf[i] = vk_pbr_float_to_half(rgba_floats[i]);
    }

    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { (uint32_t)base_w, (uint32_t)base_h, 1u },
        .mipLevels = (uint32_t)mips,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImage(vk_pbr.ctx->device, &img_info, NULL, &img) != VK_SUCCESS ||
        !VK_Alloc_BindImageTracked(vk_pbr.ctx, img, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &mem, "pbr_ibl_env")) {
        if (img) vkDestroyImage(vk_pbr.ctx->device, img, NULL);
        free(half_buf);
        return false;
    }

    VkDeviceSize byte_size = (VkDeviceSize)total_floats * sizeof(uint16_t);
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void *mapped = NULL;
    VkBufferCreateInfo buf_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = byte_size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(vk_pbr.ctx->device, &buf_info, NULL, &staging) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(vk_pbr.ctx, staging,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &staging_mem, &mapped, "pbr_ibl_staging") ||
        !mapped) {
        if (staging) {
            vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
            VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
        }
        VK_PBR_DestroyImage(&img, &mem, &view);
        free(half_buf);
        return false;
    }
    memcpy(mapped, half_buf, (size_t)byte_size);
    free(half_buf);

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!vk_pbr_begin_oneshot(&cmd)) {
        vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
        VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }

    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)mips, 0, 1 },
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);

    VkDeviceSize offset = 0;
    int w = base_w, h = base_h;
    for (int m = 0; m < mips; ++m) {
        VkBufferImageCopy region = {
            .bufferOffset = offset,
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)m, 0, 1 },
            .imageExtent = { (uint32_t)w, (uint32_t)h, 1u },
        };
        vkCmdCopyBufferToImage(cmd, staging, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        offset += (VkDeviceSize)w * (VkDeviceSize)h * 8u;
        w = max(w >> 1, 1);
        h = max(h >> 1, 1);
    }

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);

    bool ok = vk_pbr_end_oneshot(cmd);
    vkDestroyBuffer(vk_pbr.ctx->device, staging, NULL);
    VK_Alloc_FreeBuffer(vk_pbr.ctx, staging);
    if (!ok) {
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }

    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)mips, 0, 1 },
    };
    if (vkCreateImageView(vk_pbr.ctx->device, &view_info, NULL, &view) != VK_SUCCESS) {
        VK_PBR_DestroyImage(&img, &mem, &view);
        return false;
    }

    *out_img = img;
    *out_mem = mem;
    *out_view = view;
    return true;
}

static bool vk_pbr_decode_vfs_rgba(const char *path, int *out_w, int *out_h, byte **out_rgba)
{
    if (!path || !path[0] || !out_w || !out_h || !out_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;
    byte *raw = NULL;
    int len = FS_LoadFile(path, (void **)&raw);
    if (len <= 0 || !raw) {
        return false;
    }
    const char *ext = COM_FileExtension(path);
    bool ok = R_ImageCodec_DecodeMemoryMalloc(raw, (size_t)len, ext,
                                              out_w, out_h, out_rgba, NULL);
    FS_FreeFile(raw);
    return ok;
}

static void vk_pbr_ensure_brdf_lut(void)
{
    if (vk_pbr.brdf_view || vk_pbr.brdf_upload_failed) {
        return;
    }
    const int sz = R_PBR_BRDF_LUT_SIZE;
    float *lut = (float *)malloc((size_t)sz * (size_t)sz * 4u * sizeof(float));
    uint16_t *half_lut = (uint16_t *)malloc((size_t)sz * (size_t)sz * 4u * sizeof(uint16_t));
    if (lut && half_lut) {
        R_IBL_GenerateBrdfLut(sz, lut);
        R_BlueNoise_PackIntoBrdfLut(lut, sz);
        for (int i = 0; i < sz * sz * 4; ++i) {
            half_lut[i] = vk_pbr_float_to_half(lut[i]);
        }
        if (VK_PBR_UploadImage2D(half_lut, sz, sz, VK_FORMAT_R16G16B16A16_SFLOAT, 8u, false,
                                 &vk_pbr.brdf_img, &vk_pbr.brdf_mem, &vk_pbr.brdf_view)) {
            vk_pbr_bump_generation();
        } else {
            vk_pbr.brdf_upload_failed = true;
        }
    } else {
        vk_pbr.brdf_upload_failed = true;
    }
    free(lut);
    free(half_lut);
}

static void vk_pbr_rebuild_sky_ibl(void)
{
    static const char *const suf[6] = { "rt", "bk", "lf", "ft", "up", "dn" };
    static const struct { const char *ext; uint32_t bit; } exts[5] = {
        { "ktx2", FS_EXT_BIT_KTX2 },
        { "dds",  FS_EXT_BIT_DDS  },
        { "png",  FS_EXT_BIT_PNG  },
        { "tga",  FS_EXT_BIT_TGA  },
        { "pcx",  FS_EXT_BIT_PCX  },
    };
    byte *faces[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
    int fw[6] = { 0, 0, 0, 0, 0, 0 };
    int fh[6] = { 0, 0, 0, 0, 0, 0 };
    bool any_face = false;

    if (vk_pbr.sky_name[0] && Q_stricmp(vk_pbr.sky_name, "classic")) {
        char stem[MAX_QPATH];
        char path[MAX_QPATH];
        for (int i = 0; i < 6; ++i) {
            if (Q_snprintf(stem, sizeof(stem), "env/%s%s", vk_pbr.sky_name, suf[i]) >= sizeof(stem)) {
                continue;
            }
            uint32_t mask = FS_QueryStemExts(stem, FS_TYPE_ANY);
            for (size_t e = 0; e < q_countof(exts); ++e) {
                if (!(mask & exts[e].bit)) {
                    continue;
                }
                if (Q_snprintf(path, sizeof(path), "%s.%s", stem, exts[e].ext) >= sizeof(path)) {
                    continue;
                }
                if (vk_pbr_decode_vfs_rgba(path, &fw[i], &fh[i], &faces[i])) {
                    any_face = true;
                    break;
                }
            }
        }
    }

    const int ew = R_PBR_IBL_ENV_WIDTH;
    const int eh = R_PBR_IBL_ENV_HEIGHT;
    const int mips = R_PBR_IBL_MIP_COUNT;
    size_t total_floats = R_IBL_CalcEnvMipFloats(ew, eh, mips);
    float *env_data = (float *)malloc(total_floats * sizeof(float));
    if (env_data) {
        const byte *const face_ptrs[6] = {
            faces[0], faces[1], faces[2], faces[3], faces[4], faces[5]
        };
        R_IBL_GenerateEnvFromSkybox(any_face ? face_ptrs : NULL, fw, fh,
                                    ew, eh, mips, env_data, NULL);

        if (vk_pbr.ibl_view && vk_pbr.ctx && vk_pbr.ctx->device) {
            vkDeviceWaitIdle(vk_pbr.ctx->device);
            VK_PBR_DestroyImage(&vk_pbr.ibl_img, &vk_pbr.ibl_mem, &vk_pbr.ibl_view);
            /* Bump immediately so descriptors never retain a destroyed view on upload failure. */
            vk_pbr_bump_generation();
        }
        if (vk_pbr_upload_mip_chain_rgba16f(env_data, ew, eh, mips,
                                            &vk_pbr.ibl_img, &vk_pbr.ibl_mem, &vk_pbr.ibl_view)) {
            vk_pbr.ibl_upload_failed = false;
            vk_pbr_bump_generation();
        } else {
            vk_pbr.ibl_upload_failed = true;
        }
        free(env_data);
    } else {
        vk_pbr.ibl_upload_failed = true;
    }

    for (int i = 0; i < 6; ++i) {
        free(faces[i]);
    }

    R_Material_SetSkyIblValid(any_face && vk_pbr.ibl_view != VK_NULL_HANDLE);
    vk_pbr.sky_dirty = false;
}

void VK_PBR_UpdateSkyIblFromFaces(const byte *const faces_rgba[6],
                                  const int face_w[6],
                                  const int face_h[6])
{
    if (!vk_pbr.initialized || !vk_pbr.ctx || !vk_pbr.ctx->device || !faces_rgba) {
        return;
    }
    const int ew = R_PBR_IBL_ENV_WIDTH;
    const int eh = R_PBR_IBL_ENV_HEIGHT;
    const int mips = R_PBR_IBL_MIP_COUNT;
    size_t total_floats = R_IBL_CalcEnvMipFloats(ew, eh, mips);
    float *env_data = (float *)malloc(total_floats * sizeof(float));
    if (!env_data) {
        return;
    }

    R_IBL_GenerateEnvFromSkybox(faces_rgba, face_w, face_h,
                                ew, eh, mips, env_data, NULL);

    if (vk_pbr.ibl_view) {
        vkDeviceWaitIdle(vk_pbr.ctx->device);
        VK_PBR_DestroyImage(&vk_pbr.ibl_img, &vk_pbr.ibl_mem, &vk_pbr.ibl_view);
        vk_pbr_bump_generation();
    }
    if (vk_pbr_upload_mip_chain_rgba16f(env_data, ew, eh, mips,
                                        &vk_pbr.ibl_img, &vk_pbr.ibl_mem, &vk_pbr.ibl_view)) {
        vk_pbr.ibl_upload_failed = false;
        vk_pbr.sky_dirty = false;
        vk_pbr_bump_generation();
        R_Material_SetSkyIblValid(true);
    } else {
        vk_pbr.ibl_upload_failed = true;
    }
    free(env_data);
}

static void vk_pbr_release_active_resources(void)
{
    if (!vk_pbr.ctx || !vk_pbr.ctx->device) {
        return;
    }
    if (vk_pbr.brdf_view || vk_pbr.ibl_view) {
        vkDeviceWaitIdle(vk_pbr.ctx->device);
        VK_PBR_DestroyImage(&vk_pbr.brdf_img, &vk_pbr.brdf_mem, &vk_pbr.brdf_view);
        VK_PBR_DestroyImage(&vk_pbr.ibl_img, &vk_pbr.ibl_mem, &vk_pbr.ibl_view);
        vk_pbr_bump_generation();
    }
    vk_pbr.active_resources_ready = false;
    vk_pbr.sky_dirty = true;
    vk_pbr.ibl_upload_failed = false;
    vk_pbr.brdf_upload_failed = false;
    memset(vk_pbr.probes_gen, 0, sizeof(vk_pbr.probes_gen));
    memset(vk_pbr.ext_mats_gen, 0, sizeof(vk_pbr.ext_mats_gen));
    R_Material_SetSkyIblValid(false);
}

static bool vk_pbr_init_dummy_textures(vk_context_t *ctx)
{
    static const byte flat_norm[4]    = { 128, 128, 255, 128 };
    static const byte def_orm[4]      = { 255, 217, 0, 0 }; /* A=0 -> pbr_mat_mask=0 */
    static const byte def_deluxe[4]   = { 128, 128, 255, 0 };
    static const byte white_cookie[4] = { 255, 255, 255, 255 };
    static const byte dummy_liq_atlas[R_LIQUID_ATLAS_LAYERS * 4] = {
        128, 128, 255, 128,
        0,   128, 128, 255,
        0,   0,   128, 128,
        128, 128, 128, 128,
    };
    static const byte dummy_ripple[4] = { 128, 128, 128, 0 };
    uint16_t dummy_half[4] = {
        vk_pbr_float_to_half(0.5f), vk_pbr_float_to_half(0.0f),
        vk_pbr_float_to_half(0.0f), vk_pbr_float_to_half(1.0f)
    };

    typedef struct {
        const void     *pixels;
        uint32_t        bytes;
        uint32_t        layers;
        VkFormat        format;
        VkImageViewType view_type;
        VkImage        *img;
        VkDeviceMemory *mem;
        VkImageView    *view;
        const char     *tag;
    } dummy_spec_t;

    const dummy_spec_t specs[8] = {
        { flat_norm,       4u,                          1u,                    VK_FORMAT_R8G8B8A8_UNORM,      VK_IMAGE_VIEW_TYPE_2D,       &vk_pbr.flat_normal_img,        &vk_pbr.flat_normal_mem,        &vk_pbr.flat_normal_view,        "pbr_dummy_normal" },
        { def_orm,         4u,                          1u,                    VK_FORMAT_R8G8B8A8_UNORM,      VK_IMAGE_VIEW_TYPE_2D,       &vk_pbr.default_orm_img,        &vk_pbr.default_orm_mem,        &vk_pbr.default_orm_view,        "pbr_dummy_orm" },
        { def_deluxe,      4u,                          1u,                    VK_FORMAT_R8G8B8A8_UNORM,      VK_IMAGE_VIEW_TYPE_2D,       &vk_pbr.default_deluxe_img,     &vk_pbr.default_deluxe_mem,     &vk_pbr.default_deluxe_view,     "pbr_dummy_deluxe" },
        { dummy_half,      8u,                          1u,                    VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,       &vk_pbr.dummy_brdf_img,         &vk_pbr.dummy_brdf_mem,         &vk_pbr.dummy_brdf_view,         "pbr_dummy_brdf" },
        { dummy_half,      8u,                          1u,                    VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,       &vk_pbr.dummy_ibl_img,          &vk_pbr.dummy_ibl_mem,          &vk_pbr.dummy_ibl_view,          "pbr_dummy_ibl" },
        { white_cookie,    4u,                          1u,                    VK_FORMAT_R8G8B8A8_UNORM,      VK_IMAGE_VIEW_TYPE_2D_ARRAY, &vk_pbr.dummy_cookie_img,       &vk_pbr.dummy_cookie_mem,       &vk_pbr.dummy_cookie_view,       "pbr_dummy_cookie" },
        { dummy_liq_atlas, R_LIQUID_ATLAS_LAYERS * 4u,  R_LIQUID_ATLAS_LAYERS, VK_FORMAT_R8G8B8A8_UNORM,      VK_IMAGE_VIEW_TYPE_2D_ARRAY, &vk_pbr.dummy_liquid_atlas_img, &vk_pbr.dummy_liquid_atlas_mem, &vk_pbr.dummy_liquid_atlas_view, "pbr_dummy_liquid_atlas" },
        { dummy_ripple,    4u,                          1u,                    VK_FORMAT_R8G8B8A8_UNORM,      VK_IMAGE_VIEW_TYPE_2D,       &vk_pbr.dummy_ripple_img,       &vk_pbr.dummy_ripple_mem,       &vk_pbr.dummy_ripple_view,       "pbr_dummy_ripple" },
    };

    /* Single staging buffer (32-byte stride per entry) + single submit for all 8 dummies. */
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void *staging_map = NULL;
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = q_countof(specs) * 32u,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &bci, NULL, &staging) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(ctx, staging,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &staging_mem, &staging_map, "pbr_dummy_staging") ||
        !staging_map) {
        if (staging) {
            vkDestroyBuffer(ctx->device, staging, NULL);
            VK_Alloc_FreeBuffer(ctx, staging);
        }
        return false;
    }

    for (size_t i = 0; i < q_countof(specs); ++i) {
        const dummy_spec_t *s = &specs[i];
        memcpy((byte *)staging_map + i * 32u, s->pixels, s->bytes);

        VkImageCreateInfo img_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = s->format,
            .extent = { 1u, 1u, 1u },
            .mipLevels = 1u,
            .arrayLayers = s->layers,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        if (vkCreateImage(ctx->device, &img_info, NULL, s->img) != VK_SUCCESS ||
            !VK_Alloc_BindImageTracked(ctx, *s->img, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                       s->mem, s->tag)) {
            vkDestroyBuffer(ctx->device, staging, NULL);
            VK_Alloc_FreeBuffer(ctx, staging);
            return false;
        }
        VkImageViewCreateInfo view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = *s->img,
            .viewType = s->view_type,
            .format = s->format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, s->layers },
        };
        if (vkCreateImageView(ctx->device, &view_info, NULL, s->view) != VK_SUCCESS) {
            vkDestroyBuffer(ctx->device, staging, NULL);
            VK_Alloc_FreeBuffer(ctx, staging);
            return false;
        }
    }

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!vk_pbr_begin_oneshot(&cmd)) {
        vkDestroyBuffer(ctx->device, staging, NULL);
        VK_Alloc_FreeBuffer(ctx, staging);
        return false;
    }

    VkImageMemoryBarrier pre[8];
    VkImageMemoryBarrier post[8];
    for (size_t i = 0; i < q_countof(specs); ++i) {
        pre[i] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = *specs[i].img,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, specs[i].layers },
        };
        post[i] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = *specs[i].img,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, specs[i].layers },
        };
    }

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, q_countof(pre), pre);
    for (size_t i = 0; i < q_countof(specs); ++i) {
        VkBufferImageCopy reg = {
            .bufferOffset = (VkDeviceSize)(i * 32u),
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, specs[i].layers },
            .imageExtent = { 1u, 1u, 1u },
        };
        vkCmdCopyBufferToImage(cmd, staging, *specs[i].img,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, q_countof(post), post);

    bool ok = vk_pbr_end_oneshot(cmd);
    vkDestroyBuffer(ctx->device, staging, NULL);
    VK_Alloc_FreeBuffer(ctx, staging);
    return ok;
}

bool VK_PBR_Init(vk_context_t *ctx)
{
    memset(&vk_pbr, 0, sizeof(vk_pbr));
    if (!ctx || !ctx->device) {
        return false;
    }
    vk_pbr.ctx = ctx;
    vk_pbr.resource_generation = 1u;
    vk_pbr.sky_dirty = true;

    VkSamplerCreateInfo sinfo = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .maxLod = 16.0f,
    };
    if (vkCreateSampler(ctx->device, &sinfo, NULL, &vk_pbr.linear_repeat_sampler) != VK_SUCCESS) {
        goto fail;
    }
    sinfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sinfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sinfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(ctx->device, &sinfo, NULL, &vk_pbr.linear_clamp_sampler) != VK_SUCCESS) {
        goto fail;
    }
    sinfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sinfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sinfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sinfo.maxLod = (float)(R_PBR_IBL_MIP_COUNT - 1);
    if (vkCreateSampler(ctx->device, &sinfo, NULL, &vk_pbr.ibl_sampler) != VK_SUCCESS) {
        goto fail;
    }

    if (!vk_pbr_init_dummy_textures(ctx)) {
        goto fail;
    }

    VkBufferCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = sizeof(vk_pbr_probes_ssbo_t),
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    for (uint32_t fi = 0; fi < VK_MAX_FRAMES_IN_FLIGHT; ++fi) {
        if (vkCreateBuffer(ctx->device, &pinfo, NULL, &vk_pbr.probes_buf[fi]) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(ctx, vk_pbr.probes_buf[fi],
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        &vk_pbr.probes_mem[fi], &vk_pbr.probes_mapped[fi],
                                        "pbr_probes") ||
            !vk_pbr.probes_mapped[fi]) {
            goto fail;
        }
        memset(vk_pbr.probes_mapped[fi], 0, sizeof(vk_pbr_probes_ssbo_t));
    }

    vk_pbr.initialized = true;
    return true;

fail:
    VK_PBR_Shutdown(ctx);
    return false;
}

void VK_PBR_Shutdown(vk_context_t *ctx)
{
    vk_context_t *c = ctx ? ctx : vk_pbr.ctx;
    vk_pbr.batch_depth = 0;
    VK_PBR_FlushUploadBatch();
    if (c && c->device) {
        if (vk_pbr.batch_staging) {
            vkDestroyBuffer(c->device, vk_pbr.batch_staging, NULL);
            VK_Alloc_FreeBuffer(c, vk_pbr.batch_staging);
            vk_pbr.batch_staging = VK_NULL_HANDLE;
            vk_pbr.batch_staging_mem = VK_NULL_HANDLE;
            vk_pbr.batch_staging_mapped = NULL;
            vk_pbr.batch_staging_size = 0;
            vk_pbr.batch_staging_used = 0;
        }
        VK_PBR_DestroyImage(&vk_pbr.brdf_img, &vk_pbr.brdf_mem, &vk_pbr.brdf_view);
        VK_PBR_DestroyImage(&vk_pbr.ibl_img, &vk_pbr.ibl_mem, &vk_pbr.ibl_view);
        VK_PBR_DestroyImage(&vk_pbr.cookie_img, &vk_pbr.cookie_mem, &vk_pbr.cookie_view);
        VK_PBR_DestroyImage(&vk_pbr.liquid_atlas_img, &vk_pbr.liquid_atlas_mem, &vk_pbr.liquid_atlas_view);
        VK_PBR_DestroyImage(&vk_pbr.flat_normal_img, &vk_pbr.flat_normal_mem, &vk_pbr.flat_normal_view);
        VK_PBR_DestroyImage(&vk_pbr.default_orm_img, &vk_pbr.default_orm_mem, &vk_pbr.default_orm_view);
        VK_PBR_DestroyImage(&vk_pbr.default_deluxe_img, &vk_pbr.default_deluxe_mem, &vk_pbr.default_deluxe_view);
        VK_PBR_DestroyImage(&vk_pbr.dummy_brdf_img, &vk_pbr.dummy_brdf_mem, &vk_pbr.dummy_brdf_view);
        VK_PBR_DestroyImage(&vk_pbr.dummy_ibl_img, &vk_pbr.dummy_ibl_mem, &vk_pbr.dummy_ibl_view);
        VK_PBR_DestroyImage(&vk_pbr.dummy_cookie_img, &vk_pbr.dummy_cookie_mem, &vk_pbr.dummy_cookie_view);
        VK_PBR_DestroyImage(&vk_pbr.dummy_liquid_atlas_img, &vk_pbr.dummy_liquid_atlas_mem, &vk_pbr.dummy_liquid_atlas_view);
        VK_PBR_DestroyImage(&vk_pbr.dummy_ripple_img, &vk_pbr.dummy_ripple_mem, &vk_pbr.dummy_ripple_view);
        for (uint32_t fi = 0; fi < VK_MAX_FRAMES_IN_FLIGHT; ++fi) {
            if (vk_pbr.probes_buf[fi]) {
                vkDestroyBuffer(c->device, vk_pbr.probes_buf[fi], NULL);
                VK_Alloc_FreeBuffer(c, vk_pbr.probes_buf[fi]);
                vk_pbr.probes_buf[fi] = VK_NULL_HANDLE;
                vk_pbr.probes_mem[fi] = VK_NULL_HANDLE;
                vk_pbr.probes_mapped[fi] = NULL;
            }
        }
        if (vk_pbr.linear_repeat_sampler) vkDestroySampler(c->device, vk_pbr.linear_repeat_sampler, NULL);
        if (vk_pbr.linear_clamp_sampler)  vkDestroySampler(c->device, vk_pbr.linear_clamp_sampler, NULL);
        if (vk_pbr.ibl_sampler)           vkDestroySampler(c->device, vk_pbr.ibl_sampler, NULL);
    }
    memset(&vk_pbr, 0, sizeof(vk_pbr));
}

void VK_PBR_OnSkyChanged(const char *sky_name)
{
    if (!sky_name) {
        sky_name = "";
    }
    if (Q_stricmp(vk_pbr.sky_name, sky_name) != 0) {
        Q_strlcpy(vk_pbr.sky_name, sky_name, sizeof(vk_pbr.sky_name));
        vk_pbr.sky_dirty = true;
        vk_pbr.ibl_upload_failed = false;
    }
}

void VK_PBR_BeginFrame(float time_sec)
{
    if (!vk_pbr.initialized) {
        return;
    }
    r_pbr_frame_params_t p;
    R_Material_GetFrameParams(&p);

    r_rend18_params_t r18p;
    R_BlueNoise_GetParams(&r18p);
    const float r18_frame_phase =
        fmodf((float)(r18p.frame_index & 1023u) * 0.61803398875f, 1.0f);
    const float r18_shadow_fx[4] = {
        r18p.vogel_pcf ? (float)r18p.vogel_taps : 0.0f,
        r18_frame_phase,
        (vk_pbr.brdf_view != VK_NULL_HANDLE) ? 1.0f : 0.0f,
        r18p.cutout_density
    };

    /* REND-15: Synchronize lazy single-TMU cookie/gobo/IES 2D array atlas (0 B when off). */
    r_light_cookies_params_t r15_cp;
    R_LightCookies_GetParams(&r15_cp);
    const bool want_cookies = R_LightCookies_IsAtlasActive();
    if (!want_cookies) {
        if (vk_pbr.cookie_img) {
            if (vk_pbr.ctx && vk_pbr.ctx->device) {
                vkDeviceWaitIdle(vk_pbr.ctx->device);
            }
            VK_PBR_DestroyImage(&vk_pbr.cookie_img, &vk_pbr.cookie_mem, &vk_pbr.cookie_view);
            vk_pbr.cookie_gen = 0;
            vk_pbr.cookie_layers = 0;
            vk_pbr_bump_generation();
        }
        vk_pbr.cookie_failed_gen = 0;
    } else {
        int cdim = 0, clayers = 0;
        uint32_t cgen = 0;
        const byte *crgba = R_LightCookies_GetAtlasRgba(&cdim, &clayers, &cgen);
        if (crgba && cdim > 0 && clayers > 0 &&
            vk_pbr.cookie_failed_gen != cgen &&
            (!vk_pbr.cookie_view || vk_pbr.cookie_gen != cgen || vk_pbr.cookie_layers != clayers)) {
            const bool had_old = (vk_pbr.cookie_img != VK_NULL_HANDLE ||
                                  vk_pbr.cookie_view != VK_NULL_HANDLE);
            if (had_old) {
                if (vk_pbr.ctx && vk_pbr.ctx->device) {
                    vkDeviceWaitIdle(vk_pbr.ctx->device);
                }
                VK_PBR_DestroyImage(&vk_pbr.cookie_img, &vk_pbr.cookie_mem, &vk_pbr.cookie_view);
                vk_pbr.cookie_gen = 0;
                vk_pbr.cookie_layers = 0;
                /* Bump immediately so descriptors rebind dummy_cookie_view if upload fails. */
                vk_pbr_bump_generation();
            }
            if (vk_pbr_upload_image_2d_array(crgba, cdim, cdim, clayers,
                                             VK_FORMAT_R8G8B8A8_UNORM, 4u, false,
                                             &vk_pbr.cookie_img, &vk_pbr.cookie_mem,
                                             &vk_pbr.cookie_view)) {
                vk_pbr.cookie_gen = cgen;
                vk_pbr.cookie_layers = clayers;
                vk_pbr.cookie_failed_gen = 0;
                vk_pbr_bump_generation();
            } else {
                vk_pbr.cookie_failed_gen = cgen;
            }
        }
    }

    /* Lazily upload deterministic 4-layer mipmapped procedural liquid atlas. */
    if (R_Liquids_GetQuality() <= 0) {
        vk_pbr.liquid_atlas_upload_failed = false;
    } else if (!vk_pbr.liquid_atlas_view && !vk_pbr.liquid_atlas_upload_failed) {
        int ldim = 0, llayers = 0;
        const byte *lrgba = R_Liquids_GetProceduralAtlasRgba(&ldim, &llayers);
        if (lrgba && ldim > 0 && llayers > 0) {
            if (vk_pbr_upload_image_2d_array(lrgba, ldim, ldim, llayers,
                                             VK_FORMAT_R8G8B8A8_UNORM, 4u, true,
                                             &vk_pbr.liquid_atlas_img, &vk_pbr.liquid_atlas_mem,
                                             &vk_pbr.liquid_atlas_view)) {
                vk_pbr_bump_generation();
            } else {
                vk_pbr.liquid_atlas_upload_failed = true;
            }
        }
    }
    const float r15_cookies[4] = {
        vk_pbr.cookie_view ? 1.0f : 0.0f,
        (float)vk_pbr.cookie_layers,
        time_sec,
        r15_cp.coronas_enabled ? 1.0f : 0.0f
    };
    r_ssr_frame_params_t ssr_p;
    R_SSR_GetFrameParams(vk_pbr.ctx ? vk_pbr.ctx->hw_caps.effective_tier : 1, &ssr_p);
    const float r14_ssr[4] = {
        (float)ssr_p.ssr_effective,
        ssr_p.ssr_max_roughness,
        ssr_p.ssr_thickness,
        0.0f
    };

    if (p.pbr_mode <= R_PBR_MODE_OFF) {
        const bool want_liquid_ibl = R_Liquids_WantsIBL();
        if (vk_pbr.last_mode > R_PBR_MODE_OFF) {
            if (want_liquid_ibl) {
                if (vk_pbr.brdf_view && vk_pbr.ctx && vk_pbr.ctx->device) {
                    vkDeviceWaitIdle(vk_pbr.ctx->device);
                    VK_PBR_DestroyImage(&vk_pbr.brdf_img, &vk_pbr.brdf_mem, &vk_pbr.brdf_view);
                    vk_pbr_bump_generation();
                }
                vk_pbr.active_resources_ready = false;
                vk_pbr.brdf_upload_failed = false;
                memset(vk_pbr.ext_mats_gen, 0, sizeof(vk_pbr.ext_mats_gen));
            } else {
                vk_pbr_release_active_resources();
            }
            VK_UI_ReleaseAllPbrMaterials();
        } else if (!want_liquid_ibl && vk_pbr.ibl_view) {
            vk_pbr_release_active_resources();
        }
        vk_pbr.last_mode = R_PBR_MODE_OFF;
        float r10_pbr_off[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        float r10_pbr2_off[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        if (want_liquid_ibl) {
            if (vk_pbr.sky_dirty || (!vk_pbr.ibl_view && !vk_pbr.ibl_upload_failed)) {
                vk_pbr_rebuild_sky_ibl();
            }
            const uint32_t pslot = vk_pbr.ctx
                ? (vk_pbr.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT) : 0u;
            const r_pbr_probe_set_t *probes = R_Material_GetProbes();
            if (vk_pbr.probes_mapped[pslot] && probes &&
                probes->generation != vk_pbr.probes_gen[pslot]) {
                vk_pbr_probes_ssbo_t *dst = (vk_pbr_probes_ssbo_t *)vk_pbr.probes_mapped[pslot];
                memset(dst, 0, sizeof(*dst));
                dst->header[0] = (float)probes->count;
                dst->header[1] = probes->has_deluxemap ? 1.0f : 0.0f;
                if (probes->count > 0) {
                    memcpy(dst->probes, probes->probes,
                           (size_t)probes->count * sizeof(r_pbr_probe_gpu_t));
                }
                vk_pbr.probes_gen[pslot] = probes->generation;
                vk_pbr.ext_mats_gen[pslot] = 0;
            }
            r10_pbr_off[2] = p.ibl_strength;
            r10_pbr2_off[2] = p.probes_enabled ? 1.0f : 0.0f;
        }
        const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        const float r18_no_pbr[4] = {
            r18_shadow_fx[0], r18_shadow_fx[1], 0.0f, r18_shadow_fx[3]
        };
        VK_Shadow_SetPbrParams(r10_pbr_off, r10_pbr2_off);
        VK_Shadow_SetPbrExtParams(zero, r18_no_pbr, r15_cookies, r14_ssr);
        return;
    }

    const bool mode_changed = (vk_pbr.last_mode != p.pbr_mode);
    if (mode_changed) {
        if (vk_pbr.ctx && vk_pbr.ctx->device) {
            vkDeviceWaitIdle(vk_pbr.ctx->device);
        }
        if (vk_pbr.last_mode > R_PBR_MODE_OFF) {
            VK_UI_ReleaseAllPbrMaterials();
        }
        memset(vk_pbr.ext_mats_gen, 0, sizeof(vk_pbr.ext_mats_gen));
        vk_pbr.last_mode = p.pbr_mode;
    }

    vk_pbr_ensure_brdf_lut();
    if (vk_pbr.sky_dirty || (!vk_pbr.ibl_view && !vk_pbr.ibl_upload_failed)) {
        vk_pbr_rebuild_sky_ibl();
    }
    vk_pbr.active_resources_ready = true;

    if (mode_changed) {
        VK_UI_EnsureAllActiveMaterialsPbr();
    }

    const uint32_t pslot = vk_pbr.ctx
        ? (vk_pbr.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT) : 0u;
    const r_pbr_probe_set_t *probes = R_Material_GetProbes();
    if (vk_pbr.probes_mapped[pslot] && probes) {
        const bool probes_dirty = (probes->generation != vk_pbr.probes_gen[pslot]);
        static r_pbr_ext_mat_table_t ext_copy;
        if (R_Material_CopyExtTableIfChanged(vk_pbr.ext_mats_gen[pslot], probes_dirty, &ext_copy)) {
            vk_pbr_probes_ssbo_t *dst = (vk_pbr_probes_ssbo_t *)vk_pbr.probes_mapped[pslot];
            memset(dst, 0, sizeof(*dst));
            dst->header[0] = (float)probes->count;
            dst->header[1] = probes->has_deluxemap ? 1.0f : 0.0f;
            dst->header[2] = (float)ext_copy.count;
            if (probes->count > 0) {
                memcpy(dst->probes, probes->probes,
                       (size_t)probes->count * sizeof(r_pbr_probe_gpu_t));
            }
            if (ext_copy.count > 0) {
                memcpy(dst->ext_mats, ext_copy.entries,
                       (size_t)ext_copy.count * sizeof(r_pbr_ext_mat_gpu_t));
            }
            vk_pbr.probes_gen[pslot] = probes->generation;
            vk_pbr.ext_mats_gen[pslot] = ext_copy.generation;
        }
    }

    const float r10_pbr[4] = {
        (float)p.pbr_mode,
        p.normal_scale,
        p.ibl_strength,
        (float)p.parallax_mode
    };
    const float r10_pbr2[4] = {
        p.parallax_scale,
        p.spec_aa ? 1.0f : 0.0f,
        p.probes_enabled ? 1.0f : 0.0f,
        (float)p.debug_mode
    };
    const float r16_pbr_ext[4] = {
        p.sss_enabled ? 1.0f : 0.0f,
        p.clearcoat_enabled ? 1.0f : 0.0f,
        p.wetness_effective,
        time_sec
    };
    const float r18_pbr_on[4] = {
        r18_shadow_fx[0],
        r18_shadow_fx[1],
        (vk_pbr.brdf_view != VK_NULL_HANDLE) ? 1.0f : 0.0f,
        r18_shadow_fx[3]
    };
    VK_Shadow_SetPbrParams(r10_pbr, r10_pbr2);
    VK_Shadow_SetPbrExtParams(r16_pbr_ext, r18_pbr_on, r15_cookies, r14_ssr);
}

VkImageView VK_PBR_GetFlatNormalView(void)    { return vk_pbr.flat_normal_view; }
VkImageView VK_PBR_GetDefaultOrmView(void)    { return vk_pbr.default_orm_view; }
VkImageView VK_PBR_GetDefaultDeluxeView(void) { return vk_pbr.default_deluxe_view; }
VkImageView VK_PBR_GetBrdfLutView(void)       { return vk_pbr.brdf_view ? vk_pbr.brdf_view : vk_pbr.dummy_brdf_view; }
VkImageView VK_PBR_GetIblEnvView(void)        { return vk_pbr.ibl_view  ? vk_pbr.ibl_view  : vk_pbr.dummy_ibl_view; }
VkImageView VK_PBR_GetCookieAtlasView(void)   { return vk_pbr.cookie_view ? vk_pbr.cookie_view : vk_pbr.dummy_cookie_view; }
VkImageView VK_PBR_GetLiquidAtlasView(void)   { return vk_pbr.liquid_atlas_view ? vk_pbr.liquid_atlas_view : vk_pbr.dummy_liquid_atlas_view; }
VkImageView VK_PBR_GetDummyRippleView(void)   { return vk_pbr.dummy_ripple_view; }

VkSampler VK_PBR_GetLinearRepeatSampler(void) { return vk_pbr.linear_repeat_sampler; }
VkSampler VK_PBR_GetLinearClampSampler(void)  { return vk_pbr.linear_clamp_sampler; }
VkSampler VK_PBR_GetIblSampler(void)          { return vk_pbr.ibl_sampler; }

VkBuffer VK_PBR_GetProbesBuffer(uint32_t frame_index, VkDeviceSize *out_size)
{
    if (out_size) {
        *out_size = sizeof(vk_pbr_probes_ssbo_t);
    }
    return vk_pbr.probes_buf[frame_index % VK_MAX_FRAMES_IN_FLIGHT];
}

uint32_t VK_PBR_GetResourceGeneration(void)
{
    return vk_pbr.resource_generation;
}
