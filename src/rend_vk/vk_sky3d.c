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

#include "vk_sky3d.h"
#include "vk_alloc.h"
#include "vk_pbr.h"
#include "vk_rt.h"
#include "vk_sky3d_spv.h"
#include "vk_world.h"

#include "common/files.h"
#include "renderer/image_codec.h"
#include "renderer/ktx2.h"
#include "renderer/sky3d.h"
#include "renderer/taa.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define VK_SKY3D_MAX_LOCAL_LIGHTS 4

typedef struct {
    float cam_fwd[4];      /* xyz=fwd, w=time */
    float cam_right[4];    /* xyz=right, w=tan_half_fov_x */
    float cam_up[4];       /* xyz=up, w=tan_half_fov_y */
    float cam_org[4];      /* xyz=sky_org, w=backdrop_type */
    float jitter[4];       /* xy=ndc jitter, z=linear_hdr, w=debug_mode */
    float zenith[4];       /* rgb=zenith, w=turbidity */
    float horizon[4];      /* rgb=horizon, w=mie_strength */
    float nadir[4];        /* rgb=nadir, w=mie_g */
    float sun_dir[4];      /* xyz=dir toward sun, w=disk_size */
    float sun_color[4];    /* rgb=color, w=disk_intensity */
    float atmo_extra[4];   /* x=exposure, y=stars, z=cloud_mode, w=cloud_coverage */
    float cloud_lit[4];    /* rgb=lit, w=density */
    float cloud_shadow[4]; /* rgb=shadow, w=altitude */
    float cloud_wind[4];   /* xy=wind, z=scale, w=silver_lining_g */
    float world_fog[4];    /* rgb=world_fog_color, w=world_fog_blend */
} vk_sky3d_backdrop_ubo_t;

_Static_assert(sizeof(vk_sky3d_backdrop_ubo_t) == 240,
               "vk_sky3d_backdrop_ubo_t must match std140 Sky3DBackdropUBO");

typedef struct {
    float view_proj[16];
    float cam_org[4];        /* xyz=sky_org, w=debug_mode */
    float sun_dir[4];        /* xyz=dir toward sun, w=sun_intensity */
    float sun_color[4];      /* rgb=color, w=num_local_lights */
    float amb_sky[4];        /* rgb=sky ambient, w=linear_hdr */
    float amb_ground[4];     /* rgb=ground ambient, w=world_fog_blend */
    float sky_fog[4];        /* rgb=sky_fog_color, w=density (<0 disabled) */
    float sky_fog2[4];       /* x=start, yzw=world_fog_rgb */
    float light_pos[4][4];   /* xyz=pos, w=range */
    float light_col[4][4];   /* rgb=color, w=intensity */
} vk_sky3d_frame_ubo_t;

_Static_assert(sizeof(vk_sky3d_frame_ubo_t) == 304,
               "vk_sky3d_frame_ubo_t must match std140 Sky3DFrameUBO");

typedef struct {
    float model[16];
    float normal_mat[16];
    float uv_xform[4];        /* xy=offset, zw=scale */
    float uv_rot[4];          /* x=rotation, y=has_mr, z=has_occ, w=has_emissive */
    float base_color[4];
    float emissive_factor[4]; /* rgb=factor, w=emissive_strength */
    float mat_params[4];      /* x=roughness, y=metallic, z=normal_scale, w=alpha_cutoff */
    float mat_flags[4];       /* x=unlit, y=alpha_mask, z=has_normal, w=pad */
} vk_sky3d_draw_ubo_t;

_Static_assert(sizeof(vk_sky3d_draw_ubo_t) == 224,
               "vk_sky3d_draw_ubo_t must match std140 Sky3DDrawUBO");

typedef struct {
    VkBuffer       vbo;
    VkDeviceMemory vbo_mem;
    VkBuffer       ebo;
    VkDeviceMemory ebo_mem;
    uint32_t       num_indices;
    uint64_t       vram_bytes;
} vk_sky3d_prim_t;

typedef struct {
    VkImage         albedo_img;
    VkDeviceMemory  albedo_mem;
    VkImageView     albedo_view;
    VkImage         normal_img;
    VkDeviceMemory  normal_mem;
    VkImageView     normal_view;
    VkImage         mr_img;
    VkDeviceMemory  mr_mem;
    VkImageView     mr_view;
    VkImage         occ_img;
    VkDeviceMemory  occ_mem;
    VkImageView     occ_view;
    VkImage         emissive_img;
    VkDeviceMemory  emissive_mem;
    VkImageView     emissive_view;
    bool            has_normal;
    bool            has_mr;
    bool            has_occ;
    bool            has_emissive;
    VkDescriptorSet desc_set;
    uint64_t        vram_bytes;
} vk_sky3d_mat_t;

typedef struct {
    VkBuffer        backdrop_buf;
    VkDeviceMemory  backdrop_mem;
    void           *backdrop_map;
    VkDescriptorSet backdrop_set;

    VkBuffer        frame_buf;
    VkDeviceMemory  frame_mem;
    void           *frame_map;
    VkDescriptorSet frame_set;

    VkBuffer        draw_buf;
    VkDeviceMemory  draw_mem;
    void           *draw_map;
    VkDescriptorSet draw_set;

    uint32_t        draw_count;
    bool            draw_backdrop;
    bool            prepared;
} vk_sky3d_frame_t;

typedef struct {
    vk_context_t *ctx;
    bool          initialized;
    bool          infra_ready;

    /* Layouts (created lazily on first active sky) */
    VkDescriptorSetLayout backdrop_dsl;
    VkDescriptorSetLayout frame_dsl;
    VkDescriptorSetLayout draw_dsl;
    VkDescriptorSetLayout mat_dsl;

    VkPipelineLayout mask_layout;
    VkPipelineLayout depth_layout;
    VkPipelineLayout backdrop_layout;
    VkPipelineLayout mesh_layout;

    /* Always-valid 1x1 fallbacks (created lazily with infra) */
    VkImage         white_img;
    VkDeviceMemory  white_mem;
    VkImageView     white_view;
    VkImage         flat_norm_img;
    VkDeviceMemory  flat_norm_mem;
    VkImageView     flat_norm_view;
    VkSampler       sampler;

    /* Scene-pass pipelines (rebuilt on swapchain/MRT/sample changes) */
    bool                scene_pipes_ready;
    VkRenderPass        pipes_render_pass;
    VkRenderPass        pipes_single_render_pass;
    VkSampleCountFlagBits pipes_samples;
    bool                pipes_mrt;
    uint32_t            pipes_world_vb_stride;

    VkPipeline pipe_mask;
    VkPipeline pipe_mask_single;
    VkPipeline pipe_depth_clear;
    VkPipeline pipe_depth_clear_single;
    VkPipeline pipe_depth_restore;
    VkPipeline pipe_depth_restore_single;
    VkPipeline pipe_backdrop;
    VkPipeline pipe_backdrop_single;
    VkPipeline pipe_mesh[4];        /* bit0=alpha_blend, bit1=double_sided */
    VkPipeline pipe_mesh_single[4];

    /* Per-frame UBO rings & descriptor pool (allocated lazily with scene) */
    VkDescriptorPool frame_pool;
    uint32_t         draw_ubo_stride;
    uint32_t         draw_ubo_cap;
    vk_sky3d_frame_t frames[VK_MAX_FRAMES_IN_FLIGHT];

    /* Uploaded 3D sky scene geometry & materials */
    uint32_t          uploaded_gen;
    bool              ibl_baked_for_gen;
    bool              baked_cube_uploaded;
    vk_sky3d_prim_t  *prims;
    uint32_t          num_prims;
    vk_sky3d_mat_t   *mats;
    uint32_t          num_mats;
    VkDescriptorPool  mat_pool;
    VkDescriptorSet   default_mat_set;
    uint64_t          scene_vram_bytes;

    /* Per-frame draw list scratch (keyed by frame slot so record matches prepare) */
    r_sky3d_draw_item_t *frame_draws[VK_MAX_FRAMES_IN_FLIGHT];
    uint32_t             frame_draws_cap[VK_MAX_FRAMES_IN_FLIGHT];
} vk_sky3d_state_t;

static vk_sky3d_state_t vk_s3d;

/* =========================================================================
 * Low-level Helpers
 * ========================================================================= */

static bool vk_sky3d_depth_has_stencil(VkFormat fmt)
{
    return fmt == VK_FORMAT_D24_UNORM_S8_UINT ||
           fmt == VK_FORMAT_D32_SFLOAT_S8_UINT ||
           fmt == VK_FORMAT_D16_UNORM_S8_UINT;
}

static uint32_t vk_sky3d_align_up(uint32_t v, uint32_t align)
{
    if (align <= 1u) return v;
    return (v + align - 1u) & ~(align - 1u);
}

static VkShaderModule vk_sky3d_create_shader(VkDevice device, const uint32_t *code, size_t size)
{
    VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = size,
        .pCode = code,
    };
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &ci, NULL, &mod) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return mod;
}

static bool vk_sky3d_begin_oneshot(VkCommandBuffer *out_cmd)
{
    if (!vk_s3d.ctx || !vk_s3d.ctx->device || !vk_s3d.ctx->command_pool) {
        return false;
    }
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk_s3d.ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1u,
    };
    if (vkAllocateCommandBuffers(vk_s3d.ctx->device, &ai, out_cmd) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vkBeginCommandBuffer(*out_cmd, &bi) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk_s3d.ctx->device, vk_s3d.ctx->command_pool, 1u, out_cmd);
        *out_cmd = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static bool vk_sky3d_end_oneshot(VkCommandBuffer cmd)
{
    if (!vk_s3d.ctx || !vk_s3d.ctx->device || !cmd) return false;
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk_s3d.ctx->device, vk_s3d.ctx->command_pool, 1u, &cmd);
        return false;
    }
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(vk_s3d.ctx->device, &fi, NULL, &fence) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk_s3d.ctx->device, vk_s3d.ctx->command_pool, 1u, &cmd);
        return false;
    }
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1u,
        .pCommandBuffers = &cmd,
    };
    bool ok = (vkQueueSubmit(vk_s3d.ctx->graphics_queue, 1u, &si, fence) == VK_SUCCESS);
    if (ok) {
        vkWaitForFences(vk_s3d.ctx->device, 1u, &fence, VK_TRUE, UINT64_MAX);
    }
    vkDestroyFence(vk_s3d.ctx->device, fence, NULL);
    vkFreeCommandBuffers(vk_s3d.ctx->device, vk_s3d.ctx->command_pool, 1u, &cmd);
    return ok;
}

static bool vk_sky3d_create_host_buffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                        const char *tag,
                                        VkBuffer *out_buf, VkDeviceMemory *out_mem,
                                        void **out_map)
{
    vk_context_t *ctx = vk_s3d.ctx;
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &bci, NULL, out_buf) != VK_SUCCESS) {
        return false;
    }
    if (!VK_Alloc_BindBufferTracked(ctx, *out_buf,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    out_mem, out_map, tag) ||
        (out_map && !*out_map)) {
        vkDestroyBuffer(ctx->device, *out_buf, NULL);
        VK_Alloc_FreeBuffer(ctx, *out_buf);
        *out_buf = VK_NULL_HANDLE;
        if (out_mem) *out_mem = VK_NULL_HANDLE;
        if (out_map) *out_map = NULL;
        return false;
    }
    return true;
}

static void vk_sky3d_destroy_buffer(VkBuffer *buf, VkDeviceMemory *mem, void **map)
{
    if (vk_s3d.ctx && vk_s3d.ctx->device && buf && *buf) {
        VkBuffer handle = *buf;
        vkDestroyBuffer(vk_s3d.ctx->device, handle, NULL);
        VK_Alloc_FreeBuffer(vk_s3d.ctx, handle);
    }
    if (buf) *buf = VK_NULL_HANDLE;
    if (mem) *mem = VK_NULL_HANDLE;
    if (map) *map = NULL;
}

