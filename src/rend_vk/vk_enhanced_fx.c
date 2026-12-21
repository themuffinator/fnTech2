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
*/

/*
 * REND-22: Native Vulkan 1:1 parity implementation for Unified Tiered Enhanced Effects:
 *   - Lazy atlas management via VK_UI_RegisterRawImage (0 B VRAM when r_effects_quality == 0)
 *   - PBR Wet-Blood Surface Decals (vk_blood_decals.vert/frag)
 *   - Depth-Validated Refractive FX Distortion (vk_fx_distortion.vert/frag, 0-cost skip)
 *   - GPU-Instanced SSBO Enhanced FX & Gore FX (vk_enhanced_fx.vert/frag, main + reflection)
 *   - Shared 4x4 Impact Decal Atlas handle for VK_World_RecordDecals
 */

#include "vk_enhanced_fx.h"
#include "vk_alloc.h"
#include "vk_debug.h"
#include "vk_enhanced_fx_spv.h"
#include "vk_shadow.h"
#include "vk_ui.h"
#include "renderer/decals.h"
#include "renderer/enhanced_fx.h"
#include "renderer/view_setup.h"
#include "system/system.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float view_proj[16];
    float cam_org[4];
    float cam_fwd[4];
    float cam_right[4];
    float cam_up[4];
    float efx_params[4];
    float efx_viewmodel[4];
    float efx_screen[4];
    float liquid_bounds[4];
    float liquid_surface[4];
    float view_flags[4];
} vk_efx_ubo_t;

typedef struct {
    VkBuffer       buffer;
    VkDeviceMemory memory;
    void          *mapped;
    VkDeviceSize   capacity;
} vk_efx_buf_t;

typedef struct {
    VkDescriptorSet desc_set;
    VkDescriptorSet reflect_desc_set;
    vk_efx_buf_t    ubo;
    vk_efx_buf_t    reflect_ubo;
    vk_efx_buf_t    fx_ssbo;
    vk_efx_buf_t    reflect_fx_ssbo;
    vk_efx_buf_t    distort_ssbo;
    vk_efx_buf_t    blood_vbo;
    uint32_t        blood_vbo_revision;
    vk_efx_buf_t    blood_ibo;
    VkImageView     bound_scene_color;
    VkImageView     bound_scene_depth;
    uint32_t        bound_atlas_gen[R_FX_ATLAS_COUNT];
    bool            desc_dirty;
    bool            reflect_desc_dirty;
    bool            depth_ok;
} vk_efx_frame_t;

typedef enum {
    VK_EFX_BLEND_PREMUL = 0,
    VK_EFX_BLEND_MULTIPLY = 1,
    VK_EFX_BLEND_ADD = 2,
} vk_efx_blend_mode_t;

typedef struct {
    bool                  initialized;
    vk_context_t         *ctx;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout      pipeline_layout;
    VkDescriptorPool      desc_pool;
    VkSampler             scene_sampler;
    VkSampler             depth_sampler;
    VkSampler             atlas_sampler;
    VkSampler             atlas_aniso_sampler;

    VkPipeline            pipe_fx;
    VkPipeline            pipe_fx_hwdepth;
    VkPipeline            pipe_fx_reflect;
    VkPipeline            pipe_distort;
    VkPipeline            pipe_blood_stain;
    VkPipeline            pipe_blood;

    vk_efx_frame_t        frames[VK_MAX_FRAMES_IN_FLIGHT];

    qhandle_t             atlas_handles[R_FX_ATLAS_COUNT];
    uint32_t              atlas_gen[R_FX_ATLAS_COUNT];
    uint64_t              atlas_vram_bytes;
    qhandle_t             dummy_white;
    qhandle_t             dummy_normal;

    /* Per-frame prepared batch & metadata */
    r_effects_config_t    cfg;
    r_fx_frame_batch_t    batch;
    bool                  frame_ready;
    bool                  vol_active;
    float                 view_proj[16];
    vec3_t                cam_org;
    vec3_t                cam_fwd;
    vec3_t                cam_right;
    vec3_t                cam_up;
    float                 time_sec;
    float                 fov_x;
    float                 fov_y;
    float                 znear;
    float                 zfar;
    VkExtent2D            extent;
    uint32_t              active_slot;
} vk_efx_state_t;

static vk_efx_state_t vk_efx;

static void vk_efx_destroy_buf(vk_context_t *ctx, vk_efx_buf_t *b)
{
    if (!ctx || !ctx->device || !b)
        return;
    if (b->buffer) {
        VkBuffer old = b->buffer;
        vkDestroyBuffer(ctx->device, old, NULL);
        VK_Alloc_FreeBuffer(ctx, old);
        b->buffer = VK_NULL_HANDLE;
    }
    b->memory = VK_NULL_HANDLE;
    b->mapped = NULL;
    b->capacity = 0;
}

static bool vk_efx_ensure_buf(vk_context_t *ctx, vk_efx_buf_t *b,
                              VkDeviceSize min_bytes,
                              VkBufferUsageFlags usage,
                              const char *tag,
                              bool *out_resized)
{
    if (out_resized)
        *out_resized = false;
    if (!ctx || !ctx->device || !b)
        return false;
    VkDeviceSize req = max(min_bytes, (VkDeviceSize)256u);
    if (b->buffer && b->capacity >= req)
        return true;

    VkDeviceSize alloc_sz = req;
    if (b->capacity > 0 && alloc_sz < b->capacity * 2u)
        alloc_sz = b->capacity * 2u;

    vk_efx_destroy_buf(ctx, b);
    VkBufferCreateInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = alloc_sz,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &binfo, NULL, &b->buffer) != VK_SUCCESS) {
        b->buffer = VK_NULL_HANDLE;
        return false;
    }
    if (!VK_Alloc_BindBufferTracked(
            ctx, b->buffer,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &b->memory, &b->mapped, tag)) {
        vkDestroyBuffer(ctx->device, b->buffer, NULL);
        b->buffer = VK_NULL_HANDLE;
        b->memory = VK_NULL_HANDLE;
        b->mapped = NULL;
        return false;
    }
    b->capacity = alloc_sz;
    if (out_resized)
        *out_resized = true;
    return true;
}

static void vk_efx_ensure_dummies(void)
{
    if (!vk_efx.dummy_white) {
        byte px[4] = { 255, 255, 255, 255 };
        vk_efx.dummy_white = VK_UI_RegisterRawImage(
            "**vk_efx_dummy_white**", 1, 1, px,
            IT_SPRITE, IF_PERMANENT | IF_LINEAR | IF_NO_COLOR_ADJUST);
    }
    if (!vk_efx.dummy_normal) {
        byte px[4] = { 128, 128, 255, 128 };
        vk_efx.dummy_normal = VK_UI_RegisterRawImage(
            "**vk_efx_dummy_normal**", 1, 1, px,
            IT_SPRITE, IF_PERMANENT | IF_LINEAR | IF_NO_COLOR_ADJUST);
    }
}

