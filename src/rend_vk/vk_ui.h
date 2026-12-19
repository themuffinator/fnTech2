/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "vk_local.h"

bool VK_UI_Init(vk_context_t *ctx);
void VK_UI_Shutdown(vk_context_t *ctx);
bool VK_UI_CreateSwapchainResources(vk_context_t *ctx);
void VK_UI_DestroySwapchainResources(vk_context_t *ctx);
void VK_UI_BeginFrame(void);
void VK_UI_EndFrame(void);
void VK_UI_BeginUploadBatch(void);
bool VK_UI_DrainUploadBatch(void);
void VK_UI_FlushUploadBatch(void);
void VK_UI_BeginRegistration(void);
void VK_UI_TouchImage(qhandle_t handle);
void VK_UI_EndRegistration(void);
uint32_t VK_UI_GetActiveImageCount(void);
void VK_UI_PrefetchMapImages(const char *const *paths,
                             const imageflags_t *flags_arr,
                             uint32_t count, imagetype_t type);
void VK_UI_PrefetchImages(const char *const *paths,
                          const imagetype_t *types,
                          const imageflags_t *flags_arr,
                          int count);
void VK_UI_RecordUploads(VkCommandBuffer cmd);
uint32_t VK_UI_GetDrawCount(void);
void VK_UI_Record(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_UI_RecordRange(VkCommandBuffer cmd, const VkExtent2D *extent,
                       uint32_t first_draw, uint32_t end_draw);
void VK_UI_RecordScene(VkCommandBuffer cmd, const VkExtent2D *extent);
void VK_UI_RecordSceneRange(VkCommandBuffer cmd, const VkExtent2D *extent,
                            uint32_t first_draw, uint32_t end_draw);

float VK_UI_ClampScale(cvar_t *var);
float VK_UI_GetDisplayGamma(void);
void VK_UI_SetScale(float scale);
void VK_UI_SetClipRect(const clipRect_t *clip);

qhandle_t VK_UI_RegisterImage(const char *name, imagetype_t type, imageflags_t flags);
qhandle_t VK_UI_RegisterRawImage(const char *name, int width, int height, byte *pic,
                                 imagetype_t type, imageflags_t flags);
qhandle_t VK_UI_RegisterRawImageRGBA16F(const char *name, int width, int height,
                                        const uint16_t *pic_rgba16f,
                                        imagetype_t type, imageflags_t flags);
qhandle_t VK_UI_RegisterLightmapAtlas(const char *name, int width, int height,
                                      const void *pixels, bool is_rgba16f,
                                      bool request_storage, bool nearest_filter);
void VK_UI_SetImageFilterOverride(qhandle_t pic, bool nearest);
bool VK_UI_ImageHasStorageUsage(qhandle_t pic);
VkFormat VK_UI_GetImageFormat(qhandle_t pic);
void VK_UI_AttachRawGlowmap(qhandle_t base_handle, int width, int height, const byte *glow_rgba);
void VK_UI_AttachGlowmapPath(qhandle_t base_handle, const char *glow_path);
void VK_UI_AttachLightmapCompanion(qhandle_t base_handle, int width, int height, const byte *rgba);
void VK_UI_EnsureImagePbr(qhandle_t handle, const byte *opt_diffuse_rgba,
                          int opt_w, int opt_h,
                          surfflags_t surf_flags, int step_id);
void VK_UI_ApplyAuthoredPbr(qhandle_t handle, float roughness, float metallic,
                            const char *normal_path, const char *mr_path);
void VK_UI_ApplyAuthoredPbrEx(qhandle_t handle, float roughness, float metallic,
                              float normal_scale,
                              const char *normal_path,
                              const byte *normal_bytes, size_t normal_size, const char *normal_ext,
                              const char *mr_path,
                              const byte *mr_bytes, size_t mr_size, const char *mr_ext);
void VK_UI_EnsureAllActiveMaterialsPbr(void);
void VK_UI_ReleaseAllPbrMaterials(void);
void VK_UI_UnregisterImage(qhandle_t handle);
// Matches GL_R_GetPicSize: writes logical/upload dimensions to *w/*h (0 on
// invalid handle) and returns whether the image has transparency, NOT success.
bool VK_UI_GetPicSize(int *w, int *h, qhandle_t pic);
bool VK_UI_GetUploadSize(int *w, int *h, qhandle_t pic);
bool VK_UI_IsImageTransparent(qhandle_t pic);
imageflags_t VK_UI_GetImageFlags(qhandle_t pic);
VkDescriptorSetLayout VK_UI_GetDescriptorSetLayout(void);
VkDescriptorSet VK_UI_GetDescriptorSetForImage(qhandle_t pic);
bool VK_UI_GetMaterialImageInfos(qhandle_t pic,
                                 VkDescriptorImageInfo *out_diffuse,
                                 VkDescriptorImageInfo *out_glow);
uint32_t VK_UI_GetSamplerGeneration(void);
bool VK_UI_HasGlowmap(qhandle_t pic);
VkDescriptorSet VK_UI_CreateExternalImageDescriptor(VkImageView view,
                                                     VkImageLayout layout);
VkDescriptorSet VK_UI_CreateExternalImagePairDescriptor(
    VkImageView first_view, VkImageLayout first_layout,
    VkImageView second_view, VkImageLayout second_layout);
VkDescriptorSet VK_UI_CreateExternalImageTripleDescriptor(
    VkImageView first_view, VkImageLayout first_layout,
    VkImageView second_view, VkImageLayout second_layout,
    VkImageView third_view, VkImageLayout third_layout);
VkDescriptorSet VK_UI_CreateExternalImageTripleDescriptorEx(
    VkImageView first_view, VkImageLayout first_layout,
    VkImageView second_view, VkImageLayout second_layout,
    VkImageView third_view, VkImageLayout third_layout,
    bool first_nearest);
void VK_UI_UpdateExternalImageBinding(VkDescriptorSet set, uint32_t binding,
                                      VkImageView view, VkImageLayout layout,
                                      bool nearest);
void VK_UI_DestroyExternalImageDescriptor(VkDescriptorSet *set);
VkImageView VK_UI_GetImageView(qhandle_t pic);
VkImage VK_UI_GetImage(qhandle_t pic);
bool VK_UI_UpdateImageRGBA(qhandle_t handle, int width, int height, const byte *pic);
bool VK_UI_UpdateImageRGBASubRect(qhandle_t handle, int x, int y, int width, int height, const byte *pic);
bool VK_UI_UpdateImageRGBASubRectRows(qhandle_t handle, int x, int y, int width, int height,
                                      const byte *atlas_rgba, int atlas_stride_pixels);
void VK_UI_UpdateRawPic(int pic_w, int pic_h, const uint32_t *pic);
void VK_UI_DrawStretchRaw(int x, int y, int w, int h);
void VK_UI_DrawPic(int x, int y, color_t color, qhandle_t pic);
void VK_UI_DrawStretchPic(int x, int y, int w, int h, color_t color, qhandle_t pic);
void VK_UI_DrawStretchSubPic(int x, int y, int w, int h,
                             float s1, float t1, float s2, float t2,
                             color_t color, qhandle_t pic);
void VK_UI_DrawStretchRotatePic(int x, int y, int w, int h, color_t color, float angle,
                                int pivot_x, int pivot_y, qhandle_t pic);
void VK_UI_DrawKeepAspectPic(int x, int y, int w, int h, color_t color, qhandle_t pic);
void VK_UI_TileClear(int x, int y, int w, int h, qhandle_t pic);
void VK_UI_DrawFill32(int x, int y, int w, int h, color_t color);
void VK_UI_DrawFill8(int x, int y, int w, int h, int c);
void VK_UI_DrawScreenBlend(const refdef_t *fd, float vignette_frac);

r_ui_geom_t VK_UI_CompileGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                  const uint32_t *indices, uint32_t num_indices);
void VK_UI_RenderGeometry(r_ui_geom_t geom, float tx, float ty,
                          const float *transform_4x4, qhandle_t texture,
                          r_ui_blend_t blend, const clipRect_t *scissor_px);