static bool vk_sky3d_upload_device_buffer(const void *src, VkDeviceSize size,
                                          VkBufferUsageFlags usage, const char *tag,
                                          VkBuffer *out_buf, VkDeviceMemory *out_mem)
{
    vk_context_t *ctx = vk_s3d.ctx;
    if (!ctx || !ctx->device || !src || size == 0) return false;

    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void *staging_map = NULL;
    if (!vk_sky3d_create_host_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     "sky3d_staging", &staging, &staging_mem, &staging_map)) {
        return false;
    }
    memcpy(staging_map, src, (size_t)size);

    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &bci, NULL, out_buf) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(ctx, *out_buf, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    out_mem, NULL, tag)) {
        if (*out_buf) {
            vkDestroyBuffer(ctx->device, *out_buf, NULL);
            VK_Alloc_FreeBuffer(ctx, *out_buf);
            *out_buf = VK_NULL_HANDLE;
        }
        vk_sky3d_destroy_buffer(&staging, &staging_mem, &staging_map);
        return false;
    }

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    bool ok = false;
    if (vk_sky3d_begin_oneshot(&cmd)) {
        VkBufferCopy copy = { 0, 0, size };
        vkCmdCopyBuffer(cmd, staging, *out_buf, 1u, &copy);
        ok = vk_sky3d_end_oneshot(cmd);
    }

    vk_sky3d_destroy_buffer(&staging, &staging_mem, &staging_map);
    if (!ok) {
        vk_sky3d_destroy_buffer(out_buf, out_mem, NULL);
    }
    return ok;
}

/* =========================================================================
 * Static Layouts & 1x1 Fallbacks (Lazy Init)
 * ========================================================================= */

static void vk_sky3d_destroy_scene_pipelines(void)
{
    if (!vk_s3d.ctx || !vk_s3d.ctx->device) {
        vk_s3d.scene_pipes_ready = false;
        return;
    }
    VkDevice dev = vk_s3d.ctx->device;
    VkPipeline *all[] = {
        &vk_s3d.pipe_mask, &vk_s3d.pipe_mask_single,
        &vk_s3d.pipe_depth_clear, &vk_s3d.pipe_depth_clear_single,
        &vk_s3d.pipe_depth_restore, &vk_s3d.pipe_depth_restore_single,
        &vk_s3d.pipe_backdrop, &vk_s3d.pipe_backdrop_single,
        &vk_s3d.pipe_mesh[0], &vk_s3d.pipe_mesh_single[0],
        &vk_s3d.pipe_mesh[1], &vk_s3d.pipe_mesh_single[1],
        &vk_s3d.pipe_mesh[2], &vk_s3d.pipe_mesh_single[2],
        &vk_s3d.pipe_mesh[3], &vk_s3d.pipe_mesh_single[3],
    };
    for (size_t i = 0; i < q_countof(all); ++i) {
        if (*all[i]) {
            vkDestroyPipeline(dev, *all[i], NULL);
            *all[i] = VK_NULL_HANDLE;
        }
    }
    vk_s3d.scene_pipes_ready = false;
    vk_s3d.pipes_render_pass = VK_NULL_HANDLE;
    vk_s3d.pipes_single_render_pass = VK_NULL_HANDLE;
}

static bool vk_sky3d_ensure_infra(void)
{
    if (vk_s3d.infra_ready) return true;
    vk_context_t *ctx = vk_s3d.ctx;
    if (!ctx || !ctx->device) return false;
    VkDevice dev = ctx->device;

    /* 1x1 white & flat-normal fallback images */
    static const byte white_px[4] = { 255, 255, 255, 255 };
    static const byte flat_norm_px[4] = { 128, 128, 255, 255 };
    if (!VK_PBR_UploadImage2D(white_px, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, 4u, false,
                              &vk_s3d.white_img, &vk_s3d.white_mem, &vk_s3d.white_view) ||
        !VK_PBR_UploadImage2D(flat_norm_px, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, 4u, false,
                              &vk_s3d.flat_norm_img, &vk_s3d.flat_norm_mem, &vk_s3d.flat_norm_view)) {
        return false;
    }

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .anisotropyEnable = ctx->sampler_anisotropy_supported ? VK_TRUE : VK_FALSE,
        .maxAnisotropy = ctx->sampler_anisotropy_supported ? min(ctx->max_sampler_anisotropy, 8.0f) : 1.0f,
        .maxLod = 16.0f,
    };
    if (vkCreateSampler(dev, &sci, NULL, &vk_s3d.sampler) != VK_SUCCESS) {
        return false;
    }

    /* Descriptor set layouts */
    VkDescriptorSetLayoutBinding b_backdrop = {
        .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorSetLayoutCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &b_backdrop,
    };
    if (vkCreateDescriptorSetLayout(dev, &dci, NULL, &vk_s3d.backdrop_dsl) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding b_frame = {
        .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    dci.pBindings = &b_frame;
    if (vkCreateDescriptorSetLayout(dev, &dci, NULL, &vk_s3d.frame_dsl) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding b_draw = {
        .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    dci.pBindings = &b_draw;
    if (vkCreateDescriptorSetLayout(dev, &dci, NULL, &vk_s3d.draw_dsl) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding b_mat[5];
    for (uint32_t i = 0; i < 5u; ++i) {
        b_mat[i] = (VkDescriptorSetLayoutBinding){
            .binding = i,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
    }
    VkDescriptorSetLayoutCreateInfo mdci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 5u, .pBindings = b_mat,
    };
    if (vkCreateDescriptorSetLayout(dev, &mdci, NULL, &vk_s3d.mat_dsl) != VK_SUCCESS) {
        return false;
    }

    /* Pipeline layouts */
    VkPushConstantRange mask_pc = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0, .size = 64u,
    };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1u, .pPushConstantRanges = &mask_pc,
    };
    if (vkCreatePipelineLayout(dev, &plci, NULL, &vk_s3d.mask_layout) != VK_SUCCESS) {
        return false;
    }

    plci.pushConstantRangeCount = 0;
    plci.pPushConstantRanges = NULL;
    if (vkCreatePipelineLayout(dev, &plci, NULL, &vk_s3d.depth_layout) != VK_SUCCESS) {
        return false;
    }

    plci.setLayoutCount = 1u;
    plci.pSetLayouts = &vk_s3d.backdrop_dsl;
    if (vkCreatePipelineLayout(dev, &plci, NULL, &vk_s3d.backdrop_layout) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayout mesh_sets[3] = {
        vk_s3d.frame_dsl, vk_s3d.draw_dsl, vk_s3d.mat_dsl
    };
    plci.setLayoutCount = 3u;
    plci.pSetLayouts = mesh_sets;
    if (vkCreatePipelineLayout(dev, &plci, NULL, &vk_s3d.mesh_layout) != VK_SUCCESS) {
        return false;
    }

    /* Query minUniformBufferOffsetAlignment for dynamic draw UBO stride */
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(ctx->physical_device, &props);
    uint32_t min_align = (uint32_t)max((VkDeviceSize)256u, props.limits.minUniformBufferOffsetAlignment);
    vk_s3d.draw_ubo_stride = vk_sky3d_align_up((uint32_t)sizeof(vk_sky3d_draw_ubo_t), min_align);

    vk_s3d.infra_ready = true;
    return true;
}

/* =========================================================================
 * Pipeline Builders (Shared Between Scene Pass & Cubemap Bake Pass)
 * ========================================================================= */

static VkPipeline vk_sky3d_build_backdrop_pipeline(VkRenderPass rp,
                                                   VkSampleCountFlagBits samples,
                                                   bool mrt,
                                                   bool use_stencil)
{
    vk_context_t *ctx = vk_s3d.ctx;
    VkDevice dev = ctx->device;
    VkShaderModule vs = vk_sky3d_create_shader(dev, vk_sky3d_backdrop_vert_spv, vk_sky3d_backdrop_vert_spv_size);
    VkShaderModule fs = mrt
        ? vk_sky3d_create_shader(dev, vk_sky3d_backdrop_mrt_frag_spv, vk_sky3d_backdrop_mrt_frag_spv_size)
        : vk_sky3d_create_shader(dev, vk_sky3d_backdrop_frag_spv, vk_sky3d_backdrop_frag_spv_size);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(dev, vs, NULL);
        if (fs) vkDestroyShaderModule(dev, fs, NULL);
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u, .scissorCount = 1u,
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
        .rasterizationSamples = samples,
    };
    VkStencilOpState st_eq = {
        .failOp = VK_STENCIL_OP_KEEP,
        .passOp = VK_STENCIL_OP_KEEP,
        .depthFailOp = VK_STENCIL_OP_KEEP,
        .compareOp = VK_COMPARE_OP_EQUAL,
        .compareMask = R_SKY3D_STENCIL_BIT,
        .writeMask = 0u,
        .reference = R_SKY3D_STENCIL_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
        .stencilTestEnable = use_stencil ? VK_TRUE : VK_FALSE,
        .front = st_eq,
        .back = st_eq,
    };
    VkPipelineColorBlendAttachmentState blends[2] = {
        { .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT },
        { .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT },
    };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = blends,
    };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2u, .pDynamicStates = dyn,
    };
    VkGraphicsPipelineCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2u, .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dsi,
        .layout = vk_s3d.backdrop_layout,
        .renderPass = rp,
        .subpass = 0u,
    };
    VkPipeline out = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(dev, ctx->pipeline_cache, 1u, &pci, NULL, &out) != VK_SUCCESS) {
        out = VK_NULL_HANDLE;
    }
    vkDestroyShaderModule(dev, vs, NULL);
    vkDestroyShaderModule(dev, fs, NULL);
    return out;
}

static VkPipeline vk_sky3d_build_mesh_pipeline(VkRenderPass rp,
                                               VkSampleCountFlagBits samples,
                                               bool mrt,
                                               bool use_stencil,
                                               bool alpha_blend,
                                               bool double_sided)
{
    vk_context_t *ctx = vk_s3d.ctx;
    VkDevice dev = ctx->device;
    VkShaderModule vs = vk_sky3d_create_shader(dev, vk_sky3d_mesh_vert_spv, vk_sky3d_mesh_vert_spv_size);
    VkShaderModule fs = mrt
        ? vk_sky3d_create_shader(dev, vk_sky3d_mesh_mrt_frag_spv, vk_sky3d_mesh_mrt_frag_spv_size)
        : vk_sky3d_create_shader(dev, vk_sky3d_mesh_frag_spv, vk_sky3d_mesh_frag_spv_size);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(dev, vs, NULL);
        if (fs) vkDestroyShaderModule(dev, fs, NULL);
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription bind = {
        .binding = 0u,
        .stride = (uint32_t)sizeof(r_gltf_vertex_t),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attrs[4] = {
        { 0u, 0u, VK_FORMAT_R32G32B32_SFLOAT,    (uint32_t)offsetof(r_gltf_vertex_t, pos) },
        { 1u, 0u, VK_FORMAT_R32G32B32_SFLOAT,    (uint32_t)offsetof(r_gltf_vertex_t, normal) },
        { 2u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(r_gltf_vertex_t, tangent) },
        { 3u, 0u, VK_FORMAT_R32G32_SFLOAT,       (uint32_t)offsetof(r_gltf_vertex_t, uv) },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1u, .pVertexBindingDescriptions = &bind,
        .vertexAttributeDescriptionCount = 4u, .pVertexAttributeDescriptions = attrs,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u, .scissorCount = 1u,
    };
    /* Negative-Y viewport + glTF right-handed CCW meshes => BACK_BIT culls backfaces */
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = double_sided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = samples,
    };
    VkStencilOpState st_eq = {
        .failOp = VK_STENCIL_OP_KEEP,
        .passOp = VK_STENCIL_OP_KEEP,
        .depthFailOp = VK_STENCIL_OP_KEEP,
        .compareOp = VK_COMPARE_OP_EQUAL,
        .compareMask = R_SKY3D_STENCIL_BIT,
        .writeMask = 0u,
        .reference = R_SKY3D_STENCIL_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = alpha_blend ? VK_FALSE : VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
        .stencilTestEnable = use_stencil ? VK_TRUE : VK_FALSE,
        .front = st_eq,
        .back = st_eq,
    };
    VkPipelineColorBlendAttachmentState blend_att = {
        .blendEnable = alpha_blend ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState blends[2] = { blend_att, blend_att };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = blends,
    };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2u, .pDynamicStates = dyn,
    };
    VkGraphicsPipelineCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2u, .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dsi,
        .layout = vk_s3d.mesh_layout,
        .renderPass = rp,
        .subpass = 0u,
    };
    VkPipeline out = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(dev, ctx->pipeline_cache, 1u, &pci, NULL, &out) != VK_SUCCESS) {
        out = VK_NULL_HANDLE;
    }
    vkDestroyShaderModule(dev, vs, NULL);
    vkDestroyShaderModule(dev, fs, NULL);
    return out;
}