static void vk_efx_release_atlases(vk_context_t *ctx)
{
    bool any = false;
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
        if (vk_efx.atlas_handles[i]) {
            any = true;
            break;
        }
    }
    if (!any && vk_efx.atlas_vram_bytes == 0)
        return;

    if (ctx && ctx->device) {
        VK_WaitForSubmittedFrames(ctx, "enhanced fx atlas release");
    }
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
        if (vk_efx.atlas_handles[i]) {
            VK_UI_UnregisterImage(vk_efx.atlas_handles[i]);
            vk_efx.atlas_handles[i] = 0;
        }
        vk_efx.atlas_gen[i] = 0;
    }
    vk_efx.atlas_vram_bytes = 0;
    R_EnhancedFX_ReportAtlasVram(0);
    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        vk_efx.frames[s].desc_dirty = true;
        vk_efx.frames[s].reflect_desc_dirty = true;
    }
}

static void vk_efx_ensure_atlases(bool need_fx, bool need_gore,
                                  bool need_blood, bool need_decal)
{
    if (!R_EnhancedFX_IsEnabled()) {
        if (vk_efx.atlas_vram_bytes > 0) {
            vk_efx_release_atlases(vk_efx.ctx);
        }
        return;
    }

    static const char *k_names[R_FX_ATLAS_COUNT] = {
        "**vk_efx_fx_color**",
        "**vk_efx_fx_normal**",
        "**vk_efx_gore_color**",
        "**vk_efx_gore_normal**",
        "**vk_efx_blood_color**",
        "**vk_efx_blood_normal**",
        "**vk_efx_impact_decal**",
    };

    bool want[R_FX_ATLAS_COUNT] = {
        need_fx, need_fx,
        need_gore, need_gore,
        need_blood, need_blood,
        need_decal,
    };

    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    const int blood_dim = cfg.blood_atlas_dim > 0 ? cfg.blood_atlas_dim : cfg.fx_atlas_dim;
    int dims[R_FX_ATLAS_COUNT] = {
        cfg.fx_atlas_dim, cfg.fx_atlas_dim,
        cfg.gore_atlas_dim, cfg.gore_atlas_dim,
        blood_dim, blood_dim,
        cfg.decal_atlas_dim,
    };

    bool changed = false;
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
        if (!want[i])
            continue;
        if (vk_efx.atlas_handles[i]) {
            const uint32_t peek_gen = R_EnhancedFX_Atlas_PeekGeneration(
                (r_fx_atlas_kind_t)i, dims[i]);
            if (peek_gen != 0u && vk_efx.atlas_gen[i] == peek_gen)
                continue;
        }
        int w = 0, h = 0;
        uint32_t gen = 0;
        const byte *rgba = R_EnhancedFX_Atlas_Acquire((r_fx_atlas_kind_t)i, dims[i],
                                                      &w, &h, &gen);
        if (!rgba || w <= 0 || h <= 0)
            continue;
        if (vk_efx.atlas_handles[i] && vk_efx.atlas_gen[i] == gen)
            continue;

        qhandle_t handle = VK_UI_RegisterRawImage(
            k_names[i], w, h, (byte *)rgba,
            IT_SPRITE, IF_PERMANENT | IF_TRANSPARENT | IF_LINEAR | IF_MIPMAP | IF_NO_COLOR_ADJUST);
        if (handle) {
            vk_efx.atlas_handles[i] = handle;
            vk_efx.atlas_gen[i] = gen;
            changed = true;
        }
    }

    if (changed) {
        uint64_t vram = 0;
        for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
            if (!vk_efx.atlas_handles[i])
                continue;
            int w = 0, h = 0;
            VK_UI_GetUploadSize(&w, &h, vk_efx.atlas_handles[i]);
            if (w > 0 && h > 0) {
                uint64_t base = (uint64_t)w * (uint64_t)h * 4ULL;
                vram += base + (base / 3ULL);
            }
        }
        vk_efx.atlas_vram_bytes = vram;
        R_EnhancedFX_ReportAtlasVram(vram);
        for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
            vk_efx.frames[s].desc_dirty = true;
            vk_efx.frames[s].reflect_desc_dirty = true;
        }
        /* Pixels are copied synchronously into the Vulkan staging buffer during
         * VK_UI_RegisterRawImage; release CPU copies to reclaim RAM/32-bit VA. */
        R_EnhancedFX_Atlas_ReleaseCpuPixels();
    }
}

static VkDescriptorImageInfo vk_efx_image_info(qhandle_t handle, qhandle_t fallback)
{
    VkDescriptorImageInfo info = { 0 };
    if (handle && VK_UI_GetMaterialImageInfos(handle, &info, NULL))
        return info;
    if (fallback && VK_UI_GetMaterialImageInfos(fallback, &info, NULL))
        return info;
    return info;
}

static void vk_efx_update_descriptor_set(vk_context_t *ctx,
                                         VkDescriptorSet dset,
                                         const vk_efx_buf_t *ubo,
                                         const vk_efx_buf_t *fx_ssbo,
                                         const vk_efx_buf_t *distort_ssbo,
                                         VkImageView scene_color,
                                         VkImageView scene_depth)
{
    if (!ctx || !ctx->device || !dset)
        return;

    vk_efx_ensure_dummies();
    VkDescriptorImageInfo white_info = vk_efx_image_info(vk_efx.dummy_white, 0);
    VkDescriptorImageInfo norm_info  = vk_efx_image_info(vk_efx.dummy_normal, vk_efx.dummy_white);
    if (!white_info.imageView || !white_info.sampler)
        return;

    VkDescriptorImageInfo img_infos[8];
    img_infos[0] = vk_efx_image_info(vk_efx.atlas_handles[R_FX_ATLAS_MAIN_COLOR], vk_efx.dummy_white);
    img_infos[1] = vk_efx_image_info(vk_efx.atlas_handles[R_FX_ATLAS_MAIN_NORMAL], vk_efx.dummy_normal);
    img_infos[2] = vk_efx_image_info(
        vk_efx.atlas_handles[R_FX_ATLAS_GORE_COLOR]
            ? vk_efx.atlas_handles[R_FX_ATLAS_GORE_COLOR]
            : vk_efx.atlas_handles[R_FX_ATLAS_MAIN_COLOR],
        vk_efx.dummy_white);
    img_infos[3] = vk_efx_image_info(
        vk_efx.atlas_handles[R_FX_ATLAS_GORE_NORMAL]
            ? vk_efx.atlas_handles[R_FX_ATLAS_GORE_NORMAL]
            : vk_efx.atlas_handles[R_FX_ATLAS_MAIN_NORMAL],
        vk_efx.dummy_normal);
    img_infos[4] = vk_efx_image_info(vk_efx.atlas_handles[R_FX_ATLAS_BLOOD_COLOR], vk_efx.dummy_white);
    img_infos[5] = vk_efx_image_info(vk_efx.atlas_handles[R_FX_ATLAS_BLOOD_NORMAL], vk_efx.dummy_normal);

    img_infos[6].sampler     = vk_efx.scene_sampler ? vk_efx.scene_sampler : white_info.sampler;
    img_infos[6].imageView   = scene_color ? scene_color : white_info.imageView;
    img_infos[6].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    img_infos[7].sampler     = vk_efx.depth_sampler ? vk_efx.depth_sampler : white_info.sampler;
    img_infos[7].imageView   = scene_depth ? scene_depth : white_info.imageView;
    img_infos[7].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    for (int i = 0; i < 6; i++) {
        if (!img_infos[i].imageView)
            img_infos[i] = (i & 1) ? norm_info : white_info;
        if (i < 4) {
            if (vk_efx.atlas_sampler)
                img_infos[i].sampler = vk_efx.atlas_sampler;
        } else {
            if (vk_efx.atlas_aniso_sampler)
                img_infos[i].sampler = vk_efx.atlas_aniso_sampler;
        }
    }

    VkDescriptorBufferInfo buf_ubo = {
        .buffer = ubo->buffer,
        .offset = 0,
        .range  = sizeof(vk_efx_ubo_t),
    };
    VkDescriptorBufferInfo buf_fx = {
        .buffer = fx_ssbo->buffer,
        .offset = 0,
        .range  = VK_WHOLE_SIZE,
    };
    VkDescriptorBufferInfo buf_dist = {
        .buffer = distort_ssbo->buffer,
        .offset = 0,
        .range  = VK_WHOLE_SIZE,
    };

    VkWriteDescriptorSet writes[11];
    memset(writes, 0, sizeof(writes));
    for (uint32_t i = 0; i < 8u; i++) {
        writes[i].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet          = dset;
        writes[i].dstBinding      = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo      = &img_infos[i];
    }
    writes[8].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[8].dstSet          = dset;
    writes[8].dstBinding      = 8u;
    writes[8].descriptorCount = 1;
    writes[8].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[8].pBufferInfo     = &buf_ubo;

    writes[9].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[9].dstSet          = dset;
    writes[9].dstBinding      = 9u;
    writes[9].descriptorCount = 1;
    writes[9].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[9].pBufferInfo     = &buf_fx;

    writes[10].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[10].dstSet          = dset;
    writes[10].dstBinding      = 10u;
    writes[10].descriptorCount = 1;
    writes[10].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[10].pBufferInfo     = &buf_dist;

    vkUpdateDescriptorSets(ctx->device, q_countof(writes), writes, 0, NULL);
}

