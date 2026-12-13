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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JOBS_MAX_WORKERS                32u
#define JOBS_DEFAULT_QUEUE_CAPACITY     64u
#define JOBS_MIN_QUEUE_CAPACITY         8u
#define JOBS_MAX_QUEUE_CAPACITY         1024u
#define JOBS_DEFAULT_SCRATCH_BYTES      (256u * 1024u)
#define JOBS_MAX_DEPS_PER_LIST          8u
#define JOBS_AGE_PROMOTION_THRESHOLD    4u

typedef enum {
    JOB_PRIORITY_LOW    = 0,
    JOB_PRIORITY_NORMAL = 1,
    JOB_PRIORITY_HIGH   = 2,
    JOB_PRIORITY_COUNT  = 3
} job_priority_t;

typedef enum {
    JOB_SUBMIT_OK              = 0,
    JOB_SUBMIT_QUEUE_FULL      = 1,
    JOB_SUBMIT_INVALID_ARG     = 2,
    JOB_SUBMIT_INVALID_DEP     = 3,
    JOB_SUBMIT_NOT_INITIALIZED = 4,
    JOB_SUBMIT_CANCELLED       = 5
} job_submit_result_t;

typedef struct {
    uint64_t id;
} job_list_handle_t;

#define JOB_LIST_HANDLE_INVALID ((job_list_handle_t){ 0 })

typedef struct {
    volatile long cancelled;
} job_cancel_token_t;

typedef struct {
    uint32_t            worker_index;
    bool                is_inline;
    job_cancel_token_t *cancel;
    uint8_t            *scratch_base;
    size_t              scratch_capacity;
    size_t              scratch_used;
} job_exec_ctx_t;

typedef void (*job_fn_t)(void *user, uint32_t item_index, job_exec_ctx_t *ctx);
typedef void (*job_range_fn_t)(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx);

typedef struct {
    job_fn_t    fn;
    void       *user;
    uint32_t    item_index;
} job_item_desc_t;

typedef struct {
    const char             *name;
    job_priority_t          priority;
    const job_item_desc_t  *items;
    uint32_t                item_count;
    const job_list_handle_t *deps;
    uint32_t                dep_count;
    job_cancel_token_t     *cancel;
} job_list_desc_t;

typedef struct {
    bool        enable;
    bool        deterministic;
    uint32_t    worker_threads;     /* 0 = auto: clamp(hw_cores - 1, 1, 32) */
    uint32_t    queue_capacity;     /* 0 = default 64 */
    uint32_t    item_pool_capacity; /* 0 = queue_capacity * 64 */
    size_t      scratch_bytes;      /* 0 = default 256 KiB */
} job_system_config_t;

typedef struct {
    bool        initialized;
    bool        enabled;
    bool        deterministic;
    uint32_t    hw_cores;
    uint32_t    worker_count;
    uint32_t    queue_capacity;
    uint32_t    item_pool_capacity;
    uint32_t    queued_lists;
    uint32_t    running_workers;
    uint64_t    submitted_lists;
    uint64_t    completed_lists;
    uint64_t    completed_items;
    uint64_t    inline_lists;
    uint64_t    cancelled_items;
    uint64_t    queue_full_rejects;
    uint64_t    invalid_dep_rejects;
    uint64_t    aged_promotions;
} job_stats_t;

/* Cooperative cancellation token helpers */
void Jobs_CancelTokenInit(job_cancel_token_t *token);
void Jobs_CancelTokenRequest(job_cancel_token_t *token);
bool Jobs_CancelTokenIsCancelled(const job_cancel_token_t *token);

/* Per-worker linear scratch arena bump allocation */
void *Jobs_ScratchAlloc(job_exec_ctx_t *ctx, size_t size, size_t alignment);
void  Jobs_ScratchReset(job_exec_ctx_t *ctx);

/* Hardware concurrency helper */
uint32_t Jobs_GetHardwareThreadCount(void);

/* Explicit standalone / test initialization & lifecycle */
bool Jobs_InitEx(const job_system_config_t *cfg);
void Jobs_Shutdown(void);
bool Jobs_IsInitialized(void);
bool Jobs_IsThreaded(void);
uint32_t Jobs_GetWorkerCount(void);

/* Engine integration (cvars + console commands) */
void Jobs_Init(void);
void Jobs_ApplyCvars(void);

/* Bounded list submission, waiting, and parallel-for fan-out */
job_submit_result_t Jobs_SubmitList(const job_list_desc_t *desc, job_list_handle_t *out_handle);
bool                Jobs_WaitList(job_list_handle_t handle);
bool                Jobs_IsListComplete(job_list_handle_t handle);
void                Jobs_WaitAll(void);

bool Jobs_ParallelFor(const char *name,
                      uint32_t count,
                      uint32_t grain,
                      job_priority_t priority,
                      job_range_fn_t fn,
                      void *user,
                      job_cancel_token_t *cancel);

/* Diagnostics & self-test */
void Jobs_GetStats(job_stats_t *out);
bool Jobs_RunSelfTest(char *out_msg, size_t out_size);

#ifdef __cplusplus
}
#endif
