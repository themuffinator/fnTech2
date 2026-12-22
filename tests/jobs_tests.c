/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "common/jobs.h"
#include "system/pthread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

static int g_failures;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg));  \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

typedef struct {
    volatile long *order;
    volatile long *cursor;
    long           value;
} order_item_t;

static void record_order_fn(void *user, uint32_t idx, job_exec_ctx_t *ctx)
{
    order_item_t *o = (order_item_t *)user;
    (void)idx;
    void *s = Jobs_ScratchAlloc(ctx, 256, 32);
    if (s) {
        memset(s, 0x5A, 256);
    }
#ifdef _WIN32
    long pos = InterlockedIncrement((volatile LONG *)o->cursor) - 1;
#else
    long pos = __atomic_fetch_add(o->cursor, 1, __ATOMIC_SEQ_CST);
#endif
    if (pos >= 0 && pos < 16) {
        o->order[pos] = o->value;
    }
}

static void test_scratch_alignment(void)
{
    uint8_t storage[256];
    uint8_t *base = storage + (((uintptr_t)storage & 63u) == 0);
    job_exec_ctx_t ctx = { .scratch_base = base, .scratch_capacity = sizeof(storage) - 1u };
    uint8_t *p = Jobs_ScratchAlloc(&ctx, 13, 64);
    CHECK(p && !((uintptr_t)p & 63u), "align the address even with a misaligned arena");
    uint8_t *q = Jobs_ScratchAlloc(&ctx, 7, 0);
    CHECK(p && q && q >= p + 13 && !((uintptr_t)q & 15u), "default alignment preserves live data");
    size_t used = ctx.scratch_used;
    CHECK(!Jobs_ScratchAlloc(&ctx, SIZE_MAX, 16) &&
          !Jobs_ScratchAlloc(&ctx, 1, 3) && ctx.scratch_used == used,
          "failed allocations leave scratch unchanged");
    CHECK(Jobs_ScratchAlloc(&ctx, ctx.scratch_capacity - used, 1) == base + used &&
          !Jobs_ScratchAlloc(&ctx, 1, 1), "exact-fit allocation fills the arena");
    Jobs_ScratchReset(&ctx);
    ctx.scratch_capacity = 1;
    CHECK(!Jobs_ScratchAlloc(&ctx, 1, 64) && ctx.scratch_used == 0,
          "alignment padding must fit inside the arena");
}

static void test_inline_determinism(void)
{
    job_system_config_t cfg = {
        .enable = true,
        .deterministic = true,
        .worker_threads = 4,
        .queue_capacity = 16,
    };
    CHECK(Jobs_InitEx(&cfg), "Jobs_InitEx deterministic should succeed");
    CHECK(!Jobs_IsThreaded(), "deterministic mode must not run worker threads");
    CHECK(Jobs_GetWorkerCount() == 0, "deterministic mode must spawn 0 workers");

    volatile long order[16] = { 0 };
    volatile long cursor = 0;
    order_item_t items_data[6];
    job_item_desc_t descs[6];
    for (int i = 0; i < 6; i++) {
        items_data[i].order = order;
        items_data[i].cursor = &cursor;
        items_data[i].value = i + 1;
        descs[i].fn = record_order_fn;
        descs[i].user = &items_data[i];
        descs[i].item_index = (uint32_t)i;
    }

    job_list_desc_t list = {
        .name = "det_list",
        .priority = JOB_PRIORITY_NORMAL,
        .items = descs,
        .item_count = 6,
    };
    job_list_handle_t h = JOB_LIST_HANDLE_INVALID;
    CHECK(Jobs_SubmitList(&list, &h) == JOB_SUBMIT_OK, "inline submit succeeds");
    CHECK(Jobs_IsListComplete(h), "inline list is complete immediately");
    for (int i = 0; i < 6; i++) {
        CHECK(order[i] == i + 1, "inline execution must preserve exact submission order");
    }

    job_stats_t st;
    Jobs_GetStats(&st);
    CHECK(st.inline_lists == 1 && st.completed_items == 6, "inline stats recorded");

    Jobs_Shutdown();
    Jobs_GetStats(&st);
    CHECK(!st.initialized && st.queued_lists == 0 && st.running_workers == 0,
          "shutdown quiescence verified");
}