static bool vk_efx_create_pipeline_variant(vk_context_t *ctx,
                                         const uint32_t *vert_spv, size_t vert_size,
                                         const uint32_t *frag_spv, size_t frag_size,
                                         bool has_vertex_input,
                                         bool depth_test,
                                         bool depth_bias,
                                         bool for_reflect_pass,
                                         vk_efx_blend_mode_t blend_mode,
                                         VkPipeline *out_pipe)
{
    if (!ctx || !ctx->device || !vk_efx.pipeline_layout || !out_pipe)
        return false;
    VkRenderPass rp = for_reflect_pass ? ctx->reflect_render_pass : ctx->scene_render_pass;
    if (!rp)
        return false;

    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vert_size,
        .pCode = vert_spv,
    };
    VkShaderModuleCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = frag_size,
        .pCode = frag_spv,
    };
    if (vkCreateShaderModule(ctx->device, &vci, NULL, &vs) != VK_SUCCESS)
        return false;
    if (vkCreateShaderModule(ctx->device, &fci, NULL, &fs) != VK_SUCCESS) {
        vkDestroyShaderModule(ctx->device, vs, NULL);
        return false;
    }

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

    VkVertexInputBindingDescription vbind = {
        .binding = 0,
        .stride = (uint32_t)sizeof(r_blood_decal_vertex_t),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription vattrs[5] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
          .offset = (uint32_t)offsetof(r_blood_decal_vertex_t, pos_spawn) },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R16G16B16A16_UNORM,
          .offset = (uint32_t)offsetof(r_blood_decal_vertex_t, uv_life_meta) },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R8G8B8A8_SNORM,
          .offset = (uint32_t)offsetof(r_blood_decal_vertex_t, normal_sign) },
        { .location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_SNORM,
          .offset = (uint32_t)offsetof(r_blood_decal_vertex_t, tangent_wet) },
        { .location = 4, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM,
          .offset = (uint32_t)offsetof(r_blood_decal_vertex_t, light_alpha) },
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = has_vertex_input ? 1u : 0u,
        .pVertexBindingDescriptions = has_vertex_input ? &vbind : NULL,
        .vertexAttributeDescriptionCount = has_vertex_input ? q_countof(vattrs) : 0u,
        .pVertexAttributeDescriptions = has_vertex_input ? vattrs : NULL,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = depth_bias ? VK_TRUE : VK_FALSE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = for_reflect_pass ? VK_SAMPLE_COUNT_1_BIT : ctx->scene_samples,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = depth_test ? VK_TRUE : VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = depth_test ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS,
    };
    /* Identical blend attachment across color + MRT bloom (zero independentBlend).
     * Alpha always preserves destination (SSR weight). */
    VkBlendFactor src_col = VK_BLEND_FACTOR_ONE;
    VkBlendFactor dst_col = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    if (blend_mode == VK_EFX_BLEND_MULTIPLY) {
        src_col = VK_BLEND_FACTOR_DST_COLOR;
        dst_col = VK_BLEND_FACTOR_ZERO;
    } else if (blend_mode == VK_EFX_BLEND_ADD) {
        src_col = VK_BLEND_FACTOR_ONE;
        dst_col = VK_BLEND_FACTOR_ONE;
    }
    VkPipelineColorBlendAttachmentState att = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = src_col,
        .dstColorBlendFactor = dst_col,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState atts[2] = { att, att };
    const bool mrt = !for_reflect_pass && ctx->scene_bloom_mrt_active;
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = atts,
    };
    VkDynamicState dyn_states[3] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_BIAS,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = depth_bias ? 3u : 2u,
        .pDynamicStates = dyn_states,
    };
    VkGraphicsPipelineCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = q_countof(stages),
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = vk_efx.pipeline_layout,
        .renderPass = rp,
        .subpass = 0,
    };

    VkPipeline main_pipe = VK_NULL_HANDLE;
    bool ok = (vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                         &pinfo, NULL, &main_pipe) == VK_SUCCESS);
    if (ok && !for_reflect_pass && ctx->scene_single_sample_render_pass) {
        VkPipeline single_pipe = VK_NULL_HANDLE;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        pinfo.renderPass = ctx->scene_single_sample_render_pass;
        if (vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                      &pinfo, NULL, &single_pipe) == VK_SUCCESS) {
            if (!VK_RegisterScenePipelineVariant(ctx, main_pipe, single_pipe)) {
                vkDestroyPipeline(ctx->device, single_pipe, NULL);
            }
        }
    }

    vkDestroyShaderModule(ctx->device, vs, NULL);
    vkDestroyShaderModule(ctx->device, fs, NULL);
    if (ok) {
        *out_pipe = main_pipe;
    }
    return ok;
}

