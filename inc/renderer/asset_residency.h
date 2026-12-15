/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * PERF-13: Unified AssetResidency accounting (listAssetResidency across
 * textures, models, shadows, volumetrics, and audio), progressive texture
 * mip streaming priority & budget queue (r_mipStreaming / r_textureMemoryLimit),
 * and adaptive shadow-map resolution tier hysteresis with 80-90% dual-watermark
 * VRAM auto-budgeting.
 */

#pragma once

#include "shared/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    R_ASSET_CAT_TEXTURES    = 0,
    R_ASSET_CAT_MODELS      = 1,
    R_ASSET_CAT_SHADOWS     = 2,
    R_ASSET_CAT_VOLUMETRICS = 3,
    R_ASSET_CAT_AUDIO       = 4,
    R_ASSET_CAT_COUNT       = 5
} r_asset_category_t;

typedef struct {
    uint64_t ram_bytes;
    uint64_t vram_bytes;
    uint32_t item_count;
    uint32_t eviction_count;
    uint64_t budget_bytes;
} r_asset_cat_stats_t;

typedef struct {
    r_asset_cat_stats_t categories[R_ASSET_CAT_COUNT];
    uint64_t            total_ram_bytes;
    uint64_t            total_vram_bytes;
    uint32_t            total_evictions;
    uint64_t            vram_device_budget_bytes;
    uint64_t            vram_device_usage_bytes;
    float               vram_pressure_pct;
} r_asset_residency_snapshot_t;

#define R_MIP_STREAM_MAX_ENTRIES  4096u
#define R_MIP_ENTRY_CEIL_32BIT    128
#define R_MIP_ENTRY_CEIL_64BIT    256

typedef enum {
    R_MIP_STATE_TAIL_ONLY = 0,
    R_MIP_STATE_STREAMING = 1,
    R_MIP_STATE_FULL_RES  = 2
} r_mip_residency_state_t;

typedef struct {
    bool                    in_use;
    qhandle_t               handle;
    char                    name[MAX_QPATH];
    int                     full_width;
    int                     full_height;
    int                     resident_width;
    int                     resident_height;
    uint32_t                tail_bytes;
    uint32_t                full_bytes;
    r_mip_residency_state_t state;
    uint64_t                last_used_frame;
    uint64_t                demoted_frame;
    float                   priority; /* higher = closer / more urgent */
} r_mip_stream_entry_t;

typedef struct {
    bool     enabled;
    int      entry_ceil_dim;
    uint64_t memory_limit_bytes;
    uint64_t resident_bytes;
    uint32_t tracked_count;
    uint32_t tail_only_count;
    uint32_t full_res_count;
    uint32_t pending_upgrades;
    uint32_t demotion_count;
} r_mip_stream_stats_t;

/* Dual-watermark adaptive shadow VRAM auto-budget state */
typedef struct {
    int      pressure_tier_step; /* 0 = nominal, 1..3 = progressive distant downscale */
    uint32_t frames_in_state;
    float    last_pressure_ratio;
    uint32_t transitions;
    int8_t   last_band;          /* -1 = low (<=80%), 0 = deadband, +1 = high (>=90%) */
} r_shadow_vram_budget_state_t;

/* Lifecycle & cvars */
void R_AssetResidency_RegisterCvars(void);
void R_AssetResidency_Init(void);
void R_AssetResidency_Shutdown(void);

/* Category updates & queries */
void R_AssetResidency_SetCategory(r_asset_category_t cat,
                                  uint64_t ram_bytes,
                                  uint64_t vram_bytes,
                                  uint32_t item_count,
                                  uint32_t eviction_count,
                                  uint64_t budget_bytes);
void R_AssetResidency_SetDeviceVramPressure(uint64_t usage_bytes, uint64_t budget_bytes);
void R_AssetResidency_GetSnapshot(r_asset_residency_snapshot_t *out);
const char *R_AssetResidency_CategoryName(r_asset_category_t cat);
void R_AssetResidency_PrintReport(void);
size_t R_AssetResidency_FormatTelemetryJson(char *buf, size_t buf_size);

/* Progressive texture mip streaming (r_mipStreaming / r_textureMemoryLimit) */
bool     R_MipStream_IsEnabled(void);
int      R_MipStream_EntryCeiling(void);
uint64_t R_MipStream_GetBudgetBytes(void);
void     R_MipStream_Reset(void);
void     R_MipStream_RegisterTexture(qhandle_t handle, const char *name,
                                     int full_w, int full_h,
                                     int resident_w, int resident_h,
                                     uint32_t tail_bytes, uint32_t full_bytes,
                                     bool full_resident);
void     R_MipStream_UnregisterTexture(qhandle_t handle);
void     R_MipStream_Touch(qhandle_t handle, float distance, uint64_t frame_num);
bool     R_MipStream_PopNextUpgrade(uint64_t frame_num, qhandle_t *out_handle,
                                    char *out_name, size_t name_size);
bool     R_MipStream_PopNextUpgradeBudgeted(uint64_t budget_bytes, uint64_t frame_num,
                                            qhandle_t *out_handle,
                                            char *out_name, size_t name_size);
void     R_MipStream_CancelUpgrade(qhandle_t handle);
void     R_MipStream_CancelUpgradeWithBackoff(qhandle_t handle, uint64_t frame_num);
void     R_MipStream_MarkFullResident(qhandle_t handle, uint64_t frame_num);
uint32_t R_MipStream_EnforceBudget(uint64_t budget_bytes, uint64_t frame_num,
                                   qhandle_t *out_demoted, uint32_t max_demoted);
void     R_MipStream_GetStats(r_mip_stream_stats_t *out);

/* Adaptive shadow-map resolution tier + dual-watermark VRAM hysteresis helpers */
int  R_ShadowBudget_SelectAdaptiveTier(float light_radius, float view_dist,
                                       int current_res, uint32_t frames_held,
                                       int min_res, int max_res,
                                       int vram_step_down,
                                       uint32_t *out_next_frames_held);
int  R_ShadowBudget_UpdateVramWatermark(r_shadow_vram_budget_state_t *st,
                                        float vram_usage_ratio,
                                        bool auto_budget_enabled);

#ifdef __cplusplus
}
#endif