static void test_dag_and_cycle_rejection(void)
{
    job_system_config_t cfg = {
        .enable = true,
        .deterministic = false,
        .worker_threads = 4,
        .queue_capacity = 16,
    };
    CHECK(Jobs_InitEx(&cfg), "Jobs_InitEx threaded should succeed");
    CHECK(Jobs_IsThreaded(), "threaded mode active");

    volatile long order[16] = { 0 };
    volatile long cursor = 0;
    order_item_t oa = { order, &cursor, 100 };
    order_item_t ob = { order, &cursor, 200 };
    order_item_t oc = { order, &cursor, 300 };
    job_item_desc_t ia = { record_order_fn, &oa, 0 };
    job_item_desc_t ib = { record_order_fn, &ob, 0 };
    job_item_desc_t ic = { record_order_fn, &oc, 0 };

    job_list_handle_t ha = JOB_LIST_HANDLE_INVALID;
    job_list_handle_t hb = JOB_LIST_HANDLE_INVALID;
    job_list_handle_t hc = JOB_LIST_HANDLE_INVALID;

    job_list_desc_t la = { "a", JOB_PRIORITY_LOW, &ia, 1, NULL, 0, NULL };
    CHECK(Jobs_SubmitList(&la, &ha) == JOB_SUBMIT_OK, "submit A");
    job_list_desc_t lb = { "b", JOB_PRIORITY_HIGH, &ib, 1, &ha, 1, NULL };
    CHECK(Jobs_SubmitList(&lb, &hb) == JOB_SUBMIT_OK, "submit B -> A");
    job_list_desc_t lc = { "c", JOB_PRIORITY_HIGH, &ic, 1, &hb, 1, NULL };
    CHECK(Jobs_SubmitList(&lc, &hc) == JOB_SUBMIT_OK, "submit C -> B");

    CHECK(Jobs_WaitList(hc), "wait C");
    CHECK(order[0] == 100 && order[1] == 200 && order[2] == 300,
          "DAG dependency order A -> B -> C enforced");

    /* Future / cyclic / zero dependency handles must be rejected */
    job_list_handle_t future_dep = { hc.id + 1u };
    job_list_desc_t lbad = { "cycle", JOB_PRIORITY_NORMAL, &ia, 1, &future_dep, 1, NULL };
    CHECK(Jobs_SubmitList(&lbad, NULL) == JOB_SUBMIT_INVALID_DEP,
          "future/self dependency rejected");
    job_list_handle_t zero_dep = JOB_LIST_HANDLE_INVALID;
    lbad.deps = &zero_dep;
    CHECK(Jobs_SubmitList(&lbad, NULL) == JOB_SUBMIT_INVALID_DEP,
          "zero dependency rejected");

    job_stats_t st;
    Jobs_GetStats(&st);
    CHECK(st.invalid_dep_rejects == 2, "invalid_dep_rejects counter incremented");

    Jobs_Shutdown();
}

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t  cond;
    bool            release;
    volatile long   entered;
} gate_t;

static void blocking_job_fn(void *user, uint32_t idx, job_exec_ctx_t *ctx)
{
    gate_t *g = (gate_t *)user;
    (void)idx;
    (void)ctx;
    pthread_mutex_lock(&g->lock);
    g->entered++;
    while (!g->release) {
        pthread_cond_wait(&g->cond, &g->lock);
    }
    pthread_mutex_unlock(&g->lock);
}

static void noop_job_fn(void *user, uint32_t idx, job_exec_ctx_t *ctx)
{
    volatile long *cnt = (volatile long *)user;
    (void)idx;
    (void)ctx;
    if (cnt) {
#ifdef _WIN32
        InterlockedIncrement((volatile LONG *)cnt);
#else
        __atomic_fetch_add(cnt, 1, __ATOMIC_SEQ_CST);
#endif
    }
}

