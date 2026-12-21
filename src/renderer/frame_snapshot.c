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

#include "renderer/frame_snapshot.h"
#include "shared/shared.h"
#include "system/system.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static inline int rq_cond_broadcast(pthread_cond_t *c)
{
    WakeAllConditionVariable(&c->cond);
    return 0;
}
#else
#define rq_cond_broadcast(c) pthread_cond_broadcast(c)
#endif

bool R_FrameSnapshot_Init(r_frame_snapshot_t *snap)
{
    if (!snap) {
        return false;
    }
    memset(snap, 0, sizeof(*snap));
    snap->entities_cap = MAX_ENTITIES;
    snap->dlights_cap = R_SNAPSHOT_MAX_DLIGHTS;
    snap->particles_cap = MAX_PARTICLES;

    snap->entities = (entity_t *)calloc(snap->entities_cap, sizeof(*snap->entities));
    snap->dlights = (dlight_t *)calloc(snap->dlights_cap, sizeof(*snap->dlights));
    snap->particles = (particle_t *)calloc(snap->particles_cap, sizeof(*snap->particles));
    if (!snap->entities || !snap->dlights || !snap->particles) {
        R_FrameSnapshot_Free(snap);
        return false;
    }
    return true;
}

void R_FrameSnapshot_Free(r_frame_snapshot_t *snap)
{
    if (!snap) {
        return;
    }
    free(snap->entities);
    free(snap->dlights);
    free(snap->particles);
    memset(snap, 0, sizeof(*snap));
}

bool R_FrameSnapshot_Capture(r_frame_snapshot_t *dst, const refdef_t *src, uint64_t frame_id)
{
    if (!dst || !src || !dst->entities || !dst->dlights || !dst->particles) {
        return false;
    }

    dst->frame_id = frame_id;
    dst->fd = *src;

    /* 1. Deep-copy areabits */
    if (src->areabits) {
        memcpy(dst->areabits, src->areabits, R_SNAPSHOT_MAX_AREABITS);
        dst->has_areabits = true;
        dst->fd.areabits = dst->areabits;
    } else {
        dst->has_areabits = false;
        dst->fd.areabits = NULL;
    }

    /* 2. Deep-copy lightstyles */
    if (src->lightstyles) {
        memcpy(dst->lightstyles, src->lightstyles, sizeof(dst->lightstyles));
        dst->fd.lightstyles = dst->lightstyles;
    } else {
        for (int i = 0; i < MAX_LIGHTSTYLES; i++) {
            dst->lightstyles[i].white = 1.0f;
        }
        dst->fd.lightstyles = dst->lightstyles;
    }

    /* 3. Deep-copy entities and clear borrowed intrusive next links; grow dynamically on demand (#78/#110). */
    uint32_t num_ents = (src->num_entities > 0 && src->entities)
        ? (uint32_t)src->num_entities : 0u;
    if (num_ents > dst->entities_cap) {
        uint32_t new_cap = dst->entities_cap ? dst->entities_cap : (uint32_t)MAX_ENTITIES;
        while (new_cap < num_ents && new_cap < 65536u) {
            new_cap *= 2u;
        }
        if (new_cap > 65536u) {
            new_cap = 65536u;
        }
        entity_t *grown = (entity_t *)realloc(dst->entities, (size_t)new_cap * sizeof(entity_t));
        if (grown) {
            dst->entities = grown;
            dst->entities_cap = new_cap;
        }
        if (num_ents > dst->entities_cap) {
            num_ents = dst->entities_cap;
        }
    }
    if (num_ents > 0) {
        memcpy(dst->entities, src->entities, (size_t)num_ents * sizeof(entity_t));
        for (uint32_t i = 0; i < num_ents; i++) {
            dst->entities[i].next = NULL;
        }
    }
    dst->fd.num_entities = (int)num_ents;
    dst->fd.entities = dst->entities;

    /* 4. Deep-copy dlights */
    uint32_t num_dlights = (src->num_dlights > 0 && src->dlights)
        ? (uint32_t)src->num_dlights : 0u;
    if (num_dlights > dst->dlights_cap) {
        num_dlights = dst->dlights_cap;
    }
    if (num_dlights > 0) {
        memcpy(dst->dlights, src->dlights, (size_t)num_dlights * sizeof(dlight_t));
    }
    dst->fd.num_dlights = (int)num_dlights;
    dst->fd.dlights = dst->dlights;

    /* 5. Deep-copy particles; grow dynamically on demand up to 65536 (#78). */
    uint32_t num_parts = (src->num_particles > 0 && src->particles)
        ? (uint32_t)src->num_particles : 0u;
    if (num_parts > dst->particles_cap) {
        uint32_t new_cap = dst->particles_cap ? dst->particles_cap : (uint32_t)MAX_PARTICLES;
        while (new_cap < num_parts && new_cap < 65536u) {
            new_cap *= 2u;
        }
        if (new_cap > 65536u) {
            new_cap = 65536u;
        }
        particle_t *grown = (particle_t *)realloc(dst->particles, (size_t)new_cap * sizeof(particle_t));
        if (grown) {
            dst->particles = grown;
            dst->particles_cap = new_cap;
        }
        if (num_parts > dst->particles_cap) {
            num_parts = dst->particles_cap;
        }
    }
    if (num_parts > 0) {
        memcpy(dst->particles, src->particles, (size_t)num_parts * sizeof(particle_t));
    }
    dst->fd.num_particles = (int)num_parts;
    dst->fd.particles = dst->particles;

    dst->valid = true;
    return true;
}

