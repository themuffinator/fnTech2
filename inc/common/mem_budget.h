/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MEM_PRESSURE_NORMAL = 0,
    MEM_PRESSURE_ELEVATED = 1,
    MEM_PRESSURE_CRITICAL = 2,
} com_mem_pressure_t;

typedef struct {
    bool               is_32bit;
    uint64_t           avail_va_bytes;
    uint64_t           total_va_bytes;
    uint64_t           vram_budget_bytes;
    uint64_t           vram_usage_bytes;
    com_mem_pressure_t pressure;
    int                auto_picmip_bias;
    int                max_texture_dim;
    int                oom_fallback_count;
} com_mem_budget_snapshot_t;

void Com_MemBudget_Init(void);
void Com_MemBudget_ResetSession(void);
void Com_MemBudget_UpdateGPU(uint64_t vram_budget_bytes, uint64_t vram_usage_bytes);
void Com_MemBudget_NoteOOMFallback(const char *subsystem);

// Pure policy evaluator for deterministic unit testing and live evaluation.
com_mem_pressure_t Com_MemBudget_Evaluate(bool is_32bit,
                                          uint64_t avail_va_bytes,
                                          uint64_t vram_budget_bytes,
                                          uint64_t vram_usage_bytes,
                                          int oom_escalations,
                                          int explicit_max_tex_dim,
                                          int *out_picmip_bias,
                                          int *out_max_tex_dim);

com_mem_pressure_t Com_MemBudget_GetLiveState(int *out_picmip_bias, int *out_max_tex_dim);
void Com_MemBudget_GetSnapshot(com_mem_budget_snapshot_t *out_snapshot);

#ifdef __cplusplus
}
#endif