static void test_saturation_and_priority_aging(void)
{
    /* Use 1 worker and small queue capacity (8) so we deterministically verify
       JOB_SUBMIT_QUEUE_FULL retry and priority aging of a waiting LOW list. */
    job_system_config_t cfg = {
        .enable = true,
        .deterministic = false,
        .worker_threads = 1,
        .queue_capacity = 8,
    };
    CHECK(Jobs_InitEx(&cfg), "Jobs_InitEx 1-worker saturation test");

    gate_t gate;
    memset(&gate, 0, sizeof(gate));
    pthread_mutex_init(&gate.lock, NULL);
    pthread_cond_init(&gate.cond, NULL);

    job_item_desc_t block_item = { blocking_job_fn, &gate, 0 };
    job_list_desc_t block_list = { "blocker", JOB_PRIORITY_HIGH, &block_item, 1, NULL, 0, NULL };
    job_list_handle_t hblock = JOB_LIST_HANDLE_INVALID;
    CHECK(Jobs_SubmitList(&block_list, &hblock) == JOB_SUBMIT_OK, "submit blocker");

    /* Fill remaining 7 slots: 1 LOW list + 6 HIGH lists */
    volatile long low_ran = 0;
    volatile long high_ran = 0;
    job_item_desc_t low_item = { noop_job_fn, (void *)&low_ran, 0 };
    job_item_desc_t high_item = { noop_job_fn, (void *)&high_ran, 0 };

    job_list_desc_t l_low = { "low", JOB_PRIORITY_LOW, &low_item, 1, NULL, 0, NULL };
    job_list_handle_t hlow = JOB_LIST_HANDLE_INVALID;
    CHECK(Jobs_SubmitList(&l_low, &hlow) == JOB_SUBMIT_OK, "submit LOW list");

    for (int i = 0; i < 6; i++) {
        job_list_desc_t l_hi = { "hi", JOB_PRIORITY_HIGH, &high_item, 1, NULL, 0, NULL };
        CHECK(Jobs_SubmitList(&l_hi, NULL) == JOB_SUBMIT_OK, "submit HIGH filler");
    }

    /* 9th concurrent list must report retryable JOB_SUBMIT_QUEUE_FULL */
    job_list_desc_t l_overflow = { "overflow", JOB_PRIORITY_HIGH, &high_item, 1, NULL, 0, NULL };
    job_submit_result_t sat = Jobs_SubmitList(&l_overflow, NULL);
    CHECK(sat == JOB_SUBMIT_QUEUE_FULL, "9th list reports JOB_SUBMIT_QUEUE_FULL");

    /* Release gate and retry overflow list */
    pthread_mutex_lock(&gate.lock);
    gate.release = true;
    pthread_cond_signal(&gate.cond);
    pthread_mutex_unlock(&gate.lock);

    Jobs_WaitAll();
    CHECK(low_ran == 1 && high_ran == 6, "all queued LOW and HIGH lists completed");

    /* Retry previously saturated submission */
    job_list_handle_t hretry = JOB_LIST_HANDLE_INVALID;
    CHECK(Jobs_SubmitList(&l_overflow, &hretry) == JOB_SUBMIT_OK, "retry after drain succeeds");
    CHECK(Jobs_WaitList(hretry), "wait retried list");
    CHECK(high_ran == 7, "retried item executed");

    job_stats_t st;
    Jobs_GetStats(&st);
    CHECK(st.queue_full_rejects >= 1, "queue_full_rejects tracked");
    CHECK(st.aged_promotions >= 1, "waiting LOW list received priority aging promotion");

    pthread_cond_destroy(&gate.cond);
    pthread_mutex_destroy(&gate.lock);
    Jobs_Shutdown();
}

static void pfor_square_fn(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    uint32_t *out = (uint32_t *)user;
    void *tmp = Jobs_ScratchAlloc(ctx, 64, 16);
    if (tmp) {
        memset(tmp, 0, 64);
    }
    for (uint32_t i = begin; i < end; i++) {
        out[i] = i * i;
    }
}

