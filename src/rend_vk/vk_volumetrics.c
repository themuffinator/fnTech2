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
 * Native Vulkan dual-tier volumetric lighting & volumetric fog backend (REND-12):
 *  - Mode 0: Off (zero 3D/raymarch VRAM allocations, byte-identical rollback)
 *  - Mode 1: Tier 1 compatibility analytical raymarch (half-res LRU-pooled
 *            R16G16B16A16_SFLOAT 2D scatter target, 0 per-frame reallocations)
 *  - Mode 2: Tier 2/3 compute 3D froxel volume (density -> shadowed scatter w/
 *            temporal reprojection -> Beer-Lambert integration)
 */

#include "vk_volumetrics.h"
#include "vk_alloc.h"
#include "vk_debug.h"
#include "vk_postprocess_spv.h"
#include "vk_shadow.h"
#include "vk_volumetrics_spv.h"

#include <string.h>

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkFramebuffer framebuffer;
    uint32_t width;
    uint32_t height;
    bool initialized;
} vk_vol_lru_target_t;

typedef struct {
    VkBuffer ubo_buffer;
    VkDeviceMemory ubo_memory;
    void *ubo_mapped;
    VkDescriptorSet density_set;
    VkDescriptorSet scatter_sets[2];
    VkDescriptorSet integrate_sets[2];
    VkDescriptorSet raymarch_set;
    VkImageView bound_depth_view;
} vk_vol_frame_t;

typedef struct {
    vk_context_t *ctx;
    bool initialized;

    VkSampler linear_sampler;
    VkSampler depth_sampler;

    /* Neutral 1x1(x1) (0,0,0,1) dummy fallback textures so static shader bindings
     * always hold valid SHADER_READ_ONLY_OPTIMAL views when volumetrics are off. */
    VkImage dummy_3d_image;
    VkDeviceMemory dummy_3d_memory;
    VkImageView dummy_3d_view;
    VkImage dummy_2d_image;
    VkDeviceMemory dummy_2d_memory;
    VkImageView dummy_2d_view;
    bool dummies_initialized;

    /* Descriptor layouts, pool & pipelines */
    VkDescriptorSetLayout density_set_layout;
    VkDescriptorSetLayout scatter_set_layout;
    VkDescriptorSetLayout integrate_set_layout;
    VkDescriptorSetLayout raymarch_set_layout;
    VkDescriptorPool descriptor_pool;

    VkPipelineLayout density_pipeline_layout;
    VkPipelineLayout scatter_pipeline_layout;
    VkPipelineLayout integrate_pipeline_layout;
    VkPipelineLayout raymarch_pipeline_layout;

    VkPipeline density_pipeline;
    VkPipeline scatter_pipeline;
    VkPipeline integrate_pipeline;
    VkRenderPass raymarch_render_pass;
    VkPipeline raymarch_pipeline;
    bool froxel_compute_supported;
    bool pipelines_attempted;

    vk_vol_frame_t frames[VK_MAX_FRAMES_IN_FLIGHT];

    /* Tier 2/3 Compute 3D Froxel images (lazily allocated only when mode == 2) */
    bool froxels_allocated;
    bool froxels_initialized;
    VkImage density_image;
    VkDeviceMemory density_memory;
    VkImageView density_view;
    VkImage scatter_images[2];
    VkDeviceMemory scatter_memories[2];
    VkImageView scatter_views[2];
    VkImageLayout scatter_layouts[2];
    VkImage integrated_image;
    VkDeviceMemory integrated_memory;
    VkImageView integrated_view;
    VkImageLayout integrated_layout;
    uint32_t grid_w;
    uint32_t grid_h;
    uint32_t grid_d;
    int scatter_ping;
    bool history_primed;

    /* Tier 1 Analytical Raymarch LRU pool (lazily allocated only when mode == 1) */
    r_vol_lru_pool_t lru_pool;
    vk_vol_lru_target_t lru_targets[R_VOL_LRU_POOL_CAPACITY];
    int active_lru_slot;

    /* Per-frame state */
    r_volumetric_ubo_t frame_ubo;
    r_vol_mode_t effective_mode;
    bool frame_active;
    bool froxels_ready;
    bool raymarch_ready;
    bool last_bound_froxel_live;
    bool last_bound_raymarch_live;
    uint32_t desired_scene_w;
    uint32_t desired_scene_h;
    uint32_t resource_generation;
    uint64_t vram_bytes;
} vk_volumetrics_state_t;

static vk_volumetrics_state_t vk_vol;

static bool VK_Vol_Check(VkResult res, const char *what)
{
    if (res == VK_SUCCESS) {
        return true;
    }
    Com_WPrintf("VK_Volumetrics: %s failed (VkResult=%d)\n", what, (int)res);
    return false;
}

static void VK_Vol_BumpGeneration(void)
{
    vk_vol.resource_generation++;
    if (!vk_vol.resource_generation) {
        vk_vol.resource_generation = 1;
    }
}

static void VK_Vol_UpdateVramStats(void)
{
    uint64_t bytes = 0;
    if (vk_vol.froxels_allocated && vk_vol.grid_w && vk_vol.grid_h && vk_vol.grid_d) {
        bytes += (uint64_t)vk_vol.grid_w * vk_vol.grid_h * vk_vol.grid_d * 8ULL * 4ULL;
    }
    for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
        if (vk_vol.lru_targets[i].image) {
            bytes += (uint64_t)vk_vol.lru_targets[i].width *
                     vk_vol.lru_targets[i].height * 8ULL;
        }
    }
    vk_vol.vram_bytes = bytes;
    R_Volumetrics_UpdateBackendStats(
        vk_vol.effective_mode == R_VOL_MODE_RAYMARCH ? &vk_vol.lru_pool : NULL,
        bytes);
}

