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
 * Opt-in map/asset load-stage profiler (PERF-11).
 * Controlled by cvar `r_load_perf_log` (0 = off, 1 = emit FNTECH2_LOAD_PERF_JSON).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LOAD_STAGE_ARCHIVE_IO       = 0,
    LOAD_STAGE_BSP_LOAD         = 1,
    LOAD_STAGE_IMAGE_DECODE     = 2,
    LOAD_STAGE_MIPMAP_GEN       = 3,
    LOAD_STAGE_GPU_UPLOAD       = 4,
    LOAD_STAGE_MODEL_LOAD       = 5,
    LOAD_STAGE_AUDIO_DECODE     = 6,
    LOAD_STAGE_PIPELINE_WARM    = 7,
    LOAD_STAGE_MAP_LIGHTS       = 8,
    LOAD_STAGE_COUNT            = 9
} r_load_stage_t;

typedef struct {
    char        map_name[64];
    char        backend[16];
    bool        active;
    uint64_t    begin_us;
    uint64_t    total_us;
    uint64_t    stage_us[LOAD_STAGE_COUNT];
    uint32_t    stage_calls[LOAD_STAGE_COUNT];
    uint32_t    vfs_index_hits;
    uint32_t    vfs_index_misses;
    uint32_t    bsp_cache_hits;
    uint32_t    lru_texture_hits;
    uint32_t    lru_texture_misses;
    uint32_t    bcn_gpu_uploads;
    uint32_t    ktx2_loads;
    uint32_t    parallel_jobs;
} r_load_perf_report_t;

void R_LoadPerf_Init(void);
void R_LoadPerf_BeginMap(const char *map_name, const char *backend);
void R_LoadPerf_EndMap(void);

uint64_t R_LoadPerf_BeginStage(void);
void     R_LoadPerf_EndStage(r_load_stage_t stage, uint64_t start_us);
void     R_LoadPerf_AddStageUsec(r_load_stage_t stage, uint64_t elapsed_us);

void R_LoadPerf_RecordVfsHit(bool hit);
void R_LoadPerf_RecordBspCacheHit(void);
void R_LoadPerf_RecordLruHit(bool hit);
void R_LoadPerf_RecordBcnUpload(void);
void R_LoadPerf_RecordKtx2Load(void);
void R_LoadPerf_RecordParallelJob(void);

void R_LoadPerf_GetLastReport(r_load_perf_report_t *out);
void R_LoadPerf_FormatJson(const r_load_perf_report_t *r, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif
