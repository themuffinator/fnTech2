/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "vk_mesh3d.h"
#include "vk_alloc.h"
#include "vk_mesh3d_spv.h"
#include "vk_ui.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define VK_M3D_MAX_PIPELINES 64

typedef struct {
    float mvp[16];
    float model[16];
    float color[4];
    float light_dir_flags[4];
    float ambient[4];
    float diffuse[4];
} vk_m3d_ubo_t;

typedef enum {
    VK_M3D_CMD_BEGIN_VIEW = 0,
    VK_M3D_CMD_DRAW_IMMEDIATE,
    VK_M3D_CMD_DRAW_COMPILED,
    VK_M3D_CMD_END_VIEW,
} vk_m3d_cmd_kind_t;

typedef struct {
    vk_m3d_cmd_kind_t   kind;
    r_mesh3d_view_t     view;
    uint32_t            first_vertex;
    uint32_t            first_index;
    uint32_t            index_count;
    uint32_t            geom_handle;
    uint32_t            ubo_index;
    uint32_t            flags;
    qhandle_t           texture;
    qhandle_t           lightmap;
} vk_m3d_cmd_t;

typedef struct {
    bool            in_use;
    VkBuffer        vertex_buffer;
    VkDeviceMemory  vertex_memory;
    VkBuffer        index_buffer;
    VkDeviceMemory  index_memory;
    uint32_t        num_verts;
    uint32_t        num_indices;
} vk_m3d_geom_slot_t;

typedef struct {
    uint32_t        key;
    VkPipeline      pipeline;
} vk_m3d_pipe_entry_t;

typedef struct {
    VkBuffer        vb;
    VkDeviceMemory  vb_mem;
    void           *vb_mapped;
    size_t          vb_bytes;

    VkBuffer        ib;
    VkDeviceMemory  ib_mem;
    void           *ib_mapped;
    size_t          ib_bytes;

    VkBuffer        ubo;
    VkDeviceMemory  ubo_mem;
    void           *ubo_mapped;
    size_t          ubo_bytes;
    VkDescriptorSet ubo_set;
} vk_m3d_frame_t;

static struct {
    vk_context_t           *ctx;
    bool                    initialized;
    bool                    swapchain_ready;

    uint32_t                ubo_stride;

    VkDescriptorSetLayout   ubo_set_layout;
    VkDescriptorPool        ubo_pool;
    VkPipelineLayout        pipeline_layout;
    VkShaderModule          vert_shader;
    VkShaderModule          frag_shader;

    vk_m3d_pipe_entry_t     pipelines[VK_M3D_MAX_PIPELINES];
    uint32_t                pipeline_count;

    vk_m3d_frame_t          frames[VK_MAX_FRAMES_IN_FLIGHT];

    vk_m3d_geom_slot_t     *geoms;
    uint32_t                geom_capacity;

    // CPU-side staging arrays for current frame
    r_mesh3d_vertex_t      *verts;
    uint32_t                vert_count;
    uint32_t                vert_capacity;

    uint32_t               *indices;
    uint32_t                index_count;
    uint32_t                index_capacity;

    vk_m3d_ubo_t           *ubos;
    uint32_t                ubo_count;
    uint32_t                ubo_capacity;

    vk_m3d_cmd_t           *cmds;
    uint32_t                cmd_count;
    uint32_t                cmd_capacity;

    // Active view state during recording
    bool                    in_view;
    r_mesh3d_view_t         cur_view;
    float                   cur_vp[16];
} vk_m3d;

static const float vk_m3d_identity[16] = {
    1, 0, 0, 0,
    0, 1, 0, 0,
    0, 0, 1, 0,
    0, 0, 0, 1
};

static void VK_M3D_Mat4Mul(float out[16], const float a[16], const float b[16])
{
    float r[16];
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    memcpy(out, r, sizeof(r));
}

