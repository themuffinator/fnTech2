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
#include "common/bsp.h"
#include "refresh/refresh.h"
#include "renderer/hw_caps.h"
#include "renderer/map_lights.h"
#include "renderer/presentation_fx.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * REND-12: Scalable Volumetric Lighting & Volumetric Fog
 *
 * Clean-room dual-tier shared frontend:
 *  - Mode 0: Off (zero GPU allocations, byte-identical rollback, legacy fog)
 *  - Mode 1: Tier 1 analytical raymarch (GL 3.2/3.3 / GLES 3.0 / low-VRAM;
 *            half-res LRU-pooled RGBA16F scatter target, 6-plane frustum clip,
 *            8-16 jittered steps, bilateral 3x3 upsample)
 *  - Mode 2: Tier 2/3 compute 3D froxel volume (Low..Ultra quality ladder,
 *            temporal jittered reprojection, Beer-Lambert segment integration,
 *            bilateral opaque composite, direct 3D transparent/particle lookup)
 * ========================================================================= */

#define R_VOL_MAX_LOCAL_VOLUMES     16
#define R_VOL_LRU_POOL_CAPACITY     4
#define R_VOL_NEAR_RAMP_DIST        48.0f
#define R_VOL_QUALITY_COUNT         4

typedef enum {
    R_VOL_MODE_OFF       = 0,
    R_VOL_MODE_RAYMARCH  = 1,
    R_VOL_MODE_FROXELS   = 2,
} r_vol_mode_t;

typedef enum {
    R_VOL_QUALITY_LOW    = 0,   /* 80  x 45 x 48  */
    R_VOL_QUALITY_MEDIUM = 1,   /* 120 x 68 x 64  */
    R_VOL_QUALITY_HIGH   = 2,   /* 160 x 90 x 96  */
    R_VOL_QUALITY_ULTRA  = 3,   /* 160 x 90 x 128 */
} r_vol_quality_t;

typedef enum {
    R_VOL_DEBUG_OFF        = 0,
    R_VOL_DEBUG_SHADOWED   = 1, /* isolated shadowed scatter */
    R_VOL_DEBUG_UNSHADOWED = 2, /* unshadowed reference for leak check (debug1 <= debug2) */
} r_vol_debug_t;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t raymarch_steps;
    const char *label;
} r_vol_grid_spec_t;

/* Oriented local fog volume parsed from BSP entitystring (func_fog/fog_volume) */
typedef struct {
    vec3_t   center;
    float    bounding_radius;
    vec3_t   half_extents;
    float    edge_feather;      /* [0.05..1.0] fraction of half-extent feathered */
    vec3_t   axis[3];           /* orthonormal local OBB axes */
    vec3_t   color;             /* RGB scatter tint */
    float    density;           /* sigma_t extinction */
    float    anisotropy;        /* -2.0f = inherit global g */
    bool     absorbing_dark;    /* dark/black absorbing fog excluded from scatter glow */
} r_vol_local_volume_t;

/* std140 GPU-ready oriented local fog volume (6 vec4s = 96 bytes) */
typedef struct {
    vec4_t   center_radius;     /* xyz = center, w = bounding_radius */
    vec4_t   half_extents_pad;  /* xyz = half_extents, w = edge_feather */
    vec4_t   axis_x_density;    /* xyz = axis[0], w = density */
    vec4_t   axis_y_flags;      /* xyz = axis[1], w = absorbing_dark (0/1) */
    vec4_t   axis_z_aniso;      /* xyz = axis[2], w = anisotropy override (-2 = global) */
    vec4_t   color_scatter;     /* rgb = color, w = scatter_scale (0 for dark fog) */
} r_vol_local_volume_gpu_t;

/* Shared std140 volumetric UBO payload used identically by OpenGL and Vulkan.
 * Reconstructs world space from camera basis + linear view depth (API-neutral,
 * parameterized solely by uv_y_sign = +1.0 in GL and -1.0 in VK). */