static void vk_efx_destroy_pipelines(vk_context_t *ctx)
{
    if (!ctx || !ctx->device)
        return;
    if (vk_efx.pipe_fx) {
        vkDestroyPipeline(ctx->device, vk_efx.pipe_fx, NULL);
        vk_efx.pipe_fx = VK_NULL_HANDLE;
    }
    if (vk_efx.pipe_fx_hwdepth) {
        vkDestroyPipeline(ctx->device, vk_efx.pipe_fx_hwdepth, NULL);
        vk_efx.pipe_fx_hwdepth = VK_NULL_HANDLE;
    }
    if (vk_efx.pipe_fx_reflect) {
        vkDestroyPipeline(ctx->device, vk_efx.pipe_fx_reflect, NULL);
        vk_efx.pipe_fx_reflect = VK_NULL_HANDLE;
    }
    if (vk_efx.pipe_distort) {
        vkDestroyPipeline(ctx->device, vk_efx.pipe_distort, NULL);
        vk_efx.pipe_distort = VK_NULL_HANDLE;
    }
    if (vk_efx.pipe_blood_stain) {
        vkDestroyPipeline(ctx->device, vk_efx.pipe_blood_stain, NULL);
        vk_efx.pipe_blood_stain = VK_NULL_HANDLE;
    }
    if (vk_efx.pipe_blood) {
        vkDestroyPipeline(ctx->device, vk_efx.pipe_blood, NULL);
        vk_efx.pipe_blood = VK_NULL_HANDLE;
    }
}

bool VK_EnhancedFX_Init(vk_context_t *ctx)
{
    if (!ctx || !ctx->device)
        return false;
    if (vk_efx.initialized)
        return true;

    memset(&vk_efx, 0, sizeof(vk_efx));
    vk_efx.ctx = ctx;

    /* Set 0 descriptor layout: bindings 0..7 combined image samplers, 8 UBO, 9..10 SSBOs */
    VkDescriptorSetLayoutBinding bindings[11];
    memset(bindings, 0, sizeof(bindings));
    for (uint32_t i = 0; i < 8u; i++) {
        bindings[i].binding         = i;
        bindings[i].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    bindings[8].binding         = 8u;
    bindings[8].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[8].descriptorCount = 1;
    bindings[8].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    bindings[9].binding         = 9u;
    bindings[9].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[9].descriptorCount = 1;
    bindings[9].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT;

    bindings[10].binding         = 10u;
    bindings[10].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[10].descriptorCount = 1;
    bindings[10].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT;

    VkDescriptorSetLayoutCreateInfo slci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(bindings),
        .pBindings = bindings,
    };
    if (vkCreateDescriptorSetLayout(ctx->device, &slci, NULL, &vk_efx.set_layout) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }

    VkDescriptorSetLayout shadow_layout = VK_Shadow_GetDescriptorSetLayout();
    if (!shadow_layout) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }
    VkDescriptorSetLayout set_layouts[2] = { vk_efx.set_layout, shadow_layout };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 2,
        .pSetLayouts = set_layouts,
    };
    if (vkCreatePipelineLayout(ctx->device, &plci, NULL, &vk_efx.pipeline_layout) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }

    const uint32_t total_sets = VK_MAX_FRAMES_IN_FLIGHT * 2u;
    VkDescriptorPoolSize pool_sizes[3] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, total_sets * 8u },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         total_sets * 1u },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         total_sets * 2u },
    };
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = total_sets,
        .poolSizeCount = q_countof(pool_sizes),
        .pPoolSizes = pool_sizes,
    };
    if (vkCreateDescriptorPool(ctx->device, &dpci, NULL, &vk_efx.desc_pool) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = 0.0f,
    };
    if (vkCreateSampler(ctx->device, &sci, NULL, &vk_efx.scene_sampler) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_NEAREST;
    if (vkCreateSampler(ctx->device, &sci, NULL, &vk_efx.depth_sampler) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }
    VkSamplerCreateInfo asci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .anisotropyEnable = VK_FALSE,
        .maxAnisotropy = 1.0f,
        .minLod = 0.0f,
        /* Clamp mipmaps to <= 3 so 8x8 / 4x4 atlas cells never bleed across tile borders */
        .maxLod = 3.0f,
    };
    if (vkCreateSampler(ctx->device, &asci, NULL, &vk_efx.atlas_sampler) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }
    if (ctx->sampler_anisotropy_supported && ctx->max_sampler_anisotropy >= 2.0f) {
        asci.anisotropyEnable = VK_TRUE;
        asci.maxAnisotropy = min(ctx->max_sampler_anisotropy, 4.0f);
    }
    if (vkCreateSampler(ctx->device, &asci, NULL, &vk_efx.atlas_aniso_sampler) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }

    VkDescriptorSetLayout alloc_layouts[VK_MAX_FRAMES_IN_FLIGHT * 2u];
    for (uint32_t i = 0; i < total_sets; i++)
        alloc_layouts[i] = vk_efx.set_layout;
    VkDescriptorSet alloc_sets[VK_MAX_FRAMES_IN_FLIGHT * 2u];
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_efx.desc_pool,
        .descriptorSetCount = total_sets,
        .pSetLayouts = alloc_layouts,
    };
    if (vkAllocateDescriptorSets(ctx->device, &dsai, alloc_sets) != VK_SUCCESS) {
        VK_EnhancedFX_Shutdown(ctx);
        return false;
    }

    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        vk_efx.frames[s].desc_set           = alloc_sets[s * 2u];
        vk_efx.frames[s].reflect_desc_set   = alloc_sets[s * 2u + 1u];
        vk_efx.frames[s].desc_dirty         = true;
        vk_efx.frames[s].reflect_desc_dirty = true;
        if (!vk_efx_ensure_buf(ctx, &vk_efx.frames[s].ubo, sizeof(vk_efx_ubo_t),
                               VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, "efx ubo", NULL) ||
            !vk_efx_ensure_buf(ctx, &vk_efx.frames[s].reflect_ubo, sizeof(vk_efx_ubo_t),
                               VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, "efx reflect ubo", NULL) ||
            !vk_efx_ensure_buf(ctx, &vk_efx.frames[s].fx_ssbo, 4096u,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "efx fx ssbo", NULL) ||
            !vk_efx_ensure_buf(ctx, &vk_efx.frames[s].reflect_fx_ssbo, 4096u,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "efx reflect ssbo", NULL) ||
            !vk_efx_ensure_buf(ctx, &vk_efx.frames[s].distort_ssbo, 2048u,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "efx distort ssbo", NULL)) {
            VK_EnhancedFX_Shutdown(ctx);
            return false;
        }
    }

    vk_efx.initialized = true;
    return true;
}