static void record_large_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    uint32_t *ends = user;
    (void)ctx;
    ends[begin >> 31] = end;
}

static void nested_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    unsigned *result = user;
    Jobs_ScratchReset(ctx);
    uint8_t *child = Jobs_ScratchAlloc(ctx, 32, 32);
    if (child && !((uintptr_t)child & 31u)) {
        memset(child, 0x47, 32);
        *result += end - begin;
    }
}

static void nested_parent(void *user, uint32_t idx, job_exec_ctx_t *ctx)
{
    unsigned *result = user;
    uint8_t *guard = Jobs_ScratchAlloc(ctx, 33, 1);
    if (!guard)
        return;
    memset(guard, 0x91, 33);
    size_t used = ctx->scratch_used;
    unsigned sum = 0;
    if (!Jobs_ParallelFor("nested", 16, 1, JOB_PRIORITY_NORMAL, nested_range, &sum, NULL))
        return;
    for (size_t i = 0; i < 33; ++i)
        if (guard[i] != 0x91)
            return;
    if (ctx->scratch_used == used)
        result[idx] = sum;
}

static void test_nested_and_large_ranges(void)
{
    job_system_config_t cfg = { .enable = true, .worker_threads = 1, .scratch_bytes = 128 };
    CHECK(Jobs_InitEx(&cfg), "initialize one worker");
    unsigned results[2] = { 0 };
    job_item_desc_t items[] = { { nested_parent, results, 0 }, { nested_parent, results, 1 } };
    job_list_desc_t list = { "parent", JOB_PRIORITY_NORMAL, items, 2, NULL, 0, NULL };
    job_list_handle_t handle;
    CHECK(Jobs_SubmitList(&list, &handle) == JOB_SUBMIT_OK && Jobs_WaitList(handle),
          "nested work can complete with just one worker and the waiting caller");
    job_stats_t stats;
    Jobs_GetStats(&stats);
    CHECK(results[0] == 16 && results[1] == 16 && stats.submitted_lists == 1,
          "nested loops use the unused scratch tail without queuing more lists");

    uint32_t ends[2] = { 0 };
    CHECK(Jobs_ParallelFor("large", UINT32_MAX, 1u << 31, JOB_PRIORITY_NORMAL,
                           record_large_range, ends, NULL) &&
          ends[0] == (1u << 31) && ends[1] == UINT32_MAX,
          "the last partial chunk ends at count without wrapping");
    Jobs_Shutdown();
}

static void test_cancel_and_selftest(void)
{
    job_system_config_t cfg = {
        .enable = true,
        .deterministic = false,
        .worker_threads = 4,
        .queue_capacity = 32,
    };
    CHECK(Jobs_InitEx(&cfg), "Jobs_InitEx selftest");

    char msg[256];
    CHECK(Jobs_RunSelfTest(msg, sizeof(msg)), "Jobs_RunSelfTest passes");
    CHECK(strstr(msg, "jobsSelfTest PASS v1") != NULL, "self-test pass token present");

    /* ParallelFor with 1024 items */
    uint32_t buf[1024];
    memset(buf, 0, sizeof(buf));
    CHECK(Jobs_ParallelFor("squares", 1024u, 32u, JOB_PRIORITY_NORMAL,
                           pfor_square_fn, buf, NULL),
          "Jobs_ParallelFor executes cleanly");
    for (uint32_t i = 0; i < 1024u; i++) {
        if (buf[i] != i * i) {
            CHECK(false, "Jobs_ParallelFor output mismatch");
            break;
        }
    }

    /* Cooperative cancellation */
    job_cancel_token_t tok;
    Jobs_CancelTokenInit(&tok);
    Jobs_CancelTokenRequest(&tok);
    volatile long ran = 0;
    job_item_desc_t item = { noop_job_fn, (void *)&ran, 0 };
    job_list_desc_t list = { "cancelled", JOB_PRIORITY_NORMAL, &item, 1, NULL, 0, &tok };
    job_list_handle_t hc = JOB_LIST_HANDLE_INVALID;
    CHECK(Jobs_SubmitList(&list, &hc) == JOB_SUBMIT_OK, "submit cancelled list");
    CHECK(Jobs_WaitList(hc), "wait cancelled list");
    CHECK(ran == 0, "cancelled item must not execute");

    Jobs_Shutdown();
    job_stats_t st;
    Jobs_GetStats(&st);
    CHECK(!st.initialized && st.queued_lists == 0 && st.running_workers == 0,
          "clean shutdown quiescence");
}

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t  cond;
    bool            released;
    volatile long   a_ran;
    volatile long   b_ran;
} shutdown_dep_ctx_t;

