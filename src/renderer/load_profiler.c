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
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static cvar_t *r_load_perf_log;
static pthread_mutex_t g_load_perf_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_load_perf_lock_init;
static r_load_perf_report_t g_load_cur;
static r_load_perf_report_t g_load_last;

/* Lock-free hot-path active flag & atomic counters (zero contention on VFS/job workers
 * and zero mutex overhead when profiling is inactive during gameplay). */
static volatile long     g_lp_active;
static volatile int64_t  g_lp_stage_us[LOAD_STAGE_COUNT];
static volatile long     g_lp_stage_calls[LOAD_STAGE_COUNT];
static volatile long     g_lp_vfs_hits;
static volatile long     g_lp_vfs_misses;
static volatile long     g_lp_bsp_cache_hits;
static volatile long     g_lp_lru_hits;
static volatile long     g_lp_lru_misses;
static volatile long     g_lp_bcn_uploads;
static volatile long     g_lp_ktx2_loads;
static volatile long     g_lp_parallel_jobs;

static inline bool lp_is_active(void)
{
#ifdef _WIN32
#if defined(_MSC_VER)
    return InterlockedCompareExchange(&g_lp_active, 0, 0) != 0;
#else
    return __atomic_load_n(&g_lp_active, __ATOMIC_ACQUIRE) != 0;
#endif
#else
    return __atomic_load_n(&g_lp_active, __ATOMIC_ACQUIRE) != 0;
#endif
}

static inline void lp_set_active(bool active)
{
#ifdef _WIN32
    InterlockedExchange(&g_lp_active, active ? 1 : 0);
#else
    __atomic_store_n(&g_lp_active, active ? 1 : 0, __ATOMIC_RELEASE);
#endif
}

static inline void lp_inc_long(volatile long *p)
{
#ifdef _WIN32
    InterlockedIncrement(p);
#else
    __atomic_fetch_add(p, 1, __ATOMIC_RELAXED);
#endif
}

static inline void lp_add_i64(volatile int64_t *p, int64_t delta)
{
#ifdef _WIN32
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_ARM64) || defined(__aarch64__)
    InterlockedExchangeAdd64((volatile LONGLONG *)p, (LONGLONG)delta);
#else
    LONGLONG oldv;
    do {
        oldv = *p;
    } while (InterlockedCompareExchange64((volatile LONGLONG *)p,
                                          oldv + (LONGLONG)delta, oldv) != oldv);
#endif
#else
    __atomic_fetch_add(p, delta, __ATOMIC_RELAXED);
