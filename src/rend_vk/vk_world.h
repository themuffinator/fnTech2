/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "vk_local.h"

bool VK_World_Init(vk_context_t *ctx);
void VK_World_Shutdown(vk_context_t *ctx);

bool VK_World_CreateSwapchainResources(vk_context_t *ctx);
void VK_World_DestroySwapchainResources(vk_context_t *ctx);

void VK_World_BeginRegistration(const char *map);
void VK_World_EndRegistration(void);
void VK_World_SetSky(const char *name, float rotate, bool autorotate, const vec3_t axis);

void VK_World_RenderFrame(const refdef_t *fd);
bool VK_World_CanPrepAsync(void);
void VK_World_EnsureMdiDescriptors(void);
void VK_World_RecordLightmapCompute(VkCommandBuffer cmd);
void VK_World_RecordCullCompute(VkCommandBuffer cmd);
void VK_World_EnsureShadowSpecPipelines(int filter_spec);
void VK_World_Record(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_World_RecordOpaque(VkCommandBuffer cmd, const VkExtent2D *extent,
                           VkDescriptorSet scene_descriptor_set);
void VK_World_RecordDecals(VkCommandBuffer cmd, const VkExtent2D *extent);
bool VK_World_HasPlanarReflection(VkExtent2D *out_extent);
bool VK_World_GetReflectViewProj(float out_vp[16]);
bool VK_World_GetReflectViewOrigin(vec3_t out_org);
bool VK_World_GetReflectFlipCull(void);
bool VK_World_GetReflectCamera(vec3_t out_org, vec3_t out_angles,
                               float *out_fov_x, float *out_fov_y);
bool VK_World_GetCurrentView(const refdef_t **out_fd,
                             float out_vp[16],
                             float *out_zfar);
void VK_World_RecordReflectionOpaque(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_World_RecordBloomEmission(VkCommandBuffer cmd, const VkExtent2D *extent);
bool VK_World_HasBloomEmission(void);
bool VK_World_HasTransparentBatches(void);
void VK_World_RecordAlpha(VkCommandBuffer cmd, const VkExtent2D *extent,
                          VkDescriptorSet scene_descriptor_set);
void VK_World_RecordAlphaEx(VkCommandBuffer cmd, const VkExtent2D *extent,
                            VkDescriptorSet scene_descriptor_set,
                            bool skip_liquids);
bool VK_World_UsesRefraction(void);
bool VK_World_HasDeferredCausticVolumes(void);
void VK_World_RecordDeferredCaustics(VkCommandBuffer cmd, const VkExtent2D *extent,
                                     VkDescriptorSet scene_descriptor_set);
bool VK_World_HasLavaHeatHaze(void);
void VK_World_RecordLavaHeatHaze(VkCommandBuffer cmd, const VkExtent2D *extent,
                                 VkDescriptorSet scene_descriptor_set);
bool VK_World_HasVolComposite(void);
void VK_World_RecordVolComposite(VkCommandBuffer cmd, const VkExtent2D *extent,
                                 VkDescriptorSet scene_descriptor_set);

void VK_World_LightPoint(const vec3_t origin, vec3_t light);
void VK_World_LightPointStatic(const vec3_t origin, vec3_t light);
void VK_World_LightPointEx(const vec3_t origin, vec3_t light,
                           bool include_dynamic_lights,
                           bool *out_has_static_light);
bool VK_World_GroundPoint(const vec3_t origin, lightpoint_t *out_point);
float VK_World_LightmapModulate(void);
float VK_World_LightmapAdd(void);
float VK_World_EntityModulate(void);
float VK_World_Intensity(void);
float VK_World_GlowmapIntensity(void);
bool VK_World_Fullbright(void);
bool VK_World_SurfaceUsesIntensity(const bsp_t *bsp, const mface_t *face);
VkDescriptorSet VK_World_GetLightmapDescriptorSet(void);
bool VK_World_GetFaceLightmapUV(const mface_t *face, const vec3_t point,
                                vec2_t out_uv);
// Returns the base-material descriptor and normalized texture coordinate
// scale for a BSP face.  Shadow rendering uses this only for alpha-tested
// caster faces, so ordinary shadow pages remain descriptor-free.
bool VK_World_GetFaceShadowMaterial(const mface_t *face,
                                    VkDescriptorSet *out_descriptor_set,
                                    vec2_t out_inv_size);
bool VK_World_FaceIsAlphaCutout(const mface_t *face);
VkBuffer VK_World_GetStaticVertexBuffer(uint32_t *out_stride);
bool VK_World_GetFaceShadowGeometry(int face_index,
                                    uint32_t *out_first_vertex,
                                    uint32_t *out_num_verts);
const bsp_t *VK_World_GetBsp(void);
VkImageView VK_World_GetLightmapImageView(void);
bool VK_World_IsLightmapHdr(void);
bool VK_World_GetRtSkyInfo(const refdef_t *fd, qhandle_t out_faces[6], float out_axis[3][4]);
bool VK_World_GetRtFaceInfo(int face_index,
                            qhandle_t *out_tex_handle,
                            vec2_t out_inv_size,
                            uint32_t *out_vertex_flags,
                            uint8_t *out_liquid_kind);

/* REND-23: 3D Portal Sky hooks (portal geometry access + baked cubemap mode) */
bool VK_World_GetSkyPortalBuffers(VkBuffer *out_vb,
                                  uint32_t *out_vb_stride,
                                  VkBuffer *out_ib,
                                  uint32_t *out_first_index,
                                  uint32_t *out_index_count,
                                  float out_view_proj[16]);
bool VK_World_ApplyBakedSky3DFaces(const byte *const q2_faces[6], int side);
void VK_World_RestoreStockSky(void);