typedef struct {
    bool                    initialized;
    bool                    threaded;
    bool                    shutting_down;
    bool                    worker_started;
    pthread_t               worker;
    pthread_mutex_t         lock;
    pthread_cond_t          work_cond;
    pthread_cond_t          done_cond;

    r_frame_snapshot_t      ring[R_SNAPSHOT_RING_SIZE];
    uint32_t                write_slot;
    uint64_t                next_frame_id;

    /* Pending item for worker */
    bool                    has_pending;
    bool                    worker_busy;
    uint32_t                pending_slot;
    r_snapshot_work_fn_t    pending_fn;
    void                   *pending_user;

    /* Cached LightPoint state */
    bool                    lp_valid;
    vec3_t                  lp_origin;
    vec3_t                  lp_light;
    uint64_t                lp_frame_id;

    r_render_queue_stats_t  stats;
} r_render_queue_state_t;

static r_render_queue_state_t g_rq;

static void *rq_worker_main(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_rq.lock);
    for (;;) {
        while (!g_rq.has_pending && !g_rq.shutting_down) {
            pthread_cond_wait(&g_rq.work_cond, &g_rq.lock);
        }
        if (!g_rq.has_pending && g_rq.shutting_down) {
            break;
        }
        uint32_t slot = g_rq.pending_slot;
        r_snapshot_work_fn_t fn = g_rq.pending_fn;
        void *user = g_rq.pending_user;
        g_rq.has_pending = false;
        g_rq.worker_busy = true;
        pthread_mutex_unlock(&g_rq.lock);

        if (fn) {
            fn(&g_rq.ring[slot], user);
        }

        pthread_mutex_lock(&g_rq.lock);
        g_rq.worker_busy = false;
        rq_cond_broadcast(&g_rq.done_cond);
    }
    pthread_mutex_unlock(&g_rq.lock);
    return NULL;
}

bool R_RenderQueue_Init(bool enable_thread)
{
    if (g_rq.initialized) {
        R_RenderQueue_SetThreaded(enable_thread);
        return true;
    }

    memset(&g_rq, 0, sizeof(g_rq));
    for (uint32_t i = 0; i < R_SNAPSHOT_RING_SIZE; i++) {
        if (!R_FrameSnapshot_Init(&g_rq.ring[i])) {
            for (uint32_t j = 0; j < i; j++) {
                R_FrameSnapshot_Free(&g_rq.ring[j]);
            }
            return false;
        }
    }

    pthread_mutex_init(&g_rq.lock, NULL);
    pthread_cond_init(&g_rq.work_cond, NULL);
    pthread_cond_init(&g_rq.done_cond, NULL);
    g_rq.next_frame_id = 1;
    g_rq.initialized = true;
    g_rq.stats.initialized = true;

    if (enable_thread) {
        if (pthread_create(&g_rq.worker, NULL, rq_worker_main, NULL) == 0) {
            g_rq.worker_started = true;
            g_rq.threaded = true;
            g_rq.stats.threaded = true;
        }
    }
    return true;
}

void R_RenderQueue_Shutdown(void)
{
    if (!g_rq.initialized) {
        return;
    }

    R_RenderQueue_WaitIdle();

    if (g_rq.worker_started) {
        pthread_mutex_lock(&g_rq.lock);
        g_rq.shutting_down = true;
        rq_cond_broadcast(&g_rq.work_cond);
        pthread_mutex_unlock(&g_rq.lock);

        pthread_join(g_rq.worker, NULL);
        g_rq.worker_started = false;
    }

    pthread_mutex_destroy(&g_rq.lock);
    pthread_cond_destroy(&g_rq.work_cond);
    pthread_cond_destroy(&g_rq.done_cond);

    for (uint32_t i = 0; i < R_SNAPSHOT_RING_SIZE; i++) {
        R_FrameSnapshot_Free(&g_rq.ring[i]);
    }
    memset(&g_rq, 0, sizeof(g_rq));
}

void R_RenderQueue_SetThreaded(bool enable_thread)
{
    if (!g_rq.initialized) {
        return;
    }
    R_RenderQueue_WaitIdle();
    if (enable_thread && !g_rq.worker_started) {
        g_rq.shutting_down = false;
        if (pthread_create(&g_rq.worker, NULL, rq_worker_main, NULL) == 0) {
            g_rq.worker_started = true;
            g_rq.threaded = true;
        }
    } else if (!enable_thread) {
        g_rq.threaded = false;
    } else {
        g_rq.threaded = true;
    }
    g_rq.stats.threaded = g_rq.threaded;
}