static VkPipeline vk_sky3d_build_mask_pipeline(VkRenderPass rp,
                                               VkSampleCountFlagBits samples,
                                               bool mrt,
                                               uint32_t world_vb_stride)
{
    vk_context_t *ctx = vk_s3d.ctx;
    VkDevice dev = ctx->device;
    VkShaderModule vs = vk_sky3d_create_shader(dev, vk_sky3d_mask_vert_spv, vk_sky3d_mask_vert_spv_size);
    VkShaderModule fs = mrt
        ? vk_sky3d_create_shader(dev, vk_sky3d_mask_mrt_frag_spv, vk_sky3d_mask_mrt_frag_spv_size)
        : vk_sky3d_create_shader(dev, vk_sky3d_mask_frag_spv, vk_sky3d_mask_frag_spv_size);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(dev, vs, NULL);
        if (fs) vkDestroyShaderModule(dev, fs, NULL);
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription bind = {
        .binding = 0u,
        .stride = world_vb_stride,
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attr = {
        0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1u, .pVertexBindingDescriptions = &bind,
        .vertexAttributeDescriptionCount = 1u, .pVertexAttributeDescriptions = &attr,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u, .scissorCount = 1u,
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
        .rasterizationSamples = samples,
    };
    VkStencilOpState st_mark = {
        .failOp = VK_STENCIL_OP_KEEP,
        .passOp = VK_STENCIL_OP_REPLACE,
        .depthFailOp = VK_STENCIL_OP_KEEP,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        .compareMask = 0xFFu,
        .writeMask = R_SKY3D_STENCIL_BIT,
        .reference = R_SKY3D_STENCIL_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
        .stencilTestEnable = VK_TRUE,
        .front = st_mark,
        .back = st_mark,
    };
    VkPipelineColorBlendAttachmentState blends[2] = { { 0 }, { 0 } };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = blends,
    };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2u, .pDynamicStates = dyn,
    };
    VkGraphicsPipelineCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2u, .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dsi,
        .layout = vk_s3d.mask_layout,
        .renderPass = rp,
        .subpass = 0u,
    };
    VkPipeline out = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(dev, ctx->pipeline_cache, 1u, &pci, NULL, &out) != VK_SUCCESS) {
        out = VK_NULL_HANDLE;
    }
    vkDestroyShaderModule(dev, vs, NULL);
    vkDestroyShaderModule(dev, fs, NULL);
    return out;
}

static VkPipeline vk_sky3d_build_depth_pipeline(VkRenderPass rp,
                                                VkSampleCountFlagBits samples,
                                                bool mrt,
                                                bool clear_stencil_bit)
{
    vk_context_t *ctx = vk_s3d.ctx;
    VkDevice dev = ctx->device;
    VkShaderModule vs = vk_sky3d_create_shader(dev, vk_sky3d_depth_vert_spv, vk_sky3d_depth_vert_spv_size);
    VkShaderModule fs = mrt
        ? vk_sky3d_create_shader(dev, vk_sky3d_mask_mrt_frag_spv, vk_sky3d_mask_mrt_frag_spv_size)
        : vk_sky3d_create_shader(dev, vk_sky3d_mask_frag_spv, vk_sky3d_mask_frag_spv_size);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(dev, vs, NULL);
        if (fs) vkDestroyShaderModule(dev, fs, NULL);
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u, .scissorCount = 1u,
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
        .rasterizationSamples = samples,
    };
    VkStencilOpState st = {
        .failOp = VK_STENCIL_OP_KEEP,
        .passOp = clear_stencil_bit ? VK_STENCIL_OP_ZERO : VK_STENCIL_OP_KEEP,
        .depthFailOp = VK_STENCIL_OP_KEEP,
        .compareOp = VK_COMPARE_OP_EQUAL,
        .compareMask = R_SKY3D_STENCIL_BIT,
        .writeMask = clear_stencil_bit ? R_SKY3D_STENCIL_BIT : 0u,
        .reference = R_SKY3D_STENCIL_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
        .stencilTestEnable = VK_TRUE,
        .front = st,
        .back = st,
    };
    VkPipelineColorBlendAttachmentState blends[2] = { { 0 }, { 0 } };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = blends,
    };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2u, .pDynamicStates = dyn,
    };
    VkGraphicsPipelineCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2u, .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dsi,
        .layout = vk_s3d.depth_layout,
        .renderPass = rp,
        .subpass = 0u,
    };
    VkPipeline out = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(dev, ctx->pipeline_cache, 1u, &pci, NULL, &out) != VK_SUCCESS) {
        out = VK_NULL_HANDLE;
    }
    vkDestroyShaderModule(dev, vs, NULL);
    vkDestroyShaderModule(dev, fs, NULL);
    return out;
}

static bool vk_sky3d_ensure_scene_pipelines(void)
{
    vk_context_t *ctx = vk_s3d.ctx;
    if (!ctx || !ctx->device || !ctx->scene_render_pass) return false;
    if (!vk_sky3d_depth_has_stencil(ctx->swapchain.depth_format)) return false;

    uint32_t vb_stride = 0;
    (void)VK_World_GetStaticVertexBuffer(&vb_stride);
    if (vb_stride == 0) vb_stride = 48u;

    const bool mrt = ctx->scene_bloom_mrt_active;
    if (vk_s3d.scene_pipes_ready &&
        vk_s3d.pipes_render_pass == ctx->scene_render_pass &&
        vk_s3d.pipes_single_render_pass == ctx->scene_single_sample_render_pass &&
        vk_s3d.pipes_samples == ctx->scene_samples &&
        vk_s3d.pipes_mrt == mrt &&
        vk_s3d.pipes_world_vb_stride == vb_stride) {
        return true;
    }

    vk_sky3d_destroy_scene_pipelines();
    if (!vk_sky3d_ensure_infra()) return false;

    vk_s3d.pipe_mask          = vk_sky3d_build_mask_pipeline(ctx->scene_render_pass, ctx->scene_samples, mrt, vb_stride);
    vk_s3d.pipe_depth_clear   = vk_sky3d_build_depth_pipeline(ctx->scene_render_pass, ctx->scene_samples, mrt, false);
    vk_s3d.pipe_depth_restore = vk_sky3d_build_depth_pipeline(ctx->scene_render_pass, ctx->scene_samples, mrt, true);
    vk_s3d.pipe_backdrop      = vk_sky3d_build_backdrop_pipeline(ctx->scene_render_pass, ctx->scene_samples, mrt, true);

    bool ok = vk_s3d.pipe_mask && vk_s3d.pipe_depth_clear &&
              vk_s3d.pipe_depth_restore && vk_s3d.pipe_backdrop;
    for (int i = 0; i < 4 && ok; ++i) {
        vk_s3d.pipe_mesh[i] = vk_sky3d_build_mesh_pipeline(ctx->scene_render_pass, ctx->scene_samples,
                                                           mrt, true, (i & 1) != 0, (i & 2) != 0);
        ok = (vk_s3d.pipe_mesh[i] != VK_NULL_HANDLE);
    }

    if (ok && ctx->scene_single_sample_render_pass) {
        vk_s3d.pipe_mask_single          = vk_sky3d_build_mask_pipeline(ctx->scene_single_sample_render_pass, VK_SAMPLE_COUNT_1_BIT, mrt, vb_stride);
        vk_s3d.pipe_depth_clear_single   = vk_sky3d_build_depth_pipeline(ctx->scene_single_sample_render_pass, VK_SAMPLE_COUNT_1_BIT, mrt, false);
        vk_s3d.pipe_depth_restore_single = vk_sky3d_build_depth_pipeline(ctx->scene_single_sample_render_pass, VK_SAMPLE_COUNT_1_BIT, mrt, true);
        vk_s3d.pipe_backdrop_single      = vk_sky3d_build_backdrop_pipeline(ctx->scene_single_sample_render_pass, VK_SAMPLE_COUNT_1_BIT, mrt, true);
        ok = vk_s3d.pipe_mask_single && vk_s3d.pipe_depth_clear_single &&
             vk_s3d.pipe_depth_restore_single && vk_s3d.pipe_backdrop_single;
        for (int i = 0; i < 4 && ok; ++i) {
            vk_s3d.pipe_mesh_single[i] = vk_sky3d_build_mesh_pipeline(ctx->scene_single_sample_render_pass,
                                                                      VK_SAMPLE_COUNT_1_BIT, mrt, true,
                                                                      (i & 1) != 0, (i & 2) != 0);
            ok = (vk_s3d.pipe_mesh_single[i] != VK_NULL_HANDLE);
        }
    }

    if (!ok) {
        vk_sky3d_destroy_scene_pipelines();
        return false;
    }

    vk_s3d.scene_pipes_ready = true;
    vk_s3d.pipes_render_pass = ctx->scene_render_pass;
    vk_s3d.pipes_single_render_pass = ctx->scene_single_sample_render_pass;
    vk_s3d.pipes_samples = ctx->scene_samples;
    vk_s3d.pipes_mrt = mrt;
    vk_s3d.pipes_world_vb_stride = vb_stride;
    return true;
}

/* =========================================================================
 * Per-Frame UBO Rings & glTF Scene GPU Upload
 * ========================================================================= */

static void vk_sky3d_free_frame_ubos(void)
{
    vk_context_t *ctx = vk_s3d.ctx;
    for (uint32_t fi = 0; fi < VK_MAX_FRAMES_IN_FLIGHT; ++fi) {
        vk_sky3d_destroy_buffer(&vk_s3d.frames[fi].backdrop_buf,
                                &vk_s3d.frames[fi].backdrop_mem,
                                &vk_s3d.frames[fi].backdrop_map);
        vk_sky3d_destroy_buffer(&vk_s3d.frames[fi].frame_buf,
                                &vk_s3d.frames[fi].frame_mem,
                                &vk_s3d.frames[fi].frame_map);
        vk_sky3d_destroy_buffer(&vk_s3d.frames[fi].draw_buf,
                                &vk_s3d.frames[fi].draw_mem,
                                &vk_s3d.frames[fi].draw_map);
        vk_s3d.frames[fi].backdrop_set = VK_NULL_HANDLE;
        vk_s3d.frames[fi].frame_set = VK_NULL_HANDLE;
        vk_s3d.frames[fi].draw_set = VK_NULL_HANDLE;
        vk_s3d.frames[fi].prepared = false;
        vk_s3d.frames[fi].draw_count = 0;
    }
    if (ctx && ctx->device && vk_s3d.frame_pool) {
        vkDestroyDescriptorPool(ctx->device, vk_s3d.frame_pool, NULL);
        vk_s3d.frame_pool = VK_NULL_HANDLE;
    }
    vk_s3d.draw_ubo_cap = 0;
}

