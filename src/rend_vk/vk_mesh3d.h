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

#pragma once

#include "vk_local.h"

bool VK_Mesh3D_Init(vk_context_t *ctx);
void VK_Mesh3D_Shutdown(vk_context_t *ctx);
bool VK_Mesh3D_CreateSwapchainResources(vk_context_t *ctx);
void VK_Mesh3D_DestroySwapchainResources(vk_context_t *ctx);
void VK_Mesh3D_BeginFrame(void);
void VK_Mesh3D_RecordUploads(VkCommandBuffer cmd);
void VK_Mesh3D_InvalidateBindState(void);
void VK_Mesh3D_RecordCmd(VkCommandBuffer cmd, const VkExtent2D *extent,
                         bool in_scene_pass, uint32_t cmd_index);

void VK_Mesh3D_BeginView(const r_mesh3d_view_t *view);
r_mesh3d_geom_t VK_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                  const uint32_t *indices, uint32_t num_indices);
void VK_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                            qhandle_t texture, qhandle_t lightmap,
                            uint32_t flags, const float color[4]);
void VK_Mesh3D_Release(r_mesh3d_geom_t geom);
void VK_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                             const uint32_t *indices, uint32_t num_indices,
                             const float *model_mat4, qhandle_t texture,
                             qhandle_t lightmap, uint32_t flags,
                             const float color[4]);
void VK_Mesh3D_EndView(void);