bool VK_EnhancedFX_CreateSwapchainResources(vk_context_t *ctx)
{
    if (!vk_efx.initialized || !ctx || !ctx->device)
        return false;
    vk_efx_destroy_pipelines(ctx);

    const bool mrt = ctx->scene_bloom_mrt_active;
    if (!vk_efx_create_pipeline_variant(
            ctx,
            vk_enhanced_fx_vert_spv, vk_enhanced_fx_vert_spv_size,
            mrt ? vk_enhanced_fx_mrt_frag_spv : vk_enhanced_fx_frag_spv,
            mrt ? vk_enhanced_fx_mrt_frag_spv_size : vk_enhanced_fx_frag_spv_size,
            false, false, false, false, VK_EFX_BLEND_PREMUL, &vk_efx.pipe_fx)) {
        return false;
    }
    if (!vk_efx_create_pipeline_variant(
            ctx,
            vk_enhanced_fx_vert_spv, vk_enhanced_fx_vert_spv_size,
            mrt ? vk_enhanced_fx_mrt_frag_spv : vk_enhanced_fx_frag_spv,
            mrt ? vk_enhanced_fx_mrt_frag_spv_size : vk_enhanced_fx_frag_spv_size,
            false, true, false, false, VK_EFX_BLEND_PREMUL, &vk_efx.pipe_fx_hwdepth)) {
        vk_efx_destroy_pipelines(ctx);
        return false;
    }
    if (!vk_efx_create_pipeline_variant(
            ctx,
            vk_fx_distortion_vert_spv, vk_fx_distortion_vert_spv_size,
            mrt ? vk_fx_distortion_mrt_frag_spv : vk_fx_distortion_frag_spv,
            mrt ? vk_fx_distortion_mrt_frag_spv_size : vk_fx_distortion_frag_spv_size,
            false, false, false, false, VK_EFX_BLEND_PREMUL, &vk_efx.pipe_distort)) {
        vk_efx_destroy_pipelines(ctx);
        return false;
    }
    if (!vk_efx_create_pipeline_variant(
            ctx,
            vk_blood_decals_vert_spv, vk_blood_decals_vert_spv_size,
            mrt ? vk_blood_decals_stain_mrt_frag_spv : vk_blood_decals_stain_frag_spv,
            mrt ? vk_blood_decals_stain_mrt_frag_spv_size : vk_blood_decals_stain_frag_spv_size,
            true, true, true, false, VK_EFX_BLEND_MULTIPLY, &vk_efx.pipe_blood_stain)) {
        vk_efx_destroy_pipelines(ctx);
        return false;
    }
    if (!vk_efx_create_pipeline_variant(
            ctx,
            vk_blood_decals_vert_spv, vk_blood_decals_vert_spv_size,
            mrt ? vk_blood_decals_mrt_frag_spv : vk_blood_decals_frag_spv,
            mrt ? vk_blood_decals_mrt_frag_spv_size : vk_blood_decals_frag_spv_size,
            true, true, true, false, VK_EFX_BLEND_ADD, &vk_efx.pipe_blood)) {
        vk_efx_destroy_pipelines(ctx);
        return false;
    }
    if (ctx->reflect_render_pass) {
        (void)vk_efx_create_pipeline_variant(
            ctx,
            vk_enhanced_fx_vert_spv, vk_enhanced_fx_vert_spv_size,
            vk_enhanced_fx_frag_spv, vk_enhanced_fx_frag_spv_size,
            false, true, false, true, VK_EFX_BLEND_PREMUL, &vk_efx.pipe_fx_reflect);
    }

    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        vk_efx.frames[s].bound_scene_color = VK_NULL_HANDLE;
        vk_efx.frames[s].bound_scene_depth = VK_NULL_HANDLE;
        vk_efx.frames[s].desc_dirty = true;
        vk_efx.frames[s].reflect_desc_dirty = true;
    }
    return true;
}

void VK_EnhancedFX_DestroySwapchainResources(vk_context_t *ctx)
{
    vk_efx_destroy_pipelines(ctx);
    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        vk_efx.frames[s].bound_scene_color = VK_NULL_HANDLE;
        vk_efx.frames[s].bound_scene_depth = VK_NULL_HANDLE;
        vk_efx.frames[s].desc_dirty = true;
        vk_efx.frames[s].reflect_desc_dirty = true;
    }
}

void VK_EnhancedFX_Shutdown(vk_context_t *ctx)
{
    if (ctx && ctx->device) {
        VK_WaitForSubmittedFrames(ctx, "enhanced fx shutdown");
    }
    vk_efx_destroy_pipelines(ctx);
    vk_efx_release_atlases(ctx);

    if (vk_efx.dummy_white) {
        VK_UI_UnregisterImage(vk_efx.dummy_white);
        vk_efx.dummy_white = 0;
    }
    if (vk_efx.dummy_normal) {
        VK_UI_UnregisterImage(vk_efx.dummy_normal);
        vk_efx.dummy_normal = 0;
    }

    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        vk_efx_destroy_buf(ctx, &vk_efx.frames[s].ubo);
        vk_efx_destroy_buf(ctx, &vk_efx.frames[s].reflect_ubo);
        vk_efx_destroy_buf(ctx, &vk_efx.frames[s].fx_ssbo);
        vk_efx_destroy_buf(ctx, &vk_efx.frames[s].reflect_fx_ssbo);
        vk_efx_destroy_buf(ctx, &vk_efx.frames[s].distort_ssbo);
        vk_efx_destroy_buf(ctx, &vk_efx.frames[s].blood_vbo);
        vk_efx.frames[s].blood_vbo_revision = 0u;
        vk_efx_destroy_buf(ctx, &vk_efx.frames[s].blood_ibo);
    }

    if (ctx && ctx->device) {
        if (vk_efx.scene_sampler) {
            vkDestroySampler(ctx->device, vk_efx.scene_sampler, NULL);
            vk_efx.scene_sampler = VK_NULL_HANDLE;
        }
        if (vk_efx.depth_sampler) {
            vkDestroySampler(ctx->device, vk_efx.depth_sampler, NULL);
            vk_efx.depth_sampler = VK_NULL_HANDLE;
        }
        if (vk_efx.atlas_sampler) {
            vkDestroySampler(ctx->device, vk_efx.atlas_sampler, NULL);
            vk_efx.atlas_sampler = VK_NULL_HANDLE;
        }
        if (vk_efx.atlas_aniso_sampler) {
            vkDestroySampler(ctx->device, vk_efx.atlas_aniso_sampler, NULL);
            vk_efx.atlas_aniso_sampler = VK_NULL_HANDLE;
        }
        if (vk_efx.desc_pool) {
            vkDestroyDescriptorPool(ctx->device, vk_efx.desc_pool, NULL);
            vk_efx.desc_pool = VK_NULL_HANDLE;
        }
        if (vk_efx.pipeline_layout) {
            vkDestroyPipelineLayout(ctx->device, vk_efx.pipeline_layout, NULL);
            vk_efx.pipeline_layout = VK_NULL_HANDLE;
        }
        if (vk_efx.set_layout) {
            vkDestroyDescriptorSetLayout(ctx->device, vk_efx.set_layout, NULL);
            vk_efx.set_layout = VK_NULL_HANDLE;
        }
    }
    memset(&vk_efx, 0, sizeof(vk_efx));
}

