/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/mem_budget.h"
#include "system/system.h"

#define MEM_MIB(n) ((uint64_t)(n) * 1024ULL * 1024ULL)

static cvar_t   *r_max_texture_size;
static cvar_t   *r_mem_budget_test_mb;
static uint64_t  g_vram_budget_bytes;
static uint64_t  g_vram_usage_bytes;
static int       g_oom_fallback_count;
static bool      g_warned_oom;

static int clamp_pow2_tex_dim(int dim)
{
    if (dim <= 0)
        return 0;
    if (dim < 64)
        return 64;
    if (dim > 8192)
        return 8192;
    int p = 64;
    while ((p << 1) <= dim && p < 8192)
        p <<= 1;
    return p;
}

com_mem_pressure_t Com_MemBudget_Evaluate(bool is_32bit,
                                          uint64_t avail_va_bytes,
                                          uint64_t vram_budget_bytes,
                                          uint64_t vram_usage_bytes,
                                          int oom_escalations,
                                          int explicit_max_tex_dim,
                                          int *out_picmip_bias,
                                          int *out_max_tex_dim)
{
    com_mem_pressure_t pressure = MEM_PRESSURE_NORMAL;

    // Evaluate 32-bit process virtual address headroom.
    if (is_32bit && avail_va_bytes > 0) {
        if (avail_va_bytes < MEM_MIB(384))
            pressure = MEM_PRESSURE_CRITICAL;
        else if (avail_va_bytes < MEM_MIB(768))
            pressure = max(pressure, MEM_PRESSURE_ELEVATED);
    }

    // Evaluate GPU VRAM headroom when plausibly reported (>= 64 MiB; ignores
    // tiny synthetic/software Mesa reports such as llvmpipe's 22 MiB dummy value).
    if (vram_budget_bytes >= MEM_MIB(64)) {
        uint64_t headroom = (vram_budget_bytes > vram_usage_bytes)
            ? (vram_budget_bytes - vram_usage_bytes) : 0;
        uint64_t usage_pct = (vram_usage_bytes * 100ULL) / vram_budget_bytes;
        if (headroom < MEM_MIB(128) || usage_pct >= 92ULL)
            pressure = MEM_PRESSURE_CRITICAL;
        else if (headroom < MEM_MIB(256) || usage_pct >= 80ULL)
            pressure = max(pressure, MEM_PRESSURE_ELEVATED);
    }

    // Escalate cleanly if allocations already hit OOM fallbacks in this session.
    if (oom_escalations >= 2)
        pressure = MEM_PRESSURE_CRITICAL;
    else if (oom_escalations >= 1)
        pressure = max(pressure, MEM_PRESSURE_ELEVATED);

    int bias = 0;
    int cap = is_32bit ? 2048 : 4096;

    if (pressure == MEM_PRESSURE_ELEVATED) {
        bias = 1;
        cap = 1024;
    } else if (pressure == MEM_PRESSURE_CRITICAL) {
        bias = 2;
        cap = 512;
    }

    int user_cap = clamp_pow2_tex_dim(explicit_max_tex_dim);
    if (user_cap > 0 && user_cap < cap)
        cap = user_cap;

    if (out_picmip_bias)
        *out_picmip_bias = bias;
    if (out_max_tex_dim)
        *out_max_tex_dim = cap;

    return pressure;
}

void Com_MemBudget_UpdateGPU(uint64_t vram_budget_bytes, uint64_t vram_usage_bytes)
{
    g_vram_budget_bytes = vram_budget_bytes;
    g_vram_usage_bytes = vram_usage_bytes;
}

void Com_MemBudget_NoteOOMFallback(const char *subsystem)
{
    g_oom_fallback_count++;
    if (!g_warned_oom) {
        g_warned_oom = true;
        Com_WPrintf("Memory/VRAM pressure fallback triggered in %s; escalating texture mip-bias & cache trimming.\n",
                    subsystem ? subsystem : "renderer");
    }
}

void Com_MemBudget_ResetSession(void)
{
    g_oom_fallback_count = 0;
    g_warned_oom = false;
}