typedef struct {
    vec4_t   grid_dims;         /* x=W, y=H, z=D, w=frame_index */
    vec4_t   depth_params;      /* x=vol_near, y=vol_far, z=log_scale, w=log_bias */
    vec4_t   view_origin;       /* xyz=vieworg, w=time_sec */
    vec4_t   view_forward;      /* xyz=forward, w=near_ramp_dist (48.0) */
    vec4_t   view_right;        /* xyz=right, w=tan_half_fov_x */
    vec4_t   view_up;           /* xyz=up, w=tan_half_fov_y */
    vec4_t   prev_origin;       /* xyz=prev_vieworg, w=uv_y_sign (+1 GL, -1 VK) */
    vec4_t   prev_forward;      /* xyz=prev_forward, w=temporal_weight (0 = reset/off) */
    vec4_t   prev_right;        /* xyz=prev_right, w=prev_tan_half_fov_x */
    vec4_t   prev_up;           /* xyz=prev_up, w=prev_tan_half_fov_y */
    vec4_t   jitter_params;     /* xyz=Halton 3D jitter [0..1), w=temporal_enabled (0/1) */
    vec4_t   media_global;      /* rgb=global haze color, w=global density */
    vec4_t   media_height;      /* rgb=height fog start color, w=height base density */
    vec4_t   media_height2;     /* x=start_dist (base_z), y=falloff, z=noise_strength, w=noise_scale */
    vec4_t   media_height_end;  /* rgb=height fog end color, w=end_dist */
    vec4_t   map_fog_params;    /* x=replace_active (0/1), y=map_global_sigma_t, z=sky_factor, w=map_fog_enabled (0/1) */
    vec4_t   media_underwater;  /* rgb=underwater scatter/tint, w=underwater blend */
    vec4_t   media_underwater2; /* x=uw_density, y=liquid_type (0..3), z=intensity, w=anisotropy g */
    vec4_t   sun_dir_int;       /* xyz=sun_dir (toward ground), w=sun_vol_intensity */
    vec4_t   sun_color_active;  /* rgb=sun_color, w=sun_active (0/1) */
    vec4_t   sky_ambient_pad;   /* rgb=sky_ambient, w=sky_ambient_scatter */
    vec4_t   limits_debug;      /* x=light_limit, y=fill_limit, z=total_limit, w=debug_mode (0..2) */
    vec4_t   counts_params;     /* x=max_lights, y=local_vol_count, z=raymarch_steps, w=effective_mode */
    vec4_t   viewport_depth;    /* x=scene_w, y=scene_h, z=scene_z_near, w=scene_z_far */
    r_vol_local_volume_gpu_t volumes[R_VOL_MAX_LOCAL_VOLUMES];
} r_volumetric_ubo_t;

_Static_assert((sizeof(r_volumetric_ubo_t) % 16) == 0,
               "r_volumetric_ubo_t must be 16-byte std140 aligned");
_Static_assert(sizeof(r_volumetric_ubo_t) <= 16384,
               "r_volumetric_ubo_t must fit within Vulkan 1.0 16 KiB UBO minimum");

/* Lightweight LRU viewport pool for Tier 1 half-res scatter targets (prevents
 * per-frame allocations across mirrors, subviews, and dynamic resolution). */
typedef struct {
    uint32_t width;
    uint32_t height;
    uint64_t last_used_frame;
    bool     occupied;
} r_vol_lru_slot_t;

typedef struct {
    r_vol_lru_slot_t slots[R_VOL_LRU_POOL_CAPACITY];
    uint64_t         frame_counter;
    uint64_t         allocations;
    uint64_t         hits;
    uint64_t         evictions;
} r_vol_lru_pool_t;

