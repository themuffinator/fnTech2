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

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    R_TIER_AUTO       = -1,
    R_TIER_LEGACY     = 0,  /* Tier 0: GL 1.1-2.1 fixed-function / CPU software */
    R_TIER_BASELINE   = 1,  /* Tier 1: GL 3.2/3.3, GLES 3.0, Vulkan 1.0 no-compute */
    R_TIER_MODERN     = 2,  /* Tier 2: GL 4.3+, GLES 3.1+, Vulkan 1.0+ compute + SSBO */
    R_TIER_GPU_DRIVEN = 3   /* Tier 3: GL 4.5+ bindless/MDI, Vulkan 1.2+ descriptor indexing/MDI */
} r_render_tier_t;

typedef struct {
    r_hw_info_t     info;
    bool            is_64bit_process;
    bool            ssbo_supported;
    bool            bindless_supported;
    bool            mdi_supported;
    bool            draw_indirect_count_supported;
    bool            dynamic_rendering_supported;
    bool            bc_compression_supported;
    bool            bptc_supported; /* BC6H / BC7 */
    uint32_t        vram_budget_mib;
    uint32_t        max_texture_size;
    uint32_t        max_ubo_bytes;
    uint32_t        max_ssbo_bytes;

    r_render_tier_t requested_tier;
    r_render_tier_t max_tier;
    r_render_tier_t effective_tier;
    char            tier_decline_reason[128];

    /* Derived hardware-safe budgets & feature gates */
    uint64_t        vk_device_slab_bytes;
    uint64_t        vk_host_slab_bytes;
    uint32_t        max_lights;
    uint32_t        max_shadow_pages;
    uint32_t        max_shadow_resolution;
    bool            use_ssbo_lights;
    bool            use_mdi_bindless;
} r_hw_caps_t;

r_render_tier_t R_ParseRenderTier(const char *str);
const char     *R_RenderTierName(r_render_tier_t tier);

/* Computes max_tier, effective_tier, decline reason, and safe slab/shadow/light budgets. */
void R_EvaluateHwCaps(r_hw_caps_t *caps, r_render_tier_t requested_tier);

/* Formats a compact multi-line summary for gfxInfo on GL & VK. */
void R_FormatHwCapsSummary(const r_hw_caps_t *caps, char *out, size_t out_size);

/* Global active capability snapshot populated by active GL/VK backend. */
const r_hw_caps_t *R_GetActiveHwCaps(void);
void R_SetActiveHwCaps(const r_hw_caps_t *caps);
r_render_tier_t R_GetRequestedRenderTier(void);

#ifdef __cplusplus
}
#endif
