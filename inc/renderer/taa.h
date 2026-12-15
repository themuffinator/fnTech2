/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-19: Contrast-Adaptive Sharpening upscale (r_resolutionscale_filter 2)
 * and strictly opt-in Halton-jittered TAA / Temporal Upscaling (r_taa 0|1)
 * with camera & mover velocity reprojection, YCoCg neighborhood clamping,
 * disocclusion rejection, and teleport/map-load history resets.
 */

#pragma once

#include "shared/shared.h"
#include "renderer/hw_caps.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_TAA_HALTON_COUNT 16u

typedef struct {
    int   upscale_filter;      /* 0=linear, 1=nearest, 2=CAS sharpening */
    float cas_sharpness;       /* r_resolutionscale_sharpness 0.0..1.0 */
    bool  taa_requested;       /* r_taa 0|1 (strictly opt-in, default 0) */
    bool  taa_effective;       /* active only on Tier 2/3 when requested */
    float taa_sharpness;       /* r_taa_sharpness 0.0..1.0 */
    float jitter_x;            /* sub-pixel offset in [-0.5, 0.5] pixels */
    float jitter_y;            /* sub-pixel offset in [-0.5, 0.5] pixels */
    float jitter_ndc_x;        /* 2 * jitter_x / scene_w */
    float jitter_ndc_y;        /* 2 * jitter_y / scene_h */
    uint32_t frame_index;
    bool  reset_history;       /* true on first frame, teleport, resize, or map load */
} r_taa_frame_params_t;

typedef struct {
    bool     valid;
    vec3_t   prev_vieworg;
    vec3_t   prev_viewangles;
    uint32_t prev_scene_w;
    uint32_t prev_scene_h;
    float    prev_view_proj[16];
    uint32_t frame_index;
    uint32_t reset_count;
} r_taa_history_state_t;

typedef struct {
    bool     active;
    bool     cas_active;
    uint32_t scene_w;
    uint32_t scene_h;
    uint64_t vram_bytes;
    uint32_t resets;
    float    gpu_ms;
} r_taa_stats_t;

/* Lifecycle & cvars */
void R_TAA_RegisterCvars(void);
bool R_TAA_IsEnabled(void);
void R_TAA_ResetHistory(r_taa_history_state_t *st);

/* Clean-room Halton(2, 3) sub-pixel jitter in [-0.5, 0.5] */
float R_TAA_Halton(uint32_t index, uint32_t base);
void  R_TAA_HaltonJitter(uint32_t frame_index, float *out_jx, float *out_jy);

/* Column-major 4x4 projection jitter / unjitter (preserves 2D/HUD crispness) */
void R_TAA_ApplyProjectionJitter(float proj[16], float jitter_ndc_x, float jitter_ndc_y);
void R_TAA_UnjitterProjection(float proj[16], float jitter_ndc_x, float jitter_ndc_y);
void R_TAA_SetActiveJitter(float jitter_ndc_x, float jitter_ndc_y);
void R_TAA_GetActiveJitter(float *out_jx, float *out_jy);
bool R_TAA_ComputeReprojMatrix(const float cur_vp[16], const float prev_vp[16],
                               float out_prev_from_cur[16]);

/* Camera discontinuity / teleport / resize history reset detector */
bool R_TAA_ShouldResetHistory(const r_taa_history_state_t *st,
                              const vec3_t vieworg,
                              const vec3_t viewangles,
                              uint32_t scene_w,
                              uint32_t scene_h);

/* Update per-frame TAA/CAS state & compute reprojection velocity bounds */
void R_TAA_BeginFrame(r_taa_history_state_t *st,
                      r_render_tier_t active_tier,
                      const vec3_t vieworg,
                      const vec3_t viewangles,
                      uint32_t scene_w,
                      uint32_t scene_h,
                      int upscale_filter_mode,
                      r_taa_frame_params_t *out_params);
void R_TAA_BeginFrameEx(r_taa_history_state_t *st,
                        r_render_tier_t active_tier,
                        const vec3_t vieworg,
                        const vec3_t viewangles,
                        uint32_t scene_w,
                        uint32_t scene_h,
                        int upscale_filter_mode,
                        bool track_temporal_reproj,
                        r_taa_frame_params_t *out_params);
void R_TAA_CommitFrame(r_taa_history_state_t *st,
                       const vec3_t vieworg,
                       const vec3_t viewangles,
                       uint32_t scene_w,
                       uint32_t scene_h,
                       const float unjittered_view_proj[16]);

/* Reproject world position via prev_view_proj to screen UV velocity */
bool R_TAA_ProjectVelocity(const vec3_t world_pos,
                           const float cur_vp[16],
                           const float prev_vp[16],
                           float *out_vel_u,
                           float *out_vel_v);

/* Pure RGB <-> YCoCg helpers for unit verification */
void R_TAA_RgbToYCoCg(const vec3_t rgb, vec3_t ycocg);
void R_TAA_YCoCgToRgb(const vec3_t ycocg, vec3_t rgb);

/* Runtime stats & telemetry */
void   R_TAA_SetRuntimeStats(const r_taa_stats_t *stats);
void   R_TAA_GetRuntimeStats(r_taa_stats_t *out);
size_t R_TAA_FormatTelemetryJson(char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