static bool VK_M3D_CreateHostBuffer(vk_context_t *ctx, size_t size,
                                    VkBufferUsageFlags usage,
                                    VkBuffer *out_buf, VkDeviceMemory *out_mem,
                                    void **out_mapped, const char *what)
{
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &bci, NULL, out_buf) != VK_SUCCESS)
        return false;
    if (!VK_Alloc_BindBufferTracked(ctx, *out_buf,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    out_mem, out_mapped, what)) {
        vkDestroyBuffer(ctx->device, *out_buf, NULL);
        *out_buf = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static void VK_M3D_DestroyHostBuffer(vk_context_t *ctx, VkBuffer *buf,
                                     VkDeviceMemory *mem, void **mapped,
                                     size_t *bytes)
{
    if (*buf) {
        VK_Alloc_FreeBuffer(ctx, *buf);
        vkDestroyBuffer(ctx->device, *buf, NULL);
        *buf = VK_NULL_HANDLE;
    }
    if (mem) *mem = VK_NULL_HANDLE;
    if (mapped) *mapped = NULL;
    if (bytes) *bytes = 0;
}

static void VK_M3D_DestroyPipelines(vk_context_t *ctx)
{
    if (!ctx || !ctx->device)
        return;
    for (uint32_t i = 0; i < vk_m3d.pipeline_count; i++) {
        if (vk_m3d.pipelines[i].pipeline) {
            vkDestroyPipeline(ctx->device, vk_m3d.pipelines[i].pipeline, NULL);
            vk_m3d.pipelines[i].pipeline = VK_NULL_HANDLE;
        }
    }
    vk_m3d.pipeline_count = 0;
}

bool VK_Mesh3D_Init(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->physical_device)
        return false;

    memset(&vk_m3d, 0, sizeof(vk_m3d));
    vk_m3d.ctx = ctx;

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(ctx->physical_device, &props);
    uint32_t align = (uint32_t)props.limits.minUniformBufferOffsetAlignment;
    if (align < 16u) align = 16u;
    uint32_t sz = (uint32_t)sizeof(vk_m3d_ubo_t);
    vk_m3d.ubo_stride = ((sz + align - 1u) / align) * align;
    if (vk_m3d.ubo_stride < 256u)
        vk_m3d.ubo_stride = 256u;

    VkDescriptorSetLayoutBinding ubo_binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorSetLayoutCreateInfo dsl_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &ubo_binding,
    };
    if (vkCreateDescriptorSetLayout(ctx->device, &dsl_info, NULL,
                                    &vk_m3d.ubo_set_layout) != VK_SUCCESS) {
        VK_Mesh3D_Shutdown(ctx);
        return false;
    }

    VkDescriptorPoolSize pool_size = {
        .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
        .descriptorCount = VK_MAX_FRAMES_IN_FLIGHT,
    };
    VkDescriptorPoolCreateInfo dp_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = VK_MAX_FRAMES_IN_FLIGHT,
        .poolSizeCount = 1,
        .pPoolSizes = &pool_size,
    };
    if (vkCreateDescriptorPool(ctx->device, &dp_info, NULL,
                               &vk_m3d.ubo_pool) != VK_SUCCESS) {
        VK_Mesh3D_Shutdown(ctx);
        return false;
    }

    VkDescriptorSetLayout layouts[VK_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++)
        layouts[i] = vk_m3d.ubo_set_layout;
    VkDescriptorSet sets[VK_MAX_FRAMES_IN_FLIGHT] = { 0 };
    VkDescriptorSetAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_m3d.ubo_pool,
        .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT,
        .pSetLayouts = layouts,
    };
    if (vkAllocateDescriptorSets(ctx->device, &alloc_info, sets) != VK_SUCCESS) {
        VK_Mesh3D_Shutdown(ctx);
        return false;
    }
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++)
        vk_m3d.frames[i].ubo_set = sets[i];

    VkDescriptorSetLayout tex_layout = VK_UI_GetDescriptorSetLayout();
    if (!tex_layout) {
        VK_Mesh3D_Shutdown(ctx);
        return false;
    }

    VkDescriptorSetLayout pipe_layouts[3] = {
        vk_m3d.ubo_set_layout,
        tex_layout,
        tex_layout,
    };
    VkPipelineLayoutCreateInfo pl_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 3,
        .pSetLayouts = pipe_layouts,
    };
    if (vkCreatePipelineLayout(ctx->device, &pl_info, NULL,
                               &vk_m3d.pipeline_layout) != VK_SUCCESS) {
        VK_Mesh3D_Shutdown(ctx);
        return false;
    }

    VkShaderModuleCreateInfo vs_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(vk_mesh3d_vert_spv),
        .pCode = vk_mesh3d_vert_spv,
    };
    VkShaderModuleCreateInfo fs_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(vk_mesh3d_frag_spv),
        .pCode = vk_mesh3d_frag_spv,
    };
    if (vkCreateShaderModule(ctx->device, &vs_ci, NULL, &vk_m3d.vert_shader) != VK_SUCCESS ||
        vkCreateShaderModule(ctx->device, &fs_ci, NULL, &vk_m3d.frag_shader) != VK_SUCCESS) {
        VK_Mesh3D_Shutdown(ctx);
        return false;
    }

    vk_m3d.initialized = true;
    return true;
}