static bool vk_sky3d_ensure_frame_ubos(uint32_t min_draws)
{
    vk_context_t *ctx = vk_s3d.ctx;
    if (!ctx || !ctx->device || !vk_sky3d_ensure_infra()) return false;
    uint32_t cap = max(min_draws, 256u);
    if (cap > R_SKY3D_MAX_DRAW_INSTANCES) cap = R_SKY3D_MAX_DRAW_INSTANCES;
    if (vk_s3d.frame_pool && vk_s3d.draw_ubo_cap >= cap) {
        return true;
    }

    vk_sky3d_free_frame_ubos();
    VkDevice dev = ctx->device;

    VkDescriptorPoolSize sizes[2] = {
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         VK_MAX_FRAMES_IN_FLIGHT * 2u },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_MAX_FRAMES_IN_FLIGHT },
    };
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = VK_MAX_FRAMES_IN_FLIGHT * 3u,
        .poolSizeCount = 2u, .pPoolSizes = sizes,
    };
    if (vkCreateDescriptorPool(dev, &dpci, NULL, &vk_s3d.frame_pool) != VK_SUCCESS) {
        return false;
    }

    const VkDeviceSize draw_bytes = (VkDeviceSize)vk_s3d.draw_ubo_stride * (VkDeviceSize)cap;
    for (uint32_t fi = 0; fi < VK_MAX_FRAMES_IN_FLIGHT; ++fi) {
        vk_sky3d_frame_t *fr = &vk_s3d.frames[fi];
        if (!vk_sky3d_create_host_buffer(sizeof(vk_sky3d_backdrop_ubo_t), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                         "sky3d_backdrop_ubo", &fr->backdrop_buf, &fr->backdrop_mem, &fr->backdrop_map) ||
            !vk_sky3d_create_host_buffer(sizeof(vk_sky3d_frame_ubo_t), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                         "sky3d_frame_ubo", &fr->frame_buf, &fr->frame_mem, &fr->frame_map) ||
            !vk_sky3d_create_host_buffer(draw_bytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                         "sky3d_draw_ubo", &fr->draw_buf, &fr->draw_mem, &fr->draw_map)) {
            vk_sky3d_free_frame_ubos();
            return false;
        }

        VkDescriptorSetLayout dsls[3] = { vk_s3d.backdrop_dsl, vk_s3d.frame_dsl, vk_s3d.draw_dsl };
        VkDescriptorSet sets[3] = { VK_NULL_HANDLE };
        VkDescriptorSetAllocateInfo dsai = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = vk_s3d.frame_pool,
            .descriptorSetCount = 3u, .pSetLayouts = dsls,
        };
        if (vkAllocateDescriptorSets(dev, &dsai, sets) != VK_SUCCESS) {
            vk_sky3d_free_frame_ubos();
            return false;
        }
        fr->backdrop_set = sets[0];
        fr->frame_set    = sets[1];
        fr->draw_set     = sets[2];

        VkDescriptorBufferInfo bi_b = { fr->backdrop_buf, 0, sizeof(vk_sky3d_backdrop_ubo_t) };
        VkDescriptorBufferInfo bi_f = { fr->frame_buf, 0, sizeof(vk_sky3d_frame_ubo_t) };
        VkDescriptorBufferInfo bi_d = { fr->draw_buf, 0, sizeof(vk_sky3d_draw_ubo_t) };
        VkWriteDescriptorSet w[3] = {
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = fr->backdrop_set,
              .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi_b },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = fr->frame_set,
              .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi_f },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = fr->draw_set,
              .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &bi_d },
        };
        vkUpdateDescriptorSets(dev, 3u, w, 0, NULL);
    }

    vk_s3d.draw_ubo_cap = cap;
    return true;
}

static void vk_sky3d_free_scene_gpu(void)
{
    vk_context_t *ctx = vk_s3d.ctx;
    if (vk_s3d.prims) {
        for (uint32_t i = 0; i < vk_s3d.num_prims; ++i) {
            vk_sky3d_destroy_buffer(&vk_s3d.prims[i].vbo, &vk_s3d.prims[i].vbo_mem, NULL);
            vk_sky3d_destroy_buffer(&vk_s3d.prims[i].ebo, &vk_s3d.prims[i].ebo_mem, NULL);
        }
        free(vk_s3d.prims);
        vk_s3d.prims = NULL;
        vk_s3d.num_prims = 0;
    }
    if (vk_s3d.mats) {
        for (uint32_t i = 0; i < vk_s3d.num_mats; ++i) {
            vk_sky3d_mat_t *m = &vk_s3d.mats[i];
            if (m->albedo_img)   VK_PBR_DestroyImage(&m->albedo_img,   &m->albedo_mem,   &m->albedo_view);
            if (m->normal_img)   VK_PBR_DestroyImage(&m->normal_img,   &m->normal_mem,   &m->normal_view);
            if (m->mr_img)       VK_PBR_DestroyImage(&m->mr_img,       &m->mr_mem,       &m->mr_view);
            if (m->occ_img)      VK_PBR_DestroyImage(&m->occ_img,      &m->occ_mem,      &m->occ_view);
            if (m->emissive_img) VK_PBR_DestroyImage(&m->emissive_img, &m->emissive_mem, &m->emissive_view);
        }
        free(vk_s3d.mats);
        vk_s3d.mats = NULL;
        vk_s3d.num_mats = 0;
    }
    if (ctx && ctx->device && vk_s3d.mat_pool) {
        vkDestroyDescriptorPool(ctx->device, vk_s3d.mat_pool, NULL);
        vk_s3d.mat_pool = VK_NULL_HANDLE;
    }
    vk_s3d.default_mat_set = VK_NULL_HANDLE;
    vk_s3d.scene_vram_bytes = 0;
    vk_s3d.uploaded_gen = 0;
    vk_s3d.ibl_baked_for_gen = false;
}

static bool vk_sky3d_load_gltf_tex(const r_gltf_model_t *gm,
                                   const char *uri,
                                   int img_idx,
                                   VkImage *out_img,
                                   VkDeviceMemory *out_mem,
                                   VkImageView *out_view,
                                   uint64_t *out_bytes)
{
    const byte *raw = NULL;
    size_t raw_size = 0;
    char ext[16] = { 0 };
    byte *vfs_raw = NULL;

    if (gm && img_idx >= 0 && (uint32_t)img_idx < gm->num_embedded_images) {
        const r_gltf_embedded_image_t *im = &gm->embedded_images[img_idx];
        if (im->data && im->size > 0) {
            raw = im->data;
            raw_size = im->size;
            if (im->mime_type[0]) {
                if (strstr(im->mime_type, "ktx2"))      Q_strlcpy(ext, ".ktx2", sizeof(ext));
                else if (strstr(im->mime_type, "png"))  Q_strlcpy(ext, ".png", sizeof(ext));
                else if (strstr(im->mime_type, "jpeg") || strstr(im->mime_type, "jpg")) Q_strlcpy(ext, ".jpg", sizeof(ext));
                else if (strstr(im->mime_type, "tga"))  Q_strlcpy(ext, ".tga", sizeof(ext));
                else if (strstr(im->mime_type, "dds"))  Q_strlcpy(ext, ".dds", sizeof(ext));
            }
        }
    }

    if (!raw && uri && uri[0]) {
        char path[MAX_QPATH];
        if (gm && gm->source_path[0] && !strchr(uri, ':') && uri[0] != '/') {
            const char *slash = strrchr(gm->source_path, '/');
            if (slash) {
                size_t dlen = (size_t)(slash - gm->source_path + 1);
                if (dlen < sizeof(path)) {
                    memcpy(path, gm->source_path, dlen);
                    Q_strlcpy(path + dlen, uri, sizeof(path) - dlen);
                } else {
                    Q_strlcpy(path, uri, sizeof(path));
                }
            } else {
                Q_strlcpy(path, uri, sizeof(path));
            }
        } else {
            Q_strlcpy(path, uri, sizeof(path));
        }
        int flen = FS_LoadFile(path, (void **)&vfs_raw);
        if (flen > 0 && vfs_raw) {
            raw = vfs_raw;
            raw_size = (size_t)flen;
            const char *dot = strrchr(path, '.');
            if (dot) Q_strlcpy(ext, dot, sizeof(ext));
        }
    }

    if (!raw || raw_size == 0) {
        if (vfs_raw) FS_FreeFile(vfs_raw);
        return false;
    }

    bool ok = false;
    int dec_w = 0, dec_h = 0;
    byte *dec_rgba = NULL;
    if (R_ImageCodec_DecodeMemoryMalloc(raw, raw_size, ext[0] ? ext : NULL,
                                        &dec_w, &dec_h, &dec_rgba, NULL) &&
        dec_rgba && dec_w > 0 && dec_h > 0) {
        ok = VK_PBR_UploadImage2D(dec_rgba, dec_w, dec_h,
                                  VK_FORMAT_R8G8B8A8_UNORM, 4u, true,
                                  out_img, out_mem, out_view);
        if (ok && out_bytes) {
            *out_bytes += (uint64_t)dec_w * (uint64_t)dec_h * 4u * 4u / 3u;
        }
        free(dec_rgba);
    }

    if (vfs_raw) FS_FreeFile(vfs_raw);
    return ok;
}

static void vk_sky3d_write_mat_set(VkDescriptorSet ds,
                                   VkImageView albedo,
                                   VkImageView normal,
                                   VkImageView mr,
                                   VkImageView occ,
                                   VkImageView emissive)
{
    VkImageView views[5] = {
        albedo   ? albedo   : vk_s3d.white_view,
        normal   ? normal   : vk_s3d.flat_norm_view,
        mr       ? mr       : vk_s3d.white_view,
        occ      ? occ      : vk_s3d.white_view,
        emissive ? emissive : vk_s3d.white_view,
    };
    VkDescriptorImageInfo infos[5];
    VkWriteDescriptorSet writes[5];
    for (uint32_t i = 0; i < 5u; ++i) {
        infos[i] = (VkDescriptorImageInfo){
            .sampler = vk_s3d.sampler,
            .imageView = views[i],
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        writes[i] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = ds,
            .dstBinding = i,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &infos[i],
        };
    }
    vkUpdateDescriptorSets(vk_s3d.ctx->device, 5u, writes, 0, NULL);
}

static uint32_t vk_sky3d_estimate_scene_draws(const r_sky3d_scene_t *sc)
{
    if (!sc || !sc->has_gltf_scene) return 0;
    const r_gltf_model_t *gm = &sc->model;
    uint32_t est = 0;
    if (gm->num_scene_nodes > 0 && gm->scene_nodes) {
        for (uint32_t n = 0; n < gm->num_scene_nodes; ++n) {
            const r_gltf_scene_node_t *nd = &gm->scene_nodes[n];
            if (nd->mesh_index < 0 || (uint32_t)nd->mesh_index >= gm->num_meshes) continue;
            uint32_t pcnt = 0;
            for (uint32_t p = 0; p < gm->num_primitives; ++p) {
                if (gm->primitives[p].mesh_index == nd->mesh_index) pcnt++;
            }
            uint32_t icnt = max(nd->num_instances, 1u);
            est += pcnt * icnt;
        }
    } else {
        est = gm->num_primitives;
    }
    if (est > R_SKY3D_MAX_DRAW_INSTANCES) est = R_SKY3D_MAX_DRAW_INSTANCES;
    return est;
}

