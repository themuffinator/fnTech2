/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "vk_local.h"

bool VK_Entity_Init(vk_context_t *ctx);
void VK_Entity_Shutdown(vk_context_t *ctx);

bool VK_Entity_CreateSwapchainResources(vk_context_t *ctx);
void VK_Entity_DestroySwapchainResources(vk_context_t *ctx);

void VK_Entity_BeginRegistration(void);
void VK_Entity_EndRegistration(void);
void VK_Entity_OnImageEvicted(qhandle_t handle);
void VK_Entity_PrefetchModels(const char *const *names, int count);
qhandle_t VK_Entity_RegisterModel(const char *name);
bool VK_Entity_ModelBounds(qhandle_t handle, const entity_t *ent,
                           vec3_t local_mins, vec3_t local_maxs);
const char *VK_Entity_ModelName(qhandle_t handle);

typedef bool (*vk_entity_shadow_emit_triangle_fn)(const vec3_t a,
                                                  const vec3_t b,
                                                  const vec3_t c,
                                                  const mface_t *face,
                                                  const vec3_t texture_points[3],
                                                  void *userdata);

bool VK_Entity_EmitShadowCaster(const entity_t *ent, const refdef_t *fd,
                                const bsp_t *world_bsp,
                                vk_entity_shadow_emit_triangle_fn emit,
                                void *userdata);

typedef struct {
    vec3_t      pos[3];
    vec3_t      normal[3];
    vec2_t      uv[3];
    vec2_t      lm_uv[3];
    qhandle_t   skin;
    surfflags_t surf_flags;
    uint32_t    entity_flags;
    uint32_t    color_u32;
    uint8_t     liquid_kind;
    bool        has_lightmap;
    bool        is_alphatest;
    bool        is_fullbright;
    bool        is_twosided;
    bool        is_viewer_body;
    bool        is_no_shadow;
} vk_entity_rt_tri_t;

typedef bool (*vk_entity_rt_emit_tri_fn)(const vk_entity_rt_tri_t *tri, void *userdata);

bool VK_Entity_EmitRtGeometry(const refdef_t *fd, const bsp_t *world_bsp,
                              vk_entity_rt_emit_tri_fn emit, void *userdata);

#define VK_SHADOW_MAX_ENTITY_MESHES 32

typedef enum {
    VK_SHADOW_GPU_CASTER_NONE = 0,
    VK_SHADOW_GPU_CASTER_BMODEL,
    VK_SHADOW_GPU_CASTER_MD2,
    VK_SHADOW_GPU_CASTER_MD5,
} vk_shadow_gpu_caster_kind_t;

typedef struct {
    float pos_scale[4];
    float axis[3][4];
} vk_shadow_gpu_joint_t;

typedef struct {
    VkBuffer vertex_buffer;
    VkBuffer index_buffer;
    VkDeviceSize new_frame_offset;
    VkDeviceSize old_frame_offset;
    uint32_t index_count;
} vk_shadow_gpu_mesh_t;

typedef struct {
    vk_shadow_gpu_caster_kind_t kind;
    vec3_t origin;
    vec3_t scaled_axis[3];
    bool reflected;
    float frontlerp;
    int bmodel_index;
    uint32_t mesh_count;
    vk_shadow_gpu_mesh_t meshes[VK_SHADOW_MAX_ENTITY_MESHES];
} vk_shadow_gpu_caster_desc_t;

bool VK_Entity_GetGpuBmodelShadowBuffer(const bsp_t *bsp,
                                        VkBuffer *out_buffer,
                                        uint32_t *out_stride);
bool VK_Entity_GetGpuBmodelShadowFace(const bsp_t *bsp, int face_index,
                                      uint32_t *out_first_vertex,
                                      uint32_t *out_vertex_count);
bool VK_Entity_GetGpuMd5WeightBuffer(VkBuffer *out_buffer, size_t *out_bytes);
bool VK_Entity_ResolveGpuShadowCaster(const entity_t *ent, const refdef_t *fd,
                                      const bsp_t *world_bsp,
                                      vk_shadow_gpu_caster_desc_t *out_desc,
                                      vk_shadow_gpu_joint_t *out_joints,
                                      uint32_t max_joints,
                                      uint32_t *out_joint_count);

void VK_Entity_RenderFrame(const refdef_t *fd);
void VK_Entity_EnsureShadowSpecPipelines(int filter_spec);
bool VK_Entity_IsNoWorldSubview(void);
void VK_Entity_RecordUploads(VkCommandBuffer cmd);
void VK_Entity_ResetFlareQueries(VkCommandBuffer cmd);
void VK_Entity_Record(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_Entity_RecordReflection(VkCommandBuffer cmd, const VkExtent2D *extent,
                                const float reflect_vp[16]);
void VK_Entity_RecordOpaqueOnly(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_Entity_RecordAlphaBack(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_Entity_RecordBeforeLiquid(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_Entity_RecordPostLiquid(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_Entity_RecordAlphaFront(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_Entity_RecordAfterLiquid(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_Entity_RecordBloomEmission(VkCommandBuffer cmd, const VkExtent2D *extent,
                                   bool before_liquid, bool sampled_depth_rim);
bool VK_Entity_HasBloomEmission(void);
bool VK_Entity_HasBloomRimDepthSampling(bool before_liquid);
bool VK_Entity_HasDepthHackBloomEmission(void);
void VK_Entity_RecordDepthHackBloomEmission(VkCommandBuffer cmd,
                                            const VkExtent2D *extent);