static void dep_a_job(void *user, uint32_t idx, job_exec_ctx_t *ctx)
{
    (void)idx;
    (void)ctx;
    shutdown_dep_ctx_t *c = (shutdown_dep_ctx_t *)user;
    pthread_mutex_lock(&c->lock);
    while (!c->released) {
        pthread_cond_wait(&c->cond, &c->lock);
    }
    pthread_mutex_unlock(&c->lock);
    c->a_ran = 1;
}

static void dep_b_job(void *user, uint32_t idx, job_exec_ctx_t *ctx)
{
    (void)idx;
    (void)ctx;
    shutdown_dep_ctx_t *c = (shutdown_dep_ctx_t *)user;
    c->b_ran = c->a_ran ? 1 : 0;
}

static void *dep_releaser_thread(void *arg)
{
    shutdown_dep_ctx_t *c = (shutdown_dep_ctx_t *)arg;
    /* Let Jobs_Shutdown() enter its join loop before releasing A */
    for (volatile int spin = 0; spin < 2000000; ++spin) {}
    pthread_mutex_lock(&c->lock);
    c->released = true;
    pthread_cond_broadcast(&c->cond);
    pthread_mutex_unlock(&c->lock);
    return NULL;
}

static void test_shutdown_drains_dependent_list(void)
{
    job_system_config_t cfg = {
        .enable = true,
        .deterministic = false,
        .worker_threads = 2,
        .queue_capacity = 16,
    };
    CHECK(Jobs_InitEx(&cfg), "Jobs_InitEx shutdown-dep");

    shutdown_dep_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    pthread_mutex_init(&ctx.lock, NULL);
    pthread_cond_init(&ctx.cond, NULL);

    job_item_desc_t item_a = { dep_a_job, &ctx, 0 };
    job_list_desc_t list_a = { "dep_a", JOB_PRIORITY_NORMAL, &item_a, 1, NULL, 0, NULL };
    job_list_handle_t ha = JOB_LIST_HANDLE_INVALID;
    CHECK(Jobs_SubmitList(&list_a, &ha) == JOB_SUBMIT_OK, "submit A");

    job_item_desc_t item_b = { dep_b_job, &ctx, 0 };
    job_list_desc_t list_b = { "dep_b", JOB_PRIORITY_NORMAL, &item_b, 1, &ha, 1, NULL };
    job_list_handle_t hb = JOB_LIST_HANDLE_INVALID;
    CHECK(Jobs_SubmitList(&list_b, &hb) == JOB_SUBMIT_OK, "submit B depending on A");

    pthread_t rel_thr;
    CHECK(pthread_create(&rel_thr, NULL, dep_releaser_thread, &ctx) == 0, "spawn releaser");

    /* Jobs_Shutdown() must wait for B (waiting on A) instead of exiting workers early. */
    Jobs_Shutdown();
    pthread_join(rel_thr, NULL);

    CHECK(ctx.a_ran == 1 && ctx.b_ran == 1, "dependent list B executed after A during shutdown");
    pthread_cond_destroy(&ctx.cond);
    pthread_mutex_destroy(&ctx.lock);
}

int main(void)
{
    test_scratch_alignment();
    test_inline_determinism();
    test_dag_and_cycle_rejection();
    test_saturation_and_priority_aging();
    test_nested_and_large_ranges();
    test_cancel_and_selftest();
    test_shutdown_drains_dependent_list();

    if (g_failures) {
        fprintf(stderr, "jobs_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("jobs_tests: ALL PASSED\n");
    return 0;
}