static bool vk_sky3d_upload_scene(const r_sky3d_scene_t *sc)
{
    vk_sky3d_free_scene_gpu();
    if (!sc || !sc->active) return false;
    if (!vk_sky3d_ensure_infra()) return false;

    uint32_t est_draws = vk_sky3d_estimate_scene_draws(sc);
    if (!vk_sky3d_ensure_frame_ubos(est_draws)) return false;

    VkDevice dev = vk_s3d.ctx->device;

    if (sc->has_gltf_scene && sc->model.num_primitives > 0) {
        const r_gltf_model_t *gm = &sc->model;

        vk_s3d.prims = (vk_sky3d_prim_t *)calloc(gm->num_primitives, sizeof(vk_sky3d_prim_t));
        if (vk_s3d.prims) {
            vk_s3d.num_prims = gm->num_primitives;
            for (uint32_t i = 0; i < gm->num_primitives; ++i) {
                const r_gltf_primitive_t *src = &gm->primitives[i];
                vk_sky3d_prim_t *dst = &vk_s3d.prims[i];
                if (!src->vertices || !src->indices || !src->num_vertices || !src->num_indices) {
                    continue;
                }
                VkDeviceSize vbytes = (VkDeviceSize)src->num_vertices * sizeof(r_gltf_vertex_t);
                VkDeviceSize ibytes = (VkDeviceSize)src->num_indices * sizeof(uint32_t);
                if (vk_sky3d_upload_device_buffer(src->vertices, vbytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                  "sky3d_vbo", &dst->vbo, &dst->vbo_mem) &&
                    vk_sky3d_upload_device_buffer(src->indices, ibytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                                  "sky3d_ebo", &dst->ebo, &dst->ebo_mem)) {
                    dst->num_indices = src->num_indices;
                    dst->vram_bytes = (uint64_t)vbytes + (uint64_t)ibytes;
                    vk_s3d.scene_vram_bytes += dst->vram_bytes;
                } else {
                    vk_sky3d_destroy_buffer(&dst->vbo, &dst->vbo_mem, NULL);
                    vk_sky3d_destroy_buffer(&dst->ebo, &dst->ebo_mem, NULL);
                }
            }
        }

        const uint32_t total_sets = gm->num_materials + 1u;
        VkDescriptorPoolSize mps = {
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            total_sets * 5u,
        };
        VkDescriptorPoolCreateInfo mpci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = total_sets,
            .poolSizeCount = 1u, .pPoolSizes = &mps,
        };
        if (vkCreateDescriptorPool(dev, &mpci, NULL, &vk_s3d.mat_pool) == VK_SUCCESS) {
            VkDescriptorSetAllocateInfo def_ai = {
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool = vk_s3d.mat_pool,
                .descriptorSetCount = 1u, .pSetLayouts = &vk_s3d.mat_dsl,
            };
            if (vkAllocateDescriptorSets(dev, &def_ai, &vk_s3d.default_mat_set) == VK_SUCCESS) {
                vk_sky3d_write_mat_set(vk_s3d.default_mat_set,
                                       VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                       VK_NULL_HANDLE, VK_NULL_HANDLE);
            }

            if (gm->num_materials > 0) {
                vk_s3d.mats = (vk_sky3d_mat_t *)calloc(gm->num_materials, sizeof(vk_sky3d_mat_t));
                if (vk_s3d.mats) {
                    vk_s3d.num_mats = gm->num_materials;
                    VK_PBR_BeginUploadBatch();
                    for (uint32_t i = 0; i < gm->num_materials; ++i) {
                        const r_gltf_material_t *sm = &gm->materials[i];
                        vk_sky3d_mat_t *dm = &vk_s3d.mats[i];
                        (void)vk_sky3d_load_gltf_tex(gm, sm->base_color_uri, sm->base_color_img_idx,
                                                     &dm->albedo_img, &dm->albedo_mem, &dm->albedo_view,
                                                     &dm->vram_bytes);
                        dm->has_normal = vk_sky3d_load_gltf_tex(gm, sm->normal_uri, sm->normal_img_idx,
                                                                &dm->normal_img, &dm->normal_mem, &dm->normal_view,
                                                                &dm->vram_bytes);
                        dm->has_mr = vk_sky3d_load_gltf_tex(gm, sm->mr_uri, sm->mr_img_idx,
                                                            &dm->mr_img, &dm->mr_mem, &dm->mr_view,
                                                            &dm->vram_bytes);
                        dm->has_occ = vk_sky3d_load_gltf_tex(gm, sm->occlusion_uri, sm->occlusion_img_idx,
                                                             &dm->occ_img, &dm->occ_mem, &dm->occ_view,
                                                             &dm->vram_bytes);
                        dm->has_emissive = vk_sky3d_load_gltf_tex(gm, sm->emissive_uri, sm->emissive_img_idx,
                                                                  &dm->emissive_img, &dm->emissive_mem, &dm->emissive_view,
                                                                  &dm->vram_bytes);
                        vk_s3d.scene_vram_bytes += dm->vram_bytes;

                        if (vkAllocateDescriptorSets(dev, &def_ai, &dm->desc_set) == VK_SUCCESS) {
                            vk_sky3d_write_mat_set(dm->desc_set,
                                                   dm->albedo_view, dm->normal_view,
                                                   dm->mr_view, dm->occ_view, dm->emissive_view);
                        }
                    }
                    VK_PBR_FlushUploadBatch();
                }
            }
        }
    }

    vk_s3d.uploaded_gen = sc->generation;
    vk_s3d.ibl_baked_for_gen = false;
    vk_s3d.baked_cube_uploaded = false;
    return true;
}

/* =========================================================================
 * UBO Packing Helpers (Shared Between Live Scene & Cubemap Bake)
 * ========================================================================= */

static void vk_sky3d_fill_backdrop_ubo(const r_sky3d_scene_t *sc,
                                       const r_sky3d_camera_t *cam,
                                       float time_sec,
                                       float jx, float jy,
                                       bool linear_hdr,
                                       const vec3_t wfog_col,
                                       float wfog_blend,
                                       int debug_mode,
                                       vk_sky3d_backdrop_ubo_t *u)
{
    const r_sky3d_desc_t *d = &sc->desc;
    const float tan_hx = tanf(cam->fov_x * (M_PIf / 360.0f));
    const float tan_hy = tanf(cam->fov_y * (M_PIf / 360.0f));
    int eff_cloud_mode = (int)d->backdrop.clouds.mode;
    int max_cloud_q = R_Sky3D_GetCloudQuality();
    if (eff_cloud_mode > max_cloud_q) eff_cloud_mode = max_cloud_q;

    memset(u, 0, sizeof(*u));
    u->cam_fwd[0]      = cam->forward[0]; u->cam_fwd[1] = cam->forward[1]; u->cam_fwd[2] = cam->forward[2]; u->cam_fwd[3] = time_sec;
    u->cam_right[0]    = cam->right[0];   u->cam_right[1] = cam->right[1]; u->cam_right[2] = cam->right[2]; u->cam_right[3] = tan_hx;
    u->cam_up[0]       = cam->up[0];      u->cam_up[1] = cam->up[1];       u->cam_up[2] = cam->up[2];       u->cam_up[3] = tan_hy;
    u->cam_org[0]      = cam->origin[0];  u->cam_org[1] = cam->origin[1];  u->cam_org[2] = cam->origin[2];  u->cam_org[3] = (float)d->backdrop.type;
    u->jitter[0]       = jx;              u->jitter[1] = jy;               u->jitter[2] = linear_hdr ? 1.0f : 0.0f; u->jitter[3] = (float)debug_mode;
    u->zenith[0]       = d->backdrop.zenith_color[0];  u->zenith[1] = d->backdrop.zenith_color[1];  u->zenith[2] = d->backdrop.zenith_color[2];  u->zenith[3] = d->backdrop.turbidity;
    u->horizon[0]      = d->backdrop.horizon_color[0]; u->horizon[1] = d->backdrop.horizon_color[1]; u->horizon[2] = d->backdrop.horizon_color[2]; u->horizon[3] = d->backdrop.mie_strength;
    u->nadir[0]        = d->backdrop.nadir_color[0];   u->nadir[1] = d->backdrop.nadir_color[1];   u->nadir[2] = d->backdrop.nadir_color[2];   u->nadir[3] = d->backdrop.mie_g;
    u->sun_dir[0]      = sc->effective_sun_dir[0];     u->sun_dir[1] = sc->effective_sun_dir[1];   u->sun_dir[2] = sc->effective_sun_dir[2];   u->sun_dir[3] = d->backdrop.sun_disk_size;
    u->sun_color[0]    = sc->effective_sun_color[0];   u->sun_color[1] = sc->effective_sun_color[1]; u->sun_color[2] = sc->effective_sun_color[2]; u->sun_color[3] = d->backdrop.sun_disk_intensity;
    u->atmo_extra[0]   = d->backdrop.exposure;
    u->atmo_extra[1]   = d->backdrop.stars_intensity;
    u->atmo_extra[2]   = (float)eff_cloud_mode;
    u->atmo_extra[3]   = d->backdrop.clouds.coverage;
    u->cloud_lit[0]    = d->backdrop.clouds.color_lit[0];    u->cloud_lit[1] = d->backdrop.clouds.color_lit[1];    u->cloud_lit[2] = d->backdrop.clouds.color_lit[2];    u->cloud_lit[3] = d->backdrop.clouds.density;
    u->cloud_shadow[0] = d->backdrop.clouds.color_shadow[0]; u->cloud_shadow[1] = d->backdrop.clouds.color_shadow[1]; u->cloud_shadow[2] = d->backdrop.clouds.color_shadow[2]; u->cloud_shadow[3] = d->backdrop.clouds.altitude;
    u->cloud_wind[0]   = d->backdrop.clouds.wind[0];         u->cloud_wind[1] = d->backdrop.clouds.wind[1];         u->cloud_wind[2] = d->backdrop.clouds.scale;            u->cloud_wind[3] = d->backdrop.clouds.silver_lining_g;
    u->world_fog[0]    = wfog_col[0]; u->world_fog[1] = wfog_col[1]; u->world_fog[2] = wfog_col[2]; u->world_fog[3] = wfog_blend;
}

static void vk_sky3d_fill_frame_ubo(const r_sky3d_scene_t *sc,
                                    const r_sky3d_camera_t *cam,
                                    bool linear_hdr,
                                    const vec3_t wfog_col,
                                    float wfog_blend,
                                    int debug_mode,
                                    vk_sky3d_frame_ubo_t *u)
{
    const r_sky3d_desc_t *d = &sc->desc;
    memset(u, 0, sizeof(*u));
    memcpy(u->view_proj, cam->view_proj, sizeof(u->view_proj));
    u->cam_org[0]    = cam->origin[0]; u->cam_org[1] = cam->origin[1]; u->cam_org[2] = cam->origin[2]; u->cam_org[3] = (float)debug_mode;
    u->sun_dir[0]    = sc->effective_sun_dir[0]; u->sun_dir[1] = sc->effective_sun_dir[1]; u->sun_dir[2] = sc->effective_sun_dir[2]; u->sun_dir[3] = sc->effective_sun_intensity;

    int nlocal = 0;
    for (uint32_t li = 0; li < sc->num_lights && nlocal < VK_SKY3D_MAX_LOCAL_LIGHTS; ++li) {
        if (sc->lights[li].kind == R_GLTF_LIGHT_DIRECTIONAL) continue;
        u->light_pos[nlocal][0] = sc->lights[li].position[0];
        u->light_pos[nlocal][1] = sc->lights[li].position[1];
        u->light_pos[nlocal][2] = sc->lights[li].position[2];
        u->light_pos[nlocal][3] = sc->lights[li].range;
        u->light_col[nlocal][0] = sc->lights[li].color[0];
        u->light_col[nlocal][1] = sc->lights[li].color[1];
        u->light_col[nlocal][2] = sc->lights[li].color[2];
        u->light_col[nlocal][3] = sc->lights[li].intensity;
        nlocal++;
    }
    u->sun_color[0]  = sc->effective_sun_color[0]; u->sun_color[1] = sc->effective_sun_color[1]; u->sun_color[2] = sc->effective_sun_color[2]; u->sun_color[3] = (float)nlocal;
    u->amb_sky[0]    = d->lighting.ambient_sky[0];    u->amb_sky[1] = d->lighting.ambient_sky[1];    u->amb_sky[2] = d->lighting.ambient_sky[2];    u->amb_sky[3] = linear_hdr ? 1.0f : 0.0f;
    u->amb_ground[0] = d->lighting.ambient_ground[0]; u->amb_ground[1] = d->lighting.ambient_ground[1]; u->amb_ground[2] = d->lighting.ambient_ground[2]; u->amb_ground[3] = wfog_blend;
    u->sky_fog[0]    = d->lighting.sky_fog_color[0];  u->sky_fog[1] = d->lighting.sky_fog_color[1];  u->sky_fog[2] = d->lighting.sky_fog_color[2];
    u->sky_fog[3]    = d->lighting.sky_fog_enabled ? d->lighting.sky_fog_density : -1.0f;
    u->sky_fog2[0]   = d->lighting.sky_fog_start;
    u->sky_fog2[1]   = wfog_col[0]; u->sky_fog2[2] = wfog_col[1]; u->sky_fog2[3] = wfog_col[2];
}