static void vk_efx_fill_ubo(vk_efx_ubo_t *u,
                            const float view_proj[16],
                            const vec3_t cam_org,
                            const vec3_t cam_fwd,
                            const vec3_t cam_right,
                            const vec3_t cam_up,
                            float time_sec,
                            float fov_x, float fov_y,
                            float znear, float zfar,
                            const VkExtent2D *extent,
                            const r_effects_config_t *cfg,
                            const r_fx_frame_batch_t *batch,
                            bool depth_ok, bool vol_active,
                            bool use_bloom_mrt, bool is_reflection)
{
    memset(u, 0, sizeof(*u));
    memcpy(u->view_proj, view_proj, sizeof(u->view_proj));
    VectorCopy(cam_org, u->cam_org);
    u->cam_org[3] = time_sec;
    VectorCopy(cam_fwd, u->cam_fwd);
    VectorCopy(cam_right, u->cam_right);
    VectorCopy(cam_up, u->cam_up);

    u->efx_params[0] = cfg->softness_scale;
    u->efx_params[1] = (float)cfg->lighting_tier;
    u->efx_params[2] = (float)cfg->quality;
    /* Keep dynamic lighting enabled whenever cfg->lighting_enabled is set so
     * persistent PBR blood decals still receive dlights/sun/GI/shadows after
     * airborne particles expire (matches OpenGL parity). */
    u->efx_params[3] = cfg->lighting_enabled ? 1.0f : 0.0f;

    float vm_sx = 0.0f, vm_sy = 0.0f;
    if (!is_reflection && batch && batch->has_viewmodel_fov &&
        batch->viewmodel_fov_x > 1.0f && batch->viewmodel_fov_y > 1.0f &&
        fov_x > 1.0f && fov_y > 1.0f) {
        const float tx_m = tanf(DEG2RAD(fov_x * 0.5f));
        const float ty_m = tanf(DEG2RAD(fov_y * 0.5f));
        const float tx_v = tanf(DEG2RAD(batch->viewmodel_fov_x * 0.5f));
        const float ty_v = tanf(DEG2RAD(batch->viewmodel_fov_y * 0.5f));
        if (tx_v > 1e-4f && ty_v > 1e-4f) {
            vm_sx = tx_m / tx_v;
            vm_sy = ty_m / ty_v;
        }
    }
    u->efx_viewmodel[0] = vm_sx;
    u->efx_viewmodel[1] = vm_sy;
    u->efx_viewmodel[2] = cfg->distortion_chromatic ? 0.14f : 0.0f;
    u->efx_viewmodel[3] = 0.036f;

    const float rw = (float)max(extent->width, 1u);
    const float rh = (float)max(extent->height, 1u);
    u->efx_screen[0] = 1.0f / rw;
    u->efx_screen[1] = 1.0f / rh;
    u->efx_screen[2] = znear;
    u->efx_screen[3] = zfar;

    const float hx = 0.5f / rw;
    const float hy = 0.5f / rh;
    u->liquid_bounds[0] = hx;
    u->liquid_bounds[1] = hy;
    u->liquid_bounds[2] = 1.0f - hx;
    u->liquid_bounds[3] = 1.0f - hy;

    const float tx = tanf(DEG2RAD(max(fov_x, 10.0f) * 0.5f));
    const float ty = tanf(DEG2RAD(max(fov_y, 10.0f) * 0.5f));
    u->liquid_surface[0] = VK_IsLinearPipeline() ? 1.0f : 0.0f;
    u->liquid_surface[2] = (tx > 1e-4f) ? (0.5f / tx) : 0.5f;
    u->liquid_surface[3] = (ty > 1e-4f) ? (0.5f / ty) : 0.5f;

    u->view_flags[0] = depth_ok ? 1.0f : 0.0f;
    u->view_flags[1] = vol_active ? 1.0f : 0.0f;
    u->view_flags[2] = use_bloom_mrt ? 1.0f : 0.0f;
    u->view_flags[3] = is_reflection ? 1.0f : 0.0f;
}

void VK_EnhancedFX_PrepareFrame(vk_context_t *ctx,
                                const refdef_t *fd,
                                const float view_proj[16],
                                float znear, float zfar,
                                const VkExtent2D *extent,
                                bool vol_active)
{
    vk_efx.frame_ready = false;
    memset(&vk_efx.batch, 0, sizeof(vk_efx.batch));
    R_EnhancedFX_GetConfig(&vk_efx.cfg);

    if (!vk_efx.initialized || !ctx || !fd || !view_proj || !extent ||
        !vk_efx.cfg.enabled || (fd->rdflags & RDF_NOWORLDMODEL)) {
        if (!vk_efx.cfg.enabled && vk_efx.atlas_vram_bytes > 0) {
            vk_efx_release_atlases(ctx);
        }
        R_EnhancedFX_UpdateRenderStats(0, 0, 0, 0.0f, 0.0f, 0.0f);
        return;
    }

    R_EnhancedFX_BuildViewBatch(fd, znear, zfar, 0, false, &vk_efx.batch);
    vk_efx.active_slot = ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    vk_efx.vol_active = vol_active && vk_efx.cfg.volumetric_fog_enabled;
    memcpy(vk_efx.view_proj, view_proj, sizeof(vk_efx.view_proj));
    VectorCopy(fd->vieworg, vk_efx.cam_org);
    AngleVectors(fd->viewangles, vk_efx.cam_fwd, vk_efx.cam_right, vk_efx.cam_up);
    vk_efx.time_sec = fd->time;
    vk_efx.fov_x = fd->fov_x;
    vk_efx.fov_y = fd->fov_y;
    vk_efx.znear = znear;
    vk_efx.zfar = zfar;
    vk_efx.extent = *extent;

    /* Lazily register only the atlases actually needed this frame (before VK_UI_RecordUploads). */
    const bool has_paint  = R_BloodDecals_HasPaint();
    const bool allow_bld  = vk_efx.cfg.gore_enabled || has_paint;
    const bool need_fx    = (vk_efx.batch.fx_count > 0);
    const bool need_gore  = need_fx && vk_efx.cfg.gore_enabled;
    const bool need_blood = (vk_efx.batch.blood_vert_count >= 3u) &&
                            (vk_efx.batch.blood_index_count >= 3u) && allow_bld;
    vk_efx_ensure_atlases(need_fx, need_gore, need_blood, false);

    vk_efx_frame_t *fr = &vk_efx.frames[vk_efx.active_slot];
    bool resized = false;
    bool distort_resized = false;
    if (vk_efx.batch.fx_instances && vk_efx.batch.fx_count > 0) {
        const uint32_t cnt = min(vk_efx.batch.fx_count, R_FX_MAX_GPU_INSTANCES);
        const VkDeviceSize bytes = (VkDeviceSize)cnt * sizeof(r_gpu_fx_instance_t);
        bool r = false;
        if (vk_efx_ensure_buf(ctx, &fr->fx_ssbo, bytes,
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "efx fx ssbo", &r) &&
            fr->fx_ssbo.mapped) {
            memcpy(fr->fx_ssbo.mapped, vk_efx.batch.fx_instances, (size_t)bytes);
            resized |= r;
        }
    }
    if (vk_efx.batch.distort_instances && vk_efx.batch.distort_count > 0 &&
        vk_efx.cfg.distortion_enabled) {
        const uint32_t cnt = min(vk_efx.batch.distort_count, R_FX_MAX_GPU_DISTORT);
        const VkDeviceSize bytes = (VkDeviceSize)cnt * sizeof(r_gpu_fx_distort_instance_t);
        bool r = false;
        if (vk_efx_ensure_buf(ctx, &fr->distort_ssbo, bytes,
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "efx distort ssbo", &r) &&
            fr->distort_ssbo.mapped) {
            memcpy(fr->distort_ssbo.mapped, vk_efx.batch.distort_instances, (size_t)bytes);
            resized |= r;
            distort_resized |= r;
        }
    }
    if (vk_efx.batch.blood_verts && vk_efx.batch.blood_vert_count >= 3u &&
        vk_efx.batch.blood_indices && vk_efx.batch.blood_index_count >= 3u && allow_bld) {
        const uint32_t vcnt = min(vk_efx.batch.blood_vert_count, R_FX_MAX_BLOOD_VERTICES);
        const VkDeviceSize vbytes = (VkDeviceSize)vcnt * sizeof(r_blood_decal_vertex_t);
        bool vgrown = false;
        if (vk_efx_ensure_buf(ctx, &fr->blood_vbo, vbytes,
                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, "efx blood vbo", &vgrown) &&
            fr->blood_vbo.mapped) {
            /* Retained 36B vertex arena: 0 bytes copied on steady frames when revision matches! */
            if (vgrown || fr->blood_vbo_revision != vk_efx.batch.blood_vert_revision) {
                memcpy(fr->blood_vbo.mapped, vk_efx.batch.blood_verts, (size_t)vbytes);
                fr->blood_vbo_revision = vk_efx.batch.blood_vert_revision;
            }
        }
        const uint32_t icnt = min(vk_efx.batch.blood_index_count, R_FX_MAX_BLOOD_INDICES);
        const VkDeviceSize ibytes = (VkDeviceSize)icnt * sizeof(uint16_t);
        if (vk_efx_ensure_buf(ctx, &fr->blood_ibo, ibytes,
                              VK_BUFFER_USAGE_INDEX_BUFFER_BIT, "efx blood ibo", NULL) &&
            fr->blood_ibo.mapped) {
            memcpy(fr->blood_ibo.mapped, vk_efx.batch.blood_indices, (size_t)ibytes);
        }
    }
    if (resized)
        fr->desc_dirty = true;
    if (distort_resized)
        fr->reflect_desc_dirty = true;

    vk_efx.frame_ready = true;
    R_EnhancedFX_UpdateRenderStats(
        vk_efx.batch.fx_count,
        vk_efx.cfg.distortion_enabled ? vk_efx.batch.distort_count : 0u,
        allow_bld ? vk_efx.batch.blood_index_count : 0u,
        0.0f, 0.0f, 0.0f);
}

