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
 * Portable bounded parallel job system (PERF-12).
 *
 * Clean-room GPL-2.0-or-later implementation featuring:
 *  - Pre-reserved list, job-item, and dependency storage (zero hot-path malloc)
 *  - Explicit retryable JOB_SUBMIT_QUEUE_FULL saturation (never drops work)
 *  - Chronological-only DAG list dependencies (cycles unrepresentable)
 *  - Three priorities with starvation-preventing priority aging
 *  - Pure condition-variable blocking waits (zero busy-spin)
 *  - Cooperative cancellation tokens & per-worker linear scratch arenas
 *  - Exact inline deterministic execution when disabled or deterministic=1
 *  - Verified quiescence on shutdown (initialized=0 queued=0 running=0)
 */

#include "common/jobs.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#endif

#include "system/pthread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <intrin.h>
#else
#include <unistd.h>
#endif

#ifndef _WIN32
#define jobs_cond_broadcast(c) pthread_cond_broadcast(c)
#else
static inline int jobs_cond_broadcast(pthread_cond_t *cond)
{
    WakeAllConditionVariable(&cond->cond);
    return 0;
}
#endif

static inline long jobs_atomic_load_long(const volatile long *p)
{
#ifdef _WIN32
#if defined(_MSC_VER)
    long v = *p;
    _ReadBarrier();
    return v;
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

static inline void jobs_atomic_store_long(volatile long *p, long v)
{
#ifdef _WIN32
    InterlockedExchange((volatile LONG *)p, (LONG)v);
#else
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#endif
}

void Jobs_CancelTokenInit(job_cancel_token_t *token)
{
    if (!token) {
        return;
    }
    jobs_atomic_store_long(&token->cancelled, 0);
}

void Jobs_CancelTokenRequest(job_cancel_token_t *token)
{
    if (!token) {
        return;
    }
    jobs_atomic_store_long(&token->cancelled, 1);
}

bool Jobs_CancelTokenIsCancelled(const job_cancel_token_t *token)
{
    if (!token) {
        return false;
    }
    return jobs_atomic_load_long(&token->cancelled) != 0;
}

void *Jobs_ScratchAlloc(job_exec_ctx_t *ctx, size_t size, size_t alignment)
{
    if (!ctx || !ctx->scratch_base || size == 0) {
        return NULL;
    }
    if (alignment == 0) {
        alignment = 16;
    }
    if ((alignment & (alignment - 1u)) != 0) {
        return NULL;
    }
    if (ctx->scratch_used > ctx->scratch_capacity) {
        return NULL;
    }
    /* malloc need not align the arena itself to the requested boundary. */
    uint8_t *next = ctx->scratch_base + ctx->scratch_used;
    size_t padding = (0u - (uintptr_t)next) & (alignment - 1u);
    size_t remaining = ctx->scratch_capacity - ctx->scratch_used;
    if (padding > remaining || size > remaining - padding) {
        return NULL;
    }
    ctx->scratch_used += padding + size;
    return next + padding;
}

void Jobs_ScratchReset(job_exec_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    ctx->scratch_used = 0;
}

uint32_t Jobs_GetHardwareThreadCount(void)
{
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uint32_t n = (uint32_t)si.dwNumberOfProcessors;
    return n > 0 ? n : 1u;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n > 0) ? (uint32_t)n : 1u;
#endif
}

typedef enum {
    JOB_SLOT_FREE      = 0,
    JOB_SLOT_QUEUED    = 1,
    JOB_SLOT_RUNNING   = 2,
    JOB_SLOT_COMPLETED = 3
} job_slot_state_t;

typedef struct {
    uint64_t            id;
    job_slot_state_t    state;
    char                name[32];
    job_priority_t      base_priority;
    uint32_t            age;
    uint32_t            item_offset;
    uint32_t            item_count;
    uint32_t            next_item;
    uint32_t            completed_items;
    uint32_t            in_flight_items;
    uint64_t            dep_ids[JOBS_MAX_DEPS_PER_LIST];
    uint32_t            dep_count;
    uint32_t            deps_remaining;
    job_cancel_token_t *cancel;
} job_list_slot_t;

typedef struct {
    uint32_t    worker_index;
    pthread_t   thread;
    uint8_t    *scratch;
    size_t      scratch_capacity;
    bool        started;
} job_worker_t;

typedef struct {
    bool                initialized;
    bool                shutting_down;
    bool                enabled;
    bool                deterministic;
    uint32_t            hw_cores;
    uint32_t            worker_count;
    uint32_t            queue_capacity;
    uint32_t            item_pool_capacity;
    size_t              scratch_bytes;

    pthread_mutex_t     lock;
    pthread_cond_t      work_cond;
    pthread_cond_t      done_cond;

    job_list_slot_t    *slots;
    job_item_desc_t    *item_pool;

    job_worker_t        workers[JOBS_MAX_WORKERS];
    uint8_t            *inline_scratch;

    uint64_t            next_list_id;
    uint32_t            active_lists; /* QUEUED or RUNNING */
    uint32_t            pending_dep_lists; /* QUEUED lists with dep_count > 0 */
    uint32_t            running_workers;
    uint32_t            inline_active; /* inline SubmitList / ParallelFor calls in flight */
    uint64_t            active_slot_mask; /* fast bitset when queue_capacity <= 64 */
    bool                inline_scratch_in_use;

    uint64_t            submitted_lists;
    uint64_t            completed_lists;
    uint64_t            completed_items;
    uint64_t            inline_lists;
    uint64_t            cancelled_items;
    uint64_t            queue_full_rejects;
    uint64_t            invalid_dep_rejects;
    uint64_t            aged_promotions;
} job_system_state_t;

static job_system_state_t g_jobs;

/* A synchronous fan-out from inside a job must never wait for another worker.
   The caller may already hold the last worker or the shared inline arena. */
#ifdef _MSC_VER
static __declspec(thread) job_exec_ctx_t *jobs_current_ctx;
#else
static _Thread_local job_exec_ctx_t *jobs_current_ctx;
#endif