static void VK_Vol_ImageBarrier(VkCommandBuffer cmd, VkImage image,
                                VkImageLayout old_layout, VkImageLayout new_layout,
                                VkAccessFlags src_access, VkAccessFlags dst_access,
                                VkPipelineStageFlags src_stage,
                                VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static bool VK_Vol_Create3DImage(vk_context_t *ctx, uint32_t w, uint32_t h, uint32_t d,
                                 VkImageUsageFlags usage, const char *label,
                                 VkImage *out_img, VkDeviceMemory *out_mem,
                                 VkImageView *out_view)
{
    VkImageCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_3D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { w, h, d },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_Vol_Check(vkCreateImage(ctx->device, &info, NULL, out_img), label)) {
        return false;
    }
    if (!VK_Alloc_BindImageTracked(ctx, *out_img,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   out_mem, label)) {
        vkDestroyImage(ctx->device, *out_img, NULL);
        *out_img = VK_NULL_HANDLE;
        return false;
    }
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = *out_img,
        .viewType = VK_IMAGE_VIEW_TYPE_3D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (!VK_Vol_Check(vkCreateImageView(ctx->device, &view_info, NULL, out_view), label)) {
        VkImage img = *out_img;
        vkDestroyImage(ctx->device, img, NULL);
        VK_Alloc_FreeImage(ctx, img);
        *out_img = VK_NULL_HANDLE;
        *out_mem = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static void VK_Vol_DestroyImage(vk_context_t *ctx, VkImage *img,
                                VkDeviceMemory *mem, VkImageView *view)
{
    if (!ctx || !ctx->device) {
        return;
    }
    if (view && *view) {
        vkDestroyImageView(ctx->device, *view, NULL);
        *view = VK_NULL_HANDLE;
    }
    if (img && *img) {
        VkImage handle = *img;
        vkDestroyImage(ctx->device, handle, NULL);
        VK_Alloc_FreeImage(ctx, handle);
        *img = VK_NULL_HANDLE;
    }
    if (mem) {
        *mem = VK_NULL_HANDLE;
    }
}

static void VK_Vol_DestroyFroxels(vk_context_t *ctx)
{
    if (!vk_vol.froxels_allocated && !vk_vol.density_image) {
        return;
    }
    VK_Vol_DestroyImage(ctx, &vk_vol.density_image, &vk_vol.density_memory, &vk_vol.density_view);
    VK_Vol_DestroyImage(ctx, &vk_vol.scatter_images[0], &vk_vol.scatter_memories[0], &vk_vol.scatter_views[0]);
    VK_Vol_DestroyImage(ctx, &vk_vol.scatter_images[1], &vk_vol.scatter_memories[1], &vk_vol.scatter_views[1]);
    VK_Vol_DestroyImage(ctx, &vk_vol.integrated_image, &vk_vol.integrated_memory, &vk_vol.integrated_view);
    vk_vol.froxels_allocated = false;
    vk_vol.froxels_initialized = false;
    vk_vol.grid_w = vk_vol.grid_h = vk_vol.grid_d = 0;
    vk_vol.scatter_ping = 0;
    vk_vol.history_primed = false;
    vk_vol.scatter_layouts[0] = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_vol.scatter_layouts[1] = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_vol.integrated_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_Vol_BumpGeneration();
}

static void VK_Vol_DestroyLruTargets(vk_context_t *ctx)
{
    bool had_any = false;
    for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
        vk_vol_lru_target_t *t = &vk_vol.lru_targets[i];
        if (t->framebuffer && ctx && ctx->device) {
            vkDestroyFramebuffer(ctx->device, t->framebuffer, NULL);
            t->framebuffer = VK_NULL_HANDLE;
            had_any = true;
        }
        if (t->image || t->view) {
            VK_Vol_DestroyImage(ctx, &t->image, &t->memory, &t->view);
            had_any = true;
        }
        t->width = 0;
        t->height = 0;
        t->initialized = false;
    }
    R_Vol_LruPool_Reset(&vk_vol.lru_pool);
    vk_vol.active_lru_slot = -1;
    if (had_any) {
        VK_Vol_BumpGeneration();
    }
}

static void VK_Vol_UpdateFroxelDescriptors(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !vk_vol.froxels_allocated) {
        return;
    }
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_vol_frame_t *fr = &vk_vol.frames[f];
        VkDescriptorImageInfo dens_info = {
            .imageView = vk_vol.density_view,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        VkDescriptorImageInfo integ_info = {
            .imageView = vk_vol.integrated_view,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        VkWriteDescriptorSet d_write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = fr->density_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &dens_info,
        };
        vkUpdateDescriptorSets(ctx->device, 1, &d_write, 0, NULL);

        for (int p = 0; p < 2; ++p) {
            VkDescriptorImageInfo out_info = {
                .imageView = vk_vol.scatter_views[p],
                .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
            };
            VkDescriptorImageInfo prev_info = {
                .sampler = vk_vol.linear_sampler,
                .imageView = vk_vol.scatter_views[p ^ 1],
                .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            };
            VkWriteDescriptorSet s_writes[3] = {
                {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = fr->scatter_sets[p],
                    .dstBinding = 1,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    .pImageInfo = &dens_info,
                },
                {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = fr->scatter_sets[p],
                    .dstBinding = 2,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    .pImageInfo = &out_info,
                },
                {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = fr->scatter_sets[p],
                    .dstBinding = 3,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .pImageInfo = &prev_info,
                },
            };
            vkUpdateDescriptorSets(ctx->device, q_countof(s_writes), s_writes, 0, NULL);
        }

        for (int p = 0; p < 2; ++p) {
            VkDescriptorImageInfo sc_info = {
                .imageView = vk_vol.scatter_views[p],
                .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
            };
            VkWriteDescriptorSet i_writes[2] = {
                {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = fr->integrate_sets[p],
                    .dstBinding = 1,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    .pImageInfo = &sc_info,
                },
                {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = fr->integrate_sets[p],
                    .dstBinding = 2,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    .pImageInfo = &integ_info,
                },
            };
            vkUpdateDescriptorSets(ctx->device, q_countof(i_writes), i_writes, 0, NULL);
        }
    }
}

static bool VK_Vol_EnsureFroxels(vk_context_t *ctx, uint32_t w, uint32_t h, uint32_t d)
{
    if (vk_vol.froxels_allocated && vk_vol.grid_w == w &&
        vk_vol.grid_h == h && vk_vol.grid_d == d) {
        return true;
    }
    VK_Vol_DestroyFroxels(ctx);
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!VK_Vol_Create3DImage(ctx, w, h, d, usage, "vol density 3D",
                              &vk_vol.density_image, &vk_vol.density_memory,
                              &vk_vol.density_view) ||
        !VK_Vol_Create3DImage(ctx, w, h, d, usage, "vol scatter0 3D",
                              &vk_vol.scatter_images[0], &vk_vol.scatter_memories[0],
                              &vk_vol.scatter_views[0]) ||
        !VK_Vol_Create3DImage(ctx, w, h, d, usage, "vol scatter1 3D",
                              &vk_vol.scatter_images[1], &vk_vol.scatter_memories[1],
                              &vk_vol.scatter_views[1]) ||
        !VK_Vol_Create3DImage(ctx, w, h, d, usage, "vol integrated 3D",
                              &vk_vol.integrated_image, &vk_vol.integrated_memory,
                              &vk_vol.integrated_view)) {
        VK_Vol_DestroyFroxels(ctx);
        return false;
    }
    vk_vol.froxels_allocated = true;
    vk_vol.froxels_initialized = false;
    vk_vol.grid_w = w;
    vk_vol.grid_h = h;
    vk_vol.grid_d = d;
    vk_vol.scatter_ping = 0;
    vk_vol.history_primed = false;
    vk_vol.scatter_layouts[0] = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_vol.scatter_layouts[1] = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_vol.integrated_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    R_Volumetrics_ResetHistory();
    VK_Vol_UpdateFroxelDescriptors(ctx);
    VK_Vol_BumpGeneration();
    return true;
}