bool VK_EnhancedFX_HasBloodDecals(void)
{
    const bool has_paint = R_BloodDecals_HasPaint();
    return vk_efx.initialized && vk_efx.frame_ready && vk_efx.cfg.enabled &&
           (vk_efx.cfg.gore_enabled || has_paint) &&
           vk_efx.pipe_blood_stain && vk_efx.pipe_blood &&
           vk_efx.batch.blood_verts && vk_efx.batch.blood_vert_count >= 3u &&
           vk_efx.batch.blood_indices && vk_efx.batch.blood_index_count >= 3u;
}

bool VK_EnhancedFX_HasDistortion(void)
{
    return vk_efx.initialized && vk_efx.frame_ready && vk_efx.cfg.enabled &&
           vk_efx.cfg.distortion_enabled && vk_efx.pipe_distort &&
           vk_efx.batch.distort_instances && vk_efx.batch.distort_count > 0;
}

bool VK_EnhancedFX_HasParticles(void)
{
    return vk_efx.initialized && vk_efx.frame_ready && vk_efx.cfg.enabled &&
           vk_efx.pipe_fx && vk_efx.batch.fx_instances && vk_efx.batch.fx_count > 0;
}

bool VK_EnhancedFX_NeedsSceneDepthCopy(void)
{
    return VK_EnhancedFX_HasDistortion() || VK_EnhancedFX_HasParticles();
}

void VK_EnhancedFX_BindSceneViews(vk_context_t *ctx,
                                  uint32_t frame_slot,
                                  VkImageView scene_color_view,
                                  VkImageView scene_depth_view,
                                  bool depth_ok,
                                  bool vol_active)
{
    if (!vk_efx.initialized || !ctx || !vk_efx.frame_ready)
        return;
    const uint32_t slot = frame_slot % VK_MAX_FRAMES_IN_FLIGHT;
    vk_efx_frame_t *fr = &vk_efx.frames[slot];

    const bool eff_depth_ok = depth_ok && (scene_depth_view != VK_NULL_HANDLE);
    const bool eff_vol = (vol_active || vk_efx.vol_active) && vk_efx.cfg.volumetric_fog_enabled;
    fr->depth_ok = eff_depth_ok;

    vk_efx_ubo_t u;
    vk_efx_fill_ubo(&u, vk_efx.view_proj, vk_efx.cam_org, vk_efx.cam_fwd,
                    vk_efx.cam_right, vk_efx.cam_up, vk_efx.time_sec,
                    vk_efx.fov_x, vk_efx.fov_y, vk_efx.znear, vk_efx.zfar,
                    &vk_efx.extent, &vk_efx.cfg, &vk_efx.batch,
                    eff_depth_ok, eff_vol,
                    ctx->scene_bloom_mrt_active && vk_efx.cfg.bloom_mrt_enabled,
                    false);
    if (fr->ubo.mapped) {
        memcpy(fr->ubo.mapped, &u, sizeof(u));
    }

    if (fr->desc_dirty ||
        fr->bound_scene_color != scene_color_view ||
        fr->bound_scene_depth != scene_depth_view) {
        vk_efx_update_descriptor_set(ctx, fr->desc_set,
                                     &fr->ubo, &fr->fx_ssbo, &fr->distort_ssbo,
                                     scene_color_view, scene_depth_view);
        fr->bound_scene_color = scene_color_view;
        fr->bound_scene_depth = scene_depth_view;
        fr->desc_dirty = false;
    }
}

static void vk_efx_set_viewport_scissor(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VkViewport vp = {
        .x = 0.0f,
        .y = (float)extent->height,
        .width = (float)extent->width,
        .height = -(float)extent->height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D sc = {
        .offset = { 0, 0 },
        .extent = *extent,
    };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

void VK_EnhancedFX_RecordBloodDecals(VkCommandBuffer cmd,
                                     const VkExtent2D *extent)
{
    if (!VK_EnhancedFX_HasBloodDecals() || !extent || !extent->width || !extent->height)
        return;

    VkPipeline pipe_stain = VK_SelectScenePipeline(vk_efx.ctx, vk_efx.pipe_blood_stain);
    VkPipeline pipe_add = VK_SelectScenePipeline(vk_efx.ctx, vk_efx.pipe_blood);
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    vk_efx_frame_t *fr = &vk_efx.frames[vk_efx.active_slot];
    if (!pipe_stain || !pipe_add || !shadow_set ||
        !fr->blood_vbo.buffer || !fr->blood_ibo.buffer || fr->desc_dirty)
        return;

    const uint64_t t0 = Sys_Microseconds();
    const uint32_t icount = min(vk_efx.batch.blood_index_count, R_FX_MAX_BLOOD_INDICES);
    vk_efx_set_viewport_scissor(cmd, extent);
    vkCmdSetDepthBias(cmd, -2.0f, 0.0f, -1.0f);
    VkDescriptorSet sets[2] = { fr->desc_set, shadow_set };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_efx.pipeline_layout, 0, 2, sets, 0, NULL);
    VkDeviceSize ofs = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &fr->blood_vbo.buffer, &ofs);
    vkCmdBindIndexBuffer(cmd, fr->blood_ibo.buffer, 0, VK_INDEX_TYPE_UINT16);
    /* Pass 1: Multiplicative Beer-Lambert optical absorption & porous wet darkening */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_stain);
    vkCmdDrawIndexed(cmd, icount, 1, 0, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, icount);
    /* Pass 2: Additive deep hemoglobin scatter & meniscus-driven wet specular */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_add);
    vkCmdDrawIndexed(cmd, icount, 1, 0, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, icount);
    R_EnhancedFX_UpdatePassStat(2, icount, (float)(Sys_Microseconds() - t0) * 0.001f);
}