bool VK_Mesh3D_CreateSwapchainResources(vk_context_t *ctx)
{
    if (!vk_m3d.initialized || !ctx || !ctx->device)
        return true;
    VK_M3D_DestroyPipelines(ctx);
    vk_m3d.swapchain_ready = true;
    return true;
}

void VK_Mesh3D_DestroySwapchainResources(vk_context_t *ctx)
{
    VK_M3D_DestroyPipelines(ctx);
    vk_m3d.swapchain_ready = false;
}

void VK_Mesh3D_Shutdown(vk_context_t *ctx)
{
    if (ctx && ctx->device) {
        VK_M3D_DestroyPipelines(ctx);
        for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++) {
            VK_M3D_DestroyHostBuffer(ctx, &vk_m3d.frames[i].vb, &vk_m3d.frames[i].vb_mem,
                                     &vk_m3d.frames[i].vb_mapped, &vk_m3d.frames[i].vb_bytes);
            VK_M3D_DestroyHostBuffer(ctx, &vk_m3d.frames[i].ib, &vk_m3d.frames[i].ib_mem,
                                     &vk_m3d.frames[i].ib_mapped, &vk_m3d.frames[i].ib_bytes);
            VK_M3D_DestroyHostBuffer(ctx, &vk_m3d.frames[i].ubo, &vk_m3d.frames[i].ubo_mem,
                                     &vk_m3d.frames[i].ubo_mapped, &vk_m3d.frames[i].ubo_bytes);
        }
        if (vk_m3d.geoms) {
            for (uint32_t i = 1; i < vk_m3d.geom_capacity; i++) {
                if (vk_m3d.geoms[i].in_use) {
                    VK_M3D_DestroyHostBuffer(ctx, &vk_m3d.geoms[i].vertex_buffer,
                                             &vk_m3d.geoms[i].vertex_memory, NULL, NULL);
                    VK_M3D_DestroyHostBuffer(ctx, &vk_m3d.geoms[i].index_buffer,
                                             &vk_m3d.geoms[i].index_memory, NULL, NULL);
                }
            }
        }
        if (vk_m3d.vert_shader)
            vkDestroyShaderModule(ctx->device, vk_m3d.vert_shader, NULL);
        if (vk_m3d.frag_shader)
            vkDestroyShaderModule(ctx->device, vk_m3d.frag_shader, NULL);
        if (vk_m3d.pipeline_layout)
            vkDestroyPipelineLayout(ctx->device, vk_m3d.pipeline_layout, NULL);
        if (vk_m3d.ubo_pool)
            vkDestroyDescriptorPool(ctx->device, vk_m3d.ubo_pool, NULL);
        if (vk_m3d.ubo_set_layout)
            vkDestroyDescriptorSetLayout(ctx->device, vk_m3d.ubo_set_layout, NULL);
    }

    free(vk_m3d.geoms);
    free(vk_m3d.verts);
    free(vk_m3d.indices);
    free(vk_m3d.ubos);
    free(vk_m3d.cmds);
    memset(&vk_m3d, 0, sizeof(vk_m3d));
}

void VK_Mesh3D_BeginFrame(void)
{
    vk_m3d.vert_count = 0;
    vk_m3d.index_count = 0;
    vk_m3d.ubo_count = 0;
    vk_m3d.cmd_count = 0;
    vk_m3d.in_view = false;
}

static bool VK_M3D_AppendCmd(const vk_m3d_cmd_t *cmd)
{
    if (vk_m3d.cmd_count >= vk_m3d.cmd_capacity) {
        uint32_t next_cap = vk_m3d.cmd_capacity ? vk_m3d.cmd_capacity * 2u : 256u;
        vk_m3d_cmd_t *next = realloc(vk_m3d.cmds, next_cap * sizeof(*next));
        if (!next)
            return false;
        vk_m3d.cmds = next;
        vk_m3d.cmd_capacity = next_cap;
    }
    uint32_t idx = vk_m3d.cmd_count++;
    vk_m3d.cmds[idx] = *cmd;
    VK_UI_EnqueueMesh3DCmd(idx);
    return true;
}