void Com_MemBudget_GetSnapshot(com_mem_budget_snapshot_t *out_snapshot)
{
    if (!out_snapshot)
        return;

    memset(out_snapshot, 0, sizeof(*out_snapshot));
    out_snapshot->is_32bit = (sizeof(void *) == 4);

    uint64_t avail_va = 0, total_va = 0;
    Sys_GetProcessAvailableVirtualBytes(&avail_va, &total_va);

    uint64_t vram_budget = g_vram_budget_bytes;
    uint64_t vram_usage  = g_vram_usage_bytes;

    // Synthetic low-memory / low-VRAM stress override for qualification probes.
    if (r_mem_budget_test_mb && r_mem_budget_test_mb->integer > 0) {
        uint64_t syn = MEM_MIB((uint64_t)r_mem_budget_test_mb->integer);
        if (avail_va == 0 || syn < avail_va)
            avail_va = syn;
        vram_budget = syn;
        vram_usage  = (syn * 85ULL) / 100ULL;
    }

    int user_cap = r_max_texture_size ? r_max_texture_size->integer : 0;
    int bias = 0, max_dim = 4096;
    com_mem_pressure_t p = Com_MemBudget_Evaluate(
        out_snapshot->is_32bit, avail_va, vram_budget, vram_usage,
        g_oom_fallback_count, user_cap, &bias, &max_dim);

    out_snapshot->avail_va_bytes     = avail_va;
    out_snapshot->total_va_bytes     = total_va;
    out_snapshot->vram_budget_bytes  = vram_budget;
    out_snapshot->vram_usage_bytes   = vram_usage;
    out_snapshot->pressure           = p;
    out_snapshot->auto_picmip_bias   = bias;
    out_snapshot->max_texture_dim    = max_dim;
    out_snapshot->oom_fallback_count = g_oom_fallback_count;
}

com_mem_pressure_t Com_MemBudget_GetLiveState(int *out_picmip_bias, int *out_max_tex_dim)
{
    com_mem_budget_snapshot_t snap;
    Com_MemBudget_GetSnapshot(&snap);
    if (out_picmip_bias)
        *out_picmip_bias = snap.auto_picmip_bias;
    if (out_max_tex_dim)
        *out_max_tex_dim = snap.max_texture_dim;
    return snap.pressure;
}

static const char *pressure_name(com_mem_pressure_t p)
{
    switch (p) {
    case MEM_PRESSURE_ELEVATED: return "elevated";
    case MEM_PRESSURE_CRITICAL: return "critical";
    default:                    return "normal";
    }
}

static void Com_MemBudget_f(void)
{
    com_mem_budget_snapshot_t snap;
    Com_MemBudget_GetSnapshot(&snap);
    Com_Printf("Memory budget (%s, pressure=%s):\n",
               snap.is_32bit ? "32-bit" : "64-bit",
               pressure_name(snap.pressure));
    Com_Printf("  Process VA:  %llu MiB free / %llu MiB total\n",
               (unsigned long long)(snap.avail_va_bytes / MEM_MIB(1)),
               (unsigned long long)(snap.total_va_bytes / MEM_MIB(1)));
    if (snap.vram_budget_bytes > 0) {
        Com_Printf("  GPU VRAM:    %llu MiB used / %llu MiB budget\n",
                   (unsigned long long)(snap.vram_usage_bytes / MEM_MIB(1)),
                   (unsigned long long)(snap.vram_budget_bytes / MEM_MIB(1)));
    } else {
        Com_Printf("  GPU VRAM:    not reported by active backend\n");
    }
    Com_Printf("  Policy:      auto_picmip_bias=+%d, max_texture_dim=%d, oom_fallbacks=%d\n",
               snap.auto_picmip_bias, snap.max_texture_dim, snap.oom_fallback_count);
}

void Com_MemBudget_Init(void)
{
    r_max_texture_size = Cvar_Get("r_max_texture_size", "0", CVAR_ARCHIVE | CVAR_FILES);
    r_mem_budget_test_mb = Cvar_Get("r_mem_budget_test_mb", "0", 0);
    Cmd_AddCommand("mem_budget", Com_MemBudget_f);
}
