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

#include "renderer/hw_caps.h"
#include "shared/shared.h"

#include <stdio.h>
#include <string.h>

static r_hw_caps_t g_active_hw_caps;

r_render_tier_t R_ParseRenderTier(const char *str)
{
    if (!str || !*str || !Q_stricmp(str, "auto")) {
        return R_TIER_AUTO;
    }
    if (!Q_stricmp(str, "legacy") || !Q_stricmp(str, "0") || !Q_stricmp(str, "tier0")) {
        return R_TIER_LEGACY;
    }
    if (!Q_stricmp(str, "baseline") || !Q_stricmp(str, "1") || !Q_stricmp(str, "tier1")) {
        return R_TIER_BASELINE;
    }
    if (!Q_stricmp(str, "modern") || !Q_stricmp(str, "2") || !Q_stricmp(str, "tier2")) {
        return R_TIER_MODERN;
    }
    if (!Q_stricmp(str, "gpu_driven") || !Q_stricmp(str, "gpudriven") ||
        !Q_stricmp(str, "3") || !Q_stricmp(str, "tier3")) {
        return R_TIER_GPU_DRIVEN;
    }
    return R_TIER_AUTO;
}

const char *R_RenderTierName(r_render_tier_t tier)
{
    switch (tier) {
    case R_TIER_AUTO:       return "auto";
    case R_TIER_LEGACY:     return "legacy";
    case R_TIER_BASELINE:   return "baseline";
    case R_TIER_MODERN:     return "modern";
    case R_TIER_GPU_DRIVEN: return "gpu_driven";
    default:                return "unknown";
    }
}

static const char *r_gpu_class_name(r_gpu_class_t cls)
{
    switch (cls) {
    case R_GPU_CLASS_SOFTWARE:   return "software";
    case R_GPU_CLASS_INTEGRATED: return "integrated";
    case R_GPU_CLASS_VIRTUAL:    return "virtual";
    case R_GPU_CLASS_DISCRETE:   return "discrete";
    case R_GPU_CLASS_UNKNOWN:
    default:                     return "unknown";
    }
}

void R_EvaluateHwCaps(r_hw_caps_t *caps, r_render_tier_t requested_tier)
{
    if (!caps) {
        return;
    }

    caps->requested_tier = requested_tier;
    caps->tier_decline_reason[0] = '\0';

    const uint32_t eff_vram_mib = (caps->vram_budget_mib > 0)
        ? caps->vram_budget_mib
        : caps->info.dedicated_vram_mib;

    /* 1. Truthfully classify hardware maximum tier. */
    r_render_tier_t max_tier = R_TIER_LEGACY;
    const char *cap_reason = "";

    if (!caps->info.valid) {
        max_tier = R_TIER_LEGACY;
        cap_reason = "hardware info unavailable";
    } else if (caps->info.gpu_class == R_GPU_CLASS_SOFTWARE) {
        max_tier = R_TIER_LEGACY;
        cap_reason = "CPU software rasterizer detected";
    } else if (caps->info.is_vulkan) {
        if (caps->info.compute_supported && caps->ssbo_supported) {
            if (caps->bindless_supported && caps->mdi_supported) {
                max_tier = R_TIER_GPU_DRIVEN;
            } else {
                max_tier = R_TIER_MODERN;
                cap_reason = !caps->bindless_supported
                    ? "missing VK_EXT_descriptor_indexing / bindless"
                    : "missing Vulkan multiDrawIndirect";
            }
        } else {
            max_tier = R_TIER_BASELINE;
            cap_reason = "Vulkan device lacks compute/SSBO capability";
        }
    } else {
        /* OpenGL / OpenGL ES capability ladder */
        const int ver = caps->info.gl_major * 10 + caps->info.gl_minor;
        if (caps->info.gl_es) {
            if (ver >= 31 && caps->info.compute_supported && caps->ssbo_supported) {
                max_tier = R_TIER_MODERN;
                cap_reason = "OpenGL ES lacks bindless/MDI Tier 3";
            } else if (ver >= 30) {
                max_tier = R_TIER_BASELINE;
                cap_reason = "OpenGL ES 3.0 lacks compute shaders / SSBO";
            } else {
                max_tier = R_TIER_LEGACY;
                cap_reason = "OpenGL ES < 3.0";
            }
        } else {
            if (ver < 30) {
                max_tier = R_TIER_LEGACY;
                cap_reason = "OpenGL < 3.0 fixed-function / legacy";
            } else if (!caps->info.compute_supported || !caps->ssbo_supported || ver < 43) {
                max_tier = R_TIER_BASELINE;
                cap_reason = "OpenGL < 4.3 or missing compute/SSBO";
            } else if (caps->bindless_supported && caps->mdi_supported && ver >= 45) {
                max_tier = R_TIER_GPU_DRIVEN;
            } else {
                max_tier = R_TIER_MODERN;
                cap_reason = !caps->bindless_supported
                    ? "missing GL_ARB_bindless_texture"
                    : (!caps->mdi_supported
                        ? "missing GL_ARB_multi_draw_indirect"
                        : "OpenGL < 4.5");
            }
        }
    }

    caps->max_tier = max_tier;

    /* 2. Resolve requested vs. hardware maximum tier truthfully. */
    if (requested_tier == R_TIER_AUTO) {
        caps->effective_tier = max_tier;
    } else if (requested_tier > max_tier) {
        caps->effective_tier = max_tier;
        snprintf(caps->tier_decline_reason, sizeof(caps->tier_decline_reason),
                 "requested %s clamped to %s (%s)",
                 R_RenderTierName(requested_tier),
                 R_RenderTierName(max_tier),
                 cap_reason[0] ? cap_reason : "hardware capability limit");
    } else {
        caps->effective_tier = requested_tier;
        if (requested_tier < max_tier) {
            snprintf(caps->tier_decline_reason, sizeof(caps->tier_decline_reason),
                     "user capped tier to %s (hardware supports %s)",
                     R_RenderTierName(requested_tier),
                     R_RenderTierName(max_tier));
        }
    }

    /* 3. Compute 32-bit VA & low-VRAM safe allocator slabs & tier budgets. */
    const bool constrained_mem =
        (!caps->is_64bit_process) ||
        (eff_vram_mib > 0 && eff_vram_mib <= 2048u) ||
        (caps->info.gpu_class == R_GPU_CLASS_SOFTWARE);

    if (constrained_mem) {
        caps->vk_device_slab_bytes = 8ULL * 1024ULL * 1024ULL;
        caps->vk_host_slab_bytes   = 4ULL * 1024ULL * 1024ULL;
    } else {
        caps->vk_device_slab_bytes = 32ULL * 1024ULL * 1024ULL;
        caps->vk_host_slab_bytes   = 16ULL * 1024ULL * 1024ULL;
    }

    caps->use_ssbo_lights =
        (caps->effective_tier >= R_TIER_MODERN) &&
        caps->info.compute_supported &&
        caps->ssbo_supported;

    caps->use_mdi_bindless =
        (caps->effective_tier >= R_TIER_GPU_DRIVEN) &&
        caps->bindless_supported &&
        caps->mdi_supported;

    if (caps->use_ssbo_lights) {
        caps->max_lights = 256u;
        caps->max_shadow_pages = constrained_mem ? 64u : 128u;
        caps->max_shadow_resolution = constrained_mem ? 1024u : 2048u;
    } else {
        caps->max_lights = 64u;
        caps->max_shadow_pages = 64u;
        caps->max_shadow_resolution = 1024u;
    }
}