bool R_RenderQueue_IsThreaded(void)
{
    return g_rq.initialized && g_rq.threaded && g_rq.worker_started;
}

void R_RenderQueue_WaitIdle(void)
{
    if (!g_rq.initialized || !g_rq.worker_started) {
        return;
    }
    uint64_t t0 = Sys_Microseconds();
    pthread_mutex_lock(&g_rq.lock);
    while (g_rq.has_pending || g_rq.worker_busy) {
        pthread_cond_wait(&g_rq.done_cond, &g_rq.lock);
    }
    uint64_t t1 = Sys_Microseconds();
    if (t1 > t0) {
        g_rq.stats.total_wait_us += (t1 - t0);
    }
    pthread_mutex_unlock(&g_rq.lock);
}

const r_frame_snapshot_t *R_RenderQueue_CaptureAndSubmit(const refdef_t *fd,
                                                         r_snapshot_work_fn_t worker_fn,
                                                         void *userdata)
{
    if (!fd) {
        return NULL;
    }
    if (!g_rq.initialized && !R_RenderQueue_Init(false)) {
        return NULL;
    }

    /* Ensure previous work on the target ring slot is complete before overwriting it */
    R_RenderQueue_WaitIdle();

    uint32_t slot = g_rq.write_slot;
    g_rq.write_slot = (g_rq.write_slot + 1u) % R_SNAPSHOT_RING_SIZE;

    uint64_t t0 = Sys_Microseconds();
    uint64_t fid = g_rq.next_frame_id++;
    if (!R_FrameSnapshot_Capture(&g_rq.ring[slot], fd, fid)) {
        return NULL;
    }
    uint64_t t1 = Sys_Microseconds();

    g_rq.stats.frames_captured++;
    if (t1 > t0) {
        g_rq.stats.total_capture_us += (t1 - t0);
    }

    pthread_mutex_lock(&g_rq.lock);
    g_rq.lp_valid = false;
    pthread_mutex_unlock(&g_rq.lock);

    if (worker_fn) {
        if (g_rq.threaded && g_rq.worker_started) {
            pthread_mutex_lock(&g_rq.lock);
            g_rq.pending_slot = slot;
            g_rq.pending_fn = worker_fn;
            g_rq.pending_user = userdata;
            g_rq.has_pending = true;
            g_rq.stats.frames_threaded++;
            pthread_cond_signal(&g_rq.work_cond);
            pthread_mutex_unlock(&g_rq.lock);
        } else {
            g_rq.stats.frames_inline++;
            worker_fn(&g_rq.ring[slot], userdata);
        }
    }

    return &g_rq.ring[slot];
}

void R_RenderQueue_GetStats(r_render_queue_stats_t *out)
{
    if (!out) {
        return;
    }
    if (!g_rq.initialized) {
        memset(out, 0, sizeof(*out));
        return;
    }
    pthread_mutex_lock(&g_rq.lock);
    *out = g_rq.stats;
    pthread_mutex_unlock(&g_rq.lock);
}

void R_RenderQueue_CacheLightPoint(const vec3_t origin, const vec3_t light, uint64_t frame_id)
{
    if (!g_rq.initialized) {
        return;
    }
    pthread_mutex_lock(&g_rq.lock);
    VectorCopy(origin, g_rq.lp_origin);
    VectorCopy(light, g_rq.lp_light);
    g_rq.lp_frame_id = frame_id ? frame_id : g_rq.next_frame_id;
    g_rq.lp_valid = true;
    pthread_mutex_unlock(&g_rq.lock);
}

bool R_RenderQueue_QueryCachedLightPoint(const vec3_t origin, vec3_t out_light,
                                         float max_dist_sq)
{
    if (!g_rq.initialized || !out_light) {
        return false;
    }
    pthread_mutex_lock(&g_rq.lock);
    if (!g_rq.lp_valid) {
        g_rq.stats.lightpoint_cache_misses++;
        pthread_mutex_unlock(&g_rq.lock);
        return false;
    }
    vec3_t delta;
    VectorSubtract(origin, g_rq.lp_origin, delta);
    float d2 = DotProduct(delta, delta);
    if (d2 <= max_dist_sq) {
        VectorCopy(g_rq.lp_light, out_light);
        g_rq.stats.lightpoint_cache_hits++;
        pthread_mutex_unlock(&g_rq.lock);
        return true;
    }
    g_rq.stats.lightpoint_cache_misses++;
    pthread_mutex_unlock(&g_rq.lock);
    return false;
}

void R_RenderQueue_InvalidateLightPointCache(void)
{
    if (!g_rq.initialized) {
        return;
    }
    pthread_mutex_lock(&g_rq.lock);
    g_rq.lp_valid = false;
    pthread_mutex_unlock(&g_rq.lock);
}
