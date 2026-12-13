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

#include "renderer/load_profiler.h"
#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "system/pthread.h"
#include "system/system.h"

#include <stdio.h>
#include <string.h>

static cvar_t *r_load_perf_log;
static pthread_mutex_t g_load_perf_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_load_perf_lock_init;
static r_load_perf_report_t g_load_cur;
static r_load_perf_report_t g_load_last;

static void load_perf_ensure_lock(void)
{
    if (!g_load_perf_lock_init) {
        pthread_mutex_init(&g_load_perf_lock, NULL);
        g_load_perf_lock_init = true;
    }
}

void R_LoadPerf_Init(void)
{
    load_perf_ensure_lock();
    if (!r_load_perf_log) {
        r_load_perf_log = Cvar_Get("r_load_perf_log", "0", CVAR_ARCHIVE);
    }
}

void R_LoadPerf_BeginMap(const char *map_name, const char *backend)
{
    R_LoadPerf_Init();
    pthread_mutex_lock(&g_load_perf_lock);
    memset(&g_load_cur, 0, sizeof(g_load_cur));
    if (map_name) {
        Q_strlcpy(g_load_cur.map_name, map_name, sizeof(g_load_cur.map_name));
    }
    if (backend) {
        Q_strlcpy(g_load_cur.backend, backend, sizeof(g_load_cur.backend));
    }
    g_load_cur.active = true;
    g_load_cur.begin_us = Sys_Microseconds();
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_FormatJson(const r_load_perf_report_t *r, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }
    if (!r) {
        out[0] = '\0';
        return;
    }
    snprintf(
        out, out_size,
        "FNTECH2_LOAD_PERF_JSON {"
        "\"map\":\"%s\","
        "\"backend\":\"%s\","
        "\"total_ms\":%.3f,"
        "\"stages_ms\":{"
        "\"archive_io\":%.3f,"
        "\"bsp_load\":%.3f,"
        "\"image_decode\":%.3f,"
        "\"mipmap_gen\":%.3f,"
        "\"gpu_upload\":%.3f,"
        "\"model_load\":%.3f,"
        "\"audio_decode\":%.3f,"
        "\"pipeline_warm\":%.3f"
        "},"
        "\"counts\":{"
        "\"archive_io\":%u,"
        "\"bsp_load\":%u,"
        "\"image_decode\":%u,"
        "\"mipmap_gen\":%u,"
        "\"gpu_upload\":%u,"
        "\"model_load\":%u,"
        "\"audio_decode\":%u,"
        "\"pipeline_warm\":%u,"
        "\"vfs_index_hits\":%u,"
        "\"vfs_index_misses\":%u,"
        "\"bsp_cache_hits\":%u,"
        "\"lru_texture_hits\":%u,"
        "\"lru_texture_misses\":%u,"
        "\"bcn_gpu_uploads\":%u,"
        "\"ktx2_loads\":%u,"
        "\"parallel_jobs\":%u"
        "}}",
        r->map_name,
        r->backend,
        (double)r->total_us / 1000.0,
        (double)r->stage_us[LOAD_STAGE_ARCHIVE_IO] / 1000.0,
        (double)r->stage_us[LOAD_STAGE_BSP_LOAD] / 1000.0,
        (double)r->stage_us[LOAD_STAGE_IMAGE_DECODE] / 1000.0,
        (double)r->stage_us[LOAD_STAGE_MIPMAP_GEN] / 1000.0,
        (double)r->stage_us[LOAD_STAGE_GPU_UPLOAD] / 1000.0,
        (double)r->stage_us[LOAD_STAGE_MODEL_LOAD] / 1000.0,
        (double)r->stage_us[LOAD_STAGE_AUDIO_DECODE] / 1000.0,
        (double)r->stage_us[LOAD_STAGE_PIPELINE_WARM] / 1000.0,
        r->stage_calls[LOAD_STAGE_ARCHIVE_IO],
        r->stage_calls[LOAD_STAGE_BSP_LOAD],
        r->stage_calls[LOAD_STAGE_IMAGE_DECODE],
        r->stage_calls[LOAD_STAGE_MIPMAP_GEN],
        r->stage_calls[LOAD_STAGE_GPU_UPLOAD],
        r->stage_calls[LOAD_STAGE_MODEL_LOAD],
        r->stage_calls[LOAD_STAGE_AUDIO_DECODE],
        r->stage_calls[LOAD_STAGE_PIPELINE_WARM],
        r->vfs_index_hits,
        r->vfs_index_misses,
        r->bsp_cache_hits,
        r->lru_texture_hits,
        r->lru_texture_misses,
        r->bcn_gpu_uploads,
        r->ktx2_loads,
        r->parallel_jobs);
}

void R_LoadPerf_EndMap(void)
{
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (!g_load_cur.active) {
        pthread_mutex_unlock(&g_load_perf_lock);
        return;
    }
    uint64_t end_us = Sys_Microseconds();
    g_load_cur.total_us = (end_us >= g_load_cur.begin_us) ? (end_us - g_load_cur.begin_us) : 0;
    g_load_cur.active = false;
    g_load_last = g_load_cur;
    r_load_perf_report_t snap = g_load_last;
    pthread_mutex_unlock(&g_load_perf_lock);

    if (r_load_perf_log && r_load_perf_log->integer) {
        char json_buf[1024];
        R_LoadPerf_FormatJson(&snap, json_buf, sizeof(json_buf));
        Com_Printf("%s\n", json_buf);
    }
}

uint64_t R_LoadPerf_BeginStage(void)
{
    return Sys_Microseconds();
}

void R_LoadPerf_AddStageUsec(r_load_stage_t stage, uint64_t elapsed_us)
{
    if ((unsigned)stage >= LOAD_STAGE_COUNT) {
        return;
    }
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (g_load_cur.active) {
        g_load_cur.stage_us[stage] += elapsed_us;
        g_load_cur.stage_calls[stage]++;
    }
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_EndStage(r_load_stage_t stage, uint64_t start_us)
{
    uint64_t now = Sys_Microseconds();
    uint64_t elapsed = (now >= start_us) ? (now - start_us) : 0;
    R_LoadPerf_AddStageUsec(stage, elapsed);
}

void R_LoadPerf_RecordVfsHit(bool hit)
{
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (g_load_cur.active) {
        if (hit) g_load_cur.vfs_index_hits++;
        else g_load_cur.vfs_index_misses++;
    }
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_RecordBspCacheHit(void)
{
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (g_load_cur.active) {
        g_load_cur.bsp_cache_hits++;
    }
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_RecordLruHit(bool hit)
{
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (g_load_cur.active) {
        if (hit) g_load_cur.lru_texture_hits++;
        else g_load_cur.lru_texture_misses++;
    }
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_RecordBcnUpload(void)
{
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (g_load_cur.active) {
        g_load_cur.bcn_gpu_uploads++;
    }
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_RecordKtx2Load(void)
{
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (g_load_cur.active) {
        g_load_cur.ktx2_loads++;
    }
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_RecordParallelJob(void)
{
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    if (g_load_cur.active) {
        g_load_cur.parallel_jobs++;
    }
    pthread_mutex_unlock(&g_load_perf_lock);
}

void R_LoadPerf_GetLastReport(r_load_perf_report_t *out)
{
    if (!out) {
        return;
    }
    load_perf_ensure_lock();
    pthread_mutex_lock(&g_load_perf_lock);
    *out = g_load_last;
    pthread_mutex_unlock(&g_load_perf_lock);
}