static bool VK_Vol_EnsureLruSlot(vk_context_t *ctx, uint32_t half_w, uint32_t half_h)
{
    bool newly_alloc = false;
    int slot = R_Vol_LruPool_Acquire(&vk_vol.lru_pool, half_w, half_h, &newly_alloc);
    if (slot < 0) {
        return false;
    }
    vk_vol_lru_target_t *t = &vk_vol.lru_targets[slot];
    if (!newly_alloc && t->image && t->view && t->framebuffer &&
        t->width == half_w && t->height == half_h) {
        if (vk_vol.active_lru_slot != slot) {
            vk_vol.active_lru_slot = slot;
            VK_Vol_BumpGeneration();
        }
        return true;
    }

    if (t->framebuffer) {
        vkDestroyFramebuffer(ctx->device, t->framebuffer, NULL);
        t->framebuffer = VK_NULL_HANDLE;
    }
    VK_Vol_DestroyImage(ctx, &t->image, &t->memory, &t->view);

    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { half_w, half_h, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_Vol_Check(vkCreateImage(ctx->device, &img_info, NULL, &t->image),
                      "vkCreateImage(vol raymarch)") ||
        !VK_Alloc_BindImageTracked(ctx, t->image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &t->memory, "vol raymarch 2D")) {
        VK_Vol_DestroyImage(ctx, &t->image, &t->memory, &t->view);
        return false;
    }
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = t->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (!VK_Vol_Check(vkCreateImageView(ctx->device, &view_info, NULL, &t->view),
                      "vkCreateImageView(vol raymarch)")) {
        VK_Vol_DestroyImage(ctx, &t->image, &t->memory, &t->view);
        return false;
    }
    VkFramebufferCreateInfo fb_info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = vk_vol.raymarch_render_pass,
        .attachmentCount = 1,
        .pAttachments = &t->view,
        .width = half_w,
        .height = half_h,
        .layers = 1,
    };
    if (!VK_Vol_Check(vkCreateFramebuffer(ctx->device, &fb_info, NULL, &t->framebuffer),
                      "vkCreateFramebuffer(vol raymarch)")) {
        VK_Vol_DestroyImage(ctx, &t->image, &t->memory, &t->view);
        return false;
    }
    t->width = half_w;
    t->height = half_h;
    t->initialized = false;
    vk_vol.active_lru_slot = slot;
    VK_Vol_BumpGeneration();
    return true;
}

static bool VK_Vol_CreateComputePipeline(vk_context_t *ctx,
                                         const uint32_t *spv, size_t spv_bytes,
                                         VkPipelineLayout layout,
                                         VkPipeline *out_pipe,
                                         const char *label)
{
    VkShaderModuleCreateInfo sm_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = spv_bytes,
        .pCode = spv,
    };
    VkShaderModule mod = VK_NULL_HANDLE;
    if (!VK_Vol_Check(vkCreateShaderModule(ctx->device, &sm_info, NULL, &mod), label)) {
        return false;
    }
    VkComputePipelineCreateInfo pipe_info = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = mod,
            .pName = "main",
        },
        .layout = layout,
    };
    VkResult res = vkCreateComputePipelines(ctx->device, ctx->pipeline_cache,
                                            1, &pipe_info, NULL, out_pipe);
    vkDestroyShaderModule(ctx->device, mod, NULL);
    return VK_Vol_Check(res, label);
}

