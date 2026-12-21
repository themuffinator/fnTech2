/*
Copyright (C) 2026
*/

#pragma once

#include "vk_local.h"
#include "renderer/liquids.h"
#include "renderer/map_lights.h"
#include "renderer/shadow_frontend.h"

#define VK_SHADOW_MAX_PAGES 128
#define VK_SHADOW_MAX_PAGES_UBO 64
#define VK_SHADOW_MAX_RESOLUTION 4096
#define VK_SHADOW_FILTER_SPEC_COUNT 4
#define VK_SHADOW_MAX_PLAYER_VIS_SLOTS 8

bool VK_Shadow_Init(vk_context_t *ctx);
void VK_Shadow_Shutdown(vk_context_t *ctx);
VkDescriptorSetLayout VK_Shadow_GetDescriptorSetLayout(void);
VkDescriptorSet VK_Shadow_GetDescriptorSet(void);
bool VK_Shadow_HasActiveReceiverLighting(void);
bool VK_Shadow_HasActiveSunLighting(void);
bool VK_Shadow_HasActiveR11Lighting(void);
int VK_Shadow_ActiveFilterSpec(void);
int VK_Shadow_ConfiguredFilterSpec(void);
bool VK_Shadow_ClusteredLightsActive(void);
bool VK_Shadow_SuppressPlanar(const vec3_t origin, float radius);
bool VK_Shadow_HasActiveSurfaceFog(void);
bool VK_Shadow_FogEnabled(void);
bool VK_Shadow_GetSkyFogClearColor(vec3_t out_color);
void VK_Shadow_SetRefdef(const refdef_t *fd);
void VK_Shadow_SetFxParams(float caustics_strength, float time_sec,
                           float cam_underwater, float reflect_strength,
                           const float reflect_vp[16]);
void VK_Shadow_SetReflectStrength(float reflect_strength);
void VK_Shadow_CmdOverrideViewOrigin(VkCommandBuffer cmd, const vec3_t vieworg,
                                     bool restore_main);
void VK_Shadow_SetPresentationParams(bool linear_pipeline, bool lm_is_hdr,
                                     float cel_steps, bool liquid_enable,
                                     float depth_fade_inv_dist, float znear,
                                     const r_liquid_ripple_uniforms_t *ripples);
void VK_Shadow_SetLiquidParams(const r_liquid_uniforms_t *liquids,
                               const float view_proj[16],
                               float reflect_plane_z,
                               float crop_x,
                               float crop_y);
void VK_Shadow_SetDeferredCausticVolumes(const r_liquid_volume_t *vols,
                                         int count,
                                         const float inv_vp[16],
                                         float z_near, float z_far,
                                         float strength);
void VK_Shadow_SetLavaHeatHazeParams(const float grid[4],
                                     const float params[4],
                                     const float inv_vp[16]);
VkImageView VK_Shadow_GetLavaHazeView(uint32_t frame_index);
void VK_Shadow_SetR11Lighting(const r_map_lighting_info_t *info,
                              float sun_angle_deg, const vec3_t view_dir);
void VK_Shadow_SetVolumetrics(const float vol[4], const float vol2[4],
                              float znear, float zfar,
                              uint32_t scene_w, uint32_t scene_h);
void VK_Shadow_SetPbrParams(const float r10_pbr[4], const float r10_pbr2[4]);
void VK_Shadow_SetPbrExtParams(const float r16_pbr_ext[4],
                               const float r18_shadow_fx[4],
                               const float r15_cookies[4],
                               const float r14_ssr[4]);
void VK_Shadow_SetPlayerVisParams(
    const float rim_color[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4],
    const float rim_params[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4]);
void VK_Shadow_ReleaseIdleResources(void);
void VK_Shadow_UpdateDlights(const refdef_t *fd);
void VK_Shadow_BeginSwapchainFrame(void);
bool VK_Shadow_WorldRenderedThisFrame(void);

void VK_Shadow_BeginFrame(void *userdata,
                          const shadow_frontend_policy_t *policy,
                          uint32_t required_page_count);
void VK_Shadow_PreparePools(void *userdata, const shadow_view_desc_t *views,
                            int view_count);
bool VK_Shadow_EnsurePage(void *userdata, const shadow_view_desc_t *view);
bool VK_Shadow_RenderView(void *userdata, const shadow_view_desc_t *view,
                          const shadow_caster_t *casters,
                          const int *caster_indices, int caster_count);
void VK_Shadow_EndFrame(void *userdata,
                        const shadow_frontend_stats_t *stats);
const char *VK_Shadow_DescribeMaterialization(void *userdata);

void VK_Shadow_RecordUploads(VkCommandBuffer cmd);
void VK_Shadow_Record(VkCommandBuffer cmd);
void VK_Shadow_RecordClusterCompute(VkCommandBuffer cmd);
void VK_Shadow_InvalidateMd5Descriptors(void);