void VK_EnhancedFX_RecordDistortion(VkCommandBuffer cmd,
                                    const VkExtent2D *extent)
{
    if (!VK_EnhancedFX_HasDistortion() || !extent || !extent->width || !extent->height)
        return;

    VkPipeline pipe = VK_SelectScenePipeline(vk_efx.ctx, vk_efx.pipe_distort);
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    vk_efx_frame_t *fr = &vk_efx.frames[vk_efx.active_slot];
    if (!pipe || !shadow_set || !fr->bound_scene_color || !fr->bound_scene_depth)
        return;

    const uint64_t t0 = Sys_Microseconds();
    const uint32_t cnt = min(vk_efx.batch.distort_count, R_FX_MAX_GPU_DISTORT);
    vk_efx_set_viewport_scissor(cmd, extent);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDescriptorSet sets[2] = { fr->desc_set, shadow_set };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_efx.pipeline_layout, 0, 2, sets, 0, NULL);
    vkCmdDraw(cmd, 6u, cnt, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_ENTITY, 0, cnt * 6u);
    R_EnhancedFX_UpdatePassStat(1, cnt, (float)(Sys_Microseconds() - t0) * 0.001f);
}

void VK_EnhancedFX_RecordFX(VkCommandBuffer cmd,
                            const VkExtent2D *extent)
{
    if (!VK_EnhancedFX_HasParticles() || !extent || !extent->width || !extent->height)
        return;

    vk_efx_frame_t *fr = &vk_efx.frames[vk_efx.active_slot];
    VkPipeline base_pipe = fr->depth_ok
        ? vk_efx.pipe_fx
        : (vk_efx.pipe_fx_hwdepth ? vk_efx.pipe_fx_hwdepth : vk_efx.pipe_fx);
    VkPipeline pipe = VK_SelectScenePipeline(vk_efx.ctx, base_pipe);
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!pipe || !shadow_set || fr->desc_dirty)
        return;

    const uint64_t t0 = Sys_Microseconds();
    const uint32_t cnt = min(vk_efx.batch.fx_count, R_FX_MAX_GPU_INSTANCES);
    vk_efx_set_viewport_scissor(cmd, extent);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDescriptorSet sets[2] = { fr->desc_set, shadow_set };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_efx.pipeline_layout, 0, 2, sets, 0, NULL);
    vkCmdDraw(cmd, 6u, cnt, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_ENTITY, 0, cnt * 6u);
    R_EnhancedFX_UpdatePassStat(0, cnt, (float)(Sys_Microseconds() - t0) * 0.001f);
}

void VK_EnhancedFX_RecordReflection(VkCommandBuffer cmd,
                                    const VkExtent2D *extent,
                                    const float reflect_vp[16],
                                    const vec3_t cam_org,
                                    const vec3_t cam_angles,
                                    float fov_x, float fov_y)
{
    if (!vk_efx.initialized || !vk_efx.frame_ready || !vk_efx.cfg.enabled ||
        !vk_efx.pipe_fx_reflect || !extent || !extent->width || !extent->height ||
        !reflect_vp)
        return;

    refdef_t rfd;
    memset(&rfd, 0, sizeof(rfd));
    VectorCopy(cam_org, rfd.vieworg);
    VectorCopy(cam_angles, rfd.viewangles);
    rfd.fov_x = fov_x;
    rfd.fov_y = fov_y;
    rfd.width = (int)extent->width;
    rfd.height = (int)extent->height;

    r_fx_frame_batch_t rbatch;
    R_EnhancedFX_BuildViewBatch(&rfd, vk_efx.znear, vk_efx.zfar, 1, true, &rbatch);
    if (!rbatch.fx_instances || rbatch.fx_count == 0)
        return;

    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!shadow_set)
        return;

    vk_efx_frame_t *fr = &vk_efx.frames[vk_efx.active_slot];
    const uint32_t cnt = min(rbatch.fx_count, R_FX_MAX_GPU_INSTANCES);
    const VkDeviceSize bytes = (VkDeviceSize)cnt * sizeof(r_gpu_fx_instance_t);
    bool resized = false;
    if (!vk_efx_ensure_buf(vk_efx.ctx, &fr->reflect_fx_ssbo, bytes,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "efx reflect ssbo", &resized) ||
        !fr->reflect_fx_ssbo.mapped)
        return;
    memcpy(fr->reflect_fx_ssbo.mapped, rbatch.fx_instances, (size_t)bytes);

    vec3_t rfwd, rright, rup;
    AngleVectors(cam_angles, rfwd, rright, rup);
    vk_efx_ubo_t ru;
    vk_efx_fill_ubo(&ru, reflect_vp, cam_org, rfwd, rright, rup, vk_efx.time_sec,
                    fov_x, fov_y,
                    vk_efx.znear, vk_efx.zfar, extent, &vk_efx.cfg, &rbatch,
                    false, false, false, true);
    if (fr->reflect_ubo.mapped) {
        memcpy(fr->reflect_ubo.mapped, &ru, sizeof(ru));
    }

    if (fr->reflect_desc_dirty || resized) {
        vk_efx_update_descriptor_set(vk_efx.ctx, fr->reflect_desc_set,
                                     &fr->reflect_ubo, &fr->reflect_fx_ssbo, &fr->distort_ssbo,
                                     VK_NULL_HANDLE, VK_NULL_HANDLE);
        fr->reflect_desc_dirty = false;
    }

    vk_efx_set_viewport_scissor(cmd, extent);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_efx.pipe_fx_reflect);
    VkDescriptorSet sets[2] = { fr->reflect_desc_set, shadow_set };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_efx.pipeline_layout, 0, 2, sets, 0, NULL);
    vkCmdDraw(cmd, 6u, cnt, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_ENTITY, 0, cnt * 6u);
}

VkDescriptorSet VK_EnhancedFX_GetImpactDecalAtlasSet(void)
{
    if (!vk_efx.initialized || !R_EnhancedFX_IsEnabled())
        return VK_NULL_HANDLE;
    vk_efx_ensure_atlases(false, false, false, true);
    if (!vk_efx.atlas_handles[R_FX_ATLAS_DECAL_COLOR])
        return VK_NULL_HANDLE;
    return VK_UI_GetDescriptorSetForImage(vk_efx.atlas_handles[R_FX_ATLAS_DECAL_COLOR]);
}