bool VK_Volumetrics_Init(vk_context_t *ctx)
{
    memset(&vk_vol, 0, sizeof(vk_vol));
    vk_vol.active_lru_slot = -1;
    vk_vol.resource_generation = 1;
    if (!ctx || !ctx->device) {
        return false;
    }
    vk_vol.ctx = ctx;
    VkDevice device = ctx->device;

    /* Linear & nearest samplers */
    VkSamplerCreateInfo lin_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = 1.0f,
    };
    if (!VK_Vol_Check(vkCreateSampler(device, &lin_info, NULL, &vk_vol.linear_sampler),
                      "vkCreateSampler(vol linear)")) {
        goto fail;
    }
    VkSamplerCreateInfo near_info = lin_info;
    near_info.magFilter = VK_FILTER_NEAREST;
    near_info.minFilter = VK_FILTER_NEAREST;
    if (!VK_Vol_Check(vkCreateSampler(device, &near_info, NULL, &vk_vol.depth_sampler),
                      "vkCreateSampler(vol depth)")) {
        goto fail;
    }

    /* Neutral 1x1x1 3D and 1x1 2D dummy fallback textures */
    if (!VK_Vol_Create3DImage(ctx, 1, 1, 1,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                              "vol dummy 3D",
                              &vk_vol.dummy_3d_image, &vk_vol.dummy_3d_memory,
                              &vk_vol.dummy_3d_view)) {
        goto fail;
    }
    {
        VkImageCreateInfo d2_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R16G16B16A16_SFLOAT,
            .extent = { 1, 1, 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        if (!VK_Vol_Check(vkCreateImage(device, &d2_info, NULL, &vk_vol.dummy_2d_image),
                          "vkCreateImage(vol dummy 2D)") ||
            !VK_Alloc_BindImageTracked(ctx, vk_vol.dummy_2d_image,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                       &vk_vol.dummy_2d_memory, "vol dummy 2D")) {
            goto fail;
        }
        VkImageViewCreateInfo d2_view = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = vk_vol.dummy_2d_image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = VK_FORMAT_R16G16B16A16_SFLOAT,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        if (!VK_Vol_Check(vkCreateImageView(device, &d2_view, NULL, &vk_vol.dummy_2d_view),
                          "vkCreateImageView(vol dummy 2D)")) {
            goto fail;
        }
    }

    /* Descriptor set layouts */
    {
        VkDescriptorSetLayoutBinding b_dens[2] = {
            { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        };
        VkDescriptorSetLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = q_countof(b_dens),
            .pBindings = b_dens,
        };
        if (!VK_Vol_Check(vkCreateDescriptorSetLayout(device, &ci, NULL, &vk_vol.density_set_layout),
                          "vkCreateDescriptorSetLayout(vol density)")) {
            goto fail;
        }
    }
    {
        VkDescriptorSetLayoutBinding b_scat[4] = {
            { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        };
        VkDescriptorSetLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = q_countof(b_scat),
            .pBindings = b_scat,
        };
        if (!VK_Vol_Check(vkCreateDescriptorSetLayout(device, &ci, NULL, &vk_vol.scatter_set_layout),
                          "vkCreateDescriptorSetLayout(vol scatter)")) {
            goto fail;
        }
    }
    {
        VkDescriptorSetLayoutBinding b_int[3] = {
            { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        };
        VkDescriptorSetLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = q_countof(b_int),
            .pBindings = b_int,
        };
        if (!VK_Vol_Check(vkCreateDescriptorSetLayout(device, &ci, NULL, &vk_vol.integrate_set_layout),
                          "vkCreateDescriptorSetLayout(vol integrate)")) {
            goto fail;
        }
    }
    {
        VkDescriptorSetLayoutBinding b_ray[2] = {
            { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
            { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        };
        VkDescriptorSetLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = q_countof(b_ray),
            .pBindings = b_ray,
        };
        if (!VK_Vol_Check(vkCreateDescriptorSetLayout(device, &ci, NULL, &vk_vol.raymarch_set_layout),
                          "vkCreateDescriptorSetLayout(vol raymarch)")) {
            goto fail;
        }
    }

    /* Descriptor pool: per frame -> 1 density + 2 scatter + 2 integrate + 1 raymarch = 6 sets */
    {
        VkDescriptorPoolSize pool_sizes[3] = {
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_MAX_FRAMES_IN_FLIGHT * 6u },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_MAX_FRAMES_IN_FLIGHT * 9u },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_MAX_FRAMES_IN_FLIGHT * 3u },
        };
        VkDescriptorPoolCreateInfo pool_ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = VK_MAX_FRAMES_IN_FLIGHT * 6u,
            .poolSizeCount = q_countof(pool_sizes),
            .pPoolSizes = pool_sizes,
        };
        if (!VK_Vol_Check(vkCreateDescriptorPool(device, &pool_ci, NULL, &vk_vol.descriptor_pool),
                          "vkCreateDescriptorPool(vol)")) {
            goto fail;
        }
    }

    /* Per-frame UBOs and descriptor sets */
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_vol_frame_t *fr = &vk_vol.frames[f];
        VkBufferCreateInfo buf_ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = sizeof(r_volumetric_ubo_t),
            .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (!VK_Vol_Check(vkCreateBuffer(device, &buf_ci, NULL, &fr->ubo_buffer),
                          "vkCreateBuffer(vol ubo)") ||
            !VK_Alloc_BindBufferTracked(ctx, fr->ubo_buffer,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        &fr->ubo_memory, &fr->ubo_mapped,
                                        "vol ubo")) {
            goto fail;
        }
        memset(fr->ubo_mapped, 0, sizeof(r_volumetric_ubo_t));

        VkDescriptorSetLayout layouts[6] = {
            vk_vol.density_set_layout,
            vk_vol.scatter_set_layout,
            vk_vol.scatter_set_layout,
            vk_vol.integrate_set_layout,
            vk_vol.integrate_set_layout,
            vk_vol.raymarch_set_layout,
        };
        VkDescriptorSet sets[6] = { 0 };
        VkDescriptorSetAllocateInfo alloc_ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = vk_vol.descriptor_pool,
            .descriptorSetCount = q_countof(layouts),
            .pSetLayouts = layouts,
        };
        if (!VK_Vol_Check(vkAllocateDescriptorSets(device, &alloc_ci, sets),
                          "vkAllocateDescriptorSets(vol)")) {
            goto fail;
        }
        fr->density_set = sets[0];
        fr->scatter_sets[0] = sets[1];
        fr->scatter_sets[1] = sets[2];
        fr->integrate_sets[0] = sets[3];
        fr->integrate_sets[1] = sets[4];
        fr->raymarch_set = sets[5];

        VkDescriptorBufferInfo binfo = {
            .buffer = fr->ubo_buffer,
            .offset = 0,
            .range = sizeof(r_volumetric_ubo_t),
        };
        VkWriteDescriptorSet ubo_writes[6];
        for (int i = 0; i < 6; ++i) {
            ubo_writes[i] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = sets[i],
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .pBufferInfo = &binfo,
            };
        }
        vkUpdateDescriptorSets(device, q_countof(ubo_writes), ubo_writes, 0, NULL);
    }

    /* Pipeline layouts & compute pipelines */
    VkDescriptorSetLayout shadow_set_layout = VK_Shadow_GetDescriptorSetLayout();
    if (!shadow_set_layout) {
        Com_WPrintf("VK_Volumetrics: shadow descriptor set layout unavailable\n");
        goto fail;
    }
    {
        VkPipelineLayoutCreateInfo pl_ci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1,
            .pSetLayouts = &vk_vol.density_set_layout,
        };
        if (!VK_Vol_Check(vkCreatePipelineLayout(device, &pl_ci, NULL, &vk_vol.density_pipeline_layout),
                          "vkCreatePipelineLayout(vol density)")) {
            goto fail;
        }
        pl_ci.pSetLayouts = &vk_vol.integrate_set_layout;
        if (!VK_Vol_Check(vkCreatePipelineLayout(device, &pl_ci, NULL, &vk_vol.integrate_pipeline_layout),
                          "vkCreatePipelineLayout(vol integrate)")) {
            goto fail;
        }
        VkDescriptorSetLayout scat_layouts[2] = {
            vk_vol.scatter_set_layout,
            shadow_set_layout,
        };
        pl_ci.setLayoutCount = 2;
        pl_ci.pSetLayouts = scat_layouts;
        if (!VK_Vol_Check(vkCreatePipelineLayout(device, &pl_ci, NULL, &vk_vol.scatter_pipeline_layout),
                          "vkCreatePipelineLayout(vol scatter)")) {
            goto fail;
        }

        VkPushConstantRange ray_pc = {
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            .offset = 0,
            .size = 4 * sizeof(float),
        };
        VkDescriptorSetLayout ray_layouts[2] = {
            vk_vol.raymarch_set_layout,
            shadow_set_layout,
        };
        VkPipelineLayoutCreateInfo ray_pl_ci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 2,
            .pSetLayouts = ray_layouts,
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &ray_pc,
        };
        if (!VK_Vol_Check(vkCreatePipelineLayout(device, &ray_pl_ci, NULL, &vk_vol.raymarch_pipeline_layout),
                          "vkCreatePipelineLayout(vol raymarch)")) {
            goto fail;
        }
    }

    bool froxel_compute_supported = ctx->compute_supported;
    if (froxel_compute_supported && ctx->physical_device) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(ctx->physical_device,
                                            VK_FORMAT_R16G16B16A16_SFLOAT, &fp);
        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
            froxel_compute_supported = false;
        }
    }
    vk_vol.froxel_compute_supported = froxel_compute_supported;

    /* Tier 1 Raymarch render pass (pipelines are compiled lazily on first active frame) */
    {
        VkAttachmentDescription att = {
            .format = VK_FORMAT_R16G16B16A16_SFLOAT,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass = {
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .colorAttachmentCount = 1,
            .pColorAttachments = &cref,
        };
        VkSubpassDependency deps[2] = {
            {
                .srcSubpass = VK_SUBPASS_EXTERNAL,
                .dstSubpass = 0,
                .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
                .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            },
            {
                .srcSubpass = 0,
                .dstSubpass = VK_SUBPASS_EXTERNAL,
                .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            },
        };
        VkRenderPassCreateInfo rp_ci = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = 1,
            .pAttachments = &att,
            .subpassCount = 1,
            .pSubpasses = &subpass,
            .dependencyCount = q_countof(deps),
            .pDependencies = deps,
        };
        if (!VK_Vol_Check(vkCreateRenderPass(device, &rp_ci, NULL, &vk_vol.raymarch_render_pass),
                          "vkCreateRenderPass(vol raymarch)")) {
            goto fail;
        }
    }

    R_Vol_LruPool_Reset(&vk_vol.lru_pool);
    vk_vol.initialized = true;
    VK_Vol_UpdateVramStats();
    return true;

fail:
    VK_Volumetrics_Shutdown(ctx);
    return false;
}