static uint32_t VK_M3D_AppendUbo(const float *model_mat4, uint32_t flags, const float color[4])
{
    if (vk_m3d.ubo_count >= vk_m3d.ubo_capacity) {
        uint32_t next_cap = vk_m3d.ubo_capacity ? vk_m3d.ubo_capacity * 2u : 256u;
        vk_m3d_ubo_t *next = realloc(vk_m3d.ubos, next_cap * sizeof(*next));
        if (!next)
            return UINT32_MAX;
        vk_m3d.ubos = next;
        vk_m3d.ubo_capacity = next_cap;
    }

    const float *model = model_mat4 ? model_mat4 : vk_m3d_identity;
    vk_m3d_ubo_t *u = &vk_m3d.ubos[vk_m3d.ubo_count];
    VK_M3D_Mat4Mul(u->mvp, vk_m3d.cur_vp, model);
    memcpy(u->model, model, sizeof(u->model));
    if (color) {
        u->color[0] = color[0];
        u->color[1] = color[1];
        u->color[2] = color[2];
        u->color[3] = color[3];
    } else {
        u->color[0] = u->color[1] = u->color[2] = u->color[3] = 1.0f;
    }
    u->light_dir_flags[0] = vk_m3d.cur_view.light_dir[0];
    u->light_dir_flags[1] = vk_m3d.cur_view.light_dir[1];
    u->light_dir_flags[2] = vk_m3d.cur_view.light_dir[2];
    u->light_dir_flags[3] = (float)(flags & (R_M3D_LIGHTMAP | R_M3D_LIT | R_M3D_ALPHA_TEST |
                                             R_M3D_DOUBLE_LIGHT | R_M3D_SECOND_ALPHA));
    u->ambient[0] = vk_m3d.cur_view.ambient_rgb[0];
    u->ambient[1] = vk_m3d.cur_view.ambient_rgb[1];
    u->ambient[2] = vk_m3d.cur_view.ambient_rgb[2];
    u->ambient[3] = 1.0f;
    u->diffuse[0] = vk_m3d.cur_view.diffuse_rgb[0];
    u->diffuse[1] = vk_m3d.cur_view.diffuse_rgb[1];
    u->diffuse[2] = vk_m3d.cur_view.diffuse_rgb[2];
    u->diffuse[3] = 1.0f;
    return vk_m3d.ubo_count++;
}

void VK_Mesh3D_BeginView(const r_mesh3d_view_t *view)
{
    if (!vk_m3d.initialized || !view || view->width <= 0 || view->height <= 0)
        return;

    vk_m3d.cur_view = *view;
    if (VectorLength(vk_m3d.cur_view.light_dir) < 1e-4f) {
        vk_m3d.cur_view.light_dir[0] = 0.4f;
        vk_m3d.cur_view.light_dir[1] = 0.6f;
        vk_m3d.cur_view.light_dir[2] = 0.7f;
    }

    // Standard OpenGL clip -> Vulkan clip matrix: flip Y, map Z [-1,1] -> [0,1]
    static const float vk_clip[16] = {
        1.0f,  0.0f, 0.0f, 0.0f,
        0.0f, -1.0f, 0.0f, 0.0f,
        0.0f,  0.0f, 0.5f, 0.0f,
        0.0f,  0.0f, 0.5f, 1.0f,
    };
    float proj_vk[16];
    VK_M3D_Mat4Mul(proj_vk, vk_clip, vk_m3d.cur_view.proj_matrix);
    VK_M3D_Mat4Mul(vk_m3d.cur_vp, proj_vk, vk_m3d.cur_view.view_matrix);
    vk_m3d.in_view = true;

    vk_m3d_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = VK_M3D_CMD_BEGIN_VIEW;
    cmd.view = vk_m3d.cur_view;
    VK_M3D_AppendCmd(&cmd);
}