#endif
}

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
    lp_set_active(false);
    memset(&g_load_cur, 0, sizeof(g_load_cur));
    for (int i = 0; i < LOAD_STAGE_COUNT; i++) {
        g_lp_stage_us[i] = 0;
        g_lp_stage_calls[i] = 0;
    }
    g_lp_vfs_hits = 0;
    g_lp_vfs_misses = 0;
    g_lp_bsp_cache_hits = 0;
    g_lp_lru_hits = 0;
    g_lp_lru_misses = 0;
    g_lp_bcn_uploads = 0;
    g_lp_ktx2_loads = 0;
    g_lp_parallel_jobs = 0;
    if (map_name) {
        Q_strlcpy(g_load_cur.map_name, map_name, sizeof(g_load_cur.map_name));
    }
    if (backend) {
        Q_strlcpy(g_load_cur.backend, backend, sizeof(g_load_cur.backend));
    }
    g_load_cur.active = true;
    g_load_cur.begin_us = Sys_Microseconds();
    lp_set_active(true);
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
        "\"pipeline_warm\":%.3f,"
        "\"map_lights\":%.3f"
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
        "\"map_lights\":%u,"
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
        (double)r->stage_us[LOAD_STAGE_MAP_LIGHTS] / 1000.0,
        r->stage_calls[LOAD_STAGE_ARCHIVE_IO],
        r->stage_calls[LOAD_STAGE_BSP_LOAD],
        r->stage_calls[LOAD_STAGE_IMAGE_DECODE],
        r->stage_calls[LOAD_STAGE_MIPMAP_GEN],
        r->stage_calls[LOAD_STAGE_GPU_UPLOAD],
        r->stage_calls[LOAD_STAGE_MODEL_LOAD],
        r->stage_calls[LOAD_STAGE_AUDIO_DECODE],
        r->stage_calls[LOAD_STAGE_PIPELINE_WARM],
        r->stage_calls[LOAD_STAGE_MAP_LIGHTS],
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
    lp_set_active(false);
    uint64_t end_us = Sys_Microseconds();
    g_load_cur.total_us = (end_us >= g_load_cur.begin_us) ? (end_us - g_load_cur.begin_us) : 0;
    for (int i = 0; i < LOAD_STAGE_COUNT; i++) {
        g_load_cur.stage_us[i] = (uint64_t)g_lp_stage_us[i];
        g_load_cur.stage_calls[i] = (uint32_t)g_lp_stage_calls[i];
    }
    g_load_cur.vfs_index_hits = (uint32_t)g_lp_vfs_hits;
    g_load_cur.vfs_index_misses = (uint32_t)g_lp_vfs_misses;
    g_load_cur.bsp_cache_hits = (uint32_t)g_lp_bsp_cache_hits;
    g_load_cur.lru_texture_hits = (uint32_t)g_lp_lru_hits;
    g_load_cur.lru_texture_misses = (uint32_t)g_lp_lru_misses;
    g_load_cur.bcn_gpu_uploads = (uint32_t)g_lp_bcn_uploads;
    g_load_cur.ktx2_loads = (uint32_t)g_lp_ktx2_loads;
    g_load_cur.parallel_jobs = (uint32_t)g_lp_parallel_jobs;
    g_load_cur.active = false;
    g_load_last = g_load_cur;
    r_load_perf_report_t snap = g_load_last;
    pthread_mutex_unlock(&g_load_perf_lock);

    if (r_load_perf_log && r_load_perf_log->integer) {
        char json_buf[1280];
        R_LoadPerf_FormatJson(&snap, json_buf, sizeof(json_buf));
        Com_Printf("%s\n", json_buf);
    }
}

uint64_t R_LoadPerf_BeginStage(void)
{
    if (!lp_is_active()) {
        return 0;
    }
    return Sys_Microseconds();
}

void R_LoadPerf_AddStageUsec(r_load_stage_t stage, uint64_t elapsed_us)
{
    if ((unsigned)stage >= LOAD_STAGE_COUNT || !lp_is_active()) {
        return;
    }
    lp_add_i64(&g_lp_stage_us[stage], (int64_t)elapsed_us);
    lp_inc_long(&g_lp_stage_calls[stage]);
}

void R_LoadPerf_EndStage(r_load_stage_t stage, uint64_t start_us)
{
    if (start_us == 0 || !lp_is_active()) {
        return;
    }
    uint64_t now = Sys_Microseconds();
    uint64_t elapsed = (now >= start_us) ? (now - start_us) : 0;
    R_LoadPerf_AddStageUsec(stage, elapsed);
}

void R_LoadPerf_RecordVfsHit(bool hit)
{
    if (!lp_is_active()) {
        return;
    }
    lp_inc_long(hit ? &g_lp_vfs_hits : &g_lp_vfs_misses);
}

void R_LoadPerf_RecordBspCacheHit(void)
{
    if (!lp_is_active()) {
        return;
    }
    lp_inc_long(&g_lp_bsp_cache_hits);
}

void R_LoadPerf_RecordLruHit(bool hit)
{
    if (!lp_is_active()) {
        return;
    }
    lp_inc_long(hit ? &g_lp_lru_hits : &g_lp_lru_misses);
}

void R_LoadPerf_RecordBcnUpload(void)
{
    if (!lp_is_active()) {
        return;
    }
    lp_inc_long(&g_lp_bcn_uploads);
}

void R_LoadPerf_RecordKtx2Load(void)
{
    if (!lp_is_active()) {
        return;
    }
    lp_inc_long(&g_lp_ktx2_loads);
}

void R_LoadPerf_RecordParallelJob(void)
{
    if (!lp_is_active()) {
        return;
    }
    lp_inc_long(&g_lp_parallel_jobs);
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