static void VK_Vol_EnsurePipelines(vk_context_t *ctx)
{
    if (!vk_vol.initialized || vk_vol.pipelines_attempted || !ctx || !ctx->device) {
        return;
    }
    vk_vol.pipelines_attempted = true;
    VkDevice device = ctx->device;

    if (vk_vol.froxel_compute_supported) {
        if (!VK_Vol_CreateComputePipeline(ctx, vk_vol_density_comp_spv,
                                          vk_vol_density_comp_spv_size,
                                          vk_vol.density_pipeline_layout,
                                          &vk_vol.density_pipeline, "vol_density.comp") ||
            !VK_Vol_CreateComputePipeline(ctx, vk_vol_scatter_comp_spv,
                                          vk_vol_scatter_comp_spv_size,
                                          vk_vol.scatter_pipeline_layout,
                                          &vk_vol.scatter_pipeline, "vol_scatter.comp") ||
            !VK_Vol_CreateComputePipeline(ctx, vk_vol_integrate_comp_spv,
                                          vk_vol_integrate_comp_spv_size,
                                          vk_vol.integrate_pipeline_layout,
                                          &vk_vol.integrate_pipeline, "vol_integrate.comp")) {
            if (vk_vol.density_pipeline) {
                vkDestroyPipeline(device, vk_vol.density_pipeline, NULL);
                vk_vol.density_pipeline = VK_NULL_HANDLE;
            }
            if (vk_vol.scatter_pipeline) {
                vkDestroyPipeline(device, vk_vol.scatter_pipeline, NULL);
                vk_vol.scatter_pipeline = VK_NULL_HANDLE;
            }
            if (vk_vol.integrate_pipeline) {
                vkDestroyPipeline(device, vk_vol.integrate_pipeline, NULL);
                vk_vol.integrate_pipeline = VK_NULL_HANDLE;
            }
        }
    }

    if (vk_vol.raymarch_render_pass && vk_vol.raymarch_pipeline_layout) {
        VkShaderModule vs = VK_NULL_HANDLE;
        VkShaderModule fs = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo v_ci = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = vk_postprocess_vert_spv_size,
            .pCode = vk_postprocess_vert_spv,
        };
        VkShaderModuleCreateInfo f_ci = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = vk_vol_raymarch_frag_spv_size,
            .pCode = vk_vol_raymarch_frag_spv,
        };
        if (VK_Vol_Check(vkCreateShaderModule(device, &v_ci, NULL, &vs), "vol raymarch vert") &&
            VK_Vol_Check(vkCreateShaderModule(device, &f_ci, NULL, &fs), "vol raymarch frag")) {
            VkPipelineShaderStageCreateInfo stages[2] = {
                {
                    .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage = VK_SHADER_STAGE_VERTEX_BIT,
                    .module = vs,
                    .pName = "main",
                },
                {
                    .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
                    .module = fs,
                    .pName = "main",
                },
            };
            VkPipelineVertexInputStateCreateInfo vi = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            };
            VkPipelineInputAssemblyStateCreateInfo ia = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            };
            VkPipelineViewportStateCreateInfo vp = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                .viewportCount = 1,
                .scissorCount = 1,
            };
            VkPipelineRasterizationStateCreateInfo rs = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                .polygonMode = VK_POLYGON_MODE_FILL,
                .cullMode = VK_CULL_MODE_NONE,
                .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
                .lineWidth = 1.0f,
            };
            VkPipelineMultisampleStateCreateInfo ms = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
            };
            VkPipelineColorBlendAttachmentState cb_att = {
                .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
            };
            VkPipelineColorBlendStateCreateInfo cb = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                .attachmentCount = 1,
                .pAttachments = &cb_att,
            };
            VkDynamicState dyn_states[2] = {
                VK_DYNAMIC_STATE_VIEWPORT,
                VK_DYNAMIC_STATE_SCISSOR,
            };
            VkPipelineDynamicStateCreateInfo dyn = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                .dynamicStateCount = q_countof(dyn_states),
                .pDynamicStates = dyn_states,
            };
            VkGraphicsPipelineCreateInfo gp_ci = {
                .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                .stageCount = q_countof(stages),
                .pStages = stages,
                .pVertexInputState = &vi,
                .pInputAssemblyState = &ia,
                .pViewportState = &vp,
                .pRasterizationState = &rs,
                .pMultisampleState = &ms,
                .pColorBlendState = &cb,
                .pDynamicState = &dyn,
                .layout = vk_vol.raymarch_pipeline_layout,
                .renderPass = vk_vol.raymarch_render_pass,
                .subpass = 0,
            };
            (void)VK_Vol_Check(vkCreateGraphicsPipelines(device, ctx->pipeline_cache,
                                                         1, &gp_ci, NULL,
                                                         &vk_vol.raymarch_pipeline),
                               "vkCreateGraphicsPipelines(vol raymarch)");
        }
        if (vs) vkDestroyShaderModule(device, vs, NULL);
        if (fs) vkDestroyShaderModule(device, fs, NULL);
    }
}

void VK_Volumetrics_Shutdown(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        memset(&vk_vol, 0, sizeof(vk_vol));
        vk_vol.active_lru_slot = -1;
        return;
    }
    VkDevice device = ctx->device;

    VK_Vol_DestroyFroxels(ctx);
    VK_Vol_DestroyLruTargets(ctx);

    if (vk_vol.raymarch_pipeline) {
        vkDestroyPipeline(device, vk_vol.raymarch_pipeline, NULL);
    }
    if (vk_vol.raymarch_render_pass) {
        vkDestroyRenderPass(device, vk_vol.raymarch_render_pass, NULL);
    }
    if (vk_vol.density_pipeline) {
        vkDestroyPipeline(device, vk_vol.density_pipeline, NULL);
    }
    if (vk_vol.scatter_pipeline) {
        vkDestroyPipeline(device, vk_vol.scatter_pipeline, NULL);
    }
    if (vk_vol.integrate_pipeline) {
        vkDestroyPipeline(device, vk_vol.integrate_pipeline, NULL);
    }
    if (vk_vol.density_pipeline_layout) {
        vkDestroyPipelineLayout(device, vk_vol.density_pipeline_layout, NULL);
    }
    if (vk_vol.scatter_pipeline_layout) {
        vkDestroyPipelineLayout(device, vk_vol.scatter_pipeline_layout, NULL);
    }
    if (vk_vol.integrate_pipeline_layout) {
        vkDestroyPipelineLayout(device, vk_vol.integrate_pipeline_layout, NULL);
    }
    if (vk_vol.raymarch_pipeline_layout) {
        vkDestroyPipelineLayout(device, vk_vol.raymarch_pipeline_layout, NULL);
    }

    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_vol_frame_t *fr = &vk_vol.frames[f];
        fr->ubo_mapped = NULL;
        if (fr->ubo_buffer) {
            VkBuffer b = fr->ubo_buffer;
            vkDestroyBuffer(device, b, NULL);
            VK_Alloc_FreeBuffer(ctx, b);
            fr->ubo_buffer = VK_NULL_HANDLE;
        }
        fr->ubo_memory = VK_NULL_HANDLE;
    }

    if (vk_vol.descriptor_pool) {
        vkDestroyDescriptorPool(device, vk_vol.descriptor_pool, NULL);
    }
    if (vk_vol.density_set_layout) {
        vkDestroyDescriptorSetLayout(device, vk_vol.density_set_layout, NULL);
    }
    if (vk_vol.scatter_set_layout) {
        vkDestroyDescriptorSetLayout(device, vk_vol.scatter_set_layout, NULL);
    }
    if (vk_vol.integrate_set_layout) {
        vkDestroyDescriptorSetLayout(device, vk_vol.integrate_set_layout, NULL);
    }
    if (vk_vol.raymarch_set_layout) {
        vkDestroyDescriptorSetLayout(device, vk_vol.raymarch_set_layout, NULL);
    }

    VK_Vol_DestroyImage(ctx, &vk_vol.dummy_3d_image, &vk_vol.dummy_3d_memory, &vk_vol.dummy_3d_view);
    VK_Vol_DestroyImage(ctx, &vk_vol.dummy_2d_image, &vk_vol.dummy_2d_memory, &vk_vol.dummy_2d_view);

    if (vk_vol.linear_sampler) {
        vkDestroySampler(device, vk_vol.linear_sampler, NULL);
    }
    if (vk_vol.depth_sampler) {
        vkDestroySampler(device, vk_vol.depth_sampler, NULL);
    }

    memset(&vk_vol, 0, sizeof(vk_vol));
    vk_vol.active_lru_slot = -1;
    R_Volumetrics_UpdateBackendStats(NULL, 0);
}