r_mesh3d_geom_t VK_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                  const uint32_t *indices, uint32_t num_indices)
{
    r_mesh3d_geom_t out = { 0 };
    if (!vk_m3d.initialized || !vk_m3d.ctx || !verts || !indices || !num_verts || !num_indices)
        return out;

    uint32_t handle = 0;
    for (uint32_t i = 1; i < vk_m3d.geom_capacity; i++) {
        if (!vk_m3d.geoms[i].in_use) {
            handle = i;
            break;
        }
    }
    if (!handle) {
        uint32_t new_cap = vk_m3d.geom_capacity ? vk_m3d.geom_capacity * 2u : 64u;
        vk_m3d_geom_slot_t *next = realloc(vk_m3d.geoms, new_cap * sizeof(*next));
        if (!next)
            return out;
        memset(next + vk_m3d.geom_capacity, 0,
               (new_cap - vk_m3d.geom_capacity) * sizeof(*next));
        vk_m3d.geoms = next;
        handle = vk_m3d.geom_capacity ? vk_m3d.geom_capacity : 1u;
        vk_m3d.geom_capacity = new_cap;
    }

    vk_m3d_geom_slot_t *slot = &vk_m3d.geoms[handle];
    void *vb_map = NULL, *ib_map = NULL;
    const size_t vbytes = (size_t)num_verts * sizeof(*verts);
    const size_t ibytes = (size_t)num_indices * sizeof(*indices);

    if (!VK_M3D_CreateHostBuffer(vk_m3d.ctx, vbytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                 &slot->vertex_buffer, &slot->vertex_memory, &vb_map,
                                 "mesh3d compiled vb") ||
        !VK_M3D_CreateHostBuffer(vk_m3d.ctx, ibytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                 &slot->index_buffer, &slot->index_memory, &ib_map,
                                 "mesh3d compiled ib")) {
        VK_M3D_DestroyHostBuffer(vk_m3d.ctx, &slot->vertex_buffer, &slot->vertex_memory, NULL, NULL);
        VK_M3D_DestroyHostBuffer(vk_m3d.ctx, &slot->index_buffer, &slot->index_memory, NULL, NULL);
        return out;
    }

    memcpy(vb_map, verts, vbytes);
    memcpy(ib_map, indices, ibytes);
    slot->num_verts = num_verts;
    slot->num_indices = num_indices;
    slot->in_use = true;
    out.handle = handle;
    return out;
}

void VK_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                            qhandle_t texture, qhandle_t lightmap,
                            uint32_t flags, const float color[4])
{
    if (!vk_m3d.initialized || !vk_m3d.in_view ||
        !geom.handle || geom.handle >= vk_m3d.geom_capacity)
        return;
    const vk_m3d_geom_slot_t *slot = &vk_m3d.geoms[geom.handle];
    if (!slot->in_use || !slot->num_indices)
        return;

    uint32_t ubo_idx = VK_M3D_AppendUbo(model_mat4, flags, color);
    if (ubo_idx == UINT32_MAX)
        return;

    vk_m3d_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = VK_M3D_CMD_DRAW_COMPILED;
    cmd.geom_handle = geom.handle;
    cmd.index_count = slot->num_indices;
    cmd.ubo_index = ubo_idx;
    cmd.flags = flags;
    cmd.texture = texture;
    cmd.lightmap = lightmap;
    VK_M3D_AppendCmd(&cmd);
}

void VK_Mesh3D_Release(r_mesh3d_geom_t geom)
{
    if (!vk_m3d.initialized || !vk_m3d.ctx || !geom.handle || geom.handle >= vk_m3d.geom_capacity)
        return;
    vk_m3d_geom_slot_t *slot = &vk_m3d.geoms[geom.handle];
    if (!slot->in_use)
        return;
    if (vk_m3d.ctx->device)
        vkDeviceWaitIdle(vk_m3d.ctx->device);
    VK_M3D_DestroyHostBuffer(vk_m3d.ctx, &slot->vertex_buffer, &slot->vertex_memory, NULL, NULL);
    VK_M3D_DestroyHostBuffer(vk_m3d.ctx, &slot->index_buffer, &slot->index_memory, NULL, NULL);
    memset(slot, 0, sizeof(*slot));
}

void VK_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                             const uint32_t *indices, uint32_t num_indices,
                             const float *model_mat4, qhandle_t texture,
                             qhandle_t lightmap, uint32_t flags,
                             const float color[4])
{
    if (!vk_m3d.initialized || !vk_m3d.in_view ||
        !verts || !indices || !num_verts || !num_indices)
        return;

    if (vk_m3d.vert_count + num_verts > vk_m3d.vert_capacity) {
        uint32_t next_cap = max(vk_m3d.vert_capacity ? vk_m3d.vert_capacity * 2u : 4096u,
                                vk_m3d.vert_count + num_verts);
        r_mesh3d_vertex_t *next = realloc(vk_m3d.verts, next_cap * sizeof(*next));
        if (!next)
            return;
        vk_m3d.verts = next;
        vk_m3d.vert_capacity = next_cap;
    }
    if (vk_m3d.index_count + num_indices > vk_m3d.index_capacity) {
        uint32_t next_cap = max(vk_m3d.index_capacity ? vk_m3d.index_capacity * 2u : 8192u,
                                vk_m3d.index_count + num_indices);
        uint32_t *next = realloc(vk_m3d.indices, next_cap * sizeof(*next));
        if (!next)
            return;
        vk_m3d.indices = next;
        vk_m3d.index_capacity = next_cap;
    }

    uint32_t ubo_idx = VK_M3D_AppendUbo(model_mat4, flags, color);
    if (ubo_idx == UINT32_MAX)
        return;

    uint32_t base_v = vk_m3d.vert_count;
    uint32_t base_i = vk_m3d.index_count;
    memcpy(vk_m3d.verts + base_v, verts, (size_t)num_verts * sizeof(*verts));
    for (uint32_t i = 0; i < num_indices; i++)
        vk_m3d.indices[base_i + i] = base_v + (indices[i] < num_verts ? indices[i] : 0u);
    vk_m3d.vert_count += num_verts;
    vk_m3d.index_count += num_indices;

    vk_m3d_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = VK_M3D_CMD_DRAW_IMMEDIATE;
    cmd.first_vertex = base_v;
    cmd.first_index = base_i;
    cmd.index_count = num_indices;
    cmd.ubo_index = ubo_idx;
    cmd.flags = flags;
    cmd.texture = texture;
    cmd.lightmap = lightmap;
    VK_M3D_AppendCmd(&cmd);
}