void VK_UI_ReleaseGeometry(r_ui_geom_t geom);
void VK_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                        const uint32_t *indices, uint32_t num_indices,
                        float tx, float ty, const float *transform_4x4,
                        qhandle_t texture, r_ui_blend_t blend,
                        const clipRect_t *scissor_px);
void VK_UI_DrawRoundedRectSDF(const r_ui_sdf_panel_t *panel,
                              const clipRect_t *scissor_px);
uint32_t VK_UI_PushLayer(const clipRect_t *scissor_px);
void VK_UI_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                          r_ui_blend_t blend, float opacity,
                          const clipRect_t *scissor_px);
void VK_UI_PopLayer(void);
void VK_UI_EnqueueMesh3DCmd(uint32_t cmd_index);

/* PERF-13: progressive mip streaming & unified asset residency hooks */
void VK_UI_TickMipStreaming(uint64_t frame_num);

/* Vulkan Ray Tracing material & image inspection helpers */
typedef struct {
    VkImageView albedo_view;
    VkSampler   albedo_sampler;
    VkImageView normal_view;
    VkImageView orm_view;
    VkImageView glow_view;
    VkFormat    format;
    uint32_t    pbr_flags;
    bool        transparent;
    bool        has_glowmap;
    const char *name;
} vk_ui_rt_image_info_t;

bool VK_UI_GetRtImageInfo(qhandle_t pic, vk_ui_rt_image_info_t *out);
VkImageView VK_UI_GetWhiteImageView(void);
VkSampler VK_UI_GetMaterialRepeatSampler(void);
VkSampler VK_UI_GetLinearClampSampler(void);
void VK_UI_TouchImageForStreaming(qhandle_t handle, float distance);
void VK_UI_UpdateAssetResidency(uint32_t evictions);