static void vk_sky3d_fill_draw_ubo(const r_sky3d_scene_t *sc,
                                   const r_sky3d_draw_item_t *it,
                                   vk_sky3d_draw_ubo_t *u)
{
    memset(u, 0, sizeof(*u));
    memcpy(u->model, it->model_mat, sizeof(u->model));
    u->normal_mat[0]  = it->normal_mat[0]; u->normal_mat[1]  = it->normal_mat[1]; u->normal_mat[2]  = it->normal_mat[2];
    u->normal_mat[4]  = it->normal_mat[3]; u->normal_mat[5]  = it->normal_mat[4]; u->normal_mat[6]  = it->normal_mat[5];
    u->normal_mat[8]  = it->normal_mat[6]; u->normal_mat[9]  = it->normal_mat[7]; u->normal_mat[10] = it->normal_mat[8];
    u->normal_mat[15] = 1.0f;

    const r_gltf_material_t *sm = NULL;
    const vk_sky3d_mat_t *dm = NULL;
    if (it->material_index >= 0 && (uint32_t)it->material_index < sc->model.num_materials) {
        sm = &sc->model.materials[it->material_index];
        if (vk_s3d.mats && (uint32_t)it->material_index < vk_s3d.num_mats) {
            dm = &vk_s3d.mats[it->material_index];
        }
    }

    if (sm) {
        u->uv_xform[0] = sm->uv_offset[0]; u->uv_xform[1] = sm->uv_offset[1];
        u->uv_xform[2] = sm->uv_scale[0];  u->uv_xform[3] = sm->uv_scale[1];
        u->uv_rot[0]   = sm->uv_rotation;
        u->uv_rot[1]   = (dm && dm->has_mr) ? 1.0f : 0.0f;
        u->uv_rot[2]   = (dm && dm->has_occ) ? 1.0f : 0.0f;
        u->uv_rot[3]   = (dm && dm->has_emissive) ? 1.0f : 0.0f;
        u->base_color[0] = sm->base_color_factor[0]; u->base_color[1] = sm->base_color_factor[1];
        u->base_color[2] = sm->base_color_factor[2]; u->base_color[3] = sm->base_color_factor[3];
        u->emissive_factor[0] = sm->emissive_factor[0]; u->emissive_factor[1] = sm->emissive_factor[1];
        u->emissive_factor[2] = sm->emissive_factor[2]; u->emissive_factor[3] = sm->emissive_strength;
        u->mat_params[0] = sm->roughness_factor; u->mat_params[1] = sm->metallic_factor;
        u->mat_params[2] = sm->normal_scale;     u->mat_params[3] = sm->alpha_cutoff;
        u->mat_flags[0]  = sm->unlit ? 1.0f : 0.0f;
        u->mat_flags[1]  = sm->alpha_mask ? 1.0f : 0.0f;
        u->mat_flags[2]  = (dm && dm->has_normal) ? 1.0f : 0.0f;
    } else {
        u->uv_xform[2] = 1.0f; u->uv_xform[3] = 1.0f;
        u->base_color[0] = 1.0f; u->base_color[1] = 1.0f; u->base_color[2] = 1.0f; u->base_color[3] = 1.0f;
        u->mat_params[0] = 0.8f; u->mat_params[1] = 0.0f; u->mat_params[2] = 1.0f; u->mat_params[3] = 0.5f;
    }
}

/* =========================================================================
 * Single-Submit 6-Face Cubemap Bake (REND-10 IBL + r_sky3d 1 Low Power Mode)
 * ========================================================================= */

static void vk_sky3d_bake_cubemap_and_ibl(const r_sky3d_scene_t *sc, bool apply_baked_cube)
{
    vk_context_t *ctx = vk_s3d.ctx;
    if (!ctx || !ctx->device || !sc || !sc->active) return;
    if (!vk_sky3d_ensure_infra()) return;

    VkDevice dev = ctx->device;
    const uint32_t side = (uint32_t)Q_clip((int)sc->desc.lighting.ibl_resolution, 64, 256);
    const VkFormat depth_fmt = ctx->swapchain.depth_format != VK_FORMAT_UNDEFINED
        ? ctx->swapchain.depth_format : VK_FORMAT_D32_SFLOAT;

    /* Transient offscreen color + depth images */
    VkImage col_img = VK_NULL_HANDLE, dep_img = VK_NULL_HANDLE;
    VkDeviceMemory col_mem = VK_NULL_HANDLE, dep_mem = VK_NULL_HANDLE;
    VkImageView col_view = VK_NULL_HANDLE, dep_view = VK_NULL_HANDLE;
    VkRenderPass rp = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipeline pipe_bg = VK_NULL_HANDLE;
    VkPipeline pipe_mesh[4] = { VK_NULL_HANDLE };

    VkBuffer bg_buf = VK_NULL_HANDLE, fr_buf = VK_NULL_HANDLE, dr_buf = VK_NULL_HANDLE, rb_buf = VK_NULL_HANDLE;
    VkDeviceMemory bg_mem = VK_NULL_HANDLE, fr_mem = VK_NULL_HANDLE, dr_mem = VK_NULL_HANDLE, rb_mem = VK_NULL_HANDLE;
    void *bg_map = NULL, *fr_map = NULL, *dr_map = NULL, *rb_map = NULL;
    r_sky3d_draw_item_t *draws = NULL;

    VkImageCreateInfo cici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { side, side, 1u },
        .mipLevels = 1u, .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(dev, &cici, NULL, &col_img) != VK_SUCCESS ||
        !VK_Alloc_BindImageTracked(ctx, col_img, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &col_mem, "sky3d_bake_col")) {
        goto cleanup;
    }

    VkImageCreateInfo dici = cici;
    dici.format = depth_fmt;
    dici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (vkCreateImage(dev, &dici, NULL, &dep_img) != VK_SUCCESS ||
        !VK_Alloc_BindImageTracked(ctx, dep_img, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &dep_mem, "sky3d_bake_dep")) {
        goto cleanup;
    }

    VkImageViewCreateInfo cvci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = col_img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
    };
    VkImageViewCreateInfo dvci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = dep_img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = depth_fmt,
        .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, 1u },
    };
    if (vkCreateImageView(dev, &cvci, NULL, &col_view) != VK_SUCCESS ||
        vkCreateImageView(dev, &dvci, NULL, &dep_view) != VK_SUCCESS) {
        goto cleanup;
    }

    VkAttachmentDescription atts[2] = {
        {
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        },
        {
            .format = depth_fmt,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
    };
    VkAttachmentReference cref = { 0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1u, .pColorAttachments = &cref,
        .pDepthStencilAttachment = &dref,
    };
    VkSubpassDependency dep_end = {
        .srcSubpass = 0u, .dstSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
    };
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 2u, .pAttachments = atts,
        .subpassCount = 1u, .pSubpasses = &sp,
        .dependencyCount = 1u, .pDependencies = &dep_end,
    };
    if (vkCreateRenderPass(dev, &rpci, NULL, &rp) != VK_SUCCESS) goto cleanup;

    VkImageView fb_views[2] = { col_view, dep_view };
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 2u, .pAttachments = fb_views,
        .width = side, .height = side, .layers = 1u,
    };
    if (vkCreateFramebuffer(dev, &fbci, NULL, &fb) != VK_SUCCESS) goto cleanup;

    pipe_bg = vk_sky3d_build_backdrop_pipeline(rp, VK_SAMPLE_COUNT_1_BIT, false, false);
    if (!pipe_bg) goto cleanup;
    for (int i = 0; i < 4; ++i) {
        pipe_mesh[i] = vk_sky3d_build_mesh_pipeline(rp, VK_SAMPLE_COUNT_1_BIT, false, false,
                                                    (i & 1) != 0, (i & 2) != 0);
        if (!pipe_mesh[i]) goto cleanup;
    }

    /* Build static t=0 draw list once (identical origin across all 6 faces) */
    uint32_t max_d = max(vk_s3d.draw_ubo_cap, 256u);
    draws = (r_sky3d_draw_item_t *)malloc(max_d * sizeof(r_sky3d_draw_item_t));
    if (!draws) goto cleanup;
    uint32_t ndraws = 0;
    if (sc->has_gltf_scene && vk_s3d.num_prims > 0) {
        ndraws = R_Sky3D_BuildDrawList(sc, sc->resolved_anchor, 0.0f, false, draws, max_d);
    }

    const uint32_t bg_stride = vk_sky3d_align_up((uint32_t)sizeof(vk_sky3d_backdrop_ubo_t), 256u);
    const uint32_t fr_stride = vk_sky3d_align_up((uint32_t)sizeof(vk_sky3d_frame_ubo_t), 256u);
    const VkDeviceSize dr_bytes = (VkDeviceSize)vk_s3d.draw_ubo_stride * (VkDeviceSize)max(ndraws, 1u);
    const VkDeviceSize face_bytes = (VkDeviceSize)side * (VkDeviceSize)side * 4u;

    if (!vk_sky3d_create_host_buffer((VkDeviceSize)bg_stride * 6u, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                     "sky3d_bake_bg", &bg_buf, &bg_mem, &bg_map) ||
        !vk_sky3d_create_host_buffer((VkDeviceSize)fr_stride * 6u, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                     "sky3d_bake_fr", &fr_buf, &fr_mem, &fr_map) ||
        !vk_sky3d_create_host_buffer(dr_bytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                     "sky3d_bake_dr", &dr_buf, &dr_mem, &dr_map) ||
        !vk_sky3d_create_host_buffer(face_bytes * 6u, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     "sky3d_bake_rb", &rb_buf, &rb_mem, &rb_map)) {
        goto cleanup;
    }

    for (uint32_t i = 0; i < ndraws; ++i) {
        vk_sky3d_fill_draw_ubo(sc, &draws[i],
                               (vk_sky3d_draw_ubo_t *)((byte *)dr_map + (size_t)i * vk_s3d.draw_ubo_stride));
    }

    VkDescriptorPoolSize ps[2] = {
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 12u },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u },
    };
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 13u, .poolSizeCount = 2u, .pPoolSizes = ps,
    };
    if (vkCreateDescriptorPool(dev, &dpci, NULL, &pool) != VK_SUCCESS) goto cleanup;

    VkDescriptorSet bg_sets[6] = { VK_NULL_HANDLE };
    VkDescriptorSet fr_sets[6] = { VK_NULL_HANDLE };
    VkDescriptorSet dr_set = VK_NULL_HANDLE;
    VkDescriptorSetLayout bg_dsls[6], fr_dsls[6];
    for (int f = 0; f < 6; ++f) { bg_dsls[f] = vk_s3d.backdrop_dsl; fr_dsls[f] = vk_s3d.frame_dsl; }

    VkDescriptorSetAllocateInfo ai1 = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool, .descriptorSetCount = 6u, .pSetLayouts = bg_dsls };
    VkDescriptorSetAllocateInfo ai2 = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool, .descriptorSetCount = 6u, .pSetLayouts = fr_dsls };
    VkDescriptorSetAllocateInfo ai3 = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool, .descriptorSetCount = 1u, .pSetLayouts = &vk_s3d.draw_dsl };
    if (vkAllocateDescriptorSets(dev, &ai1, bg_sets) != VK_SUCCESS ||
        vkAllocateDescriptorSets(dev, &ai2, fr_sets) != VK_SUCCESS ||
        vkAllocateDescriptorSets(dev, &ai3, &dr_set) != VK_SUCCESS) {
        goto cleanup;
    }

    const vec3_t zero_fog = { 0.0f, 0.0f, 0.0f };
    VkDescriptorBufferInfo bi_bg[6], bi_fr[6];
    VkWriteDescriptorSet w[13];
    for (int f = 0; f < 6; ++f) {
        r_sky3d_camera_t fcam;
        R_Sky3D_ComputeCubemapFaceCamera(sc, f, true, &fcam);
        vk_sky3d_fill_backdrop_ubo(sc, &fcam, 0.0f, 0.0f, 0.0f, false, zero_fog, 0.0f, 0,
                                   (vk_sky3d_backdrop_ubo_t *)((byte *)bg_map + (size_t)f * bg_stride));
        vk_sky3d_fill_frame_ubo(sc, &fcam, false, zero_fog, 0.0f, 0,
                                (vk_sky3d_frame_ubo_t *)((byte *)fr_map + (size_t)f * fr_stride));
        bi_bg[f] = (VkDescriptorBufferInfo){ bg_buf, (VkDeviceSize)f * bg_stride, sizeof(vk_sky3d_backdrop_ubo_t) };
        bi_fr[f] = (VkDescriptorBufferInfo){ fr_buf, (VkDeviceSize)f * fr_stride, sizeof(vk_sky3d_frame_ubo_t) };
        w[f]     = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = bg_sets[f],
            .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi_bg[f] };
        w[6 + f] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = fr_sets[f],
            .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi_fr[f] };
    }
    VkDescriptorBufferInfo bi_dr = { dr_buf, 0, sizeof(vk_sky3d_draw_ubo_t) };
    w[12] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = dr_set,
        .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &bi_dr };
    vkUpdateDescriptorSets(dev, 13u, w, 0, NULL);

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!vk_sky3d_begin_oneshot(&cmd)) goto cleanup;

    /* Negative-Y viewport matches scene pass => row 0 of image is already top-of-face */
    VkViewport vp = { 0.0f, (float)side, (float)side, -(float)side, 0.0f, 1.0f };
    VkRect2D scissor = { { 0, 0 }, { side, side } };
    VkClearValue clears[2] = {
        { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } } },
        { .depthStencil = { 1.0f, 0u } },
    };

    for (int f = 0; f < 6; ++f) {
        VkRenderPassBeginInfo rpbi = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = rp, .framebuffer = fb,
            .renderArea = { { 0, 0 }, { side, side } },
            .clearValueCount = 2u, .pClearValues = clears,
        };
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(cmd, 0u, 1u, &vp);
        vkCmdSetScissor(cmd, 0u, 1u, &scissor);

        if (sc->desc.backdrop.type != R_SKY3D_BACKDROP_NONE) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_bg);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.backdrop_layout,
                                    0u, 1u, &bg_sets[f], 0u, NULL);
            vkCmdDraw(cmd, 3u, 1u, 0u, 0u);
        }

        if (ndraws > 0) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.mesh_layout,
                                    0u, 1u, &fr_sets[f], 0u, NULL);
            int cur_pipe = -1;
            VkDescriptorSet cur_mat = VK_NULL_HANDLE;
            for (uint32_t di = 0; di < ndraws; ++di) {
                const r_sky3d_draw_item_t *it = &draws[di];
                if (it->primitive_index >= vk_s3d.num_prims) continue;
                const vk_sky3d_prim_t *pr = &vk_s3d.prims[it->primitive_index];
                if (!pr->vbo || !pr->ebo || !pr->num_indices) continue;

                int pidx = (it->alpha_blend ? 1 : 0) | (it->double_sided ? 2 : 0);
                if (pidx != cur_pipe) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_mesh[pidx]);
                    cur_pipe = pidx;
                }
                uint32_t dyn_off = di * vk_s3d.draw_ubo_stride;
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.mesh_layout,
                                        1u, 1u, &dr_set, 1u, &dyn_off);

                VkDescriptorSet mset = vk_s3d.default_mat_set;
                if (it->material_index >= 0 && (uint32_t)it->material_index < vk_s3d.num_mats &&
                    vk_s3d.mats[it->material_index].desc_set) {
                    mset = vk_s3d.mats[it->material_index].desc_set;
                }
                if (mset && mset != cur_mat) {
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.mesh_layout,
                                            2u, 1u, &mset, 0u, NULL);
                    cur_mat = mset;
                }

                VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0u, 1u, &pr->vbo, &off);
                vkCmdBindIndexBuffer(cmd, pr->ebo, 0u, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, pr->num_indices, 1u, 0u, 0, 0u);
            }
        }

        vkCmdEndRenderPass(cmd);

        VkBufferImageCopy bic = {
            .bufferOffset = (VkDeviceSize)f * face_bytes,
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .imageExtent = { side, side, 1u },
        };
        vkCmdCopyImageToBuffer(cmd, col_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb_buf, 1u, &bic);
    }

    if (vk_sky3d_end_oneshot(cmd)) {
        const byte *q2_faces[6];
        for (int f = 0; f < 6; ++f) {
            q2_faces[f] = (const byte *)rb_map + (size_t)f * (size_t)face_bytes;
        }
        /* R_IBL_GenerateEnvFromSkybox expects: [0]=+X, [1]=-Y, [2]=-X, [3]=+Y, [4]=+Z, [5]=-Z */
        const byte *const ibl_faces[6] = {
            q2_faces[0], q2_faces[3], q2_faces[1],
            q2_faces[2], q2_faces[4], q2_faces[5],
        };
        int fw[6] = { (int)side, (int)side, (int)side, (int)side, (int)side, (int)side };
        int fh[6] = { (int)side, (int)side, (int)side, (int)side, (int)side, (int)side };
        VK_PBR_UpdateSkyIblFromFaces(ibl_faces, fw, fh);
        vk_s3d.ibl_baked_for_gen = true;

        if (apply_baked_cube) {
            /* vk_world.sky_images uses com_env_suf order: [0]=+X(rt), [1]=-X(lf), [2]=+Y(bk), [3]=-Y(ft), [4]=+Z(up), [5]=-Z(dn) */
            if (VK_World_ApplyBakedSky3DFaces(q2_faces, (int)side)) {
                vk_s3d.baked_cube_uploaded = true;
            }
        }
    }