void VK_Mesh3D_EndView(void)
{
    if (!vk_m3d.initialized || !vk_m3d.in_view)
        return;
    vk_m3d.in_view = false;

    vk_m3d_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = VK_M3D_CMD_END_VIEW;
    VK_M3D_AppendCmd(&cmd);
}

void VK_Mesh3D_RecordUploads(VkCommandBuffer cmd)
{
    (void)cmd;
    if (!vk_m3d.initialized || !vk_m3d.ctx || !vk_m3d.cmd_count)
        return;

    vk_context_t *ctx = vk_m3d.ctx;
    uint32_t slot = ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    vk_m3d_frame_t *f = &vk_m3d.frames[slot];

    if (vk_m3d.vert_count) {
        size_t need = (size_t)vk_m3d.vert_count * sizeof(r_mesh3d_vertex_t);
        if (need > f->vb_bytes) {
            size_t cap = max(need, (size_t)131072u);
            VK_M3D_DestroyHostBuffer(ctx, &f->vb, &f->vb_mem, &f->vb_mapped, &f->vb_bytes);
            if (!VK_M3D_CreateHostBuffer(ctx, cap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                         &f->vb, &f->vb_mem, &f->vb_mapped, "mesh3d frame vb"))
                return;
            f->vb_bytes = cap;
        }
        memcpy(f->vb_mapped, vk_m3d.verts, need);
    }

    if (vk_m3d.index_count) {
        size_t need = (size_t)vk_m3d.index_count * sizeof(uint32_t);
        if (need > f->ib_bytes) {
            size_t cap = max(need, (size_t)65536u);
            VK_M3D_DestroyHostBuffer(ctx, &f->ib, &f->ib_mem, &f->ib_mapped, &f->ib_bytes);
            if (!VK_M3D_CreateHostBuffer(ctx, cap, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                         &f->ib, &f->ib_mem, &f->ib_mapped, "mesh3d frame ib"))
                return;
            f->ib_bytes = cap;
        }
        memcpy(f->ib_mapped, vk_m3d.indices, need);
    }

    if (vk_m3d.ubo_count) {
        size_t need = (size_t)vk_m3d.ubo_count * (size_t)vk_m3d.ubo_stride;
        if (need > f->ubo_bytes) {
            size_t cap = max(need, (size_t)vk_m3d.ubo_stride * 256u);
            VK_M3D_DestroyHostBuffer(ctx, &f->ubo, &f->ubo_mem, &f->ubo_mapped, &f->ubo_bytes);
            if (!VK_M3D_CreateHostBuffer(ctx, cap, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                         &f->ubo, &f->ubo_mem, &f->ubo_mapped, "mesh3d frame ubo"))
                return;
            f->ubo_bytes = cap;

            VkDescriptorBufferInfo bi = {
                .buffer = f->ubo,
                .offset = 0,
                .range = sizeof(vk_m3d_ubo_t),
            };
            VkWriteDescriptorSet w = {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = f->ubo_set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                .pBufferInfo = &bi,
            };
            vkUpdateDescriptorSets(ctx->device, 1, &w, 0, NULL);
        }
        byte *dst = (byte *)f->ubo_mapped;
        for (uint32_t i = 0; i < vk_m3d.ubo_count; i++)
            memcpy(dst + (size_t)i * vk_m3d.ubo_stride, &vk_m3d.ubos[i], sizeof(vk_m3d_ubo_t));
    }
}