void VK_Volumetrics_OnSwapchainRecreated(void)
{
    if (!vk_vol.initialized) {
        return;
    }
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_vol.frames[f].bound_depth_view = VK_NULL_HANDLE;
    }
}

static bool VK_Vol_ComputeAvailable(void)
{
    if (!vk_vol.pipelines_attempted) {
        return vk_vol.froxel_compute_supported;
    }
    return vk_vol.density_pipeline != VK_NULL_HANDLE &&
           vk_vol.scatter_pipeline != VK_NULL_HANDLE &&
           vk_vol.integrate_pipeline != VK_NULL_HANDLE;
}

bool VK_Volumetrics_NeedsSafeResourceUpdate(void)
{
    if (!vk_vol.initialized) {
        return false;
    }
    r_vol_mode_t req = R_Volumetrics_GetRequestedMode();
    if (req == R_VOL_MODE_FROXELS && !VK_Vol_ComputeAvailable()) {
        req = R_VOL_MODE_RAYMARCH;
    }
    if (req == R_VOL_MODE_OFF) {
        return vk_vol.froxels_allocated || vk_vol.lru_pool.allocations > 0;
    }
    if (req == R_VOL_MODE_FROXELS) {
        const r_vol_grid_spec_t spec = R_Volumetrics_GetGridSpec(R_Volumetrics_GetQuality());
        if (!vk_vol.froxels_allocated || vk_vol.grid_w != spec.width ||
            vk_vol.grid_h != spec.height || vk_vol.grid_d != spec.depth) {
            return true;
        }
        return vk_vol.lru_pool.allocations > 0;
    }
    /* Tier 1 raymarch: check if froxels should be released or if half-res extent misses LRU pool */
    if (vk_vol.froxels_allocated) {
        return true;
    }
    if (vk_vol.ctx && vk_vol.ctx->scene_extent.width > 0 && vk_vol.ctx->scene_extent.height > 0) {
        const uint32_t hw = max(vk_vol.ctx->scene_extent.width / 2u, 1u);
        const uint32_t hh = max(vk_vol.ctx->scene_extent.height / 2u, 1u);
        for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
            if (vk_vol.lru_pool.slots[i].occupied &&
                vk_vol.lru_pool.slots[i].width == hw &&
                vk_vol.lru_pool.slots[i].height == hh &&
                vk_vol.lru_targets[i].image &&
                vk_vol.lru_targets[i].view &&
                vk_vol.lru_targets[i].framebuffer) {
                return false;
            }
        }
        return true;
    }
    return false;
}

void VK_Volumetrics_SyncResources(vk_context_t *ctx)
{
    if (!vk_vol.initialized || !ctx || !ctx->device) {
        return;
    }
    r_vol_mode_t req = R_Volumetrics_GetRequestedMode();
    if (req != R_VOL_MODE_OFF) {
        VK_Vol_EnsurePipelines(ctx);
    }
    if (req == R_VOL_MODE_FROXELS && !VK_Vol_ComputeAvailable()) {
        req = R_VOL_MODE_RAYMARCH;
    }
    if (req == R_VOL_MODE_OFF) {
        if (vk_vol.froxels_allocated) {
            VK_Vol_DestroyFroxels(ctx);
        }
        if (vk_vol.lru_pool.allocations > 0) {
            VK_Vol_DestroyLruTargets(ctx);
        }
        VK_Vol_UpdateVramStats();
        return;
    }
    if (req == R_VOL_MODE_FROXELS) {
        if (vk_vol.lru_pool.allocations > 0) {
            VK_Vol_DestroyLruTargets(ctx);
        }
        const r_vol_grid_spec_t spec = R_Volumetrics_GetGridSpec(R_Volumetrics_GetQuality());
        (void)VK_Vol_EnsureFroxels(ctx, spec.width, spec.height, spec.depth);
    } else {
        if (vk_vol.froxels_allocated) {
            VK_Vol_DestroyFroxels(ctx);
        }
        if (ctx->scene_extent.width > 0 && ctx->scene_extent.height > 0) {
            const uint32_t hw = max(ctx->scene_extent.width / 2u, 1u);
            const uint32_t hh = max(ctx->scene_extent.height / 2u, 1u);
            (void)VK_Vol_EnsureLruSlot(ctx, hw, hh);
        }
    }
    VK_Vol_UpdateVramStats();
}

void VK_Volumetrics_PrepareFrame(const refdef_t *fd,
                                 const r_map_lighting_info_t *ml_info,
                                 const r_underwater_state_t *uw_state,
                                 uint32_t scene_w, uint32_t scene_h,
                                 float z_near, float z_far)
{
    vk_vol.frame_active = false;
    vk_vol.froxels_ready = false;
    vk_vol.raymarch_ready = false;
    vk_vol.effective_mode = R_VOL_MODE_OFF;
    vk_vol.desired_scene_w = scene_w;
    vk_vol.desired_scene_h = scene_h;

    if (!vk_vol.initialized || !vk_vol.ctx) {
        return;
    }

    const r_vol_mode_t req = R_Volumetrics_GetRequestedMode();
    if (req == R_VOL_MODE_OFF) {
        R_Volumetrics_BuildFrameUniforms(fd, ml_info, uw_state,
                                         scene_w, scene_h, z_near, z_far,
                                         -1.0f, true, &vk_vol.frame_ubo);
        if (vk_vol.last_bound_froxel_live || vk_vol.last_bound_raymarch_live) {
            vk_vol.last_bound_froxel_live = false;
            vk_vol.last_bound_raymarch_live = false;
            VK_Vol_BumpGeneration();
        }
        VK_Vol_UpdateVramStats();
        return;
    }

    VK_Vol_EnsurePipelines(vk_vol.ctx);
    const bool compute_ok = vk_vol.density_pipeline != VK_NULL_HANDLE &&
                            vk_vol.scatter_pipeline != VK_NULL_HANDLE &&
                            vk_vol.integrate_pipeline != VK_NULL_HANDLE;
    if (!R_Volumetrics_BuildFrameUniforms(fd, ml_info, uw_state,
                                          scene_w, scene_h, z_near, z_far,
                                          -1.0f, compute_ok, &vk_vol.frame_ubo)) {
        if (vk_vol.last_bound_froxel_live || vk_vol.last_bound_raymarch_live) {
            vk_vol.last_bound_froxel_live = false;
            vk_vol.last_bound_raymarch_live = false;
            VK_Vol_BumpGeneration();
        }
        VK_Vol_UpdateVramStats();
        return;
    }

    vk_vol.effective_mode = (r_vol_mode_t)(int)(vk_vol.frame_ubo.counts_params[3] + 0.5f);
    if (vk_vol.effective_mode == R_VOL_MODE_FROXELS && !vk_vol.history_primed) {
        vk_vol.frame_ubo.prev_forward[3] = 0.0f;
        vk_vol.frame_ubo.jitter_params[3] = 0.0f;
    }

    if (vk_vol.effective_mode == R_VOL_MODE_RAYMARCH && scene_w > 0 && scene_h > 0) {
        const uint32_t hw = max(scene_w / 2u, 1u);
        const uint32_t hh = max(scene_h / 2u, 1u);
        for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
            if (vk_vol.lru_pool.slots[i].occupied &&
                vk_vol.lru_pool.slots[i].width == hw &&
                vk_vol.lru_pool.slots[i].height == hh &&
                vk_vol.lru_targets[i].image &&
                vk_vol.lru_targets[i].view &&
                vk_vol.lru_targets[i].framebuffer) {
                vk_vol.lru_pool.frame_counter++;
                vk_vol.lru_pool.slots[i].last_used_frame = vk_vol.lru_pool.frame_counter;
                vk_vol.lru_pool.hits++;
                if (i != vk_vol.active_lru_slot) {
                    vk_vol.active_lru_slot = i;
                    VK_Vol_BumpGeneration();
                }
                break;
            }
        }
    }

    vk_vol.frame_active = true;
    const bool live_froxel = (vk_vol.effective_mode == R_VOL_MODE_FROXELS &&
                              vk_vol.froxels_allocated);
    const bool live_ray = (vk_vol.effective_mode == R_VOL_MODE_RAYMARCH &&
                           vk_vol.active_lru_slot >= 0);
    if (live_froxel != vk_vol.last_bound_froxel_live ||
        live_ray != vk_vol.last_bound_raymarch_live) {
        vk_vol.last_bound_froxel_live = live_froxel;
        vk_vol.last_bound_raymarch_live = live_ray;
        VK_Vol_BumpGeneration();
    }
    VK_Vol_UpdateVramStats();
}