static inline void jobs_call_item(const job_item_desc_t *item, job_exec_ctx_t *ctx)
{
    job_exec_ctx_t *parent = jobs_current_ctx;
    jobs_current_ctx = ctx;
    item->fn(item->user, item->item_index, ctx);
    jobs_current_ctx = parent;
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *jobs_enable;
static cvar_t *jobs_deterministic;
static cvar_t *jobs_threads;
static cvar_t *jobs_queue_capacity;
static bool    g_jobs_cmds_registered;
#endif

static uint32_t jobs_clamp_u32(uint32_t v, uint32_t lo, uint32_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline uint32_t jobs_ctz64(uint64_t v)
{
#if defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_ctzll(v);
#elif defined(_MSC_VER) && defined(_M_X64)
    unsigned long idx = 0;
    _BitScanForward64(&idx, v);
    return (uint32_t)idx;
#elif defined(_MSC_VER)
    unsigned long idx = 0;
    if ((uint32_t)v != 0u) {
        _BitScanForward(&idx, (uint32_t)v);
        return (uint32_t)idx;
    }
    _BitScanForward(&idx, (uint32_t)(v >> 32));
    return 32u + (uint32_t)idx;
#else
    uint32_t idx = 0;
    while ((v & 1ULL) == 0ULL) {
        v >>= 1;
        idx++;
    }
    return idx;
#endif
}

static bool jobs_is_id_complete_locked(uint64_t id)
{
    if (id == 0 || id >= g_jobs.next_list_id) {
        return false;
    }
    if (g_jobs.active_lists == 0) {
        return true;
    }
    if (g_jobs.queue_capacity <= 64u) {
        uint64_t mask = g_jobs.active_slot_mask;
        while (mask) {
            uint32_t i = jobs_ctz64(mask);
            mask &= mask - 1ULL;
            if (g_jobs.slots[i].id == id) {
                return false;
            }
        }
        return true;
    }
    for (uint32_t i = 0; i < g_jobs.queue_capacity; i++) {
        const job_list_slot_t *s = &g_jobs.slots[i];
        if (s->id == id && (s->state == JOB_SLOT_QUEUED || s->state == JOB_SLOT_RUNNING)) {
            return false;
        }
    }
    return true;
}

static job_list_slot_t *jobs_find_slot_by_id_locked(uint64_t id, uint32_t *out_slot_idx)
{
    if (g_jobs.active_lists == 0) {
        return NULL;
    }
    if (g_jobs.queue_capacity <= 64u) {
        uint64_t mask = g_jobs.active_slot_mask;
        while (mask) {
            uint32_t i = jobs_ctz64(mask);
            mask &= mask - 1ULL;
            if (g_jobs.slots[i].id == id) {
                if (out_slot_idx) *out_slot_idx = i;
                return &g_jobs.slots[i];
            }
        }
        return NULL;
    }
    for (uint32_t i = 0; i < g_jobs.queue_capacity; i++) {
        job_list_slot_t *s = &g_jobs.slots[i];
        if (s->id == id && (s->state == JOB_SLOT_QUEUED || s->state == JOB_SLOT_RUNNING)) {
            if (out_slot_idx) *out_slot_idx = i;
            return s;
        }
    }
    return NULL;
}

static void jobs_release_slot_items_locked(job_list_slot_t *slot);
static void jobs_pool_free_locked(uint32_t offset, uint32_t count);

static void jobs_complete_slot_locked(job_list_slot_t *slot, uint32_t slot_idx)
{
    const uint64_t completed_id = slot->id;

    if (slot->state == JOB_SLOT_QUEUED && slot->dep_count > 0 && g_jobs.pending_dep_lists > 0) {
        g_jobs.pending_dep_lists--;
    }
    slot->state = JOB_SLOT_COMPLETED;
    if (g_jobs.active_lists > 0) {
        g_jobs.active_lists--;
    }
    if (g_jobs.queue_capacity <= 64u && slot_idx < 64u) {
        g_jobs.active_slot_mask &= ~(1ULL << slot_idx);
    }
    g_jobs.completed_lists++;
    jobs_pool_free_locked(slot->item_offset, slot->item_count);
    jobs_release_slot_items_locked(slot);
    slot->state = JOB_SLOT_FREE;
    slot->id = 0;
    slot->age = 0;
    slot->dep_count = 0;
    slot->deps_remaining = 0;
    slot->cancel = NULL;

    /* Decrement deps_remaining on queued lists waiting on completed_id (O(1) readiness). */
    bool woke_dependent = false;
    if (g_jobs.pending_dep_lists > 0 && completed_id != 0) {
        if (g_jobs.queue_capacity <= 64u) {
            uint64_t mask = g_jobs.active_slot_mask;
            while (mask) {
                uint32_t i = jobs_ctz64(mask);
                mask &= mask - 1ULL;
                job_list_slot_t *s = &g_jobs.slots[i];
                if (s->state == JOB_SLOT_QUEUED && s->deps_remaining > 0) {
                    for (uint32_t d = 0; d < s->dep_count; d++) {
                        if (s->dep_ids[d] == completed_id) {
                            s->deps_remaining--;
                            if (s->deps_remaining == 0) {
                                woke_dependent = true;
                            }
                        }
                    }
                }
            }
        } else {
            for (uint32_t i = 0; i < g_jobs.queue_capacity; i++) {
                job_list_slot_t *s = &g_jobs.slots[i];
                if (s->state == JOB_SLOT_QUEUED && s->deps_remaining > 0) {
                    for (uint32_t d = 0; d < s->dep_count; d++) {
                        if (s->dep_ids[d] == completed_id) {
                            s->deps_remaining--;
                            if (s->deps_remaining == 0) {
                                woke_dependent = true;
                            }
                        }
                    }
                }
            }
        }
    }

    /* Always wake waiters; wake workers if a dependent list became ready or shutdown drained. */
    jobs_cond_broadcast(&g_jobs.done_cond);
    if (woke_dependent || (g_jobs.shutting_down && g_jobs.active_lists == 0)) {
        jobs_cond_broadcast(&g_jobs.work_cond);
    }
}

static inline bool jobs_slot_deps_ready_locked(const job_list_slot_t *slot)
{
    return slot->deps_remaining == 0;
}

static uint32_t jobs_slot_effective_priority(const job_list_slot_t *slot)
{
    uint32_t boost = slot->age / JOBS_AGE_PROMOTION_THRESHOLD;
    uint32_t eff = (uint32_t)slot->base_priority + boost;
    if (eff > (uint32_t)JOB_PRIORITY_HIGH) {
        eff = (uint32_t)JOB_PRIORITY_HIGH;
    }
    return eff;
}

static void jobs_release_slot_items_locked(job_list_slot_t *slot)
{
    if (slot->item_count == 0) {
        return;
    }
    /* Return contiguous range via per-item free tracking? We allocate contiguous
       ranges from a circular/ring allocator or free-span. Simpler and fragmentation-free:
       each list slot owns its own fixed sub-slice OR we track a free-span list!
       To guarantee zero fragmentation and zero heap allocs with arbitrary list sizes,
       each list slot allocates from item_pool using slot-indexed ranges when <= chunk
       or a simple free-bitmap. Here we use a compact ring/span allocator over item_pool. */
    slot->item_offset = 0;
    slot->item_count = 0;
}

/* Pre-reserved span-free allocator over g_jobs.item_pool (zero heap allocations). */
typedef struct {
    uint32_t offset;
    uint32_t count;
} job_item_span_t;

static job_item_span_t *g_item_spans;
static uint32_t         g_item_span_count;
static uint32_t         g_item_span_cap;

static bool jobs_pool_init(uint32_t capacity)
{
    g_item_span_cap = g_jobs.queue_capacity + 4u;
    g_item_spans = (job_item_span_t *)calloc(g_item_span_cap, sizeof(*g_item_spans));
    if (!g_item_spans) {
        return false;
    }
    g_item_spans[0].offset = 0;
    g_item_spans[0].count = capacity;
    g_item_span_count = 1u;
    return true;
}

static void jobs_pool_shutdown(void)
{
    free(g_item_spans);
    g_item_spans = NULL;
    g_item_span_count = 0;
    g_item_span_cap = 0;
}

static bool jobs_pool_alloc_locked(uint32_t count, uint32_t *out_offset)
{
    if (count == 0) {
        *out_offset = 0;
        return true;
    }
    for (uint32_t i = 0; i < g_item_span_count; i++) {
        if (g_item_spans[i].count >= count) {
            *out_offset = g_item_spans[i].offset;
            g_item_spans[i].offset += count;
            g_item_spans[i].count -= count;
            if (g_item_spans[i].count == 0) {
                if (i + 1u < g_item_span_count) {
                    memmove(&g_item_spans[i], &g_item_spans[i + 1u],
                            (size_t)(g_item_span_count - i - 1u) * sizeof(*g_item_spans));
                }
                g_item_span_count--;
            }
            return true;
        }
    }
    return false;
}

static void jobs_pool_free_locked(uint32_t offset, uint32_t count)
{
    if (count == 0 || !g_item_spans) {
        return;
    }
    uint32_t pos = 0;
    while (pos < g_item_span_count && g_item_spans[pos].offset < offset) {
        pos++;
    }
    bool merge_prev = (pos > 0) &&
        (g_item_spans[pos - 1u].offset + g_item_spans[pos - 1u].count == offset);
    bool merge_next = (pos < g_item_span_count) &&
        (offset + count == g_item_spans[pos].offset);

    if (merge_prev && merge_next) {
        g_item_spans[pos - 1u].count += count + g_item_spans[pos].count;
        if (pos + 1u < g_item_span_count) {
            memmove(&g_item_spans[pos], &g_item_spans[pos + 1u],
                    (size_t)(g_item_span_count - pos - 1u) * sizeof(*g_item_spans));
        }
        g_item_span_count--;
    } else if (merge_prev) {
        g_item_spans[pos - 1u].count += count;
    } else if (merge_next) {
        g_item_spans[pos].offset = offset;
        g_item_spans[pos].count += count;
    } else if (g_item_span_count < g_item_span_cap) {
        if (pos < g_item_span_count) {
            memmove(&g_item_spans[pos + 1u], &g_item_spans[pos],
                    (size_t)(g_item_span_count - pos) * sizeof(*g_item_spans));
        }
        g_item_spans[pos].offset = offset;
        g_item_spans[pos].count = count;
        g_item_span_count++;
    }
}

static job_list_slot_t *jobs_pick_next_slot_locked(uint32_t *out_slot_idx)
{
    if (g_jobs.active_lists == 0) {
        return NULL;
    }

    job_list_slot_t *best = NULL;
    uint32_t best_idx = 0;
    uint32_t best_prio = 0;
    uint64_t best_id = UINT64_MAX;

    if (g_jobs.queue_capacity <= 64u) {
        uint64_t mask = g_jobs.active_slot_mask;
        while (mask) {
            uint32_t i = jobs_ctz64(mask);
            mask &= mask - 1ULL;
            job_list_slot_t *s = &g_jobs.slots[i];
            if (s->next_item >= s->item_count) {
                continue;
            }
            if (s->state == JOB_SLOT_QUEUED && !jobs_slot_deps_ready_locked(s)) {
                continue;
            }
            uint32_t eff = jobs_slot_effective_priority(s);
            if (!best || eff > best_prio || (eff == best_prio && s->id < best_id)) {
                best = s;
                best_idx = i;
                best_prio = eff;
                best_id = s->id;
            }
        }
    } else {
        for (uint32_t i = 0; i < g_jobs.queue_capacity; i++) {
            job_list_slot_t *s = &g_jobs.slots[i];
            if (s->state != JOB_SLOT_QUEUED && s->state != JOB_SLOT_RUNNING) {
                continue;
            }
            if (s->next_item >= s->item_count) {
                continue;
            }
            if (s->state == JOB_SLOT_QUEUED && !jobs_slot_deps_ready_locked(s)) {
                continue;
            }
            uint32_t eff = jobs_slot_effective_priority(s);
            if (!best || eff > best_prio || (eff == best_prio && s->id < best_id)) {
                best = s;
                best_idx = i;
                best_prio = eff;
                best_id = s->id;
            }
        }
    }

    if (best && g_jobs.active_lists > 1u) {
        /* Starvation-preventing priority aging: age every other ready list passed over */
        if (g_jobs.queue_capacity <= 64u) {
            uint64_t mask = g_jobs.active_slot_mask & ~(1ULL << best_idx);
            while (mask) {
                uint32_t i = jobs_ctz64(mask);
                mask &= mask - 1ULL;
                job_list_slot_t *s = &g_jobs.slots[i];
                if (s->next_item >= s->item_count) {
                    continue;
                }
                if (s->state == JOB_SLOT_QUEUED && !jobs_slot_deps_ready_locked(s)) {
                    continue;
                }
                uint32_t prev_eff = jobs_slot_effective_priority(s);
                if (s->age < UINT32_MAX) {
                    s->age++;
                }
                uint32_t new_eff = jobs_slot_effective_priority(s);
                if (new_eff > prev_eff) {
                    g_jobs.aged_promotions++;
                }
            }
        } else {
            for (uint32_t i = 0; i < g_jobs.queue_capacity; i++) {
                job_list_slot_t *s = &g_jobs.slots[i];
                if (s == best || (s->state != JOB_SLOT_QUEUED && s->state != JOB_SLOT_RUNNING)) {
                    continue;
                }
                if (s->next_item >= s->item_count) {
                    continue;
                }
                if (s->state == JOB_SLOT_QUEUED && !jobs_slot_deps_ready_locked(s)) {
                    continue;
                }
                uint32_t prev_eff = jobs_slot_effective_priority(s);
                if (s->age < UINT32_MAX) {
                    s->age++;
                }
                uint32_t new_eff = jobs_slot_effective_priority(s);
                if (new_eff > prev_eff) {
                    g_jobs.aged_promotions++;
                }
            }
        }
    }

    if (out_slot_idx) {
        *out_slot_idx = best_idx;
    }
    return best;
}

static void *jobs_worker_main(void *arg)
{
    job_worker_t *worker = (job_worker_t *)arg;
    job_exec_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.worker_index = worker->worker_index;
    ctx.is_inline = false;
    ctx.scratch_base = worker->scratch;
    ctx.scratch_capacity = worker->scratch_capacity;

    pthread_mutex_lock(&g_jobs.lock);
    for (;;) {
        uint32_t slot_idx = 0;
        job_list_slot_t *slot = jobs_pick_next_slot_locked(&slot_idx);
        while (!slot && (!g_jobs.shutting_down || g_jobs.active_lists > 0)) {
            pthread_cond_wait(&g_jobs.work_cond, &g_jobs.lock);
            slot = jobs_pick_next_slot_locked(&slot_idx);
        }
        if (!slot && g_jobs.shutting_down && g_jobs.active_lists == 0) {
            break;
        }

        if (slot->state == JOB_SLOT_QUEUED) {
            if (slot->dep_count > 0 && g_jobs.pending_dep_lists > 0) {
                g_jobs.pending_dep_lists--;
            }
            slot->state = JOB_SLOT_RUNNING;
        }
        uint32_t local_idx = slot->next_item++;
        job_item_desc_t item = g_jobs.item_pool[slot->item_offset + local_idx];
        job_cancel_token_t *cancel = slot->cancel;
        slot->in_flight_items++;
        g_jobs.running_workers++;

        pthread_mutex_unlock(&g_jobs.lock);

        bool was_cancelled = Jobs_CancelTokenIsCancelled(cancel);
        if (!was_cancelled && item.fn) {
            ctx.cancel = cancel;
            ctx.scratch_used = 0;
            jobs_call_item(&item, &ctx);
        }

        pthread_mutex_lock(&g_jobs.lock);
        g_jobs.running_workers--;
        slot->in_flight_items--;
        slot->completed_items++;
        if (was_cancelled) {
            g_jobs.cancelled_items++;
        } else {
            g_jobs.completed_items++;
        }

        if (slot->completed_items >= slot->item_count && slot->in_flight_items == 0) {
            jobs_complete_slot_locked(slot, slot_idx);
        }
    }
    pthread_mutex_unlock(&g_jobs.lock);
    return NULL;
}

static void jobs_shutdown_pool_only(void);

bool Jobs_InitEx(const job_system_config_t *cfg)
{
    if (g_jobs.initialized) {
        jobs_shutdown_pool_only();
    }

    memset(&g_jobs, 0, sizeof(g_jobs));
    g_jobs.hw_cores = Jobs_GetHardwareThreadCount();

    bool enable = cfg ? cfg->enable : true;
    bool deterministic = cfg ? cfg->deterministic : false;
    uint32_t qcap = (cfg && cfg->queue_capacity > 0)
        ? jobs_clamp_u32(cfg->queue_capacity, JOBS_MIN_QUEUE_CAPACITY, JOBS_MAX_QUEUE_CAPACITY)
        : JOBS_DEFAULT_QUEUE_CAPACITY;
    const uint32_t max_icap = JOBS_MAX_QUEUE_CAPACITY * 256u;
    uint32_t icap = (cfg && cfg->item_pool_capacity > 0)
        ? jobs_clamp_u32(cfg->item_pool_capacity, qcap, max_icap)
        : (qcap * 64u);
    if (icap > max_icap) {
        icap = max_icap;
    }
    size_t scratch_bytes = (cfg && cfg->scratch_bytes > 0)
        ? cfg->scratch_bytes
        : JOBS_DEFAULT_SCRATCH_BYTES;

    uint32_t workers = 0;
    if (enable && !deterministic) {
        if (cfg && cfg->worker_threads > 0) {
            workers = jobs_clamp_u32(cfg->worker_threads, 1u, JOBS_MAX_WORKERS);
        } else {
            uint32_t auto_w = (g_jobs.hw_cores > 1u) ? (g_jobs.hw_cores - 1u) : 1u;
            workers = jobs_clamp_u32(auto_w, 1u, JOBS_MAX_WORKERS);
        }
    }

    g_jobs.enabled = enable;
    g_jobs.deterministic = deterministic;
    g_jobs.queue_capacity = qcap;
    g_jobs.item_pool_capacity = icap;
    g_jobs.scratch_bytes = scratch_bytes;
    g_jobs.next_list_id = 1;

    g_jobs.slots = (job_list_slot_t *)calloc(qcap, sizeof(*g_jobs.slots));
    g_jobs.item_pool = (job_item_desc_t *)calloc(icap, sizeof(*g_jobs.item_pool));
    g_jobs.inline_scratch = (uint8_t *)malloc(scratch_bytes);
    if (!g_jobs.slots || !g_jobs.item_pool || !g_jobs.inline_scratch || !jobs_pool_init(icap))
        goto fail_alloc;

    if (pthread_mutex_init(&g_jobs.lock, NULL) != 0)
        goto fail_alloc;
    if (pthread_cond_init(&g_jobs.work_cond, NULL) != 0)
        goto fail_lock;
    if (pthread_cond_init(&g_jobs.done_cond, NULL) != 0)
        goto fail_work_cond;
    g_jobs.initialized = true;

    for (uint32_t i = 0; i < workers; i++) {
        job_worker_t *w = &g_jobs.workers[i];
        w->worker_index = i;
        w->scratch_capacity = scratch_bytes;
        w->scratch = (uint8_t *)malloc(scratch_bytes);
        if (!w->scratch) {
            break;
        }
        if (pthread_create(&w->thread, NULL, jobs_worker_main, w) != 0) {
            free(w->scratch);
            w->scratch = NULL;
            break;
        }
        w->started = true;
        g_jobs.worker_count++;
    }

    return true;

fail_work_cond:
    pthread_cond_destroy(&g_jobs.work_cond);
fail_lock:
    pthread_mutex_destroy(&g_jobs.lock);
fail_alloc:
    jobs_pool_shutdown();
    free(g_jobs.slots);
    free(g_jobs.item_pool);
    free(g_jobs.inline_scratch);
    memset(&g_jobs, 0, sizeof(g_jobs));
    return false;
}

static void jobs_shutdown_pool_only(void)
{
    if (!g_jobs.initialized) {
        return;
    }

    pthread_mutex_lock(&g_jobs.lock);
    g_jobs.shutting_down = true;
    jobs_cond_broadcast(&g_jobs.work_cond);
    while (g_jobs.active_lists > 0 || g_jobs.running_workers > 0 || g_jobs.inline_active > 0) {
        pthread_cond_wait(&g_jobs.done_cond, &g_jobs.lock);
    }
    pthread_mutex_unlock(&g_jobs.lock);

    for (uint32_t i = 0; i < g_jobs.worker_count; i++) {
        if (g_jobs.workers[i].started) {
            pthread_join(g_jobs.workers[i].thread, NULL);
            g_jobs.workers[i].started = false;
        }
        free(g_jobs.workers[i].scratch);
        g_jobs.workers[i].scratch = NULL;
    }

    pthread_mutex_destroy(&g_jobs.lock);
    pthread_cond_destroy(&g_jobs.work_cond);
    pthread_cond_destroy(&g_jobs.done_cond);

    jobs_pool_shutdown();
    free(g_jobs.slots);
    free(g_jobs.item_pool);
    free(g_jobs.inline_scratch);

    memset(&g_jobs, 0, sizeof(g_jobs));
}

void Jobs_Shutdown(void)
{
    bool was_init = g_jobs.initialized;
    jobs_shutdown_pool_only();
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (jobs_enable) jobs_enable->changed = NULL;
    if (jobs_deterministic) jobs_deterministic->changed = NULL;
    if (jobs_threads) jobs_threads->changed = NULL;
    if (jobs_queue_capacity) jobs_queue_capacity->changed = NULL;
    if (was_init) {
        Com_DPrintf("jobsShutdown PASS v1 initialized=0 queued=0 running=0\n");
    }
#else
    (void)was_init;
#endif
}

bool Jobs_IsInitialized(void)
{
    return g_jobs.initialized;
}

bool Jobs_IsThreaded(void)
{
    return g_jobs.initialized && g_jobs.enabled && !g_jobs.deterministic &&
           g_jobs.worker_count > 0;
}

uint32_t Jobs_GetWorkerCount(void)
{
    return g_jobs.initialized ? g_jobs.worker_count : 0u;
}

job_submit_result_t Jobs_SubmitList(const job_list_desc_t *desc, job_list_handle_t *out_handle)
{
    if (out_handle) {
        *out_handle = JOB_LIST_HANDLE_INVALID;
    }
    if (!g_jobs.initialized) {
        return JOB_SUBMIT_NOT_INITIALIZED;
    }
    if (!desc || desc->dep_count > JOBS_MAX_DEPS_PER_LIST) {
        return JOB_SUBMIT_INVALID_ARG;
    }
    if (desc->item_count > 0 && !desc->items) {
        return JOB_SUBMIT_INVALID_ARG;
    }
    if (desc->dep_count > 0 && !desc->deps) {
        return JOB_SUBMIT_INVALID_ARG;
    }
    if (desc->priority < JOB_PRIORITY_LOW || desc->priority >= JOB_PRIORITY_COUNT) {
        return JOB_SUBMIT_INVALID_ARG;
    }

    pthread_mutex_lock(&g_jobs.lock);

    if (g_jobs.shutting_down) {
        pthread_mutex_unlock(&g_jobs.lock);
        return JOB_SUBMIT_NOT_INITIALIZED;
    }

    /* Validate chronological-only DAG dependencies:
       every dependency ID must strictly precede the new list's monotonic ID,
       making cycles structurally impossible and rejecting zero/future handles. */
    for (uint32_t i = 0; i < desc->dep_count; i++) {
        uint64_t dep_id = desc->deps[i].id;
        if (dep_id == 0 || dep_id >= g_jobs.next_list_id) {
            g_jobs.invalid_dep_rejects++;
            pthread_mutex_unlock(&g_jobs.lock);
            return JOB_SUBMIT_INVALID_DEP;
        }
    }

    /* Inline deterministic mode (or zero-item barrier list): execute inline after waiting deps */
    if (!g_jobs.enabled || g_jobs.deterministic || g_jobs.worker_count == 0 || desc->item_count == 0) {
        g_jobs.inline_active++;
        /* Wait for any in-flight dependencies first */
        for (uint32_t i = 0; i < desc->dep_count; i++) {
            while (!jobs_is_id_complete_locked(desc->deps[i].id)) {
                pthread_cond_wait(&g_jobs.done_cond, &g_jobs.lock);
            }
        }
        const uint64_t new_id = g_jobs.next_list_id++;
        bool claimed_scratch = !g_jobs.inline_scratch_in_use;
        if (claimed_scratch) {
            g_jobs.inline_scratch_in_use = true;
        }
        g_jobs.submitted_lists++;
        g_jobs.inline_lists++;
        pthread_mutex_unlock(&g_jobs.lock);

        job_exec_ctx_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.worker_index = 0;
        ctx.is_inline = true;
        ctx.cancel = desc->cancel;
        ctx.scratch_base = claimed_scratch ? g_jobs.inline_scratch : NULL;
        ctx.scratch_capacity = claimed_scratch ? g_jobs.scratch_bytes : 0;

        uint64_t done_cnt = 0;
        uint64_t cancel_cnt = 0;
        for (uint32_t i = 0; i < desc->item_count; i++) {
            if (Jobs_CancelTokenIsCancelled(desc->cancel)) {
                cancel_cnt++;
                continue;
            }
            if (desc->items[i].fn) {
                ctx.scratch_used = 0;
                jobs_call_item(&desc->items[i], &ctx);
            }
            done_cnt++;
        }

        pthread_mutex_lock(&g_jobs.lock);
        if (claimed_scratch) {
            g_jobs.inline_scratch_in_use = false;
        }
        if (g_jobs.inline_active > 0) {
            g_jobs.inline_active--;
        }
        g_jobs.completed_lists++;
        g_jobs.completed_items += done_cnt;
        g_jobs.cancelled_items += cancel_cnt;
        jobs_cond_broadcast(&g_jobs.done_cond);
        pthread_mutex_unlock(&g_jobs.lock);

        if (out_handle) {
            out_handle->id = new_id;
        }
        return JOB_SUBMIT_OK;
    }

    const uint64_t new_id = g_jobs.next_list_id;

    job_list_slot_t *free_slot = NULL;
    uint32_t free_idx = 0;
    if (g_jobs.queue_capacity <= 64u) {
        uint64_t cap_mask = (g_jobs.queue_capacity == 64u)
            ? ~0ULL
            : ((1ULL << g_jobs.queue_capacity) - 1ULL);
        uint64_t free_mask = cap_mask & ~g_jobs.active_slot_mask;
        if (free_mask) {
            free_idx = jobs_ctz64(free_mask);
            free_slot = &g_jobs.slots[free_idx];
        }
    } else {
        for (uint32_t i = 0; i < g_jobs.queue_capacity; i++) {
            if (g_jobs.slots[i].state == JOB_SLOT_FREE) {
                free_idx = i;
                free_slot = &g_jobs.slots[i];
                break;
            }
        }
    }
    if (!free_slot) {
        g_jobs.queue_full_rejects++;
        pthread_mutex_unlock(&g_jobs.lock);
        return JOB_SUBMIT_QUEUE_FULL;
    }

    uint32_t item_offset = 0;
    if (!jobs_pool_alloc_locked(desc->item_count, &item_offset)) {
        g_jobs.queue_full_rejects++;
        pthread_mutex_unlock(&g_jobs.lock);
        return JOB_SUBMIT_QUEUE_FULL;
    }

    memcpy(&g_jobs.item_pool[item_offset], desc->items,
           (size_t)desc->item_count * sizeof(job_item_desc_t));

    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->id = new_id;
    free_slot->state = JOB_SLOT_QUEUED;
    if (desc->name) {
        snprintf(free_slot->name, sizeof(free_slot->name), "%s", desc->name);
    }
    free_slot->base_priority = desc->priority;
    free_slot->age = 0;
    free_slot->item_offset = item_offset;
    free_slot->item_count = desc->item_count;
    free_slot->next_item = 0;
    free_slot->completed_items = 0;
    free_slot->in_flight_items = 0;
    free_slot->dep_count = desc->dep_count;
    free_slot->deps_remaining = 0;
    for (uint32_t i = 0; i < desc->dep_count; i++) {
        uint64_t dep_id = desc->deps[i].id;
        free_slot->dep_ids[i] = dep_id;
        if (!jobs_is_id_complete_locked(dep_id)) {
            free_slot->deps_remaining++;
        }
    }
    free_slot->cancel = desc->cancel;

    g_jobs.next_list_id++;
    g_jobs.active_lists++;
    if (desc->dep_count > 0) {
        g_jobs.pending_dep_lists++;
    }
    if (g_jobs.queue_capacity <= 64u && free_idx < 64u) {
        g_jobs.active_slot_mask |= (1ULL << free_idx);
    }
    g_jobs.submitted_lists++;

    /* Wake only as many idle workers as can usefully claim items */
    uint32_t idle_workers = (g_jobs.worker_count > g_jobs.running_workers)
        ? (g_jobs.worker_count - g_jobs.running_workers) : 0u;
    uint32_t wake_count = (desc->item_count < idle_workers) ? desc->item_count : idle_workers;
    if (wake_count > 0 && (desc->dep_count == 0 || jobs_slot_deps_ready_locked(free_slot))) {
        if (wake_count >= idle_workers && idle_workers > 2u) {
            jobs_cond_broadcast(&g_jobs.work_cond);
        } else {
            for (uint32_t w = 0; w < wake_count; w++) {
                pthread_cond_signal(&g_jobs.work_cond);
            }
        }
    }
    pthread_mutex_unlock(&g_jobs.lock);

    if (out_handle) {
        out_handle->id = new_id;
    }
    return JOB_SUBMIT_OK;
}

bool Jobs_WaitList(job_list_handle_t handle)
{
    if (!g_jobs.initialized || handle.id == 0) {
        return false;
    }
    pthread_mutex_lock(&g_jobs.lock);
    if (handle.id >= g_jobs.next_list_id) {
        pthread_mutex_unlock(&g_jobs.lock);
        return false;
    }

    /* Help execute unclaimed items from the waited list inline so the waiting
       thread contributes its core instead of sleeping behind a full OS wake
       round-trip. Claim inline_scratch exclusively while helping. */
    for (;;) {
        uint32_t slot_idx = 0;
        job_list_slot_t *slot = jobs_find_slot_by_id_locked(handle.id, &slot_idx);
        if (!slot) {
            break;
        }
        if (!g_jobs.inline_scratch_in_use &&
            slot->next_item < slot->item_count &&
            (slot->state == JOB_SLOT_RUNNING ||
             (slot->state == JOB_SLOT_QUEUED && jobs_slot_deps_ready_locked(slot)))) {
            if (slot->state == JOB_SLOT_QUEUED) {
                if (slot->dep_count > 0 && g_jobs.pending_dep_lists > 0) {
                    g_jobs.pending_dep_lists--;
                }
                slot->state = JOB_SLOT_RUNNING;
            }
            uint32_t local_idx = slot->next_item++;
            job_item_desc_t item = g_jobs.item_pool[slot->item_offset + local_idx];
            job_cancel_token_t *cancel = slot->cancel;
            slot->in_flight_items++;
            g_jobs.inline_scratch_in_use = true;
            pthread_mutex_unlock(&g_jobs.lock);

            bool was_cancelled = Jobs_CancelTokenIsCancelled(cancel);
            if (!was_cancelled && item.fn) {
                job_exec_ctx_t ctx;
                memset(&ctx, 0, sizeof(ctx));
                ctx.worker_index = 0;
                ctx.is_inline = true;
                ctx.cancel = cancel;
                ctx.scratch_base = g_jobs.inline_scratch;
                ctx.scratch_capacity = g_jobs.scratch_bytes;
                jobs_call_item(&item, &ctx);
            }

            pthread_mutex_lock(&g_jobs.lock);
            g_jobs.inline_scratch_in_use = false;
            slot->in_flight_items--;
            slot->completed_items++;
            if (was_cancelled) {
                g_jobs.cancelled_items++;
            } else {
                g_jobs.completed_items++;
            }
            if (slot->completed_items >= slot->item_count && slot->in_flight_items == 0) {
                jobs_complete_slot_locked(slot, slot_idx);
                break;
            }
            continue;
        }
        pthread_cond_wait(&g_jobs.done_cond, &g_jobs.lock);
    }

    pthread_mutex_unlock(&g_jobs.lock);
    return true;
}

bool Jobs_IsListComplete(job_list_handle_t handle)
{
    if (!g_jobs.initialized || handle.id == 0) {
        return false;
    }
    pthread_mutex_lock(&g_jobs.lock);
    bool done = jobs_is_id_complete_locked(handle.id);
    pthread_mutex_unlock(&g_jobs.lock);
    return done;
}

void Jobs_WaitAll(void)
{
    if (!g_jobs.initialized) {
        return;
    }
    pthread_mutex_lock(&g_jobs.lock);
    while (g_jobs.active_lists > 0 || g_jobs.running_workers > 0 || g_jobs.inline_active > 0) {
        pthread_cond_wait(&g_jobs.done_cond, &g_jobs.lock);
    }
    pthread_mutex_unlock(&g_jobs.lock);
}

typedef struct {
    job_range_fn_t  fn;
    void           *user;
    uint32_t        count;
    uint32_t        grain;
} jobs_pfor_ctx_t;

static void jobs_pfor_trampoline(void *user, uint32_t chunk_index, job_exec_ctx_t *ctx)
{
    const jobs_pfor_ctx_t *p = (const jobs_pfor_ctx_t *)user;
    uint32_t begin = chunk_index * p->grain;
    if (begin >= p->count) {
        return;
    }
    uint32_t end = p->grain > p->count - begin ? p->count : begin + p->grain;
    p->fn(p->user, begin, end, ctx);
}

static void jobs_run_pfor_inline(job_range_fn_t fn, void *user, uint32_t count,
                                 job_cancel_token_t *cancel)
{
    bool tracked = false;
    bool claimed_scratch = false;
    uint8_t *scratch_base = NULL;
    size_t scratch_cap = 0;

    job_exec_ctx_t *parent = jobs_current_ctx;
    if (parent) {
        /* Give nested calls only the unused tail. Even Jobs_ScratchReset in
           a child must leave the parent's live allocations untouched. */
        if (parent->scratch_base && parent->scratch_used < parent->scratch_capacity) {
            scratch_base = parent->scratch_base + parent->scratch_used;
            scratch_cap = parent->scratch_capacity - parent->scratch_used;
        }
    } else if (g_jobs.initialized) {
        pthread_mutex_lock(&g_jobs.lock);
        if (!g_jobs.shutting_down) {
            g_jobs.inline_active++;
            tracked = true;
            if (!g_jobs.inline_scratch_in_use) {
                g_jobs.inline_scratch_in_use = true;
                claimed_scratch = true;
                scratch_base = g_jobs.inline_scratch;
                scratch_cap = g_jobs.scratch_bytes;
            }
        }
        pthread_mutex_unlock(&g_jobs.lock);
    }

    job_exec_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.is_inline = true;
    ctx.cancel = cancel;
    ctx.scratch_base = scratch_base;
    ctx.scratch_capacity = scratch_cap;
    if (!Jobs_CancelTokenIsCancelled(cancel)) {
        jobs_current_ctx = &ctx;
        fn(user, 0, count, &ctx);
        jobs_current_ctx = parent;
    }

    if (tracked) {
        pthread_mutex_lock(&g_jobs.lock);
        if (claimed_scratch) {
            g_jobs.inline_scratch_in_use = false;
        }
        if (g_jobs.inline_active > 0) {
            g_jobs.inline_active--;
        }
        jobs_cond_broadcast(&g_jobs.done_cond);
        pthread_mutex_unlock(&g_jobs.lock);
    }
}

bool Jobs_ParallelFor(const char *name,
                      uint32_t count,
                      uint32_t grain,
                      job_priority_t priority,
                      job_range_fn_t fn,
                      void *user,
                      job_cancel_token_t *cancel)
{
    if (!fn) {
        return false;
    }
    if (count == 0) {
        return true;
    }
    if (grain == 0) {
        grain = 1;
    }

    if (jobs_current_ctx || !Jobs_IsThreaded() || count <= grain) {
        jobs_run_pfor_inline(fn, user, count, cancel);
        return true;
    }

    uint32_t max_chunks = g_jobs.worker_count * 4u;
    if (max_chunks < 1u) {
        max_chunks = 1u;
    }
    if (max_chunks > 128u) {
        max_chunks = 128u;
    }

    uint32_t eff_grain = grain;
    uint32_t chunks = 1u + (count - 1u) / eff_grain;
    if (chunks > max_chunks) {
        eff_grain = 1u + (count - 1u) / max_chunks;
        chunks = 1u + (count - 1u) / eff_grain;
    }

    jobs_pfor_ctx_t pctx = {
        .fn = fn,
        .user = user,
        .count = count,
        .grain = eff_grain,
    };

    job_item_desc_t stack_items[128];
    for (uint32_t i = 0; i < chunks; i++) {
        stack_items[i].fn = jobs_pfor_trampoline;
        stack_items[i].user = &pctx;
        stack_items[i].item_index = i;
    }

    job_list_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.name = name ? name : "parallel_for";
    desc.priority = priority;
    desc.items = stack_items;
    desc.item_count = chunks;
    desc.cancel = cancel;

    job_list_handle_t handle = JOB_LIST_HANDLE_INVALID;
    job_submit_result_t res = Jobs_SubmitList(&desc, &handle);
    if (res == JOB_SUBMIT_OK) {
        return Jobs_WaitList(handle);
    }

    /* On queue saturation, fall back cleanly to inline execution so caller never stalls */
    jobs_run_pfor_inline(fn, user, count, cancel);
    return true;
}

void Jobs_GetStats(job_stats_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!g_jobs.initialized) {
        return;
    }

    pthread_mutex_lock(&g_jobs.lock);
    out->initialized = g_jobs.initialized;
    out->enabled = g_jobs.enabled;
    out->deterministic = g_jobs.deterministic;
    out->hw_cores = g_jobs.hw_cores;
    out->worker_count = g_jobs.worker_count;
    out->queue_capacity = g_jobs.queue_capacity;
    out->item_pool_capacity = g_jobs.item_pool_capacity;
    out->queued_lists = g_jobs.active_lists;
    out->running_workers = g_jobs.running_workers;
    out->submitted_lists = g_jobs.submitted_lists;
    out->completed_lists = g_jobs.completed_lists;
    out->completed_items = g_jobs.completed_items;
    out->inline_lists = g_jobs.inline_lists;
    out->cancelled_items = g_jobs.cancelled_items;
    out->queue_full_rejects = g_jobs.queue_full_rejects;
    out->invalid_dep_rejects = g_jobs.invalid_dep_rejects;
    out->aged_promotions = g_jobs.aged_promotions;
    pthread_mutex_unlock(&g_jobs.lock);
}

/* Built-in self-test verifying DAG ordering, invalid-dep rejection, scratch arena,
   cancellation, and parallel fan-out on the active job system. */
typedef struct {
    volatile long *order_log;
    volatile long *order_idx;
    uint32_t       tag;
} jobs_selftest_dag_t;

static void jobs_selftest_dag_fn(void *user, uint32_t item_index, job_exec_ctx_t *ctx)
{
    jobs_selftest_dag_t *d = (jobs_selftest_dag_t *)user;
    void *scratch = Jobs_ScratchAlloc(ctx, 128, 16);
    if (scratch) {
        memset(scratch, (int)(item_index & 0xff), 128);
    }
    long pos;
#ifdef _WIN32
    pos = InterlockedIncrement((volatile LONG *)d->order_idx) - 1;
#else
    pos = __atomic_fetch_add(d->order_idx, 1, __ATOMIC_SEQ_CST);
#endif
    if (pos >= 0 && pos < 4) {
        d->order_log[pos] = (long)d->tag;
    }
}

static void jobs_selftest_pfor_fn(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    uint32_t *arr = (uint32_t *)user;
    (void)ctx;
    for (uint32_t i = begin; i < end; i++) {
        arr[i] = i * 3u + 1u;
    }
}

bool Jobs_RunSelfTest(char *out_msg, size_t out_size)
{
    if (!g_jobs.initialized) {
        if (out_msg && out_size) {
            snprintf(out_msg, out_size, "jobsSelfTest FAIL: not initialized");
        }
        return false;
    }

    /* 1. DAG ordering A -> B -> C */
    volatile long log_buf[4] = { 0, 0, 0, 0 };
    volatile long log_idx = 0;
    jobs_selftest_dag_t d1 = { log_buf, &log_idx, 10 };
    jobs_selftest_dag_t d2 = { log_buf, &log_idx, 20 };
    jobs_selftest_dag_t d3 = { log_buf, &log_idx, 30 };
    job_item_desc_t i1 = { jobs_selftest_dag_fn, &d1, 0 };
    job_item_desc_t i2 = { jobs_selftest_dag_fn, &d2, 0 };
    job_item_desc_t i3 = { jobs_selftest_dag_fn, &d3, 0 };

    job_list_handle_t h1 = JOB_LIST_HANDLE_INVALID;
    job_list_handle_t h2 = JOB_LIST_HANDLE_INVALID;
    job_list_handle_t h3 = JOB_LIST_HANDLE_INVALID;

    job_list_desc_t l1 = { "st_a", JOB_PRIORITY_NORMAL, &i1, 1, NULL, 0, NULL };
    if (Jobs_SubmitList(&l1, &h1) != JOB_SUBMIT_OK) {
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: submit l1");
        return false;
    }
    job_list_desc_t l2 = { "st_b", JOB_PRIORITY_HIGH, &i2, 1, &h1, 1, NULL };
    if (Jobs_SubmitList(&l2, &h2) != JOB_SUBMIT_OK) {
        Jobs_WaitList(h1);
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: submit l2");
        return false;
    }
    job_list_desc_t l3 = { "st_c", JOB_PRIORITY_LOW, &i3, 1, &h2, 1, NULL };
    if (Jobs_SubmitList(&l3, &h3) != JOB_SUBMIT_OK) {
        Jobs_WaitList(h2);
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: submit l3");
        return false;
    }
    if (!Jobs_WaitList(h3) || log_buf[0] != 10 || log_buf[1] != 20 || log_buf[2] != 30) {
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: DAG order");
        return false;
    }

    /* 2. Invalid / future / self-cycle dependency rejection */
    job_list_handle_t bad_dep = { h3.id + 1000u };
    job_list_desc_t lbad = { "st_bad", JOB_PRIORITY_NORMAL, &i1, 1, &bad_dep, 1, NULL };
    if (Jobs_SubmitList(&lbad, NULL) != JOB_SUBMIT_INVALID_DEP) {
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: future dep accepted");
        return false;
    }
    job_list_handle_t zero_dep = JOB_LIST_HANDLE_INVALID;
    lbad.deps = &zero_dep;
    if (Jobs_SubmitList(&lbad, NULL) != JOB_SUBMIT_INVALID_DEP) {
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: zero dep accepted");
        return false;
    }

    /* 3. Cancellation token */
    job_cancel_token_t tok;
    Jobs_CancelTokenInit(&tok);
    Jobs_CancelTokenRequest(&tok);
    volatile long cancel_ran = 0;
    jobs_selftest_dag_t dc = { log_buf, &cancel_ran, 99 };
    job_item_desc_t ic = { jobs_selftest_dag_fn, &dc, 0 };
    job_list_desc_t lc = { "st_cancel", JOB_PRIORITY_NORMAL, &ic, 1, NULL, 0, &tok };
    job_list_handle_t hc = JOB_LIST_HANDLE_INVALID;
    if (Jobs_SubmitList(&lc, &hc) != JOB_SUBMIT_OK || !Jobs_WaitList(hc) || cancel_ran != 0) {
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: cancel");
        return false;
    }

    /* 4. ParallelFor verification */
    uint32_t arr[256];
    memset(arr, 0, sizeof(arr));
    if (!Jobs_ParallelFor("st_pfor", 256u, 16u, JOB_PRIORITY_NORMAL,
                          jobs_selftest_pfor_fn, arr, NULL)) {
        if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: parallel_for");
        return false;
    }
    for (uint32_t i = 0; i < 256u; i++) {
        if (arr[i] != i * 3u + 1u) {
            if (out_msg && out_size) snprintf(out_msg, out_size, "jobsSelfTest FAIL: parallel_for data");
            return false;
        }
    }

    if (out_msg && out_size) {
        snprintf(out_msg, out_size,
                 "jobsSelfTest PASS v1 workers=%u deterministic=%d",
                 g_jobs.worker_count, g_jobs.deterministic ? 1 : 0);
    }
    return true;
}

#ifndef FNTECH2_JOBS_TEST_ONLY

static void Jobs_Stats_f(void)
{
    job_stats_t s;
    Jobs_GetStats(&s);
    Com_Printf("jobs: initialized=%d enabled=%d deterministic=%d hw_cores=%u workers=%u\n",
               s.initialized ? 1 : 0, s.enabled ? 1 : 0, s.deterministic ? 1 : 0,
               s.hw_cores, s.worker_count);
    Com_Printf("jobs: queue_cap=%u item_cap=%u queued=%u running=%u\n",
               s.queue_capacity, s.item_pool_capacity, s.queued_lists, s.running_workers);
    Com_Printf("jobs: submitted=%llu completed=%llu items=%llu inline=%llu cancelled=%llu queue_full=%llu invalid_dep=%llu aged=%llu\n",
               (unsigned long long)s.submitted_lists,
               (unsigned long long)s.completed_lists,
               (unsigned long long)s.completed_items,
               (unsigned long long)s.inline_lists,
               (unsigned long long)s.cancelled_items,
               (unsigned long long)s.queue_full_rejects,
               (unsigned long long)s.invalid_dep_rejects,
               (unsigned long long)s.aged_promotions);
}

static void Jobs_SelfTest_f(void)
{
    char msg[256];
    bool ok = Jobs_RunSelfTest(msg, sizeof(msg));
    if (ok) {
        Com_Printf("%s\n", msg);
    } else {
        Com_EPrintf("%s\n", msg);
    }
}

static void Jobs_CvarChanged(cvar_t *self)
{
    (void)self;
    Jobs_ApplyCvars();
}

void Jobs_ApplyCvars(void)
{
    job_system_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enable = jobs_enable ? (jobs_enable->integer != 0) : true;
    cfg.deterministic = jobs_deterministic ? (jobs_deterministic->integer != 0) : false;
    cfg.worker_threads = (jobs_threads && jobs_threads->integer > 0)
        ? (uint32_t)jobs_threads->integer : 0u;
    uint32_t raw_qcap = (jobs_queue_capacity && jobs_queue_capacity->integer > 0)
        ? (uint32_t)jobs_queue_capacity->integer : JOBS_DEFAULT_QUEUE_CAPACITY;
    cfg.queue_capacity = jobs_clamp_u32(raw_qcap, JOBS_MIN_QUEUE_CAPACITY, JOBS_MAX_QUEUE_CAPACITY);
    cfg.item_pool_capacity = cfg.queue_capacity * 64u;
    cfg.scratch_bytes = JOBS_DEFAULT_SCRATCH_BYTES;

    if (!Jobs_InitEx(&cfg)) {
        Com_WPrintf("Jobs: failed to initialize bounded job pool; continuing inline\n");
    }
}

void Jobs_Init(void)
{
#if USE_CLIENT
    const char *det_default = "0";
#else
    const char *det_default = "1";
#endif
    jobs_enable = Cvar_Get("jobs_enable", "1", CVAR_ARCHIVE);
    jobs_deterministic = Cvar_Get("jobs_deterministic", det_default, CVAR_ARCHIVE);
    jobs_threads = Cvar_Get("jobs_threads", "0", CVAR_ARCHIVE);
    jobs_queue_capacity = Cvar_Get("jobs_queue_capacity", "64", CVAR_ARCHIVE);

    jobs_enable->changed = Jobs_CvarChanged;
    jobs_deterministic->changed = Jobs_CvarChanged;
    jobs_threads->changed = Jobs_CvarChanged;
    jobs_queue_capacity->changed = Jobs_CvarChanged;

    if (!g_jobs_cmds_registered) {
        Cmd_AddCommand("jobsStats", Jobs_Stats_f);
        Cmd_AddCommand("jobsSelfTest", Jobs_SelfTest_f);
        g_jobs_cmds_registered = true;
    }

    Jobs_ApplyCvars();
}

#else

void Jobs_Init(void)
{
    job_system_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enable = true;
    cfg.deterministic = false;
    cfg.queue_capacity = JOBS_DEFAULT_QUEUE_CAPACITY;
    Jobs_InitEx(&cfg);
}

void Jobs_ApplyCvars(void)
{
}

#endif