static VkPipeline VK_M3D_GetPipeline(uint32_t flags, bool multisampled_scene)
{
    vk_context_t *ctx = vk_m3d.ctx;
    if (!ctx || !ctx->device || !vk_m3d.swapchain_ready)
        return VK_NULL_HANDLE;

    uint32_t blend = 0;
    if (flags & R_M3D_BLEND_ALPHA) blend = 1;
    else if (flags & R_M3D_BLEND_ADD) blend = 2;
    else if (flags & R_M3D_BLEND_FILTER) blend = 3;

    uint32_t cull = 0;
    if (flags & R_M3D_CULL_BACK) cull = 1;
    else if (flags & R_M3D_CULL_FRONT) cull = 2;

    uint32_t dt = (flags & R_M3D_DEPTH_TEST) ? 1u : 0u;
    uint32_t dw = (flags & R_M3D_DEPTH_WRITE) ? 1u : 0u;
    uint32_t lines = (flags & R_M3D_LINES) ? 1u : 0u;
    uint32_t ms = multisampled_scene ? 1u : 0u;

    uint32_t key = blend | (cull << 2) | (dt << 4) | (dw << 5) | (lines << 6) | (ms << 7);

    for (uint32_t i = 0; i < vk_m3d.pipeline_count; i++) {
        if (vk_m3d.pipelines[i].key == key)
            return vk_m3d.pipelines[i].pipeline;
    }
    if (vk_m3d.pipeline_count >= VK_M3D_MAX_PIPELINES)
        return VK_NULL_HANDLE;

    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vk_m3d.vert_shader,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = vk_m3d.frag_shader,
            .pName = "main",
        },
    };

    VkVertexInputBindingDescription binding = {
        .binding = 0,
        .stride = sizeof(r_mesh3d_vertex_t),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attrs[5] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(r_mesh3d_vertex_t, pos) },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(r_mesh3d_vertex_t, normal) },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(r_mesh3d_vertex_t, uv) },
        { .location = 3, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(r_mesh3d_vertex_t, lm_uv) },
        { .location = 4, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM,   .offset = offsetof(r_mesh3d_vertex_t, rgba) },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = q_countof(attrs),
        .pVertexAttributeDescriptions = attrs,
    };

    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = lines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };

    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };

    // Clip-space Y flip converts OpenGL CCW front faces to Vulkan CW front faces
    VkCullModeFlags cull_mode = VK_CULL_MODE_NONE;
    if (cull == 1) cull_mode = VK_CULL_MODE_BACK_BIT;
    else if (cull == 2) cull_mode = VK_CULL_MODE_FRONT_BIT;

    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = cull_mode,
        .frontFace = VK_FRONT_FACE_CLOCKWISE,
        .lineWidth = 1.0f,
    };

    VkPipelineMultisampleStateCreateInfo ms_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = ms ? ctx->scene_samples : VK_SAMPLE_COUNT_1_BIT,
    };

    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = dt ? VK_TRUE : VK_FALSE,
        .depthWriteEnable = dw ? VK_TRUE : VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };

    VkPipelineColorBlendAttachmentState cba = {
        .blendEnable = blend ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ZERO,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    if (blend == 1) {
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    } else if (blend == 2) {
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    } else if (blend == 3) {
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    }

    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &cba,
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

    VkGraphicsPipelineCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms_state,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dyn,
        .layout = vk_m3d.pipeline_layout,
        .renderPass = (ms || ctx->scene_bloom_mrt_active) ? ctx->scene_render_pass
                                                          : ctx->presentation_render_pass,
        .subpass = 0,
    };

    VkPipeline pipe = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1, &pci, NULL, &pipe) != VK_SUCCESS)
        return VK_NULL_HANDLE;

    vk_m3d.pipelines[vk_m3d.pipeline_count].key = key;
    vk_m3d.pipelines[vk_m3d.pipeline_count].pipeline = pipe;
    vk_m3d.pipeline_count++;
    return pipe;
}