cleanup:
    free(draws);
    if (pool) vkDestroyDescriptorPool(dev, pool, NULL);
    vk_sky3d_destroy_buffer(&bg_buf, &bg_mem, &bg_map);
    vk_sky3d_destroy_buffer(&fr_buf, &fr_mem, &fr_map);
    vk_sky3d_destroy_buffer(&dr_buf, &dr_mem, &dr_map);
    vk_sky3d_destroy_buffer(&rb_buf, &rb_mem, &rb_map);
    if (pipe_bg) vkDestroyPipeline(dev, pipe_bg, NULL);
    for (int i = 0; i < 4; ++i) {
        if (pipe_mesh[i]) vkDestroyPipeline(dev, pipe_mesh[i], NULL);
    }
    if (fb) vkDestroyFramebuffer(dev, fb, NULL);
    if (rp) vkDestroyRenderPass(dev, rp, NULL);
    if (col_view) vkDestroyImageView(dev, col_view, NULL);
    if (dep_view) vkDestroyImageView(dev, dep_view, NULL);
    if (col_img) { vkDestroyImage(dev, col_img, NULL); VK_Alloc_FreeImage(ctx, col_img); }
    if (dep_img) { vkDestroyImage(dev, dep_img, NULL); VK_Alloc_FreeImage(ctx, dep_img); }
}

/* =========================================================================
 * Public Lifecycle, Synchronization & Recording
 * ========================================================================= */

bool VK_Sky3D_Init(vk_context_t *ctx)
{
    memset(&vk_s3d, 0, sizeof(vk_s3d));
    if (!ctx || !ctx->device) return false;
    vk_s3d.ctx = ctx;
    vk_s3d.initialized = true;
    return true;
}

void VK_Sky3D_Shutdown(vk_context_t *ctx)
{
    vk_context_t *c = ctx ? ctx : vk_s3d.ctx;
    vk_sky3d_free_scene_gpu();
    vk_sky3d_free_frame_ubos();
    vk_sky3d_destroy_scene_pipelines();

    if (c && c->device) {
        VkDevice dev = c->device;
        if (vk_s3d.mask_layout)     vkDestroyPipelineLayout(dev, vk_s3d.mask_layout, NULL);
        if (vk_s3d.depth_layout)    vkDestroyPipelineLayout(dev, vk_s3d.depth_layout, NULL);
        if (vk_s3d.backdrop_layout) vkDestroyPipelineLayout(dev, vk_s3d.backdrop_layout, NULL);
        if (vk_s3d.mesh_layout)     vkDestroyPipelineLayout(dev, vk_s3d.mesh_layout, NULL);
        if (vk_s3d.backdrop_dsl)    vkDestroyDescriptorSetLayout(dev, vk_s3d.backdrop_dsl, NULL);
        if (vk_s3d.frame_dsl)       vkDestroyDescriptorSetLayout(dev, vk_s3d.frame_dsl, NULL);
        if (vk_s3d.draw_dsl)        vkDestroyDescriptorSetLayout(dev, vk_s3d.draw_dsl, NULL);
        if (vk_s3d.mat_dsl)         vkDestroyDescriptorSetLayout(dev, vk_s3d.mat_dsl, NULL);
        if (vk_s3d.sampler)         vkDestroySampler(dev, vk_s3d.sampler, NULL);
        if (vk_s3d.white_img)       VK_PBR_DestroyImage(&vk_s3d.white_img, &vk_s3d.white_mem, &vk_s3d.white_view);
        if (vk_s3d.flat_norm_img)   VK_PBR_DestroyImage(&vk_s3d.flat_norm_img, &vk_s3d.flat_norm_mem, &vk_s3d.flat_norm_view);
    }

    for (uint32_t fi = 0; fi < VK_MAX_FRAMES_IN_FLIGHT; ++fi) {
        free(vk_s3d.frame_draws[fi]);
        vk_s3d.frame_draws[fi] = NULL;
        vk_s3d.frame_draws_cap[fi] = 0;
    }

    memset(&vk_s3d, 0, sizeof(vk_s3d));
}

void VK_Sky3D_OnSwapchainRecreated(vk_context_t *ctx)
{
    (void)ctx;
    vk_sky3d_destroy_scene_pipelines();
}

static bool vk_sky3d_wants_baked_cube(void)
{
    if (!R_Sky3D_IsActive()) return false;
    if (R_Sky3D_IsBakedCubeActive()) return true;
    /* Graceful fallback on depth-only swapchains lacking stencil */
    if (vk_s3d.ctx && !vk_sky3d_depth_has_stencil(vk_s3d.ctx->swapchain.depth_format)) {
        return true;
    }
    return false;
}

bool VK_Sky3D_UsesLiveStencilPass(void)
{
    if (!vk_s3d.initialized || !vk_s3d.ctx || !R_Sky3D_IsLivePortalActive() ||
        VK_RT_IsActive()) {
        return false;
    }
    if (!vk_sky3d_depth_has_stencil(vk_s3d.ctx->swapchain.depth_format)) {
        return false;
    }
    return vk_s3d.scene_pipes_ready && vk_s3d.frame_pool != VK_NULL_HANDLE;
}

bool VK_Sky3D_NeedsSafeResourceUpdate(void)
{
    if (!vk_s3d.initialized || !vk_s3d.ctx) return false;

    const bool active = R_Sky3D_IsActive();
    if (!active) {
        return vk_s3d.uploaded_gen != 0 || vk_s3d.num_prims > 0 ||
               vk_s3d.frame_pool != VK_NULL_HANDLE || vk_s3d.baked_cube_uploaded;
    }

    const r_sky3d_scene_t *sc = R_Sky3D_GetScene();
    if (!sc || !sc->active) return false;

    if (vk_s3d.uploaded_gen != sc->generation) return true;

    const bool want_baked = vk_sky3d_wants_baked_cube();
    if (!vk_s3d.ibl_baked_for_gen) return true;
    if (want_baked && !vk_s3d.baked_cube_uploaded) return true;
    if (!want_baked && vk_s3d.baked_cube_uploaded) return true;

    if (!want_baked && R_Sky3D_IsLivePortalActive() &&
        vk_sky3d_depth_has_stencil(vk_s3d.ctx->swapchain.depth_format)) {
        const vk_context_t *ctx = vk_s3d.ctx;
        if (!vk_s3d.scene_pipes_ready ||
            vk_s3d.pipes_render_pass != ctx->scene_render_pass ||
            vk_s3d.pipes_single_render_pass != ctx->scene_single_sample_render_pass ||
            vk_s3d.pipes_samples != ctx->scene_samples ||
            vk_s3d.pipes_mrt != ctx->scene_bloom_mrt_active) {
            return true;
        }
    }
    return false;
}

