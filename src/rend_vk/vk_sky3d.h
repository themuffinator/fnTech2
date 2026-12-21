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
 * REND-23: Vulkan 3D Portal Sky Backend
 *
 * Mirrors src/refresh/sky3d_gl.{h,c} on the native Vulkan scene pass:
 *  - Indoor zero-cost early-out when VK_World reports 0 visible SURF_SKY indices
 *  - 4-step stencil-masked portal pass (R_SKY3D_STENCIL_BIT = 0x80) inside the
 *    main scene render pass with depth-reset to z = 1.0 and clean stencil restore
 *  - Automatic MSAA + single-sample + Bloom MRT pipeline selection
 *  - Single-submit 6-face cubemap bake feeding VK_PBR IBL (REND-10) and
 *    r_sky3d 1 Low Power baked cubemap mode (plus graceful fallback on
 *    depth-only swapchains without stencil)
 *  - True zero-VRAM / zero-pipeline rollback when r_sky3d 0
 */

#pragma once

#include "vk_local.h"

bool VK_Sky3D_Init(vk_context_t *ctx);
void VK_Sky3D_Shutdown(vk_context_t *ctx);
void VK_Sky3D_OnSwapchainRecreated(vk_context_t *ctx);

/* Safe pre-frame synchronization hooks (called alongside VK_Volumetrics_SyncResources) */
bool VK_Sky3D_NeedsSafeResourceUpdate(void);
void VK_Sky3D_SyncResources(vk_context_t *ctx);

/* True when the live 3D stencil portal pass will render this frame (suppresses stock sky) */
bool VK_Sky3D_UsesLiveStencilPass(void);

/* Lock-free per-frame UBO & draw-list preparation (called before scene render pass) */
void VK_Sky3D_PrepareFrame(vk_context_t *ctx,
                           const refdef_t *fd,
                           uint32_t frame_index);

/* Record the 4-step stencil-masked 3D portal sky inside the active scene render pass */
void VK_Sky3D_RecordScene(VkCommandBuffer cmd,
                          const VkExtent2D *extent,
                          uint32_t frame_index);