void VK_Mesh3D_RecordCmd(VkCommandBuffer cmd, const VkExtent2D *extent,
                         bool multisampled_scene, uint32_t cmd_index)
{
    if (!vk_m3d.initialized || !vk_m3d.ctx || !extent || cmd_index >= vk_m3d.cmd_count)
        return;

    const vk_m3d_cmd_t *c = &vk_m3d.cmds[cmd_index];
    vk_context_t *ctx = vk_m3d.ctx;
    uint32_t slot = ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    vk_m3d_frame_t *f = &vk_m3d.frames[slot];

    if (c->kind == VK_M3D_CMD_BEGIN_VIEW) {
        const int cx = R_CropActive() ? max(0, r_config.crop_x) : 0;
        const int cy = R_CropActive() ? max(0, r_config.crop_y) : 0;
        const int max_r = R_CropActive()
            ? min((int)extent->width, cx + max(r_config.width, 0))
            : (int)extent->width;
        const int max_b = R_CropActive()
            ? min((int)extent->height, cy + max(r_config.height, 0))
            : (int)extent->height;
        VkViewport vp = {
            .x = (float)(cx + c->view.x),
            .y = (float)(cy + c->view.y),
            .width = (float)c->view.width,
            .height = (float)c->view.height,
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        vkCmdSetViewport(cmd, 0, 1, &vp);

        int sx = cx + (c->view.enable_scissor ? c->view.scissor_px.left : c->view.x);
        int sy = cy + (c->view.enable_scissor ? c->view.scissor_px.top : c->view.y);
        int sr = cx + (c->view.enable_scissor ? c->view.scissor_px.right : (c->view.x + c->view.width));
        int sb = cy + (c->view.enable_scissor ? c->view.scissor_px.bottom : (c->view.y + c->view.height));
        sx = max(cx, min(sx, max_r));
        sy = max(cy, min(sy, max_b));
        sr = max(sx, min(sr, max_r));
        sb = max(sy, min(sb, max_b));

        VkRect2D sc = {
            .offset = { sx, sy },
            .extent = { (uint32_t)(sr - sx), (uint32_t)(sb - sy) },
        };
        vkCmdSetScissor(cmd, 0, 1, &sc);

        if ((c->view.clear_color || c->view.clear_depth) &&
            sc.extent.width > 0 && sc.extent.height > 0) {
            VkClearAttachment atts[2];
            uint32_t att_count = 0;
            if (c->view.clear_color) {
                atts[att_count].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                atts[att_count].colorAttachment = 0;
                atts[att_count].clearValue.color.float32[0] = c->view.clear_rgba[0];
                atts[att_count].clearValue.color.float32[1] = c->view.clear_rgba[1];
                atts[att_count].clearValue.color.float32[2] = c->view.clear_rgba[2];
                atts[att_count].clearValue.color.float32[3] = c->view.clear_rgba[3];
                att_count++;
            }
            if (c->view.clear_depth) {
                atts[att_count].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                atts[att_count].colorAttachment = 0;
                atts[att_count].clearValue.depthStencil.depth = 1.0f;
                atts[att_count].clearValue.depthStencil.stencil = 0;
                att_count++;
            }
            VkClearRect cr = {
                .rect = sc,
                .baseArrayLayer = 0,
                .layerCount = 1,
            };
            vkCmdClearAttachments(cmd, att_count, atts, 1, &cr);
        }
        return;
    }

    if (c->kind == VK_M3D_CMD_END_VIEW)
        return;

    if (!f->ubo || !f->ubo_set || c->ubo_index >= vk_m3d.ubo_count)
        return;

    VkPipeline pipe = VK_M3D_GetPipeline(c->flags, multisampled_scene);
    if (!pipe)
        return;

    VkDescriptorSet tex0 = VK_UI_GetDescriptorSetForImage(c->texture);
    VkDescriptorSet tex1 = VK_UI_GetDescriptorSetForImage(c->lightmap);
    if (!tex0 || !tex1)
        return;

    VkDescriptorSet sets[3] = { f->ubo_set, tex0, tex1 };
    uint32_t dyn_ofs = c->ubo_index * vk_m3d.ubo_stride;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_m3d.pipeline_layout, 0, 3, sets, 1, &dyn_ofs);

    VkDeviceSize offset = 0;
    if (c->kind == VK_M3D_CMD_DRAW_COMPILED) {
        if (!c->geom_handle || c->geom_handle >= vk_m3d.geom_capacity)
            return;
        const vk_m3d_geom_slot_t *g = &vk_m3d.geoms[c->geom_handle];
        if (!g->in_use || !g->vertex_buffer || !g->index_buffer)
            return;
        vkCmdBindVertexBuffers(cmd, 0, 1, &g->vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, g->index_buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, g->num_indices, 1, 0, 0, 0);
    } else if (c->kind == VK_M3D_CMD_DRAW_IMMEDIATE) {
        if (!f->vb || !f->ib)
            return;
        vkCmdBindVertexBuffers(cmd, 0, 1, &f->vb, &offset);
        vkCmdBindIndexBuffer(cmd, f->ib, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, c->index_count, 1, c->first_index, 0, 0);
    }
}
