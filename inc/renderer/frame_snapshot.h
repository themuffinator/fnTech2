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
 * Double-buffered immutable render frame snapshot and dedicated render-thread
 * command queue (PERF-10).
 *
 * Eliminates the five structural blockers to render-thread separation:
 *  1. Borrowed refdef_t pointers (entities/dlights/particles/lightstyles/areabits)
 *  2. In-place client array mutations (entity_t::next, dlight_t::transformed)
 *  3. Mid-frame R_LightPoint backend stalls (cached snapshot lightlevel query)
 *  4. Mid-EndFrame SCR_DrawStats re-entrant UI callbacks
 *  5. Unsynchronized renderer/cvar state changes across submission boundary
 */

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"
#include "system/pthread.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_SNAPSHOT_RING_SIZE    2u
#define R_SNAPSHOT_MAX_DLIGHTS  256u
#define R_SNAPSHOT_MAX_AREABITS 32u

typedef struct {
    uint64_t        frame_id;
    refdef_t        fd; /* Self-contained: all pointers reference owned arrays below */
    bool            has_areabits;
    byte            areabits[R_SNAPSHOT_MAX_AREABITS];
    lightstyle_t    lightstyles[MAX_LIGHTSTYLES];
    entity_t       *entities;
    uint32_t        entities_cap;
    dlight_t       *dlights;
    uint32_t        dlights_cap;
    particle_t     *particles;
    uint32_t        particles_cap;
    bool            valid;
} r_frame_snapshot_t;

typedef void (*r_snapshot_work_fn_t)(const r_frame_snapshot_t *snap, void *userdata);

typedef struct {
    bool        initialized;
    bool        threaded;
    uint64_t    frames_captured;
    uint64_t    frames_threaded;
    uint64_t    frames_inline;
    uint64_t    total_capture_us;
    uint64_t    total_wait_us;
    uint64_t    lightpoint_cache_hits;
    uint64_t    lightpoint_cache_misses;
} r_render_queue_stats_t;

bool R_FrameSnapshot_Init(r_frame_snapshot_t *snap);
void R_FrameSnapshot_Free(r_frame_snapshot_t *snap);
bool R_FrameSnapshot_Capture(r_frame_snapshot_t *dst, const refdef_t *src, uint64_t frame_id);

/* Double-buffered frame snapshot + optional dedicated worker thread queue */
bool R_RenderQueue_Init(bool enable_thread);
void R_RenderQueue_Shutdown(void);
void R_RenderQueue_SetThreaded(bool enable_thread);
bool R_RenderQueue_IsThreaded(void);

/* Capture immutable snapshot into next ring slot and dispatch backend prep/record */
const r_frame_snapshot_t *R_RenderQueue_CaptureAndSubmit(const refdef_t *fd,
                                                         r_snapshot_work_fn_t worker_fn,
                                                         void *userdata);
/* Wait for in-flight background snapshot worker to finish */
void R_RenderQueue_WaitIdle(void);
void R_RenderQueue_GetStats(r_render_queue_stats_t *out);

/* Cached LightPoint query decoupling V_SetLightLevel from live render-thread state */
void R_RenderQueue_CacheLightPoint(const vec3_t origin, const vec3_t light, uint64_t frame_id);
bool R_RenderQueue_QueryCachedLightPoint(const vec3_t origin, vec3_t out_light,
                                         float max_dist_sq);
void R_RenderQueue_InvalidateLightPointCache(void);

#ifdef __cplusplus
}
#endif