bool VK_Volumetrics_IsActive(void)
{
    return vk_vol.frame_active && vk_vol.effective_mode != R_VOL_MODE_OFF;
}

r_vol_mode_t VK_Volumetrics_EffectiveMode(void)
{
    return vk_vol.frame_active ? vk_vol.effective_mode : R_VOL_MODE_OFF;
}

void VK_Volumetrics_EnsureDummiesTransitioned(VkCommandBuffer cmd)
{
    if (!vk_vol.initialized || !cmd || vk_vol.dummies_initialized) {
        return;
    }
    VkClearColorValue neutral = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

    VK_Vol_ImageBarrier(cmd, vk_vol.dummy_3d_image,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        0, VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT);
    VK_Vol_ImageBarrier(cmd, vk_vol.dummy_2d_image,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        0, VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkCmdClearColorImage(cmd, vk_vol.dummy_3d_image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &neutral, 1, &range);
    vkCmdClearColorImage(cmd, vk_vol.dummy_2d_image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &neutral, 1, &range);
    VK_Vol_ImageBarrier(cmd, vk_vol.dummy_3d_image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    VK_Vol_ImageBarrier(cmd, vk_vol.dummy_2d_image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    vk_vol.dummies_initialized = true;
}

void VK_Volumetrics_RecordCompute(VkCommandBuffer cmd, uint32_t frame_index)
{
    VK_Volumetrics_EnsureDummiesTransitioned(cmd);
    if (!vk_vol.initialized || !cmd || !vk_vol.frame_active ||
        frame_index >= VK_MAX_FRAMES_IN_FLIGHT) {
        return;
    }

    /* Guarantee any newly allocated raymarch LRU target is cleared out of
     * VK_IMAGE_LAYOUT_UNDEFINED before post-process descriptors sample it. */
    if (vk_vol.effective_mode == R_VOL_MODE_RAYMARCH &&
        vk_vol.active_lru_slot >= 0 &&
        vk_vol.active_lru_slot < R_VOL_LRU_POOL_CAPACITY) {
        vk_vol_lru_target_t *t = &vk_vol.lru_targets[vk_vol.active_lru_slot];
        if (t->image && !t->initialized) {
            VkClearColorValue neutral = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } };
            VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            VK_Vol_ImageBarrier(cmd, t->image,
                                VK_IMAGE_LAYOUT_UNDEFINED,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT);
            vkCmdClearColorImage(cmd, t->image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 &neutral, 1, &range);
            VK_Vol_ImageBarrier(cmd, t->image,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            t->initialized = true;
        }
        return;
    }

    if (vk_vol.effective_mode != R_VOL_MODE_FROXELS ||
        !vk_vol.froxels_allocated || !VK_Vol_ComputeAvailable()) {
        return;
    }

    /* One-time initialization of freshly allocated froxel 3D images (including
     * integrated_image -> SHADER_READ_ONLY_OPTIMAL) BEFORE checking shadow_set
     * so post-process descriptors never sample an UNDEFINED integrated_image. */
    if (!vk_vol.froxels_initialized) {
        VkClearColorValue zero = { .float32 = { 0.0f, 0.0f, 0.0f, 0.0f } };
        VkClearColorValue neutral = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } };
        VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        for (int i = 0; i < 2; ++i) {
            VK_Vol_ImageBarrier(cmd, vk_vol.scatter_images[i],
                                VK_IMAGE_LAYOUT_UNDEFINED,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT);
            vkCmdClearColorImage(cmd, vk_vol.scatter_images[i],
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 &zero, 1, &range);
            VK_Vol_ImageBarrier(cmd, vk_vol.scatter_images[i],
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            vk_vol.scatter_layouts[i] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        VK_Vol_ImageBarrier(cmd, vk_vol.density_image,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            0, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        VK_Vol_ImageBarrier(cmd, vk_vol.integrated_image,
                            VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            0, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT);
        vkCmdClearColorImage(cmd, vk_vol.integrated_image,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             &neutral, 1, &range);
        VK_Vol_ImageBarrier(cmd, vk_vol.integrated_image,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        vk_vol.integrated_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vk_vol.froxels_initialized = true;
    } else {
        /* Cross-frame WAR barrier: previous frame's Pass 2 (scatter compute)
         * read density_image before this frame's Pass 1 overwrites it. */
        VK_Vol_ImageBarrier(cmd, vk_vol.density_image,
                            VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    }

    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!shadow_set) {
        return;
    }

    vk_vol_frame_t *fr = &vk_vol.frames[frame_index];
    if (fr->ubo_mapped) {
        memcpy(fr->ubo_mapped, &vk_vol.frame_ubo, sizeof(vk_vol.frame_ubo));
    }

    const int cur = vk_vol.scatter_ping & 1;
    const int prev = cur ^ 1;
    const uint32_t gx = (vk_vol.grid_w + 7u) / 8u;
    const uint32_t gy = (vk_vol.grid_h + 7u) / 8u;
    const uint32_t gz = (vk_vol.grid_d + 3u) / 4u;

    /* Ensure scatter[cur] -> GENERAL, scatter[prev] -> SHADER_READ_ONLY_OPTIMAL, integrated -> GENERAL */
    if (vk_vol.scatter_layouts[cur] != VK_IMAGE_LAYOUT_GENERAL) {
        VK_Vol_ImageBarrier(cmd, vk_vol.scatter_images[cur],
                            vk_vol.scatter_layouts[cur], VK_IMAGE_LAYOUT_GENERAL,
                            VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        vk_vol.scatter_layouts[cur] = VK_IMAGE_LAYOUT_GENERAL;
    }
    if (vk_vol.scatter_layouts[prev] != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        VK_Vol_ImageBarrier(cmd, vk_vol.scatter_images[prev],
                            vk_vol.scatter_layouts[prev],
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        vk_vol.scatter_layouts[prev] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    VK_Vol_ImageBarrier(cmd, vk_vol.integrated_image,
                        vk_vol.integrated_layout, VK_IMAGE_LAYOUT_GENERAL,
                        vk_vol.integrated_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                            ? VK_ACCESS_SHADER_READ_BIT : 0,
                        VK_ACCESS_SHADER_WRITE_BIT,
                        vk_vol.integrated_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                            ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    vk_vol.integrated_layout = VK_IMAGE_LAYOUT_GENERAL;

    /* Pass 1: Media & density injection */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_vol.density_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            vk_vol.density_pipeline_layout,
                            0, 1, &fr->density_set, 0, NULL);
    vkCmdDispatch(cmd, gx, gy, gz);

    /* Make shadow-pass depth writes, cluster-compute writes, and Pass 1 density
     * writes visible to Pass 2 volumetric scattering compute reads. */
    {
        VkMemoryBarrier mem_barrier = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_SHADER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        };
        VkImageMemoryBarrier dens_barrier = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = vk_vol.density_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &mem_barrier, 0, NULL, 1, &dens_barrier);
    }

    /* Pass 2: Shadowed scattering + temporal reprojection */
    VkDescriptorSet scat_sets[2] = {
        fr->scatter_sets[cur],
        shadow_set,
    };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_vol.scatter_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            vk_vol.scatter_pipeline_layout,
                            0, 2, scat_sets, 0, NULL);
    vkCmdDispatch(cmd, gx, gy, gz);

    VK_Vol_ImageBarrier(cmd, vk_vol.scatter_images[cur],
                        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    /* Pass 3: Front-to-back analytical Beer-Lambert integration */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_vol.integrate_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            vk_vol.integrate_pipeline_layout,
                            0, 1, &fr->integrate_sets[cur], 0, NULL);
    vkCmdDispatch(cmd, gx, gy, 1u);

    VK_Vol_ImageBarrier(cmd, vk_vol.integrated_image,
                        VK_IMAGE_LAYOUT_GENERAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    vk_vol.integrated_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    vk_vol.scatter_ping ^= 1;
    vk_vol.history_primed = true;
    vk_vol.froxels_ready = true;
}

void VK_Volumetrics_RecordRaymarch(VkCommandBuffer cmd, uint32_t frame_index,
                                   VkImageView scene_depth_view)
{
    if (!vk_vol.initialized || !cmd || !vk_vol.frame_active ||
        vk_vol.effective_mode != R_VOL_MODE_RAYMARCH ||
        !vk_vol.raymarch_pipeline ||
        vk_vol.active_lru_slot < 0 ||
        vk_vol.active_lru_slot >= R_VOL_LRU_POOL_CAPACITY ||
        !scene_depth_view || frame_index >= VK_MAX_FRAMES_IN_FLIGHT) {
        return;
    }

    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!shadow_set) {
        return;
    }

    vk_vol_lru_target_t *t = &vk_vol.lru_targets[vk_vol.active_lru_slot];
    if (!t->framebuffer || !t->view || !t->width || !t->height) {
        return;
    }

    vk_vol_frame_t *fr = &vk_vol.frames[frame_index];
    if (fr->ubo_mapped) {
        memcpy(fr->ubo_mapped, &vk_vol.frame_ubo, sizeof(vk_vol.frame_ubo));
    }

    if (fr->bound_depth_view != scene_depth_view) {
        VkDescriptorImageInfo depth_info = {
            .sampler = vk_vol.depth_sampler,
            .imageView = scene_depth_view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
        VkWriteDescriptorSet w = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = fr->raymarch_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &depth_info,
        };
        vkUpdateDescriptorSets(vk_vol.ctx->device, 1, &w, 0, NULL);
        fr->bound_depth_view = scene_depth_view;
    }

    VkRenderPassBeginInfo rp = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = vk_vol.raymarch_render_pass,
        .framebuffer = t->framebuffer,
        .renderArea = { { 0, 0 }, { t->width, t->height } },
    };
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport vp = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)t->width,
        .height = (float)t->height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D sc = { { 0, 0 }, { t->width, t->height } };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_vol.raymarch_pipeline);
    VkDescriptorSet sets[2] = {
        fr->raymarch_set,
        shadow_set,
    };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_vol.raymarch_pipeline_layout,
                            0, 2, sets, 0, NULL);
    float push_sz[4] = {
        (float)t->width,
        (float)t->height,
        1.0f / (float)t->width,
        1.0f / (float)t->height,
    };
    vkCmdPushConstants(cmd, vk_vol.raymarch_pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push_sz), push_sz);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    t->initialized = true;
    vk_vol.raymarch_ready = true;
}