/* Per-frame runtime telemetry for r_volumetric_report, gfxinfo, & PERF-01 JSON */
typedef struct {
    int      requested_mode;
    int      effective_mode;
    int      quality;
    int      debug_mode;
    uint32_t grid_w;
    uint32_t grid_h;
    uint32_t grid_d;
    uint32_t raymarch_steps;
    uint32_t local_volumes;
    bool     temporal_active;
    bool     sun_active;
    bool     underwater_active;
    bool     fog_replace_active;
    uint32_t lru_slots_used;
    uint64_t lru_allocations;
    uint64_t lru_hits;
    uint64_t lru_evictions;
    uint64_t vram_bytes;
} r_volumetric_telemetry_t;

/* Lifecycle & Cvars */
void R_Volumetrics_RegisterCvars(void);
void R_Volumetrics_Init(void);
void R_Volumetrics_Shutdown(void);
void R_Volumetrics_ResetHistory(void);
void R_Volumetrics_BuildForBsp(const bsp_t *bsp, const char *map_name);

/* Pure query helpers */
r_vol_mode_t      R_Volumetrics_GetRequestedMode(void);
r_vol_mode_t      R_Volumetrics_ResolveEffectiveMode(bool compute_3d_supported);
r_vol_quality_t   R_Volumetrics_GetQuality(void);
r_vol_debug_t     R_Volumetrics_GetDebugMode(void);
r_vol_grid_spec_t R_Volumetrics_GetGridSpec(r_vol_quality_t quality);
bool              R_Volumetrics_IsEnabled(void);
bool              R_Volumetrics_ReplacesMapFog(void);
void              R_Volumetrics_SetFrameContext(bool linear_pipeline, bool map_fog_enabled);
const char       *R_Volumetrics_ModeName(r_vol_mode_t mode);

/* Entity parser (exported for unit tests) */
uint32_t R_Volumetrics_ParseEntities(const char *entitystring,
                                     r_vol_local_volume_t *out_volumes,
                                     uint32_t max_volumes);

/* Build per-frame UBO & update temporal camera history */
bool R_Volumetrics_BuildFrameUniforms(const refdef_t *fd,
                                      const r_map_lighting_info_t *ml_info,
                                      const r_underwater_state_t *uw_state,
                                      uint32_t scene_w, uint32_t scene_h,
                                      float scene_z_near, float scene_z_far,
                                      float uv_y_sign,
                                      bool compute_3d_supported,
                                      r_volumetric_ubo_t *out_ubo);

/* Telemetry & reporting */
void R_Volumetrics_UpdateBackendStats(const r_vol_lru_pool_t *lru_pool,
                                      uint64_t vram_bytes);
const r_volumetric_telemetry_t *R_Volumetrics_GetTelemetry(void);
void R_Volumetrics_PrintReport(const char *backend_name);

/* Portable Tier 1 LRU viewport pool */
void R_Vol_LruPool_Reset(r_vol_lru_pool_t *pool);
int  R_Vol_LruPool_Acquire(r_vol_lru_pool_t *pool, uint32_t width, uint32_t height,
                           bool *out_allocated);

/* Shared clean-room radiometry & geometry math (unit-tested & matched in GLSL) */
float R_Vol_NearRamp(float dist);
float R_Vol_SoftCeiling(float value, float limit);
void  R_Vol_SoftCeilingRGB(const vec3_t in_rgb, float limit, vec3_t out_rgb);
float R_Vol_MultiScatterTransmittance(float optical_depth);
float R_Vol_HenyeyGreenstein(float cos_theta, float g);
void  R_Vol_BeerLambertSegment(const vec3_t scatter_rgb, float sigma_t, float ds,
                               vec3_t out_inscattered, float *out_transmittance);
float R_Vol_SliceDepth(float slice_norm, float z_near, float z_far);
float R_Vol_DepthToSlice(float linear_depth, float z_near, float z_far);
bool  R_Vol_ClipRayToFrustum6(const vec3_t ray_origin, const vec3_t ray_dir,
                              float t_min, float t_max,
                              const vec4_t planes[6],
                              float *out_t0, float *out_t1);

#ifdef __cplusplus
}
#endif