void R_FormatHwCapsSummary(const r_hw_caps_t *caps, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }
    if (!caps) {
        out[0] = '\0';
        return;
    }

    int written = snprintf(
        out, out_size,
        "Render Tier: effective=%s (tier %d) max=%s requested=%s | GPU: %s (%s) VRAM=%u MiB (budget=%u MiB) VA=%s\n"
        "Capabilities: compute=%d ssbo=%d bindless=%d mdi=%d indirect_count=%d dyn_render=%d bc=%d bptc=%d\n"
        "Tier Budgets: lights=%u shadow_pages=%u max_shadow_res=%u vk_slabs=%llu/%llu MiB",
        R_RenderTierName(caps->effective_tier),
        (int)caps->effective_tier,
        R_RenderTierName(caps->max_tier),
        R_RenderTierName(caps->requested_tier),
        caps->info.renderer[0] ? caps->info.renderer : "unknown",
        r_gpu_class_name(caps->info.gpu_class),
        caps->info.dedicated_vram_mib,
        caps->vram_budget_mib,
        caps->is_64bit_process ? "64-bit" : "32-bit",
        caps->info.compute_supported ? 1 : 0,
        caps->ssbo_supported ? 1 : 0,
        caps->bindless_supported ? 1 : 0,
        caps->mdi_supported ? 1 : 0,
        caps->draw_indirect_count_supported ? 1 : 0,
        caps->dynamic_rendering_supported ? 1 : 0,
        caps->bc_compression_supported ? 1 : 0,
        caps->bptc_supported ? 1 : 0,
        caps->max_lights,
        caps->max_shadow_pages,
        caps->max_shadow_resolution,
        (unsigned long long)(caps->vk_device_slab_bytes / (1024ULL * 1024ULL)),
        (unsigned long long)(caps->vk_host_slab_bytes / (1024ULL * 1024ULL)));

    if (written > 0 && (size_t)written < out_size && caps->tier_decline_reason[0]) {
        snprintf(out + written, out_size - (size_t)written,
                 "\nTier Note: %s", caps->tier_decline_reason);
    }
}

const r_hw_caps_t *R_GetActiveHwCaps(void)
{
    return &g_active_hw_caps;
}

void R_SetActiveHwCaps(const r_hw_caps_t *caps)
{
    if (!caps) {
        memset(&g_active_hw_caps, 0, sizeof(g_active_hw_caps));
        return;
    }
    g_active_hw_caps = *caps;
}

r_render_tier_t R_GetRequestedRenderTier(void)
{
    cvar_t *v = Cvar_FindVar("r_renderTier");
    if (!v || !v->string) {
        return R_TIER_AUTO;
    }
    return R_ParseRenderTier(v->string);
}
