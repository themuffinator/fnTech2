/*
Copyright (C) 1997-2001 Id Software, Inc.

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

#include "vk_local.h"
#include "common/mem_budget.h"
#include "vk_alloc.h"
#include "vk_debug.h"
#include "vk_enhanced_fx.h"
#include "vk_entity.h"
#include "vk_mesh3d.h"
#include "vk_pbr.h"
#include "vk_postprocess.h"
#include "vk_rt.h"
#include "vk_shadow.h"
#include "vk_sky3d.h"
#include "vk_ui.h"
#include "vk_volumetrics.h"
#include "vk_world.h"
#include "common/aspect.h"
#include "common/game_profile.h"
#include "common/jobs.h"
#include "common/storage.h"
#include "common/utils.h"
#include "format/daikatana.h"
#include "format/pcx.h"
#include "q1/q1_wad.h"
#include "renderer/asset_residency.h"
#include "renderer/blue_noise.h"
#include "renderer/fog_params.h"
#include "renderer/portals.h"
#include "renderer/ssr.h"
#include "renderer/taa.h"
#include "renderer/shadow_frontend.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/image_codec.h"
#include "renderer/cvar_sync.h"
#include "renderer/frame_snapshot.h"
#include "renderer/load_profiler.h"
#include "renderer/render_scale.h"
#include "refresh/debug.h"
#include "refresh/refresh.h"
#include "system/system.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#if USE_SDL
#include <SDL3/SDL_vulkan.h>
#endif

#ifndef VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME
#define VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME "VK_KHR_portability_enumeration"
#endif

#ifndef VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME
#define VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME "VK_KHR_portability_subset"
#endif

#ifndef VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME
#define VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME "VK_KHR_get_physical_device_properties2"
#endif

#ifndef VK_KHR_MULTIVIEW_EXTENSION_NAME
#define VK_KHR_MULTIVIEW_EXTENSION_NAME "VK_KHR_multiview"
#endif

#ifndef VK_KHR_MAINTENANCE2_EXTENSION_NAME
#define VK_KHR_MAINTENANCE2_EXTENSION_NAME "VK_KHR_maintenance2"
#endif

#ifndef VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
#define VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR ((VkInstanceCreateFlags)0x00000001)
#endif

vk_state_t vk_state;
static cvar_t *vk_draw_world;
static cvar_t *vk_draw_entities;
static cvar_t *vk_draw_ui;
static cvar_t *vk_showtearing;
static cvar_t *vk_damageblend_frac;
static cvar_t *vk_r_polyblend;
static cvar_t *vk_fontshadow;
static cvar_t *vk_znear;
static cvar_t *vk_clear;
static cvar_t *vk_clearcolor;
static cvar_t *vk_fastsky;
static vec4_t vk_clearcolor_rgba = { 0.0f, 0.0f, 0.0f, 1.0f };
static cvar_t *vk_screenshot_dir;
static cvar_t *vk_screenshot_format;
static cvar_t *vk_screenshot_quality;
static cvar_t *vk_screenshot_compression;
static cvar_t *vk_screenshot_template;
static cvar_t *vk_screenshot_timestamp;
static cvar_t *vk_resolutionscale;
static cvar_t *vk_resolutionscale_aggressive;
static cvar_t *vk_resolutionscale_filter;
static cvar_t *vk_resolutionscale_fixedscale_h;
static cvar_t *vk_resolutionscale_fixedscale_w;
static cvar_t *vk_resolutionscale_gooddrawtime;
static cvar_t *vk_resolutionscale_increasespeed;
static cvar_t *vk_resolutionscale_lowerspeed;
static cvar_t *vk_resolutionscale_numframesbeforelowering;
static cvar_t *vk_resolutionscale_numframesbeforeraising;
static cvar_t *vk_resolutionscale_targetdrawtime;
static cvar_t *vk_gl_resolution_scale;
static cvar_t *vk_r_vsync;
static cvar_t *vk_gl_swapinterval;
static cvar_t *vk_r_multisamples;
static cvar_t *vk_gl_multisamples;
static cvar_t *vk_r_bloom_mrt;
static cvar_t *vk_r_direct_scene_sample;
static cvar_t *vk_r_cull_opaque;
static uint32_t vk_showtearing_frame;
static shadow_frontend_state_t *vk_shadow_frontend;
static shadow_frontend_cvars_t vk_shadow_frontend_cvars;
static bool vk_shadow_frontend_cvars_registered;
static bool vk_commands_registered;

typedef enum {
    VK_SCREENSHOT_PNG = 0,
    VK_SCREENSHOT_JPG = 1,
    VK_SCREENSHOT_TGA = 2,
    VK_SCREENSHOT_PFM = 3,
} vk_screenshot_fmt_t;

/* REND-09 & REND-08 shared cvars (Vulkan side) */
static cvar_t *vk_r_colorPipeline;
static cvar_t *vk_r_outputBackend;
static cvar_t *vk_r_hdrDisplay;
static cvar_t *vk_r_hdrOutputPaperWhite;
static cvar_t *vk_r_exclusive_fullscreen;
static cvar_t *vk_r_hdrOutputMaxNits;
static cvar_t *vk_r_hdrOutputCalibration;
static cvar_t *vk_r_outputDither;
static cvar_t *vk_r_gamma_ui;
static cvar_t *vk_r_depthFade;
static cvar_t *vk_r_depthFadeScale;
static cvar_t *vk_r_ext_alpha_to_coverage;
static cvar_t *vk_r_liquid;
static cvar_t *vk_r_liquidRipples;
static cvar_t *vk_r_underwater;
static cvar_t *vk_r_motionBlur;
static cvar_t *vk_r_motionBlurStrength;
static cvar_t *vk_r_celShadingSteps;
static cvar_t *vk_r_celShadingWeaponScale;
static cvar_t *vk_r_celShadingWorld;
static cvar_t *vk_r_surfaceLightProxies;

bool VK_IsLinearPipeline(void)
{
    return vk_r_colorPipeline &&
           R_ColorPipeline_Parse(vk_r_colorPipeline->string) == R_COLOR_PIPELINE_LINEAR;
}

r_hdr_output_mode_t VK_GetHdrOutputMode(void)
{
    return vk_state.ctx.hdr_output_mode;
}

static void VK_HdrDisplayChanged(cvar_t *self)
{
    (void)self;
    if (vk_state.initialized) {
        vk_state.swapchain_dirty = true;
    }
}

static float VK_HalfToFloat(uint16_t h)
{
    const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            float v = ldexpf((float)mant, -24);
            return sign ? -v : v;
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

// Swapchain readback for the screenshot commands. A request latches in
// vk_screenshot_pending; the next presented frame records a copy of its
// swapchain image into a host-visible buffer and writes the requested format after the
// frame fence signals.
static char vk_screenshot_path[MAX_OSPATH];
static vk_screenshot_fmt_t vk_screenshot_fmt;
static int vk_screenshot_param = -1;
static bool vk_screenshot_pending;
static bool vk_screenshot_armed;
static bool vk_screenshot_is_thumb;
static int  vk_screenshot_thumb_w;
static int  vk_screenshot_thumb_h;
static bool vk_screenshot_supported;
static VkBuffer vk_screenshot_buffer;
static VkDeviceMemory vk_screenshot_memory;
static VkDeviceSize vk_screenshot_capacity;
static bool vk_dof_supported;
static uint64_t vk_frame_begin_us;
// Keep the published CPU render metric comparable with OpenGL's render-frame
// profile. Vulkan's acquire/present calls can block on the desktop compositor
// or frame scheduler even after rendering work is complete, so retain that
// latency separately instead of attributing it to command recording.
static uint64_t vk_frame_sync_wait_us;

float VK_GetZNear(void)
{
    return R_ClampZNear(vk_znear ? vk_znear->value : R_ZNEAR_DEFAULT);
}

static void VK_ClearColorChanged(cvar_t *self)
{
    color_t color;

    if (!self || !SCR_ParseColor(self->string, &color)) {
        if (self) {
            Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
            Cvar_Reset(self);
        }
        color.u32 = COLOR_U32_BLACK;
    }

    vk_clearcolor_rgba[0] = color.u8[0] / 255.0f;
    vk_clearcolor_rgba[1] = color.u8[1] / 255.0f;
    vk_clearcolor_rgba[2] = color.u8[2] / 255.0f;
    vk_clearcolor_rgba[3] = color.u8[3] / 255.0f;
}

static inline uint32_t VK_HashPipelineHandle(VkPipeline pipeline)
{
    uint64_t x = VK_HandleU64(pipeline);
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    return (uint32_t)x & (VK_SCENE_PIPELINE_HASH_SIZE - 1u);
}

bool VK_RegisterScenePipelineVariant(vk_context_t *ctx,
                                     VkPipeline multisample_pipeline,
                                     VkPipeline single_sample_pipeline)
{
    if (!ctx || !multisample_pipeline || !single_sample_pipeline) {
        Com_SetLastError("Vulkan: invalid scene pipeline variant");
        return false;
    }

    uint32_t slot = VK_HashPipelineHandle(multisample_pipeline);
    for (uint32_t probe = 0; probe < VK_SCENE_PIPELINE_HASH_SIZE; ++probe) {
        uint16_t entry = ctx->scene_pipeline_hash[slot];
        if (!entry) {
            break;
        }
        if (ctx->scene_pipeline_variants[entry - 1u].multisample_pipeline ==
            multisample_pipeline) {
            Com_SetLastError("Vulkan: duplicate scene pipeline variant");
            return false;
        }
        slot = (slot + 1u) & (VK_SCENE_PIPELINE_HASH_SIZE - 1u);
    }

    if (ctx->scene_pipeline_variant_count >=
        q_countof(ctx->scene_pipeline_variants)) {
        Com_SetLastError("Vulkan: scene pipeline variant capacity exceeded");
        return false;
    }

    const uint32_t idx = ctx->scene_pipeline_variant_count++;
    ctx->scene_pipeline_variants[idx] = (vk_scene_pipeline_variant_t) {
        .multisample_pipeline = multisample_pipeline,
        .single_sample_pipeline = single_sample_pipeline,
    };
    ctx->scene_pipeline_hash[slot] = (uint16_t)(idx + 1u);
    return true;
}

VkPipeline VK_SelectScenePipeline(const vk_context_t *ctx,
                                  VkPipeline multisample_pipeline)
{
    if (!ctx || !ctx->scene_single_sample_active || !multisample_pipeline) {
        return multisample_pipeline;
    }

    uint32_t slot = VK_HashPipelineHandle(multisample_pipeline);
    for (uint32_t probe = 0; probe < VK_SCENE_PIPELINE_HASH_SIZE; ++probe) {
        uint16_t entry = ctx->scene_pipeline_hash[slot];
        if (!entry) {
            break;
        }
        const vk_scene_pipeline_variant_t *variant =
            &ctx->scene_pipeline_variants[entry - 1u];
        if (variant->multisample_pipeline == multisample_pipeline) {
            return variant->single_sample_pipeline;
        }
        slot = (slot + 1u) & (VK_SCENE_PIPELINE_HASH_SIZE - 1u);
    }

    // A scene pass cannot bind an MSAA pipeline against its single-sample
    // attachments. Creation is intentionally fail-closed; this guard keeps a
    // malformed future registration visible instead of submitting invalid
    // Vulkan commands.
    Com_WPrintf("Vulkan: missing single-sample scene pipeline variant.\n");
    return VK_NULL_HANDLE;
}

static void VK_DestroyScenePipelineVariants(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }

    for (uint32_t i = 0; i < ctx->scene_pipeline_variant_count; ++i) {
        VkPipeline pipeline =
            ctx->scene_pipeline_variants[i].single_sample_pipeline;
        if (pipeline) {
            vkDestroyPipeline(ctx->device, pipeline, NULL);
        }
    }
    memset(ctx->scene_pipeline_variants, 0,
           sizeof(ctx->scene_pipeline_variants));
    memset(ctx->scene_pipeline_hash, 0, sizeof(ctx->scene_pipeline_hash));
    ctx->scene_pipeline_variant_count = 0;
    ctx->scene_single_sample_active = false;
}

// Keep the shared r_resolutionscale / gl_resolution_scale contract identical
// to OpenGL. The full-resolution compositor/UI remains native, while the 3D
// scene scales from 0.1x downscaling up to 2.0x supersampling (clamped to
// maxImageDimension2D and maxFramebufferWidth/Height).
static float vk_resolutionscale_current_w = 1.0f;
static float vk_resolutionscale_current_h = 1.0f;
static float vk_resolutionscale_session_draw_ms;
static unsigned vk_resolutionscale_draw_samples;
static uint64_t vk_resolutionscale_last_gpu_sample_id;
static int vk_resolutionscale_good_frames;
static int vk_resolutionscale_bad_frames;
static int vk_resolutionscale_last_mode = -1;
static int vk_resolutionscale_last_width;
static int vk_resolutionscale_last_height;

// Preserve sub-millisecond CPU timing as the adaptive-scale fallback when a
// device cannot provide Vulkan timestamp queries. Sys_Milliseconds() is
// QPC-backed on Windows but its integer result makes ordinary Vulkan submit
// work look like 0 ms.
static uint64_t VK_HighResMicroseconds(void) {
#if defined(_WIN32)
  static LARGE_INTEGER frequency;
  LARGE_INTEGER counter;
  if (!frequency.QuadPart) {
    QueryPerformanceFrequency(&frequency);
  }
  QueryPerformanceCounter(&counter);
  return (uint64_t)(counter.QuadPart / frequency.QuadPart) * 1000000ULL +
         (uint64_t)(counter.QuadPart % frequency.QuadPart) * 1000000ULL /
             (uint64_t)frequency.QuadPart;
#else
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000ULL + (uint64_t)now.tv_nsec / 1000ULL;
#endif
}

static void VK_AccumulateFrameSyncWait(uint64_t began_us)
{
    if (!began_us) {
        return;
    }
    const uint64_t ended_us = VK_HighResMicroseconds();
    if (ended_us >= began_us &&
        UINT64_MAX - vk_frame_sync_wait_us >= ended_us - began_us) {
        vk_frame_sync_wait_us += ended_us - began_us;
    }
}

static void VK_ResetResolutionScaleHistory(void) {
  uint64_t gpu_sample_id = 0;
  vk_resolutionscale_session_draw_ms = 0.0f;
  vk_resolutionscale_draw_samples = 0;
  VK_Debug_GetLastGpuFrameTime(NULL, &gpu_sample_id);
  vk_resolutionscale_last_gpu_sample_id = gpu_sample_id;
  vk_resolutionscale_good_frames = 0;
  vk_resolutionscale_bad_frames = 0;
}

static float VK_ClampResolutionScale(float scale) {
  return R_ResolutionScale_Clamp(scale);
}

static void VK_ResolutionScaleAliasChanged(cvar_t *self) {
  if (!self) {
    return;
  }
  const float scale = R_ResolutionScale_Clamp(self->value);
  const char *scale_str = va("%.4g", scale);
  if (!self->string || strcmp(self->string, scale_str) != 0) {
    Cvar_SetByVar(self, scale_str, FROM_CODE);
  }
  if (vk_resolutionscale) {
    if (fabsf(scale - 1.0f) > 0.001f) {
      if (vk_resolutionscale->integer != 1) {
        Cvar_SetByVar(vk_resolutionscale, "1", FROM_CODE);
      }
    } else if (vk_resolutionscale->integer == 1) {
      Cvar_SetByVar(vk_resolutionscale, "0", FROM_CODE);
    }
  }
}

static int VK_GetResolutionScaleMode(void) {
  return vk_resolutionscale ? Cvar_ClampInteger(vk_resolutionscale, 0, 2) : 0;
}

static void VK_UpdateResolutionScale(int width, int height) {
  const int mode = VK_GetResolutionScaleMode();
  if (mode != vk_resolutionscale_last_mode) {
    vk_resolutionscale_last_mode = mode;
    vk_resolutionscale_current_w = 1.0f;
    vk_resolutionscale_current_h = 1.0f;
    VK_ResetResolutionScaleHistory();
  }
  if (width != vk_resolutionscale_last_width ||
      height != vk_resolutionscale_last_height) {
    vk_resolutionscale_last_width = width;
    vk_resolutionscale_last_height = height;
    VK_ResetResolutionScaleHistory();
  }

  if (mode == 0) {
    vk_resolutionscale_current_w = 1.0f;
    vk_resolutionscale_current_h = 1.0f;
  } else if (mode == 1) {
    vk_resolutionscale_current_w =
        Cvar_ClampValue(vk_resolutionscale_fixedscale_w,
                        R_RESOLUTION_SCALE_MIN, R_RESOLUTION_SCALE_MAX);
    vk_resolutionscale_current_h =
        Cvar_ClampValue(vk_resolutionscale_fixedscale_h,
                        R_RESOLUTION_SCALE_MIN, R_RESOLUTION_SCALE_MAX);
    vk_resolutionscale_good_frames = 0;
    vk_resolutionscale_bad_frames = 0;
  } else {
    float target =
        Cvar_ClampValue(vk_resolutionscale_targetdrawtime, 0.0f, 1000.0f);
    float good =
        Cvar_ClampValue(vk_resolutionscale_gooddrawtime, 0.0f, 1000.0f);
    float increase =
        Cvar_ClampValue(vk_resolutionscale_increasespeed, 0.0f, 1.0f);
    float lower = Cvar_ClampValue(vk_resolutionscale_lowerspeed, 0.0f, 1.0f);
    int raise_frames =
        Cvar_ClampInteger(vk_resolutionscale_numframesbeforeraising, 1, 10000);
    int lower_frames =
        Cvar_ClampInteger(vk_resolutionscale_numframesbeforelowering, 1, 10000);
    if (good > target) {
      good = target;
    }
    if (vk_resolutionscale_aggressive &&
        vk_resolutionscale_aggressive->integer) {
      increase *= 2.0f;
      lower *= 2.0f;
      raise_frames = max(1, raise_frames / 2);
      lower_frames = max(1, lower_frames / 2);
    }
    if (vk_resolutionscale_draw_samples > 0) {
      if (vk_resolutionscale_session_draw_ms <= good) {
        vk_resolutionscale_good_frames++;
        vk_resolutionscale_bad_frames = 0;
      } else if (vk_resolutionscale_session_draw_ms >= target) {
        vk_resolutionscale_bad_frames++;
        vk_resolutionscale_good_frames = 0;
      } else {
        vk_resolutionscale_good_frames = 0;
        vk_resolutionscale_bad_frames = 0;
      }
      if (vk_resolutionscale_bad_frames >= lower_frames) {
        vk_resolutionscale_current_w =
            R_ResolutionScale_ClampAdaptive(vk_resolutionscale_current_w - lower);
        vk_resolutionscale_current_h = vk_resolutionscale_current_w;
        vk_resolutionscale_bad_frames = 0;
      } else if (vk_resolutionscale_good_frames >= raise_frames) {
        vk_resolutionscale_current_w =
            R_ResolutionScale_ClampAdaptive(vk_resolutionscale_current_w + increase);
        vk_resolutionscale_current_h = vk_resolutionscale_current_w;
        vk_resolutionscale_good_frames = 0;
      }
    }
  }
  vk_resolutionscale_current_w =
      VK_ClampResolutionScale(vk_resolutionscale_current_w);
  vk_resolutionscale_current_h =
      VK_ClampResolutionScale(vk_resolutionscale_current_h);
}

static VkExtent2D VK_ResolutionScaleExtent(VkExtent2D output_extent) {
  vk_context_t *ctx = &vk_state.ctx;
  uint32_t rw = 1u, rh = 1u;
  R_ResolutionScale_CalcExtent(output_extent.width, output_extent.height,
                               vk_resolutionscale_current_w,
                               vk_resolutionscale_current_h,
                               ctx->max_framebuffer_width,
                               ctx->max_framebuffer_height,
                               &rw, &rh);
  VkExtent2D extent = { .width = rw, .height = rh };
  return extent;
}

bool VK_UseNearestUpscale(void) {
  const vk_context_t *ctx = &vk_state.ctx;
  return R_ResolutionScale_UseNearestUpscale(
      vk_resolutionscale_filter ? vk_resolutionscale_filter->integer : 0,
      ctx->scene_extent.width, ctx->scene_extent.height,
      ctx->swapchain.extent.width, ctx->swapchain.extent.height);
}

static void VK_RecordResolutionScaleTime(void) {
  float frame_ms;
  uint64_t gpu_sample_id = 0;
  if (VK_Debug_GetLastGpuFrameTime(&frame_ms, &gpu_sample_id)) {
    if (gpu_sample_id == vk_resolutionscale_last_gpu_sample_id) {
      return;
    }
    vk_resolutionscale_last_gpu_sample_id = gpu_sample_id;
  } else {
    // Timestamp-capable devices wait for a completed GPU sample instead
    // of mixing CPU submission time into the adaptive GPU controller.
    if (VK_Debug_GpuTimingSupported() || !vk_frame_begin_us ||
        !vk_state.initialized) {
      return;
    }
    frame_ms = (float)(VK_HighResMicroseconds() - vk_frame_begin_us) / 1000.0f;
  }
  if (!vk_resolutionscale_draw_samples) {
    vk_resolutionscale_session_draw_ms = frame_ms;
  } else {
    vk_resolutionscale_session_draw_ms =
        vk_resolutionscale_session_draw_ms * 0.9f + frame_ms * 0.1f;
  }
  vk_resolutionscale_draw_samples++;
}

static bool VK_ShadowResolveCasterBounds(void *userdata, const entity_t *ent,
                                         const bsp_t *world_bsp,
                                         vec3_t local_mins,
                                         vec3_t local_maxs)
{
    (void)userdata;
    if (!ent) {
        return false;
    }

    if (ent->model & BIT(31)) {
        int model_index = ~ent->model;
        if (!world_bsp || !world_bsp->models || model_index < 1 ||
            model_index >= world_bsp->nummodels) {
            return false;
        }

        const mmodel_t *model = &world_bsp->models[model_index];
        VectorCopy(model->mins, local_mins);
        VectorCopy(model->maxs, local_maxs);
        return true;
    }

    return VK_Entity_ModelBounds(ent->model, ent, local_mins, local_maxs);
}

static const char *VK_ShadowModelName(void *userdata, qhandle_t model,
                                      const bsp_t *world_bsp)
{
    (void)userdata;
    (void)world_bsp;
    if (!model || (model & BIT(31))) {
        return "";
    }
    return VK_Entity_ModelName(model);
}

static shadow_backend_ops_t vk_shadow_backend_ops = {
    .backend_name = "vulkan",
    .supports_depth_compare_pages = true,
    .supports_moment_pages = true,
    .supports_cube_array_pages = false,
    .supports_array_2d_pages = true,
    .max_pages = VK_SHADOW_MAX_PAGES,
    .max_resolution = VK_SHADOW_MAX_RESOLUTION,
    .userdata = NULL,
    .begin_frame = VK_Shadow_BeginFrame,
    .prepare_pools = VK_Shadow_PreparePools,
    .resolve_caster_bounds = VK_ShadowResolveCasterBounds,
    .model_name = VK_ShadowModelName,
    .ensure_page = VK_Shadow_EnsurePage,
    .render_view = VK_Shadow_RenderView,
    .end_frame = VK_Shadow_EndFrame,
    .describe_materialization = VK_Shadow_DescribeMaterialization,
};

static bool VK_LoadPaletteFromPcx(const char *path)
{
    byte *data = NULL;
    int len = FS_LoadFile(path, (void **)&data);
    if (len < (int)sizeof(dpcx_t) || !data) {
        if (data) {
            FS_FreeFile(data);
        }
        return false;
    }

    const dpcx_t *pcx = (const dpcx_t *)data;
    bool valid = (pcx->manufacturer == 10 &&
                  pcx->version == 5 &&
                  pcx->encoding == 1 &&
                  pcx->bits_per_pixel == 8 &&
                  pcx->color_planes == 1 &&
                  len >= 768);
    if (!valid) {
        FS_FreeFile(data);
        return false;
    }

    const byte *src = data + len - 768;
    for (int i = 0; i < 255; i++, src += 3) {
        d_8to24table[i] = COLOR_U32_RGBA(src[0], src[1], src[2], 255);
    }
    d_8to24table[255] = COLOR_U32_RGBA(src[0], src[1], src[2], 0);

    FS_FreeFile(data);
    return true;
}

static bool VK_LoadPaletteFromColormap(void)
{
    return VK_LoadPaletteFromPcx("pics/colormap.pcx");
}

static void VK_InitPalette(void)
{
    if (Com_GameIsUfoAI()) {
        for (int i = 0; i < 255; i++) {
            d_8to24table[i] = COLOR_RGB(i, i, i).u32;
        }
        d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        if (!Q1_Palette_Load()) {
            Com_WPrintf("Vulkan: couldn't load gfx/palette.lmp; using fallback grayscale palette for q1.\n");
        }
        memcpy(d_8to24table, Q1_Palette_RGBA_Alpha(), sizeof(d_8to24table));
        return;
    }

    if (Com_GameIsDaikatana()) {
        byte *data = NULL;
        byte pal[768];
        int len = FS_LoadFile("pics/colormap.bmp", (void **)&data);
        if (data && len > 0) {
            bool ok = DK_ExtractBmpPalette(data, (size_t)len, pal);
            FS_FreeFile(data);
            if (ok) {
                for (int i = 0; i < 255; i++) {
                    d_8to24table[i] = COLOR_RGB(pal[i * 3 + 0], pal[i * 3 + 1], pal[i * 3 + 2]).u32;
                }
                d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
                return;
            }
        }
        for (int i = 0; i < 255; i++) {
            d_8to24table[i] = COLOR_RGB(i, i, i).u32;
        }
        d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
        Com_WPrintf("Vulkan: couldn't load pics/colormap.bmp; using fallback grayscale palette for daikatana.\n");
        return;
    }

    if (Com_GameIsAnachronox()) {
        if (VK_LoadPaletteFromPcx("graphics/fonts/conchars.pcx")) {
            d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
            return;
        }
        for (int i = 0; i < 255; i++) {
            d_8to24table[i] = COLOR_RGB(i, i, i).u32;
        }
        d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
        return;
    }

    if (VK_LoadPaletteFromColormap()) {
        return;
    }

    for (int i = 0; i < 255; i++) {
        d_8to24table[i] = COLOR_RGB(i, i, i).u32;
    }
    d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
    Com_WPrintf("Vulkan: using grayscale fallback palette; colormap.pcx not available\n");
}

static const char *VK_ResultString(VkResult result)
{
    switch (result) {
    case VK_SUCCESS:
        return "VK_SUCCESS";
    case VK_NOT_READY:
        return "VK_NOT_READY";
    case VK_TIMEOUT:
        return "VK_TIMEOUT";
    case VK_EVENT_SET:
        return "VK_EVENT_SET";
    case VK_EVENT_RESET:
        return "VK_EVENT_RESET";
    case VK_INCOMPLETE:
        return "VK_INCOMPLETE";
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED:
        return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:
        return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED:
        return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT:
        return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT:
        return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT:
        return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_TOO_MANY_OBJECTS:
        return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FORMAT_NOT_SUPPORTED:
        return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_FRAGMENTED_POOL:
        return "VK_ERROR_FRAGMENTED_POOL";
    case VK_ERROR_OUT_OF_DATE_KHR:
        return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_SUBOPTIMAL_KHR:
        return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_SURFACE_LOST_KHR:
        return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR:
        return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_ERROR_VALIDATION_FAILED_EXT:
        return "VK_ERROR_VALIDATION_FAILED_EXT";
    default:
        return "VK_UNKNOWN_ERROR";
    }
}

static uint64_t vk_last_device_lost_us;
static int vk_device_lost_restarts;

static uint64_t VK_HighResMicroseconds(void);

static void VK_HandleDeviceLost(const char *what)
{
    if (vk_state.device_lost) {
        return;
    }

    vk_state.device_lost = true;
    const uint64_t now_us = VK_HighResMicroseconds();
    const bool rapid_repeat = (vk_device_lost_restarts > 0 &&
                               now_us >= vk_last_device_lost_us &&
                               (now_us - vk_last_device_lost_us) < 30000000ULL);
    vk_last_device_lost_us = now_us;

    if (rapid_repeat) {
        Com_EPrintf("Vulkan: VK_ERROR_DEVICE_LOST during %s within recovery cooldown; "
                    "falling back to OpenGL.\n",
                    what ? what : "frame");
        Cvar_Set("r_renderer", "opengl");
    } else {
        vk_device_lost_restarts++;
        Com_EPrintf("Vulkan: VK_ERROR_DEVICE_LOST during %s; scheduling Vulkan context reinit.\n",
                    what ? what : "frame");
    }

    if (!vk_state.device_lost_recovery_queued) {
        vk_state.device_lost_recovery_queued = true;
        Cbuf_AddText(&cmd_buffer, "vid_restart force\n");
    }
}

static bool VK_Check(VkResult result, const char *what)
{
    if (result == VK_SUCCESS) {
        return true;
    }

    if (result == VK_ERROR_DEVICE_LOST) {
        VK_HandleDeviceLost(what);
    } else if (result == VK_ERROR_SURFACE_LOST_KHR) {
        vk_state.surface_lost = true;
        vk_state.swapchain_dirty = true;
    }

    Com_SetLastError(va("Vulkan %s failed: %s", what, VK_ResultString(result)));
    return false;
}

static bool VK_ArrayBytes(size_t count, size_t item_size, size_t *out_size,
                          const char *what)
{
    if (!out_size) {
        Com_SetLastError("Vulkan: invalid allocation size output");
        return false;
    }

    if (item_size && count > SIZE_MAX / item_size) {
        Com_SetLastError(va("Vulkan: %s allocation size overflow", what));
        return false;
    }

    *out_size = count * item_size;
    return true;
}

static bool VK_ImageBytes(uint32_t width, uint32_t height, size_t bytes_per_pixel,
                          size_t *out_size, const char *what)
{
    if (!width || !height || !bytes_per_pixel) {
        Com_SetLastError(va("Vulkan: %s has zero dimensions", what));
        return false;
    }

    size_t pixel_count = 0;
    if (!VK_ArrayBytes((size_t)width, (size_t)height, &pixel_count, what)) {
        return false;
    }

    return VK_ArrayBytes(pixel_count, bytes_per_pixel, out_size, what);
}

static void *VK_AllocArray(size_t count, size_t item_size, const char *what)
{
    size_t bytes = 0;
    if (!VK_ArrayBytes(count, item_size, &bytes, what)) {
        return NULL;
    }

    void *memory = Z_TagMallocz(bytes, TAG_RENDERER);
    if (!memory) {
        Com_SetLastError(va("Vulkan: out of memory for %s", what));
        return NULL;
    }

    return memory;
}

static uint32_t VK_ClampU32(uint32_t value, uint32_t min_value, uint32_t max_value)
{
    if (value < min_value)
        return min_value;
    if (value > max_value)
        return max_value;
    return value;
}

static uint32_t VK_FindMemoryType(VkPhysicalDevice physical_device, uint32_t type_filter,
                                  VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties mem_props;
    vkGetPhysicalDeviceMemoryProperties(physical_device, &mem_props);

    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
        if ((type_filter & BIT(i)) &&
            (mem_props.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }

    return UINT32_MAX;
}

static bool VK_IsDepthFormatSupported(VkPhysicalDevice device, VkFormat format)
{
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(device, format, &props);
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
}

static bool VK_DepthFormatSupportsSampling(VkPhysicalDevice device, VkFormat format)
{
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(device, format, &props);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (props.optimalTilingFeatures & required) == required;
}

static bool VK_DepthFormatSupportsLiquidCopy(VkPhysicalDevice device, VkFormat format)
{
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(device, format, &props);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    return (props.optimalTilingFeatures & required) == required;
}

static VkFormat VK_ChooseDepthFormat(VkPhysicalDevice device)
{
    // Prefer a combined depth/stencil attachment. Native alias-model outlines
    // use stencil masking just like the OpenGL renderer, while the depth-only
    // format remains a compatibility fallback for unusually limited devices.
    static const VkFormat candidates[] = {
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_D32_SFLOAT,
    };

    for (size_t i = 0; i < q_countof(candidates); ++i) {
        if (VK_IsDepthFormatSupported(device, candidates[i])) {
            return candidates[i];
        }
    }

    return VK_FORMAT_UNDEFINED;
}

static bool VK_DepthFormatHasStencil(VkFormat format)
{
    return format == VK_FORMAT_D24_UNORM_S8_UINT ||
           format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

static const char *VK_SurfaceExtensionForPlatform(vid_native_platform_t platform)
{
    switch (platform) {
#if defined(_WIN32)
    case VID_NATIVE_WIN32:
        return VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
#endif
#if USE_X11
    case VID_NATIVE_X11:
        return VK_KHR_XLIB_SURFACE_EXTENSION_NAME;
#endif
#if USE_WAYLAND
    case VID_NATIVE_WAYLAND:
        return VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
#endif
    case VID_NATIVE_SDL:
    default:
        return NULL;
    }
}

static bool VK_InstanceHasExtension(const VkExtensionProperties *exts, uint32_t ext_count,
                                    const char *name)
{
    for (uint32_t i = 0; i < ext_count; ++i) {
        if (!strcmp(exts[i].extensionName, name))
            return true;
    }

    return false;
}

static bool VK_AddInstanceExtension(const char **extensions, uint32_t capacity, uint32_t *count,
                                    const char *name)
{
    for (uint32_t i = 0; i < *count; ++i) {
        if (!strcmp(extensions[i], name))
            return true;
    }

    if (*count >= capacity) {
        Com_SetLastError("Vulkan: instance extension list overflow");
        return false;
    }

    extensions[*count] = name;
    (*count)++;
    return true;
}

static bool VK_CollectInstanceExtensions(const VkExtensionProperties *exts, uint32_t ext_count,
                                         const char **extensions, uint32_t capacity,
                                         uint32_t *out_count,
                                         VkInstanceCreateFlags *out_flags)
{
    uint32_t enabled_count = 0;
    VkInstanceCreateFlags create_flags = 0;

#if USE_SDL
    if (vk_state.native_window.platform == VID_NATIVE_SDL) {
        Uint32 sdl_ext_count = 0;
        const char *const *sdl_exts = SDL_Vulkan_GetInstanceExtensions(&sdl_ext_count);
        if (!sdl_exts || !sdl_ext_count) {
            const char *error = SDL_GetError();
            Com_SetLastError(error && *error
                                 ? va("Vulkan: SDL failed to report instance extensions: %s", error)
                                 : "Vulkan: SDL failed to report instance extensions");
            return false;
        }

        for (Uint32 i = 0; i < sdl_ext_count; ++i) {
            const char *ext = sdl_exts[i];
            if (!VK_InstanceHasExtension(exts, ext_count, ext)) {
                Com_SetLastError(va("Vulkan: required SDL instance extension missing: %s", ext));
                return false;
            }
            if (!VK_AddInstanceExtension(extensions, capacity, &enabled_count, ext))
                return false;
        }
    } else
#endif
    {
        const char *surface_ext = VK_SurfaceExtensionForPlatform(vk_state.native_window.platform);
        if (!surface_ext) {
            Com_SetLastError("Vulkan: unsupported video driver for surface creation");
            return false;
        }

        if (!VK_InstanceHasExtension(exts, ext_count, VK_KHR_SURFACE_EXTENSION_NAME) ||
            !VK_InstanceHasExtension(exts, ext_count, surface_ext)) {
            Com_SetLastError("Vulkan: required instance extensions missing");
            return false;
        }

        if (!VK_AddInstanceExtension(extensions, capacity, &enabled_count,
                                     VK_KHR_SURFACE_EXTENSION_NAME) ||
            !VK_AddInstanceExtension(extensions, capacity, &enabled_count, surface_ext)) {
            return false;
        }
    }

    if (VK_InstanceHasExtension(exts, ext_count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        if (!VK_AddInstanceExtension(extensions, capacity, &enabled_count,
                                     VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
            return false;
        }
        create_flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }

    // VK_KHR_portability_subset on Vulkan 1.0 (e.g. MoltenVK on macOS) depends
    // on VK_KHR_get_physical_device_properties2 at instance creation time.
    if (VK_InstanceHasExtension(exts, ext_count, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME)) {
        if (!VK_AddInstanceExtension(extensions, capacity, &enabled_count,
                                     VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME)) {
            return false;
        }
    }

#ifdef VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME
    vk_state.ctx.swapchain_colorspace_supported = false;
    if (VK_InstanceHasExtension(exts, ext_count, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) {
        if (VK_AddInstanceExtension(extensions, capacity, &enabled_count,
                                    VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) {
            vk_state.ctx.swapchain_colorspace_supported = true;
        }
    }
#endif

#ifdef VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME
    vk_state.ctx.surface_capabilities2_supported = false;
    if (VK_InstanceHasExtension(exts, ext_count, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) {
        if (VK_AddInstanceExtension(extensions, capacity, &enabled_count,
                                    VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) {
            vk_state.ctx.surface_capabilities2_supported = true;
        }
    }
#endif

#if defined(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) && defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
    vk_state.ctx.surface_maintenance1_supported = false;
    if (vk_state.ctx.surface_capabilities2_supported &&
        VK_InstanceHasExtension(exts, ext_count, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)) {
        if (VK_AddInstanceExtension(extensions, capacity, &enabled_count,
                                    VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)) {
            vk_state.ctx.surface_maintenance1_supported = true;
        }
    }
#endif

    *out_count = enabled_count;
    *out_flags = create_flags;
    return true;
}

static void VK_DestroySurfaceHandle(vk_context_t *ctx)
{
    if (!ctx->instance || !ctx->surface)
        return;

#if USE_SDL
    if (vk_state.native_window.platform == VID_NATIVE_SDL)
        SDL_Vulkan_DestroySurface(ctx->instance, ctx->surface, NULL);
    else
#endif
        vkDestroySurfaceKHR(ctx->instance, ctx->surface, NULL);

    ctx->surface = VK_NULL_HANDLE;
}

static bool VK_QueryNativeWindow(vid_native_window_t *out)
{
    if (!out) {
        Com_SetLastError("Vulkan: native window buffer missing");
        return false;
    }

    if (!vid || !vid->get_native_window) {
        Com_SetLastError("Vulkan: video driver does not expose native window handles");
        return false;
    }

    memset(out, 0, sizeof(*out));
    if (!vid->get_native_window(out)) {
        Com_SetLastError("Vulkan: video driver failed to provide native window handles");
        return false;
    }

    return true;
}

static bool VK_CreateInstance(void)
{
    uint32_t ext_count = 0;
    VkResult result = vkEnumerateInstanceExtensionProperties(NULL, &ext_count, NULL);
    if (result != VK_SUCCESS) {
        return VK_Check(result, "vkEnumerateInstanceExtensionProperties");
    }
    if (ext_count == 0) {
        Com_SetLastError("Vulkan: no instance extensions reported");
        return false;
    }

    VkExtensionProperties *exts = VK_AllocArray(ext_count, sizeof(*exts),
                                                "instance extensions");
    if (!exts) {
        return false;
    }

    result = vkEnumerateInstanceExtensionProperties(NULL, &ext_count, exts);
    if (result != VK_SUCCESS) {
        Z_Free(exts);
        return VK_Check(result, "vkEnumerateInstanceExtensionProperties");
    }

    const char *extensions[16];
    uint32_t enabled_ext_count = 0;
    VkInstanceCreateFlags create_flags = 0;
    bool have_extensions = VK_CollectInstanceExtensions(exts, ext_count, extensions,
                                                        q_countof(extensions), &enabled_ext_count,
                                                        &create_flags);
    Z_Free(exts);
    if (!have_extensions)
        return false;

    uint32_t target_api_version = VK_API_VERSION_1_0;
#ifdef VK_API_VERSION_1_2
    {
        PFN_vkEnumerateInstanceVersion enum_inst_ver =
            (PFN_vkEnumerateInstanceVersion)vkGetInstanceProcAddr(
                NULL, "vkEnumerateInstanceVersion");
        uint32_t loader_version = VK_API_VERSION_1_0;
        if (enum_inst_ver && enum_inst_ver(&loader_version) == VK_SUCCESS &&
            loader_version >= VK_API_VERSION_1_2) {
            target_api_version = VK_API_VERSION_1_2;
        }
    }
#endif
    vk_state.ctx.instance_api_version = target_api_version;

    VkApplicationInfo app_info = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = PRODUCT,
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .pEngineName = "fnTech2",
        .engineVersion = VK_MAKE_VERSION(1, 0, 0),
        .apiVersion = target_api_version,
    };

    VkInstanceCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .flags = create_flags,
        .pApplicationInfo = &app_info,
        .enabledExtensionCount = enabled_ext_count,
        .ppEnabledExtensionNames = extensions,
    };

    if (!VK_Check(vkCreateInstance(&create_info, NULL, &vk_state.ctx.instance),
                  "vkCreateInstance")) {
        return false;
    }

    if (!QVK_LoadInstanceFunctions(vk_state.ctx.instance)) {
        if (qvkDestroyInstance) {
            qvkDestroyInstance(vk_state.ctx.instance, NULL);
        }
        vk_state.ctx.instance = VK_NULL_HANDLE;
        return false;
    }

    return true;
}

static bool VK_CreateSurface(void)
{
    const vid_native_window_t *native = &vk_state.native_window;

    switch (native->platform) {
#if defined(_WIN32)
    case VID_NATIVE_WIN32: {
        if (!vkCreateWin32SurfaceKHR) {
            Com_SetLastError("Vulkan: vkCreateWin32SurfaceKHR entry point unavailable");
            return false;
        }
        VkWin32SurfaceCreateInfoKHR create_info = {
            .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
            .hinstance = (HINSTANCE)native->handle.win32.hinstance,
            .hwnd = (HWND)native->handle.win32.hwnd,
        };
        return VK_Check(vkCreateWin32SurfaceKHR(vk_state.ctx.instance, &create_info, NULL,
                                                &vk_state.ctx.surface),
                        "vkCreateWin32SurfaceKHR");
    }
#endif
#if USE_X11
    case VID_NATIVE_X11: {
        if (!vkCreateXlibSurfaceKHR) {
            Com_SetLastError("Vulkan: vkCreateXlibSurfaceKHR entry point unavailable");
            return false;
        }
        VkXlibSurfaceCreateInfoKHR create_info = {
            .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
            .dpy = (Display *)native->handle.x11.display,
            .window = (Window)native->handle.x11.window,
        };
        return VK_Check(vkCreateXlibSurfaceKHR(vk_state.ctx.instance, &create_info, NULL,
                                               &vk_state.ctx.surface),
                        "vkCreateXlibSurfaceKHR");
    }
#endif
#if USE_WAYLAND
    case VID_NATIVE_WAYLAND: {
        if (!vkCreateWaylandSurfaceKHR) {
            Com_SetLastError("Vulkan: vkCreateWaylandSurfaceKHR entry point unavailable");
            return false;
        }
        VkWaylandSurfaceCreateInfoKHR create_info = {
            .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
            .display = (struct wl_display *)native->handle.wayland.display,
            .surface = (struct wl_surface *)native->handle.wayland.surface,
        };
        return VK_Check(vkCreateWaylandSurfaceKHR(vk_state.ctx.instance, &create_info, NULL,
                                                  &vk_state.ctx.surface),
                        "vkCreateWaylandSurfaceKHR");
    }
#endif
    case VID_NATIVE_SDL:
#if USE_SDL
        if (!SDL_Vulkan_CreateSurface((SDL_Window *)native->handle.sdl.window,
                                      vk_state.ctx.instance, NULL, &vk_state.ctx.surface)) {
            const char *error = SDL_GetError();
            Com_SetLastError(error && *error
                                 ? va("Vulkan: SDL surface creation failed: %s", error)
                                 : "Vulkan: SDL surface creation failed");
            return false;
        }
        return true;
#else
        Com_SetLastError("Vulkan: SDL native window handles are not supported in this build");
        return false;
#endif
    default:
        Com_SetLastError("Vulkan: unsupported video driver for surface creation");
        return false;
    }
}

static VkPhysicalDevice vk_ext_cache_device;
static VkExtensionProperties *vk_ext_cache_props;
static uint32_t vk_ext_cache_count;

static void VK_ClearDeviceExtensionCache(void)
{
    if (vk_ext_cache_props) {
        Z_Free(vk_ext_cache_props);
        vk_ext_cache_props = NULL;
    }
    vk_ext_cache_count = 0;
    vk_ext_cache_device = VK_NULL_HANDLE;
}

static bool VK_DeviceHasExtension(VkPhysicalDevice device, const char *ext)
{
    if (!device || !ext) {
        return false;
    }

    if (device != vk_ext_cache_device || !vk_ext_cache_props) {
        VK_ClearDeviceExtensionCache();
        uint32_t count = 0;
        VkResult result = vkEnumerateDeviceExtensionProperties(device, NULL, &count, NULL);
        if (result != VK_SUCCESS || count == 0) {
            return false;
        }

        VkExtensionProperties *props = VK_AllocArray(count, sizeof(*props),
                                                     "device extensions");
        if (!props) {
            return false;
        }

        result = vkEnumerateDeviceExtensionProperties(device, NULL, &count, props);
        if (result != VK_SUCCESS) {
            Z_Free(props);
            return false;
        }

        vk_ext_cache_device = device;
        vk_ext_cache_props = props;
        vk_ext_cache_count = count;
    }

    for (uint32_t i = 0; i < vk_ext_cache_count; ++i) {
        if (!strcmp(vk_ext_cache_props[i].extensionName, ext)) {
            return true;
        }
    }

    return false;
}

static bool VK_FindQueueFamily(VkPhysicalDevice device, uint32_t *out_index)
{
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, NULL);
    if (!count)
        return false;

    VkQueueFamilyProperties *props = VK_AllocArray(count, sizeof(*props),
                                                   "queue families");
    if (!props) {
        return false;
    }

    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, props);

    bool found = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!(props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            continue;

        VkBool32 present_supported = VK_FALSE;
        VkResult result = vkGetPhysicalDeviceSurfaceSupportKHR(device, i,
                                                               vk_state.ctx.surface,
                                                               &present_supported);
        if (result != VK_SUCCESS) {
            Z_Free(props);
            return VK_Check(result, "vkGetPhysicalDeviceSurfaceSupportKHR");
        }
        if (present_supported) {
            *out_index = i;
            found = true;
            break;
        }
    }

    Z_Free(props);
    return found;
}

static bool VK_SelectPhysicalDevice(void)
{
    uint32_t count = 0;
    VkResult result = vkEnumeratePhysicalDevices(vk_state.ctx.instance, &count, NULL);
    if (result != VK_SUCCESS) {
        return VK_Check(result, "vkEnumeratePhysicalDevices");
    }
    if (count == 0) {
        Com_SetLastError("Vulkan: no physical devices reported");
        return false;
    }

    VkPhysicalDevice *devices = VK_AllocArray(count, sizeof(*devices),
                                              "physical devices");
    if (!devices) {
        return false;
    }

    result = vkEnumeratePhysicalDevices(vk_state.ctx.instance, &count, devices);
    if (result != VK_SUCCESS) {
        Z_Free(devices);
        return VK_Check(result, "vkEnumeratePhysicalDevices");
    }

    VkPhysicalDevice picked = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    int64_t best_score = -1;
    cvar_t *vk_device_cvar = Cvar_Get("r_vk_device", "", CVAR_ARCHIVE | CVAR_REFRESH);
    const char *requested = (vk_device_cvar && vk_device_cvar->string[0])
        ? vk_device_cvar->string : NULL;
    char *endptr = NULL;
    long requested_index = -1;
    if (requested) {
        long parsed = strtol(requested, &endptr, 10);
        if (endptr && endptr != requested && *endptr == '\0' && parsed >= 0) {
            requested_index = parsed;
        }
    }

    for (uint32_t i = 0; i < count; ++i) {
        VkPhysicalDevice device = devices[i];
        if (!VK_DeviceHasExtension(device, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            continue;

        uint32_t family = 0;
        if (!VK_FindQueueFamily(device, &family))
            continue;

        VkPhysicalDeviceProperties cand_props;
        vkGetPhysicalDeviceProperties(device, &cand_props);
        VkPhysicalDeviceMemoryProperties cand_mem;
        vkGetPhysicalDeviceMemoryProperties(device, &cand_mem);

        uint64_t local_vram_mib = 0;
        for (uint32_t h = 0; h < cand_mem.memoryHeapCount; ++h) {
            if (cand_mem.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                local_vram_mib += cand_mem.memoryHeaps[h].size / (1024ULL * 1024ULL);
            }
        }

        if (requested) {
            bool matches = false;
            if (requested_index >= 0) {
                matches = ((long)i == requested_index);
            } else {
                matches = Q_stristr(cand_props.deviceName, requested) != NULL;
            }
            if (matches) {
                picked = device;
                queue_family = family;
                break;
            }
            continue;
        }

        int64_t type_score = 0;
        switch (cand_props.deviceType) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   type_score = 4000000; break;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: type_score = 2000000; break;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    type_score = 1000000; break;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:            type_score = 100000;  break;
        default:                                     type_score = 500000;  break;
        }
        int64_t score = type_score + (int64_t)min(local_vram_mib, (uint64_t)500000);
        if (score > best_score) {
            best_score = score;
            picked = device;
            queue_family = family;
        }
    }

    if (picked == VK_NULL_HANDLE && requested) {
        Com_WPrintf("Vulkan: r_vk_device='%s' matched no compatible GPU; falling back to automatic selection\n",
                    requested);
        for (uint32_t i = 0; i < count; ++i) {
            VkPhysicalDevice device = devices[i];
            if (!VK_DeviceHasExtension(device, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
                continue;
            uint32_t family = 0;
            if (!VK_FindQueueFamily(device, &family))
                continue;
            picked = device;
            queue_family = family;
            break;
        }
    }

    if (picked == VK_NULL_HANDLE) {
        Z_Free(devices);
        Com_SetLastError("Vulkan: no compatible physical device found");
        return false;
    }

    vk_state.ctx.physical_device = picked;
    vk_state.ctx.graphics_queue_family = queue_family;
    vk_state.ctx.compute_supported = false;
    {
        uint32_t qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(picked, &qf_count, NULL);
        if (qf_count > queue_family) {
            VkQueueFamilyProperties *qf_props =
                VK_AllocArray(qf_count, sizeof(*qf_props), "selected queue flags");
            if (qf_props) {
                vkGetPhysicalDeviceQueueFamilyProperties(picked, &qf_count, qf_props);
                vk_state.ctx.compute_supported =
                    (qf_props[queue_family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
                Z_Free(qf_props);
            }
        }
    }

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(picked, &props);
    Q_strlcpy(vk_state.ctx.device_name, props.deviceName,
              sizeof(vk_state.ctx.device_name));
    vk_state.ctx.vendor_id = props.vendorID;
    vk_state.ctx.device_type = props.deviceType;
    vk_state.ctx.api_version = props.apiVersion;
    vk_state.ctx.max_texture_size = props.limits.maxImageDimension2D;
    vk_state.ctx.max_framebuffer_width =
        min(props.limits.maxImageDimension2D, props.limits.maxFramebufferWidth);
    vk_state.ctx.max_framebuffer_height =
        min(props.limits.maxImageDimension2D, props.limits.maxFramebufferHeight);
    vk_state.ctx.max_ubo_bytes = props.limits.maxUniformBufferRange;
    vk_state.ctx.max_ssbo_bytes = props.limits.maxStorageBufferRange;
    {
        VkPhysicalDeviceMemoryProperties picked_mem;
        vkGetPhysicalDeviceMemoryProperties(picked, &picked_mem);
        uint64_t picked_vram_mib = 0;
        for (uint32_t h = 0; h < picked_mem.memoryHeapCount; ++h) {
            if (picked_mem.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                picked_vram_mib += picked_mem.memoryHeaps[h].size / (1024ULL * 1024ULL);
            }
        }
        vk_state.ctx.local_vram_mib = (uint32_t)min(picked_vram_mib, (uint64_t)UINT32_MAX);
        vk_state.ctx.vram_budget_mib = vk_state.ctx.local_vram_mib;

        PFN_vkGetPhysicalDeviceMemoryProperties2KHR get_mem2 =
            (PFN_vkGetPhysicalDeviceMemoryProperties2KHR)vkGetInstanceProcAddr(
                vk_state.ctx.instance, "vkGetPhysicalDeviceMemoryProperties2KHR");
        vk_state.ctx.get_phys_mem_props2 = get_mem2;
        vk_state.ctx.memory_budget_supported =
            get_mem2 != NULL &&
            VK_DeviceHasExtension(picked, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
        if (vk_state.ctx.memory_budget_supported) {
            VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT,
            };
            VkPhysicalDeviceMemoryProperties2KHR mem2 = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2_KHR,
                .pNext = &budget,
            };
            get_mem2(picked, &mem2);
            uint64_t budget_mib = 0;
            for (uint32_t h = 0; h < mem2.memoryProperties.memoryHeapCount; ++h) {
                if (mem2.memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                    budget_mib += budget.heapBudget[h] / (1024ULL * 1024ULL);
                }
            }
            if (budget_mib > 0) {
                vk_state.ctx.vram_budget_mib = (uint32_t)min(budget_mib, (uint64_t)UINT32_MAX);
            }
        }
    }
    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(picked, &features);
    vk_state.ctx.sampler_anisotropy_supported =
        features.samplerAnisotropy == VK_TRUE;
    vk_state.ctx.max_sampler_anisotropy =
        vk_state.ctx.sampler_anisotropy_supported
            ? max(props.limits.maxSamplerAnisotropy, 1.0f) : 1.0f;
    // Vulkan requires both capabilities to reproduce OpenGL's alias-model
    // cel pass (front-face polygon-line rendering with a variable line
    // width). Record the device limits as well so entity submission can
    // clamp the dynamic state before recording a draw.
    vk_state.ctx.celshading_supported =
        features.fillModeNonSolid == VK_TRUE && features.wideLines == VK_TRUE;
    vk_state.ctx.independent_blend_supported =
        features.independentBlend == VK_TRUE;
    vk_state.ctx.bc_compression_supported =
        features.textureCompressionBC == VK_TRUE;
    vk_state.ctx.multi_draw_indirect_supported =
        features.multiDrawIndirect == VK_TRUE;
    vk_state.ctx.draw_indirect_first_instance_supported =
        features.drawIndirectFirstInstance == VK_TRUE;
    vk_state.ctx.sampled_image_dynamic_indexing_supported =
        features.shaderSampledImageArrayDynamicIndexing == VK_TRUE;
    vk_state.ctx.min_line_width = props.limits.lineWidthRange[0];
    vk_state.ctx.max_line_width = props.limits.lineWidthRange[1];
    vk_state.ctx.scene_sample_counts =
        props.limits.framebufferColorSampleCounts &
        props.limits.framebufferDepthSampleCounts;
    vk_state.ctx.scene_samples = VK_SAMPLE_COUNT_1_BIT;
    Com_Printf("Vulkan device: %s\n", props.deviceName);

    Z_Free(devices);
    return true;
}

static void VK_InitPipelineCache(vk_context_t *ctx);
static void VK_UpdateHwCaps(void);
static cvar_t *vk_render_tier;
static cvar_t *vk_mt_record;
static cvar_t *vk_dynamic_rendering;
static cvar_t *vk_r_present_wait;
static cvar_t *vk_r_low_latency;

static void VK_RenderTierChanged(cvar_t *self)
{
    (void)self;
    VK_UpdateHwCaps();
}

bool VK_IsMtRecordEnabled(void)
{
    return vk_mt_record && vk_mt_record->integer != 0 && Jobs_IsThreaded();
}

static bool VK_CreateDevice(void)
{
    float queue_priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = vk_state.ctx.graphics_queue_family,
        .queueCount = 1,
        .pQueuePriorities = &queue_priority,
    };

    const char *extensions[40] = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    };
    uint32_t enabled_ext_count = 1;

    if (VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME)) {
        extensions[enabled_ext_count++] = VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME;
    }

    const bool has_renderpass2 = VK_DeviceHasExtension(
        vk_state.ctx.physical_device,
        VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
    const bool has_depth_stencil_resolve = VK_DeviceHasExtension(
        vk_state.ctx.physical_device,
        VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
    const bool has_multiview = VK_DeviceHasExtension(
        vk_state.ctx.physical_device,
        VK_KHR_MULTIVIEW_EXTENSION_NAME);
    const bool has_maintenance2 = VK_DeviceHasExtension(
        vk_state.ctx.physical_device,
        VK_KHR_MAINTENANCE2_EXTENSION_NAME);
    if (has_renderpass2 && has_depth_stencil_resolve && has_multiview && has_maintenance2) {
        extensions[enabled_ext_count++] = VK_KHR_MULTIVIEW_EXTENSION_NAME;
        extensions[enabled_ext_count++] = VK_KHR_MAINTENANCE2_EXTENSION_NAME;
        extensions[enabled_ext_count++] = VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME;
        extensions[enabled_ext_count++] = VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME;
        vk_state.ctx.depth_stencil_resolve_supported = true;
    } else {
        vk_state.ctx.depth_stencil_resolve_supported = false;
    }

    /* Probe optional Tier 3 extensions cleanly through vkGetPhysicalDeviceFeatures2KHR */
    PFN_vkGetPhysicalDeviceFeatures2KHR get_feat2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(
            vk_state.ctx.instance, "vkGetPhysicalDeviceFeatures2KHR");

    VkPhysicalDeviceDescriptorIndexingFeaturesEXT desc_idx_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES_EXT,
    };
    VkPhysicalDeviceDynamicRenderingFeaturesKHR dyn_rend_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR,
    };
#ifdef VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT swapchain_maint1_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT,
    };
#endif
#if defined(VK_KHR_PRESENT_ID_EXTENSION_NAME) && defined(VK_KHR_PRESENT_WAIT_EXTENSION_NAME)
    VkPhysicalDevicePresentIdFeaturesKHR present_id_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR,
    };
    VkPhysicalDevicePresentWaitFeaturesKHR present_wait_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR,
    };
#endif
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    VkPhysicalDeviceBufferDeviceAddressFeaturesKHR bda_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR,
    };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
    };
    VkPhysicalDeviceRayQueryFeaturesKHR rq_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
    };
#endif
    void *device_pnext = NULL;

    vk_state.ctx.descriptor_indexing_supported = false;
    vk_state.ctx.descriptor_indexing_update_after_bind_supported = false;
    vk_state.ctx.max_bindless_sampled_images = 0;
    vk_state.ctx.buffer_device_address_supported = false;
    vk_state.ctx.rt_acceleration_structure_supported = false;
    vk_state.ctx.rt_ray_query_supported = false;
    vk_state.ctx.rt_compute_supported = false;
    vk_state.ctx.rt_min_scratch_alignment = 256u;
    vk_state.ctx.rt_max_primitive_count = 0;
    vk_state.ctx.rt_max_instance_count = 0;
    vk_state.ctx.dynamic_rendering_supported = false;
    vk_state.ctx.draw_indirect_count_supported = false;
    vk_state.ctx.swapchain_maintenance1_supported = false;
    vk_state.ctx.present_id_supported = false;
    vk_state.ctx.present_wait_supported = false;

    if (VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME)) {
        extensions[enabled_ext_count++] = VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME;
        vk_state.ctx.draw_indirect_count_supported = true;
    }

#ifdef VK_EXT_HDR_METADATA_EXTENSION_NAME
    vk_state.ctx.hdr_metadata_supported = false;
    if (VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_EXT_HDR_METADATA_EXTENSION_NAME) &&
        enabled_ext_count < q_countof(extensions)) {
        extensions[enabled_ext_count++] = VK_EXT_HDR_METADATA_EXTENSION_NAME;
        vk_state.ctx.hdr_metadata_supported = true;
    }
#endif

    if (get_feat2 &&
        VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_KHR_MAINTENANCE3_EXTENSION_NAME) &&
        VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME)) {
        VkPhysicalDeviceDescriptorIndexingFeaturesEXT queried = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES_EXT,
        };
        VkPhysicalDeviceFeatures2KHR feat2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR,
            .pNext = &queried,
        };
        get_feat2(vk_state.ctx.physical_device, &feat2);
        if (queried.descriptorBindingPartiallyBound &&
            queried.runtimeDescriptorArray &&
            queried.shaderSampledImageArrayNonUniformIndexing) {
            extensions[enabled_ext_count++] = VK_KHR_MAINTENANCE3_EXTENSION_NAME;
            extensions[enabled_ext_count++] = VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME;
            desc_idx_features.descriptorBindingPartiallyBound = VK_TRUE;
            desc_idx_features.runtimeDescriptorArray = VK_TRUE;
            desc_idx_features.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
            if (queried.descriptorBindingSampledImageUpdateAfterBind) {
                desc_idx_features.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
                vk_state.ctx.descriptor_indexing_update_after_bind_supported = true;
            }
            desc_idx_features.pNext = device_pnext;
            device_pnext = &desc_idx_features;
            vk_state.ctx.descriptor_indexing_supported = true;

            VkPhysicalDeviceProperties base_props;
            vkGetPhysicalDeviceProperties(vk_state.ctx.physical_device, &base_props);
            uint32_t max_samplers = base_props.limits.maxPerStageDescriptorSamplers;
            uint32_t max_images = base_props.limits.maxPerStageDescriptorSampledImages;
            uint32_t max_res = base_props.limits.maxPerStageResources;
            if (vk_state.ctx.descriptor_indexing_update_after_bind_supported) {
                PFN_vkGetPhysicalDeviceProperties2KHR get_props2 =
                    (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(
                        vk_state.ctx.instance, "vkGetPhysicalDeviceProperties2KHR");
                if (get_props2) {
                    VkPhysicalDeviceDescriptorIndexingPropertiesEXT di_props = {
                        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES_EXT,
                    };
                    VkPhysicalDeviceProperties2KHR props2 = {
                        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2_KHR,
                        .pNext = &di_props,
                    };
                    get_props2(vk_state.ctx.physical_device, &props2);
                    max_samplers = di_props.maxPerStageDescriptorUpdateAfterBindSamplers;
                    max_images = di_props.maxPerStageDescriptorUpdateAfterBindSampledImages;
                    max_res = di_props.maxPerStageUpdateAfterBindResources;
                }
            }
            uint32_t lim = max_samplers;
            if (max_images < lim) lim = max_images;
            if (max_res < lim) lim = max_res;
            vk_state.ctx.max_bindless_sampled_images = lim;
        }
    }

    if (get_feat2 && vk_state.ctx.depth_stencil_resolve_supported &&
        VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) {
        VkPhysicalDeviceDynamicRenderingFeaturesKHR queried = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR,
        };
        VkPhysicalDeviceFeatures2KHR feat2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR,
            .pNext = &queried,
        };
        get_feat2(vk_state.ctx.physical_device, &feat2);
        if (queried.dynamicRendering) {
            extensions[enabled_ext_count++] = VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME;
            dyn_rend_features.dynamicRendering = VK_TRUE;
            dyn_rend_features.pNext = device_pnext;
            device_pnext = &dyn_rend_features;
            vk_state.ctx.dynamic_rendering_supported = true;
        }
    }

#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) && defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
    if (get_feat2 && vk_state.ctx.surface_maintenance1_supported &&
        VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) &&
        enabled_ext_count < q_countof(extensions)) {
        VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT queried = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT,
        };
        VkPhysicalDeviceFeatures2KHR feat2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR,
            .pNext = &queried,
        };
        get_feat2(vk_state.ctx.physical_device, &feat2);
        if (queried.swapchainMaintenance1) {
            extensions[enabled_ext_count++] = VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;
            swapchain_maint1_features.swapchainMaintenance1 = VK_TRUE;
            swapchain_maint1_features.pNext = device_pnext;
            device_pnext = &swapchain_maint1_features;
            vk_state.ctx.swapchain_maintenance1_supported = true;
        }
    }
#endif

#if defined(VK_KHR_PRESENT_ID_EXTENSION_NAME) && defined(VK_KHR_PRESENT_WAIT_EXTENSION_NAME)
    if (get_feat2 &&
        VK_DeviceHasExtension(vk_state.ctx.physical_device, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
        VK_DeviceHasExtension(vk_state.ctx.physical_device, VK_KHR_PRESENT_WAIT_EXTENSION_NAME) &&
        enabled_ext_count + 2u <= q_countof(extensions)) {
        VkPhysicalDevicePresentWaitFeaturesKHR queried_wait = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR,
        };
        VkPhysicalDevicePresentIdFeaturesKHR queried_id = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR,
            .pNext = &queried_wait,
        };
        VkPhysicalDeviceFeatures2KHR feat2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR,
            .pNext = &queried_id,
        };
        get_feat2(vk_state.ctx.physical_device, &feat2);
        if (queried_id.presentId && queried_wait.presentWait) {
            extensions[enabled_ext_count++] = VK_KHR_PRESENT_ID_EXTENSION_NAME;
            extensions[enabled_ext_count++] = VK_KHR_PRESENT_WAIT_EXTENSION_NAME;
            present_id_features.presentId = VK_TRUE;
            present_id_features.pNext = device_pnext;
            device_pnext = &present_id_features;
            present_wait_features.presentWait = VK_TRUE;
            present_wait_features.pNext = device_pnext;
            device_pnext = &present_wait_features;
            vk_state.ctx.present_id_supported = true;
            vk_state.ctx.present_wait_supported = true;
        }
    }
#endif

#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    vk_state.ctx.full_screen_exclusive_supported = false;
    if (vk_state.ctx.surface_capabilities2_supported &&
        VK_DeviceHasExtension(vk_state.ctx.physical_device,
                              VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME) &&
        enabled_ext_count < q_countof(extensions)) {
        extensions[enabled_ext_count++] = VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME;
        vk_state.ctx.full_screen_exclusive_supported = true;
    }
#endif

    /* Probe optional Vulkan Ray Tracing (VK_KHR_acceleration_structure + VK_KHR_ray_query)
     * and compute-shader SAH BVH fallback capability (requires Vulkan 1.2 + descriptor indexing).
     * Enabling these device extensions allocates zero GPU memory until r_lighting_mode
     * enters rt_hybrid or rt_full, enabling live mode switching without vid_restart. */
#ifdef VK_API_VERSION_1_2
    {
        VkFormatProperties rt_fmt_props;
        vkGetPhysicalDeviceFormatProperties(vk_state.ctx.physical_device,
                                            VK_FORMAT_R16G16B16A16_SFLOAT,
                                            &rt_fmt_props);
        const bool rt_rgba16f_storage =
            (rt_fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0 &&
            (rt_fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0 &&
            (rt_fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) != 0;
        if (vk_state.ctx.instance_api_version >= VK_API_VERSION_1_2 &&
            vk_state.ctx.api_version >= VK_API_VERSION_1_2 &&
            vk_state.ctx.compute_supported &&
            vk_state.ctx.descriptor_indexing_supported &&
            vk_state.ctx.max_bindless_sampled_images >= 2064u &&
            rt_rgba16f_storage) {
            vk_state.ctx.rt_compute_supported = true;

#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
            if (get_feat2 &&
                VK_DeviceHasExtension(vk_state.ctx.physical_device,
                                      VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
                VK_DeviceHasExtension(vk_state.ctx.physical_device,
                                      VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                VK_DeviceHasExtension(vk_state.ctx.physical_device,
                                      VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
                enabled_ext_count + 5u <= q_countof(extensions)) {
                VkPhysicalDeviceRayQueryFeaturesKHR q_rq = {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
                };
                VkPhysicalDeviceAccelerationStructureFeaturesKHR q_as = {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
                    .pNext = &q_rq,
                };
                VkPhysicalDeviceBufferDeviceAddressFeaturesKHR q_bda = {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR,
                    .pNext = &q_as,
                };
                VkPhysicalDeviceFeatures2KHR feat2 = {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR,
                    .pNext = &q_bda,
                };
                get_feat2(vk_state.ctx.physical_device, &feat2);
                if (q_bda.bufferDeviceAddress && q_as.accelerationStructure && q_rq.rayQuery) {
                    extensions[enabled_ext_count++] = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
                    extensions[enabled_ext_count++] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
                    extensions[enabled_ext_count++] = VK_KHR_RAY_QUERY_EXTENSION_NAME;
#ifdef VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME
                    if (VK_DeviceHasExtension(vk_state.ctx.physical_device,
                                              VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME)) {
                        extensions[enabled_ext_count++] = VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME;
                    }
#endif
                    bda_features.bufferDeviceAddress = VK_TRUE;
                    bda_features.pNext = device_pnext;
                    device_pnext = &bda_features;

                    as_features.accelerationStructure = VK_TRUE;
                    as_features.pNext = device_pnext;
                    device_pnext = &as_features;

                    rq_features.rayQuery = VK_TRUE;
                    rq_features.pNext = device_pnext;
                    device_pnext = &rq_features;

                    vk_state.ctx.buffer_device_address_supported = true;
                    vk_state.ctx.rt_acceleration_structure_supported = true;
                    vk_state.ctx.rt_ray_query_supported = true;

                    PFN_vkGetPhysicalDeviceProperties2KHR get_props2 =
                        (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(
                            vk_state.ctx.instance, "vkGetPhysicalDeviceProperties2KHR");
                    if (get_props2) {
                        VkPhysicalDeviceAccelerationStructurePropertiesKHR as_props = {
                            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR,
                        };
                        VkPhysicalDeviceProperties2KHR props2 = {
                            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2_KHR,
                            .pNext = &as_props,
                        };
                        get_props2(vk_state.ctx.physical_device, &props2);
                        if (as_props.minAccelerationStructureScratchOffsetAlignment > 0u) {
                            vk_state.ctx.rt_min_scratch_alignment =
                                as_props.minAccelerationStructureScratchOffsetAlignment;
                        }
                        vk_state.ctx.rt_max_primitive_count = as_props.maxPrimitiveCount;
                        vk_state.ctx.rt_max_instance_count = as_props.maxInstanceCount;
                    }
                }
            }
#endif
        }
    }
#endif

    VkPhysicalDeviceFeatures enabled_features = { 0 };
    if (vk_state.ctx.sampler_anisotropy_supported) {
        enabled_features.samplerAnisotropy = VK_TRUE;
    }
    if (vk_state.ctx.celshading_supported) {
        enabled_features.fillModeNonSolid = VK_TRUE;
        enabled_features.wideLines = VK_TRUE;
    }
    if (vk_state.ctx.independent_blend_supported) {
        enabled_features.independentBlend = VK_TRUE;
    }
    if (vk_state.ctx.bc_compression_supported) {
        enabled_features.textureCompressionBC = VK_TRUE;
    }
    if (vk_state.ctx.multi_draw_indirect_supported) {
        enabled_features.multiDrawIndirect = VK_TRUE;
    }
    if (vk_state.ctx.draw_indirect_first_instance_supported) {
        enabled_features.drawIndirectFirstInstance = VK_TRUE;
    }
    if (vk_state.ctx.sampled_image_dynamic_indexing_supported) {
        enabled_features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    }

    VkDeviceCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = device_pnext,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = enabled_ext_count,
        .ppEnabledExtensionNames = extensions,
        .pEnabledFeatures = &enabled_features,
    };

    if (!VK_Check(vkCreateDevice(vk_state.ctx.physical_device, &create_info, NULL,
                                 &vk_state.ctx.device),
                  "vkCreateDevice")) {
        return false;
    }

    if (!QVK_LoadDeviceFunctions(vk_state.ctx.instance, vk_state.ctx.device)) {
        if (qvkDestroyDevice) {
            qvkDestroyDevice(vk_state.ctx.device, NULL);
        }
        vk_state.ctx.device = VK_NULL_HANDLE;
        return false;
    }

    vkGetDeviceQueue(vk_state.ctx.device, vk_state.ctx.graphics_queue_family, 0,
                     &vk_state.ctx.graphics_queue);

    if (vk_state.ctx.depth_stencil_resolve_supported) {
        vk_state.ctx.create_render_pass2 =
            (PFN_vkCreateRenderPass2KHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkCreateRenderPass2KHR");
        if (!vk_state.ctx.create_render_pass2) {
            Com_WPrintf("Vulkan: renderpass2 entry point unavailable; native MSAA disabled.\n");
            vk_state.ctx.depth_stencil_resolve_supported = false;
        }
    }
    if (vk_state.ctx.draw_indirect_count_supported) {
        vk_state.ctx.cmd_draw_indexed_indirect_count =
            (PFN_vkCmdDrawIndexedIndirectCountKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkCmdDrawIndexedIndirectCountKHR");
        if (!vk_state.ctx.cmd_draw_indexed_indirect_count) {
            vk_state.ctx.draw_indirect_count_supported = false;
        }
    }
#ifdef VK_EXT_HDR_METADATA_EXTENSION_NAME
    if (vk_state.ctx.hdr_metadata_supported) {
        vk_state.ctx.set_hdr_metadata =
            (PFN_vkSetHdrMetadataEXT)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkSetHdrMetadataEXT");
    }
#endif
#ifdef VK_KHR_PRESENT_WAIT_EXTENSION_NAME
    if (vk_state.ctx.present_wait_supported) {
        vk_state.ctx.wait_for_present =
            (PFN_vkWaitForPresentKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkWaitForPresentKHR");
        if (!vk_state.ctx.wait_for_present) {
            vk_state.ctx.present_wait_supported = false;
        }
    }
#endif
#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    if (vk_state.ctx.full_screen_exclusive_supported) {
        vk_state.ctx.acquire_full_screen_exclusive =
            (PFN_vkAcquireFullScreenExclusiveModeEXT)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkAcquireFullScreenExclusiveModeEXT");
        vk_state.ctx.release_full_screen_exclusive =
            (PFN_vkReleaseFullScreenExclusiveModeEXT)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkReleaseFullScreenExclusiveModeEXT");
        if (!vk_state.ctx.acquire_full_screen_exclusive ||
            !vk_state.ctx.release_full_screen_exclusive) {
            vk_state.ctx.full_screen_exclusive_supported = false;
        }
    }
#endif
    if (vk_state.ctx.dynamic_rendering_supported) {
        vk_state.ctx.cmd_begin_rendering =
            (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkCmdBeginRenderingKHR");
        vk_state.ctx.cmd_end_rendering =
            (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkCmdEndRenderingKHR");
        if (!vk_state.ctx.cmd_begin_rendering || !vk_state.ctx.cmd_end_rendering) {
            vk_state.ctx.dynamic_rendering_supported = false;
        }
    }
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (vk_state.ctx.rt_acceleration_structure_supported &&
        vk_state.ctx.rt_ray_query_supported) {
        vk_state.ctx.get_buffer_device_address =
            (PFN_vkGetBufferDeviceAddressKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkGetBufferDeviceAddressKHR");
        if (!vk_state.ctx.get_buffer_device_address) {
            vk_state.ctx.get_buffer_device_address =
                (PFN_vkGetBufferDeviceAddressKHR)vkGetDeviceProcAddr(
                    vk_state.ctx.device, "vkGetBufferDeviceAddress");
        }
        vk_state.ctx.create_acceleration_structure =
            (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkCreateAccelerationStructureKHR");
        vk_state.ctx.destroy_acceleration_structure =
            (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkDestroyAccelerationStructureKHR");
        vk_state.ctx.get_as_build_sizes =
            (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkGetAccelerationStructureBuildSizesKHR");
        vk_state.ctx.get_as_device_address =
            (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkGetAccelerationStructureDeviceAddressKHR");
        vk_state.ctx.cmd_build_acceleration_structures =
            (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(
                vk_state.ctx.device, "vkCmdBuildAccelerationStructuresKHR");
        if (!vk_state.ctx.get_buffer_device_address ||
            !vk_state.ctx.create_acceleration_structure ||
            !vk_state.ctx.destroy_acceleration_structure ||
            !vk_state.ctx.get_as_build_sizes ||
            !vk_state.ctx.get_as_device_address ||
            !vk_state.ctx.cmd_build_acceleration_structures) {
            Com_WPrintf("Vulkan: ray-query entry points incomplete; hardware RT disabled (compute fallback remains available).\n");
            vk_state.ctx.rt_acceleration_structure_supported = false;
            vk_state.ctx.rt_ray_query_supported = false;
        }
    }
#endif

    if (!VK_Alloc_Init(&vk_state.ctx)) {
        vkDestroyDevice(vk_state.ctx.device, NULL);
        vk_state.ctx.device = VK_NULL_HANDLE;
        return false;
    }
    R_RG_PoolInit(&vk_state.ctx.rg_pool, 32u,
                  (sizeof(void *) <= 4) ? (128ULL * 1024ULL * 1024ULL)
                                        : (512ULL * 1024ULL * 1024ULL));
    VK_InitPipelineCache(&vk_state.ctx);

    return true;
}

static const char *VK_PipelineCacheFilename(void)
{
#if defined(_M_ARM64) || defined(__aarch64__)
    return "vk_pipeline_cache_arm64.bin";
#elif defined(_M_X64) || defined(__x86_64__)
    return "vk_pipeline_cache_x64.bin";
#elif defined(_M_IX86) || defined(__i386__)
    return "vk_pipeline_cache_x86.bin";
#else
    return (sizeof(void *) <= 4) ? "vk_pipeline_cache_32.bin" : "vk_pipeline_cache_64.bin";
#endif
}

static bool VK_BuildPipelineCachePath(char *out, size_t out_size)
{
    const char *fname = VK_PipelineCacheFilename();
    if (FS_Storage_BuildCacheFilePath(fname, out, out_size)) {
        return true;
    }
    const char *dir = (*fs_gamedir) ? fs_gamedir : NULL;
    if (!dir) {
        cvar_t *homedir = Cvar_FindVar("homedir");
        if (homedir && homedir->string && *homedir->string) {
            dir = homedir->string;
        }
    }
    if (!dir || !*dir) {
        return false;
    }
    return Q_snprintf(out, out_size, "%s/%s", dir, fname) < out_size;
}

static void VK_InitPipelineCache(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
    cvar_t *cache_var = Cvar_Get("r_vk_pipeline_cache", "1", CVAR_ARCHIVE);
    if (cache_var && !cache_var->integer) {
        ctx->pipeline_cache = VK_NULL_HANDLE;
        return;
    }

    void *initial_data = NULL;
    size_t initial_size = 0;
    char cache_path[MAX_OSPATH];
    if (VK_BuildPipelineCachePath(cache_path, sizeof(cache_path))) {
        FILE *fp = fopen(cache_path, "rb");
        if (fp) {
            if (fseek(fp, 0, SEEK_END) == 0) {
                long fsize = ftell(fp);
                if (fsize > 0 && fsize <= 64L * 1024L * 1024L &&
                    fseek(fp, 0, SEEK_SET) == 0) {
                    initial_data = malloc((size_t)fsize);
                    if (initial_data) {
                        if (fread(initial_data, 1, (size_t)fsize, fp) == (size_t)fsize) {
                            initial_size = (size_t)fsize;
                        } else {
                            free(initial_data);
                            initial_data = NULL;
                        }
                    }
                }
            }
            fclose(fp);
        }
    }

    VkPipelineCacheCreateInfo cache_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        .initialDataSize = initial_size,
        .pInitialData = initial_data,
    };
    if (vkCreatePipelineCache(ctx->device, &cache_info, NULL,
                              &ctx->pipeline_cache) != VK_SUCCESS) {
        ctx->pipeline_cache = VK_NULL_HANDLE;
        free(initial_data);
    } else {
        if (initial_size) {
            Com_DPrintf("Vulkan: loaded pipeline cache (%zu bytes)\n", initial_size);
        }
        // Keep the loaded cache blob so parallel worker VkPipelineCache handles
        // are seeded from disk on warm launch rather than starting empty.
        ctx->pipeline_cache_seed = initial_data;
        ctx->pipeline_cache_seed_size = initial_size;
        ctx->pipeline_cache_saved_size = initial_size;
    }
}

bool VK_ParallelPipelinesAllowed(const vk_context_t *ctx,
                                 const cvar_t *cvar)
{
    if (!ctx || !Jobs_IsThreaded()) {
        return false;
    }
    if (cvar && cvar->integer <= 0) {
        return false;
    }
    if (cvar && cvar->integer >= 2) {
        return true;
    }
    // 32-bit processes have tight virtual address space; spawning multiple
    // concurrent driver shader compiler threads risks VA exhaustion or driver
    // deadlocks under 32-bit Windows Vulkan ICDs.
    if (sizeof(void *) <= 4) {
        return false;
    }
    // On a warm launch where the on-disk pipeline cache already populated
    // ctx->pipeline_cache, sequential cache lookups against the single already-
    // deserialized cache avoid cloning and merging a multi-megabyte cache blob
    // across every worker thread (which is far slower than direct cache hits).
    if (ctx->pipeline_cache && ctx->pipeline_cache_seed_size > 0) {
        return false;
    }
    // CPU/software Vulkan drivers (e.g. Mesa lavapipe / SwiftShader) spin up a
    // full LLVM JIT compiler instance per worker thread under concurrent
    // vkCreateGraphicsPipelines, causing multi-gigabyte RSS spikes and heavy
    // startup thrashing. Keep compilation single-threaded unless forced (>= 2).
    if (ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU) {
        return false;
    }
#if defined(_WIN32)
    // Intel Windows Vulkan IGC (igc1464.dll) has unsynchronized global compiler
    // state under concurrent vkCreateGraphicsPipelines across worker threads,
    // causing intermittent heap corruption (0xC0000374) / AVs in CIFCreateMain.
    if (ctx->vendor_id == 0x8086u) {
        return false;
    }
#endif
    return true;
}

bool VK_CreateWorkerPipelineCaches(vk_context_t *ctx,
                                   VkPipelineCache *out_caches,
                                   uint32_t count)
{
    if (!ctx || !ctx->device || !out_caches || !count) {
        return false;
    }
    memset(out_caches, 0, (size_t)count * sizeof(*out_caches));

    void *temp_seed = NULL;
    const void *seed_data = ctx->pipeline_cache_seed;
    size_t seed_size = ctx->pipeline_cache_seed_size;
    if (!seed_data && ctx->pipeline_cache) {
        size_t cur_size = 0;
        if (vkGetPipelineCacheData(ctx->device, ctx->pipeline_cache, &cur_size, NULL) == VK_SUCCESS &&
            cur_size > 0 && cur_size <= 64u * 1024u * 1024u) {
            temp_seed = malloc(cur_size);
            if (temp_seed &&
                vkGetPipelineCacheData(ctx->device, ctx->pipeline_cache, &cur_size, temp_seed) == VK_SUCCESS) {
                seed_data = temp_seed;
                seed_size = cur_size;
            }
        }
    }

    VkPipelineCacheCreateInfo cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        .initialDataSize = seed_size,
        .pInitialData = seed_data,
    };
    for (uint32_t c = 0; c < count; ++c) {
        if (vkCreatePipelineCache(ctx->device, &cinfo, NULL, &out_caches[c]) != VK_SUCCESS) {
            out_caches[c] = VK_NULL_HANDLE;
        }
    }
    free(temp_seed);
    return true;
}

void VK_MergeAndDestroyWorkerPipelineCaches(vk_context_t *ctx,
                                            VkPipelineCache *caches,
                                            uint32_t count)
{
    if (!ctx || !ctx->device || !caches || !count) {
        return;
    }
    if (ctx->pipeline_cache) {
        VkPipelineCache merge_list[JOBS_MAX_WORKERS + 1u];
        uint32_t merge_n = 0;
        for (uint32_t c = 0; c < count && merge_n < q_countof(merge_list); ++c) {
            if (caches[c]) {
                merge_list[merge_n++] = caches[c];
            }
        }
        if (merge_n > 0) {
            (void)vkMergePipelineCaches(ctx->device, ctx->pipeline_cache,
                                        merge_n, merge_list);
        }
    }
    for (uint32_t c = 0; c < count; ++c) {
        if (caches[c]) {
            vkDestroyPipelineCache(ctx->device, caches[c], NULL);
            caches[c] = VK_NULL_HANDLE;
        }
    }
}

void VK_FlushPipelineCacheIfGrown(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->pipeline_cache) {
        return;
    }

    char cache_path[MAX_OSPATH];
    size_t data_size = 0;
    if (!VK_BuildPipelineCachePath(cache_path, sizeof(cache_path)) ||
        vkGetPipelineCacheData(ctx->device, ctx->pipeline_cache, &data_size, NULL) != VK_SUCCESS ||
        data_size == 0 || data_size > 64u * 1024u * 1024u) {
        return;
    }
    if (data_size == ctx->pipeline_cache_saved_size) {
        return;
    }

    void *data = malloc(data_size);
    if (!data) {
        return;
    }
    if (vkGetPipelineCacheData(ctx->device, ctx->pipeline_cache, &data_size, data) == VK_SUCCESS) {
        FS_CreatePath(cache_path);
        char tmp_path[MAX_OSPATH];
        bool written = false;
        if (Q_snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", cache_path) < sizeof(tmp_path)) {
            FILE *fp = fopen(tmp_path, "wb");
            if (fp) {
                written = (fwrite(data, 1, data_size, fp) == data_size);
                if (fclose(fp) != 0) {
                    written = false;
                }
                if (written) {
                    (void)remove(cache_path);
                    if (rename(tmp_path, cache_path) != 0) {
                        (void)remove(tmp_path);
                        written = false;
                    }
                } else {
                    (void)remove(tmp_path);
                }
            }
        }
        if (!written) {
            FILE *fp = fopen(cache_path, "wb");
            if (fp) {
                written = (fwrite(data, 1, data_size, fp) == data_size);
                fclose(fp);
            }
        }
        if (written) {
            ctx->pipeline_cache_saved_size = data_size;
            Com_DPrintf("Vulkan: saved pipeline cache (%zu bytes)\n", data_size);
        }
    }
    free(data);
}

static void VK_SaveAndDestroyPipelineCache(vk_context_t *ctx)
{
    if (!ctx) {
        return;
    }
    free(ctx->pipeline_cache_seed);
    ctx->pipeline_cache_seed = NULL;
    ctx->pipeline_cache_seed_size = 0;
    if (!ctx->device || !ctx->pipeline_cache) {
        return;
    }

    VK_FlushPipelineCacheIfGrown(ctx);

    vkDestroyPipelineCache(ctx->device, ctx->pipeline_cache, NULL);
    ctx->pipeline_cache = VK_NULL_HANDLE;
    ctx->pipeline_cache_saved_size = 0;
}

static bool VK_CreateCommandPool(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        Com_SetLastError("Vulkan: device unavailable for command pool creation");
        return false;
    }

    if (ctx->command_pool) {
        return true;
    }

    VkCommandPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = ctx->graphics_queue_family,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    };

    VkResult result = vkCreateCommandPool(ctx->device, &pool_info, NULL, &ctx->command_pool);
    if (!VK_Check(result, "vkCreateCommandPool")) {
        return false;
    }

    /* Allocate per-frame-in-flight worker secondary command pools & buffers
       for multi-threaded Vulkan secondary command buffer recording (PERF-12). */
    uint32_t worker_pools = Jobs_GetWorkerCount();
    if (worker_pools < 2u) {
        worker_pools = 2u;
    }
    if (worker_pools > VK_MAX_RECORD_WORKERS) {
        worker_pools = VK_MAX_RECORD_WORKERS;
    }
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_frame_context_t *frame = &ctx->frames[f];
        frame->worker_pool_count = 0;
        for (uint32_t w = 0; w < worker_pools; ++w) {
            VkCommandPoolCreateInfo wpool_info = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                .queueFamilyIndex = ctx->graphics_queue_family,
                .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
                         VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            };
            if (vkCreateCommandPool(ctx->device, &wpool_info, NULL,
                                    &frame->worker_cmd_pools[w]) != VK_SUCCESS) {
                break;
            }
            VkCommandBufferAllocateInfo alloc_info = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                .commandPool = frame->worker_cmd_pools[w],
                .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY,
                .commandBufferCount = VK_WORKER_SECONDARY_CMDS_PER_POOL,
            };
            if (vkAllocateCommandBuffers(ctx->device, &alloc_info,
                                         frame->worker_secondary_cmds[w]) != VK_SUCCESS) {
                vkDestroyCommandPool(ctx->device, frame->worker_cmd_pools[w], NULL);
                frame->worker_cmd_pools[w] = VK_NULL_HANDLE;
                break;
            }
            frame->worker_cmd_used[w] = 0;
            frame->worker_pool_count++;
        }
    }
    return true;
}

static VkSurfaceFormatKHR VK_ChooseSurfaceFormat(const VkSurfaceFormatKHR *formats,
                                                 uint32_t count,
                                                 r_hdr_output_mode_t *out_hdr_mode)
{
    if (out_hdr_mode) {
        *out_hdr_mode = R_HDR_OUT_SDR;
    }

    bool os_hdr_enabled = false;
    VID_GetActiveDisplayHdrState(&os_hdr_enabled, NULL, NULL);
    const bool want_hdr = vk_state.ctx.swapchain_colorspace_supported &&
        (VID_ShouldEnableHdrOutput(vk_r_hdrDisplay ? vk_r_hdrDisplay->integer : 0, os_hdr_enabled) ||
         (vk_r_outputBackend && (!Q_stricmp(vk_r_outputBackend->string, "scrgb") ||
                                 !Q_stricmp(vk_r_outputBackend->string, "hdr10"))));
    if (want_hdr) {
        const bool prefer_hdr10 = vk_r_outputBackend &&
            !Q_stricmp(vk_r_outputBackend->string, "hdr10");
        const bool prefer_scrgb = vk_r_outputBackend &&
            !Q_stricmp(vk_r_outputBackend->string, "scrgb");
        for (int pass = 0; pass < 2; ++pass) {
            const bool try_pq = prefer_hdr10 ? (pass == 0) : (pass == 1);
            if (prefer_scrgb && try_pq)
                continue;
            if (prefer_hdr10 && !try_pq)
                continue;
            for (uint32_t i = 0; i < count; ++i) {
#ifdef VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME
                if (!try_pq &&
                    formats[i].format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                    formats[i].colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) {
                    if (out_hdr_mode)
                        *out_hdr_mode = R_HDR_OUT_SCRGB;
                    return formats[i];
                }
                if (try_pq &&
                    formats[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
                    formats[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) {
                    if (out_hdr_mode)
                        *out_hdr_mode = R_HDR_OUT_HDR10_PQ;
                    return formats[i];
                }
#endif
            }
        }
        Com_Printf("Vulkan: OS HDR display surface format unavailable; falling back to SDR.\n");
    }

    if (count == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
        VkSurfaceFormatKHR chosen = {
            .format = VK_FORMAT_B8G8R8A8_UNORM,
            .colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
        };
        return chosen;
    }

    for (uint32_t i = 0; i < count; ++i) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return formats[i];
        }
    }

    for (uint32_t i = 0; i < count; ++i) {
        if (formats[i].format == VK_FORMAT_R8G8B8A8_UNORM &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return formats[i];
        }
    }

    // The native raster shaders currently produce legacy display-referred
    // code values. Prefer an UNORM target even on unusual surfaces; selecting
    // an SRGB image format here would apply a second transfer function.
    for (uint32_t i = 0; i < count; ++i) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM ||
            formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
            return formats[i];
        }
    }

    Com_WPrintf("Vulkan: no compatible UNORM swapchain format; using format %d\n",
                (int)formats[0].format);

    return formats[0];
}

#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) && defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
static VkPresentModeKHR VK_ChoosePresentMode(const VkPresentModeKHR *modes,
                                              uint32_t count, int vsync_mode);

static bool VK_PresentModeMatchesVSync(VkPresentModeKHR mode, int vsync_mode)
{
    if (vsync_mode == 0)
        return mode == VK_PRESENT_MODE_IMMEDIATE_KHR || mode == VK_PRESENT_MODE_MAILBOX_KHR;
    if (vsync_mode < 0)
        return mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR || mode == VK_PRESENT_MODE_FIFO_KHR;
    return mode == VK_PRESENT_MODE_FIFO_KHR;
}
#endif

static void VK_VSyncChanged(cvar_t *self)
{
    if (!self) {
        return;
    }

    int value = Cvar_ClampInteger(self, -1, 1);
    const char *string = value < 0 ? "-1" : (value > 0 ? "1" : "0");
    if (!self->string || strcmp(self->string, string) != 0) {
        Cvar_SetByVar(self, string, FROM_CODE);
    }

    if (vk_state.initialized) {
        vk_context_t *ctx = &vk_state.ctx;
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) && defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
        if (ctx->swapchain_maintenance1_supported && ctx->swapchain.handle &&
            ctx->swapchain.compatible_present_mode_count > 1) {
            VkPresentModeKHR next_mode = VK_ChoosePresentMode(
                ctx->swapchain.compatible_present_modes,
                ctx->swapchain.compatible_present_mode_count,
                value);
            if (VK_PresentModeMatchesVSync(next_mode, value)) {
                if (next_mode != ctx->swapchain.present_mode) {
                    ctx->swapchain.pending_present_mode = next_mode;
                    ctx->swapchain.present_mode_change_pending = true;
                } else {
                    ctx->swapchain.present_mode_change_pending = false;
                }
                return;
            }
        }
#endif
        // Fallback: defer swapchain recreation safely to the next frame boundary.
        vk_state.swapchain_dirty = true;
    }
}

static void VK_RegisterVSyncCvars(void)
{
    vk_gl_swapinterval = Cvar_Get("gl_swapinterval", "1", CVAR_NOARCHIVE);
    vk_r_vsync = Cvar_Get("r_vsync", vk_gl_swapinterval->string,
                          CVAR_ARCHIVE);

    R_CvarSync_Register(vk_r_vsync, vk_gl_swapinterval, VK_VSyncChanged);
    VK_VSyncChanged(vk_r_vsync);
}

static void VK_UnregisterVSyncCvars(void)
{
    R_CvarSync_Unregister(vk_r_vsync, vk_gl_swapinterval);
    vk_gl_swapinterval = NULL;
    vk_r_vsync = NULL;
}

// gl_multisamples remains a command/config compatibility spelling, while the
// Video UI and both native renderers use the shared archived r_multisamples
// cvar. Both carry CVAR_REFRESH because a sample-count change reallocates
// attachments and rebuilds graphics pipelines.
static void VK_MultisampleChanged(cvar_t *self)
{
    if (!self) {
        return;
    }

    const int value = Cvar_ClampInteger(self, 0, 64);
    const char *string = va("%d", value);
    if (!self->string || strcmp(self->string, string) != 0) {
        Cvar_SetByVar(self, string, FROM_CODE);
    }
}

static void VK_RegisterMultisampleCvars(void)
{
    vk_gl_multisamples = Cvar_Get("gl_multisamples", "0",
                                  CVAR_REFRESH | CVAR_NOARCHIVE);
    vk_r_multisamples = Cvar_Get("r_multisamples",
                                 vk_gl_multisamples->string,
                                 CVAR_ARCHIVE | CVAR_REFRESH);
    R_CvarSync_Register(vk_r_multisamples, vk_gl_multisamples,
                        VK_MultisampleChanged);
}

static void VK_UnregisterMultisampleCvars(void)
{
    R_CvarSync_Unregister(vk_r_multisamples, vk_gl_multisamples);
    vk_gl_multisamples = NULL;
    vk_r_multisamples = NULL;
    R_CvarSync_Unregister(vk_gl_resolution_scale, vk_resolutionscale_fixedscale_w);
    R_CvarSync_Unregister(vk_gl_resolution_scale, vk_resolutionscale_fixedscale_h);
}

static VkPresentModeKHR VK_ChoosePresentMode(const VkPresentModeKHR *modes,
                                              uint32_t count, int vsync_mode)
{
    if (vsync_mode == 0) {
        for (uint32_t i = 0; i < count; ++i) {
            if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) {
                return modes[i];
            }
        }
        for (uint32_t i = 0; i < count; ++i) {
            if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
                return modes[i];
            }
        }
    } else if (vsync_mode < 0) {
        // Adaptive vsync: present immediately if late, otherwise sync to vblank
        for (uint32_t i = 0; i < count; ++i) {
            if (modes[i] == VK_PRESENT_MODE_FIFO_RELAXED_KHR) {
                return modes[i];
            }
        }
    }

    for (uint32_t i = 0; i < count; ++i) {
        if (modes[i] == VK_PRESENT_MODE_FIFO_KHR) {
            return modes[i];
        }
    }

    return VK_PRESENT_MODE_FIFO_KHR;
}

static VkExtent2D VK_ChooseSwapExtent(const VkSurfaceCapabilitiesKHR *caps,
                                      uint32_t width, uint32_t height)
{
    if (caps->currentExtent.width != UINT32_MAX) {
        return caps->currentExtent;
    }

    VkExtent2D extent = {
        .width = VK_ClampU32(width, caps->minImageExtent.width, caps->maxImageExtent.width),
        .height = VK_ClampU32(height, caps->minImageExtent.height, caps->maxImageExtent.height),
    };

    return extent;
}

static int VK_SampleCountValue(VkSampleCountFlagBits samples)
{
    switch (samples) {
    case VK_SAMPLE_COUNT_64_BIT: return 64;
    case VK_SAMPLE_COUNT_32_BIT: return 32;
    case VK_SAMPLE_COUNT_16_BIT: return 16;
    case VK_SAMPLE_COUNT_8_BIT: return 8;
    case VK_SAMPLE_COUNT_4_BIT: return 4;
    case VK_SAMPLE_COUNT_2_BIT: return 2;
    default: return 1;
    }
}

static VkSampleCountFlags VK_ImageSampleCounts(vk_context_t *ctx,
                                               VkFormat format,
                                               VkImageUsageFlags usage)
{
    if (!ctx || !ctx->physical_device || format == VK_FORMAT_UNDEFINED) {
        return 0;
    }

    VkImageFormatProperties properties;
    VkResult result = vkGetPhysicalDeviceImageFormatProperties(
        ctx->physical_device, format, VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, usage, 0, &properties);
    return result == VK_SUCCESS ? properties.sampleCounts : 0;
}

static VkSampleCountFlagBits VK_SelectSceneSamples(vk_context_t *ctx,
                                                    VkFormat color_format,
                                                    VkFormat depth_format)
{
    const int requested = vk_r_multisamples
        ? Cvar_ClampInteger(vk_r_multisamples, 0, 64) : 0;
    VkSampleCountFlagBits selected = VK_SAMPLE_COUNT_1_BIT;

    if (requested >= 2 && ctx && ctx->depth_stencil_resolve_supported &&
        ctx->create_render_pass2) {
        VkSampleCountFlags supported = ctx->scene_sample_counts;
        supported &= VK_ImageSampleCounts(
            ctx, color_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        supported &= VK_ImageSampleCounts(
            ctx, depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
        static const VkSampleCountFlagBits candidates[] = {
            VK_SAMPLE_COUNT_64_BIT,
            VK_SAMPLE_COUNT_32_BIT,
            VK_SAMPLE_COUNT_16_BIT,
            VK_SAMPLE_COUNT_8_BIT,
            VK_SAMPLE_COUNT_4_BIT,
            VK_SAMPLE_COUNT_2_BIT,
        };
        for (uint32_t i = 0; i < q_countof(candidates); ++i) {
            if (VK_SampleCountValue(candidates[i]) <= requested &&
                (supported & candidates[i])) {
                selected = candidates[i];
                break;
            }
        }
    }

    const int actual = VK_SampleCountValue(selected);
    const int actual_cvar = actual >= 2 ? actual : 0;
    if (requested >= 2 && actual == 1 &&
        (!ctx || !ctx->depth_stencil_resolve_supported ||
         !ctx->create_render_pass2)) {
        Com_WPrintf("Vulkan: depth/stencil resolve is unavailable; disabling MSAA.\n");
    } else if (requested >= 2 && requested != actual) {
        Com_WPrintf("Vulkan: clamped requested %dx MSAA to %dx.\n",
                    requested, actual);
    }

    // Keep the shared UI accurate: never leave an unavailable sample count
    // selected after capabilities reduce it to a legal native value.
    if (vk_r_multisamples && requested != actual_cvar) {
        Cvar_SetByVar(vk_r_multisamples, va("%d", actual_cvar), FROM_CODE);
    }
    if (vk_gl_multisamples && requested != actual_cvar) {
        Cvar_SetByVar(vk_gl_multisamples, va("%d", actual_cvar), FROM_CODE);
    }
    return selected;
}

static bool VK_CreateDeviceLocalImage(vk_context_t *ctx,
                                      const VkImageCreateInfo *image_info,
                                      VkImage *out_image,
                                      VkDeviceMemory *out_memory,
                                      const char *what)
{
    if (!ctx || !ctx->device || !image_info || !out_image || !out_memory) {
        Com_SetLastError("Vulkan: invalid device-local image request");
        return false;
    }

    VkResult result = vkCreateImage(ctx->device, image_info, NULL, out_image);
    if (result != VK_SUCCESS) {
        return VK_Check(result, what);
    }

    if (!VK_Alloc_BindImageTracked(ctx, *out_image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   out_memory, what)) {
        vkDestroyImage(ctx->device, *out_image, NULL);
        *out_image = VK_NULL_HANDLE;
        *out_memory = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static VkImageView VK_PresentationDepthView(const vk_frame_context_t *frame)
{
    return frame && frame->presentation_depth_view
        ? frame->presentation_depth_view
        : (frame ? frame->depth_view : VK_NULL_HANDLE);
}

static VkImage VK_SceneDepthAttachmentImage(const vk_context_t *ctx,
                                            const vk_frame_context_t *frame)
{
    return ctx && ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT &&
           !ctx->scene_single_sample_active && frame
        ? frame->msaa_depth_image
        : (frame ? frame->depth_image : VK_NULL_HANDLE);
}

static bool VK_CreateMSAASceneRenderPass(
    vk_context_t *ctx, VkFormat color_format, VkFormat depth_format,
    VkAttachmentLoadOp color_load, VkImageLayout color_initial,
    VkImageLayout color_final, VkAttachmentLoadOp depth_load,
    bool resolve_depth, bool discard_msaa_store,
    VkRenderPass *out_render_pass, const char *what)
{
    if (!ctx || !ctx->create_render_pass2 ||
        ctx->scene_samples == VK_SAMPLE_COUNT_1_BIT || !out_render_pass) {
        Com_SetLastError("Vulkan: native MSAA render-pass request is unavailable");
        return false;
    }

    const VkAttachmentStoreOp msaa_store = discard_msaa_store
        ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    const VkAttachmentStoreOp resolved_depth_store = resolve_depth
        ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;

    VkAttachmentDescription2 attachments[4] = {
        {
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            .format = color_format,
            .samples = ctx->scene_samples,
            .loadOp = color_load,
            .storeOp = msaa_store,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = color_initial,
            .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        },
        {
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            .format = depth_format,
            .samples = ctx->scene_samples,
            .loadOp = depth_load,
            .storeOp = msaa_store,
            .stencilLoadOp = VK_DepthFormatHasStencil(depth_format)
                ? depth_load : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_DepthFormatHasStencil(depth_format)
                ? msaa_store : VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = depth_load == VK_ATTACHMENT_LOAD_OP_LOAD
                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                : VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
        {
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            .format = color_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = color_initial,
            .finalLayout = color_final,
        },
        {
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            .format = depth_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = resolved_depth_store,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_DepthFormatHasStencil(depth_format)
                ? resolved_depth_store : VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
    };
    VkAttachmentReference2 color_ref = {
        .sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
    };
    VkAttachmentReference2 color_resolve_ref = {
        .sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,
        .attachment = 2,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
    };
    VkAttachmentReference2 depth_ref = {
        .sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,
        .attachment = 1,
        .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
            (VK_DepthFormatHasStencil(depth_format)
                ? VK_IMAGE_ASPECT_STENCIL_BIT : 0),
    };
    VkAttachmentReference2 depth_resolve_ref = {
        .sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,
        .attachment = 3,
        .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .aspectMask = depth_ref.aspectMask,
    };
    VkSubpassDescriptionDepthStencilResolve depth_resolve = {
        .sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE,
        // Sample zero is the resolve mode guaranteed by
        // VK_KHR_depth_stencil_resolve and preserves a deterministic depth
        // receiver for DOF, bloom, and the native liquid continuation pass.
        // Depth can be omitted only when none of those consumers is active;
        // colour still resolves normally for native MSAA presentation.
        .depthResolveMode = resolve_depth ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT
                                          : VK_RESOLVE_MODE_NONE,
        .stencilResolveMode = resolve_depth && VK_DepthFormatHasStencil(depth_format)
            ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_NONE,
        .pDepthStencilResolveAttachment = resolve_depth
            ? &depth_resolve_ref : NULL,
    };
    VkSubpassDescription2 subpass = {
        .sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2,
        .pNext = &depth_resolve,
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref,
        .pResolveAttachments = &color_resolve_ref,
        .pDepthStencilAttachment = &depth_ref,
    };
    VkSubpassDependency2 dependencies[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2,
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        },
        {
            .sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2,
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        },
    };
    VkRenderPassCreateInfo2 create_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2,
        .attachmentCount = q_countof(attachments),
        .pAttachments = attachments,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = q_countof(dependencies),
        .pDependencies = dependencies,
    };
    return VK_Check(ctx->create_render_pass2(ctx->device, &create_info, NULL,
                                             out_render_pass), what);
}

static void VK_DestroySceneDepthAndMsaaResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        VK_UI_DestroyExternalImageDescriptor(
            &frame->bloom_depth_descriptor_set);
        // VK_UI can already be shut down during final renderer teardown.
        frame->bloom_depth_descriptor_set = VK_NULL_HANDLE;
        if (frame->liquid_depth_view) {
            vkDestroyImageView(ctx->device, frame->liquid_depth_view, NULL);
            frame->liquid_depth_view = VK_NULL_HANDLE;
        }
        if (frame->liquid_depth_image) {
            VkImage img = frame->liquid_depth_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
            frame->liquid_depth_image = VK_NULL_HANDLE;
        }
        frame->liquid_depth_memory = VK_NULL_HANDLE;
        frame->liquid_depth_initialized = false;
        if (frame->depth_sample_view) {
            vkDestroyImageView(ctx->device, frame->depth_sample_view, NULL);
            frame->depth_sample_view = VK_NULL_HANDLE;
        }
        if (frame->msaa_color_view) {
            vkDestroyImageView(ctx->device, frame->msaa_color_view, NULL);
            frame->msaa_color_view = VK_NULL_HANDLE;
        }
        if (frame->msaa_color_image) {
            VkImage img = frame->msaa_color_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
            frame->msaa_color_image = VK_NULL_HANDLE;
        }
        frame->msaa_color_memory = VK_NULL_HANDLE;
        if (frame->msaa_depth_view) {
            vkDestroyImageView(ctx->device, frame->msaa_depth_view, NULL);
            frame->msaa_depth_view = VK_NULL_HANDLE;
        }
        if (frame->msaa_depth_image) {
            VkImage img = frame->msaa_depth_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
            frame->msaa_depth_image = VK_NULL_HANDLE;
        }
        frame->msaa_depth_memory = VK_NULL_HANDLE;
        if (frame->depth_view) {
            vkDestroyImageView(ctx->device, frame->depth_view, NULL);
            frame->depth_view = VK_NULL_HANDLE;
        }
        if (frame->depth_image) {
            VkImage img = frame->depth_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
            frame->depth_image = VK_NULL_HANDLE;
        }
        frame->depth_memory = VK_NULL_HANDLE;
    }
}

static void VK_SyncFrameLiquidDepthBinding(vk_frame_context_t *frame)
{
    if (!frame || !frame->liquid_depth_view) {
        return;
    }
    if (frame->liquid_scene_descriptor_set) {
        VK_UI_UpdateExternalImageBinding(
            frame->liquid_scene_descriptor_set, 2u,
            frame->liquid_depth_view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
    }
    if (frame->linear_scene_copy_base_descriptor_set) {
        VK_UI_UpdateExternalImageBinding(
            frame->linear_scene_copy_base_descriptor_set, 2u,
            frame->liquid_depth_view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
    }
    if (frame->reflect_scene_descriptor_set) {
        VK_UI_UpdateExternalImageBinding(
            frame->reflect_scene_descriptor_set, 2u,
            frame->liquid_depth_view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
    }
    if (frame->rt_liquid_scene_descriptor_set) {
        VK_UI_UpdateExternalImageBinding(
            frame->rt_liquid_scene_descriptor_set, 2u,
            frame->liquid_depth_view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
    }
    frame->bound_lava_haze_view = VK_NULL_HANDLE;
}

static void VK_SyncLiquidDepthBindings(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        VK_SyncFrameLiquidDepthBinding(&ctx->frames[i]);
    }
}

static bool VK_CreateSceneDepthAndMsaaResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->frame_count ||
        !ctx->scene_extent.width || !ctx->scene_extent.height ||
        ctx->swapchain.depth_format == VK_FORMAT_UNDEFINED) {
        return false;
    }

    const bool scene_multisampled =
        ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT;

    VkImageCreateInfo depth_image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = ctx->swapchain.depth_format,
        .extent = {
            .width = ctx->scene_extent.width,
            .height = ctx->scene_extent.height,
            .depth = 1,
        },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                 (vk_dof_supported ? VK_IMAGE_USAGE_SAMPLED_BIT : 0) |
                 (ctx->depth_transfer_src_supported ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImageCreateInfo msaa_color_image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = ctx->scene_format,
        .extent = {
            .width = ctx->scene_extent.width,
            .height = ctx->scene_extent.height,
            .depth = 1,
        },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = ctx->scene_samples,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImageCreateInfo msaa_depth_image_info = depth_image_info;
    msaa_depth_image_info.samples = ctx->scene_samples;
    msaa_depth_image_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;

    VkImageAspectFlags depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    if (ctx->swapchain.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
        ctx->swapchain.depth_format == VK_FORMAT_D24_UNORM_S8_UINT) {
        depth_aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
    }

    VkImageViewCreateInfo depth_view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = ctx->swapchain.depth_format,
        .subresourceRange = {
            .aspectMask = depth_aspect,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };

    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        if (!VK_CreateDeviceLocalImage(ctx, &depth_image_info,
                                       &frame->depth_image,
                                       &frame->depth_memory,
                                       "vkCreateImage(scene depth)")) {
    VK_DestroySceneDepthAndMsaaResources(ctx);
            return false;
        }

        depth_view_info.image = frame->depth_image;
        VkResult result = vkCreateImageView(ctx->device, &depth_view_info, NULL,
                                            &frame->depth_view);
        if (result != VK_SUCCESS) {
    VK_DestroySceneDepthAndMsaaResources(ctx);
            return VK_Check(result, "vkCreateImageView(depth)");
        }
        if (scene_multisampled) {
            if (!VK_CreateDeviceLocalImage(ctx, &msaa_color_image_info,
                                           &frame->msaa_color_image,
                                           &frame->msaa_color_memory,
                                           "vkCreateImage(scene MSAA color)")) {
    VK_DestroySceneDepthAndMsaaResources(ctx);
                return false;
            }
            VkImageViewCreateInfo color_view_info = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image = frame->msaa_color_image,
                .viewType = VK_IMAGE_VIEW_TYPE_2D,
                .format = ctx->scene_format,
                .subresourceRange = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
            };
            result = vkCreateImageView(ctx->device, &color_view_info, NULL,
                                       &frame->msaa_color_view);
            if (result != VK_SUCCESS) {
    VK_DestroySceneDepthAndMsaaResources(ctx);
                return VK_Check(result, "vkCreateImageView(scene MSAA color)");
            }
            if (!VK_CreateDeviceLocalImage(ctx, &msaa_depth_image_info,
                                           &frame->msaa_depth_image,
                                           &frame->msaa_depth_memory,
                                           "vkCreateImage(scene MSAA depth)")) {
    VK_DestroySceneDepthAndMsaaResources(ctx);
                return false;
            }
            depth_view_info.image = frame->msaa_depth_image;
            result = vkCreateImageView(ctx->device, &depth_view_info, NULL,
                                       &frame->msaa_depth_view);
            if (result != VK_SUCCESS) {
    VK_DestroySceneDepthAndMsaaResources(ctx);
                return VK_Check(result, "vkCreateImageView(scene MSAA depth)");
            }
        }
        if (vk_dof_supported) {
            depth_view_info.image = frame->depth_image;
            VkImageViewCreateInfo sample_view_info = depth_view_info;
            sample_view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            result = vkCreateImageView(ctx->device, &sample_view_info, NULL,
                                       &frame->depth_sample_view);
            if (result != VK_SUCCESS) {
                Com_WPrintf("Vulkan: depth sample view unavailable (%s); depth-aware DOF disabled.\n",
                            VK_ResultString(result));
                vk_dof_supported = false;
            } else {
                frame->bloom_depth_descriptor_set =
                    VK_UI_CreateExternalImageTripleDescriptor(
                        frame->depth_sample_view,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                        frame->depth_sample_view,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                        frame->depth_sample_view,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
                if (!frame->bloom_depth_descriptor_set) {
                    Com_WPrintf("Vulkan: rim bloom depth descriptor unavailable; using depth fallback.\n");
                }
            }
        }
        if (ctx->depth_transfer_src_supported) {
            VkImageCreateInfo liq_depth_info = depth_image_info;
            liq_depth_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                   VK_IMAGE_USAGE_SAMPLED_BIT;
            if (VK_CreateDeviceLocalImage(ctx, &liq_depth_info,
                                          &frame->liquid_depth_image,
                                          &frame->liquid_depth_memory,
                                          "vkCreateImage(liquid depth copy)")) {
                VkImageViewCreateInfo ldv_info = depth_view_info;
                ldv_info.image = frame->liquid_depth_image;
                ldv_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                if (vkCreateImageView(ctx->device, &ldv_info, NULL,
                                      &frame->liquid_depth_view) != VK_SUCCESS) {
                    VkImage img = frame->liquid_depth_image;
                    vkDestroyImage(ctx->device, img, NULL);
                    VK_Alloc_FreeImage(ctx, img);
                    frame->liquid_depth_image = VK_NULL_HANDLE;
                    frame->liquid_depth_memory = VK_NULL_HANDLE;
                    frame->liquid_depth_view = VK_NULL_HANDLE;
                }
            }
            frame->liquid_depth_initialized = false;
        }
    }

    VK_SyncLiquidDepthBindings(ctx);
    return true;
}

static void VK_DestroyReflectFrameResources(vk_context_t *ctx, vk_frame_context_t *frame)
{
    if (!ctx || !ctx->device || !frame) {
        return;
    }
    VK_UI_DestroyExternalImageDescriptor(&frame->reflect_scene_descriptor_set);
    frame->reflect_scene_descriptor_set = VK_NULL_HANDLE;
    VK_UI_DestroyExternalImageDescriptor(&frame->reflect_opaque_descriptor_set);
    frame->reflect_opaque_descriptor_set = VK_NULL_HANDLE;
    frame->reflect_bound_refract_view = VK_NULL_HANDLE;
    VK_UI_DestroyExternalImageDescriptor(&frame->rt_liquid_scene_descriptor_set);
    frame->rt_liquid_scene_descriptor_set = VK_NULL_HANDLE;
    frame->rt_liquid_bound_refract_view = VK_NULL_HANDLE;
    frame->rt_liquid_bound_refl_view = VK_NULL_HANDLE;
    if (frame->reflect_framebuffer) {
        vkDestroyFramebuffer(ctx->device, frame->reflect_framebuffer, NULL);
        frame->reflect_framebuffer = VK_NULL_HANDLE;
    }
    if (frame->reflect_view) {
        vkDestroyImageView(ctx->device, frame->reflect_view, NULL);
        frame->reflect_view = VK_NULL_HANDLE;
    }
    if (frame->reflect_image) {
        VkImage img = frame->reflect_image;
        vkDestroyImage(ctx->device, img, NULL);
        VK_Alloc_FreeImage(ctx, img);
        frame->reflect_image = VK_NULL_HANDLE;
    }
    frame->reflect_memory = VK_NULL_HANDLE;
    if (frame->reflect_depth_view) {
        vkDestroyImageView(ctx->device, frame->reflect_depth_view, NULL);
        frame->reflect_depth_view = VK_NULL_HANDLE;
    }
    if (frame->reflect_depth_image) {
        VkImage img = frame->reflect_depth_image;
        vkDestroyImage(ctx->device, img, NULL);
        VK_Alloc_FreeImage(ctx, img);
        frame->reflect_depth_image = VK_NULL_HANDLE;
    }
    frame->reflect_depth_memory = VK_NULL_HANDLE;
    frame->reflect_format = VK_FORMAT_UNDEFINED;
    frame->reflect_extent.width = 0;
    frame->reflect_extent.height = 0;
}

static void VK_DestroyReflectResources(vk_context_t *ctx, bool destroy_render_pass)
{
    if (!ctx || !ctx->device) {
        return;
    }
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_DestroyReflectFrameResources(ctx, &ctx->frames[i]);
    }
    if (destroy_render_pass && ctx->reflect_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->reflect_render_pass, NULL);
        ctx->reflect_render_pass = VK_NULL_HANDLE;
        ctx->reflect_render_pass_format = VK_FORMAT_UNDEFINED;
    }
}

static bool VK_EnsureReflectResources(vk_context_t *ctx, vk_frame_context_t *frame,
                                      VkExtent2D extent, VkImageView refract_view)
{
    if (!ctx || !ctx->device || !frame || extent.width == 0 || extent.height == 0) {
        return false;
    }
    const VkFormat reflect_fmt = (ctx->scene_format != VK_FORMAT_UNDEFINED)
        ? ctx->scene_format : ctx->swapchain.format;
    if (!ctx->reflect_render_pass) {
        VkAttachmentDescription attachments[2] = {
            {
                .format = reflect_fmt,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            },
            {
                .format = ctx->swapchain.depth_format,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            },
        };
        VkAttachmentReference color_ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkAttachmentReference depth_ref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass = {
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color_ref,
            .pDepthStencilAttachment = &depth_ref,
        };
        VkSubpassDependency deps[2] = {
            {
                .srcSubpass = VK_SUBPASS_EXTERNAL,
                .dstSubpass = 0,
                .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
                .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            },
            {
                .srcSubpass = 0,
                .dstSubpass = VK_SUBPASS_EXTERNAL,
                .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            },
        };
        VkRenderPassCreateInfo rp_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = 2,
            .pAttachments = attachments,
            .subpassCount = 1,
            .pSubpasses = &subpass,
            .dependencyCount = 2,
            .pDependencies = deps,
        };
        if (vkCreateRenderPass(ctx->device, &rp_info, NULL, &ctx->reflect_render_pass) != VK_SUCCESS) {
            return false;
        }
        ctx->reflect_render_pass_format = reflect_fmt;
    }

    const VkFormat target_fmt = (ctx->reflect_render_pass_format != VK_FORMAT_UNDEFINED)
        ? ctx->reflect_render_pass_format : reflect_fmt;
    if (frame->reflect_framebuffer &&
        frame->reflect_format == target_fmt &&
        frame->reflect_extent.width == extent.width &&
        frame->reflect_extent.height == extent.height &&
        frame->reflect_opaque_descriptor_set) {
        VkImageView want_first_view = refract_view ? refract_view : frame->reflect_view;
        if (!frame->reflect_scene_descriptor_set) {
            frame->reflect_scene_descriptor_set = VK_UI_CreateExternalImagePairDescriptor(
                want_first_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                frame->reflect_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (!frame->reflect_scene_descriptor_set) {
                return false;
            }
            frame->reflect_bound_refract_view = want_first_view;
            VK_SyncLiquidDepthBindings(ctx);
        } else if (frame->reflect_bound_refract_view != want_first_view) {
            VK_UI_UpdateExternalImageBinding(frame->reflect_scene_descriptor_set, 0,
                                             want_first_view,
                                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, false);
            frame->reflect_bound_refract_view = want_first_view;
        }
        return true;
    }

    VK_DestroyReflectFrameResources(ctx, frame);

    VkImageCreateInfo color_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = target_fmt,
        .extent = { extent.width, extent.height, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(ctx->device, &color_info, NULL, &frame->reflect_image) != VK_SUCCESS ||
        !VK_Alloc_BindImageTracked(ctx, frame->reflect_image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &frame->reflect_memory, "planar reflect color")) {
        goto fail;
    }
    VkImageViewCreateInfo cview = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = frame->reflect_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = target_fmt,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (vkCreateImageView(ctx->device, &cview, NULL, &frame->reflect_view) != VK_SUCCESS) {
        goto fail;
    }

    VkImageCreateInfo depth_info = color_info;
    depth_info.format = ctx->swapchain.depth_format;
    depth_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (vkCreateImage(ctx->device, &depth_info, NULL, &frame->reflect_depth_image) != VK_SUCCESS ||
        !VK_Alloc_BindImageTracked(ctx, frame->reflect_depth_image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &frame->reflect_depth_memory, "planar reflect depth")) {
        goto fail;
    }
    VkImageAspectFlags refl_depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    if (ctx->swapchain.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
        ctx->swapchain.depth_format == VK_FORMAT_D24_UNORM_S8_UINT) {
        refl_depth_aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    VkImageViewCreateInfo dview = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = frame->reflect_depth_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = ctx->swapchain.depth_format,
        .subresourceRange = { refl_depth_aspect, 0, 1, 0, 1 },
    };
    if (vkCreateImageView(ctx->device, &dview, NULL, &frame->reflect_depth_view) != VK_SUCCESS) {
        goto fail;
    }

    VkImageView fb_views[2] = { frame->reflect_view, frame->reflect_depth_view };
    VkFramebufferCreateInfo fb_info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = ctx->reflect_render_pass,
        .attachmentCount = 2,
        .pAttachments = fb_views,
        .width = extent.width,
        .height = extent.height,
        .layers = 1,
    };
    if (vkCreateFramebuffer(ctx->device, &fb_info, NULL, &frame->reflect_framebuffer) != VK_SUCCESS) {
        goto fail;
    }

    VkImageView first_view = refract_view ? refract_view : frame->reflect_view;
    frame->reflect_scene_descriptor_set = VK_UI_CreateExternalImagePairDescriptor(
        first_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        frame->reflect_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!frame->reflect_scene_descriptor_set) {
        goto fail;
    }
    frame->reflect_bound_refract_view = first_view;
    frame->reflect_opaque_descriptor_set = VK_UI_CreateExternalImagePairDescriptor(
        frame->reflect_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        frame->reflect_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!frame->reflect_opaque_descriptor_set) {
        goto fail;
    }

    frame->reflect_format = target_fmt;
    frame->reflect_extent = extent;
    VK_SyncFrameLiquidDepthBinding(frame);
    return true;

fail:
    VK_DestroyReflectFrameResources(ctx, frame);
    return false;
}

static bool VK_EnsureRtLiquidReflectDescriptor(vk_context_t *ctx,
                                               vk_frame_context_t *frame,
                                               VkImageView refract_view,
                                               VkImageView rt_refl_view)
{
    if (!ctx || !frame || !rt_refl_view) {
        return false;
    }
    VkImageView first_view = refract_view ? refract_view : rt_refl_view;
    if (!frame->rt_liquid_scene_descriptor_set) {
        frame->rt_liquid_scene_descriptor_set = VK_UI_CreateExternalImagePairDescriptor(
            first_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            rt_refl_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!frame->rt_liquid_scene_descriptor_set) {
            return false;
        }
        frame->rt_liquid_bound_refract_view = first_view;
        frame->rt_liquid_bound_refl_view = rt_refl_view;
        VK_SyncFrameLiquidDepthBinding(frame);
        return true;
    }
    if (frame->rt_liquid_bound_refract_view != first_view) {
        VK_UI_UpdateExternalImageBinding(frame->rt_liquid_scene_descriptor_set, 0u,
                                         first_view,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, false);
        frame->rt_liquid_bound_refract_view = first_view;
    }
    if (frame->rt_liquid_bound_refl_view != rt_refl_view) {
        VK_UI_UpdateExternalImageBinding(frame->rt_liquid_scene_descriptor_set, 1u,
                                         rt_refl_view,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, false);
        frame->rt_liquid_bound_refl_view = rt_refl_view;
    }
    return true;
}

static void VK_DestroyLiquidSceneResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        VK_UI_DestroyExternalImageDescriptor(&frame->liquid_scene_descriptor_set);
        // VK_UI may already be shut down during final renderer teardown, in
        // which case its descriptor pool has destroyed the set on our behalf.
        frame->liquid_scene_descriptor_set = VK_NULL_HANDLE;
        if (frame->reflect_bound_refract_view &&
            frame->reflect_bound_refract_view == frame->liquid_scene_view) {
            VK_UI_DestroyExternalImageDescriptor(&frame->reflect_scene_descriptor_set);
            frame->reflect_scene_descriptor_set = VK_NULL_HANDLE;
            frame->reflect_bound_refract_view = VK_NULL_HANDLE;
        }
        if (frame->rt_liquid_scene_descriptor_set) {
            VK_UI_DestroyExternalImageDescriptor(&frame->rt_liquid_scene_descriptor_set);
            frame->rt_liquid_scene_descriptor_set = VK_NULL_HANDLE;
            frame->rt_liquid_bound_refract_view = VK_NULL_HANDLE;
            frame->rt_liquid_bound_refl_view = VK_NULL_HANDLE;
        }
        if (frame->liquid_scene_view) {
            vkDestroyImageView(ctx->device, frame->liquid_scene_view, NULL);
            frame->liquid_scene_view = VK_NULL_HANDLE;
        }
        if (frame->liquid_scene_image) {
            VkImage img = frame->liquid_scene_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
            frame->liquid_scene_image = VK_NULL_HANDLE;
        }
        frame->liquid_scene_memory = VK_NULL_HANDLE;
        frame->liquid_scene_initialized = false;
        frame->liquid_scene_mips_initialized = false;
    }
    ctx->liquid_scene_mip_levels = 0;
}

static void VK_DestroyDisplayHistoryResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
    VK_UI_DestroyExternalImageDescriptor(&ctx->display_history_descriptor_set);
    ctx->display_history_descriptor_set = VK_NULL_HANDLE;
    if (ctx->display_history_view) {
        vkDestroyImageView(ctx->device, ctx->display_history_view, NULL);
        ctx->display_history_view = VK_NULL_HANDLE;
    }
    if (ctx->display_history_image) {
        VkImage img = ctx->display_history_image;
        vkDestroyImage(ctx->device, img, NULL);
        VK_Alloc_FreeImage(ctx, img);
        ctx->display_history_image = VK_NULL_HANDLE;
    }
    ctx->display_history_memory = VK_NULL_HANDLE;
    ctx->display_history_initialized = false;
}

static VkExtent2D VK_ActiveExtent(const vk_context_t *ctx)
{
    VkExtent2D swap = ctx ? ctx->swapchain.extent : (VkExtent2D){ 1, 1 };
    if (!swap.width) {
        swap.width = 1;
    }
    if (!swap.height) {
        swap.height = 1;
    }
    if (R_CropActive() && r_config.width > 0 && r_config.height > 0) {
        VkExtent2D active = {
            .width = min((uint32_t)r_config.width, swap.width),
            .height = min((uint32_t)r_config.height, swap.height),
        };
        if (active.width > 0 && active.height > 0) {
            return active;
        }
    }
    return swap;
}

static void VK_RecordCropBarsClear(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    if (!cmd || !extent || !R_CropActive()) {
        return;
    }
    const int sw = (int)extent->width;
    const int sh = (int)extent->height;
    const int cx = max(0, min(r_config.crop_x, sw));
    const int cy = max(0, min(r_config.crop_y, sh));
    const int cr = max(cx, min(cx + r_config.width, sw));
    const int cb = max(cy, min(cy + r_config.height, sh));

    VkClearRect rects[4];
    uint32_t rect_count = 0;
    if (cx > 0 && sh > 0) {
        rects[rect_count++] = (VkClearRect){
            .rect = { { 0, 0 }, { (uint32_t)cx, (uint32_t)sh } },
            .baseArrayLayer = 0,
            .layerCount = 1,
        };
    }
    if (cr < sw && sh > 0) {
        rects[rect_count++] = (VkClearRect){
            .rect = { { cr, 0 }, { (uint32_t)(sw - cr), (uint32_t)sh } },
            .baseArrayLayer = 0,
            .layerCount = 1,
        };
    }
    if (cy > 0 && cr > cx) {
        rects[rect_count++] = (VkClearRect){
            .rect = { { cx, 0 }, { (uint32_t)(cr - cx), (uint32_t)cy } },
            .baseArrayLayer = 0,
            .layerCount = 1,
        };
    }
    if (cb < sh && cr > cx) {
        rects[rect_count++] = (VkClearRect){
            .rect = { { cx, cb }, { (uint32_t)(cr - cx), (uint32_t)(sh - cb) } },
            .baseArrayLayer = 0,
            .layerCount = 1,
        };
    }
    if (!rect_count) {
        return;
    }

    VkClearAttachment clear_att = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .colorAttachment = 0,
        .clearValue = { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } } },
    };
    vkCmdClearAttachments(cmd, 1, &clear_att, rect_count, rects);
}

static bool VK_CreateDisplayHistoryResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->swapchain.extent.width ||
        !ctx->swapchain.extent.height || !ctx->presentation_scene_copy_supported) {
        return false;
    }
    VK_DestroyDisplayHistoryResources(ctx);

    const VkExtent2D active_extent = VK_ActiveExtent(ctx);
    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = ctx->swapchain.format,
        .extent = {
            .width = active_extent.width,
            .height = active_extent.height,
            .depth = 1,
        },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(ctx->device, &image_info, NULL,
                      &ctx->display_history_image) != VK_SUCCESS) {
        goto fail;
    }
    if (!VK_Alloc_BindImageTracked(ctx, ctx->display_history_image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &ctx->display_history_memory,
                                   "display history image")) {
        goto fail;
    }
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = ctx->display_history_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = ctx->swapchain.format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    if (vkCreateImageView(ctx->device, &view_info, NULL,
                          &ctx->display_history_view) != VK_SUCCESS) {
        goto fail;
    }
    ctx->display_history_descriptor_set =
        VK_UI_CreateExternalImageDescriptor(
            ctx->display_history_view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!ctx->display_history_descriptor_set) {
        goto fail;
    }
    ctx->display_history_initialized = false;
    return true;

fail:
    VK_DestroyDisplayHistoryResources(ctx);
    return false;
}

static void VK_DestroyLinearSceneResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        if (frame->linear_scene_framebuffer) {
            vkDestroyFramebuffer(ctx->device, frame->linear_scene_framebuffer,
                                 NULL);
        }
        if (frame->linear_scene_single_sample_framebuffer) {
            vkDestroyFramebuffer(ctx->device,
                                 frame->linear_scene_single_sample_framebuffer,
                                 NULL);
        }
        VK_UI_DestroyExternalImageDescriptor(
            &frame->linear_scene_copy_descriptor_set);
        VK_UI_DestroyExternalImageDescriptor(
            &frame->linear_scene_descriptor_set);
        VK_UI_DestroyExternalImageDescriptor(
            &frame->linear_scene_copy_base_descriptor_set);
        if (frame->reflect_bound_refract_view &&
            (frame->reflect_bound_refract_view == frame->linear_scene_copy_view ||
             frame->reflect_bound_refract_view == frame->linear_scene_copy_base_view)) {
            VK_UI_DestroyExternalImageDescriptor(&frame->reflect_scene_descriptor_set);
            frame->reflect_scene_descriptor_set = VK_NULL_HANDLE;
            frame->reflect_bound_refract_view = VK_NULL_HANDLE;
        }
        if (frame->rt_liquid_scene_descriptor_set) {
            VK_UI_DestroyExternalImageDescriptor(&frame->rt_liquid_scene_descriptor_set);
            frame->rt_liquid_scene_descriptor_set = VK_NULL_HANDLE;
            frame->rt_liquid_bound_refract_view = VK_NULL_HANDLE;
            frame->rt_liquid_bound_refl_view = VK_NULL_HANDLE;
        }
        if (frame->linear_scene_copy_base_view) {
            vkDestroyImageView(ctx->device, frame->linear_scene_copy_base_view,
                               NULL);
        }
        if (frame->linear_scene_copy_view) {
            vkDestroyImageView(ctx->device, frame->linear_scene_copy_view, NULL);
        }
        if (frame->linear_scene_copy_image) {
            VkImage img = frame->linear_scene_copy_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
        }
        if (frame->linear_scene_view) {
            vkDestroyImageView(ctx->device, frame->linear_scene_view, NULL);
        }
        if (frame->linear_scene_image) {
            VkImage img = frame->linear_scene_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
        }
        frame->linear_scene_copy_descriptor_set = VK_NULL_HANDLE;
        frame->linear_scene_descriptor_set = VK_NULL_HANDLE;
        frame->linear_scene_copy_base_descriptor_set = VK_NULL_HANDLE;
        frame->linear_scene_framebuffer = VK_NULL_HANDLE;
        frame->linear_scene_single_sample_framebuffer = VK_NULL_HANDLE;
        frame->linear_scene_copy_view = VK_NULL_HANDLE;
        frame->linear_scene_copy_base_view = VK_NULL_HANDLE;
        frame->linear_scene_copy_image = VK_NULL_HANDLE;
        frame->linear_scene_copy_memory = VK_NULL_HANDLE;
        frame->linear_scene_view = VK_NULL_HANDLE;
        frame->linear_scene_image = VK_NULL_HANDLE;
        frame->linear_scene_memory = VK_NULL_HANDLE;
        frame->linear_scene_copy_initialized = false;
        frame->linear_scene_copy_mips_initialized = false;
        frame->linear_scene_direct_sampled = false;
    }
}

static uint32_t VK_CalcLiquidRefractMipLevels(const vk_context_t *ctx,
                                              VkFormat format,
                                              VkExtent2D extent)
{
    if (!ctx || !ctx->physical_device || format == VK_FORMAT_UNDEFINED ||
        !extent.width || !extent.height) {
        return 1u;
    }
    VkFormatProperties fmt_props;
    vkGetPhysicalDeviceFormatProperties(ctx->physical_device, format, &fmt_props);
    const VkFormatFeatureFlags need =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if ((fmt_props.optimalTilingFeatures & need) != need) {
        return 1u;
    }
    uint32_t mips = 1u;
    uint32_t dim = max(extent.width, extent.height);
    while (dim > 1u && mips < 5u) {
        dim >>= 1;
        mips++;
    }
    return mips;
}

static bool VK_CreateLinearSceneResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->scene_format || !ctx->scene_extent.width ||
        !ctx->scene_extent.height || !ctx->frame_count) {
        return false;
    }
    const uint32_t copy_mip_levels = max(ctx->linear_scene_mip_levels, 1u);
    VkImageCreateInfo scene_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = ctx->scene_format,
        .extent = { ctx->scene_extent.width, ctx->scene_extent.height, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImageCreateInfo copy_info = scene_info;
    copy_info.mipLevels = copy_mip_levels;
    copy_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                      VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = ctx->scene_format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    VkResult result = VK_SUCCESS;
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        VkImage *images[] = { &frame->linear_scene_image,
                              &frame->linear_scene_copy_image };
        VkDeviceMemory *memories[] = { &frame->linear_scene_memory,
                                        &frame->linear_scene_copy_memory };
        const VkImageCreateInfo *infos[] = { &scene_info, &copy_info };
        for (uint32_t image = 0; image < q_countof(images); ++image) {
            result = vkCreateImage(ctx->device, infos[image], NULL, images[image]);
            if (result != VK_SUCCESS) goto unavailable;
            if (!VK_Alloc_BindImageTracked(ctx, *images[image],
                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                           memories[image], "linear scene image")) {
                result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
                goto unavailable;
            }
        }
        view_info.image = frame->linear_scene_image;
        view_info.subresourceRange.levelCount = 1;
        result = vkCreateImageView(ctx->device, &view_info, NULL,
                                   &frame->linear_scene_view);
        if (result != VK_SUCCESS) goto unavailable;
        frame->linear_scene_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->linear_scene_view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!frame->linear_scene_descriptor_set) {
            result = VK_ERROR_INITIALIZATION_FAILED;
            goto unavailable;
        }
        view_info.image = frame->linear_scene_copy_image;
        view_info.subresourceRange.levelCount = min(copy_mip_levels, 5u);
        result = vkCreateImageView(ctx->device, &view_info, NULL,
                                   &frame->linear_scene_copy_base_view);
        if (result != VK_SUCCESS) goto unavailable;
        frame->linear_scene_copy_base_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->linear_scene_copy_base_view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!frame->linear_scene_copy_base_descriptor_set) {
            result = VK_ERROR_INITIALIZATION_FAILED;
            goto unavailable;
        }
        view_info.subresourceRange.levelCount = copy_mip_levels;
        result = vkCreateImageView(ctx->device, &view_info, NULL,
                                   &frame->linear_scene_copy_view);
        if (result != VK_SUCCESS) goto unavailable;
        frame->linear_scene_copy_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->linear_scene_copy_view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!frame->linear_scene_copy_descriptor_set) {
            result = VK_ERROR_INITIALIZATION_FAILED;
            goto unavailable;
        }
    }
    VK_SyncLiquidDepthBindings(ctx);
    return true;

unavailable:
    Com_WPrintf("Vulkan: native float scene resources unavailable (%s); "
                "retaining LDR scene path.\n", VK_ResultString(result));
    VK_DestroyLinearSceneResources(ctx);
    return false;
}

static bool VK_CreateLinearSceneFramebuffers(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->scene_render_pass ||
        !ctx->scene_extent.width || !ctx->scene_extent.height) {
        return false;
    }

    for (uint32_t frame_index = 0; frame_index < ctx->frame_count;
         ++frame_index) {
        vk_frame_context_t *frame = &ctx->frames[frame_index];
        if (!frame->linear_scene_view || !frame->depth_view ||
            (ctx->scene_bloom_mrt_active && !frame->bloom_emission_view) ||
            (ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT &&
             (!frame->msaa_color_view || !frame->msaa_depth_view))) {
            Com_SetLastError("Vulkan: scaled scene framebuffer attachment unavailable");
            return false;
        }
        if (frame->linear_scene_framebuffer) {
            vkDestroyFramebuffer(ctx->device, frame->linear_scene_framebuffer,
                                 NULL);
            frame->linear_scene_framebuffer = VK_NULL_HANDLE;
        }
        if (frame->linear_scene_single_sample_framebuffer) {
            vkDestroyFramebuffer(ctx->device,
                                 frame->linear_scene_single_sample_framebuffer,
                                 NULL);
            frame->linear_scene_single_sample_framebuffer = VK_NULL_HANDLE;
        }
        VkImageView attachments[4] = {
            frame->linear_scene_view,
            frame->depth_view,
            VK_NULL_HANDLE,
            VK_NULL_HANDLE,
        };
        uint32_t attachment_count = 2;
        if (ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT) {
            attachments[0] = frame->msaa_color_view;
            attachments[1] = frame->msaa_depth_view;
            attachments[2] = frame->linear_scene_view;
            attachments[3] = frame->depth_view;
            attachment_count = 4;
        } else if (ctx->scene_bloom_mrt_active) {
            attachments[0] = frame->linear_scene_view;
            attachments[1] = frame->bloom_emission_view;
            attachments[2] = frame->depth_view;
            attachment_count = 3;
        }
        VkFramebufferCreateInfo framebuffer_info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = ctx->scene_render_pass,
            .attachmentCount = attachment_count,
            .pAttachments = attachments,
            .width = ctx->scene_extent.width,
            .height = ctx->scene_extent.height,
            .layers = 1,
        };
        VkResult result = vkCreateFramebuffer(
            ctx->device, &framebuffer_info, NULL,
            &frame->linear_scene_framebuffer);
        if (result != VK_SUCCESS) {
            return VK_Check(result, "vkCreateFramebuffer(linear scene)");
        }
        if (ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT &&
            ctx->scene_single_sample_render_pass) {
            VkImageView single_sample_attachments[] = {
                frame->linear_scene_view,
                frame->depth_view,
            };
            framebuffer_info.renderPass = ctx->scene_single_sample_render_pass;
            framebuffer_info.attachmentCount =
                q_countof(single_sample_attachments);
            framebuffer_info.pAttachments = single_sample_attachments;
            result = vkCreateFramebuffer(
                ctx->device, &framebuffer_info, NULL,
                &frame->linear_scene_single_sample_framebuffer);
            if (result != VK_SUCCESS) {
                return VK_Check(result,
                                "vkCreateFramebuffer(linear scene single sample)");
            }
        }
    }
    return true;
}

// Extent-only scene refreshes keep these render passes (and their pipelines)
// alive because the attachment formats do not change. The image family below
// is the only bloom-emission state whose dimensions track scene_extent.
static void VK_DestroyBloomEmissionImages(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        if (frame->bloom_rim_emission_framebuffer) {
            vkDestroyFramebuffer(ctx->device,
                                 frame->bloom_rim_emission_framebuffer, NULL);
            frame->bloom_rim_emission_framebuffer = VK_NULL_HANDLE;
        }
        if (frame->bloom_emission_framebuffer) {
            vkDestroyFramebuffer(ctx->device, frame->bloom_emission_framebuffer, NULL);
            frame->bloom_emission_framebuffer = VK_NULL_HANDLE;
        }
        if (frame->bloom_emission_view) {
            vkDestroyImageView(ctx->device, frame->bloom_emission_view, NULL);
            frame->bloom_emission_view = VK_NULL_HANDLE;
        }
        if (frame->bloom_emission_image) {
            VkImage img = frame->bloom_emission_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
            frame->bloom_emission_image = VK_NULL_HANDLE;
        }
        frame->bloom_emission_memory = VK_NULL_HANDLE;
        frame->bloom_emission_initialized = false;
    }
}

static void VK_DestroyBloomEmissionResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }

    VK_DestroyBloomEmissionImages(ctx);
    if (ctx->bloom_extract_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->bloom_extract_render_pass, NULL);
        ctx->bloom_extract_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->bloom_overlay_extract_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->bloom_overlay_extract_render_pass,
                            NULL);
        ctx->bloom_overlay_extract_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->bloom_rim_extract_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->bloom_rim_extract_render_pass,
                            NULL);
        ctx->bloom_rim_extract_render_pass = VK_NULL_HANDLE;
    }
}

// This pass mirrors OpenGL's bloom MRT without adding a permanent second
// attachment to the normal scene render pass. It is recorded only while the
// native bloom effect is active and retains the existing scene depth.
static bool VK_CreateBloomEmissionResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->frame_count ||
        !ctx->scene_extent.width || !ctx->scene_extent.height) {
        return false;
    }

    const VkFormat bloom_format = ctx->frames[0].linear_scene_image
        ? ctx->scene_format : ctx->swapchain.format;
    VkResult result;

    // Render-pass compatibility is defined by formats and subpasses, not
    // framebuffer extent. Retain these passes on a scaled-scene resize so
    // world/entity bloom pipelines remain valid and avoid needless pipeline
    // cache churn. When MRT bloom emission is active on the single-sample
    // scene pass, only the bloom_emission images/views are required.
    if (!ctx->scene_bloom_mrt_active && !ctx->bloom_extract_render_pass) {
      VkAttachmentDescription attachments[2] = {
          {
              .format = bloom_format,
              .samples = VK_SAMPLE_COUNT_1_BIT,
              .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
              .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
              .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
              .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
              .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          },
          {
              .format = ctx->swapchain.depth_format,
              .samples = VK_SAMPLE_COUNT_1_BIT,
              .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
              .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
              .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
              .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
              .initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
              .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
          },
      };
      VkAttachmentReference color_ref = {
          .attachment = 0,
          .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      };
      VkAttachmentReference depth_ref = {
          .attachment = 1,
          .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
      };
      VkSubpassDescription subpass = {
          .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
          .colorAttachmentCount = 1,
          .pColorAttachments = &color_ref,
          .pDepthStencilAttachment = &depth_ref,
      };
      VkSubpassDependency dependencies[2] = {
          {
              .srcSubpass = VK_SUBPASS_EXTERNAL,
              .dstSubpass = 0,
              .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
              .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
              .srcAccessMask = VK_ACCESS_SHADER_READ_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
          },
          {
              .srcSubpass = 0,
              .dstSubpass = VK_SUBPASS_EXTERNAL,
              .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
              .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
          },
      };
      VkRenderPassCreateInfo render_pass_info = {
          .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
          .attachmentCount = q_countof(attachments),
          .pAttachments = attachments,
          .subpassCount = 1,
          .pSubpasses = &subpass,
          .dependencyCount = q_countof(dependencies),
          .pDependencies = dependencies,
      };
      result = vkCreateRenderPass(ctx->device, &render_pass_info, NULL,
                                  &ctx->bloom_extract_render_pass);
      if (result != VK_SUCCESS) {
        Com_WPrintf("Vulkan: bloom emission render pass unavailable (%s).\n",
                    VK_ResultString(result));
        return false;
      }

      // Front/depth-hack entities are submitted after the liquid scene has
      // been copied. Preserve already extracted world emission and replay only
      // their authored sources in a small load pass after that late entity
      // pass.
      VkAttachmentDescription overlay_attachments[2] = {
          attachments[0],
          attachments[1],
      };
      overlay_attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      VkRenderPassCreateInfo overlay_render_pass_info = render_pass_info;
      overlay_render_pass_info.pAttachments = overlay_attachments;
      result = vkCreateRenderPass(ctx->device, &overlay_render_pass_info, NULL,
                                  &ctx->bloom_overlay_extract_render_pass);
      if (result != VK_SUCCESS) {
        Com_WPrintf("Vulkan: late depth-hack bloom pass unavailable (%s).\n",
                    VK_ResultString(result));
        ctx->bloom_overlay_extract_render_pass = VK_NULL_HANDLE;
      }

      // Only an active rim receiver needs sampled depth. Keep the established
      // clear-and-depth-test extract pass for world, glowmap, and shell
      // sources; this second pass loads its emission colour and samples
      // read-only depth solely to resolve equal-depth alias replay without
      // bloom leaking through an occluder.
      if (vk_dof_supported) {
        VkAttachmentDescription rim_attachments[2] = {
            attachments[0],
            attachments[1],
        };
        rim_attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        rim_attachments[0].initialLayout =
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        rim_attachments[1].initialLayout =
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        rim_attachments[1].finalLayout =
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        VkAttachmentReference rim_depth_ref = {
            .attachment = 1,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
        VkSubpassDescription rim_subpass = subpass;
        rim_subpass.pDepthStencilAttachment = &rim_depth_ref;
        VkSubpassDependency rim_dependencies[2] = {
            dependencies[0],
            dependencies[1],
        };
        rim_dependencies[0].dstStageMask |=
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        rim_dependencies[0].dstAccessMask |= VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rim_render_pass_info = render_pass_info;
        rim_render_pass_info.pAttachments = rim_attachments;
        rim_render_pass_info.pSubpasses = &rim_subpass;
        rim_render_pass_info.pDependencies = rim_dependencies;
        result = vkCreateRenderPass(ctx->device, &rim_render_pass_info, NULL,
                                    &ctx->bloom_rim_extract_render_pass);
        if (result != VK_SUCCESS) {
          Com_WPrintf(
              "Vulkan: sampled-depth rim bloom pass unavailable (%s).\n",
              VK_ResultString(result));
          ctx->bloom_rim_extract_render_pass = VK_NULL_HANDLE;
        }
      }
    }

    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = bloom_format,
        .extent = {
            .width = ctx->scene_extent.width,
            .height = ctx->scene_extent.height,
            .depth = 1,
        },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = bloom_format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = 1,
            .layerCount = 1,
        },
    };

    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        result = vkCreateImage(ctx->device, &image_info, NULL,
                               &frame->bloom_emission_image);
        if (result != VK_SUCCESS) {
            goto unavailable;
        }
        if (!VK_Alloc_BindImageTracked(ctx, frame->bloom_emission_image,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                       &frame->bloom_emission_memory,
                                       "bloom emission image")) {
            result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
            goto unavailable;
        }
        view_info.image = frame->bloom_emission_image;
        result = vkCreateImageView(ctx->device, &view_info, NULL,
                                   &frame->bloom_emission_view);
        if (result != VK_SUCCESS) {
            goto unavailable;
        }
        if (ctx->scene_bloom_mrt_active) {
            continue;
        }
        VkImageView framebuffer_attachments[] = {
            frame->bloom_emission_view,
            frame->depth_view,
        };
        VkFramebufferCreateInfo framebuffer_info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = ctx->bloom_extract_render_pass,
            .attachmentCount = q_countof(framebuffer_attachments),
            .pAttachments = framebuffer_attachments,
            .width = ctx->scene_extent.width,
            .height = ctx->scene_extent.height,
            .layers = 1,
        };
        result = vkCreateFramebuffer(ctx->device, &framebuffer_info, NULL,
                                     &frame->bloom_emission_framebuffer);
        if (result != VK_SUCCESS) {
            goto unavailable;
        }
        if (ctx->bloom_rim_extract_render_pass) {
            framebuffer_info.renderPass = ctx->bloom_rim_extract_render_pass;
            result = vkCreateFramebuffer(ctx->device, &framebuffer_info, NULL,
                                         &frame->bloom_rim_emission_framebuffer);
            if (result != VK_SUCCESS) {
                Com_WPrintf("Vulkan: sampled-depth rim bloom framebuffer unavailable (%s).\n",
                            VK_ResultString(result));
                for (uint32_t j = 0; j <= i; ++j) {
                    if (ctx->frames[j].bloom_rim_emission_framebuffer) {
                        vkDestroyFramebuffer(ctx->device,
                                             ctx->frames[j].bloom_rim_emission_framebuffer, NULL);
                        ctx->frames[j].bloom_rim_emission_framebuffer = VK_NULL_HANDLE;
                    }
                }
                vkDestroyRenderPass(ctx->device, ctx->bloom_rim_extract_render_pass, NULL);
                ctx->bloom_rim_extract_render_pass = VK_NULL_HANDLE;
            }
        }
    }
    return true;

unavailable:
    Com_WPrintf("Vulkan: bloom emission image unavailable (%s); using scene fallback.\n",
                VK_ResultString(result));
    VK_DestroyBloomEmissionImages(ctx);
    return false;
}

static bool VK_CreateLiquidSceneResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->swapchain.handle ||
        !ctx->presentation_scene_copy_supported) {
        return false;
    }

    VkResult result = VK_SUCCESS;
    const VkExtent2D active_extent = VK_ActiveExtent(ctx);
    const uint32_t liq_mips = VK_CalcLiquidRefractMipLevels(
        ctx, ctx->swapchain.format, active_extent);
    ctx->liquid_scene_mip_levels = liq_mips;
    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = ctx->swapchain.format,
        .extent = {
            .width = active_extent.width,
            .height = active_extent.height,
            .depth = 1,
        },
        .mipLevels = liq_mips,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = ctx->swapchain.format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = liq_mips,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        result = vkCreateImage(ctx->device, &image_info, NULL,
                               &frame->liquid_scene_image);
        if (result != VK_SUCCESS) {
            goto unavailable;
        }

        if (!VK_Alloc_BindImageTracked(ctx, frame->liquid_scene_image,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                       &frame->liquid_scene_memory,
                                       "liquid scene image")) {
            result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
            goto unavailable;
        }

        view_info.image = frame->liquid_scene_image;
        result = vkCreateImageView(ctx->device, &view_info, NULL,
                                   &frame->liquid_scene_view);
        if (result != VK_SUCCESS) {
            goto unavailable;
        }
        frame->liquid_scene_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->liquid_scene_view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!frame->liquid_scene_descriptor_set) {
            result = VK_ERROR_INITIALIZATION_FAILED;
            goto unavailable;
        }
        frame->liquid_scene_initialized = false;
        frame->liquid_scene_mips_initialized = false;
    }
    VK_SyncLiquidDepthBindings(ctx);
    return true;

unavailable:
    Com_WPrintf("Vulkan: native presentation scene copy unavailable (%s); "
                "refraction and CRT are disabled.\n",
                VK_ResultString(result));
    VK_DestroyLiquidSceneResources(ctx);
    ctx->presentation_scene_copy_supported = false;
    return false;
}

static bool VK_NativeWindowsEqual(const vid_native_window_t *a,
                                  const vid_native_window_t *b)
{
    if (!a || !b || a->platform != b->platform)
        return false;

    switch (a->platform) {
    case VID_NATIVE_WIN32:
        return a->handle.win32.hinstance == b->handle.win32.hinstance &&
               a->handle.win32.hwnd == b->handle.win32.hwnd;
    case VID_NATIVE_X11:
        return a->handle.x11.display == b->handle.x11.display &&
               a->handle.x11.window == b->handle.x11.window;
    case VID_NATIVE_WAYLAND:
        return a->handle.wayland.display == b->handle.wayland.display &&
               a->handle.wayland.surface == b->handle.wayland.surface;
    case VID_NATIVE_SDL:
        return a->handle.sdl.window == b->handle.sdl.window;
    default:
        return false;
    }
}

static VkSwapchainKHR VK_DestroySwapchainDependents(vk_context_t *ctx)
{
    if (!ctx->device)
        return VK_NULL_HANDLE;

    VK_PostProcess_DestroySwapchainResources(ctx);
    VK_RT_DestroySwapchainResources(ctx);
    VK_World_DestroySwapchainResources(ctx);
    VK_Entity_DestroySwapchainResources(ctx);
    VK_EnhancedFX_DestroySwapchainResources(ctx);
    VK_Debug_DestroySwapchainResources(ctx);
    VK_UI_DestroySwapchainResources(ctx);
    VK_DestroyScenePipelineVariants(ctx);
    VK_DestroyBloomEmissionResources(ctx);
    VK_DestroyLinearSceneResources(ctx);
    VK_DestroyDisplayHistoryResources(ctx);
    ctx->scene_bloom_mrt_active = false;
    ctx->direct_scene_sample_active = false;

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        if (frame->framebuffers) {
            for (uint32_t image = 0; image < ctx->swapchain.image_count; ++image) {
                if (frame->framebuffers[image]) {
                    vkDestroyFramebuffer(ctx->device, frame->framebuffers[image], NULL);
                }
            }
            Z_Free(frame->framebuffers);
            frame->framebuffers = NULL;
        }
        if (frame->msaa_framebuffers) {
            for (uint32_t image = 0; image < ctx->swapchain.image_count; ++image) {
                if (frame->msaa_framebuffers[image]) {
                    vkDestroyFramebuffer(ctx->device,
                                         frame->msaa_framebuffers[image],
                                         NULL);
                }
            }
            Z_Free(frame->msaa_framebuffers);
            frame->msaa_framebuffers = NULL;
        }
        if (frame->presentation_depth_view) {
            vkDestroyImageView(ctx->device, frame->presentation_depth_view,
                               NULL);
            frame->presentation_depth_view = VK_NULL_HANDLE;
        }
        if (frame->presentation_depth_image) {
            VkImage img = frame->presentation_depth_image;
            vkDestroyImage(ctx->device, img, NULL);
            VK_Alloc_FreeImage(ctx, img);
            frame->presentation_depth_image = VK_NULL_HANDLE;
        }
        frame->presentation_depth_memory = VK_NULL_HANDLE;
        if (frame->in_flight_fence) {
            vkDestroyFence(ctx->device, frame->in_flight_fence, NULL);
            frame->in_flight_fence = VK_NULL_HANDLE;
        }
        if (frame->image_available) {
            vkDestroySemaphore(ctx->device, frame->image_available, NULL);
            frame->image_available = VK_NULL_HANDLE;
        }
        if (ctx->command_pool && frame->command_buffer) {
            vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1,
                                 &frame->command_buffer);
            frame->command_buffer = VK_NULL_HANDLE;
        }
        frame->submitted = false;
    }

    VK_DestroyReflectResources(ctx, true);
    VK_DestroySceneDepthAndMsaaResources(ctx);
    VK_Volumetrics_OnSwapchainRecreated();
    VK_Sky3D_OnSwapchainRecreated(ctx);

    if (ctx->swapchain.render_finished) {
        for (uint32_t i = 0; i < ctx->swapchain.image_count; ++i) {
            if (ctx->swapchain.render_finished[i]) {
                vkDestroySemaphore(ctx->device,
                                   ctx->swapchain.render_finished[i], NULL);
            }
        }
        Z_Free(ctx->swapchain.render_finished);
        ctx->swapchain.render_finished = NULL;
    }

    vk_dof_supported = false;

    VK_DestroyLiquidSceneResources(ctx);

    if (ctx->scene_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->scene_render_pass, NULL);
        ctx->scene_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->scene_no_depth_resolve_render_pass) {
        vkDestroyRenderPass(ctx->device,
                            ctx->scene_no_depth_resolve_render_pass, NULL);
        ctx->scene_no_depth_resolve_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->scene_single_sample_render_pass) {
        vkDestroyRenderPass(ctx->device,
                            ctx->scene_single_sample_render_pass, NULL);
        ctx->scene_single_sample_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->scene_load_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->scene_load_render_pass, NULL);
        ctx->scene_load_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->scene_single_sample_load_render_pass) {
        vkDestroyRenderPass(ctx->device,
                            ctx->scene_single_sample_load_render_pass, NULL);
        ctx->scene_single_sample_load_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->presentation_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->presentation_render_pass, NULL);
        ctx->presentation_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->presentation_overlay_render_pass) {
        vkDestroyRenderPass(ctx->device,
                            ctx->presentation_overlay_render_pass, NULL);
        ctx->presentation_overlay_render_pass = VK_NULL_HANDLE;
    }
    if (ctx->presentation_load_render_pass) {
        vkDestroyRenderPass(ctx->device, ctx->presentation_load_render_pass,
                            NULL);
        ctx->presentation_load_render_pass = VK_NULL_HANDLE;
    }

    if (ctx->swapchain.views) {
        for (uint32_t i = 0; i < ctx->swapchain.image_count; ++i) {
            if (ctx->swapchain.views[i]) {
                vkDestroyImageView(ctx->device, ctx->swapchain.views[i], NULL);
            }
        }
        Z_Free(ctx->swapchain.views);
        ctx->swapchain.views = NULL;
    }

    if (ctx->swapchain.images) {
        Z_Free(ctx->swapchain.images);
        ctx->swapchain.images = NULL;
    }

    VkSwapchainKHR old_handle = ctx->swapchain.handle;
#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    if (old_handle && ctx->device && ctx->swapchain.full_screen_exclusive_active &&
        ctx->release_full_screen_exclusive) {
        (void)ctx->release_full_screen_exclusive(ctx->device, old_handle);
    }
#endif
    ctx->swapchain.full_screen_exclusive_active = false;
    ctx->swapchain.handle = VK_NULL_HANDLE;

    if (ctx->swapchain.image_frame_slots) {
        Z_Free(ctx->swapchain.image_frame_slots);
        ctx->swapchain.image_frame_slots = NULL;
    }
    if (ctx->swapchain.image_presented) {
        Z_Free(ctx->swapchain.image_presented);
        ctx->swapchain.image_presented = NULL;
    }

    ctx->frame_count = 0;
    ctx->current_frame = 0;
    ctx->swapchain.image_count = 0;
    ctx->swapchain.format = VK_FORMAT_UNDEFINED;
    ctx->swapchain.depth_format = VK_FORMAT_UNDEFINED;
    ctx->scene_format = VK_FORMAT_UNDEFINED;
    memset(&ctx->scene_extent, 0, sizeof(ctx->scene_extent));
    ctx->scene_is_float = false;
    ctx->scene_offscreen_supported = false;
    ctx->scaled_scene_blit_supported = false;
    ctx->presentation_scene_copy_supported = false;
    ctx->linear_scene_format = VK_FORMAT_UNDEFINED;
    ctx->linear_scene_supported = false;
    ctx->linear_scene_mips_supported = false;
    ctx->linear_scene_mip_levels = 0;
    ctx->scene_samples = VK_SAMPLE_COUNT_1_BIT;
    memset(&ctx->swapchain.extent, 0, sizeof(ctx->swapchain.extent));
    return old_handle;
}

static void VK_DestroySwapchain(vk_context_t *ctx)
{
    VkSwapchainKHR old_handle = VK_DestroySwapchainDependents(ctx);
    if (old_handle && ctx->device) {
        vkDestroySwapchainKHR(ctx->device, old_handle, NULL);
    }
}

static bool VK_CreateSwapchain(uint32_t width, uint32_t height,
                               VkSwapchainKHR old_swapchain)
{
    vk_context_t *ctx = &vk_state.ctx;
    bool ok = false;

    VkSurfaceCapabilitiesKHR caps;
    VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(ctx->physical_device,
                                                                ctx->surface, &caps);
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_SURFACE_LOST_KHR)
            vk_state.surface_lost = true;
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        return VK_Check(result, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    }

    uint32_t format_count = 0;
    result = vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->physical_device, ctx->surface,
                                                  &format_count, NULL);
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_SURFACE_LOST_KHR)
            vk_state.surface_lost = true;
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        return VK_Check(result, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    }
    if (!format_count) {
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        Com_SetLastError("Vulkan: no surface formats reported");
        return false;
    }

    VkSurfaceFormatKHR *formats = VK_AllocArray(format_count, sizeof(*formats),
                                                "surface formats");
    if (!formats) {
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        return false;
    }

    result = vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->physical_device, ctx->surface,
                                                  &format_count, formats);
    if (result != VK_SUCCESS) {
        Z_Free(formats);
        if (result == VK_ERROR_SURFACE_LOST_KHR)
            vk_state.surface_lost = true;
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        return VK_Check(result, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    }
    if (!format_count) {
        Z_Free(formats);
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        Com_SetLastError("Vulkan: no surface formats reported");
        return false;
    }

    r_hdr_output_mode_t chosen_hdr_mode = R_HDR_OUT_SDR;
    VkSurfaceFormatKHR chosen_format = VK_ChooseSurfaceFormat(formats, format_count, &chosen_hdr_mode);
    Z_Free(formats);

    uint32_t present_count = 0;
    result = vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->physical_device, ctx->surface,
                                                       &present_count, NULL);
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_SURFACE_LOST_KHR)
            vk_state.surface_lost = true;
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        return VK_Check(result, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    }
    if (!present_count) {
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        Com_SetLastError("Vulkan: no present modes reported");
        return false;
    }

    VkPresentModeKHR *present_modes = VK_AllocArray(present_count, sizeof(*present_modes),
                                                    "present modes");
    if (!present_modes) {
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        return false;
    }

    result = vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->physical_device, ctx->surface,
                                                       &present_count, present_modes);
    if (result != VK_SUCCESS) {
        Z_Free(present_modes);
        if (result == VK_ERROR_SURFACE_LOST_KHR)
            vk_state.surface_lost = true;
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        return VK_Check(result, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    }
    if (!present_count) {
        Z_Free(present_modes);
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        Com_SetLastError("Vulkan: no present modes reported");
        return false;
    }

    const int vsync_mode = vk_r_vsync ? Cvar_ClampInteger(vk_r_vsync, -1, 1) : 1;
    VkPresentModeKHR present_mode =
        VK_ChoosePresentMode(present_modes, present_count, vsync_mode);
    Z_Free(present_modes);

    VkExtent2D extent = VK_ChooseSwapExtent(&caps, width, height);
    if (!extent.width || !extent.height) {
        if (old_swapchain)
            vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
        Com_SetLastError("Vulkan: swapchain extent is zero");
        return false;
    }
    (void)ok;

    uint32_t image_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && image_count > caps.maxImageCount) {
        image_count = caps.maxImageCount;
    }

    VkImageUsageFlags image_usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    vk_screenshot_supported =
        (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    if (vk_screenshot_supported) {
        image_usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    const bool swapchain_supports_transfer_dst =
        (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;
    if (swapchain_supports_transfer_dst) {
        image_usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }

    VkFormatProperties scene_format_properties;
    vkGetPhysicalDeviceFormatProperties(ctx->physical_device, chosen_format.format,
                                        &scene_format_properties);
    VkFormatProperties linear_scene_format_properties;
    vkGetPhysicalDeviceFormatProperties(ctx->physical_device,
                                        VK_FORMAT_R16G16B16A16_SFLOAT,
                                        &linear_scene_format_properties);
    const VkFormatFeatureFlags linear_scene_required =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    ctx->scene_offscreen_supported =
        (scene_format_properties.optimalTilingFeatures &
         linear_scene_required) == linear_scene_required;
    const VkFormatFeatureFlags scaled_scene_blit_required =
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    ctx->scaled_scene_blit_supported = swapchain_supports_transfer_dst &&
        (scene_format_properties.optimalTilingFeatures &
         scaled_scene_blit_required) == scaled_scene_blit_required;
    ctx->swapchain_transfer_dst_supported = swapchain_supports_transfer_dst;
    ctx->linear_scene_format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ctx->linear_scene_supported =
        (linear_scene_format_properties.optimalTilingFeatures &
         linear_scene_required) == linear_scene_required;
    const VkFormatFeatureFlags linear_scene_mip_required =
        linear_scene_required | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    ctx->linear_scene_mips_supported =
        (linear_scene_format_properties.optimalTilingFeatures &
         linear_scene_mip_required) == linear_scene_mip_required;
    ctx->linear_scene_mip_levels = 1;
    if (!ctx->linear_scene_supported) {
        Com_WPrintf("Vulkan: R16G16B16A16 float scene target unsupported; "
                    "HDR scene path remains disabled.\n");
    }
    const bool swapchain_supports_transfer_src =
        (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    ctx->presentation_scene_copy_supported = swapchain_supports_transfer_src &&
        (scene_format_properties.optimalTilingFeatures &
         VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;

    ctx->swapchain.compatible_present_mode_count = 0;
    ctx->swapchain.present_mode_change_pending = false;
    ctx->swapchain.next_present_id = 0;
    ctx->swapchain.full_screen_exclusive_active = false;

    void *swapchain_pnext = NULL;
#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    VkSurfaceFullScreenExclusiveWin32InfoEXT fse_win32_info = {
        .sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT,
    };
    VkSurfaceFullScreenExclusiveInfoEXT fse_info = {
        .sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT,
        .fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT,
    };
    bool want_fse = ctx->full_screen_exclusive_supported &&
        ctx->acquire_full_screen_exclusive &&
        vk_r_exclusive_fullscreen && vk_r_exclusive_fullscreen->integer != 0 &&
        VID_GetDisplayMode() == VID_MODE_EXCLUSIVE &&
        vk_state.native_window.platform == VID_NATIVE_WIN32 &&
        vk_state.native_window.handle.win32.hwnd != NULL;
    if (want_fse) {
        HMONITOR hmon = MonitorFromWindow((HWND)vk_state.native_window.handle.win32.hwnd,
                                          MONITOR_DEFAULTTONEAREST);
        if (hmon) {
            fse_win32_info.hmonitor = hmon;
            fse_win32_info.pNext = swapchain_pnext;
            fse_info.pNext = &fse_win32_info;
            swapchain_pnext = &fse_info;
        } else {
            want_fse = false;
        }
    }
#endif
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) && defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
    VkSwapchainPresentModesCreateInfoEXT present_modes_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_EXT,
    };
    if (ctx->swapchain_maintenance1_supported) {
        PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR get_surf_caps2 =
            (PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR)vkGetInstanceProcAddr(
                ctx->instance, "vkGetPhysicalDeviceSurfaceCapabilities2KHR");
        if (get_surf_caps2) {
            VkSurfacePresentModeEXT query_mode = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_EXT,
                .presentMode = present_mode,
            };
            VkPhysicalDeviceSurfaceInfo2KHR surf_info = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,
                .pNext = &query_mode,
                .surface = ctx->surface,
            };
            VkSurfacePresentModeCompatibilityEXT compat = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_EXT,
            };
            VkSurfaceCapabilities2KHR caps2 = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR,
                .pNext = &compat,
            };
            if (get_surf_caps2(ctx->physical_device, &surf_info, &caps2) == VK_SUCCESS &&
                compat.presentModeCount > 0) {
                uint32_t cap = min(compat.presentModeCount, (uint32_t)q_countof(ctx->swapchain.compatible_present_modes));
                compat.presentModeCount = cap;
                compat.pPresentModes = ctx->swapchain.compatible_present_modes;
                if (get_surf_caps2(ctx->physical_device, &surf_info, &caps2) == VK_SUCCESS &&
                    compat.presentModeCount > 0) {
                    bool has_initial = false;
                    for (uint32_t i = 0; i < compat.presentModeCount; ++i) {
                        if (ctx->swapchain.compatible_present_modes[i] == present_mode) {
                            has_initial = true;
                            break;
                        }
                    }
                    if (has_initial && compat.presentModeCount > 1) {
                        ctx->swapchain.compatible_present_mode_count = compat.presentModeCount;
                        present_modes_info.presentModeCount = compat.presentModeCount;
                        present_modes_info.pPresentModes = ctx->swapchain.compatible_present_modes;
                        swapchain_pnext = &present_modes_info;
                    }
                }
            }
        }
    }
#endif

    VkSwapchainCreateInfoKHR create_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .pNext = swapchain_pnext,
        .surface = ctx->surface,
        .minImageCount = image_count,
        .imageFormat = chosen_format.format,
        .imageColorSpace = chosen_format.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = image_usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = present_mode,
        .clipped = VK_TRUE,
        .oldSwapchain = old_swapchain,
    };

    result = vkCreateSwapchainKHR(ctx->device, &create_info, NULL, &ctx->swapchain.handle);
    if (old_swapchain) {
        vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL);
    }
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_SURFACE_LOST_KHR)
            vk_state.surface_lost = true;
        return VK_Check(result, "vkCreateSwapchainKHR");
    }

#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    if (want_fse && ctx->acquire_full_screen_exclusive) {
        VkResult fse_res = ctx->acquire_full_screen_exclusive(ctx->device, ctx->swapchain.handle);
        ctx->swapchain.full_screen_exclusive_active = (fse_res == VK_SUCCESS);
        if (fse_res != VK_SUCCESS) {
            Com_DPrintf("Vulkan: vkAcquireFullScreenExclusiveModeEXT returned %d; continuing in flip-model.\n",
                        (int)fse_res);
        }
    }
#endif

    result = vkGetSwapchainImagesKHR(ctx->device, ctx->swapchain.handle, &image_count, NULL);
    if (result != VK_SUCCESS) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkGetSwapchainImagesKHR");
    }
    if (!image_count) {
        Com_SetLastError("Vulkan: no swapchain images reported");
        VK_DestroySwapchain(ctx);
        return false;
    }

    ctx->swapchain.images = VK_AllocArray(image_count, sizeof(*ctx->swapchain.images),
                                          "swapchain images");
    if (!ctx->swapchain.images) {
        VK_DestroySwapchain(ctx);
        return false;
    }

    result = vkGetSwapchainImagesKHR(ctx->device, ctx->swapchain.handle, &image_count,
                                     ctx->swapchain.images);
    if (result != VK_SUCCESS) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkGetSwapchainImagesKHR");
    }
    if (!image_count) {
        Com_SetLastError("Vulkan: no swapchain images reported");
        VK_DestroySwapchain(ctx);
        return false;
    }

    ctx->swapchain.image_count = image_count;
    ctx->swapchain.format = chosen_format.format;
    ctx->swapchain.color_space = chosen_format.colorSpace;
    ctx->swapchain.present_mode = present_mode;
    ctx->hdr_output_mode = chosen_hdr_mode;
    ctx->swapchain.extent = extent;
#ifdef VK_EXT_HDR_METADATA_EXTENSION_NAME
    if (ctx->hdr_output_mode != R_HDR_OUT_SDR && ctx->set_hdr_metadata) {
        const float max_nits = vk_r_hdrOutputMaxNits
            ? R_HdrOutput_ClampMaxNits(vk_r_hdrOutputMaxNits->value)
            : R_HDR_MAX_NITS_DEFAULT;
        const float paper_white = VID_GetEffectivePaperWhiteNits(
            vk_r_hdrOutputPaperWhite ? vk_r_hdrOutputPaperWhite->value : R_HDR_PAPER_WHITE_DEFAULT);
        const bool is_2020 = (ctx->hdr_output_mode == R_HDR_OUT_HDR10_PQ);
        VkHdrMetadataEXT meta = {
            .sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
            .displayPrimaryRed   = is_2020 ? (VkXYColorEXT){ 0.708f, 0.292f } : (VkXYColorEXT){ 0.640f, 0.330f },
            .displayPrimaryGreen = is_2020 ? (VkXYColorEXT){ 0.170f, 0.797f } : (VkXYColorEXT){ 0.300f, 0.600f },
            .displayPrimaryBlue  = is_2020 ? (VkXYColorEXT){ 0.131f, 0.046f } : (VkXYColorEXT){ 0.150f, 0.060f },
            .whitePoint          = { 0.3127f, 0.3290f },
            .maxLuminance        = max_nits,
            .minLuminance        = 0.001f,
            .maxContentLightLevel      = max_nits,
            .maxFrameAverageLightLevel = paper_white,
        };
        ctx->set_hdr_metadata(ctx->device, 1, &ctx->swapchain.handle, &meta);
    }
#endif
    ctx->frame_count = min((uint32_t)VK_MAX_FRAMES_IN_FLIGHT, image_count);
    if (!ctx->frame_count) {
        Com_SetLastError("Vulkan: swapchain has no usable frame contexts");
        VK_DestroySwapchain(ctx);
        return false;
    }

    cvar_t *vk_hdr_startup = Cvar_Get("vk_hdr", "0",
                                      CVAR_ARCHIVE | CVAR_REFRESH);
    cvar_t *vk_bloom_startup = Cvar_Get("vk_bloom", "1", CVAR_ARCHIVE);
    const bool allow_direct_scene = !vk_r_direct_scene_sample ||
        vk_r_direct_scene_sample->integer != 0;
    ctx->opaque_cull_enabled = !vk_r_cull_opaque ||
        vk_r_cull_opaque->integer != 0;
    ctx->scene_bloom_mrt_active = false;
    ctx->direct_scene_sample_active = false;
    ctx->scene_extent = extent;
    ctx->scene_format = chosen_format.format;
    ctx->scene_is_float = false;
    const VkExtent2D active_extent = VK_ActiveExtent(ctx);
    VK_UpdateResolutionScale((int)active_extent.width, (int)active_extent.height);
    const VkExtent2D scaled_extent = VK_ResolutionScaleExtent(active_extent);
    const bool scale_requested = scaled_extent.width != extent.width ||
        scaled_extent.height != extent.height;
    if (((vk_hdr_startup && vk_hdr_startup->integer) ||
         VK_IsLinearPipeline() ||
         ctx->hdr_output_mode != R_HDR_OUT_SDR) &&
        ctx->linear_scene_supported) {
        ctx->scene_format = ctx->linear_scene_format;
        ctx->scene_is_float = true;
        ctx->scene_offscreen_supported = true;
    }
    if (scale_requested && !ctx->scene_is_float) {
        if (ctx->scene_offscreen_supported) {
            ctx->scene_extent = scaled_extent;
        } else {
            Com_WPrintf("Vulkan: swapchain format cannot support sampled "
                        "offscreen resolution scaling; rendering at native resolution.\n");
        }
    } else if (ctx->scene_is_float) {
        ctx->scene_extent = scaled_extent;
    }
    const bool bloom_offscreen = allow_direct_scene &&
        ctx->scene_offscreen_supported &&
        vk_bloom_startup && vk_bloom_startup->integer != 0;
    const bool rt_offscreen = ctx->scene_offscreen_supported &&
        VK_RT_RequestedMode() != VK_RT_MODE_OFF;
    const bool offscreen_scene = ctx->scene_is_float ||
        ctx->scene_extent.width != extent.width ||
        ctx->scene_extent.height != extent.height ||
        bloom_offscreen || rt_offscreen;
    // Allocate up to 5 mip levels for depth-blurred mipmapped liquid refraction.
    ctx->linear_scene_mip_levels = VK_CalcLiquidRefractMipLevels(
        ctx, ctx->scene_format, ctx->scene_extent);
    if (offscreen_scene && !VK_CreateLinearSceneResources(ctx)) {
        Com_WPrintf("Vulkan: offscreen scene allocation failed; rendering at native resolution.\n");
        ctx->scene_extent = extent;
        ctx->scene_format = chosen_format.format;
        ctx->scene_is_float = false;
        ctx->scene_offscreen_supported = false;
    }
    if (!ctx->frames[0].linear_scene_image) {
        VK_CreateLiquidSceneResources(ctx);
    }

    ctx->swapchain.views = VK_AllocArray(image_count, sizeof(*ctx->swapchain.views),
                                         "swapchain image views");
    if (!ctx->swapchain.views) {
        VK_DestroySwapchain(ctx);
        return false;
    }

    for (uint32_t i = 0; i < image_count; ++i) {
        VkImageViewCreateInfo view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = ctx->swapchain.images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = ctx->swapchain.format,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };

        result = vkCreateImageView(ctx->device, &view_info, NULL, &ctx->swapchain.views[i]);
        if (result != VK_SUCCESS) {
            VK_DestroySwapchain(ctx);
            return VK_Check(result, "vkCreateImageView");
        }
    }

    ctx->swapchain.depth_format = VK_ChooseDepthFormat(ctx->physical_device);
    if (ctx->swapchain.depth_format == VK_FORMAT_UNDEFINED) {
        Com_SetLastError("Vulkan: no supported depth format found");
        VK_DestroySwapchain(ctx);
        return false;
    }
    vk_dof_supported = VK_DepthFormatSupportsSampling(
        ctx->physical_device, ctx->swapchain.depth_format);
    ctx->depth_transfer_src_supported = VK_DepthFormatSupportsLiquidCopy(
        ctx->physical_device, ctx->swapchain.depth_format);
    if (!vk_dof_supported) {
        Com_WPrintf("Vulkan: depth format is not sampleable; depth-aware DOF disabled.\n");
    }

    ctx->scene_samples = VK_SelectSceneSamples(
        ctx, ctx->scene_format, ctx->swapchain.depth_format);
    const bool scene_multisampled =
        ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT;
    if (scene_multisampled) {
        Com_Printf("Vulkan: native scene MSAA enabled at %dx.\n",
                   VK_SampleCountValue(ctx->scene_samples));
    }

    if (!VK_CreateSceneDepthAndMsaaResources(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }

    // Decouple presentation depth from scene depth whenever an offscreen scene
    // target exists so VK_RecreateSceneTargets can resize scene depth and MSAA
    // attachments freely without touching swapchain presentation framebuffers.
    if (ctx->frames[0].linear_scene_image != VK_NULL_HANDLE ||
        ctx->scene_extent.width != ctx->swapchain.extent.width ||
        ctx->scene_extent.height != ctx->swapchain.extent.height) {
        VkImageCreateInfo presentation_depth_image_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = ctx->swapchain.depth_format,
            .extent = {
                .width = ctx->swapchain.extent.width,
                .height = ctx->swapchain.extent.height,
                .depth = 1,
            },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VkImageAspectFlags depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
        if (ctx->swapchain.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
            ctx->swapchain.depth_format == VK_FORMAT_D24_UNORM_S8_UINT) {
            depth_aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
        }
        VkImageViewCreateInfo depth_view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = ctx->swapchain.depth_format,
            .subresourceRange = {
                .aspectMask = depth_aspect,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        for (uint32_t i = 0; i < ctx->frame_count; ++i) {
            vk_frame_context_t *frame = &ctx->frames[i];
            if (!VK_CreateDeviceLocalImage(ctx,
                                           &presentation_depth_image_info,
                                           &frame->presentation_depth_image,
                                           &frame->presentation_depth_memory,
                                           "vkCreateImage(presentation depth)")) {
                VK_DestroySwapchain(ctx);
                return false;
            }
            depth_view_info.image = frame->presentation_depth_image;
            result = vkCreateImageView(ctx->device, &depth_view_info, NULL,
                                       &frame->presentation_depth_view);
            if (result != VK_SUCCESS) {
                VK_DestroySwapchain(ctx);
                return VK_Check(result,
                                "vkCreateImageView(presentation depth)");
            }
        }
    }

    const bool linear_scene =
        ctx->frames[0].linear_scene_image != VK_NULL_HANDLE;
    ctx->direct_scene_sample_active = linear_scene && allow_direct_scene;
    const bool want_bloom_mrt = linear_scene && !scene_multisampled &&
        ctx->independent_blend_supported &&
        vk_bloom_startup && vk_bloom_startup->integer != 0 &&
        (!vk_r_bloom_mrt || vk_r_bloom_mrt->integer != 0);
    if (want_bloom_mrt) {
        ctx->scene_bloom_mrt_active = true;
        if (!VK_CreateBloomEmissionResources(ctx)) {
            ctx->scene_bloom_mrt_active = false;
        }
    }
    VkAttachmentDescription scene_attachments[2] = {
        {
            .format = linear_scene ? ctx->scene_format : ctx->swapchain.format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = linear_scene
                ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        },
        {
            .format = ctx->swapchain.depth_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            // The native liquid phase reuses opaque depth after its scene
            // copy, so preserve it even on frames without transparent water.
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_DepthFormatHasStencil(ctx->swapchain.depth_format)
                ? VK_ATTACHMENT_LOAD_OP_CLEAR
                : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
    };

    VkAttachmentReference color_ref = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };

    VkAttachmentReference depth_ref = {
        .attachment = 1,
        .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    };

    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref,
        .pDepthStencilAttachment = &depth_ref,
    };

    VkSubpassDependency dependencies[2] = {
        {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        },
        {
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = 0,
        },
    };

    VkRenderPassCreateInfo render_pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = q_countof(scene_attachments),
        .pAttachments = scene_attachments,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = q_countof(dependencies),
        .pDependencies = dependencies,
    };

    if (scene_multisampled) {
        if (!VK_CreateMSAASceneRenderPass(
                ctx, linear_scene ? ctx->scene_format : ctx->swapchain.format,
                ctx->swapchain.depth_format, VK_ATTACHMENT_LOAD_OP_CLEAR,
                VK_IMAGE_LAYOUT_UNDEFINED,
                linear_scene ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                             : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ATTACHMENT_LOAD_OP_CLEAR, true, false,
                &ctx->scene_render_pass,
                "vkCreateRenderPass2(scene MSAA)")) {
            VK_DestroySwapchain(ctx);
            return false;
        }
        // Keep the same attachment set and sample counts as scene_render_pass
        // so ordinary native scene pipelines and framebuffers remain usable.
        // The only difference is the depth/stencil resolve mode and MSAA
        // transient store ops, which are selected per frame after all depth
        // and liquid consumers are known.
        if (!VK_CreateMSAASceneRenderPass(
                ctx, linear_scene ? ctx->scene_format : ctx->swapchain.format,
                ctx->swapchain.depth_format, VK_ATTACHMENT_LOAD_OP_CLEAR,
                VK_IMAGE_LAYOUT_UNDEFINED,
                linear_scene ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                             : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ATTACHMENT_LOAD_OP_CLEAR, false, true,
                &ctx->scene_no_depth_resolve_render_pass,
                "vkCreateRenderPass2(scene MSAA no depth resolve)")) {
            // Resolving depth is always correct and remains the native
            // fallback if a driver rejects the optional no-resolve variant.
            Com_WPrintf("Vulkan: MSAA no-depth-resolve pass unavailable; "
                        "keeping depth resolve enabled.\n");
            ctx->scene_no_depth_resolve_render_pass = VK_NULL_HANDLE;
        }
        // Keep an entirely native one-sample companion ready for frames whose
        // depth-aware post process must consume the same scene representation
        // as OpenGL's single-sample FBO chain. Ordinary frames retain the
        // requested MSAA render pass and never pay this path's cost.
        result = vkCreateRenderPass(ctx->device, &render_pass_info, NULL,
                                    &ctx->scene_single_sample_render_pass);
        if (result != VK_SUCCESS) {
            VK_DestroySwapchain(ctx);
            return VK_Check(result,
                            "vkCreateRenderPass(scene single sample)");
        }
    } else if (ctx->scene_bloom_mrt_active) {
        VkAttachmentDescription mrt_attachments[3] = {
            scene_attachments[0],
            {
                .format = ctx->scene_format,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            },
            scene_attachments[1],
        };
        VkAttachmentReference mrt_color_refs[2] = {
            { .attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { .attachment = 1, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        };
        VkAttachmentReference mrt_depth_ref = {
            .attachment = 2,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };
        VkSubpassDescription mrt_subpass = {
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .colorAttachmentCount = q_countof(mrt_color_refs),
            .pColorAttachments = mrt_color_refs,
            .pDepthStencilAttachment = &mrt_depth_ref,
        };
        VkRenderPassCreateInfo mrt_pass_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = q_countof(mrt_attachments),
            .pAttachments = mrt_attachments,
            .subpassCount = 1,
            .pSubpasses = &mrt_subpass,
            .dependencyCount = q_countof(dependencies),
            .pDependencies = dependencies,
        };
        result = vkCreateRenderPass(ctx->device, &mrt_pass_info, NULL,
                                    &ctx->scene_render_pass);
    } else {
        result = vkCreateRenderPass(ctx->device, &render_pass_info, NULL,
                                    &ctx->scene_render_pass);
    }
    if (!ctx->scene_render_pass) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkCreateRenderPass(scene)");
    }
    VkAttachmentDescription presentation_attachments[2] = {
        scene_attachments[0], scene_attachments[1],
    };
    presentation_attachments[0].format = ctx->swapchain.format;
    presentation_attachments[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    render_pass_info.pAttachments = presentation_attachments;
    result = vkCreateRenderPass(ctx->device, &render_pass_info, NULL,
                                &ctx->presentation_render_pass);
    if (result != VK_SUCCESS) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkCreateRenderPass(presentation)");
    }

    // A compatible load pass lets native no-world entity previews overlay
    // the completed RmlUi shell without clearing its color attachment. Depth
    // is cleared because the menu preview is an independent scene, and never
    // needs to be stored afterward.
    VkAttachmentDescription overlay_attachments[2] = {
        presentation_attachments[0],
        presentation_attachments[1],
    };
    overlay_attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    overlay_attachments[0].initialLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    overlay_attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    overlay_attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    overlay_attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    overlay_attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkRenderPassCreateInfo overlay_render_pass_info = render_pass_info;
    overlay_render_pass_info.pAttachments = overlay_attachments;
    result = vkCreateRenderPass(ctx->device, &overlay_render_pass_info, NULL,
                                &ctx->presentation_overlay_render_pass);
    if (result != VK_SUCCESS) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkCreateRenderPass(preview overlay)");
    }

    // Transparent warp surfaces run after the opaque scene has been copied to
    // a sampled image. This pass loads both color and depth, retaining correct
    // depth rejection without feedback-looping the swapchain image.
    VkAttachmentDescription liquid_attachments[2] = {
        scene_attachments[0],
        scene_attachments[1],
    };
    liquid_attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    liquid_attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    liquid_attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    liquid_attachments[1].initialLayout =
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkRenderPassCreateInfo liquid_render_pass_info = render_pass_info;
    liquid_render_pass_info.pAttachments = liquid_attachments;
    // Keep this pass compatible with the base scene pipelines. Explicit image
    // barriers bracket the scene copy and the preserved depth attachment.
    liquid_render_pass_info.pDependencies = dependencies;
    if (scene_multisampled) {
        if (!VK_CreateMSAASceneRenderPass(
                ctx, linear_scene ? ctx->scene_format : ctx->swapchain.format,
                ctx->swapchain.depth_format, VK_ATTACHMENT_LOAD_OP_LOAD,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                linear_scene ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                             : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ATTACHMENT_LOAD_OP_LOAD, true, false,
                &ctx->scene_load_render_pass,
                "vkCreateRenderPass2(scene load MSAA)")) {
            VK_DestroySwapchain(ctx);
            return false;
        }
        result = vkCreateRenderPass(
            ctx->device, &liquid_render_pass_info, NULL,
            &ctx->scene_single_sample_load_render_pass);
        if (result != VK_SUCCESS) {
            VK_DestroySwapchain(ctx);
            return VK_Check(result,
                            "vkCreateRenderPass(scene single sample load)");
        }
    } else if (ctx->scene_bloom_mrt_active) {
        VkAttachmentDescription mrt_liquid_attachments[3] = {
            liquid_attachments[0],
            {
                .format = ctx->scene_format,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            },
            liquid_attachments[1],
        };
        VkAttachmentReference mrt_color_refs[2] = {
            { .attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { .attachment = 1, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        };
        VkAttachmentReference mrt_depth_ref = {
            .attachment = 2,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };
        VkSubpassDescription mrt_subpass = {
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .colorAttachmentCount = q_countof(mrt_color_refs),
            .pColorAttachments = mrt_color_refs,
            .pDepthStencilAttachment = &mrt_depth_ref,
        };
        VkRenderPassCreateInfo mrt_liquid_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = q_countof(mrt_liquid_attachments),
            .pAttachments = mrt_liquid_attachments,
            .subpassCount = 1,
            .pSubpasses = &mrt_subpass,
            .dependencyCount = q_countof(dependencies),
            .pDependencies = dependencies,
        };
        result = vkCreateRenderPass(ctx->device, &mrt_liquid_info, NULL,
                                    &ctx->scene_load_render_pass);
    } else {
        result = vkCreateRenderPass(ctx->device, &liquid_render_pass_info,
                                    NULL, &ctx->scene_load_render_pass);
    }
    if (!ctx->scene_load_render_pass) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkCreateRenderPass(scene load)");
    }
    VkAttachmentDescription presentation_load_attachments[2] = {
        presentation_attachments[0], presentation_attachments[1],
    };
    // Final fullscreen composition (and CRT) overwrites every swapchain pixel
    // with an opaque fullscreen triangle and merges 2D UI in the same pass,
    // never reading the previous swapchain color or reading/writing depth.
    presentation_load_attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    presentation_load_attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    presentation_load_attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    presentation_load_attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    presentation_load_attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    presentation_load_attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    presentation_load_attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkRenderPassCreateInfo presentation_load_render_pass_info = render_pass_info;
    presentation_load_render_pass_info.pAttachments = presentation_load_attachments;
    presentation_load_render_pass_info.pDependencies = dependencies;
    result = vkCreateRenderPass(ctx->device,
                                &presentation_load_render_pass_info, NULL,
                                &ctx->presentation_load_render_pass);
    if (result != VK_SUCCESS) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkCreateRenderPass(presentation load)");
    }

    // Optional accelerated bloom source. When MRT bloom is active, images were
    // already allocated above; otherwise create the fallback replay pass here.
    if (!ctx->scene_bloom_mrt_active) {
        VK_CreateBloomEmissionResources(ctx);
    }

    if (linear_scene && !VK_CreateLinearSceneFramebuffers(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }

    for (uint32_t frame_index = 0; frame_index < ctx->frame_count; ++frame_index) {
        vk_frame_context_t *frame = &ctx->frames[frame_index];
        frame->framebuffers = VK_AllocArray(image_count,
                                            sizeof(*frame->framebuffers),
                                            "frame-context swapchain framebuffers");
        if (!frame->framebuffers) {
            VK_DestroySwapchain(ctx);
            return false;
        }
        if (scene_multisampled && !linear_scene) {
            frame->msaa_framebuffers = VK_AllocArray(
                image_count, sizeof(*frame->msaa_framebuffers),
                "frame-context MSAA swapchain framebuffers");
            if (!frame->msaa_framebuffers) {
                VK_DestroySwapchain(ctx);
                return false;
            }
        }
        for (uint32_t image_index = 0; image_index < image_count; ++image_index) {
            VkImageView framebuffer_attachments[] = {
                ctx->swapchain.views[image_index],
                VK_PresentationDepthView(frame),
            };
            VkFramebufferCreateInfo framebuffer_info = {
                .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                .renderPass = ctx->presentation_render_pass,
                .attachmentCount = q_countof(framebuffer_attachments),
                .pAttachments = framebuffer_attachments,
                .width = ctx->swapchain.extent.width,
                .height = ctx->swapchain.extent.height,
                .layers = 1,
            };
            result = vkCreateFramebuffer(ctx->device, &framebuffer_info, NULL,
                                         &frame->framebuffers[image_index]);
            if (result != VK_SUCCESS) {
                VK_DestroySwapchain(ctx);
                return VK_Check(result, "vkCreateFramebuffer");
            }
            if (frame->msaa_framebuffers) {
                VkImageView msaa_attachments[] = {
                    frame->msaa_color_view,
                    frame->msaa_depth_view,
                    ctx->swapchain.views[image_index],
                    frame->depth_view,
                };
                framebuffer_info.renderPass = ctx->scene_render_pass;
                framebuffer_info.attachmentCount = q_countof(msaa_attachments);
                framebuffer_info.pAttachments = msaa_attachments;
                result = vkCreateFramebuffer(ctx->device, &framebuffer_info,
                                             NULL,
                                             &frame->msaa_framebuffers[image_index]);
                if (result != VK_SUCCESS) {
                    VK_DestroySwapchain(ctx);
                    return VK_Check(result,
                                    "vkCreateFramebuffer(scene MSAA)");
                }
            }
        }
    }

    if (!ctx->command_pool) {
        Com_SetLastError("Vulkan: command pool unavailable during swapchain creation");
        VK_DestroySwapchain(ctx);
        return false;
    }

    VkCommandBufferAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = ctx->frame_count,
    };

    VkCommandBuffer command_buffers[VK_MAX_FRAMES_IN_FLIGHT] = { VK_NULL_HANDLE };
    result = vkAllocateCommandBuffers(ctx->device, &alloc_info, command_buffers);
    if (result != VK_SUCCESS) {
        VK_DestroySwapchain(ctx);
        return VK_Check(result, "vkAllocateCommandBuffers");
    }
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        ctx->frames[i].command_buffer = command_buffers[i];
    }

    VkSemaphoreCreateInfo sem_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };

    // A presentation wait may outlive the queue-submission fence. Associate
    // the render-finished semaphore with the acquired swapchain image so it is
    // not reused until presentation has released that image.
    ctx->swapchain.render_finished = VK_AllocArray(
        image_count, sizeof(*ctx->swapchain.render_finished),
        "render-finished semaphores");
    if (!ctx->swapchain.render_finished) {
        VK_DestroySwapchain(ctx);
        return false;
    }
    for (uint32_t i = 0; i < image_count; ++i) {
        result = vkCreateSemaphore(ctx->device, &sem_info, NULL,
                                   &ctx->swapchain.render_finished[i]);
        if (result != VK_SUCCESS) {
            VK_DestroySwapchain(ctx);
            return VK_Check(result, "vkCreateSemaphore(render finished)");
        }
    }

    VkFenceCreateInfo fence_info = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };

    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_frame_context_t *frame = &ctx->frames[i];
        result = vkCreateSemaphore(ctx->device, &sem_info, NULL,
                                   &frame->image_available);
        if (result != VK_SUCCESS) {
            VK_DestroySwapchain(ctx);
            return VK_Check(result, "vkCreateSemaphore(image available)");
        }
        result = vkCreateFence(ctx->device, &fence_info, NULL,
                               &frame->in_flight_fence);
        if (result != VK_SUCCESS) {
            VK_DestroySwapchain(ctx);
            return VK_Check(result, "vkCreateFence");
        }
    }

    ctx->swapchain.image_frame_slots = VK_AllocArray(
        image_count, sizeof(*ctx->swapchain.image_frame_slots),
        "swapchain image frame ownership");
    ctx->swapchain.image_presented = VK_AllocArray(
        image_count, sizeof(*ctx->swapchain.image_presented),
        "swapchain image presentation state");
    if (!ctx->swapchain.image_frame_slots || !ctx->swapchain.image_presented) {
        VK_DestroySwapchain(ctx);
        return false;
    }
    for (uint32_t i = 0; i < image_count; ++i) {
        ctx->swapchain.image_frame_slots[i] = VK_INVALID_FRAME_SLOT;
        ctx->swapchain.image_presented[i] = false;
    }
    ctx->current_frame = 0;
    return true;
}

static bool VK_RecreateSwapchain(uint32_t width, uint32_t height)
{
    vk_context_t *ctx = &vk_state.ctx;

    if (!ctx->device || vk_state.device_lost)
        return false;

    if (width < 4 || height < 4) {
        vk_state.swapchain_dirty = true;
        return false;
    }

    vkDeviceWaitIdle(ctx->device);

    VkSwapchainKHR old_swapchain = VK_NULL_HANDLE;
    if (vk_state.surface_lost || ctx->surface == VK_NULL_HANDLE) {
        VK_DestroySwapchain(ctx);
        VK_DestroySurfaceHandle(ctx);
        vid_native_window_t native;
        if (!VK_QueryNativeWindow(&native)) {
            vk_state.swapchain_dirty = true;
            return false;
        }
        vk_state.native_window = native;
        if (!VK_CreateSurface()) {
            vk_state.swapchain_dirty = true;
            return false;
        }
        vk_state.surface_lost = false;
    } else {
        old_swapchain = VK_DestroySwapchainDependents(ctx);
    }

    ctx->retro_3d_pipelines_active = VK_PostProcess_Retro3DActive();

    const uint64_t t_sc0 = Sys_Microseconds();
    uint64_t t_sc_step = t_sc0;
#define VK_SC_LOG_STEP(lbl) do { \
    const uint64_t t_now = Sys_Microseconds(); \
    Com_DDPrintf("VK_Swapchain: %-20s %.1f ms (total %.1f ms)\n", (lbl), \
                 (double)(t_now - t_sc_step) / 1000.0, (double)(t_now - t_sc0) / 1000.0); \
    t_sc_step = t_now; \
} while (0)

    if (!VK_CreateSwapchain(width, height, old_swapchain)) {
        vk_state.swapchain_dirty = true;
        return false;
    }
    VK_SC_LOG_STEP("CreateSwapchain");

    if (!VK_World_CreateSwapchainResources(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }
    VK_SC_LOG_STEP("World_SwapRes");

    if (!VK_Entity_CreateSwapchainResources(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }
    if (!VK_EnhancedFX_CreateSwapchainResources(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }
    VK_SC_LOG_STEP("Entity_SwapRes");

    // Pre-warm active shadow-filter specialized pipelines during swapchain
    // creation (in parallel using seeded caches) so the first 3D frame never
    // stalls for seconds compiling shader variants synchronously. Skip eager
    // prewarm on CPU software Vulkan drivers (e.g. lavapipe) so startup stays
    // bounded and shadow-spec pipelines compile lazily only if used.
    if (ctx->device_type != VK_PHYSICAL_DEVICE_TYPE_CPU) {
        const int prewarm_spec = VK_Shadow_ActiveFilterSpec();
        if (prewarm_spec >= 0) {
            VK_World_EnsureShadowSpecPipelines(prewarm_spec);
            VK_Entity_EnsureShadowSpecPipelines(prewarm_spec);
        }
    }
    VK_SC_LOG_STEP("ShadowSpecPrewarm");

    if (!VK_Debug_CreateSwapchainResources(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }

    if (!VK_UI_CreateSwapchainResources(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }
    VK_SC_LOG_STEP("UI_SwapRes");

    if (!VK_PostProcess_CreateSwapchainResources(ctx)) {
        VK_DestroySwapchain(ctx);
        return false;
    }
    VK_RT_CreateSwapchainResources(ctx);
    VK_SC_LOG_STEP("PostProcess_SwapRes");
#undef VK_SC_LOG_STEP

    VK_Debug_UpdateCapabilities(
        vk_screenshot_supported,
        VK_DepthFormatHasStencil(ctx->swapchain.depth_format),
        vk_dof_supported);

    vk_state.swapchain_dirty = false;
    return true;
}

/* VK_WaitForSubmittedFrames declared in vk_local.h */

static void VK_Screenshot_DestroyBuffer(void)
{
    vk_context_t *ctx = &vk_state.ctx;

    if (vk_screenshot_buffer) {
        vkDestroyBuffer(ctx->device, vk_screenshot_buffer, NULL);
        vk_screenshot_buffer = VK_NULL_HANDLE;
    }
    if (vk_screenshot_memory) {
        vkFreeMemory(ctx->device, vk_screenshot_memory, NULL);
        vk_screenshot_memory = VK_NULL_HANDLE;
    }
    vk_screenshot_capacity = 0;
}

static bool VK_Screenshot_EnsureBuffer(VkDeviceSize size)
{
    vk_context_t *ctx = &vk_state.ctx;

    if (!size) {
        Com_SetLastError("Vulkan: zero-sized screenshot readback buffer");
        return false;
    }

    if (vk_screenshot_buffer && vk_screenshot_capacity >= size) {
        return true;
    }

    VK_Screenshot_DestroyBuffer();

    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Check(vkCreateBuffer(ctx->device, &buffer_info, NULL,
                                 &vk_screenshot_buffer),
                  "vkCreateBuffer(screenshot)")) {
        return false;
    }

    VkMemoryRequirements reqs;
    vkGetBufferMemoryRequirements(ctx->device, vk_screenshot_buffer, &reqs);

    uint32_t memory_type = VK_FindMemoryType(ctx->physical_device,
                                             reqs.memoryTypeBits,
                                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memory_type == UINT32_MAX) {
        Com_EPrintf("Vulkan screenshot: no host-visible memory type\n");
        VK_Screenshot_DestroyBuffer();
        return false;
    }

    VkMemoryAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = reqs.size,
        .memoryTypeIndex = memory_type,
    };
    if (!VK_Check(vkAllocateMemory(ctx->device, &alloc_info, NULL,
                                   &vk_screenshot_memory),
                  "vkAllocateMemory(screenshot)")) {
        VK_Screenshot_DestroyBuffer();
        return false;
    }
    if (!VK_Check(vkBindBufferMemory(ctx->device, vk_screenshot_buffer,
                                     vk_screenshot_memory, 0),
                  "vkBindBufferMemory(screenshot)")) {
        VK_Screenshot_DestroyBuffer();
        return false;
    }

    vk_screenshot_capacity = size;
    return true;
}

static void VK_Screenshot_RecordCopy(VkCommandBuffer cmd, uint32_t image_index)
{
    vk_context_t *ctx = &vk_state.ctx;
    VkImage image = ctx->swapchain.images[image_index];

    VkImageMemoryBarrier to_transfer = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &to_transfer);

    VkBufferImageCopy region = {
        .imageSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .layerCount = 1,
        },
        .imageExtent = {
            .width = ctx->swapchain.extent.width,
            .height = ctx->swapchain.extent.height,
            .depth = 1,
        },
    };
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           vk_screenshot_buffer, 1, &region);

    VkBufferMemoryBarrier host_read = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = vk_screenshot_buffer,
        .size = VK_WHOLE_SIZE,
    };
    VkImageMemoryBarrier to_present = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .dstAccessMask = 0,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT |
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                         0, NULL, 1, &host_read, 1, &to_present);
}

static void VK_Screenshot_Complete(void)
{
    vk_context_t *ctx = &vk_state.ctx;

    vk_screenshot_armed = false;
    vk_screenshot_pending = false;

    if (!VK_WaitForSubmittedFrames(ctx, "vkWaitForFences(screenshot)")) {
        return;
    }

    uint32_t width = ctx->swapchain.extent.width;
    uint32_t height = ctx->swapchain.extent.height;
    const size_t src_bpp = (ctx->swapchain.format == VK_FORMAT_R16G16B16A16_SFLOAT) ? 8u : 4u;
    size_t src_bytes = 0;
    size_t rgb_bytes = 0;
    size_t row_stride = 0;
    if (!VK_ImageBytes(width, height, src_bpp, &src_bytes, "screenshot readback") ||
        !VK_ImageBytes(width, height, 3, &rgb_bytes, "screenshot RGB conversion") ||
        !VK_ArrayBytes((size_t)width, 3, &row_stride, "screenshot row stride")) {
        Com_EPrintf("Vulkan screenshot: image dimensions are too large\n");
        return;
    }
    if (width > (uint32_t)INT_MAX || height > (uint32_t)INT_MAX ||
        row_stride > (size_t)INT_MAX) {
        Com_EPrintf("Vulkan screenshot: image dimensions exceed writer limits\n");
        return;
    }

    size_t pixel_count = (size_t)width * (size_t)height;

    const VkFormat fmt = ctx->swapchain.format;
    const bool is_bgra = (fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB);
    const bool is_rgba = (fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_R8G8B8A8_SRGB);
    const bool is_scrgb = (fmt == VK_FORMAT_R16G16B16A16_SFLOAT);
    const bool is_pq10 = (fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    if (!is_bgra && !is_rgba && !is_scrgb && !is_pq10) {
        Com_EPrintf("Vulkan screenshot: unsupported swapchain format %d\n", (int)fmt);
        return;
    }

    void *mapped = NULL;
    if (!VK_Check(vkMapMemory(ctx->device, vk_screenshot_memory, 0,
                              VK_WHOLE_SIZE, 0, &mapped),
                  "vkMapMemory(screenshot)")) {
        return;
    }

    const float paper_white = VID_GetEffectivePaperWhiteNits(
        vk_r_hdrOutputPaperWhite ? vk_r_hdrOutputPaperWhite->value : R_HDR_PAPER_WHITE_DEFAULT);

    if (vk_screenshot_fmt == VK_SCREENSHOT_PFM) {
        float *lin_rgb = Z_TagMalloc(pixel_count * 3u * sizeof(float), TAG_RENDERER);
        if (!lin_rgb) {
            vkUnmapMemory(ctx->device, vk_screenshot_memory);
            Com_EPrintf("Vulkan screenshot: out of memory for PFM export\n");
            return;
        }
        if (is_scrgb) {
            const uint16_t *src16 = (const uint16_t *)mapped;
            const float scale = R_HDR_SCRGB_REF_NITS / paper_white;
            for (size_t i = 0; i < pixel_count; ++i) {
                lin_rgb[i * 3 + 0] = max(VK_HalfToFloat(src16[i * 4 + 0]) * scale, 0.0f);
                lin_rgb[i * 3 + 1] = max(VK_HalfToFloat(src16[i * 4 + 1]) * scale, 0.0f);
                lin_rgb[i * 3 + 2] = max(VK_HalfToFloat(src16[i * 4 + 2]) * scale, 0.0f);
            }
        } else if (is_pq10) {
            const uint32_t *src32 = (const uint32_t *)mapped;
            const float inv_pw = 1.0f / paper_white;
            for (size_t i = 0; i < pixel_count; ++i) {
                uint32_t p = src32[i];
                float r = (float)(p & 0x3FFu) * (1.0f / 1023.0f);
                float g = (float)((p >> 10) & 0x3FFu) * (1.0f / 1023.0f);
                float b = (float)((p >> 20) & 0x3FFu) * (1.0f / 1023.0f);
                lin_rgb[i * 3 + 0] = R_Hdr_PQToNits(r) * inv_pw;
                lin_rgb[i * 3 + 1] = R_Hdr_PQToNits(g) * inv_pw;
                lin_rgb[i * 3 + 2] = R_Hdr_PQToNits(b) * inv_pw;
            }
        } else {
            const byte *src = (const byte *)mapped;
            for (size_t i = 0; i < pixel_count; ++i, src += 4) {
                byte r8 = is_bgra ? src[2] : src[0];
                byte g8 = src[1];
                byte b8 = is_bgra ? src[0] : src[2];
                lin_rgb[i * 3 + 0] = R_Hdr_SrgbToLinear((float)r8 * (1.0f / 255.0f));
                lin_rgb[i * 3 + 1] = R_Hdr_SrgbToLinear((float)g8 * (1.0f / 255.0f));
                lin_rgb[i * 3 + 2] = R_Hdr_SrgbToLinear((float)b8 * (1.0f / 255.0f));
            }
        }
        vkUnmapMemory(ctx->device, vk_screenshot_memory);
        const bool ok_pfm = R_Hdr_WritePFM(vk_screenshot_path, (int)width, (int)height, lin_rgb, true);
        Z_Free(lin_rgb);
        if (!ok_pfm) {
            Com_EPrintf("Couldn't write %s\n", vk_screenshot_path);
            return;
        }
        Com_Printf("Wrote %s (%ux%u linear HDR PFM)\n", vk_screenshot_path, width, height);
        return;
    }

    byte *rgb = Z_TagMalloc(rgb_bytes, TAG_RENDERER);
    if (!rgb) {
        vkUnmapMemory(ctx->device, vk_screenshot_memory);
        Com_EPrintf("Vulkan screenshot: out of memory for RGB conversion\n");
        return;
    }

    byte *dst = rgb;
    if (is_scrgb) {
        const uint16_t *src16 = (const uint16_t *)mapped;
        const float scale = R_HDR_SCRGB_REF_NITS / paper_white;
        for (size_t i = 0; i < pixel_count; ++i, dst += 3) {
            for (int c = 0; c < 3; ++c) {
                float lin = max(VK_HalfToFloat(src16[i * 4 + c]) * scale, 0.0f);
                float mapped_sdr = lin / (1.0f + max(lin - 0.8f, 0.0f));
                int v = (int)(R_Hdr_LinearToSrgb(Q_clipf(mapped_sdr, 0.0f, 1.0f)) * 255.0f + 0.5f);
                dst[c] = (byte)Q_clip(v, 0, 255);
            }
        }
    } else if (is_pq10) {
        const uint32_t *src32 = (const uint32_t *)mapped;
        const float inv_pw = 1.0f / paper_white;
        for (size_t i = 0; i < pixel_count; ++i, dst += 3) {
            uint32_t p = src32[i];
            float pq[3] = {
                (float)(p & 0x3FFu) * (1.0f / 1023.0f),
                (float)((p >> 10) & 0x3FFu) * (1.0f / 1023.0f),
                (float)((p >> 20) & 0x3FFu) * (1.0f / 1023.0f),
            };
            for (int c = 0; c < 3; ++c) {
                float lin = R_Hdr_PQToNits(pq[c]) * inv_pw;
                float mapped_sdr = lin / (1.0f + max(lin - 0.8f, 0.0f));
                int v = (int)(R_Hdr_LinearToSrgb(Q_clipf(mapped_sdr, 0.0f, 1.0f)) * 255.0f + 0.5f);
                dst[c] = (byte)Q_clip(v, 0, 255);
            }
        }
    } else {
        const byte *src = (const byte *)mapped;
        for (size_t i = 0; i < pixel_count; i++, src += 4, dst += 3) {
            if (is_bgra) {
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
            } else {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
            }
        }
    }
    vkUnmapMemory(ctx->device, vk_screenshot_memory);

    bool ok = false;
    if (vk_screenshot_is_thumb) {
        ok = R_WriteThumbnailTGAFromRGB(vk_screenshot_path, rgb,
                                        (int)width, (int)height,
                                        (int)width * 3, 3, false,
                                        vk_screenshot_thumb_w > 0 ? vk_screenshot_thumb_w : 160,
                                        vk_screenshot_thumb_h > 0 ? vk_screenshot_thumb_h : 90);
        vk_screenshot_is_thumb = false;
        Z_Free(rgb);
        return;
    }
    switch (vk_screenshot_fmt) {
    case VK_SCREENSHOT_TGA:
        ok = R_ImageCodec_WriteTGA(vk_screenshot_path, (int)width, (int)height, rgb);
        break;
    case VK_SCREENSHOT_JPG: {
        int quality = vk_screenshot_param >= 0
            ? Q_clip(vk_screenshot_param, 0, 100)
            : (vk_screenshot_quality
                ? Cvar_ClampInteger(vk_screenshot_quality, 0, 100) : 90);
        ok = R_ImageCodec_WriteJPG(vk_screenshot_path, (int)width, (int)height, rgb, quality);
        break;
    }
    case VK_SCREENSHOT_PNG:
    default: {
        int compression = vk_screenshot_param >= 0
            ? Q_clip(vk_screenshot_param, 0, 9)
            : (vk_screenshot_compression
                ? Cvar_ClampInteger(vk_screenshot_compression, 0, 9) : 6);
        ok = R_ImageCodec_WritePNG(vk_screenshot_path, (int)width, (int)height, rgb, compression);
        break;
    }
    }
    Z_Free(rgb);

    if (!ok) {
        Com_EPrintf("Couldn't write %s\n", vk_screenshot_path);
        return;
    }

    Com_Printf("Wrote %s\n", vk_screenshot_path);
}

static bool VK_FormatScreenshotPath(char *buffer, size_t size,
                                    const char *name, const char *extension)
{
    if (vk_screenshot_dir && vk_screenshot_dir->string[0]) {
        char directory[MAX_OSPATH];
        size_t len = Q_strlcpy(directory, vk_screenshot_dir->string,
                               sizeof(directory));
        if (len >= sizeof(directory)) {
            Com_EPrintf("Screenshot directory too long.\n");
            return false;
        }
        for (char *cursor = directory; *cursor; ++cursor) {
            if (*cursor == '\\') {
                *cursor = '/';
            }
        }
        while (len > 1 && directory[len - 1] == '/') {
            directory[--len] = '\0';
        }
        if (Q_snprintf(buffer, size, "%s/%s%s", directory, name, extension) >= size) {
            Com_EPrintf("Screenshot path too long.\n");
            return false;
        }
    } else {
        char sdir[MAX_OSPATH];
        if (FS_Storage_GetScreenshotDir(sdir, sizeof(sdir))) {
            if (Q_snprintf(buffer, size, "%s/%s%s", sdir, name, extension) >= size) {
                Com_EPrintf("Screenshot path too long.\n");
                return false;
            }
        } else if (Q_snprintf(buffer, size, "%s/screenshots/%s%s", fs_gamedir,
                              name, extension) >= size) {
            Com_EPrintf("Screenshot path too long.\n");
            return false;
        }
    }
    return true;
}

static bool VK_ScreenshotPathExists(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return false;
    }
    fclose(fp);
    return true;
}

static void VK_RequestScreenshot(const char *custom_name,
                                 const char *extension,
                                 vk_screenshot_fmt_t fmt,
                                 int param)
{
    if (!vk_state.initialized || !vk_state.ctx.swapchain.handle) {
        Com_EPrintf("No Vulkan swapchain available for screenshot.\n");
        return;
    }
    if (!vk_screenshot_supported) {
        Com_EPrintf("Vulkan swapchain does not support readback.\n");
        return;
    }

    char name[MAX_OSPATH];
    if (custom_name && *custom_name) {
        if (FS_NormalizePathBuffer(name, custom_name, sizeof(name)) >= sizeof(name)) {
            Com_EPrintf("Screenshot name too long.\n");
            return;
        }
        FS_CleanupPath(name);
        if (!VK_FormatScreenshotPath(vk_screenshot_path,
                                     sizeof(vk_screenshot_path),
                                     name, extension)) {
            return;
        }
    } else if (vk_screenshot_timestamp && vk_screenshot_timestamp->integer) {
        time_t now = time(NULL);
        struct tm *tm_now = localtime(&now);
        const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
        const char *prof_key = (prof && prof->key) ? prof->key : "fntech2";
        const char *map_name = FS_Storage_GetActiveMapName();
        if (!map_name || !map_name[0])
            map_name = Cvar_VariableString("mapname");
        char base[MAX_OSPATH];
        if (tm_now && FS_Storage_FormatAutoScreenshotBase(
                base, sizeof(base), prof_key, map_name,
                tm_now->tm_year + 1900, tm_now->tm_mon + 1, tm_now->tm_mday,
                tm_now->tm_hour, tm_now->tm_min, tm_now->tm_sec)) {
            bool found_slot = false;
            if (VK_FormatScreenshotPath(vk_screenshot_path, sizeof(vk_screenshot_path),
                                        base, extension) &&
                !VK_ScreenshotPathExists(vk_screenshot_path)) {
                found_slot = true;
            } else {
                for (int idx = 1; idx < 100; idx++) {
                    char candidate_name[MAX_OSPATH];
                    if (Q_snprintf(candidate_name, sizeof(candidate_name),
                                   "%s_%02d", base, idx) >= sizeof(candidate_name)) {
                        Com_EPrintf("Screenshot name too long.\n");
                        return;
                    }
                    if (!VK_FormatScreenshotPath(vk_screenshot_path,
                                                 sizeof(vk_screenshot_path),
                                                 candidate_name, extension)) {
                        return;
                    }
                    if (!VK_ScreenshotPathExists(vk_screenshot_path)) {
                        found_slot = true;
                        break;
                    }
                }
            }
            if (!found_slot) {
                Com_EPrintf("Couldn't create screenshot: out of slots\n");
                return;
            }
        } else {
            Q_snprintf(name, sizeof(name), "fntech2_%llu", (unsigned long long)now);
            if (!VK_FormatScreenshotPath(vk_screenshot_path,
                                         sizeof(vk_screenshot_path),
                                         name, extension)) {
                return;
            }
        }
    } else if (vk_screenshot_template && vk_screenshot_template->string[0]) {
        char tmpl[MAX_OSPATH];
        bool numbered = false;
        if (FS_NormalizePathBuffer(tmpl, vk_screenshot_template->string,
                                   sizeof(tmpl)) < sizeof(tmpl)) {
            FS_CleanupPath(tmpl);
            size_t tlen = strlen(tmpl);
            size_t start = tlen;
            while (start > 0 && tmpl[start - 1] == 'X') {
                start--;
            }
            size_t width = tlen - start;
            if (width >= 3 && width <= 9) {
                tmpl[start] = '\0';
                int limit = 1;
                for (size_t i = 0; i < width; i++) {
                    limit *= 10;
                }
                bool found_slot = false;
                for (int idx = 0; idx < limit; idx++) {
                    char candidate_name[MAX_OSPATH];
                    if (Q_snprintf(candidate_name, sizeof(candidate_name),
                                   "%s%0*d", tmpl, (int)width, idx) >= sizeof(candidate_name)) {
                        Com_EPrintf("Screenshot name too long.\n");
                        return;
                    }
                    if (!VK_FormatScreenshotPath(vk_screenshot_path,
                                                 sizeof(vk_screenshot_path),
                                                 candidate_name, extension)) {
                        return;
                    }
                    if (!VK_ScreenshotPathExists(vk_screenshot_path)) {
                        found_slot = true;
                        break;
                    }
                }
                if (!found_slot) {
                    Com_EPrintf("Couldn't create screenshot: out of slots\n");
                    return;
                }
                numbered = true;
            }
        }
        if (!numbered) {
            time_t now = time(NULL);
            struct tm *tm = localtime(&now);
            if (!tm || !strftime(name, sizeof(name), vk_screenshot_template->string, tm)) {
                Q_snprintf(name, sizeof(name), "fntech2_%llu", (unsigned long long)now);
            } else {
                FS_CleanupPath(name);
            }
            if (!VK_FormatScreenshotPath(vk_screenshot_path,
                                         sizeof(vk_screenshot_path),
                                         name, extension)) {
                return;
            }
        }
    } else {
        Q_snprintf(name, sizeof(name), "fntech2_%llu",
                   (unsigned long long)time(NULL));
        if (!VK_FormatScreenshotPath(vk_screenshot_path,
                                     sizeof(vk_screenshot_path),
                                     name, extension)) {
            return;
        }
    }

    int ret = FS_CreatePath(vk_screenshot_path);
    if (ret < 0) {
        Com_EPrintf("Couldn't create path for %s: %s\n", vk_screenshot_path,
                    Q_ErrorString(ret));
        return;
    }

    vk_screenshot_fmt = fmt;
    vk_screenshot_param = param;
    vk_screenshot_is_thumb = false;
    vk_screenshot_pending = true;
}

static void VK_ScreenShot_f(void)
{
    if (Cmd_Argc() > 2) {
        Com_Printf("Usage: %s [format]\n", Cmd_Argv(0));
        return;
    }

    const char *custom_name = NULL;
    const char *fmt_str = vk_screenshot_format ? vk_screenshot_format->string : "png";
    if (Cmd_Argc() > 1) {
        const char *arg = Cmd_Argv(1);
        if (!Q_stricmp(arg, "png") || !Q_stricmp(arg, "jpg") ||
            !Q_stricmp(arg, "jpeg") || !Q_stricmp(arg, "tga")) {
            fmt_str = arg;
        } else {
            custom_name = arg;
        }
    }

    if (!Q_stricmp(fmt_str, "tga")) {
        VK_RequestScreenshot(custom_name, ".tga", VK_SCREENSHOT_TGA, -1);
    } else if (!Q_stricmp(fmt_str, "jpg") || !Q_stricmp(fmt_str, "jpeg")) {
        VK_RequestScreenshot(custom_name, ".jpg", VK_SCREENSHOT_JPG, -1);
    } else {
        VK_RequestScreenshot(custom_name, ".png", VK_SCREENSHOT_PNG, -1);
    }
}

static void VK_ScreenShotPNG_f(void)
{
    if (Cmd_Argc() > 3) {
        Com_Printf("Usage: %s [name] [compression]\n", Cmd_Argv(0));
        return;
    }
    int compression = Cmd_Argc() > 2 ? Q_atoi(Cmd_Argv(2)) : -1;
    VK_RequestScreenshot(Cmd_Argc() > 1 ? Cmd_Argv(1) : NULL,
                         ".png", VK_SCREENSHOT_PNG, compression);
}

static void VK_ScreenShotJPG_f(void)
{
    if (Cmd_Argc() > 3) {
        Com_Printf("Usage: %s [name] [quality]\n", Cmd_Argv(0));
        return;
    }
    int quality = Cmd_Argc() > 2 ? Q_atoi(Cmd_Argv(2)) : -1;
    VK_RequestScreenshot(Cmd_Argc() > 1 ? Cmd_Argv(1) : NULL,
                         ".jpg", VK_SCREENSHOT_JPG, quality);
}

static void VK_ScreenShotTGA_f(void)
{
    if (Cmd_Argc() > 2) {
        Com_Printf("Usage: %s [name]\n", Cmd_Argv(0));
        return;
    }
    VK_RequestScreenshot(Cmd_Argc() > 1 ? Cmd_Argv(1) : NULL,
                         ".tga", VK_SCREENSHOT_TGA, -1);
}

static void VK_ScreenShotPFM_f(void)
{
    if (Cmd_Argc() > 2) {
        Com_Printf("Usage: %s [name]\n", Cmd_Argv(0));
        return;
    }
    VK_RequestScreenshot(Cmd_Argc() > 1 ? Cmd_Argv(1) : NULL,
                         ".pfm", VK_SCREENSHOT_PFM, -1);
}

static void VK_ImageBarrier(VkCommandBuffer cmd, VkImage image,
                            VkImageLayout old_layout,
                            VkImageLayout new_layout,
                            VkAccessFlags src_access,
                            VkAccessFlags dst_access,
                            VkPipelineStageFlags src_stage,
                            VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };

    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static void VK_ImageBarrierRange(VkCommandBuffer cmd, VkImage image,
                                 VkImageLayout old_layout,
                                 VkImageLayout new_layout,
                                 VkAccessFlags src_access,
                                 VkAccessFlags dst_access,
                                 VkPipelineStageFlags src_stage,
                                 VkPipelineStageFlags dst_stage,
                                 uint32_t base_mip_level,
                                 uint32_t level_count)
{
    if (!level_count) {
        return;
    }
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = base_mip_level,
            .levelCount = level_count,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static VkImageMemoryBarrier VK_MakeColorImageBarrier(
    VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
    VkAccessFlags src_access, VkAccessFlags dst_access)
{
    return (VkImageMemoryBarrier) {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
}

// In the common fixed/adaptive LDR scaling case (or when bloom is toggled off
// on an offscreen LDR target), a native transfer copy/blit avoids the sampled
// fullscreen compositor while leaving every colour, HDR, liquid, and CRT path
// on its exact shader implementation.
static bool VK_BlitScaledSceneToPresentation(VkCommandBuffer cmd,
                                             uint32_t image_index)
{
    vk_context_t *ctx = &vk_state.ctx;
    vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    if (!cmd || !ctx->scaled_scene_blit_supported ||
        !frame->linear_scene_image ||
        image_index >= ctx->swapchain.image_count) {
        return false;
    }

    const VkImage presentation_image = ctx->swapchain.images[image_index];
    const VkImageLayout presentation_layout = ctx->swapchain.image_presented &&
        ctx->swapchain.image_presented[image_index]
        ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageMemoryBarrier pre_barriers[2] = {
        VK_MakeColorImageBarrier(frame->linear_scene_image,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_ACCESS_TRANSFER_READ_BIT),
        VK_MakeColorImageBarrier(presentation_image, presentation_layout,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 0, VK_ACCESS_TRANSFER_WRITE_BIT),
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, q_countof(pre_barriers),
                         pre_barriers);

    const bool cropped = R_CropActive();
    const VkExtent2D active_extent = VK_ActiveExtent(ctx);
    const int32_t dst_x = cropped
        ? max(0, min(r_config.crop_x,
                     (int32_t)ctx->swapchain.extent.width - (int32_t)active_extent.width))
        : 0;
    const int32_t dst_y = cropped
        ? max(0, min(r_config.crop_y,
                     (int32_t)ctx->swapchain.extent.height - (int32_t)active_extent.height))
        : 0;

    if (cropped) {
        const VkClearColorValue black = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } };
        const VkImageSubresourceRange range = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = 1,
            .layerCount = 1,
        };
        vkCmdClearColorImage(cmd, presentation_image,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             &black, 1, &range);
        VkImageMemoryBarrier clear_barrier = VK_MakeColorImageBarrier(
            presentation_image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, NULL, 0, NULL, 1, &clear_barrier);
    }

    if (ctx->scene_extent.width == active_extent.width &&
        ctx->scene_extent.height == active_extent.height) {
        VkImageCopy copy = {
            .srcSubresource = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .layerCount = 1,
            },
            .dstSubresource = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .layerCount = 1,
            },
            .dstOffset = { dst_x, dst_y, 0 },
            .extent = {
                .width = active_extent.width,
                .height = active_extent.height,
                .depth = 1,
            },
        };
        vkCmdCopyImage(cmd, frame->linear_scene_image,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       presentation_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &copy);
    } else {
        VkImageBlit blit = {
            .srcSubresource = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .layerCount = 1,
            },
            .srcOffsets = {
                { 0, 0, 0 },
                { (int32_t)ctx->scene_extent.width,
                  (int32_t)ctx->scene_extent.height, 1 },
            },
            .dstSubresource = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .layerCount = 1,
            },
            .dstOffsets = {
                { dst_x, dst_y, 0 },
                { dst_x + (int32_t)active_extent.width,
                  dst_y + (int32_t)active_extent.height, 1 },
            },
        };
        vkCmdBlitImage(cmd, frame->linear_scene_image,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       presentation_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit,
                       VK_UseNearestUpscale() ? VK_FILTER_NEAREST
                                              : VK_FILTER_LINEAR);
    }

    // Restore the frame-slot target for a later reuse. The presentation image
    // returns to PRESENT so the existing UI overlay pass remains compatible.
    VkImageMemoryBarrier post_barriers[2] = {
        VK_MakeColorImageBarrier(frame->linear_scene_image,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_ACCESS_TRANSFER_READ_BIT,
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
        VK_MakeColorImageBarrier(presentation_image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                 VK_ACCESS_TRANSFER_WRITE_BIT, 0),
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                         0, NULL, 0, NULL, q_countof(post_barriers),
                         post_barriers);
    return true;
}

static void VK_BloomEmission_Record(VkCommandBuffer cmd,
                                    vk_frame_context_t *frame,
                                    const VkExtent2D *extent,
                                    bool draw_entities, bool before_liquid,
                                    bool sampled_depth_rim)
{
    vk_context_t *ctx = &vk_state.ctx;
    VkRenderPass render_pass = sampled_depth_rim
        ? ctx->bloom_rim_extract_render_pass : ctx->bloom_extract_render_pass;
    VkFramebuffer framebuffer = sampled_depth_rim
        ? frame->bloom_rim_emission_framebuffer
        : frame->bloom_emission_framebuffer;
    if (!cmd || !frame || !extent || !render_pass || !frame->bloom_emission_image ||
        !framebuffer) {
        return;
    }

    VK_ImageBarrier(
        cmd, frame->bloom_emission_image,
        frame->bloom_emission_initialized
            ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            : VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        sampled_depth_rim ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                          : frame->bloom_emission_initialized
                            ? VK_ACCESS_SHADER_READ_BIT : 0,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        sampled_depth_rim ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                          : frame->bloom_emission_initialized
                            ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkClearValue clear_value = {
        .color = { { 0.0f, 0.0f, 0.0f, 1.0f } },
    };
    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = render_pass,
        .framebuffer = framebuffer,
        .renderArea = {
            .extent = *extent,
        },
        .clearValueCount = sampled_depth_rim ? 0 : 1,
        .pClearValues = sampled_depth_rim ? NULL : &clear_value,
    };
    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    if (!sampled_depth_rim) {
        VK_World_RecordBloomEmission(cmd, extent);
    }
    if (draw_entities) {
        VK_Entity_RecordBloomEmission(cmd, extent, before_liquid,
                                      sampled_depth_rim);
    }
    vkCmdEndRenderPass(cmd);
    frame->bloom_emission_initialized = true;
}

static void VK_BloomDepthHackEmission_Record(VkCommandBuffer cmd,
                                             vk_frame_context_t *frame,
                                             const VkExtent2D *extent)
{
    vk_context_t *ctx = &vk_state.ctx;
    if (!cmd || !frame || !extent || !ctx->bloom_overlay_extract_render_pass ||
        !frame->bloom_emission_image || !frame->bloom_emission_framebuffer ||
        !frame->bloom_emission_initialized) {
        return;
    }

    VK_ImageBarrier(
        cmd, frame->bloom_emission_image,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = ctx->bloom_overlay_extract_render_pass,
        .framebuffer = frame->bloom_emission_framebuffer,
        .renderArea = {
            .extent = *extent,
        },
    };
    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    VK_Entity_RecordDepthHackBloomEmission(cmd, extent);
    vkCmdEndRenderPass(cmd);
}

static void VK_DepthToShaderRead(VkCommandBuffer cmd,
                                 const vk_frame_context_t *frame)
{
    if (!cmd || !frame || !frame->depth_image || !frame->depth_sample_view) {
        return;
    }
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->depth_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                (VK_DepthFormatHasStencil(vk_state.ctx.swapchain.depth_format)
                    ? VK_IMAGE_ASPECT_STENCIL_BIT : 0),
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static void VK_DepthToAttachment(VkCommandBuffer cmd,
                                 const vk_frame_context_t *frame)
{
    if (!cmd || !frame || !frame->depth_image || !frame->depth_sample_view) {
        return;
    }
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->depth_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                (VK_DepthFormatHasStencil(vk_state.ctx.swapchain.depth_format)
                    ? VK_IMAGE_ASPECT_STENCIL_BIT : 0),
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static void VK_DepthToComputeRead(VkCommandBuffer cmd,
                                  const vk_frame_context_t *frame)
{
    if (!cmd || !frame || !frame->depth_image || !frame->depth_sample_view) {
        return;
    }
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->depth_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                (VK_DepthFormatHasStencil(vk_state.ctx.swapchain.depth_format)
                    ? VK_IMAGE_ASPECT_STENCIL_BIT : 0),
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static void VK_DepthFromComputeToAttachment(VkCommandBuffer cmd,
                                            const vk_frame_context_t *frame)
{
    if (!cmd || !frame || !frame->depth_image || !frame->depth_sample_view) {
        return;
    }
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->depth_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                (VK_DepthFormatHasStencil(vk_state.ctx.swapchain.depth_format)
                    ? VK_IMAGE_ASPECT_STENCIL_BIT : 0),
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static void VK_DepthAttachmentBarrier(VkCommandBuffer cmd,
                                      const vk_frame_context_t *frame)
{
    const VkImage depth_image =
        VK_SceneDepthAttachmentImage(&vk_state.ctx, frame);
    if (!cmd || !frame || !depth_image) {
        return;
    }
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = depth_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                (VK_DepthFormatHasStencil(vk_state.ctx.swapchain.depth_format)
                    ? VK_IMAGE_ASPECT_STENCIL_BIT : 0),
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                         VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static void VK_SceneCopy_Record(VkCommandBuffer cmd, uint32_t image_index,
                                uint32_t desired_mips)
{
    vk_context_t *ctx = &vk_state.ctx;
    vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    if (!frame->liquid_scene_image ||
        image_index >= ctx->swapchain.image_count) {
        return;
    }

    const uint32_t max_mips = max(ctx->liquid_scene_mip_levels, 1u);
    const uint32_t mip_levels = min(max(desired_mips, 1u), max_mips);
    VkImage swap_image = ctx->swapchain.images[image_index];
    VkImage scene_image = frame->liquid_scene_image;
    VkImageMemoryBarrier pre_barriers[2] = {
        VK_MakeColorImageBarrier(swap_image,
                                 VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_ACCESS_TRANSFER_READ_BIT),
        VK_MakeColorImageBarrier(scene_image,
                                 frame->liquid_scene_initialized
                                     ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                     : VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 frame->liquid_scene_initialized
                                     ? VK_ACCESS_SHADER_READ_BIT : 0,
                                 VK_ACCESS_TRANSFER_WRITE_BIT),
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                             (frame->liquid_scene_initialized
                                  ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                  : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, q_countof(pre_barriers),
                         pre_barriers);

    const VkExtent2D active_extent = VK_ActiveExtent(ctx);
    const int32_t src_x = R_CropActive()
        ? max(0, min(r_config.crop_x,
                     (int32_t)ctx->swapchain.extent.width - (int32_t)active_extent.width))
        : 0;
    const int32_t src_y = R_CropActive()
        ? max(0, min(r_config.crop_y,
                     (int32_t)ctx->swapchain.extent.height - (int32_t)active_extent.height))
        : 0;
    VkImageCopy copy = {
        .srcSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .srcOffset = { src_x, src_y, 0 },
        .dstSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .extent = {
            .width = active_extent.width,
            .height = active_extent.height,
            .depth = 1,
        },
    };
    vkCmdCopyImage(cmd, swap_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   scene_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    if (mip_levels > 1u) {
        VK_ImageBarrier(cmd, scene_image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT);
        for (uint32_t level = 1u; level < mip_levels; ++level) {
            VK_ImageBarrierRange(
                cmd, scene_image,
                frame->liquid_scene_mips_initialized
                    ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                    : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                frame->liquid_scene_mips_initialized
                    ? VK_ACCESS_SHADER_READ_BIT : 0,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                frame->liquid_scene_mips_initialized
                    ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                    : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, level, 1u);
            const uint32_t src_w = max(1u, active_extent.width >> (level - 1u));
            const uint32_t src_h = max(1u, active_extent.height >> (level - 1u));
            const uint32_t dst_w = max(1u, active_extent.width >> level);
            const uint32_t dst_h = max(1u, active_extent.height >> level);
            VkImageBlit blit = {
                .srcSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = level - 1u,
                    .layerCount = 1u,
                },
                .srcOffsets = { { 0, 0, 0 }, { (int32_t)src_w, (int32_t)src_h, 1 } },
                .dstSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = level,
                    .layerCount = 1u,
                },
                .dstOffsets = { { 0, 0, 0 }, { (int32_t)dst_w, (int32_t)dst_h, 1 } },
            };
            vkCmdBlitImage(cmd, scene_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           scene_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &blit, VK_FILTER_LINEAR);
            VK_ImageBarrierRange(
                cmd, scene_image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                level, 1u);
        }
        VK_ImageBarrierRange(
            cmd, scene_image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, mip_levels);
        if (mip_levels < max_mips && !frame->liquid_scene_mips_initialized) {
            VK_ImageBarrierRange(
                cmd, scene_image,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0,
                VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                mip_levels, max_mips - mip_levels);
        }
        VK_ImageBarrier(cmd, swap_image,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_ACCESS_TRANSFER_READ_BIT,
                        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        frame->liquid_scene_mips_initialized = true;
        frame->liquid_scene_initialized = true;
        return;
    }

    VkImageMemoryBarrier post_barriers[2] = {
        VK_MakeColorImageBarrier(scene_image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_ACCESS_TRANSFER_WRITE_BIT,
                                 VK_ACCESS_SHADER_READ_BIT),
        VK_MakeColorImageBarrier(swap_image,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_ACCESS_TRANSFER_READ_BIT,
                                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                         0, NULL, 0, NULL, q_countof(post_barriers),
                         post_barriers);
    if (max_mips > 1u && !frame->liquid_scene_mips_initialized) {
        VK_ImageBarrierRange(
            cmd, scene_image,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0,
            VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 1u, max_mips - 1u);
        frame->liquid_scene_mips_initialized = true;
    }
    frame->liquid_scene_initialized = true;
}

static void VK_LiquidDepthCopy_Record(VkCommandBuffer cmd,
                                      vk_frame_context_t *frame)
{
    vk_context_t *ctx = &vk_state.ctx;
    if (!cmd || !frame || !frame->depth_image || !frame->liquid_depth_image ||
        !ctx->depth_transfer_src_supported ||
        !ctx->scene_extent.width || !ctx->scene_extent.height) {
        return;
    }

    const VkImageAspectFlags copy_aspect = VK_IMAGE_ASPECT_DEPTH_BIT |
        (VK_DepthFormatHasStencil(ctx->swapchain.depth_format)
            ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);

    VkImageMemoryBarrier pre_barriers[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = frame->depth_image,
            .subresourceRange = { copy_aspect, 0, 1, 0, 1 },
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = frame->liquid_depth_initialized
                ? VK_ACCESS_SHADER_READ_BIT : 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = frame->liquid_depth_initialized
                ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                : VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = frame->liquid_depth_image,
            .subresourceRange = { copy_aspect, 0, 1, 0, 1 },
        },
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                             (frame->liquid_depth_initialized
                                  ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                  : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, q_countof(pre_barriers),
                         pre_barriers);

    VkImageCopy copy = {
        .srcSubresource = { copy_aspect, 0, 0, 1 },
        .srcOffset = { 0, 0, 0 },
        .dstSubresource = { copy_aspect, 0, 0, 1 },
        .dstOffset = { 0, 0, 0 },
        .extent = { ctx->scene_extent.width, ctx->scene_extent.height, 1 },
    };
    vkCmdCopyImage(cmd, frame->depth_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   frame->liquid_depth_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &copy);

    VkImageMemoryBarrier post_barriers[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = frame->liquid_depth_image,
            .subresourceRange = { copy_aspect, 0, 1, 0, 1 },
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = frame->depth_image,
            .subresourceRange = { copy_aspect, 0, 1, 0, 1 },
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0,
                         0, NULL, 0, NULL, q_countof(post_barriers),
                         post_barriers);
    frame->liquid_depth_initialized = true;
}

static void VK_DisplayHistoryCopy_Record(VkCommandBuffer cmd, uint32_t image_index)
{
    vk_context_t *ctx = &vk_state.ctx;
    if (!ctx->display_history_image ||
        image_index >= ctx->swapchain.image_count) {
        return;
    }
    VkImage swap_image = ctx->swapchain.images[image_index];
    VkImage hist_image = ctx->display_history_image;
    VkImageMemoryBarrier pre_barriers[2] = {
        VK_MakeColorImageBarrier(swap_image,
                                 VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_ACCESS_TRANSFER_READ_BIT),
        VK_MakeColorImageBarrier(hist_image,
                                 ctx->display_history_initialized
                                     ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                     : VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 ctx->display_history_initialized
                                     ? VK_ACCESS_SHADER_READ_BIT : 0,
                                 VK_ACCESS_TRANSFER_WRITE_BIT),
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                             (ctx->display_history_initialized
                                  ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                  : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, q_countof(pre_barriers),
                         pre_barriers);

    const VkExtent2D active_extent = VK_ActiveExtent(ctx);
    const int32_t src_x = R_CropActive()
        ? max(0, min(r_config.crop_x,
                     (int32_t)ctx->swapchain.extent.width - (int32_t)active_extent.width))
        : 0;
    const int32_t src_y = R_CropActive()
        ? max(0, min(r_config.crop_y,
                     (int32_t)ctx->swapchain.extent.height - (int32_t)active_extent.height))
        : 0;
    VkImageCopy copy = {
        .srcSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .srcOffset = { src_x, src_y, 0 },
        .dstSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .extent = {
            .width = active_extent.width,
            .height = active_extent.height,
            .depth = 1,
        },
    };
    vkCmdCopyImage(cmd, swap_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   hist_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    VkImageMemoryBarrier post_barriers[2] = {
        VK_MakeColorImageBarrier(hist_image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_ACCESS_TRANSFER_WRITE_BIT,
                                 VK_ACCESS_SHADER_READ_BIT),
        VK_MakeColorImageBarrier(swap_image,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                 VK_ACCESS_TRANSFER_READ_BIT,
                                 0),
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 0, NULL, q_countof(post_barriers),
                         post_barriers);
    ctx->display_history_initialized = true;
}

static void VK_LinearSceneCopy_Record(VkCommandBuffer cmd,
                                      uint32_t desired_mips)
{
    vk_context_t *ctx = &vk_state.ctx;
    vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    if (!frame->linear_scene_image || !frame->linear_scene_copy_image) {
        return;
    }
    const uint32_t max_mips = max(ctx->linear_scene_mip_levels, 1u);
    const uint32_t mip_levels = min(max(desired_mips, 1u), max_mips);
    VkImageMemoryBarrier pre_barriers[2] = {
        VK_MakeColorImageBarrier(frame->linear_scene_image,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_ACCESS_TRANSFER_READ_BIT),
        VK_MakeColorImageBarrier(frame->linear_scene_copy_image,
                                 frame->linear_scene_copy_initialized
                                     ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                     : VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 frame->linear_scene_copy_initialized
                                     ? VK_ACCESS_SHADER_READ_BIT : 0,
                                 VK_ACCESS_TRANSFER_WRITE_BIT),
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                             (frame->linear_scene_copy_initialized
                                  ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                  : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, q_countof(pre_barriers),
                         pre_barriers);
    VkImageCopy copy = {
        .srcSubresource = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                            .layerCount = 1 },
        .dstSubresource = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                            .layerCount = 1 },
        .extent = { ctx->scene_extent.width, ctx->scene_extent.height, 1 },
    };
    vkCmdCopyImage(cmd, frame->linear_scene_image,
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   frame->linear_scene_copy_image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    if (mip_levels > 1) {
        VK_ImageBarrier(cmd, frame->linear_scene_copy_image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT);
        for (uint32_t level = 1; level < mip_levels; ++level) {
            VK_ImageBarrierRange(
                cmd, frame->linear_scene_copy_image,
                frame->linear_scene_copy_mips_initialized
                    ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                    : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                frame->linear_scene_copy_mips_initialized
                    ? VK_ACCESS_SHADER_READ_BIT : 0,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                frame->linear_scene_copy_mips_initialized
                    ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                    : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, level, 1);
            const uint32_t src_width = max(1u,
                ctx->scene_extent.width >> (level - 1));
            const uint32_t src_height = max(1u,
                ctx->scene_extent.height >> (level - 1));
            const uint32_t dst_width = max(1u,
                ctx->scene_extent.width >> level);
            const uint32_t dst_height = max(1u,
                ctx->scene_extent.height >> level);
            VkImageBlit blit = {
                .srcSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = level - 1,
                    .layerCount = 1,
                },
                .srcOffsets = { { 0, 0, 0 },
                                { (int32_t)src_width, (int32_t)src_height, 1 } },
                .dstSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = level,
                    .layerCount = 1,
                },
                .dstOffsets = { { 0, 0, 0 },
                                { (int32_t)dst_width, (int32_t)dst_height, 1 } },
            };
            vkCmdBlitImage(cmd, frame->linear_scene_copy_image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           frame->linear_scene_copy_image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                           VK_FILTER_LINEAR);
            VK_ImageBarrierRange(
                cmd, frame->linear_scene_copy_image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                level, 1);
        }
        VK_ImageBarrierRange(
            cmd, frame->linear_scene_copy_image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, mip_levels);
        if (mip_levels < max_mips && !frame->linear_scene_copy_mips_initialized) {
            VK_ImageBarrierRange(
                cmd, frame->linear_scene_copy_image,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0,
                VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, mip_levels,
                max_mips - mip_levels);
        }
        frame->linear_scene_copy_mips_initialized = true;
    } else {
        VkImageMemoryBarrier post_barriers[2] = {
            VK_MakeColorImageBarrier(frame->linear_scene_copy_image,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_ACCESS_TRANSFER_WRITE_BIT,
                                     VK_ACCESS_SHADER_READ_BIT),
            VK_MakeColorImageBarrier(frame->linear_scene_image,
                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                     VK_ACCESS_TRANSFER_READ_BIT,
                                     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             0, 0, NULL, 0, NULL, q_countof(post_barriers),
                             post_barriers);
        // Level-zero-only liquid sampling deliberately skips reduction. Keep
        // the unused levels in a valid layout nevertheless: descriptor
        // validation covers every level exposed by the post-process view.
        if (ctx->linear_scene_mip_levels > 1 &&
            !frame->linear_scene_copy_mips_initialized) {
            VK_ImageBarrierRange(
                cmd, frame->linear_scene_copy_image,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0,
                VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 1,
                ctx->linear_scene_mip_levels - 1);
            frame->linear_scene_copy_mips_initialized = true;
        }
        frame->linear_scene_copy_initialized = true;
        return;
    }
    VK_ImageBarrier(cmd, frame->linear_scene_image,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    frame->linear_scene_copy_initialized = true;
}

static void VK_LinearSceneDirectToShaderRead(VkCommandBuffer cmd,
                                             bool include_bloom_mrt)
{
    vk_context_t *ctx = &vk_state.ctx;
    vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    if (!frame->linear_scene_image || !frame->linear_scene_descriptor_set) {
        return;
    }
    VkImageMemoryBarrier barriers[2];
    uint32_t count = 0;
    barriers[count++] = VK_MakeColorImageBarrier(
        frame->linear_scene_image,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT);
    if (include_bloom_mrt && frame->bloom_emission_image) {
        barriers[count++] = VK_MakeColorImageBarrier(
            frame->bloom_emission_image,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT);
        frame->bloom_emission_initialized = true;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, count, barriers);
    frame->linear_scene_direct_sampled = true;
}

static void VK_LinearSceneRestoreColorAttachment(VkCommandBuffer cmd)
{
    vk_context_t *ctx = &vk_state.ctx;
    vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    if (!frame->linear_scene_image || !frame->linear_scene_direct_sampled) {
        return;
    }
    VK_ImageBarrier(cmd, frame->linear_scene_image,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_ACCESS_SHADER_READ_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    frame->linear_scene_direct_sampled = false;
}

static void VK_RecordTearingDiagnostic(VkCommandBuffer cmd,
                                       uint32_t image_index)
{
    vk_context_t *ctx = &vk_state.ctx;
    if (!cmd || !ctx->presentation_render_pass || !ctx->swapchain.extent.width ||
        !ctx->swapchain.extent.height ||
        ctx->current_frame >= ctx->frame_count ||
        image_index >= ctx->swapchain.image_count) {
        return;
    }

    vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    if (!frame->framebuffers || !frame->framebuffers[image_index]) {
        return;
    }

    // Match GL_DrawTearing: alternate a full-frame white and red clear after
    // every scene/UI submission, immediately before presentation.
    const bool white = (++vk_showtearing_frame & 1u) != 0;
    VkClearValue clear_values[2] = {
        {
            .color = { { 1.0f, white ? 1.0f : 0.0f,
                         white ? 1.0f : 0.0f, white ? 1.0f : 0.0f } },
        },
        {
            .depthStencil = { 1.0f, 0 },
        },
    };
    const bool use_dyn_rend = ctx->dynamic_rendering_supported &&
        ctx->cmd_begin_rendering && ctx->cmd_end_rendering &&
        (!vk_dynamic_rendering || vk_dynamic_rendering->integer) &&
        ctx->swapchain.images && ctx->swapchain.views &&
        ctx->swapchain.images[image_index] && ctx->swapchain.views[image_index];
    if (use_dyn_rend) {
        VK_ImageBarrier(cmd, ctx->swapchain.images[image_index],
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        VkRenderingAttachmentInfoKHR color_att = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR,
            .imageView = ctx->swapchain.views[image_index],
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = clear_values[0],
        };
        VkRenderingInfoKHR rend_info = {
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR,
            .renderArea = { .extent = ctx->swapchain.extent },
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color_att,
        };
        ctx->cmd_begin_rendering(cmd, &rend_info);
        ctx->cmd_end_rendering(cmd);
        VK_ImageBarrier(cmd, ctx->swapchain.images[image_index],
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0,
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        return;
    }

    VkRenderPassBeginInfo tearing_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = ctx->presentation_render_pass,
        .framebuffer = frame->framebuffers[image_index],
        .renderArea = {
            .extent = ctx->swapchain.extent,
        },
        .clearValueCount = q_countof(clear_values),
        .pClearValues = clear_values,
    };
    vkCmdBeginRenderPass(cmd, &tearing_info, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(cmd);
}

static void VK_RecordMenuBlurOverlayPass(VkCommandBuffer cmd,
                                         vk_context_t *ctx,
                                         vk_frame_context_t *frame,
                                         uint32_t image_index,
                                         const VkClearValue *overlay_clears,
                                         uint32_t overlay_clear_count,
                                         uint32_t menu_blur_split)
{
    VK_PostProcess_RecordMenuBlur(cmd, image_index);
    VkRenderPassBeginInfo mb_overlay_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = ctx->presentation_overlay_render_pass,
        .framebuffer = frame->framebuffers[image_index],
        .renderArea = {
            .offset = { 0, 0 },
            .extent = ctx->swapchain.extent,
        },
        .clearValueCount = overlay_clear_count,
        .pClearValues = overlay_clears,
    };
    vkCmdBeginRenderPass(cmd, &mb_overlay_info, VK_SUBPASS_CONTENTS_INLINE);
    VK_PostProcess_RecordMenuBlurComposite(cmd, &ctx->swapchain.extent);
    VK_UI_RecordRange(cmd, &ctx->swapchain.extent, menu_blur_split, UINT32_MAX);
    vkCmdEndRenderPass(cmd);
}

static bool VK_RecordCommandBuffer(VkCommandBuffer cmd, uint32_t image_index)
{
    vk_context_t *ctx = &vk_state.ctx;
    vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    const bool linear_scene = frame->linear_scene_image &&
        frame->linear_scene_copy_image && frame->linear_scene_framebuffer &&
        frame->linear_scene_copy_descriptor_set &&
        frame->linear_scene_copy_base_descriptor_set &&
        frame->linear_scene_descriptor_set;
    const bool scene_multisampled =
        ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT;
    if (!frame->framebuffers || image_index >= ctx->swapchain.image_count ||
        !frame->framebuffers[image_index] ||
        (linear_scene && !frame->linear_scene_framebuffer) ||
        (!linear_scene && scene_multisampled &&
         (!frame->msaa_framebuffers || !frame->msaa_framebuffers[image_index]))) {
        Com_SetLastError("Vulkan: frame-context framebuffer unavailable");
        return false;
    }

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    };

    VkResult result = vkBeginCommandBuffer(cmd, &begin_info);
    if (result != VK_SUCCESS) {
        return VK_Check(result, "vkBeginCommandBuffer");
    }
    for (uint32_t w = 0; w < frame->worker_pool_count; ++w) {
        if (frame->worker_cmd_used[w] > 0 && frame->worker_cmd_pools[w]) {
            vkResetCommandPool(ctx->device, frame->worker_cmd_pools[w], 0);
            frame->worker_cmd_used[w] = 0;
        }
    }
    VK_Debug_BeginGpuFrame(cmd, ctx->current_frame);
    if (linear_scene) {
        VK_LinearSceneRestoreColorAttachment(cmd);
    }

    vec3_t scene_clear_color = { 0.0f, 0.0f, 0.0f };
    if ((vk_clear && vk_clear->integer) || (vk_fastsky && vk_fastsky->integer)) {
        VectorCopy(vk_clearcolor_rgba, scene_clear_color);
    } else {
        VK_Shadow_GetSkyFogClearColor(scene_clear_color);
    }
    VkClearValue clear_values[3] = {
        {
            .color = { { scene_clear_color[0], scene_clear_color[1],
                         scene_clear_color[2], 1.0f } },
        },
        {
            .depthStencil = { 1.0f, 0 },
        },
        {
            .depthStencil = { 1.0f, 0 },
        },
    };
    uint32_t clear_value_count = 2;
    if (ctx->scene_bloom_mrt_active) {
        clear_values[1].color = (VkClearColorValue){ { 0.0f, 0.0f, 0.0f, 1.0f } };
        clear_values[2].depthStencil = (VkClearDepthStencilValue){ 1.0f, 0 };
        clear_value_count = 3;
    }
    VkClearValue overlay_clear_values[2] = {
        {
            .color = { { scene_clear_color[0], scene_clear_color[1],
                         scene_clear_color[2], 1.0f } },
        },
        {
            .depthStencil = { 1.0f, 0 },
        },
    };

    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = ctx->scene_render_pass,
        .framebuffer = linear_scene ? frame->linear_scene_framebuffer
                     : scene_multisampled ? frame->msaa_framebuffers[image_index]
                                          : frame->framebuffers[image_index],
        .renderArea = {
            .offset = { 0, 0 },
            .extent = linear_scene ? ctx->scene_extent : ctx->swapchain.extent,
        },
        .clearValueCount = clear_value_count,
        .pClearValues = clear_values,
    };

    // Current-frame dynamic streams are copied into device-local vertex/index
    // storage before any pass can bind them.
    VK_Entity_RecordUploads(cmd);
    VK_Shadow_RecordUploads(cmd);
    {
        VkImageView haze_view = VK_Shadow_GetLavaHazeView(ctx->current_frame);
        if (haze_view && frame->bound_lava_haze_view != haze_view) {
            if (frame->liquid_scene_descriptor_set) {
                VK_UI_UpdateExternalImageBinding(
                    frame->liquid_scene_descriptor_set, 3u,
                    haze_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, false);
            }
            if (frame->linear_scene_copy_base_descriptor_set) {
                VK_UI_UpdateExternalImageBinding(
                    frame->linear_scene_copy_base_descriptor_set, 3u,
                    haze_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, false);
            }
            frame->bound_lava_haze_view = haze_view;
        }
    }
    {
        const refdef_t *efx_fd = NULL;
        float efx_vp[16];
        float efx_zfar = 4096.0f;
        if (VK_World_GetCurrentView(&efx_fd, efx_vp, &efx_zfar)) {
            const VkExtent2D efx_ext = linear_scene ? ctx->scene_extent : ctx->swapchain.extent;
            const bool efx_vol = VK_PostProcess_CanCompositeVolOpaque();
            VK_EnhancedFX_PrepareFrame(ctx, efx_fd, efx_vp, VK_GetZNear(), efx_zfar,
                                       &efx_ext, efx_vol);
            VK_Sky3D_PrepareFrame(ctx, efx_fd, ctx->current_frame);
        } else {
            VK_EnhancedFX_PrepareFrame(ctx, NULL, NULL, VK_GetZNear(), 4096.0f,
                                       &ctx->scene_extent, false);
            VK_Sky3D_PrepareFrame(ctx, NULL, ctx->current_frame);
        }
    }
    VK_UI_RecordUploads(cmd);
    VK_World_RecordLightmapCompute(cmd);
    VK_World_RecordCullCompute(cmd);
    VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_UPLOAD);
    VK_Shadow_Record(cmd);
    VK_Shadow_RecordClusterCompute(cmd);
    VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_SHADOW);
    VK_Volumetrics_RecordCompute(cmd, ctx->current_frame);
    VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_VOL_COMPUTE);
    VK_Entity_ResetFlareQueries(cmd);

    // Native menu previews are submitted after RmlUi has queued its draw
    // list. Overlay only the no-world subview entity pass after the UI so the
    // opaque shell background cannot hide it; the preserved entity scissor
    // keeps the model inside the authored preview surface.
    const bool entity_overlay = VK_Entity_IsNoWorldSubview();

    const bool depth_dof = !entity_overlay && VK_PostProcess_UsesDof();
    // Preserve native MSAA continuously across DOF, bloom, color correction,
    // and resolution scaling (downscale and supersampling): the MSAA scene pass
    // resolves both color and depth/stencil via VK_KHR_depth_stencil_resolve
    // into the single-sample linear_scene_image and depth_image at scene_extent.
    ctx->scene_single_sample_active = false;
    const bool draw_world = !vk_draw_world || vk_draw_world->integer;
    const bool draw_entities = (!entity_overlay || linear_scene) &&
        (!vk_draw_entities || vk_draw_entities->integer);
    const bool rt_can_target = linear_scene
        ? (frame->linear_scene_image != VK_NULL_HANDLE &&
           frame->linear_scene_view != VK_NULL_HANDLE &&
           frame->depth_sample_view != VK_NULL_HANDLE)
        : (!R_CropActive() &&
           ctx->swapchain_transfer_dst_supported &&
           frame->liquid_scene_image != VK_NULL_HANDLE &&
           frame->liquid_scene_view != VK_NULL_HANDLE &&
           frame->depth_sample_view != VK_NULL_HANDLE);
    const bool rt_active = !entity_overlay && draw_world && rt_can_target &&
        ctx->scene_load_render_pass != VK_NULL_HANDLE && VK_RT_IsActive();
    const bool rt_skip_liquids = rt_active && VK_RT_TracedLiquidsActive();
    if (rt_active && scene_multisampled &&
        ctx->scene_single_sample_render_pass != VK_NULL_HANDLE &&
        ctx->scene_single_sample_load_render_pass != VK_NULL_HANDLE) {
        VkFramebuffer ss_fb = linear_scene
            ? frame->linear_scene_single_sample_framebuffer
            : frame->framebuffers[image_index];
        if (ss_fb != VK_NULL_HANDLE) {
            ctx->scene_single_sample_active = true;
            render_info.renderPass = ctx->scene_single_sample_render_pass;
            render_info.framebuffer = ss_fb;
        }
    }
    const VkDescriptorSet scene_descriptor_set = linear_scene
        ? frame->linear_scene_copy_descriptor_set
        : frame->liquid_scene_descriptor_set;
    const VkDescriptorSet liquid_scene_descriptor_set = linear_scene
        ? frame->linear_scene_copy_base_descriptor_set
        : frame->liquid_scene_descriptor_set;
    const bool transparent_world = draw_world &&
        VK_World_HasTransparentBatches();
    const bool liquid_refraction = !entity_overlay && !rt_skip_liquids &&
        transparent_world &&
        ctx->scene_load_render_pass && liquid_scene_descriptor_set &&
        VK_World_UsesRefraction();
    const bool deferred_caustics = !entity_overlay && !rt_skip_liquids &&
        draw_world &&
        ctx->scene_load_render_pass && liquid_scene_descriptor_set &&
        frame->liquid_depth_view && ctx->depth_transfer_src_supported &&
        R_Liquids_WantsMediumPass() &&
        VK_World_HasDeferredCausticVolumes();
    const bool lava_heat_haze = !entity_overlay && !rt_skip_liquids &&
        draw_world &&
        ctx->scene_load_render_pass && liquid_scene_descriptor_set &&
        frame->liquid_depth_view && ctx->depth_transfer_src_supported &&
        VK_World_HasLavaHeatHaze();
    const bool vol_opaque_composite = !entity_overlay && draw_world &&
        VK_PostProcess_CanCompositeVolOpaque() &&
        ctx->scene_load_render_pass && liquid_scene_descriptor_set &&
        frame->liquid_depth_view && ctx->depth_transfer_src_supported &&
        VK_World_HasVolComposite();
    const bool fx_has_blood = !entity_overlay && draw_world &&
        VK_EnhancedFX_HasBloodDecals();
    const bool fx_has_distort = !entity_overlay && draw_world &&
        ctx->scene_load_render_pass && liquid_scene_descriptor_set &&
        frame->liquid_depth_view && ctx->depth_transfer_src_supported &&
        VK_EnhancedFX_HasDistortion();
    const bool fx_has_particles = !entity_overlay && draw_world &&
        VK_EnhancedFX_HasParticles();
    const bool fx_needs_depth_copy = (fx_has_distort || fx_has_particles) &&
        ctx->scene_load_render_pass && frame->liquid_depth_view &&
        ctx->depth_transfer_src_supported;
    const bool fx_post_pass = (fx_has_distort || fx_has_particles) &&
        ctx->scene_load_render_pass != VK_NULL_HANDLE;
    VK_PostProcess_SetVolOpaqueComposited(vol_opaque_composite);
    /* Bind Enhanced FX UBO and scene views ONCE before any render pass begins so
     * descriptor sets shared across Blood Decals, Distortion, and FX passes are
     * never mutated mid-command-buffer (VUID-vkUpdateDescriptorSets-None-03047). */
    if (fx_has_blood || fx_post_pass) {
        VkImageView fx_color_view = fx_has_distort
            ? (linear_scene ? frame->linear_scene_copy_base_view : frame->liquid_scene_view)
            : VK_NULL_HANDLE;
        VkImageView fx_depth_view = fx_needs_depth_copy
            ? frame->liquid_depth_view
            : VK_NULL_HANDLE;
        VK_EnhancedFX_BindSceneViews(ctx, ctx->current_frame,
                                     fx_color_view, fx_depth_view,
                                     fx_needs_depth_copy, vol_opaque_composite);
    }
    const bool split_for_liquids = liquid_refraction || deferred_caustics ||
                                   vol_opaque_composite;
    const bool split_after_opaque = split_for_liquids || rt_active;
    const bool direct_linear_presentation = linear_scene &&
        (ctx->direct_scene_sample_active ||
         (!liquid_refraction && !VK_PostProcess_RequiresSceneCopy()));
    const bool postprocess_composite = VK_PostProcess_UsesCompositePass();
    // CRT always samples the full-resolution presentation composite. A
    // scaled or float scene allocates that copy lazily, so only record the
    // CRT pass after its descriptor is available.
    const bool crt_postprocess = VK_PostProcess_UsesCrtPass() &&
        frame->liquid_scene_descriptor_set;
    const bool ui_enabled = !vk_draw_ui || vk_draw_ui->integer;
    const bool menu_blur_active = ui_enabled &&
        ctx->presentation_overlay_render_pass != VK_NULL_HANDLE &&
        VK_PostProcess_UsesMenuBlur();
    const uint32_t menu_blur_split = menu_blur_active
        ? VK_PostProcess_GetMenuBlurSplit() : 0u;
    const bool final_postprocess = ctx->presentation_load_render_pass &&
        scene_descriptor_set && postprocess_composite;
    const bool depth_ssao = !entity_overlay && final_postprocess &&
        (VK_PostProcess_UsesSsao() || VK_PostProcess_UsesContactShadows() ||
         VK_PostProcess_UsesSsr() || VK_PostProcess_UsesTaa() ||
         VK_PostProcess_UsesMotionBlur());
    const bool depth_vol = !entity_overlay && final_postprocess &&
        VK_PostProcess_UsesVolumetrics();
    const bool scaled_scene_blit = linear_scene &&
        !ctx->scene_is_float && ctx->scaled_scene_blit_supported &&
        !liquid_refraction && VK_PostProcess_AllowsScaledSceneBlit();
    const bool bloom_emission = !ctx->scene_bloom_mrt_active &&
        final_postprocess &&
        VK_PostProcess_UsesBloomEmission() &&
        ctx->bloom_extract_render_pass && frame->bloom_emission_image &&
        frame->bloom_emission_framebuffer;
    const bool sampled_rim_bloom = bloom_emission && draw_entities &&
        ctx->bloom_rim_extract_render_pass &&
        frame->bloom_rim_emission_framebuffer &&
        VK_Entity_HasBloomRimDepthSampling(liquid_refraction);
    // The resolved depth image exists for every MSAA frame, but is meaningful
    // only to native liquid continuation, DOF, SSAO, and fallback bloom extraction
    // (which depth-tests against frame->depth_view). When none is active, skip
    // the expensive sample-zero depth/stencil resolve while retaining the
    // colour resolve and identical scene draws.
    const bool elide_msaa_depth_resolve = scene_multisampled &&
        !ctx->scene_single_sample_active && !rt_active &&
        !liquid_refraction && !depth_dof && !bloom_emission &&
        !deferred_caustics && !vol_opaque_composite && !depth_ssao &&
        !depth_vol && !fx_needs_depth_copy &&
        ctx->scene_no_depth_resolve_render_pass;
    if (elide_msaa_depth_resolve) {
        render_info.renderPass = ctx->scene_no_depth_resolve_render_pass;
        VK_Debug_RecordMSAADepthResolveElision();
    }

    /* Compile lightweight diagnostic frame render-graph only when requested
       (avoids per-frame graph construction/compilation overhead on hot frames). */
    static cvar_t *vk_rg_trace = NULL;
    if (!vk_rg_trace) {
        vk_rg_trace = Cvar_Get("r_vk_rendergraph_trace", "0", 0);
    }
    if ((vk_rg_trace && vk_rg_trace->integer) || ctx->frame_rg.pass_count == 0) {
        static uint64_t vk_rg_frame_id = 0;
        const uint64_t rg_now_ms = Sys_Milliseconds();
        r_rg_t *rg = &ctx->frame_rg;
        R_RG_BeginFrame(rg);
        const uint32_t sw = max(ctx->swapchain.extent.width, 1u);
        const uint32_t sh = max(ctx->swapchain.extent.height, 1u);
        const uint32_t cw = max(ctx->scene_extent.width, 1u);
        const uint32_t ch = max(ctx->scene_extent.height, 1u);
        const uint32_t smps = (uint32_t)VK_SampleCountValue(ctx->scene_samples);

        r_rg_image_desc_t swap_desc = {
            .width = sw,
            .height = sh,
            .format_key = (uint32_t)ctx->swapchain.format,
            .samples = 1u,
            .usage = R_RG_USAGE_COLOR_ATTACH,
            .estimated_bytes = (uint64_t)sw * sh * 4ULL,
        };
        r_rg_image_desc_t scene_desc = {
            .width = cw,
            .height = ch,
            .format_key = (uint32_t)ctx->scene_format,
            .samples = smps,
            .usage = R_RG_USAGE_COLOR_ATTACH | R_RG_USAGE_SAMPLED,
            .estimated_bytes = (uint64_t)cw * ch * (ctx->scene_is_float ? 8ULL : 4ULL) * smps,
        };
        r_rg_image_desc_t depth_desc = {
            .width = cw,
            .height = ch,
            .format_key = (uint32_t)ctx->swapchain.depth_format,
            .samples = smps,
            .usage = R_RG_USAGE_DEPTH_ATTACH | R_RG_USAGE_SAMPLED,
            .estimated_bytes = (uint64_t)cw * ch * 4ULL * smps,
        };
        uint32_t res_swap = R_RG_ImportExternal(rg, "swapchain", &swap_desc, R_RG_STATE_PRESENT);
        uint32_t res_scene = linear_scene
            ? R_RG_DeclareTransient(rg, "linear_scene", &scene_desc)
            : res_swap;
        uint32_t res_depth = R_RG_DeclareTransient(rg, "scene_depth", &depth_desc);
        uint32_t res_bloom = R_RG_INVALID_RESOURCE;
        uint32_t res_dof = R_RG_INVALID_RESOURCE;

        R_RG_AddPass(rg, "shadows", R_RG_PASS_GRAPHICS, false);
        if (VK_Shadow_ClusteredLightsActive()) {
            R_RG_AddPass(rg, "light_clusters", R_RG_PASS_COMPUTE, false);
        }
        uint32_t p_scene = R_RG_AddPass(rg, "scene_opaque", R_RG_PASS_GRAPHICS, false);
        R_RG_PassWrite(rg, p_scene, res_scene, R_RG_STATE_COLOR_WRITE);
        R_RG_PassWrite(rg, p_scene, res_depth, R_RG_STATE_DEPTH_WRITE);
        if (ctx->scene_bloom_mrt_active || bloom_emission) {
            res_bloom = R_RG_DeclareTransient(rg, "bloom_emission", &scene_desc);
            R_RG_PassWrite(rg, p_scene, res_bloom, R_RG_STATE_COLOR_WRITE);
        }
        if (depth_dof) {
            r_rg_image_desc_t dof_desc = scene_desc;
            dof_desc.samples = 1u;
            dof_desc.estimated_bytes = (uint64_t)cw * ch * (ctx->scene_is_float ? 8ULL : 4ULL);
            res_dof = R_RG_DeclareTransient(rg, "dof_temp", &dof_desc);
            uint32_t p_dof = R_RG_AddPass(rg, "dof", R_RG_PASS_GRAPHICS, false);
            R_RG_PassRead(rg, p_dof, res_scene, R_RG_STATE_SHADER_READ);
            R_RG_PassRead(rg, p_dof, res_depth, R_RG_STATE_SHADER_READ);
            R_RG_PassWrite(rg, p_dof, res_dof, R_RG_STATE_COLOR_WRITE);
        }
        if (final_postprocess) {
            uint32_t p_post = R_RG_AddPass(rg, "postprocess_ui", R_RG_PASS_GRAPHICS, false);
            R_RG_PassRead(rg, p_post,
                          res_dof != R_RG_INVALID_RESOURCE ? res_dof : res_scene,
                          R_RG_STATE_SHADER_READ);
            if (res_bloom != R_RG_INVALID_RESOURCE) {
                R_RG_PassRead(rg, p_post, res_bloom, R_RG_STATE_SHADER_READ);
            }
            R_RG_PassWrite(rg, p_post, res_swap, R_RG_STATE_COLOR_WRITE);
        }
        R_RG_Compile(rg, &ctx->rg_pool, ++vk_rg_frame_id, rg_now_ms, NULL, NULL);
    }

    VkExtent2D reflect_extent = { 0, 0 };
    VkDescriptorSet reflect_scene_set = VK_NULL_HANDLE;
    VkDescriptorSet reflect_opaque_set = VK_NULL_HANDLE;
    if (!rt_active && draw_world && VK_World_HasPlanarReflection(&reflect_extent)) {
        VkImageView refract_view = liquid_refraction
            ? (linear_scene ? frame->linear_scene_copy_base_view : frame->liquid_scene_view)
            : VK_NULL_HANDLE;
        if (VK_EnsureReflectResources(ctx, frame, reflect_extent, refract_view)) {
            vec3_t reflect_org;
            const bool override_vieworg = VK_World_GetReflectViewOrigin(reflect_org);
            if (override_vieworg) {
                VK_Shadow_CmdOverrideViewOrigin(cmd, reflect_org, false);
            }
            VkClearValue reflect_clears[2] = {
                { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } } },
                { .depthStencil = { 1.0f, 0 } },
            };
            VkRenderPassBeginInfo rpass_info = {
                .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                .renderPass = ctx->reflect_render_pass,
                .framebuffer = frame->reflect_framebuffer,
                .renderArea = { { 0, 0 }, reflect_extent },
                .clearValueCount = 2,
                .pClearValues = reflect_clears,
            };
            vkCmdBeginRenderPass(cmd, &rpass_info, VK_SUBPASS_CONTENTS_INLINE);
            VK_World_RecordReflectionOpaque(cmd, &reflect_extent);
            if (draw_entities) {
                float reflect_vp[16];
                if (VK_World_GetReflectViewProj(reflect_vp)) {
                    VK_Entity_RecordReflection(cmd, &reflect_extent, reflect_vp);
                    vec3_t r_org, r_ang;
                    float r_fx = 90.0f, r_fy = 90.0f;
                    if (VK_World_GetReflectCamera(r_org, r_ang, &r_fx, &r_fy)) {
                        VK_EnhancedFX_RecordReflection(cmd, &reflect_extent, reflect_vp,
                                                       r_org, r_ang, r_fx, r_fy);
                    }
                }
            }
            vkCmdEndRenderPass(cmd);
            if (override_vieworg) {
                VK_Shadow_CmdOverrideViewOrigin(cmd, NULL, true);
            }
            reflect_scene_set = frame->reflect_scene_descriptor_set;
            reflect_opaque_set = frame->reflect_opaque_descriptor_set;
        }
    } else if (frame->reflect_framebuffer && !R_Portals_IsEnabled()) {
        static cvar_t *rw_cv = NULL;
        if (!rw_cv) rw_cv = Cvar_FindVar("r_reflectivewater");
        if (!rw_cv || rw_cv->integer <= 0) {
            VK_DestroyReflectFrameResources(ctx, frame);
        }
    }

    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    if (draw_world) {
        VK_World_RecordOpaque(cmd, &ctx->scene_extent, reflect_opaque_set);
        if (!rt_active) {
            VK_Sky3D_RecordScene(cmd, &ctx->scene_extent, ctx->current_frame);
            VK_World_RecordDecals(cmd, &ctx->scene_extent);
            VK_EnhancedFX_RecordBloodDecals(cmd, &ctx->scene_extent);
        }
    }
    VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_OPAQUE_WORLD);
    if (draw_entities) {
        if (vol_opaque_composite || rt_active) {
            VK_Entity_RecordOpaqueOnly(cmd, &ctx->scene_extent);
        } else if (transparent_world || fx_post_pass) {
            VK_Entity_RecordBeforeLiquid(cmd, &ctx->scene_extent);
        } else {
            VK_Entity_Record(cmd, &ctx->scene_extent);
        }
    }
    VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_OPAQUE_ENTITY);
    if (!split_after_opaque) {
        // Preserve OpenGL's transparent sequence even when liquid refraction
        // is disabled: alpha-back entities must be in the scene before world
        // alpha faces, while effects and alpha-front entities remain late.
        if (transparent_world) {
            VK_World_RecordAlpha(cmd, &ctx->scene_extent, reflect_scene_set);
        }
        if (draw_entities && (transparent_world || fx_post_pass)) {
            if (fx_post_pass) {
                VK_Entity_RecordPostLiquid(cmd, &ctx->scene_extent);
            } else {
                VK_Entity_RecordAfterLiquid(cmd, &ctx->scene_extent);
            }
        }
        if (!fx_post_pass) {
            VK_Debug_RecordShowTris(cmd, &ctx->scene_extent);
            VK_Debug_Record(cmd, &ctx->scene_extent);
        }
        if (!final_postprocess && !linear_scene && !fx_post_pass &&
            ui_enabled) {
            if (menu_blur_active) {
                VK_UI_RecordSceneRange(cmd, &ctx->swapchain.extent, 0u,
                                       menu_blur_split);
            } else {
                VK_UI_RecordScene(cmd, &ctx->swapchain.extent);
            }
        }
        if (entity_overlay && !linear_scene && scene_multisampled &&
            (!vk_draw_entities || vk_draw_entities->integer)) {
            // The normal entity pipelines target the scene render pass.  Keep
            // no-world previews there under MSAA so their resolved output is
            // composited natively, rather than binding an incompatible
            // single-sample presentation pass.
            VK_Entity_Record(cmd, &ctx->scene_extent);
        }
    }
    vkCmdEndRenderPass(cmd);

    if (rt_active) {
        bool rt_ok = false;
        const bool rt_trace_liquid_refl =
            (VK_RT_IsHybridActive() || VK_RT_IsReflectionsOnlyActive()) && liquid_refraction;
        if (linear_scene) {
            VK_ImageBarrier(cmd, frame->linear_scene_image,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            VK_DepthToComputeRead(cmd, frame);
            rt_ok = VK_RT_RecordFrame(cmd, ctx->current_frame,
                                      frame->linear_scene_image,
                                      frame->linear_scene_view,
                                      frame->depth_sample_view,
                                      ctx->scene_format, ctx->scene_extent,
                                      false, rt_trace_liquid_refl);
            if (!rt_ok) {
                VK_ImageBarrier(cmd, frame->linear_scene_image,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                VK_ACCESS_SHADER_READ_BIT,
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
            }
            VK_DepthFromComputeToAttachment(cmd, frame);
        } else {
            VK_SceneCopy_Record(cmd, image_index, 1u);
            VK_ImageBarrier(cmd, frame->liquid_scene_image,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            VK_DepthToComputeRead(cmd, frame);
            rt_ok = VK_RT_RecordFrame(cmd, ctx->current_frame,
                                      ctx->swapchain.images[image_index],
                                      frame->liquid_scene_view,
                                      frame->depth_sample_view,
                                      ctx->swapchain.format, ctx->swapchain.extent,
                                      true, rt_trace_liquid_refl);
            if (!rt_ok) {
                VK_ImageBarrier(cmd, ctx->swapchain.images[image_index],
                                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                0,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
            }
            VK_DepthFromComputeToAttachment(cmd, frame);
        }
        if (rt_ok && VK_RT_HasLiquidReflections()) {
            VkImageView refract_view = linear_scene
                ? frame->linear_scene_copy_base_view
                : frame->liquid_scene_view;
            VkImageView rt_refl_view = VK_RT_GetLiquidReflectionView();
            if (VK_EnsureRtLiquidReflectDescriptor(ctx, frame, refract_view, rt_refl_view)) {
                reflect_scene_set = frame->rt_liquid_scene_descriptor_set;
                VK_Shadow_SetReflectStrength(2.0f);
            } else {
                VK_Shadow_SetReflectStrength(0.0f);
            }
        } else {
            VK_Shadow_SetReflectStrength(0.0f);
        }
    }

    if (bloom_emission) {
        VK_BloomEmission_Record(cmd, frame, &ctx->scene_extent,
                                draw_entities, liquid_refraction, false);
        if (sampled_rim_bloom) {
            VK_DepthToShaderRead(cmd, frame);
            VK_BloomEmission_Record(cmd, frame, &ctx->scene_extent,
                                    true, liquid_refraction, true);
            VK_DepthToAttachment(cmd, frame);
        }
    }

    bool depth_copied_current = false;
    if (split_for_liquids) {
        VK_LiquidDepthCopy_Record(cmd, frame);
        depth_copied_current = true;
        if (deferred_caustics || vol_opaque_composite) {
            if (!linear_scene) {
                VK_ImageBarrier(cmd, ctx->swapchain.images[image_index],
                                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
            }
            VkRenderPassBeginInfo caustics_info = render_info;
            caustics_info.renderPass = ctx->scene_single_sample_active
                ? ctx->scene_single_sample_load_render_pass
                : ctx->scene_load_render_pass;
            vkCmdBeginRenderPass(cmd, &caustics_info, VK_SUBPASS_CONTENTS_INLINE);
            if (rt_active && draw_world) {
                VK_World_RecordDecals(cmd, &ctx->scene_extent);
                VK_EnhancedFX_RecordBloodDecals(cmd, &ctx->scene_extent);
            }
            if (deferred_caustics) {
                VK_World_RecordDeferredCaustics(cmd, &ctx->scene_extent,
                                                liquid_scene_descriptor_set);
            }
            if (vol_opaque_composite) {
                VK_World_RecordVolComposite(cmd, &ctx->scene_extent,
                                            liquid_scene_descriptor_set);
                if (draw_entities) {
                    VK_Entity_RecordAlphaBack(cmd, &ctx->scene_extent);
                }
            } else if (rt_active && draw_entities) {
                VK_Entity_RecordAlphaBack(cmd, &ctx->scene_extent);
            }
            if (!liquid_refraction) {
                if (transparent_world) {
                    VK_World_RecordAlphaEx(cmd, &ctx->scene_extent,
                                           reflect_scene_set, rt_skip_liquids);
                    depth_copied_current = false;
                }
                if (draw_entities && (transparent_world || vol_opaque_composite || rt_active || fx_post_pass)) {
                    if (fx_post_pass) {
                        VK_Entity_RecordPostLiquid(cmd, &ctx->scene_extent);
                    } else {
                        VK_Entity_RecordAfterLiquid(cmd, &ctx->scene_extent);
                    }
                }
                if (!fx_post_pass) {
                    VK_Debug_RecordShowTris(cmd, &ctx->scene_extent);
                    VK_Debug_Record(cmd, &ctx->scene_extent);
                }
                if (!final_postprocess && !linear_scene && !fx_post_pass &&
                    ui_enabled) {
                    if (menu_blur_active) {
                        VK_UI_RecordSceneRange(cmd, &ctx->swapchain.extent, 0u,
                                               menu_blur_split);
                    } else {
                        VK_UI_RecordScene(cmd, &ctx->swapchain.extent);
                    }
                }
            }
            vkCmdEndRenderPass(cmd);
        }
        if (liquid_refraction) {
            const uint32_t refract_mips =
                R_Liquids_WantsRefractionMips() ? 5u : 1u;
            if (linear_scene) {
                VK_LinearSceneCopy_Record(cmd, refract_mips);
            } else {
                VK_SceneCopy_Record(cmd, image_index, refract_mips);
            }
            VK_DepthAttachmentBarrier(cmd, frame);

            VkRenderPassBeginInfo liquid_info = render_info;
            liquid_info.renderPass = ctx->scene_single_sample_active
                ? ctx->scene_single_sample_load_render_pass
                : ctx->scene_load_render_pass;
            vkCmdBeginRenderPass(cmd, &liquid_info, VK_SUBPASS_CONTENTS_INLINE);
            if (rt_active && !deferred_caustics && !vol_opaque_composite) {
                if (draw_world) {
                    VK_World_RecordDecals(cmd, &ctx->scene_extent);
                    VK_EnhancedFX_RecordBloodDecals(cmd, &ctx->scene_extent);
                }
                if (draw_entities) {
                    VK_Entity_RecordAlphaBack(cmd, &ctx->scene_extent);
                }
            }
            VK_World_RecordAlphaEx(cmd, &ctx->scene_extent,
                                   reflect_scene_set ? reflect_scene_set
                                                     : liquid_scene_descriptor_set,
                                   rt_skip_liquids);
            depth_copied_current = false;
            if (lava_heat_haze) {
                vkCmdEndRenderPass(cmd);
                if (linear_scene) {
                    VK_LinearSceneCopy_Record(cmd, 1u);
                } else {
                    VK_SceneCopy_Record(cmd, image_index, 1u);
                }
                VK_LiquidDepthCopy_Record(cmd, frame);
                depth_copied_current = true;
                VK_DepthAttachmentBarrier(cmd, frame);
                vkCmdBeginRenderPass(cmd, &liquid_info, VK_SUBPASS_CONTENTS_INLINE);
                VK_World_RecordLavaHeatHaze(cmd, &ctx->scene_extent,
                                            liquid_scene_descriptor_set);
            }
            if (!vk_draw_entities || vk_draw_entities->integer) {
                if (fx_post_pass) {
                    VK_Entity_RecordPostLiquid(cmd, &ctx->scene_extent);
                } else {
                    VK_Entity_RecordAfterLiquid(cmd, &ctx->scene_extent);
                }
            }
            if (!fx_post_pass) {
                VK_Debug_RecordShowTris(cmd, &ctx->scene_extent);
                VK_Debug_Record(cmd, &ctx->scene_extent);
            }
            if (!final_postprocess && !linear_scene && !fx_post_pass &&
                ui_enabled) {
                if (menu_blur_active) {
                    VK_UI_RecordSceneRange(cmd, &ctx->swapchain.extent, 0u,
                                           menu_blur_split);
                } else {
                    VK_UI_RecordScene(cmd, &ctx->swapchain.extent);
                }
            }
            vkCmdEndRenderPass(cmd);
        }
    } else if (rt_active) {
        /* Composite transparent world glass/alpha, alpha entities, particles,
         * beams, debug overlays, and direct-swapchain UI over the raytraced
         * opaque scene while preserving the exact opaque depth buffer. */
        if (!linear_scene) {
            VK_ImageBarrier(cmd, ctx->swapchain.images[image_index],
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        }
        VkRenderPassBeginInfo rt_cont_info = render_info;
        rt_cont_info.renderPass = ctx->scene_single_sample_active
            ? ctx->scene_single_sample_load_render_pass
            : ctx->scene_load_render_pass;
        vkCmdBeginRenderPass(cmd, &rt_cont_info, VK_SUBPASS_CONTENTS_INLINE);
        if (draw_world) {
            VK_World_RecordDecals(cmd, &ctx->scene_extent);
            VK_EnhancedFX_RecordBloodDecals(cmd, &ctx->scene_extent);
        }
        if (draw_entities) {
            VK_Entity_RecordAlphaBack(cmd, &ctx->scene_extent);
        }
        if (transparent_world) {
            VK_World_RecordAlphaEx(cmd, &ctx->scene_extent, reflect_scene_set,
                                   rt_skip_liquids);
        }
        if (draw_entities) {
            if (fx_post_pass) {
                VK_Entity_RecordPostLiquid(cmd, &ctx->scene_extent);
            } else {
                VK_Entity_RecordAfterLiquid(cmd, &ctx->scene_extent);
            }
        }
        if (!fx_post_pass) {
            VK_Debug_RecordShowTris(cmd, &ctx->scene_extent);
            VK_Debug_Record(cmd, &ctx->scene_extent);
        }
        if (!final_postprocess && !linear_scene && !fx_post_pass &&
            ui_enabled) {
            if (menu_blur_active) {
                VK_UI_RecordSceneRange(cmd, &ctx->swapchain.extent, 0u,
                                       menu_blur_split);
            } else {
                VK_UI_RecordScene(cmd, &ctx->swapchain.extent);
            }
        }
        vkCmdEndRenderPass(cmd);
    }

    if (fx_post_pass) {
        if (fx_has_distort) {
            if (linear_scene) {
                VK_LinearSceneCopy_Record(cmd, 1u);
            } else {
                VK_SceneCopy_Record(cmd, image_index, 1u);
            }
        } else if (!linear_scene) {
            VK_ImageBarrier(cmd, ctx->swapchain.images[image_index],
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        }
        bool depth_copied_now = false;
        if (fx_needs_depth_copy && !depth_copied_current) {
            VK_LiquidDepthCopy_Record(cmd, frame);
            depth_copied_now = true;
        }
        if (scene_multisampled || !depth_copied_now) {
            VK_DepthAttachmentBarrier(cmd, frame);
        }

        VkRenderPassBeginInfo fx_info = render_info;
        fx_info.renderPass = ctx->scene_single_sample_active
            ? ctx->scene_single_sample_load_render_pass
            : ctx->scene_load_render_pass;
        vkCmdBeginRenderPass(cmd, &fx_info, VK_SUBPASS_CONTENTS_INLINE);
        if (fx_has_distort) {
            VK_EnhancedFX_RecordDistortion(cmd, &ctx->scene_extent);
        }
        if (fx_has_particles) {
            VK_EnhancedFX_RecordFX(cmd, &ctx->scene_extent);
        }
        if (draw_entities) {
            VK_Entity_RecordAlphaFront(cmd, &ctx->scene_extent);
        }
        VK_Debug_RecordShowTris(cmd, &ctx->scene_extent);
        VK_Debug_Record(cmd, &ctx->scene_extent);
        if (!final_postprocess && !linear_scene && ui_enabled) {
            if (menu_blur_active) {
                VK_UI_RecordSceneRange(cmd, &ctx->swapchain.extent, 0u,
                                       menu_blur_split);
            } else {
                VK_UI_RecordScene(cmd, &ctx->swapchain.extent);
            }
        }
        vkCmdEndRenderPass(cmd);
    }

    if (liquid_refraction && bloom_emission && draw_entities &&
        ctx->bloom_overlay_extract_render_pass &&
        VK_Entity_HasDepthHackBloomEmission()) {
        VK_BloomDepthHackEmission_Record(cmd, frame, &ctx->scene_extent);
    }

    VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_SCENE);
    ctx->scene_single_sample_active = false;

    if (!final_postprocess && !linear_scene && menu_blur_active) {
        VK_RecordMenuBlurOverlayPass(cmd, ctx, frame, image_index,
                                     overlay_clear_values,
                                     q_countof(overlay_clear_values),
                                     menu_blur_split);
    }

    bool ui_recorded = false;
    bool vol_raymarch_marked = false;
    bool presentation_prepared = !linear_scene;
    if ((scaled_scene_blit || (linear_scene && !final_postprocess && ctx->scaled_scene_blit_supported)) &&
        VK_BlitScaledSceneToPresentation(cmd, image_index)) {
        // The native transfer path already prepared presentation for the
        // standard full-swapchain UI overlay render pass below.
        presentation_prepared = true;
    } else if (final_postprocess) {
        // Sample the completed 3D scene directly when possible (avoiding a
        // full-res copy), run bloom/DOF, and overwrite the swapchain through
        // native Vulkan composition with UI merged into the final pass.
        const bool bloom_mrt_read = ctx->scene_bloom_mrt_active &&
            VK_PostProcess_UsesBloom() && frame->bloom_emission_image != VK_NULL_HANDLE;
        if (direct_linear_presentation) {
            VK_LinearSceneDirectToShaderRead(cmd, bloom_mrt_read);
        } else {
            if (linear_scene) {
                VK_LinearSceneCopy_Record(cmd, 1u);
            } else {
                VK_SceneCopy_Record(cmd, image_index, 1u);
            }
            if (bloom_mrt_read) {
                VK_ImageBarrier(cmd, frame->bloom_emission_image,
                                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                VK_ACCESS_SHADER_READ_BIT,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
                frame->bloom_emission_initialized = true;
            }
        }
        const bool depth_for_post = depth_ssao || depth_vol;
        if (depth_for_post) {
            VK_DepthToShaderRead(cmd, frame);
        }
        VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_VOL_RAYMARCH_BEGIN);
        if (depth_vol && VK_Volumetrics_EffectiveMode() == R_VOL_MODE_RAYMARCH) {
            VK_Volumetrics_RecordRaymarch(cmd, ctx->current_frame, frame->depth_sample_view);
        }
        VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_VOL_RAYMARCH_END);
        vol_raymarch_marked = true;
        if (linear_scene && VK_PostProcess_UsesAutoExposure()) {
            VK_PostProcess_RecordAutoExposure(cmd);
        }
        if (depth_dof) {
            if (!depth_for_post) {
                VK_DepthToShaderRead(cmd, frame);
            }
            VK_PostProcess_RecordDof(cmd);
            if (!depth_for_post) {
                VK_DepthToAttachment(cmd, frame);
            }
        }
        VK_PostProcess_RecordBloom(cmd);

        if (postprocess_composite) {
            VkRenderPassBeginInfo final_info = {
                .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                .renderPass = ctx->presentation_load_render_pass,
                .framebuffer = frame->framebuffers[image_index],
                .renderArea = {
                    .offset = { 0, 0 },
                    .extent = ctx->swapchain.extent,
                },
            };
            vkCmdBeginRenderPass(cmd, &final_info, VK_SUBPASS_CONTENTS_INLINE);
            VK_RecordCropBarsClear(cmd, &ctx->swapchain.extent);
            VK_PostProcess_RecordFinal(
                cmd, &ctx->swapchain.extent,
                direct_linear_presentation
                    ? frame->linear_scene_descriptor_set
                    : scene_descriptor_set,
                direct_linear_presentation);
            if (ui_enabled) {
                if (menu_blur_active) {
                    VK_UI_RecordRange(cmd, &ctx->swapchain.extent, 0u,
                                      menu_blur_split);
                } else {
                    VK_UI_Record(cmd, &ctx->swapchain.extent);
                }
            }
            presentation_prepared = true;
            ui_recorded = true;
            vkCmdEndRenderPass(cmd);
            if (menu_blur_active) {
                VK_RecordMenuBlurOverlayPass(cmd, ctx, frame, image_index,
                                             overlay_clear_values,
                                             q_countof(overlay_clear_values),
                                             menu_blur_split);
            }
            if (!entity_overlay && VK_PostProcess_UsesTemporalHistory()) {
                VkImage hist_src = direct_linear_presentation
                    ? frame->linear_scene_image
                    : (linear_scene ? frame->linear_scene_copy_image : frame->liquid_scene_image);
                VkExtent2D hist_ext = linear_scene ? ctx->scene_extent : VK_ActiveExtent(ctx);
                VK_PostProcess_RecordTemporalHistoryCopy(cmd, hist_src, hist_ext);
            }
        }
        if (depth_for_post) {
            VK_DepthToAttachment(cmd, frame);
        }
    }

    if ((final_postprocess || linear_scene) && !ui_recorded) {
        VkRenderPassBeginInfo ui_overlay_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = presentation_prepared
                ? ctx->presentation_overlay_render_pass
                : ctx->presentation_render_pass,
            .framebuffer = frame->framebuffers[image_index],
            .renderArea = {
                .offset = { 0, 0 },
                .extent = ctx->swapchain.extent,
            },
            .clearValueCount = q_countof(overlay_clear_values),
            .pClearValues = overlay_clear_values,
        };
        vkCmdBeginRenderPass(cmd, &ui_overlay_info, VK_SUBPASS_CONTENTS_INLINE);
        VK_RecordCropBarsClear(cmd, &ctx->swapchain.extent);
        if (ui_enabled) {
            if (menu_blur_active) {
                VK_UI_RecordRange(cmd, &ctx->swapchain.extent, 0u,
                                  menu_blur_split);
            } else {
                VK_UI_Record(cmd, &ctx->swapchain.extent);
            }
        }
        vkCmdEndRenderPass(cmd);
        if (menu_blur_active) {
            VK_RecordMenuBlurOverlayPass(cmd, ctx, frame, image_index,
                                         overlay_clear_values,
                                         q_countof(overlay_clear_values),
                                         menu_blur_split);
        }
    }

    if (entity_overlay && !linear_scene && !scene_multisampled &&
        (!vk_draw_entities || vk_draw_entities->integer)) {
        VkRenderPassBeginInfo overlay_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = ctx->presentation_overlay_render_pass,
            .framebuffer = frame->framebuffers[image_index],
            .renderArea = {
                .offset = { 0, 0 },
                .extent = ctx->swapchain.extent,
            },
            .clearValueCount = q_countof(overlay_clear_values),
            .pClearValues = overlay_clear_values,
        };
        vkCmdBeginRenderPass(cmd, &overlay_info, VK_SUBPASS_CONTENTS_INLINE);
        VK_Entity_Record(cmd, &ctx->swapchain.extent);
        vkCmdEndRenderPass(cmd);
    }

    if (vk_showtearing && vk_showtearing->integer) {
        VK_RecordTearingDiagnostic(cmd, image_index);
    }

    if (crt_postprocess && ctx->presentation_load_render_pass) {
        // Apply CRT over the entire composited presentation image (3D scene,
        // HUD, menus, console, and UI overlays) before screenshot capture.
        VK_SceneCopy_Record(cmd, image_index, 1u);
        VkRenderPassBeginInfo crt_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = ctx->presentation_load_render_pass,
            .framebuffer = frame->framebuffers[image_index],
            .renderArea = {
                .offset = { 0, 0 },
                .extent = ctx->swapchain.extent,
            },
        };
        vkCmdBeginRenderPass(cmd, &crt_info, VK_SUBPASS_CONTENTS_INLINE);
        VK_PostProcess_RecordCrt(
            cmd, &ctx->swapchain.extent,
            frame->liquid_scene_descriptor_set,
            ctx->display_history_descriptor_set,
            ctx->display_history_initialized);
        vkCmdEndRenderPass(cmd);
        if (VK_PostProcess_UsesDisplayHistory() && ctx->display_history_image) {
            VK_DisplayHistoryCopy_Record(cmd, image_index);
        }
    }

    if (!vol_raymarch_marked) {
        VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_VOL_RAYMARCH_BEGIN);
        VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_VOL_RAYMARCH_END);
    }
    VK_Debug_MarkGpuPhase(cmd, VK_DEBUG_GPU_PHASE_POSTPROCESS);

    if (vk_screenshot_armed) {
        VK_Screenshot_RecordCopy(cmd, image_index);
    }

    VK_Debug_EndGpuFrame(cmd);

    result = vkEndCommandBuffer(cmd);
    return VK_Check(result, "vkEndCommandBuffer");
}

static bool VK_WaitForFrame(vk_context_t *ctx, uint32_t frame_index,
                            const char *what)
{
    if (!ctx || frame_index >= ctx->frame_count) {
        Com_SetLastError("Vulkan: invalid frame context");
        return false;
    }

    vk_frame_context_t *frame = &ctx->frames[frame_index];
    if (!frame->submitted) {
        return true;
    }

    VkResult result = vkWaitForFences(ctx->device, 1, &frame->in_flight_fence, VK_TRUE,
                                      UINT64_MAX);
    if (result == VK_SUCCESS) {
        VK_Debug_ResolveGpuFrame(frame_index);
        frame->submitted = false;
        return true;
    }

    frame->submitted = false;
    return VK_Check(result, what);
}

bool VK_WaitForSubmittedFrames(vk_context_t *ctx, const char *what)
{
    if (!ctx) {
        return false;
    }
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        if (!VK_WaitForFrame(ctx, i, what)) {
            return false;
        }
    }
    return true;
}

static void VK_UpdateLinearSceneMipLevels(vk_context_t *ctx)
{
    if (!ctx) {
        return;
    }

    ctx->linear_scene_mip_levels = VK_CalcLiquidRefractMipLevels(
        ctx, ctx->scene_format, ctx->scene_extent);
}

// Resize only the native offscreen scene family. Presentation images, command
// buffers, synchronization, and native UI resources remain valid because the
// swapchain extent and attachment formats do not change. The first entry into
// (and final exit from) offscreen rendering still goes through the full
// swapchain path, since that changes the scene render-pass final layout.
static bool VK_RecreateSceneTargets(void)
{
    vk_context_t *ctx = &vk_state.ctx;
    if (!ctx->device || !ctx->swapchain.handle || !ctx->scene_offscreen_supported) {
        return false;
    }

    const VkExtent2D requested_extent =
        VK_ResolutionScaleExtent(VK_ActiveExtent(ctx));
    if (requested_extent.width == ctx->scene_extent.width &&
        requested_extent.height == ctx->scene_extent.height) {
        return true;
    }

    // Direct presentation has a different scene-pass final layout. Let the
    // established full rebuild perform that transition before attempting an
    // extent-only target refresh.
    if (!ctx->frames[0].linear_scene_image) {
        vk_state.swapchain_dirty = true;
        return VK_RecreateSwapchain(R_PhysicalWidth(), R_PhysicalHeight());
    }

    if (!VK_WaitForSubmittedFrames(
            ctx, "vkWaitForFences(resolution-scale target rebuild)")) {
        return false;
    }

    // All retained render passes remain attachment-compatible: resolution is
    // dynamic, while color/depth formats and sample count stay fixed. Rebuild
    // every image and framebuffer that tracks scene_extent (linear scene,
    // resolved scene depth, MSAA color/depth, and bloom emission).
    VK_DestroyBloomEmissionImages(ctx);
    VK_DestroyLinearSceneResources(ctx);
    VK_DestroyReflectResources(ctx, false);
    VK_DestroySceneDepthAndMsaaResources(ctx);
    ctx->scene_extent = requested_extent;
    VK_UpdateLinearSceneMipLevels(ctx);

    // Recreate depth/MSAA and bloom emission images before linear scene
    // framebuffers because those attachments bind directly to the scene FBO.
    if (!VK_CreateSceneDepthAndMsaaResources(ctx) ||
        !VK_CreateLinearSceneResources(ctx) ||
        (ctx->scene_bloom_mrt_active && !VK_CreateBloomEmissionResources(ctx)) ||
        !VK_CreateLinearSceneFramebuffers(ctx)) {
        Com_WPrintf("Vulkan: scaled scene target refresh failed; rebuilding the full swapchain.\n");
        vk_state.swapchain_dirty = true;
        return VK_RecreateSwapchain(R_PhysicalWidth(), R_PhysicalHeight());
    }

    // Authored bloom remains optional, but when supported its extent follows
    // the refreshed native scene target without replacing swapchain state.
    if (!ctx->scene_bloom_mrt_active) {
        VK_CreateBloomEmissionResources(ctx);
    }
    VK_PostProcess_RefreshSceneResources(ctx);
    VK_RT_DestroySwapchainResources(ctx);
    VK_RT_CreateSwapchainResources(ctx);
    return true;
}

// Direct presentation keeps this copy alive for water refraction. Offscreen
// scenes do not need it until CRT is enabled: their normal final composite
// reads the linear scene directly. Allocate the full-resolution copy only for
// that final CRT stage, and retire all submitted frames before changing the
// frame-slot-owned images or their descriptors.
static bool VK_CrtSceneCopyResourcesNeedUpdate(const vk_context_t *ctx)
{
    if (!ctx || !ctx->frames[0].linear_scene_image ||
        !ctx->presentation_scene_copy_supported) {
        return false;
    }

    const bool crt_active = VK_PostProcess_UsesCrtPass();
    const bool scene_copy_available =
        ctx->frames[0].liquid_scene_image &&
        ctx->frames[0].liquid_scene_descriptor_set;
    return crt_active != scene_copy_available;
}

static void VK_UpdateCrtSceneCopyResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->frames[0].linear_scene_image ||
        !ctx->presentation_scene_copy_supported) {
        return;
    }

    const bool crt_active = VK_PostProcess_UsesCrtPass();
    const bool scene_copy_available =
        ctx->frames[0].liquid_scene_image &&
        ctx->frames[0].liquid_scene_descriptor_set;
    if (crt_active == scene_copy_available) {
        return;
    }

    if (crt_active) {
        // Allocation failure leaves the final composite intact and disables
        // just CRT for this frame; never begin a presentation-load pass with
        // an invalid sampled source.
        (void)VK_CreateLiquidSceneResources(ctx);
    } else {
        VK_DestroyLiquidSceneResources(ctx);
    }
}

static bool VK_DisplayHistoryResourcesNeedUpdate(const vk_context_t *ctx)
{
    if (!ctx || !ctx->swapchain.handle || !ctx->presentation_scene_copy_supported) {
        return false;
    }
    const bool want_history = VK_PostProcess_UsesDisplayHistory();
    const bool have_history =
        ctx->display_history_image && ctx->display_history_descriptor_set;
    return want_history != have_history;
}

static void VK_UpdateDisplayHistoryResources(vk_context_t *ctx)
{
    if (!ctx || !ctx->swapchain.handle || !ctx->presentation_scene_copy_supported) {
        return;
    }
    const bool want_history = VK_PostProcess_UsesDisplayHistory();
    const bool have_history =
        ctx->display_history_image && ctx->display_history_descriptor_set;
    if (want_history == have_history) {
        return;
    }
    if (want_history) {
        (void)VK_CreateDisplayHistoryResources(ctx);
    } else {
        VK_DestroyDisplayHistoryResources(ctx);
    }
}

static void VK_ResetAcquiredSemaphore(vk_context_t *ctx, vk_frame_context_t *frame)
{
    if (!ctx || !ctx->device || !frame) {
        vk_state.swapchain_dirty = true;
        return;
    }
    vkDeviceWaitIdle(ctx->device);
    if (frame->image_available) {
        vkDestroySemaphore(ctx->device, frame->image_available, NULL);
        frame->image_available = VK_NULL_HANDLE;
    }
    VkSemaphoreCreateInfo sem_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    if (vkCreateSemaphore(ctx->device, &sem_info, NULL, &frame->image_available) != VK_SUCCESS) {
        frame->image_available = VK_NULL_HANDLE;
        vk_state.swapchain_dirty = true;
    }
}

static bool VK_DrawFrame(void)
{
    vk_context_t *ctx = &vk_state.ctx;

    if (!ctx->swapchain.handle || !ctx->frame_count ||
        ctx->current_frame >= ctx->frame_count) {
        return false;
    }

    const uint32_t frame_index = ctx->current_frame;
    vk_frame_context_t *frame = &ctx->frames[frame_index];
    VkResult result = VK_SUCCESS;
    VK_PostProcess_RefreshCrtState();
    const bool postprocess_resources_need_update =
        VK_PostProcess_NeedsSafeResourceUpdate();
    const bool volumetrics_resources_need_update =
        VK_Volumetrics_NeedsSafeResourceUpdate();
    const bool sky3d_resources_need_update =
        VK_Sky3D_NeedsSafeResourceUpdate();
    const bool crt_scene_copy_needs_update =
        VK_CrtSceneCopyResourcesNeedUpdate(ctx);
    const bool display_history_needs_update =
        VK_DisplayHistoryResourcesNeedUpdate(ctx);
    if (postprocess_resources_need_update || volumetrics_resources_need_update ||
        sky3d_resources_need_update ||
        crt_scene_copy_needs_update || display_history_needs_update) {
        const uint64_t sync_begin_us = VK_HighResMicroseconds();
        const bool submitted_frames_ready = VK_WaitForSubmittedFrames(
            ctx, "vkWaitForFences(postprocess resource rebuild)");
        VK_AccumulateFrameSyncWait(sync_begin_us);
        if (!submitted_frames_ready) {
            return false;
        }
    }
    VK_Volumetrics_SyncResources(ctx);
    VK_Sky3D_SyncResources(ctx);
    if (VK_RT_RequestedMode() == VK_RT_MODE_OFF) {
        VK_RT_PrepareFrame(NULL, NULL, NULL, 0.0f, 0.0f, NULL,
                           false, false, false, NULL, 0.0f);
    }
    VK_UpdateCrtSceneCopyResources(ctx);
    VK_UpdateDisplayHistoryResources(ctx);
    VK_PostProcess_PrepareFrame();

    uint32_t image_index = 0;
    const uint64_t acquire_begin_us = VK_HighResMicroseconds();
    result = vkAcquireNextImageKHR(ctx->device, ctx->swapchain.handle, UINT64_MAX,
                                   frame->image_available, VK_NULL_HANDLE, &image_index);
    VK_AccumulateFrameSyncWait(acquire_begin_us);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        vk_state.swapchain_dirty = true;
        return false;
    }
#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    if (result == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) {
        ctx->swapchain.full_screen_exclusive_active = false;
        vk_state.swapchain_dirty = true;
        return false;
    }
#endif
    if (result == VK_ERROR_SURFACE_LOST_KHR) {
        vk_state.surface_lost = true;
        vk_state.swapchain_dirty = true;
        return false;
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        return VK_Check(result, "vkAcquireNextImageKHR");
    }
    if (image_index >= ctx->swapchain.image_count ||
        !ctx->swapchain.image_frame_slots) {
        Com_SetLastError("Vulkan: acquired image has no frame ownership state");
        VK_ResetAcquiredSemaphore(ctx, frame);
        return false;
    }
    uint32_t image_frame = ctx->swapchain.image_frame_slots[image_index];
    if (image_frame != VK_INVALID_FRAME_SLOT && image_frame != frame_index) {
        const uint64_t sync_begin_us = VK_HighResMicroseconds();
        const bool image_frame_ready = VK_WaitForFrame(
            ctx, image_frame, "vkWaitForFences(acquired swapchain image)");
        VK_AccumulateFrameSyncWait(sync_begin_us);
        if (!image_frame_ready) {
            VK_ResetAcquiredSemaphore(ctx, frame);
            return false;
        }
    }

    vk_screenshot_armed = false;
    if (vk_screenshot_pending) {
        const size_t shot_bpp =
            (ctx->swapchain.format == VK_FORMAT_R16G16B16A16_SFLOAT) ? 8u : 4u;
        size_t needed_bytes = 0;
        if (vk_screenshot_supported &&
            VK_ImageBytes(ctx->swapchain.extent.width, ctx->swapchain.extent.height,
                          shot_bpp, &needed_bytes, "screenshot readback") &&
            VK_Screenshot_EnsureBuffer((VkDeviceSize)needed_bytes)) {
            vk_screenshot_armed = true;
        } else {
            Com_EPrintf("Vulkan screenshot: readback unavailable\n");
            vk_screenshot_pending = false;
        }
    }

    VkCommandBuffer cmd = frame->command_buffer;
    VkSemaphore render_finished = ctx->swapchain.render_finished[image_index];
    vkResetCommandBuffer(cmd, 0);
    const uint64_t rec_start = VK_HighResMicroseconds();
    if (!VK_RecordCommandBuffer(cmd, image_index)) {
        VK_ResetAcquiredSemaphore(ctx, frame);
        return false;
    }
    const uint64_t rec_end = VK_HighResMicroseconds();
    VK_Debug_AddCpuPhaseMs(0.0f, 0.0f, 0.0f,
                           (float)(rec_end >= rec_start ? rec_end - rec_start : 0) / 1000.0f);

    VkPipelineStageFlags wait_stages[] = {
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_TRANSFER_BIT
    };
    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &frame->image_available,
        .pWaitDstStageMask = wait_stages,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &render_finished,
    };

    result = vkResetFences(ctx->device, 1, &frame->in_flight_fence);
    if (result != VK_SUCCESS) {
        frame->submitted = false;
        VK_ResetAcquiredSemaphore(ctx, frame);
        return VK_Check(result, "vkResetFences");
    }

    result = vkQueueSubmit(ctx->graphics_queue, 1, &submit_info,
                           frame->in_flight_fence);
    if (result != VK_SUCCESS) {
        frame->submitted = false;
        VK_ResetAcquiredSemaphore(ctx, frame);
        return VK_Check(result, "vkQueueSubmit");
    }
    frame->submitted = true;
    ctx->swapchain.image_frame_slots[image_index] = frame_index;
    VK_Debug_MarkGpuFrameSubmitted(frame_index);
    ctx->current_frame = (frame_index + 1) % ctx->frame_count;

    const void *present_pnext = NULL;
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) && defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
    VkSwapchainPresentModeInfoEXT present_mode_switch = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT,
        .swapchainCount = 1,
        .pPresentModes = &ctx->swapchain.pending_present_mode,
    };
    const bool switching_present_mode =
        ctx->swapchain_maintenance1_supported && ctx->swapchain.present_mode_change_pending;
    if (switching_present_mode) {
        present_mode_switch.pNext = present_pnext;
        present_pnext = &present_mode_switch;
    }
#endif
#if defined(VK_KHR_PRESENT_ID_EXTENSION_NAME) && defined(VK_KHR_PRESENT_WAIT_EXTENSION_NAME)
    uint64_t submitted_present_id = 0;
    VkPresentIdKHR present_id_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR,
        .swapchainCount = 1,
        .pPresentIds = &submitted_present_id,
    };
    const bool use_present_wait =
        ctx->present_id_supported && ctx->present_wait_supported && ctx->wait_for_present &&
        vk_r_present_wait && vk_r_present_wait->integer != 0;
    if (use_present_wait) {
        submitted_present_id = ++ctx->swapchain.next_present_id;
        present_id_info.pNext = present_pnext;
        present_pnext = &present_id_info;
    }
#endif

    VkPresentInfoKHR present_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .pNext = present_pnext,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &render_finished,
        .swapchainCount = 1,
        .pSwapchains = &ctx->swapchain.handle,
        .pImageIndices = &image_index,
    };

    const uint64_t present_begin_us = VK_HighResMicroseconds();
    result = vkQueuePresentKHR(ctx->graphics_queue, &present_info);
    VK_AccumulateFrameSyncWait(present_begin_us);

    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) && defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
        if (switching_present_mode) {
            ctx->swapchain.present_mode = ctx->swapchain.pending_present_mode;
            ctx->swapchain.present_mode_change_pending = false;
        }
#endif
        if (ctx->swapchain.image_presented) {
            ctx->swapchain.image_presented[image_index] = true;
        }
#if defined(VK_KHR_PRESENT_ID_EXTENSION_NAME) && defined(VK_KHR_PRESENT_WAIT_EXTENSION_NAME)
        if (use_present_wait && submitted_present_id > 1 && !vk_screenshot_armed) {
            const uint64_t wait_begin_us = VK_HighResMicroseconds();
            (void)ctx->wait_for_present(ctx->device, ctx->swapchain.handle,
                                        submitted_present_id - 1, 250000000ULL);
            VK_AccumulateFrameSyncWait(wait_begin_us);
        }
#endif
    }

    if (vk_screenshot_armed) {
        // The submitted command buffer already executed the readback copy;
        // finish the file write even if the present was suboptimal.
        const uint64_t screenshot_begin_us = VK_HighResMicroseconds();
        VK_Screenshot_Complete();
        VK_AccumulateFrameSyncWait(screenshot_begin_us);
    }

    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        vk_state.swapchain_dirty = true;
        return false;
    }
#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    if (result == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) {
        ctx->swapchain.full_screen_exclusive_active = false;
        vk_state.swapchain_dirty = true;
        return false;
    }
#endif
    if (result == VK_ERROR_SURFACE_LOST_KHR) {
        vk_state.surface_lost = true;
        vk_state.swapchain_dirty = true;
        return false;
    }

    return VK_Check(result, "vkQueuePresentKHR");
}

static void VK_DestroyContext(void)
{
    vk_context_t *ctx = &vk_state.ctx;

    if (ctx->device && !vk_state.device_lost) {
        vkDeviceWaitIdle(ctx->device);
    }

    VK_Debug_Shutdown(ctx);
    VK_RT_Shutdown(ctx);
    VK_EnhancedFX_Shutdown(ctx);
    VK_Entity_Shutdown(ctx);
    VK_PostProcess_Shutdown(ctx);
    VK_Sky3D_Shutdown(ctx);
    VK_Volumetrics_Shutdown(ctx);
    VK_World_Shutdown(ctx);
    VK_UI_Shutdown(ctx);
    VK_PBR_Shutdown(ctx);
    VK_Screenshot_DestroyBuffer();
    vk_screenshot_armed = false;
    vk_screenshot_pending = false;
    VK_DestroySwapchain(ctx);

    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_frame_context_t *frame = &ctx->frames[f];
        for (uint32_t w = 0; w < VK_MAX_RECORD_WORKERS; ++w) {
            if (frame->worker_cmd_pools[w]) {
                vkDestroyCommandPool(ctx->device, frame->worker_cmd_pools[w], NULL);
                frame->worker_cmd_pools[w] = VK_NULL_HANDLE;
                memset(frame->worker_secondary_cmds[w], 0,
                       sizeof(frame->worker_secondary_cmds[w]));
                frame->worker_cmd_used[w] = 0;
            }
        }
        frame->worker_pool_count = 0;
    }

    if (ctx->command_pool) {
        vkDestroyCommandPool(ctx->device, ctx->command_pool, NULL);
        ctx->command_pool = VK_NULL_HANDLE;
    }

    VK_SaveAndDestroyPipelineCache(ctx);
    VK_Alloc_Shutdown(ctx);

    if (ctx->device) {
        vkDestroyDevice(ctx->device, NULL);
        ctx->device = VK_NULL_HANDLE;
    }

    VK_DestroySurfaceHandle(ctx);

#if defined(_WIN32)
    if (ctx->vendor_id == 0x8086u) {
        // Pin Intel's Windows Vulkan ICD/IGC DLLs for the remainder of the
        // process so vkDestroyInstance() / igvk's FreeLibraryAndExitThread
        // background worker cannot trigger igc1464.dll's DllMain unload AV.
        HMODULE pinned = NULL;
#if defined(_WIN64)
        static const wchar_t *const intel_dlls[] = { L"igvk64.dll", L"igc64.dll" };
#else
        static const wchar_t *const intel_dlls[] = { L"igvk32.dll", L"igc32.dll" };
#endif
        for (size_t i = 0; i < q_countof(intel_dlls); ++i) {
            (void)GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN,
                                     intel_dlls[i], &pinned);
        }
    }
#endif

    if (ctx->instance) {
        vkDestroyInstance(ctx->instance, NULL);
        ctx->instance = VK_NULL_HANDLE;
    }

    ctx->physical_device = VK_NULL_HANDLE;
    ctx->graphics_queue = VK_NULL_HANDLE;
    ctx->graphics_queue_family = 0;

    QVK_Shutdown();
}

static void VK_GfxInfo_f(void)
{
    vk_context_t *ctx = &vk_state.ctx;
    Com_Printf("\nGFXINFO\n");
    Com_Printf("Renderer: vulkan (native Vulkan backend)\n");
    Com_Printf("VK_DEVICE: %s (vendor=0x%04x api=%u.%u.%u)\n",
               ctx->device_name,
               ctx->vendor_id,
               VK_VERSION_MAJOR(ctx->api_version),
               VK_VERSION_MINOR(ctx->api_version),
               VK_VERSION_PATCH(ctx->api_version));
    Com_Printf("Swapchain: %ux%u format=%d color_space=%d present_mode=%d msaa=%dx scene=%ux%u filter=%s (maint1=%d compat_modes=%u present_wait=%d/%d fse=%d/%d)\n",
               ctx->swapchain.extent.width, ctx->swapchain.extent.height,
               (int)ctx->swapchain.format,
               (int)ctx->swapchain.color_space,
               (int)ctx->swapchain.present_mode,
               (int)VK_SampleCountValue(ctx->scene_samples),
               ctx->scene_extent.width, ctx->scene_extent.height,
               (vk_resolutionscale_filter && vk_resolutionscale_filter->integer)
                   ? "nearest" : "linear",
               ctx->swapchain_maintenance1_supported ? 1 : 0,
               ctx->swapchain.compatible_present_mode_count,
               ctx->present_wait_supported ? 1 : 0,
               (ctx->present_wait_supported && vk_r_present_wait && vk_r_present_wait->integer) ? 1 : 0,
               ctx->full_screen_exclusive_supported ? 1 : 0,
               ctx->swapchain.full_screen_exclusive_active ? 1 : 0);
    Com_Printf("ColorPipeline: %s | OutputHDR: requested=%d effective=%s "
               "(backend=%s colorspace_ext=%d hdr_meta_ext=%d paper_white=%.0f max_nits=%.0f dither=%d)\n",
               R_ColorPipeline_Name(VK_IsLinearPipeline() ? R_COLOR_PIPELINE_LINEAR
                                                          : R_COLOR_PIPELINE_LEGACY),
               vk_r_hdrDisplay ? vk_r_hdrDisplay->integer : 0,
               ctx->hdr_output_mode == R_HDR_OUT_SCRGB ? "scrgb"
                   : (ctx->hdr_output_mode == R_HDR_OUT_HDR10_PQ ? "hdr10_pq" : "sdr"),
               vk_r_outputBackend ? vk_r_outputBackend->string : "auto",
               ctx->swapchain_colorspace_supported ? 1 : 0,
               ctx->hdr_metadata_supported ? 1 : 0,
               VID_GetEffectivePaperWhiteNits(
                   vk_r_hdrOutputPaperWhite ? vk_r_hdrOutputPaperWhite->value : R_HDR_PAPER_WHITE_DEFAULT),
               vk_r_hdrOutputMaxNits
                   ? R_HdrOutput_ClampMaxNits(vk_r_hdrOutputMaxNits->value)
                   : R_HDR_MAX_NITS_DEFAULT,
               (!vk_r_outputDither || vk_r_outputDither->integer) ? 1 : 0);
    Com_Printf("Allocator: total_vk_allocs=%u live_blocks=%u live_mb=%.1f slabs=%llu/%llu MiB\n",
               VK_Alloc_GetTotalVkAllocations(ctx),
               VK_Alloc_GetLiveVkBlocks(ctx),
               (double)VK_Alloc_GetLiveAllocatedBytes(ctx) / (1024.0 * 1024.0),
               (unsigned long long)(VK_Alloc_GetDeviceSlabBytes(ctx) / (1024ULL * 1024ULL)),
               (unsigned long long)(VK_Alloc_GetHostSlabBytes(ctx) / (1024ULL * 1024ULL)));
    {
        char tier_buf[512];
        R_FormatHwCapsSummary(&ctx->hw_caps, tier_buf, sizeof(tier_buf));
        if (tier_buf[0]) {
            Com_Printf("%s\n", tier_buf);
        }
        Com_Printf("RenderGraph: passes=%u transients=%u aliased=%u pool_live=%u/%u reuse_hits=%llu idle_evicts=%llu dyn_render=%d mt_record=%d workers=%u\n",
                   ctx->frame_rg.pass_count,
                   ctx->frame_rg.transient_resources,
                   ctx->frame_rg.aliased_resources,
                   ctx->rg_pool.live_count,
                   ctx->rg_pool.max_slots,
                   (unsigned long long)ctx->rg_pool.reuse_hits,
                   (unsigned long long)ctx->rg_pool.idle_evictions,
                   (ctx->dynamic_rendering_supported && (!vk_dynamic_rendering || vk_dynamic_rendering->integer)) ? 1 : 0,
                   (vk_mt_record && vk_mt_record->integer && Jobs_IsThreaded()) ? 1 : 0,
                   ctx->frames[0].worker_pool_count);
        const r_map_lighting_info_t *ml = R_MapLights_GetLastInfo();
        Com_Printf("Lighting(REND-11): mode=%s sun=%s gi=%d ssao=%d injected_lights=%u shadow_pages=%u shadow_max_res=%d\n",
                   ml ? R_LightingMode_Name(ml->mode) : "classic",
                   (ml && ml->sun_active) ? "on" : "off",
                   ml ? ml->gi_mode : 0,
                   ml ? ml->ssao_mode : 0,
                   ml ? ml->injected_light_count : 0u,
                   vk_shadow_backend_ops.max_pages,
                   vk_shadow_backend_ops.max_resolution);
        {
            vk_rt_stats_t rt_st;
            VK_RT_GetStats(&rt_st);
            Com_Printf("RayTracing: mode=%s backend=%s (hw=%s compute=%s) world_tris=%u dyn_tris=%u lights=%u bounces=%d denoise=%d vram=%.2fMiB\n",
                       VK_RT_ModeName(rt_st.active_mode),
                       VK_RT_BackendName(rt_st.active_backend),
                       rt_st.hw_supported ? "yes" : "no",
                       rt_st.compute_supported ? "yes" : "no",
                       rt_st.world_tris, rt_st.dyn_tris, rt_st.light_count,
                       rt_st.bounces, rt_st.denoise_iterations,
                       (double)rt_st.vram_bytes / (1024.0 * 1024.0));
        }
        const r_volumetric_telemetry_t *vt = R_Volumetrics_GetTelemetry();
        if (vt) {
            const r_vol_grid_spec_t vspec = R_Volumetrics_GetGridSpec((r_vol_quality_t)vt->quality);
            Com_Printf("Volumetrics(REND-12): mode=%s(%d) quality=%s froxels=%ux%ux%u "
                       "raymarch_steps=%u temporal=%d lru=%u/%u vram=%.2fMiB\n",
                       R_Volumetrics_ModeName((r_vol_mode_t)vt->effective_mode),
                       vt->effective_mode, vspec.label,
                       vt->grid_w, vt->grid_h, vt->grid_d,
                       vt->raymarch_steps, vt->temporal_active ? 1 : 0,
                       vt->lru_slots_used, (unsigned)R_VOL_LRU_POOL_CAPACITY,
                       (double)vt->vram_bytes / (1024.0 * 1024.0));
        }
        R_Material_PrintInfo();
        {
            r_ssr_stats_t ssr_st;
            r_taa_stats_t taa_st;
            r_portal_stats_t portal_st;
            r_asset_residency_snapshot_t res_st;
            R_SSR_GetRuntimeStats(&ssr_st);
            R_TAA_GetRuntimeStats(&taa_st);
            R_Portals_GetRuntimeStats(&portal_st);
            R_AssetResidency_GetSnapshot(&res_st);
            Com_Printf("ModernFX(REND-14..20/PERF-13): ssr=%d contact=%d taa=%d cas=%d portals=%d(%u) subdiv=%d mipStream=%d vram=%.1fMiB\n",
                       ssr_st.ssr_mode, ssr_st.contact_shadows ? 1 : 0,
                       taa_st.active ? 1 : 0, taa_st.cas_active ? 1 : 0,
                       portal_st.active ? 1 : 0, portal_st.subviews_rendered,
                       Cvar_VariableInteger("r_model_subdivision"),
                       R_MipStream_IsEnabled() ? 1 : 0,
                       (double)res_st.total_vram_bytes / (1024.0 * 1024.0));
        }
    }
}

static void VK_ShadowDump_f(void)
{
    shadow_frontend_policy_t policy;
    ShadowFrontend_PolicyFromCvars(&vk_shadow_frontend_cvars, &policy);
    int focus = Cmd_Argc() > 1 ? Q_atoi(Cmd_Argv(1)) : -1;
    ShadowFrontend_Dump(vk_shadow_frontend, &policy, &vk_shadow_backend_ops,
                        focus);
}

static void VK_ShadowReport_f(void)
{
    shadow_frontend_policy_t policy;
    ShadowFrontend_PolicyFromCvars(&vk_shadow_frontend_cvars, &policy);
    ShadowFrontend_Report(vk_shadow_frontend, &policy, &vk_shadow_backend_ops);
}

static bool VK_R_Init(bool total)
{
    vk_state.device_lost = false;
    vk_state.surface_lost = false;
    vk_state.device_lost_recovery_queued = false;

    if (!vk_r_vsync) {
        VK_RegisterVSyncCvars();
    }
    if (!vk_r_multisamples) {
        VK_RegisterMultisampleCvars();
    }
    if (!vk_draw_world) {
        vk_draw_world = Cvar_Get("vk_draw_world", "1", 0);
    }
    if (!vk_draw_entities) {
        vk_draw_entities = Cvar_Get("vk_draw_entities", "1", 0);
    }
    if (!vk_draw_ui) {
        vk_draw_ui = Cvar_Get("vk_draw_ui", "1", 0);
    }
    if (!vk_showtearing) {
        vk_showtearing = Cvar_Get("vk_showtearing", "0", CVAR_CHEAT);
    }
    if (!vk_damageblend_frac) {
        vk_damageblend_frac = Cvar_Get("gl_damageblend_frac", "0.2", 0);
    }
    if (!vk_r_polyblend) {
        vk_r_polyblend = Cvar_Get("r_polyblend", "1", CVAR_ARCHIVE);
    }
    if (!vk_fontshadow) {
        vk_fontshadow = Cvar_Get("gl_fontshadow", "0", 0);
    }
    if (!vk_znear) {
        vk_znear = Cvar_Get("gl_znear", "2", CVAR_ARCHIVE);
    }
    if (!vk_clear) {
        vk_clear = Cvar_Get("gl_clear", "0", 0);
    }
    if (!vk_clearcolor) {
        vk_clearcolor = Cvar_Get("gl_clearcolor", "black", 0);
        vk_clearcolor->changed = VK_ClearColorChanged;
        vk_clearcolor->generator = Com_Color_g;
        VK_ClearColorChanged(vk_clearcolor);
    }
    if (!vk_fastsky) {
        vk_fastsky = Cvar_Get("r_fastsky", "0", 0);
    }
    if (!vk_r_bloom_mrt) {
        vk_r_bloom_mrt = Cvar_Get("r_vk_bloom_mrt", "1",
                                  CVAR_ARCHIVE | CVAR_REFRESH);
    }
    if (!vk_r_direct_scene_sample) {
        vk_r_direct_scene_sample = Cvar_Get("r_vk_direct_scene_sample", "1",
                                            CVAR_ARCHIVE | CVAR_REFRESH);
    }
    if (!vk_r_cull_opaque) {
        vk_r_cull_opaque = Cvar_Get("r_vk_cull_opaque", "1",
                                    CVAR_ARCHIVE | CVAR_REFRESH);
    }
    if (!vk_screenshot_dir) {
        vk_screenshot_dir = Cvar_Get("r_screenshot_dir", "", CVAR_NOARCHIVE);
    }
    if (!vk_screenshot_format) {
        vk_screenshot_format = Cvar_Get("r_screenshot_format", "png", 0);
    }
    if (!vk_screenshot_quality) {
        vk_screenshot_quality = Cvar_Get("r_screenshot_quality", "90", 0);
    }
    if (!vk_screenshot_compression) {
        vk_screenshot_compression = Cvar_Get("r_screenshot_compression", "6", 0);
    }
    if (!vk_screenshot_template) {
        vk_screenshot_template = Cvar_Get("r_screenshot_template", "quakeXXX", 0);
    }
    if (!vk_screenshot_timestamp) {
        vk_screenshot_timestamp = Cvar_Get("r_screenshot_timestamp", "1", CVAR_ARCHIVE);
    }

    /* REND-09: Scene-referred linear HDR & display color management */
    if (!vk_r_colorPipeline) {
        vk_r_colorPipeline = Cvar_Get("r_colorPipeline", "legacy", CVAR_ARCHIVE | CVAR_FILES);
        vk_r_colorPipeline->changed = VK_HdrDisplayChanged;
    }
    if (!vk_r_outputBackend) {
        vk_r_outputBackend = Cvar_Get("r_outputBackend", "auto", CVAR_ARCHIVE);
        vk_r_outputBackend->changed = VK_HdrDisplayChanged;
    }
    if (!vk_r_hdrDisplay) {
        vk_r_hdrDisplay = Cvar_Get("r_hdrDisplay", "0", CVAR_ARCHIVE);
        vk_r_hdrDisplay->changed = VK_HdrDisplayChanged;
    }
    if (!vk_r_hdrOutputPaperWhite)
        vk_r_hdrOutputPaperWhite = Cvar_Get("r_hdrOutputPaperWhite", "200", CVAR_ARCHIVE);
    if (!vk_r_exclusive_fullscreen) {
        vk_r_exclusive_fullscreen = Cvar_Get("r_vk_exclusive_fullscreen", "0", CVAR_ARCHIVE);
        vk_r_exclusive_fullscreen->changed = VK_HdrDisplayChanged;
    }
    if (!vk_r_hdrOutputMaxNits)
        vk_r_hdrOutputMaxNits = Cvar_Get("r_hdrOutputMaxNits", "1000", CVAR_ARCHIVE);
    if (!vk_r_hdrOutputCalibration)
        vk_r_hdrOutputCalibration = Cvar_Get("r_hdrOutputCalibration", "0", CVAR_NOARCHIVE);
    if (!vk_r_outputDither)
        vk_r_outputDither = Cvar_Get("r_outputDither", "1", CVAR_ARCHIVE);
    if (!vk_r_gamma_ui)
        vk_r_gamma_ui = Cvar_Get("r_gamma_ui", "0", CVAR_ARCHIVE);

    /* REND-08: Modern Presentation & Visibility Suite */
    if (!vk_r_depthFade)
        vk_r_depthFade = Cvar_Get("r_depthFade", "0", CVAR_ARCHIVE);
    if (!vk_r_depthFadeScale)
        vk_r_depthFadeScale = Cvar_Get("r_depthFadeScale", "18", CVAR_ARCHIVE);
    if (!vk_r_ext_alpha_to_coverage)
        vk_r_ext_alpha_to_coverage = Cvar_Get("r_ext_alpha_to_coverage", "0", CVAR_ARCHIVE);
    if (!vk_r_liquid)
        vk_r_liquid = Cvar_Get("r_liquid", "0", CVAR_NOARCHIVE);
    if (!vk_r_liquidRipples)
        vk_r_liquidRipples = Cvar_Get("r_liquidRipples", "1", CVAR_NOARCHIVE);
    if (!vk_r_underwater)
        vk_r_underwater = Cvar_Get("r_underwater", "0", CVAR_NOARCHIVE);
    R_MotionBlur_RegisterCvars();
    if (!vk_r_motionBlur)
        vk_r_motionBlur = Cvar_Get("r_motionBlur", "0", CVAR_ARCHIVE);
    if (!vk_r_motionBlurStrength)
        vk_r_motionBlurStrength = Cvar_Get("r_motionBlurStrength", "0.65", CVAR_ARCHIVE);
    if (!vk_r_celShadingSteps)
        vk_r_celShadingSteps = Cvar_Get("r_celShadingSteps", "0", CVAR_ARCHIVE);
    if (!vk_r_celShadingWeaponScale)
        vk_r_celShadingWeaponScale = Cvar_Get("r_celShadingWeaponScale", "0.5", CVAR_ARCHIVE);
    if (!vk_r_celShadingWorld)
        vk_r_celShadingWorld = Cvar_Get("r_celShadingWorld", "0", CVAR_ARCHIVE);
    if (!vk_r_surfaceLightProxies)
        vk_r_surfaceLightProxies = Cvar_Get("r_surfaceLightProxies", "0", CVAR_ARCHIVE);
    R_PresentationFX_Init();
    if (!vk_resolutionscale) {
        vk_resolutionscale = Cvar_Get("r_resolutionscale", "0", CVAR_ARCHIVE);
        vk_resolutionscale_aggressive = Cvar_Get(
            "r_resolutionscale_aggressive", "0", CVAR_ARCHIVE);
        vk_resolutionscale_filter = Cvar_Get(
            "r_resolutionscale_filter", "0", CVAR_ARCHIVE);
        vk_resolutionscale_fixedscale_h = Cvar_Get(
            "r_resolutionscale_fixedscale_h", "1.0", CVAR_ARCHIVE);
        vk_resolutionscale_fixedscale_w = Cvar_Get(
            "r_resolutionscale_fixedscale_w", "1.0", CVAR_ARCHIVE);
        vk_resolutionscale_gooddrawtime = Cvar_Get(
            "r_resolutionscale_gooddrawtime", "0.9", CVAR_ARCHIVE);
        vk_resolutionscale_increasespeed = Cvar_Get(
            "r_resolutionscale_increasespeed", "0.1", CVAR_ARCHIVE);
        vk_resolutionscale_lowerspeed = Cvar_Get(
            "r_resolutionscale_lowerspeed", "0.1", CVAR_ARCHIVE);
        vk_resolutionscale_numframesbeforelowering = Cvar_Get(
            "r_resolutionscale_numframesbeforelowering", "20", CVAR_ARCHIVE);
        vk_resolutionscale_numframesbeforeraising = Cvar_Get(
            "r_resolutionscale_numframesbeforeraising", "200", CVAR_ARCHIVE);
        vk_resolutionscale_targetdrawtime = Cvar_Get(
            "r_resolutionscale_targetdrawtime", "1.125", CVAR_ARCHIVE);
        vk_gl_resolution_scale = Cvar_Get(
            "gl_resolution_scale", "1.0", CVAR_ARCHIVE);
    }
    R_CvarSync_Register(vk_gl_resolution_scale, vk_resolutionscale_fixedscale_w,
                        VK_ResolutionScaleAliasChanged);
    R_CvarSync_Register(vk_gl_resolution_scale, vk_resolutionscale_fixedscale_h,
                        NULL);
    if (fabsf(vk_gl_resolution_scale->value - 1.0f) > 0.001f &&
        vk_resolutionscale->integer == 0 &&
        fabsf(vk_resolutionscale_fixedscale_w->value - 1.0f) <= 0.001f &&
        fabsf(vk_resolutionscale_fixedscale_h->value - 1.0f) <= 0.001f) {
        Cvar_SetByVar(vk_gl_resolution_scale,
                      va("%.4g", R_ResolutionScale_Clamp(vk_gl_resolution_scale->value)),
                      FROM_CODE);
    } else if (vk_resolutionscale->integer == 1 &&
               fabsf(vk_resolutionscale_fixedscale_w->value -
                     vk_resolutionscale_fixedscale_h->value) <= 0.001f &&
               fabsf(vk_resolutionscale_fixedscale_w->value -
                     vk_gl_resolution_scale->value) > 0.001f) {
        Cvar_SetByVar(vk_resolutionscale_fixedscale_w,
                      va("%.4g", R_ResolutionScale_Clamp(vk_resolutionscale_fixedscale_w->value)),
                      FROM_CODE);
    }
    if (!vk_shadow_frontend_cvars_registered) {
        ShadowFrontend_RegisterCvars(&vk_shadow_frontend_cvars, "vk");
        vk_shadow_frontend_cvars_registered = true;
    }
    VK_RT_RegisterCvars();

    if (!total) {
        if (!vk_state.initialized) {
            return false;
        }
        if (vk_state.media_shutdown) {
            vk_context_t *ctx = &vk_state.ctx;
            VK_InitPalette();
            if (!VK_PBR_Init(ctx) ||
                !VK_Shadow_Init(ctx) ||
                !VK_Volumetrics_Init(ctx) ||
                !VK_Sky3D_Init(ctx) ||
                !VK_UI_Init(ctx) ||
                !VK_PostProcess_Init(ctx) ||
                !VK_World_Init(ctx) ||
                !VK_Entity_Init(ctx) ||
                !VK_EnhancedFX_Init(ctx) ||
                !VK_RT_Init(ctx) ||
                !VK_Debug_Init(ctx)) {
                Com_EPrintf("VK_R_Init(false): failed to reinitialize Vulkan media subsystems\n");
                VK_Debug_Shutdown(ctx);
                VK_RT_Shutdown(ctx);
                VK_EnhancedFX_Shutdown(ctx);
                VK_Entity_Shutdown(ctx);
                VK_World_Shutdown(ctx);
                VK_PostProcess_Shutdown(ctx);
                VK_UI_Shutdown(ctx);
                VK_Sky3D_Shutdown(ctx);
                VK_Volumetrics_Shutdown(ctx);
                VK_Shadow_Shutdown(ctx);
                VK_PBR_Shutdown(ctx);
                return false;
            }
            vk_state.media_shutdown = false;
            vk_state.swapchain_dirty = true;
            if (!VK_RecreateSwapchain(R_PhysicalWidth(), R_PhysicalHeight())) {
                vk_state.swapchain_dirty = true;
            }
        } else {
            vk_state.swapchain_dirty = true;
        }
        return true;
    }

    if (total && !vk_state.initialized) {
        VK_InitPalette();
        if (!vk_shadow_frontend) {
            vk_shadow_frontend = calloc(1, sizeof(*vk_shadow_frontend));
        }
        ShadowFrontend_Init(vk_shadow_frontend);
    }

    Com_Printf("------- VK_Init -------\n");
    Com_Printf("Using video driver: %s\n", vid->name);
    const uint64_t t_vk0 = Sys_Microseconds();
    uint64_t t_step = t_vk0;
#define VK_INIT_LOG_STEP(lbl) do { \
    const uint64_t t_now = Sys_Microseconds(); \
    Com_DDPrintf("VK_Init: %-18s %.1f ms (total %.1f ms)\n", (lbl), \
                 (double)(t_now - t_step) / 1000.0, (double)(t_now - t_vk0) / 1000.0); \
    t_step = t_now; \
} while (0)

    if (!QVK_Init()) {
        Com_EPrintf("Vulkan loader initialization failed: %s\n", Com_GetLastError());
        return false;
    }
    VK_INIT_LOG_STEP("QVK_Init");

    if (!vid->init()) {
        QVK_Shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("vid->init");

    vid_native_window_t native;
    if (!VK_QueryNativeWindow(&native)) {
        vid->shutdown();
        QVK_Shutdown();
        return false;
    }

    vk_state.native_window = native;

    if (!VK_CreateInstance()) {
        vid->shutdown();
        QVK_Shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("CreateInstance");

    if (!VK_CreateSurface()) {
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("CreateSurface");

    if (!VK_SelectPhysicalDevice()) {
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("SelectPhysDev");

    if (!VK_CreateDevice()) {
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("CreateDevice");

    if (!VK_CreateCommandPool(&vk_state.ctx)) {
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }

    if (!VK_PBR_Init(&vk_state.ctx)) {
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("PBR_Init");

    if (!VK_Shadow_Init(&vk_state.ctx)) {
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("Shadow_Init");

    if (!VK_Volumetrics_Init(&vk_state.ctx)) {
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("Volumetrics_Init");

    if (!VK_Sky3D_Init(&vk_state.ctx)) {
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("Sky3D_Init");

    if (!VK_UI_Init(&vk_state.ctx)) {
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("UI_Init");

    if (!VK_PostProcess_Init(&vk_state.ctx)) {
        VK_UI_Shutdown(&vk_state.ctx);
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("PostProcess_Init");

    if (!VK_World_Init(&vk_state.ctx)) {
        VK_PostProcess_Shutdown(&vk_state.ctx);
        VK_UI_Shutdown(&vk_state.ctx);
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("World_Init");

    if (!VK_Entity_Init(&vk_state.ctx)) {
        VK_World_Shutdown(&vk_state.ctx);
        VK_PostProcess_Shutdown(&vk_state.ctx);
        VK_UI_Shutdown(&vk_state.ctx);
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("Entity_Init");

    if (!VK_EnhancedFX_Init(&vk_state.ctx)) {
        VK_Entity_Shutdown(&vk_state.ctx);
        VK_World_Shutdown(&vk_state.ctx);
        VK_PostProcess_Shutdown(&vk_state.ctx);
        VK_UI_Shutdown(&vk_state.ctx);
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("EnhancedFX_Init");

    if (!VK_RT_Init(&vk_state.ctx)) {
        VK_EnhancedFX_Shutdown(&vk_state.ctx);
        VK_Entity_Shutdown(&vk_state.ctx);
        VK_World_Shutdown(&vk_state.ctx);
        VK_PostProcess_Shutdown(&vk_state.ctx);
        VK_UI_Shutdown(&vk_state.ctx);
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("RT_Init");

    if (!VK_Debug_Init(&vk_state.ctx)) {
        VK_RT_Shutdown(&vk_state.ctx);
        VK_EnhancedFX_Shutdown(&vk_state.ctx);
        VK_Entity_Shutdown(&vk_state.ctx);
        VK_World_Shutdown(&vk_state.ctx);
        VK_PostProcess_Shutdown(&vk_state.ctx);
        VK_UI_Shutdown(&vk_state.ctx);
        VK_Volumetrics_Shutdown(&vk_state.ctx);
        VK_Shadow_Shutdown(&vk_state.ctx);
        VK_PBR_Shutdown(&vk_state.ctx);
        VK_DestroyContext();
        vid->shutdown();
        return false;
    }
    VK_INIT_LOG_STEP("Debug_Init");

    R_RegisterSharedCvarSync(true);

    if (!vk_commands_registered) {
        vk_render_tier = Cvar_Get("r_renderTier", "auto", CVAR_ARCHIVE);
        vk_render_tier->changed = VK_RenderTierChanged;
        vk_mt_record = Cvar_Get("r_vk_mt_record", "1", CVAR_ARCHIVE);
        vk_dynamic_rendering = Cvar_Get("r_vk_dynamic_rendering", "1", CVAR_ARCHIVE);
        vk_r_present_wait = Cvar_Get("r_vk_present_wait", "0", CVAR_ARCHIVE);
        vk_r_low_latency = Cvar_Get("r_vk_low_latency", "0", CVAR_ARCHIVE);
        Cmd_AddCommand("gfxinfo", VK_GfxInfo_f);
        Cmd_AddCommand("r_shadow_dump", VK_ShadowDump_f);
        Cmd_AddCommand("vk_shadow_dump", VK_ShadowDump_f);
        Cmd_AddCommand("r_shadow_report", VK_ShadowReport_f);
        Cmd_AddCommand("vk_shadow_report", VK_ShadowReport_f);
        Cmd_AddCommand("r_volumetric_report", VK_Volumetrics_Report_f);
        Cmd_AddCommand("vk_volumetric_report", VK_Volumetrics_Report_f);
        Cmd_AddCommand("r_rt_report", VK_RT_Report_f);
        Cmd_AddCommand("vk_rt_report", VK_RT_Report_f);
        Cmd_AddCommand("screenshot", VK_ScreenShot_f);
        Cmd_AddCommand("screenshotpng", VK_ScreenShotPNG_f);
        Cmd_AddCommand("screenshotjpg", VK_ScreenShotJPG_f);
        Cmd_AddCommand("screenshottga", VK_ScreenShotTGA_f);
        Cmd_AddCommand("screenshotpfm", VK_ScreenShotPFM_f);
        vk_commands_registered = true;
    }

    vk_state.initialized = true;
    vk_state.swapchain_dirty = true;
    VK_UpdateHwCaps();
#undef VK_INIT_LOG_STEP

    /* Defer initial swapchain & pipeline compilation until vid->set_mode()
     * triggers VK_R_ModeChanged() (or first VK_R_BeginFrame()), avoiding a
     * throwaway full swapchain + pipeline compile at the temporary init size. */
    Com_Printf("----------------------\n");

    return true;
}

static void VK_DiscardPendingThreadedFrame(void);

static void VK_R_Shutdown(bool total)
{
    VK_DiscardPendingThreadedFrame();
    if (!vk_state.initialized) {
        if (total) {
            VK_UnregisterVSyncCvars();
            VK_UnregisterMultisampleCvars();
            if (vk_clearcolor && vk_clearcolor->changed == VK_ClearColorChanged)
                vk_clearcolor->changed = NULL;
        }
        return;
    }

    if (!total) {
        vk_context_t *ctx = &vk_state.ctx;
        if (!vk_state.media_shutdown) {
            if (ctx->device) {
                vkDeviceWaitIdle(ctx->device);
            }
            VK_Shadow_Shutdown(ctx);
            VK_Debug_Shutdown(ctx);
            VK_RT_Shutdown(ctx);
            VK_EnhancedFX_Shutdown(ctx);
            VK_Entity_Shutdown(ctx);
            VK_PostProcess_Shutdown(ctx);
            VK_Sky3D_Shutdown(ctx);
            VK_Volumetrics_Shutdown(ctx);
            VK_World_Shutdown(ctx);
            VK_UI_Shutdown(ctx);
            VK_PBR_Shutdown(ctx);
            VK_Screenshot_DestroyBuffer();
            vk_screenshot_armed = false;
            vk_screenshot_pending = false;
            VK_DestroySwapchain(ctx);
            if (vk_shadow_frontend) {
                ShadowFrontend_Reset(vk_shadow_frontend);
            }
            vk_state.media_shutdown = true;
        }
        vk_state.swapchain_dirty = true;
        return;
    }

    // Shadow descriptors can still be referenced by the final submitted
    // command buffer. Drain the device before tearing that subsystem down;
    // VK_DestroyContext's wait occurs after this call and is therefore too
    // late for descriptor lifetime validation.
    if (vk_state.ctx.device) {
        vkDeviceWaitIdle(vk_state.ctx.device);
    }
    /* VK_Shadow_Shutdown is idempotent; invoke unconditionally on full shutdown
     * so a failed media reinit cannot leak shadow resources. */
    VK_Shadow_Shutdown(&vk_state.ctx);
    vk_state.media_shutdown = false;
    VK_UnregisterVSyncCvars();
    VK_UnregisterMultisampleCvars();
    if (vk_clearcolor && vk_clearcolor->changed == VK_ClearColorChanged)
        vk_clearcolor->changed = NULL;
    if (vk_render_tier && vk_render_tier->changed == VK_RenderTierChanged)
        vk_render_tier->changed = NULL;
    if (vk_r_colorPipeline && vk_r_colorPipeline->changed == VK_HdrDisplayChanged)
        vk_r_colorPipeline->changed = NULL;
    if (vk_r_outputBackend && vk_r_outputBackend->changed == VK_HdrDisplayChanged)
        vk_r_outputBackend->changed = NULL;
    if (vk_r_hdrDisplay && vk_r_hdrDisplay->changed == VK_HdrDisplayChanged)
        vk_r_hdrDisplay->changed = NULL;
    R_CvarSync_ClearAll();
    VK_ClearDeviceExtensionCache();
    VK_DestroyContext();
    if (vk_shadow_frontend) {
        ShadowFrontend_Shutdown(vk_shadow_frontend);
        free(vk_shadow_frontend);
        vk_shadow_frontend = NULL;
    }
    if (vk_commands_registered) {
        Cmd_RemoveCommand("gfxinfo");
        Cmd_RemoveCommand("r_shadow_dump");
        Cmd_RemoveCommand("vk_shadow_dump");
        Cmd_RemoveCommand("r_shadow_report");
        Cmd_RemoveCommand("vk_shadow_report");
        Cmd_RemoveCommand("r_volumetric_report");
        Cmd_RemoveCommand("vk_volumetric_report");
        Cmd_RemoveCommand("r_rt_report");
        Cmd_RemoveCommand("vk_rt_report");
        Cmd_RemoveCommand("screenshot");
        Cmd_RemoveCommand("screenshotpng");
        Cmd_RemoveCommand("screenshotjpg");
        Cmd_RemoveCommand("screenshottga");
        Cmd_RemoveCommand("screenshotpfm");
        vk_commands_registered = false;
    }
    vk_shadow_frontend_cvars_registered = false;
    vk_clearcolor = NULL;
    vid->shutdown();

    memset(&vk_state, 0, sizeof(vk_state));
}

static void VK_UpdateMemoryBudgetStats(void)
{
    if (!vk_state.initialized || !vk_state.ctx.physical_device) {
        return;
    }

    uint64_t budget = 0;
    uint64_t usage  = 0;

    bool got_ext = false;
#if defined(VK_EXT_memory_budget)
    if (vk_state.ctx.memory_budget_supported && vk_state.ctx.get_phys_mem_props2) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget_props = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT,
        };
        VkPhysicalDeviceMemoryProperties2 props2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,
            .pNext = &budget_props,
        };
        vk_state.ctx.get_phys_mem_props2(vk_state.ctx.physical_device, &props2);
        for (uint32_t h = 0; h < props2.memoryProperties.memoryHeapCount; ++h) {
            if (props2.memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                budget += (uint64_t)budget_props.heapBudget[h];
                usage  += (uint64_t)budget_props.heapUsage[h];
            }
        }
        got_ext = (budget > 0);
    }
#endif

    if (!got_ext) {
        VkPhysicalDeviceMemoryProperties mem_props;
        vkGetPhysicalDeviceMemoryProperties(vk_state.ctx.physical_device, &mem_props);
        for (uint32_t h = 0; h < mem_props.memoryHeapCount; ++h) {
            if (mem_props.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                budget += (uint64_t)mem_props.memoryHeaps[h].size;
            }
        }
        usage = VK_Alloc_GetLiveAllocatedBytes(&vk_state.ctx);
    }

    Com_MemBudget_UpdateGPU(budget, usage);
    R_AssetResidency_SetDeviceVramPressure(usage, budget);
}

static void VK_R_BeginRegistration(const char *map)
{
    VK_DiscardPendingThreadedFrame();
    Com_MemBudget_ResetSession();
    VK_Alloc_Trim(&vk_state.ctx);
    VK_UpdateMemoryBudgetStats();
    R_LoadPerf_BeginMap(map, "vulkan");
    ShadowFrontend_Reset(vk_shadow_frontend);
    VK_PostProcess_ResetAutoExposure();
    VK_UI_BeginRegistration();
    VK_UI_BeginUploadBatch();
    VK_PBR_BeginUploadBatch();
    VK_Entity_BeginRegistration();
    VK_RT_OnMapChanged(NULL);
    VK_World_BeginRegistration(map);
}

static void VK_R_PrefetchModels(const char *const *names, int count)
{
    VK_Entity_PrefetchModels(names, count);
}

static void VK_R_PrefetchImages(const char *const *names, const imagetype_t *types,
                                const imageflags_t *flags, int count)
{
    VK_UI_PrefetchImages(names, types, flags, count);
}

static qhandle_t VK_R_RegisterModel(const char *name)
{
    return VK_Entity_RegisterModel(name);
}

static qhandle_t VK_R_RegisterImage(const char *name, imagetype_t type, imageflags_t flags)
{
    return VK_UI_RegisterImage(name, type, flags);
}

static qhandle_t VK_R_RegisterRawImage(const char *name, int width, int height, byte *pic,
                                       imagetype_t type, imageflags_t flags)
{
    return VK_UI_RegisterRawImage(name, width, height, pic, type, flags);
}

static void VK_R_UnregisterImage(qhandle_t handle)
{
    if (vk_state.initialized && vk_state.ctx.device &&
        !VK_WaitForSubmittedFrames(&vk_state.ctx,
                                   "vkWaitForFences(unregister image)")) {
        return;
    }

    VK_UI_UnregisterImage(handle);
}

static void VK_R_SetSky(const char *name, float rotate, bool autorotate, const vec3_t axis)
{
    Com_DPrintf("VK R_SetSky: name=%s rotate=%.2f autorotate=%d axis=(%.2f %.2f %.2f)\n",
                (name && *name) ? name : "<empty>",
                rotate, autorotate ? 1 : 0,
                axis ? axis[0] : 0.0f,
                axis ? axis[1] : 0.0f,
                axis ? axis[2] : 0.0f);
    VK_World_SetSky(name, rotate, autorotate, axis);
    VK_RT_OnSkyChanged();
}

static void VK_R_EndRegistration(void)
{
    VK_UI_FlushUploadBatch();
    VK_PBR_FlushUploadBatch();
    if (vk_state.initialized && vk_state.ctx.device) {
        (void)VK_WaitForSubmittedFrames(&vk_state.ctx,
                                        "vkWaitForFences(end registration)");
    }
    VK_World_EndRegistration();
    VK_Entity_EndRegistration();
    VK_UI_EndRegistration();
    VK_RT_OnMapChanged(VK_World_GetBsp());
    VK_FlushPipelineCacheIfGrown(&vk_state.ctx);
    VK_Alloc_Trim(&vk_state.ctx);
    VK_UpdateMemoryBudgetStats();
    Sys_ReleaseFreeHeapMemory();
    R_LoadPerf_EndMap();
    Com_DPrintf("Vulkan: registration complete (vkAllocateMemory=%u, live_blocks=%u, live_mb=%.1f, oom_fallbacks=%u)\n",
                VK_Alloc_GetTotalVkAllocations(&vk_state.ctx),
                VK_Alloc_GetLiveVkBlocks(&vk_state.ctx),
                (double)VK_Alloc_GetLiveAllocatedBytes(&vk_state.ctx) / (1024.0 * 1024.0),
                VK_Alloc_GetOomFallbackCount(&vk_state.ctx));
}

typedef struct {
    const r_frame_snapshot_t *snap;
    refdef_t                  shadow_fd;
    shadow_frontend_policy_t  shadow_policy;
    r_map_lighting_info_t     ml_info;
    bool                      preserve_world_shadows;
    bool                      gl_dynamic_enabled;
    bool                      pending_finish;
    uint64_t                  t0;
    uint64_t                  t1;
    uint64_t                  t2;
} vk_threaded_frame_t;

static vk_threaded_frame_t vk_rt_frame;

static void VK_PrepareRayTracingFrame(const refdef_t *fd,
                                      const r_map_lighting_info_t *ml_info)
{
    const refdef_t *view_fd = NULL;
    float view_vp[16];
    float view_zfar = 4096.0f;
    const bool have_view = VK_World_GetCurrentView(&view_fd, view_vp, &view_zfar);
    const refdef_t *use_fd = fd ? fd : view_fd;
    bool fog_active = false;
    vec3_t fog_lin = { 0.0f, 0.0f, 0.0f };
    float fog_density = 0.0f;
    if (use_fd && VK_Shadow_FogEnabled() && use_fd->fog.density > 0.0f) {
        fog_active = true;
        R_Fog_ColorToPipeline(use_fd->fog.color, true, fog_lin);
        fog_density = use_fd->fog.density * (1.0f / 64.0f);
    }
    VK_RT_PrepareFrame(use_fd,
                       VK_World_GetBsp(),
                       have_view ? view_vp : NULL,
                       VK_GetZNear(),
                       view_zfar,
                       ml_info,
                       vk_state.ctx.scene_is_float,
                       VK_PostProcess_UsesHdr(),
                       fog_active,
                       fog_lin,
                       fog_density);
}

static void VK_DiscardPendingThreadedFrame(void)
{
    R_RenderQueue_WaitIdle();
    vk_rt_frame.pending_finish = false;
    vk_rt_frame.snap = NULL;
}

static void VK_ApplyFrameTaaJitter(bool world_view, const refdef_t *fd)
{
    if (world_view && fd) {
        r_taa_frame_params_t vk_taa_j;
        static uint32_t vk_taa_j_frame = 0;
        const int rs_filt = vk_resolutionscale_filter ? vk_resolutionscale_filter->integer : 0;
        const uint32_t sw = max(vk_state.ctx.scene_extent.width, (uint32_t)max(fd->width, 1));
        const uint32_t sh = max(vk_state.ctx.scene_extent.height, (uint32_t)max(fd->height, 1));
        r_taa_history_state_t tmp_st;
        memset(&tmp_st, 0, sizeof(tmp_st));
        tmp_st.frame_index = vk_taa_j_frame++;
        R_TAA_BeginFrame(&tmp_st, vk_state.ctx.hw_caps.effective_tier,
                         fd->vieworg, fd->viewangles, sw, sh, rs_filt,
                         &vk_taa_j);
        R_TAA_SetActiveJitter(vk_taa_j.jitter_ndc_x, vk_taa_j.jitter_ndc_y);
    } else {
        R_TAA_SetActiveJitter(0.0f, 0.0f);
    }
}

static void VK_ThreadedPrepWorker(const r_frame_snapshot_t *snap, void *userdata)
{
    vk_threaded_frame_t *rt = (vk_threaded_frame_t *)userdata;
    if (!snap || !rt) {
        return;
    }

    static dlight_t vk_rt_combined_dlights[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
    rt->shadow_fd = snap->fd;
    const bool world_view = !(rt->shadow_fd.rdflags & RDF_NOWORLDMODEL);
    if (!rt->gl_dynamic_enabled && R_MapLights_GetMode() == R_LIGHTING_CLASSIC) {
        rt->shadow_fd.num_dlights = 0;
    } else if (world_view) {
        const r_map_light_set_t *mls = R_MapLights_GetCurrent();
        const bool want_proxies = vk_r_surfaceLightProxies && vk_r_surfaceLightProxies->integer > 0;
        const bool want_sidecar = mls && mls->count > 0;
        const int max_combined = vk_state.ctx.hw_caps.max_lights
            ? min((int)vk_state.ctx.hw_caps.max_lights, R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO)
            : R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO;
        if (!rt->gl_dynamic_enabled) {
            rt->shadow_fd.num_dlights = 0;
        }
        int total_n = R_MapLights_GatherFrameLights(
            VK_World_GetBsp(), &rt->shadow_fd, want_sidecar, want_proxies,
            vk_rt_combined_dlights, max_combined);
        if (total_n > 0) {
            rt->shadow_fd.dlights = vk_rt_combined_dlights;
            rt->shadow_fd.num_dlights = total_n;
        }
    }

    r_map_lighting_info_t ml_info;
    const bool rt_replaces_lighting = world_view && VK_RT_WillReplaceLighting();
    if (world_view && !rt_replaces_lighting) {
        R_MapLights_UpdateDynamicGiEx(VK_World_GetBsp(),
                                      rt->shadow_fd.dlights, rt->shadow_fd.num_dlights,
                                      vk_state.ctx.hw_caps.effective_tier);
    }
    R_MapLights_ResolveFrameState(
        world_view ? VK_World_GetBsp() : NULL,
        rt->shadow_policy.sun_direction,
        rt->shadow_policy.sun_enabled,
        &ml_info);
    if (world_view && ml_info.sun_active && rt->shadow_policy.enabled) {
        rt->shadow_policy.sun_enabled = true;
        VectorCopy(ml_info.sun_dir, rt->shadow_policy.sun_direction);
    }
    rt->ml_info = ml_info;
    if (rt_replaces_lighting) {
        rt->shadow_policy.enabled = false;
    }

    rt->t0 = VK_HighResMicroseconds();
    if (!rt->preserve_world_shadows) {
        vec3_t view_fwd;
        AngleVectors(rt->shadow_fd.viewangles, view_fwd, NULL, NULL);
        VK_Shadow_SetRefdef(&rt->shadow_fd);
        ShadowFrontend_BuildFrame(vk_shadow_frontend, &rt->shadow_fd,
                                  VK_World_GetBsp(), &rt->shadow_policy,
                                  &vk_shadow_backend_ops);
        VK_Shadow_UpdateDlights(&rt->shadow_fd);
        VK_Shadow_SetR11Lighting(world_view ? &ml_info : NULL,
                                 rt->shadow_policy.sun_angle_deg, view_fwd);
    }
    rt->t1 = VK_HighResMicroseconds();

    VK_World_RenderFrame(&rt->shadow_fd);
    rt->t2 = VK_HighResMicroseconds();

    /* Refresh lightpoint cache for client V_SetLightLevel without stalling main thread */
    vec3_t lp_color;
    VK_World_LightPointStatic(snap->fd.vieworg, lp_color);
    R_RenderQueue_CacheLightPoint(snap->fd.vieworg, lp_color, snap->frame_id);
}

static void VK_FinishPendingThreadedFrame(void)
{
    if (!vk_rt_frame.pending_finish) {
        return;
    }
    R_RenderQueue_WaitIdle();
    const r_frame_snapshot_t *snap = vk_rt_frame.snap;
    vk_rt_frame.pending_finish = false;
    vk_rt_frame.snap = NULL;
    if (!snap || !snap->valid) {
        return;
    }

    /* Main-thread VK_UI / pipeline-cache completion strictly after worker join */
    VK_World_EnsureMdiDescriptors();
    const int active_shadow_spec = VK_Shadow_ActiveFilterSpec();
    if (active_shadow_spec >= 0) {
        VK_World_EnsureShadowSpecPipelines(active_shadow_spec);
        VK_Entity_EnsureShadowSpecPipelines(active_shadow_spec);
    }

    const uint64_t t_ent0 = VK_HighResMicroseconds();
    VK_Debug_SetSceneCounts((uint32_t)max(vk_rt_frame.shadow_fd.num_entities, 0),
                            (uint32_t)max(vk_rt_frame.shadow_fd.num_dlights, 0),
                            (uint32_t)max(vk_rt_frame.shadow_fd.num_particles, 0));
    VK_PostProcess_RenderFrame(&snap->fd);
    VK_Entity_RenderFrame(&vk_rt_frame.shadow_fd);
    VK_PrepareRayTracingFrame(&vk_rt_frame.shadow_fd, &vk_rt_frame.ml_info);
    R_TAA_SetActiveJitter(0.0f, 0.0f);
    const uint64_t t_ent1 = VK_HighResMicroseconds();

    VK_Debug_AddCpuPhaseMs(
        (float)(vk_rt_frame.t1 >= vk_rt_frame.t0 ? vk_rt_frame.t1 - vk_rt_frame.t0 : 0) / 1000.0f,
        (float)(vk_rt_frame.t2 >= vk_rt_frame.t1 ? vk_rt_frame.t2 - vk_rt_frame.t1 : 0) / 1000.0f,
        (float)(t_ent1 >= t_ent0 ? t_ent1 - t_ent0 : 0) / 1000.0f,
        0.0f);
    VK_PostProcess_SetBloomAuthoredEmission(
        vk_state.ctx.scene_bloom_mrt_active ||
        VK_World_HasBloomEmission() || VK_Entity_HasBloomEmission());
}

static void VK_R_RenderFrame(const refdef_t *fd)
{
    VK_FinishPendingThreadedFrame();
    refdef_t liquid_view;
    if (fd && !(fd->rdflags & RDF_NOWORLDMODEL)) {
        liquid_view = *fd;
        r_liquid_config_t liquid_cfg;
        R_Liquids_GetConfig(0.1f, &liquid_cfg);
        R_Liquids_PrepareScene(VK_World_GetBsp(), &liquid_view, &liquid_cfg, VK_ShadowResolveCasterBounds);
        fd = &liquid_view;
    }
    R_BlueNoise_AdvanceFrame();
    R_Material_TickWeather(fd ? fd->frametime : 0.0f);
    VK_PBR_BeginFrame(fd ? fd->time : 0.0f);

    VK_Debug_SetRefdef(fd);
    VK_Debug_SetSceneCounts((uint32_t)max(fd->num_entities, 0),
                            (uint32_t)max(fd->num_dlights, 0),
                            (uint32_t)max(fd->num_particles, 0));

    shadow_frontend_policy_t shadow_policy;
    ShadowFrontend_PolicyFromCvars(&vk_shadow_frontend_cvars, &shadow_policy);
    const int tier_max_shadow_res = vk_state.ctx.hw_caps.max_shadow_resolution
        ? min((int)vk_state.ctx.hw_caps.max_shadow_resolution, VK_SHADOW_MAX_RESOLUTION)
        : 1024;
    shadow_policy.max_resolution =
        min(shadow_policy.max_resolution, tier_max_shadow_res);
    shadow_policy.default_resolution =
        min(shadow_policy.default_resolution, tier_max_shadow_res);
    shadow_policy.sun_resolution =
        min(shadow_policy.sun_resolution, tier_max_shadow_res);
    if (vk_shadow_frontend &&
        ShadowFrontend_IsIdleForRelease(vk_shadow_frontend, &shadow_policy)) {
        VK_Shadow_ReleaseIdleResources();
        vk_shadow_frontend->idle_vram_released = true;
        vk_shadow_frontend->idle_vram_release_count++;
        vk_shadow_frontend->stats.idle_vram_releases =
            (int)vk_shadow_frontend->idle_vram_release_count;
    }
    static cvar_t *vk_gl_dynamic_var = NULL;
    if (!vk_gl_dynamic_var) {
        vk_gl_dynamic_var = Cvar_FindVar("gl_dynamic");
    }
    const bool gl_dynamic_enabled = !vk_gl_dynamic_var || vk_gl_dynamic_var->integer != 0;
    const bool want_retro_3d = VK_PostProcess_Retro3DActive();
    if (want_retro_3d != vk_state.ctx.retro_3d_pipelines_active) {
        vk_state.swapchain_dirty = true;
    }
    const bool preserve_world_shadows =
        (fd->rdflags & RDF_NOWORLDMODEL) && VK_Shadow_WorldRenderedThisFrame();

    if (R_RenderQueue_IsThreaded() && !(fd->rdflags & RDF_NOWORLDMODEL) &&
        VK_World_CanPrepAsync()) {
        VK_ApplyFrameTaaJitter(true, fd);
        vk_rt_frame.shadow_policy = shadow_policy;
        vk_rt_frame.preserve_world_shadows = preserve_world_shadows;
        vk_rt_frame.gl_dynamic_enabled = gl_dynamic_enabled;
        vk_rt_frame.pending_finish = true;
        vk_rt_frame.snap = R_RenderQueue_CaptureAndSubmit(fd, VK_ThreadedPrepWorker,
                                                          &vk_rt_frame);
        if (!vk_rt_frame.snap) {
            vk_rt_frame.pending_finish = false;
            R_TAA_SetActiveJitter(0.0f, 0.0f);
        } else {
            // Queue screen blend on main thread while worker runs shadow + world prep
            if (!vk_r_polyblend || vk_r_polyblend->integer) {
                VK_UI_DrawScreenBlend(fd, vk_damageblend_frac
                                      ? Cvar_ClampValue(vk_damageblend_frac, 0.0f,
                                                        0.5f)
                                      : 0.2f);
            }
            return;
        }
    }

    const r_frame_snapshot_t *snap = R_RenderQueue_IsThreaded()
        ? R_RenderQueue_CaptureAndSubmit(fd, NULL, NULL) : NULL;
    const refdef_t *src_fd = snap ? &snap->fd : fd;

    static dlight_t vk_combined_dlights[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
    static refdef_t shadow_fd;
    shadow_fd = *src_fd;
    const bool world_view = !(shadow_fd.rdflags & RDF_NOWORLDMODEL);
    if (!gl_dynamic_enabled && R_MapLights_GetMode() == R_LIGHTING_CLASSIC) {
        shadow_fd.num_dlights = 0;
    } else if (world_view) {
        const r_map_light_set_t *mls = R_MapLights_GetCurrent();
        const bool want_proxies = vk_r_surfaceLightProxies && vk_r_surfaceLightProxies->integer > 0;
        const bool want_sidecar = mls && mls->count > 0;
        const int max_combined = vk_state.ctx.hw_caps.max_lights
            ? min((int)vk_state.ctx.hw_caps.max_lights, R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO)
            : R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO;
        if (!gl_dynamic_enabled) {
            shadow_fd.num_dlights = 0;
        }
        int total_n = R_MapLights_GatherFrameLights(
            VK_World_GetBsp(), &shadow_fd, want_sidecar, want_proxies,
            vk_combined_dlights, max_combined);
        if (total_n > 0) {
            shadow_fd.dlights = vk_combined_dlights;
            shadow_fd.num_dlights = total_n;
        }
    }
    r_map_lighting_info_t ml_info;
    const bool rt_replaces_lighting = world_view && VK_RT_WillReplaceLighting();
    if (world_view && !rt_replaces_lighting) {
        R_MapLights_UpdateDynamicGiEx(VK_World_GetBsp(),
                                      shadow_fd.dlights, shadow_fd.num_dlights,
                                      vk_state.ctx.hw_caps.effective_tier);
    }
    R_MapLights_ResolveFrameState(
        world_view ? VK_World_GetBsp() : NULL,
        shadow_policy.sun_direction,
        shadow_policy.sun_enabled,
        &ml_info);
    if (world_view && ml_info.sun_active && shadow_policy.enabled) {
        shadow_policy.sun_enabled = true;
        VectorCopy(ml_info.sun_dir, shadow_policy.sun_direction);
    }
    if (rt_replaces_lighting) {
        shadow_policy.enabled = false;
    }
    const uint64_t t0 = VK_HighResMicroseconds();
    if (!preserve_world_shadows) {
        vec3_t view_fwd;
        AngleVectors(shadow_fd.viewangles, view_fwd, NULL, NULL);
        VK_Shadow_SetRefdef(&shadow_fd);
        ShadowFrontend_BuildFrame(vk_shadow_frontend, &shadow_fd,
                                  VK_World_GetBsp(), &shadow_policy,
                                  &vk_shadow_backend_ops);
        VK_Shadow_UpdateDlights(&shadow_fd);
        VK_Shadow_SetR11Lighting(world_view ? &ml_info : NULL,
                                 shadow_policy.sun_angle_deg, view_fwd);
    }
    const int active_shadow_spec = VK_Shadow_ActiveFilterSpec();
    if (active_shadow_spec >= 0) {
        VK_World_EnsureShadowSpecPipelines(active_shadow_spec);
        VK_Entity_EnsureShadowSpecPipelines(active_shadow_spec);
    }
    const uint64_t t1 = VK_HighResMicroseconds();

    VK_World_EnsureMdiDescriptors();
    VK_Debug_SetSceneCounts((uint32_t)max(shadow_fd.num_entities, 0),
                            (uint32_t)max(shadow_fd.num_dlights, 0),
                            (uint32_t)max(shadow_fd.num_particles, 0));
    VK_PostProcess_RenderFrame(src_fd);
    if (world_view) {
        float jx = 0.0f, jy = 0.0f;
        VK_PostProcess_GetActiveTaaJitter(&jx, &jy);
        R_TAA_SetActiveJitter(jx, jy);
    } else {
        R_TAA_SetActiveJitter(0.0f, 0.0f);
    }
    VK_World_RenderFrame(&shadow_fd);
    const uint64_t t2 = VK_HighResMicroseconds();

    VK_Entity_RenderFrame(&shadow_fd);
    if (world_view) {
        VK_PrepareRayTracingFrame(&shadow_fd, &ml_info);
    } else if (VK_RT_RequestedMode() == VK_RT_MODE_OFF) {
        VK_PrepareRayTracingFrame(NULL, NULL);
    }
    R_TAA_SetActiveJitter(0.0f, 0.0f);
    const uint64_t t3 = VK_HighResMicroseconds();

    VK_Debug_AddCpuPhaseMs(
        (float)(t1 >= t0 ? t1 - t0 : 0) / 1000.0f,
        (float)(t2 >= t1 ? t2 - t1 : 0) / 1000.0f,
        (float)(t3 >= t2 ? t3 - t2 : 0) / 1000.0f,
        0.0f);
    VK_PostProcess_SetBloomAuthoredEmission(
        vk_state.ctx.scene_bloom_mrt_active ||
        VK_World_HasBloomEmission() || VK_Entity_HasBloomEmission());

    // Full-screen liquid/powerup and damage blends layer between the 3D view
    // and the HUD, mirroring the GL renderer's GL_Blend pass.
    if (!vk_r_polyblend || vk_r_polyblend->integer) {
        VK_UI_DrawScreenBlend(src_fd, vk_damageblend_frac
                              ? Cvar_ClampValue(vk_damageblend_frac, 0.0f,
                                                0.5f)
                              : 0.2f);
    }
}

static void VK_R_LightPoint(const vec3_t origin, vec3_t light)
{
    VK_World_LightPointStatic(origin, light);
}

static void VK_R_SetClipRect(const clipRect_t *clip)
{
    VK_UI_SetClipRect(clip);
}

static float VK_R_ClampScale(cvar_t *var)
{
    return VK_UI_ClampScale(var);
}

static void VK_R_SetScale(float scale)
{
    VK_UI_SetScale(scale);
}

static inline void vk_draw_char(int x, int y, int w, int h, int flags, int c,
                                color_t color, qhandle_t font)
{
    if ((c & 127) == 32)
        return;

    if (Com_GameIsHeretic2()) {
        bool alt = ((flags & UI_ALTCOLOR) != 0) ^ ((flags & UI_XORCOLOR) != 0) ^ ((c & 0x80) != 0);
        if (alt && (c & 0x7f) >= 32) {
            c &= 0x7f;
            color = COLOR_RGBA(120, 235, 120, color.a);
        }
    } else {
        if (flags & UI_ALTCOLOR)
            c |= 0x80;
        if (flags & UI_XORCOLOR)
            c ^= 0x80;
    }

    float s = (c & 15) * 0.0625f;
    float t = (c >> 4) * 0.0625f;
    float eps = 1e-5f;

    const int fontshadow = vk_fontshadow ? vk_fontshadow->integer : 0;
    if ((flags & UI_DROPSHADOW) && c != 0x83) {
        color_t shadow = COLOR_A(color.a);
        VK_UI_DrawStretchSubPic(x + 1, y + 1, w, h,
                                s + eps, t + eps,
                                s + 0.0625f - eps, t + 0.0625f - eps,
                                shadow, font);
        if (fontshadow > 1) {
            VK_UI_DrawStretchSubPic(x + 2, y + 2, w, h,
                                    s + eps, t + eps,
                                    s + 0.0625f - eps, t + 0.0625f - eps,
                                    shadow, font);
        }
    }

    if (c >> 7)
        color = COLOR_SETA_U8(COLOR_WHITE, color.a);

    VK_UI_DrawStretchSubPic(x, y, w, h,
                            s + eps, t + eps,
                            s + 0.0625f - eps, t + 0.0625f - eps,
                            color, font);
}

static void VK_R_DrawChar(int x, int y, int flags, int ch, color_t color, qhandle_t font)
{
    if (vk_fontshadow && vk_fontshadow->integer > 0)
        flags |= UI_DROPSHADOW;

    vk_draw_char(x, y, CONCHAR_WIDTH, CONCHAR_HEIGHT, flags, ch & 255, color, font);
}

static void VK_R_DrawStretchChar(int x, int y, int w, int h, int flags, int ch, color_t color, qhandle_t font)
{
    vk_draw_char(x, y, w, h, flags, ch & 255, color, font);
}

static int VK_R_DrawStringStretch(int x, int y, int scale, int flags, size_t maxChars,
                                  const char *string, color_t color, qhandle_t font)
{
    if (!string)
        return x;

    if (vk_fontshadow && vk_fontshadow->integer > 0)
        flags |= UI_DROPSHADOW;

    int sx = x;
    int draw_scale = max(scale, 1);

    while (maxChars-- && *string) {
        byte ch = (byte)*string++;

        if ((flags & UI_MULTILINE) && ch == '\n') {
            y += CONCHAR_HEIGHT * draw_scale + 1;
            x = sx;
            continue;
        }

        vk_draw_char(x, y, CONCHAR_WIDTH * draw_scale, CONCHAR_HEIGHT * draw_scale,
                     flags, ch, color, font);
        x += CONCHAR_WIDTH * draw_scale;
    }

    return x;
}

static int VK_R_DrawKFontChar(int x, int y, int scale, int flags, uint32_t codepoint, color_t color, const kfont_t *kfont)
{
    const kfont_char_t *ch = SCR_KFontLookup(kfont, codepoint);
    if (!ch || !kfont || !kfont->pic || kfont->sw <= 0.0f || kfont->sh <= 0.0f)
        return 0;

    int draw_scale = max(scale, 1);
    int w = ch->w * draw_scale;
    int h = ch->h * draw_scale;

    float s = ch->x * kfont->sw;
    float t = ch->y * kfont->sh;
    float sw = ch->w * kfont->sw;
    float sh = ch->h * kfont->sh;

    const int fontshadow = vk_fontshadow ? vk_fontshadow->integer : 0;
    if ((flags & UI_DROPSHADOW) || fontshadow > 0) {
        color_t shadow = COLOR_A(color.a);
        int shadow_offset = draw_scale;
        VK_UI_DrawStretchSubPic(x + shadow_offset, y + shadow_offset, w, h,
                                s, t, s + sw, t + sh,
                                shadow, kfont->pic);
        if (fontshadow > 1) {
            VK_UI_DrawStretchSubPic(x + shadow_offset * 2, y + shadow_offset * 2, w, h,
                                    s, t, s + sw, t + sh,
                                    shadow, kfont->pic);
        }
    }

    VK_UI_DrawStretchSubPic(x, y, w, h, s, t, s + sw, t + sh, color, kfont->pic);
    return ch->w * draw_scale;
}

static bool VK_R_GetPicSize(int *w, int *h, qhandle_t pic)
{
    return VK_UI_GetPicSize(w, h, pic);
}

static void VK_R_DrawPic(int x, int y, color_t color, qhandle_t pic)
{
    VK_UI_DrawPic(x, y, color, pic);
}

static void VK_R_DrawStretchPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    VK_UI_DrawStretchPic(x, y, w, h, color, pic);
}

static void VK_R_DrawStretchSubPic(int x, int y, int w, int h,
                                   float s1, float t1, float s2, float t2,
                                   color_t color, qhandle_t pic)
{
    VK_UI_DrawStretchSubPic(x, y, w, h, s1, t1, s2, t2, color, pic);
}

static void VK_R_DrawStretchRotatePic(int x, int y, int w, int h, color_t color, float angle,
                                      int pivot_x, int pivot_y, qhandle_t pic)
{
    VK_UI_DrawStretchRotatePic(x, y, w, h, color, angle, pivot_x, pivot_y, pic);
}

static void VK_R_DrawKeepAspectPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    VK_UI_DrawKeepAspectPic(x, y, w, h, color, pic);
}

static void VK_R_DrawStretchRaw(int x, int y, int w, int h)
{
    VK_UI_DrawStretchRaw(x, y, w, h);
}

static void VK_R_UpdateRawPic(int pic_w, int pic_h, const uint32_t *pic)
{
    VK_UI_UpdateRawPic(pic_w, pic_h, pic);
}

static bool VK_R_UpdateImageRGBA(qhandle_t handle, int width, int height, const byte *pic)
{
    return VK_UI_UpdateImageRGBA(handle, width, height, pic);
}

static bool VK_R_UpdateImageRGBASubRect(qhandle_t handle, int x, int y, int width, int height, const byte *pic)
{
    return VK_UI_UpdateImageRGBASubRect(handle, x, y, width, height, pic);
}

static r_ui_geom_t VK_R_UI_CompileGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                           const uint32_t *indices, uint32_t num_indices)
{
    return VK_UI_CompileGeometry(verts, num_verts, indices, num_indices);
}

static void VK_R_UI_RenderGeometry(r_ui_geom_t geom, float tx, float ty,
                                   const float *transform_4x4, qhandle_t texture,
                                   r_ui_blend_t blend, const clipRect_t *scissor_px)
{
    VK_UI_RenderGeometry(geom, tx, ty, transform_4x4, texture, blend, scissor_px);
}

static void VK_R_UI_ReleaseGeometry(r_ui_geom_t geom)
{
    VK_UI_ReleaseGeometry(geom);
}

static void VK_R_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                 const uint32_t *indices, uint32_t num_indices,
                                 float tx, float ty, const float *transform_4x4,
                                 qhandle_t texture, r_ui_blend_t blend,
                                 const clipRect_t *scissor_px)
{
    VK_UI_DrawGeometry(verts, num_verts, indices, num_indices,
                       tx, ty, transform_4x4, texture, blend, scissor_px);
}

static void VK_R_UI_DrawRoundedRectSDF(const r_ui_sdf_panel_t *panel,
                                       const clipRect_t *scissor_px)
{
    VK_UI_DrawRoundedRectSDF(panel, scissor_px);
}

static uint32_t VK_R_UI_PushLayer(const clipRect_t *scissor_px)
{
    return VK_UI_PushLayer(scissor_px);
}

static void VK_R_UI_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                                   r_ui_blend_t blend, float opacity,
                                   const clipRect_t *scissor_px)
{
    VK_UI_CompositeLayer(src_layer, dst_layer, blend, opacity, scissor_px);
}

static void VK_R_UI_PopLayer(void)
{
    VK_UI_PopLayer();
}

static void VK_R_DrawMenuBlur(float strength)
{
    if (!vk_state.initialized || vk_state.device_lost) {
        return;
    }
    VK_PostProcess_SetMenuBlur(strength, VK_UI_GetDrawCount());
}

static void VK_R_Mesh3D_BeginView(const r_mesh3d_view_t *view)
{
    VK_Mesh3D_BeginView(view);
}

static r_mesh3d_geom_t VK_R_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                           const uint32_t *indices, uint32_t num_indices)
{
    return VK_Mesh3D_Compile(verts, num_verts, indices, num_indices);
}

static void VK_R_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                                     qhandle_t texture, qhandle_t lightmap,
                                     uint32_t flags, const float color[4])
{
    VK_Mesh3D_DrawCompiled(geom, model_mat4, texture, lightmap, flags, color);
}

static void VK_R_Mesh3D_Release(r_mesh3d_geom_t geom)
{
    VK_Mesh3D_Release(geom);
}

static void VK_R_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                      const uint32_t *indices, uint32_t num_indices,
                                      const float *model_mat4, qhandle_t texture,
                                      qhandle_t lightmap, uint32_t flags,
                                      const float color[4])
{
    VK_Mesh3D_DrawImmediate(verts, num_verts, indices, num_indices,
                            model_mat4, texture, lightmap, flags, color);
}

static void VK_R_Mesh3D_EndView(void)
{
    VK_Mesh3D_EndView();
}

static void VK_R_TileClear(int x, int y, int w, int h, qhandle_t pic)
{
    VK_UI_TileClear(x, y, w, h, pic);
}

static void VK_R_DrawFill8(int x, int y, int w, int h, int c)
{
    VK_UI_DrawFill8(x, y, w, h, c);
}

static void VK_R_DrawFill32(int x, int y, int w, int h, color_t color)
{
    VK_UI_DrawFill32(x, y, w, h, color);
}

static void VK_R_BeginFrame(void)
{
    if (!vk_state.initialized || vk_state.device_lost)
        return;

    vk_context_t *ctx = &vk_state.ctx;
    const VkExtent2D active_extent = VK_ActiveExtent(ctx);
    VK_UpdateResolutionScale((int)active_extent.width, (int)active_extent.height);
    const VkExtent2D requested_scene_extent =
        VK_ResolutionScaleExtent(active_extent);

    if (vk_state.swapchain_dirty || vk_state.surface_lost) {
        if (!VK_RecreateSwapchain(R_PhysicalWidth(), R_PhysicalHeight()))
            return;
    } else if (ctx->swapchain.handle && ctx->scene_offscreen_supported &&
               (requested_scene_extent.width != ctx->scene_extent.width ||
                requested_scene_extent.height != ctx->scene_extent.height) &&
               !VK_RecreateSceneTargets()) {
        return;
    }

    vk_frame_begin_us = VK_HighResMicroseconds();
    vk_frame_sync_wait_us = 0;

    if (!ctx->frame_count) {
        return;
    }
    const uint64_t wait_begin_us = VK_HighResMicroseconds();
    if (vk_r_low_latency && vk_r_low_latency->integer) {
        if (!VK_WaitForSubmittedFrames(ctx,
                                       "vkWaitForFences(low-latency begin frame)")) {
            return;
        }
    } else if (!VK_WaitForFrame(ctx, ctx->current_frame,
                                "vkWaitForFences(begin frame)")) {
        return;
    }
    const uint64_t wait_end_us = VK_HighResMicroseconds();
    if (wait_end_us > wait_begin_us) {
        vk_frame_sync_wait_us += wait_end_us - wait_begin_us;
    }

    VK_Debug_BeginFrame();
    VK_Shadow_BeginSwapchainFrame();
    VK_PostProcess_ResetMenuBlur();
    VK_UI_BeginFrame();
}

static void VK_R_EndFrame(void)
{
    if (!vk_state.initialized || vk_state.device_lost)
        return;

    VK_FinishPendingThreadedFrame();

    if (vk_state.swapchain_dirty || vk_state.surface_lost) {
        if (!VK_RecreateSwapchain(R_PhysicalWidth(), R_PhysicalHeight()))
            return;
    }

    VK_UI_EndFrame();
    if (!VK_DrawFrame()) {
        if (!vk_state.device_lost && !vk_state.swapchain_dirty && !vk_state.surface_lost) {
            const char *error = Com_GetLastError();
            if (error && *error) {
                Com_WPrintf("Vulkan: frame submission failed: %s\n", error);
            }
        }
    }
    const uint64_t frame_end_us = VK_HighResMicroseconds();
    const uint64_t frame_total_us = frame_end_us >= vk_frame_begin_us
        ? frame_end_us - vk_frame_begin_us : 0;
    const uint64_t frame_sync_wait_us = min(vk_frame_sync_wait_us,
                                             frame_total_us);
    VK_Debug_EndFrame((float)frame_total_us / 1000.0f,
                      (float)(frame_total_us - frame_sync_wait_us) / 1000.0f,
                      (float)frame_sync_wait_us / 1000.0f);
    VK_RecordResolutionScaleTime();

    /* PERF-13: progressive mip streaming tick & periodic VRAM budget refresh */
    {
        static uint64_t vk_mip_frame = 0;
        vk_mip_frame++;
        VK_UI_TickMipStreaming(vk_mip_frame);
        if ((vk_mip_frame & 31ULL) == 0ULL) {
            VK_UpdateMemoryBudgetStats();
        }
    }

    /* Periodic 30-second idle reclamation for empty Vulkan slabs & RG pool slots */
    uint64_t now_ms = Sys_Milliseconds();
    if (vk_state.ctx.last_idle_check_ms == 0 ||
        now_ms - vk_state.ctx.last_idle_check_ms >= 5000ULL) {
        vk_state.ctx.last_idle_check_ms = now_ms;
        VK_Alloc_ReclaimIdleBlocks(&vk_state.ctx, now_ms, R_RG_IDLE_EVICT_MS);
        R_RG_PoolEvictIdle(&vk_state.ctx.rg_pool, now_ms, R_RG_IDLE_EVICT_MS, NULL, NULL);
    }
}

static void VK_R_ModeChanged(int width, int height, int flags)
{
    VK_DiscardPendingThreadedFrame();
    const int prev_flags = r_config.flags;
    const bool crop_43 = Cvar_VariableInteger("r_crop_43") != 0;
    const aspect_crop_rect_t crop = Aspect_CalcCrop43(width, height, crop_43);
    r_config.phys_width = width;
    r_config.phys_height = height;
    r_config.width = crop.width;
    r_config.height = crop.height;
    r_config.crop_x = crop.x;
    r_config.crop_y = crop.y;
    r_config.flags = flags | QVF_VIDEOSYNC;

    if (!vk_state.initialized || vk_state.device_lost)
        return;

    if (width < 4 || height < 4) {
        vk_state.swapchain_dirty = true;
        return;
    }

    vid_native_window_t native;
    if (!VK_QueryNativeWindow(&native)) {
        vk_state.swapchain_dirty = true;
        return;
    }

    if (vk_state.ctx.surface == VK_NULL_HANDLE ||
        !VK_NativeWindowsEqual(&vk_state.native_window, &native)) {
        vk_state.surface_lost = true;
    }

    if (vk_state.ctx.swapchain.handle != VK_NULL_HANDLE &&
        !vk_state.swapchain_dirty && !vk_state.surface_lost &&
        vk_state.ctx.swapchain.extent.width == (uint32_t)width &&
        vk_state.ctx.swapchain.extent.height == (uint32_t)height &&
        prev_flags == flags) {
        return;
    }

    if (!VK_RecreateSwapchain((uint32_t)width, (uint32_t)height)) {
        vk_state.swapchain_dirty = true;
    }
}

static void VK_R_OnDisplayTopologyChanged(void)
{
    vk_context_t *ctx = &vk_state.ctx;
    if (!vk_state.initialized || vk_state.device_lost ||
        !ctx->physical_device || !ctx->surface || !ctx->swapchain.handle) {
        return;
    }
    vk_state.surface_lost = false;

    uint32_t format_count = 0;
    VkResult res = vkGetPhysicalDeviceSurfaceFormatsKHR(
        ctx->physical_device, ctx->surface, &format_count, NULL);
    if (res == VK_ERROR_SURFACE_LOST_KHR) {
        vk_state.surface_lost = true;
        vk_state.swapchain_dirty = true;
        return;
    }
    if (res != VK_SUCCESS || format_count == 0) {
        return;
    }

    VkSurfaceFormatKHR *formats = VK_AllocArray(format_count, sizeof(*formats),
                                                "topology surface formats");
    if (!formats) {
        return;
    }
    res = vkGetPhysicalDeviceSurfaceFormatsKHR(
        ctx->physical_device, ctx->surface, &format_count, formats);
    if (res == VK_SUCCESS && format_count > 0) {
        r_hdr_output_mode_t next_hdr = R_HDR_OUT_SDR;
        VkSurfaceFormatKHR next_fmt = VK_ChooseSurfaceFormat(formats, format_count, &next_hdr);
        if (next_hdr != ctx->hdr_output_mode ||
            next_fmt.format != ctx->swapchain.format ||
            next_fmt.colorSpace != ctx->swapchain.color_space) {
            Com_Printf("Vulkan: display color space changed (%d -> %d); scheduling swapchain update.\n",
                       (int)ctx->hdr_output_mode, (int)next_hdr);
            vk_state.swapchain_dirty = true;
        }
    }
    Z_Free(formats);
}

static bool VK_R_VideoSync(void)
{
    if (!vk_state.initialized || vk_state.device_lost) {
        return true;
    }
    const vk_context_t *ctx = &vk_state.ctx;
    if (!ctx->device || !ctx->frame_count ||
        ctx->current_frame >= ctx->frame_count) {
        return true;
    }
    const vk_frame_context_t *frame = &ctx->frames[ctx->current_frame];
    if (!frame->submitted || !frame->in_flight_fence) {
        return true;
    }
    return vkGetFenceStatus(ctx->device, frame->in_flight_fence) == VK_SUCCESS;
}

static void VK_R_ExpireDebugObjects(void)
{
    R_ExpireDebugLines();
}

static bool VK_R_SupportsPerPixelLighting(void)
{
    return true;
}

static r_opengl_config_t VK_R_GetGLConfig(void)
{
    bool stencil_available = vk_state.initialized &&
        VK_DepthFormatHasStencil(vk_state.ctx.swapchain.depth_format);
    r_opengl_config_t cfg = {
        .colorbits = 24,
        .depthbits = 24,
        .stencilbits = stencil_available ? 8 : 0,
        .multisamples = vk_state.initialized
            ? VK_SampleCountValue(vk_state.ctx.scene_samples) : 0,
        .debug = false,
        .profile = QGL_PROFILE_NONE,
        .major_ver = 0,
        .minor_ver = 0,
    };

    return cfg;
}

static const char *VK_VendorNameForId(uint32_t vendor_id)
{
    switch (vendor_id) {
    case 0x10DEu: return "NVIDIA";
    case 0x1002u: return "AMD";
    case 0x8086u: return "Intel";
    case 0x106Bu: return "Apple";
    case 0x5143u: return "Qualcomm";
    case 0x13B5u: return "ARM";
    case 0x1010u: return "ImgTec";
    case 0x1414u: return "Microsoft";
    default:      return "";
    }
}

static bool VK_R_GetHardwareInfo(r_hw_info_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!vk_state.initialized || vk_state.ctx.physical_device == VK_NULL_HANDLE) {
        return false;
    }

    out->valid = true;
    out->is_vulkan = true;
    out->compute_supported = vk_state.ctx.compute_supported;
    out->dedicated_vram_mib = vk_state.ctx.local_vram_mib;
    Q_strlcpy(out->renderer, vk_state.ctx.device_name, sizeof(out->renderer));
    Q_strlcpy(out->vendor, VK_VendorNameForId(vk_state.ctx.vendor_id),
              sizeof(out->vendor));

    switch (vk_state.ctx.device_type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        out->gpu_class = R_GPU_CLASS_DISCRETE;
        break;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        out->gpu_class = R_GPU_CLASS_INTEGRATED;
        break;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        out->gpu_class = R_GPU_CLASS_VIRTUAL;
        break;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        out->gpu_class = R_GPU_CLASS_SOFTWARE;
        break;
    default:
        out->gpu_class = R_ClassifyGLAdapter(out->vendor, out->renderer);
        break;
    }

    return true;
}

static void VK_UpdateHwCaps(void)
{
    vk_context_t *ctx = &vk_state.ctx;
    r_hw_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    VK_R_GetHardwareInfo(&caps.info);
    caps.is_64bit_process = sizeof(void *) >= 8;
    caps.ssbo_supported = true; /* Vulkan 1.0 core always supports storage buffers */
    caps.bindless_supported = ctx->descriptor_indexing_supported;
    caps.mdi_supported = ctx->multi_draw_indirect_supported;
    caps.draw_indirect_count_supported = ctx->draw_indirect_count_supported;
    caps.dynamic_rendering_supported = ctx->dynamic_rendering_supported;
    caps.bc_compression_supported = ctx->bc_compression_supported;
    caps.bptc_supported = ctx->bc_compression_supported; /* Vulkan textureCompressionBC covers BC1-BC7 */
    caps.vram_budget_mib = ctx->vram_budget_mib ? ctx->vram_budget_mib : ctx->local_vram_mib;
    caps.max_texture_size = ctx->max_texture_size;
    caps.max_ubo_bytes = ctx->max_ubo_bytes;
    caps.max_ssbo_bytes = ctx->max_ssbo_bytes;

    r_render_tier_t req = vk_render_tier ? R_ParseRenderTier(vk_render_tier->string)
                                         : R_TIER_AUTO;
    R_EvaluateHwCaps(&caps, req);
    ctx->hw_caps = caps;
    R_SetActiveHwCaps(&caps);
    vk_shadow_backend_ops.max_pages =
        (caps.effective_tier >= R_TIER_MODERN) ? VK_SHADOW_MAX_PAGES : VK_SHADOW_MAX_PAGES_UBO;
    vk_shadow_backend_ops.max_resolution = caps.max_shadow_resolution
        ? min((int)caps.max_shadow_resolution, VK_SHADOW_MAX_RESOLUTION)
        : 1024;
}

static bool VK_R_SupportsDebugLines(void)
{
    return VK_Debug_Supported();
}

static void VK_R_AddDebugText(const vec3_t origin, const vec3_t angles, const char *text, float size,
                              color_t color, uint32_t time, bool depth_test)
{
    VK_Debug_AddText(origin, angles, text, size, color, time, depth_test);
}

static bool VK_R_CaptureThumbnailTGA(const char *rel_path, int max_w, int max_h)
{
    if (!vk_state.initialized || vk_state.device_lost || !vk_screenshot_supported ||
        !rel_path || !rel_path[0]) {
        return false;
    }
    if (vk_screenshot_pending) {
        return false; /* Don't clobber an explicit user screenshot in flight */
    }
    Q_strlcpy(vk_screenshot_path, rel_path, sizeof(vk_screenshot_path));
    vk_screenshot_fmt = VK_SCREENSHOT_TGA;
    vk_screenshot_param = -1;
    vk_screenshot_is_thumb = true;
    vk_screenshot_thumb_w = max_w > 0 ? max_w : 160;
    vk_screenshot_thumb_h = max_h > 0 ? max_h : 90;
    vk_screenshot_pending = true;
    return true;
}

static const refexport_t vk_ref_export = {
    .name = "vulkan",
    .is_vulkan = true,
    .Init = VK_R_Init,
    .Shutdown = VK_R_Shutdown,
    .BeginRegistration = VK_R_BeginRegistration,
    .PrefetchModels = VK_R_PrefetchModels,
    .PrefetchImages = VK_R_PrefetchImages,
    .RegisterModel = VK_R_RegisterModel,
    .RegisterImage = VK_R_RegisterImage,
    .RegisterRawImage = VK_R_RegisterRawImage,
    .UnregisterImage = VK_R_UnregisterImage,
    .SetSky = VK_R_SetSky,
    .EndRegistration = VK_R_EndRegistration,
    .RenderFrame = VK_R_RenderFrame,
    .LightPoint = VK_R_LightPoint,
    .SetClipRect = VK_R_SetClipRect,
    .ClampScale = VK_R_ClampScale,
    .SetScale = VK_R_SetScale,
    .DrawChar = VK_R_DrawChar,
    .DrawStretchChar = VK_R_DrawStretchChar,
    .DrawStringStretch = VK_R_DrawStringStretch,
    .DrawKFontChar = VK_R_DrawKFontChar,
    .GetPicSize = VK_R_GetPicSize,
    .DrawPic = VK_R_DrawPic,
    .DrawStretchPic = VK_R_DrawStretchPic,
    .DrawStretchSubPic = VK_R_DrawStretchSubPic,
    .DrawStretchRotatePic = VK_R_DrawStretchRotatePic,
    .DrawKeepAspectPic = VK_R_DrawKeepAspectPic,
    .DrawStretchRaw = VK_R_DrawStretchRaw,
    .UpdateRawPic = VK_R_UpdateRawPic,
    .UpdateImageRGBA = VK_R_UpdateImageRGBA,
    .UpdateImageRGBASubRect = VK_R_UpdateImageRGBASubRect,
    .TileClear = VK_R_TileClear,
    .DrawFill8 = VK_R_DrawFill8,
    .DrawFill32 = VK_R_DrawFill32,
    .UI_CompileGeometry = VK_R_UI_CompileGeometry,
    .UI_RenderGeometry = VK_R_UI_RenderGeometry,
    .UI_ReleaseGeometry = VK_R_UI_ReleaseGeometry,
    .UI_DrawGeometry = VK_R_UI_DrawGeometry,
    .UI_DrawRoundedRectSDF = VK_R_UI_DrawRoundedRectSDF,
    .UI_PushLayer = VK_R_UI_PushLayer,
    .UI_CompositeLayer = VK_R_UI_CompositeLayer,
    .UI_PopLayer = VK_R_UI_PopLayer,
    .DrawMenuBlur = VK_R_DrawMenuBlur,
    .Mesh3D_BeginView = VK_R_Mesh3D_BeginView,
    .Mesh3D_Compile = VK_R_Mesh3D_Compile,
    .Mesh3D_DrawCompiled = VK_R_Mesh3D_DrawCompiled,
    .Mesh3D_Release = VK_R_Mesh3D_Release,
    .Mesh3D_DrawImmediate = VK_R_Mesh3D_DrawImmediate,
    .Mesh3D_EndView = VK_R_Mesh3D_EndView,
    .BeginFrame = VK_R_BeginFrame,
    .EndFrame = VK_R_EndFrame,
    .ModeChanged = VK_R_ModeChanged,
    .OnDisplayTopologyChanged = VK_R_OnDisplayTopologyChanged,
    .VideoSync = VK_R_VideoSync,
    .SupportsPerPixelLighting = VK_R_SupportsPerPixelLighting,
    .SupportsDebugLines = VK_R_SupportsDebugLines,
    .GetGLConfig = VK_R_GetGLConfig,
    .GetHardwareInfo = VK_R_GetHardwareInfo,
    .ExpireDebugObjects = VK_R_ExpireDebugObjects,
    .AddDebugText = VK_R_AddDebugText,
    .CaptureThumbnailTGA = VK_R_CaptureThumbnailTGA,
};

const refexport_t *VK_GetRefAPI(void)
{
    return &vk_ref_export;
}