VkImageView VK_Volumetrics_GetFroxelImageView(void)
{
    if (vk_vol.frame_active &&
        vk_vol.effective_mode == R_VOL_MODE_FROXELS &&
        vk_vol.froxels_allocated && vk_vol.integrated_view) {
        return vk_vol.integrated_view;
    }
    return vk_vol.dummy_3d_view;
}

VkImageView VK_Volumetrics_GetRaymarchImageView(void)
{
    if (vk_vol.frame_active &&
        vk_vol.effective_mode == R_VOL_MODE_RAYMARCH &&
        vk_vol.active_lru_slot >= 0 &&
        vk_vol.active_lru_slot < R_VOL_LRU_POOL_CAPACITY &&
        vk_vol.lru_targets[vk_vol.active_lru_slot].view) {
        return vk_vol.lru_targets[vk_vol.active_lru_slot].view;
    }
    return vk_vol.dummy_2d_view;
}

VkSampler VK_Volumetrics_GetLinearSampler(void)
{
    return vk_vol.linear_sampler;
}

uint32_t VK_Volumetrics_GetResourceGeneration(void)
{
    return vk_vol.resource_generation;
}

void VK_Volumetrics_FillUniforms(float out_vol[4], float out_vol2[4])
{
    if (!vk_vol.frame_active ||
        (vk_vol.effective_mode == R_VOL_MODE_FROXELS && !vk_vol.froxels_allocated) ||
        (vk_vol.effective_mode == R_VOL_MODE_RAYMARCH &&
         (vk_vol.active_lru_slot < 0 || !vk_vol.lru_targets[vk_vol.active_lru_slot].view))) {
        Vector4Clear(out_vol);
        Vector4Clear(out_vol2);
        return;
    }
    out_vol[0] = (float)vk_vol.effective_mode;
    out_vol[1] = vk_vol.frame_ubo.limits_debug[3];
    out_vol[2] = vk_vol.frame_ubo.depth_params[0];
    out_vol[3] = vk_vol.frame_ubo.depth_params[1];

    const bool replace_active = vk_vol.frame_ubo.map_fog_params[0] > 0.5f;
    out_vol2[0] = vk_vol.frame_ubo.depth_params[2];
    out_vol2[1] = vk_vol.frame_ubo.depth_params[3];
    out_vol2[2] = replace_active
        ? vk_vol.frame_ubo.map_fog_params[1]
        : vk_vol.frame_ubo.limits_debug[2];
    out_vol2[3] = replace_active ? -0.35f : 0.35f; /* negative signals fog_replace */
}

void VK_Volumetrics_Report_f(void)
{
    R_Volumetrics_PrintReport("vulkan");
}