void VK_Sky3D_SyncResources(vk_context_t *ctx)
{
    if (!vk_s3d.initialized || !ctx || !ctx->device) return;
    vk_s3d.ctx = ctx;

    if (!R_Sky3D_IsActive()) {
        if (vk_s3d.baked_cube_uploaded) {
            VK_World_RestoreStockSky();
            vk_s3d.baked_cube_uploaded = false;
        }
        if (vk_s3d.uploaded_gen != 0 || vk_s3d.num_prims > 0 || vk_s3d.frame_pool) {
            vk_sky3d_free_scene_gpu();
            vk_sky3d_free_frame_ubos();
            r_sky3d_stats_t zero = { 0 };
            R_Sky3D_SetRuntimeStats(&zero);
        }
        return;
    }

    const r_sky3d_scene_t *sc = R_Sky3D_GetScene();
    if (!sc || !sc->active) return;

    if (vk_s3d.uploaded_gen != sc->generation) {
        if (!vk_sky3d_upload_scene(sc)) return;
    }

    const bool want_baked = vk_sky3d_wants_baked_cube();
    if (!want_baked && vk_s3d.baked_cube_uploaded) {
        VK_World_RestoreStockSky();
        vk_s3d.baked_cube_uploaded = false;
    }

    if (!vk_s3d.ibl_baked_for_gen || (want_baked && !vk_s3d.baked_cube_uploaded)) {
        vk_sky3d_bake_cubemap_and_ibl(sc, want_baked);
    }

    if (!want_baked && R_Sky3D_IsLivePortalActive() &&
        vk_sky3d_depth_has_stencil(ctx->swapchain.depth_format)) {
        (void)vk_sky3d_ensure_scene_pipelines();
    }

    if (want_baked) {
        r_sky3d_stats_t st = {
            .active = true,
            .effective_mode = (int)R_Sky3D_GetEffectiveMode(),
            .ibl_baked = vk_s3d.ibl_baked_for_gen,
            .vram_bytes = vk_s3d.scene_vram_bytes,
        };
        R_Sky3D_SetRuntimeStats(&st);
    }
}

void VK_Sky3D_PrepareFrame(vk_context_t *ctx,
                           const refdef_t *fd,
                           uint32_t frame_index)
{
    if (!vk_s3d.initialized || !ctx) return;
    const uint32_t slot = frame_index % VK_MAX_FRAMES_IN_FLIGHT;
    vk_sky3d_frame_t *fr = &vk_s3d.frames[slot];
    fr->prepared = false;
    fr->draw_count = 0;
    fr->draw_backdrop = false;

    if (!fd || !VK_Sky3D_UsesLiveStencilPass()) return;
    const r_sky3d_scene_t *sc = R_Sky3D_GetScene();
    if (!sc || !sc->active || !fr->backdrop_map || !fr->frame_map || !fr->draw_map) return;

    uint32_t sky_idx_cnt = 0;
    if (!VK_World_GetSkyPortalBuffers(NULL, NULL, NULL, NULL, &sky_idx_cnt, NULL) ||
        sky_idx_cnt == 0) {
        r_sky3d_stats_t st = {
            .active = true,
            .effective_mode = (int)R_Sky3D_GetEffectiveMode(),
            .skipped_indoors = true,
            .used_stencil_path = true,
            .ibl_baked = vk_s3d.ibl_baked_for_gen,
            .vram_bytes = vk_s3d.scene_vram_bytes,
        };
        R_Sky3D_SetRuntimeStats(&st);
        return;
    }

    float jx = 0.0f, jy = 0.0f;
    R_TAA_GetActiveJitter(&jx, &jy);

    float sky_rot = 0.0f;
    bool sky_auto = false;
    vec3_t sky_axis = { 0.0f, 0.0f, 1.0f };
    R_Sky3D_GetWorldSkyRotation(&sky_rot, &sky_auto, sky_axis);

    r_sky3d_camera_t scam;
    R_Sky3D_ComputeCamera(sc, fd->vieworg, fd->viewangles,
                          fd->fov_x, fd->fov_y,
                          jx, jy, R_Sky3D_GetParallaxMultiplier(),
                          sky_rot, sky_auto, sky_axis, fd->time,
                          true, &scam);

    vec3_t wfog_col = { 0.0f, 0.0f, 0.0f };
    float wfog_blend = 0.0f;
    if (fd->fog.density > 0.0f && fd->fog.sky_factor > 0.0f) {
        VectorCopy(fd->fog.color, wfog_col);
        wfog_blend = Q_clipf(fd->fog.sky_factor * sc->desc.lighting.world_fog_influence, 0.0f, 1.0f);
    }

    const bool linear_hdr = VK_IsLinearPipeline();
    const int debug_mode = R_Sky3D_GetDebugMode();

    vk_sky3d_fill_backdrop_ubo(sc, &scam, fd->time, jx, jy, linear_hdr,
                               wfog_col, wfog_blend, debug_mode,
                               (vk_sky3d_backdrop_ubo_t *)fr->backdrop_map);
    vk_sky3d_fill_frame_ubo(sc, &scam, linear_hdr, wfog_col, wfog_blend, debug_mode,
                            (vk_sky3d_frame_ubo_t *)fr->frame_map);

    fr->draw_backdrop = (sc->desc.backdrop.type != R_SKY3D_BACKDROP_NONE);

    if (sc->has_gltf_scene && vk_s3d.num_prims > 0 && vk_s3d.draw_ubo_cap > 0) {
        if (vk_s3d.frame_draws_cap[slot] < vk_s3d.draw_ubo_cap) {
            r_sky3d_draw_item_t *buf = (r_sky3d_draw_item_t *)realloc(
                vk_s3d.frame_draws[slot],
                (size_t)vk_s3d.draw_ubo_cap * sizeof(r_sky3d_draw_item_t));
            if (buf) {
                vk_s3d.frame_draws[slot] = buf;
                vk_s3d.frame_draws_cap[slot] = vk_s3d.draw_ubo_cap;
            }
        }
        if (vk_s3d.frame_draws[slot] && vk_s3d.frame_draws_cap[slot] > 0) {
            uint32_t limit = min(vk_s3d.draw_ubo_cap, vk_s3d.frame_draws_cap[slot]);
            uint32_t nd = R_Sky3D_BuildDrawList(sc, scam.origin, fd->time,
                                                R_Sky3D_IsAnimEnabled(),
                                                vk_s3d.frame_draws[slot], limit);
            for (uint32_t di = 0; di < nd; ++di) {
                vk_sky3d_fill_draw_ubo(sc, &vk_s3d.frame_draws[slot][di],
                                       (vk_sky3d_draw_ubo_t *)((byte *)fr->draw_map +
                                                               (size_t)di * vk_s3d.draw_ubo_stride));
            }
            fr->draw_count = nd;
        }
    }

    fr->prepared = true;
}

static VkPipeline vk_sky3d_pick(VkPipeline msaa_pipe, VkPipeline single_pipe)
{
    if (vk_s3d.ctx && vk_s3d.ctx->scene_single_sample_active && single_pipe) {
        return single_pipe;
    }
    return msaa_pipe;
}

void VK_Sky3D_RecordScene(VkCommandBuffer cmd,
                          const VkExtent2D *extent,
                          uint32_t frame_index)
{
    if (!vk_s3d.initialized || !cmd || !extent || !extent->width || !extent->height) return;
    if (!VK_Sky3D_UsesLiveStencilPass()) return;

    const uint32_t slot = frame_index % VK_MAX_FRAMES_IN_FLIGHT;
    const vk_sky3d_frame_t *fr = &vk_s3d.frames[slot];
    if (!fr->prepared) return;

    VkBuffer world_vb = VK_NULL_HANDLE;
    VkBuffer world_ib = VK_NULL_HANDLE;
    uint32_t sky_first = 0, sky_count = 0;
    float world_vp[16];
    if (!VK_World_GetSkyPortalBuffers(&world_vb, NULL, &world_ib,
                                      &sky_first, &sky_count, world_vp) ||
        !world_vb || !world_ib || sky_count == 0) {
        return;
    }

    VkPipeline p_mask    = vk_sky3d_pick(vk_s3d.pipe_mask,          vk_s3d.pipe_mask_single);
    VkPipeline p_dclear  = vk_sky3d_pick(vk_s3d.pipe_depth_clear,   vk_s3d.pipe_depth_clear_single);
    VkPipeline p_drest   = vk_sky3d_pick(vk_s3d.pipe_depth_restore, vk_s3d.pipe_depth_restore_single);
    VkPipeline p_bg      = vk_sky3d_pick(vk_s3d.pipe_backdrop,      vk_s3d.pipe_backdrop_single);
    if (!p_mask || !p_dclear || !p_drest || !p_bg) return;

    VkViewport vp = {
        .x = 0.0f,
        .y = (float)extent->height,
        .width = (float)extent->width,
        .height = -(float)extent->height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = { { 0, 0 }, *extent };
    vkCmdSetViewport(cmd, 0u, 1u, &vp);
    vkCmdSetScissor(cmd, 0u, 1u, &scissor);

    /* Step 1: Stencil-mark visible SURF_SKY portal pixels against opaque world depth */
    VkDeviceSize vb_off = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p_mask);
    vkCmdPushConstants(cmd, vk_s3d.mask_layout, VK_SHADER_STAGE_VERTEX_BIT, 0u, 64u, world_vp);
    vkCmdBindVertexBuffers(cmd, 0u, 1u, &world_vb, &vb_off);
    vkCmdBindIndexBuffer(cmd, world_ib, 0u, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, sky_count, 1u, sky_first, 0, 0u);

    /* Step 2: Reset depth to 1.0 strictly inside marked sky portal pixels */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p_dclear);
    vkCmdDraw(cmd, 3u, 1u, 0u, 0u);

    uint32_t draws_rec = 0;
    uint32_t tris_rec = 0;

    /* Step 3a: Analytic Atmosphere + Procedural Clouds Backdrop */
    if (fr->draw_backdrop) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p_bg);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.backdrop_layout,
                                0u, 1u, &fr->backdrop_set, 0u, NULL);
        vkCmdDraw(cmd, 3u, 1u, 0u, 0u);
        draws_rec++;
        tris_rec++;
    }

    /* Step 3b: 3D glTF Sky Meshes */
    if (fr->draw_count > 0 && vk_s3d.frame_draws[slot]) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.mesh_layout,
                                0u, 1u, &fr->frame_set, 0u, NULL);
        int cur_pipe = -1;
        VkDescriptorSet cur_mat = VK_NULL_HANDLE;
        for (uint32_t di = 0; di < fr->draw_count; ++di) {
            const r_sky3d_draw_item_t *it = &vk_s3d.frame_draws[slot][di];
            if (it->primitive_index >= vk_s3d.num_prims) continue;
            const vk_sky3d_prim_t *pr = &vk_s3d.prims[it->primitive_index];
            if (!pr->vbo || !pr->ebo || !pr->num_indices) continue;

            int pidx = (it->alpha_blend ? 1 : 0) | (it->double_sided ? 2 : 0);
            if (pidx != cur_pipe) {
                VkPipeline pm = vk_sky3d_pick(vk_s3d.pipe_mesh[pidx], vk_s3d.pipe_mesh_single[pidx]);
                if (!pm) continue;
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pm);
                cur_pipe = pidx;
            }

            uint32_t dyn_off = di * vk_s3d.draw_ubo_stride;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.mesh_layout,
                                    1u, 1u, &fr->draw_set, 1u, &dyn_off);

            VkDescriptorSet mset = vk_s3d.default_mat_set;
            if (it->material_index >= 0 && (uint32_t)it->material_index < vk_s3d.num_mats &&
                vk_s3d.mats[it->material_index].desc_set) {
                mset = vk_s3d.mats[it->material_index].desc_set;
            }
            if (mset && mset != cur_mat) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_s3d.mesh_layout,
                                        2u, 1u, &mset, 0u, NULL);
                cur_mat = mset;
            }

            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0u, 1u, &pr->vbo, &off);
            vkCmdBindIndexBuffer(cmd, pr->ebo, 0u, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, pr->num_indices, 1u, 0u, 0, 0u);
            draws_rec++;
            tris_rec += pr->num_indices / 3u;
        }
    }

    /* Step 4: Restore sky depth to 1.0 (far plane) and clear R_SKY3D_STENCIL_BIT */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p_drest);
    vkCmdDraw(cmd, 3u, 1u, 0u, 0u);

    r_sky3d_stats_t st = {
        .active = true,
        .effective_mode = (int)R_Sky3D_GetEffectiveMode(),
        .draws_this_frame = draws_rec,
        .triangles_this_frame = tris_rec,
        .skipped_indoors = false,
        .used_stencil_path = true,
        .ibl_baked = vk_s3d.ibl_baked_for_gen,
        .vram_bytes = vk_s3d.scene_vram_bytes,
    };
    R_Sky3D_SetRuntimeStats(&st);
}
